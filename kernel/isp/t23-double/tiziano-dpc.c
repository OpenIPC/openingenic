/*
 * Dead pixel correction and crosstalk removal (dpc, ctr).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include "tiziano-core.h"
#include "tiziano-filters.h"
#include "tiziano-table.h"

#define DPC_BASE	0x2800
#define DPC_UPDATE	(DPC_BASE + 0x98)

/* tuning parameters, each sensor has its own */
u32 ctr_md_np_array[TISP_SENSORS][16], ctr_std_np_array[TISP_SENSORS][16],
	dpc_s_con_par_array[TISP_SENSORS][5],
	dpc_d_m1_fthres_array[TISP_SENSORS][9],
	dpc_d_m1_dthres_array[TISP_SENSORS][9],
	dpc_d_m1_con_par_array[TISP_SENSORS][3],
	dpc_d_m2_level_array[TISP_SENSORS][9],
	dpc_d_m2_hthres_array[TISP_SENSORS][9],
	dpc_d_m2_lthres_array[TISP_SENSORS][9],
	dpc_d_m2_p0_d1_thres_array[TISP_SENSORS][9],
	dpc_d_m2_p1_d1_thres_array[TISP_SENSORS][9],
	dpc_d_m2_p2_d1_thres_array[TISP_SENSORS][9],
	dpc_d_m2_p3_d1_thres_array[TISP_SENSORS][9],
	dpc_d_m2_p0_d2_thres_array[TISP_SENSORS][9],
	dpc_d_m2_p1_d2_thres_array[TISP_SENSORS][9],
	dpc_d_m2_p2_d2_thres_array[TISP_SENSORS][9],
	dpc_d_m2_p3_d2_thres_array[TISP_SENSORS][9],
	dpc_d_m2_con_par_array[TISP_SENSORS][5],
	dpc_d_m3_fthres_array[TISP_SENSORS][9],
	dpc_d_m3_dthres_array[TISP_SENSORS][9],
	dpc_d_m3_con_par_array[TISP_SENSORS][4],
	dpc_d_cor_par_array[TISP_SENSORS][11], ctr_stren_array[TISP_SENSORS][9],
	ctr_md_thres_array[TISP_SENSORS][9], ctr_el_thres_array[TISP_SENSORS][9],
	ctr_eh_thres_array[TISP_SENSORS][9],
	dpc_d_m1_fthres_wdr_array[TISP_SENSORS][9],
	dpc_d_m1_dthres_wdr_array[TISP_SENSORS][9],
	dpc_d_m3_fthres_wdr_array[TISP_SENSORS][9],
	dpc_d_m3_dthres_wdr_array[TISP_SENSORS][9],
	ctr_con_par_array[TISP_SENSORS][7];

/* the interpolated ones at the current gain */
u32 dpc_d_m1_fthres_intp[TISP_SENSORS], dpc_d_m1_dthres_intp[TISP_SENSORS],
	dpc_d_m2_level_intp[TISP_SENSORS], dpc_d_m2_hthres_intp[TISP_SENSORS],
	dpc_d_m2_lthres_intp[TISP_SENSORS], dpc_d_m2_p0_d1_thres_intp[TISP_SENSORS],
	dpc_d_m2_p1_d1_thres_intp[TISP_SENSORS],
	dpc_d_m2_p2_d1_thres_intp[TISP_SENSORS],
	dpc_d_m2_p3_d1_thres_intp[TISP_SENSORS],
	dpc_d_m2_p0_d2_thres_intp[TISP_SENSORS],
	dpc_d_m2_p1_d2_thres_intp[TISP_SENSORS],
	dpc_d_m2_p2_d2_thres_intp[TISP_SENSORS],
	dpc_d_m2_p3_d2_thres_intp[TISP_SENSORS], dpc_d_m3_fthres_intp[TISP_SENSORS],
	dpc_d_m3_dthres_intp[TISP_SENSORS], ctr_stren_intp[TISP_SENSORS],
	ctr_md_thres_intp[TISP_SENSORS], ctr_el_thres_intp[TISP_SENSORS],
	ctr_eh_thres_intp[TISP_SENSORS];

/* the tables in use: normal or WDR, per sensor */
u32 *dpc_d_m1_fthres_array_now[TISP_SENSORS] = {
	dpc_d_m1_fthres_array[0], dpc_d_m1_fthres_array[1]
};
u32 *dpc_d_m1_dthres_array_now[TISP_SENSORS] = {
	dpc_d_m1_dthres_array[0], dpc_d_m1_dthres_array[1]
};
u32 *dpc_d_m3_fthres_array_now[TISP_SENSORS] = {
	dpc_d_m3_fthres_array[0], dpc_d_m3_fthres_array[1]
};
u32 *dpc_d_m3_dthres_array_now[TISP_SENSORS] = {
	dpc_d_m3_dthres_array[0], dpc_d_m3_dthres_array[1]
};

/* one for both sensors: the last gain that either of them had */
static u32 gain_old = TIZ_GAIN_NONE;
static u32 dpc_ratio = TIZ_RATIO_UNITY;
static int dpc_wdr_en;

static const struct tiz_param dpc_param[] = {
	TIZ_PARAM(ctr_md_np_array),
	TIZ_PARAM(ctr_std_np_array),
	TIZ_PARAM(dpc_s_con_par_array),
	TIZ_PARAM(dpc_d_m1_fthres_array),
	TIZ_PARAM(dpc_d_m1_dthres_array),
	TIZ_PARAM(dpc_d_m1_con_par_array),
	TIZ_PARAM(dpc_d_m2_level_array),
	TIZ_PARAM(dpc_d_m2_hthres_array),
	TIZ_PARAM(dpc_d_m2_lthres_array),
	TIZ_PARAM(dpc_d_m2_p0_d1_thres_array),
	TIZ_PARAM(dpc_d_m2_p1_d1_thres_array),
	TIZ_PARAM(dpc_d_m2_p2_d1_thres_array),
	TIZ_PARAM(dpc_d_m2_p3_d1_thres_array),
	TIZ_PARAM(dpc_d_m2_p0_d2_thres_array),
	TIZ_PARAM(dpc_d_m2_p1_d2_thres_array),
	TIZ_PARAM(dpc_d_m2_p2_d2_thres_array),
	TIZ_PARAM(dpc_d_m2_p3_d2_thres_array),
	TIZ_PARAM(dpc_d_m2_con_par_array),
	TIZ_PARAM(dpc_d_m3_fthres_array),
	TIZ_PARAM(dpc_d_m3_dthres_array),
	TIZ_PARAM(dpc_d_m3_con_par_array),
	TIZ_PARAM(dpc_d_cor_par_array),
	TIZ_PARAM(ctr_stren_array),
	TIZ_PARAM(ctr_md_thres_array),
	TIZ_PARAM(ctr_el_thres_array),
	TIZ_PARAM(ctr_eh_thres_array),
	TIZ_PARAM(dpc_d_m1_fthres_wdr_array),
	TIZ_PARAM(dpc_d_m1_dthres_wdr_array),
	TIZ_PARAM(dpc_d_m3_fthres_wdr_array),
	TIZ_PARAM(dpc_d_m3_dthres_wdr_array),
	TIZ_PARAM(ctr_con_par_array),
};

static const struct tiz_intp dpc_intp[] = {
	TIZ_INTP_WDR(dpc_d_m1_fthres),
	TIZ_INTP_WDR(dpc_d_m1_dthres),
	TIZ_INTP(dpc_d_m2_level),
	TIZ_INTP(dpc_d_m2_hthres),
	TIZ_INTP(dpc_d_m2_lthres),
	TIZ_INTP(dpc_d_m2_p0_d1_thres),
	TIZ_INTP(dpc_d_m2_p1_d1_thres),
	TIZ_INTP(dpc_d_m2_p2_d1_thres),
	TIZ_INTP(dpc_d_m2_p3_d1_thres),
	TIZ_INTP(dpc_d_m2_p0_d2_thres),
	TIZ_INTP(dpc_d_m2_p1_d2_thres),
	TIZ_INTP(dpc_d_m2_p2_d2_thres),
	TIZ_INTP(dpc_d_m2_p3_d2_thres),
	TIZ_INTP_WDR(dpc_d_m3_fthres),
	TIZ_INTP_WDR(dpc_d_m3_dthres),
	TIZ_INTP(ctr_stren),
	TIZ_INTP(ctr_md_thres),
	TIZ_INTP(ctr_el_thres),
	TIZ_INTP(ctr_eh_thres),
};

static const struct tiz_module dpc_module = {
	.offset = offsetof(struct tisp_tuning, ctr_md_np_array),
	.param = dpc_param,
	.param_num = ARRAY_SIZE(dpc_param),
	.intp = dpc_intp,
	.intp_num = ARRAY_SIZE(dpc_intp),
};

int tisp_ctr_md_np_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(DPC_BASE + 0x64 + i * 4, ctr_md_np_array[vi][4 * i] |
				ctr_md_np_array[vi][4 * i + 1] << 8 |
				ctr_md_np_array[vi][4 * i + 2] << 16 |
				ctr_md_np_array[vi][4 * i + 3] << 24);

	return 0;
}

int tisp_ctr_std_np_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(DPC_BASE + 0x74 + i * 4, ctr_std_np_array[vi][4 * i] |
				ctr_std_np_array[vi][4 * i + 1] << 8 |
				ctr_std_np_array[vi][4 * i + 2] << 16 |
				ctr_std_np_array[vi][4 * i + 3] << 24);

	return 0;
}

int tisp_dpc_s_par_cfg(u8 vi)
{
	system_reg_write(DPC_BASE, dpc_s_con_par_array[vi][0] |
			dpc_s_con_par_array[vi][2] << 8 | dpc_s_con_par_array[vi][3] << 12 |
			dpc_s_con_par_array[vi][4] << 16);

	return 0;
}

int tisp_dpc_d_m1_par_cfg(u8 vi)
{
	system_reg_write(DPC_BASE + 0x38, dpc_d_m1_fthres_intp[vi] |
			dpc_d_m1_dthres_intp[vi] << 16);
	system_reg_write(DPC_BASE + 0x1c,
			(dpc_d_m1_fthres_intp[vi] - dpc_d_m1_con_par_array[vi][2]) |
			(dpc_d_m1_dthres_intp[vi] - dpc_d_m1_con_par_array[vi][2]) << 16);

	return 0;
}

/* the thresholds of the second dynamic method, by pairs: upper half, lower half */
static const struct {
	u32 *high;
	u32 *low;
} dpc_d_m2_thres[] = {
	{ dpc_d_m2_hthres_intp, dpc_d_m2_lthres_intp },
	{ dpc_d_m2_p1_d1_thres_intp, dpc_d_m2_p0_d1_thres_intp },
	{ dpc_d_m2_p3_d1_thres_intp, dpc_d_m2_p2_d1_thres_intp },
	{ dpc_d_m2_p1_d2_thres_intp, dpc_d_m2_p0_d2_thres_intp },
	{ dpc_d_m2_p3_d2_thres_intp, dpc_d_m2_p2_d2_thres_intp },
};

int tisp_dpc_d_m2_par_cfg(u8 vi)
{
	/* each level adds a group of the detector's switches */
	u32 l1 = dpc_d_m2_level_intp[vi] >= 1;
	u32 l2 = dpc_d_m2_level_intp[vi] >= 2;
	u32 l3 = dpc_d_m2_level_intp[vi] >= 3;
	u32 l4 = dpc_d_m2_level_intp[vi] >= 4;
	u32 margin, high, low;
	int i;

	system_reg_write(DPC_BASE + 0xc,
			l1 | l2 << 1 | l3 << 2 | l4 << 3 | l2 << 4 | l3 << 5 | l4 << 6 |
			l3 << 8 | l4 << 9 | l4 << 12 |
			l1 << 16 | l2 << 17 | l3 << 18 | l4 << 19 | l2 << 20 | l3 << 21 |
			l4 << 22 | l3 << 24 | l4 << 25 | l4 << 28);

	for (i = 0; i < ARRAY_SIZE(dpc_d_m2_thres); i++) {
		high = dpc_d_m2_thres[i].high[vi];
		low = dpc_d_m2_thres[i].low[vi];
		margin = dpc_d_m2_con_par_array[vi][4];
		system_reg_write(DPC_BASE + 0x3c + i * 4, low | high << 16);
		system_reg_write(DPC_BASE + 0x20 + i * 4,
				max_t(int, low - margin, 0) | max_t(int, high - margin, 0) << 16);
	}

	system_reg_write(DPC_BASE + 0x8, dpc_d_m1_con_par_array[vi][0] |
			dpc_d_m2_con_par_array[vi][0] << 8 | dpc_d_m3_con_par_array[vi][0] << 16 |
			dpc_d_m2_con_par_array[vi][1] << 24);
	system_reg_write(DPC_BASE + 0x18, dpc_d_m2_con_par_array[vi][2] |
			dpc_d_m2_con_par_array[vi][3] << 16);

	return 0;
}

int tisp_dpc_d_m3_par_cfg(u8 vi)
{
	system_reg_write(DPC_BASE + 0x50, dpc_d_m3_fthres_intp[vi] |
			dpc_d_m3_dthres_intp[vi] << 16);
	system_reg_write(DPC_BASE + 0x34,
			max_t(int, dpc_d_m3_fthres_intp[vi] - dpc_d_m3_con_par_array[vi][3], 0) |
			max_t(int, dpc_d_m3_dthres_intp[vi] - dpc_d_m3_con_par_array[vi][3],
				      0) << 16);
	system_reg_write(DPC_BASE + 0x14, dpc_d_m1_con_par_array[vi][1] |
			dpc_d_m3_con_par_array[vi][1] << 16 |
			dpc_d_m3_con_par_array[vi][2] << 24);

	return 0;
}

int tisp_dpc_cor_par_cfg(u8 vi)
{
	system_reg_write(DPC_BASE + 0x10, dpc_d_cor_par_array[vi][0] |
			dpc_d_cor_par_array[vi][1] << 8 | dpc_d_cor_par_array[vi][2] << 16 |
			dpc_d_cor_par_array[vi][3] << 20 | dpc_d_cor_par_array[vi][4] << 24);
	system_reg_write(DPC_BASE + 0x4, dpc_s_con_par_array[vi][1] |
			dpc_d_cor_par_array[vi][5] << 8 | dpc_d_cor_par_array[vi][6] << 16 |
			dpc_d_cor_par_array[vi][7] << 24);
	system_reg_write(DPC_BASE + 0x84, dpc_d_cor_par_array[vi][8] |
			dpc_d_cor_par_array[vi][9] << 12 | dpc_d_cor_par_array[vi][10] << 24);

	return 0;
}

int tisp_ctr_par_cfg(u8 vi)
{
	system_reg_write(DPC_BASE + 0x54, ctr_con_par_array[vi][0] | ctr_stren_intp[vi] << 16);
	system_reg_write(DPC_BASE + 0x58, ctr_con_par_array[vi][1] |
			ctr_con_par_array[vi][2] << 8 | ctr_md_thres_intp[vi] << 16);
	system_reg_write(DPC_BASE + 0x5c, ctr_con_par_array[vi][4] |
			ctr_con_par_array[vi][5] << 8 | ctr_con_par_array[vi][6] << 16);
	system_reg_write(DPC_BASE + 0x60, ctr_el_thres_intp[vi] | ctr_eh_thres_intp[vi] << 16);

	return 0;
}

int tisp_dpc_intp(u8 vi, u32 gain)
{
	tiz_interpolate(&dpc_module, vi, gain);

	return 0;
}

int tisp_dpc_all_reg_refresh(u8 vi, u32 gain)
{
	tisp_dpc_intp(vi, gain);
	tisp_ctr_md_np_cfg(vi);
	tisp_ctr_std_np_cfg(vi);
	tisp_dpc_s_par_cfg(vi);
	tisp_dpc_d_m1_par_cfg(vi);
	tisp_dpc_d_m2_par_cfg(vi);
	tisp_dpc_d_m3_par_cfg(vi);
	tisp_dpc_cor_par_cfg(vi);
	tisp_ctr_par_cfg(vi);
	system_reg_write(DPC_UPDATE, 1);

	return 0;
}

/* the values that follow the gain again, for the other sensor's turn */
void tisp_dpc_all_reg_cfg(u8 vi)
{
	tisp_dpc_d_m1_par_cfg(vi);
	tisp_dpc_d_m2_par_cfg(vi);
	tisp_dpc_d_m3_par_cfg(vi);
	tisp_ctr_par_cfg(vi);
}

int tisp_dpc_intp_reg_refresh(u8 vi, u32 gain)
{
	tisp_dpc_intp(vi, gain);
	tisp_dpc_d_m1_par_cfg(vi);
	tisp_dpc_d_m2_par_cfg(vi);
	tisp_dpc_d_m3_par_cfg(vi);
	tisp_ctr_par_cfg(vi);

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_dpc_par_refresh(u8 vi, u32 gain, u32 step, int update)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_dpc_all_reg_refresh(vi, gain);
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_dpc_intp_reg_refresh(vi, gain);
	}

	if (update == 1)
		system_reg_write(DPC_UPDATE, 1);

	return 0;
}

int tisp_dpc_refresh(u8 vi, u32 gain)
{
	tisp_dpc_par_refresh(vi, gain, 256, 1);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_dpc_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&dpc_module, vi, buf, size);
}

/*
 * Unlike the other modules' this one always changes the first sensor's
 * parameters, whatever vi is; only the registers follow vi.
 */
int tisp_dpc_param_array_set(u8 vi, void *buf)
{
	tiz_param_set(&dpc_module, 0, buf);
	tisp_dpc_all_reg_refresh(vi, gain_old + TIZ_GAIN_STEP);

	return 0;
}

int tisp_dpc_wdr_en(u8 vi, int en)
{
	dpc_wdr_en = en;
	tiz_select_wdr(&dpc_module, vi, en);

	return 0;
}

/*
 * Strength of the correction, 128 is the tuned one.  A weaker one scales the
 * thresholds down (fthres not below 5) and moves dthres away from 1000; a
 * stronger one moves fthres to 1200 and dthres to 5.
 */
int tisp_s_dpc_str_internal(u8 vi, u32 ratio)
{
	const u32 *m1_fthres, *m3_fthres, *m1_dthres, *m3_dthres;
	int i;

	dpc_ratio = ratio;
	if (!tisp_is_started(vi))	/* tisp_dpc_init() applies it: was not checked */
		return 0;
	m1_fthres = tiz_param_tuned(&dpc_module, vi, dpc_d_m1_fthres_array);
	m3_fthres = tiz_param_tuned(&dpc_module, vi, dpc_d_m3_fthres_array);
	m1_dthres = tiz_param_tuned(&dpc_module, vi, dpc_d_m1_dthres_array);
	m3_dthres = tiz_param_tuned(&dpc_module, vi, dpc_d_m3_dthres_array);
	for (i = 0; i < TIZ_GAIN_POINTS; i++) {
		if (ratio <= TIZ_RATIO_UNITY) {
			dpc_d_m1_fthres_array[vi][i] = max_t(u32, ratio * m1_fthres[i] >> 7, 5);
			dpc_d_m3_fthres_array[vi][i] = max_t(u32, ratio * m3_fthres[i] >> 7, 5);
			dpc_d_m1_dthres_array[vi][i] =
				((m1_dthres[i] - 1000) * ratio + (1000 << 7)) >> 7;
			dpc_d_m3_dthres_array[vi][i] =
				((m3_dthres[i] - 1000) * ratio + (1000 << 7)) >> 7;
		} else {
			dpc_d_m1_fthres_array[vi][i] = m1_fthres[i] +
				((1200 - m1_fthres[i]) * (ratio - 128) >> 7);
			dpc_d_m3_fthres_array[vi][i] = m3_fthres[i] +
				((1200 - m3_fthres[i]) * (ratio - 128) >> 7);
			dpc_d_m1_dthres_array[vi][i] =
				((256 - ratio) * m1_dthres[i] + 5 * (ratio - 128)) >> 7;
			dpc_d_m3_dthres_array[vi][i] =
				((256 - ratio) * m3_dthres[i] + 5 * (ratio - 128)) >> 7;
		}
	}

	return tisp_dpc_all_reg_refresh(vi, gain_old + TIZ_GAIN_STEP);
}

void tisp_g_dpc_str_internal(u8 vi, u32 *ratio)
{
	*ratio = dpc_ratio;
}

int tiziano_dpc_params_refresh(u8 vi)
{
	tiz_param_load(&dpc_module, vi, TIZ_LOAD_ALL);
	if (dpc_ratio != TIZ_RATIO_UNITY)
		tisp_s_dpc_str_internal(vi, dpc_ratio);

	return 0;
}

int tiziano_dpc_dn_params_refresh(u8 vi)
{
	gain_old += TIZ_GAIN_STEP;
	tiziano_dpc_params_refresh(vi);
	tisp_dpc_all_reg_refresh(vi, gain_old);

	return 0;
}

int tisp_dpc_init(u8 vi)
{
	tiz_select_wdr(&dpc_module, vi, dpc_wdr_en);
	gain_old = TIZ_GAIN_NONE;
	tiziano_dpc_params_refresh(vi);
	tisp_dpc_par_refresh(vi, TIZ_GAIN_1X, TIZ_GAIN_1X, 1);

	return 0;
}
