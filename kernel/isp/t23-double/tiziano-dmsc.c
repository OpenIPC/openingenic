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

/* tuning parameters, each sensor has its own */
u32 dmsc_out_opt[TISP_SENSORS], dmsc_awb_gain_array[TISP_SENSORS][3],
	dmsc_dir_con_par_array[TISP_SENSORS][6],
	dmsc_win5_hv_edge_thres_1_array[TISP_SENSORS][9],
	dmsc_win5_hv_edge_thres_2_array[TISP_SENSORS][9],
	dmsc_hv_edge_thres_1_array[TISP_SENSORS][9],
	dmsc_hv_edge_thres_2_array[TISP_SENSORS][9],
	dmsc_hv_edge_stren_array[TISP_SENSORS][9],
	dmsc_aa_edge_thres_1_array[TISP_SENSORS][9],
	dmsc_aa_edge_thres_2_array[TISP_SENSORS][9],
	dmsc_aa_edge_stren_array[TISP_SENSORS][9],
	dmsc_hvaa_edge_thres_1_array[TISP_SENSORS][9],
	dmsc_hvaa_edge_thres_2_array[TISP_SENSORS][9],
	dmsc_hvaa_edge_stren_array[TISP_SENSORS][9],
	dmsc_uu_con_par_array[TISP_SENSORS][2],
	dmsc_uu_full_en_array[TISP_SENSORS][2],
	dmsc_g_std_stren_array[TISP_SENSORS][9],
	dmsc_uu_thres_array[TISP_SENSORS][9], dmsc_uu_stren_array[TISP_SENSORS][9],
	dmsc_alias_con_par_array[TISP_SENSORS][3],
	dmsc_alias_stren_array[TISP_SENSORS][9],
	dmsc_alias_thres_1_array[TISP_SENSORS][9],
	dmsc_alias_thres_2_array[TISP_SENSORS][9],
	dmsc_nor_con_par_array[TISP_SENSORS][2],
	dmsc_nor_alias_blur_thres_array[TISP_SENSORS][9],
	dmsc_nor_alias_blur_stren_array[TISP_SENSORS][9],
	dmsc_nor_uu_wei_stren_array[TISP_SENSORS][9],
	dmsc_alias_dir_diff_thres_rb_array[TISP_SENSORS][9],
	dmsc_alias_dir_diff_thres_g_array[TISP_SENSORS][9],
	dmsc_alias_dir_intp_sp_stren_array[TISP_SENSORS][9],
	dmsc_alias_fusion_thres_1_array[TISP_SENSORS][9],
	dmsc_alias_fusion_thres_2_array[TISP_SENSORS][9],
	dmsc_alias_fusion_alpha_array[TISP_SENSORS][9],
	dmsc_alias_fusion_slope_2[TISP_SENSORS],
	dmsc_sp_nor_alias_thres_array[TISP_SENSORS][9],
	dmsc_sp_d_con_array[TISP_SENSORS][2],
	dmsc_sp_d_con_0_array[TISP_SENSORS][2],
	dmsc_sp_d_limit_array[TISP_SENSORS][2],
	dmsc_sp_d_flat_thres_array[TISP_SENSORS][9],
	dmsc_sp_d_flat_stren_array[TISP_SENSORS][9],
	dmsc_sp_d_flat_slope_array[TISP_SENSORS][9],
	dmsc_sp_d_v2_win5_thres_array[TISP_SENSORS][9],
	dmsc_sp_d_v2_sigma_1_array[TISP_SENSORS][9],
	dmsc_sp_d_dir_sigma_array[TISP_SENSORS][9],
	dmsc_sp_d_dir_thres_array[TISP_SENSORS][9],
	dmsc_sp_d_w_sp_stren_array[TISP_SENSORS][9],
	dmsc_sp_d_b_sp_stren_array[TISP_SENSORS][9],
	dmsc_sp_d_ll_thres_array[TISP_SENSORS][9],
	dmsc_sp_d_ll_stren_array[TISP_SENSORS][9],
	dmsc_sp_d_hl_thres_array[TISP_SENSORS][9],
	dmsc_sp_d_hl_stren_array[TISP_SENSORS][9],
	dmsc_sp_d_oe_stren_array[TISP_SENSORS][9],
	dmsc_sp_ud_con_0_array[TISP_SENSORS][17],
	dmsc_sp_ud_limit_array[TISP_SENSORS][2],
	dmsc_sp_ud_flat_thres_array[TISP_SENSORS][9],
	dmsc_sp_ud_flat_stren_array[TISP_SENSORS][9],
	dmsc_sp_ud_flat_slope_array[TISP_SENSORS][9],
	dmsc_sp_ud_v2_sigma_1_array[TISP_SENSORS][9],
	dmsc_sp_ud_w_sp_stren_array[TISP_SENSORS][9],
	dmsc_sp_ud_b_sp_stren_array[TISP_SENSORS][9],
	dmsc_sp_ud_std_thres_array[TISP_SENSORS][9],
	dmsc_sp_ud_std_stren_array[TISP_SENSORS][9],
	dmsc_sp_ud_ll_thres_array[TISP_SENSORS][9],
	dmsc_sp_ud_ll_stren_array[TISP_SENSORS][9],
	dmsc_sp_ud_hl_thres_array[TISP_SENSORS][9],
	dmsc_sp_ud_hl_stren_array[TISP_SENSORS][9],
	dmsc_sp_ud_oe_stren_array[TISP_SENSORS][9],
	dmsc_sp_ud_g_lap_3_array[TISP_SENSORS][2],
	dmsc_sp_ud_g_lap_3_std_thres_array[TISP_SENSORS][9],
	dmsc_sp_ud_g_lap_3_std_stren_array[TISP_SENSORS][9],
	dmsc_fc_en_array[TISP_SENSORS][2], dmsc_fc_slope_array[TISP_SENSORS][5],
	dmsc_fc_alias_stren_array[TISP_SENSORS][9],
	dmsc_fc_alias_thres_array[TISP_SENSORS][9],
	dmsc_fc_t1_stren_array[TISP_SENSORS][9],
	dmsc_fc_t1_g_std_low_array[TISP_SENSORS][9],
	dmsc_fc_t1_g_std_high_array[TISP_SENSORS][9],
	dmsc_fc_t1_sat_low_array[TISP_SENSORS][9],
	dmsc_fc_t1_sat_high_array[TISP_SENSORS][9],
	dmsc_fc_t1_lum_low_array[TISP_SENSORS][9],
	dmsc_fc_t1_lum_high_array[TISP_SENSORS][9],
	dmsc_fc_t1_h_value_array[TISP_SENSORS][9],
	dmsc_fc_t1_h_range_array[TISP_SENSORS][9],
	dmsc_fc_t2_stren_array[TISP_SENSORS][9],
	dmsc_fc_t2_g_std_low_array[TISP_SENSORS][9],
	dmsc_fc_t2_g_std_high_array[TISP_SENSORS][9],
	dmsc_fc_t2_sat_low_array[TISP_SENSORS][9],
	dmsc_fc_t2_sat_high_array[TISP_SENSORS][9],
	dmsc_fc_t2_lum_low_array[TISP_SENSORS][9],
	dmsc_fc_t2_lum_high_array[TISP_SENSORS][9],
	dmsc_fc_t2_h_value_array[TISP_SENSORS][9],
	dmsc_fc_t2_h_range_array[TISP_SENSORS][9],
	dmsc_fc_oe_value_thres_array[TISP_SENSORS][9],
	dmsc_fc_oe_num_thres_array[TISP_SENSORS][9],
	dmsc_fc_oe_stren_array[TISP_SENSORS][9],
	dmsc_fc_oe_h_low_array[TISP_SENSORS][9],
	dmsc_fc_oe_h_diff_array[TISP_SENSORS][9],
	dmsc_fc_oe_sat_low_array[TISP_SENSORS][9],
	dmsc_fc_oe_sat_high_array[TISP_SENSORS][9],
	dmsc_fc_lum_thres_array[TISP_SENSORS][9],
	dmsc_fc_lum_stren_array[TISP_SENSORS][9],
	dmsc_deir_con_par_array[TISP_SENSORS][3],
	dmsc_deir_rgb_oe_h_array[TISP_SENSORS][9],
	dmsc_deir_rgb_oe_l_array[TISP_SENSORS][9],
	dmsc_deir_ir_oe_h_array[TISP_SENSORS][9],
	dmsc_deir_ir_oe_l_array[TISP_SENSORS][9],
	dmsc_deir_fusion_thres_array[TISP_SENSORS][9],
	dmsc_deir_fusion_stren_array[TISP_SENSORS][9],
	dmsc_deir_r_array[TISP_SENSORS][8], dmsc_deir_g_array[TISP_SENSORS][8],
	dmsc_deir_b_array[TISP_SENSORS][8], dmsc_h_gain_con_array[TISP_SENSORS][7],
	dmsc_h_gain_p1_value_array[TISP_SENSORS][9],
	dmsc_h_gain_p1_range_array[TISP_SENSORS][9],
	dmsc_h_gain_p1_stren_array[TISP_SENSORS][9],
	dmsc_h_gain_p2_value_array[TISP_SENSORS][9],
	dmsc_h_gain_p2_range_array[TISP_SENSORS][9],
	dmsc_h_gain_p2_stren_array[TISP_SENSORS][9],
	dmsc_h_gain_p3_value_array[TISP_SENSORS][9],
	dmsc_h_gain_p3_range_array[TISP_SENSORS][9],
	dmsc_h_gain_p3_stren_array[TISP_SENSORS][9],
	dmsc_uu_np_0_array[TISP_SENSORS][9], dmsc_uu_np_1_array[TISP_SENSORS][9],
	dmsc_uu_np_2_array[TISP_SENSORS][9], dmsc_uu_np_3_array[TISP_SENSORS][9],
	dmsc_uu_np_4_array[TISP_SENSORS][9], dmsc_uu_np_5_array[TISP_SENSORS][9],
	dmsc_uu_np_6_array[TISP_SENSORS][9], dmsc_uu_np_7_array[TISP_SENSORS][9],
	dmsc_uu_np_8_array[TISP_SENSORS][9], dmsc_uu_np_9_array[TISP_SENSORS][9],
	dmsc_uu_np_10_array[TISP_SENSORS][9], dmsc_uu_np_11_array[TISP_SENSORS][9],
	dmsc_uu_np_12_array[TISP_SENSORS][9], dmsc_uu_np_13_array[TISP_SENSORS][9],
	dmsc_uu_np_14_array[TISP_SENSORS][9], dmsc_uu_np_15_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_0_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_1_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_2_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_3_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_4_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_5_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_6_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_7_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_8_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_9_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_10_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_11_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_12_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_13_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_14_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_15_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_16_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_17_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_18_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_19_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_20_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_21_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_22_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_23_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_24_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_25_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_26_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_27_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_28_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_29_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_30_array[TISP_SENSORS][9],
	dmsc_sp_d_wei_np_31_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_0_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_1_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_2_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_3_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_4_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_5_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_6_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_7_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_8_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_9_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_10_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_11_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_12_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_13_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_14_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_15_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_16_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_17_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_18_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_19_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_20_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_21_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_22_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_23_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_24_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_25_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_26_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_27_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_28_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_29_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_30_array[TISP_SENSORS][9],
	dmsc_sp_ud_wei_np_31_array[TISP_SENSORS][9],
	dmsc_r_gain_0_array[TISP_SENSORS][9], dmsc_r_gain_1_array[TISP_SENSORS][9],
	dmsc_r_gain_2_array[TISP_SENSORS][9], dmsc_r_gain_3_array[TISP_SENSORS][9],
	dmsc_r_gain_4_array[TISP_SENSORS][9], dmsc_r_gain_5_array[TISP_SENSORS][9],
	dmsc_r_gain_6_array[TISP_SENSORS][9], dmsc_r_gain_7_array[TISP_SENSORS][9],
	dmsc_r_gain_8_array[TISP_SENSORS][9], dmsc_r_gain_9_array[TISP_SENSORS][9],
	dmsc_r_gain_10_array[TISP_SENSORS][9],
	dmsc_r_gain_11_array[TISP_SENSORS][9],
	dmsc_r_gain_12_array[TISP_SENSORS][9],
	dmsc_r_gain_13_array[TISP_SENSORS][9], dmsc_g_gain_0_array[TISP_SENSORS][9],
	dmsc_g_gain_1_array[TISP_SENSORS][9], dmsc_g_gain_2_array[TISP_SENSORS][9],
	dmsc_g_gain_3_array[TISP_SENSORS][9], dmsc_g_gain_4_array[TISP_SENSORS][9],
	dmsc_g_gain_5_array[TISP_SENSORS][9], dmsc_g_gain_6_array[TISP_SENSORS][9],
	dmsc_g_gain_7_array[TISP_SENSORS][9], dmsc_g_gain_8_array[TISP_SENSORS][9],
	dmsc_g_gain_9_array[TISP_SENSORS][9], dmsc_g_gain_10_array[TISP_SENSORS][9],
	dmsc_g_gain_11_array[TISP_SENSORS][9],
	dmsc_g_gain_12_array[TISP_SENSORS][9],
	dmsc_g_gain_13_array[TISP_SENSORS][9], dmsc_b_gain_0_array[TISP_SENSORS][9],
	dmsc_b_gain_1_array[TISP_SENSORS][9], dmsc_b_gain_2_array[TISP_SENSORS][9],
	dmsc_b_gain_3_array[TISP_SENSORS][9], dmsc_b_gain_4_array[TISP_SENSORS][9],
	dmsc_b_gain_5_array[TISP_SENSORS][9], dmsc_b_gain_6_array[TISP_SENSORS][9],
	dmsc_b_gain_7_array[TISP_SENSORS][9], dmsc_b_gain_8_array[TISP_SENSORS][9],
	dmsc_b_gain_9_array[TISP_SENSORS][9], dmsc_b_gain_10_array[TISP_SENSORS][9],
	dmsc_b_gain_11_array[TISP_SENSORS][9],
	dmsc_b_gain_12_array[TISP_SENSORS][9],
	dmsc_b_gain_13_array[TISP_SENSORS][9];

/* the interpolated ones at the current gain */
u32 dmsc_win5_hv_edge_thres_1_intp[TISP_SENSORS],
	dmsc_win5_hv_edge_thres_2_intp[TISP_SENSORS],
	dmsc_hv_edge_thres_1_intp[TISP_SENSORS],
	dmsc_hv_edge_thres_2_intp[TISP_SENSORS],
	dmsc_hv_edge_stren_intp[TISP_SENSORS],
	dmsc_aa_edge_thres_1_intp[TISP_SENSORS],
	dmsc_aa_edge_thres_2_intp[TISP_SENSORS],
	dmsc_aa_edge_stren_intp[TISP_SENSORS],
	dmsc_hvaa_edge_thres_1_intp[TISP_SENSORS],
	dmsc_hvaa_edge_thres_2_intp[TISP_SENSORS],
	dmsc_hvaa_edge_stren_intp[TISP_SENSORS],
	dmsc_g_std_stren_intp[TISP_SENSORS], dmsc_uu_thres_intp[TISP_SENSORS],
	dmsc_uu_stren_intp[TISP_SENSORS], dmsc_alias_stren_intp[TISP_SENSORS],
	dmsc_alias_thres_1_intp[TISP_SENSORS],
	dmsc_alias_thres_2_intp[TISP_SENSORS],
	dmsc_nor_alias_blur_thres_intp[TISP_SENSORS],
	dmsc_nor_alias_blur_stren_intp[TISP_SENSORS],
	dmsc_nor_uu_wei_stren_intp[TISP_SENSORS],
	dmsc_alias_dir_diff_thres_rb_intp[TISP_SENSORS],
	dmsc_alias_dir_diff_thres_g_intp[TISP_SENSORS],
	dmsc_alias_dir_intp_sp_stren_intp[TISP_SENSORS],
	dmsc_alias_fusion_thres_1_intp[TISP_SENSORS],
	dmsc_alias_fusion_thres_2_intp[TISP_SENSORS],
	dmsc_alias_fusion_alpha_intp[TISP_SENSORS],
	dmsc_sp_nor_alias_thres_intp[TISP_SENSORS],
	dmsc_sp_d_flat_thres_intp[TISP_SENSORS],
	dmsc_sp_d_flat_stren_intp[TISP_SENSORS],
	dmsc_sp_d_flat_slope_intp[TISP_SENSORS],
	dmsc_sp_d_v2_win5_thres_intp[TISP_SENSORS],
	dmsc_sp_d_v2_sigma_1_intp[TISP_SENSORS],
	dmsc_sp_d_dir_sigma_intp[TISP_SENSORS],
	dmsc_sp_d_dir_thres_intp[TISP_SENSORS],
	dmsc_sp_d_w_sp_stren_intp[TISP_SENSORS],
	dmsc_sp_d_b_sp_stren_intp[TISP_SENSORS],
	dmsc_sp_d_ll_thres_intp[TISP_SENSORS],
	dmsc_sp_d_ll_stren_intp[TISP_SENSORS],
	dmsc_sp_d_hl_thres_intp[TISP_SENSORS],
	dmsc_sp_d_hl_stren_intp[TISP_SENSORS],
	dmsc_sp_d_oe_stren_intp[TISP_SENSORS],
	dmsc_sp_ud_flat_thres_intp[TISP_SENSORS],
	dmsc_sp_ud_flat_stren_intp[TISP_SENSORS],
	dmsc_sp_ud_flat_slope_intp[TISP_SENSORS],
	dmsc_sp_ud_v2_sigma_1_intp[TISP_SENSORS],
	dmsc_sp_ud_w_sp_stren_intp[TISP_SENSORS],
	dmsc_sp_ud_b_sp_stren_intp[TISP_SENSORS],
	dmsc_sp_ud_std_thres_intp[TISP_SENSORS],
	dmsc_sp_ud_std_stren_intp[TISP_SENSORS],
	dmsc_sp_ud_ll_thres_intp[TISP_SENSORS],
	dmsc_sp_ud_ll_stren_intp[TISP_SENSORS],
	dmsc_sp_ud_hl_thres_intp[TISP_SENSORS],
	dmsc_sp_ud_hl_stren_intp[TISP_SENSORS],
	dmsc_sp_ud_oe_stren_intp[TISP_SENSORS],
	dmsc_sp_ud_g_lap_3_std_thres_intp[TISP_SENSORS],
	dmsc_sp_ud_g_lap_3_std_stren_intp[TISP_SENSORS],
	dmsc_fc_alias_stren_intp[TISP_SENSORS],
	dmsc_fc_alias_thres_intp[TISP_SENSORS], dmsc_fc_t1_stren_intp[TISP_SENSORS],
	dmsc_fc_t1_g_std_low_intp[TISP_SENSORS],
	dmsc_fc_t1_g_std_high_intp[TISP_SENSORS],
	dmsc_fc_t1_sat_low_intp[TISP_SENSORS],
	dmsc_fc_t1_sat_high_intp[TISP_SENSORS],
	dmsc_fc_t1_lum_low_intp[TISP_SENSORS],
	dmsc_fc_t1_lum_high_intp[TISP_SENSORS],
	dmsc_fc_t1_h_value_intp[TISP_SENSORS],
	dmsc_fc_t1_h_range_intp[TISP_SENSORS], dmsc_fc_t2_stren_intp[TISP_SENSORS],
	dmsc_fc_t2_g_std_low_intp[TISP_SENSORS],
	dmsc_fc_t2_g_std_high_intp[TISP_SENSORS],
	dmsc_fc_t2_sat_low_intp[TISP_SENSORS],
	dmsc_fc_t2_sat_high_intp[TISP_SENSORS],
	dmsc_fc_t2_lum_low_intp[TISP_SENSORS],
	dmsc_fc_t2_lum_high_intp[TISP_SENSORS],
	dmsc_fc_t2_h_value_intp[TISP_SENSORS],
	dmsc_fc_t2_h_range_intp[TISP_SENSORS],
	dmsc_fc_oe_value_thres_intp[TISP_SENSORS],
	dmsc_fc_oe_num_thres_intp[TISP_SENSORS],
	dmsc_fc_oe_stren_intp[TISP_SENSORS], dmsc_fc_oe_h_low_intp[TISP_SENSORS],
	dmsc_fc_oe_h_diff_intp[TISP_SENSORS], dmsc_fc_oe_sat_low_intp[TISP_SENSORS],
	dmsc_fc_oe_sat_high_intp[TISP_SENSORS],
	dmsc_fc_lum_thres_intp[TISP_SENSORS], dmsc_fc_lum_stren_intp[TISP_SENSORS],
	dmsc_deir_rgb_oe_h_intp[TISP_SENSORS],
	dmsc_deir_rgb_oe_l_intp[TISP_SENSORS], dmsc_deir_ir_oe_h_intp[TISP_SENSORS],
	dmsc_deir_ir_oe_l_intp[TISP_SENSORS],
	dmsc_deir_fusion_thres_intp[TISP_SENSORS],
	dmsc_deir_fusion_stren_intp[TISP_SENSORS],
	dmsc_h_gain_p1_value_intp[TISP_SENSORS],
	dmsc_h_gain_p1_range_intp[TISP_SENSORS],
	dmsc_h_gain_p1_stren_intp[TISP_SENSORS],
	dmsc_h_gain_p2_value_intp[TISP_SENSORS],
	dmsc_h_gain_p2_range_intp[TISP_SENSORS],
	dmsc_h_gain_p2_stren_intp[TISP_SENSORS],
	dmsc_h_gain_p3_value_intp[TISP_SENSORS],
	dmsc_h_gain_p3_range_intp[TISP_SENSORS],
	dmsc_h_gain_p3_stren_intp[TISP_SENSORS], dmsc_uu_np_0_intp[TISP_SENSORS],
	dmsc_uu_np_1_intp[TISP_SENSORS], dmsc_uu_np_2_intp[TISP_SENSORS],
	dmsc_uu_np_3_intp[TISP_SENSORS], dmsc_uu_np_4_intp[TISP_SENSORS],
	dmsc_uu_np_5_intp[TISP_SENSORS], dmsc_uu_np_6_intp[TISP_SENSORS],
	dmsc_uu_np_7_intp[TISP_SENSORS], dmsc_uu_np_8_intp[TISP_SENSORS],
	dmsc_uu_np_9_intp[TISP_SENSORS], dmsc_uu_np_10_intp[TISP_SENSORS],
	dmsc_uu_np_11_intp[TISP_SENSORS], dmsc_uu_np_12_intp[TISP_SENSORS],
	dmsc_uu_np_13_intp[TISP_SENSORS], dmsc_uu_np_14_intp[TISP_SENSORS],
	dmsc_uu_np_15_intp[TISP_SENSORS], dmsc_sp_d_wei_np_0_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_1_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_2_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_3_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_4_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_5_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_6_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_7_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_8_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_9_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_10_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_11_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_12_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_13_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_14_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_15_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_16_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_17_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_18_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_19_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_20_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_21_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_22_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_23_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_24_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_25_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_26_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_27_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_28_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_29_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_30_intp[TISP_SENSORS],
	dmsc_sp_d_wei_np_31_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_0_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_1_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_2_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_3_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_4_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_5_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_6_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_7_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_8_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_9_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_10_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_11_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_12_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_13_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_14_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_15_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_16_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_17_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_18_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_19_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_20_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_21_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_22_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_23_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_24_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_25_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_26_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_27_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_28_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_29_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_30_intp[TISP_SENSORS],
	dmsc_sp_ud_wei_np_31_intp[TISP_SENSORS], dmsc_r_gain_0_intp[TISP_SENSORS],
	dmsc_r_gain_1_intp[TISP_SENSORS], dmsc_r_gain_2_intp[TISP_SENSORS],
	dmsc_r_gain_3_intp[TISP_SENSORS], dmsc_r_gain_4_intp[TISP_SENSORS],
	dmsc_r_gain_5_intp[TISP_SENSORS], dmsc_r_gain_6_intp[TISP_SENSORS],
	dmsc_r_gain_7_intp[TISP_SENSORS], dmsc_r_gain_8_intp[TISP_SENSORS],
	dmsc_r_gain_9_intp[TISP_SENSORS], dmsc_r_gain_10_intp[TISP_SENSORS],
	dmsc_r_gain_11_intp[TISP_SENSORS], dmsc_r_gain_12_intp[TISP_SENSORS],
	dmsc_r_gain_13_intp[TISP_SENSORS], dmsc_g_gain_0_intp[TISP_SENSORS],
	dmsc_g_gain_1_intp[TISP_SENSORS], dmsc_g_gain_2_intp[TISP_SENSORS],
	dmsc_g_gain_3_intp[TISP_SENSORS], dmsc_g_gain_4_intp[TISP_SENSORS],
	dmsc_g_gain_5_intp[TISP_SENSORS], dmsc_g_gain_6_intp[TISP_SENSORS],
	dmsc_g_gain_7_intp[TISP_SENSORS], dmsc_g_gain_8_intp[TISP_SENSORS],
	dmsc_g_gain_9_intp[TISP_SENSORS], dmsc_g_gain_10_intp[TISP_SENSORS],
	dmsc_g_gain_11_intp[TISP_SENSORS], dmsc_g_gain_12_intp[TISP_SENSORS],
	dmsc_g_gain_13_intp[TISP_SENSORS], dmsc_b_gain_0_intp[TISP_SENSORS],
	dmsc_b_gain_1_intp[TISP_SENSORS], dmsc_b_gain_2_intp[TISP_SENSORS],
	dmsc_b_gain_3_intp[TISP_SENSORS], dmsc_b_gain_4_intp[TISP_SENSORS],
	dmsc_b_gain_5_intp[TISP_SENSORS], dmsc_b_gain_6_intp[TISP_SENSORS],
	dmsc_b_gain_7_intp[TISP_SENSORS], dmsc_b_gain_8_intp[TISP_SENSORS],
	dmsc_b_gain_9_intp[TISP_SENSORS], dmsc_b_gain_10_intp[TISP_SENSORS],
	dmsc_b_gain_11_intp[TISP_SENSORS], dmsc_b_gain_12_intp[TISP_SENSORS],
	dmsc_b_gain_13_intp[TISP_SENSORS];

static u32 gain_old[TISP_SENSORS];
/* the sharpness knob, one for both sensors */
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
	.offset = offsetof(struct tisp_tuning, dmsc_out_opt),
	.param = dmsc_param,
	.param_num = ARRAY_SIZE(dmsc_param),
	.intp = dmsc_intp,
	.intp_num = ARRAY_SIZE(dmsc_intp),
};

/* the points of the curves, each interpolated on its own */
static u32 * const dmsc_uu_np[] = {
	dmsc_uu_np_0_intp, dmsc_uu_np_1_intp, dmsc_uu_np_2_intp, dmsc_uu_np_3_intp,
	dmsc_uu_np_4_intp, dmsc_uu_np_5_intp, dmsc_uu_np_6_intp, dmsc_uu_np_7_intp,
	dmsc_uu_np_8_intp, dmsc_uu_np_9_intp, dmsc_uu_np_10_intp,
	dmsc_uu_np_11_intp, dmsc_uu_np_12_intp, dmsc_uu_np_13_intp,
	dmsc_uu_np_14_intp, dmsc_uu_np_15_intp,
};
static u32 * const dmsc_sp_d_wei_np[] = {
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
	dmsc_sp_d_wei_np_30_intp, dmsc_sp_d_wei_np_31_intp,
};
static u32 * const dmsc_sp_ud_wei_np[] = {
	dmsc_sp_ud_wei_np_0_intp, dmsc_sp_ud_wei_np_1_intp, dmsc_sp_ud_wei_np_2_intp,
	dmsc_sp_ud_wei_np_3_intp, dmsc_sp_ud_wei_np_4_intp, dmsc_sp_ud_wei_np_5_intp,
	dmsc_sp_ud_wei_np_6_intp, dmsc_sp_ud_wei_np_7_intp, dmsc_sp_ud_wei_np_8_intp,
	dmsc_sp_ud_wei_np_9_intp, dmsc_sp_ud_wei_np_10_intp,
	dmsc_sp_ud_wei_np_11_intp, dmsc_sp_ud_wei_np_12_intp,
	dmsc_sp_ud_wei_np_13_intp, dmsc_sp_ud_wei_np_14_intp,
	dmsc_sp_ud_wei_np_15_intp, dmsc_sp_ud_wei_np_16_intp,
	dmsc_sp_ud_wei_np_17_intp, dmsc_sp_ud_wei_np_18_intp,
	dmsc_sp_ud_wei_np_19_intp, dmsc_sp_ud_wei_np_20_intp,
	dmsc_sp_ud_wei_np_21_intp, dmsc_sp_ud_wei_np_22_intp,
	dmsc_sp_ud_wei_np_23_intp, dmsc_sp_ud_wei_np_24_intp,
	dmsc_sp_ud_wei_np_25_intp, dmsc_sp_ud_wei_np_26_intp,
	dmsc_sp_ud_wei_np_27_intp, dmsc_sp_ud_wei_np_28_intp,
	dmsc_sp_ud_wei_np_29_intp, dmsc_sp_ud_wei_np_30_intp,
	dmsc_sp_ud_wei_np_31_intp,
};
static u32 * const dmsc_r_gain[] = {
	dmsc_r_gain_0_intp, dmsc_r_gain_1_intp, dmsc_r_gain_2_intp,
	dmsc_r_gain_3_intp, dmsc_r_gain_4_intp, dmsc_r_gain_5_intp,
	dmsc_r_gain_6_intp, dmsc_r_gain_7_intp, dmsc_r_gain_8_intp,
	dmsc_r_gain_9_intp, dmsc_r_gain_10_intp, dmsc_r_gain_11_intp,
	dmsc_r_gain_12_intp, dmsc_r_gain_13_intp,
};
static u32 * const dmsc_g_gain[] = {
	dmsc_g_gain_0_intp, dmsc_g_gain_1_intp, dmsc_g_gain_2_intp,
	dmsc_g_gain_3_intp, dmsc_g_gain_4_intp, dmsc_g_gain_5_intp,
	dmsc_g_gain_6_intp, dmsc_g_gain_7_intp, dmsc_g_gain_8_intp,
	dmsc_g_gain_9_intp, dmsc_g_gain_10_intp, dmsc_g_gain_11_intp,
	dmsc_g_gain_12_intp, dmsc_g_gain_13_intp,
};
static u32 * const dmsc_b_gain[] = {
	dmsc_b_gain_0_intp, dmsc_b_gain_1_intp, dmsc_b_gain_2_intp,
	dmsc_b_gain_3_intp, dmsc_b_gain_4_intp, dmsc_b_gain_5_intp,
	dmsc_b_gain_6_intp, dmsc_b_gain_7_intp, dmsc_b_gain_8_intp,
	dmsc_b_gain_9_intp, dmsc_b_gain_10_intp, dmsc_b_gain_11_intp,
	dmsc_b_gain_12_intp, dmsc_b_gain_13_intp,
};

/* what does not depend on the gain */
void tisp_dmsc_noref_reg_cfg(u8 vi)
{
	int i;

	system_reg_write(DMSC_BASE, dmsc_out_opt[vi]);
	system_reg_write(DMSC_BASE + 0x54, dmsc_sp_d_limit_array[vi][0]);
	system_reg_write(DMSC_BASE + 0x58, dmsc_sp_d_limit_array[vi][1]);
	system_reg_write(DMSC_BASE + 0x6c, dmsc_sp_ud_limit_array[vi][0]);
	system_reg_write(DMSC_BASE + 0x70, dmsc_sp_ud_limit_array[vi][1]);
	system_reg_write(DMSC_BASE + 0x90, dmsc_fc_slope_array[vi][3] |
			dmsc_fc_slope_array[vi][0] << 6 | dmsc_fc_slope_array[vi][1] << 16);
	system_reg_write(DMSC_BASE + 0xb0, dmsc_sp_ud_con_0_array[vi][12] |
			dmsc_sp_ud_con_0_array[vi][11] << 8 |
			dmsc_sp_ud_con_0_array[vi][10] << 15 |
			dmsc_sp_ud_con_0_array[vi][9] << 27);
	system_reg_write(DMSC_BASE + 0xb4, dmsc_sp_ud_con_0_array[vi][5] |
			dmsc_sp_ud_con_0_array[vi][4] << 4 |
			dmsc_sp_ud_con_0_array[vi][3] << 8 |
			dmsc_sp_ud_con_0_array[vi][2] << 16 |
			dmsc_sp_ud_con_0_array[vi][1] << 24 |
			dmsc_sp_ud_con_0_array[vi][0] << 27);
	system_reg_write(DMSC_BASE + 0x144, dmsc_deir_con_par_array[vi][1] |
			dmsc_deir_con_par_array[vi][0] << 8);
	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x150 + i * 4, dmsc_deir_r_array[vi][2 * i] |
				dmsc_deir_r_array[vi][2 * i + 1] << 16);
	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x160 + i * 4, dmsc_deir_g_array[vi][2 * i] |
				dmsc_deir_g_array[vi][2 * i + 1] << 16);
	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x170 + i * 4, dmsc_deir_b_array[vi][2 * i] |
				dmsc_deir_b_array[vi][2 * i + 1] << 16);
	system_reg_write(DMSC_BASE + 0x184, dmsc_awb_gain_array[vi][1] |
			dmsc_awb_gain_array[vi][0] << 16 | dmsc_awb_gain_array[vi][2] << 28);
	system_reg_write(DMSC_BASE + 0x1a8, dmsc_uu_full_en_array[vi][1] << 24);
	for (i = 0; i < 3; i++)
		system_reg_write(DMSC_BASE + 0x1c4 + i * 12,
				dmsc_h_gain_con_array[vi][2 * i] |
				dmsc_h_gain_con_array[vi][2 * i + 1] << 16);
	system_reg_write(DMSC_BASE + 0x1e0, dmsc_h_gain_con_array[vi][6] | 1 << 8);
	system_reg_write(DMSC_BASE + 0x1f8, dmsc_fc_slope_array[vi][2] |
			dmsc_fc_en_array[vi][0] << 8 | dmsc_fc_slope_array[vi][4] << 12 |
			dmsc_fc_en_array[vi][1] << 20);
}

/* what does depend on it */
void tisp_dmsc_ref_reg_cfg(u8 vi)
{
	int i;

	system_reg_write(DMSC_BASE + 0x4, dmsc_uu_con_par_array[vi][1] |
			dmsc_uu_con_par_array[vi][0] << 8 | dmsc_g_std_stren_intp[vi] << 10 |
			dmsc_uu_full_en_array[vi][0] << 31);
	system_reg_write(DMSC_BASE + 0x8, dmsc_uu_stren_intp[vi] |
			dmsc_uu_thres_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0xc, dmsc_alias_dir_diff_thres_g_intp[vi] |
			dmsc_alias_dir_diff_thres_rb_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x10, dmsc_win5_hv_edge_thres_1_intp[vi] << 1 |
			dmsc_win5_hv_edge_thres_2_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0x14, dmsc_hv_edge_thres_1_intp[vi] << 1 |
			dmsc_hv_edge_thres_2_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0x20, dmsc_hv_edge_stren_intp[vi] << 2 |
			dmsc_dir_con_par_array[vi][1] << 16 |
			dmsc_dir_con_par_array[vi][0] << 24);
	system_reg_write(DMSC_BASE + 0x24, dmsc_aa_edge_thres_1_intp[vi] << 1 |
			dmsc_aa_edge_thres_2_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0x28, dmsc_aa_edge_stren_intp[vi] << 2 |
			dmsc_dir_con_par_array[vi][3] << 16 |
			dmsc_dir_con_par_array[vi][2] << 24);
	system_reg_write(DMSC_BASE + 0x2c, dmsc_hvaa_edge_thres_1_intp[vi] << 1 |
			dmsc_hvaa_edge_thres_2_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0x30, dmsc_hvaa_edge_stren_intp[vi] << 2 |
			dmsc_dir_con_par_array[vi][5] << 16 |
			dmsc_dir_con_par_array[vi][4] << 24);
	system_reg_write(DMSC_BASE + 0x34, dmsc_alias_con_par_array[vi][1] |
			dmsc_alias_con_par_array[vi][2] << 6 |
			dmsc_alias_con_par_array[vi][0] << 10 |
			dmsc_alias_stren_intp[vi] << 20);
	system_reg_write(DMSC_BASE + 0x38, dmsc_alias_thres_1_intp[vi] |
			dmsc_alias_thres_2_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x3c, dmsc_nor_alias_blur_thres_intp[vi] << 1 |
			dmsc_nor_alias_blur_stren_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0x40, dmsc_nor_con_par_array[vi][1] |
			dmsc_nor_uu_wei_stren_intp[vi] << 8 |
			dmsc_nor_con_par_array[vi][0] << 16);
	system_reg_write(DMSC_BASE + 0x44, dmsc_sp_d_con_array[vi][0] << 2 |
			dmsc_sp_d_dir_sigma_intp[vi] << 7 |
			dmsc_sp_d_v2_sigma_1_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0x48, dmsc_sp_d_b_sp_stren_intp[vi] |
			dmsc_sp_d_w_sp_stren_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x4c, dmsc_sp_d_ll_stren_intp[vi] << 2 |
			dmsc_sp_d_hl_stren_intp[vi] << 18);
	system_reg_write(DMSC_BASE + 0x50, dmsc_sp_d_ll_thres_intp[vi] << 4 |
			((dmsc_sp_d_hl_thres_intp[vi] << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x5c, dmsc_sp_ud_con_0_array[vi][13] << 2 |
			dmsc_sp_ud_con_0_array[vi][6] << 4 |
			dmsc_sp_ud_con_0_array[vi][7] << 8 |
			dmsc_sp_ud_con_0_array[vi][8] << 12 |
			dmsc_sp_ud_v2_sigma_1_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x60, dmsc_sp_ud_b_sp_stren_intp[vi] |
			dmsc_sp_ud_w_sp_stren_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x64, dmsc_sp_ud_ll_stren_intp[vi] << 4 |
			dmsc_sp_ud_hl_stren_intp[vi] << 20);
	system_reg_write(DMSC_BASE + 0x68, dmsc_sp_ud_ll_thres_intp[vi] << 4 |
			((dmsc_sp_ud_hl_thres_intp[vi] << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x74, dmsc_sp_d_con_0_array[vi][1] |
			dmsc_sp_nor_alias_thres_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0x78, dmsc_alias_fusion_thres_1_intp[vi] |
			dmsc_alias_fusion_thres_2_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0x7c, dmsc_alias_fusion_slope_2[vi] |
			dmsc_alias_fusion_alpha_intp[vi] << 5 |
			dmsc_alias_dir_intp_sp_stren_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x80, dmsc_fc_oe_stren_intp[vi] |
			dmsc_fc_t2_stren_intp[vi] << 7 | dmsc_fc_t1_stren_intp[vi] << 14 |
			dmsc_fc_alias_stren_intp[vi] << 21);
	system_reg_write(DMSC_BASE + 0x84, dmsc_fc_t1_g_std_low_intp[vi] |
			dmsc_fc_alias_thres_intp[vi] << 17);
	system_reg_write(DMSC_BASE + 0x88, dmsc_fc_t1_lum_low_intp[vi] << 4 |
			dmsc_fc_t1_sat_high_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x8c, ((dmsc_fc_oe_value_thres_intp[vi] << 4) + 15) |
			dmsc_fc_oe_num_thres_intp[vi] << 12 |
			dmsc_fc_t2_g_std_low_intp[vi] << 19);
	system_reg_write(DMSC_BASE + 0x9c, dmsc_fc_t1_g_std_high_intp[vi] |
			dmsc_fc_t2_g_std_high_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0xa4, dmsc_sp_d_con_0_array[vi][0] |
			dmsc_sp_d_v2_win5_thres_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0xac, dmsc_sp_d_oe_stren_intp[vi] << 2 |
			dmsc_sp_d_con_array[vi][1] << 16);
	system_reg_write(DMSC_BASE + 0xb8, dmsc_sp_ud_std_stren_intp[vi] |
			dmsc_sp_ud_con_0_array[vi][14] << 8 |
			dmsc_sp_ud_std_thres_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0xc4, dmsc_sp_ud_con_0_array[vi][16] |
			dmsc_sp_ud_oe_stren_intp[vi] << 12 |
			dmsc_sp_ud_con_0_array[vi][15] << 27);
	system_reg_write(DMSC_BASE + 0x148, dmsc_deir_rgb_oe_l_intp[vi] << 4 |
			((dmsc_deir_rgb_oe_h_intp[vi] << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x14c, dmsc_deir_ir_oe_l_intp[vi] << 4 |
			((dmsc_deir_ir_oe_h_intp[vi] << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x180, dmsc_fc_lum_stren_intp[vi] |
			dmsc_fc_lum_thres_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x188, dmsc_deir_con_par_array[vi][2] |
			dmsc_deir_fusion_stren_intp[vi] << 8 |
			dmsc_deir_fusion_thres_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x1ac, dmsc_sp_d_flat_thres_intp[vi] |
			dmsc_sp_ud_flat_thres_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x1b0, dmsc_sp_d_flat_slope_intp[vi] << 1 |
			dmsc_sp_ud_flat_slope_intp[vi] << 18);
	system_reg_write(DMSC_BASE + 0x1b4, dmsc_sp_d_flat_stren_intp[vi] << 1 |
			dmsc_sp_ud_flat_stren_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x1b8, dmsc_sp_d_dir_thres_intp[vi]);
	system_reg_write(DMSC_BASE + 0x1bc, dmsc_h_gain_p1_value_intp[vi]);
	system_reg_write(DMSC_BASE + 0x1c0, dmsc_h_gain_p1_range_intp[vi] |
			dmsc_h_gain_p1_stren_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x1c8, dmsc_h_gain_p2_value_intp[vi]);
	system_reg_write(DMSC_BASE + 0x1cc, dmsc_h_gain_p2_range_intp[vi] |
			dmsc_h_gain_p2_stren_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x1d4, dmsc_h_gain_p3_value_intp[vi]);
	system_reg_write(DMSC_BASE + 0x1d8, dmsc_h_gain_p3_range_intp[vi] |
			dmsc_h_gain_p3_stren_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x1e4, dmsc_fc_t1_sat_low_intp[vi] |
			((dmsc_fc_t1_lum_high_intp[vi] << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x1e8, dmsc_fc_t1_h_value_intp[vi] |
			dmsc_fc_t1_h_range_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x1ec, dmsc_fc_t2_sat_high_intp[vi] |
			dmsc_fc_t2_sat_low_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x1f0, dmsc_fc_t2_lum_low_intp[vi] << 4 |
			((dmsc_fc_t2_lum_high_intp[vi] << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x1f4, dmsc_fc_t2_h_value_intp[vi] |
			dmsc_fc_t2_h_range_intp[vi] << 16);
	system_reg_write(DMSC_BASE + 0x1fc, dmsc_fc_oe_sat_low_intp[vi] << 4 |
			((dmsc_fc_oe_sat_high_intp[vi] << 4) + 15) << 16);
	system_reg_write(DMSC_BASE + 0x200, dmsc_fc_oe_h_low_intp[vi] << 1 |
			((dmsc_fc_oe_h_low_intp[vi] << 1) + dmsc_fc_oe_h_diff_intp[vi]) << 16);
	system_reg_write(DMSC_BASE + 0x204, dmsc_sp_ud_g_lap_3_array[vi][1] |
			dmsc_sp_ud_g_lap_3_std_thres_intp[vi] << 12);
	system_reg_write(DMSC_BASE + 0x208, dmsc_sp_ud_g_lap_3_array[vi][0] |
			dmsc_sp_ud_g_lap_3_std_stren_intp[vi] << 8);
	for (i = 0; i < 8; i++)
		system_reg_write(DMSC_BASE + 0xc8 + i * 4, dmsc_uu_np[2 * i][vi] << 4 |
				dmsc_uu_np[2 * i + 1][vi] << 20);
	for (i = 0; i < 6; i++)
		system_reg_write(DMSC_BASE + 0xf4 + i * 4, dmsc_sp_d_wei_np[5 * i][vi] |
				dmsc_sp_d_wei_np[5 * i + 1][vi] << 6 |
				dmsc_sp_d_wei_np[5 * i + 2][vi] << 12 |
				dmsc_sp_d_wei_np[5 * i + 3][vi] << 18 |
				dmsc_sp_d_wei_np[5 * i + 4][vi] << 24);
	system_reg_write(DMSC_BASE + 0x10c, dmsc_sp_d_wei_np[30][vi] |
			dmsc_sp_d_wei_np[31][vi] << 6);
	for (i = 0; i < 6; i++)
		system_reg_write(DMSC_BASE + 0x11c + i * 4, dmsc_sp_ud_wei_np[5 * i][vi] |
				dmsc_sp_ud_wei_np[5 * i + 1][vi] << 6 |
				dmsc_sp_ud_wei_np[5 * i + 2][vi] << 12 |
				dmsc_sp_ud_wei_np[5 * i + 3][vi] << 18 |
				dmsc_sp_ud_wei_np[5 * i + 4][vi] << 24);
	system_reg_write(DMSC_BASE + 0x134, dmsc_sp_ud_wei_np[30][vi] |
			dmsc_sp_ud_wei_np[31][vi] << 6);
	for (i = 0; i < 7; i++)
		system_reg_write(DMSC_BASE + 0x20c + i * 4, dmsc_r_gain[2 * i][vi] |
				dmsc_r_gain[2 * i + 1][vi] << 16);
	for (i = 0; i < 7; i++)
		system_reg_write(DMSC_BASE + 0x228 + i * 4, dmsc_g_gain[2 * i][vi] |
				dmsc_g_gain[2 * i + 1][vi] << 16);
	for (i = 0; i < 7; i++)
		system_reg_write(DMSC_BASE + 0x244 + i * 4, dmsc_b_gain[2 * i][vi] |
				dmsc_b_gain[2 * i + 1][vi] << 16);
}

int tisp_dmsc_intp(u8 vi, u32 gain)
{
	tiz_interpolate(&dmsc_module, vi, gain);

	return 0;
}

int tisp_dmsc_all_reg_refresh(u8 vi, u32 gain)
{
	tisp_dmsc_intp(vi, gain);
	tisp_dmsc_noref_reg_cfg(vi);
	tisp_dmsc_ref_reg_cfg(vi);
	system_reg_write(DMSC_UPDATE, 1);

	return 0;
}

/* all registers again, for the other sensor's turn */
void tisp_dmsc_all_reg_cfg(u8 vi)
{
	tisp_dmsc_noref_reg_cfg(vi);
	tisp_dmsc_ref_reg_cfg(vi);
	system_reg_write(DMSC_UPDATE, 1);
}

int tisp_dmsc_intp_reg_refresh(u8 vi, u32 gain)
{
	tisp_dmsc_intp(vi, gain);
	tisp_dmsc_ref_reg_cfg(vi);
	system_reg_write(DMSC_UPDATE, 1);

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_dmsc_par_refresh(u8 vi, u32 gain, u32 step, int update)
{
	if (gain_old[vi] == TIZ_GAIN_NONE) {
		gain_old[vi] = gain;
		tisp_dmsc_all_reg_refresh(vi, gain);
	} else if (tiz_absdiff(gain, gain_old[vi]) >= step) {
		gain_old[vi] = gain;
		tisp_dmsc_intp_reg_refresh(vi, gain);
	}

	if (update == 1)
		system_reg_write(DMSC_UPDATE, 1);

	return 0;
}

int tisp_dmsc_refresh(u8 vi, u32 gain)
{
	tisp_dmsc_par_refresh(vi, gain, 256, 1);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_dmsc_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&dmsc_module, vi, buf, size);
}

int tisp_dmsc_param_array_set(u8 vi, void *buf)
{
	tiz_param_set(&dmsc_module, vi, buf);
	tisp_dmsc_all_reg_refresh(vi, gain_old[vi]);

	return 0;
}

/* the tables that the sharpness knob scales, and where they end up at 256 */
static const struct {
	u32 (*table)[TIZ_GAIN_POINTS];
	u32 max;
} dmsc_sharpness[] = {
	{ dmsc_sp_d_w_sp_stren_array, 1023 },
	{ dmsc_sp_d_b_sp_stren_array, 1023 },
	{ dmsc_sp_ud_w_sp_stren_array, 4095 },
	{ dmsc_sp_ud_b_sp_stren_array, 4095 },
	{ dmsc_uu_stren_array, 4095 },
};

int tisp_dmsc_sharpness_set(u8 vi, u8 ratio)
{
	const u32 *src;
	u32 *dst, max;
	int i, j;

	dmsc_ratio = ratio;
	if (!tisp_is_started(vi))	/* tisp_dmsc_init() applies it: was not checked */
		return 0;
	for (i = 0; i < ARRAY_SIZE(dmsc_sharpness); i++) {
		dst = dmsc_sharpness[i].table[vi];
		max = dmsc_sharpness[i].max;
		src = tiz_param_tuned(&dmsc_module, vi, dmsc_sharpness[i].table);
		for (j = 0; j < TIZ_GAIN_POINTS; j++) {
			if (ratio <= TIZ_RATIO_UNITY)
				dst[j] = src[j] * ratio >> 7;
			else
				dst[j] = src[j] + ((max - src[j]) * (ratio - 128) >> 7);
		}
	}

	return tisp_dmsc_all_reg_refresh(vi, gain_old[vi]);
}

int tisp_dmsc_sharpness_get(u8 vi)
{
	return dmsc_ratio;
}

int tiziano_dmsc_params_refresh(u8 vi)
{
	tiz_param_load(&dmsc_module, vi, TIZ_LOAD_ALL);
	if (dmsc_ratio != TIZ_RATIO_UNITY)
		tisp_dmsc_sharpness_set(vi, dmsc_ratio);

	return 0;
}

int tiziano_dmsc_dn_params_refresh(u8 vi)
{
	tiziano_dmsc_params_refresh(vi);
	tisp_dmsc_all_reg_refresh(vi, gain_old[vi]);

	return 0;
}

int tisp_dmsc_init(u8 vi)
{
	tiziano_dmsc_params_refresh(vi);
	gain_old[vi] = TIZ_GAIN_NONE;
	tisp_dmsc_par_refresh(vi, TIZ_GAIN_1X, TIZ_GAIN_1X, 1);

	return 0;
}
