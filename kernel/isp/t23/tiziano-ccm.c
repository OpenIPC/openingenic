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

#define CCM_BASE	0x5000

/*
 * The matrices are for four lights, by rising colour temperature: a (incandescent),
 * t, d (daylight) and d2.  ccm_ct_list has the temperatures.
 */
/* tuning parameters */
u32 tiziano_ccm_dp_cfg[5] = { 0, 8, 80, 256, 256 };
u32 tiziano_ccm_a_linear[9], tiziano_ccm_t_linear[9],
	tiziano_ccm_d_linear[9], tiziano_ccm_d2_linear[9], cm_ev_list[9], cm_sat_list[9], tiziano_ccm_a_wdr[9],
	tiziano_ccm_t_wdr[9], tiziano_ccm_d_wdr[9], cm_ev_list_wdr[9],
	cm_sat_list_wdr[9], ccm_ct_list[4];
/* the tables in use */
u32 *tiziano_ccm_a_now = tiziano_ccm_a_linear;
u32 *tiziano_ccm_t_now = tiziano_ccm_t_linear;
u32 *tiziano_ccm_d_now = tiziano_ccm_d_linear;
u32 *tiziano_ccm_d2_now = tiziano_ccm_d2_linear;
u32 *cm_ev_list_now = cm_ev_list;
u32 *cm_sat_list_now = cm_sat_list;

/* the matrices in use, signed, and their mix for the current light */
s32 _ccm_a_parameter[9], _ccm_t_parameter[9], _ccm_d_parameter[9], _ccm_d2_parameter[9];
s32 ccm_parameter_itp[9];

const u16 ccm_fixed_delta_ct = CT_DELTA;
/* the place in ccm_ct_list, see ct_list_part(), and the colour temperature: now and last */
int ccm_ct_part_now;
int ccm_ct_part_old = 255;
u32 ccm_ct_value_now = 5000;
u32 ccm_ct_value_old = 65535;

static u32 _ev = 400 << 10;

static struct {
	u32 force;		/* recompute all, whatever changed */
	u32 ev;
	u32 ev_thres;		/* smaller changes don't count */
	u32 reserved;
	u32 ct_thres;
	u32 sat;
} ccm_real;

static struct tisp_matrix_attr ccm_ctrl;

static const struct tiz_param ccm_param[] = {
	TIZ_PARAM(tiziano_ccm_dp_cfg),
	TIZ_PARAM_MATRIX(tiziano_ccm_a_linear),
	TIZ_PARAM_MATRIX(tiziano_ccm_t_linear),
	TIZ_PARAM_MATRIX(tiziano_ccm_d_linear),
	TIZ_PARAM_MATRIX(tiziano_ccm_d2_linear),
	TIZ_PARAM(cm_ev_list),
	TIZ_PARAM_MATRIX(cm_sat_list),
	TIZ_PARAM_MATRIX(tiziano_ccm_a_wdr),
	TIZ_PARAM_MATRIX(tiziano_ccm_t_wdr),
	TIZ_PARAM_MATRIX(tiziano_ccm_d_wdr),
	TIZ_PARAM(cm_ev_list_wdr),
	TIZ_PARAM_MATRIX(cm_sat_list_wdr),
	TIZ_PARAM(ccm_ct_list),
};

static const struct tiz_module ccm_module = {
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

int ct_list_sort(u32 *list)
{
	int i, j;
	u32 v;

	for (i = 0; i < 3; i++) {
		for (j = i + 1; j < 4; j++) {
			v = list[i];
			if (v > list[j]) {
				list[i] = list[j];
				list[j] = (u16)v;
			}
		}
	}

	for (i = 0; i < 4; i++)
		list[i] = max_t(u32, list[i], (i + 1) * 1024);

	/* light 2 stays, the others make room */
	if (list[3] < list[2] + 2 * CT_DELTA)
		list[3] = list[2] + 2 * CT_DELTA + 2;
	if (list[2] < list[1] + 2 * CT_DELTA)
		list[1] = list[2] - 2 * CT_DELTA - 2;
	if (list[1] < list[0] + 2 * CT_DELTA)
		list[0] = list[1] - 2 * CT_DELTA - 2;

	return 0;
}

int tisp_ccm_sort_ct_list(u32 *list)
{
	return ct_list_sort(list);
}

int tiziano_ccm_lut_parameter(const u32 *par)
{
	const u32 *dp = tiziano_ccm_dp_cfg;
	u32 slope;
	int i;

	for (i = 0; i < 9; i += 2) {
		system_reg_write(CCM_BASE, 1);
		system_reg_write(CCM_BASE + 0x4 + i * 2,
				i == 8 ? par[i] : par[i] | par[i + 1] << 16);
	}

	if (ccm_real.force == 1) {
		system_reg_write(CCM_BASE + 0x18, dp[2] | dp[0] << 12 | dp[1] << 16);
		slope = dp[1] == dp[2] ? 1 : 32 / tiz_absdiff(dp[1], dp[2]);
		system_reg_write(CCM_BASE + 0x1c, slope);
		system_reg_write(CCM_BASE + 0x20, dp[3] | dp[4] << 16);
	}

	return 0;
}

void jz_isp_ccm_reg2par(s32 *par, const u32 *reg)
{
	tiz_matrix_from_reg(par, reg);
}

void jz_isp_ccm_para2reg(u32 *reg, const s32 *par)
{
	tiz_matrix_to_reg(reg, par);
}

void jz_isp_ccm_parameter_convert(void)
{
	jz_isp_ccm_reg2par(_ccm_a_parameter, tiziano_ccm_a_now);
	jz_isp_ccm_reg2par(_ccm_t_parameter, tiziano_ccm_t_now);
	jz_isp_ccm_reg2par(_ccm_d_parameter, tiziano_ccm_d_now);
	jz_isp_ccm_reg2par(_ccm_d2_parameter, tiziano_ccm_d2_now);
}

/* the matrix for colour temperature ct */
void tiziano_ct_ccm_interpolation(u32 ct)
{
	static s32 *const light[4] = {
		_ccm_a_parameter, _ccm_t_parameter,
		_ccm_d_parameter, _ccm_d2_parameter,
	};
	const u32 *list = ccm_ct_list;
	u32 from, to;
	int i;

	ccm_ct_part_now = ct_list_part(ct, list, 4, ccm_ct_part_now);

	/* no change within the range of one light */
	if (!ccm_real.force && ccm_ct_part_now == ccm_ct_part_old &&
	    !(ccm_ct_part_now & 1))
		return;
	ccm_ct_part_old = ccm_ct_part_now;

	i = ccm_ct_part_now / 2;
	if (ccm_ct_part_now & 1) {
		from = list[i] + CT_DELTA;
		to = list[i + 1] - CT_DELTA;
		tiz_matrix_blend(ccm_parameter_itp, light[i], light[i + 1],
				 tiz_absdiff(ct, from), tiz_absdiff(to, from));
	} else {
		memcpy(ccm_parameter_itp, light[i], sizeof(ccm_parameter_itp));
	}
	memcpy(ccm_ctrl.matrix, ccm_parameter_itp, sizeof(ccm_ctrl.matrix));
}

static u32 ccm_saturation(u32 ev)
{
	const u32 *x = cm_ev_list_now, *y = cm_sat_list_now;
	int i;

	for (i = 0; i < TIZ_GAIN_POINTS; i++)
		if (x[i] >= ev)
			break;
	if (i == TIZ_GAIN_POINTS)
		return y[TIZ_GAIN_POINTS - 1];
	if (i == 0)
		return y[0];

	return tiz_line(ev, x[i - 1], x[i], y[i - 1], y[i]);
}

int jz_isp_ccm(void)
{
	s32 par[9];
	u32 reg[9];
	u32 ev = _ev >> 10;

	ccm_real.ct_thres = 100;

	if (ccm_real.force == 1 || tiz_absdiff(ev, ccm_real.ev) > ccm_real.ev_thres)
		ccm_real.sat = ccm_saturation(ev);

	jz_isp_ccm_parameter_convert();

	if (ccm_real.force == 1 ||
	    tiz_absdiff(ccm_ct_value_now, ccm_ct_value_old) > ccm_real.ct_thres)
		tiziano_ct_ccm_interpolation(ccm_ct_value_now);

	cm_control(ccm_parameter_itp, ccm_real.sat, par);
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
	if (tiz_absdiff(ev, ccm_real.ev) > ccm_real.ev_thres) {
		jz_isp_ccm();
		ccm_real.ev = ev;
	}

	return 0;
}

int tisp_ccm_ct_update(u32 ct)
{
	ccm_ct_value_now = ct;
	if (tiz_absdiff(ct, ccm_ct_value_old) > ccm_real.ct_thres) {
		jz_isp_ccm();
		ccm_ct_value_old = ccm_ct_value_now;
	}

	return 0;
}

int tiziano_ccm_params_refresh(void)
{
	tiz_param_load(&ccm_module, ccm_ctrl.manual ? TIZ_LOAD_FIXED : TIZ_LOAD_ALL);
	tisp_ccm_sort_ct_list(ccm_ct_list);

	return 0;
}

/* there is no WDR mode */
int tisp_ccm_wdr_en(int en)
{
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
	tiziano_ccm_a_now = tiziano_ccm_a_linear;
	tiziano_ccm_t_now = tiziano_ccm_t_linear;
	tiziano_ccm_d_now = tiziano_ccm_d_linear;
	tiziano_ccm_d2_now = tiziano_ccm_d2_linear;
	cm_ev_list_now = cm_ev_list;
	cm_sat_list_now = cm_sat_list;
	memset(&ccm_real, 0, sizeof(ccm_real));
	memset(&ccm_ctrl, 0, sizeof(ccm_ctrl));
	ccm_real.ev = _ev >> 10;
	ccm_real.reserved = 65535;
	ccm_real.sat = 256;
	ccm_real.force = 1;
	ccm_real.ct_thres = 32;
	ccm_real.ev_thres = 40;
	tiziano_ccm_params_refresh();
	memcpy(ccm_parameter_itp, _ccm_d_parameter, sizeof(ccm_parameter_itp));
	jz_isp_ccm();

	return 0;
}

void tisp_ccm_get_attr(int dev, struct tisp_matrix_attr *attr)
{
	memcpy(attr, &ccm_ctrl, sizeof(ccm_ctrl));
}

int tisp_ccm_set_attr(int dev, const struct tisp_matrix_attr *attr)
{
	u32 d2[9];
	int i;

	memcpy(&ccm_ctrl, attr, sizeof(ccm_ctrl));
	if (ccm_ctrl.manual == 1) {
		memcpy(tiziano_ccm_a_linear, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
		memcpy(tiziano_ccm_t_linear, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
		memcpy(tiziano_ccm_d_linear, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
		memcpy(tiziano_ccm_d2_linear, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
		memcpy(tiziano_ccm_a_wdr, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
		memcpy(tiziano_ccm_t_wdr, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
		memcpy(tiziano_ccm_d_wdr, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
		if (!ccm_ctrl.sat_en) {
			for (i = 0; i < TIZ_GAIN_POINTS; i++) {
				cm_sat_list[i] = 256;
				cm_sat_list_wdr[i] = 256;
			}
		}
	} else {
		/* the one for d2 stays the user's until the next refresh */
		memcpy(d2, tiziano_ccm_d2_linear, sizeof(d2));
		tiz_param_load(&ccm_module, TIZ_LOAD_MATRIX);
		memcpy(tiziano_ccm_d2_linear, d2, sizeof(d2));
	}
	ccm_real.force = 1;

	return jz_isp_ccm();
}

int tisp_ccm_param_array_get(int dev, void *buf, int *size)
{
	return tiz_param_get(&ccm_module, buf, size);
}

int tisp_ccm_param_array_set(int dev, void *buf)
{
	tiz_param_set(&ccm_module, buf);
	tisp_ccm_sort_ct_list(ccm_ct_list);
	ccm_real.force = 1;

	return jz_isp_ccm();
}
