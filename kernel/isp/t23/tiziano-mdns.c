/*
 * Temporal (3D) and spatial (2D) noise reduction of luma and chroma (mdns).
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

#define MDNS_BASE		0x7800
#define MDNS_CTRL		(MDNS_BASE + 0x4)
#define MDNS_CTRL_HOLD		0x110		/* the registers can change */
#define MDNS_CTRL_LOAD		0x111		/* they take effect */
#define MDNS_TOP_UPDATE		(MDNS_BASE + 0x18)
/* the buffer: addresses, each with its stride in the next register */
#define MDNS_Y_ADDR		(MDNS_BASE + 0x20)
#define MDNS_Y_STRIDE		(MDNS_BASE + 0x24)
#define MDNS_C_ADDR		(MDNS_BASE + 0x28)
#define MDNS_C_STRIDE		(MDNS_BASE + 0x2c)
#define MDNS_STA_ADDR		(MDNS_BASE + 0x30)
#define MDNS_STA_STRIDE		(MDNS_BASE + 0x34)
#define MDNS_STA_BANK_ADDR(n)	(MDNS_BASE + 0x38 + (n) * 8)	/* 1 to 3 */
#define MDNS_REF_Y_ADDR		(MDNS_BASE + 0x58)
#define MDNS_REF_C_ADDR		(MDNS_BASE + 0x60)
#define MDNS_REF_STA_ADDR	(MDNS_BASE + 0x68)
#define MDNS_STA_GRID(n)	(MDNS_BASE + 0x68 + (n) * 0x18)

/* tuning parameters */
u32 mdns_y_filter_en_array, mdns_y_sf_cur_en_array, mdns_y_sf_ref_en_array,
	mdns_y_debug_array, mdns_uv_filter_en_array, mdns_uv_sf_cur_en_array,
	mdns_uv_sf_ref_en_array, mdns_uv_debug_array, mdns_ass_enable_array,
	mdns_sta_inter_en_array, mdns_sta_group_num_array, mdns_sta_max_num_array,
	mdns_bgm_enable_array, mdns_bgm_inter_en_array, mdns_psn_enable_array,
	mdns_psn_max_num_array, mdns_ref_wei_byps_array, mdns_out_adj_mode_y_array,
	mdns_out_adj_mode_c_array, mdns_y_sad_win_opt_array[9],
	mdns_y_sad_ave_thres_array[9], mdns_y_sad_ave_slope_array[9],
	mdns_y_sad_dtb_thres_array[9], mdns_y_sad_ass_thres_array[9],
	mdns_y_sta_blk_size_array[9], mdns_y_sta_win_opt_array[9],
	mdns_y_sta_ave_thres_array[9], mdns_y_sta_dtb_thres_array[9],
	mdns_y_sta_ass_thres_array[9], mdns_y_sta_motion_thres_array[9],
	mdns_y_ref_wei_sta_array[16], mdns_y_ref_wei_psn_array[16],
	mdns_y_ref_wei_mv_array[9], mdns_y_ref_wei_fake_array[9],
	mdns_y_ref_wei_sta_fs_opt_array[9], mdns_y_ref_wei_psn_fs_opt_array[9],
	mdns_y_ref_wei_f_max_array[9], mdns_y_ref_wei_f_min_array[9],
	mdns_y_ref_wei_b_max_array[9], mdns_y_ref_wei_b_min_array[9],
	mdns_y_ref_wei_r_max_array[9], mdns_y_ref_wei_r_min_array[9],
	mdns_y_ref_wei_increase_array[9], mdns_y_corner_length_t_array[9],
	mdns_y_corner_length_b_array[9], mdns_y_corner_length_l_array[9],
	mdns_y_corner_length_r_array[9], mdns_y_edge_win_opt_array[9],
	mdns_y_edge_div_opt_array[9], mdns_y_edge_type_opt_array[9],
	mdns_y_luma_win_opt_array[9], mdns_y_dtb_div_opt_array[9],
	mdns_y_dtb_squ_en_array[9], mdns_y_dtb_squ_div_opt_array[9],
	mdns_y_ass_win_opt_array[9], mdns_y_ass_div_opt_array[9],
	mdns_y_hist_sad_en_array[9], mdns_y_hist_sta_en_array[9],
	mdns_y_hist_num_thres_array[9], mdns_y_hist_cmp_thres0_array[9],
	mdns_y_hist_cmp_thres1_array[9], mdns_y_hist_cmp_thres2_array[9],
	mdns_y_hist_cmp_thres3_array[9], mdns_y_hist_thres0_array[9],
	mdns_y_hist_thres1_array[9], mdns_y_hist_thres2_array[9],
	mdns_y_hist_thres3_array[9], mdns_y_edge_thr_adj_seg_array[9],
	mdns_y_luma_thr_adj_seg_array[9], mdns_y_dtb_thr_adj_seg_array[9],
	mdns_y_ass_thr_adj_seg_array[9], mdns_y_corner_thr_adj_value_array[9],
	mdns_y_edge_thr_adj_value0_array[9], mdns_y_edge_thr_adj_value1_array[9],
	mdns_y_edge_thr_adj_value2_array[9], mdns_y_edge_thr_adj_value3_array[9],
	mdns_y_edge_thr_adj_value4_array[9], mdns_y_edge_thr_adj_value5_array[9],
	mdns_y_luma_thr_adj_value0_array[9], mdns_y_luma_thr_adj_value1_array[9],
	mdns_y_luma_thr_adj_value2_array[9], mdns_y_luma_thr_adj_value3_array[9],
	mdns_y_luma_thr_adj_value4_array[9], mdns_y_luma_thr_adj_value5_array[9],
	mdns_y_dtb_thr_adj_value0_array[9], mdns_y_dtb_thr_adj_value1_array[9],
	mdns_y_dtb_thr_adj_value2_array[9], mdns_y_dtb_thr_adj_value3_array[9],
	mdns_y_dtb_thr_adj_value4_array[9], mdns_y_dtb_thr_adj_value5_array[9],
	mdns_y_ass_thr_adj_value0_array[9], mdns_y_ass_thr_adj_value1_array[9],
	mdns_y_ass_thr_adj_value2_array[9], mdns_y_ass_thr_adj_value3_array[9],
	mdns_y_ass_thr_adj_value4_array[9], mdns_y_ass_thr_adj_value5_array[9],
	mdns_y_edge_wei_adj_seg_array[9], mdns_y_luma_wei_adj_seg_array[9],
	mdns_y_dtb_wei_adj_seg_array[9], mdns_y_ass_wei_adj_seg_array[9],
	mdns_y_sad_wei_adj_seg_array[9], mdns_y_corner_wei_adj_value_array[9],
	mdns_y_edge_wei_adj_value0_array[9], mdns_y_edge_wei_adj_value1_array[9],
	mdns_y_edge_wei_adj_value2_array[9], mdns_y_edge_wei_adj_value3_array[9],
	mdns_y_edge_wei_adj_value4_array[9], mdns_y_edge_wei_adj_value5_array[9],
	mdns_y_luma_wei_adj_value0_array[9], mdns_y_luma_wei_adj_value1_array[9],
	mdns_y_luma_wei_adj_value2_array[9], mdns_y_luma_wei_adj_value3_array[9],
	mdns_y_luma_wei_adj_value4_array[9], mdns_y_luma_wei_adj_value5_array[9],
	mdns_y_dtb_wei_adj_value0_array[9], mdns_y_dtb_wei_adj_value1_array[9],
	mdns_y_dtb_wei_adj_value2_array[9], mdns_y_dtb_wei_adj_value3_array[9],
	mdns_y_dtb_wei_adj_value4_array[9], mdns_y_dtb_wei_adj_value5_array[9],
	mdns_y_ass_wei_adj_value0_array[9], mdns_y_ass_wei_adj_value1_array[9],
	mdns_y_ass_wei_adj_value2_array[9], mdns_y_ass_wei_adj_value3_array[9],
	mdns_y_ass_wei_adj_value4_array[9], mdns_y_ass_wei_adj_value5_array[9],
	mdns_y_sad_wei_adj_value0_array[9], mdns_y_sad_wei_adj_value1_array[9],
	mdns_y_sad_wei_adj_value2_array[9], mdns_y_sad_wei_adj_value3_array[9],
	mdns_y_sad_wei_adj_value4_array[9], mdns_y_sad_wei_adj_value5_array[9],
	mdns_y_sad_ave_thres_wdr_array[9], mdns_y_sad_ass_thres_wdr_array[9],
	mdns_y_sta_ave_thres_wdr_array[9], mdns_y_sta_ass_thres_wdr_array[9],
	mdns_y_sta_motion_thres_wdr_array[9], mdns_y_ref_wei_b_max_wdr_array[9],
	mdns_y_ref_wei_b_min_wdr_array[9], mdns_y_pspa_cur_median_win_opt_array[9],
	mdns_y_pspa_cur_bi_thres_array[9], mdns_y_pspa_cur_bi_wei_seg_array[9],
	mdns_y_pspa_cur_bi_wei0_array[9], mdns_y_pspa_cur_bi_wei1_array[9],
	mdns_y_pspa_cur_bi_wei2_array[9], mdns_y_pspa_cur_bi_wei3_array[9],
	mdns_y_pspa_cur_bi_wei4_array[9], mdns_y_pspa_cur_lmt_op_en_array[9],
	mdns_y_pspa_cur_lmt_wei_array[9], mdns_y_pspa_ref_median_win_opt_array[9],
	mdns_y_pspa_ref_bi_thres_array[9], mdns_y_pspa_ref_bi_wei_seg_array[9],
	mdns_y_pspa_ref_bi_wei0_array[9], mdns_y_pspa_ref_bi_wei1_array[9],
	mdns_y_pspa_ref_bi_wei2_array[9], mdns_y_pspa_ref_bi_wei3_array[9],
	mdns_y_pspa_ref_bi_wei4_array[9], mdns_y_pspa_ref_lmt_op_en_array[9],
	mdns_y_pspa_ref_lmt_wei_array[9], mdns_y_piir_edge_thres0_array[9],
	mdns_y_piir_edge_thres1_array[9], mdns_y_piir_edge_thres2_array[9],
	mdns_y_piir_edge_wei0_array[9], mdns_y_piir_edge_wei1_array[9],
	mdns_y_piir_edge_wei2_array[9], mdns_y_piir_edge_wei3_array[9],
	mdns_y_piir_cur_fs_wei_array[9], mdns_y_piir_ref_fs_wei_array[9],
	mdns_y_pspa_fnl_fus_thres_array[9], mdns_y_pspa_fnl_fus_swei_array[9],
	mdns_y_pspa_fnl_fus_dwei_array[9], mdns_y_fspa_cur_fus_seg_array[9],
	mdns_y_fspa_cur_fus_wei_0_array[9], mdns_y_fspa_cur_fus_wei_16_array[9],
	mdns_y_fspa_cur_fus_wei_32_array[9], mdns_y_fspa_cur_fus_wei_48_array[9],
	mdns_y_fspa_cur_fus_wei_64_array[9], mdns_y_fspa_cur_fus_wei_80_array[9],
	mdns_y_fspa_cur_fus_wei_96_array[9], mdns_y_fspa_cur_fus_wei_112_array[9],
	mdns_y_fspa_cur_fus_wei_128_array[9], mdns_y_fspa_cur_fus_wei_144_array[9],
	mdns_y_fspa_cur_fus_wei_160_array[9], mdns_y_fspa_cur_fus_wei_176_array[9],
	mdns_y_fspa_cur_fus_wei_192_array[9], mdns_y_fspa_cur_fus_wei_208_array[9],
	mdns_y_fspa_cur_fus_wei_224_array[9], mdns_y_fspa_cur_fus_wei_240_array[9],
	mdns_y_fspa_ref_fus_seg_array[9], mdns_y_fspa_ref_fus_wei_0_array[9],
	mdns_y_fspa_ref_fus_wei_16_array[9], mdns_y_fspa_ref_fus_wei_32_array[9],
	mdns_y_fspa_ref_fus_wei_48_array[9], mdns_y_fspa_ref_fus_wei_64_array[9],
	mdns_y_fspa_ref_fus_wei_80_array[9], mdns_y_fspa_ref_fus_wei_96_array[9],
	mdns_y_fspa_ref_fus_wei_112_array[9], mdns_y_fspa_ref_fus_wei_128_array[9],
	mdns_y_fspa_ref_fus_wei_144_array[9], mdns_y_fspa_ref_fus_wei_160_array[9],
	mdns_y_fspa_ref_fus_wei_176_array[9], mdns_y_fspa_ref_fus_wei_192_array[9],
	mdns_y_fspa_ref_fus_wei_208_array[9], mdns_y_fspa_ref_fus_wei_224_array[9],
	mdns_y_fspa_ref_fus_wei_240_array[9], mdns_y_fiir_edge_thres0_array[9],
	mdns_y_fiir_edge_thres1_array[9], mdns_y_fiir_edge_thres2_array[9],
	mdns_y_fiir_edge_wei0_array[9], mdns_y_fiir_edge_wei1_array[9],
	mdns_y_fiir_edge_wei2_array[9], mdns_y_fiir_edge_wei3_array[9],
	mdns_y_fiir_fus_seg_array[9], mdns_y_fiir_fus_wei0_array[9],
	mdns_y_fiir_fus_wei1_array[9], mdns_y_fiir_fus_wei2_array[9],
	mdns_y_fiir_fus_wei3_array[9], mdns_y_fiir_fus_wei4_array[9],
	mdns_y_fiir_fus_wei5_array[9], mdns_y_fiir_fus_wei6_array[9],
	mdns_y_fiir_fus_wei7_array[9], mdns_y_fiir_fus_wei8_array[9],
	mdns_y_con_thres_array[9], mdns_y_con_stren_array[9],
	mdns_y_pspa_cur_median_win_opt_wdr_array[9],
	mdns_y_pspa_cur_bi_thres_wdr_array[9], mdns_y_pspa_cur_bi_wei0_wdr_array[9],
	mdns_y_pspa_ref_median_win_opt_wdr_array[9],
	mdns_y_pspa_ref_bi_thres_wdr_array[9], mdns_y_pspa_ref_bi_wei0_wdr_array[9],
	mdns_y_piir_cur_fs_wei_wdr_array[9], mdns_y_piir_ref_fs_wei_wdr_array[9],
	mdns_y_fspa_cur_fus_wei_144_wdr_array[9],
	mdns_y_fspa_cur_fus_wei_160_wdr_array[9],
	mdns_y_fspa_cur_fus_wei_176_wdr_array[9],
	mdns_y_fspa_cur_fus_wei_192_wdr_array[9],
	mdns_y_fspa_cur_fus_wei_208_wdr_array[9],
	mdns_y_fspa_cur_fus_wei_224_wdr_array[9],
	mdns_y_fspa_cur_fus_wei_240_wdr_array[9],
	mdns_y_fspa_ref_fus_wei_144_wdr_array[9],
	mdns_y_fspa_ref_fus_wei_160_wdr_array[9],
	mdns_y_fspa_ref_fus_wei_176_wdr_array[9],
	mdns_y_fspa_ref_fus_wei_192_wdr_array[9],
	mdns_y_fspa_ref_fus_wei_208_wdr_array[9],
	mdns_y_fspa_ref_fus_wei_224_wdr_array[9],
	mdns_y_fspa_ref_fus_wei_240_wdr_array[9], mdns_y_fiir_fus_wei0_wdr_array[9],
	mdns_y_fiir_fus_wei1_wdr_array[9], mdns_y_fiir_fus_wei2_wdr_array[9],
	mdns_y_fiir_fus_wei3_wdr_array[9], mdns_y_fiir_fus_wei4_wdr_array[9],
	mdns_y_fiir_fus_wei5_wdr_array[9], mdns_y_fiir_fus_wei6_wdr_array[9],
	mdns_y_fiir_fus_wei7_wdr_array[9], mdns_y_fiir_fus_wei8_wdr_array[9],
	mdns_c_sad_win_opt_array[9], mdns_c_sad_ave_thres_array[9],
	mdns_c_sad_ave_slope_array[9], mdns_c_sad_dtb_thres_array[9],
	mdns_c_sad_ass_thres_array[9], mdns_c_ref_wei_mv_array[9],
	mdns_c_ref_wei_fake_array[9], mdns_c_ref_wei_f_max_array[9],
	mdns_c_ref_wei_f_min_array[9], mdns_c_ref_wei_b_max_array[9],
	mdns_c_ref_wei_b_min_array[9], mdns_c_ref_wei_r_max_array[9],
	mdns_c_ref_wei_r_min_array[9], mdns_c_ref_wei_increase_array[9],
	mdns_c_edge_thr_adj_seg_array[9], mdns_c_luma_thr_adj_seg_array[9],
	mdns_c_dtb_thr_adj_seg_array[9], mdns_c_ass_thr_adj_seg_array[9],
	mdns_c_corner_thr_adj_value_array[9], mdns_c_edge_thr_adj_value0_array[9],
	mdns_c_edge_thr_adj_value1_array[9], mdns_c_edge_thr_adj_value2_array[9],
	mdns_c_edge_thr_adj_value3_array[9], mdns_c_edge_thr_adj_value4_array[9],
	mdns_c_edge_thr_adj_value5_array[9], mdns_c_luma_thr_adj_value0_array[9],
	mdns_c_luma_thr_adj_value1_array[9], mdns_c_luma_thr_adj_value2_array[9],
	mdns_c_luma_thr_adj_value3_array[9], mdns_c_luma_thr_adj_value4_array[9],
	mdns_c_luma_thr_adj_value5_array[9], mdns_c_dtb_thr_adj_value0_array[9],
	mdns_c_dtb_thr_adj_value1_array[9], mdns_c_dtb_thr_adj_value2_array[9],
	mdns_c_dtb_thr_adj_value3_array[9], mdns_c_dtb_thr_adj_value4_array[9],
	mdns_c_dtb_thr_adj_value5_array[9], mdns_c_ass_thr_adj_value0_array[9],
	mdns_c_ass_thr_adj_value1_array[9], mdns_c_ass_thr_adj_value2_array[9],
	mdns_c_ass_thr_adj_value3_array[9], mdns_c_ass_thr_adj_value4_array[9],
	mdns_c_ass_thr_adj_value5_array[9], mdns_c_edge_wei_adj_seg_array[9],
	mdns_c_luma_wei_adj_seg_array[9], mdns_c_dtb_wei_adj_seg_array[9],
	mdns_c_ass_wei_adj_seg_array[9], mdns_c_sad_wei_adj_seg_array[9],
	mdns_c_corner_wei_adj_value_array[9], mdns_c_edge_wei_adj_value0_array[9],
	mdns_c_edge_wei_adj_value1_array[9], mdns_c_edge_wei_adj_value2_array[9],
	mdns_c_edge_wei_adj_value3_array[9], mdns_c_edge_wei_adj_value4_array[9],
	mdns_c_edge_wei_adj_value5_array[9], mdns_c_luma_wei_adj_value0_array[9],
	mdns_c_luma_wei_adj_value1_array[9], mdns_c_luma_wei_adj_value2_array[9],
	mdns_c_luma_wei_adj_value3_array[9], mdns_c_luma_wei_adj_value4_array[9],
	mdns_c_luma_wei_adj_value5_array[9], mdns_c_dtb_wei_adj_value0_array[9],
	mdns_c_dtb_wei_adj_value1_array[9], mdns_c_dtb_wei_adj_value2_array[9],
	mdns_c_dtb_wei_adj_value3_array[9], mdns_c_dtb_wei_adj_value4_array[9],
	mdns_c_dtb_wei_adj_value5_array[9], mdns_c_ass_wei_adj_value0_array[9],
	mdns_c_ass_wei_adj_value1_array[9], mdns_c_ass_wei_adj_value2_array[9],
	mdns_c_ass_wei_adj_value3_array[9], mdns_c_ass_wei_adj_value4_array[9],
	mdns_c_ass_wei_adj_value5_array[9], mdns_c_sad_wei_adj_value0_array[9],
	mdns_c_sad_wei_adj_value1_array[9], mdns_c_sad_wei_adj_value2_array[9],
	mdns_c_sad_wei_adj_value3_array[9], mdns_c_sad_wei_adj_value4_array[9],
	mdns_c_sad_wei_adj_value5_array[9], mdns_c_sad_ave_thres_wdr_array[9],
	mdns_c_sad_ass_thres_wdr_array[9], mdns_c_ref_wei_b_max_wdr_array[9],
	mdns_c_ref_wei_b_min_wdr_array[9], mdns_c_median_smj_thres_array[9],
	mdns_c_median_edg_thres_array[9], mdns_c_median_cur_lmt_op_en_array[9],
	mdns_c_median_cur_lmt_wei_array[9], mdns_c_median_cur_ss_wei_array[9],
	mdns_c_median_cur_se_wei_array[9], mdns_c_median_cur_ms_wei_array[9],
	mdns_c_median_cur_me_wei_array[9], mdns_c_median_ref_lmt_op_en_array[9],
	mdns_c_median_ref_lmt_wei_array[9], mdns_c_median_ref_ss_wei_array[9],
	mdns_c_median_ref_se_wei_array[9], mdns_c_median_ref_ms_wei_array[9],
	mdns_c_median_ref_me_wei_array[9], mdns_c_bgm_win_opt_array[9],
	mdns_c_bgm_cur_src_array[9], mdns_c_bgm_ref_src_array[9],
	mdns_c_bgm_false_thres_array[9], mdns_c_bgm_false_step_array[9],
	mdns_c_piir_edge_thres0_array[9], mdns_c_piir_edge_thres1_array[9],
	mdns_c_piir_edge_thres2_array[9], mdns_c_piir_edge_wei0_array[9],
	mdns_c_piir_edge_wei1_array[9], mdns_c_piir_edge_wei2_array[9],
	mdns_c_piir_edge_wei3_array[9], mdns_c_piir_cur_fs_wei_array[9],
	mdns_c_piir_ref_fs_wei_array[9], mdns_c_fspa_cur_fus_seg_array[9],
	mdns_c_fspa_cur_fus_wei_0_array[9], mdns_c_fspa_cur_fus_wei_16_array[9],
	mdns_c_fspa_cur_fus_wei_32_array[9], mdns_c_fspa_cur_fus_wei_48_array[9],
	mdns_c_fspa_cur_fus_wei_64_array[9], mdns_c_fspa_cur_fus_wei_80_array[9],
	mdns_c_fspa_cur_fus_wei_96_array[9], mdns_c_fspa_cur_fus_wei_112_array[9],
	mdns_c_fspa_cur_fus_wei_128_array[9], mdns_c_fspa_cur_fus_wei_144_array[9],
	mdns_c_fspa_cur_fus_wei_160_array[9], mdns_c_fspa_cur_fus_wei_176_array[9],
	mdns_c_fspa_cur_fus_wei_192_array[9], mdns_c_fspa_cur_fus_wei_208_array[9],
	mdns_c_fspa_cur_fus_wei_224_array[9], mdns_c_fspa_cur_fus_wei_240_array[9],
	mdns_c_fspa_ref_fus_seg_array[9], mdns_c_fspa_ref_fus_wei_0_array[9],
	mdns_c_fspa_ref_fus_wei_16_array[9], mdns_c_fspa_ref_fus_wei_32_array[9],
	mdns_c_fspa_ref_fus_wei_48_array[9], mdns_c_fspa_ref_fus_wei_64_array[9],
	mdns_c_fspa_ref_fus_wei_80_array[9], mdns_c_fspa_ref_fus_wei_96_array[9],
	mdns_c_fspa_ref_fus_wei_112_array[9], mdns_c_fspa_ref_fus_wei_128_array[9],
	mdns_c_fspa_ref_fus_wei_144_array[9], mdns_c_fspa_ref_fus_wei_160_array[9],
	mdns_c_fspa_ref_fus_wei_176_array[9], mdns_c_fspa_ref_fus_wei_192_array[9],
	mdns_c_fspa_ref_fus_wei_208_array[9], mdns_c_fspa_ref_fus_wei_224_array[9],
	mdns_c_fspa_ref_fus_wei_240_array[9], mdns_c_fiir_edge_thres0_array[9],
	mdns_c_fiir_edge_thres1_array[9], mdns_c_fiir_edge_thres2_array[9],
	mdns_c_fiir_edge_wei0_array[9], mdns_c_fiir_edge_wei1_array[9],
	mdns_c_fiir_edge_wei2_array[9], mdns_c_fiir_edge_wei3_array[9],
	mdns_c_fiir_fus_seg_array[9], mdns_c_fiir_fus_wei0_array[9],
	mdns_c_fiir_fus_wei1_array[9], mdns_c_fiir_fus_wei2_array[9],
	mdns_c_fiir_fus_wei3_array[9], mdns_c_fiir_fus_wei4_array[9],
	mdns_c_fiir_fus_wei5_array[9], mdns_c_fiir_fus_wei6_array[9],
	mdns_c_fiir_fus_wei7_array[9], mdns_c_fiir_fus_wei8_array[9],
	mdns_c_false_smj_thres_array[9], mdns_c_false_edg_thres0_array[9],
	mdns_c_false_edg_thres1_array[9], mdns_c_false_edg_thres2_array[9],
	mdns_c_false_thres_s0_array[9], mdns_c_false_thres_s1_array[9],
	mdns_c_false_thres_s2_array[9], mdns_c_false_thres_s3_array[9],
	mdns_c_false_step_s0_array[9], mdns_c_false_step_s1_array[9],
	mdns_c_false_step_s2_array[9], mdns_c_false_step_s3_array[9],
	mdns_c_false_thres_m0_array[9], mdns_c_false_thres_m1_array[9],
	mdns_c_false_thres_m2_array[9], mdns_c_false_thres_m3_array[9],
	mdns_c_false_step_m0_array[9], mdns_c_false_step_m1_array[9],
	mdns_c_false_step_m2_array[9], mdns_c_false_step_m3_array[9],
	mdns_c_sat_lmt_thres_array[9], mdns_c_sat_lmt_stren_array[9],
	mdns_c_median_cur_ss_wei_wdr_array[9], mdns_c_median_cur_se_wei_wdr_array[9],
	mdns_c_median_cur_ms_wei_wdr_array[9], mdns_c_median_cur_me_wei_wdr_array[9],
	mdns_c_median_ref_ss_wei_wdr_array[9], mdns_c_median_ref_se_wei_wdr_array[9],
	mdns_c_median_ref_ms_wei_wdr_array[9], mdns_c_median_ref_me_wei_wdr_array[9],
	mdns_c_piir_cur_fs_wei_wdr_array[9], mdns_c_piir_ref_fs_wei_wdr_array[9],
	mdns_c_fspa_cur_fus_wei_144_wdr_array[9],
	mdns_c_fspa_cur_fus_wei_160_wdr_array[9],
	mdns_c_fspa_cur_fus_wei_176_wdr_array[9],
	mdns_c_fspa_cur_fus_wei_192_wdr_array[9],
	mdns_c_fspa_cur_fus_wei_208_wdr_array[9],
	mdns_c_fspa_cur_fus_wei_224_wdr_array[9],
	mdns_c_fspa_cur_fus_wei_240_wdr_array[9],
	mdns_c_fspa_ref_fus_wei_144_wdr_array[9],
	mdns_c_fspa_ref_fus_wei_160_wdr_array[9],
	mdns_c_fspa_ref_fus_wei_176_wdr_array[9],
	mdns_c_fspa_ref_fus_wei_192_wdr_array[9],
	mdns_c_fspa_ref_fus_wei_208_wdr_array[9],
	mdns_c_fspa_ref_fus_wei_224_wdr_array[9],
	mdns_c_fspa_ref_fus_wei_240_wdr_array[9], mdns_c_fiir_fus_wei0_wdr_array[9],
	mdns_c_fiir_fus_wei1_wdr_array[9], mdns_c_fiir_fus_wei2_wdr_array[9],
	mdns_c_fiir_fus_wei3_wdr_array[9], mdns_c_fiir_fus_wei4_wdr_array[9],
	mdns_c_fiir_fus_wei5_wdr_array[9], mdns_c_fiir_fus_wei6_wdr_array[9],
	mdns_c_fiir_fus_wei7_wdr_array[9], mdns_c_fiir_fus_wei8_wdr_array[9],
	mdns_c_sat_nml_stren_array[9];

/* the interpolated ones at the current gain */
u32 mdns_y_sad_win_opt_intp, mdns_y_sad_ave_thres_intp, mdns_y_sad_ave_slope_intp,
	mdns_y_sad_dtb_thres_intp, mdns_y_sad_ass_thres_intp, mdns_y_sta_blk_size_intp,
	mdns_y_sta_win_opt_intp, mdns_y_sta_ave_thres_intp, mdns_y_sta_dtb_thres_intp,
	mdns_y_sta_ass_thres_intp, mdns_y_sta_motion_thres_intp, mdns_y_ref_wei_mv_intp,
	mdns_y_ref_wei_fake_intp, mdns_y_ref_wei_sta_fs_opt_intp,
	mdns_y_ref_wei_psn_fs_opt_intp, mdns_y_ref_wei_f_max_intp,
	mdns_y_ref_wei_f_min_intp, mdns_y_ref_wei_b_max_intp, mdns_y_ref_wei_b_min_intp,
	mdns_y_ref_wei_r_max_intp, mdns_y_ref_wei_r_min_intp,
	mdns_y_ref_wei_increase_intp, mdns_y_corner_length_t_intp,
	mdns_y_corner_length_b_intp, mdns_y_corner_length_l_intp,
	mdns_y_corner_length_r_intp, mdns_y_edge_win_opt_intp, mdns_y_edge_div_opt_intp,
	mdns_y_edge_type_opt_intp, mdns_y_luma_win_opt_intp, mdns_y_dtb_div_opt_intp,
	mdns_y_dtb_squ_en_intp, mdns_y_dtb_squ_div_opt_intp, mdns_y_ass_win_opt_intp,
	mdns_y_ass_div_opt_intp, mdns_y_hist_sad_en_intp, mdns_y_hist_sta_en_intp,
	mdns_y_hist_num_thres_intp, mdns_y_hist_cmp_thres0_intp,
	mdns_y_hist_cmp_thres1_intp, mdns_y_hist_cmp_thres2_intp,
	mdns_y_hist_cmp_thres3_intp, mdns_y_hist_thres0_intp, mdns_y_hist_thres1_intp,
	mdns_y_hist_thres2_intp, mdns_y_hist_thres3_intp, mdns_y_edge_thr_adj_seg_intp,
	mdns_y_luma_thr_adj_seg_intp, mdns_y_dtb_thr_adj_seg_intp,
	mdns_y_ass_thr_adj_seg_intp, mdns_y_corner_thr_adj_value_intp,
	mdns_y_edge_thr_adj_value0_intp, mdns_y_edge_thr_adj_value1_intp,
	mdns_y_edge_thr_adj_value2_intp, mdns_y_edge_thr_adj_value3_intp,
	mdns_y_edge_thr_adj_value4_intp, mdns_y_edge_thr_adj_value5_intp,
	mdns_y_luma_thr_adj_value0_intp, mdns_y_luma_thr_adj_value1_intp,
	mdns_y_luma_thr_adj_value2_intp, mdns_y_luma_thr_adj_value3_intp,
	mdns_y_luma_thr_adj_value4_intp, mdns_y_luma_thr_adj_value5_intp,
	mdns_y_dtb_thr_adj_value0_intp, mdns_y_dtb_thr_adj_value1_intp,
	mdns_y_dtb_thr_adj_value2_intp, mdns_y_dtb_thr_adj_value3_intp,
	mdns_y_dtb_thr_adj_value4_intp, mdns_y_dtb_thr_adj_value5_intp,
	mdns_y_ass_thr_adj_value0_intp, mdns_y_ass_thr_adj_value1_intp,
	mdns_y_ass_thr_adj_value2_intp, mdns_y_ass_thr_adj_value3_intp,
	mdns_y_ass_thr_adj_value4_intp, mdns_y_ass_thr_adj_value5_intp,
	mdns_y_edge_wei_adj_seg_intp, mdns_y_luma_wei_adj_seg_intp,
	mdns_y_dtb_wei_adj_seg_intp, mdns_y_ass_wei_adj_seg_intp,
	mdns_y_sad_wei_adj_seg_intp, mdns_y_corner_wei_adj_value_intp,
	mdns_y_edge_wei_adj_value0_intp, mdns_y_edge_wei_adj_value1_intp,
	mdns_y_edge_wei_adj_value2_intp, mdns_y_edge_wei_adj_value3_intp,
	mdns_y_edge_wei_adj_value4_intp, mdns_y_edge_wei_adj_value5_intp,
	mdns_y_luma_wei_adj_value0_intp, mdns_y_luma_wei_adj_value1_intp,
	mdns_y_luma_wei_adj_value2_intp, mdns_y_luma_wei_adj_value3_intp,
	mdns_y_luma_wei_adj_value4_intp, mdns_y_luma_wei_adj_value5_intp,
	mdns_y_dtb_wei_adj_value0_intp, mdns_y_dtb_wei_adj_value1_intp,
	mdns_y_dtb_wei_adj_value2_intp, mdns_y_dtb_wei_adj_value3_intp,
	mdns_y_dtb_wei_adj_value4_intp, mdns_y_dtb_wei_adj_value5_intp,
	mdns_y_ass_wei_adj_value0_intp, mdns_y_ass_wei_adj_value1_intp,
	mdns_y_ass_wei_adj_value2_intp, mdns_y_ass_wei_adj_value3_intp,
	mdns_y_ass_wei_adj_value4_intp, mdns_y_ass_wei_adj_value5_intp,
	mdns_y_sad_wei_adj_value0_intp, mdns_y_sad_wei_adj_value1_intp,
	mdns_y_sad_wei_adj_value2_intp, mdns_y_sad_wei_adj_value3_intp,
	mdns_y_sad_wei_adj_value4_intp, mdns_y_sad_wei_adj_value5_intp,
	mdns_y_pspa_cur_median_win_opt_intp, mdns_y_pspa_cur_bi_thres_intp,
	mdns_y_pspa_cur_bi_wei_seg_intp, mdns_y_pspa_cur_bi_wei0_intp,
	mdns_y_pspa_cur_bi_wei1_intp, mdns_y_pspa_cur_bi_wei2_intp,
	mdns_y_pspa_cur_bi_wei3_intp, mdns_y_pspa_cur_bi_wei4_intp,
	mdns_y_pspa_cur_lmt_op_en_intp, mdns_y_pspa_cur_lmt_wei_intp,
	mdns_y_pspa_ref_median_win_opt_intp, mdns_y_pspa_ref_bi_thres_intp,
	mdns_y_pspa_ref_bi_wei_seg_intp, mdns_y_pspa_ref_bi_wei0_intp,
	mdns_y_pspa_ref_bi_wei1_intp, mdns_y_pspa_ref_bi_wei2_intp,
	mdns_y_pspa_ref_bi_wei3_intp, mdns_y_pspa_ref_bi_wei4_intp,
	mdns_y_pspa_ref_lmt_op_en_intp, mdns_y_pspa_ref_lmt_wei_intp,
	mdns_y_piir_edge_thres0_intp, mdns_y_piir_edge_thres1_intp,
	mdns_y_piir_edge_thres2_intp, mdns_y_piir_edge_wei0_intp,
	mdns_y_piir_edge_wei1_intp, mdns_y_piir_edge_wei2_intp,
	mdns_y_piir_edge_wei3_intp, mdns_y_piir_cur_fs_wei_intp,
	mdns_y_piir_ref_fs_wei_intp, mdns_y_pspa_fnl_fus_thres_intp,
	mdns_y_pspa_fnl_fus_swei_intp, mdns_y_pspa_fnl_fus_dwei_intp,
	mdns_y_fspa_cur_fus_seg_intp, mdns_y_fspa_cur_fus_wei_0_intp,
	mdns_y_fspa_cur_fus_wei_16_intp, mdns_y_fspa_cur_fus_wei_32_intp,
	mdns_y_fspa_cur_fus_wei_48_intp, mdns_y_fspa_cur_fus_wei_64_intp,
	mdns_y_fspa_cur_fus_wei_80_intp, mdns_y_fspa_cur_fus_wei_96_intp,
	mdns_y_fspa_cur_fus_wei_112_intp, mdns_y_fspa_cur_fus_wei_128_intp,
	mdns_y_fspa_cur_fus_wei_144_intp, mdns_y_fspa_cur_fus_wei_160_intp,
	mdns_y_fspa_cur_fus_wei_176_intp, mdns_y_fspa_cur_fus_wei_192_intp,
	mdns_y_fspa_cur_fus_wei_208_intp, mdns_y_fspa_cur_fus_wei_224_intp,
	mdns_y_fspa_cur_fus_wei_240_intp, mdns_y_fspa_ref_fus_seg_intp,
	mdns_y_fspa_ref_fus_wei_0_intp, mdns_y_fspa_ref_fus_wei_16_intp,
	mdns_y_fspa_ref_fus_wei_32_intp, mdns_y_fspa_ref_fus_wei_48_intp,
	mdns_y_fspa_ref_fus_wei_64_intp, mdns_y_fspa_ref_fus_wei_80_intp,
	mdns_y_fspa_ref_fus_wei_96_intp, mdns_y_fspa_ref_fus_wei_112_intp,
	mdns_y_fspa_ref_fus_wei_128_intp, mdns_y_fspa_ref_fus_wei_144_intp,
	mdns_y_fspa_ref_fus_wei_160_intp, mdns_y_fspa_ref_fus_wei_176_intp,
	mdns_y_fspa_ref_fus_wei_192_intp, mdns_y_fspa_ref_fus_wei_208_intp,
	mdns_y_fspa_ref_fus_wei_224_intp, mdns_y_fspa_ref_fus_wei_240_intp,
	mdns_y_fiir_edge_thres0_intp, mdns_y_fiir_edge_thres1_intp,
	mdns_y_fiir_edge_thres2_intp, mdns_y_fiir_edge_wei0_intp,
	mdns_y_fiir_edge_wei1_intp, mdns_y_fiir_edge_wei2_intp,
	mdns_y_fiir_edge_wei3_intp, mdns_y_fiir_fus_seg_intp, mdns_y_fiir_fus_wei0_intp,
	mdns_y_fiir_fus_wei1_intp, mdns_y_fiir_fus_wei2_intp, mdns_y_fiir_fus_wei3_intp,
	mdns_y_fiir_fus_wei4_intp, mdns_y_fiir_fus_wei5_intp, mdns_y_fiir_fus_wei6_intp,
	mdns_y_fiir_fus_wei7_intp, mdns_y_fiir_fus_wei8_intp, mdns_y_con_thres_intp,
	mdns_y_con_stren_intp, mdns_c_sad_win_opt_intp, mdns_c_sad_ave_thres_intp,
	mdns_c_sad_ave_slope_intp, mdns_c_sad_dtb_thres_intp, mdns_c_sad_ass_thres_intp,
	mdns_c_ref_wei_mv_intp, mdns_c_ref_wei_fake_intp, mdns_c_ref_wei_f_max_intp,
	mdns_c_ref_wei_f_min_intp, mdns_c_ref_wei_b_max_intp, mdns_c_ref_wei_b_min_intp,
	mdns_c_ref_wei_r_max_intp, mdns_c_ref_wei_r_min_intp,
	mdns_c_ref_wei_increase_intp, mdns_c_edge_thr_adj_seg_intp,
	mdns_c_luma_thr_adj_seg_intp, mdns_c_dtb_thr_adj_seg_intp,
	mdns_c_ass_thr_adj_seg_intp, mdns_c_corner_thr_adj_value_intp,
	mdns_c_edge_thr_adj_value0_intp, mdns_c_edge_thr_adj_value1_intp,
	mdns_c_edge_thr_adj_value2_intp, mdns_c_edge_thr_adj_value3_intp,
	mdns_c_edge_thr_adj_value4_intp, mdns_c_edge_thr_adj_value5_intp,
	mdns_c_luma_thr_adj_value0_intp, mdns_c_luma_thr_adj_value1_intp,
	mdns_c_luma_thr_adj_value2_intp, mdns_c_luma_thr_adj_value3_intp,
	mdns_c_luma_thr_adj_value4_intp, mdns_c_luma_thr_adj_value5_intp,
	mdns_c_dtb_thr_adj_value0_intp, mdns_c_dtb_thr_adj_value1_intp,
	mdns_c_dtb_thr_adj_value2_intp, mdns_c_dtb_thr_adj_value3_intp,
	mdns_c_dtb_thr_adj_value4_intp, mdns_c_dtb_thr_adj_value5_intp,
	mdns_c_ass_thr_adj_value0_intp, mdns_c_ass_thr_adj_value1_intp,
	mdns_c_ass_thr_adj_value2_intp, mdns_c_ass_thr_adj_value3_intp,
	mdns_c_ass_thr_adj_value4_intp, mdns_c_ass_thr_adj_value5_intp,
	mdns_c_edge_wei_adj_seg_intp, mdns_c_luma_wei_adj_seg_intp,
	mdns_c_dtb_wei_adj_seg_intp, mdns_c_ass_wei_adj_seg_intp,
	mdns_c_sad_wei_adj_seg_intp, mdns_c_corner_wei_adj_value_intp,
	mdns_c_edge_wei_adj_value0_intp, mdns_c_edge_wei_adj_value1_intp,
	mdns_c_edge_wei_adj_value2_intp, mdns_c_edge_wei_adj_value3_intp,
	mdns_c_edge_wei_adj_value4_intp, mdns_c_edge_wei_adj_value5_intp,
	mdns_c_luma_wei_adj_value0_intp, mdns_c_luma_wei_adj_value1_intp,
	mdns_c_luma_wei_adj_value2_intp, mdns_c_luma_wei_adj_value3_intp,
	mdns_c_luma_wei_adj_value4_intp, mdns_c_luma_wei_adj_value5_intp,
	mdns_c_dtb_wei_adj_value0_intp, mdns_c_dtb_wei_adj_value1_intp,
	mdns_c_dtb_wei_adj_value2_intp, mdns_c_dtb_wei_adj_value3_intp,
	mdns_c_dtb_wei_adj_value4_intp, mdns_c_dtb_wei_adj_value5_intp,
	mdns_c_ass_wei_adj_value0_intp, mdns_c_ass_wei_adj_value1_intp,
	mdns_c_ass_wei_adj_value2_intp, mdns_c_ass_wei_adj_value3_intp,
	mdns_c_ass_wei_adj_value4_intp, mdns_c_ass_wei_adj_value5_intp,
	mdns_c_sad_wei_adj_value0_intp, mdns_c_sad_wei_adj_value1_intp,
	mdns_c_sad_wei_adj_value2_intp, mdns_c_sad_wei_adj_value3_intp,
	mdns_c_sad_wei_adj_value4_intp, mdns_c_sad_wei_adj_value5_intp,
	mdns_c_median_smj_thres_intp, mdns_c_median_edg_thres_intp,
	mdns_c_median_cur_lmt_op_en_intp, mdns_c_median_cur_lmt_wei_intp,
	mdns_c_median_cur_ss_wei_intp, mdns_c_median_cur_se_wei_intp,
	mdns_c_median_cur_ms_wei_intp, mdns_c_median_cur_me_wei_intp,
	mdns_c_median_ref_lmt_op_en_intp, mdns_c_median_ref_lmt_wei_intp,
	mdns_c_median_ref_ss_wei_intp, mdns_c_median_ref_se_wei_intp,
	mdns_c_median_ref_ms_wei_intp, mdns_c_median_ref_me_wei_intp,
	mdns_c_bgm_win_opt_intp, mdns_c_bgm_cur_src_intp, mdns_c_bgm_ref_src_intp,
	mdns_c_bgm_false_thres_intp, mdns_c_bgm_false_step_intp,
	mdns_c_piir_edge_thres0_intp, mdns_c_piir_edge_thres1_intp,
	mdns_c_piir_edge_thres2_intp, mdns_c_piir_edge_wei0_intp,
	mdns_c_piir_edge_wei1_intp, mdns_c_piir_edge_wei2_intp,
	mdns_c_piir_edge_wei3_intp, mdns_c_piir_cur_fs_wei_intp,
	mdns_c_piir_ref_fs_wei_intp, mdns_c_fspa_cur_fus_seg_intp,
	mdns_c_fspa_cur_fus_wei_0_intp, mdns_c_fspa_cur_fus_wei_16_intp,
	mdns_c_fspa_cur_fus_wei_32_intp, mdns_c_fspa_cur_fus_wei_48_intp,
	mdns_c_fspa_cur_fus_wei_64_intp, mdns_c_fspa_cur_fus_wei_80_intp,
	mdns_c_fspa_cur_fus_wei_96_intp, mdns_c_fspa_cur_fus_wei_112_intp,
	mdns_c_fspa_cur_fus_wei_128_intp, mdns_c_fspa_cur_fus_wei_144_intp,
	mdns_c_fspa_cur_fus_wei_160_intp, mdns_c_fspa_cur_fus_wei_176_intp,
	mdns_c_fspa_cur_fus_wei_192_intp, mdns_c_fspa_cur_fus_wei_208_intp,
	mdns_c_fspa_cur_fus_wei_224_intp, mdns_c_fspa_cur_fus_wei_240_intp,
	mdns_c_fspa_ref_fus_seg_intp, mdns_c_fspa_ref_fus_wei_0_intp,
	mdns_c_fspa_ref_fus_wei_16_intp, mdns_c_fspa_ref_fus_wei_32_intp,
	mdns_c_fspa_ref_fus_wei_48_intp, mdns_c_fspa_ref_fus_wei_64_intp,
	mdns_c_fspa_ref_fus_wei_80_intp, mdns_c_fspa_ref_fus_wei_96_intp,
	mdns_c_fspa_ref_fus_wei_112_intp, mdns_c_fspa_ref_fus_wei_128_intp,
	mdns_c_fspa_ref_fus_wei_144_intp, mdns_c_fspa_ref_fus_wei_160_intp,
	mdns_c_fspa_ref_fus_wei_176_intp, mdns_c_fspa_ref_fus_wei_192_intp,
	mdns_c_fspa_ref_fus_wei_208_intp, mdns_c_fspa_ref_fus_wei_224_intp,
	mdns_c_fspa_ref_fus_wei_240_intp, mdns_c_fiir_edge_thres0_intp,
	mdns_c_fiir_edge_thres1_intp, mdns_c_fiir_edge_thres2_intp,
	mdns_c_fiir_edge_wei0_intp, mdns_c_fiir_edge_wei1_intp,
	mdns_c_fiir_edge_wei2_intp, mdns_c_fiir_edge_wei3_intp,
	mdns_c_fiir_fus_seg_intp, mdns_c_fiir_fus_wei0_intp, mdns_c_fiir_fus_wei1_intp,
	mdns_c_fiir_fus_wei2_intp, mdns_c_fiir_fus_wei3_intp, mdns_c_fiir_fus_wei4_intp,
	mdns_c_fiir_fus_wei5_intp, mdns_c_fiir_fus_wei6_intp, mdns_c_fiir_fus_wei7_intp,
	mdns_c_fiir_fus_wei8_intp, mdns_c_false_smj_thres_intp,
	mdns_c_false_edg_thres0_intp, mdns_c_false_edg_thres1_intp,
	mdns_c_false_edg_thres2_intp, mdns_c_false_thres_s0_intp,
	mdns_c_false_thres_s1_intp, mdns_c_false_thres_s2_intp,
	mdns_c_false_thres_s3_intp, mdns_c_false_step_s0_intp,
	mdns_c_false_step_s1_intp, mdns_c_false_step_s2_intp, mdns_c_false_step_s3_intp,
	mdns_c_false_thres_m0_intp, mdns_c_false_thres_m1_intp,
	mdns_c_false_thres_m2_intp, mdns_c_false_thres_m3_intp,
	mdns_c_false_step_m0_intp, mdns_c_false_step_m1_intp, mdns_c_false_step_m2_intp,
	mdns_c_false_step_m3_intp, mdns_c_sat_lmt_thres_intp, mdns_c_sat_lmt_stren_intp,
	mdns_c_sat_nml_stren_intp;

/* the tables in use: normal or WDR */
u32 *mdns_y_sad_ave_thres_array_now = mdns_y_sad_ave_thres_array;
u32 *mdns_y_sad_ass_thres_array_now = mdns_y_sad_ass_thres_array;
u32 *mdns_y_sta_ave_thres_array_now = mdns_y_sta_ave_thres_array;
u32 *mdns_y_sta_ass_thres_array_now = mdns_y_sta_ass_thres_array;
u32 *mdns_y_sta_motion_thres_array_now = mdns_y_sta_motion_thres_array;
u32 *mdns_y_ref_wei_b_max_array_now = mdns_y_ref_wei_b_max_array;
u32 *mdns_y_ref_wei_b_min_array_now = mdns_y_ref_wei_b_min_array;
u32 *mdns_y_pspa_cur_median_win_opt_array_now = mdns_y_pspa_cur_median_win_opt_array;
u32 *mdns_y_pspa_cur_bi_thres_array_now = mdns_y_pspa_cur_bi_thres_array;
u32 *mdns_y_pspa_cur_bi_wei0_array_now = mdns_y_pspa_cur_bi_wei0_array;
u32 *mdns_y_pspa_ref_median_win_opt_array_now = mdns_y_pspa_ref_median_win_opt_array;
u32 *mdns_y_pspa_ref_bi_thres_array_now = mdns_y_pspa_ref_bi_thres_array;
u32 *mdns_y_pspa_ref_bi_wei0_array_now = mdns_y_pspa_ref_bi_wei0_array;
u32 *mdns_y_piir_cur_fs_wei_array_now = mdns_y_piir_cur_fs_wei_array;
u32 *mdns_y_piir_ref_fs_wei_array_now = mdns_y_piir_ref_fs_wei_array;
u32 *mdns_y_fspa_cur_fus_wei_144_array_now = mdns_y_fspa_cur_fus_wei_144_array;
u32 *mdns_y_fspa_cur_fus_wei_160_array_now = mdns_y_fspa_cur_fus_wei_160_array;
u32 *mdns_y_fspa_cur_fus_wei_176_array_now = mdns_y_fspa_cur_fus_wei_176_array;
u32 *mdns_y_fspa_cur_fus_wei_192_array_now = mdns_y_fspa_cur_fus_wei_192_array;
u32 *mdns_y_fspa_cur_fus_wei_208_array_now = mdns_y_fspa_cur_fus_wei_208_array;
u32 *mdns_y_fspa_cur_fus_wei_224_array_now = mdns_y_fspa_cur_fus_wei_224_array;
u32 *mdns_y_fspa_cur_fus_wei_240_array_now = mdns_y_fspa_cur_fus_wei_240_array;
u32 *mdns_y_fspa_ref_fus_wei_144_array_now = mdns_y_fspa_ref_fus_wei_144_array;
u32 *mdns_y_fspa_ref_fus_wei_160_array_now = mdns_y_fspa_ref_fus_wei_160_array;
u32 *mdns_y_fspa_ref_fus_wei_176_array_now = mdns_y_fspa_ref_fus_wei_176_array;
u32 *mdns_y_fspa_ref_fus_wei_192_array_now = mdns_y_fspa_ref_fus_wei_192_array;
u32 *mdns_y_fspa_ref_fus_wei_208_array_now = mdns_y_fspa_ref_fus_wei_208_array;
u32 *mdns_y_fspa_ref_fus_wei_224_array_now = mdns_y_fspa_ref_fus_wei_224_array;
u32 *mdns_y_fspa_ref_fus_wei_240_array_now = mdns_y_fspa_ref_fus_wei_240_array;
u32 *mdns_y_fiir_fus_wei0_array_now = mdns_y_fiir_fus_wei0_array;
u32 *mdns_y_fiir_fus_wei1_array_now = mdns_y_fiir_fus_wei1_array;
u32 *mdns_y_fiir_fus_wei2_array_now = mdns_y_fiir_fus_wei2_array;
u32 *mdns_y_fiir_fus_wei3_array_now = mdns_y_fiir_fus_wei3_array;
u32 *mdns_y_fiir_fus_wei4_array_now = mdns_y_fiir_fus_wei4_array;
u32 *mdns_y_fiir_fus_wei5_array_now = mdns_y_fiir_fus_wei5_array;
u32 *mdns_y_fiir_fus_wei6_array_now = mdns_y_fiir_fus_wei6_array;
u32 *mdns_y_fiir_fus_wei7_array_now = mdns_y_fiir_fus_wei7_array;
u32 *mdns_y_fiir_fus_wei8_array_now = mdns_y_fiir_fus_wei8_array;
u32 *mdns_c_sad_ave_thres_array_now = mdns_c_sad_ave_thres_array;
u32 *mdns_c_sad_ass_thres_array_now = mdns_c_sad_ass_thres_array;
u32 *mdns_c_ref_wei_b_max_array_now = mdns_c_ref_wei_b_max_array;
u32 *mdns_c_ref_wei_b_min_array_now = mdns_c_ref_wei_b_min_array;
u32 *mdns_c_median_cur_ss_wei_array_now = mdns_c_median_cur_ss_wei_array;
u32 *mdns_c_median_cur_se_wei_array_now = mdns_c_median_cur_se_wei_array;
u32 *mdns_c_median_cur_ms_wei_array_now = mdns_c_median_cur_ms_wei_array;
u32 *mdns_c_median_cur_me_wei_array_now = mdns_c_median_cur_me_wei_array;
u32 *mdns_c_median_ref_ss_wei_array_now = mdns_c_median_ref_ss_wei_array;
u32 *mdns_c_median_ref_se_wei_array_now = mdns_c_median_ref_se_wei_array;
u32 *mdns_c_median_ref_ms_wei_array_now = mdns_c_median_ref_ms_wei_array;
u32 *mdns_c_median_ref_me_wei_array_now = mdns_c_median_ref_me_wei_array;
u32 *mdns_c_piir_cur_fs_wei_array_now = mdns_c_piir_cur_fs_wei_array;
u32 *mdns_c_piir_ref_fs_wei_array_now = mdns_c_piir_ref_fs_wei_array;
u32 *mdns_c_fspa_cur_fus_wei_144_array_now = mdns_c_fspa_cur_fus_wei_144_array;
u32 *mdns_c_fspa_cur_fus_wei_160_array_now = mdns_c_fspa_cur_fus_wei_160_array;
u32 *mdns_c_fspa_cur_fus_wei_176_array_now = mdns_c_fspa_cur_fus_wei_176_array;
u32 *mdns_c_fspa_cur_fus_wei_192_array_now = mdns_c_fspa_cur_fus_wei_192_array;
u32 *mdns_c_fspa_cur_fus_wei_208_array_now = mdns_c_fspa_cur_fus_wei_208_array;
u32 *mdns_c_fspa_cur_fus_wei_224_array_now = mdns_c_fspa_cur_fus_wei_224_array;
u32 *mdns_c_fspa_cur_fus_wei_240_array_now = mdns_c_fspa_cur_fus_wei_240_array;
u32 *mdns_c_fspa_ref_fus_wei_144_array_now = mdns_c_fspa_ref_fus_wei_144_array;
u32 *mdns_c_fspa_ref_fus_wei_160_array_now = mdns_c_fspa_ref_fus_wei_160_array;
u32 *mdns_c_fspa_ref_fus_wei_176_array_now = mdns_c_fspa_ref_fus_wei_176_array;
u32 *mdns_c_fspa_ref_fus_wei_192_array_now = mdns_c_fspa_ref_fus_wei_192_array;
u32 *mdns_c_fspa_ref_fus_wei_208_array_now = mdns_c_fspa_ref_fus_wei_208_array;
u32 *mdns_c_fspa_ref_fus_wei_224_array_now = mdns_c_fspa_ref_fus_wei_224_array;
u32 *mdns_c_fspa_ref_fus_wei_240_array_now = mdns_c_fspa_ref_fus_wei_240_array;
u32 *mdns_c_fiir_fus_wei0_array_now = mdns_c_fiir_fus_wei0_array;
u32 *mdns_c_fiir_fus_wei1_array_now = mdns_c_fiir_fus_wei1_array;
u32 *mdns_c_fiir_fus_wei2_array_now = mdns_c_fiir_fus_wei2_array;
u32 *mdns_c_fiir_fus_wei3_array_now = mdns_c_fiir_fus_wei3_array;
u32 *mdns_c_fiir_fus_wei4_array_now = mdns_c_fiir_fus_wei4_array;
u32 *mdns_c_fiir_fus_wei5_array_now = mdns_c_fiir_fus_wei5_array;
u32 *mdns_c_fiir_fus_wei6_array_now = mdns_c_fiir_fus_wei6_array;
u32 *mdns_c_fiir_fus_wei7_array_now = mdns_c_fiir_fus_wei7_array;
u32 *mdns_c_fiir_fus_wei8_array_now = mdns_c_fiir_fus_wei8_array;

static u32 gain_old = TIZ_GAIN_NONE;
static u32 mdns_ratio = TIZ_RATIO_UNITY;
static int vin_width = 1920;
static int vin_height = 1080;

static const struct tiz_param mdns_param[] = {
	TIZ_PARAM(mdns_y_filter_en_array),
	TIZ_PARAM(mdns_y_sf_cur_en_array),
	TIZ_PARAM(mdns_y_sf_ref_en_array),
	TIZ_PARAM(mdns_y_debug_array),
	TIZ_PARAM(mdns_uv_filter_en_array),
	TIZ_PARAM(mdns_uv_sf_cur_en_array),
	TIZ_PARAM(mdns_uv_sf_ref_en_array),
	TIZ_PARAM(mdns_uv_debug_array),
	TIZ_PARAM(mdns_ass_enable_array),
	TIZ_PARAM(mdns_sta_inter_en_array),
	TIZ_PARAM(mdns_sta_group_num_array),
	TIZ_PARAM(mdns_sta_max_num_array),
	TIZ_PARAM(mdns_bgm_enable_array),
	TIZ_PARAM(mdns_bgm_inter_en_array),
	TIZ_PARAM(mdns_psn_enable_array),
	TIZ_PARAM(mdns_psn_max_num_array),
	TIZ_PARAM(mdns_ref_wei_byps_array),
	TIZ_PARAM_NO_TUNING(mdns_out_adj_mode_y_array),
	TIZ_PARAM_NO_TUNING(mdns_out_adj_mode_c_array),
	TIZ_PARAM(mdns_y_sad_win_opt_array),
	TIZ_PARAM(mdns_y_sad_ave_thres_array),
	TIZ_PARAM(mdns_y_sad_ave_slope_array),
	TIZ_PARAM(mdns_y_sad_dtb_thres_array),
	TIZ_PARAM(mdns_y_sad_ass_thres_array),
	TIZ_PARAM(mdns_y_sta_blk_size_array),
	TIZ_PARAM(mdns_y_sta_win_opt_array),
	TIZ_PARAM(mdns_y_sta_ave_thres_array),
	TIZ_PARAM(mdns_y_sta_dtb_thres_array),
	TIZ_PARAM(mdns_y_sta_ass_thres_array),
	TIZ_PARAM(mdns_y_sta_motion_thres_array),
	TIZ_PARAM(mdns_y_ref_wei_sta_array),
	TIZ_PARAM(mdns_y_ref_wei_psn_array),
	TIZ_PARAM(mdns_y_ref_wei_mv_array),
	TIZ_PARAM(mdns_y_ref_wei_fake_array),
	TIZ_PARAM(mdns_y_ref_wei_sta_fs_opt_array),
	TIZ_PARAM(mdns_y_ref_wei_psn_fs_opt_array),
	TIZ_PARAM(mdns_y_ref_wei_f_max_array),
	TIZ_PARAM(mdns_y_ref_wei_f_min_array),
	TIZ_PARAM(mdns_y_ref_wei_b_max_array),
	TIZ_PARAM(mdns_y_ref_wei_b_min_array),
	TIZ_PARAM(mdns_y_ref_wei_r_max_array),
	TIZ_PARAM(mdns_y_ref_wei_r_min_array),
	TIZ_PARAM(mdns_y_ref_wei_increase_array),
	TIZ_PARAM(mdns_y_corner_length_t_array),
	TIZ_PARAM(mdns_y_corner_length_b_array),
	TIZ_PARAM(mdns_y_corner_length_l_array),
	TIZ_PARAM(mdns_y_corner_length_r_array),
	TIZ_PARAM(mdns_y_edge_win_opt_array),
	TIZ_PARAM(mdns_y_edge_div_opt_array),
	TIZ_PARAM(mdns_y_edge_type_opt_array),
	TIZ_PARAM(mdns_y_luma_win_opt_array),
	TIZ_PARAM(mdns_y_dtb_div_opt_array),
	TIZ_PARAM(mdns_y_dtb_squ_en_array),
	TIZ_PARAM(mdns_y_dtb_squ_div_opt_array),
	TIZ_PARAM(mdns_y_ass_win_opt_array),
	TIZ_PARAM(mdns_y_ass_div_opt_array),
	TIZ_PARAM(mdns_y_hist_sad_en_array),
	TIZ_PARAM(mdns_y_hist_sta_en_array),
	TIZ_PARAM(mdns_y_hist_num_thres_array),
	TIZ_PARAM(mdns_y_hist_cmp_thres0_array),
	TIZ_PARAM(mdns_y_hist_cmp_thres1_array),
	TIZ_PARAM(mdns_y_hist_cmp_thres2_array),
	TIZ_PARAM(mdns_y_hist_cmp_thres3_array),
	TIZ_PARAM(mdns_y_hist_thres0_array),
	TIZ_PARAM(mdns_y_hist_thres1_array),
	TIZ_PARAM(mdns_y_hist_thres2_array),
	TIZ_PARAM(mdns_y_hist_thres3_array),
	TIZ_PARAM(mdns_y_edge_thr_adj_seg_array),
	TIZ_PARAM(mdns_y_luma_thr_adj_seg_array),
	TIZ_PARAM(mdns_y_dtb_thr_adj_seg_array),
	TIZ_PARAM(mdns_y_ass_thr_adj_seg_array),
	TIZ_PARAM(mdns_y_corner_thr_adj_value_array),
	TIZ_PARAM(mdns_y_edge_thr_adj_value0_array),
	TIZ_PARAM(mdns_y_edge_thr_adj_value1_array),
	TIZ_PARAM(mdns_y_edge_thr_adj_value2_array),
	TIZ_PARAM(mdns_y_edge_thr_adj_value3_array),
	TIZ_PARAM(mdns_y_edge_thr_adj_value4_array),
	TIZ_PARAM(mdns_y_edge_thr_adj_value5_array),
	TIZ_PARAM(mdns_y_luma_thr_adj_value0_array),
	TIZ_PARAM(mdns_y_luma_thr_adj_value1_array),
	TIZ_PARAM(mdns_y_luma_thr_adj_value2_array),
	TIZ_PARAM(mdns_y_luma_thr_adj_value3_array),
	TIZ_PARAM(mdns_y_luma_thr_adj_value4_array),
	TIZ_PARAM(mdns_y_luma_thr_adj_value5_array),
	TIZ_PARAM(mdns_y_dtb_thr_adj_value0_array),
	TIZ_PARAM(mdns_y_dtb_thr_adj_value1_array),
	TIZ_PARAM(mdns_y_dtb_thr_adj_value2_array),
	TIZ_PARAM(mdns_y_dtb_thr_adj_value3_array),
	TIZ_PARAM(mdns_y_dtb_thr_adj_value4_array),
	TIZ_PARAM(mdns_y_dtb_thr_adj_value5_array),
	TIZ_PARAM(mdns_y_ass_thr_adj_value0_array),
	TIZ_PARAM(mdns_y_ass_thr_adj_value1_array),
	TIZ_PARAM(mdns_y_ass_thr_adj_value2_array),
	TIZ_PARAM(mdns_y_ass_thr_adj_value3_array),
	TIZ_PARAM(mdns_y_ass_thr_adj_value4_array),
	TIZ_PARAM(mdns_y_ass_thr_adj_value5_array),
	TIZ_PARAM(mdns_y_edge_wei_adj_seg_array),
	TIZ_PARAM(mdns_y_luma_wei_adj_seg_array),
	TIZ_PARAM(mdns_y_dtb_wei_adj_seg_array),
	TIZ_PARAM(mdns_y_ass_wei_adj_seg_array),
	TIZ_PARAM(mdns_y_sad_wei_adj_seg_array),
	TIZ_PARAM(mdns_y_corner_wei_adj_value_array),
	TIZ_PARAM(mdns_y_edge_wei_adj_value0_array),
	TIZ_PARAM(mdns_y_edge_wei_adj_value1_array),
	TIZ_PARAM(mdns_y_edge_wei_adj_value2_array),
	TIZ_PARAM(mdns_y_edge_wei_adj_value3_array),
	TIZ_PARAM(mdns_y_edge_wei_adj_value4_array),
	TIZ_PARAM(mdns_y_edge_wei_adj_value5_array),
	TIZ_PARAM(mdns_y_luma_wei_adj_value0_array),
	TIZ_PARAM(mdns_y_luma_wei_adj_value1_array),
	TIZ_PARAM(mdns_y_luma_wei_adj_value2_array),
	TIZ_PARAM(mdns_y_luma_wei_adj_value3_array),
	TIZ_PARAM(mdns_y_luma_wei_adj_value4_array),
	TIZ_PARAM(mdns_y_luma_wei_adj_value5_array),
	TIZ_PARAM(mdns_y_dtb_wei_adj_value0_array),
	TIZ_PARAM(mdns_y_dtb_wei_adj_value1_array),
	TIZ_PARAM(mdns_y_dtb_wei_adj_value2_array),
	TIZ_PARAM(mdns_y_dtb_wei_adj_value3_array),
	TIZ_PARAM(mdns_y_dtb_wei_adj_value4_array),
	TIZ_PARAM(mdns_y_dtb_wei_adj_value5_array),
	TIZ_PARAM(mdns_y_ass_wei_adj_value0_array),
	TIZ_PARAM(mdns_y_ass_wei_adj_value1_array),
	TIZ_PARAM(mdns_y_ass_wei_adj_value2_array),
	TIZ_PARAM(mdns_y_ass_wei_adj_value3_array),
	TIZ_PARAM(mdns_y_ass_wei_adj_value4_array),
	TIZ_PARAM(mdns_y_ass_wei_adj_value5_array),
	TIZ_PARAM(mdns_y_sad_wei_adj_value0_array),
	TIZ_PARAM(mdns_y_sad_wei_adj_value1_array),
	TIZ_PARAM(mdns_y_sad_wei_adj_value2_array),
	TIZ_PARAM(mdns_y_sad_wei_adj_value3_array),
	TIZ_PARAM(mdns_y_sad_wei_adj_value4_array),
	TIZ_PARAM(mdns_y_sad_wei_adj_value5_array),
	TIZ_PARAM(mdns_y_sad_ave_thres_wdr_array),
	TIZ_PARAM(mdns_y_sad_ass_thres_wdr_array),
	TIZ_PARAM(mdns_y_sta_ave_thres_wdr_array),
	TIZ_PARAM(mdns_y_sta_ass_thres_wdr_array),
	TIZ_PARAM(mdns_y_sta_motion_thres_wdr_array),
	TIZ_PARAM(mdns_y_ref_wei_b_max_wdr_array),
	TIZ_PARAM(mdns_y_ref_wei_b_min_wdr_array),
	TIZ_PARAM(mdns_y_pspa_cur_median_win_opt_array),
	TIZ_PARAM(mdns_y_pspa_cur_bi_thres_array),
	TIZ_PARAM(mdns_y_pspa_cur_bi_wei_seg_array),
	TIZ_PARAM(mdns_y_pspa_cur_bi_wei0_array),
	TIZ_PARAM(mdns_y_pspa_cur_bi_wei1_array),
	TIZ_PARAM(mdns_y_pspa_cur_bi_wei2_array),
	TIZ_PARAM(mdns_y_pspa_cur_bi_wei3_array),
	TIZ_PARAM(mdns_y_pspa_cur_bi_wei4_array),
	TIZ_PARAM(mdns_y_pspa_cur_lmt_op_en_array),
	TIZ_PARAM(mdns_y_pspa_cur_lmt_wei_array),
	TIZ_PARAM(mdns_y_pspa_ref_median_win_opt_array),
	TIZ_PARAM(mdns_y_pspa_ref_bi_thres_array),
	TIZ_PARAM(mdns_y_pspa_ref_bi_wei_seg_array),
	TIZ_PARAM(mdns_y_pspa_ref_bi_wei0_array),
	TIZ_PARAM(mdns_y_pspa_ref_bi_wei1_array),
	TIZ_PARAM(mdns_y_pspa_ref_bi_wei2_array),
	TIZ_PARAM(mdns_y_pspa_ref_bi_wei3_array),
	TIZ_PARAM(mdns_y_pspa_ref_bi_wei4_array),
	TIZ_PARAM(mdns_y_pspa_ref_lmt_op_en_array),
	TIZ_PARAM(mdns_y_pspa_ref_lmt_wei_array),
	TIZ_PARAM(mdns_y_piir_edge_thres0_array),
	TIZ_PARAM(mdns_y_piir_edge_thres1_array),
	TIZ_PARAM(mdns_y_piir_edge_thres2_array),
	TIZ_PARAM(mdns_y_piir_edge_wei0_array),
	TIZ_PARAM(mdns_y_piir_edge_wei1_array),
	TIZ_PARAM(mdns_y_piir_edge_wei2_array),
	TIZ_PARAM(mdns_y_piir_edge_wei3_array),
	TIZ_PARAM(mdns_y_piir_cur_fs_wei_array),
	TIZ_PARAM(mdns_y_piir_ref_fs_wei_array),
	TIZ_PARAM(mdns_y_pspa_fnl_fus_thres_array),
	TIZ_PARAM(mdns_y_pspa_fnl_fus_swei_array),
	TIZ_PARAM(mdns_y_pspa_fnl_fus_dwei_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_seg_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_0_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_16_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_32_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_48_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_64_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_80_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_96_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_112_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_128_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_144_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_160_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_176_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_192_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_208_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_224_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_240_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_seg_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_0_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_16_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_32_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_48_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_64_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_80_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_96_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_112_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_128_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_144_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_160_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_176_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_192_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_208_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_224_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_240_array),
	TIZ_PARAM(mdns_y_fiir_edge_thres0_array),
	TIZ_PARAM(mdns_y_fiir_edge_thres1_array),
	TIZ_PARAM(mdns_y_fiir_edge_thres2_array),
	TIZ_PARAM(mdns_y_fiir_edge_wei0_array),
	TIZ_PARAM(mdns_y_fiir_edge_wei1_array),
	TIZ_PARAM(mdns_y_fiir_edge_wei2_array),
	TIZ_PARAM(mdns_y_fiir_edge_wei3_array),
	TIZ_PARAM(mdns_y_fiir_fus_seg_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei0_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei1_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei2_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei3_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei4_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei5_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei6_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei7_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei8_array),
	TIZ_PARAM(mdns_y_con_thres_array),
	TIZ_PARAM(mdns_y_con_stren_array),
	TIZ_PARAM(mdns_y_pspa_cur_median_win_opt_wdr_array),
	TIZ_PARAM(mdns_y_pspa_cur_bi_thres_wdr_array),
	TIZ_PARAM(mdns_y_pspa_cur_bi_wei0_wdr_array),
	TIZ_PARAM(mdns_y_pspa_ref_median_win_opt_wdr_array),
	TIZ_PARAM(mdns_y_pspa_ref_bi_thres_wdr_array),
	TIZ_PARAM(mdns_y_pspa_ref_bi_wei0_wdr_array),
	TIZ_PARAM(mdns_y_piir_cur_fs_wei_wdr_array),
	TIZ_PARAM(mdns_y_piir_ref_fs_wei_wdr_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_144_wdr_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_160_wdr_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_176_wdr_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_192_wdr_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_208_wdr_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_224_wdr_array),
	TIZ_PARAM(mdns_y_fspa_cur_fus_wei_240_wdr_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_144_wdr_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_160_wdr_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_176_wdr_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_192_wdr_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_208_wdr_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_224_wdr_array),
	TIZ_PARAM(mdns_y_fspa_ref_fus_wei_240_wdr_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei0_wdr_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei1_wdr_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei2_wdr_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei3_wdr_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei4_wdr_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei5_wdr_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei6_wdr_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei7_wdr_array),
	TIZ_PARAM(mdns_y_fiir_fus_wei8_wdr_array),
	TIZ_PARAM(mdns_c_sad_win_opt_array),
	TIZ_PARAM(mdns_c_sad_ave_thres_array),
	TIZ_PARAM(mdns_c_sad_ave_slope_array),
	TIZ_PARAM(mdns_c_sad_dtb_thres_array),
	TIZ_PARAM(mdns_c_sad_ass_thres_array),
	TIZ_PARAM(mdns_c_ref_wei_mv_array),
	TIZ_PARAM(mdns_c_ref_wei_fake_array),
	TIZ_PARAM(mdns_c_ref_wei_f_max_array),
	TIZ_PARAM(mdns_c_ref_wei_f_min_array),
	TIZ_PARAM(mdns_c_ref_wei_b_max_array),
	TIZ_PARAM(mdns_c_ref_wei_b_min_array),
	TIZ_PARAM(mdns_c_ref_wei_r_max_array),
	TIZ_PARAM(mdns_c_ref_wei_r_min_array),
	TIZ_PARAM(mdns_c_ref_wei_increase_array),
	TIZ_PARAM(mdns_c_edge_thr_adj_seg_array),
	TIZ_PARAM(mdns_c_luma_thr_adj_seg_array),
	TIZ_PARAM(mdns_c_dtb_thr_adj_seg_array),
	TIZ_PARAM(mdns_c_ass_thr_adj_seg_array),
	TIZ_PARAM(mdns_c_corner_thr_adj_value_array),
	TIZ_PARAM(mdns_c_edge_thr_adj_value0_array),
	TIZ_PARAM(mdns_c_edge_thr_adj_value1_array),
	TIZ_PARAM(mdns_c_edge_thr_adj_value2_array),
	TIZ_PARAM(mdns_c_edge_thr_adj_value3_array),
	TIZ_PARAM(mdns_c_edge_thr_adj_value4_array),
	TIZ_PARAM(mdns_c_edge_thr_adj_value5_array),
	TIZ_PARAM(mdns_c_luma_thr_adj_value0_array),
	TIZ_PARAM(mdns_c_luma_thr_adj_value1_array),
	TIZ_PARAM(mdns_c_luma_thr_adj_value2_array),
	TIZ_PARAM(mdns_c_luma_thr_adj_value3_array),
	TIZ_PARAM(mdns_c_luma_thr_adj_value4_array),
	TIZ_PARAM(mdns_c_luma_thr_adj_value5_array),
	TIZ_PARAM(mdns_c_dtb_thr_adj_value0_array),
	TIZ_PARAM(mdns_c_dtb_thr_adj_value1_array),
	TIZ_PARAM(mdns_c_dtb_thr_adj_value2_array),
	TIZ_PARAM(mdns_c_dtb_thr_adj_value3_array),
	TIZ_PARAM(mdns_c_dtb_thr_adj_value4_array),
	TIZ_PARAM(mdns_c_dtb_thr_adj_value5_array),
	TIZ_PARAM(mdns_c_ass_thr_adj_value0_array),
	TIZ_PARAM(mdns_c_ass_thr_adj_value1_array),
	TIZ_PARAM(mdns_c_ass_thr_adj_value2_array),
	TIZ_PARAM(mdns_c_ass_thr_adj_value3_array),
	TIZ_PARAM(mdns_c_ass_thr_adj_value4_array),
	TIZ_PARAM(mdns_c_ass_thr_adj_value5_array),
	TIZ_PARAM(mdns_c_edge_wei_adj_seg_array),
	TIZ_PARAM(mdns_c_luma_wei_adj_seg_array),
	TIZ_PARAM(mdns_c_dtb_wei_adj_seg_array),
	TIZ_PARAM(mdns_c_ass_wei_adj_seg_array),
	TIZ_PARAM(mdns_c_sad_wei_adj_seg_array),
	TIZ_PARAM(mdns_c_corner_wei_adj_value_array),
	TIZ_PARAM(mdns_c_edge_wei_adj_value0_array),
	TIZ_PARAM(mdns_c_edge_wei_adj_value1_array),
	TIZ_PARAM(mdns_c_edge_wei_adj_value2_array),
	TIZ_PARAM(mdns_c_edge_wei_adj_value3_array),
	TIZ_PARAM(mdns_c_edge_wei_adj_value4_array),
	TIZ_PARAM(mdns_c_edge_wei_adj_value5_array),
	TIZ_PARAM(mdns_c_luma_wei_adj_value0_array),
	TIZ_PARAM(mdns_c_luma_wei_adj_value1_array),
	TIZ_PARAM(mdns_c_luma_wei_adj_value2_array),
	TIZ_PARAM(mdns_c_luma_wei_adj_value3_array),
	TIZ_PARAM(mdns_c_luma_wei_adj_value4_array),
	TIZ_PARAM(mdns_c_luma_wei_adj_value5_array),
	TIZ_PARAM(mdns_c_dtb_wei_adj_value0_array),
	TIZ_PARAM(mdns_c_dtb_wei_adj_value1_array),
	TIZ_PARAM(mdns_c_dtb_wei_adj_value2_array),
	TIZ_PARAM(mdns_c_dtb_wei_adj_value3_array),
	TIZ_PARAM(mdns_c_dtb_wei_adj_value4_array),
	TIZ_PARAM(mdns_c_dtb_wei_adj_value5_array),
	TIZ_PARAM(mdns_c_ass_wei_adj_value0_array),
	TIZ_PARAM(mdns_c_ass_wei_adj_value1_array),
	TIZ_PARAM(mdns_c_ass_wei_adj_value2_array),
	TIZ_PARAM(mdns_c_ass_wei_adj_value3_array),
	TIZ_PARAM(mdns_c_ass_wei_adj_value4_array),
	TIZ_PARAM(mdns_c_ass_wei_adj_value5_array),
	TIZ_PARAM(mdns_c_sad_wei_adj_value0_array),
	TIZ_PARAM(mdns_c_sad_wei_adj_value1_array),
	TIZ_PARAM(mdns_c_sad_wei_adj_value2_array),
	TIZ_PARAM(mdns_c_sad_wei_adj_value3_array),
	TIZ_PARAM(mdns_c_sad_wei_adj_value4_array),
	TIZ_PARAM(mdns_c_sad_wei_adj_value5_array),
	TIZ_PARAM(mdns_c_sad_ave_thres_wdr_array),
	TIZ_PARAM(mdns_c_sad_ass_thres_wdr_array),
	TIZ_PARAM(mdns_c_ref_wei_b_max_wdr_array),
	TIZ_PARAM(mdns_c_ref_wei_b_min_wdr_array),
	TIZ_PARAM(mdns_c_median_smj_thres_array),
	TIZ_PARAM(mdns_c_median_edg_thres_array),
	TIZ_PARAM(mdns_c_median_cur_lmt_op_en_array),
	TIZ_PARAM(mdns_c_median_cur_lmt_wei_array),
	TIZ_PARAM(mdns_c_median_cur_ss_wei_array),
	TIZ_PARAM(mdns_c_median_cur_se_wei_array),
	TIZ_PARAM(mdns_c_median_cur_ms_wei_array),
	TIZ_PARAM(mdns_c_median_cur_me_wei_array),
	TIZ_PARAM(mdns_c_median_ref_lmt_op_en_array),
	TIZ_PARAM(mdns_c_median_ref_lmt_wei_array),
	TIZ_PARAM(mdns_c_median_ref_ss_wei_array),
	TIZ_PARAM(mdns_c_median_ref_se_wei_array),
	TIZ_PARAM(mdns_c_median_ref_ms_wei_array),
	TIZ_PARAM(mdns_c_median_ref_me_wei_array),
	TIZ_PARAM(mdns_c_bgm_win_opt_array),
	TIZ_PARAM(mdns_c_bgm_cur_src_array),
	TIZ_PARAM(mdns_c_bgm_ref_src_array),
	TIZ_PARAM(mdns_c_bgm_false_thres_array),
	TIZ_PARAM(mdns_c_bgm_false_step_array),
	TIZ_PARAM(mdns_c_piir_edge_thres0_array),
	TIZ_PARAM(mdns_c_piir_edge_thres1_array),
	TIZ_PARAM(mdns_c_piir_edge_thres2_array),
	TIZ_PARAM(mdns_c_piir_edge_wei0_array),
	TIZ_PARAM(mdns_c_piir_edge_wei1_array),
	TIZ_PARAM(mdns_c_piir_edge_wei2_array),
	TIZ_PARAM(mdns_c_piir_edge_wei3_array),
	TIZ_PARAM(mdns_c_piir_cur_fs_wei_array),
	TIZ_PARAM(mdns_c_piir_ref_fs_wei_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_seg_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_0_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_16_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_32_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_48_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_64_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_80_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_96_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_112_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_128_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_144_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_160_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_176_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_192_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_208_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_224_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_240_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_seg_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_0_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_16_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_32_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_48_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_64_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_80_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_96_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_112_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_128_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_144_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_160_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_176_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_192_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_208_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_224_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_240_array),
	TIZ_PARAM(mdns_c_fiir_edge_thres0_array),
	TIZ_PARAM(mdns_c_fiir_edge_thres1_array),
	TIZ_PARAM(mdns_c_fiir_edge_thres2_array),
	TIZ_PARAM(mdns_c_fiir_edge_wei0_array),
	TIZ_PARAM(mdns_c_fiir_edge_wei1_array),
	TIZ_PARAM(mdns_c_fiir_edge_wei2_array),
	TIZ_PARAM(mdns_c_fiir_edge_wei3_array),
	TIZ_PARAM(mdns_c_fiir_fus_seg_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei0_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei1_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei2_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei3_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei4_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei5_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei6_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei7_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei8_array),
	TIZ_PARAM(mdns_c_false_smj_thres_array),
	TIZ_PARAM(mdns_c_false_edg_thres0_array),
	TIZ_PARAM(mdns_c_false_edg_thres1_array),
	TIZ_PARAM(mdns_c_false_edg_thres2_array),
	TIZ_PARAM(mdns_c_false_thres_s0_array),
	TIZ_PARAM(mdns_c_false_thres_s1_array),
	TIZ_PARAM(mdns_c_false_thres_s2_array),
	TIZ_PARAM(mdns_c_false_thres_s3_array),
	TIZ_PARAM(mdns_c_false_step_s0_array),
	TIZ_PARAM(mdns_c_false_step_s1_array),
	TIZ_PARAM(mdns_c_false_step_s2_array),
	TIZ_PARAM(mdns_c_false_step_s3_array),
	TIZ_PARAM(mdns_c_false_thres_m0_array),
	TIZ_PARAM(mdns_c_false_thres_m1_array),
	TIZ_PARAM(mdns_c_false_thres_m2_array),
	TIZ_PARAM(mdns_c_false_thres_m3_array),
	TIZ_PARAM(mdns_c_false_step_m0_array),
	TIZ_PARAM(mdns_c_false_step_m1_array),
	TIZ_PARAM(mdns_c_false_step_m2_array),
	TIZ_PARAM(mdns_c_false_step_m3_array),
	TIZ_PARAM(mdns_c_sat_lmt_thres_array),
	TIZ_PARAM(mdns_c_sat_lmt_stren_array),
	TIZ_PARAM(mdns_c_median_cur_ss_wei_wdr_array),
	TIZ_PARAM(mdns_c_median_cur_se_wei_wdr_array),
	TIZ_PARAM(mdns_c_median_cur_ms_wei_wdr_array),
	TIZ_PARAM(mdns_c_median_cur_me_wei_wdr_array),
	TIZ_PARAM(mdns_c_median_ref_ss_wei_wdr_array),
	TIZ_PARAM(mdns_c_median_ref_se_wei_wdr_array),
	TIZ_PARAM(mdns_c_median_ref_ms_wei_wdr_array),
	TIZ_PARAM(mdns_c_median_ref_me_wei_wdr_array),
	TIZ_PARAM(mdns_c_piir_cur_fs_wei_wdr_array),
	TIZ_PARAM(mdns_c_piir_ref_fs_wei_wdr_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_144_wdr_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_160_wdr_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_176_wdr_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_192_wdr_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_208_wdr_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_224_wdr_array),
	TIZ_PARAM(mdns_c_fspa_cur_fus_wei_240_wdr_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_144_wdr_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_160_wdr_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_176_wdr_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_192_wdr_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_208_wdr_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_224_wdr_array),
	TIZ_PARAM(mdns_c_fspa_ref_fus_wei_240_wdr_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei0_wdr_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei1_wdr_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei2_wdr_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei3_wdr_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei4_wdr_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei5_wdr_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei6_wdr_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei7_wdr_array),
	TIZ_PARAM(mdns_c_fiir_fus_wei8_wdr_array),
	TIZ_PARAM(mdns_c_sat_nml_stren_array),
};

static const struct tiz_intp mdns_intp[] = {
	TIZ_INTP(mdns_y_sad_win_opt),
	TIZ_INTP_RATIO(mdns_y_sad_ave_thres, 200),
	TIZ_INTP(mdns_y_sad_ave_slope),
	TIZ_INTP(mdns_y_sad_dtb_thres),
	TIZ_INTP_RATIO(mdns_y_sad_ass_thres, 200),
	TIZ_INTP(mdns_y_sta_blk_size),
	TIZ_INTP(mdns_y_sta_win_opt),
	TIZ_INTP_RATIO(mdns_y_sta_ave_thres, 200),
	TIZ_INTP(mdns_y_sta_dtb_thres),
	TIZ_INTP_RATIO(mdns_y_sta_ass_thres, 200),
	TIZ_INTP_WDR(mdns_y_sta_motion_thres),
	TIZ_INTP(mdns_y_ref_wei_mv),
	TIZ_INTP(mdns_y_ref_wei_fake),
	TIZ_INTP(mdns_y_ref_wei_sta_fs_opt),
	TIZ_INTP(mdns_y_ref_wei_psn_fs_opt),
	TIZ_INTP(mdns_y_ref_wei_f_max),
	TIZ_INTP(mdns_y_ref_wei_f_min),
	TIZ_INTP_WDR(mdns_y_ref_wei_b_max),
	TIZ_INTP_RATIO(mdns_y_ref_wei_b_min, 200),
	TIZ_INTP(mdns_y_ref_wei_r_max),
	TIZ_INTP(mdns_y_ref_wei_r_min),
	TIZ_INTP(mdns_y_ref_wei_increase),
	TIZ_INTP(mdns_y_corner_length_t),
	TIZ_INTP(mdns_y_corner_length_b),
	TIZ_INTP(mdns_y_corner_length_l),
	TIZ_INTP(mdns_y_corner_length_r),
	TIZ_INTP(mdns_y_edge_win_opt),
	TIZ_INTP(mdns_y_edge_div_opt),
	TIZ_INTP(mdns_y_edge_type_opt),
	TIZ_INTP(mdns_y_luma_win_opt),
	TIZ_INTP(mdns_y_dtb_div_opt),
	TIZ_INTP(mdns_y_dtb_squ_en),
	TIZ_INTP(mdns_y_dtb_squ_div_opt),
	TIZ_INTP(mdns_y_ass_win_opt),
	TIZ_INTP(mdns_y_ass_div_opt),
	TIZ_INTP(mdns_y_hist_sad_en),
	TIZ_INTP(mdns_y_hist_sta_en),
	TIZ_INTP(mdns_y_hist_num_thres),
	TIZ_INTP(mdns_y_hist_cmp_thres0),
	TIZ_INTP(mdns_y_hist_cmp_thres1),
	TIZ_INTP(mdns_y_hist_cmp_thres2),
	TIZ_INTP(mdns_y_hist_cmp_thres3),
	TIZ_INTP(mdns_y_hist_thres0),
	TIZ_INTP(mdns_y_hist_thres1),
	TIZ_INTP(mdns_y_hist_thres2),
	TIZ_INTP(mdns_y_hist_thres3),
	TIZ_INTP(mdns_y_edge_thr_adj_seg),
	TIZ_INTP(mdns_y_luma_thr_adj_seg),
	TIZ_INTP(mdns_y_dtb_thr_adj_seg),
	TIZ_INTP(mdns_y_ass_thr_adj_seg),
	TIZ_INTP(mdns_y_corner_thr_adj_value),
	TIZ_INTP(mdns_y_edge_thr_adj_value0),
	TIZ_INTP(mdns_y_edge_thr_adj_value1),
	TIZ_INTP(mdns_y_edge_thr_adj_value2),
	TIZ_INTP(mdns_y_edge_thr_adj_value3),
	TIZ_INTP(mdns_y_edge_thr_adj_value4),
	TIZ_INTP(mdns_y_edge_thr_adj_value5),
	TIZ_INTP(mdns_y_luma_thr_adj_value0),
	TIZ_INTP(mdns_y_luma_thr_adj_value1),
	TIZ_INTP(mdns_y_luma_thr_adj_value2),
	TIZ_INTP(mdns_y_luma_thr_adj_value3),
	TIZ_INTP(mdns_y_luma_thr_adj_value4),
	TIZ_INTP(mdns_y_luma_thr_adj_value5),
	TIZ_INTP(mdns_y_dtb_thr_adj_value0),
	TIZ_INTP(mdns_y_dtb_thr_adj_value1),
	TIZ_INTP(mdns_y_dtb_thr_adj_value2),
	TIZ_INTP(mdns_y_dtb_thr_adj_value3),
	TIZ_INTP(mdns_y_dtb_thr_adj_value4),
	TIZ_INTP(mdns_y_dtb_thr_adj_value5),
	TIZ_INTP(mdns_y_ass_thr_adj_value0),
	TIZ_INTP(mdns_y_ass_thr_adj_value1),
	TIZ_INTP(mdns_y_ass_thr_adj_value2),
	TIZ_INTP(mdns_y_ass_thr_adj_value3),
	TIZ_INTP(mdns_y_ass_thr_adj_value4),
	TIZ_INTP(mdns_y_ass_thr_adj_value5),
	TIZ_INTP(mdns_y_edge_wei_adj_seg),
	TIZ_INTP(mdns_y_luma_wei_adj_seg),
	TIZ_INTP(mdns_y_dtb_wei_adj_seg),
	TIZ_INTP(mdns_y_ass_wei_adj_seg),
	TIZ_INTP(mdns_y_sad_wei_adj_seg),
	TIZ_INTP(mdns_y_corner_wei_adj_value),
	TIZ_INTP(mdns_y_edge_wei_adj_value0),
	TIZ_INTP(mdns_y_edge_wei_adj_value1),
	TIZ_INTP(mdns_y_edge_wei_adj_value2),
	TIZ_INTP(mdns_y_edge_wei_adj_value3),
	TIZ_INTP(mdns_y_edge_wei_adj_value4),
	TIZ_INTP(mdns_y_edge_wei_adj_value5),
	TIZ_INTP(mdns_y_luma_wei_adj_value0),
	TIZ_INTP(mdns_y_luma_wei_adj_value1),
	TIZ_INTP(mdns_y_luma_wei_adj_value2),
	TIZ_INTP(mdns_y_luma_wei_adj_value3),
	TIZ_INTP(mdns_y_luma_wei_adj_value4),
	TIZ_INTP(mdns_y_luma_wei_adj_value5),
	TIZ_INTP(mdns_y_dtb_wei_adj_value0),
	TIZ_INTP(mdns_y_dtb_wei_adj_value1),
	TIZ_INTP(mdns_y_dtb_wei_adj_value2),
	TIZ_INTP(mdns_y_dtb_wei_adj_value3),
	TIZ_INTP(mdns_y_dtb_wei_adj_value4),
	TIZ_INTP(mdns_y_dtb_wei_adj_value5),
	TIZ_INTP(mdns_y_ass_wei_adj_value0),
	TIZ_INTP(mdns_y_ass_wei_adj_value1),
	TIZ_INTP(mdns_y_ass_wei_adj_value2),
	TIZ_INTP(mdns_y_ass_wei_adj_value3),
	TIZ_INTP(mdns_y_ass_wei_adj_value4),
	TIZ_INTP(mdns_y_ass_wei_adj_value5),
	TIZ_INTP(mdns_y_sad_wei_adj_value0),
	TIZ_INTP(mdns_y_sad_wei_adj_value1),
	TIZ_INTP(mdns_y_sad_wei_adj_value2),
	TIZ_INTP(mdns_y_sad_wei_adj_value3),
	TIZ_INTP(mdns_y_sad_wei_adj_value4),
	TIZ_INTP(mdns_y_sad_wei_adj_value5),
	TIZ_INTP_WDR(mdns_y_pspa_cur_median_win_opt),
	TIZ_INTP_WDR(mdns_y_pspa_cur_bi_thres),
	TIZ_INTP(mdns_y_pspa_cur_bi_wei_seg),
	TIZ_INTP_WDR(mdns_y_pspa_cur_bi_wei0),
	TIZ_INTP(mdns_y_pspa_cur_bi_wei1),
	TIZ_INTP(mdns_y_pspa_cur_bi_wei2),
	TIZ_INTP(mdns_y_pspa_cur_bi_wei3),
	TIZ_INTP(mdns_y_pspa_cur_bi_wei4),
	TIZ_INTP(mdns_y_pspa_cur_lmt_op_en),
	TIZ_INTP(mdns_y_pspa_cur_lmt_wei),
	TIZ_INTP_WDR(mdns_y_pspa_ref_median_win_opt),
	TIZ_INTP_WDR(mdns_y_pspa_ref_bi_thres),
	TIZ_INTP(mdns_y_pspa_ref_bi_wei_seg),
	TIZ_INTP_WDR(mdns_y_pspa_ref_bi_wei0),
	TIZ_INTP(mdns_y_pspa_ref_bi_wei1),
	TIZ_INTP(mdns_y_pspa_ref_bi_wei2),
	TIZ_INTP(mdns_y_pspa_ref_bi_wei3),
	TIZ_INTP(mdns_y_pspa_ref_bi_wei4),
	TIZ_INTP(mdns_y_pspa_ref_lmt_op_en),
	TIZ_INTP(mdns_y_pspa_ref_lmt_wei),
	TIZ_INTP(mdns_y_piir_edge_thres0),
	TIZ_INTP(mdns_y_piir_edge_thres1),
	TIZ_INTP(mdns_y_piir_edge_thres2),
	TIZ_INTP(mdns_y_piir_edge_wei0),
	TIZ_INTP(mdns_y_piir_edge_wei1),
	TIZ_INTP(mdns_y_piir_edge_wei2),
	TIZ_INTP(mdns_y_piir_edge_wei3),
	TIZ_INTP_WDR(mdns_y_piir_cur_fs_wei),
	TIZ_INTP_WDR(mdns_y_piir_ref_fs_wei),
	TIZ_INTP(mdns_y_pspa_fnl_fus_thres),
	TIZ_INTP(mdns_y_pspa_fnl_fus_swei),
	TIZ_INTP(mdns_y_pspa_fnl_fus_dwei),
	TIZ_INTP(mdns_y_fspa_cur_fus_seg),
	TIZ_INTP(mdns_y_fspa_cur_fus_wei_0),
	TIZ_INTP(mdns_y_fspa_cur_fus_wei_16),
	TIZ_INTP(mdns_y_fspa_cur_fus_wei_32),
	TIZ_INTP(mdns_y_fspa_cur_fus_wei_48),
	TIZ_INTP(mdns_y_fspa_cur_fus_wei_64),
	TIZ_INTP(mdns_y_fspa_cur_fus_wei_80),
	TIZ_INTP(mdns_y_fspa_cur_fus_wei_96),
	TIZ_INTP(mdns_y_fspa_cur_fus_wei_112),
	TIZ_INTP(mdns_y_fspa_cur_fus_wei_128),
	TIZ_INTP_WDR(mdns_y_fspa_cur_fus_wei_144),
	TIZ_INTP_WDR(mdns_y_fspa_cur_fus_wei_160),
	TIZ_INTP_WDR(mdns_y_fspa_cur_fus_wei_176),
	TIZ_INTP_WDR(mdns_y_fspa_cur_fus_wei_192),
	TIZ_INTP_WDR(mdns_y_fspa_cur_fus_wei_208),
	TIZ_INTP_WDR(mdns_y_fspa_cur_fus_wei_224),
	TIZ_INTP_WDR(mdns_y_fspa_cur_fus_wei_240),
	TIZ_INTP(mdns_y_fspa_ref_fus_seg),
	TIZ_INTP(mdns_y_fspa_ref_fus_wei_0),
	TIZ_INTP(mdns_y_fspa_ref_fus_wei_16),
	TIZ_INTP(mdns_y_fspa_ref_fus_wei_32),
	TIZ_INTP(mdns_y_fspa_ref_fus_wei_48),
	TIZ_INTP(mdns_y_fspa_ref_fus_wei_64),
	TIZ_INTP(mdns_y_fspa_ref_fus_wei_80),
	TIZ_INTP(mdns_y_fspa_ref_fus_wei_96),
	TIZ_INTP(mdns_y_fspa_ref_fus_wei_112),
	TIZ_INTP(mdns_y_fspa_ref_fus_wei_128),
	TIZ_INTP_WDR(mdns_y_fspa_ref_fus_wei_144),
	TIZ_INTP_WDR(mdns_y_fspa_ref_fus_wei_160),
	TIZ_INTP_WDR(mdns_y_fspa_ref_fus_wei_176),
	TIZ_INTP_WDR(mdns_y_fspa_ref_fus_wei_192),
	TIZ_INTP_WDR(mdns_y_fspa_ref_fus_wei_208),
	TIZ_INTP_WDR(mdns_y_fspa_ref_fus_wei_224),
	TIZ_INTP_WDR(mdns_y_fspa_ref_fus_wei_240),
	TIZ_INTP(mdns_y_fiir_edge_thres0),
	TIZ_INTP(mdns_y_fiir_edge_thres1),
	TIZ_INTP(mdns_y_fiir_edge_thres2),
	TIZ_INTP(mdns_y_fiir_edge_wei0),
	TIZ_INTP(mdns_y_fiir_edge_wei1),
	TIZ_INTP(mdns_y_fiir_edge_wei2),
	TIZ_INTP(mdns_y_fiir_edge_wei3),
	TIZ_INTP(mdns_y_fiir_fus_seg),
	TIZ_INTP_WDR(mdns_y_fiir_fus_wei0),
	TIZ_INTP_WDR(mdns_y_fiir_fus_wei1),
	TIZ_INTP_WDR(mdns_y_fiir_fus_wei2),
	TIZ_INTP_WDR(mdns_y_fiir_fus_wei3),
	TIZ_INTP_WDR(mdns_y_fiir_fus_wei4),
	TIZ_INTP_WDR(mdns_y_fiir_fus_wei5),
	TIZ_INTP_WDR(mdns_y_fiir_fus_wei6),
	TIZ_INTP_WDR(mdns_y_fiir_fus_wei7),
	TIZ_INTP_WDR(mdns_y_fiir_fus_wei8),
	TIZ_INTP(mdns_y_con_thres),
	TIZ_INTP(mdns_y_con_stren),
	TIZ_INTP(mdns_c_sad_win_opt),
	TIZ_INTP_WDR(mdns_c_sad_ave_thres),
	TIZ_INTP(mdns_c_sad_ave_slope),
	TIZ_INTP(mdns_c_sad_dtb_thres),
	TIZ_INTP_WDR(mdns_c_sad_ass_thres),
	TIZ_INTP(mdns_c_ref_wei_mv),
	TIZ_INTP(mdns_c_ref_wei_fake),
	TIZ_INTP(mdns_c_ref_wei_f_max),
	TIZ_INTP(mdns_c_ref_wei_f_min),
	TIZ_INTP_WDR(mdns_c_ref_wei_b_max),
	TIZ_INTP_WDR(mdns_c_ref_wei_b_min),
	TIZ_INTP(mdns_c_ref_wei_r_max),
	TIZ_INTP(mdns_c_ref_wei_r_min),
	TIZ_INTP(mdns_c_ref_wei_increase),
	TIZ_INTP(mdns_c_edge_thr_adj_seg),
	TIZ_INTP(mdns_c_luma_thr_adj_seg),
	TIZ_INTP(mdns_c_dtb_thr_adj_seg),
	TIZ_INTP(mdns_c_ass_thr_adj_seg),
	TIZ_INTP(mdns_c_corner_thr_adj_value),
	TIZ_INTP(mdns_c_edge_thr_adj_value0),
	TIZ_INTP(mdns_c_edge_thr_adj_value1),
	TIZ_INTP(mdns_c_edge_thr_adj_value2),
	TIZ_INTP(mdns_c_edge_thr_adj_value3),
	TIZ_INTP(mdns_c_edge_thr_adj_value4),
	TIZ_INTP(mdns_c_edge_thr_adj_value5),
	TIZ_INTP(mdns_c_luma_thr_adj_value0),
	TIZ_INTP(mdns_c_luma_thr_adj_value1),
	TIZ_INTP(mdns_c_luma_thr_adj_value2),
	TIZ_INTP(mdns_c_luma_thr_adj_value3),
	TIZ_INTP(mdns_c_luma_thr_adj_value4),
	TIZ_INTP(mdns_c_luma_thr_adj_value5),
	TIZ_INTP(mdns_c_dtb_thr_adj_value0),
	TIZ_INTP(mdns_c_dtb_thr_adj_value1),
	TIZ_INTP(mdns_c_dtb_thr_adj_value2),
	TIZ_INTP(mdns_c_dtb_thr_adj_value3),
	TIZ_INTP(mdns_c_dtb_thr_adj_value4),
	TIZ_INTP(mdns_c_dtb_thr_adj_value5),
	TIZ_INTP(mdns_c_ass_thr_adj_value0),
	TIZ_INTP(mdns_c_ass_thr_adj_value1),
	TIZ_INTP(mdns_c_ass_thr_adj_value2),
	TIZ_INTP(mdns_c_ass_thr_adj_value3),
	TIZ_INTP(mdns_c_ass_thr_adj_value4),
	TIZ_INTP(mdns_c_ass_thr_adj_value5),
	TIZ_INTP(mdns_c_edge_wei_adj_seg),
	TIZ_INTP(mdns_c_luma_wei_adj_seg),
	TIZ_INTP(mdns_c_dtb_wei_adj_seg),
	TIZ_INTP(mdns_c_ass_wei_adj_seg),
	TIZ_INTP(mdns_c_sad_wei_adj_seg),
	TIZ_INTP(mdns_c_corner_wei_adj_value),
	TIZ_INTP(mdns_c_edge_wei_adj_value0),
	TIZ_INTP(mdns_c_edge_wei_adj_value1),
	TIZ_INTP(mdns_c_edge_wei_adj_value2),
	TIZ_INTP(mdns_c_edge_wei_adj_value3),
	TIZ_INTP(mdns_c_edge_wei_adj_value4),
	TIZ_INTP(mdns_c_edge_wei_adj_value5),
	TIZ_INTP(mdns_c_luma_wei_adj_value0),
	TIZ_INTP(mdns_c_luma_wei_adj_value1),
	TIZ_INTP(mdns_c_luma_wei_adj_value2),
	TIZ_INTP(mdns_c_luma_wei_adj_value3),
	TIZ_INTP(mdns_c_luma_wei_adj_value4),
	TIZ_INTP(mdns_c_luma_wei_adj_value5),
	TIZ_INTP(mdns_c_dtb_wei_adj_value0),
	TIZ_INTP(mdns_c_dtb_wei_adj_value1),
	TIZ_INTP(mdns_c_dtb_wei_adj_value2),
	TIZ_INTP(mdns_c_dtb_wei_adj_value3),
	TIZ_INTP(mdns_c_dtb_wei_adj_value4),
	TIZ_INTP(mdns_c_dtb_wei_adj_value5),
	TIZ_INTP(mdns_c_ass_wei_adj_value0),
	TIZ_INTP(mdns_c_ass_wei_adj_value1),
	TIZ_INTP(mdns_c_ass_wei_adj_value2),
	TIZ_INTP(mdns_c_ass_wei_adj_value3),
	TIZ_INTP(mdns_c_ass_wei_adj_value4),
	TIZ_INTP(mdns_c_ass_wei_adj_value5),
	TIZ_INTP(mdns_c_sad_wei_adj_value0),
	TIZ_INTP(mdns_c_sad_wei_adj_value1),
	TIZ_INTP(mdns_c_sad_wei_adj_value2),
	TIZ_INTP(mdns_c_sad_wei_adj_value3),
	TIZ_INTP(mdns_c_sad_wei_adj_value4),
	TIZ_INTP(mdns_c_sad_wei_adj_value5),
	TIZ_INTP(mdns_c_median_smj_thres),
	TIZ_INTP(mdns_c_median_edg_thres),
	TIZ_INTP(mdns_c_median_cur_lmt_op_en),
	TIZ_INTP(mdns_c_median_cur_lmt_wei),
	TIZ_INTP_WDR(mdns_c_median_cur_ss_wei),
	TIZ_INTP_WDR(mdns_c_median_cur_se_wei),
	TIZ_INTP_WDR(mdns_c_median_cur_ms_wei),
	TIZ_INTP_WDR(mdns_c_median_cur_me_wei),
	TIZ_INTP(mdns_c_median_ref_lmt_op_en),
	TIZ_INTP(mdns_c_median_ref_lmt_wei),
	TIZ_INTP_WDR(mdns_c_median_ref_ss_wei),
	TIZ_INTP_WDR(mdns_c_median_ref_se_wei),
	TIZ_INTP_WDR(mdns_c_median_ref_ms_wei),
	TIZ_INTP_WDR(mdns_c_median_ref_me_wei),
	TIZ_INTP(mdns_c_bgm_win_opt),
	TIZ_INTP(mdns_c_bgm_cur_src),
	TIZ_INTP(mdns_c_bgm_ref_src),
	TIZ_INTP(mdns_c_bgm_false_thres),
	TIZ_INTP(mdns_c_bgm_false_step),
	TIZ_INTP(mdns_c_piir_edge_thres0),
	TIZ_INTP(mdns_c_piir_edge_thres1),
	TIZ_INTP(mdns_c_piir_edge_thres2),
	TIZ_INTP(mdns_c_piir_edge_wei0),
	TIZ_INTP(mdns_c_piir_edge_wei1),
	TIZ_INTP(mdns_c_piir_edge_wei2),
	TIZ_INTP(mdns_c_piir_edge_wei3),
	TIZ_INTP_WDR(mdns_c_piir_cur_fs_wei),
	TIZ_INTP_WDR(mdns_c_piir_ref_fs_wei),
	TIZ_INTP(mdns_c_fspa_cur_fus_seg),
	TIZ_INTP(mdns_c_fspa_cur_fus_wei_0),
	TIZ_INTP(mdns_c_fspa_cur_fus_wei_16),
	TIZ_INTP(mdns_c_fspa_cur_fus_wei_32),
	TIZ_INTP(mdns_c_fspa_cur_fus_wei_48),
	TIZ_INTP(mdns_c_fspa_cur_fus_wei_64),
	TIZ_INTP(mdns_c_fspa_cur_fus_wei_80),
	TIZ_INTP(mdns_c_fspa_cur_fus_wei_96),
	TIZ_INTP(mdns_c_fspa_cur_fus_wei_112),
	TIZ_INTP(mdns_c_fspa_cur_fus_wei_128),
	TIZ_INTP_WDR(mdns_c_fspa_cur_fus_wei_144),
	TIZ_INTP_WDR(mdns_c_fspa_cur_fus_wei_160),
	TIZ_INTP_WDR(mdns_c_fspa_cur_fus_wei_176),
	TIZ_INTP_WDR(mdns_c_fspa_cur_fus_wei_192),
	TIZ_INTP_WDR(mdns_c_fspa_cur_fus_wei_208),
	TIZ_INTP_WDR(mdns_c_fspa_cur_fus_wei_224),
	TIZ_INTP_WDR(mdns_c_fspa_cur_fus_wei_240),
	TIZ_INTP(mdns_c_fspa_ref_fus_seg),
	TIZ_INTP(mdns_c_fspa_ref_fus_wei_0),
	TIZ_INTP(mdns_c_fspa_ref_fus_wei_16),
	TIZ_INTP(mdns_c_fspa_ref_fus_wei_32),
	TIZ_INTP(mdns_c_fspa_ref_fus_wei_48),
	TIZ_INTP(mdns_c_fspa_ref_fus_wei_64),
	TIZ_INTP(mdns_c_fspa_ref_fus_wei_80),
	TIZ_INTP(mdns_c_fspa_ref_fus_wei_96),
	TIZ_INTP(mdns_c_fspa_ref_fus_wei_112),
	TIZ_INTP(mdns_c_fspa_ref_fus_wei_128),
	TIZ_INTP_WDR(mdns_c_fspa_ref_fus_wei_144),
	TIZ_INTP_WDR(mdns_c_fspa_ref_fus_wei_160),
	TIZ_INTP_WDR(mdns_c_fspa_ref_fus_wei_176),
	TIZ_INTP_WDR(mdns_c_fspa_ref_fus_wei_192),
	TIZ_INTP_WDR(mdns_c_fspa_ref_fus_wei_208),
	TIZ_INTP_WDR(mdns_c_fspa_ref_fus_wei_224),
	TIZ_INTP_WDR(mdns_c_fspa_ref_fus_wei_240),
	TIZ_INTP(mdns_c_fiir_edge_thres0),
	TIZ_INTP(mdns_c_fiir_edge_thres1),
	TIZ_INTP(mdns_c_fiir_edge_thres2),
	TIZ_INTP(mdns_c_fiir_edge_wei0),
	TIZ_INTP(mdns_c_fiir_edge_wei1),
	TIZ_INTP(mdns_c_fiir_edge_wei2),
	TIZ_INTP(mdns_c_fiir_edge_wei3),
	TIZ_INTP(mdns_c_fiir_fus_seg),
	TIZ_INTP_WDR(mdns_c_fiir_fus_wei0),
	TIZ_INTP_WDR(mdns_c_fiir_fus_wei1),
	TIZ_INTP_WDR(mdns_c_fiir_fus_wei2),
	TIZ_INTP_WDR(mdns_c_fiir_fus_wei3),
	TIZ_INTP_WDR(mdns_c_fiir_fus_wei4),
	TIZ_INTP_WDR(mdns_c_fiir_fus_wei5),
	TIZ_INTP_WDR(mdns_c_fiir_fus_wei6),
	TIZ_INTP_WDR(mdns_c_fiir_fus_wei7),
	TIZ_INTP_WDR(mdns_c_fiir_fus_wei8),
	TIZ_INTP(mdns_c_false_smj_thres),
	TIZ_INTP(mdns_c_false_edg_thres0),
	TIZ_INTP(mdns_c_false_edg_thres1),
	TIZ_INTP(mdns_c_false_edg_thres2),
	TIZ_INTP(mdns_c_false_thres_s0),
	TIZ_INTP(mdns_c_false_thres_s1),
	TIZ_INTP(mdns_c_false_thres_s2),
	TIZ_INTP(mdns_c_false_thres_s3),
	TIZ_INTP(mdns_c_false_step_s0),
	TIZ_INTP(mdns_c_false_step_s1),
	TIZ_INTP(mdns_c_false_step_s2),
	TIZ_INTP(mdns_c_false_step_s3),
	TIZ_INTP(mdns_c_false_thres_m0),
	TIZ_INTP(mdns_c_false_thres_m1),
	TIZ_INTP(mdns_c_false_thres_m2),
	TIZ_INTP(mdns_c_false_thres_m3),
	TIZ_INTP(mdns_c_false_step_m0),
	TIZ_INTP(mdns_c_false_step_m1),
	TIZ_INTP(mdns_c_false_step_m2),
	TIZ_INTP(mdns_c_false_step_m3),
	TIZ_INTP(mdns_c_sat_lmt_thres),
	TIZ_INTP(mdns_c_sat_lmt_stren),
	TIZ_INTP(mdns_c_sat_nml_stren),
};

static const struct tiz_module mdns_module = {
	.offset = offsetof(struct tisp_tparams, cur.mdns_y_filter_en_array),
	.param = mdns_param,
	.param_num = ARRAY_SIZE(mdns_param),
	.intp = mdns_intp,
	.intp_num = ARRAY_SIZE(mdns_intp),
};

int tisp_mdns_top_func_cfg(int enable)
{
	if (enable)
		system_reg_write(MDNS_BASE + 0x10, 1 | mdns_y_sf_cur_en_array << 4 |
				mdns_y_sf_ref_en_array << 8 | mdns_y_filter_en_array << 12 |
				1 << 16 | mdns_uv_sf_cur_en_array << 20 |
				mdns_uv_sf_ref_en_array << 24 | mdns_uv_filter_en_array << 28 |
				mdns_out_adj_mode_y_array << 30 |
				mdns_out_adj_mode_c_array << 31);
	else
		system_reg_write(MDNS_BASE + 0x10, 1 | 1 << 16);	/* no filter at all */
	system_reg_write(MDNS_BASE + 0x14, mdns_y_con_thres_intp |
			mdns_bgm_enable_array << 4 | mdns_ref_wei_byps_array << 8 |
			mdns_sta_group_num_array << 12 | mdns_psn_enable_array << 16 |
			mdns_psn_max_num_array << 20);
	system_reg_write(MDNS_BASE + 0x8, mdns_y_debug_array |
			mdns_uv_debug_array << 5);

	return 0;
}

/* parts and rest of a side that is cut into blocks */
static u32 mdns_blocks(int side, int block)
{
	return side / block + (side % block != 0);
}

/*
 * The motion statistics use four grids of blocks: grid 1 is shifted down by
 * half a block, grid 2 to the right, grid 3 both.
 */
static void mdns_y_sta_grid_cfg(void)
{
	int block = mdns_y_sta_blk_size_intp;
	int half, i;
	int width[4], height[4];

	if (block & 3)
		block = (((u32)block >> 2) + 1) << 2;
	if (block < 16)
		block = 16;
	half = block >> 1;

	for (i = 0; i < 4; i++) {
		width[i] = vin_width - (i & 2 ? half : 0);
		height[i] = vin_height - (i & 1 ? half : 0);
	}

	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_STA_GRID(i) + 0x8,
				(width[i] % block != 0) | (height[i] % block != 0) << 1);
	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_STA_GRID(i) + 0xc, block | block << 8 |
				mdns_blocks(height[i], block) << 16 |
				mdns_blocks(width[i], block) << 24);
	/* grid 0 begins at 0 */
	for (i = 1; i < 4; i++)
		system_reg_write(MDNS_STA_GRID(i),
				(i & 2 ? half : 0) | (i & 1 ? half : 0) << 16);
	for (i = 1; i < 4; i++)
		system_reg_write(MDNS_STA_GRID(i) + 0x4, width[i] | height[i] << 16);
}

int tisp_mdns_y_3d_param_cfg(void)
{
	int i;

	mdns_y_sta_grid_cfg();

	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_BASE + 0x78 + i * 0x18, mdns_sta_inter_en_array |
				mdns_sta_max_num_array << 4 |
				mdns_y_sta_motion_thres_intp << 8);
	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_BASE + 0x7c + i * 0x18, mdns_y_sta_win_opt_intp |
				mdns_y_sta_ave_thres_intp << 4 |
				mdns_y_sta_ass_thres_intp << 16 |
				mdns_y_sta_dtb_thres_intp << 24);
	system_reg_write(MDNS_BASE + 0x144, mdns_y_sad_win_opt_intp |
			mdns_y_sad_ave_thres_intp << 3 |
			mdns_y_sad_ave_slope_intp << 12 |
			mdns_y_sad_ass_thres_intp << 16 |
			mdns_y_sad_dtb_thres_intp << 24);
	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_BASE + 0x148 + i * 0x10,
				mdns_y_ref_wei_sta_array[0] |
				mdns_y_ref_wei_sta_array[1] << 8 |
				mdns_y_ref_wei_sta_array[2] << 16 |
				mdns_y_ref_wei_sta_array[3] << 24);
	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_BASE + 0x14c + i * 0x10,
				mdns_y_ref_wei_sta_array[4] |
				mdns_y_ref_wei_sta_array[5] << 8 |
				mdns_y_ref_wei_sta_array[6] << 16 |
				mdns_y_ref_wei_sta_array[7] << 24);
	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_BASE + 0x150 + i * 0x10,
				mdns_y_ref_wei_sta_array[8] |
				mdns_y_ref_wei_sta_array[9] << 8 |
				mdns_y_ref_wei_sta_array[10] << 16 |
				mdns_y_ref_wei_sta_array[11] << 24);
	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_BASE + 0x154 + i * 0x10,
				mdns_y_ref_wei_sta_array[12] |
				mdns_y_ref_wei_sta_array[13] << 8 |
				mdns_y_ref_wei_sta_array[14] << 16 |
				mdns_y_ref_wei_sta_array[15] << 24);
	for (i = 0; i < 4; i++)
		system_reg_write(MDNS_BASE + 0x188 + i * 4,
				mdns_y_ref_wei_psn_array[4 * i] |
				mdns_y_ref_wei_psn_array[4 * i + 1] << 8 |
				mdns_y_ref_wei_psn_array[4 * i + 2] << 16 |
				mdns_y_ref_wei_psn_array[4 * i + 3] << 24);
	system_reg_write(MDNS_BASE + 0x198, mdns_y_ref_wei_psn_fs_opt_intp |
			mdns_y_ref_wei_sta_fs_opt_intp << 4 |
			mdns_y_ref_wei_fake_intp << 8 | mdns_y_ref_wei_mv_intp << 16);
	system_reg_write(MDNS_BASE + 0x19c, mdns_y_ref_wei_f_max_intp |
			mdns_y_ref_wei_f_min_intp << 8 |
			mdns_y_ref_wei_b_max_intp << 16 |
			mdns_y_ref_wei_b_min_intp << 24);
	system_reg_write(MDNS_BASE + 0x1a0, mdns_y_ref_wei_r_max_intp |
			mdns_y_ref_wei_r_min_intp << 8 |
			mdns_y_ref_wei_increase_intp << 16);
	system_reg_write(MDNS_BASE + 0xc8, mdns_y_hist_sad_en_intp |
			mdns_y_hist_sta_en_intp << 1 | mdns_y_hist_sta_en_intp << 2 |
			mdns_y_hist_sta_en_intp << 3 | mdns_y_hist_sta_en_intp << 4);
	system_reg_write(MDNS_BASE + 0xd4, mdns_y_hist_thres0_intp |
			mdns_y_hist_thres1_intp << 16);
	system_reg_write(MDNS_BASE + 0xd8, mdns_y_hist_thres2_intp |
			mdns_y_hist_thres3_intp << 16);
	system_reg_write(MDNS_BASE + 0xcc, mdns_y_hist_cmp_thres0_intp |
			mdns_y_hist_cmp_thres1_intp << 16);
	system_reg_write(MDNS_BASE + 0xd0, mdns_y_hist_cmp_thres2_intp |
			mdns_y_hist_cmp_thres3_intp << 16);
	system_reg_write(MDNS_BASE + 0xe0, mdns_y_corner_length_t_intp |
			mdns_y_corner_length_b_intp << 8 |
			mdns_y_corner_length_l_intp << 16 |
			mdns_y_corner_length_r_intp << 24);
	system_reg_write(MDNS_BASE + 0xe4, mdns_y_corner_wei_adj_value_intp |
			mdns_y_corner_thr_adj_value_intp << 8);
	system_reg_write(MDNS_BASE + 0xe8, mdns_y_edge_win_opt_intp |
			mdns_y_edge_div_opt_intp << 2 | mdns_y_edge_type_opt_intp << 4 |
			mdns_y_edge_wei_adj_seg_intp << 8 |
			mdns_y_edge_thr_adj_seg_intp << 10);
	system_reg_write(MDNS_BASE + 0xec, mdns_y_edge_wei_adj_value0_intp |
			mdns_y_edge_wei_adj_value1_intp << 8 |
			mdns_y_edge_wei_adj_value2_intp << 16 |
			mdns_y_edge_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0xf0, mdns_y_edge_wei_adj_value4_intp |
			mdns_y_edge_wei_adj_value5_intp << 8 |
			mdns_y_edge_wei_adj_value5_intp << 16 |
			mdns_y_edge_wei_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0xf4, mdns_y_edge_thr_adj_value0_intp |
			mdns_y_edge_thr_adj_value1_intp << 8 |
			mdns_y_edge_thr_adj_value2_intp << 16 |
			mdns_y_edge_thr_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0xf8, mdns_y_edge_thr_adj_value4_intp |
			mdns_y_edge_thr_adj_value5_intp << 8 |
			mdns_y_edge_thr_adj_value5_intp << 16 |
			mdns_y_edge_thr_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0xfc, mdns_y_luma_win_opt_intp |
			mdns_y_luma_wei_adj_seg_intp << 8 |
			mdns_y_luma_thr_adj_seg_intp << 10);
	system_reg_write(MDNS_BASE + 0x100, mdns_y_luma_wei_adj_value0_intp |
			mdns_y_luma_wei_adj_value1_intp << 8 |
			mdns_y_luma_wei_adj_value2_intp << 16 |
			mdns_y_luma_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x104, mdns_y_luma_wei_adj_value4_intp |
			mdns_y_luma_wei_adj_value5_intp << 8 |
			mdns_y_luma_wei_adj_value5_intp << 16 |
			mdns_y_luma_wei_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x108, mdns_y_luma_thr_adj_value0_intp |
			mdns_y_luma_thr_adj_value1_intp << 8 |
			mdns_y_luma_thr_adj_value2_intp << 16 |
			mdns_y_luma_thr_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x10c, mdns_y_luma_thr_adj_value4_intp |
			mdns_y_luma_thr_adj_value5_intp << 8 |
			mdns_y_luma_thr_adj_value5_intp << 16 |
			mdns_y_luma_thr_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x110, mdns_y_dtb_squ_div_opt_intp |
			mdns_y_dtb_div_opt_intp << 2 | mdns_y_dtb_squ_en_intp << 4 |
			mdns_y_dtb_wei_adj_seg_intp << 8 |
			mdns_y_dtb_thr_adj_seg_intp << 10);
	system_reg_write(MDNS_BASE + 0x114, mdns_y_dtb_wei_adj_value0_intp |
			mdns_y_dtb_wei_adj_value1_intp << 8 |
			mdns_y_dtb_wei_adj_value2_intp << 16 |
			mdns_y_dtb_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x118, mdns_y_dtb_wei_adj_value4_intp |
			mdns_y_dtb_wei_adj_value5_intp << 8 |
			mdns_y_dtb_wei_adj_value5_intp << 16 |
			mdns_y_dtb_wei_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x11c, mdns_y_dtb_thr_adj_value0_intp |
			mdns_y_dtb_thr_adj_value1_intp << 8 |
			mdns_y_dtb_thr_adj_value2_intp << 16 |
			mdns_y_dtb_thr_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x120, mdns_y_dtb_thr_adj_value4_intp |
			mdns_y_dtb_thr_adj_value5_intp << 8 |
			mdns_y_dtb_thr_adj_value5_intp << 16 |
			mdns_y_dtb_thr_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x124, mdns_y_ass_div_opt_intp |
			mdns_y_ass_win_opt_intp << 4 |
			mdns_y_ass_wei_adj_seg_intp << 8 |
			mdns_y_ass_thr_adj_seg_intp << 10);
	system_reg_write(MDNS_BASE + 0x128, mdns_y_ass_wei_adj_value0_intp |
			mdns_y_ass_wei_adj_value1_intp << 8 |
			mdns_y_ass_wei_adj_value2_intp << 16 |
			mdns_y_ass_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x12c, mdns_y_ass_wei_adj_value4_intp |
			mdns_y_ass_wei_adj_value5_intp << 8 |
			mdns_y_ass_wei_adj_value5_intp << 16 |
			mdns_y_ass_wei_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x130, mdns_y_ass_thr_adj_value0_intp |
			mdns_y_ass_thr_adj_value1_intp << 8 |
			mdns_y_ass_thr_adj_value2_intp << 16 |
			mdns_y_ass_thr_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x134, mdns_y_ass_thr_adj_value4_intp |
			mdns_y_ass_thr_adj_value5_intp << 8 |
			mdns_y_ass_thr_adj_value5_intp << 16 |
			mdns_y_ass_thr_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x138, mdns_y_sad_wei_adj_seg_intp);
	system_reg_write(MDNS_BASE + 0x13c, mdns_y_sad_wei_adj_value0_intp |
			mdns_y_sad_wei_adj_value1_intp << 8 |
			mdns_y_sad_wei_adj_value2_intp << 16 |
			mdns_y_sad_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x140, mdns_y_sad_wei_adj_value4_intp |
			mdns_y_sad_wei_adj_value5_intp << 8 |
			mdns_y_sad_wei_adj_value5_intp << 16 |
			mdns_y_sad_wei_adj_value5_intp << 24);

	return 0;
}

int tisp_mdns_y_2d_param_cfg(void)
{
	system_reg_write(MDNS_BASE + 0x1a4, mdns_y_pspa_cur_bi_thres_intp |
			mdns_y_pspa_cur_bi_wei_seg_intp << 8 |
			mdns_y_pspa_cur_lmt_op_en_intp << 10);
	system_reg_write(MDNS_BASE + 0x1a8, mdns_y_pspa_cur_bi_wei0_intp |
			mdns_y_pspa_cur_bi_wei0_intp << 4 |
			mdns_y_pspa_cur_bi_wei0_intp << 8 |
			mdns_y_pspa_cur_bi_wei0_intp << 12 |
			mdns_y_pspa_cur_bi_wei0_intp << 16 |
			mdns_y_pspa_cur_bi_wei0_intp << 20);
	system_reg_write(MDNS_BASE + 0x1ac, mdns_y_pspa_ref_bi_thres_intp |
			mdns_y_pspa_ref_bi_wei_seg_intp << 8 |
			mdns_y_pspa_ref_lmt_op_en_intp << 10);
	system_reg_write(MDNS_BASE + 0x1b0, mdns_y_pspa_ref_bi_wei0_intp |
			mdns_y_pspa_ref_bi_wei0_intp << 4 |
			mdns_y_pspa_ref_bi_wei0_intp << 8 |
			mdns_y_pspa_ref_bi_wei0_intp << 12 |
			mdns_y_pspa_ref_bi_wei0_intp << 16 |
			mdns_y_pspa_ref_bi_wei0_intp << 20);
	system_reg_write(MDNS_BASE + 0x1b4, mdns_y_pspa_cur_median_win_opt_intp |
			mdns_y_pspa_ref_median_win_opt_intp << 1 |
			mdns_y_fspa_cur_fus_seg_intp << 4 |
			mdns_y_fspa_ref_fus_seg_intp << 8 |
			mdns_y_pspa_fnl_fus_thres_intp << 16 |
			mdns_y_pspa_fnl_fus_dwei_intp << 24 |
			mdns_y_pspa_fnl_fus_swei_intp << 28);
	system_reg_write(MDNS_BASE + 0x1b8, mdns_y_fspa_cur_fus_wei_0_intp |
			mdns_y_fspa_cur_fus_wei_0_intp << 8 |
			mdns_y_fspa_cur_fus_wei_0_intp << 16 |
			mdns_y_fspa_cur_fus_wei_0_intp << 24);
	system_reg_write(MDNS_BASE + 0x1bc, mdns_y_fspa_cur_fus_wei_0_intp |
			mdns_y_fspa_cur_fus_wei_0_intp << 8 |
			mdns_y_fspa_cur_fus_wei_0_intp << 16 |
			mdns_y_fspa_cur_fus_wei_0_intp << 24);
	system_reg_write(MDNS_BASE + 0x1c0, mdns_y_fspa_cur_fus_wei_0_intp |
			mdns_y_fspa_cur_fus_wei_0_intp << 8 |
			mdns_y_fspa_cur_fus_wei_0_intp << 16 |
			mdns_y_fspa_cur_fus_wei_144_intp << 24);
	system_reg_write(MDNS_BASE + 0x1c4, mdns_y_fspa_cur_fus_wei_160_intp |
			mdns_y_fspa_cur_fus_wei_176_intp << 8 |
			mdns_y_fspa_cur_fus_wei_192_intp << 16 |
			mdns_y_fspa_cur_fus_wei_208_intp << 24);
	system_reg_write(MDNS_BASE + 0x1c8, mdns_y_fspa_ref_fus_wei_0_intp |
			mdns_y_fspa_ref_fus_wei_0_intp << 8 |
			mdns_y_fspa_ref_fus_wei_0_intp << 16 |
			mdns_y_fspa_ref_fus_wei_0_intp << 24);
	system_reg_write(MDNS_BASE + 0x1cc, mdns_y_fspa_ref_fus_wei_0_intp |
			mdns_y_fspa_ref_fus_wei_0_intp << 8 |
			mdns_y_fspa_ref_fus_wei_0_intp << 16 |
			mdns_y_fspa_ref_fus_wei_0_intp << 24);
	system_reg_write(MDNS_BASE + 0x1d0, mdns_y_fspa_ref_fus_wei_0_intp |
			mdns_y_fspa_ref_fus_wei_0_intp << 8 |
			mdns_y_fspa_ref_fus_wei_0_intp << 16 |
			mdns_y_fspa_ref_fus_wei_144_intp << 24);
	system_reg_write(MDNS_BASE + 0x1d4, mdns_y_fspa_ref_fus_wei_160_intp |
			mdns_y_fspa_ref_fus_wei_176_intp << 8 |
			mdns_y_fspa_ref_fus_wei_192_intp << 16 |
			mdns_y_fspa_ref_fus_wei_208_intp << 24);
	system_reg_write(MDNS_BASE + 0x1d8, mdns_y_piir_edge_thres0_intp |
			mdns_y_piir_edge_thres1_intp << 8 |
			mdns_y_piir_edge_thres2_intp << 16);
	system_reg_write(MDNS_BASE + 0x1dc, mdns_y_piir_edge_wei0_intp |
			mdns_y_piir_edge_wei1_intp << 8 |
			mdns_y_piir_edge_wei2_intp << 16 |
			mdns_y_piir_edge_wei3_intp << 24);
	system_reg_write(MDNS_BASE + 0x1e0, mdns_y_piir_cur_fs_wei_intp |
			mdns_y_piir_ref_fs_wei_intp << 8);
	system_reg_write(MDNS_BASE + 0x1e4, mdns_y_piir_edge_thres0_intp |
			mdns_y_piir_edge_thres1_intp << 8 |
			mdns_y_piir_edge_thres2_intp << 16);
	system_reg_write(MDNS_BASE + 0x1e8, mdns_y_piir_edge_wei0_intp |
			mdns_y_piir_edge_wei1_intp << 8 |
			mdns_y_piir_edge_wei2_intp << 16 |
			mdns_y_piir_edge_wei3_intp << 24);
	system_reg_write(MDNS_BASE + 0x1ec, mdns_y_fiir_fus_seg_intp);
	system_reg_write(MDNS_BASE + 0x1f0, mdns_y_fiir_fus_wei0_intp |
			mdns_y_fiir_fus_wei0_intp << 8 |
			mdns_y_fiir_fus_wei0_intp << 16 |
			mdns_y_fiir_fus_wei0_intp << 24);
	system_reg_write(MDNS_BASE + 0x1f4, mdns_y_fiir_fus_wei0_intp |
			mdns_y_fiir_fus_wei0_intp << 8 |
			mdns_y_fiir_fus_wei0_intp << 16 |
			mdns_y_fiir_fus_wei0_intp << 24);
	system_reg_write(MDNS_BASE + 0x1f8, mdns_y_fiir_fus_wei1_intp |
			mdns_y_fiir_fus_wei2_intp << 8 |
			mdns_y_fiir_fus_wei3_intp << 16 |
			mdns_y_fiir_fus_wei4_intp << 24);
	system_reg_write(MDNS_BASE + 0x1fc, mdns_y_fiir_fus_wei5_intp |
			mdns_y_fiir_fus_wei6_intp << 8 |
			mdns_y_fiir_fus_wei7_intp << 16 |
			mdns_y_fiir_fus_wei8_intp << 24);
	system_reg_write(MDNS_BASE + 0x200, mdns_y_con_stren_intp << 8);

	return 0;
}

int tisp_mdns_c_3d_param_cfg(void)
{
	system_reg_write(MDNS_BASE + 0x264, mdns_c_sad_win_opt_intp |
			mdns_c_sad_ave_thres_intp << 3 |
			mdns_c_sad_ave_slope_intp << 12 |
			mdns_c_sad_ass_thres_intp << 16 |
			mdns_c_sad_dtb_thres_intp << 24);
	system_reg_write(MDNS_BASE + 0x268, mdns_c_ref_wei_fake_intp << 8 |
			mdns_c_ref_wei_mv_intp << 16);
	system_reg_write(MDNS_BASE + 0x26c, mdns_c_ref_wei_f_max_intp |
			mdns_c_ref_wei_f_min_intp << 8 |
			mdns_c_ref_wei_b_max_intp << 16 |
			mdns_c_ref_wei_b_min_intp << 24);
	system_reg_write(MDNS_BASE + 0x270, mdns_c_ref_wei_r_max_intp |
			mdns_c_ref_wei_r_min_intp << 8 |
			mdns_c_ref_wei_increase_intp << 16);
	system_reg_write(MDNS_BASE + 0x204, mdns_c_corner_wei_adj_value_intp |
			mdns_c_corner_thr_adj_value_intp << 8);
	system_reg_write(MDNS_BASE + 0x208, mdns_c_edge_wei_adj_seg_intp << 8 |
			mdns_c_edge_thr_adj_seg_intp << 10);
	system_reg_write(MDNS_BASE + 0x20c, mdns_c_edge_wei_adj_value0_intp |
			mdns_c_edge_wei_adj_value1_intp << 8 |
			mdns_c_edge_wei_adj_value2_intp << 16 |
			mdns_c_edge_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x210, mdns_c_edge_wei_adj_value4_intp |
			mdns_c_edge_wei_adj_value5_intp << 8 |
			mdns_c_edge_wei_adj_value5_intp << 16 |
			mdns_c_edge_wei_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x214, mdns_c_edge_thr_adj_value0_intp |
			mdns_c_edge_thr_adj_value1_intp << 8 |
			mdns_c_edge_thr_adj_value2_intp << 16 |
			mdns_c_edge_thr_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x218, mdns_c_edge_thr_adj_value4_intp |
			mdns_c_edge_thr_adj_value5_intp << 8 |
			mdns_c_edge_thr_adj_value5_intp << 16 |
			mdns_c_edge_thr_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x21c, mdns_c_luma_wei_adj_seg_intp << 8 |
			mdns_c_luma_thr_adj_seg_intp << 10);
	system_reg_write(MDNS_BASE + 0x220, mdns_c_luma_wei_adj_value0_intp |
			mdns_c_luma_wei_adj_value1_intp << 8 |
			mdns_c_luma_wei_adj_value2_intp << 16 |
			mdns_c_luma_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x224, mdns_c_luma_wei_adj_value4_intp |
			mdns_c_luma_wei_adj_value5_intp << 8 |
			mdns_c_luma_wei_adj_value5_intp << 16 |
			mdns_c_luma_wei_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x228, mdns_c_luma_thr_adj_value0_intp |
			mdns_c_luma_thr_adj_value1_intp << 8 |
			mdns_c_luma_thr_adj_value2_intp << 16 |
			mdns_c_luma_thr_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x22c, mdns_c_luma_thr_adj_value4_intp |
			mdns_c_luma_thr_adj_value5_intp << 8 |
			mdns_c_luma_thr_adj_value5_intp << 16 |
			mdns_c_luma_thr_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x230, mdns_c_dtb_wei_adj_seg_intp << 8 |
			mdns_c_dtb_thr_adj_seg_intp << 10);
	system_reg_write(MDNS_BASE + 0x234, mdns_c_dtb_wei_adj_value0_intp |
			mdns_c_dtb_wei_adj_value1_intp << 8 |
			mdns_c_dtb_wei_adj_value2_intp << 16 |
			mdns_c_dtb_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x238, mdns_c_dtb_wei_adj_value4_intp |
			mdns_c_dtb_wei_adj_value5_intp << 8 |
			mdns_c_dtb_wei_adj_value5_intp << 16 |
			mdns_c_dtb_wei_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x23c, mdns_c_dtb_thr_adj_value0_intp |
			mdns_c_dtb_thr_adj_value1_intp << 8 |
			mdns_c_dtb_thr_adj_value2_intp << 16 |
			mdns_c_dtb_thr_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x240, mdns_c_dtb_thr_adj_value4_intp |
			mdns_c_dtb_thr_adj_value5_intp << 8 |
			mdns_c_dtb_thr_adj_value5_intp << 16 |
			mdns_c_dtb_thr_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x244, mdns_c_ass_wei_adj_seg_intp << 8 |
			mdns_c_ass_thr_adj_seg_intp << 10);
	system_reg_write(MDNS_BASE + 0x248, mdns_c_ass_wei_adj_value0_intp |
			mdns_c_ass_wei_adj_value1_intp << 8 |
			mdns_c_ass_wei_adj_value2_intp << 16 |
			mdns_c_ass_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x24c, mdns_c_ass_wei_adj_value4_intp |
			mdns_c_ass_wei_adj_value5_intp << 8 |
			mdns_c_ass_wei_adj_value5_intp << 16 |
			mdns_c_ass_wei_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x250, mdns_c_ass_thr_adj_value0_intp |
			mdns_c_ass_thr_adj_value1_intp << 8 |
			mdns_c_ass_thr_adj_value2_intp << 16 |
			mdns_c_ass_thr_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x254, mdns_c_ass_thr_adj_value4_intp |
			mdns_c_ass_thr_adj_value5_intp << 8 |
			mdns_c_ass_thr_adj_value5_intp << 16 |
			mdns_c_ass_thr_adj_value5_intp << 24);
	system_reg_write(MDNS_BASE + 0x258, mdns_c_sad_wei_adj_seg_intp);
	system_reg_write(MDNS_BASE + 0x25c, mdns_c_sad_wei_adj_value0_intp |
			mdns_c_sad_wei_adj_value1_intp << 8 |
			mdns_c_sad_wei_adj_value2_intp << 16 |
			mdns_c_sad_wei_adj_value3_intp << 24);
	system_reg_write(MDNS_BASE + 0x260, mdns_c_sad_wei_adj_value4_intp |
			mdns_c_sad_wei_adj_value5_intp << 8 |
			mdns_c_sad_wei_adj_value5_intp << 16 |
			mdns_c_sad_wei_adj_value5_intp << 24);

	return 0;
}

int tisp_mdns_c_2d_param_cfg(void)
{
	/* the chroma plane: a multiple of 16 in the middle, the rest is left out */
	int width = vin_width / 2, height = vin_height / 2;
	int left = width % 16 / 2, top = height % 16 / 2;

	system_reg_write(MDNS_BASE + 0x274, mdns_c_median_smj_thres_intp |
			mdns_c_median_edg_thres_intp << 8 |
			mdns_c_median_cur_lmt_op_en_intp << 16 |
			mdns_c_median_cur_lmt_wei_intp << 17 |
			mdns_c_median_ref_lmt_op_en_intp << 24 |
			mdns_c_median_ref_lmt_wei_intp << 25);
	system_reg_write(MDNS_BASE + 0x278, mdns_c_median_cur_ss_wei_intp |
			mdns_c_median_cur_se_wei_intp << 4 |
			mdns_c_median_cur_ms_wei_intp << 8 |
			mdns_c_median_cur_me_wei_intp << 12);
	system_reg_write(MDNS_BASE + 0x27c, mdns_c_median_ref_ss_wei_intp |
			mdns_c_median_ref_se_wei_intp << 4 |
			mdns_c_median_ref_ms_wei_intp << 8 |
			mdns_c_median_ref_me_wei_intp << 12);
	system_reg_write(MDNS_BASE + 0x280, mdns_bgm_inter_en_array |
			mdns_c_bgm_cur_src_intp << 4 | mdns_c_bgm_ref_src_intp << 6 |
			mdns_c_bgm_false_thres_intp << 8 |
			mdns_c_bgm_false_step_intp << 16 |
			mdns_c_bgm_win_opt_intp << 20);
	system_reg_write(MDNS_BASE + 0x284, left | top << 16);
	system_reg_write(MDNS_BASE + 0x288, (width - 2 * left) | (height - 2 * top) << 16);
	system_reg_write(MDNS_BASE + 0x28c, mdns_c_fspa_cur_fus_seg_intp << 4 |
			mdns_c_fspa_ref_fus_seg_intp << 8);
	system_reg_write(MDNS_BASE + 0x290, mdns_c_fspa_cur_fus_wei_0_intp |
			mdns_c_fspa_cur_fus_wei_0_intp << 8 |
			mdns_c_fspa_cur_fus_wei_0_intp << 16 |
			mdns_c_fspa_cur_fus_wei_0_intp << 24);
	system_reg_write(MDNS_BASE + 0x294, mdns_c_fspa_cur_fus_wei_0_intp |
			mdns_c_fspa_cur_fus_wei_0_intp << 8 |
			mdns_c_fspa_cur_fus_wei_0_intp << 16 |
			mdns_c_fspa_cur_fus_wei_0_intp << 24);
	system_reg_write(MDNS_BASE + 0x298, mdns_c_fspa_cur_fus_wei_0_intp |
			mdns_c_fspa_cur_fus_wei_0_intp << 8 |
			mdns_c_fspa_cur_fus_wei_0_intp << 16 |
			mdns_c_fspa_cur_fus_wei_144_intp << 24);
	system_reg_write(MDNS_BASE + 0x29c, mdns_c_fspa_cur_fus_wei_160_intp |
			mdns_c_fspa_cur_fus_wei_176_intp << 8 |
			mdns_c_fspa_cur_fus_wei_192_intp << 16 |
			mdns_c_fspa_cur_fus_wei_208_intp << 24);
	system_reg_write(MDNS_BASE + 0x2a0, mdns_c_fspa_ref_fus_wei_0_intp |
			mdns_c_fspa_ref_fus_wei_0_intp << 8 |
			mdns_c_fspa_ref_fus_wei_0_intp << 16 |
			mdns_c_fspa_ref_fus_wei_0_intp << 24);
	system_reg_write(MDNS_BASE + 0x2a4, mdns_c_fspa_ref_fus_wei_0_intp |
			mdns_c_fspa_ref_fus_wei_0_intp << 8 |
			mdns_c_fspa_ref_fus_wei_0_intp << 16 |
			mdns_c_fspa_ref_fus_wei_0_intp << 24);
	system_reg_write(MDNS_BASE + 0x2a8, mdns_c_fspa_ref_fus_wei_0_intp |
			mdns_c_fspa_ref_fus_wei_0_intp << 8 |
			mdns_c_fspa_ref_fus_wei_0_intp << 16 |
			mdns_c_fspa_ref_fus_wei_144_intp << 24);
	system_reg_write(MDNS_BASE + 0x2ac, mdns_c_fspa_ref_fus_wei_160_intp |
			mdns_c_fspa_ref_fus_wei_176_intp << 8 |
			mdns_c_fspa_ref_fus_wei_192_intp << 16 |
			mdns_c_fspa_ref_fus_wei_208_intp << 24);
	system_reg_write(MDNS_BASE + 0x2b0, mdns_c_piir_edge_thres0_intp |
			mdns_c_piir_edge_thres1_intp << 8 |
			mdns_c_piir_edge_thres2_intp << 16);
	system_reg_write(MDNS_BASE + 0x2b4, mdns_c_piir_edge_wei0_intp |
			mdns_c_piir_edge_wei1_intp << 8 |
			mdns_c_piir_edge_wei2_intp << 16 |
			mdns_c_piir_edge_wei3_intp << 24);
	system_reg_write(MDNS_BASE + 0x2b8, mdns_c_piir_cur_fs_wei_intp |
			mdns_c_piir_ref_fs_wei_intp << 8);
	system_reg_write(MDNS_BASE + 0x2bc, mdns_c_piir_edge_thres0_intp |
			mdns_c_piir_edge_thres1_intp << 8 |
			mdns_c_piir_edge_thres2_intp << 16);
	system_reg_write(MDNS_BASE + 0x2c0, mdns_c_piir_edge_wei0_intp |
			mdns_c_piir_edge_wei1_intp << 8 |
			mdns_c_piir_edge_wei2_intp << 16 |
			mdns_c_piir_edge_wei3_intp << 24);
	system_reg_write(MDNS_BASE + 0x2c4, mdns_c_fiir_fus_seg_intp);
	system_reg_write(MDNS_BASE + 0x2c8, mdns_c_fiir_fus_wei0_intp |
			mdns_c_fiir_fus_wei0_intp << 8 |
			mdns_c_fiir_fus_wei0_intp << 16 |
			mdns_c_fiir_fus_wei0_intp << 24);
	system_reg_write(MDNS_BASE + 0x2cc, mdns_c_fiir_fus_wei0_intp |
			mdns_c_fiir_fus_wei0_intp << 8 |
			mdns_c_fiir_fus_wei0_intp << 16 |
			mdns_c_fiir_fus_wei0_intp << 24);
	system_reg_write(MDNS_BASE + 0x2d0, mdns_c_fiir_fus_wei1_intp |
			mdns_c_fiir_fus_wei2_intp << 8 |
			mdns_c_fiir_fus_wei3_intp << 16 |
			mdns_c_fiir_fus_wei4_intp << 24);
	system_reg_write(MDNS_BASE + 0x2d4, mdns_c_fiir_fus_wei5_intp |
			mdns_c_fiir_fus_wei6_intp << 8 |
			mdns_c_fiir_fus_wei7_intp << 16 |
			mdns_c_fiir_fus_wei8_intp << 24);
	system_reg_write(MDNS_BASE + 0x2d8, mdns_c_false_smj_thres_intp |
			mdns_c_false_edg_thres0_intp << 8 |
			mdns_c_false_edg_thres1_intp << 16 |
			mdns_c_false_edg_thres2_intp << 24);
	system_reg_write(MDNS_BASE + 0x2dc, mdns_c_false_thres_s0_intp |
			mdns_c_false_step_s0_intp << 8 |
			mdns_c_false_thres_s0_intp << 16 |
			mdns_c_false_step_s0_intp << 24);
	system_reg_write(MDNS_BASE + 0x2e0, mdns_c_false_thres_s0_intp |
			mdns_c_false_step_s0_intp << 8 |
			mdns_c_false_thres_s0_intp << 16 |
			mdns_c_false_step_s0_intp << 24);
	system_reg_write(MDNS_BASE + 0x2e4, mdns_c_false_thres_m0_intp |
			mdns_c_false_step_m0_intp << 8 |
			mdns_c_false_thres_m0_intp << 16 |
			mdns_c_false_step_m0_intp << 24);
	system_reg_write(MDNS_BASE + 0x2e8, mdns_c_false_thres_m0_intp |
			mdns_c_false_step_m0_intp << 8 |
			mdns_c_false_thres_m0_intp << 16 |
			mdns_c_false_step_m0_intp << 24);
	system_reg_write(MDNS_BASE + 0x2ec, mdns_c_sat_nml_stren_intp |
			mdns_c_sat_lmt_thres_intp << 8 |
			mdns_c_sat_lmt_stren_intp << 16);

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
	system_reg_write(MDNS_CTRL, MDNS_CTRL_HOLD);
	tisp_mdns_y_3d_param_cfg();
	tisp_mdns_y_2d_param_cfg();
	tisp_mdns_c_3d_param_cfg();
	tisp_mdns_c_2d_param_cfg();

	return 0;
}

int tisp_mdns_all_reg_refresh(u32 gain)
{
	tisp_mdns_intp_reg_refresh(gain);
	tisp_mdns_top_func_cfg(1);

	return 0;
}

int tisp_mdns_top_func_refresh(void)
{
	system_reg_write(MDNS_TOP_UPDATE, 1 | 1 << 5);

	return 0;
}

int tisp_mdns_reg_trigger(void)
{
	system_reg_write(MDNS_CTRL, MDNS_CTRL_LOAD);

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_mdns_par_refresh(u32 gain, u32 step, int width, int height)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_mdns_all_reg_refresh(gain);
		tisp_mdns_top_func_refresh();
		tisp_mdns_reg_trigger();
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_mdns_intp_reg_refresh(gain);
		tisp_mdns_reg_trigger();
	}

	return 0;
}

int tisp_mdns_refresh(u32 gain)
{
	tisp_mdns_par_refresh(gain, 256, vin_width, vin_height);

	return 0;
}

int tisp_mdns_bypass(int bypass)
{
	tisp_mdns_top_func_cfg(!bypass);
	tisp_mdns_top_func_refresh();
	tisp_mdns_reg_trigger();

	return 0;
}

/* strength of the filter, 128 is the tuned one */
int tisp_s_mdns_ratio(u32 ratio)
{
	mdns_ratio = ratio;
	tiz_apply_ratio(&mdns_module, ratio, 0);

	tisp_mdns_all_reg_refresh(gain_old);

	return tisp_mdns_reg_trigger();
}

/* the WDR tables of this filter are loaded, but never used */
void tisp_mdns_wdr_en(int en)
{
}

int tiziano_mdns_params_refresh(void)
{
	tiz_param_load(&mdns_module, TIZ_LOAD_ALL);
	if (mdns_ratio != TIZ_RATIO_UNITY)
		tisp_s_mdns_ratio(mdns_ratio);

	return 0;
}

int tiziano_mdns_dn_params_refresh(void)
{
	gain_old += TIZ_GAIN_STEP;
	tiziano_mdns_params_refresh();
	tisp_mdns_all_reg_refresh(gain_old);
	tisp_mdns_top_func_refresh();
	tisp_mdns_reg_trigger();

	return 0;
}

int tiziano_mdns_init(int width, int height)
{
	vin_width = width;
	vin_height = height;
	tiz_select_wdr(&mdns_module, 0);
	gain_old = TIZ_GAIN_NONE;
	tiziano_mdns_params_refresh();
	tisp_mdns_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, vin_width, vin_height);
	tisp_mdns_bypass(0);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_mdns_param_array_get(int dev, void *buf, int *size)
{
	return tiz_param_get(&mdns_module, buf, size);
}

int tisp_mdns_param_array_set(int dev, void *buf)
{
	/* the parameters come in groups; the last one of each applies the group */
	static u32 * const group_end[] = {
		&mdns_ref_wei_byps_array, mdns_y_ref_wei_b_min_wdr_array,
		mdns_y_fiir_fus_wei8_wdr_array, mdns_c_ref_wei_b_min_wdr_array,
		mdns_c_sat_nml_stren_array,
	};
	const void *src = buf;
	int i, group = 0;

	for (i = 0; i < ARRAY_SIZE(mdns_param); i++) {
		src = tiz_param_set_range(&mdns_module, i, i + 1, src);
		if (mdns_param[i].data != group_end[group])
			continue;
		tisp_mdns_all_reg_refresh(gain_old);
		if (group == 0)
			tisp_mdns_top_func_refresh();
		tisp_mdns_reg_trigger();
		group++;
	}

	return 0;
}

/* sizes in the buffer of the reference picture and of what is kept with it */
struct mdns_buf_layout {
	u32 y_stride;
	u32 frame_size;		/* luma and chroma */
	u32 sta_stride;		/* the statistics, up to four banks */
	u32 sta_size;		/* of one bank */
	u32 ref_stride;		/* the second picture, half as wide */
	u32 ref_size;
	u32 ref_sta_stride;	/* its statistics */
	u32 ref_sta_size;
};

/* bytes to a multiple of the bus's 8 */
static u32 mdns_stride(u32 bytes)
{
	return (bytes + 7) >> 3 << 3;
}

static void mdns_buf_layout(struct mdns_buf_layout *l, u32 width, u32 height)
{
	l->y_stride = mdns_stride(width);
	l->frame_size = l->y_stride * height;
	l->frame_size += l->frame_size >> 1;
	l->sta_stride = mdns_stride((width + 31) >> 5);
	l->sta_size = (((height + 15) >> 4) + 1) * l->sta_stride;
	l->ref_stride = mdns_stride(width >> 1);
	l->ref_size = l->ref_stride * height;
	l->ref_sta_stride = mdns_stride(width >> 5);
	l->ref_sta_size = l->ref_sta_stride * height >> 5;
}

/* bytes that tisp_mdns_set_malloc_cfg() needs; dev is not used */
u32 tisp_mdns_get_malloc_cfg(int dev, u32 width, u32 height)
{
	struct mdns_buf_layout l;

	mdns_buf_layout(&l, width, height);
	if (isp_memopt)
		return l.frame_size + l.sta_size;

	return l.frame_size + l.sta_size * 4 + l.ref_size + (l.ref_size >> 1) +
		l.ref_sta_size;
}

/*
 * Lay out the buffer at the bus address paddr.  With isp_memopt there is one bank
 * of statistics, and nothing after it.  Returns the bytes in use.
 */
u32 tisp_mdns_set_malloc_cfg(int dev, u32 width, u32 height, u32 paddr)
{
	struct mdns_buf_layout l;
	u32 used, addr;
	int i;

	mdns_buf_layout(&l, width, height);

	system_reg_write(MDNS_Y_ADDR, paddr);
	system_reg_write(MDNS_Y_STRIDE, l.y_stride);
	system_reg_write(MDNS_C_ADDR, paddr + l.y_stride * height);
	system_reg_write(MDNS_C_STRIDE, l.y_stride);
	used = l.frame_size;

	system_reg_write(MDNS_STA_ADDR, paddr + used);
	system_reg_write(MDNS_STA_STRIDE, l.sta_stride);
	for (i = 1; i < 4; i++) {
		addr = paddr + used + (isp_memopt ? 0 : i * l.sta_size);
		system_reg_write(MDNS_STA_BANK_ADDR(i), addr);
		system_reg_write(MDNS_STA_BANK_ADDR(i) + 4, isp_memopt ? 0 : l.sta_stride);
	}
	system_reg_write(MDNS_BASE + 0x38, 0);
	system_reg_write(MDNS_BASE + 0x3c, 1);
	used += isp_memopt ? l.sta_size : 4 * l.sta_size;

	if (isp_memopt) {
		for (i = 0; i < 3; i++) {
			system_reg_write(MDNS_REF_Y_ADDR + i * 8, paddr);
			system_reg_write(MDNS_REF_Y_ADDR + i * 8 + 4, 0);
		}
		return used;
	}

	system_reg_write(MDNS_REF_Y_ADDR, paddr + used);
	system_reg_write(MDNS_REF_Y_ADDR + 4, l.ref_stride);
	used += l.ref_size;
	system_reg_write(MDNS_REF_C_ADDR, paddr + used);
	system_reg_write(MDNS_REF_C_ADDR + 4, l.ref_stride);
	used += l.ref_size >> 1;
	system_reg_write(MDNS_REF_STA_ADDR, paddr + used);
	system_reg_write(MDNS_REF_STA_ADDR + 4, l.ref_sta_stride);

	return used + l.ref_sta_size;
}

/* take the buffer away */
void tisp_mdns_malloc_reflash(void)
{
	static const u8 addr_reg[] = {
		0x20, 0x28, 0x30, 0x40, 0x48, 0x50, 0x58, 0x60, 0x68,
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(addr_reg); i++)
		system_reg_write(MDNS_BASE + addr_reg[i], 0);
}

void tisp_api_mdns_y_filter_get(int dev, u32 *enable)
{
	memcpy(enable, &mdns_y_filter_en_array, sizeof(mdns_y_filter_en_array));
}

void tisp_api_mdns_y_filter_set(int dev, const u32 *enable)
{
	memcpy(&mdns_y_filter_en_array, enable, sizeof(mdns_y_filter_en_array));
}

/* where the reference picture is */
void tisp_api_mdns_share_mem(u32 *paddr)
{
	*paddr = system_reg_read(MDNS_Y_ADDR);
}

/* 1: the buffer is lent to somebody else, the filter leaves it alone; else back to work */
void tisp_api_mdns_share_mem_en(u8 enable)
{
	if (enable == 1) {
		system_reg_write(MDNS_BASE + 0x10,
				system_reg_read(MDNS_BASE + 0x10) & 0x11110111);
		system_reg_write(MDNS_BASE + 0x14, 0);
		system_reg_write(MDNS_CTRL, system_reg_read(MDNS_CTRL) | 1);
	} else {
		system_reg_write(MDNS_CTRL, MDNS_CTRL_LOAD);
		tisp_mdns_top_func_cfg(1);
		system_reg_write(MDNS_TOP_UPDATE, 1);
	}
	tisp_mdns_reg_trigger();
}
