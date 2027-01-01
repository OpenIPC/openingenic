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
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define CCM_BASE	0x5000

/*
 * The matrices are for three lights: a (incandescent, 2800 K), t (3800 K) and
 * d (daylight, 5000 K).
 */
/* tuning parameters */
u32 tiziano_ccm_dp_cfg[5] = { 0, 8, 80, 256, 256 };
u32 tiziano_ccm_a_linear[9], tiziano_ccm_t_linear[9],
	tiziano_ccm_d_linear[9], cm_ev_list[9], cm_sat_list[9], tiziano_ccm_a_wdr[9],
	tiziano_ccm_t_wdr[9], tiziano_ccm_d_wdr[9], cm_ev_list_wdr[9],
	cm_sat_list_wdr[9], cm_awb_list[2];
/* the tables in use: normal or WDR */
u32 *tiziano_ccm_a_now = tiziano_ccm_a_linear;
u32 *tiziano_ccm_t_now = tiziano_ccm_t_linear;
u32 *tiziano_ccm_d_now = tiziano_ccm_d_linear;
u32 *cm_ev_list_now = cm_ev_list;
u32 *cm_sat_list_now = cm_sat_list;

/* the matrices in use, signed, and their mix for the current light */
s32 _ccm_a_parameter[9], _ccm_t_parameter[9], _ccm_d_parameter[9];
s32 ccm_parameter[9];

static u32 _ct = 6000;
static u32 _ev = 400 << 10;
static int ccm_wdr_en;

static struct {
	u32 force;		/* recompute all, whatever changed */
	u32 ev;
	u32 ev_thres;		/* smaller changes don't count */
	u32 ct;
	u32 ct_thres;
	u32 sat;
} ccm_real;

static struct tisp_matrix_attr ccm_ctrl;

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
	.name = "ccm",
	.first_id = TISP_ID_ccm_dp_cfg,
	.offset = offsetof(struct tisp_tparams, cur.ccm_dp_cfg),
	.param = ccm_param,
	.param_num = ARRAY_SIZE(ccm_param),
};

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
		tiz_matrix_blend(ccm_parameter, _ccm_t_parameter, _ccm_d_parameter,
				 tiz_absdiff(ct, t_max), tiz_absdiff(d_min, t_max));
		break;
	case LIGHT_T:
		memcpy(ccm_parameter, _ccm_t_parameter, sizeof(ccm_parameter));
		break;
	case LIGHT_T_A:
		tiz_matrix_blend(ccm_parameter, _ccm_a_parameter, _ccm_t_parameter,
				 tiz_absdiff(ct, a_max), tiz_absdiff(t_min, a_max));
		break;
	case LIGHT_A:
		memcpy(ccm_parameter, _ccm_a_parameter, sizeof(ccm_parameter));
		break;
	}
	memcpy(ccm_ctrl.matrix, ccm_parameter, sizeof(ccm_ctrl.matrix));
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
	if (tiz_absdiff(ev, ccm_real.ev) > ccm_real.ev_thres) {
		jz_isp_ccm();
		ccm_real.ev = ev;
	}

	return 0;
}

int tisp_ccm_ct_update(u32 ct)
{
	_ct = ct;
	if (tiz_absdiff(ct, ccm_real.ct) > ccm_real.ct_thres) {
		jz_isp_ccm();
		ccm_real.ct = ct;
	}

	return 0;
}

int tiziano_ccm_params_refresh(void)
{
	tiz_param_load(&ccm_module, ccm_ctrl.manual ? TIZ_LOAD_FIXED : TIZ_LOAD_ALL);

	return 0;
}

static void ccm_select_wdr(void)
{
	bool wdr = ccm_wdr_en == 1;

	tiziano_ccm_a_now = wdr ? tiziano_ccm_a_wdr : tiziano_ccm_a_linear;
	tiziano_ccm_t_now = wdr ? tiziano_ccm_t_wdr : tiziano_ccm_t_linear;
	tiziano_ccm_d_now = wdr ? tiziano_ccm_d_wdr : tiziano_ccm_d_linear;
	cm_ev_list_now = wdr ? cm_ev_list_wdr : cm_ev_list;
	cm_sat_list_now = wdr ? cm_sat_list_wdr : cm_sat_list;
}

int tisp_ccm_wdr_en(int en)
{
	ccm_wdr_en = en;
	ccm_select_wdr();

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
	ccm_select_wdr();
	memset(&ccm_real, 0, sizeof(ccm_real));
	memset(&ccm_ctrl, 0, sizeof(ccm_ctrl));
	ccm_real.ev = _ev >> 10;
	ccm_real.ct = _ct;
	ccm_real.sat = 256;
	ccm_real.force = 1;
	ccm_real.ct_thres = 100;
	ccm_real.ev_thres = 40;
	tiziano_ccm_params_refresh();
	memcpy(ccm_parameter, _ccm_d_parameter, sizeof(ccm_parameter));
	jz_isp_ccm();

	return 0;
}

void tisp_ccm_get_attr(struct tisp_matrix_attr *attr)
{
	memcpy(attr, &ccm_ctrl, sizeof(ccm_ctrl));
}

int tisp_ccm_set_attr(const struct tisp_matrix_attr *attr)
{
	int i;

	memcpy(&ccm_ctrl, attr, sizeof(ccm_ctrl));
	if (ccm_ctrl.manual == 1) {
		memcpy(tiziano_ccm_a_linear, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
		memcpy(tiziano_ccm_t_linear, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
		memcpy(tiziano_ccm_d_linear, ccm_ctrl.matrix, sizeof(ccm_ctrl.matrix));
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
		tiz_param_load(&ccm_module, TIZ_LOAD_MATRIX);
	}
	ccm_real.force = 1;

	return jz_isp_ccm();
}

int tisp_ccm_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&ccm_module, id, buf, size);
}

int tisp_ccm_param_array_set(int id, void *buf, int *size)
{
	if (tiz_param_set(&ccm_module, id, buf, size))
		return -1;

	ccm_real.force = 1;
	jz_isp_ccm();

	return 0;
}
