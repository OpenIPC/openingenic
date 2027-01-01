/*
 * The filter modules: demosaicing, sharpening, noise reduction, dead pixels,
 * lens distortion.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_FILTERS_H__
#define __TIZIANO_FILTERS_H__

#include <linux/types.h>
#include "include/tx-isp-debug.h"
#include "tiziano-core.h"

/* tiziano-dmsc.c */
int tisp_dmsc_out_opt_cfg(void);
int tisp_dmsc_uu_np_cfg(void);
int tisp_dmsc_sp_d_sigma_3_np_cfg(void);
int tisp_dmsc_sp_d_w_wei_np_cfg(void);
int tisp_dmsc_sp_d_b_wei_np_cfg(void);
int tisp_dmsc_sp_ud_w_wei_np_cfg(void);
int tisp_dmsc_sp_ud_b_wei_np_cfg(void);
int tisp_dmsc_dir_par_cfg(void);
int tisp_dmsc_uu_par_cfg(void);
int tisp_dmsc_alias_par_cfg(void);
int tisp_dmsc_nor_par_cfg(void);
int tisp_dmsc_sp_d_par_cfg(void);
int tisp_dmsc_sp_ud_par_cfg(void);
int tisp_dmsc_sp_alias_par_cfg(void);
int tisp_dmsc_rgb_alias_par_cfg(void);
int tisp_dmsc_fc_par_cfg(void);
int tisp_dmsc_intp(u32 gain);
int tisp_dmsc_all_reg_refresh(u32 gain);
int tisp_dmsc_intp_reg_refresh(u32 gain);
int tisp_dmsc_par_refresh(u32 gain, u32 step, int update);
int tisp_dmsc_refresh(u32 gain);
int tiziano_dmsc_params_refresh(void);
int tiziano_dmsc_dn_params_refresh(void);
int tiziano_dmsc_init(void);
extern u32 gain_thres;

/* tiziano-dpc.c */
int tisp_ctr_md_np_cfg(void);
int tisp_rdns_uu_np_cfg(void);
int tisp_rdns_g_lum_np_cfg(void);
int tisp_rdns_g_std_np_cfg(void);
int tisp_rdns_rb_lum_np_cfg(void);
int tisp_rdns_rb_std_np_cfg(void);
int tisp_dpc_s_par_cfg(void);
int tisp_dpc_d_par_cfg(void);
int tisp_ctr_par_cfg(void);
int tisp_rdns_par_cfg(void);
int tisp_dpc_intp(u32 gain);
int tisp_dpc_all_reg_refresh(u32 gain);
int tisp_dpc_intp_reg_refresh(u32 gain);
int tisp_dpc_par_refresh(u32 gain, u32 step, int update);
int tisp_dpc_refresh(u32 gain);
int tiziano_dpc_params_refresh(void);
int tiziano_dpc_dn_params_refresh(void);
int tiziano_dpc_init(void);

/* tiziano-hldc.c */
int tisp_hldc_con_par_cfg(void);
int tisp_hldc_par_refresh(int update);
int tiziano_hldc_params_refresh(void);
int tiziano_hldc_init(void);

/* tiziano-mdns.c */
int tisp_mdns_top_func_cfg(int enable);
int tisp_mdns_sta_func_cfg(u32 width, u32 height);
int tisp_mdns_y_3d_param_cfg(void);
int tisp_mdns_y_2d_param_cfg(void);
int tisp_mdns_y_adj_param_cfg(void);
int tisp_mdns_c_3d_param_cfg(void);
int tisp_mdns_c_2d_param_cfg(void);
int tisp_mdns_c_adj_param_cfg(void);
int tisp_mdns_intp(u32 gain);
int tisp_mdns_intp_reg_refresh(u32 gain);
int tisp_mdns_all_reg_refresh(u32 gain);
int tisp_mdns_par_refresh(u32 gain, u32 step, u32 width, u32 height);
int tisp_mdns_refresh(u32 gain);
int tiziano_mdns_params_refresh(void);
int tiziano_mdns_dn_params_refresh(void);
int tisp_mdns_bypass(int bypass);
int tiziano_mdns_init(u32 width, u32 height);

/* tiziano-sdns.c */
int tisp_sdns_top_func_cfg(void);
int tisp_sdns_y_param_cfg(void);
int tisp_sdns_c_param_cfg(void);
int tisp_sdns_intp(u32 gain);
int tisp_sdns_intp_reg_refresh(u32 gain);
int tisp_sdns_all_reg_refresh(u32 gain);
int tisp_sdns_par_refresh(u32 gain, u32 step);
int tisp_sdns_refresh(u32 gain);
int tiziano_sdns_params_refresh(void);
int tiziano_sdns_dn_params_refresh(void);
int tiziano_sdns_init(void);

/* tiziano-sharpen.c */
int tisp_sharpen_uu_np_cfg(void);
int tisp_sharpen_v1_sigma_np_cfg(void);
int tisp_sharpen_w_wei_np_cfg(void);
int tisp_sharpen_b_wei_np_cfg(void);
int tisp_sharpen_uu_par_cfg(void);
int tisp_sharpen_con_par_cfg(void);
int tisp_sharpen_intp(u32 gain);
int tisp_sharpen_all_reg_refresh(u32 gain);
int tisp_sharpen_intp_reg_refresh(u32 gain);
int tisp_sharpen_par_refresh(u32 gain, u32 step, int update);
int tisp_sharpen_refresh(u32 gain);
int tiziano_sharpen_params_refresh(void);
int tiziano_sharpen_dn_params_refresh(void);
int tiziano_sharpen_init(void);

#endif /* __TIZIANO_FILTERS_H__ */
