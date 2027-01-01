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
 * The matrices are for three lights: a (incandescent, 2800 K), t (3800 K) and
 * d (daylight, 5000 K).
 */
/* tuning parameters */
u32 tiziano_ccm_dp_cfg[TISP_SENSORS][5] = { [0 ... TISP_SENSORS - 1] = { 0, 8, 80, 256, 256 } };
u32 tiziano_ccm_a_linear[TISP_SENSORS][9];
u32 tiziano_ccm_t_linear[TISP_SENSORS][9];
u32 tiziano_ccm_d_linear[TISP_SENSORS][9];
u32 cm_ev_list[TISP_SENSORS][9];
u32 cm_sat_list[TISP_SENSORS][9];
u32 tiziano_ccm_a_wdr[TISP_SENSORS][9];
u32 tiziano_ccm_t_wdr[TISP_SENSORS][9];
u32 tiziano_ccm_d_wdr[TISP_SENSORS][9];
u32 cm_ev_list_wdr[TISP_SENSORS][9];
u32 cm_sat_list_wdr[TISP_SENSORS][9];
u32 cm_awb_list[TISP_SENSORS][2];
/* the tables in use: normal or WDR */
u32 *tiziano_ccm_a_now[TISP_SENSORS] = { tiziano_ccm_a_linear[0], tiziano_ccm_a_linear[1] };
u32 *tiziano_ccm_t_now[TISP_SENSORS] = { tiziano_ccm_t_linear[0], tiziano_ccm_t_linear[1] };
u32 *tiziano_ccm_d_now[TISP_SENSORS] = { tiziano_ccm_d_linear[0], tiziano_ccm_d_linear[1] };
u32 *cm_ev_list_now[TISP_SENSORS] = { cm_ev_list[0], cm_ev_list[1] };
u32 *cm_sat_list_now[TISP_SENSORS] = { cm_sat_list[0], cm_sat_list[1] };

/* the matrices in use, signed, their mix for the current light, and what goes to the registers */
s32 _ccm_a_parameter[TISP_SENSORS][9], _ccm_t_parameter[TISP_SENSORS][9], _ccm_d_parameter[TISP_SENSORS][9];
s32 ccm_parameter[TISP_SENSORS][9];
u32 _cm_out_reg[TISP_SENSORS][9];

static u32 _ct[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 6000 };
static u32 _ev[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 400000 };
static int ccm_wdr_en[TISP_SENSORS];

static struct {
	u32 force;		/* recompute all, whatever changed */
	u32 ev;
	u32 ev_thres;		/* smaller changes don't count */
	u32 ct;
	u32 ct_thres;
	u32 sat;
} ccm_real[TISP_SENSORS];

static struct tisp_matrix_attr ccm_ctrl[TISP_SENSORS];

static const struct tiz_param ccm_param[] = {
	TIZ_PARAM(tiziano_ccm_dp_cfg),
	TIZ_PARAM_MATRIX(tiziano_ccm_a_linear),
	TIZ_PARAM_MATRIX(tiziano_ccm_t_linear),
	TIZ_PARAM_MATRIX(tiziano_ccm_d_linear),
	TIZ_PARAM(cm_ev_list),
	TIZ_PARAM_MATRIX(cm_sat_list),
	TIZ_PARAM_MATRIX(tiziano_ccm_a_wdr),
	TIZ_PARAM_MATRIX(tiziano_ccm_t_wdr),
	TIZ_PARAM_MATRIX(tiziano_ccm_d_wdr),
	TIZ_PARAM(cm_ev_list_wdr),
	TIZ_PARAM_MATRIX(cm_sat_list_wdr),
	TIZ_PARAM(cm_awb_list),
};

static const struct tiz_module ccm_module = {
	.offset = offsetof(struct tisp_tuning, ccm_dp_cfg),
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

int tiziano_ccm_lut_parameter(u8 vi, const u32 *par)
{
	const u32 *dp = tiziano_ccm_dp_cfg[vi];
	u32 slope;
	int i;

	for (i = 0; i < 9; i += 2) {
		system_reg_write(CCM_BASE, 1);
		system_reg_write(CCM_BASE + 0x4 + i * 2,
				i == 8 ? par[i] : par[i] | par[i + 1] << 16);
	}

	if (ccm_real[vi].force == 1) {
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

void jz_isp_ccm_parameter_convert(u8 vi)
{
	jz_isp_ccm_reg2par(_ccm_a_parameter[vi], tiziano_ccm_a_now[vi]);
	jz_isp_ccm_reg2par(_ccm_t_parameter[vi], tiziano_ccm_t_now[vi]);
	jz_isp_ccm_reg2par(_ccm_d_parameter[vi], tiziano_ccm_d_now[vi]);
}

/* the matrix for colour temperature ct; thres on either side a light's own matrix holds */
void tiziano_ct_ccm_interpolation(u8 vi, u32 ct, u32 thres)
{
	enum { LIGHT_D, LIGHT_D_T, LIGHT_T, LIGHT_T_A, LIGHT_A };
	static int light, light_last;	/* for both sensors together */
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
	if (!ccm_real[vi].force && light == light_last &&
	    light != LIGHT_D_T && light != LIGHT_T_A)
		return;
	light_last = light;

	switch (light) {
	case LIGHT_D:
		memcpy(ccm_parameter[vi], _ccm_d_parameter[vi], sizeof(ccm_parameter[vi]));
		break;
	case LIGHT_D_T:
		tiz_matrix_blend(ccm_parameter[vi], _ccm_t_parameter[vi], _ccm_d_parameter[vi],
				 tiz_absdiff(ct, t_max), tiz_absdiff(d_min, t_max));
		break;
	case LIGHT_T:
		memcpy(ccm_parameter[vi], _ccm_t_parameter[vi], sizeof(ccm_parameter[vi]));
		break;
	case LIGHT_T_A:
		tiz_matrix_blend(ccm_parameter[vi], _ccm_a_parameter[vi], _ccm_t_parameter[vi],
				 tiz_absdiff(ct, a_max), tiz_absdiff(t_min, a_max));
		break;
	case LIGHT_A:
		memcpy(ccm_parameter[vi], _ccm_a_parameter[vi], sizeof(ccm_parameter[vi]));
		break;
	}
	memcpy(ccm_ctrl[vi].matrix, ccm_parameter[vi], sizeof(ccm_ctrl[vi].matrix));
}

static u32 ccm_saturation(u8 vi, u32 ev)
{
	const u32 *x = cm_ev_list_now[vi], *y = cm_sat_list_now[vi];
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

/* writes the matrix again, before each of the sensor's pictures */
int tisp_ccm_all_reg_cfg(u8 vi)
{
	return tiziano_ccm_lut_parameter(vi, _cm_out_reg[vi]);
}

int jz_isp_ccm(u8 vi)
{
	s32 par[9];
	u32 ev = _ev[vi] >> 10;
	u32 ct = _ct[vi];

	ccm_real[vi].ct_thres = 100;

	if (ccm_real[vi].force == 1 || tiz_absdiff(ev, ccm_real[vi].ev) > ccm_real[vi].ev_thres)
		ccm_real[vi].sat = ccm_saturation(vi, ev);

	jz_isp_ccm_parameter_convert(vi);

	if (ccm_real[vi].force == 1 || tiz_absdiff(ct, ccm_real[vi].ct) > ccm_real[vi].ct_thres)
		tiziano_ct_ccm_interpolation(vi, ct, ccm_real[vi].ct_thres);

	cm_control(ccm_parameter[vi], ccm_real[vi].sat, par);
	jz_isp_ccm_para2reg(_cm_out_reg[vi], par);
	tiziano_ccm_lut_parameter(vi, _cm_out_reg[vi]);
	ccm_real[vi].force = 0;

	return 0;
}

/* ev: exposure value with 10 fraction bits */
int tisp_ccm_ev_update(u8 vi, u64 val)
{
	u32 ev = val;

	_ev[vi] = ev;
	ev >>= 10;
	if (tiz_absdiff(ev, ccm_real[vi].ev) > ccm_real[vi].ev_thres) {
		jz_isp_ccm(vi);
		ccm_real[vi].ev = ev;
	}

	return 0;
}

int tisp_ccm_ct_update(u8 vi, u64 val)
{
	u32 ct = val;

	_ct[vi] = ct;
	if (tiz_absdiff(ct, ccm_real[vi].ct) > ccm_real[vi].ct_thres) {
		jz_isp_ccm(vi);
		ccm_real[vi].ct = ct;
	}

	return 0;
}

int tiziano_ccm_params_refresh(u8 vi)
{
	tiz_param_load(&ccm_module, vi, ccm_ctrl[vi].manual ? TIZ_LOAD_FIXED : TIZ_LOAD_ALL);

	return 0;
}

static void ccm_select_tables(u8 vi)
{
	bool wdr = ccm_wdr_en[vi] == 1;

	tiziano_ccm_a_now[vi] = wdr ? tiziano_ccm_a_wdr[vi] : tiziano_ccm_a_linear[vi];
	tiziano_ccm_t_now[vi] = wdr ? tiziano_ccm_t_wdr[vi] : tiziano_ccm_t_linear[vi];
	tiziano_ccm_d_now[vi] = wdr ? tiziano_ccm_d_wdr[vi] : tiziano_ccm_d_linear[vi];
	cm_ev_list_now[vi] = wdr ? cm_ev_list_wdr[vi] : cm_ev_list[vi];
	cm_sat_list_now[vi] = wdr ? cm_sat_list_wdr[vi] : cm_sat_list[vi];
}

int tisp_ccm_wdr_en(u8 vi, int en)
{
	ccm_wdr_en[vi] = en;
	ccm_select_tables(vi);

	return 0;
}

int tiziano_ccm_dn_params_refresh(u8 vi)
{
	tiziano_ccm_params_refresh(vi);
	ccm_real[vi].force = 1;
	jz_isp_ccm(vi);

	return 0;
}

int tisp_ccm_init(u8 vi)
{
	ccm_select_tables(vi);
	memset(&ccm_real[vi], 0, sizeof(ccm_real[vi]));
	memset(&ccm_ctrl[vi], 0, sizeof(ccm_ctrl[vi]));
	ccm_real[vi].ev = _ev[vi] >> 10;
	ccm_real[vi].ct = _ct[vi];
	ccm_real[vi].sat = 256;
	ccm_real[vi].force = 1;
	ccm_real[vi].ct_thres = 100;
	ccm_real[vi].ev_thres = 40;
	tiziano_ccm_params_refresh(vi);
	/* both sensors' */
	memcpy(ccm_parameter, _ccm_d_parameter, sizeof(ccm_parameter));
	jz_isp_ccm(vi);

	return 0;
}

/* one sensor's settings; the original always copied both, past the end of the caller's */
void tisp_ccm_get_attr(u8 vi, struct tisp_matrix_attr *attr)
{
	memcpy(attr, &ccm_ctrl[vi], sizeof(ccm_ctrl[vi]));
}

/* here too, and for the second sensor past the end of ccm_ctrl */
int tisp_ccm_set_attr(u8 vi, const struct tisp_matrix_attr *attr)
{
	int i;

	memcpy(&ccm_ctrl[vi], attr, sizeof(ccm_ctrl[vi]));
	if (ccm_ctrl[vi].manual == 1) {
		memcpy(tiziano_ccm_a_linear[vi], ccm_ctrl[vi].matrix, sizeof(ccm_ctrl[vi].matrix));
		memcpy(tiziano_ccm_t_linear[vi], ccm_ctrl[vi].matrix, sizeof(ccm_ctrl[vi].matrix));
		memcpy(tiziano_ccm_d_linear[vi], ccm_ctrl[vi].matrix, sizeof(ccm_ctrl[vi].matrix));
		memcpy(tiziano_ccm_a_wdr[vi], ccm_ctrl[vi].matrix, sizeof(ccm_ctrl[vi].matrix));
		memcpy(tiziano_ccm_t_wdr[vi], ccm_ctrl[vi].matrix, sizeof(ccm_ctrl[vi].matrix));
		memcpy(tiziano_ccm_d_wdr[vi], ccm_ctrl[vi].matrix, sizeof(ccm_ctrl[vi].matrix));
		if (!ccm_ctrl[vi].sat_en) {
			for (i = 0; i < TIZ_GAIN_POINTS; i++) {
				cm_sat_list[vi][i] = 256;
				cm_sat_list_wdr[vi][i] = 256;
			}
		}
	} else {
		tiz_param_load(&ccm_module, vi, TIZ_LOAD_MATRIX);
	}
	ccm_real[vi].force = 1;

	return jz_isp_ccm(vi);
}

int tisp_ccm_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&ccm_module, vi, buf, size);
}

int tisp_ccm_param_array_set(u8 vi, void *buf)
{
	tiz_param_set(&ccm_module, vi, buf);
	ccm_real[vi].force = 1;
	jz_isp_ccm(vi);

	return 0;
}
