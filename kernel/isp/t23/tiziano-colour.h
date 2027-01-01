/*
 * The colour modules of the T23 ISP: gamma, colour correction (ccm), brightness,
 * contrast, saturation and hue (bcsh), the hue and saturation tables (clm), the
 * RGB to YUV conversion (csc) and the range of its result (csccr).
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

/* ---- matrices and tables by colour temperature ---- */

/* a light's own matrix holds this far around its colour temperature */
#define CT_DELTA	200

/*
 * The colour temperature's place in a list of n lights: 2 * i at light i,
 * 2 * i + 1 between lights i and i + 1.  "last" is for lists out of order.
 */
static inline int ct_list_part(u32 ct, const u32 *list, int n, int last)
{
	int i;

	if (ct <= list[0] + CT_DELTA)
		return 0;
	for (i = 1; i < n - 1; i++)
		if (ct + CT_DELTA >= list[i] && ct <= list[i] + CT_DELTA)
			return 2 * i;
	if (ct + CT_DELTA >= list[n - 1])
		return 2 * (n - 1);
	for (i = 1; i < n; i++) {
		if (ct + CT_DELTA < list[i])
			return 2 * i - 1;
		if (ct <= list[i] + CT_DELTA)
			break;
	}
	return last;
}

/* sorts four lights and moves them apart, so that there is room between them */
int ct_list_sort(u32 *list);

/* tiziano-gamma.c */
int tiziano_gamma_lut_parameter(void);
int tiziano_gamma_params_refresh(void);
int tiziano_gamma_dn_params_refresh(void);
int tiziano_gamma_init(void);
int tisp_gamma_wdr_en(int enable);
int tisp_api_gamma_param_set(int dev, const void *lut);
int tisp_api_gamma_param_get(int dev, void *lut, int *size);

/* tiziano-ccm.c */
void cm_control(const s32 *ccm, u32 sat, s32 *out);
int tisp_ccm_sort_ct_list(u32 *list);
int tiziano_ccm_lut_parameter(const u32 *par);
void jz_isp_ccm_reg2par(s32 *par, const u32 *reg);
void jz_isp_ccm_para2reg(u32 *reg, const s32 *par);
void jz_isp_ccm_parameter_convert(void);
void tiziano_ct_ccm_interpolation(u32 ct);
int jz_isp_ccm(void);
int tisp_ccm_ev_update(u32 ev);
int tisp_ccm_ct_update(u32 ct);
int tiziano_ccm_params_refresh(void);
int tisp_ccm_wdr_en(int en);
int tiziano_ccm_dn_params_refresh(void);
int tiziano_ccm_init(void);
void tisp_ccm_get_attr(int dev, struct tisp_matrix_attr *attr);
int tisp_ccm_set_attr(int dev, const struct tisp_matrix_attr *attr);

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
int tisp_bcsh_sort_ct_list(u32 *list);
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
int tisp_bcsh_set_mjpeg_contrast(int dev, u8 mode, u8 low, u8 high);
int tisp_bcsh_brightness(int dev, u8 val);
int tisp_bcsh_contrast(int dev, u8 val);
int tisp_bcsh_saturation(int dev, u8 val);
int tisp_bcsh_s_hue(int dev, u8 val);
int tisp_bcsh_g_brightness(int dev);
int tisp_bcsh_g_contrast(int dev);
int tisp_bcsh_g_saturation(int dev);
int tisp_bcsh_g_hue(int dev, u8 *val);
void tisp_bcsh_get_attr(int dev, struct tisp_matrix_attr *attr);
int tisp_bcsh_set_attr(int dev, const struct tisp_matrix_attr *attr);
int tisp_bcsh_s_rgb_coefft(int dev, const u16 *offset);
int tisp_bcsh_g_rgb_coefft(int dev, u16 *offset);

/* tiziano-clm.c */
s64 tisp_round_int64(s64 val, int shift);
int tisp_clm_sort_ct_list(u32 *list);
int system_reg_write_clm(int enable, u32 reg, u32 value);
void clm_lut2reg(const u16 *s, const u8 *h, u32 *s_reg, u32 *h_reg);
int tiziano_set_parameter_clm(void);
int tiziano_clm_params_refresh(void);
int tiziano_clm_dn_params_refresh(void);
s16 tisp_clm_itp(s16 a, s16 b, int ratio);
int tisp_clm_interp_by_ct(int dev, u32 ct, u8 force);
int tisp_clm_ct_update(int dev, u32 ct);
int tiziano_clm_init(void);

enum tisp_csc_version {
	TISP_CSC_BT601_FULL,
	TISP_CSC_BT601_CLIP,
	TISP_CSC_BT709_FULL,
	TISP_CSC_BT709_CLIP,
	TISP_CSC_MANUAL,
};

/* tiziano-csc.c */
int tisp_set_csc_version(int dev, u8 version);
int tisp_set_user_csc(int dev, const struct tisp_csc *csc);
void tisp_get_current_csc(int dev, u32 *version, struct tisp_csc *csc);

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
void tisp_csccr_write_reg(void);
int tisp_csccr_update_para(void);
int tisp_csccr_sync_api_para(int to_api);
int tiziano_csccr_init(void);
int tisp_csccr_api_set(const struct tisp_csccr_attr *attr);
int tisp_csccr_api_get(struct tisp_csccr_attr *attr);

#endif /* __TIZIANO_COLOUR_H__ */
