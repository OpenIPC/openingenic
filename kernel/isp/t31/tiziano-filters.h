/*
 * The filter modules: demosaicing, noise reduction, sharpening, dead pixels,
 * colour matrices.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_FILTERS_H__
#define __TIZIANO_FILTERS_H__

#include <linux/types.h>
#include "include/tx-isp-debug.h"
#include "tiziano-api.h"
#include "tiziano-math.h"

/* saturation applied to a colour matrix; in the WDR code */
void cm_control(const s32 *ccm, u32 sat, s32 *out);

/* what tiziano_bcsh_lut_parameter() writes to the hardware */
struct tisp_bcsh_regs {
	u32 *clip;
	u32 *clip1;
	u32 *clip2;
	u32 *offset0;
	u32 *offset1;
	u32 *C;			/* contrast curve: [0] on, x low, x high, y low, y high */
	u32 *Cslope0;
	u32 *Cslope1;
	u32 *Cslope2;
	u32 *Sthres;
	u32 *Svalue;
	u32 *Sstep;
	u32 *HMatrix;
	u32 *HDP;
	u32 *HDPslope;
	u32 *HBP;
	u32 *HBPslope;
	u32 *HLSP;
	u32 *HLSPslope;
};

enum tisp_csc_version {
	TISP_CSC_BT601_FULL,
	TISP_CSC_BT601_CLIP,
	TISP_CSC_BT709_FULL,
	TISP_CSC_BT709_CLIP,
	TISP_CSC_MANUAL,
};

/* tiziano-bcsh.c */
int tiziano_bcsh_lut_parameter(struct tisp_bcsh_regs r);
void tiziano_bcsh_dump2(struct tisp_bcsh_regs r);
void tiziano_bcsh_dump(void);
void tiziano_bcsh_reg2para(s32 *par, const u32 *reg);
void tiziano_bcsh_para2reg(u32 *reg, const s32 *par);
void tiziano_bcsh_Tccm_Comp2Orig(void);
void tiziano_ct_bcsh_interpolation(u32 ct);
void tiziano_bcsh_Tccm_RGBYUV(s32 *out, const s32 *to_yuv, const s32 *ccm, const s32 *to_rgb);
void tiziano_bcsh_Tccm_RGB2YUV(u32 *out, const s32 *ccm);
void tiziano_bcsh_Toffset_RGBYUV(s32 *out, const s32 *m, const s32 *in);
void tiziano_bcsh_Toffset_RGB2YUV(u32 *out, const u32 *rgb);
u32 tiziano_bcsh_StrenCal(u32 x, u32 x0, u32 x1, u32 y0, u32 y1, int falling);
void tiziano_bcsh_TransitParam(void);
int tiziano_bcsh_update(void);
int tisp_bcsh_ev_update(u32 ev);
int tisp_bcsh_ct_update(u32 ct);
int tisp_bcsh_wdr_en(int en);
int tiziano_bcsh_params_refresh(void);
int tiziano_bcsh_dn_params_refresh(void);
int tiziano_bcsh_init(void);
int tisp_bcsh_set_mjpeg_contrast(u8 mode, u8 low, u8 high);
int tisp_bcsh_brightness(u8 val);
int tisp_bcsh_contrast(u8 val);
int tisp_bcsh_saturation(u8 val);
int tisp_bcsh_s_hue(u8 val);
int tisp_bcsh_g_brightness(void);
int tisp_bcsh_g_contrast(void);
int tisp_bcsh_g_saturation(void);
int tisp_bcsh_g_hue(u8 *val);
void tisp_bcsh_get_attr(struct tisp_matrix_attr *attr);
int tisp_bcsh_set_attr(const struct tisp_matrix_attr *attr);
int tisp_bcsh_s_rgb_coefft(const u16 *offset);
int tisp_bcsh_g_rgb_coefft(u16 *offset);

/* tiziano-ccm.c */
int tiziano_ccm_lut_parameter(const u32 *par);
void jz_isp_ccm_reg2par(s32 *par, const u32 *reg);
void jz_isp_ccm_para2reg(u32 *reg, const s32 *par);
void jz_isp_ccm_parameter_convert(void);
void tiziano_ct_ccm_interpolation(u32 ct, u32 thres);
int jz_isp_ccm(void);
int tisp_ccm_ev_update(u32 ev);
int tisp_ccm_ct_update(u32 ct);
int tiziano_ccm_params_refresh(void);
int tisp_ccm_wdr_en(int en);
int tiziano_ccm_dn_params_refresh(void);
int tiziano_ccm_init(void);
void tisp_ccm_get_attr(struct tisp_matrix_attr *attr);
int tisp_ccm_set_attr(const struct tisp_matrix_attr *attr);

/* tiziano-clm.c */
int system_reg_write_clm(int enable, u32 reg, u32 value);
void clm_lut2reg(const u16 *s, const u8 *h, u32 *s_reg, u32 *h_reg);
int tiziano_set_parameter_clm(void);
int tiziano_clm_params_refresh(void);
int tiziano_clm_dn_params_refresh(void);
int tiziano_clm_init(void);

/* tiziano-csc.c */
int tisp_set_csc_version(u8 version);
int tisp_set_user_csc(const struct tisp_csc *csc);
void tisp_get_current_csc(u32 *version, struct tisp_csc *csc);

/* tiziano-dmsc.c */
int tisp_dmsc_out_opt_cfg(void);
int tisp_dmsc_uu_par_cfg(void);
int tisp_dmsc_alias_par_cfg(void);
int tisp_dmsc_uu_np_cfg(void);
int tisp_dmsc_sp_d_sigma_3_np_cfg(void);
int tisp_dmsc_sp_d_w_wei_np_cfg(void);
int tisp_dmsc_sp_d_b_wei_np_cfg(void);
int tisp_dmsc_sp_ud_w_wei_np_cfg(void);
int tisp_dmsc_sp_ud_b_wei_np_cfg(void);
int tisp_dmsc_dir_par_cfg(void);
int tisp_dmsc_nor_par_cfg(void);
int tisp_dmsc_sp_d_par_cfg(void);
int tisp_dmsc_sp_ud_par_cfg(void);
int tisp_dmsc_sp_alias_par_cfg(void);
int tisp_dmsc_rgb_alias_par_cfg(void);
int tisp_dmsc_fc_par_cfg(void);
int tisp_dmsc_deir_par_cfg(void);
int tisp_dmsc_awb_gain_par_cfg(void);
int tisp_dmsc_deir_rgb_par_cfg(void);
int tisp_dmsc_d_ud_ns_par_cfg(void);
int tisp_dmsc_intp(u32 gain);
int tisp_dmsc_all_reg_refresh(u32 gain);
int tisp_dmsc_intp_reg_refresh(u32 gain);
int tisp_dmsc_par_refresh(u32 gain, u32 step, int update);
int tisp_dmsc_refresh(u32 gain);
int tisp_dmsc_wdr_en(int en);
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
void tisp_g_dpc_str_internal(u32 *ratio);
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
int tisp_mdns_wdr_en(int en);
int tiziano_mdns_params_refresh(void);
int tiziano_mdns_dn_params_refresh(void);
int tiziano_mdns_init(int width, int height);

/* tiziano-rdns.c */
int tisp_rdns_awb_gain_par_cfg(void);
int tisp_rdns_opt_cfg(void);
int tisp_rdns_slope_cfg(void);
int tisp_rdns_thres_par_cfg(void);
int tisp_rdns_gray_np_par_cfg(void);
int tisp_rdns_text_np_par_cfg(void);
int tisp_rdns_lum_np_par_cfg(void);
int tisp_rdns_std_np_par_cfg(void);
int tisp_rdns_sl_par_cfg(void);
int tisp_rdns_intp(u32 gain);
int tisp_rdns_all_reg_refresh(u32 gain);
int tisp_rdns_intp_reg_refresh(u32 gain);
int tisp_rdns_par_refresh(u32 gain, u32 step, int update);
int tisp_rdns_gain_update(u32 gain);
int tisp_rdns_refresh(u32 gain);
int tisp_rdns_awb_gain_updata(u32 rgain, u32 bgain);
int tisp_rdns_wdr_en(int en);
int tiziano_rdns_params_refresh(void);
int tiziano_rdns_dn_params_refresh(void);
int tiziano_rdns_init(void);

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
