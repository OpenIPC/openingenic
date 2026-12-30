/*
 * The filter modules: demosaicing, noise reduction, sharpening, dead pixels.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_FILTERS_H__
#define __TIZIANO_FILTERS_H__

#include <linux/types.h>

/* tiziano-dmsc.c */
void tisp_dmsc_noref_reg_cfg(void);
void tisp_dmsc_ref_reg_cfg(void);
int tisp_dmsc_intp(u32 gain);
int tisp_dmsc_all_reg_refresh(u32 gain);
int tisp_dmsc_intp_reg_refresh(u32 gain);
int tisp_dmsc_par_refresh(u32 gain, u32 step, int update);
int tisp_dmsc_refresh(u32 gain);
int tisp_dmsc_sharpness_set(u8 ratio);
int tisp_dmsc_sharpness_get(void);
int tiziano_dmsc_params_refresh(void);
int tiziano_dmsc_dn_params_refresh(void);
int tiziano_dmsc_init(void);

/* tiziano-dpc.c */
int tisp_ctr_md_np_cfg(void);
int tisp_ctr_std_np_cfg(void);
int tisp_dpc_s_par_cfg(void);
int tisp_dpc_d_m1_par_cfg(void);
int tisp_dpc_d_m2_par_cfg(void);
int tisp_dpc_d_m3_par_cfg(void);
int tisp_dpc_cor_par_cfg(void);
int tisp_ctr_par_cfg(void);
int tisp_dpc_intp(u32 gain);
int tisp_dpc_all_reg_refresh(u32 gain);
int tisp_dpc_intp_reg_refresh(u32 gain);
int tisp_dpc_par_refresh(u32 gain, u32 step, int update);
int tisp_dpc_refresh(u32 gain);
int tisp_dpc_wdr_en(int en);
int tisp_s_dpc_str_internal(u32 ratio);
void tisp_g_dpc_str_internal(int dev, u32 *ratio);
int tiziano_dpc_params_refresh(void);
int tiziano_dpc_dn_params_refresh(void);
int tiziano_dpc_init(void);

/* tiziano-mdns.c */
int tisp_mdns_top_func_cfg(int enable);
int tisp_mdns_y_3d_param_cfg(void);
int tisp_mdns_y_2d_param_cfg(void);
int tisp_mdns_c_3d_param_cfg(void);
int tisp_mdns_c_2d_param_cfg(void);
int tisp_mdns_intp(u32 gain);
int tisp_mdns_intp_reg_refresh(u32 gain);
int tisp_mdns_all_reg_refresh(u32 gain);
int tisp_mdns_top_func_refresh(void);
int tisp_mdns_reg_trigger(void);
int tisp_mdns_par_refresh(u32 gain, u32 step, int width, int height);
int tisp_mdns_refresh(u32 gain);
int tisp_mdns_bypass(int bypass);
int tisp_s_mdns_ratio(u32 ratio);
void tisp_mdns_wdr_en(int en);
int tiziano_mdns_params_refresh(void);
int tiziano_mdns_dn_params_refresh(void);
int tiziano_mdns_init(int width, int height);
/* the buffer; dev is not used */
u32 tisp_mdns_get_malloc_cfg(int dev, u32 width, u32 height);
u32 tisp_mdns_set_malloc_cfg(int dev, u32 width, u32 height, u32 paddr);
void tisp_mdns_malloc_reflash(void);
void tisp_api_mdns_y_filter_get(int dev, u32 *enable);
void tisp_api_mdns_y_filter_set(int dev, const u32 *enable);
void tisp_api_mdns_share_mem(u32 *paddr);
void tisp_api_mdns_share_mem_en(u8 enable);

/* tiziano-sdns.c */
int tisp_sdns_grad_thres_opt_cfg(void);
int tisp_sdns_h_mv_wei_opt_cfg(void);
int tisp_sdns_mv_seg_number_num_thres_cfg(void);
int tisp_sdns_g_det_val_div_cfg(void);
int tisp_sdns_r_s_mv_cfg(void);
int tisp_sdns_h_s_cfg(void);
int tisp_sdns_h_mv_cfg(void);
int tisp_sdns_dark_light_tt_opt_cfg(void);
int tisp_sdns_d_s1_thres_cfg(void);
int tisp_sdns_w_thres_cfg(void);
int tisp_sdns_hls_en_ave_filter_cfg(void);
int tisp_sdns_gaussian_y_cfg(void);
int tisp_sdns_gaussian_x_cfg(void);
int tisp_sdns_gaussian_k_cfg(void);
int tisp_sdns_h_line_cfg(void);
int tisp_sdns_sp_std_en_seg_opt_cfg(void);
int tisp_sdns_sp_uu_cfg(void);
int tisp_sdns_sp_v2_d_w_b_ll_hl_flat_cfg(void);
int tisp_sdns_sp_ud_v2_v1_coef_w_wei_opt_cfg(void);
int tisp_sdns_sp_ud_w_stren_cfg(void);
int tisp_sdns_sp_ud_w_limit_b_wei_opt_cfg(void);
int tisp_sdns_sp_ud_b_stren_cfg(void);
int tisp_sdns_sp_ud_b_limit_srd_ll_hl_flat_cfg(void);
int tisp_sdns_sp_ud_stren_shift_opt_cfg(void);
int tisp_sdns_sp_uu_np_array_cfg(void);
int tisp_sdns_sp_d_w_wei_np_array_cfg(void);
int tisp_sdns_sp_d_b_wei_np_array_cfg(void);
int tisp_sdns_sp_ud_w_wei_np_array_cfg(void);
int tisp_sdns_sp_ud_b_wei_np_array_cfg(void);
int tisp_sdns_intp(u32 gain);
int tisp_sdns_all_reg_refresh(u32 gain);
int tisp_sdns_intp_reg_refresh(u32 gain);
int tisp_sdns_par_refresh(u32 gain, u32 step, int update);
int tisp_sdns_refresh(u32 gain);
int tisp_s_sdns_ratio(u32 ratio);
int tisp_sdns_wdr_en(int en);
int tiziano_sdns_params_refresh(void);
int tiziano_sdns_dn_params_refresh(void);
int tiziano_sdns_init(void);

/* tiziano-sharpen.c */
int tisp_y_sp_sl_exp_cfg(void);
int tisp_y_sp_std_scope_cfg(void);
int tisp_y_sp_uu_cfg(void);
int tisp_y_sp_fl_thres_cfg(void);
int tisp_y_sp_v1_v2_coef_cfg(void);
int tisp_y_sp_w_b_ll_cfg(void);
int tisp_y_sp_uu_w_b_wei_cfg(void);
int tisp_y_sp_w_b_sl_cfg(void);
int tisp_y_sp_uu_fl_sl_cfg(void);
int tisp_sharpen_intp(u32 gain);
int tisp_sharpen_all_reg_refresh(u32 gain);
int tisp_sharpen_intp_reg_refresh(u32 gain);
int tisp_sharpen_par_refresh(u32 gain, u32 step, int update);
int tisp_sharpen_refresh(u32 gain);
int tisp_sharpen_wdr_en(int en);
int tiziano_sharpen_params_refresh(void);
int tiziano_sharpen_dn_params_refresh(void);
int tiziano_sharpen_init(void);

/* tiziano-ydns.c */
int tisp_ydns_param_cfg(void);
int tisp_ydns_intp(u32 gain);
int tisp_ydns_all_reg_refresh(u32 gain);
int tisp_ydns_intp_reg_refresh(u32 gain);
int tisp_ydns_par_refresh(u32 gain, u32 step);
int tisp_ydns_gain_update(u32 gain);
int tisp_ydns_refresh(u32 gain);
int tiziano_ydns_params_refresh(void);
int tiziano_ydns_dn_params_refresh(void);
int tiziano_ydns_init(void);

#endif /* __TIZIANO_FILTERS_H__ */
