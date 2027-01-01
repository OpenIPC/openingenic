/*
 * Temporal (3D) and spatial (2D) noise reduction of luma and chroma (mdns).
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

#define MDNS_BASE		0x1b00
#define MDNS_CTRL		(MDNS_BASE + 0x4)
#define MDNS_CTRL_LOAD		0x111		/* the registers take effect */
#define MDNS_START		(MDNS_BASE + 0x50)
#define MDNS_TOP		(MDNS_BASE + 0x60)
#define MDNS_TOP_FIXED		(BIT(10) | BIT(26))
#define MDNS_STA_GRID		(MDNS_BASE + 0x70)
#define MDNS_PBT_GRID		(MDNS_BASE + 0xb0)

/* tuning parameters */
u32 mdns_top_func_array[24], mdns_sta_size_array[9], mdns_pbt_size_array[9],
	mdns_pbt_ponit_array[2], mdns_y_sad_thres_array[9],
	mdns_y_sta_thres_array[9], mdns_y_pbt_thres_array[9],
	mdns_y_sad_stren_array[9], mdns_y_sta_stren_array[9],
	mdns_y_pbt_stren_array[9], mdns_y_sad_win_opt_array[9],
	mdns_y_sta_win_opt_array[9], mdns_y_pbt_win_opt_array[9],
	mdns_y_sad_win_wei_array[9], mdns_y_sta_win_wei_array[9],
	mdns_y_pbt_win_wei_array[9], mdns_y_sta_mv_num_array[9],
	mdns_y_pbt_mv_num_array[9], mdns_y_sta_mx_num_array[9],
	mdns_y_pbt_mx_num_array[9], mdns_y_sad_npv_array[4],
	mdns_y_sta_npv_array[32], mdns_y_pbt_npv_array[32],
	mdns_y_ref_wei_min_array[9], mdns_y_ref_wei_max_array[9],
	mdns_y_edge_type_array, mdns_y_edge_win_array[9],
	mdns_y_bi_thres_array[9], mdns_y_smj_thres_array[9],
	mdns_y_shp_swei_array[9], mdns_y_shp_mwei_array[9],
	mdns_y_cs_bhold_array[9], mdns_y_cm_bhold_array[9],
	mdns_y_rs_bhold_array[9], mdns_y_rm_bhold_array[9],
	mdns_y_cs_bwin_array[9], mdns_y_cm_bwin_array[9],
	mdns_y_rs_bwin_array[9], mdns_y_rm_bwin_array[9],
	mdns_y_cs_iwin_array[9], mdns_y_cm_iwin_array[9],
	mdns_y_rs_iwin_array[9], mdns_y_rm_iwin_array[9],
	mdns_y_cs_ewin_array[9], mdns_y_cm_ewin_array[9],
	mdns_y_rs_ewin_array[9], mdns_y_rm_ewin_array[9],
	mdns_y_cs_sego_array[9], mdns_y_cm_sego_array[9],
	mdns_y_rs_sego_array[9], mdns_y_rm_sego_array[9],
	mdns_y_cs_stren_array[9], mdns_y_cm_stren_array[9],
	mdns_y_rs_stren_array[9], mdns_y_rm_stren_array[9],
	mdns_y_cs_npv_array[16], mdns_y_cm_npv_array[16],
	mdns_y_rs_npv_array[16], mdns_y_rm_npv_array[16],
	mdns_y_shp_c_0_npv_array[9], mdns_y_shp_c_1_npv_array[9],
	mdns_y_shp_c_2_npv_array[9], mdns_y_shp_c_3_npv_array[9],
	mdns_y_shp_c_4_npv_array[9], mdns_y_shp_c_5_npv_array[9],
	mdns_y_shp_c_6_npv_array[9], mdns_y_shp_c_7_npv_array[9],
	mdns_y_shp_c_8_npv_array[9], mdns_y_shp_c_9_npv_array[9],
	mdns_y_shp_c_a_npv_array[9], mdns_y_shp_c_b_npv_array[9],
	mdns_y_shp_c_c_npv_array[9], mdns_y_shp_c_d_npv_array[9],
	mdns_y_shp_c_e_npv_array[9], mdns_y_shp_c_f_npv_array[9],
	mdns_y_shp_r_0_npv_array[9], mdns_y_shp_r_1_npv_array[9],
	mdns_y_shp_r_2_npv_array[9], mdns_y_shp_r_3_npv_array[9],
	mdns_y_shp_r_4_npv_array[9], mdns_y_shp_r_5_npv_array[9],
	mdns_y_shp_r_6_npv_array[9], mdns_y_shp_r_7_npv_array[9],
	mdns_y_shp_r_8_npv_array[9], mdns_y_shp_r_9_npv_array[9],
	mdns_y_shp_r_a_npv_array[9], mdns_y_shp_r_b_npv_array[9],
	mdns_y_shp_r_c_npv_array[9], mdns_y_shp_r_d_npv_array[9],
	mdns_y_shp_r_e_npv_array[9], mdns_y_shp_r_f_npv_array[9],
	mdns_y_adj_cnr_array[4], mdns_y_fluct_lmt_array[8],
	mdns_y_adj_sta_array[9], mdns_y_adj_tedg_s_array[9],
	mdns_y_adj_wedg_s_array[9], mdns_y_adj_tedg_n_array[8],
	mdns_y_adj_wedg_n_array[8], mdns_y_adj_lum_win_array,
	mdns_y_adj_tlum_s_array[9], mdns_y_adj_wlum_s_array[9],
	mdns_y_adj_tlum_n_array[16], mdns_y_adj_wlum_n_array[16],
	mdns_c_sad_thres_array[9], mdns_c_sad_win_opt_array[9],
	mdns_c_sad_stren_array[9], mdns_c_sta_stren_array[9],
	mdns_c_pbt_stren_array[9], mdns_c_sad_npv_array[4],
	mdns_c_sta_npv_array[32], mdns_c_pbt_npv_array[32],
	mdns_c_ref_wei_min_array[9], mdns_c_ref_wei_max_array[9],
	mdns_c_cur_blur_array[9], mdns_c_ref_blur_array[9],
	mdns_c_smj_thres_array[9], mdns_c_sfla_boh_t_array[9],
	mdns_c_sfla_cut_t_array[9], mdns_c_sfla_boh_s_array[9],
	mdns_c_sfla_cut_s_array[9], mdns_c_mfla_boh_t_array[9],
	mdns_c_mfla_cut_t_array[9], mdns_c_mfla_boh_s_array[9],
	mdns_c_mfla_cut_s_array[9], mdns_c_adj_cnr_array[4],
	mdns_c_adj_sta_array[6], mdns_c_adj_tcrm_s_array[9],
	mdns_c_adj_wcrm_s_array[9], mdns_c_adj_tcrm_n_array[8],
	mdns_c_adj_wcrm_n_array[8];

/* the interpolated ones at the current gain */
u32 mdns_sta_size_intp, mdns_pbt_size_intp, mdns_y_sad_thres_intp,
	mdns_y_sta_thres_intp, mdns_y_pbt_thres_intp, mdns_y_sad_stren_intp,
	mdns_y_sta_stren_intp, mdns_y_pbt_stren_intp, mdns_y_sad_win_opt_intp,
	mdns_y_sta_win_opt_intp, mdns_y_pbt_win_opt_intp,
	mdns_y_sad_win_wei_intp, mdns_y_sta_win_wei_intp,
	mdns_y_pbt_win_wei_intp, mdns_y_sta_mv_num_intp, mdns_y_pbt_mv_num_intp,
	mdns_y_sta_mx_num_intp, mdns_y_pbt_mx_num_intp, mdns_y_ref_wei_min_intp,
	mdns_y_ref_wei_max_intp, mdns_y_edge_win_intp, mdns_y_bi_thres_intp,
	mdns_y_smj_thres_intp, mdns_y_shp_swei_intp, mdns_y_shp_mwei_intp,
	mdns_y_cs_bhold_intp, mdns_y_cm_bhold_intp, mdns_y_rs_bhold_intp,
	mdns_y_rm_bhold_intp, mdns_y_cs_bwin_intp, mdns_y_cm_bwin_intp,
	mdns_y_rs_bwin_intp, mdns_y_rm_bwin_intp, mdns_y_cs_iwin_intp,
	mdns_y_cm_iwin_intp, mdns_y_rs_iwin_intp, mdns_y_rm_iwin_intp,
	mdns_y_cs_ewin_intp, mdns_y_cm_ewin_intp, mdns_y_rs_ewin_intp,
	mdns_y_rm_ewin_intp, mdns_y_cs_sego_intp, mdns_y_cm_sego_intp,
	mdns_y_rs_sego_intp, mdns_y_rm_sego_intp, mdns_y_cs_stren_intp,
	mdns_y_cm_stren_intp, mdns_y_rs_stren_intp, mdns_y_rm_stren_intp,
	mdns_y_shp_c_0_npv_intp, mdns_y_shp_c_1_npv_intp,
	mdns_y_shp_c_2_npv_intp, mdns_y_shp_c_3_npv_intp,
	mdns_y_shp_c_4_npv_intp, mdns_y_shp_c_5_npv_intp,
	mdns_y_shp_c_6_npv_intp, mdns_y_shp_c_7_npv_intp,
	mdns_y_shp_c_8_npv_intp, mdns_y_shp_c_9_npv_intp,
	mdns_y_shp_c_a_npv_intp, mdns_y_shp_c_b_npv_intp,
	mdns_y_shp_c_c_npv_intp, mdns_y_shp_c_d_npv_intp,
	mdns_y_shp_c_e_npv_intp, mdns_y_shp_c_f_npv_intp,
	mdns_y_shp_r_0_npv_intp, mdns_y_shp_r_1_npv_intp,
	mdns_y_shp_r_2_npv_intp, mdns_y_shp_r_3_npv_intp,
	mdns_y_shp_r_4_npv_intp, mdns_y_shp_r_5_npv_intp,
	mdns_y_shp_r_6_npv_intp, mdns_y_shp_r_7_npv_intp,
	mdns_y_shp_r_8_npv_intp, mdns_y_shp_r_9_npv_intp,
	mdns_y_shp_r_a_npv_intp, mdns_y_shp_r_b_npv_intp,
	mdns_y_shp_r_c_npv_intp, mdns_y_shp_r_d_npv_intp,
	mdns_y_shp_r_e_npv_intp, mdns_y_shp_r_f_npv_intp,
	mdns_y_adj_tedg_s_intp, mdns_y_adj_wedg_s_intp, mdns_y_adj_tlum_s_intp,
	mdns_y_adj_wlum_s_intp, mdns_c_sad_thres_intp, mdns_c_sad_win_opt_intp,
	mdns_c_sad_stren_intp, mdns_c_sta_stren_intp, mdns_c_pbt_stren_intp,
	mdns_c_ref_wei_min_intp, mdns_c_ref_wei_max_intp, mdns_c_cur_blur_intp,
	mdns_c_ref_blur_intp, mdns_c_smj_thres_intp, mdns_c_sfla_boh_t_intp,
	mdns_c_sfla_cut_t_intp, mdns_c_sfla_boh_s_intp, mdns_c_sfla_cut_s_intp,
	mdns_c_mfla_boh_t_intp, mdns_c_mfla_cut_t_intp, mdns_c_mfla_boh_s_intp,
	mdns_c_mfla_cut_s_intp, mdns_c_adj_tcrm_s_intp, mdns_c_adj_wcrm_s_intp;

static u32 gain_old = TIZ_GAIN_NONE;
static u32 vin_width = 1920, vin_height = 1080;

static const struct tiz_param mdns_param[] = {
	TIZ_PARAM(mdns_top_func_array),
	TIZ_PARAM(mdns_sta_size_array),
	TIZ_PARAM(mdns_pbt_size_array),
	TIZ_PARAM(mdns_pbt_ponit_array),
	TIZ_PARAM(mdns_y_sad_thres_array),
	TIZ_PARAM(mdns_y_sta_thres_array),
	TIZ_PARAM(mdns_y_pbt_thres_array),
	TIZ_PARAM(mdns_y_sad_stren_array),
	TIZ_PARAM(mdns_y_sta_stren_array),
	TIZ_PARAM(mdns_y_pbt_stren_array),
	TIZ_PARAM(mdns_y_sad_win_opt_array),
	TIZ_PARAM(mdns_y_sta_win_opt_array),
	TIZ_PARAM(mdns_y_pbt_win_opt_array),
	TIZ_PARAM(mdns_y_sad_win_wei_array),
	TIZ_PARAM(mdns_y_sta_win_wei_array),
	TIZ_PARAM(mdns_y_pbt_win_wei_array),
	TIZ_PARAM(mdns_y_sta_mv_num_array),
	TIZ_PARAM(mdns_y_pbt_mv_num_array),
	TIZ_PARAM(mdns_y_sta_mx_num_array),
	TIZ_PARAM(mdns_y_pbt_mx_num_array),
	TIZ_PARAM(mdns_y_sad_npv_array),
	TIZ_PARAM(mdns_y_sta_npv_array),
	TIZ_PARAM(mdns_y_pbt_npv_array),
	TIZ_PARAM_APPLY(mdns_y_ref_wei_min_array),
	TIZ_PARAM(mdns_y_ref_wei_max_array),
	TIZ_PARAM(mdns_y_edge_type_array),
	TIZ_PARAM(mdns_y_edge_win_array),
	TIZ_PARAM(mdns_y_bi_thres_array),
	TIZ_PARAM(mdns_y_smj_thres_array),
	TIZ_PARAM(mdns_y_shp_swei_array),
	TIZ_PARAM(mdns_y_shp_mwei_array),
	TIZ_PARAM(mdns_y_cs_bhold_array),
	TIZ_PARAM(mdns_y_cm_bhold_array),
	TIZ_PARAM(mdns_y_rs_bhold_array),
	TIZ_PARAM(mdns_y_rm_bhold_array),
	TIZ_PARAM(mdns_y_cs_bwin_array),
	TIZ_PARAM(mdns_y_cm_bwin_array),
	TIZ_PARAM(mdns_y_rs_bwin_array),
	TIZ_PARAM(mdns_y_rm_bwin_array),
	TIZ_PARAM(mdns_y_cs_iwin_array),
	TIZ_PARAM(mdns_y_cm_iwin_array),
	TIZ_PARAM(mdns_y_rs_iwin_array),
	TIZ_PARAM(mdns_y_rm_iwin_array),
	TIZ_PARAM(mdns_y_cs_ewin_array),
	TIZ_PARAM(mdns_y_cm_ewin_array),
	TIZ_PARAM(mdns_y_rs_ewin_array),
	TIZ_PARAM(mdns_y_rm_ewin_array),
	TIZ_PARAM(mdns_y_cs_sego_array),
	TIZ_PARAM(mdns_y_cm_sego_array),
	TIZ_PARAM(mdns_y_rs_sego_array),
	TIZ_PARAM(mdns_y_rm_sego_array),
	TIZ_PARAM(mdns_y_cs_stren_array),
	TIZ_PARAM(mdns_y_cm_stren_array),
	TIZ_PARAM(mdns_y_rs_stren_array),
	TIZ_PARAM(mdns_y_rm_stren_array),
	TIZ_PARAM(mdns_y_cs_npv_array),
	TIZ_PARAM(mdns_y_cm_npv_array),
	TIZ_PARAM_APPLY(mdns_y_rs_npv_array),
	TIZ_PARAM_APPLY(mdns_y_rm_npv_array),
	TIZ_PARAM_APPLY(mdns_y_shp_c_0_npv_array),
	TIZ_PARAM(mdns_y_shp_c_1_npv_array),
	TIZ_PARAM(mdns_y_shp_c_2_npv_array),
	TIZ_PARAM(mdns_y_shp_c_3_npv_array),
	TIZ_PARAM(mdns_y_shp_c_4_npv_array),
	TIZ_PARAM(mdns_y_shp_c_5_npv_array),
	TIZ_PARAM(mdns_y_shp_c_6_npv_array),
	TIZ_PARAM(mdns_y_shp_c_7_npv_array),
	TIZ_PARAM(mdns_y_shp_c_8_npv_array),
	TIZ_PARAM(mdns_y_shp_c_9_npv_array),
	TIZ_PARAM(mdns_y_shp_c_a_npv_array),
	TIZ_PARAM(mdns_y_shp_c_b_npv_array),
	TIZ_PARAM(mdns_y_shp_c_c_npv_array),
	TIZ_PARAM(mdns_y_shp_c_d_npv_array),
	TIZ_PARAM(mdns_y_shp_c_e_npv_array),
	TIZ_PARAM(mdns_y_shp_c_f_npv_array),
	TIZ_PARAM(mdns_y_shp_r_0_npv_array),
	TIZ_PARAM(mdns_y_shp_r_1_npv_array),
	TIZ_PARAM(mdns_y_shp_r_2_npv_array),
	TIZ_PARAM(mdns_y_shp_r_3_npv_array),
	TIZ_PARAM(mdns_y_shp_r_4_npv_array),
	TIZ_PARAM(mdns_y_shp_r_5_npv_array),
	TIZ_PARAM(mdns_y_shp_r_6_npv_array),
	TIZ_PARAM(mdns_y_shp_r_7_npv_array),
	TIZ_PARAM(mdns_y_shp_r_8_npv_array),
	TIZ_PARAM(mdns_y_shp_r_9_npv_array),
	TIZ_PARAM(mdns_y_shp_r_a_npv_array),
	TIZ_PARAM(mdns_y_shp_r_b_npv_array),
	TIZ_PARAM(mdns_y_shp_r_c_npv_array),
	TIZ_PARAM(mdns_y_shp_r_d_npv_array),
	TIZ_PARAM(mdns_y_shp_r_e_npv_array),
	TIZ_PARAM(mdns_y_shp_r_f_npv_array),
	TIZ_PARAM(mdns_y_adj_cnr_array),
	TIZ_PARAM(mdns_y_fluct_lmt_array),
	TIZ_PARAM(mdns_y_adj_sta_array),
	TIZ_PARAM(mdns_y_adj_tedg_s_array),
	TIZ_PARAM(mdns_y_adj_wedg_s_array),
	TIZ_PARAM(mdns_y_adj_tedg_n_array),
	TIZ_PARAM(mdns_y_adj_wedg_n_array),
	TIZ_PARAM(mdns_y_adj_lum_win_array),
	TIZ_PARAM(mdns_y_adj_tlum_s_array),
	TIZ_PARAM(mdns_y_adj_wlum_s_array),
	TIZ_PARAM(mdns_y_adj_tlum_n_array),
	TIZ_PARAM(mdns_y_adj_wlum_n_array),
	TIZ_PARAM(mdns_c_sad_thres_array),
	TIZ_PARAM(mdns_c_sad_win_opt_array),
	TIZ_PARAM(mdns_c_sad_stren_array),
	TIZ_PARAM(mdns_c_sta_stren_array),
	TIZ_PARAM(mdns_c_pbt_stren_array),
	TIZ_PARAM(mdns_c_sad_npv_array),
	TIZ_PARAM(mdns_c_sta_npv_array),
	TIZ_PARAM(mdns_c_pbt_npv_array),
	TIZ_PARAM(mdns_c_ref_wei_min_array),
	TIZ_PARAM(mdns_c_ref_wei_max_array),
	TIZ_PARAM(mdns_c_cur_blur_array),
	TIZ_PARAM(mdns_c_ref_blur_array),
	TIZ_PARAM(mdns_c_smj_thres_array),
	TIZ_PARAM(mdns_c_sfla_boh_t_array),
	TIZ_PARAM(mdns_c_sfla_cut_t_array),
	TIZ_PARAM(mdns_c_sfla_boh_s_array),
	TIZ_PARAM(mdns_c_sfla_cut_s_array),
	TIZ_PARAM(mdns_c_mfla_boh_t_array),
	TIZ_PARAM(mdns_c_mfla_cut_t_array),
	TIZ_PARAM(mdns_c_mfla_boh_s_array),
	TIZ_PARAM(mdns_c_mfla_cut_s_array),
	TIZ_PARAM(mdns_c_adj_cnr_array),
	TIZ_PARAM(mdns_c_adj_sta_array),
	TIZ_PARAM(mdns_c_adj_tcrm_s_array),
	TIZ_PARAM(mdns_c_adj_wcrm_s_array),
	TIZ_PARAM(mdns_c_adj_tcrm_n_array),
	TIZ_PARAM_APPLY(mdns_c_adj_wcrm_n_array),
};

static const struct tiz_intp mdns_intp[] = {
	TIZ_INTP(mdns_sta_size),
	TIZ_INTP(mdns_pbt_size),
	TIZ_INTP(mdns_y_sad_thres),
	TIZ_INTP(mdns_y_sta_thres),
	TIZ_INTP(mdns_y_pbt_thres),
	TIZ_INTP(mdns_y_sad_stren),
	TIZ_INTP(mdns_y_sta_stren),
	TIZ_INTP(mdns_y_pbt_stren),
	TIZ_INTP(mdns_y_sad_win_opt),
	TIZ_INTP(mdns_y_sta_win_opt),
	TIZ_INTP(mdns_y_pbt_win_opt),
	TIZ_INTP(mdns_y_sad_win_wei),
	TIZ_INTP(mdns_y_sta_win_wei),
	TIZ_INTP(mdns_y_pbt_win_wei),
	TIZ_INTP(mdns_y_sta_mv_num),
	TIZ_INTP(mdns_y_pbt_mv_num),
	TIZ_INTP(mdns_y_sta_mx_num),
	TIZ_INTP(mdns_y_pbt_mx_num),
	TIZ_INTP(mdns_y_ref_wei_min),
	TIZ_INTP(mdns_y_ref_wei_max),
	TIZ_INTP(mdns_y_edge_win),
	TIZ_INTP(mdns_y_bi_thres),
	TIZ_INTP(mdns_y_smj_thres),
	TIZ_INTP(mdns_y_shp_swei),
	TIZ_INTP(mdns_y_shp_mwei),
	TIZ_INTP(mdns_y_cs_bhold),
	TIZ_INTP(mdns_y_cm_bhold),
	TIZ_INTP(mdns_y_rs_bhold),
	TIZ_INTP(mdns_y_rm_bhold),
	TIZ_INTP(mdns_y_cs_bwin),
	TIZ_INTP(mdns_y_cm_bwin),
	TIZ_INTP(mdns_y_rs_bwin),
	TIZ_INTP(mdns_y_rm_bwin),
	TIZ_INTP(mdns_y_cs_iwin),
	TIZ_INTP(mdns_y_cm_iwin),
	TIZ_INTP(mdns_y_rs_iwin),
	TIZ_INTP(mdns_y_rm_iwin),
	TIZ_INTP(mdns_y_cs_ewin),
	TIZ_INTP(mdns_y_cm_ewin),
	TIZ_INTP(mdns_y_rs_ewin),
	TIZ_INTP(mdns_y_rm_ewin),
	TIZ_INTP(mdns_y_cs_sego),
	TIZ_INTP(mdns_y_cm_sego),
	TIZ_INTP(mdns_y_rs_sego),
	TIZ_INTP(mdns_y_rm_sego),
	TIZ_INTP(mdns_y_cs_stren),
	TIZ_INTP(mdns_y_cm_stren),
	TIZ_INTP(mdns_y_rs_stren),
	TIZ_INTP(mdns_y_rm_stren),
	TIZ_INTP(mdns_y_shp_c_0_npv),
	TIZ_INTP(mdns_y_shp_c_1_npv),
	TIZ_INTP(mdns_y_shp_c_2_npv),
	TIZ_INTP(mdns_y_shp_c_3_npv),
	TIZ_INTP(mdns_y_shp_c_4_npv),
	TIZ_INTP(mdns_y_shp_c_5_npv),
	TIZ_INTP(mdns_y_shp_c_6_npv),
	TIZ_INTP(mdns_y_shp_c_7_npv),
	TIZ_INTP(mdns_y_shp_c_8_npv),
	TIZ_INTP(mdns_y_shp_c_9_npv),
	TIZ_INTP(mdns_y_shp_c_a_npv),
	TIZ_INTP(mdns_y_shp_c_b_npv),
	TIZ_INTP(mdns_y_shp_c_c_npv),
	TIZ_INTP(mdns_y_shp_c_d_npv),
	TIZ_INTP(mdns_y_shp_c_e_npv),
	TIZ_INTP(mdns_y_shp_c_f_npv),
	TIZ_INTP(mdns_y_shp_r_0_npv),
	TIZ_INTP(mdns_y_shp_r_1_npv),
	TIZ_INTP(mdns_y_shp_r_2_npv),
	TIZ_INTP(mdns_y_shp_r_3_npv),
	TIZ_INTP(mdns_y_shp_r_4_npv),
	TIZ_INTP(mdns_y_shp_r_5_npv),
	TIZ_INTP(mdns_y_shp_r_6_npv),
	TIZ_INTP(mdns_y_shp_r_7_npv),
	TIZ_INTP(mdns_y_shp_r_8_npv),
	TIZ_INTP(mdns_y_shp_r_9_npv),
	TIZ_INTP(mdns_y_shp_r_a_npv),
	TIZ_INTP(mdns_y_shp_r_b_npv),
	TIZ_INTP(mdns_y_shp_r_c_npv),
	TIZ_INTP(mdns_y_shp_r_d_npv),
	TIZ_INTP(mdns_y_shp_r_e_npv),
	TIZ_INTP(mdns_y_shp_r_f_npv),
	TIZ_INTP(mdns_y_adj_tedg_s),
	TIZ_INTP(mdns_y_adj_wedg_s),
	TIZ_INTP(mdns_y_adj_tlum_s),
	TIZ_INTP(mdns_y_adj_wlum_s),
	TIZ_INTP(mdns_c_sad_thres),
	TIZ_INTP(mdns_c_sad_win_opt),
	TIZ_INTP(mdns_c_sad_stren),
	TIZ_INTP(mdns_c_sta_stren),
	TIZ_INTP(mdns_c_pbt_stren),
	TIZ_INTP(mdns_c_ref_wei_min),
	TIZ_INTP(mdns_c_ref_wei_max),
	TIZ_INTP(mdns_c_cur_blur),
	TIZ_INTP(mdns_c_ref_blur),
	TIZ_INTP(mdns_c_smj_thres),
	TIZ_INTP(mdns_c_sfla_boh_t),
	TIZ_INTP(mdns_c_sfla_cut_t),
	TIZ_INTP(mdns_c_sfla_boh_s),
	TIZ_INTP(mdns_c_sfla_cut_s),
	TIZ_INTP(mdns_c_mfla_boh_t),
	TIZ_INTP(mdns_c_mfla_cut_t),
	TIZ_INTP(mdns_c_mfla_boh_s),
	TIZ_INTP(mdns_c_mfla_cut_s),
	TIZ_INTP(mdns_c_adj_tcrm_s),
	TIZ_INTP(mdns_c_adj_wcrm_s),
};

static const struct tiz_module mdns_module = {
	.name = "mdns",
	.first_id = TISP_ID_mdns_top_func_array,
	.offset = offsetof(struct tisp_tparams, cur.mdns_top_func_array),
	.param = mdns_param,
	.param_num = ARRAY_SIZE(mdns_param),
	.intp = mdns_intp,
	.intp_num = ARRAY_SIZE(mdns_intp),
};

int tisp_mdns_top_func_cfg(int enable)
{
	/* the bit of each switch in MDNS_TOP */
	static const u8 shift[ARRAY_SIZE(mdns_top_func_array)] = {
		0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12,
		16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 27, 28,
	};
	u32 top = 0;
	int i;

	if (enable) {
		top = MDNS_TOP_FIXED;
		for (i = 0; i < ARRAY_SIZE(shift); i++)
			top |= mdns_top_func_array[i] << shift[i];
	}
	system_reg_write(MDNS_TOP, top);
	system_reg_write(MDNS_BASE + 0xe0, 0xff0000);
	system_reg_write(MDNS_BASE + 0x280, 0xff0000);
	system_reg_write(MDNS_BASE + 0x1c, 1);
	system_reg_write(MDNS_BASE + 0x2c, 1);
	system_reg_write(MDNS_BASE + 0x3c, 16);
	system_reg_write(MDNS_BASE + 0x4c, 16);
	system_reg_write(MDNS_CTRL, MDNS_CTRL_LOAD);

	return 0;
}

/* cover width x height with square blocks: a multiple of 4 pixels, at least 8 */
static void mdns_write_grid(u32 reg, u32 width, u32 height, u32 size)
{
	u32 part_w, part_h;

	size = max_t(u32, ALIGN(size, 4), 8);
	/* is there a partial block at the end? */
	part_w = width % size != 0;
	part_h = height % size != 0;

	system_reg_write(reg, part_w | part_h << 8);
	system_reg_write(reg + 0x8, size | size << 16);
	system_reg_write(reg + 0xc, (width / size + part_w) |
			(height / size + part_h) << 16);
}

int tisp_mdns_sta_func_cfg(u32 width, u32 height)
{
	const u32 *pos = mdns_pbt_ponit_array;

	mdns_write_grid(MDNS_STA_GRID, width, height, mdns_sta_size_intp);

	width -= pos[0] + 16;
	height -= pos[1] + 16;
	mdns_write_grid(MDNS_PBT_GRID, width, height, mdns_pbt_size_intp);
	system_reg_write(MDNS_BASE + 0xa0, pos[0] | pos[1] << 16);
	system_reg_write(MDNS_BASE + 0xa4, width | height << 16);

	return 0;
}

/*
 * The slopes, times 8, between the points of the curve over the SAD.  Those are
 * at thres, thres + 10, 400, 500 and 610; the curve ends at 0.
 */
static void mdns_write_sad_slopes(u32 reg, const u32 *npv, u32 stren, u32 thres)
{
	u32 y0 = stren * npv[0], y1 = stren * npv[1];
	u32 y2 = stren * npv[2], y3 = stren * npv[3];

	system_reg_write(reg, ((y0 - y1) << 3) / 10 |
			((y1 - y2) << 3) / (390 - thres) << 16);
	system_reg_write(reg + 0x4, ((y2 - y3) << 3) / 100 | (y3 << 3) / 110 << 16);
}

int tisp_mdns_y_3d_param_cfg(void)
{
	int i;

	system_reg_write(MDNS_BASE + 0x140, mdns_y_sad_win_opt_intp |
			mdns_y_sad_win_wei_intp << 8 |
			mdns_y_sad_win_opt_intp << 16 |
			mdns_y_sad_win_wei_intp << 24);
	system_reg_write(MDNS_BASE + 0x1e0, mdns_y_sad_thres_intp |
			(mdns_y_sad_thres_intp + 10) << 16);
	system_reg_write(MDNS_BASE + 0x1e4, 300 | 400 << 16);
	system_reg_write(MDNS_BASE + 0x1e8, 510);
	system_reg_write(MDNS_BASE + 0x74, mdns_y_sta_win_opt_intp |
			mdns_y_sta_win_wei_intp << 8 |
			mdns_y_sta_win_opt_intp << 16 |
			mdns_y_sta_win_wei_intp << 24);
	system_reg_write(MDNS_BASE + 0x80, mdns_y_sta_mx_num_intp);
	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_BASE + 0x90 + i * 4, mdns_y_sta_mv_num_intp);
	system_reg_write(MDNS_BASE + 0x84, mdns_y_sta_thres_intp);
	system_reg_write(MDNS_BASE + 0xb4, mdns_y_pbt_win_opt_intp |
			mdns_y_pbt_win_wei_intp << 8 |
			mdns_y_pbt_win_opt_intp << 16 |
			mdns_y_pbt_win_wei_intp << 24);
	system_reg_write(MDNS_BASE + 0xc0, mdns_y_pbt_mx_num_intp);
	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_BASE + 0xd0 + i * 4, mdns_y_pbt_mv_num_intp);
	system_reg_write(MDNS_BASE + 0xc4, mdns_y_pbt_thres_intp);
	tiz_write_curve(MDNS_BASE + 0x150, mdns_y_sta_npv_array, 32, 16,
			mdns_y_sta_stren_intp);
	tiz_write_curve(MDNS_BASE + 0x190, mdns_y_pbt_npv_array, 32, 16,
			mdns_y_pbt_stren_intp);
	tiz_write_curve(MDNS_BASE + 0x1ec, mdns_y_sad_npv_array, 4, 16,
			mdns_y_sad_stren_intp);
	system_reg_write(MDNS_BASE + 0x1dc, mdns_y_ref_wei_min_intp |
			mdns_y_ref_wei_max_intp << 16);
	mdns_write_sad_slopes(MDNS_BASE + 0x1f4, mdns_y_sad_npv_array,
			mdns_y_sad_stren_intp, mdns_y_sad_thres_intp);

	return 0;
}

int tisp_mdns_y_2d_param_cfg(void)
{
	system_reg_write(MDNS_BASE + 0xe4, mdns_y_edge_win_intp |
			mdns_y_edge_type_array << 16);
	system_reg_write(MDNS_BASE + 0xe8, mdns_y_bi_thres_intp);
	system_reg_write(MDNS_BASE + 0xec, 0);
	system_reg_write(MDNS_BASE + 0x1fc, mdns_y_smj_thres_intp);
	system_reg_write(MDNS_BASE + 0x228, mdns_y_shp_swei_intp);
	system_reg_write(MDNS_BASE + 0x254, mdns_y_shp_mwei_intp);
	system_reg_write(MDNS_BASE + 0x200, mdns_y_cs_bwin_intp |
			mdns_y_cs_iwin_intp << 8 | mdns_y_cs_ewin_intp << 16 |
			mdns_y_cs_sego_intp << 24 | mdns_y_cs_bhold_intp << 28);
	system_reg_write(MDNS_BASE + 0x214, mdns_y_rs_bwin_intp |
			mdns_y_rs_iwin_intp << 8 | mdns_y_rs_ewin_intp << 16 |
			mdns_y_rs_sego_intp << 24 | mdns_y_rs_bhold_intp << 28);
	system_reg_write(MDNS_BASE + 0x22c, mdns_y_cm_bwin_intp |
			mdns_y_cm_iwin_intp << 8 | mdns_y_cm_ewin_intp << 16 |
			mdns_y_cm_sego_intp << 24 | mdns_y_cm_bhold_intp << 28);
	system_reg_write(MDNS_BASE + 0x240, mdns_y_rm_bwin_intp |
			mdns_y_rm_iwin_intp << 8 | mdns_y_rm_ewin_intp << 16 |
			mdns_y_rm_sego_intp << 24 | mdns_y_rm_bhold_intp << 28);
	tiz_write_curve(MDNS_BASE + 0x204, mdns_y_cs_npv_array, 16, 8,
			mdns_y_cs_stren_intp);
	tiz_write_curve(MDNS_BASE + 0x218, mdns_y_rs_npv_array, 16, 8,
			mdns_y_rs_stren_intp);
	tiz_write_curve(MDNS_BASE + 0x230, mdns_y_cm_npv_array, 16, 8,
			mdns_y_cm_stren_intp);
	tiz_write_curve(MDNS_BASE + 0x244, mdns_y_rm_npv_array, 16, 8,
			mdns_y_rm_stren_intp);
	system_reg_write(MDNS_BASE + 0x258, mdns_y_shp_c_0_npv_intp |
			mdns_y_shp_c_1_npv_intp << 4 |
			mdns_y_shp_c_2_npv_intp << 8 |
			mdns_y_shp_c_3_npv_intp << 12 |
			mdns_y_shp_c_4_npv_intp << 16 |
			mdns_y_shp_c_5_npv_intp << 20 |
			mdns_y_shp_c_6_npv_intp << 24 |
			mdns_y_shp_c_7_npv_intp << 28);
	system_reg_write(MDNS_BASE + 0x25c, mdns_y_shp_c_8_npv_intp |
			mdns_y_shp_c_9_npv_intp << 4 |
			mdns_y_shp_c_a_npv_intp << 8 |
			mdns_y_shp_c_b_npv_intp << 12 |
			mdns_y_shp_c_c_npv_intp << 16 |
			mdns_y_shp_c_d_npv_intp << 20 |
			mdns_y_shp_c_e_npv_intp << 24 |
			mdns_y_shp_c_f_npv_intp << 28);
	system_reg_write(MDNS_BASE + 0x260, mdns_y_shp_r_0_npv_intp |
			mdns_y_shp_r_1_npv_intp << 4 |
			mdns_y_shp_r_2_npv_intp << 8 |
			mdns_y_shp_r_3_npv_intp << 12 |
			mdns_y_shp_r_4_npv_intp << 16 |
			mdns_y_shp_r_5_npv_intp << 20 |
			mdns_y_shp_r_6_npv_intp << 24 |
			mdns_y_shp_r_7_npv_intp << 28);
	system_reg_write(MDNS_BASE + 0x264, mdns_y_shp_r_8_npv_intp |
			mdns_y_shp_r_9_npv_intp << 4 |
			mdns_y_shp_r_a_npv_intp << 8 |
			mdns_y_shp_r_b_npv_intp << 12 |
			mdns_y_shp_r_c_npv_intp << 16 |
			mdns_y_shp_r_d_npv_intp << 20 |
			mdns_y_shp_r_e_npv_intp << 24 |
			mdns_y_shp_r_f_npv_intp << 28);

	return 0;
}

int tisp_mdns_y_adj_param_cfg(void)
{
	const u32 *sta = mdns_y_adj_sta_array;
	int i;

	tiz_write_curve(MDNS_BASE + 0xf0, mdns_y_adj_cnr_array, 4, 8, 1);
	tiz_write_curve(MDNS_BASE + 0x268, mdns_y_fluct_lmt_array, 8, 8, 1);
	for (i = 0; i < 3; i++)
		system_reg_write(MDNS_BASE + 0x1d0 + i * 4, sta[3 * i] |
				sta[3 * i + 1] << 16 | sta[3 * i + 2] << 24);
	system_reg_write(MDNS_BASE + 0xf4, 0x20181004);
	system_reg_write(MDNS_BASE + 0xf8, 0x383028);
	tiz_write_curve(MDNS_BASE + 0xfc, mdns_y_adj_tedg_n_array, 8, 8,
			mdns_y_adj_tedg_s_intp);
	tiz_write_curve(MDNS_BASE + 0x104, mdns_y_adj_wedg_n_array, 8, 8,
			mdns_y_adj_wedg_s_intp);
	system_reg_write(MDNS_BASE + 0x110, 0x241e140a);
	system_reg_write(MDNS_BASE + 0x114, 0x55443a30);
	system_reg_write(MDNS_BASE + 0x118, 0x8f7a685f);
	system_reg_write(MDNS_BASE + 0x11c, 0xb0a098);
	tiz_write_curve(MDNS_BASE + 0x120, mdns_y_adj_tlum_n_array, 16, 8,
			mdns_y_adj_tlum_s_intp);
	tiz_write_curve(MDNS_BASE + 0x130, mdns_y_adj_wlum_n_array, 16, 8,
			mdns_y_adj_wlum_s_intp);
	system_reg_write(MDNS_BASE + 0x10c, mdns_y_adj_lum_win_array);

	return 0;
}

int tisp_mdns_c_3d_param_cfg(void)
{
	system_reg_write(MDNS_BASE + 0x284, mdns_c_sad_win_opt_intp);
	system_reg_write(MDNS_BASE + 0x340, mdns_c_sad_thres_intp |
			(mdns_c_sad_thres_intp + 10) << 16);
	system_reg_write(MDNS_BASE + 0x344, 300 | 400 << 16);
	system_reg_write(MDNS_BASE + 0x348, 510);
	tiz_write_curve(MDNS_BASE + 0x2b0, mdns_c_sta_npv_array, 32, 16,
			mdns_c_sta_stren_intp);
	tiz_write_curve(MDNS_BASE + 0x2f0, mdns_c_pbt_npv_array, 32, 16,
			mdns_c_pbt_stren_intp);
	tiz_write_curve(MDNS_BASE + 0x34c, mdns_c_sad_npv_array, 4, 16,
			mdns_c_sad_stren_intp);
	system_reg_write(MDNS_BASE + 0x338, mdns_c_ref_wei_min_intp |
			mdns_c_ref_wei_max_intp << 16);
	mdns_write_sad_slopes(MDNS_BASE + 0x354, mdns_c_sad_npv_array,
			mdns_c_sad_stren_intp, mdns_c_sad_thres_intp);

	return 0;
}

int tisp_mdns_c_2d_param_cfg(void)
{
	system_reg_write(MDNS_BASE + 0x35c, mdns_c_smj_thres_intp);
	system_reg_write(MDNS_BASE + 0x380, mdns_c_cur_blur_intp |
			mdns_c_ref_blur_intp << 16);
	system_reg_write(MDNS_BASE + 0x360, 0);
	system_reg_write(MDNS_BASE + 0x370, 128 | mdns_c_sfla_boh_t_intp << 8 |
			mdns_c_sfla_cut_t_intp << 16 |
			mdns_c_sfla_boh_s_intp << 24);
	system_reg_write(MDNS_BASE + 0x374, mdns_c_sfla_cut_s_intp);
	system_reg_write(MDNS_BASE + 0x378, 128 | mdns_c_mfla_boh_t_intp << 8 |
			mdns_c_mfla_cut_t_intp << 16 |
			mdns_c_mfla_boh_s_intp << 24);
	system_reg_write(MDNS_BASE + 0x37c, mdns_c_mfla_cut_s_intp);

	return 0;
}

int tisp_mdns_c_adj_param_cfg(void)
{
	tiz_write_curve(MDNS_BASE + 0x290, mdns_c_adj_cnr_array, 4, 8, 1);
	system_reg_write(MDNS_BASE + 0x330, mdns_c_adj_sta_array[0] |
			mdns_c_adj_sta_array[1] << 16 |
			mdns_c_adj_sta_array[2] << 24);
	system_reg_write(MDNS_BASE + 0x334, mdns_c_adj_sta_array[3] |
			mdns_c_adj_sta_array[4] << 16 |
			mdns_c_adj_sta_array[5] << 24);
	system_reg_write(MDNS_BASE + 0x294, 0x80604020);
	system_reg_write(MDNS_BASE + 0x298, 0xd0c0a0);
	tiz_write_curve(MDNS_BASE + 0x29c, mdns_c_adj_tcrm_n_array, 8, 8,
			mdns_c_adj_tcrm_s_intp);
	tiz_write_curve(MDNS_BASE + 0x2a4, mdns_c_adj_wcrm_n_array, 8, 8,
			mdns_c_adj_wcrm_s_intp);

	return 0;
}

int tisp_mdns_intp(u32 gain)
{
	tiz_interpolate(&mdns_module, gain);

	return 0;
}

int tisp_mdns_intp_reg_refresh(u32 gain)
{
	tisp_mdns_intp(gain);
	tisp_mdns_y_3d_param_cfg();
	tisp_mdns_y_2d_param_cfg();
	tisp_mdns_y_adj_param_cfg();
	tisp_mdns_c_3d_param_cfg();
	tisp_mdns_c_2d_param_cfg();
	tisp_mdns_c_adj_param_cfg();
	tisp_mdns_sta_func_cfg(vin_width, vin_height);
	tisp_mdns_top_func_cfg(1);
	system_reg_write(MDNS_CTRL, MDNS_CTRL_LOAD);

	return 0;
}

/* all registers follow the gain here */
int tisp_mdns_all_reg_refresh(u32 gain)
{
	return tisp_mdns_intp_reg_refresh(gain);
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_mdns_par_refresh(u32 gain, u32 step, u32 width, u32 height)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_mdns_all_reg_refresh(gain);
		system_reg_write(MDNS_START, 0x101);
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_mdns_intp_reg_refresh(gain);
	}

	return 0;
}

int tisp_mdns_refresh(u32 gain)
{
	tisp_mdns_par_refresh(gain, 256, vin_width, vin_height);

	return 0;
}

int tiziano_mdns_params_refresh(void)
{
	tiz_param_load(&mdns_module);

	return 0;
}

int tiziano_mdns_dn_params_refresh(void)
{
	gain_old += TIZ_GAIN_STEP;
	tiziano_mdns_params_refresh();
	tisp_mdns_all_reg_refresh(gain_old);

	return 0;
}

int tisp_mdns_bypass(int bypass)
{
	tisp_mdns_top_func_cfg(!bypass);

	return 0;
}

int tiziano_mdns_init(u32 width, u32 height)
{
	vin_width = width;
	vin_height = height;
	gain_old = TIZ_GAIN_NONE;
	tiziano_mdns_params_refresh();
	tisp_mdns_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, vin_width, vin_height);
	tisp_mdns_top_func_cfg(1);

	return 0;
}

int tisp_mdns_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&mdns_module, id, buf, size);
}

int tisp_mdns_param_array_set(int id, void *buf, int *size)
{
	int apply = tiz_param_set(&mdns_module, id, buf);

	if (apply < 0)
		return -1;
	if (apply)
		tisp_mdns_all_reg_refresh(gain_old + TIZ_GAIN_STEP);

	return 0;
}
