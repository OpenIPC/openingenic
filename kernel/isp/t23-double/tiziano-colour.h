/*
 * The colour modules of the T23 ISP: colour correction (ccm), brightness, contrast,
 * saturation and hue (bcsh), the hue and saturation tables (clm), and the range
 * of the RGB to YUV conversion (csccr).
 *
 * "vi" is the sensor's index; the values are kept per sensor, and the
 * functions *_all_reg_cfg() and the like write one sensor's before each of its
 * pictures.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_COLOUR_H__
#define __TIZIANO_COLOUR_H__

#include <linux/types.h>
#include "tiziano-api.h"
#include "tiziano-core.h"

/* tiziano-ccm.c */
void cm_control(const s32 *ccm, u32 sat, s32 *out);
int tiziano_ccm_lut_parameter(u8 vi, const u32 *par);
void jz_isp_ccm_reg2par(s32 *par, const u32 *reg);
void jz_isp_ccm_para2reg(u32 *reg, const s32 *par);
void jz_isp_ccm_parameter_convert(u8 vi);
void tiziano_ct_ccm_interpolation(u8 vi, u32 ct, u32 thres);
int jz_isp_ccm(u8 vi);
int tisp_ccm_all_reg_cfg(u8 vi);
int tisp_ccm_ev_update(u8 vi, u64 val);
int tisp_ccm_ct_update(u8 vi, u64 val);
int tiziano_ccm_params_refresh(u8 vi);
int tisp_ccm_wdr_en(u8 vi, int en);
int tiziano_ccm_dn_params_refresh(u8 vi);
int tisp_ccm_init(u8 vi);
void tisp_ccm_get_attr(u8 vi, struct tisp_matrix_attr *attr);
int tisp_ccm_set_attr(u8 vi, const struct tisp_matrix_attr *attr);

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

/* tiziano-bcsh.c */
int tiziano_bcsh_lut_parameter(u8 vi, struct tisp_bcsh_regs r);
void tiziano_bcsh_dump2(struct tisp_bcsh_regs r);
void tiziano_bcsh_dump(void);
void tiziano_bcsh_reg2para(s32 *par, const u32 *reg);
void tiziano_bcsh_para2reg(u32 *reg, const s32 *par);
void tiziano_bcsh_Tccm_Comp2Orig(u8 vi);
void tiziano_ct_bcsh_interpolation(u8 vi, u32 ct);
int tisp_bcsh_all_reg_cfg(u8 vi);
void tiziano_bcsh_Tccm_RGBYUV(u8 vi, s32 *out, const s32 *to_yuv, const s32 *ccm, const s32 *to_rgb);
void tiziano_bcsh_Tccm_RGB2YUV(u8 vi, u32 *out, const s32 *ccm);
void tiziano_bcsh_Toffset_RGBYUV(s32 *out, const s32 *m, const s32 *in);
void tiziano_bcsh_Toffset_RGB2YUV(u8 vi, u32 *out, const u32 *rgb);
u32 tiziano_bcsh_StrenCal(u32 x, u32 x0, u32 x1, u32 y0, u32 y1, int falling);
void tiziano_bcsh_TransitParam(u8 vi);
int tiziano_bcsh_update(u8 vi);
int tisp_bcsh_ev_update(u8 vi, u64 val);
int tisp_bcsh_ct_update(u8 vi, u64 val);
int tisp_bcsh_wdr_en(u8 vi, int en);
int tiziano_bcsh_params_refresh(u8 vi);
int tiziano_bcsh_dn_params_refresh(u8 vi);
int tisp_bcsh_init(u8 vi);
int tisp_bcsh_set_mjpeg_contrast(u8 vi, u8 mode, u8 low, u8 high);
int tisp_bcsh_brightness(u8 vi, u8 val);
int tisp_bcsh_contrast(u8 vi, u8 val);
int tisp_bcsh_saturation(u8 vi, u8 val);
int tisp_bcsh_s_hue(u8 vi, u8 val);
int tisp_bcsh_g_brightness(u8 vi);
int tisp_bcsh_g_contrast(u8 vi);
int tisp_bcsh_g_saturation(u8 vi);
int tisp_bcsh_g_hue(u8 vi, u8 *val);
void tisp_bcsh_get_attr(u8 vi, struct tisp_matrix_attr *attr);
int tisp_bcsh_set_attr(u8 vi, const struct tisp_matrix_attr *attr);
int tisp_bcsh_s_rgb_coefft(u8 vi, const u16 *offset);
int tisp_bcsh_g_rgb_coefft(u8 vi, u16 *offset);

/* tiziano-clm.c */
int system_reg_write_clm(int enable, u32 reg, u32 value);
void clm_lut2reg(const u16 *s, const u8 *h, u32 *s_reg, u32 *h_reg);
void tisp_clm_set_all_reg_cfg(u8 vi);
int tiziano_set_parameter_clm(u8 vi);
int tiziano_clm_params_refresh(u8 vi);
int tiziano_clm_dn_params_refresh(u8 vi);
int tisp_clm_init(u8 vi);

/* the ranges of luma and chroma before and after the conversion, as the user sees them */
struct tisp_csccr_attr {
	u32 mode;
	u8 in_y_min, in_y_max;
	u8 out_y_min, out_y_max;
	u8 in_uv_min, in_uv_max;
	u8 out_uv_min, out_uv_max;
};

enum tisp_csccr_mode {
	TISP_CSCCR_DEFAULT,
	TISP_CSCCR_STRETCH,
	TISP_CSCCR_COMPRESS,
	TISP_CSCCR_MODE_NUM,
	/* any other: the ranges are the user's own */
};

/* tiziano-csccr.c */
void tisp_csccr_print_para(void);
void tisp_csccr_para_refresh_by_mode(u32 mode, u8 is_attr, void *out);
void tisp_csccr_write_reg(u8 vi);
int tisp_csccr_update_para(u8 vi);
int tisp_csccr_sync_api_para(u8 vi, int to_api);
int tisp_csccr_init(u8 vi);
int tisp_csccr_api_set(u8 vi, const struct tisp_csccr_attr *attr);
int tisp_csccr_api_get(u8 vi, struct tisp_csccr_attr *attr);

#endif /* __TIZIANO_COLOUR_H__ */
