/*
 * Noise reduction of the luma after the temporal filter (ydns).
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

#define YDNS_BASE	0x7af0

/* tuning parameters */
u32 ydns_edge_out_array, ydns_mv_thres0_array[9], ydns_mv_thres1_array[9],
	ydns_mv_thres2_array[9], ydns_fus_level_array[9], ydns_fus_min_thres_array[9],
	ydns_fus_max_thres_array[9], ydns_fus_sswei_array[9], ydns_fus_sewei_array[9],
	ydns_fus_mswei_array[9], ydns_fus_mewei_array[9], ydns_fus_uvwei_array[9],
	ydns_edge_wei_array[9], ydns_edge_div_array[9], ydns_edge_thres_array[9];

/* the interpolated ones at the current gain */
u32 ydns_mv_thres0_intp, ydns_mv_thres1_intp, ydns_mv_thres2_intp, ydns_fus_level_intp,
	ydns_fus_min_thres_intp, ydns_fus_max_thres_intp, ydns_fus_sswei_intp,
	ydns_fus_sewei_intp, ydns_fus_mswei_intp, ydns_fus_mewei_intp,
	ydns_fus_uvwei_intp, ydns_edge_wei_intp, ydns_edge_div_intp,
	ydns_edge_thres_intp;

static u32 ydns_gain_old = TIZ_GAIN_NONE;

static const struct tiz_param ydns_param[] = {
	TIZ_PARAM(ydns_edge_out_array),
	TIZ_PARAM(ydns_mv_thres0_array),
	TIZ_PARAM(ydns_mv_thres1_array),
	TIZ_PARAM(ydns_mv_thres2_array),
	TIZ_PARAM(ydns_fus_level_array),
	TIZ_PARAM(ydns_fus_min_thres_array),
	TIZ_PARAM(ydns_fus_max_thres_array),
	TIZ_PARAM(ydns_fus_sswei_array),
	TIZ_PARAM(ydns_fus_sewei_array),
	TIZ_PARAM(ydns_fus_mswei_array),
	TIZ_PARAM(ydns_fus_mewei_array),
	TIZ_PARAM(ydns_fus_uvwei_array),
	TIZ_PARAM(ydns_edge_wei_array),
	TIZ_PARAM(ydns_edge_div_array),
	TIZ_PARAM(ydns_edge_thres_array),
};

static const struct tiz_intp ydns_intp[] = {
	TIZ_INTP(ydns_mv_thres0),
	TIZ_INTP(ydns_mv_thres1),
	TIZ_INTP(ydns_mv_thres2),
	TIZ_INTP(ydns_fus_level),
	TIZ_INTP(ydns_fus_min_thres),
	TIZ_INTP(ydns_fus_max_thres),
	TIZ_INTP(ydns_fus_sswei),
	TIZ_INTP(ydns_fus_sewei),
	TIZ_INTP(ydns_fus_mswei),
	TIZ_INTP(ydns_fus_mewei),
	TIZ_INTP(ydns_fus_uvwei),
	TIZ_INTP(ydns_edge_wei),
	TIZ_INTP(ydns_edge_div),
	TIZ_INTP(ydns_edge_thres),
};

static const struct tiz_module ydns_module = {
	.name = "ydns",
	.first_id = TISP_ID_ydns_edge_out_array,
	.offset = offsetof(struct tisp_tparams, cur.ydns_edge_out_array),
	.param = ydns_param,
	.param_num = ARRAY_SIZE(ydns_param),
	.intp = ydns_intp,
	.intp_num = ARRAY_SIZE(ydns_intp),
};

int tisp_ydns_param_cfg(void)
{
	system_reg_write(YDNS_BASE, ydns_mv_thres0_intp | ydns_mv_thres1_intp << 8 |
			ydns_mv_thres2_intp << 16);
	system_reg_write(YDNS_BASE + 0x4, ydns_fus_min_thres_intp |
			ydns_fus_max_thres_intp << 8 | ydns_fus_level_intp << 16);
	system_reg_write(YDNS_BASE + 0x8, ydns_fus_sswei_intp |
			ydns_fus_sewei_intp << 4 | ydns_fus_mswei_intp << 8 |
			ydns_fus_mewei_intp << 12 | ydns_fus_uvwei_intp << 16);
	system_reg_write(YDNS_BASE + 0xc, ydns_edge_wei_intp | ydns_edge_div_intp << 4 |
			ydns_edge_thres_intp << 8 | ydns_edge_out_array << 16);

	return 0;
}

int tisp_ydns_intp(u32 gain)
{
	tiz_interpolate(&ydns_module, gain);

	return 0;
}

int tisp_ydns_all_reg_refresh(u32 gain)
{
	tisp_ydns_intp(gain);
	tisp_ydns_param_cfg();

	return 0;
}

int tisp_ydns_intp_reg_refresh(u32 gain)
{
	tisp_ydns_intp(gain);
	tisp_ydns_param_cfg();

	return 0;
}

/* new gain, 16.16: skipped while it stays close to the last one; step is not used */
int tisp_ydns_par_refresh(u32 gain, u32 step)
{
	if (ydns_gain_old == TIZ_GAIN_NONE || tiz_absdiff(gain, ydns_gain_old) >= 256) {
		ydns_gain_old = gain;
		tisp_ydns_intp_reg_refresh(gain);
	}

	return 0;
}

int tisp_ydns_gain_update(u32 gain)
{
	tisp_ydns_par_refresh(gain, 256);

	return 0;
}

int tisp_ydns_refresh(u32 gain)
{
	tisp_ydns_par_refresh(gain, 256);

	return 0;
}

int tiziano_ydns_params_refresh(void)
{
	tiz_param_load(&ydns_module, TIZ_LOAD_ALL);

	return 0;
}

int tiziano_ydns_dn_params_refresh(void)
{
	ydns_gain_old += TIZ_GAIN_STEP;
	tiziano_ydns_params_refresh();
	tisp_ydns_intp_reg_refresh(ydns_gain_old);

	return 0;
}

int tiziano_ydns_init(void)
{
	ydns_gain_old = TIZ_GAIN_NONE;
	tiziano_ydns_params_refresh();
	tisp_ydns_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X);

	return 0;
}

int tisp_ydns_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&ydns_module, id, buf, size);
}

int tisp_ydns_param_array_set(int id, void *buf, int *size)
{
	if (tiz_param_set(&ydns_module, id, buf, size))
		return -1;

	/* the last one: all of them are written in a row */
	if (id == ydns_module.first_id + ydns_module.param_num - 1)
		tisp_ydns_intp_reg_refresh(ydns_gain_old + TIZ_GAIN_STEP);

	return 0;
}
