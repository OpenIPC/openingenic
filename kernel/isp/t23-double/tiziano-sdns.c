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
#include "tiziano-core.h"
#include "tiziano-filters.h"
#include "tiziano-table.h"

#define SDNS_BASE	0x8800
#define SDNS_UPDATE	(SDNS_BASE + 0x34c)

/* tuning parameters */
u32 sdns_aa_mv_det_opt[TISP_SENSORS][7], sdns_grad_zx_thres_array[TISP_SENSORS][9],
	sdns_grad_zy_thres_array[TISP_SENSORS][9], sdns_std_thr1_array[TISP_SENSORS][9],
	sdns_std_thr2_array[TISP_SENSORS][9], sdns_h_mv_wei[TISP_SENSORS][4],
	sdns_mv_num_thr_5x5_array[TISP_SENSORS][9],
	sdns_mv_num_thr_7x7_array[TISP_SENSORS][9],
	sdns_mv_num_thr_9x9_array[TISP_SENSORS][9],
	sdns_mv_num_thr_11x11_array[TISP_SENSORS][9], sdns_r_s[TISP_SENSORS][15],
	sdns_r_mv[TISP_SENSORS][15], sdns_h_s_1_array[TISP_SENSORS][9],
	sdns_h_s_2_array[TISP_SENSORS][9], sdns_h_s_3_array[TISP_SENSORS][9],
	sdns_h_s_4_array[TISP_SENSORS][9], sdns_h_s_5_array[TISP_SENSORS][9],
	sdns_h_s_6_array[TISP_SENSORS][9], sdns_h_s_7_array[TISP_SENSORS][9],
	sdns_h_s_8_array[TISP_SENSORS][9], sdns_h_s_9_array[TISP_SENSORS][9],
	sdns_h_s_10_array[TISP_SENSORS][9], sdns_h_s_11_array[TISP_SENSORS][9],
	sdns_h_s_12_array[TISP_SENSORS][9], sdns_h_s_13_array[TISP_SENSORS][9],
	sdns_h_s_14_array[TISP_SENSORS][9], sdns_h_s_15_array[TISP_SENSORS][9],
	sdns_h_s_16_array[TISP_SENSORS][9], sdns_h_mv_1_array[TISP_SENSORS][9],
	sdns_h_mv_2_array[TISP_SENSORS][9], sdns_h_mv_3_array[TISP_SENSORS][9],
	sdns_h_mv_4_array[TISP_SENSORS][9], sdns_h_mv_5_array[TISP_SENSORS][9],
	sdns_h_mv_6_array[TISP_SENSORS][9], sdns_h_mv_7_array[TISP_SENSORS][9],
	sdns_h_mv_8_array[TISP_SENSORS][9], sdns_h_mv_9_array[TISP_SENSORS][9],
	sdns_h_mv_10_array[TISP_SENSORS][9], sdns_h_mv_11_array[TISP_SENSORS][9],
	sdns_h_mv_12_array[TISP_SENSORS][9], sdns_h_mv_13_array[TISP_SENSORS][9],
	sdns_h_mv_14_array[TISP_SENSORS][9], sdns_h_mv_15_array[TISP_SENSORS][9],
	sdns_h_mv_16_array[TISP_SENSORS][9], sdns_dark_thres_array[TISP_SENSORS][9],
	sdns_light_thres_array[TISP_SENSORS][9], sdns_h_val_max[TISP_SENSORS],
	sdns_sharpen_tt_opt_array[TISP_SENSORS][9], sdns_d_s1_thr[TISP_SENSORS][15],
	sdns_w_thr[TISP_SENSORS][16], sdns_ave_fliter[TISP_SENSORS][3],
	sdns_y[TISP_SENSORS][3], sdns_x_1xg_1x4[TISP_SENSORS][64],
	sdns_k_1xg_1x4[TISP_SENSORS][16], sdns_h_val[TISP_SENSORS][16],
	sdns_sharpen_g_std[TISP_SENSORS][2], sdns_sp_uu_par[TISP_SENSORS][3],
	sdns_sp_uu_thres_array[TISP_SENSORS][9], sdns_sp_uu_stren_array[TISP_SENSORS][9],
	sdns_sp_mv_uu_thres_array[TISP_SENSORS][9],
	sdns_sp_mv_uu_stren_array[TISP_SENSORS][9],
	sdns_sp_mv_wei_uu_value[TISP_SENSORS][4],
	sdns_sp_d_v2_sigma_win5_slope[TISP_SENSORS][2],
	sdns_sp_d_v2_win5_thres_array[TISP_SENSORS][9],
	sdns_sp_d_wbhl_flat[TISP_SENSORS][9],
	sdns_sp_d_w_sp_stren_0_array[TISP_SENSORS][9],
	sdns_sp_d_w_sp_stren_1_array[TISP_SENSORS][9],
	sdns_sp_d_w_sp_stren_2_array[TISP_SENSORS][9],
	sdns_sp_d_w_sp_stren_3_array[TISP_SENSORS][9],
	sdns_sp_d_b_sp_stren_0_array[TISP_SENSORS][9],
	sdns_sp_d_b_sp_stren_1_array[TISP_SENSORS][9],
	sdns_sp_d_b_sp_stren_2_array[TISP_SENSORS][9],
	sdns_sp_d_b_sp_stren_3_array[TISP_SENSORS][9],
	sdns_sp_d_flat_thres_array[TISP_SENSORS][9],
	sdns_sp_d_flat_stren_array[TISP_SENSORS][9],
	sdns_sp_ud_v2_1_coef[TISP_SENSORS][8],
	sdns_sp_ud_w_sp_stren_0_array[TISP_SENSORS][9],
	sdns_sp_ud_w_sp_stren_1_array[TISP_SENSORS][9],
	sdns_sp_ud_w_sp_stren_2_array[TISP_SENSORS][9],
	sdns_sp_ud_w_sp_stren_3_array[TISP_SENSORS][9],
	sdns_sp_ud_b_sp_stren_0_array[TISP_SENSORS][9],
	sdns_sp_ud_b_sp_stren_1_array[TISP_SENSORS][9],
	sdns_sp_ud_b_sp_stren_2_array[TISP_SENSORS][9],
	sdns_sp_ud_b_sp_stren_3_array[TISP_SENSORS][9],
	sdns_sp_ud_std_thres_array[TISP_SENSORS][9],
	sdns_sp_ud_std_stren_array[TISP_SENSORS][9],
	sdns_sp_ud_flat_thres_array[TISP_SENSORS][9],
	sdns_sp_ud_flat_stren_array[TISP_SENSORS][9],
	sdns_sp_ud_wbhl_flat[TISP_SENSORS][11], sdns_sp_uu_np_array[TISP_SENSORS][16],
	sdns_sp_d_w_wei_np_array[TISP_SENSORS][22],
	sdns_sp_d_b_wei_np_array[TISP_SENSORS][22],
	sdns_sp_ud_w_wei_np_array[TISP_SENSORS][22],
	sdns_ave_thres_array[TISP_SENSORS][9],
	sdns_grad_zx_thres_wdr_array[TISP_SENSORS][9],
	sdns_grad_zy_thres_wdr_array[TISP_SENSORS][9],
	sdns_std_thr1_wdr_array[TISP_SENSORS][9],
	sdns_std_thr2_wdr_array[TISP_SENSORS][9], sdns_h_mv_wei_wdr[TISP_SENSORS][4],
	sdns_h_s_1_wdr_array[TISP_SENSORS][9], sdns_h_s_2_wdr_array[TISP_SENSORS][9],
	sdns_h_s_3_wdr_array[TISP_SENSORS][9], sdns_h_s_4_wdr_array[TISP_SENSORS][9],
	sdns_h_s_5_wdr_array[TISP_SENSORS][9], sdns_h_s_6_wdr_array[TISP_SENSORS][9],
	sdns_h_s_7_wdr_array[TISP_SENSORS][9], sdns_h_s_8_wdr_array[TISP_SENSORS][9],
	sdns_h_s_9_wdr_array[TISP_SENSORS][9], sdns_h_s_10_wdr_array[TISP_SENSORS][9],
	sdns_h_s_11_wdr_array[TISP_SENSORS][9], sdns_h_s_12_wdr_array[TISP_SENSORS][9],
	sdns_h_s_13_wdr_array[TISP_SENSORS][9], sdns_h_s_14_wdr_array[TISP_SENSORS][9],
	sdns_h_s_15_wdr_array[TISP_SENSORS][9], sdns_h_s_16_wdr_array[TISP_SENSORS][9],
	sdns_sharpen_tt_opt_wdr_array[TISP_SENSORS][9],
	sdns_ave_fliter_wdr[TISP_SENSORS][3], sdns_ave_thres_wdr_array[TISP_SENSORS][9],
	sdns_sp_uu_thres_wdr_array[TISP_SENSORS][9],
	sdns_sp_uu_stren_wdr_array[TISP_SENSORS][9],
	sdns_sp_mv_uu_thres_wdr_array[TISP_SENSORS][9],
	sdns_sp_mv_uu_stren_wdr_array[TISP_SENSORS][9],
	sdns_sp_ud_b_wei_np_array[TISP_SENSORS][22];

/* the interpolated ones at the current gain */
u32 sdns_grad_zx_thres_intp[TISP_SENSORS], sdns_grad_zy_thres_intp[TISP_SENSORS],
	sdns_std_thr1_intp[TISP_SENSORS], sdns_std_thr2_intp[TISP_SENSORS],
	sdns_mv_num_thr_5x5_intp[TISP_SENSORS], sdns_mv_num_thr_7x7_intp[TISP_SENSORS],
	sdns_mv_num_thr_9x9_intp[TISP_SENSORS], sdns_mv_num_thr_11x11_intp[TISP_SENSORS],
	sdns_h_s_1_intp[TISP_SENSORS], sdns_h_s_2_intp[TISP_SENSORS],
	sdns_h_s_3_intp[TISP_SENSORS], sdns_h_s_4_intp[TISP_SENSORS],
	sdns_h_s_5_intp[TISP_SENSORS], sdns_h_s_6_intp[TISP_SENSORS],
	sdns_h_s_7_intp[TISP_SENSORS], sdns_h_s_8_intp[TISP_SENSORS],
	sdns_h_s_9_intp[TISP_SENSORS], sdns_h_s_10_intp[TISP_SENSORS],
	sdns_h_s_11_intp[TISP_SENSORS], sdns_h_s_12_intp[TISP_SENSORS],
	sdns_h_s_13_intp[TISP_SENSORS], sdns_h_s_14_intp[TISP_SENSORS],
	sdns_h_s_15_intp[TISP_SENSORS], sdns_h_s_16_intp[TISP_SENSORS],
	sdns_h_mv_1_intp[TISP_SENSORS], sdns_h_mv_2_intp[TISP_SENSORS],
	sdns_h_mv_3_intp[TISP_SENSORS], sdns_h_mv_4_intp[TISP_SENSORS],
	sdns_h_mv_5_intp[TISP_SENSORS], sdns_h_mv_6_intp[TISP_SENSORS],
	sdns_h_mv_7_intp[TISP_SENSORS], sdns_h_mv_8_intp[TISP_SENSORS],
	sdns_h_mv_9_intp[TISP_SENSORS], sdns_h_mv_10_intp[TISP_SENSORS],
	sdns_h_mv_11_intp[TISP_SENSORS], sdns_h_mv_12_intp[TISP_SENSORS],
	sdns_h_mv_13_intp[TISP_SENSORS], sdns_h_mv_14_intp[TISP_SENSORS],
	sdns_h_mv_15_intp[TISP_SENSORS], sdns_h_mv_16_intp[TISP_SENSORS],
	sdns_dark_thres_intp[TISP_SENSORS], sdns_light_thres_intp[TISP_SENSORS],
	sdns_sharpen_tt_opt_intp[TISP_SENSORS], sdns_sp_uu_thres_intp[TISP_SENSORS],
	sdns_sp_uu_stren_intp[TISP_SENSORS], sdns_sp_mv_uu_thres_intp[TISP_SENSORS],
	sdns_sp_d_v2_win5_thres_intp[TISP_SENSORS],
	sdns_sp_mv_uu_stren_intp[TISP_SENSORS], sdns_sp_d_w_sp_stren_0_intp[TISP_SENSORS],
	sdns_sp_d_w_sp_stren_1_intp[TISP_SENSORS],
	sdns_sp_d_w_sp_stren_2_intp[TISP_SENSORS],
	sdns_sp_d_w_sp_stren_3_intp[TISP_SENSORS],
	sdns_sp_d_b_sp_stren_0_intp[TISP_SENSORS],
	sdns_sp_d_b_sp_stren_1_intp[TISP_SENSORS],
	sdns_sp_d_b_sp_stren_2_intp[TISP_SENSORS],
	sdns_sp_d_b_sp_stren_3_intp[TISP_SENSORS],
	sdns_sp_d_flat_thres_intp[TISP_SENSORS], sdns_sp_d_flat_stren_intp[TISP_SENSORS],
	sdns_sp_ud_w_sp_stren_0_intp[TISP_SENSORS],
	sdns_sp_ud_w_sp_stren_1_intp[TISP_SENSORS],
	sdns_sp_ud_w_sp_stren_2_intp[TISP_SENSORS],
	sdns_sp_ud_w_sp_stren_3_intp[TISP_SENSORS],
	sdns_sp_ud_b_sp_stren_0_intp[TISP_SENSORS],
	sdns_sp_ud_b_sp_stren_1_intp[TISP_SENSORS],
	sdns_sp_ud_b_sp_stren_2_intp[TISP_SENSORS],
	sdns_sp_ud_b_sp_stren_3_intp[TISP_SENSORS],
	sdns_sp_ud_std_thres_intp[TISP_SENSORS], sdns_sp_ud_std_stren_intp[TISP_SENSORS],
	sdns_sp_ud_flat_thres_intp[TISP_SENSORS], sdns_ave_thres_intp[TISP_SENSORS],
	sdns_sp_ud_flat_stren_intp[TISP_SENSORS];

/* the tables in use: normal or WDR */
#define TABLE_NOW(table) \
	u32 *table##_now[TISP_SENSORS] = { table[0], table[1] }

TABLE_NOW(sdns_grad_zx_thres_array);
TABLE_NOW(sdns_grad_zy_thres_array);
TABLE_NOW(sdns_std_thr1_array);
TABLE_NOW(sdns_std_thr2_array);
TABLE_NOW(sdns_h_s_1_array);
TABLE_NOW(sdns_h_s_2_array);
TABLE_NOW(sdns_h_s_3_array);
TABLE_NOW(sdns_h_s_4_array);
TABLE_NOW(sdns_h_s_5_array);
TABLE_NOW(sdns_h_s_6_array);
TABLE_NOW(sdns_h_s_7_array);
TABLE_NOW(sdns_h_s_8_array);
TABLE_NOW(sdns_h_s_9_array);
TABLE_NOW(sdns_h_s_10_array);
TABLE_NOW(sdns_h_s_11_array);
TABLE_NOW(sdns_h_s_12_array);
TABLE_NOW(sdns_h_s_13_array);
TABLE_NOW(sdns_h_s_14_array);
TABLE_NOW(sdns_h_s_15_array);
TABLE_NOW(sdns_h_s_16_array);
TABLE_NOW(sdns_sharpen_tt_opt_array);
TABLE_NOW(sdns_sp_uu_thres_array);
TABLE_NOW(sdns_sp_uu_stren_array);
TABLE_NOW(sdns_sp_mv_uu_thres_array);
TABLE_NOW(sdns_sp_mv_uu_stren_array);
TABLE_NOW(sdns_ave_thres_array);
TABLE_NOW(sdns_h_mv_wei);
TABLE_NOW(sdns_ave_fliter);

static u32 gain_old[TISP_SENSORS];
static u32 sdns_ratio[TISP_SENSORS];
static int sdns_wdr_en;		/* of the sensor that was set last */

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
};

static const struct tiz_module sdns_module = {
	.offset = offsetof(struct tisp_tuning, sdns_aa_mv_det_opt),
	.param = sdns_param,
	.param_num = ARRAY_SIZE(sdns_param),
	.intp = sdns_intp,
	.intp_num = ARRAY_SIZE(sdns_intp),
};

int tisp_sdns_grad_thres_opt_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE, sdns_aa_mv_det_opt[vi][0] | sdns_aa_mv_det_opt[vi][1] << 4);
	system_reg_write(SDNS_BASE + 0x4, sdns_grad_zx_thres_intp[vi] |
			sdns_grad_zy_thres_intp[vi] << 16);
	system_reg_write(SDNS_BASE + 0x8, sdns_aa_mv_det_opt[vi][2] |
			sdns_std_thr1_intp[vi] << 4 | sdns_std_thr2_intp[vi] << 16);

	return 0;
}

int tisp_sdns_h_mv_wei_opt_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0xc, sdns_h_mv_wei_now[vi][0] |
			sdns_h_mv_wei_now[vi][1] << 4 | sdns_h_mv_wei_now[vi][2] << 8 |
			sdns_h_mv_wei_now[vi][3] << 12);

	return 0;
}

int tisp_sdns_mv_seg_number_num_thres_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x10, sdns_aa_mv_det_opt[vi][3] |
			sdns_aa_mv_det_opt[vi][4] << 8);
	system_reg_write(SDNS_BASE + 0x14, sdns_mv_num_thr_5x5_intp[vi] |
			sdns_mv_num_thr_7x7_intp[vi] << 8 | sdns_mv_num_thr_9x9_intp[vi] << 16 |
			sdns_mv_num_thr_11x11_intp[vi] << 24);

	return 0;
}

int tisp_sdns_g_det_val_div_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x18, sdns_aa_mv_det_opt[vi][5] |
			sdns_aa_mv_det_opt[vi][6] << 24);

	return 0;
}

int tisp_sdns_r_s_mv_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 7; i++)
		system_reg_write(SDNS_BASE + 0x1c + i * 4, sdns_r_s[vi][2 * i] |
				sdns_r_s[vi][2 * i + 1] << 16);
	system_reg_write(SDNS_BASE + 0x38, sdns_r_s[vi][14]);
	for (i = 0; i < 7; i++)
		system_reg_write(SDNS_BASE + 0x3c + i * 4, sdns_r_mv[vi][2 * i] |
				sdns_r_mv[vi][2 * i + 1] << 16);
	system_reg_write(SDNS_BASE + 0x58, sdns_r_mv[vi][14]);

	return 0;
}

int tisp_sdns_h_s_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x5c, sdns_h_s_1_intp[vi] | sdns_h_s_2_intp[vi] << 8 |
			sdns_h_s_3_intp[vi] << 16 | sdns_h_s_4_intp[vi] << 24);
	system_reg_write(SDNS_BASE + 0x60, sdns_h_s_5_intp[vi] | sdns_h_s_6_intp[vi] << 8 |
			sdns_h_s_7_intp[vi] << 16 | sdns_h_s_8_intp[vi] << 24);
	system_reg_write(SDNS_BASE + 0x64, sdns_h_s_9_intp[vi] | sdns_h_s_10_intp[vi] << 8 |
			sdns_h_s_11_intp[vi] << 16 | sdns_h_s_12_intp[vi] << 24);
	system_reg_write(SDNS_BASE + 0x68, sdns_h_s_13_intp[vi] | sdns_h_s_14_intp[vi] << 8 |
			sdns_h_s_15_intp[vi] << 16 | sdns_h_s_16_intp[vi] << 24);

	return 0;
}

int tisp_sdns_h_mv_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x6c, sdns_h_mv_1_intp[vi] | sdns_h_mv_2_intp[vi] << 8 |
			sdns_h_mv_3_intp[vi] << 16 | sdns_h_mv_4_intp[vi] << 24);
	system_reg_write(SDNS_BASE + 0x70, sdns_h_mv_5_intp[vi] | sdns_h_mv_6_intp[vi] << 8 |
			sdns_h_mv_7_intp[vi] << 16 | sdns_h_mv_8_intp[vi] << 24);
	system_reg_write(SDNS_BASE + 0x74, sdns_h_mv_9_intp[vi] | sdns_h_mv_10_intp[vi] << 8 |
			sdns_h_mv_11_intp[vi] << 16 | sdns_h_mv_12_intp[vi] << 24);
	system_reg_write(SDNS_BASE + 0x78, sdns_h_mv_13_intp[vi] | sdns_h_mv_14_intp[vi] << 8 |
			sdns_h_mv_15_intp[vi] << 16 | sdns_h_mv_16_intp[vi] << 24);

	return 0;
}

int tisp_sdns_dark_light_tt_opt_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x7c, sdns_dark_thres_intp[vi] |
			sdns_light_thres_intp[vi] << 8 | sdns_h_val_max[vi] << 16 |
			sdns_sharpen_tt_opt_intp[vi] << 24);

	return 0;
}

int tisp_sdns_d_s1_thres_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 7; i++)
		system_reg_write(SDNS_BASE + 0x80 + i * 4, sdns_d_s1_thr[vi][2 * i] |
				sdns_d_s1_thr[vi][2 * i + 1] << 16);
	system_reg_write(SDNS_BASE + 0x9c, sdns_d_s1_thr[vi][14]);

	return 0;
}

int tisp_sdns_w_thres_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 8; i++)
		system_reg_write(SDNS_BASE + 0xa0 + i * 4, sdns_w_thr[vi][2 * i] |
				sdns_w_thr[vi][2 * i + 1] << 8);

	return 0;
}

int tisp_sdns_hls_en_ave_filter_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0xc0, sdns_ave_fliter_now[vi][0] |
			sdns_ave_fliter_now[vi][1] << 1 | sdns_ave_thres_intp[vi] << 4 |
			sdns_ave_fliter_now[vi][2] << 16);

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

int tisp_sdns_sp_std_en_seg_opt_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x260, sdns_sharpen_g_std[vi][0] |
			sdns_sharpen_g_std[vi][1] << 4);

	return 0;
}

int tisp_sdns_sp_uu_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x264, sdns_sp_uu_par[vi][0] |
			sdns_sp_uu_thres_intp[vi] << 8);
	system_reg_write(SDNS_BASE + 0x268, sdns_sp_uu_stren_intp[vi] |
			sdns_sp_uu_par[vi][1] << 16 | sdns_sp_uu_par[vi][2] << 24);
	system_reg_write(SDNS_BASE + 0x26c, sdns_sp_mv_uu_thres_intp[vi] |
			sdns_sp_mv_uu_stren_intp[vi] << 8);
	system_reg_write(SDNS_BASE + 0x270, sdns_sp_mv_wei_uu_value[vi][0] |
			sdns_sp_mv_wei_uu_value[vi][1] << 4 |
			sdns_sp_mv_wei_uu_value[vi][2] << 8 |
			sdns_sp_mv_wei_uu_value[vi][3] << 12);

	return 0;
}

int tisp_sdns_sp_v2_d_w_b_ll_hl_flat_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x274, sdns_sp_d_v2_sigma_win5_slope[vi][0] |
			sdns_sp_d_v2_win5_thres_intp[vi] << 8 |
			sdns_sp_d_v2_sigma_win5_slope[vi][1] << 16 |
			sdns_sp_d_wbhl_flat[vi][0] << 24);
	system_reg_write(SDNS_BASE + 0x278, sdns_sp_d_w_sp_stren_0_intp[vi] |
			sdns_sp_d_w_sp_stren_1_intp[vi] << 16);
	system_reg_write(SDNS_BASE + 0x27c, sdns_sp_d_w_sp_stren_2_intp[vi] |
			sdns_sp_d_w_sp_stren_3_intp[vi] << 16);
	system_reg_write(SDNS_BASE + 0x280, sdns_sp_d_wbhl_flat[vi][1] |
			sdns_sp_d_wbhl_flat[vi][2] << 16);
	system_reg_write(SDNS_BASE + 0x284, sdns_sp_d_b_sp_stren_0_intp[vi] |
			sdns_sp_d_b_sp_stren_1_intp[vi] << 16);
	system_reg_write(SDNS_BASE + 0x288, sdns_sp_d_b_sp_stren_2_intp[vi] |
			sdns_sp_d_b_sp_stren_3_intp[vi] << 16);
	system_reg_write(SDNS_BASE + 0x28c, sdns_sp_d_wbhl_flat[vi][3] |
			sdns_sp_d_wbhl_flat[vi][4] << 16);
	system_reg_write(SDNS_BASE + 0x290, sdns_sp_d_wbhl_flat[vi][5] |
			sdns_sp_d_wbhl_flat[vi][6] << 16);
	system_reg_write(SDNS_BASE + 0x294, sdns_sp_d_wbhl_flat[vi][7] |
			sdns_sp_d_flat_thres_intp[vi] << 16);
	system_reg_write(SDNS_BASE + 0x298, sdns_sp_d_wbhl_flat[vi][8] |
			sdns_sp_d_flat_stren_intp[vi] << 16);

	return 0;
}

int tisp_sdns_sp_ud_v2_v1_coef_w_wei_opt_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x29c, sdns_sp_ud_v2_1_coef[vi][0] |
			sdns_sp_ud_v2_1_coef[vi][1] << 4 | sdns_sp_ud_v2_1_coef[vi][2] << 8 |
			sdns_sp_ud_v2_1_coef[vi][3] << 12 | sdns_sp_ud_v2_1_coef[vi][4] << 16);
	system_reg_write(SDNS_BASE + 0x2a0, sdns_sp_ud_v2_1_coef[vi][5] |
			sdns_sp_ud_v2_1_coef[vi][6] << 8 | sdns_sp_ud_v2_1_coef[vi][7] << 12 |
			sdns_sp_ud_wbhl_flat[vi][0] << 16);

	return 0;
}

int tisp_sdns_sp_ud_w_stren_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x2a4, sdns_sp_ud_w_sp_stren_0_intp[vi] |
			sdns_sp_ud_w_sp_stren_1_intp[vi] << 16);
	system_reg_write(SDNS_BASE + 0x2a8, sdns_sp_ud_w_sp_stren_2_intp[vi] |
			sdns_sp_ud_w_sp_stren_3_intp[vi] << 16);

	return 0;
}

int tisp_sdns_sp_ud_w_limit_b_wei_opt_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x2ac, sdns_sp_ud_wbhl_flat[vi][1] |
			sdns_sp_ud_wbhl_flat[vi][2] << 16);

	return 0;
}

int tisp_sdns_sp_ud_b_stren_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x2b0, sdns_sp_ud_b_sp_stren_0_intp[vi] |
			sdns_sp_ud_b_sp_stren_1_intp[vi] << 16);
	system_reg_write(SDNS_BASE + 0x2b4, sdns_sp_ud_b_sp_stren_2_intp[vi] |
			sdns_sp_ud_b_sp_stren_3_intp[vi] << 16);

	return 0;
}

int tisp_sdns_sp_ud_b_limit_srd_ll_hl_flat_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x2b8, sdns_sp_ud_wbhl_flat[vi][3] |
			sdns_sp_ud_std_thres_intp[vi] << 16 |
			sdns_sp_ud_std_stren_intp[vi] << 24);
	system_reg_write(SDNS_BASE + 0x2bc, sdns_sp_ud_wbhl_flat[vi][4] |
			sdns_sp_ud_wbhl_flat[vi][5] << 8 | sdns_sp_ud_wbhl_flat[vi][6] << 16);
	system_reg_write(SDNS_BASE + 0x2c0, sdns_sp_ud_wbhl_flat[vi][7] |
			sdns_sp_ud_wbhl_flat[vi][8] << 8 |
			sdns_sp_ud_flat_thres_intp[vi] << 20);
	system_reg_write(SDNS_BASE + 0x2c4, sdns_sp_ud_wbhl_flat[vi][9] |
			sdns_sp_ud_flat_stren_intp[vi] << 16);

	return 0;
}

int tisp_sdns_sp_ud_stren_shift_opt_cfg(u8 vi)
{
	system_reg_write(SDNS_BASE + 0x2c8, sdns_sp_ud_wbhl_flat[vi][10]);

	return 0;
}

int tisp_sdns_sp_uu_np_array_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(SDNS_BASE + 0x2cc + i * 4, sdns_sp_uu_np_array[vi][4 * i] |
				sdns_sp_uu_np_array[vi][4 * i + 1] << 8 |
				sdns_sp_uu_np_array[vi][4 * i + 2] << 16 |
				sdns_sp_uu_np_array[vi][4 * i + 3] << 24);

	return 0;
}

int tisp_sdns_sp_d_w_wei_np_array_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 5; i++)
		system_reg_write(SDNS_BASE + 0x2dc + i * 4,
				sdns_sp_d_w_wei_np_array[vi][4 * i] |
				sdns_sp_d_w_wei_np_array[vi][4 * i + 1] << 8 |
				sdns_sp_d_w_wei_np_array[vi][4 * i + 2] << 16 |
				sdns_sp_d_w_wei_np_array[vi][4 * i + 3] << 24);
	system_reg_write(SDNS_BASE + 0x2f0, sdns_sp_d_w_wei_np_array[vi][20] |
			sdns_sp_d_w_wei_np_array[vi][21] << 8);

	return 0;
}

int tisp_sdns_sp_d_b_wei_np_array_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 5; i++)
		system_reg_write(SDNS_BASE + 0x2f4 + i * 4,
				sdns_sp_d_b_wei_np_array[vi][4 * i] |
				sdns_sp_d_b_wei_np_array[vi][4 * i + 1] << 8 |
				sdns_sp_d_b_wei_np_array[vi][4 * i + 2] << 16 |
				sdns_sp_d_b_wei_np_array[vi][4 * i + 3] << 24);
	system_reg_write(SDNS_BASE + 0x308, sdns_sp_d_b_wei_np_array[vi][20] |
			sdns_sp_d_b_wei_np_array[vi][21] << 8);

	return 0;
}

int tisp_sdns_sp_ud_w_wei_np_array_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 5; i++)
		system_reg_write(SDNS_BASE + 0x30c + i * 4,
				sdns_sp_ud_w_wei_np_array[vi][4 * i] |
				sdns_sp_ud_w_wei_np_array[vi][4 * i + 1] << 8 |
				sdns_sp_ud_w_wei_np_array[vi][4 * i + 2] << 16 |
				sdns_sp_ud_w_wei_np_array[vi][4 * i + 3] << 24);
	system_reg_write(SDNS_BASE + 0x320, sdns_sp_ud_w_wei_np_array[vi][20] |
			sdns_sp_ud_w_wei_np_array[vi][21] << 8);

	return 0;
}

int tisp_sdns_sp_ud_b_wei_np_array_cfg(u8 vi)
{
	int i;

	for (i = 0; i < 5; i++)
		system_reg_write(SDNS_BASE + 0x324 + i * 4,
				sdns_sp_ud_b_wei_np_array[vi][4 * i] |
				sdns_sp_ud_b_wei_np_array[vi][4 * i + 1] << 8 |
				sdns_sp_ud_b_wei_np_array[vi][4 * i + 2] << 16 |
				sdns_sp_ud_b_wei_np_array[vi][4 * i + 3] << 24);
	system_reg_write(SDNS_BASE + 0x338, sdns_sp_ud_b_wei_np_array[vi][20] |
			sdns_sp_ud_b_wei_np_array[vi][21] << 8);

	return 0;
}

int tisp_sdns_intp(u8 vi, u32 gain)
{
	tiz_interpolate(&sdns_module, vi, gain);

	return 0;
}

int tisp_sdns_all_reg_refresh(u8 vi, u32 gain)
{
	tisp_sdns_intp(vi, gain);
	tisp_sdns_grad_thres_opt_cfg(vi);
	tisp_sdns_h_mv_wei_opt_cfg(vi);
	tisp_sdns_mv_seg_number_num_thres_cfg(vi);
	tisp_sdns_g_det_val_div_cfg(vi);
	tisp_sdns_r_s_mv_cfg(vi);
	tisp_sdns_h_s_cfg(vi);
	tisp_sdns_h_mv_cfg(vi);
	tisp_sdns_dark_light_tt_opt_cfg(vi);
	tisp_sdns_d_s1_thres_cfg(vi);
	tisp_sdns_w_thres_cfg(vi);
	tisp_sdns_hls_en_ave_filter_cfg(vi);
	tisp_sdns_gaussian_y_cfg();
	tisp_sdns_gaussian_x_cfg();
	tisp_sdns_gaussian_k_cfg();
	tisp_sdns_h_line_cfg();
	tisp_sdns_sp_std_en_seg_opt_cfg(vi);
	tisp_sdns_sp_uu_cfg(vi);
	tisp_sdns_sp_v2_d_w_b_ll_hl_flat_cfg(vi);
	tisp_sdns_sp_ud_v2_v1_coef_w_wei_opt_cfg(vi);
	tisp_sdns_sp_ud_w_stren_cfg(vi);
	tisp_sdns_sp_ud_w_limit_b_wei_opt_cfg(vi);
	tisp_sdns_sp_ud_b_stren_cfg(vi);
	tisp_sdns_sp_ud_b_limit_srd_ll_hl_flat_cfg(vi);
	tisp_sdns_sp_ud_stren_shift_opt_cfg(vi);
	tisp_sdns_sp_uu_np_array_cfg(vi);
	tisp_sdns_sp_d_w_wei_np_array_cfg(vi);
	tisp_sdns_sp_d_b_wei_np_array_cfg(vi);
	tisp_sdns_sp_ud_w_wei_np_array_cfg(vi);
	tisp_sdns_sp_ud_b_wei_np_array_cfg(vi);
	system_reg_write(SDNS_UPDATE, 1);

	return 0;
}

int tisp_sdns_intp_reg_refresh(u8 vi, u32 gain)
{
	tisp_sdns_intp(vi, gain);
	tisp_sdns_grad_thres_opt_cfg(vi);
	tisp_sdns_mv_seg_number_num_thres_cfg(vi);
	tisp_sdns_h_s_cfg(vi);
	tisp_sdns_h_mv_cfg(vi);
	tisp_sdns_dark_light_tt_opt_cfg(vi);
	tisp_sdns_sp_uu_cfg(vi);
	tisp_sdns_sp_v2_d_w_b_ll_hl_flat_cfg(vi);
	tisp_sdns_sp_ud_w_stren_cfg(vi);
	tisp_sdns_sp_ud_b_stren_cfg(vi);
	tisp_sdns_sp_ud_b_limit_srd_ll_hl_flat_cfg(vi);

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_sdns_par_refresh(u8 vi, u32 gain, u32 step, int update)
{
	if (gain_old[vi] == TIZ_GAIN_NONE) {
		gain_old[vi] = gain;
		tisp_sdns_all_reg_refresh(vi, gain);
	} else if (tiz_absdiff(gain, gain_old[vi]) >= step) {
		gain_old[vi] = gain;
		tisp_sdns_intp_reg_refresh(vi, gain);
	}

	if (update == 1)
		system_reg_write(SDNS_UPDATE, 1);

	return 0;
}

int tisp_sdns_refresh(u8 vi, u32 gain)
{
	tisp_sdns_par_refresh(vi, gain, 256, 1);

	return 0;
}

/* to the registers, when the hardware turns to this sensor: what follows the gain */
void tisp_sdns_all_reg_cfg(u8 vi)
{
	tisp_sdns_grad_thres_opt_cfg(vi);
	tisp_sdns_mv_seg_number_num_thres_cfg(vi);
	tisp_sdns_h_s_cfg(vi);
	tisp_sdns_h_mv_cfg(vi);
	tisp_sdns_dark_light_tt_opt_cfg(vi);
	tisp_sdns_sp_uu_cfg(vi);
	tisp_sdns_sp_v2_d_w_b_ll_hl_flat_cfg(vi);
	tisp_sdns_sp_ud_w_stren_cfg(vi);
	tisp_sdns_sp_ud_b_stren_cfg(vi);
	tisp_sdns_sp_ud_b_limit_srd_ll_hl_flat_cfg(vi);
}

/* all parameters at once, for tiziano-params.c */
int tisp_sdns_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&sdns_module, vi, buf, size);
}

int tisp_sdns_param_array_set(u8 vi, void *buf)
{
	tiz_param_set(&sdns_module, vi, buf);
	tisp_sdns_all_reg_refresh(vi, gain_old[vi] + TIZ_GAIN_STEP);

	return 0;
}

int tisp_api_sdns_ratio_get(u8 vi)
{
	return sdns_ratio[vi];
}

/*
 * Strength of the filter, 128 is the tuned one.  The scaled values always
 * come from the tuned tables for WDR, and for the second sensor from the table
 * that follows the right one.
 */
int tisp_api_sdns_ratio_set(u8 vi, u32 ratio)
{
	const struct tiz_intp *t;
	const u32 *src;
	u32 v, room;
	int i;

	sdns_ratio[vi] = ratio;
	for (t = sdns_intp; t < sdns_intp + ARRAY_SIZE(sdns_intp); t++) {
		if (!t->ratio_max)
			continue;
		src = tiz_param_tuned(&sdns_module, vi, t->wdr_table) + vi * TIZ_GAIN_POINTS;
		for (i = 0; i < TIZ_GAIN_POINTS; i++) {
			v = src[i];
			if (ratio <= TIZ_RATIO_UNITY) {
				v = v * ratio >> 7;
			} else {
				room = v < t->ratio_max ? t->ratio_max - v : 0;
				v += room * (ratio - TIZ_RATIO_UNITY) >> 7;
			}
			t->now[vi][i] = v;
		}
	}

	return tisp_sdns_intp(vi, gain_old[vi] + TIZ_GAIN_STEP);
}

static void sdns_select_wdr(u8 vi, int en)
{
	tiz_select_wdr(&sdns_module, vi, en);
	sdns_h_mv_wei_now[vi] = en ? sdns_h_mv_wei_wdr[vi] : sdns_h_mv_wei[vi];
	sdns_ave_fliter_now[vi] = en ? sdns_ave_fliter_wdr[vi] : sdns_ave_fliter[vi];
}

int tisp_sdns_wdr_en(u8 vi, int en)
{
	sdns_wdr_en = en;
	sdns_select_wdr(vi, en);

	return tisp_api_sdns_ratio_set(vi, sdns_ratio[vi]);
}

int tiziano_sdns_params_refresh(u8 vi)
{
	tiz_param_load(&sdns_module, vi, TIZ_LOAD_ALL);
	if (sdns_ratio[vi] != TIZ_RATIO_UNITY)
		tisp_api_sdns_ratio_set(vi, sdns_ratio[vi]);

	return 0;
}

int tiziano_sdns_dn_params_refresh(u8 vi)
{
	tiziano_sdns_params_refresh(vi);
	tisp_sdns_all_reg_refresh(vi, gain_old[vi]);

	return 0;
}

int tisp_sdns_init(u8 vi)
{
	sdns_ratio[vi] = TIZ_RATIO_UNITY;
	sdns_select_wdr(vi, sdns_wdr_en);
	gain_old[vi] = TIZ_GAIN_NONE;
	tiziano_sdns_params_refresh(vi);
	tisp_sdns_par_refresh(vi, TIZ_GAIN_1X, TIZ_GAIN_1X, 1);

	return 0;
}
