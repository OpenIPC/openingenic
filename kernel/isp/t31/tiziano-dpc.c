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
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define DPC_BASE	0x2800
#define DPC_UPDATE	(DPC_BASE + 0x98)

/* tuning parameters */
u32 ctr_md_np_array[16], ctr_std_np_array[16], dpc_s_con_par_array[5],
	dpc_d_m1_fthres_array[9], dpc_d_m1_dthres_array[9], dpc_d_m1_con_par_array[3],
	dpc_d_m2_level_array[9], dpc_d_m2_hthres_array[9], dpc_d_m2_lthres_array[9],
	dpc_d_m2_p0_d1_thres_array[9], dpc_d_m2_p1_d1_thres_array[9],
	dpc_d_m2_p2_d1_thres_array[9], dpc_d_m2_p3_d1_thres_array[9],
	dpc_d_m2_p0_d2_thres_array[9], dpc_d_m2_p1_d2_thres_array[9],
	dpc_d_m2_p2_d2_thres_array[9], dpc_d_m2_p3_d2_thres_array[9],
	dpc_d_m2_con_par_array[5], dpc_d_m3_fthres_array[9], dpc_d_m3_dthres_array[9],
	dpc_d_m3_con_par_array[4], dpc_d_cor_par_array[11], ctr_stren_array[9],
	ctr_md_thres_array[9], ctr_el_thres_array[9], ctr_eh_thres_array[9],
	dpc_d_m1_fthres_wdr_array[9], dpc_d_m1_dthres_wdr_array[9],
	dpc_d_m3_fthres_wdr_array[9], dpc_d_m3_dthres_wdr_array[9],
	ctr_con_par_array[7];

/* the interpolated ones at the current gain */
u32 dpc_d_m1_fthres_intp, dpc_d_m1_dthres_intp, dpc_d_m2_level_intp,
	dpc_d_m2_hthres_intp, dpc_d_m2_lthres_intp, dpc_d_m2_p0_d1_thres_intp,
	dpc_d_m2_p1_d1_thres_intp, dpc_d_m2_p2_d1_thres_intp, dpc_d_m2_p3_d1_thres_intp,
	dpc_d_m2_p0_d2_thres_intp, dpc_d_m2_p1_d2_thres_intp, dpc_d_m2_p2_d2_thres_intp,
	dpc_d_m2_p3_d2_thres_intp, dpc_d_m3_fthres_intp, dpc_d_m3_dthres_intp,
	ctr_stren_intp, ctr_md_thres_intp, ctr_el_thres_intp, ctr_eh_thres_intp;

/* the tables in use: normal or WDR */
u32 *dpc_d_m1_fthres_array_now = dpc_d_m1_fthres_array;
u32 *dpc_d_m1_dthres_array_now = dpc_d_m1_dthres_array;
u32 *dpc_d_m3_fthres_array_now = dpc_d_m3_fthres_array;
u32 *dpc_d_m3_dthres_array_now = dpc_d_m3_dthres_array;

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
	.name = "y sharpen",	/* as the messages always had it */
	.first_id = TISP_ID_ctr_md_np_array,
	.offset = offsetof(struct tisp_tparams, cur.ctr_md_np_array),
	.param = dpc_param,
	.param_num = ARRAY_SIZE(dpc_param),
	.intp = dpc_intp,
	.intp_num = ARRAY_SIZE(dpc_intp),
};

int tisp_ctr_md_np_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(DPC_BASE + 0x64 + i * 4, ctr_md_np_array[4 * i] |
				ctr_md_np_array[4 * i + 1] << 8 |
				ctr_md_np_array[4 * i + 2] << 16 |
				ctr_md_np_array[4 * i + 3] << 24);

	return 0;
}

int tisp_ctr_std_np_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(DPC_BASE + 0x74 + i * 4, ctr_std_np_array[4 * i] |
				ctr_std_np_array[4 * i + 1] << 8 |
				ctr_std_np_array[4 * i + 2] << 16 |
				ctr_std_np_array[4 * i + 3] << 24);

	return 0;
}

int tisp_dpc_s_par_cfg(void)
{
	system_reg_write(DPC_BASE, dpc_s_con_par_array[0] |
			dpc_s_con_par_array[2] << 8 | dpc_s_con_par_array[3] << 12 |
			dpc_s_con_par_array[4] << 16);

	return 0;
}

int tisp_dpc_d_m1_par_cfg(void)
{
	system_reg_write(DPC_BASE + 0x38, dpc_d_m1_fthres_intp |
			dpc_d_m1_dthres_intp << 16);
	system_reg_write(DPC_BASE + 0x1c,
			(dpc_d_m1_fthres_intp - dpc_d_m1_con_par_array[2]) |
			(dpc_d_m1_dthres_intp - dpc_d_m1_con_par_array[2]) << 16);

	return 0;
}

/* the thresholds of the second dynamic method, by pairs: upper half, lower half */
static const struct {
	u32 *high;
	u32 *low;
} dpc_d_m2_thres[] = {
	{ &dpc_d_m2_hthres_intp, &dpc_d_m2_lthres_intp },
	{ &dpc_d_m2_p1_d1_thres_intp, &dpc_d_m2_p0_d1_thres_intp },
	{ &dpc_d_m2_p3_d1_thres_intp, &dpc_d_m2_p2_d1_thres_intp },
	{ &dpc_d_m2_p1_d2_thres_intp, &dpc_d_m2_p0_d2_thres_intp },
	{ &dpc_d_m2_p3_d2_thres_intp, &dpc_d_m2_p2_d2_thres_intp },
};

int tisp_dpc_d_m2_par_cfg(void)
{
	/* each level adds a group of the detector's switches */
	u32 l1 = dpc_d_m2_level_intp >= 1;
	u32 l2 = dpc_d_m2_level_intp >= 2;
	u32 l3 = dpc_d_m2_level_intp >= 3;
	u32 l4 = dpc_d_m2_level_intp >= 4;
	u32 margin, high, low;
	int i;

	system_reg_write(DPC_BASE + 0xc,
			l1 | l2 << 1 | l3 << 2 | l4 << 3 | l2 << 4 | l3 << 5 | l4 << 6 |
			l3 << 8 | l4 << 9 | l4 << 12 |
			l1 << 16 | l2 << 17 | l3 << 18 | l4 << 19 | l2 << 20 | l3 << 21 |
			l4 << 22 | l3 << 24 | l4 << 25 | l4 << 28);

	for (i = 0; i < ARRAY_SIZE(dpc_d_m2_thres); i++) {
		high = *dpc_d_m2_thres[i].high;
		low = *dpc_d_m2_thres[i].low;
		margin = dpc_d_m2_con_par_array[4];
		system_reg_write(DPC_BASE + 0x3c + i * 4, low | high << 16);
		system_reg_write(DPC_BASE + 0x20 + i * 4,
				max_t(int, low - margin, 0) | max_t(int, high - margin, 0) << 16);
	}

	system_reg_write(DPC_BASE + 0x8, dpc_d_m1_con_par_array[0] |
			dpc_d_m2_con_par_array[0] << 8 | dpc_d_m3_con_par_array[0] << 16 |
			dpc_d_m2_con_par_array[1] << 24);
	system_reg_write(DPC_BASE + 0x18, dpc_d_m2_con_par_array[2] |
			dpc_d_m2_con_par_array[3] << 16);

	return 0;
}

int tisp_dpc_d_m3_par_cfg(void)
{
	system_reg_write(DPC_BASE + 0x50, dpc_d_m3_fthres_intp |
			dpc_d_m3_dthres_intp << 16);
	system_reg_write(DPC_BASE + 0x34,
			max_t(int, dpc_d_m3_fthres_intp - dpc_d_m3_con_par_array[3], 0) |
			max_t(int, dpc_d_m3_dthres_intp - dpc_d_m3_con_par_array[3], 0) << 16);
	system_reg_write(DPC_BASE + 0x14, dpc_d_m1_con_par_array[1] |
			dpc_d_m3_con_par_array[1] << 16 |
			dpc_d_m3_con_par_array[2] << 24);

	return 0;
}

int tisp_dpc_cor_par_cfg(void)
{
	system_reg_write(DPC_BASE + 0x10, dpc_d_cor_par_array[0] |
			dpc_d_cor_par_array[1] << 8 | dpc_d_cor_par_array[2] << 16 |
			dpc_d_cor_par_array[3] << 20 | dpc_d_cor_par_array[4] << 24);
	system_reg_write(DPC_BASE + 0x4, dpc_s_con_par_array[1] |
			dpc_d_cor_par_array[5] << 8 | dpc_d_cor_par_array[6] << 16 |
			dpc_d_cor_par_array[7] << 24);
	system_reg_write(DPC_BASE + 0x84, dpc_d_cor_par_array[8] |
			dpc_d_cor_par_array[9] << 12 | dpc_d_cor_par_array[10] << 24);

	return 0;
}

int tisp_ctr_par_cfg(void)
{
	system_reg_write(DPC_BASE + 0x54, ctr_con_par_array[0] | ctr_stren_intp << 16);
	system_reg_write(DPC_BASE + 0x58, ctr_con_par_array[1] |
			ctr_con_par_array[2] << 8 | ctr_md_thres_intp << 16);
	system_reg_write(DPC_BASE + 0x5c, ctr_con_par_array[4] |
			ctr_con_par_array[5] << 8 | ctr_con_par_array[6] << 16);
	system_reg_write(DPC_BASE + 0x60, ctr_el_thres_intp | ctr_eh_thres_intp << 16);

	return 0;
}

int tisp_dpc_intp(u32 gain)
{
	tiz_interpolate(&dpc_module, gain);

	return 0;
}

int tisp_dpc_all_reg_refresh(u32 gain)
{
	tisp_dpc_intp(gain);
	tisp_ctr_md_np_cfg();
	tisp_ctr_std_np_cfg();
	tisp_dpc_s_par_cfg();
	tisp_dpc_d_m1_par_cfg();
	tisp_dpc_d_m2_par_cfg();
	tisp_dpc_d_m3_par_cfg();
	tisp_dpc_cor_par_cfg();
	tisp_ctr_par_cfg();
	system_reg_write(DPC_UPDATE, 1);

	return 0;
}

int tisp_dpc_intp_reg_refresh(u32 gain)
{
	tisp_dpc_intp(gain);
	tisp_dpc_d_m1_par_cfg();
	tisp_dpc_d_m2_par_cfg();
	tisp_dpc_d_m3_par_cfg();
	tisp_ctr_par_cfg();

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_dpc_par_refresh(u32 gain, u32 step, int update)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_dpc_all_reg_refresh(gain);
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_dpc_intp_reg_refresh(gain);
	}

	if (update == 1)
		system_reg_write(DPC_UPDATE, 1);

	return 0;
}

int tisp_dpc_refresh(u32 gain)
{
	tisp_dpc_par_refresh(gain, 256, 1);

	return 0;
}

int tisp_dpc_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&dpc_module, id, buf, size);
}

int tisp_dpc_param_array_set(int id, void *buf, int *size)
{
	if (tiz_param_set(&dpc_module, id, buf, size))
		return -1;

	tisp_dpc_all_reg_refresh(gain_old + TIZ_GAIN_STEP);

	return 0;
}

int tisp_dpc_wdr_en(int en)
{
	dpc_wdr_en = en;
	tiz_select_wdr(&dpc_module, en);

	return 0;
}

/*
 * Strength of the correction, 128 is the tuned one.  A weaker one scales the
 * thresholds down (fthres not below 5) and moves dthres away from 1000; a
 * stronger one moves fthres to 1200 and dthres to 5.
 */
int tisp_s_dpc_str_internal(u32 ratio)
{
	const u32 *m1_fthres = tiz_param_tuned(&dpc_module, dpc_d_m1_fthres_array);
	const u32 *m3_fthres = tiz_param_tuned(&dpc_module, dpc_d_m3_fthres_array);
	const u32 *m1_dthres = tiz_param_tuned(&dpc_module, dpc_d_m1_dthres_array);
	const u32 *m3_dthres = tiz_param_tuned(&dpc_module, dpc_d_m3_dthres_array);
	int i;

	dpc_ratio = ratio;
	for (i = 0; i < TIZ_GAIN_POINTS; i++) {
		if (ratio <= TIZ_RATIO_UNITY) {
			dpc_d_m1_fthres_array[i] = max_t(u32, ratio * m1_fthres[i] >> 7, 5);
			dpc_d_m3_fthres_array[i] = max_t(u32, ratio * m3_fthres[i] >> 7, 5);
			dpc_d_m1_dthres_array[i] = ((m1_dthres[i] - 1000) * ratio + (1000 << 7)) >> 7;
			dpc_d_m3_dthres_array[i] = ((m3_dthres[i] - 1000) * ratio + (1000 << 7)) >> 7;
		} else {
			dpc_d_m1_fthres_array[i] = m1_fthres[i] +
				((1200 - m1_fthres[i]) * (ratio - 128) >> 7);
			dpc_d_m3_fthres_array[i] = m3_fthres[i] +
				((1200 - m3_fthres[i]) * (ratio - 128) >> 7);
			dpc_d_m1_dthres_array[i] = ((256 - ratio) * m1_dthres[i] + 5 * (ratio - 128)) >> 7;
			dpc_d_m3_dthres_array[i] = ((256 - ratio) * m3_dthres[i] + 5 * (ratio - 128)) >> 7;
		}
	}

	return tisp_dpc_all_reg_refresh(gain_old + TIZ_GAIN_STEP);
}

void tisp_g_dpc_str_internal(u32 *ratio)
{
	*ratio = dpc_ratio;
}

int tiziano_dpc_params_refresh(void)
{
	tiz_param_load(&dpc_module, TIZ_LOAD_ALL);
	if (dpc_ratio != TIZ_RATIO_UNITY)
		tisp_s_dpc_str_internal(dpc_ratio);

	return 0;
}

int tiziano_dpc_dn_params_refresh(void)
{
	gain_old += TIZ_GAIN_STEP;
	tiziano_dpc_params_refresh();
	tisp_dpc_all_reg_refresh(gain_old);

	return 0;
}

int tiziano_dpc_init(void)
{
	tiz_select_wdr(&dpc_module, dpc_wdr_en);
	gain_old = TIZ_GAIN_NONE;
	tiziano_dpc_params_refresh();
	tisp_dpc_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, 1);

	return 0;
}
