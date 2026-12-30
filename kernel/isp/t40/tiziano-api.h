/*
 * The settings of the T40 ISP firmware, as the driver's tuning interface uses
 * them.  Most structures are the application library's.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_API_H__
#define __TIZIANO_API_H__

#include "tiziano-core.h"

#define TISP_ZONE_NUM	(15 * 15)

/* AE, histograms, AWB */
struct tisp_statis_location {
	u32 start_h;
	u32 start_v;
	u8 node_h;		/* number of zones */
	u8 node_v;
};

struct tisp_ae_statis_config {
	u32 enable;
	struct tisp_statis_location location;
	u32 hist_domain;	/* the histogram's source: 0 the raw picture, 1 YUV */
	u8 hist_thresholds[4];
};

struct tisp_awb_statis_config {
	u32 enable;
	struct tisp_statis_location location;
	u32 mode;
};

struct tisp_af_ldg {
	u8 th_low1;
	u8 th_low2;
	u16 slope_low;
	u8 gain_low;
	u8 th_high1;
	u8 th_high2;
	u16 slope_high;
	u8 gain_high;
};

struct tisp_af_statis_config {
	u32 enable;
	struct tisp_statis_location location;
	u8 metrics_shift;
	u16 delta;
	u16 theta;
	u16 hilight_th;
	u16 alpha_alt;
	u16 belta_alt;
	u8 ldg_enable[4];
	struct tisp_af_ldg ldg[4];	/* of the filters FIR0, FIR1, IIR0, IIR1 */
};

struct tisp_statis_config {
	struct tisp_ae_statis_config ae;
	struct tisp_awb_statis_config awb;	/* 0x18 */
	struct tisp_af_statis_config af;	/* 0x2c */
};

/* what AF gets of tisp_af_statis_config */
struct tisp_af_config {
	u32 fv;			/* read only, as fv_alt: the sharpness */
	u32 fv_alt;
	u8 enable;
	u8 metrics_shift;
	u16 delta;
	u16 theta;
	u16 hilight_th;
	u16 alpha_alt;
	u8 start_h;
	u8 start_v;
	u8 node_h;
	u8 node_v;
	u16 belta_alt;
	u8 ldg_enable[4];
	struct tisp_af_ldg ldg[4];
};

/* a histogram: 256 counts, and the counts between the thresholds */
struct tisp_hist_bins {
	u32 bin[256];
	u16 total[5][2];	/* only the first of each two is used */
	u8 thresholds[4];
	u32 reserved;
};

struct tisp_ae_weight_attr {
	u32 roi_enable;
	u32 weight_enable;
	u8 roi[TISP_ZONE_NUM];
	u8 weight[TISP_ZONE_NUM];
};

/* one kind of exposure: gains log2 .16 */
struct tisp_expr_modes {
	u32 integration_time;
	u32 again;
	u32 dgain;
	u32 isp_dgain;
};

struct tisp_expr_values {
	u32 integration_time;	/* in the unit of the attribute */
	u32 again;
	u32 dgain;
	u32 isp_dgain;
};

struct tisp_expr_attr {
	u32 manual;
	struct tisp_expr_modes mode;
	struct tisp_expr_values now;
	struct tisp_expr_modes min_mode;	/* which limits are the user's */
	struct tisp_expr_modes max_mode;
	struct tisp_expr_values min;
	struct tisp_expr_values max;
};

struct tisp_ae_exprinfo {
	u32 unit;		/* of the integration times: 0 lines, 1 microseconds */
	struct tisp_expr_attr expr;
	struct tisp_expr_attr expr_short;	/* 0x68, with WDR */
	u32 tgain_db;
	u32 tgain_db_short;
	u32 ev;
	u32 ev_log2;
};

enum tisp_ae_scence_mode {
	TISP_AE_SCENCE_AUTO	= 0,
	TISP_AE_SCENCE_DISABLE	= 1,
	TISP_AE_SCENCE_ROI	= 2,
	TISP_AE_SCENCE_GLOBAL	= 3,
};

struct tisp_ae_scence_attr {
	u32 hlc_mode;		/* high light: enum tisp_ae_scence_mode, as the next ones */
	u8 hlc_strength;
	u32 blc_mode;		/* back light */
	u8 blc_strength;
	u32 comp_mode;		/* brightness wanted, 0x80 is normal */
	u32 comp;
	u32 start_mode;		/* first exposure */
	u32 start_ev;
	u32 luma;
	u32 scene_luma;
	u8 stable;
	u32 target;
	u32 mean;
};

struct tisp_antiflick_attr {
	u32 mode;		/* 0 off, 1 fixed, 2 automatic */
	u8 hz;
};

struct tisp_face_attr {
	u32 enable;
	u32 left;
	u32 top;
	u32 right;
	u32 bottom;
	u32 target;
};

struct tisp_wb_gain {
	u32 rgain;
	u32 bgain;
};

struct tisp_wb_mode {
	u32 mode;		/* 0 automatic, 1 manual, 2..8 kinds of light, 9 a colour tendency */
	struct tisp_wb_gain gain;	/* the user's */
	struct tisp_wb_gain statis;	/* only for get, up to the end */
	struct tisp_wb_gain global;
};

struct tisp_wb_custom {
	u32 enable;
	struct tisp_wb_gain gain[3];	/* high, medium and low colour temperature */
	u32 ct_node[4];
};

struct tisp_wb_attr {
	u32 mode;
	struct tisp_wb_gain gain;
	u32 freeze;
	u32 ct;
	struct tisp_wb_custom custom;
	u32 start_enable;
	struct tisp_wb_gain start;
};

struct tisp_wb_global_statis {
	struct tisp_wb_gain weighted;
	struct tisp_wb_gain global;
};

struct tisp_af_metric {
	u32 fv;
	u32 fv_alt;
	u8 frame_num;
	u32 wl;
	u32 wh;
};

/* a colour matrix of the user's, for all lights */
struct tisp_matrix_attr {
	u8 manual;
	u8 sat_en;
	s32 matrix[9];
};

struct tisp_csc_attr {
	u32 version;		/* TISP_CSC_USER: what follows is used */
	s32 coef[9];		/* rows Y, U, V; 10 fraction bits */
	u8 y_offset;
	u8 uv_offset;
	u8 uv_min;
	u8 uv_max;
	u8 y_min;
	u8 y_max;
	u8 reserved[46];
};
#define TISP_CSC_USER	4

struct tisp_gamma_attr {
	u32 type;		/* 0 default, 1 sRGB, 2 HDR, 3 the user's */
	u16 lut[129];
};

/* the lens distortion's correction */
struct tisp_hldc_attr {
	s16 strength;
	s16 width;
	s16 height;
	s16 center_w;
	s16 center_h;
};

struct tisp_fixed_contrast {
	u8 mode;
	u8 range_low;
	u8 range_high;
};

/* how strong a filter is: 128 is normal */
enum tisp_ratio_id {
	TISP_RATIO_SDNS,
	TISP_RATIO_MDNS,
	TISP_RATIO_DRC,
	TISP_RATIO_DPC,
	TISP_RATIO_DEFOG,
	TISP_RATIO_USED,
	TISP_RATIO_NUM = 16,
};

struct tisp_ratio {
	u32 enable;
	u8 ratio;
};

struct tisp_module_ratio {
	struct tisp_ratio ratio[TISP_RATIO_NUM];
};

/* the part of the picture that the channels show */
struct tisp_autozoom {
	s32 enable[TISP_CHANNEL_NUM];
	s32 x[TISP_CHANNEL_NUM];
	s32 y[TISP_CHANNEL_NUM];
	s32 width[TISP_CHANNEL_NUM];
	s32 height[TISP_CHANNEL_NUM];
};

/* what lies over the pictures */
struct tisp_colour {
	u8 reserved;
	u8 r;
	u8 g;
	u8 b;
};

struct tisp_mask {
	u8 enable;
	u16 top;
	u16 left;
	u16 width;
	u16 height;
	u32 type;		/* 0 RGB, 1 YUV; not used */
	struct {
		u8 reserved[3];
		u8 r;
		u8 g;
		u8 b;
		u8 reserved1[2];
	} colour;
};

struct tisp_mask_attr {
	struct tisp_mask mask[3][4];	/* by channel */
};

struct tisp_osd_pic {
	u8 enable;
	u16 left;
	u16 top;
	u16 width;
	u16 height;
	char *image;		/* a file's name, or the picture */
	u32 image_type;		/* TISP_OSD_* */
	u16 stride;		/* bytes */
};
#define TISP_OSD_FILE	0
#define TISP_OSD_ARRAY	1

struct tisp_osd_channel {
	u32 type;		/* 0 ARGB8888, 1 ARGB1555 */
	u32 order;		/* of the colours */
	u32 pixel_alpha_disable;
	struct tisp_osd_pic pic[8];
};

struct tisp_osd_attr {
	struct tisp_osd_channel ch[2];
};

struct tisp_osd_single_attr {
	s32 channel;
	s32 num;
	u32 type;
	u32 order;
	u32 pixel_alpha_disable;
	struct tisp_osd_pic pic;
};

struct tisp_draw {
	u32 type;		/* enum tisp_draw_type */
	u32 colour_type;
	u8 enable;
	u16 x0;
	u16 y0;
	u16 x1;
	u16 y1;
	u8 reserved[3];
	u8 r;
	u8 g;
	u8 b;
	u8 width;
	u8 alpha;
	u16 corner;
};

struct tisp_draw_attr {
	struct tisp_draw draw[2][16];	/* by channel */
};

/* bit N of "mask" is clear: the frames N of each "num" + 1 are dropped */
struct tisp_frame_drop {
	u32 enable;
	u8 num;
	u32 mask;
};

struct tisp_scaler_level {
	u8 channel;
	u32 mode;		/* 0: the hardware's coefficients, 1 by "level" */
	u8 level;		/* 0..128 */
};

/* the user's settings, for the queries; there while the tuning interface is open */
struct tisp_tuning_attr {
	u8 saturation[TISP_DEV_NUM];
	u8 contrast[TISP_DEV_NUM];
	u8 sharpness[TISP_DEV_NUM];
	u8 brightness[TISP_DEV_NUM];
	u8 hue[TISP_DEV_NUM];
	struct tisp_ae_exprinfo expr[TISP_DEV_NUM];		/* 0x010 */
	struct tisp_ae_scence_attr scence[TISP_DEV_NUM];	/* 0x2a4 */
	struct tisp_module_ratio ratio[TISP_DEV_NUM];		/* 0x340 */
	struct tisp_statis_config statis[2];			/* 0x4c0 */
	struct tisp_wb_attr wb[TISP_DEV_NUM];			/* 0x5b8 */
	struct tisp_ae_weight_attr ae_weight[TISP_DEV_NUM];	/* 0x69c */
	struct tisp_wb_custom wb_custom[TISP_DEV_NUM];		/* 0xc00 */
	struct tisp_antiflick_attr antiflick[TISP_DEV_NUM];	/* 0xc84 */
	struct tisp_bin_info bin[2];				/* 0xc9c */
};
extern struct tisp_tuning_attr *tisp_tattr;

int tisp_enable_tuning(void);
void tisp_disable_tuning(void);
void tisp_free_tuning(void);
/* never NULL: neutral settings while the tuning device is closed */
struct tisp_tuning_attr *tisp_get_tuning(void);

int tisp_day_or_night_s_ctrl(int dev, int mode);
int tisp_day_or_night_g_ctrl(int dev);
int tisp_s_module_control(int dev, u32 bypass);
void tisp_g_module_control(int dev, u32 *bypass);
int tisp_hv_flip_enable(int dev, int mode);
void tisp_hv_flip_get(void);
int tisp_set_fps(int dev, int fps);
int tisp_s_wdr_en(int dev, int enable);
int tisp_g_wdr_en(int *enable);
int tisp_set_wdr_output_mode(int dev, const u32 *mode);
int tisp_get_wdr_output_mode(int dev, u32 *mode);
int tisp_switch_bin(int dev, struct tisp_bin_switch *bin);

void tisp_set_brightness(int dev, u8 value);
void tisp_set_sharpness(int dev, u8 value);
void tisp_set_saturation(int dev, u8 value);
void tisp_set_contrast(int dev, u8 value);
void tisp_set_bcsh_hue(int dev, u8 value);
int tisp_set_csc_attr(int dev, const struct tisp_csc_attr *attr);
void tisp_get_csc_attr(int dev, struct tisp_csc_attr *attr);
int tisp_g_ccm_attr(int dev, struct tisp_matrix_attr *attr);
int tisp_s_ccm_attr(int dev, struct tisp_matrix_attr *attr);
int tisp_s_Gamma(int dev, const struct tisp_gamma_attr *attr);
int tisp_g_Gamma(int dev, struct tisp_gamma_attr *attr);
int tisp_s_fixed_contrast_attr(int dev, const struct tisp_fixed_contrast *attr);
int tisp_s_module_ratio_attr(int dev, const struct tisp_module_ratio *attr);
int tisp_g_module_ratio_attr(int dev, struct tisp_module_ratio *attr);
int tisp_s_hldc_attr(int dev, const struct tisp_hldc_attr *attr);
int tisp_g_hldc_attr(int dev, struct tisp_hldc_attr *attr);

int tisp_s_antiflick(int dev, const struct tisp_antiflick_attr *attr, int day_night);
int tisp_g_antiflick(int dev, struct tisp_antiflick_attr *attr);
int tisp_get_antiflicker_step(int dev, void *steps, u16 *num);
void tisp_get_ae_tgain(int dev, u32 *tgain);
int tisp_s_ae_scence_attr(int dev, const struct tisp_ae_scence_attr *attr);
int tisp_g_ae_scence_attr(int dev, struct tisp_ae_scence_attr *attr);
int tisp_s_ae_exprinfo_attr(int dev, const struct tisp_ae_exprinfo *info);
int tisp_g_ae_exprinfo_attr(int dev, struct tisp_ae_exprinfo *info);
int tisp_s_ae_weight_attr(int dev, const struct tisp_ae_weight_attr *attr);
int tisp_g_ae_weight_attr(int dev, struct tisp_ae_weight_attr *attr);
int tisp_g_ae_statis_attr(int dev, u8 *statis);
int tisp_ae_face_get(int dev, struct tisp_face_attr *face);
int tisp_ae_face_set(int dev, const struct tisp_face_attr *face);
void tisp_ae_algo_deinit(int dev);

int tisp_s_awb_attr(int dev, const struct tisp_wb_attr *attr);
int tisp_g_awb_attr(int dev, struct tisp_wb_attr *attr);
int tisp_s_awb_weight_attr(int dev, const u8 *weight);
int tisp_g_awb_weight_attr(int dev, u8 *weight);
int tisp_g_awb_statis_attr(int dev, void *zone);
int tisp_g_awb_global_statis_attr(int dev, struct tisp_wb_global_statis *statis);
int tisp_awb_face_get(int dev, struct tisp_face_attr *face);
int tisp_awb_face_set(int dev, const struct tisp_face_attr *face);
void tisp_awb_algo_deinit(int dev);

int tisp_s_af_weight_attr(int dev, const u8 *weight);
int tisp_g_af_weight_attr(int dev, u8 *weight);
int tisp_g_af_statis_attr(int dev, void *zones);
int tisp_g_af_metric_attr(int dev, struct tisp_af_metric *metric);
int tisp_s_statis_config_attr(int dev, const struct tisp_statis_config *config);
int tisp_g_statis_config_attr(int dev, struct tisp_statis_config *config);

int tisp_s_autozoom_control(int dev, const struct tisp_autozoom *zoom);
int tisp_g_autozoom_control(int dev, struct tisp_autozoom *zoom);
int tisp_set_scaler_level_control(int dev, const struct tisp_scaler_level *level);
int tisp_set_frame_drop(int dev, int channel, const struct tisp_frame_drop *drop);
int tisp_get_frame_drop(int dev, int channel, struct tisp_frame_drop *drop);
int tisp_s_mscaler_mask_attr(int dev, const struct tisp_mask_attr *attr);
int tisp_g_mscaler_mask_attr(int dev, struct tisp_mask_attr *attr);
int tisp_s_osd_attr(int dev, const struct tisp_osd_attr *attr);
int tisp_g_osd_attr(int dev, struct tisp_osd_attr *attr);
/* "attr" belongs to the caller of the next two, and is not used */
int tisp_s_osd_single_pic(int dev, int channel, int num, void *attr, const struct tisp_osd_pic *pic);
int tisp_g_osd_single_pic(int dev, int channel, int num, void *attr, struct tisp_osd_pic *pic);
int tisp_s_osd_single_attr(int dev, const struct tisp_osd_single_attr *attr);
int tisp_g_osd_single_attr(int dev, struct tisp_osd_single_attr *attr);
int tisp_s_draw_attr(int dev, const struct tisp_draw_attr *attr);
int tisp_g_draw_attr(int dev, struct tisp_draw_attr *attr);

/* what of the settings above goes to the scalers' DMA engine, see tisp_msca_state() */
enum tisp_shd_kind {
	TISP_SHD_OSD	= 0,
	TISP_SHD_MASK	= 1,
	TISP_SHD_LINES	= 2,
};
int tisp_msca_state(void);
void tisp_msca_Shd_ctrl(int dev, int kind);

#endif /* __TIZIANO_API_H__ */
