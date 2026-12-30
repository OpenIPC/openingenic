/*
 * Sharpening.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/stddef.h>
#include "tiziano-filters.h"
#include "tiziano-math.h"
#include "tiziano-table.h"
#include "tiziano-tparams.h"

#define SHARPEN_BASE	0x1900
#define SHARPEN_UPDATE	SHARPEN_BASE
#define SHARPEN_CTRL	(SHARPEN_BASE + 0x18)
#define SHARPEN_CTRL_UU	0xfff00000	/* the uu part of SHARPEN_CTRL */

/* tuning parameters */
u32 sharpen_uu_np_array[16], sharpen_v1_sigma_np_array[16],
	sharpen_w_wei_np_array[16], sharpen_b_wei_np_array[16],
	sharpen_uu_thres_array[9], sharpen_uu_stren_array[9],
	sharpen_uu_par_array[3], sharpen_pixel_thres_array[9],
	sharpen_w_stren_array[9], sharpen_b_stren_array[9],
	sharpen_brig_thres_array[9], sharpen_dark_thres_array[9],
	sharpen_con_par_array[8];

/* the interpolated ones at the current gain */
u32 sharpen_uu_thres_intp, sharpen_uu_stren_intp, sharpen_pixel_thres_intp,
	sharpen_w_stren_intp, sharpen_b_stren_intp, sharpen_birg_thres_intp,
	sharpen_dark_thres_intp;

static u32 gain_old = TIZ_GAIN_NONE;

static const struct tiz_param sharpen_param[] = {
	TIZ_PARAM(sharpen_uu_np_array),
	TIZ_PARAM(sharpen_v1_sigma_np_array),
	TIZ_PARAM(sharpen_w_wei_np_array),
	TIZ_PARAM(sharpen_b_wei_np_array),
	TIZ_PARAM(sharpen_uu_thres_array),
	TIZ_PARAM(sharpen_uu_stren_array),
	TIZ_PARAM(sharpen_uu_par_array),
	TIZ_PARAM(sharpen_pixel_thres_array),
	TIZ_PARAM(sharpen_w_stren_array),
	TIZ_PARAM(sharpen_b_stren_array),
	TIZ_PARAM(sharpen_brig_thres_array),
	TIZ_PARAM(sharpen_dark_thres_array),
	TIZ_PARAM(sharpen_con_par_array),
};

static const struct tiz_intp sharpen_intp[] = {
	TIZ_INTP(sharpen_uu_thres),
	TIZ_INTP(sharpen_uu_stren),
	TIZ_INTP(sharpen_pixel_thres),
	TIZ_INTP(sharpen_w_stren),
	TIZ_INTP(sharpen_b_stren),
	{ .table = sharpen_brig_thres_array, .out = &sharpen_birg_thres_intp },
	TIZ_INTP(sharpen_dark_thres),
};

static const struct tiz_module sharpen_module = {
	.name = "sharpen",
	.first_id = TISP_ID_sharpen_uu_np_array,
	.offset = offsetof(struct tisp_tparams, cur.sharpen_uu_np_array),
	.param = sharpen_param,
	.param_num = ARRAY_SIZE(sharpen_param),
	.intp = sharpen_intp,
	.intp_num = ARRAY_SIZE(sharpen_intp),
};

int tisp_sharpen_uu_np_cfg(void)
{
	tiz_write_curve(SHARPEN_BASE + 0x1c, sharpen_uu_np_array, 16, 8, 1);

	return 0;
}

int tisp_sharpen_v1_sigma_np_cfg(void)
{
	const u32 *np = sharpen_v1_sigma_np_array;

	tiz_write_curve(SHARPEN_BASE + 0x2c, np, 12, 5, 1);
	/* the last four are not at the bottom of their register */
	system_reg_write(SHARPEN_BASE + 0x34, np[12] << 10 | np[13] << 15 |
			np[14] << 20 | np[15] << 25);

	return 0;
}

int tisp_sharpen_w_wei_np_cfg(void)
{
	tiz_write_curve(SHARPEN_BASE + 0x38, sharpen_w_wei_np_array, 16, 6, 1);

	return 0;
}

int tisp_sharpen_b_wei_np_cfg(void)
{
	tiz_write_curve(SHARPEN_BASE + 0x48, sharpen_b_wei_np_array, 16, 6, 1);

	return 0;
}

int tisp_sharpen_uu_par_cfg(void)
{
	const u32 *par = sharpen_uu_par_array;

	system_reg_write(SHARPEN_BASE + 0x4, sharpen_uu_stren_intp |
			sharpen_uu_thres_intp << 8 | par[1] << 16 | par[0] << 18);
	system_reg_write(SHARPEN_CTRL,
			(system_reg_read(SHARPEN_CTRL) & ~SHARPEN_CTRL_UU) |
			par[2] << 20);

	return 0;
}

int tisp_sharpen_con_par_cfg(void)
{
	const u32 *par = sharpen_con_par_array;

	system_reg_write(SHARPEN_BASE + 0x8, sharpen_pixel_thres_intp |
			par[1] << 8 | par[0] << 16 | (8 - par[0]) << 20);
	system_reg_write(SHARPEN_BASE + 0xc, sharpen_b_stren_intp |
			par[2] << 10 | sharpen_w_stren_intp << 16 | par[2] << 26);
	system_reg_write(SHARPEN_BASE + 0x10, par[7] | par[6] << 16);
	system_reg_write(SHARPEN_BASE + 0x14, sharpen_dark_thres_intp |
			sharpen_birg_thres_intp << 16);
	system_reg_write(SHARPEN_CTRL, (system_reg_read(SHARPEN_CTRL) & 0x3f00000) |
			par[5] | par[4] << 8 | par[3] << 16);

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
	tisp_sharpen_uu_np_cfg();
	tisp_sharpen_v1_sigma_np_cfg();
	tisp_sharpen_w_wei_np_cfg();
	tisp_sharpen_b_wei_np_cfg();
	tisp_sharpen_uu_par_cfg();
	tisp_sharpen_con_par_cfg();

	return 0;
}

int tisp_sharpen_intp_reg_refresh(u32 gain)
{
	tisp_sharpen_intp(gain);
	tisp_sharpen_uu_par_cfg();
	tisp_sharpen_con_par_cfg();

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
	tisp_sharpen_par_refresh(gain, 256, 0);

	return 0;
}

int tiziano_sharpen_params_refresh(void)
{
	tiz_param_load(&sharpen_module);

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
	gain_old = TIZ_GAIN_NONE;
	tiziano_sharpen_params_refresh();
	tisp_sharpen_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, 0);

	return 0;
}

int tisp_sharpen_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&sharpen_module, id, buf, size);
}

int tisp_sharpen_param_array_set(int id, void *buf, int *size)
{
	/* unlike elsewhere the last one is stored after the refresh */
	if (id == TISP_ID_sharpen_con_par_array)
		tisp_sharpen_all_reg_refresh(gain_old + TIZ_GAIN_STEP);

	return tiz_param_set(&sharpen_module, id, buf);
}
