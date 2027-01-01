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
#include "tiziano-core.h"
#include "tiziano-filters.h"
#include "tiziano-table.h"

#define YDNS_BASE	0x7af0

/* tuning parameters, each sensor has its own */
u32 ydns_edge_out_array[TISP_SENSORS], ydns_mv_thres0_array[TISP_SENSORS][9],
	ydns_mv_thres1_array[TISP_SENSORS][9],
	ydns_mv_thres2_array[TISP_SENSORS][9],
	ydns_fus_level_array[TISP_SENSORS][9],
	ydns_fus_min_thres_array[TISP_SENSORS][9],
	ydns_fus_max_thres_array[TISP_SENSORS][9],
	ydns_fus_sswei_array[TISP_SENSORS][9],
	ydns_fus_sewei_array[TISP_SENSORS][9],
	ydns_fus_mswei_array[TISP_SENSORS][9],
	ydns_fus_mewei_array[TISP_SENSORS][9],
	ydns_fus_uvwei_array[TISP_SENSORS][9], ydns_edge_wei_array[TISP_SENSORS][9],
	ydns_edge_div_array[TISP_SENSORS][9],
	ydns_edge_thres_array[TISP_SENSORS][9];

/* the interpolated ones at the current gain */
u32 ydns_mv_thres0_intp[TISP_SENSORS], ydns_mv_thres1_intp[TISP_SENSORS],
	ydns_mv_thres2_intp[TISP_SENSORS], ydns_fus_level_intp[TISP_SENSORS],
	ydns_fus_min_thres_intp[TISP_SENSORS],
	ydns_fus_max_thres_intp[TISP_SENSORS], ydns_fus_sswei_intp[TISP_SENSORS],
	ydns_fus_sewei_intp[TISP_SENSORS], ydns_fus_mswei_intp[TISP_SENSORS],
	ydns_fus_mewei_intp[TISP_SENSORS], ydns_fus_uvwei_intp[TISP_SENSORS],
	ydns_edge_wei_intp[TISP_SENSORS], ydns_edge_div_intp[TISP_SENSORS],
	ydns_edge_thres_intp[TISP_SENSORS];

/* one for both sensors: the last gain that either of them had */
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
	.offset = offsetof(struct tisp_tuning, ydns_edge_out_array),
	.param = ydns_param,
	.param_num = ARRAY_SIZE(ydns_param),
	.intp = ydns_intp,
	.intp_num = ARRAY_SIZE(ydns_intp),
};

int tisp_ydns_param_cfg(u8 vi)
{
	system_reg_write(YDNS_BASE, ydns_mv_thres0_intp[vi] | ydns_mv_thres1_intp[vi] << 8 |
			ydns_mv_thres2_intp[vi] << 16);
	system_reg_write(YDNS_BASE + 0x4, ydns_fus_min_thres_intp[vi] |
			ydns_fus_max_thres_intp[vi] << 8 | ydns_fus_level_intp[vi] << 16);
	system_reg_write(YDNS_BASE + 0x8, ydns_fus_sswei_intp[vi] |
			ydns_fus_sewei_intp[vi] << 4 | ydns_fus_mswei_intp[vi] << 8 |
			ydns_fus_mewei_intp[vi] << 12 | ydns_fus_uvwei_intp[vi] << 16);
	system_reg_write(YDNS_BASE + 0xc, ydns_edge_wei_intp[vi] | ydns_edge_div_intp[vi] << 4 |
			ydns_edge_thres_intp[vi] << 8 | ydns_edge_out_array[vi] << 16);

	return 0;
}

int tisp_ydns_intp(u8 vi, u32 gain)
{
	tiz_interpolate(&ydns_module, vi, gain);

	return 0;
}

/* the registers again, for the other sensor's turn */
void tisp_ydns_all_reg_cfg(u8 vi)
{
	tisp_ydns_param_cfg(vi);
}

int tisp_ydns_all_reg_refresh(u8 vi, u32 gain)
{
	tisp_ydns_intp(vi, gain);
	tisp_ydns_param_cfg(vi);

	return 0;
}

int tisp_ydns_intp_reg_refresh(u8 vi, u32 gain)
{
	tisp_ydns_intp(vi, gain);
	tisp_ydns_param_cfg(vi);

	return 0;
}

/* new gain, 16.16: skipped while it stays close to the last one; step is not used */
int tisp_ydns_par_refresh(u8 vi, u32 gain, u32 step)
{
	if (ydns_gain_old == TIZ_GAIN_NONE || tiz_absdiff(gain, ydns_gain_old) >= 256) {
		ydns_gain_old = gain;
		tisp_ydns_intp_reg_refresh(vi, gain);
	}

	return 0;
}

int tisp_ydns_gain_update(u8 vi, u64 gain)
{
	tisp_ydns_par_refresh(vi, gain, 256);

	return 0;
}

int tisp_ydns_refresh(u8 vi, u32 gain)
{
	tisp_ydns_par_refresh(vi, gain, 256);

	return 0;
}

int tiziano_ydns_params_refresh(u8 vi)
{
	tiz_param_load(&ydns_module, vi, TIZ_LOAD_ALL);

	return 0;
}

int tiziano_ydns_dn_params_refresh(u8 vi)
{
	ydns_gain_old += TIZ_GAIN_STEP;
	tiziano_ydns_params_refresh(vi);
	tisp_ydns_intp_reg_refresh(vi, ydns_gain_old);

	return 0;
}

int tisp_ydns_init(u8 vi)
{
	ydns_gain_old = TIZ_GAIN_NONE;
	tiziano_ydns_params_refresh(vi);
	tisp_ydns_par_refresh(vi, TIZ_GAIN_1X, TIZ_GAIN_1X);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_ydns_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&ydns_module, vi, buf, size);
}

int tisp_ydns_param_array_set(u8 vi, void *buf)
{
	tiz_param_set(&ydns_module, vi, buf);
	tisp_ydns_intp_reg_refresh(vi, ydns_gain_old + TIZ_GAIN_STEP);

	return 0;
}
