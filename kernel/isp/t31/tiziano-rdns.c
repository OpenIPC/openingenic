/*
 * Noise reduction of the raw Bayer image (rdns).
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

#define RDNS_BASE	0x3000
#define RDNS_UPDATE	(RDNS_BASE + 0xac)

#define RDNS_ID_TEXT_BASE_THRES_WDR	1093

/* tuning parameters */
u32 rdns_out_opt_array, rdns_awb_gain_par_cfg_array[4], rdns_oe_num_array[9],
	rdns_opt_cfg_array[5], rdns_gray_stren_array[9], rdns_slope_par_cfg_array[2],
	rdns_gray_std_thres_array[9], rdns_text_base_thres_array[9],
	rdns_filter_sat_thres_array[9], rdns_oe_thres_array[9],
	rdns_flat_g_thres_array[9], rdns_text_g_thres_array[9],
	rdns_flat_rb_thres_array[9], rdns_text_rb_thres_array[9], rdns_gray_np_array[8],
	rdns_text_np_array[16], rdns_lum_np_array[16], rdns_std_np_array[16],
	rdns_mv_text_thres_array[9], rdns_text_base_thres_wdr_array[9],
	rdns_sl_par_cfg[2];

/* the interpolated ones at the current gain */
u32 rdns_oe_num_intp, rdns_gray_stren_intp, rdns_gray_std_thres_intp,
	rdns_text_base_thres_intp, rdns_filter_sat_thres_intp, rdns_oe_thres_intp,
	rdns_flat_g_thres_intp, rdns_text_g_thres_intp, rdns_flat_rb_thres_intp,
	rdns_text_rb_thres_intp, rdns_mv_text_thres_intp;

/* the tables in use: normal or WDR */
u32 *rdns_text_base_thres_array_now = rdns_text_base_thres_array;

static u32 rdns_gain_old = TIZ_GAIN_NONE;
static int rdns_wdr_en;

static const struct tiz_param rdns_param[] = {
	TIZ_PARAM(rdns_out_opt_array),
	TIZ_PARAM(rdns_awb_gain_par_cfg_array),
	TIZ_PARAM(rdns_oe_num_array),
	TIZ_PARAM(rdns_opt_cfg_array),
	TIZ_PARAM(rdns_gray_stren_array),
	TIZ_PARAM(rdns_slope_par_cfg_array),
	TIZ_PARAM(rdns_gray_std_thres_array),
	TIZ_PARAM(rdns_text_base_thres_array),
	TIZ_PARAM(rdns_filter_sat_thres_array),
	TIZ_PARAM(rdns_oe_thres_array),
	TIZ_PARAM(rdns_flat_g_thres_array),
	TIZ_PARAM(rdns_text_g_thres_array),
	TIZ_PARAM(rdns_flat_rb_thres_array),
	TIZ_PARAM(rdns_text_rb_thres_array),
	TIZ_PARAM(rdns_gray_np_array),
	TIZ_PARAM(rdns_text_np_array),
	TIZ_PARAM(rdns_lum_np_array),
	TIZ_PARAM(rdns_std_np_array),
	TIZ_PARAM(rdns_mv_text_thres_array),
	TIZ_PARAM(rdns_text_base_thres_wdr_array),
	TIZ_PARAM(rdns_sl_par_cfg),
};

static const struct tiz_intp rdns_intp[] = {
	TIZ_INTP(rdns_oe_num),
	TIZ_INTP(rdns_gray_stren),
	TIZ_INTP(rdns_gray_std_thres),
	TIZ_INTP_WDR(rdns_text_base_thres),
	TIZ_INTP(rdns_filter_sat_thres),
	TIZ_INTP(rdns_oe_thres),
	TIZ_INTP(rdns_flat_g_thres),
	TIZ_INTP(rdns_text_g_thres),
	TIZ_INTP(rdns_flat_rb_thres),
	TIZ_INTP(rdns_text_rb_thres),
	TIZ_INTP(rdns_mv_text_thres),
};

static const struct tiz_module rdns_module = {
	.name = "rdns",
	.first_id = TISP_ID_rdns_out_opt_array,
	.offset = offsetof(struct tisp_tparams, cur.rdns_out_opt_array),
	.param = rdns_param,
	.param_num = ARRAY_SIZE(rdns_param),
	.intp = rdns_intp,
	.intp_num = ARRAY_SIZE(rdns_intp),
};

int tisp_rdns_awb_gain_par_cfg(void)
{
	system_reg_write(RDNS_BASE, rdns_awb_gain_par_cfg_array[0] |
			rdns_awb_gain_par_cfg_array[1] << 16);
	system_reg_write(RDNS_BASE + 0x4, rdns_awb_gain_par_cfg_array[2] |
			rdns_awb_gain_par_cfg_array[3] << 16);

	return 0;
}

int tisp_rdns_opt_cfg(void)
{
	system_reg_write(RDNS_BASE + 0x8, rdns_opt_cfg_array[0] |
			rdns_opt_cfg_array[1] << 2 | rdns_opt_cfg_array[2] << 4 |
			rdns_opt_cfg_array[3] << 6 | rdns_opt_cfg_array[4] << 8 |
			rdns_oe_num_intp << 16);

	return 0;
}

int tisp_rdns_slope_cfg(void)
{
	system_reg_write(RDNS_BASE + 0xc, rdns_gray_stren_intp |
			rdns_out_opt_array << 16);
	system_reg_write(RDNS_BASE + 0x10, rdns_slope_par_cfg_array[0] |
			rdns_slope_par_cfg_array[1] << 16);

	return 0;
}

int tisp_rdns_thres_par_cfg(void)
{
	system_reg_write(RDNS_BASE + 0x14, rdns_gray_std_thres_intp);
	system_reg_write(RDNS_BASE + 0x18, rdns_text_base_thres_intp);
	system_reg_write(RDNS_BASE + 0x1c, rdns_filter_sat_thres_intp |
			rdns_oe_thres_intp << 16);
	system_reg_write(RDNS_BASE + 0x20, rdns_flat_g_thres_intp |
			rdns_text_g_thres_intp << 16);
	system_reg_write(RDNS_BASE + 0x24, rdns_flat_rb_thres_intp |
			rdns_text_rb_thres_intp << 16);

	return 0;
}

int tisp_rdns_gray_np_par_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(RDNS_BASE + 0x28 + i * 4, rdns_gray_np_array[2 * i] |
				rdns_gray_np_array[2 * i + 1] << 16);

	return 0;
}

int tisp_rdns_text_np_par_cfg(void)
{
	int i;

	for (i = 0; i < 8; i++)
		system_reg_write(RDNS_BASE + 0x38 + i * 4, rdns_text_np_array[2 * i] |
				rdns_text_np_array[2 * i + 1] << 16);

	return 0;
}

int tisp_rdns_lum_np_par_cfg(void)
{
	int i;

	for (i = 0; i < 8; i++)
		system_reg_write(RDNS_BASE + 0x58 + i * 4, rdns_lum_np_array[2 * i] |
				rdns_lum_np_array[2 * i + 1] << 16);

	return 0;
}

int tisp_rdns_std_np_par_cfg(void)
{
	int i;

	for (i = 0; i < 8; i++)
		system_reg_write(RDNS_BASE + 0x78 + i * 4, rdns_std_np_array[2 * i] |
				rdns_std_np_array[2 * i + 1] << 16);

	return 0;
}

int tisp_rdns_sl_par_cfg(void)
{
	system_reg_write(RDNS_BASE + 0xa8, rdns_sl_par_cfg[0] |
			rdns_sl_par_cfg[1] << 6 | rdns_mv_text_thres_intp << 16);

	return 0;
}

int tisp_rdns_intp(u32 gain)
{
	tiz_interpolate(&rdns_module, gain);

	return 0;
}

int tisp_rdns_all_reg_refresh(u32 gain)
{
	tisp_rdns_intp(gain);
	tisp_rdns_awb_gain_par_cfg();
	tisp_rdns_opt_cfg();
	tisp_rdns_slope_cfg();
	tisp_rdns_thres_par_cfg();
	tisp_rdns_gray_np_par_cfg();
	tisp_rdns_text_np_par_cfg();
	tisp_rdns_lum_np_par_cfg();
	tisp_rdns_std_np_par_cfg();
	tisp_rdns_sl_par_cfg();
	system_reg_write(RDNS_UPDATE, 1);

	return 0;
}

int tisp_rdns_intp_reg_refresh(u32 gain)
{
	tisp_rdns_intp(gain);
	tisp_rdns_opt_cfg();
	tisp_rdns_slope_cfg();
	tisp_rdns_thres_par_cfg();
	tisp_rdns_sl_par_cfg();

	return 0;
}

/* new gain, 16.16: skipped while it stays close to the last one; step is not used */
int tisp_rdns_par_refresh(u32 gain, u32 step, int update)
{
	if (rdns_gain_old == TIZ_GAIN_NONE) {
		rdns_gain_old = gain;
		tisp_rdns_all_reg_refresh(gain);
	} else if (tiz_absdiff(gain, rdns_gain_old) >= 256) {
		rdns_gain_old = gain;
		tisp_rdns_intp_reg_refresh(gain);
	}

	if (update == 1)
		system_reg_write(RDNS_UPDATE, 1);

	return 0;
}

int tisp_rdns_gain_update(u32 gain)
{
	tisp_rdns_par_refresh(gain, 256, 1);

	return 0;
}

int tisp_rdns_refresh(u32 gain)
{
	tisp_rdns_par_refresh(gain, 256, 1);

	return 0;
}

/* the white balance gains, and their inverses with 6 fraction bits */
int tisp_rdns_awb_gain_updata(u32 rgain, u32 bgain)
{
	u32 rinv, binv;

	rgain >>= 4;
	bgain >>= 4;
	system_reg_write(RDNS_BASE, rgain | bgain << 16);

	rinv = fix_point_div_32(6, 1, rgain);
	binv = fix_point_div_32(6, 1, bgain);
	system_reg_write(RDNS_BASE + 0x4, rinv | binv << 16);
	system_reg_write(RDNS_UPDATE, 1);

	return 0;
}

int tisp_rdns_wdr_en(int en)
{
	rdns_wdr_en = en;
	tiz_select_wdr(&rdns_module, en);

	return 0;
}

int tiziano_rdns_params_refresh(void)
{
	tiz_param_load(&rdns_module, TIZ_LOAD_ALL);

	return 0;
}

int tiziano_rdns_dn_params_refresh(void)
{
	tiziano_rdns_params_refresh();
	tisp_rdns_all_reg_refresh(rdns_gain_old);

	return 0;
}

int tiziano_rdns_init(void)
{
	tiz_select_wdr(&rdns_module, rdns_wdr_en);
	rdns_gain_old = TIZ_GAIN_NONE;
	tiziano_rdns_params_refresh();
	tisp_rdns_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, 1);

	return 0;
}

int tisp_rdns_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&rdns_module, id, buf, size);
}

int tisp_rdns_param_array_set(int id, void *buf, int *size)
{
	if (id == RDNS_ID_TEXT_BASE_THRES_WDR)	/* never taken over */
		*size = sizeof(rdns_text_base_thres_wdr_array);
	else if (tiz_param_set(&rdns_module, id, buf, size))
		return -1;

	tisp_rdns_all_reg_refresh(rdns_gain_old + TIZ_GAIN_STEP);

	return 0;
}
