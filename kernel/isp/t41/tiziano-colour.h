/*
 * Tone, colour and geometry modules of the T41 ISP: the tone curve (lce), defog,
 * colour correction (ccm), the hue and saturation tables (clm), the RGB to YUV
 * conversion (csc), lens distortion correction (hldc), the RGB histogram (gsm)
 * and the test picture (tstp).
 *
 * "dev" is the sensor's number. The hardware has one pipeline: only the settings
 * in memory exist twice.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_COLOUR_H__
#define __TIZIANO_COLOUR_H__

#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/types.h>
#include <txx-funcs.h>
#include "tiziano-modules.h"

#define COLOUR_DEV_NUM	2

/* save the registers from first up to last for tisp_pm_cb.suspend */
static inline void colour_pm_save(u32 **buf, u32 first, u32 last)
{
	u32 reg;

	for (reg = first; reg <= last; reg += 4) {
		*(*buf)++ = reg;
		*(*buf)++ = system_reg_read(reg);
	}
}

static inline void colour_pm_clear(enum tisp_pm_module module)
{
	struct tisp_pm_cb *cb = &tpm_cb[module];

	if (cb->get_regsize)
		cb->get_regsize = NULL;
	if (cb->suspend)
		cb->suspend = NULL;
	if (cb->resume)
		cb->resume = NULL;
}

/* ---- csc ---- */

enum csc_version {
	CSC_VERSION_BT601_FULL,
	CSC_VERSION_BT601_LIMITED,
	CSC_VERSION_BT709_FULL,
	CSC_VERSION_BT709_LIMITED,
	CSC_VERSION_BT2020_FULL,
	CSC_VERSION_BT2020_LIMITED,
	CSC_VERSION_USER,
	CSC_VERSION_KEEP,		/* tisp_csc_api_set() stores it, no more */
};

struct csc_matrix {
	s32 coef[9];		/* 16 fraction bits */
	u8 offset[2];		/* of Y and of UV */
	u8 y_min;
	u8 y_max;
	u8 uv_min;
	u8 uv_max;
};

struct csc_info {
	u32 version;		/* enum csc_version */
	struct csc_matrix rgb2yuv;
	struct csc_matrix yuv2rgb;
};

/* the range conversion behind the scaler */
struct csccr_info {
	u32 mode;		/* 0 off, 1 stretch, 2 compress, 3: what follows */
	u8 y_in_min;
	u8 y_in_max;
	u8 y_out_min;
	u8 y_out_max;
	u8 uv_in_min;
	u8 uv_in_max;
	u8 uv_out_min;
	u8 uv_out_max;
};

int tisp_set_csc_version(int version);
void tisp_csc_yuv_dmo(void);
int tisp_csc_api_set(int dev, const struct csc_info *info);
int tisp_csc_api_get(int dev, struct csc_info *info);
int tisp_csccr_api_set(int dev, const struct csccr_info *info);
int tisp_csccr_api_get(int dev, struct csccr_info *info);

/* a coefficient's size, rounded without some of its fraction bits: the hardware knows the signs */
static inline u32 csc_coef(s32 coef, int bits)
{
	s64 v = tisp_round_int64(coef, bits);

	return v < 0 ? -v : v;
}

/* ---- lce ---- */

extern u32 wdr_lce_para;	/* set by wdr */

/* what tisp_lce_init() gets */
struct lce_size {
	u32 width;
	u32 height;
};

int tisp_lce_init(int dev, const struct lce_size *size);
int tisp_lce_deinit(int dev);
int tisp_lce_wdr_en(int dev, int enable);
int tisp_lce_dn_params_refresh(int dev);
int tisp_lce_tgain_update(int dev, u64 gain);
/* the block is about to be switched on or off */
void tisp_lce_top_change_state(int dev);
int tisp_lce_param_array_get(int dev, void *buf, u32 *size);
int tisp_lce_param_array_set(int dev, const void *buf);

/* ---- defog ---- */

/* what tisp_defog_init() gets */
struct defog_size {
	u32 width;
	u32 height;
};

int tisp_defog_init(int dev, const struct defog_size *size);
int tisp_defog_deinit(int dev);
int tisp_defog_wdr_en(int dev, int enable);
int tisp_defog_ev_update(int dev, u64 ev);
int tisp_defog_dn_params_refresh(int dev, int day, u32 width, u32 height);
void tisp_s_defog_ratio(int dev);
int tisp_defog_param_array_get(int dev, void *buf, u32 *size);
int tisp_defog_param_array_set(int dev, const void *buf);

/* ---- clm ---- */

int tisp_clm_init(int dev);
int tisp_clm_deinit(int dev);
int tisp_clm_ct_update(int dev, u64 ct);
int tisp_clm_dn_params_refresh(int dev);
int tisp_clm_refresh_by_csc(int dev);
int tisp_clm_param_array_get(int dev, void *buf, u32 *size);
int tisp_clm_param_array_set(int dev, const void *buf);

/* ---- ccm ---- */

/* the user's matrix, 16 fraction bits */
struct ccm_attr {
	s8 manual;		/* 1: use it */
	s8 sat_en;		/* with the saturation by the exposure */
	s32 matrix[9];
};

int tisp_ccm_init(int dev);
int tisp_ccm_deinit(int dev);
int tisp_ccm_wdr_en(int dev, int enable);
int tisp_ccm_dn_params_refresh(int dev);
int tisp_ccm_refresh_by_csc(int dev);
int tisp_ccm_ev_update(int dev, u64 ev);
int tisp_ccm_ct_update(int dev, u64 ct);
int tisp_ccm_param_array_get(int dev, void *buf, u32 *size);
int tisp_ccm_param_array_set(int dev, const void *buf);
int tisp_ccm_api_set(int dev, const struct ccm_attr *attr);
int tisp_ccm_api_get(int dev, struct ccm_attr *attr);

/* ---- hldc ---- */

struct hldc_attr {
	s16 strength;		/* 0..255, 128: off */
	s16 width;		/* of the picture, and its optical centre */
	s16 height;
	s16 centre_x;
	s16 centre_y;
};

/* what tisp_hldc_init() gets */
struct hldc_size {
	int width;
	int height;
};

int tisp_hldc_init(int dev, const struct hldc_size *size);
int tisp_hldc_deinit(int dev);
int tisp_hldc_dn_params_refresh(int dev);
int tisp_hldc_param_array_get(int dev, void *buf, u32 *size);
int tisp_hldc_param_array_set(int dev, const void *buf);
int tisp_hldc_set_attr(int dev, const struct hldc_attr *attr);
int tisp_hldc_get_attr(int dev, struct hldc_attr *attr);

/* ---- gsm ---- */

#define GSM_HIST_NUM	256
#define GSM_BIN_NUM	5

/* a histogram and its shares, of 65535, in five parts between the nodes */
struct gsm_hist {
	u32 hist[GSM_HIST_NUM];
	u32 bin[GSM_BIN_NUM];
	u8 node[GSM_BIN_NUM - 1];
	u8 zone_hor;
	u8 zone_ver;
};

/* what tisp_gsm_init() gets */
struct gsm_size {
	u32 width;
	u32 height;
};

int tisp_gsm_init(int dev, const struct gsm_size *size);
int tisp_gsm_api_set(int dev, const struct gsm_hist *hist);
int tisp_gsm_api_get(int dev, struct gsm_hist *hist);

/* ---- tstp ---- */

int tisp_tstp_init(int dev);
int tisp_tstp_deinit(int dev);
int tisp_tstp_param_array_get(int dev, void *buf, u32 *size);
int tisp_tstp_param_array_set(int dev, const void *buf);
/* vertical lines at x[], horizontal ones at y[] */
int tisp_tstp_mark1_func(u16 enable, u16 colour, u32 x_num, const u16 *x, u32 y_num, const u16 *y);
int tisp_tstp_mark2_func(u16 enable, u16 colour, u16 pos0, u16 pos1, u16 pos2, u16 pos3);

#endif /* __TIZIANO_COLOUR_H__ */
