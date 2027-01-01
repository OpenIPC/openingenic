/*
 * Sharpening of the luma (y_sp).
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

#define SHARPEN_BASE	0x7000
#define SHARPEN_UPDATE	(SHARPEN_BASE + 0x90)

/* tuning parameters */
u32 y_sp_out_opt_array, y_sp_sl_exp_thres_array[9], y_sp_sl_exp_num_array[9],
	y_sp_std_cfg_array[2], y_sp_uu_min_stren_array[9], y_sp_uu_min_thres_array[9],
	y_sp_uu_thres_array[9], y_sp_mv_uu_thres_array[9], y_sp_mv_uu_stren_array[9],
	y_sp_uu_stren_array[9], y_sp_uu_par_cfg_array[4], y_sp_fl_std_thres_array[9],
	y_sp_mv_fl_std_thres_array[9], y_sp_fl_thres_array[9],
	y_sp_fl_min_thres_array[9], y_sp_mv_fl_thres_array[9],
	y_sp_mv_fl_min_thres_array[9], y_sp_fl_par_cfg_array[2],
	y_sp_v2_win5_thres_array[9], y_sp_v1_v2_coef_par_cfg_array[12],
	y_sp_w_b_ll_par_cfg_array[9], y_sp_uu_np_array[16], y_sp_w_wei_np_array[16],
	y_sp_b_wei_np_array[16], y_sp_w_sl_stren_0_array[9], y_sp_w_sl_stren_1_array[9],
	y_sp_w_sl_stren_2_array[9], y_sp_w_sl_stren_3_array[9],
	y_sp_b_sl_stren_0_array[9], y_sp_b_sl_stren_1_array[9],
	y_sp_b_sl_stren_2_array[9], y_sp_b_sl_stren_3_array[9], y_sp_uu_sl_0_array[9],
	y_sp_uu_sl_1_array[9], y_sp_uu_sl_2_array[9], y_sp_uu_sl_3_array[9],
	y_sp_fl_sl_0_array[9], y_sp_fl_sl_1_array[9], y_sp_fl_sl_2_array[9],
	y_sp_uu_thres_wdr_array[9], y_sp_w_sl_stren_0_wdr_array[9],
	y_sp_w_sl_stren_1_wdr_array[9], y_sp_w_sl_stren_2_wdr_array[9],
	y_sp_w_sl_stren_3_wdr_array[9], y_sp_b_sl_stren_0_wdr_array[9],
	y_sp_b_sl_stren_1_wdr_array[9], y_sp_b_sl_stren_2_wdr_array[9],
	y_sp_b_sl_stren_3_wdr_array[9], y_sp_fl_sl_3_array[9];

/* the interpolated ones at the current gain */
u32 y_sp_sl_exp_thres_intp, y_sp_sl_exp_num_intp, y_sp_uu_min_stren_intp,
	y_sp_uu_min_thres_intp, y_sp_uu_thres_intp, y_sp_mv_uu_thres_intp,
	y_sp_mv_uu_stren_intp, y_sp_uu_stren_intp, y_sp_fl_std_thres_intp,
	y_sp_mv_fl_std_thres_intp, y_sp_fl_thres_intp, y_sp_fl_min_thres_intp,
	y_sp_mv_fl_thres_intp, y_sp_mv_fl_min_thres_intp, y_sp_v2_win5_thres_intp,
	y_sp_w_sl_stren_0_intp, y_sp_w_sl_stren_1_intp, y_sp_w_sl_stren_2_intp,
	y_sp_w_sl_stren_3_intp, y_sp_b_sl_stren_0_intp, y_sp_b_sl_stren_1_intp,
	y_sp_b_sl_stren_2_intp, y_sp_b_sl_stren_3_intp, y_sp_uu_sl_0_array_intp,
	y_sp_uu_sl_1_array_intp, y_sp_uu_sl_2_array_intp, y_sp_uu_sl_3_array_intp,
	y_sp_fl_sl_0_array_intp, y_sp_fl_sl_1_array_intp, y_sp_fl_sl_2_array_intp,
	y_sp_fl_sl_3_array_intp;

/* the tables in use: normal or WDR */
u32 *y_sp_uu_thres_array_now = y_sp_uu_thres_array;
u32 *y_sp_w_sl_stren_0_array_now = y_sp_w_sl_stren_0_array;
u32 *y_sp_w_sl_stren_1_array_now = y_sp_w_sl_stren_1_array;
u32 *y_sp_w_sl_stren_2_array_now = y_sp_w_sl_stren_2_array;
u32 *y_sp_w_sl_stren_3_array_now = y_sp_w_sl_stren_3_array;
u32 *y_sp_b_sl_stren_0_array_now = y_sp_b_sl_stren_0_array;
u32 *y_sp_b_sl_stren_1_array_now = y_sp_b_sl_stren_1_array;
u32 *y_sp_b_sl_stren_2_array_now = y_sp_b_sl_stren_2_array;
u32 *y_sp_b_sl_stren_3_array_now = y_sp_b_sl_stren_3_array;

static u32 gain_old = TIZ_GAIN_NONE;
static int sharpen_wdr_en;

static const struct tiz_param sharpen_param[] = {
	TIZ_PARAM(y_sp_out_opt_array),
	TIZ_PARAM(y_sp_sl_exp_thres_array),
	TIZ_PARAM(y_sp_sl_exp_num_array),
	TIZ_PARAM(y_sp_std_cfg_array),
	TIZ_PARAM(y_sp_uu_min_stren_array),
	TIZ_PARAM(y_sp_uu_min_thres_array),
	TIZ_PARAM(y_sp_uu_thres_array),
	TIZ_PARAM(y_sp_mv_uu_thres_array),
	TIZ_PARAM(y_sp_mv_uu_stren_array),
	TIZ_PARAM(y_sp_uu_stren_array),
	TIZ_PARAM(y_sp_uu_par_cfg_array),
	TIZ_PARAM(y_sp_fl_std_thres_array),
	TIZ_PARAM(y_sp_mv_fl_std_thres_array),
	TIZ_PARAM(y_sp_fl_thres_array),
	TIZ_PARAM(y_sp_fl_min_thres_array),
	TIZ_PARAM(y_sp_mv_fl_thres_array),
	TIZ_PARAM(y_sp_mv_fl_min_thres_array),
	TIZ_PARAM(y_sp_fl_par_cfg_array),
	TIZ_PARAM(y_sp_v2_win5_thres_array),
	TIZ_PARAM(y_sp_v1_v2_coef_par_cfg_array),
	TIZ_PARAM(y_sp_w_b_ll_par_cfg_array),
	TIZ_PARAM(y_sp_uu_np_array),
	TIZ_PARAM(y_sp_w_wei_np_array),
	TIZ_PARAM(y_sp_b_wei_np_array),
	TIZ_PARAM(y_sp_w_sl_stren_0_array),
	TIZ_PARAM(y_sp_w_sl_stren_1_array),
	TIZ_PARAM(y_sp_w_sl_stren_2_array),
	TIZ_PARAM(y_sp_w_sl_stren_3_array),
	TIZ_PARAM(y_sp_b_sl_stren_0_array),
	TIZ_PARAM(y_sp_b_sl_stren_1_array),
	TIZ_PARAM(y_sp_b_sl_stren_2_array),
	TIZ_PARAM(y_sp_b_sl_stren_3_array),
	TIZ_PARAM(y_sp_uu_sl_0_array),
	TIZ_PARAM(y_sp_uu_sl_1_array),
	TIZ_PARAM(y_sp_uu_sl_2_array),
	TIZ_PARAM(y_sp_uu_sl_3_array),
	TIZ_PARAM(y_sp_fl_sl_0_array),
	TIZ_PARAM(y_sp_fl_sl_1_array),
	TIZ_PARAM(y_sp_fl_sl_2_array),
	TIZ_PARAM(y_sp_uu_thres_wdr_array),
	TIZ_PARAM(y_sp_w_sl_stren_0_wdr_array),
	TIZ_PARAM(y_sp_w_sl_stren_1_wdr_array),
	TIZ_PARAM(y_sp_w_sl_stren_2_wdr_array),
	TIZ_PARAM(y_sp_w_sl_stren_3_wdr_array),
	TIZ_PARAM(y_sp_b_sl_stren_0_wdr_array),
	TIZ_PARAM(y_sp_b_sl_stren_1_wdr_array),
	TIZ_PARAM(y_sp_b_sl_stren_2_wdr_array),
	TIZ_PARAM(y_sp_b_sl_stren_3_wdr_array),
	TIZ_PARAM(y_sp_fl_sl_3_array),
};

static const struct tiz_intp sharpen_intp[] = {
	TIZ_INTP(y_sp_sl_exp_thres),
	TIZ_INTP(y_sp_sl_exp_num),
	TIZ_INTP(y_sp_uu_min_stren),
	TIZ_INTP(y_sp_uu_min_thres),
	TIZ_INTP_WDR(y_sp_uu_thres),
	TIZ_INTP(y_sp_mv_uu_thres),
	TIZ_INTP(y_sp_mv_uu_stren),
	TIZ_INTP(y_sp_uu_stren),
	TIZ_INTP(y_sp_fl_std_thres),
	TIZ_INTP(y_sp_mv_fl_std_thres),
	TIZ_INTP(y_sp_fl_thres),
	TIZ_INTP(y_sp_fl_min_thres),
	TIZ_INTP(y_sp_mv_fl_thres),
	TIZ_INTP(y_sp_mv_fl_min_thres),
	TIZ_INTP(y_sp_v2_win5_thres),
	TIZ_INTP_WDR(y_sp_w_sl_stren_0),
	TIZ_INTP_WDR(y_sp_w_sl_stren_1),
	TIZ_INTP_WDR(y_sp_w_sl_stren_2),
	TIZ_INTP_WDR(y_sp_w_sl_stren_3),
	TIZ_INTP_WDR(y_sp_b_sl_stren_0),
	TIZ_INTP_WDR(y_sp_b_sl_stren_1),
	TIZ_INTP_WDR(y_sp_b_sl_stren_2),
	TIZ_INTP_WDR(y_sp_b_sl_stren_3),
	{ .table = y_sp_uu_sl_0_array, .out = &y_sp_uu_sl_0_array_intp },
	{ .table = y_sp_uu_sl_1_array, .out = &y_sp_uu_sl_1_array_intp },
	{ .table = y_sp_uu_sl_2_array, .out = &y_sp_uu_sl_2_array_intp },
	{ .table = y_sp_uu_sl_3_array, .out = &y_sp_uu_sl_3_array_intp },
	{ .table = y_sp_fl_sl_0_array, .out = &y_sp_fl_sl_0_array_intp },
	{ .table = y_sp_fl_sl_1_array, .out = &y_sp_fl_sl_1_array_intp },
	{ .table = y_sp_fl_sl_2_array, .out = &y_sp_fl_sl_2_array_intp },
	{ .table = y_sp_fl_sl_3_array, .out = &y_sp_fl_sl_3_array_intp },
};

static const struct tiz_module sharpen_module = {
	.name = "y sharpen",
	.first_id = TISP_ID_y_sp_out_opt_array,
	.offset = offsetof(struct tisp_tparams, cur.y_sp_out_opt_array),
	.param = sharpen_param,
	.param_num = ARRAY_SIZE(sharpen_param),
	.intp = sharpen_intp,
	.intp_num = ARRAY_SIZE(sharpen_intp),
};

int tisp_y_sp_sl_exp_cfg(void)
{
	system_reg_write(SHARPEN_BASE, y_sp_sl_exp_thres_intp |
			y_sp_sl_exp_num_intp << 16);

	return 0;
}

int tisp_y_sp_std_scope_cfg(void)
{
	system_reg_write(SHARPEN_BASE + 0x4, y_sp_std_cfg_array[1] |
			y_sp_std_cfg_array[0] << 16);

	return 0;
}

int tisp_y_sp_uu_cfg(void)
{
	system_reg_write(SHARPEN_BASE + 0x8, y_sp_uu_par_cfg_array[0] |
			y_sp_uu_par_cfg_array[1] << 8 | y_sp_uu_min_stren_intp << 16);
	system_reg_write(SHARPEN_BASE + 0xc, y_sp_uu_min_thres_intp |
			y_sp_uu_thres_intp << 8 | y_sp_uu_par_cfg_array[2] << 16 |
			y_sp_mv_uu_thres_intp << 24);
	system_reg_write(SHARPEN_BASE + 0x10, y_sp_mv_uu_stren_intp |
			y_sp_uu_stren_intp << 8 | y_sp_uu_par_cfg_array[3] << 24 |
			y_sp_out_opt_array << 28);

	return 0;
}

int tisp_y_sp_fl_thres_cfg(void)
{
	system_reg_write(SHARPEN_BASE + 0x14, y_sp_fl_std_thres_intp |
			y_sp_mv_fl_std_thres_intp << 8);
	system_reg_write(SHARPEN_BASE + 0x18, y_sp_fl_par_cfg_array[0] |
			y_sp_fl_thres_intp << 16 | y_sp_fl_min_thres_intp << 24);
	system_reg_write(SHARPEN_BASE + 0x1c, y_sp_fl_par_cfg_array[1] |
			y_sp_mv_fl_thres_intp << 16 | y_sp_mv_fl_min_thres_intp << 24);

	return 0;
}

int tisp_y_sp_v1_v2_coef_cfg(void)
{
	system_reg_write(SHARPEN_BASE + 0x20, y_sp_v1_v2_coef_par_cfg_array[0] |
			y_sp_v2_win5_thres_intp << 8 |
			y_sp_v1_v2_coef_par_cfg_array[1] << 16);
	system_reg_write(SHARPEN_BASE + 0x24, y_sp_v1_v2_coef_par_cfg_array[2] |
			y_sp_v1_v2_coef_par_cfg_array[3] << 4 |
			y_sp_v1_v2_coef_par_cfg_array[4] << 8 |
			y_sp_v1_v2_coef_par_cfg_array[5] << 12 |
			y_sp_v1_v2_coef_par_cfg_array[6] << 16 |
			y_sp_v1_v2_coef_par_cfg_array[7] << 20);
	system_reg_write(SHARPEN_BASE + 0x28, y_sp_v1_v2_coef_par_cfg_array[8] |
			y_sp_v1_v2_coef_par_cfg_array[9] << 8 |
			y_sp_v1_v2_coef_par_cfg_array[10] << 16 |
			y_sp_v1_v2_coef_par_cfg_array[11] << 24);

	return 0;
}

int tisp_y_sp_w_b_ll_cfg(void)
{
	system_reg_write(SHARPEN_BASE + 0x2c, y_sp_w_b_ll_par_cfg_array[0] |
			y_sp_w_b_ll_par_cfg_array[1] << 8 |
			y_sp_w_b_ll_par_cfg_array[2] << 16 |
			y_sp_w_b_ll_par_cfg_array[3] << 24);
	system_reg_write(SHARPEN_BASE + 0x30, y_sp_w_b_ll_par_cfg_array[4] |
			y_sp_w_b_ll_par_cfg_array[5] << 8 |
			y_sp_w_b_ll_par_cfg_array[6] << 16);
	system_reg_write(SHARPEN_BASE + 0x34, y_sp_w_b_ll_par_cfg_array[7] |
			y_sp_w_b_ll_par_cfg_array[8] << 16);

	return 0;
}

int tisp_y_sp_uu_w_b_wei_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(SHARPEN_BASE + 0x38 + i * 4, y_sp_uu_np_array[4 * i] |
				y_sp_uu_np_array[4 * i + 1] << 8 |
				y_sp_uu_np_array[4 * i + 2] << 16 |
				y_sp_uu_np_array[4 * i + 3] << 24);
	for (i = 0; i < 4; i++)
		system_reg_write(SHARPEN_BASE + 0x48 + i * 4,
				y_sp_w_wei_np_array[4 * i] |
				y_sp_w_wei_np_array[4 * i + 1] << 8 |
				y_sp_w_wei_np_array[4 * i + 2] << 16 |
				y_sp_w_wei_np_array[4 * i + 3] << 24);
	for (i = 0; i < 4; i++)
		system_reg_write(SHARPEN_BASE + 0x58 + i * 4,
				y_sp_b_wei_np_array[4 * i] |
				y_sp_b_wei_np_array[4 * i + 1] << 8 |
				y_sp_b_wei_np_array[4 * i + 2] << 16 |
				y_sp_b_wei_np_array[4 * i + 3] << 24);

	return 0;
}

int tisp_y_sp_w_b_sl_cfg(void)
{
	system_reg_write(SHARPEN_BASE + 0x68, y_sp_w_sl_stren_0_intp |
			y_sp_w_sl_stren_1_intp << 16);
	system_reg_write(SHARPEN_BASE + 0x6c, y_sp_w_sl_stren_2_intp |
			y_sp_w_sl_stren_3_intp << 16);
	system_reg_write(SHARPEN_BASE + 0x70, y_sp_b_sl_stren_0_intp |
			y_sp_b_sl_stren_1_intp << 16);
	system_reg_write(SHARPEN_BASE + 0x74, y_sp_b_sl_stren_2_intp |
			y_sp_b_sl_stren_3_intp << 16);

	return 0;
}

int tisp_y_sp_uu_fl_sl_cfg(void)
{
	system_reg_write(SHARPEN_BASE + 0x78, y_sp_uu_sl_0_array_intp |
			y_sp_uu_sl_1_array_intp << 8 | y_sp_uu_sl_2_array_intp << 16 |
			y_sp_uu_sl_3_array_intp << 24);
	system_reg_write(SHARPEN_BASE + 0x7c, y_sp_fl_sl_0_array_intp |
			y_sp_fl_sl_1_array_intp << 8 | y_sp_fl_sl_2_array_intp << 16 |
			y_sp_fl_sl_3_array_intp << 24);

	return 0;
}

int tisp_sharpen_intp(u32 gain)
{
	tiz_interpolate(&sharpen_module, gain);

	return 0;
}

int tisp_sharpen_all_reg_refresh(u32 gain)
{
	tisp_sharpen_intp(gain);
	tisp_y_sp_sl_exp_cfg();
	tisp_y_sp_std_scope_cfg();
	tisp_y_sp_uu_cfg();
	tisp_y_sp_fl_thres_cfg();
	tisp_y_sp_v1_v2_coef_cfg();
	tisp_y_sp_w_b_ll_cfg();
	tisp_y_sp_uu_w_b_wei_cfg();
	tisp_y_sp_w_b_sl_cfg();
	tisp_y_sp_uu_fl_sl_cfg();
	system_reg_write(SHARPEN_UPDATE, 1);

	return 0;
}

int tisp_sharpen_intp_reg_refresh(u32 gain)
{
	tisp_sharpen_intp(gain);
	tisp_y_sp_sl_exp_cfg();
	tisp_y_sp_uu_cfg();
	tisp_y_sp_fl_thres_cfg();
	tisp_y_sp_v1_v2_coef_cfg();
	tisp_y_sp_w_b_sl_cfg();

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_sharpen_par_refresh(u32 gain, u32 step, int update)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_sharpen_all_reg_refresh(gain);
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_sharpen_intp_reg_refresh(gain);
	}

	if (update == 1)
		system_reg_write(SHARPEN_UPDATE, 1);

	return 0;
}

int tisp_sharpen_refresh(u32 gain)
{
	tisp_sharpen_par_refresh(gain, 256, 1);

	return 0;
}

int tisp_sharpen_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&sharpen_module, id, buf, size);
}

int tisp_sharpen_param_array_set(int id, void *buf, int *size)
{
	if (tiz_param_set(&sharpen_module, id, buf, size))
		return -1;

	tisp_sharpen_all_reg_refresh(gain_old + TIZ_GAIN_STEP);

	return 0;
}

int tisp_sharpen_wdr_en(int en)
{
	sharpen_wdr_en = en;
	tiz_select_wdr(&sharpen_module, en);

	return 0;
}

int tiziano_sharpen_params_refresh(void)
{
	tiz_param_load(&sharpen_module, TIZ_LOAD_ALL);

	return 0;
}

int tiziano_sharpen_dn_params_refresh(void)
{
	tiziano_sharpen_params_refresh();
	tisp_sharpen_all_reg_refresh(gain_old);

	return 0;
}

int tiziano_sharpen_init(void)
{
	tiz_select_wdr(&sharpen_module, sharpen_wdr_en);
	gain_old = TIZ_GAIN_NONE;
	tiziano_sharpen_params_refresh();
	tisp_sharpen_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, 1);

	return 0;
}
