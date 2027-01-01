/*
 * Colour correction matrix: chosen by colour temperature, saturation by exposure (ccm).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include "tiziano-math.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define CCM_MATRIX	0x1204	/* five registers of two elements each */
#define CCM_DP_CFG	0x1218

#define CCM_EV_POINTS	9

/*
 * The matrices are for three lights: a (incandescent, 2800 K), t (3800 K) and
 * d (daylight, 5000 K).
 */
/* tuning parameters */
u32 tiziano_ccm_dp_cfg;
u32 tiziano_ccm_a_linear[9], tiziano_ccm_t_linear[9], tiziano_ccm_d_linear[9];
u32 cm_ev_list[CCM_EV_POINTS], cm_sat_list[CCM_EV_POINTS], cm_awb_list[2];

/* the matrices in use, signed, and their mix for the current light */
s32 _ccm_a_parameter[9], _ccm_t_parameter[9], _ccm_d_parameter[9];
s32 ccm_parameter[9];
u32 tiziano_linear_value;		/* the last matrix register */

static u32 _ct = 5000;
static u32 _ev = 400 << 10;

static struct {
	u32 force;		/* recompute all, whatever changed */
	u32 ev;
	u32 ev_thres;		/* smaller changes don't count */
	u32 ct;
	u32 ct_thres;
	u32 sat;
} ccm_real;

static const struct tiz_param ccm_param[] = {
	TIZ_PARAM(tiziano_ccm_dp_cfg),
	TIZ_PARAM(tiziano_ccm_a_linear),
	TIZ_PARAM(tiziano_ccm_t_linear),
	TIZ_PARAM(tiziano_ccm_d_linear),
	TIZ_PARAM(cm_ev_list),
	TIZ_PARAM(cm_sat_list),
	TIZ_PARAM(cm_awb_list),
};

static const struct tiz_module ccm_module = {
	.name = "ccm",
	.first_id = TISP_ID_ccm_dp_cfg,
	.offset = offsetof(struct tisp_tparams, cur.ccm_dp_cfg),
	.param = ccm_param,
	.param_num = ARRAY_SIZE(ccm_param),
};

/* Sign and magnitude of the elements of two matrices. */
u32 cm_in[18];
u32 s_in[18];

static void cm_split(u32 *out, const s32 *in)
{
	int i;

	for (i = 0; i < 9; i++) {
		out[i * 2] = in[i] < 0 ? -1 : 1;
		out[i * 2 + 1] = abs(in[i]);
	}
}

/*
 * Reduce the saturation of a colour matrix: 256 keeps it, 0 gives grey.  Works by
 * a second matrix, from the luma weights 0.299, 0.587 and 0.114 (16 fraction bits).
 */
void cm_control(const s32 *ccm, u32 sat, s32 *out)
{
	static const u32 luma[3] = { 0x4c8b, 0x9646, 0x1d2f };
	static const u32 rest[3] = { 0xb375, 0x69ba, 0xe2d1 };
	s32 m[9];
	int row, col, k;

	for (row = 0; row < 3; row++)
		for (col = 0; col < 3; col++)
			m[row * 3 + col] = row == col ?
				luma[col] + ((sat * rest[col]) >> 8) :
				luma[col] - ((sat * luma[col]) >> 8);
	cm_split(cm_in, ccm);
	cm_split(s_in, m);

	for (row = 0; row < 3; row++) {
		for (col = 0; col < 3; col++) {
			s32 sum = 0;

			for (k = 0; k < 3; k++) {
				const u32 *a = &cm_in[(row * 3 + k) * 2], *b = &s_in[(k * 3 + col) * 2];

				sum += a[0] * b[0] * fix_point_mult2_32(16, a[1] << 6, b[1]);
			}
			out[row * 3 + col] = sum < 0 ? -(-sum >> 6) : sum >> 6;
		}
	}
}

int tiziano_ccm_lut_parameter(const u32 *par)
{
	int i;

	for (i = 0; i < 9; i += 2) {
		tiziano_linear_value = i == 8 ? par[i] : par[i] | par[i + 1] << 16;
		system_reg_write(CCM_MATRIX + i * 2, tiziano_linear_value);
	}

	return 0;
}

/* the elements are signed here and 14 bits wide in the registers */
void jz_isp_ccm_reg2par(s32 *par, const u32 *reg)
{
	int i;

	for (i = 0; i < 9; i++)
		par[i] = reg[i] < 0x2000 ? reg[i] : reg[i] - 0x4000;
}

void jz_isp_ccm_para2reg(u32 *reg, const s32 *par)
{
	int i;

	for (i = 0; i < 9; i++)
		reg[i] = par[i] < 0 ? par[i] & 0x3fff : par[i];
}

void jz_isp_ccm_parameter_convert(void)
{
	jz_isp_ccm_reg2par(_ccm_a_parameter, tiziano_ccm_a_linear);
	jz_isp_ccm_reg2par(_ccm_t_parameter, tiziano_ccm_t_linear);
	jz_isp_ccm_reg2par(_ccm_d_parameter, tiziano_ccm_d_linear);
}

/* m0 + (m1 - m0) * num / den, each step rounded towards m0 */
static void ccm_blend(const s32 *m0, const s32 *m1, u32 num, u32 den)
{
	int i;

	for (i = 0; i < 9; i++) {
		if (m1[i] < m0[i])
			ccm_parameter[i] = m0[i] - (m0[i] - m1[i]) * num / den;
		else
			ccm_parameter[i] = m0[i] + (m1[i] - m0[i]) * num / den;
	}
}

/* the matrix for colour temperature ct; thres on either side a light's own matrix holds */
void tiziano_ct_ccm_interpolation(u32 ct, u32 thres)
{
	enum { LIGHT_D, LIGHT_D_T, LIGHT_T, LIGHT_T_A, LIGHT_A };
	static int light, light_last;
	u32 a_max = 2800 + thres;
	u32 t_min = 3800 - thres;
	u32 t_max = 3800 + thres;
	u32 d_min = 5000 - thres;

	if (ct > d_min)
		light = LIGHT_D;
	else if (ct > t_max)
		light = LIGHT_D_T;
	else if (ct > t_min)
		light = LIGHT_T;
	else if (ct > a_max)
		light = LIGHT_T_A;
	else
		light = LIGHT_A;

	/* no change within the range of one light */
	if (!ccm_real.force && light == light_last &&
	    light != LIGHT_D_T && light != LIGHT_T_A)
		return;
	light_last = light;

	switch (light) {
	case LIGHT_D:
		memcpy(ccm_parameter, _ccm_d_parameter, sizeof(ccm_parameter));
		break;
	case LIGHT_D_T:
		ccm_blend(_ccm_t_parameter, _ccm_d_parameter,
			  tiz_absdiff(ct, t_max), tiz_absdiff(d_min, t_max));
		break;
	case LIGHT_T:
		memcpy(ccm_parameter, _ccm_t_parameter, sizeof(ccm_parameter));
		break;
	case LIGHT_T_A:
		ccm_blend(_ccm_a_parameter, _ccm_t_parameter,
			  tiz_absdiff(ct, a_max), tiz_absdiff(t_min, a_max));
		break;
	case LIGHT_A:
		memcpy(ccm_parameter, _ccm_a_parameter, sizeof(ccm_parameter));
		break;
	}
}

static u32 ccm_saturation(u32 ev)
{
	const u32 *x = cm_ev_list, *y = cm_sat_list;
	int i;

	for (i = 0; i < CCM_EV_POINTS; i++)
		if (x[i] >= ev)
			break;
	if (i == CCM_EV_POINTS)
		return y[CCM_EV_POINTS - 1];
	if (i == 0)
		return y[0];

	if (y[i] < y[i - 1])
		return y[i - 1] - (ev - x[i - 1]) * (y[i - 1] - y[i]) / (x[i] - x[i - 1]);
	return y[i - 1] + (ev - x[i - 1]) * (y[i] - y[i - 1]) / (x[i] - x[i - 1]);
}

int jz_isp_ccm(void)
{
	s32 par[9];
	u32 reg[9];
	u32 ev = _ev >> 10;
	u32 ct = _ct;

	ccm_real.ct_thres = 100;

	if (ccm_real.force == 1 || tiz_absdiff(ev, ccm_real.ev) > ccm_real.ev_thres)
		ccm_real.sat = ccm_saturation(ev);

	jz_isp_ccm_parameter_convert();

	if (ccm_real.force == 1 || tiz_absdiff(ct, ccm_real.ct) > ccm_real.ct_thres)
		tiziano_ct_ccm_interpolation(ct, ccm_real.ct_thres);

	cm_control(ccm_parameter, ccm_real.sat, par);
	jz_isp_ccm_para2reg(reg, par);
	tiziano_ccm_lut_parameter(reg);
	ccm_real.force = 0;

	return 0;
}

/* ev: exposure value with 10 fraction bits */
int tisp_ccm_ev_update(u32 ev)
{
	_ev = ev;
	ev >>= 10;
	if (ccm_real.force == 1 || tiz_absdiff(ev, ccm_real.ev) > ccm_real.ev_thres) {
		jz_isp_ccm();
		ccm_real.ev = ev;
	}

	return 0;
}

int tisp_ccm_ct_update(u32 ct)
{
	_ct = ct;
	if (ccm_real.force == 1 || tiz_absdiff(ct, ccm_real.ct) > ccm_real.ct_thres) {
		jz_isp_ccm();
		ccm_real.ct = ct;
	}

	return 0;
}

int tiziano_ccm_params_refresh(void)
{
	tiz_param_load(&ccm_module);

	return 0;
}

int tiziano_ccm_dn_params_refresh(void)
{
	tiziano_ccm_params_refresh();
	ccm_real.force = 1;
	jz_isp_ccm();

	return 0;
}

int tiziano_ccm_init(void)
{
	memset(&ccm_real, 0, sizeof(ccm_real));
	ccm_real.ev = _ev >> 10;
	ccm_real.ct = _ct;
	ccm_real.sat = 256;
	ccm_real.force = 1;
	ccm_real.ct_thres = 100;
	ccm_real.ev_thres = 40;
	tiziano_ccm_params_refresh();
	/* daylight at first */
	tiziano_ccm_lut_parameter(tiziano_ccm_d_linear);
	system_reg_write(CCM_DP_CFG, tiziano_ccm_dp_cfg);
	jz_isp_ccm_parameter_convert();
	memcpy(ccm_parameter, _ccm_d_parameter, sizeof(ccm_parameter));

	return 0;
}

int tisp_ccm_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&ccm_module, id, buf, size);
}

int tisp_ccm_param_array_set(int id, void *buf, int *size)
{
	if (tiz_param_set(&ccm_module, id, buf) < 0)
		return -1;

	ccm_real.force = 1;
	jz_isp_ccm();

	return 0;
}
