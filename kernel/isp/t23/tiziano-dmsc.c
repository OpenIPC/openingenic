/*
 * Demosaicing (dmsc).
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

#define DMSC_BASE	0x4800
#define DMSC_UPDATE	(DMSC_BASE + 0x19c)

/* tuning parameters */
u32 dmsc_out_opt, dmsc_awb_gain_array[3], dmsc_dir_con_par_array[6],
	dmsc_win5_hv_edge_thres_1_array[9], dmsc_win5_hv_edge_thres_2_array[9],
	dmsc_hv_edge_thres_1_array[9], dmsc_hv_edge_thres_2_array[9],
	dmsc_hv_edge_stren_array[9], dmsc_aa_edge_thres_1_array[9],
	dmsc_aa_edge_thres_2_array[9], dmsc_aa_edge_stren_array[9],
	dmsc_hvaa_edge_thres_1_array[9], dmsc_hvaa_edge_thres_2_array[9],
	dmsc_hvaa_edge_stren_array[9], dmsc_uu_con_par_array[2],
	dmsc_uu_full_en_array[2], dmsc_g_std_stren_array[9], dmsc_uu_thres_array[9],
	dmsc_uu_stren_array[9], dmsc_alias_con_par_array[3], dmsc_alias_stren_array[9],
	dmsc_alias_thres_1_array[9], dmsc_alias_thres_2_array[9],
	dmsc_nor_con_par_array[2], dmsc_nor_alias_blur_thres_array[9],
	dmsc_nor_alias_blur_stren_array[9], dmsc_nor_uu_wei_stren_array[9],
	dmsc_alias_dir_diff_thres_rb_array[9], dmsc_alias_dir_diff_thres_g_array[9],
	dmsc_alias_dir_intp_sp_stren_array[9], dmsc_alias_fusion_thres_1_array[9],
	dmsc_alias_fusion_thres_2_array[9], dmsc_alias_fusion_alpha_array[9],
	dmsc_alias_fusion_slope_2, dmsc_sp_nor_alias_thres_array[9],
	dmsc_sp_d_con_array[2], dmsc_sp_d_con_0_array[2], dmsc_sp_d_limit_array[2],
	dmsc_sp_d_flat_thres_array[9], dmsc_sp_d_flat_stren_array[9],
	dmsc_sp_d_flat_slope_array[9], dmsc_sp_d_v2_win5_thres_array[9],
	dmsc_sp_d_v2_sigma_1_array[9], dmsc_sp_d_dir_sigma_array[9],
	dmsc_sp_d_dir_thres_array[9], dmsc_sp_d_w_sp_stren_array[9],
	dmsc_sp_d_b_sp_stren_array[9], dmsc_sp_d_ll_thres_array[9],
	dmsc_sp_d_ll_stren_array[9], dmsc_sp_d_hl_thres_array[9],
	dmsc_sp_d_hl_stren_array[9], dmsc_sp_d_oe_stren_array[9],
	dmsc_sp_ud_con_0_array[17], dmsc_sp_ud_limit_array[2],
	dmsc_sp_ud_flat_thres_array[9], dmsc_sp_ud_flat_stren_array[9],
	dmsc_sp_ud_flat_slope_array[9], dmsc_sp_ud_v2_sigma_1_array[9],
	dmsc_sp_ud_w_sp_stren_array[9], dmsc_sp_ud_b_sp_stren_array[9],
	dmsc_sp_ud_std_thres_array[9], dmsc_sp_ud_std_stren_array[9],
	dmsc_sp_ud_ll_thres_array[9], dmsc_sp_ud_ll_stren_array[9],
	dmsc_sp_ud_hl_thres_array[9], dmsc_sp_ud_hl_stren_array[9],
	dmsc_sp_ud_oe_stren_array[9], dmsc_sp_ud_g_lap_3_array[2],
	dmsc_sp_ud_g_lap_3_std_thres_array[9], dmsc_sp_ud_g_lap_3_std_stren_array[9],
	dmsc_fc_en_array[2], dmsc_fc_slope_array[5], dmsc_fc_alias_stren_array[9],
	dmsc_fc_alias_thres_array[9], dmsc_fc_t1_stren_array[9],
	dmsc_fc_t1_g_std_low_array[9], dmsc_fc_t1_g_std_high_array[9],
	dmsc_fc_t1_sat_low_array[9], dmsc_fc_t1_sat_high_array[9],
	dmsc_fc_t1_lum_low_array[9], dmsc_fc_t1_lum_high_array[9],
	dmsc_fc_t1_h_value_array[9], dmsc_fc_t1_h_range_array[9],
	dmsc_fc_t2_stren_array[9], dmsc_fc_t2_g_std_low_array[9],
	dmsc_fc_t2_g_std_high_array[9], dmsc_fc_t2_sat_low_array[9],
	dmsc_fc_t2_sat_high_array[9], dmsc_fc_t2_lum_low_array[9],
	dmsc_fc_t2_lum_high_array[9], dmsc_fc_t2_h_value_array[9],
	dmsc_fc_t2_h_range_array[9], dmsc_fc_oe_value_thres_array[9],
	dmsc_fc_oe_num_thres_array[9], dmsc_fc_oe_stren_array[9],
	dmsc_fc_oe_h_low_array[9], dmsc_fc_oe_h_diff_array[9],
	dmsc_fc_oe_sat_low_array[9], dmsc_fc_oe_sat_high_array[9],
	dmsc_fc_lum_thres_array[9], dmsc_fc_lum_stren_array[9],
	dmsc_deir_con_par_array[3], dmsc_deir_rgb_oe_h_array[9],
	dmsc_deir_rgb_oe_l_array[9], dmsc_deir_ir_oe_h_array[9],
	dmsc_deir_ir_oe_l_array[9], dmsc_deir_fusion_thres_array[9],
	dmsc_deir_fusion_stren_array[9], dmsc_deir_r_array[8], dmsc_deir_g_array[8],
	dmsc_deir_b_array[8], dmsc_h_gain_con_array[7], dmsc_h_gain_p1_value_array[9],
	dmsc_h_gain_p1_range_array[9], dmsc_h_gain_p1_stren_array[9],
	dmsc_h_gain_p2_value_array[9], dmsc_h_gain_p2_range_array[9],
	dmsc_h_gain_p2_stren_array[9], dmsc_h_gain_p3_value_array[9],
	dmsc_h_gain_p3_range_array[9], dmsc_h_gain_p3_stren_array[9],
	dmsc_uu_np_0_array[9], dmsc_uu_np_1_array[9], dmsc_uu_np_2_array[9],
	dmsc_uu_np_3_array[9], dmsc_uu_np_4_array[9], dmsc_uu_np_5_array[9],
	dmsc_uu_np_6_array[9], dmsc_uu_np_7_array[9], dmsc_uu_np_8_array[9],
	dmsc_uu_np_9_array[9], dmsc_uu_np_10_array[9], dmsc_uu_np_11_array[9],
	dmsc_uu_np_12_array[9], dmsc_uu_np_13_array[9], dmsc_uu_np_14_array[9],
	dmsc_uu_np_15_array[9], dmsc_sp_d_wei_np_0_array[9],
	dmsc_sp_d_wei_np_1_array[9], dmsc_sp_d_wei_np_2_array[9],
	dmsc_sp_d_wei_np_3_array[9], dmsc_sp_d_wei_np_4_array[9],
	dmsc_sp_d_wei_np_5_array[9], dmsc_sp_d_wei_np_6_array[9],
	dmsc_sp_d_wei_np_7_array[9], dmsc_sp_d_wei_np_8_array[9],
	dmsc_sp_d_wei_np_9_array[9], dmsc_sp_d_wei_np_10_array[9],
	dmsc_sp_d_wei_np_11_array[9], dmsc_sp_d_wei_np_12_array[9],
	dmsc_sp_d_wei_np_13_array[9], dmsc_sp_d_wei_np_14_array[9],
	dmsc_sp_d_wei_np_15_array[9], dmsc_sp_d_wei_np_16_array[9],
	dmsc_sp_d_wei_np_17_array[9], dmsc_sp_d_wei_np_18_array[9],
	dmsc_sp_d_wei_np_19_array[9], dmsc_sp_d_wei_np_20_array[9],
	dmsc_sp_d_wei_np_21_array[9], dmsc_sp_d_wei_np_22_array[9],
	dmsc_sp_d_wei_np_23_array[9], dmsc_sp_d_wei_np_24_array[9],
	dmsc_sp_d_wei_np_25_array[9], dmsc_sp_d_wei_np_26_array[9],
	dmsc_sp_d_wei_np_27_array[9], dmsc_sp_d_wei_np_28_array[9],
	dmsc_sp_d_wei_np_29_array[9], dmsc_sp_d_wei_np_30_array[9],
	dmsc_sp_d_wei_np_31_array[9], dmsc_sp_ud_wei_np_0_array[9],
	dmsc_sp_ud_wei_np_1_array[9], dmsc_sp_ud_wei_np_2_array[9],
	dmsc_sp_ud_wei_np_3_array[9], dmsc_sp_ud_wei_np_4_array[9],
	dmsc_sp_ud_wei_np_5_array[9], dmsc_sp_ud_wei_np_6_array[9],
	dmsc_sp_ud_wei_np_7_array[9], dmsc_sp_ud_wei_np_8_array[9],
	dmsc_sp_ud_wei_np_9_array[9], dmsc_sp_ud_wei_np_10_array[9],
	dmsc_sp_ud_wei_np_11_array[9], dmsc_sp_ud_wei_np_12_array[9],
	dmsc_sp_ud_wei_np_13_array[9], dmsc_sp_ud_wei_np_14_array[9],
	dmsc_sp_ud_wei_np_15_array[9], dmsc_sp_ud_wei_np_16_array[9],
	dmsc_sp_ud_wei_np_17_array[9], dmsc_sp_ud_wei_np_18_array[9],
	dmsc_sp_ud_wei_np_19_array[9], dmsc_sp_ud_wei_np_20_array[9],
	dmsc_sp_ud_wei_np_21_array[9], dmsc_sp_ud_wei_np_22_array[9],
	dmsc_sp_ud_wei_np_23_array[9], dmsc_sp_ud_wei_np_24_array[9],
	dmsc_sp_ud_wei_np_25_array[9], dmsc_sp_ud_wei_np_26_array[9],
	dmsc_sp_ud_wei_np_27_array[9], dmsc_sp_ud_wei_np_28_array[9],
	dmsc_sp_ud_wei_np_29_array[9], dmsc_sp_ud_wei_np_30_array[9],
	dmsc_sp_ud_wei_np_31_array[9], dmsc_r_gain_0_array[9], dmsc_r_gain_1_array[9],
	dmsc_r_gain_2_array[9], dmsc_r_gain_3_array[9], dmsc_r_gain_4_array[9],
	dmsc_r_gain_5_array[9], dmsc_r_gain_6_array[9], dmsc_r_gain_7_array[9],
	dmsc_r_gain_8_array[9], dmsc_r_gain_9_array[9], dmsc_r_gain_10_array[9],
	dmsc_r_gain_11_array[9], dmsc_r_gain_12_array[9], dmsc_r_gain_13_array[9],
	dmsc_g_gain_0_array[9], dmsc_g_gain_1_array[9], dmsc_g_gain_2_array[9],
	dmsc_g_gain_3_array[9], dmsc_g_gain_4_array[9], dmsc_g_gain_5_array[9],
	dmsc_g_gain_6_array[9], dmsc_g_gain_7_array[9], dmsc_g_gain_8_array[9],
	dmsc_g_gain_9_array[9], dmsc_g_gain_10_array[9], dmsc_g_gain_11_array[9],
	dmsc_g_gain_12_array[9], dmsc_g_gain_13_array[9], dmsc_b_gain_0_array[9],
	dmsc_b_gain_1_array[9], dmsc_b_gain_2_array[9], dmsc_b_gain_3_array[9],
	dmsc_b_gain_4_array[9], dmsc_b_gain_5_array[9], dmsc_b_gain_6_array[9],
	dmsc_b_gain_7_array[9], dmsc_b_gain_8_array[9], dmsc_b_gain_9_array[9],
	dmsc_b_gain_10_array[9], dmsc_b_gain_11_array[9], dmsc_b_gain_12_array[9],
	dmsc_b_gain_13_array[9];

/* the interpolated ones at the current gain */
u32 dmsc_win5_hv_edge_thres_1_intp, dmsc_win5_hv_edge_thres_2_intp,
	dmsc_hv_edge_thres_1_intp, dmsc_hv_edge_thres_2_intp, dmsc_hv_edge_stren_intp,
	dmsc_aa_edge_thres_1_intp, dmsc_aa_edge_thres_2_intp, dmsc_aa_edge_stren_intp,
	dmsc_hvaa_edge_thres_1_intp, dmsc_hvaa_edge_thres_2_intp,
	dmsc_hvaa_edge_stren_intp, dmsc_g_std_stren_intp, dmsc_uu_thres_intp,
	dmsc_uu_stren_intp, dmsc_alias_stren_intp, dmsc_alias_thres_1_intp,
	dmsc_alias_thres_2_intp, dmsc_nor_alias_blur_thres_intp,
	dmsc_nor_alias_blur_stren_intp, dmsc_nor_uu_wei_stren_intp,
	dmsc_alias_dir_diff_thres_rb_intp, dmsc_alias_dir_diff_thres_g_intp,
	dmsc_alias_dir_intp_sp_stren_intp, dmsc_alias_fusion_thres_1_intp,
	dmsc_alias_fusion_thres_2_intp, dmsc_alias_fusion_alpha_intp,
	dmsc_sp_nor_alias_thres_intp, dmsc_sp_d_flat_thres_intp,
	dmsc_sp_d_flat_stren_intp, dmsc_sp_d_flat_slope_intp,
	dmsc_sp_d_v2_win5_thres_intp, dmsc_sp_d_v2_sigma_1_intp,
	dmsc_sp_d_dir_sigma_intp, dmsc_sp_d_dir_thres_intp, dmsc_sp_d_w_sp_stren_intp,
	dmsc_sp_d_b_sp_stren_intp, dmsc_sp_d_ll_thres_intp, dmsc_sp_d_ll_stren_intp,
	dmsc_sp_d_hl_thres_intp, dmsc_sp_d_hl_stren_intp, dmsc_sp_d_oe_stren_intp,
	dmsc_sp_ud_flat_thres_intp, dmsc_sp_ud_flat_stren_intp,
	dmsc_sp_ud_flat_slope_intp, dmsc_sp_ud_v2_sigma_1_intp,
	dmsc_sp_ud_w_sp_stren_intp, dmsc_sp_ud_b_sp_stren_intp,
	dmsc_sp_ud_std_thres_intp, dmsc_sp_ud_std_stren_intp, dmsc_sp_ud_ll_thres_intp,
	dmsc_sp_ud_ll_stren_intp, dmsc_sp_ud_hl_thres_intp, dmsc_sp_ud_hl_stren_intp,
	dmsc_sp_ud_oe_stren_intp, dmsc_sp_ud_g_lap_3_std_thres_intp,
	dmsc_sp_ud_g_lap_3_std_stren_intp, dmsc_fc_alias_stren_intp,
	dmsc_fc_alias_thres_intp, dmsc_fc_t1_stren_intp, dmsc_fc_t1_g_std_low_intp,
	dmsc_fc_t1_g_std_high_intp, dmsc_fc_t1_sat_low_intp, dmsc_fc_t1_sat_high_intp,
	dmsc_fc_t1_lum_low_intp, dmsc_fc_t1_lum_high_intp, dmsc_fc_t1_h_value_intp,
	dmsc_fc_t1_h_range_intp, dmsc_fc_t2_stren_intp, dmsc_fc_t2_g_std_low_intp,
	dmsc_fc_t2_g_std_high_intp, dmsc_fc_t2_sat_low_intp, dmsc_fc_t2_sat_high_intp,
	dmsc_fc_t2_lum_low_intp, dmsc_fc_t2_lum_high_intp, dmsc_fc_t2_h_value_intp,
	dmsc_fc_t2_h_range_intp, dmsc_fc_oe_value_thres_intp, dmsc_fc_oe_num_thres_intp,
	dmsc_fc_oe_stren_intp, dmsc_fc_oe_h_low_intp, dmsc_fc_oe_h_diff_intp,
	dmsc_fc_oe_sat_low_intp, dmsc_fc_oe_sat_high_intp, dmsc_fc_lum_thres_intp,
	dmsc_fc_lum_stren_intp, dmsc_deir_rgb_oe_h_intp, dmsc_deir_rgb_oe_l_intp,
	dmsc_deir_ir_oe_h_intp, dmsc_deir_ir_oe_l_intp, dmsc_deir_fusion_thres_intp,
	dmsc_deir_fusion_stren_intp, dmsc_h_gain_p1_value_intp,
	dmsc_h_gain_p1_range_intp, dmsc_h_gain_p1_stren_intp, dmsc_h_gain_p2_value_intp,
	dmsc_h_gain_p2_range_intp, dmsc_h_gain_p2_stren_intp, dmsc_h_gain_p3_value_intp,
	dmsc_h_gain_p3_range_intp, dmsc_h_gain_p3_stren_intp, dmsc_uu_np_0_intp,
	dmsc_uu_np_1_intp, dmsc_uu_np_2_intp, dmsc_uu_np_3_intp, dmsc_uu_np_4_intp,
	dmsc_uu_np_5_intp, dmsc_uu_np_6_intp, dmsc_uu_np_7_intp, dmsc_uu_np_8_intp,
	dmsc_uu_np_9_intp, dmsc_uu_np_10_intp, dmsc_uu_np_11_intp, dmsc_uu_np_12_intp,
	dmsc_uu_np_13_intp, dmsc_uu_np_14_intp, dmsc_uu_np_15_intp,
	dmsc_sp_d_wei_np_0_intp, dmsc_sp_d_wei_np_1_intp, dmsc_sp_d_wei_np_2_intp,
	dmsc_sp_d_wei_np_3_intp, dmsc_sp_d_wei_np_4_intp, dmsc_sp_d_wei_np_5_intp,
	dmsc_sp_d_wei_np_6_intp, dmsc_sp_d_wei_np_7_intp, dmsc_sp_d_wei_np_8_intp,
	dmsc_sp_d_wei_np_9_intp, dmsc_sp_d_wei_np_10_intp, dmsc_sp_d_wei_np_11_intp,
	dmsc_sp_d_wei_np_12_intp, dmsc_sp_d_wei_np_13_intp, dmsc_sp_d_wei_np_14_intp,
	dmsc_sp_d_wei_np_15_intp, dmsc_sp_d_wei_np_16_intp, dmsc_sp_d_wei_np_17_intp,
	dmsc_sp_d_wei_np_18_intp, dmsc_sp_d_wei_np_19_intp, dmsc_sp_d_wei_np_20_intp,
	dmsc_sp_d_wei_np_21_intp, dmsc_sp_d_wei_np_22_intp, dmsc_sp_d_wei_np_23_intp,
	dmsc_sp_d_wei_np_24_intp, dmsc_sp_d_wei_np_25_intp, dmsc_sp_d_wei_np_26_intp,
	dmsc_sp_d_wei_np_27_intp, dmsc_sp_d_wei_np_28_intp, dmsc_sp_d_wei_np_29_intp,
	dmsc_sp_d_wei_np_30_intp, dmsc_sp_d_wei_np_31_intp, dmsc_sp_ud_wei_np_0_intp,
	dmsc_sp_ud_wei_np_1_intp, dmsc_sp_ud_wei_np_2_intp, dmsc_sp_ud_wei_np_3_intp,
	dmsc_sp_ud_wei_np_4_intp, dmsc_sp_ud_wei_np_5_intp, dmsc_sp_ud_wei_np_6_intp,
	dmsc_sp_ud_wei_np_7_intp, dmsc_sp_ud_wei_np_8_intp, dmsc_sp_ud_wei_np_9_intp,
	dmsc_sp_ud_wei_np_10_intp, dmsc_sp_ud_wei_np_11_intp, dmsc_sp_ud_wei_np_12_intp,
	dmsc_sp_ud_wei_np_13_intp, dmsc_sp_ud_wei_np_14_intp, dmsc_sp_ud_wei_np_15_intp,
	dmsc_sp_ud_wei_np_16_intp, dmsc_sp_ud_wei_np_17_intp, dmsc_sp_ud_wei_np_18_intp,
	dmsc_sp_ud_wei_np_19_intp, dmsc_sp_ud_wei_np_20_intp, dmsc_sp_ud_wei_np_21_intp,
	dmsc_sp_ud_wei_np_22_intp, dmsc_sp_ud_wei_np_23_intp, dmsc_sp_ud_wei_np_24_intp,
	dmsc_sp_ud_wei_np_25_intp, dmsc_sp_ud_wei_np_26_intp, dmsc_sp_ud_wei_np_27_intp,
	dmsc_sp_ud_wei_np_28_intp, dmsc_sp_ud_wei_np_29_intp, dmsc_sp_ud_wei_np_30_intp,
	dmsc_sp_ud_wei_np_31_intp, dmsc_r_gain_0_intp, dmsc_r_gain_1_intp,
	dmsc_r_gain_2_intp, dmsc_r_gain_3_intp, dmsc_r_gain_4_intp, dmsc_r_gain_5_intp,
	dmsc_r_gain_6_intp, dmsc_r_gain_7_intp, dmsc_r_gain_8_intp, dmsc_r_gain_9_intp,
	dmsc_r_gain_10_intp, dmsc_r_gain_11_intp, dmsc_r_gain_12_intp,
	dmsc_r_gain_13_intp, dmsc_g_gain_0_intp, dmsc_g_gain_1_intp, dmsc_g_gain_2_intp,
	dmsc_g_gain_3_intp, dmsc_g_gain_4_intp, dmsc_g_gain_5_intp, dmsc_g_gain_6_intp,
	dmsc_g_gain_7_intp, dmsc_g_gain_8_intp, dmsc_g_gain_9_intp, dmsc_g_gain_10_intp,
	dmsc_g_gain_11_intp, dmsc_g_gain_12_intp, dmsc_g_gain_13_intp,
	dmsc_b_gain_0_intp, dmsc_b_gain_1_intp, dmsc_b_gain_2_intp, dmsc_b_gain_3_intp,
	dmsc_b_gain_4_intp, dmsc_b_gain_5_intp, dmsc_b_gain_6_intp, dmsc_b_gain_7_intp,
	dmsc_b_gain_8_intp, dmsc_b_gain_9_intp, dmsc_b_gain_10_intp,
	dmsc_b_gain_11_intp, dmsc_b_gain_12_intp, dmsc_b_gain_13_intp;

static u32 gain_old = TIZ_GAIN_NONE;
static u8 dmsc_ratio = TIZ_RATIO_UNITY;

static const struct tiz_param dmsc_param[] = {
	TIZ_PARAM(dmsc_out_opt),
	TIZ_PARAM(dmsc_awb_gain_array),
	TIZ_PARAM(dmsc_dir_con_par_array),
	TIZ_PARAM(dmsc_win5_hv_edge_thres_1_array),
	TIZ_PARAM(dmsc_win5_hv_edge_thres_2_array),
	TIZ_PARAM(dmsc_hv_edge_thres_1_array),
	TIZ_PARAM(dmsc_hv_edge_thres_2_array),
	TIZ_PARAM(dmsc_hv_edge_stren_array),
	TIZ_PARAM(dmsc_aa_edge_thres_1_array),
	TIZ_PARAM(dmsc_aa_edge_thres_2_array),
	TIZ_PARAM(dmsc_aa_edge_stren_array),
	TIZ_PARAM(dmsc_hvaa_edge_thres_1_array),
	TIZ_PARAM(dmsc_hvaa_edge_thres_2_array),
	TIZ_PARAM(dmsc_hvaa_edge_stren_array),
	TIZ_PARAM(dmsc_uu_con_par_array),
	TIZ_PARAM(dmsc_uu_full_en_array),
	TIZ_PARAM(dmsc_g_std_stren_array),
	TIZ_PARAM(dmsc_uu_thres_array),
	TIZ_PARAM(dmsc_uu_stren_array),
	TIZ_PARAM(dmsc_alias_con_par_array),
	TIZ_PARAM(dmsc_alias_stren_array),
	TIZ_PARAM(dmsc_alias_thres_1_array),
	TIZ_PARAM(dmsc_alias_thres_2_array),
	TIZ_PARAM(dmsc_nor_con_par_array),
	TIZ_PARAM(dmsc_nor_alias_blur_thres_array),
	TIZ_PARAM(dmsc_nor_alias_blur_stren_array),
	TIZ_PARAM(dmsc_nor_uu_wei_stren_array),
	TIZ_PARAM(dmsc_alias_dir_diff_thres_rb_array),
	TIZ_PARAM(dmsc_alias_dir_diff_thres_g_array),
	TIZ_PARAM(dmsc_alias_dir_intp_sp_stren_array),
	TIZ_PARAM(dmsc_alias_fusion_thres_1_array),
	TIZ_PARAM(dmsc_alias_fusion_thres_2_array),
	TIZ_PARAM(dmsc_alias_fusion_alpha_array),
	TIZ_PARAM(dmsc_alias_fusion_slope_2),
	TIZ_PARAM(dmsc_sp_nor_alias_thres_array),
	TIZ_PARAM(dmsc_sp_d_con_array),
	TIZ_PARAM(dmsc_sp_d_con_0_array),
	TIZ_PARAM(dmsc_sp_d_limit_array),
	TIZ_PARAM(dmsc_sp_d_flat_thres_array),
	TIZ_PARAM(dmsc_sp_d_flat_stren_array),
	TIZ_PARAM(dmsc_sp_d_flat_slope_array),
	TIZ_PARAM(dmsc_sp_d_v2_win5_thres_array),
	TIZ_PARAM(dmsc_sp_d_v2_sigma_1_array),
	TIZ_PARAM(dmsc_sp_d_dir_sigma_array),
	TIZ_PARAM(dmsc_sp_d_dir_thres_array),
	TIZ_PARAM(dmsc_sp_d_w_sp_stren_array),
	TIZ_PARAM(dmsc_sp_d_b_sp_stren_array),
	TIZ_PARAM(dmsc_sp_d_ll_thres_array),
	TIZ_PARAM(dmsc_sp_d_ll_stren_array),
	TIZ_PARAM(dmsc_sp_d_hl_thres_array),
	TIZ_PARAM(dmsc_sp_d_hl_stren_array),
	TIZ_PARAM(dmsc_sp_d_oe_stren_array),
	TIZ_PARAM(dmsc_sp_ud_con_0_array),
	TIZ_PARAM(dmsc_sp_ud_limit_array),
	TIZ_PARAM(dmsc_sp_ud_flat_thres_array),
	TIZ_PARAM(dmsc_sp_ud_flat_stren_array),
	TIZ_PARAM(dmsc_sp_ud_flat_slope_array),
	TIZ_PARAM(dmsc_sp_ud_v2_sigma_1_array),
	TIZ_PARAM(dmsc_sp_ud_w_sp_stren_array),
	TIZ_PARAM(dmsc_sp_ud_b_sp_stren_array),
	TIZ_PARAM(dmsc_sp_ud_std_thres_array),
	TIZ_PARAM(dmsc_sp_ud_std_stren_array),
	TIZ_PARAM(dmsc_sp_ud_ll_thres_array),
	TIZ_PARAM(dmsc_sp_ud_ll_stren_array),
	TIZ_PARAM(dmsc_sp_ud_hl_thres_array),
	TIZ_PARAM(dmsc_sp_ud_hl_stren_array),
	TIZ_PARAM(dmsc_sp_ud_oe_stren_array),
	TIZ_PARAM(dmsc_sp_ud_g_lap_3_array),
	TIZ_PARAM(dmsc_sp_ud_g_lap_3_std_thres_array),
	TIZ_PARAM(dmsc_sp_ud_g_lap_3_std_stren_array),
	TIZ_PARAM(dmsc_fc_en_array),
	TIZ_PARAM(dmsc_fc_slope_array),
	TIZ_PARAM(dmsc_fc_alias_stren_array),
	TIZ_PARAM(dmsc_fc_alias_thres_array),
	TIZ_PARAM(dmsc_fc_t1_stren_array),
	TIZ_PARAM(dmsc_fc_t1_g_std_low_array),
	TIZ_PARAM(dmsc_fc_t1_g_std_high_array),
	TIZ_PARAM(dmsc_fc_t1_sat_low_array),
	TIZ_PARAM(dmsc_fc_t1_sat_high_array),
	TIZ_PARAM(dmsc_fc_t1_lum_low_array),
	TIZ_PARAM(dmsc_fc_t1_lum_high_array),
	TIZ_PARAM(dmsc_fc_t1_h_value_array),
	TIZ_PARAM(dmsc_fc_t1_h_range_array),
	TIZ_PARAM(dmsc_fc_t2_stren_array),
	TIZ_PARAM(dmsc_fc_t2_g_std_low_array),
	TIZ_PARAM(dmsc_fc_t2_g_std_high_array),
	TIZ_PARAM(dmsc_fc_t2_sat_low_array),
	TIZ_PARAM(dmsc_fc_t2_sat_high_array),
	TIZ_PARAM(dmsc_fc_t2_lum_low_array),
	TIZ_PARAM(dmsc_fc_t2_lum_high_array),
	TIZ_PARAM(dmsc_fc_t2_h_value_array),
	TIZ_PARAM(dmsc_fc_t2_h_range_array),
	TIZ_PARAM(dmsc_fc_oe_value_thres_array),
	TIZ_PARAM(dmsc_fc_oe_num_thres_array),
	TIZ_PARAM(dmsc_fc_oe_stren_array),
	TIZ_PARAM(dmsc_fc_oe_h_low_array),
	TIZ_PARAM(dmsc_fc_oe_h_diff_array),
	TIZ_PARAM(dmsc_fc_oe_sat_low_array),
	TIZ_PARAM(dmsc_fc_oe_sat_high_array),
	TIZ_PARAM(dmsc_fc_lum_thres_array),
	TIZ_PARAM(dmsc_fc_lum_stren_array),
	TIZ_PARAM(dmsc_deir_con_par_array),
	TIZ_PARAM(dmsc_deir_rgb_oe_h_array),
	TIZ_PARAM(dmsc_deir_rgb_oe_l_array),
	TIZ_PARAM(dmsc_deir_ir_oe_h_array),
	TIZ_PARAM(dmsc_deir_ir_oe_l_array),
	TIZ_PARAM(dmsc_deir_fusion_thres_array),
	TIZ_PARAM(dmsc_deir_fusion_stren_array),
	TIZ_PARAM(dmsc_deir_r_array),
	TIZ_PARAM(dmsc_deir_g_array),
	TIZ_PARAM(dmsc_deir_b_array),
	TIZ_PARAM(dmsc_h_gain_con_array),
	TIZ_PARAM(dmsc_h_gain_p1_value_array),
	TIZ_PARAM(dmsc_h_gain_p1_range_array),
	TIZ_PARAM(dmsc_h_gain_p1_stren_array),
	TIZ_PARAM(dmsc_h_gain_p2_value_array),
	TIZ_PARAM(dmsc_h_gain_p2_range_array),
	TIZ_PARAM(dmsc_h_gain_p2_stren_array),
	TIZ_PARAM(dmsc_h_gain_p3_value_array),
	TIZ_PARAM(dmsc_h_gain_p3_range_array),
	TIZ_PARAM(dmsc_h_gain_p3_stren_array),
	TIZ_PARAM(dmsc_uu_np_0_array),
	TIZ_PARAM(dmsc_uu_np_1_array),
	TIZ_PARAM(dmsc_uu_np_2_array),
	TIZ_PARAM(dmsc_uu_np_3_array),
	TIZ_PARAM(dmsc_uu_np_4_array),
	TIZ_PARAM(dmsc_uu_np_5_array),
	TIZ_PARAM(dmsc_uu_np_6_array),
	TIZ_PARAM(dmsc_uu_np_7_array),
	TIZ_PARAM(dmsc_uu_np_8_array),
	TIZ_PARAM(dmsc_uu_np_9_array),
	TIZ_PARAM(dmsc_uu_np_10_array),
	TIZ_PARAM(dmsc_uu_np_11_array),
	TIZ_PARAM(dmsc_uu_np_12_array),
	TIZ_PARAM(dmsc_uu_np_13_array),
	TIZ_PARAM(dmsc_uu_np_14_array),
	TIZ_PARAM(dmsc_uu_np_15_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_0_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_1_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_2_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_3_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_4_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_5_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_6_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_7_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_8_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_9_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_10_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_11_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_12_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_13_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_14_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_15_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_16_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_17_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_18_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_19_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_20_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_21_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_22_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_23_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_24_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_25_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_26_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_27_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_28_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_29_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_30_array),
	TIZ_PARAM(dmsc_sp_d_wei_np_31_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_0_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_1_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_2_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_3_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_4_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_5_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_6_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_7_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_8_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_9_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_10_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_11_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_12_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_13_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_14_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_15_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_16_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_17_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_18_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_19_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_20_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_21_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_22_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_23_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_24_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_25_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_26_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_27_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_28_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_29_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_30_array),
	TIZ_PARAM(dmsc_sp_ud_wei_np_31_array),
	TIZ_PARAM(dmsc_r_gain_0_array),
	TIZ_PARAM(dmsc_r_gain_1_array),
	TIZ_PARAM(dmsc_r_gain_2_array),
	TIZ_PARAM(dmsc_r_gain_3_array),
	TIZ_PARAM(dmsc_r_gain_4_array),
	TIZ_PARAM(dmsc_r_gain_5_array),
	TIZ_PARAM(dmsc_r_gain_6_array),
	TIZ_PARAM(dmsc_r_gain_7_array),
	TIZ_PARAM(dmsc_r_gain_8_array),
	TIZ_PARAM(dmsc_r_gain_9_array),
	TIZ_PARAM(dmsc_r_gain_10_array),
	TIZ_PARAM(dmsc_r_gain_11_array),
	TIZ_PARAM(dmsc_r_gain_12_array),
	TIZ_PARAM(dmsc_r_gain_13_array),
	TIZ_PARAM(dmsc_g_gain_0_array),
	TIZ_PARAM(dmsc_g_gain_1_array),
	TIZ_PARAM(dmsc_g_gain_2_array),
	TIZ_PARAM(dmsc_g_gain_3_array),
	TIZ_PARAM(dmsc_g_gain_4_array),
	TIZ_PARAM(dmsc_g_gain_5_array),
	TIZ_PARAM(dmsc_g_gain_6_array),
	TIZ_PARAM(dmsc_g_gain_7_array),
	TIZ_PARAM(dmsc_g_gain_8_array),
	TIZ_PARAM(dmsc_g_gain_9_array),
	TIZ_PARAM(dmsc_g_gain_10_array),
	TIZ_PARAM(dmsc_g_gain_11_array),
	TIZ_PARAM(dmsc_g_gain_12_array),
	TIZ_PARAM(dmsc_g_gain_13_array),
	TIZ_PARAM(dmsc_b_gain_0_array),
	TIZ_PARAM(dmsc_b_gain_1_array),
	TIZ_PARAM(dmsc_b_gain_2_array),
	TIZ_PARAM(dmsc_b_gain_3_array),
	TIZ_PARAM(dmsc_b_gain_4_array),
	TIZ_PARAM(dmsc_b_gain_5_array),
	TIZ_PARAM(dmsc_b_gain_6_array),
	TIZ_PARAM(dmsc_b_gain_7_array),
	TIZ_PARAM(dmsc_b_gain_8_array),
	TIZ_PARAM(dmsc_b_gain_9_array),
	TIZ_PARAM(dmsc_b_gain_10_array),
	TIZ_PARAM(dmsc_b_gain_11_array),
	TIZ_PARAM(dmsc_b_gain_12_array),
	TIZ_PARAM(dmsc_b_gain_13_array),
};

static const struct tiz_intp dmsc_intp[] = {
	TIZ_INTP(dmsc_win5_hv_edge_thres_1),
	TIZ_INTP(dmsc_win5_hv_edge_thres_2),
	TIZ_INTP(dmsc_hv_edge_thres_1),
	TIZ_INTP(dmsc_hv_edge_thres_2),
	TIZ_INTP(dmsc_hv_edge_stren),
	TIZ_INTP(dmsc_aa_edge_thres_1),
	TIZ_INTP(dmsc_aa_edge_thres_2),
	TIZ_INTP(dmsc_aa_edge_stren),
	TIZ_INTP(dmsc_hvaa_edge_thres_1),
	TIZ_INTP(dmsc_hvaa_edge_thres_2),
	TIZ_INTP(dmsc_hvaa_edge_stren),
	TIZ_INTP(dmsc_g_std_stren),
	TIZ_INTP(dmsc_uu_thres),
	TIZ_INTP(dmsc_uu_stren),
	TIZ_INTP(dmsc_alias_stren),
	TIZ_INTP(dmsc_alias_thres_1),
	TIZ_INTP(dmsc_alias_thres_2),
	TIZ_INTP(dmsc_nor_alias_blur_thres),
	TIZ_INTP(dmsc_nor_alias_blur_stren),
	TIZ_INTP(dmsc_nor_uu_wei_stren),
	TIZ_INTP(dmsc_alias_dir_diff_thres_rb),
	TIZ_INTP(dmsc_alias_dir_diff_thres_g),
	TIZ_INTP(dmsc_alias_dir_intp_sp_stren),
	TIZ_INTP(dmsc_alias_fusion_thres_1),
	TIZ_INTP(dmsc_alias_fusion_thres_2),
	TIZ_INTP(dmsc_alias_fusion_alpha),
	TIZ_INTP(dmsc_sp_nor_alias_thres),
	TIZ_INTP(dmsc_sp_d_flat_thres),
	TIZ_INTP(dmsc_sp_d_flat_stren),
	TIZ_INTP(dmsc_sp_d_flat_slope),
	TIZ_INTP(dmsc_sp_d_v2_win5_thres),
	TIZ_INTP(dmsc_sp_d_v2_sigma_1),
	TIZ_INTP(dmsc_sp_d_dir_sigma),
	TIZ_INTP(dmsc_sp_d_dir_thres),
	TIZ_INTP(dmsc_sp_d_w_sp_stren),
	TIZ_INTP(dmsc_sp_d_b_sp_stren),
	TIZ_INTP(dmsc_sp_d_ll_thres),
	TIZ_INTP(dmsc_sp_d_ll_stren),
	TIZ_INTP(dmsc_sp_d_hl_thres),
	TIZ_INTP(dmsc_sp_d_hl_stren),
	TIZ_INTP(dmsc_sp_d_oe_stren),
	TIZ_INTP(dmsc_sp_ud_flat_thres),
	TIZ_INTP(dmsc_sp_ud_flat_stren),
	TIZ_INTP(dmsc_sp_ud_flat_slope),
	TIZ_INTP(dmsc_sp_ud_v2_sigma_1),
	TIZ_INTP(dmsc_sp_ud_w_sp_stren),
	TIZ_INTP(dmsc_sp_ud_b_sp_stren),
	TIZ_INTP(dmsc_sp_ud_std_thres),
	TIZ_INTP(dmsc_sp_ud_std_stren),
	TIZ_INTP(dmsc_sp_ud_ll_thres),
	TIZ_INTP(dmsc_sp_ud_ll_stren),
	TIZ_INTP(dmsc_sp_ud_hl_thres),
	TIZ_INTP(dmsc_sp_ud_hl_stren),
	TIZ_INTP(dmsc_sp_ud_oe_stren),
	TIZ_INTP(dmsc_sp_ud_g_lap_3_std_thres),
	TIZ_INTP(dmsc_sp_ud_g_lap_3_std_stren),
	TIZ_INTP(dmsc_fc_alias_stren),
	TIZ_INTP(dmsc_fc_alias_thres),
	TIZ_INTP(dmsc_fc_t1_stren),
	TIZ_INTP(dmsc_fc_t1_g_std_low),
	TIZ_INTP(dmsc_fc_t1_g_std_high),
	TIZ_INTP(dmsc_fc_t1_sat_low),
	TIZ_INTP(dmsc_fc_t1_sat_high),
	TIZ_INTP(dmsc_fc_t1_lum_low),
	TIZ_INTP(dmsc_fc_t1_lum_high),
	TIZ_INTP(dmsc_fc_t1_h_value),
	TIZ_INTP(dmsc_fc_t1_h_range),
	TIZ_INTP(dmsc_fc_t2_stren),
	TIZ_INTP(dmsc_fc_t2_g_std_low),
	TIZ_INTP(dmsc_fc_t2_g_std_high),
	TIZ_INTP(dmsc_fc_t2_sat_low),
	TIZ_INTP(dmsc_fc_t2_sat_high),
	TIZ_INTP(dmsc_fc_t2_lum_low),
	TIZ_INTP(dmsc_fc_t2_lum_high),
	TIZ_INTP(dmsc_fc_t2_h_value),
	TIZ_INTP(dmsc_fc_t2_h_range),
	TIZ_INTP(dmsc_fc_oe_value_thres),
	TIZ_INTP(dmsc_fc_oe_num_thres),
	TIZ_INTP(dmsc_fc_oe_stren),
	TIZ_INTP(dmsc_fc_oe_h_low),
	TIZ_INTP(dmsc_fc_oe_h_diff),
	TIZ_INTP(dmsc_fc_oe_sat_low),
	TIZ_INTP(dmsc_fc_oe_sat_high),
	TIZ_INTP(dmsc_fc_lum_thres),
	TIZ_INTP(dmsc_fc_lum_stren),
	TIZ_INTP(dmsc_deir_rgb_oe_h),
	TIZ_INTP(dmsc_deir_rgb_oe_l),
	TIZ_INTP(dmsc_deir_ir_oe_h),
	TIZ_INTP(dmsc_deir_ir_oe_l),
	TIZ_INTP(dmsc_deir_fusion_thres),
	TIZ_INTP(dmsc_deir_fusion_stren),
	TIZ_INTP(dmsc_h_gain_p1_value),
	TIZ_INTP(dmsc_h_gain_p1_range),
	TIZ_INTP(dmsc_h_gain_p1_stren),
	TIZ_INTP(dmsc_h_gain_p2_value),
	TIZ_INTP(dmsc_h_gain_p2_range),
	TIZ_INTP(dmsc_h_gain_p2_stren),
	TIZ_INTP(dmsc_h_gain_p3_value),
	TIZ_INTP(dmsc_h_gain_p3_range),
	TIZ_INTP(dmsc_h_gain_p3_stren),
	TIZ_INTP(dmsc_uu_np_0),
	TIZ_INTP(dmsc_uu_np_1),
	TIZ_INTP(dmsc_uu_np_2),
	TIZ_INTP(dmsc_uu_np_3),
	TIZ_INTP(dmsc_uu_np_4),
	TIZ_INTP(dmsc_uu_np_5),
	TIZ_INTP(dmsc_uu_np_6),
	TIZ_INTP(dmsc_uu_np_7),
	TIZ_INTP(dmsc_uu_np_8),
	TIZ_INTP(dmsc_uu_np_9),
	TIZ_INTP(dmsc_uu_np_10),
	TIZ_INTP(dmsc_uu_np_11),
	TIZ_INTP(dmsc_uu_np_12),
	TIZ_INTP(dmsc_uu_np_13),
	TIZ_INTP(dmsc_uu_np_14),
	TIZ_INTP(dmsc_uu_np_15),
	TIZ_INTP(dmsc_sp_d_wei_np_0),
	TIZ_INTP(dmsc_sp_d_wei_np_1),
	TIZ_INTP(dmsc_sp_d_wei_np_2),
	TIZ_INTP(dmsc_sp_d_wei_np_3),
	TIZ_INTP(dmsc_sp_d_wei_np_4),
	TIZ_INTP(dmsc_sp_d_wei_np_5),
	TIZ_INTP(dmsc_sp_d_wei_np_6),
	TIZ_INTP(dmsc_sp_d_wei_np_7),
	TIZ_INTP(dmsc_sp_d_wei_np_8),
	TIZ_INTP(dmsc_sp_d_wei_np_9),
	TIZ_INTP(dmsc_sp_d_wei_np_10),
	TIZ_INTP(dmsc_sp_d_wei_np_11),
	TIZ_INTP(dmsc_sp_d_wei_np_12),
	TIZ_INTP(dmsc_sp_d_wei_np_13),
	TIZ_INTP(dmsc_sp_d_wei_np_14),
	TIZ_INTP(dmsc_sp_d_wei_np_15),
	TIZ_INTP(dmsc_sp_d_wei_np_16),
	TIZ_INTP(dmsc_sp_d_wei_np_17),
	TIZ_INTP(dmsc_sp_d_wei_np_18),
	TIZ_INTP(dmsc_sp_d_wei_np_19),
	TIZ_INTP(dmsc_sp_d_wei_np_20),
	TIZ_INTP(dmsc_sp_d_wei_np_21),
	TIZ_INTP(dmsc_sp_d_wei_np_22),
	TIZ_INTP(dmsc_sp_d_wei_np_23),
	TIZ_INTP(dmsc_sp_d_wei_np_24),
	TIZ_INTP(dmsc_sp_d_wei_np_25),
	TIZ_INTP(dmsc_sp_d_wei_np_26),
	TIZ_INTP(dmsc_sp_d_wei_np_27),
	TIZ_INTP(dmsc_sp_d_wei_np_28),
	TIZ_INTP(dmsc_sp_d_wei_np_29),
	TIZ_INTP(dmsc_sp_d_wei_np_30),
	TIZ_INTP(dmsc_sp_d_wei_np_31),
	TIZ_INTP(dmsc_sp_ud_wei_np_0),
	TIZ_INTP(dmsc_sp_ud_wei_np_1),
	TIZ_INTP(dmsc_sp_ud_wei_np_2),
	TIZ_INTP(dmsc_sp_ud_wei_np_3),
	TIZ_INTP(dmsc_sp_ud_wei_np_4),
	TIZ_INTP(dmsc_sp_ud_wei_np_5),
	TIZ_INTP(dmsc_sp_ud_wei_np_6),
	TIZ_INTP(dmsc_sp_ud_wei_np_7),
	TIZ_INTP(dmsc_sp_ud_wei_np_8),
	TIZ_INTP(dmsc_sp_ud_wei_np_9),
	TIZ_INTP(dmsc_sp_ud_wei_np_10),
	TIZ_INTP(dmsc_sp_ud_wei_np_11),
	TIZ_INTP(dmsc_sp_ud_wei_np_12),
	TIZ_INTP(dmsc_sp_ud_wei_np_13),
	TIZ_INTP(dmsc_sp_ud_wei_np_14),
	TIZ_INTP(dmsc_sp_ud_wei_np_15),
	TIZ_INTP(dmsc_sp_ud_wei_np_16),
	TIZ_INTP(dmsc_sp_ud_wei_np_17),
	TIZ_INTP(dmsc_sp_ud_wei_np_18),
	TIZ_INTP(dmsc_sp_ud_wei_np_19),
	TIZ_INTP(dmsc_sp_ud_wei_np_20),
	TIZ_INTP(dmsc_sp_ud_wei_np_21),
	TIZ_INTP(dmsc_sp_ud_wei_np_22),
	TIZ_INTP(dmsc_sp_ud_wei_np_23),
	TIZ_INTP(dmsc_sp_ud_wei_np_24),
	TIZ_INTP(dmsc_sp_ud_wei_np_25),
	TIZ_INTP(dmsc_sp_ud_wei_np_26),
	TIZ_INTP(dmsc_sp_ud_wei_np_27),
	TIZ_INTP(dmsc_sp_ud_wei_np_28),
	TIZ_INTP(dmsc_sp_ud_wei_np_29),
	TIZ_INTP(dmsc_sp_ud_wei_np_30),
	TIZ_INTP(dmsc_sp_ud_wei_np_31),
	TIZ_INTP(dmsc_r_gain_0),
	TIZ_INTP(dmsc_r_gain_1),
	TIZ_INTP(dmsc_r_gain_2),
	TIZ_INTP(dmsc_r_gain_3),
	TIZ_INTP(dmsc_r_gain_4),
	TIZ_INTP(dmsc_r_gain_5),
	TIZ_INTP(dmsc_r_gain_6),
	TIZ_INTP(dmsc_r_gain_7),
	TIZ_INTP(dmsc_r_gain_8),
	TIZ_INTP(dmsc_r_gain_9),
	TIZ_INTP(dmsc_r_gain_10),
	TIZ_INTP(dmsc_r_gain_11),
	TIZ_INTP(dmsc_r_gain_12),
	TIZ_INTP(dmsc_r_gain_13),
	TIZ_INTP(dmsc_g_gain_0),
	TIZ_INTP(dmsc_g_gain_1),
	TIZ_INTP(dmsc_g_gain_2),
	TIZ_INTP(dmsc_g_gain_3),
	TIZ_INTP(dmsc_g_gain_4),
	TIZ_INTP(dmsc_g_gain_5),
	TIZ_INTP(dmsc_g_gain_6),
	TIZ_INTP(dmsc_g_gain_7),
	TIZ_INTP(dmsc_g_gain_8),
	TIZ_INTP(dmsc_g_gain_9),
	TIZ_INTP(dmsc_g_gain_10),
	TIZ_INTP(dmsc_g_gain_11),
	TIZ_INTP(dmsc_g_gain_12),
	TIZ_INTP(dmsc_g_gain_13),
	TIZ_INTP(dmsc_b_gain_0),
	TIZ_INTP(dmsc_b_gain_1),
	TIZ_INTP(dmsc_b_gain_2),
	TIZ_INTP(dmsc_b_gain_3),
	TIZ_INTP(dmsc_b_gain_4),
	TIZ_INTP(dmsc_b_gain_5),
	TIZ_INTP(dmsc_b_gain_6),
	TIZ_INTP(dmsc_b_gain_7),
	TIZ_INTP(dmsc_b_gain_8),
	TIZ_INTP(dmsc_b_gain_9),
	TIZ_INTP(dmsc_b_gain_10),
	TIZ_INTP(dmsc_b_gain_11),
	TIZ_INTP(dmsc_b_gain_12),
	TIZ_INTP(dmsc_b_gain_13),
};

static const struct tiz_module dmsc_module = {
	.offset = offsetof(struct tisp_tparams, cur.dmsc_out_opt),
	.param = dmsc_param,
	.param_num = ARRAY_SIZE(dmsc_param),
	.intp = dmsc_intp,
	.intp_num = ARRAY_SIZE(dmsc_intp),
};

/* the points of the curves, each interpolated on its own */
static u32 * const dmsc_uu_np[] = {
	&dmsc_uu_np_0_intp, &dmsc_uu_np_1_intp, &dmsc_uu_np_2_intp, &dmsc_uu_np_3_intp,
	&dmsc_uu_np_4_intp, &dmsc_uu_np_5_intp, &dmsc_uu_np_6_intp, &dmsc_uu_np_7_intp,
	&dmsc_uu_np_8_intp, &dmsc_uu_np_9_intp, &dmsc_uu_np_10_intp,
	&dmsc_uu_np_11_intp, &dmsc_uu_np_12_intp, &dmsc_uu_np_13_intp,
	&dmsc_uu_np_14_intp, &dmsc_uu_np_15_intp,
};
static u32 * const dmsc_sp_d_wei_np[] = {
	&dmsc_sp_d_wei_np_0_intp, &dmsc_sp_d_wei_np_1_intp, &dmsc_sp_d_wei_np_2_intp,
	&dmsc_sp_d_wei_np_3_intp, &dmsc_sp_d_wei_np_4_intp, &dmsc_sp_d_wei_np_5_intp,
	&dmsc_sp_d_wei_np_6_intp, &dmsc_sp_d_wei_np_7_intp, &dmsc_sp_d_wei_np_8_intp,
	&dmsc_sp_d_wei_np_9_intp, &dmsc_sp_d_wei_np_10_intp, &dmsc_sp_d_wei_np_11_intp,
	&dmsc_sp_d_wei_np_12_intp, &dmsc_sp_d_wei_np_13_intp, &dmsc_sp_d_wei_np_14_intp,
	&dmsc_sp_d_wei_np_15_intp, &dmsc_sp_d_wei_np_16_intp, &dmsc_sp_d_wei_np_17_intp,
	&dmsc_sp_d_wei_np_18_intp, &dmsc_sp_d_wei_np_19_intp, &dmsc_sp_d_wei_np_20_intp,
	&dmsc_sp_d_wei_np_21_intp, &dmsc_sp_d_wei_np_22_intp, &dmsc_sp_d_wei_np_23_intp,
	&dmsc_sp_d_wei_np_24_intp, &dmsc_sp_d_wei_np_25_intp, &dmsc_sp_d_wei_np_26_intp,
	&dmsc_sp_d_wei_np_27_intp, &dmsc_sp_d_wei_np_28_intp, &dmsc_sp_d_wei_np_29_intp,
	&dmsc_sp_d_wei_np_30_intp, &dmsc_sp_d_wei_np_31_intp,
};
static u32 * const dmsc_sp_ud_wei_np[] = {
	&dmsc_sp_ud_wei_np_0_intp, &dmsc_sp_ud_wei_np_1_intp, &dmsc_sp_ud_wei_np_2_intp,
	&dmsc_sp_ud_wei_np_3_intp, &dmsc_sp_ud_wei_np_4_intp, &dmsc_sp_ud_wei_np_5_intp,
	&dmsc_sp_ud_wei_np_6_intp, &dmsc_sp_ud_wei_np_7_intp, &dmsc_sp_ud_wei_np_8_intp,
	&dmsc_sp_ud_wei_np_9_intp, &dmsc_sp_ud_wei_np_10_intp,
	&dmsc_sp_ud_wei_np_11_intp, &dmsc_sp_ud_wei_np_12_intp,
	&dmsc_sp_ud_wei_np_13_intp, &dmsc_sp_ud_wei_np_14_intp,
	&dmsc_sp_ud_wei_np_15_intp, &dmsc_sp_ud_wei_np_16_intp,
	&dmsc_sp_ud_wei_np_17_intp, &dmsc_sp_ud_wei_np_18_intp,
	&dmsc_sp_ud_wei_np_19_intp, &dmsc_sp_ud_wei_np_20_intp,
	&dmsc_sp_ud_wei_np_21_intp, &dmsc_sp_ud_wei_np_22_intp,
	&dmsc_sp_ud_wei_np_23_intp, &dmsc_sp_ud_wei_np_24_intp,
	&dmsc_sp_ud_wei_np_25_intp, &dmsc_sp_ud_wei_np_26_intp,
	&dmsc_sp_ud_wei_np_27_intp, &dmsc_sp_ud_wei_np_28_intp,
	&dmsc_sp_ud_wei_np_29_intp, &dmsc_sp_ud_wei_np_30_intp,
	&dmsc_sp_ud_wei_np_31_intp,
};
static u32 * const dmsc_r_gain[] = {
	&dmsc_r_gain_0_intp, &dmsc_r_gain_1_intp, &dmsc_r_gain_2_intp,
	&dmsc_r_gain_3_intp, &dmsc_r_gain_4_intp, &dmsc_r_gain_5_intp,
	&dmsc_r_gain_6_intp, &dmsc_r_gain_7_intp, &dmsc_r_gain_8_intp,
	&dmsc_r_gain_9_intp, &dmsc_r_gain_10_intp, &dmsc_r_gain_11_intp,
	&dmsc_r_gain_12_intp, &dmsc_r_gain_13_intp,
};
static u32 * const dmsc_g_gain[] = {
	&dmsc_g_gain_0_intp, &dmsc_g_gain_1_intp, &dmsc_g_gain_2_intp,
	&dmsc_g_gain_3_intp, &dmsc_g_gain_4_intp, &dmsc_g_gain_5_intp,
	&dmsc_g_gain_6_intp, &dmsc_g_gain_7_intp, &dmsc_g_gain_8_intp,
	&dmsc_g_gain_9_intp, &dmsc_g_gain_10_intp, &dmsc_g_gain_11_intp,
	&dmsc_g_gain_12_intp, &dmsc_g_gain_13_intp,
};
static u32 * const dmsc_b_gain[] = {
	&dmsc_b_gain_0_intp, &dmsc_b_gain_1_intp, &dmsc_b_gain_2_intp,
	&dmsc_b_gain_3_intp, &dmsc_b_gain_4_intp, &dmsc_b_gain_5_intp,
	&dmsc_b_gain_6_intp, &dmsc_b_gain_7_intp, &dmsc_b_gain_8_intp,
	&dmsc_b_gain_9_intp, &dmsc_b_gain_10_intp, &dmsc_b_gain_11_intp,
	&dmsc_b_gain_12_intp, &dmsc_b_gain_13_intp,
};

/* what does not depend on the gain */
void tisp_dmsc_noref_reg_cfg(void)
{
	int i;

	system_reg_write(DMSC_BASE, dmsc_out_opt);
	system_reg_write(DMSC_BASE + 0x54, dmsc_sp_d_limit_array[0]);
	system_reg_write(DMSC_BASE + 0x58, dmsc_sp_d_limit_array[1]);
	system_reg_write(DMSC_BASE + 0x6c, dmsc_sp_ud_limit_array[0]);
	system_reg_write(DMSC_BASE + 0x70, dmsc_sp_ud_limit_array[1]);
	system_reg_write(DMSC_BASE + 0x90, dmsc_fc_slope_array[3] |
			dmsc_fc_slope_array[0] << 6 | dmsc_fc_slope_array[1] << 16);
	system_reg_write(DMSC_BASE + 0xb0, dmsc_sp_ud_con_0_array[12] |
			dmsc_sp_ud_con_0_array[11] << 8 |
			dmsc_sp_ud_con_0_array[10] << 15 |
			dmsc_sp_ud_con_0_array[9] << 27);
	system_reg_write(DMSC_BASE + 0xb4, dmsc_sp_ud_con_0_array[5] |
			dmsc_sp_ud_con_0_array[4] << 4 |
			dmsc_sp_ud_con_0_array[3] << 8 |
			dmsc_sp_ud_con_0_array[2] << 16 |
			dmsc_sp_ud_con_0_array[1] << 24 |
			dmsc_sp_ud_con_0_array[0] << 27);
	system_reg_write(DMSC_BASE + 0x144, dmsc_deir_con_par_array[1] |
			dmsc_deir_con_par_array[0] << 8);
	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x150 + i * 4, dmsc_deir_r_array[2 * i] |
				dmsc_deir_r_array[2 * i + 1] << 16);
	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x160 + i * 4, dmsc_deir_g_array[2 * i] |
				dmsc_deir_g_array[2 * i + 1] << 16);
	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x170 + i * 4, dmsc_deir_b_array[2 * i] |
				dmsc_deir_b_array[2 * i + 1] << 16);
	system_reg_write(DMSC_BASE + 0x184, dmsc_awb_gain_array[1] |
			dmsc_awb_gain_array[0] << 16 | dmsc_awb_gain_array[2] << 28);
	system_reg_write(DMSC_BASE + 0x1a8, dmsc_uu_full_en_array[1] << 24);
	for (i = 0; i < 3; i++)
		system_reg_write(DMSC_BASE + 0x1c4 + i * 12,
				dmsc_h_gain_con_array[2 * i] |
				dmsc_h_gain_con_array[2 * i + 1] << 16);
	system_reg_write(DMSC_BASE + 0x1e0, dmsc_h_gain_con_array[6] |
			(dmsc_uu_full_en_array[0] >> 16 & 1) << 8);
	system_reg_write(DMSC_BASE + 0x1f8, dmsc_fc_slope_array[2] |
			dmsc_fc_en_array[0] << 8 | dmsc_fc_slope_array[4] << 12 |
			dmsc_fc_en_array[1] << 20);
}

/* what does depend on it */
void tisp_dmsc_ref_reg_cfg(void)
{
	int i;

	system_reg_write(DMSC_BASE + 0x4, dmsc_uu_con_par_array[1] |
			dmsc_uu_con_par_array[0] << 8 | dmsc_g_std_stren_intp << 10 |
			dmsc_uu_full_en_array[0] << 31);
	system_reg_write(DMSC_BASE + 0x8, dmsc_uu_stren_intp |
			dmsc_uu_thres_intp << 17);
	system_reg_write(DMSC_BASE + 0xc, dmsc_alias_dir_diff_thres_g_intp |
			dmsc_alias_dir_diff_thres_rb_intp << 16);
	system_reg_write(DMSC_BASE + 0x10, dmsc_win5_hv_edge_thres_1_intp << 1 |
			dmsc_win5_hv_edge_thres_2_intp << 17);
	system_reg_write(DMSC_BASE + 0x14, dmsc_hv_edge_thres_1_intp << 1 |
			dmsc_hv_edge_thres_2_intp << 17);
	system_reg_write(DMSC_BASE + 0x20, dmsc_hv_edge_stren_intp << 2 |
			dmsc_dir_con_par_array[1] << 16 |
			dmsc_dir_con_par_array[0] << 24);
	system_reg_write(DMSC_BASE + 0x24, dmsc_aa_edge_thres_1_intp << 1 |
			dmsc_aa_edge_thres_2_intp << 17);
	system_reg_write(DMSC_BASE + 0x28, dmsc_aa_edge_stren_intp << 2 |
			dmsc_dir_con_par_array[3] << 16 |
			dmsc_dir_con_par_array[2] << 24);
	system_reg_write(DMSC_BASE + 0x2c, dmsc_hvaa_edge_thres_1_intp << 1 |
			dmsc_hvaa_edge_thres_2_intp << 17);
	system_reg_write(DMSC_BASE + 0x30, dmsc_hvaa_edge_stren_intp << 2 |
			dmsc_dir_con_par_array[5] << 16 |
			dmsc_dir_con_par_array[4] << 24);
	system_reg_write(DMSC_BASE + 0x34, dmsc_alias_con_par_array[1] |
			dmsc_alias_con_par_array[2] << 6 |
			dmsc_alias_con_par_array[0] << 10 |
			dmsc_alias_stren_intp << 20);
	system_reg_write(DMSC_BASE + 0x38, dmsc_alias_thres_1_intp |
			dmsc_alias_thres_2_intp << 16);
	system_reg_write(DMSC_BASE + 0x3c, dmsc_nor_alias_blur_thres_intp << 1 |
			dmsc_nor_alias_blur_stren_intp << 17);
	system_reg_write(DMSC_BASE + 0x40, dmsc_nor_con_par_array[1] |
			dmsc_nor_uu_wei_stren_intp << 8 |
			dmsc_nor_con_par_array[0] << 16);
	system_reg_write(DMSC_BASE + 0x44, dmsc_sp_d_con_array[0] << 2 |
			dmsc_sp_d_dir_sigma_intp << 7 |
			dmsc_sp_d_v2_sigma_1_intp << 17);
	system_reg_write(DMSC_BASE + 0x48, dmsc_sp_d_b_sp_stren_intp |
			dmsc_sp_d_w_sp_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x4c, dmsc_sp_d_ll_stren_intp << 2 |
			dmsc_sp_d_hl_stren_intp << 18);
	system_reg_write(DMSC_BASE + 0x50, dmsc_sp_d_ll_thres_intp << 4 |
			((dmsc_sp_d_hl_thres_intp << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x5c, dmsc_sp_ud_con_0_array[13] << 2 |
			dmsc_sp_ud_con_0_array[6] << 4 |
			dmsc_sp_ud_con_0_array[7] << 8 |
			dmsc_sp_ud_con_0_array[8] << 12 |
			dmsc_sp_ud_v2_sigma_1_intp << 16);
	system_reg_write(DMSC_BASE + 0x60, dmsc_sp_ud_b_sp_stren_intp |
			dmsc_sp_ud_w_sp_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x64, dmsc_sp_ud_ll_stren_intp << 4 |
			dmsc_sp_ud_hl_stren_intp << 20);
	system_reg_write(DMSC_BASE + 0x68, dmsc_sp_ud_ll_thres_intp << 4 |
			((dmsc_sp_ud_hl_thres_intp << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x74, dmsc_sp_d_con_0_array[1] |
			dmsc_sp_nor_alias_thres_intp << 17);
	system_reg_write(DMSC_BASE + 0x78, dmsc_alias_fusion_thres_1_intp |
			dmsc_alias_fusion_thres_2_intp << 17);
	system_reg_write(DMSC_BASE + 0x7c, dmsc_alias_fusion_slope_2 |
			dmsc_alias_fusion_alpha_intp << 5 |
			dmsc_alias_dir_intp_sp_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x80, dmsc_fc_oe_stren_intp |
			dmsc_fc_t2_stren_intp << 7 | dmsc_fc_t1_stren_intp << 14 |
			dmsc_fc_alias_stren_intp << 21);
	system_reg_write(DMSC_BASE + 0x84, dmsc_fc_t1_g_std_low_intp |
			dmsc_fc_alias_thres_intp << 17);
	system_reg_write(DMSC_BASE + 0x88, dmsc_fc_t1_lum_low_intp << 4 |
			dmsc_fc_t1_sat_high_intp << 16);
	system_reg_write(DMSC_BASE + 0x8c, ((dmsc_fc_oe_value_thres_intp << 4) + 15) |
			dmsc_fc_oe_num_thres_intp << 12 |
			dmsc_fc_t2_g_std_low_intp << 19);
	system_reg_write(DMSC_BASE + 0x9c, dmsc_fc_t1_g_std_high_intp |
			dmsc_fc_t2_g_std_high_intp << 16);
	system_reg_write(DMSC_BASE + 0xa4, dmsc_sp_d_con_0_array[0] |
			dmsc_sp_d_v2_win5_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0xac, dmsc_sp_d_oe_stren_intp << 2 |
			dmsc_sp_d_con_array[1] << 16);
	system_reg_write(DMSC_BASE + 0xb8, dmsc_sp_ud_std_stren_intp |
			dmsc_sp_ud_con_0_array[14] << 8 |
			dmsc_sp_ud_std_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0xc4, dmsc_sp_ud_con_0_array[16] |
			dmsc_sp_ud_oe_stren_intp << 12 |
			dmsc_sp_ud_con_0_array[15] << 27);
	system_reg_write(DMSC_BASE + 0x148, dmsc_deir_rgb_oe_l_intp << 4 |
			((dmsc_deir_rgb_oe_h_intp << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x14c, dmsc_deir_ir_oe_l_intp << 4 |
			((dmsc_deir_ir_oe_h_intp << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x180, dmsc_fc_lum_stren_intp |
			dmsc_fc_lum_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0x188, dmsc_deir_con_par_array[2] |
			dmsc_deir_fusion_stren_intp << 8 |
			dmsc_deir_fusion_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0x1ac, dmsc_sp_d_flat_thres_intp |
			dmsc_sp_ud_flat_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0x1b0, dmsc_sp_d_flat_slope_intp << 1 |
			dmsc_sp_ud_flat_slope_intp << 18);
	system_reg_write(DMSC_BASE + 0x1b4, dmsc_sp_d_flat_stren_intp << 1 |
			dmsc_sp_ud_flat_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x1b8, dmsc_sp_d_dir_thres_intp);
	system_reg_write(DMSC_BASE + 0x1bc, dmsc_h_gain_p1_value_intp);
	system_reg_write(DMSC_BASE + 0x1c0, dmsc_h_gain_p1_range_intp |
			dmsc_h_gain_p1_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x1c8, dmsc_h_gain_p2_value_intp);
	system_reg_write(DMSC_BASE + 0x1cc, dmsc_h_gain_p2_range_intp |
			dmsc_h_gain_p2_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x1d4, dmsc_h_gain_p3_value_intp);
	system_reg_write(DMSC_BASE + 0x1d8, dmsc_h_gain_p3_range_intp |
			dmsc_h_gain_p3_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x1e4, dmsc_fc_t1_sat_low_intp |
			((dmsc_fc_t1_lum_high_intp << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x1e8, dmsc_fc_t1_h_value_intp |
			dmsc_fc_t1_h_range_intp << 16);
	system_reg_write(DMSC_BASE + 0x1ec, dmsc_fc_t2_sat_high_intp |
			dmsc_fc_t2_sat_low_intp << 16);
	system_reg_write(DMSC_BASE + 0x1f0, dmsc_fc_t2_lum_low_intp << 4 |
			((dmsc_fc_t2_lum_high_intp << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x1f4, dmsc_fc_t2_h_value_intp |
			dmsc_fc_t2_h_range_intp << 16);
	system_reg_write(DMSC_BASE + 0x1fc, dmsc_fc_oe_sat_low_intp << 4 |
			((dmsc_fc_oe_sat_high_intp << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x200, dmsc_fc_oe_h_low_intp << 1 |
			((dmsc_fc_oe_h_low_intp << 1) + dmsc_fc_oe_h_diff_intp) << 16);
	system_reg_write(DMSC_BASE + 0x204, dmsc_sp_ud_g_lap_3_array[1] |
			dmsc_sp_ud_g_lap_3_std_thres_intp << 12);
	system_reg_write(DMSC_BASE + 0x208, dmsc_sp_ud_g_lap_3_array[0] |
			dmsc_sp_ud_g_lap_3_std_stren_intp << 8);
	for (i = 0; i < 8; i++)
		system_reg_write(DMSC_BASE + 0xc8 + i * 4, *dmsc_uu_np[2 * i] << 4 |
				*dmsc_uu_np[2 * i + 1] << 20);
	for (i = 0; i < 6; i++)
		system_reg_write(DMSC_BASE + 0xf4 + i * 4, *dmsc_sp_d_wei_np[5 * i] |
				*dmsc_sp_d_wei_np[5 * i + 1] << 6 |
				*dmsc_sp_d_wei_np[5 * i + 2] << 12 |
				*dmsc_sp_d_wei_np[5 * i + 3] << 18 |
				*dmsc_sp_d_wei_np[5 * i + 4] << 24);
	system_reg_write(DMSC_BASE + 0x10c, *dmsc_sp_d_wei_np[30] |
			*dmsc_sp_d_wei_np[31] << 6);
	for (i = 0; i < 6; i++)
		system_reg_write(DMSC_BASE + 0x11c + i * 4, *dmsc_sp_ud_wei_np[5 * i] |
				*dmsc_sp_ud_wei_np[5 * i + 1] << 6 |
				*dmsc_sp_ud_wei_np[5 * i + 2] << 12 |
				*dmsc_sp_ud_wei_np[5 * i + 3] << 18 |
				*dmsc_sp_ud_wei_np[5 * i + 4] << 24);
	system_reg_write(DMSC_BASE + 0x134, *dmsc_sp_ud_wei_np[30] |
			*dmsc_sp_ud_wei_np[31] << 6);
	for (i = 0; i < 7; i++)
		system_reg_write(DMSC_BASE + 0x20c + i * 4, *dmsc_r_gain[2 * i] |
				*dmsc_r_gain[2 * i + 1] << 16);
	for (i = 0; i < 7; i++)
		system_reg_write(DMSC_BASE + 0x228 + i * 4, *dmsc_g_gain[2 * i] |
				*dmsc_g_gain[2 * i + 1] << 16);
	for (i = 0; i < 7; i++)
		system_reg_write(DMSC_BASE + 0x244 + i * 4, *dmsc_b_gain[2 * i] |
				*dmsc_b_gain[2 * i + 1] << 16);
}

int tisp_dmsc_intp(u32 gain)
{
	tiz_interpolate(&dmsc_module, gain);

	return 0;
}

int tisp_dmsc_all_reg_refresh(u32 gain)
{
	tisp_dmsc_intp(gain);
	tisp_dmsc_noref_reg_cfg();
	tisp_dmsc_ref_reg_cfg();
	system_reg_write(DMSC_UPDATE, 1);

	return 0;
}

int tisp_dmsc_intp_reg_refresh(u32 gain)
{
	tisp_dmsc_intp(gain);
	tisp_dmsc_ref_reg_cfg();
	system_reg_write(DMSC_UPDATE, 1);

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_dmsc_par_refresh(u32 gain, u32 step, int update)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_dmsc_all_reg_refresh(gain);
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_dmsc_intp_reg_refresh(gain);
	}

	if (update == 1)
		system_reg_write(DMSC_UPDATE, 1);

	return 0;
}

int tisp_dmsc_refresh(u32 gain)
{
	tisp_dmsc_par_refresh(gain, 256, 1);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_dmsc_param_array_get(int dev, void *buf, int *size)
{
	return tiz_param_get(&dmsc_module, buf, size);
}

int tisp_dmsc_param_array_set(int dev, void *buf)
{
	tiz_param_set(&dmsc_module, buf);
	tisp_dmsc_all_reg_refresh(gain_old);

	return 0;
}

/* the tables that the sharpness knob scales, and where they end up at 256 */
static const struct {
	u32 *table;
	u32 max;
} dmsc_sharpness[] = {
	{ dmsc_sp_d_w_sp_stren_array, 600 },
	{ dmsc_sp_d_b_sp_stren_array, 600 },
	{ dmsc_sp_ud_w_sp_stren_array, 600 },
	{ dmsc_sp_ud_b_sp_stren_array, 600 },
	{ dmsc_uu_stren_array, 800 },
};

int tisp_dmsc_sharpness_set(u8 ratio)
{
	const u32 *src;
	u32 *dst, max;
	int i, j;

	dmsc_ratio = ratio;
	for (i = 0; i < ARRAY_SIZE(dmsc_sharpness); i++) {
		dst = dmsc_sharpness[i].table;
		max = dmsc_sharpness[i].max;
		src = tiz_param_tuned(&dmsc_module, dst);
		for (j = 0; j < TIZ_GAIN_POINTS; j++) {
			if (ratio <= TIZ_RATIO_UNITY)
				dst[j] = src[j] * ratio >> 7;
			else
				dst[j] = src[j] + ((max - src[j]) * (ratio - 128) >> 7);
		}
	}

	return tisp_dmsc_all_reg_refresh(gain_old);
}

int tisp_dmsc_sharpness_get(void)
{
	return dmsc_ratio;
}

int tiziano_dmsc_params_refresh(void)
{
	tiz_param_load(&dmsc_module, TIZ_LOAD_ALL);
	if (dmsc_ratio != TIZ_RATIO_UNITY)
		tisp_dmsc_sharpness_set(dmsc_ratio);

	return 0;
}

int tiziano_dmsc_dn_params_refresh(void)
{
	tiziano_dmsc_params_refresh();
	tisp_dmsc_all_reg_refresh(gain_old);

	return 0;
}

int tiziano_dmsc_init(void)
{
	tiziano_dmsc_params_refresh();
	gain_old = TIZ_GAIN_NONE;
	tisp_dmsc_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, 1);

	return 0;
}
