/*
 * Spatial noise reduction of luma and chroma (sdns).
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

#define SDNS_BASE	0x2000
#define SDNS_CTRL	(SDNS_BASE + 0x4)
#define SDNS_CTRL_LOAD	0x11	/* the registers take effect */

/* tuning parameters */
u32 sdns_top_func_array[2], sdns_y_dtl_thres_array[9],
	sdns_y_fus_slope_array[9], sdns_y_lum_divop_array[9],
	sdns_y_dtl_segop_array[9], sdns_y_fus_segop_array[9],
	sdns_y_lum_segop_array[9], sdns_y_dsp_segop_array[9],
	sdns_y_bsp_segop_array[9], sdns_y_dtl_stren_array[9],
	sdns_y_fus_stren_array[9], sdns_y_lum_stren_array[9],
	sdns_y_dsp_stren_array[9], sdns_y_bsp_stren_array[9],
	sdns_y_dtl_npv_0_array[9], sdns_y_dtl_npv_1_array[9],
	sdns_y_dtl_npv_2_array[9], sdns_y_dtl_npv_3_array[9],
	sdns_y_dtl_npv_4_array[9], sdns_y_fus_npv_array[16],
	sdns_y_lum_npv_array[16], sdns_y_dsp_npv_array[16],
	sdns_y_bsp_npv_array[16], sdns_y_bil_stren_array[9],
	sdns_y_bil_npv_array[15], sdns_c_bas_wei_array[9],
	sdns_c_fus_mod_array[9], sdns_c_flu_cal_array[9],
	sdns_c_flu_stren_array[9], sdns_c_flu_npv_array[16];

/* the interpolated ones at the current gain */
u32 sdns_y_dtl_thres_intp, sdns_y_fus_slope_intp, sdns_y_lum_divop_intp,
	sdns_y_dtl_segop_intp, sdns_y_fus_segop_intp, sdns_y_lum_segop_intp,
	sdns_y_dsp_segop_intp, sdns_y_bsp_segop_intp, sdns_y_dtl_stren_intp,
	sdns_y_fus_stren_intp, sdns_y_lum_stren_intp, sdns_y_dsp_stren_intp,
	sdns_y_bsp_stren_intp, sdns_y_bil_stren_intp, sdns_y_dtl_npv_0_intp,
	sdns_y_dtl_npv_1_intp, sdns_y_dtl_npv_2_intp, sdns_y_dtl_npv_3_intp,
	sdns_y_dtl_npv_4_intp, sdns_c_bas_wei_intp, sdns_c_fus_mod_intp,
	sdns_c_flu_cal_intp, sdns_c_flu_stren_intp;

static u32 gain_old = TIZ_GAIN_NONE;

static const struct tiz_param sdns_param[] = {
	TIZ_PARAM(sdns_top_func_array),
	TIZ_PARAM(sdns_y_dtl_thres_array),
	TIZ_PARAM(sdns_y_fus_slope_array),
	TIZ_PARAM(sdns_y_lum_divop_array),
	TIZ_PARAM(sdns_y_dtl_segop_array),
	TIZ_PARAM(sdns_y_fus_segop_array),
	TIZ_PARAM(sdns_y_lum_segop_array),
	TIZ_PARAM(sdns_y_dsp_segop_array),
	TIZ_PARAM(sdns_y_bsp_segop_array),
	TIZ_PARAM(sdns_y_dtl_stren_array),
	TIZ_PARAM(sdns_y_fus_stren_array),
	TIZ_PARAM(sdns_y_lum_stren_array),
	TIZ_PARAM(sdns_y_dsp_stren_array),
	TIZ_PARAM(sdns_y_bsp_stren_array),
	TIZ_PARAM(sdns_y_dtl_npv_0_array),
	TIZ_PARAM(sdns_y_dtl_npv_1_array),
	TIZ_PARAM(sdns_y_dtl_npv_2_array),
	TIZ_PARAM(sdns_y_dtl_npv_3_array),
	TIZ_PARAM(sdns_y_dtl_npv_4_array),
	TIZ_PARAM(sdns_y_fus_npv_array),
	TIZ_PARAM(sdns_y_lum_npv_array),
	TIZ_PARAM(sdns_y_dsp_npv_array),
	TIZ_PARAM(sdns_y_bsp_npv_array),
	TIZ_PARAM(sdns_y_bil_stren_array),
	TIZ_PARAM(sdns_y_bil_npv_array),
	TIZ_PARAM(sdns_c_bas_wei_array),
	TIZ_PARAM(sdns_c_fus_mod_array),
	TIZ_PARAM(sdns_c_flu_cal_array),
	TIZ_PARAM(sdns_c_flu_stren_array),
	TIZ_PARAM_APPLY(sdns_c_flu_npv_array),
};

static const struct tiz_intp sdns_intp[] = {
	TIZ_INTP(sdns_y_dtl_thres),
	TIZ_INTP(sdns_y_fus_slope),
	TIZ_INTP(sdns_y_lum_divop),
	TIZ_INTP(sdns_y_dtl_segop),
	TIZ_INTP(sdns_y_fus_segop),
	TIZ_INTP(sdns_y_lum_segop),
	TIZ_INTP(sdns_y_dsp_segop),
	TIZ_INTP(sdns_y_bsp_segop),
	TIZ_INTP(sdns_y_dtl_stren),
	TIZ_INTP(sdns_y_fus_stren),
	TIZ_INTP(sdns_y_lum_stren),
	TIZ_INTP(sdns_y_dsp_stren),
	TIZ_INTP(sdns_y_bsp_stren),
	TIZ_INTP(sdns_y_bil_stren),
	TIZ_INTP(sdns_y_dtl_npv_0),
	TIZ_INTP(sdns_y_dtl_npv_1),
	TIZ_INTP(sdns_y_dtl_npv_2),
	TIZ_INTP(sdns_y_dtl_npv_3),
	TIZ_INTP(sdns_y_dtl_npv_4),
	TIZ_INTP(sdns_c_bas_wei),
	TIZ_INTP(sdns_c_fus_mod),
	TIZ_INTP(sdns_c_flu_cal),
	TIZ_INTP(sdns_c_flu_stren),
};

static const struct tiz_module sdns_module = {
	.name = "sdns",
	.first_id = TISP_ID_sdns_top_func_array,
	.offset = offsetof(struct tisp_tparams, cur.sdns_top_func_array),
	.param = sdns_param,
	.param_num = ARRAY_SIZE(sdns_param),
	.intp = sdns_intp,
	.intp_num = ARRAY_SIZE(sdns_intp),
};

int tisp_sdns_top_func_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x10, sdns_top_func_array[0]);
	system_reg_write(SDNS_BASE + 0x80, sdns_top_func_array[1]);

	return 0;
}

int tisp_sdns_y_param_cfg(void)
{
	u32 last;

	system_reg_write(SDNS_BASE + 0x14, sdns_y_lum_divop_intp |
			sdns_y_dtl_thres_intp << 8 |
			sdns_y_fus_slope_intp << 16);
	system_reg_write(SDNS_BASE + 0x18, sdns_y_fus_segop_intp |
			sdns_y_dtl_segop_intp << 8 |
			sdns_y_lum_segop_intp << 16 |
			sdns_y_bsp_segop_intp << 24 |
			sdns_y_dsp_segop_intp << 28);
	/* the first four points of the curve, and the last one for the other 12 */
	system_reg_write(SDNS_BASE + 0x2c,
			sdns_y_dtl_stren_intp * sdns_y_dtl_npv_0_intp |
			(sdns_y_dtl_stren_intp * sdns_y_dtl_npv_1_intp) << 8 |
			(sdns_y_dtl_stren_intp * sdns_y_dtl_npv_2_intp) << 16 |
			(sdns_y_dtl_stren_intp * sdns_y_dtl_npv_3_intp) << 24);
	last = sdns_y_dtl_stren_intp * sdns_y_dtl_npv_4_intp;
	last |= last << 8 | last << 16 | last << 24;
	system_reg_write(SDNS_BASE + 0x30, last);
	system_reg_write(SDNS_BASE + 0x34, last);
	system_reg_write(SDNS_BASE + 0x38, last);

	tiz_write_curve(SDNS_BASE + 0x1c, sdns_y_fus_npv_array, 16, 8,
			sdns_y_fus_stren_intp);
	tiz_write_curve(SDNS_BASE + 0x3c, sdns_y_lum_npv_array, 16, 8,
			sdns_y_lum_stren_intp);
	tiz_write_curve(SDNS_BASE + 0x4c, sdns_y_bsp_npv_array, 16, 8,
			sdns_y_bsp_stren_intp);
	tiz_write_curve(SDNS_BASE + 0x5c, sdns_y_dsp_npv_array, 16, 8,
			sdns_y_dsp_stren_intp);
	tiz_write_curve(SDNS_BASE + 0x6c, sdns_y_bil_npv_array, 15, 8,
			sdns_y_bil_stren_intp);

	return 0;
}

int tisp_sdns_c_param_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x84, sdns_c_flu_cal_intp |
			sdns_c_fus_mod_intp << 8 | sdns_c_bas_wei_intp << 16);
	tiz_write_curve(SDNS_BASE + 0x88, sdns_c_flu_npv_array, 16, 8,
			sdns_c_flu_stren_intp);

	return 0;
}

int tisp_sdns_intp(u32 gain)
{
	tiz_interpolate(&sdns_module, gain);

	return 0;
}

int tisp_sdns_intp_reg_refresh(u32 gain)
{
	tisp_sdns_intp(gain);
	tisp_sdns_y_param_cfg();
	tisp_sdns_c_param_cfg();
	tisp_sdns_top_func_cfg();
	system_reg_write(SDNS_CTRL, SDNS_CTRL_LOAD);

	return 0;
}

/* all registers follow the gain here */
int tisp_sdns_all_reg_refresh(u32 gain)
{
	return tisp_sdns_intp_reg_refresh(gain);
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_sdns_par_refresh(u32 gain, u32 step)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_sdns_all_reg_refresh(gain);
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_sdns_intp_reg_refresh(gain);
	}

	return 0;
}

int tisp_sdns_refresh(u32 gain)
{
	tisp_sdns_par_refresh(gain, 256);

	return 0;
}

int tiziano_sdns_params_refresh(void)
{
	tiz_param_load(&sdns_module);

	return 0;
}

int tiziano_sdns_dn_params_refresh(void)
{
	gain_old += TIZ_GAIN_STEP;
	tiziano_sdns_params_refresh();
	tisp_sdns_all_reg_refresh(gain_old);

	return 0;
}

int tiziano_sdns_init(void)
{
	gain_old = TIZ_GAIN_NONE;
	tiziano_sdns_params_refresh();
	tisp_sdns_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X);

	return 0;
}

int tisp_sdns_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&sdns_module, id, buf, size);
}

int tisp_sdns_param_array_set(int id, void *buf, int *size)
{
	int apply = tiz_param_set(&sdns_module, id, buf);

	if (apply < 0)
		return -1;
	if (apply)
		tisp_sdns_all_reg_refresh(gain_old + TIZ_GAIN_STEP);

	return 0;
}
