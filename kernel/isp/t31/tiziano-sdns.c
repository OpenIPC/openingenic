/*
 * Spatial noise reduction of the luma, with sharpening (sdns).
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

#define SDNS_BASE	0x8800
#define SDNS_UPDATE	(SDNS_BASE + 0x34c)

/* tuning parameters */
u32 sdns_aa_mv_det_opt[7], sdns_grad_zx_thres_array[9], sdns_grad_zy_thres_array[9],
	sdns_std_thr1_array[9], sdns_std_thr2_array[9], sdns_h_mv_wei[4],
	sdns_mv_num_thr_5x5_array[9], sdns_mv_num_thr_7x7_array[9],
	sdns_mv_num_thr_9x9_array[9], sdns_mv_num_thr_11x11_array[9], sdns_r_s[15],
	sdns_r_mv[15], sdns_h_s_1_array[9], sdns_h_s_2_array[9], sdns_h_s_3_array[9],
	sdns_h_s_4_array[9], sdns_h_s_5_array[9], sdns_h_s_6_array[9],
	sdns_h_s_7_array[9], sdns_h_s_8_array[9], sdns_h_s_9_array[9],
	sdns_h_s_10_array[9], sdns_h_s_11_array[9], sdns_h_s_12_array[9],
	sdns_h_s_13_array[9], sdns_h_s_14_array[9], sdns_h_s_15_array[9],
	sdns_h_s_16_array[9], sdns_h_mv_1_array[9], sdns_h_mv_2_array[9],
	sdns_h_mv_3_array[9], sdns_h_mv_4_array[9], sdns_h_mv_5_array[9],
	sdns_h_mv_6_array[9], sdns_h_mv_7_array[9], sdns_h_mv_8_array[9],
	sdns_h_mv_9_array[9], sdns_h_mv_10_array[9], sdns_h_mv_11_array[9],
	sdns_h_mv_12_array[9], sdns_h_mv_13_array[9], sdns_h_mv_14_array[9],
	sdns_h_mv_15_array[9], sdns_h_mv_16_array[9], sdns_dark_thres_array[9],
	sdns_light_thres_array[9], sdns_h_val_max, sdns_sharpen_tt_opt_array[9],
	sdns_d_s1_thr[15], sdns_w_thr[16], sdns_ave_fliter[3], sdns_y[3],
	sdns_x_1xg_1x4[64], sdns_k_1xg_1x4[16], sdns_h_val[16], sdns_sharpen_g_std[2],
	sdns_sp_uu_par[3], sdns_sp_uu_thres_array[9], sdns_sp_uu_stren_array[9],
	sdns_sp_mv_uu_thres_array[9], sdns_sp_mv_uu_stren_array[9],
	sdns_sp_mv_wei_uu_value[4], sdns_sp_d_v2_sigma_win5_slope[2],
	sdns_sp_d_v2_win5_thres_array[9], sdns_sp_d_wbhl_flat[9],
	sdns_sp_d_w_sp_stren_0_array[9], sdns_sp_d_w_sp_stren_1_array[9],
	sdns_sp_d_w_sp_stren_2_array[9], sdns_sp_d_w_sp_stren_3_array[9],
	sdns_sp_d_b_sp_stren_0_array[9], sdns_sp_d_b_sp_stren_1_array[9],
	sdns_sp_d_b_sp_stren_2_array[9], sdns_sp_d_b_sp_stren_3_array[9],
	sdns_sp_d_flat_thres_array[9], sdns_sp_d_flat_stren_array[9],
	sdns_sp_ud_v2_1_coef[8], sdns_sp_ud_w_sp_stren_0_array[9],
	sdns_sp_ud_w_sp_stren_1_array[9], sdns_sp_ud_w_sp_stren_2_array[9],
	sdns_sp_ud_w_sp_stren_3_array[9], sdns_sp_ud_b_sp_stren_0_array[9],
	sdns_sp_ud_b_sp_stren_1_array[9], sdns_sp_ud_b_sp_stren_2_array[9],
	sdns_sp_ud_b_sp_stren_3_array[9], sdns_sp_ud_std_thres_array[9],
	sdns_sp_ud_std_stren_array[9], sdns_sp_ud_flat_thres_array[9],
	sdns_sp_ud_flat_stren_array[9], sdns_sp_ud_wbhl_flat[11],
	sdns_sp_uu_np_array[16], sdns_sp_d_w_wei_np_array[22],
	sdns_sp_d_b_wei_np_array[22], sdns_sp_ud_w_wei_np_array[22],
	sdns_ave_thres_array[9], sdns_grad_zx_thres_wdr_array[9],
	sdns_grad_zy_thres_wdr_array[9], sdns_std_thr1_wdr_array[9],
	sdns_std_thr2_wdr_array[9], sdns_h_mv_wei_wdr[4], sdns_h_s_1_wdr_array[9],
	sdns_h_s_2_wdr_array[9], sdns_h_s_3_wdr_array[9], sdns_h_s_4_wdr_array[9],
	sdns_h_s_5_wdr_array[9], sdns_h_s_6_wdr_array[9], sdns_h_s_7_wdr_array[9],
	sdns_h_s_8_wdr_array[9], sdns_h_s_9_wdr_array[9], sdns_h_s_10_wdr_array[9],
	sdns_h_s_11_wdr_array[9], sdns_h_s_12_wdr_array[9], sdns_h_s_13_wdr_array[9],
	sdns_h_s_14_wdr_array[9], sdns_h_s_15_wdr_array[9], sdns_h_s_16_wdr_array[9],
	sdns_sharpen_tt_opt_wdr_array[9], sdns_ave_fliter_wdr[3],
	sdns_ave_thres_wdr_array[9], sdns_sp_uu_thres_wdr_array[9],
	sdns_sp_uu_stren_wdr_array[9], sdns_sp_mv_uu_thres_wdr_array[9],
	sdns_sp_mv_uu_stren_wdr_array[9], sdns_sp_ud_b_wei_np_array[22];

/* the interpolated ones at the current gain */
u32 sdns_grad_zx_thres_intp, sdns_grad_zy_thres_intp, sdns_std_thr1_intp,
	sdns_std_thr2_intp, sdns_mv_num_thr_5x5_intp, sdns_mv_num_thr_7x7_intp,
	sdns_mv_num_thr_9x9_intp, sdns_mv_num_thr_11x11_intp, sdns_h_s_1_intp,
	sdns_h_s_2_intp, sdns_h_s_3_intp, sdns_h_s_4_intp, sdns_h_s_5_intp,
	sdns_h_s_6_intp, sdns_h_s_7_intp, sdns_h_s_8_intp, sdns_h_s_9_intp,
	sdns_h_s_10_intp, sdns_h_s_11_intp, sdns_h_s_12_intp, sdns_h_s_13_intp,
	sdns_h_s_14_intp, sdns_h_s_15_intp, sdns_h_s_16_intp, sdns_h_mv_1_intp,
	sdns_h_mv_2_intp, sdns_h_mv_3_intp, sdns_h_mv_4_intp, sdns_h_mv_5_intp,
	sdns_h_mv_6_intp, sdns_h_mv_7_intp, sdns_h_mv_8_intp, sdns_h_mv_9_intp,
	sdns_h_mv_10_intp, sdns_h_mv_11_intp, sdns_h_mv_12_intp, sdns_h_mv_13_intp,
	sdns_h_mv_14_intp, sdns_h_mv_15_intp, sdns_h_mv_16_intp, sdns_dark_thres_intp,
	sdns_light_thres_intp, sdns_sharpen_tt_opt_intp, sdns_sp_uu_thres_intp,
	sdns_sp_uu_stren_intp, sdns_sp_mv_uu_thres_intp, sdns_sp_d_v2_win5_thres_intp,
	sdns_sp_mv_uu_stren_intp, sdns_sp_d_w_sp_stren_0_intp,
	sdns_sp_d_w_sp_stren_1_intp, sdns_sp_d_w_sp_stren_2_intp,
	sdns_sp_d_w_sp_stren_3_intp, sdns_sp_d_b_sp_stren_0_intp,
	sdns_sp_d_b_sp_stren_1_intp, sdns_sp_d_b_sp_stren_2_intp,
	sdns_sp_d_b_sp_stren_3_intp, sdns_sp_d_flat_thres_intp,
	sdns_sp_d_flat_stren_intp, sdns_sp_ud_w_sp_stren_0_intp,
	sdns_sp_ud_w_sp_stren_1_intp, sdns_sp_ud_w_sp_stren_2_intp,
	sdns_sp_ud_w_sp_stren_3_intp, sdns_sp_ud_b_sp_stren_0_intp,
	sdns_sp_ud_b_sp_stren_1_intp, sdns_sp_ud_b_sp_stren_2_intp,
	sdns_sp_ud_b_sp_stren_3_intp, sdns_sp_ud_std_thres_intp,
	sdns_sp_ud_std_stren_intp, sdns_sp_ud_flat_thres_intp, sdns_ave_thres_intp,
	sdns_sp_ud_flat_stren_intp;

/* the tables in use: normal or WDR */
u32 *sdns_grad_zx_thres_array_now = sdns_grad_zx_thres_array;
u32 *sdns_grad_zy_thres_array_now = sdns_grad_zy_thres_array;
u32 *sdns_std_thr1_array_now = sdns_std_thr1_array;
u32 *sdns_std_thr2_array_now = sdns_std_thr2_array;
u32 *sdns_h_s_1_array_now = sdns_h_s_1_array;
u32 *sdns_h_s_2_array_now = sdns_h_s_2_array;
u32 *sdns_h_s_3_array_now = sdns_h_s_3_array;
u32 *sdns_h_s_4_array_now = sdns_h_s_4_array;
u32 *sdns_h_s_5_array_now = sdns_h_s_5_array;
u32 *sdns_h_s_6_array_now = sdns_h_s_6_array;
u32 *sdns_h_s_7_array_now = sdns_h_s_7_array;
u32 *sdns_h_s_8_array_now = sdns_h_s_8_array;
u32 *sdns_h_s_9_array_now = sdns_h_s_9_array;
u32 *sdns_h_s_10_array_now = sdns_h_s_10_array;
u32 *sdns_h_s_11_array_now = sdns_h_s_11_array;
u32 *sdns_h_s_12_array_now = sdns_h_s_12_array;
u32 *sdns_h_s_13_array_now = sdns_h_s_13_array;
u32 *sdns_h_s_14_array_now = sdns_h_s_14_array;
u32 *sdns_h_s_15_array_now = sdns_h_s_15_array;
u32 *sdns_h_s_16_array_now = sdns_h_s_16_array;
u32 *sdns_sharpen_tt_opt_array_now = sdns_sharpen_tt_opt_array;
u32 *sdns_sp_uu_thres_array_now = sdns_sp_uu_thres_array;
u32 *sdns_sp_uu_stren_array_now = sdns_sp_uu_stren_array;
u32 *sdns_sp_mv_uu_thres_array_now = sdns_sp_mv_uu_thres_array;
u32 *sdns_sp_mv_uu_stren_array_now = sdns_sp_mv_uu_stren_array;
u32 *sdns_ave_thres_array_now = sdns_ave_thres_array;
u32 *sdns_h_mv_wei_now = sdns_h_mv_wei;
u32 *sdns_ave_fliter_now = sdns_ave_fliter;

static u32 gain_old = TIZ_GAIN_NONE;
static u32 sdns_ratio = TIZ_RATIO_UNITY;
static int sdns_wdr_en;

static const struct tiz_param sdns_param[] = {
	TIZ_PARAM(sdns_aa_mv_det_opt),
	TIZ_PARAM(sdns_grad_zx_thres_array),
	TIZ_PARAM(sdns_grad_zy_thres_array),
	TIZ_PARAM(sdns_std_thr1_array),
	TIZ_PARAM(sdns_std_thr2_array),
	TIZ_PARAM(sdns_h_mv_wei),
	TIZ_PARAM(sdns_mv_num_thr_5x5_array),
	TIZ_PARAM(sdns_mv_num_thr_7x7_array),
	TIZ_PARAM(sdns_mv_num_thr_9x9_array),
	TIZ_PARAM(sdns_mv_num_thr_11x11_array),
	TIZ_PARAM(sdns_r_s),
	TIZ_PARAM(sdns_r_mv),
	TIZ_PARAM(sdns_h_s_1_array),
	TIZ_PARAM(sdns_h_s_2_array),
	TIZ_PARAM(sdns_h_s_3_array),
	TIZ_PARAM(sdns_h_s_4_array),
	TIZ_PARAM(sdns_h_s_5_array),
	TIZ_PARAM(sdns_h_s_6_array),
	TIZ_PARAM(sdns_h_s_7_array),
	TIZ_PARAM(sdns_h_s_8_array),
	TIZ_PARAM(sdns_h_s_9_array),
	TIZ_PARAM(sdns_h_s_10_array),
	TIZ_PARAM(sdns_h_s_11_array),
	TIZ_PARAM(sdns_h_s_12_array),
	TIZ_PARAM(sdns_h_s_13_array),
	TIZ_PARAM(sdns_h_s_14_array),
	TIZ_PARAM(sdns_h_s_15_array),
	TIZ_PARAM(sdns_h_s_16_array),
	TIZ_PARAM(sdns_h_mv_1_array),
	TIZ_PARAM(sdns_h_mv_2_array),
	TIZ_PARAM(sdns_h_mv_3_array),
	TIZ_PARAM(sdns_h_mv_4_array),
	TIZ_PARAM(sdns_h_mv_5_array),
	TIZ_PARAM(sdns_h_mv_6_array),
	TIZ_PARAM(sdns_h_mv_7_array),
	TIZ_PARAM(sdns_h_mv_8_array),
	TIZ_PARAM(sdns_h_mv_9_array),
	TIZ_PARAM(sdns_h_mv_10_array),
	TIZ_PARAM(sdns_h_mv_11_array),
	TIZ_PARAM(sdns_h_mv_12_array),
	TIZ_PARAM(sdns_h_mv_13_array),
	TIZ_PARAM(sdns_h_mv_14_array),
	TIZ_PARAM(sdns_h_mv_15_array),
	TIZ_PARAM(sdns_h_mv_16_array),
	TIZ_PARAM(sdns_dark_thres_array),
	TIZ_PARAM(sdns_light_thres_array),
	TIZ_PARAM(sdns_h_val_max),
	TIZ_PARAM(sdns_sharpen_tt_opt_array),
	TIZ_PARAM(sdns_d_s1_thr),
	TIZ_PARAM(sdns_w_thr),
	TIZ_PARAM(sdns_ave_fliter),
	TIZ_PARAM(sdns_y),
	TIZ_PARAM(sdns_x_1xg_1x4),
	TIZ_PARAM(sdns_k_1xg_1x4),
	TIZ_PARAM(sdns_h_val),
	TIZ_PARAM(sdns_sharpen_g_std),
	TIZ_PARAM(sdns_sp_uu_par),
	TIZ_PARAM(sdns_sp_uu_thres_array),
	TIZ_PARAM(sdns_sp_uu_stren_array),
	TIZ_PARAM(sdns_sp_mv_uu_thres_array),
	TIZ_PARAM(sdns_sp_mv_uu_stren_array),
	TIZ_PARAM(sdns_sp_mv_wei_uu_value),
	TIZ_PARAM(sdns_sp_d_v2_sigma_win5_slope),
	TIZ_PARAM(sdns_sp_d_v2_win5_thres_array),
	TIZ_PARAM(sdns_sp_d_wbhl_flat),
	TIZ_PARAM(sdns_sp_d_w_sp_stren_0_array),
	TIZ_PARAM(sdns_sp_d_w_sp_stren_1_array),
	TIZ_PARAM(sdns_sp_d_w_sp_stren_2_array),
	TIZ_PARAM(sdns_sp_d_w_sp_stren_3_array),
	TIZ_PARAM(sdns_sp_d_b_sp_stren_0_array),
	TIZ_PARAM(sdns_sp_d_b_sp_stren_1_array),
	TIZ_PARAM(sdns_sp_d_b_sp_stren_2_array),
	TIZ_PARAM(sdns_sp_d_b_sp_stren_3_array),
	TIZ_PARAM(sdns_sp_d_flat_thres_array),
	TIZ_PARAM(sdns_sp_d_flat_stren_array),
	TIZ_PARAM(sdns_sp_ud_v2_1_coef),
	TIZ_PARAM(sdns_sp_ud_w_sp_stren_0_array),
	TIZ_PARAM(sdns_sp_ud_w_sp_stren_1_array),
	TIZ_PARAM(sdns_sp_ud_w_sp_stren_2_array),
	TIZ_PARAM(sdns_sp_ud_w_sp_stren_3_array),
	TIZ_PARAM(sdns_sp_ud_b_sp_stren_0_array),
	TIZ_PARAM(sdns_sp_ud_b_sp_stren_1_array),
	TIZ_PARAM(sdns_sp_ud_b_sp_stren_2_array),
	TIZ_PARAM(sdns_sp_ud_b_sp_stren_3_array),
	TIZ_PARAM(sdns_sp_ud_std_thres_array),
	TIZ_PARAM(sdns_sp_ud_std_stren_array),
	TIZ_PARAM(sdns_sp_ud_flat_thres_array),
	TIZ_PARAM(sdns_sp_ud_flat_stren_array),
	TIZ_PARAM(sdns_sp_ud_wbhl_flat),
	TIZ_PARAM(sdns_sp_uu_np_array),
	TIZ_PARAM(sdns_sp_d_w_wei_np_array),
	TIZ_PARAM(sdns_sp_d_b_wei_np_array),
	TIZ_PARAM(sdns_sp_ud_w_wei_np_array),
	TIZ_PARAM(sdns_ave_thres_array),
	TIZ_PARAM(sdns_grad_zx_thres_wdr_array),
	TIZ_PARAM(sdns_grad_zy_thres_wdr_array),
	TIZ_PARAM(sdns_std_thr1_wdr_array),
	TIZ_PARAM(sdns_std_thr2_wdr_array),
	TIZ_PARAM(sdns_h_mv_wei_wdr),
	TIZ_PARAM(sdns_h_s_1_wdr_array),
	TIZ_PARAM(sdns_h_s_2_wdr_array),
	TIZ_PARAM(sdns_h_s_3_wdr_array),
	TIZ_PARAM(sdns_h_s_4_wdr_array),
	TIZ_PARAM(sdns_h_s_5_wdr_array),
	TIZ_PARAM(sdns_h_s_6_wdr_array),
	TIZ_PARAM(sdns_h_s_7_wdr_array),
	TIZ_PARAM(sdns_h_s_8_wdr_array),
	TIZ_PARAM(sdns_h_s_9_wdr_array),
	TIZ_PARAM(sdns_h_s_10_wdr_array),
	TIZ_PARAM(sdns_h_s_11_wdr_array),
	TIZ_PARAM(sdns_h_s_12_wdr_array),
	TIZ_PARAM(sdns_h_s_13_wdr_array),
	TIZ_PARAM(sdns_h_s_14_wdr_array),
	TIZ_PARAM(sdns_h_s_15_wdr_array),
	TIZ_PARAM(sdns_h_s_16_wdr_array),
	TIZ_PARAM(sdns_sharpen_tt_opt_wdr_array),
	TIZ_PARAM(sdns_ave_fliter_wdr),
	TIZ_PARAM(sdns_ave_thres_wdr_array),
	TIZ_PARAM(sdns_sp_uu_thres_wdr_array),
	TIZ_PARAM(sdns_sp_uu_stren_wdr_array),
	TIZ_PARAM(sdns_sp_mv_uu_thres_wdr_array),
	TIZ_PARAM(sdns_sp_mv_uu_stren_wdr_array),
	TIZ_PARAM(sdns_sp_ud_b_wei_np_array),
};

static const struct tiz_intp sdns_intp[] = {
	TIZ_INTP_WDR(sdns_grad_zx_thres),
	TIZ_INTP_WDR(sdns_grad_zy_thres),
	TIZ_INTP_WDR(sdns_std_thr1),
	TIZ_INTP_WDR(sdns_std_thr2),
	TIZ_INTP(sdns_mv_num_thr_5x5),
	TIZ_INTP(sdns_mv_num_thr_7x7),
	TIZ_INTP(sdns_mv_num_thr_9x9),
	TIZ_INTP(sdns_mv_num_thr_11x11),
	TIZ_INTP_RATIO(sdns_h_s_1, 16),
	TIZ_INTP_RATIO(sdns_h_s_2, 16),
	TIZ_INTP_RATIO(sdns_h_s_3, 16),
	TIZ_INTP_RATIO(sdns_h_s_4, 16),
	TIZ_INTP_RATIO(sdns_h_s_5, 16),
	TIZ_INTP_RATIO(sdns_h_s_6, 16),
	TIZ_INTP_RATIO(sdns_h_s_7, 16),
	TIZ_INTP_RATIO(sdns_h_s_8, 16),
	TIZ_INTP_RATIO(sdns_h_s_9, 16),
	TIZ_INTP_RATIO(sdns_h_s_10, 16),
	TIZ_INTP_RATIO(sdns_h_s_11, 16),
	TIZ_INTP_RATIO(sdns_h_s_12, 16),
	TIZ_INTP_RATIO(sdns_h_s_13, 16),
	TIZ_INTP_RATIO(sdns_h_s_14, 16),
	TIZ_INTP_RATIO(sdns_h_s_15, 16),
	TIZ_INTP_RATIO(sdns_h_s_16, 16),
	TIZ_INTP(sdns_h_mv_1),
	TIZ_INTP(sdns_h_mv_2),
	TIZ_INTP(sdns_h_mv_3),
	TIZ_INTP(sdns_h_mv_4),
	TIZ_INTP(sdns_h_mv_5),
	TIZ_INTP(sdns_h_mv_6),
	TIZ_INTP(sdns_h_mv_7),
	TIZ_INTP(sdns_h_mv_8),
	TIZ_INTP(sdns_h_mv_9),
	TIZ_INTP(sdns_h_mv_10),
	TIZ_INTP(sdns_h_mv_11),
	TIZ_INTP(sdns_h_mv_12),
	TIZ_INTP(sdns_h_mv_13),
	TIZ_INTP(sdns_h_mv_14),
	TIZ_INTP(sdns_h_mv_15),
	TIZ_INTP(sdns_h_mv_16),
	TIZ_INTP(sdns_dark_thres),
	TIZ_INTP(sdns_light_thres),
	TIZ_INTP_WDR(sdns_sharpen_tt_opt),
	TIZ_INTP_WDR(sdns_sp_uu_thres),
	TIZ_INTP_WDR(sdns_sp_uu_stren),
	TIZ_INTP_WDR(sdns_sp_mv_uu_thres),
	TIZ_INTP(sdns_sp_d_v2_win5_thres),
	TIZ_INTP_WDR(sdns_sp_mv_uu_stren),
	TIZ_INTP(sdns_sp_d_w_sp_stren_0),
	TIZ_INTP(sdns_sp_d_w_sp_stren_1),
	TIZ_INTP(sdns_sp_d_w_sp_stren_2),
	TIZ_INTP(sdns_sp_d_w_sp_stren_3),
	TIZ_INTP(sdns_sp_d_b_sp_stren_0),
	TIZ_INTP(sdns_sp_d_b_sp_stren_1),
	TIZ_INTP(sdns_sp_d_b_sp_stren_2),
	TIZ_INTP(sdns_sp_d_b_sp_stren_3),
	TIZ_INTP(sdns_sp_d_flat_thres),
	TIZ_INTP(sdns_sp_d_flat_stren),
	TIZ_INTP(sdns_sp_ud_w_sp_stren_0),
	TIZ_INTP(sdns_sp_ud_w_sp_stren_1),
	TIZ_INTP(sdns_sp_ud_w_sp_stren_2),
	TIZ_INTP(sdns_sp_ud_w_sp_stren_3),
	TIZ_INTP(sdns_sp_ud_b_sp_stren_0),
	TIZ_INTP(sdns_sp_ud_b_sp_stren_1),
	TIZ_INTP(sdns_sp_ud_b_sp_stren_2),
	TIZ_INTP(sdns_sp_ud_b_sp_stren_3),
	TIZ_INTP(sdns_sp_ud_std_thres),
	TIZ_INTP(sdns_sp_ud_std_stren),
	TIZ_INTP(sdns_sp_ud_flat_thres),
	TIZ_INTP_RATIO(sdns_ave_thres, 200),
	TIZ_INTP(sdns_sp_ud_flat_stren),
	{ .table = sdns_h_mv_wei, .wdr_table = sdns_h_mv_wei_wdr, .now = &sdns_h_mv_wei_now },
	{ .table = sdns_ave_fliter, .wdr_table = sdns_ave_fliter_wdr, .now = &sdns_ave_fliter_now },
};

static const struct tiz_module sdns_module = {
	.name = "sdns",
	.first_id = TISP_ID_sdns_aa_mv_det_opt,
	.offset = offsetof(struct tisp_tparams, cur.sdns_aa_mv_det_opt),
	.param = sdns_param,
	.param_num = ARRAY_SIZE(sdns_param),
	.intp = sdns_intp,
	.intp_num = ARRAY_SIZE(sdns_intp),
};

int tisp_sdns_grad_thres_opt_cfg(void)
{
	system_reg_write(SDNS_BASE, sdns_aa_mv_det_opt[0] | sdns_aa_mv_det_opt[1] << 4);
	system_reg_write(SDNS_BASE + 0x4, sdns_grad_zx_thres_intp |
			sdns_grad_zy_thres_intp << 16);
	system_reg_write(SDNS_BASE + 0x8, sdns_aa_mv_det_opt[2] |
			sdns_std_thr1_intp << 4 | sdns_std_thr2_intp << 16);

	return 0;
}

int tisp_sdns_h_mv_wei_opt_cfg(void)
{
	system_reg_write(SDNS_BASE + 0xc, sdns_h_mv_wei_now[0] |
			sdns_h_mv_wei_now[1] << 4 | sdns_h_mv_wei_now[2] << 8 |
			sdns_h_mv_wei_now[3] << 12);

	return 0;
}

int tisp_sdns_mv_seg_number_num_thres_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x10, sdns_aa_mv_det_opt[3] |
			sdns_aa_mv_det_opt[4] << 8);
	system_reg_write(SDNS_BASE + 0x14, sdns_mv_num_thr_5x5_intp |
			sdns_mv_num_thr_7x7_intp << 8 | sdns_mv_num_thr_9x9_intp << 16 |
			sdns_mv_num_thr_11x11_intp << 24);

	return 0;
}

int tisp_sdns_g_det_val_div_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x18, sdns_aa_mv_det_opt[5] |
			sdns_aa_mv_det_opt[6] << 24);

	return 0;
}

int tisp_sdns_r_s_mv_cfg(void)
{
	int i;

	for (i = 0; i < 7; i++)
		system_reg_write(SDNS_BASE + 0x1c + i * 4, sdns_r_s[2 * i] |
				sdns_r_s[2 * i + 1] << 16);
	system_reg_write(SDNS_BASE + 0x38, sdns_r_s[14]);
	for (i = 0; i < 7; i++)
		system_reg_write(SDNS_BASE + 0x3c + i * 4, sdns_r_mv[2 * i] |
				sdns_r_mv[2 * i + 1] << 16);
	system_reg_write(SDNS_BASE + 0x58, sdns_r_mv[14]);

	return 0;
}

int tisp_sdns_h_s_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x5c, sdns_h_s_1_intp | sdns_h_s_2_intp << 8 |
			sdns_h_s_3_intp << 16 | sdns_h_s_4_intp << 24);
	system_reg_write(SDNS_BASE + 0x60, sdns_h_s_5_intp | sdns_h_s_6_intp << 8 |
			sdns_h_s_7_intp << 16 | sdns_h_s_8_intp << 24);
	system_reg_write(SDNS_BASE + 0x64, sdns_h_s_9_intp | sdns_h_s_10_intp << 8 |
			sdns_h_s_11_intp << 16 | sdns_h_s_12_intp << 24);
	system_reg_write(SDNS_BASE + 0x68, sdns_h_s_13_intp | sdns_h_s_14_intp << 8 |
			sdns_h_s_15_intp << 16 | sdns_h_s_16_intp << 24);

	return 0;
}

int tisp_sdns_h_mv_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x6c, sdns_h_mv_1_intp | sdns_h_mv_2_intp << 8 |
			sdns_h_mv_3_intp << 16 | sdns_h_mv_4_intp << 24);
	system_reg_write(SDNS_BASE + 0x70, sdns_h_mv_5_intp | sdns_h_mv_6_intp << 8 |
			sdns_h_mv_7_intp << 16 | sdns_h_mv_8_intp << 24);
	system_reg_write(SDNS_BASE + 0x74, sdns_h_mv_9_intp | sdns_h_mv_10_intp << 8 |
			sdns_h_mv_11_intp << 16 | sdns_h_mv_12_intp << 24);
	system_reg_write(SDNS_BASE + 0x78, sdns_h_mv_13_intp | sdns_h_mv_14_intp << 8 |
			sdns_h_mv_15_intp << 16 | sdns_h_mv_16_intp << 24);

	return 0;
}

int tisp_sdns_dark_light_tt_opt_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x7c, sdns_dark_thres_intp |
			sdns_light_thres_intp << 8 | sdns_h_val_max << 16 |
			sdns_sharpen_tt_opt_intp << 24);

	return 0;
}

int tisp_sdns_d_s1_thres_cfg(void)
{
	int i;

	for (i = 0; i < 7; i++)
		system_reg_write(SDNS_BASE + 0x80 + i * 4, sdns_d_s1_thr[2 * i] |
				sdns_d_s1_thr[2 * i + 1] << 16);
	system_reg_write(SDNS_BASE + 0x9c, sdns_d_s1_thr[14]);

	return 0;
}

int tisp_sdns_w_thres_cfg(void)
{
	int i;

	for (i = 0; i < 8; i++)
		system_reg_write(SDNS_BASE + 0xa0 + i * 4, sdns_w_thr[2 * i] |
				sdns_w_thr[2 * i + 1] << 8);

	return 0;
}

int tisp_sdns_hls_en_ave_filter_cfg(void)
{
	system_reg_write(SDNS_BASE + 0xc0, sdns_ave_fliter_now[0] |
			sdns_ave_fliter_now[1] << 1 | sdns_ave_thres_intp << 4 |
			sdns_ave_fliter_now[2] << 16);

	return 0;
}

int tisp_sdns_gaussian_y_cfg(void)
{
	system_reg_write(SDNS_BASE + 0xc4, 0x2999a);
	system_reg_write(SDNS_BASE + 0xc8, 0x1999a);
	system_reg_write(SDNS_BASE + 0xcc, 0x999a);

	return 0;
}

int tisp_sdns_gaussian_x_cfg(void)
{
	static const u32 val[] = {
		0xf0007, 0x33001e, 0x3b001c, 0xce0079, 0x84003e, 0x1d00111, 0xeb006e,
		0x33801e5, 0x16f00ad, 0x50802f7, 0x21000f8, 0x73e0445, 0x2ce0152,
		0x9db05d0, 0x3aa01b9, 0xce00797, 0x4a3022e, 0x104c099b, 0x5ba02b1,
		0x141e0bdb, 0x4960342, 0x18580e59, 0x83f03e1, 0x1cf91113, 0x9ae048d,
		0x22001409, 0xb3b0547, 0x276f173e, 0xce3047f, 0x2d441aad, 0xea906e5,
		0x33801e5b,
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(val); i++)
		system_reg_write(SDNS_BASE + 0xd0 + i * 4, val[i]);

	return 0;
}

int tisp_sdns_gaussian_k_cfg(void)
{
	static const u32 val[] = {
		0x3333, 0x2000, 0x1111, 1373, 3277, 2114, 1057, 339, 1480, 936, 465,
		151, 834, 524, 262, 85, 530, 338, 167, 55, 370, 234, 116, 38, 271, 172,
		85, 28, 208, 132, 65, 21, 164, 104, 52, 17, 133, 84, 42, 14, 110, 70,
		35, 11, 92, 59, 29, 9, 79, 50, 25, 8, 68, 43, 21, 7, 59, 37, 19, 6, 52,
		33, 16, 5,
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(val); i++)
		system_reg_write(SDNS_BASE + 0x150 + i * 4, val[i]);

	return 0;
}

int tisp_sdns_h_line_cfg(void)
{
	static const u32 val[] = {
		0x4030201, 0x8070605, 0xc0b0a09, 0x100f0e0d,
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(val); i++)
		system_reg_write(SDNS_BASE + 0x250 + i * 4, val[i]);

	return 0;
}

int tisp_sdns_sp_std_en_seg_opt_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x260, sdns_sharpen_g_std[0] |
			sdns_sharpen_g_std[1] << 4);

	return 0;
}

int tisp_sdns_sp_uu_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x264, sdns_sp_uu_par[0] |
			sdns_sp_uu_thres_intp << 8);
	system_reg_write(SDNS_BASE + 0x268, sdns_sp_uu_stren_intp |
			sdns_sp_uu_par[1] << 16 | sdns_sp_uu_par[2] << 24);
	system_reg_write(SDNS_BASE + 0x26c, sdns_sp_mv_uu_thres_intp |
			sdns_sp_mv_uu_stren_intp << 8);
	system_reg_write(SDNS_BASE + 0x270, sdns_sp_mv_wei_uu_value[0] |
			sdns_sp_mv_wei_uu_value[1] << 4 |
			sdns_sp_mv_wei_uu_value[2] << 8 |
			sdns_sp_mv_wei_uu_value[3] << 12);

	return 0;
}

int tisp_sdns_sp_v2_d_w_b_ll_hl_flat_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x274, sdns_sp_d_v2_sigma_win5_slope[0] |
			sdns_sp_d_v2_win5_thres_intp << 8 |
			sdns_sp_d_v2_sigma_win5_slope[1] << 16 |
			sdns_sp_d_wbhl_flat[0] << 24);
	system_reg_write(SDNS_BASE + 0x278, sdns_sp_d_w_sp_stren_0_intp |
			sdns_sp_d_w_sp_stren_1_intp << 16);
	system_reg_write(SDNS_BASE + 0x27c, sdns_sp_d_w_sp_stren_2_intp |
			sdns_sp_d_w_sp_stren_3_intp << 16);
	system_reg_write(SDNS_BASE + 0x280, sdns_sp_d_wbhl_flat[1] |
			sdns_sp_d_wbhl_flat[2] << 16);
	system_reg_write(SDNS_BASE + 0x284, sdns_sp_d_b_sp_stren_0_intp |
			sdns_sp_d_b_sp_stren_1_intp << 16);
	system_reg_write(SDNS_BASE + 0x288, sdns_sp_d_b_sp_stren_2_intp |
			sdns_sp_d_b_sp_stren_3_intp << 16);
	system_reg_write(SDNS_BASE + 0x28c, sdns_sp_d_wbhl_flat[3] |
			sdns_sp_d_wbhl_flat[4] << 16);
	system_reg_write(SDNS_BASE + 0x290, sdns_sp_d_wbhl_flat[5] |
			sdns_sp_d_wbhl_flat[6] << 16);
	system_reg_write(SDNS_BASE + 0x294, sdns_sp_d_wbhl_flat[7] |
			sdns_sp_d_flat_thres_intp << 16);
	system_reg_write(SDNS_BASE + 0x298, sdns_sp_d_wbhl_flat[8] |
			sdns_sp_d_flat_stren_intp << 16);

	return 0;
}

int tisp_sdns_sp_ud_v2_v1_coef_w_wei_opt_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x29c, sdns_sp_ud_v2_1_coef[0] |
			sdns_sp_ud_v2_1_coef[1] << 4 | sdns_sp_ud_v2_1_coef[2] << 8 |
			sdns_sp_ud_v2_1_coef[3] << 12 | sdns_sp_ud_v2_1_coef[4] << 16);
	system_reg_write(SDNS_BASE + 0x2a0, sdns_sp_ud_v2_1_coef[5] |
			sdns_sp_ud_v2_1_coef[6] << 8 | sdns_sp_ud_v2_1_coef[7] << 12 |
			sdns_sp_ud_wbhl_flat[0] << 16);

	return 0;
}

int tisp_sdns_sp_ud_w_stren_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x2a4, sdns_sp_ud_w_sp_stren_0_intp |
			sdns_sp_ud_w_sp_stren_1_intp << 16);
	system_reg_write(SDNS_BASE + 0x2a8, sdns_sp_ud_w_sp_stren_2_intp |
			sdns_sp_ud_w_sp_stren_3_intp << 16);

	return 0;
}

int tisp_sdns_sp_ud_w_limit_b_wei_opt_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x2ac, sdns_sp_ud_wbhl_flat[1] |
			sdns_sp_ud_wbhl_flat[2] << 16);

	return 0;
}

int tisp_sdns_sp_ud_b_stren_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x2b0, sdns_sp_ud_b_sp_stren_0_intp |
			sdns_sp_ud_b_sp_stren_1_intp << 16);
	system_reg_write(SDNS_BASE + 0x2b4, sdns_sp_ud_b_sp_stren_2_intp |
			sdns_sp_ud_b_sp_stren_3_intp << 16);

	return 0;
}

int tisp_sdns_sp_ud_b_limit_srd_ll_hl_flat_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x2b8, sdns_sp_ud_wbhl_flat[3] |
			sdns_sp_ud_std_thres_intp << 16 |
			sdns_sp_ud_std_stren_intp << 24);
	system_reg_write(SDNS_BASE + 0x2bc, sdns_sp_ud_wbhl_flat[4] |
			sdns_sp_ud_wbhl_flat[5] << 8 | sdns_sp_ud_wbhl_flat[6] << 16);
	system_reg_write(SDNS_BASE + 0x2c0, sdns_sp_ud_wbhl_flat[7] |
			sdns_sp_ud_wbhl_flat[8] << 8 |
			sdns_sp_ud_flat_thres_intp << 20);
	system_reg_write(SDNS_BASE + 0x2c4, sdns_sp_ud_wbhl_flat[9] |
			sdns_sp_ud_flat_stren_intp << 16);

	return 0;
}

int tisp_sdns_sp_ud_stren_shift_opt_cfg(void)
{
	system_reg_write(SDNS_BASE + 0x2c8, sdns_sp_ud_wbhl_flat[10]);

	return 0;
}

int tisp_sdns_sp_uu_np_array_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(SDNS_BASE + 0x2cc + i * 4, sdns_sp_uu_np_array[4 * i] |
				sdns_sp_uu_np_array[4 * i + 1] << 8 |
				sdns_sp_uu_np_array[4 * i + 2] << 16 |
				sdns_sp_uu_np_array[4 * i + 3] << 24);

	return 0;
}

int tisp_sdns_sp_d_w_wei_np_array_cfg(void)
{
	int i;

	for (i = 0; i < 5; i++)
		system_reg_write(SDNS_BASE + 0x2dc + i * 4,
				sdns_sp_d_w_wei_np_array[4 * i] |
				sdns_sp_d_w_wei_np_array[4 * i + 1] << 8 |
				sdns_sp_d_w_wei_np_array[4 * i + 2] << 16 |
				sdns_sp_d_w_wei_np_array[4 * i + 3] << 24);
	system_reg_write(SDNS_BASE + 0x2f0, sdns_sp_d_w_wei_np_array[20] |
			sdns_sp_d_w_wei_np_array[21] << 8);

	return 0;
}

int tisp_sdns_sp_d_b_wei_np_array_cfg(void)
{
	int i;

	for (i = 0; i < 5; i++)
		system_reg_write(SDNS_BASE + 0x2f4 + i * 4,
				sdns_sp_d_b_wei_np_array[4 * i] |
				sdns_sp_d_b_wei_np_array[4 * i + 1] << 8 |
				sdns_sp_d_b_wei_np_array[4 * i + 2] << 16 |
				sdns_sp_d_b_wei_np_array[4 * i + 3] << 24);
	system_reg_write(SDNS_BASE + 0x308, sdns_sp_d_b_wei_np_array[20] |
			sdns_sp_d_b_wei_np_array[21] << 8);

	return 0;
}

int tisp_sdns_sp_ud_w_wei_np_array_cfg(void)
{
	int i;

	for (i = 0; i < 5; i++)
		system_reg_write(SDNS_BASE + 0x30c + i * 4,
				sdns_sp_ud_w_wei_np_array[4 * i] |
				sdns_sp_ud_w_wei_np_array[4 * i + 1] << 8 |
				sdns_sp_ud_w_wei_np_array[4 * i + 2] << 16 |
				sdns_sp_ud_w_wei_np_array[4 * i + 3] << 24);
	system_reg_write(SDNS_BASE + 0x320, sdns_sp_ud_w_wei_np_array[20] |
			sdns_sp_ud_w_wei_np_array[21] << 8);

	return 0;
}

int tisp_sdns_sp_ud_b_wei_np_array_cfg(void)
{
	int i;

	for (i = 0; i < 5; i++)
		system_reg_write(SDNS_BASE + 0x324 + i * 4,
				sdns_sp_ud_b_wei_np_array[4 * i] |
				sdns_sp_ud_b_wei_np_array[4 * i + 1] << 8 |
				sdns_sp_ud_b_wei_np_array[4 * i + 2] << 16 |
				sdns_sp_ud_b_wei_np_array[4 * i + 3] << 24);
	system_reg_write(SDNS_BASE + 0x338, sdns_sp_ud_b_wei_np_array[20] |
			sdns_sp_ud_b_wei_np_array[21] << 8);

	return 0;
}

int tisp_sdns_intp(u32 gain)
{
	tiz_interpolate(&sdns_module, gain);

	return 0;
}

int tisp_sdns_all_reg_refresh(u32 gain)
{
	tisp_sdns_intp(gain);
	tisp_sdns_grad_thres_opt_cfg();
	tisp_sdns_h_mv_wei_opt_cfg();
	tisp_sdns_mv_seg_number_num_thres_cfg();
	tisp_sdns_g_det_val_div_cfg();
	tisp_sdns_r_s_mv_cfg();
	tisp_sdns_h_s_cfg();
	tisp_sdns_h_mv_cfg();
	tisp_sdns_dark_light_tt_opt_cfg();
	tisp_sdns_d_s1_thres_cfg();
	tisp_sdns_w_thres_cfg();
	tisp_sdns_hls_en_ave_filter_cfg();
	tisp_sdns_gaussian_y_cfg();
	tisp_sdns_gaussian_x_cfg();
	tisp_sdns_gaussian_k_cfg();
	tisp_sdns_h_line_cfg();
	tisp_sdns_sp_std_en_seg_opt_cfg();
	tisp_sdns_sp_uu_cfg();
	tisp_sdns_sp_v2_d_w_b_ll_hl_flat_cfg();
	tisp_sdns_sp_ud_v2_v1_coef_w_wei_opt_cfg();
	tisp_sdns_sp_ud_w_stren_cfg();
	tisp_sdns_sp_ud_w_limit_b_wei_opt_cfg();
	tisp_sdns_sp_ud_b_stren_cfg();
	tisp_sdns_sp_ud_b_limit_srd_ll_hl_flat_cfg();
	tisp_sdns_sp_ud_stren_shift_opt_cfg();
	tisp_sdns_sp_uu_np_array_cfg();
	tisp_sdns_sp_d_w_wei_np_array_cfg();
	tisp_sdns_sp_d_b_wei_np_array_cfg();
	tisp_sdns_sp_ud_w_wei_np_array_cfg();
	tisp_sdns_sp_ud_b_wei_np_array_cfg();
	system_reg_write(SDNS_UPDATE, 1);

	return 0;
}

int tisp_sdns_intp_reg_refresh(u32 gain)
{
	tisp_sdns_intp(gain);
	tisp_sdns_grad_thres_opt_cfg();
	tisp_sdns_mv_seg_number_num_thres_cfg();
	tisp_sdns_h_s_cfg();
	tisp_sdns_h_mv_cfg();
	tisp_sdns_dark_light_tt_opt_cfg();
	tisp_sdns_sp_uu_cfg();
	tisp_sdns_sp_v2_d_w_b_ll_hl_flat_cfg();
	tisp_sdns_sp_ud_w_stren_cfg();
	tisp_sdns_sp_ud_b_stren_cfg();
	tisp_sdns_sp_ud_b_limit_srd_ll_hl_flat_cfg();

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_sdns_par_refresh(u32 gain, u32 step, int update)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_sdns_all_reg_refresh(gain);
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_sdns_intp_reg_refresh(gain);
	}

	if (update == 1)
		system_reg_write(SDNS_UPDATE, 1);

	return 0;
}

int tisp_sdns_refresh(u32 gain)
{
	tisp_sdns_par_refresh(gain, 256, 1);

	return 0;
}

int tisp_sdns_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&sdns_module, id, buf, size);
}

int tisp_sdns_param_array_set(int id, void *buf, int *size)
{
	if (tiz_param_set(&sdns_module, id, buf, size))
		return -1;

	/* the last one: all of them are written in a row */
	if (id == sdns_module.first_id + sdns_module.param_num - 1)
		tisp_sdns_all_reg_refresh(gain_old + TIZ_GAIN_STEP);

	return 0;
}

/* strength of the filter, 128 is the tuned one */
int tisp_s_sdns_ratio(u32 ratio)
{
	sdns_ratio = ratio;
	tiz_apply_ratio(&sdns_module, ratio, sdns_wdr_en);

	return tisp_sdns_all_reg_refresh(gain_old + TIZ_GAIN_STEP);
}

int tisp_sdns_wdr_en(int en)
{
	sdns_wdr_en = en;
	tiz_select_wdr(&sdns_module, en);

	return tisp_s_sdns_ratio(sdns_ratio);
}

int tiziano_sdns_params_refresh(void)
{
	tiz_param_load(&sdns_module, TIZ_LOAD_ALL);
	if (sdns_ratio != TIZ_RATIO_UNITY)
		tisp_s_sdns_ratio(sdns_ratio);

	return 0;
}

int tiziano_sdns_dn_params_refresh(void)
{
	tiziano_sdns_params_refresh();
	tisp_sdns_all_reg_refresh(gain_old);

	return 0;
}

int tiziano_sdns_init(void)
{
	tiz_select_wdr(&sdns_module, sdns_wdr_en);
	gain_old = TIZ_GAIN_NONE;
	tiziano_sdns_params_refresh();
	tisp_sdns_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, 1);

	return 0;
}
