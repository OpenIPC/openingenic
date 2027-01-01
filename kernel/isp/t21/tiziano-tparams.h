/*
 * The layout of the T21 ISP firmware's tuning parameters.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_TPARAMS_H__
#define __TIZIANO_TPARAMS_H__

#include <linux/types.h>

/*
 * All tuning parameters in the order of their ids: P(name, count, full name).
 * A sensor's tuning file (/etc/sensor/<sensor>-t21.bin) has two such sets, one
 * for the day and one for the night.
 */
#define TISP_TUNING_PARAMS(P) \
	P(top_bypass, 20, "TISP_PARAM_TOP_BYPASS") \
	P(ae_parameter, 38, "TISP_PARAM_AE_PARAMETER") \
	P(ae_switch_night_mode, 4, "TISP_PARAM_AE_SWITCH_NIGHT_MODE") \
	P(ae_pointpos, 2, "TISP_PARAM_AE_POINTPOS") \
	P(ae_exp_parameter, 11, "TISP_PARAM_AE_EXP_PARAMETER") \
	P(ae_ev_step, 5, "TISP_PARAM_AE_EV_STEP") \
	P(ae_stable_tol, 4, "TISP_PARAM_AE_STABLE_TOL") \
	P(ae_ev_list, 10, "TISP_PARAM_AE_EV_LIST") \
	P(ae_lum_list, 6, "TISP_PARAM_AE_LUM_LIST") \
	P(ae_at_list, 10, "TISP_PARAM_AE_AT_LIST") \
	P(ae_deflicker_para, 3, "TISP_PARAM_AE_DEFLICKER_PARA") \
	P(ae_flicker_t, 6, "TISP_PARAM_AE_FLICKER_T") \
	P(ae_scene_pare, 11, "TISP_PARAM_AE_SCENE_PARE") \
	P(ae_scene_mode_th, 4, "TISP_PARAM_AE_SCENE_MODE_TH") \
	P(ae_roi_trend_log2_lut, 20, "TISP_PARAM_AE_ROI_TREND_LOG2_LUT") \
	P(ae_roi_trend_weight_lut, 20, "TISP_PARAM_AE_ROI_TREND_WEIGHT_LUT") \
	P(ae_zone_weight, 225, "TISP_PARAM_AE_ZONE_WEIGHT") \
	P(ae_scene_roui_weight, 225, "TISP_PARAM_AE_SCENE_ROUI_WEIGHT") \
	P(ae_scene_roi_weight, 225, "TISP_PARAM_AE_SCENE_ROI_WEIGHT") \
	P(ae_result, 4, "TISP_PARAM_AE_RESULT") \
	P(ae_stat, 5, "TISP_PARAM_AE_STAT") \
	P(ae_wm_q, 15, "TISP_PARAM_AE_WM_Q") \
	P(awb_awb_parameter, 45, "TISP_PARAM_AWB_AWB_PARAMETER") \
	P(awb_pixel_cnt_th, 1, "TISP_PARAM_AWB_PIXEL_CNT_TH") \
	P(awb_lowlight_rg_th, 2, "TISP_PARAM_AWB_LOWLIGHT_RG_TH") \
	P(awb_pointpos, 2, "TISP_PARAM_AWB_POINTPOS") \
	P(awb_cof, 2, "TISP_PARAM_AWB_COF") \
	P(awb_mf_para, 6, "TISP_PARAM_AWB_MF_PARA") \
	P(awb_mode, 3, "TISP_PARAM_AWB_MODE") \
	P(awb_ct, 1, "TISP_PARAM_AWB_CT") \
	P(awb_ct_last, 1, "TISP_PARAM_AWB_CT_LAST") \
	P(awb_static, 2, "TISP_PARAM_AWB_STATIC") \
	P(awb_light_src, 20, "TISP_PARAM_AWB_LIGHT_SRC") \
	P(awb_light_src_num, 1, "TISP_PARAM_AWB_LIGHT_SRC_NUM") \
	P(awb_rg_pos, 15, "TISP_PARAM_AWB_RG_POS") \
	P(awb_bg_pos, 15, "TISP_PARAM_AWB_BG_POS") \
	P(awb_ct_th_ot_luxhigh, 4, "TISP_PARAM_AWB_CT_TH_OT_LUXHIGH") \
	P(awb_ct_th_ot_luxlow, 4, "TISP_PARAM_AWB_CT_TH_OT_LUXLOW") \
	P(awb_ct_th_in, 4, "TISP_PARAM_AWB_CT_TH_IN") \
	P(awb_ct_para_ot, 2, "TISP_PARAM_AWB_CT_PARA_OT") \
	P(awb_ct_para_in, 2, "TISP_PARAM_AWB_CT_PARA_IN") \
	P(awb_dis_tw, 3, "TISP_PARAM_AWB_DIS_TW") \
	P(awb_rgbg_weight, 225, "TISP_PARAM_AWB_RGBG_WEIGHT") \
	P(awb_color_temp_mesh, 225, "TISP_PARAM_AWB_COLOR_TEMP_MESH") \
	P(awb_wght, 225, "TISP_PARAM_AWB_WGHT") \
	P(awb_rgbg_weight_ot, 225, "TISP_PARAM_AWB_RGBG_WEIGHT_OT") \
	P(awb_ls_w_lut, 514, "TISP_PARAM_AWB_LS_W_LUT") \
	P(gamma_rgb_lut_saddr, 129, "TISP_PARAM_GAMMA_RGB_LUT_SADDR") \
	P(gib_config_line, 6, "TISP_PARAM_GIB_CONFIG_LINE") \
	P(gib_r_g_linear, 2, "TISP_PARAM_GIB_R_G_LINEAR") \
	P(gib_b_ir_linear, 2, "TISP_PARAM_GIB_B_IR_LINEAR") \
	P(gib_deirm_blc_r_linear, 9, "TISP_PARAM_GIB_DEIRM_BLC_R_LINEAR") \
	P(gib_deirm_blc_gr_linear, 9, "TISP_PARAM_GIB_DEIRM_BLC_GR_LINEAR") \
	P(gib_deirm_blc_gb_linear, 9, "TISP_PARAM_GIB_DEIRM_BLC_GB_LINEAR") \
	P(gib_deirm_blc_b_linear, 9, "TISP_PARAM_GIB_DEIRM_BLC_B_LINEAR") \
	P(gib_deirm_blc_ir_linear, 9, "TISP_PARAM_GIB_DEIRM_BLC_IR_LINEAR") \
	P(gib_ir_point, 4, "TISP_PARAM_GIB_IR_POINT") \
	P(gib_ir_reser, 15, "TISP_PARAM_GIB_IR_RESER") \
	P(gib_deir_r_h, 33, "TISP_PARAM_GIB_DEIR_R_H") \
	P(gib_deir_g_h, 33, "TISP_PARAM_GIB_DEIR_G_H") \
	P(gib_deir_b_h, 33, "TISP_PARAM_GIB_DEIR_B_H") \
	P(gib_deir_r_m, 33, "TISP_PARAM_GIB_DEIR_R_M") \
	P(gib_deir_g_m, 33, "TISP_PARAM_GIB_DEIR_G_M") \
	P(gib_deir_b_m, 33, "TISP_PARAM_GIB_DEIR_B_M") \
	P(gib_deir_r_l, 33, "TISP_PARAM_GIB_DEIR_R_L") \
	P(gib_deir_g_l, 33, "TISP_PARAM_GIB_DEIR_G_L") \
	P(gib_deir_b_l, 33, "TISP_PARAM_GIB_DEIR_B_L") \
	P(gib_deir_matrix_h, 15, "TISP_PARAM_GIB_DEIR_MATRIX_H") \
	P(gib_deir_matrix_m, 15, "TISP_PARAM_GIB_DEIR_MATRIX_M") \
	P(gib_deir_matrix_l, 15, "TISP_PARAM_GIB_DEIR_MATRIX_L") \
	P(lsc_lut_num, 1, "TISP_PARAM_LSC_LUT_NUM") \
	P(lsc_mesh_scale, 1, "TISP_PARAM_LSC_MESH_SCALE") \
	P(lsc_lut_stride, 1, "TISP_PARAM_LSC_LUT_STRIDE") \
	P(lsc_mesh_size, 2, "TISP_PARAM_LSC_MESH_SIZE") \
	P(lsc_ct_points, 4, "TISP_PARAM_LSC_CT_POINTS") \
	P(lsc_a_linear, 2047, "TISP_PARAM_LSC_A_LINEAR") \
	P(lsc_t_linear, 2047, "TISP_PARAM_LSC_T_LINEAR") \
	P(lsc_d_linear, 2047, "TISP_PARAM_LSC_D_LINEAR") \
	P(lsc_mesh_str, 9, "TISP_PARAM_LSC_MESH_STR") \
	P(dmsc_uu_np_array, 16, "TISP_PARAM_DMSC_UU_NP_ARRAY") \
	P(dmsc_sp_d_sigma_3_np_array, 16, "TISP_PARAM_DMSC_SP_D_SIGMA_3_NP_ARRAY") \
	P(dmsc_sp_d_w_wei_np_array, 16, "TISP_PARAM_DMSC_SP_D_W_WEI_NP_ARRAY") \
	P(dmsc_sp_d_b_wei_np_array, 16, "TISP_PARAM_DMSC_SP_D_B_WEI_NP_ARRAY") \
	P(dmsc_sp_ud_w_wei_np_array, 16, "TISP_PARAM_DMSC_SP_UD_W_WEI_NP_ARRAY") \
	P(dmsc_sp_ud_b_wei_np_array, 16, "TISP_PARAM_DMSC_SP_UD_B_WEI_NP_ARRAY") \
	P(dmsc_out_opt, 1, "TISP_PARAM_DMSC_OUT_OPT") \
	P(dmsc_hv_thres_1_array, 9, "TISP_PARAM_DMSC_HV_THRES_1_ARRAY") \
	P(dmsc_hv_stren_array, 9, "TISP_PARAM_DMSC_HV_STREN_ARRAY") \
	P(dmsc_aa_thres_1_array, 9, "TISP_PARAM_DMSC_AA_THRES_1_ARRAY") \
	P(dmsc_aa_stren_array, 9, "TISP_PARAM_DMSC_AA_STREN_ARRAY") \
	P(dmsc_hvaa_thres_1_array, 9, "TISP_PARAM_DMSC_HVAA_THRES_1_ARRAY") \
	P(dmsc_hvaa_stren_array, 9, "TISP_PARAM_DMSC_HVAA_STREN_ARRAY") \
	P(dmsc_dir_par_array, 9, "TISP_PARAM_DMSC_DIR_PAR_ARRAY") \
	P(dmsc_uu_thres_array, 9, "TISP_PARAM_DMSC_UU_THRES_ARRAY") \
	P(dmsc_uu_stren_array, 9, "TISP_PARAM_DMSC_UU_STREN_ARRAY") \
	P(dmsc_uu_par_array, 3, "TISP_PARAM_DMSC_UU_PAR_ARRAY") \
	P(dmsc_alias_stren_array, 9, "TISP_PARAM_DMSC_ALIAS_STREN_ARRAY") \
	P(dmsc_alias_thres_1_array, 9, "TISP_PARAM_DMSC_ALIAS_THRES_1_ARRAY") \
	P(dmsc_alias_thres_2_array, 9, "TISP_PARAM_DMSC_ALIAS_THRES_2_ARRAY") \
	P(dmsc_alias_dir_thres_array, 9, "TISP_PARAM_DMSC_ALIAS_DIR_THRES_ARRAY") \
	P(dmsc_alias_par_array, 4, "TISP_PARAM_DMSC_ALIAS_PAR_ARRAY") \
	P(dmsc_nor_alias_thres_array, 9, "TISP_PARAM_DMSC_NOR_ALIAS_THRES_ARRAY") \
	P(dmsc_nor_par_array, 4, "TISP_PARAM_DMSC_NOR_PAR_ARRAY") \
	P(dmsc_sp_d_w_stren_array, 9, "TISP_PARAM_DMSC_SP_D_W_STREN_ARRAY") \
	P(dmsc_sp_d_b_stren_array, 9, "TISP_PARAM_DMSC_SP_D_B_STREN_ARRAY") \
	P(dmsc_sp_d_brig_thres_array, 9, "TISP_PARAM_DMSC_SP_D_BRIG_THRES_ARRAY") \
	P(dmsc_sp_d_dark_thres_array, 9, "TISP_PARAM_DMSC_SP_D_DARK_THRES_ARRAY") \
	P(dmsc_sp_d_par_array, 8, "TISP_PARAM_DMSC_SP_D_PAR_ARRAY") \
	P(dmsc_sp_ud_w_stren_array, 9, "TISP_PARAM_DMSC_SP_UD_W_STREN_ARRAY") \
	P(dmsc_sp_ud_b_stren_array, 9, "TISP_PARAM_DMSC_SP_UD_B_STREN_ARRAY") \
	P(dmsc_sp_ud_brig_thres_array, 9, "TISP_PARAM_DMSC_SP_UD_BRIG_THRES_ARRAY") \
	P(dmsc_sp_ud_dark_thres_array, 9, "TISP_PARAM_DMSC_SP_UD_DARK_THRES_ARRAY") \
	P(dmsc_sp_ud_par_array, 8, "TISP_PARAM_DMSC_SP_UD_PAR_ARRAY") \
	P(dmsc_sp_alias_thres_array, 9, "TISP_PARAM_DMSC_SP_ALIAS_THRES_ARRAY") \
	P(dmsc_sp_alias_par_array, 2, "TISP_PARAM_DMSC_SP_ALIAS_PAR_ARRAY") \
	P(dmsc_rgb_dir_thres_array, 9, "TISP_PARAM_DMSC_RGB_DIR_THRES_ARRAY") \
	P(dmsc_rgb_alias_stren_array, 9, "TISP_PARAM_DMSC_RGB_ALIAS_STREN_ARRAY") \
	P(dmsc_rgb_alias_par_array, 2, "TISP_PARAM_DMSC_RGB_ALIAS_PAR_ARRAY") \
	P(dmsc_fc_alias_stren_array, 9, "TISP_PARAM_DMSC_FC_ALIAS_STREN_ARRAY") \
	P(dmsc_fc_t1_thres_array, 9, "TISP_PARAM_DMSC_FC_T1_THRES_ARRAY") \
	P(dmsc_fc_t1_stren_array, 9, "TISP_PARAM_DMSC_FC_T1_STREN_ARRAY") \
	P(dmsc_fc_t2_stren_array, 9, "TISP_PARAM_DMSC_FC_T2_STREN_ARRAY") \
	P(dmsc_fc_t3_stren_array, 9, "TISP_PARAM_DMSC_FC_T3_STREN_ARRAY") \
	P(dmsc_fc_par_array, 9, "TISP_PARAM_DMSC_FC_PAR_ARRAY") \
	P(ccm_dp_cfg, 1, "TISP_PARAM_CCM_DP_CFG") \
	P(ccm_a_linear, 9, "TISP_PARAM_CCM_A_LINEAR") \
	P(ccm_t_linear, 9, "TISP_PARAM_CCM_T_LINEAR") \
	P(ccm_d_linear, 9, "TISP_PARAM_CCM_D_LINEAR") \
	P(ccm_ev_list, 9, "TISP_PARAM_CCM_EV_LIST") \
	P(ccm_sat_list, 9, "TISP_PARAM_CCM_SAT_LIST") \
	P(ccm_awb_list, 2, "TISP_PARAM_CCM_AWB_LIST") \
	P(sharpen_uu_np_array, 16, "TISP_PARAM_SHARPEN_UU_NP_ARRAY") \
	P(sharpen_v1_sigma_np_array, 16, "TISP_PARAM_SHARPEN_V1_SIGMA_NP_ARRAY") \
	P(sharpen_w_wei_np_array, 16, "TISP_PARAM_SHARPEN_W_WEI_NP_ARRAY") \
	P(sharpen_b_wei_np_array, 16, "TISP_PARAM_SHARPEN_B_WEI_NP_ARRAY") \
	P(sharpen_uu_thres_array, 9, "TISP_PARAM_SHARPEN_UU_THRES_ARRAY") \
	P(sharpen_uu_stren_array, 9, "TISP_PARAM_SHARPEN_UU_STREN_ARRAY") \
	P(sharpen_uu_par_array, 3, "TISP_PARAM_SHARPEN_UU_PAR_ARRAY") \
	P(sharpen_pixel_thres_array, 9, "TISP_PARAM_SHARPEN_PIXEL_THRES_ARRAY") \
	P(sharpen_w_stren_array, 9, "TISP_PARAM_SHARPEN_W_STREN_ARRAY") \
	P(sharpen_b_stren_array, 9, "TISP_PARAM_SHARPEN_B_STREN_ARRAY") \
	P(sharpen_brig_thres_array, 9, "TISP_PARAM_SHARPEN_BRIG_THRES_ARRAY") \
	P(sharpen_dark_thres_array, 9, "TISP_PARAM_SHARPEN_DARK_THRES_ARRAY") \
	P(sharpen_con_par_array, 8, "TISP_PARAM_SHARPEN_CON_PAR_ARRAY") \
	P(ctr_md_np_array, 16, "TISP_PARAM_CTR_MD_NP_ARRAY") \
	P(rdns_uu_np_array, 16, "TISP_PARAM_RDNS_UU_NP_ARRAY") \
	P(rdns_g_lum_np_array, 16, "TISP_PARAM_RDNS_G_LUM_NP_ARRAY") \
	P(rdns_g_std_np_array, 16, "TISP_PARAM_RDNS_G_STD_NP_ARRAY") \
	P(rdns_rb_lum_np_array, 16, "TISP_PARAM_RDNS_RB_LUM_NP_ARRAY") \
	P(rdns_rb_std_np_array, 16, "TISP_PARAM_RDNS_RB_STD_NP_ARRAY") \
	P(dpc_s_text_thres_array, 9, "TISP_PARAM_DPC_S_TEXT_THRES_ARRAY") \
	P(dpc_s_con_par_array, 5, "TISP_PARAM_DPC_S_CON_PAR_ARRAY") \
	P(dpc_d_m1_level_array, 9, "TISP_PARAM_DPC_D_M1_LEVEL_ARRAY") \
	P(dpc_d_m1_l0_fthres_array, 9, "TISP_PARAM_DPC_D_M1_L0_FTHRES_ARRAY") \
	P(dpc_d_m1_l0_dthres_array, 9, "TISP_PARAM_DPC_D_M1_L0_DTHRES_ARRAY") \
	P(dpc_d_m1_l1_hthres_array, 9, "TISP_PARAM_DPC_D_M1_L1_HTHRES_ARRAY") \
	P(dpc_d_m1_l1_lthres_array, 9, "TISP_PARAM_DPC_D_M1_L1_LTHRES_ARRAY") \
	P(dpc_d_m1_l1_d1_thres_array, 9, "TISP_PARAM_DPC_D_M1_L1_D1_THRES_ARRAY") \
	P(dpc_d_m1_l1_d2_thres_array, 9, "TISP_PARAM_DPC_D_M1_L1_D2_THRES_ARRAY") \
	P(dpc_d_m1_con_par_array, 14, "TISP_PARAM_DPC_D_M1_CON_PAR_ARRAY") \
	P(dpc_d_m2_level_array, 9, "TISP_PARAM_DPC_D_M2_LEVEL_ARRAY") \
	P(dpc_d_m2_l0_thres_array, 9, "TISP_PARAM_DPC_D_M2_L0_THRES_ARRAY") \
	P(dpc_d_m2_l1_ldthres_array, 9, "TISP_PARAM_DPC_D_M2_L1_LDTHRES_ARRAY") \
	P(dpc_d_m2_l1_pdthres_array, 9, "TISP_PARAM_DPC_D_M2_L1_PDTHRES_ARRAY") \
	P(dpc_d_m2_con_par_array, 6, "TISP_PARAM_DPC_D_M2_CON_PAR_ARRAY") \
	P(ctr_stren_array, 9, "TISP_PARAM_CTR_STREN_ARRAY") \
	P(ctr_md_thres_array, 9, "TISP_PARAM_CTR_MD_THRES_ARRAY") \
	P(ctr_el_thres_array, 9, "TISP_PARAM_CTR_EL_THRES_ARRAY") \
	P(ctr_eh_thres_array, 9, "TISP_PARAM_CTR_EH_THRES_ARRAY") \
	P(ctr_con_par_array, 5, "TISP_PARAM_CTR_CON_PAR_ARRAY") \
	P(rdns_stren_array, 9, "TISP_PARAM_RDNS_STREN_ARRAY") \
	P(rdns_std_thres_array, 9, "TISP_PARAM_RDNS_STD_THRES_ARRAY") \
	P(rdns_y_fthres_array, 9, "TISP_PARAM_RDNS_Y_FTHRES_ARRAY") \
	P(rdns_y_tthres_array, 9, "TISP_PARAM_RDNS_Y_TTHRES_ARRAY") \
	P(rdns_uv_fthres_array, 9, "TISP_PARAM_RDNS_UV_FTHRES_ARRAY") \
	P(rdns_uv_tthres_array, 9, "TISP_PARAM_RDNS_UV_TTHRES_ARRAY") \
	P(rdns_con_par_array, 10, "TISP_PARAM_RDNS_CON_PAR_ARRAY") \
	P(sdns_top_func_array, 2, "TISP_PARAM_SDNS_TOP_FUNC_ARRAY") \
	P(sdns_y_dtl_thres_array, 9, "TISP_PARAM_SDNS_Y_DTL_THRES_ARRAY") \
	P(sdns_y_fus_slope_array, 9, "TISP_PARAM_SDNS_Y_FUS_SLOPE_ARRAY") \
	P(sdns_y_lum_divop_array, 9, "TISP_PARAM_SDNS_Y_LUM_DIVOP_ARRAY") \
	P(sdns_y_dtl_segop_array, 9, "TISP_PARAM_SDNS_Y_DTL_SEGOP_ARRAY") \
	P(sdns_y_fus_segop_array, 9, "TISP_PARAM_SDNS_Y_FUS_SEGOP_ARRAY") \
	P(sdns_y_lum_segop_array, 9, "TISP_PARAM_SDNS_Y_LUM_SEGOP_ARRAY") \
	P(sdns_y_dsp_segop_array, 9, "TISP_PARAM_SDNS_Y_DSP_SEGOP_ARRAY") \
	P(sdns_y_bsp_segop_array, 9, "TISP_PARAM_SDNS_Y_BSP_SEGOP_ARRAY") \
	P(sdns_y_dtl_stren_array, 9, "TISP_PARAM_SDNS_Y_DTL_STREN_ARRAY") \
	P(sdns_y_fus_stren_array, 9, "TISP_PARAM_SDNS_Y_FUS_STREN_ARRAY") \
	P(sdns_y_lum_stren_array, 9, "TISP_PARAM_SDNS_Y_LUM_STREN_ARRAY") \
	P(sdns_y_dsp_stren_array, 9, "TISP_PARAM_SDNS_Y_DSP_STREN_ARRAY") \
	P(sdns_y_bsp_stren_array, 9, "TISP_PARAM_SDNS_Y_BSP_STREN_ARRAY") \
	P(sdns_y_dtl_npv_0_array, 9, "TISP_PARAM_SDNS_Y_DTL_NPV_0_ARRAY") \
	P(sdns_y_dtl_npv_1_array, 9, "TISP_PARAM_SDNS_Y_DTL_NPV_1_ARRAY") \
	P(sdns_y_dtl_npv_2_array, 9, "TISP_PARAM_SDNS_Y_DTL_NPV_2_ARRAY") \
	P(sdns_y_dtl_npv_3_array, 9, "TISP_PARAM_SDNS_Y_DTL_NPV_3_ARRAY") \
	P(sdns_y_dtl_npv_4_array, 9, "TISP_PARAM_SDNS_Y_DTL_NPV_4_ARRAY") \
	P(sdns_y_fus_npv_array, 16, "TISP_PARAM_SDNS_Y_FUS_NPV_ARRAY") \
	P(sdns_y_lum_npv_array, 16, "TISP_PARAM_SDNS_Y_LUM_NPV_ARRAY") \
	P(sdns_y_dsp_npv_array, 16, "TISP_PARAM_SDNS_Y_DSP_NPV_ARRAY") \
	P(sdns_y_bsp_npv_array, 16, "TISP_PARAM_SDNS_Y_BSP_NPV_ARRAY") \
	P(sdns_y_bil_stren_array, 9, "TISP_PARAM_SDNS_Y_BIL_STREN_ARRAY") \
	P(sdns_y_bil_npv_array, 15, "TISP_PARAM_SDNS_Y_BIL_NPV_ARRAY") \
	P(sdns_c_bas_wei_array, 9, "TISP_PARAM_SDNS_C_BAS_WEI_ARRAY") \
	P(sdns_c_fus_mod_array, 9, "TISP_PARAM_SDNS_C_FUS_MOD_ARRAY") \
	P(sdns_c_flu_cal_array, 9, "TISP_PARAM_SDNS_C_FLU_CAL_ARRAY") \
	P(sdns_c_flu_stren_array, 9, "TISP_PARAM_SDNS_C_FLU_STREN_ARRAY") \
	P(sdns_c_flu_npv_array, 16, "TISP_PARAM_SDNS_C_FLU_NPV_ARRAY") \
	P(mdns_top_func_array, 24, "TISP_PARAM_MDNS_TOP_FUNC_ARRAY") \
	P(mdsn_sta_size_array, 9, "TISP_PARAM_MDSN_STA_SIZE_ARRAY") \
	P(mdsn_pbt_size_array, 9, "TISP_PARAM_MDSN_PBT_SIZE_ARRAY") \
	P(mdsn_pbt_ponit_array, 2, "TISP_PARAM_MDSN_PBT_PONIT_ARRAY") \
	P(mdsn_y_sad_thres_array, 9, "TISP_PARAM_MDSN_Y_SAD_THRES_ARRAY") \
	P(mdsn_y_sta_thres_array, 9, "TISP_PARAM_MDSN_Y_STA_THRES_ARRAY") \
	P(mdsn_y_pbt_thres_array, 9, "TISP_PARAM_MDSN_Y_PBT_THRES_ARRAY") \
	P(mdsn_y_sad_stren_array, 9, "TISP_PARAM_MDSN_Y_SAD_STREN_ARRAY") \
	P(mdsn_y_sta_stren_array, 9, "TISP_PARAM_MDSN_Y_STA_STREN_ARRAY") \
	P(mdsn_y_pbt_stren_array, 9, "TISP_PARAM_MDSN_Y_PBT_STREN_ARRAY") \
	P(mdsn_y_sad_win_opt_array, 9, "TISP_PARAM_MDSN_Y_SAD_WIN_OPT_ARRAY") \
	P(mdsn_y_sta_win_opt_array, 9, "TISP_PARAM_MDSN_Y_STA_WIN_OPT_ARRAY") \
	P(mdsn_y_pbt_win_opt_array, 9, "TISP_PARAM_MDSN_Y_PBT_WIN_OPT_ARRAY") \
	P(mdsn_y_sad_win_wei_array, 9, "TISP_PARAM_MDSN_Y_SAD_WIN_WEI_ARRAY") \
	P(mdsn_y_sta_win_wei_array, 9, "TISP_PARAM_MDSN_Y_STA_WIN_WEI_ARRAY") \
	P(mdsn_y_pbt_win_wei_array, 9, "TISP_PARAM_MDSN_Y_PBT_WIn_WEI_ARRAY") \
	P(mdsn_y_sta_mv_num_array, 9, "TISP_PARAM_MDSN_Y_STA_MV_NUM_ARRAY") \
	P(mdsn_y_pbt_mv_num_array, 9, "TISP_PARAM_MDSN_Y_PBT_MV_NUM_ARRAY") \
	P(mdsn_y_sta_mx_num_array, 9, "TISP_PARAM_MDSN_Y_STA_MX_NUM_ARRAY") \
	P(mdsn_y_pbt_mx_num_array, 9, "TISP_PARAM_MDSN_Y_PBT_MX_NUM_ARRAY") \
	P(mdsn_y_sad_npv_array, 4, "TISP_PARAM_MDSN_Y_SAD_NPV_ARRAY") \
	P(mdsn_y_sta_npv_array, 32, "TISP_PARAM_MDSN_Y_STA_NPV_ARRAY") \
	P(mdsn_y_pbt_npv_array, 32, "TISP_PARAM_MDSN_Y_PBT_NPV_ARRAY") \
	P(mdsn_y_ref_wei_min_array, 9, "TISP_PARAM_MDSN_Y_REF_WEI_MIN_ARRAY") \
	P(mdsn_y_ref_wei_max_array, 9, "TISP_PARAM_MDSN_Y_REF_WEI_MAX_ARRAY") \
	P(mdsn_y_edge_type_array, 1, "TISP_PARAM_MDSN_Y_EDGE_TYPE_ARRAY") \
	P(mdsn_y_edge_win_array, 9, "TISP_PARAM_MDSN_Y_EDGE_WIN_ARRAY") \
	P(mdsn_y_bi_thres_array, 9, "TISP_PARAM_MDSN_Y_BI_THRES_ARRAY") \
	P(mdsn_y_smj_thres_array, 9, "TISP_PARAM_MDSN_Y_SMJ_THRES_ARRAY") \
	P(mdsn_y_shp_swei_array, 9, "TISP_PARAM_MDSN_Y_SHP_SWEI_ARRAY") \
	P(mdsn_y_shp_mwei_array, 9, "TISP_PARAM_MDSN_Y_SHP_MWEI_ARRAY") \
	P(mdsn_y_cs_bhold_array, 9, "TISP_PARAM_MDSN_Y_CS_BHOLD_ARRAY") \
	P(mdsn_y_cm_bhold_array, 9, "TISP_PARAM_MDSN_Y_CM_BHOLD_ARRAY") \
	P(mdsn_y_rs_bhold_array, 9, "TISP_PARAM_MDSN_Y_RS_BHOLD_ARRAY") \
	P(mdsn_y_rm_bhold_array, 9, "TISP_PARAM_MDSN_Y_RM_BHOLD_ARRAY") \
	P(mdsn_y_cs_bwin_array, 9, "TISP_PARAM_MDSN_Y_CS_BWIN_ARRAY") \
	P(mdsn_y_cm_bwin_array, 9, "TISP_PARAM_MDSN_Y_CM_BWIN_ARRAY") \
	P(mdsn_y_rs_bwin_array, 9, "TISP_PARAM_MDSN_Y_RS_BWIN_ARRAY") \
	P(mdsn_y_rm_bwin_array, 9, "TISP_PARAM_MDSN_Y_RM_BWIN_ARRAY") \
	P(mdsn_y_cs_iwin_array, 9, "TISP_PARAM_MDSN_Y_CS_IWIN_ARRAY") \
	P(mdsn_y_cm_iwin_array, 9, "TISP_PARAM_MDSN_Y_CM_IWIN_ARRAY") \
	P(mdsn_y_rs_iwin_array, 9, "TISP_PARAM_MDSN_Y_RS_IWIN_ARRAY") \
	P(mdsn_y_rm_iwin_array, 9, "TISP_PARAM_MDSN_Y_RM_IWIN_ARRAY") \
	P(mdsn_y_cs_ewin_array, 9, "TISP_PARAM_MDSN_Y_CS_EWIN_ARRAY") \
	P(mdsn_y_cm_ewin_array, 9, "TISP_PARAM_MDSN_Y_CM_EWIN_ARRAY") \
	P(mdsn_y_rs_ewin_array, 9, "TISP_PARAM_MDSN_Y_RS_EWIN_ARRAY") \
	P(mdsn_y_rm_ewin_array, 9, "TISP_PARAM_MDSN_Y_RM_EWIN_ARRAY") \
	P(mdsn_y_cs_sego_array, 9, "TISP_PARAM_MDSN_Y_CS_SEGO_ARRAY") \
	P(mdsn_y_cm_sego_array, 9, "TISP_PARAM_MDSN_Y_CM_SEGO_ARRAY") \
	P(mdsn_y_rs_sego_array, 9, "TISP_PARAM_MDSN_Y_RS_SEGO_ARRAY") \
	P(mdsn_y_rm_sego_array, 9, "TISP_PARAM_MDSN_Y_RM_SEGO_ARRAY") \
	P(mdsn_y_cs_stren_array, 9, "TISP_PARAM_MDSN_Y_CS_STREN_ARRAY") \
	P(mdsn_y_cm_stren_array, 9, "TISP_PARAM_MDSN_Y_CM_STREN_ARRAY") \
	P(mdsn_y_rs_stren_array, 9, "TISP_PARAM_MDSN_Y_RS_STREN_ARRAY") \
	P(mdsn_y_rm_stren_array, 9, "TISP_PARAM_MDSN_Y_RM_STREN_ARRAY") \
	P(mdsn_y_cs_npv_array, 16, "TISP_PARAM_MDSN_Y_CS_NPV_ARRAY") \
	P(mdsn_y_cm_npv_array, 16, "TISP_PARAM_MDSN_Y_CM_NPV_ARRAY") \
	P(mdsn_y_rs_npv_array, 16, "TISP_PARAM_MDSN_Y_RS_NPV_ARRAY") \
	P(mdsn_y_rm_npv_array, 16, "TISP_PARAM_MDSN_Y_RM_NPV_ARRAY") \
	P(mdsn_y_shp_c_0_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_0_NPV_ARRAY") \
	P(mdsn_y_shp_c_1_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_1_NPV_ARRAY") \
	P(mdsn_y_shp_c_2_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_2_NPV_ARRAY") \
	P(mdsn_y_shp_c_3_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_3_NPV_ARRAY") \
	P(mdsn_y_shp_c_4_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_4_NPV_ARRAY") \
	P(mdsn_y_shp_c_5_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_5_NPV_ARRAY") \
	P(mdsn_y_shp_c_6_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_6_NPV_ARRAY") \
	P(mdsn_y_shp_c_7_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_7_NPV_ARRAY") \
	P(mdsn_y_shp_c_8_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_8_NPV_ARRAY") \
	P(mdsn_y_shp_c_9_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_9_NPV_ARRAY") \
	P(mdsn_y_shp_c_a_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_A_NPV_ARRAY") \
	P(mdsn_y_shp_c_b_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_B_NPV_ARRAY") \
	P(mdsn_y_shp_c_c_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_C_NPV_ARRAY") \
	P(mdsn_y_shp_c_d_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_D_NPV_ARRAY") \
	P(mdsn_y_shp_c_e_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_E_NPV_ARRAY") \
	P(mdsn_y_shp_c_f_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_C_F_NPV_ARRAY") \
	P(mdsn_y_shp_r_0_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_0_NPV_ARRAY") \
	P(mdsn_y_shp_r_1_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_1_NPV_ARRAY") \
	P(mdsn_y_shp_r_2_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_2_NPV_ARRAY") \
	P(mdsn_y_shp_r_3_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_3_NPV_ARRAY") \
	P(mdsn_y_shp_r_4_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_4_NPV_ARRAY") \
	P(mdsn_y_shp_r_5_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_5_NPV_ARRAY") \
	P(mdsn_y_shp_r_6_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_6_NPV_ARRAY") \
	P(mdsn_y_shp_r_7_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_7_NPV_ARRAY") \
	P(mdsn_y_shp_r_8_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_8_NPV_ARRAY") \
	P(mdsn_y_shp_r_9_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_9_NPV_ARRAY") \
	P(mdsn_y_shp_r_a_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_A_NPV_ARRAY") \
	P(mdsn_y_shp_r_b_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_B_NPV_ARRAY") \
	P(mdsn_y_shp_r_c_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_C_NPV_ARRAY") \
	P(mdsn_y_shp_r_d_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_D_NPV_ARRAY") \
	P(mdsn_y_shp_r_e_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_E_NPV_ARRAY") \
	P(mdsn_y_shp_r_f_npv_array, 9, "TISP_PARAM_MDSN_Y_SHP_R_F_NPV_ARRAY") \
	P(mdsn_y_adj_cnr_array, 4, "TISP_PARAM_MDSN_Y_ADJ_CNR_ARRAY") \
	P(mdsn_y_fluct_lmt_array, 8, "TISP_PARAM_MDSN_Y_FLUCT_LMT_ARRAY") \
	P(mdsn_y_adj_sta_array, 9, "TISP_PARAM_MDSN_Y_ADJ_STA_ARRAY") \
	P(mdsn_y_adj_tedg_s_array, 9, "TISP_PARAM_MDSN_Y_ADJ_TEDG_S_ARRAY") \
	P(mdsn_y_adj_wedg_s_array, 9, "TISP_PARAM_MDSN_Y_ADJ_WEDG_S_ARRAY") \
	P(mdsn_y_adj_tedg_n_array, 8, "TISP_PARAM_MDSN_Y_ADJ_TEDG_N_ARRAY") \
	P(mdsn_y_adj_wedg_n_array, 8, "TISP_PARAM_MDSN_Y_ADJ_WEDG_N_ARRAY") \
	P(mdsn_y_adj_lum_win_array, 1, "TISP_PARAM_MDSN_Y_ADJ_LUM_WIN_ARRAY") \
	P(mdsn_y_adj_tlum_s_array, 9, "TISP_PARAM_MDSN_Y_ADJ_TLUM_S_ARRAY") \
	P(mdsn_y_adj_wlum_s_array, 9, "TISP_PARAM_MDSN_Y_ADJ_WLUM_S_ARRAY") \
	P(mdsn_y_adj_tlum_n_array, 16, "TISP_PARAM_MDSN_Y_ADJ_TLUM_N_ARRAY") \
	P(mdsn_y_adj_wlum_n_array, 16, "TISP_PARAM_MDSN_Y_ADJ_WLUM_N_ARRAY") \
	P(mdsn_c_sad_thres_array, 9, "TISP_PARAM_MDSN_C_SAD_THRES_ARRAY") \
	P(mdsn_c_sad_win_opt_array, 9, "TISP_PARAM_MDSN_C_SAD_WIN_OPT_ARRAY") \
	P(mdsn_c_sad_stren_array, 9, "TISP_PARAM_MDSN_C_SAD_STREN_ARRAY") \
	P(mdsn_c_sta_stren_array, 9, "TISP_PARAM_MDSN_C_STA_STREN_ARRAY") \
	P(mdsn_c_pbt_stren_array, 9, "TISP_PARAM_MDSN_C_PBT_STREN_ARRAY") \
	P(mdsn_c_sad_npv_array, 4, "TISP_PARAM_MDSN_C_SAD_NPV_ARRAY") \
	P(mdsn_c_sta_npv_array, 32, "TISP_PARAM_MDSN_C_STA_NPV_ARRAY") \
	P(mdsn_c_pbt_npv_array, 32, "TISP_PARAM_MDSN_C_PBT_NPV_ARRAY") \
	P(mdsn_c_ref_wei_min_array, 9, "TISP_PARAM_MDSN_C_REF_WEI_MIN_ARRAY") \
	P(mdsn_c_ref_wei_max_array, 9, "TISP_PARAM_MDSN_C_REF_WEI_MAX_ARRAY") \
	P(mdsn_c_cur_blur_array, 9, "TISP_PARAM_MDSN_C_CUR_BLUR_ARRAY") \
	P(mdsn_c_ref_blur_array, 9, "TISP_PARAM_MDSN_C_REF_BLUR_ARRAY") \
	P(mdsn_c_smj_thres_array, 9, "TISP_PARAM_MDSN_C_SMJ_THRES_ARRAY") \
	P(mdsn_c_sfla_boh_t_array, 9, "TISP_PARAM_MDSN_C_SFLA_BOH_T_ARRAY") \
	P(mdsn_c_sfla_cut_t_array, 9, "TISP_PARAM_MDSN_C_SFLA_CUT_T_ARRAY") \
	P(mdsn_c_sfla_boh_s_array, 9, "TISP_PARAM_MDSN_C_SFLA_BOH_S_ARRAY") \
	P(mdsn_c_sfla_cut_s_array, 9, "TISP_PARAM_MDSN_C_SFLA_CUT_S_ARRAY") \
	P(mdsn_c_mfla_boh_t_array, 9, "TISP_PARAM_MDSN_C_MFLA_BOH_T_ARRAY") \
	P(mdsn_c_mfla_cut_t_array, 9, "TISP_PARAM_MDSN_C_MFLA_CUT_T_ARRAY") \
	P(mdsn_c_mfla_boh_s_array, 9, "TISP_PARAM_MDSN_C_MFLA_BOH_S_ARRAY") \
	P(mdsn_c_mfla_cut_s_array, 9, "TISP_PARAM_MDSN_C_MFLA_CUT_S_ARRAY") \
	P(mdsn_c_adj_cnr_array, 4, "TISP_PARAM_MDSN_C_ADJ_CNR_ARRAY") \
	P(mdsn_c_adj_sta_array, 6, "TISP_PARAM_MDSN_C_ADJ_STA_ARRAY") \
	P(mdsn_c_adj_tcrm_s_array, 9, "TISP_PARAM_MDSN_C_ADJ_TCRM_S_ARRAY") \
	P(mdsn_c_adj_wcrm_s_array, 9, "TISP_PARAM_MDSN_C_ADJ_WCRM_S_ARRAY") \
	P(mdsn_c_adj_tcrm_n_array, 8, "TISP_PARAM_MDSN_C_ADJ_TCRM_N_ARRAY") \
	P(mdsn_c_adj_wcrm_n_array, 8, "TISP_PARAM_MDSN_C_ADJ_WCRM_N_ARRAY") \
	P(clm_h_lut, 1050, "TISP_PARAM_CLM_H_LUT") \
	P(clm_s_lut, 1050, "TISP_PARAM_CLM_S_LUT") \
	P(clm_lut_shift, 1, "TISP_PARAM_CLM_LUT_SHIFT") \
	P(defog_weightlut20, 32, "TISP_PARAM_DEFOG_WEIGHTLUT20") \
	P(defog_weightlut02, 32, "TISP_PARAM_DEFOG_WEIGHTLUT02") \
	P(defog_weightlut12, 32, "TISP_PARAM_DEFOG_WEIGHTLUT12") \
	P(defog_weightlut22, 32, "TISP_PARAM_DEFOG_WEIGHTLUT22") \
	P(defog_weightlut21, 32, "TISP_PARAM_DEFOG_WEIGHTLUT21") \
	P(defog_ct_par_array, 4, "TISP_PARAM_DEFOG_CT_PAR_ARRAY") \
	P(defog_dark_ct_array, 14, "TISP_PARAM_DEFOG_DARK_CT_ARRAY") \
	P(defog_over_expo_w_array, 11, "TISP_PARAM_DEFOG_OVER_EXPO_W_ARRAY") \
	P(defog_dark_spe_w_array, 11, "TISP_PARAM_DEFOG_DARK_SPE_W_ARRAY") \
	P(defog_col_ct_array, 14, "TISP_PARAM_DEFOG_COL_CT_ARRAY") \
	P(defog_cent3_w_dis_array, 24, "TISP_PARAM_DEFOG_CENT3_W_DIS_ARRAY") \
	P(defog_cent5_w_dis_array, 31, "TISP_PARAM_DEFOG_CENT5_W_DIS_ARRAY") \
	P(defog_blk_trans_array, 10, "TISP_PARAM_DEFOG_BLK_TRANS_ARRAY") \
	P(defog_detail_ct_array, 10, "TISP_PARAM_DEFOG_DETAIL_CT_ARRAY") \
	P(defog_col_var_array, 10, "TISP_PARAM_DEFOG_COL_VAR_ARRAY") \
	P(defog_soft_ct_par_array, 6, "TISP_PARAM_DEFOG_SOFT_CT_PAR_ARRAY") \
	P(defog_ev_list, 9, "TISP_PARAM_DEFOG_EV_LIST") \
	P(defog_trsy0_list, 9, "TISP_PARAM_DEFOG_TRSY0_LIST") \
	P(defog_trsy1_list, 9, "TISP_PARAM_DEFOG_TRSY1_LIST") \
	P(defog_trsy2_list, 9, "TISP_PARAM_DEFOG_TRSY2_LIST") \
	P(defog_trsy3_list, 9, "TISP_PARAM_DEFOG_TRSY3_LIST") \
	P(defog_trsy4_list, 9, "TISP_PARAM_DEFOG_TRSY4_LIST") \
	P(defog_rgbra_list, 9, "TISP_PARAM_DEFOG_RGBRA_LIST") \
	P(adr_ct_par_array, 8, "TISP_PARAM_ADR_CT_PAR_ARRAY") \
	P(adr_weight_20_lut_array, 32, "TISP_PARAM_ADR_WEIGHT_20_LUT_ARRAY") \
	P(adr_weight_02_lut_array, 32, "TISP_PARAM_ADR_WEIGHT_02_LUT_ARRAY") \
	P(adr_weight_12_lut_array, 32, "TISP_PARAM_ADR_WEIGHT_12_LUT_ARRAY") \
	P(adr_weight_22_lut_array, 32, "TISP_PARAM_ADR_WEIGHT_22_LUT_ARRAY") \
	P(adr_weight_21_lut_array, 32, "TISP_PARAM_ADR_WEIGHT_21_LUT_ARRAY") \
	P(adr_ctc_kneepoint_array, 8, "TISP_PARAM_ADR_CTC_KNEEPOINT_ARRAY") \
	P(adr_min_kneepoint_array, 23, "TISP_PARAM_ADR_MIN_KNEEPOINT_ARRAY") \
	P(adr_map_kneepoint_array, 23, "TISP_PARAM_ADR_MAP_KNEEPOINT_ARRAY") \
	P(adr_coc_kneepoint_array, 21, "TISP_PARAM_ADR_COC_KNEEPOINT_ARRAY") \
	P(adr_centre_w_dis_array, 31, "TISP_PARAM_ADR_CENTRE_W_DIS_ARRAY") \
	P(adr_contrast_w_dis_array, 32, "TISP_PARAM_ADR_CONTRAST_W_DIS_ARRAY") \
	P(adr_stat_block_hist_diff_array, 4, "TISP_PARAM_ADR_STAT_BLOCK_HIST_DIFF_ARRAY") \
	P(adr_soft_tm_base_array, 9, "TISP_PARAM_ADR_SOFT_TM_BASE_ARRAY") \
	P(adr_soft_gam_x_array, 129, "TISP_PARAM_ADR_SOFT_GAM_X_ARRAY") \
	P(adr_soft_gam_y_array, 129, "TISP_PARAM_ADR_SOFT_GAM_Y_ARRAY") \
	P(adr_soft_light_end_array, 29, "TISP_PARAM_ADR_SOFT_LIGHT_END_ARRAY") \
	P(adr_soft_block_light_array, 15, "TISP_PARAM_ADR_SOFT_BLOCK_LIGHT_ARRAY") \
	P(adr_soft_map_mode_array, 11, "TISP_PARAM_ADR_SOFT_MAP_MODE_ARRAY") \
	P(adr_ev_list, 9, "TISP_PARAM_ADR_EV_LIST") \
	P(adr_ligb_list, 9, "TISP_PARAM_ADR_LIGB_LIST") \
	P(adr_mapb1_list, 9, "TISP_PARAM_ADR_MAPB1_LIST") \
	P(adr_mapb2_list, 9, "TISP_PARAM_ADR_MAPB2_LIST") \
	P(adr_mapb3_list, 9, "TISP_PARAM_ADR_MAPB3_LIST") \
	P(adr_mapb4_list, 9, "TISP_PARAM_ADR_MAPB4_LIST") \
	P(adr_blp2_list, 9, "TISP_PARAM_ADR_BLP2_LIST") \
	P(hldc_con_par_array, 18, "TISP_PARAM_HLDC_CON_PAR_ARRAY") \
	P(af_zone, 36, "TISP_PARAM_AF_ZONE") \
	P(af_th_en, 13, "TISP_PARAM_AF_TH_EN") \
	P(af_fir0_v, 5, "TISP_PARAM_AF_FIR0_V") \
	P(af_fir0_ldg, 8, "TISP_PARAM_AF_FIR0_LDG") \
	P(af_fir0_coring, 4, "TISP_PARAM_AF_FIR0_CORING") \
	P(af_fir1_v, 5, "TISP_PARAM_AF_FIR1_V") \
	P(af_fir1_ldg, 8, "TISP_PARAM_AF_FIR1_LDG") \
	P(af_fir1_coring, 4, "TISP_PARAM_AF_FIR1_CORING") \
	P(af_iir0_h, 10, "TISP_PARAM_AF_IIR0_H") \
	P(af_iir0_ldg, 8, "TISP_PARAM_AF_IIR0_LDG") \
	P(af_iir0_coring, 4, "TISP_PARAM_AF_IIR0_CORING") \
	P(af_iir1_h, 10, "TISP_PARAM_AF_IIR1_H") \
	P(af_iir1_ldg, 8, "TISP_PARAM_AF_IIR1_LDG") \
	P(af_iir1_coring, 4, "TISP_PARAM_AF_IIR1_CORING") \
	P(af_pointpos, 2, "TISP_PARAM_AF_POINTPOS") \
	P(af_tilt, 5, "TISP_PARAM_AF_TILT") \
	P(af_fvw_mean, 15, "TISP_PARAM_AF_FVW_MEAN") \
	P(af_fv, 3, "TISP_PARAM_AF_FV") \
	P(af_weight, 225, "TISP_PARAM_AF_WEIGHT")

/* one set of parameters */
struct tisp_tuning {
#define P(name, count, full)	u32 name[count];
	TISP_TUNING_PARAMS(P)
#undef P
};

/* the parameters' ids, as the tuning tool and the *_param_array_get/set() use them */
enum tisp_param_id {
#define P(name, count, full)	TISP_ID_##name,
	TISP_TUNING_PARAMS(P)
#undef P
	TISP_PARAM_NUM,
};

struct tisp_param_desc {
	char name[52];
	unsigned int unused;	/* always 1 */
	unsigned int count;
	void *data;
};

/* A set with a directory of it. */
struct tisp_tparams {
	struct tisp_param_desc desc[TISP_PARAM_NUM];
	struct tisp_tuning cur;
};

/* the set in use, and the two that day and night switch between */
extern struct tisp_tparams tparams;
extern struct tisp_tparams tparams_day;
extern struct tisp_tparams tparams_night;

#endif /* __TIZIANO_TPARAMS_H__ */
