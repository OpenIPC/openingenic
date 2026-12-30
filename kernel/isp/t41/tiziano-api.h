/*
 * The settings of the T41 ISP firmware, as the driver's tuning interface uses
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

struct tisp_af_statis_config {
	u32 enable;
	struct tisp_statis_location location;
	u8 metrics_shift;
	u16 delta;
	u16 theta;
	u16 hilight_th;
	u16 alpha_alt;
	u16 belta_alt;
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
	u64 ev;			/* 0xd8 */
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

/* what lies over the pictures; "num" says which of them */
struct tisp_colour {
	u8 reserved[3];
	u8 r;
	u8 g;
	u8 b;
};

struct tisp_mask_block {
	u8 channel;
	u8 num;
	u8 enable;
	u16 top;
	u16 left;
	u16 width;
	u16 height;
	u32 type;		/* 0 RGB, 1 YUV; not used */
	struct tisp_colour colour;
};

/* for all pictures */
struct tisp_osd_attr {
	u32 type;		/* 0 ARGB8888, 1 ARGB1555 */
	u32 order;		/* of the colours */
	u32 pixel_alpha_disable;
};

struct tisp_osd_block {
	u8 num;
	u8 enable;
	u16 left;
	u16 top;
	u16 width;
	u16 height;
	u32 addr;		/* set: physical, get: as the CPU sees it */
	u16 stride;		/* bytes */
};

struct tisp_draw_block {
	u8 num;
	u32 type;		/* enum tisp_draw_type */
	u32 colour_type;	/* not used */
	u8 enable;
	u16 x0;
	u16 y0;
	u16 x1;
	u16 y1;
	struct tisp_colour colour;
	u8 width;
	u8 alpha;
	u16 corner;
};

/* a list of exposures, see struct tisp_ae_exp_point */
struct tisp_ae_explist {
	u32 mode;
	u32 list[];
};

/* write pictures of the raw data to these buffers, and read them back */
struct tisp_raw_rw {
	u32 enable;
	u32 mode;		/* bytes of a pixel, less one */
	u32 format;		/* 0 or 1 */
	u32 buf[4];		/* physical, the first 0 ends the list */
};

/* only one of the two at a time */
struct tisp_raw_row_chan {
	u32 addr;
	u32 enable;
	u32 mode;
	u32 format;		/* 0 */
};

struct tisp_raw_row {
	u32 enable;
	struct tisp_raw_row_chan read;
	struct tisp_raw_row_chan write;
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
	u32 expr_unit[TISP_DEV_NUM];				/* 0x010, tisp_ae_exprinfo.unit */
	struct tisp_ae_scence_attr scence[TISP_DEV_NUM];	/* 0x01c */
	struct tisp_module_ratio ratio[TISP_DEV_NUM];		/* 0x0b8 */
	struct tisp_statis_config statis[2];			/* 0x238 */
	struct tisp_wb_attr wb[TISP_DEV_NUM];			/* 0x2c8 */
	struct tisp_ae_weight_attr ae_weight[TISP_DEV_NUM];	/* 0x3ac */
	struct tisp_wb_custom wb_custom[TISP_DEV_NUM];		/* 0x910 */
	struct tisp_antiflick_attr antiflick[TISP_DEV_NUM];	/* 0x994 */
	struct tisp_bin_info bin[TISP_PIPE_NUM];		/* 0x9ac */
};
extern struct tisp_tuning_attr *tisp_tattr;

/* the modules' own, see tiziano-colour.h and tiziano-tone.h */
struct bcsh_ccm_attr;
struct ccm_attr;
struct csc_info;
struct csccr_info;
struct gamma_attr;

int tisp_enable_tuning(void);
void tisp_disable_tuning(void);
/* never NULL: neutral settings while the tuning device is closed */
struct tisp_tuning_attr *tisp_get_tuning(void);

int tisp_day_or_night_s_ctrl(int dev, int mode);
int tisp_day_or_night_g_ctrl(int dev);
void tisp_s_module_control(int dev, u32 bypass);
void tisp_g_module_control(int dev, u32 *bypass);
/* the temporal denoise's buffer for something else, while the denoise is bypassed */
int tisp_mdns_addr_alloc(int vinum, void **vaddr, unsigned int *paddr);
void tisp_mdns_addr_free(int vinum);
/* bits 0-1: the channel, 2-7: see tisp_msca_channel.flip */
int tisp_s_hv_flip(int dev, const u8 *flip);
int tisp_g_hv_flip(int dev, u8 *flip);
int tisp_lsc_hvflip(int width, int height, int flip, int mirror);
int tisp_set_fps(int dev, int fps);
int tisp_s_wdr_en(int dev, int enable, u32 bayer);
int tisp_g_wdr_en(int *enable);
int tisp_set_wdr_output_mode(int dev, const u32 *mode);
int tisp_get_wdr_output_mode(int dev, u32 *mode);
int tisp_switch_bin(int dev, struct tisp_bin_switch *bin);

void tisp_set_brightness(int dev, u8 value);
void tisp_set_sharpness(int dev, u8 value);
void tisp_set_saturation(int dev, u8 value);
void tisp_set_contrast(int dev, u8 value);
void tisp_set_hue(int dev, u8 value);
int tisp_set_csc_attr(int dev, const struct csc_info *attr);
void tisp_get_csc_attr(int dev, struct csc_info *attr);
int tisp_s_csccr_mode(int dev, const struct csccr_info *info);
int tisp_g_csccr_mode(int dev, struct csccr_info *info);
int tisp_g_ccm_attr(int dev, struct ccm_attr *attr);
int tisp_s_ccm_attr(int dev, const struct ccm_attr *attr);
int tisp_s_coefft_wb(int dev, const u16 *offset);
int tisp_g_coefft_wb(int dev, u16 *offset);
int tisp_s_Gamma(int dev, const struct gamma_attr *attr);
int tisp_g_Gamma(int dev, struct gamma_attr *attr);
int tisp_s_module_ratio_attr(int dev, const struct tisp_module_ratio *attr);
int tisp_g_module_ratio_attr(int dev, struct tisp_module_ratio *attr);

int tisp_s_antiflick(int dev, const struct tisp_antiflick_attr *attr);
int tisp_g_antiflick(int dev, struct tisp_antiflick_attr *attr);
int tisp_get_antiflicker_step(int dev, void *steps, u16 *num);
void tisp_get_ae_tgain(int dev, u32 *tgain);
int tisp_s_ae_scence_attr(int dev, const struct tisp_ae_scence_attr *attr);
int tisp_g_ae_scence_attr(int dev, struct tisp_ae_scence_attr *attr);
int tisp_s_ae_exprinfo_attr(int dev, const struct tisp_ae_exprinfo *info);
int tisp_g_ae_exprinfo_attr(int dev, struct tisp_ae_exprinfo *info);
int tisp_s_ae_explist(int dev, const struct tisp_ae_explist *list);
int tisp_g_ae_explist(int dev, struct tisp_ae_explist *list);
int tisp_s_ae_weight_attr(int dev, const struct tisp_ae_weight_attr *attr);
int tisp_g_ae_weight_attr(int dev, struct tisp_ae_weight_attr *attr);
int tisp_g_ae_statis_attr(int dev, u8 *statis);
int tisp_ae_face_get(int dev, struct tisp_face_attr *face);
int tisp_ae_face_set(int dev, struct tisp_face_attr *face);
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
int tisp_s_mscaler_mask_block_attr(int dev, const struct tisp_mask_block *attr);
int tisp_g_mscaler_mask_block_attr(int dev, struct tisp_mask_block *attr);
int tisp_s_osd_attr(int dev, const struct tisp_osd_attr *attr);
int tisp_g_osd_attr(int dev, struct tisp_osd_attr *attr);
int tisp_s_osd_block_attr(int dev, const struct tisp_osd_block *attr);
int tisp_g_osd_block_attr(int dev, struct tisp_osd_block *attr);
int tisp_s_draw_block_attr(int dev, const struct tisp_draw_block *attr);
int tisp_g_draw_block_attr(int dev, struct tisp_draw_block *attr);

int tisp_s_raw_rw_control(int dev, const struct tisp_raw_rw *attr);
int tisp_s_raw_row_control(int dev, const struct tisp_raw_row *attr);
int tisp_s_raw_rw_handler(int dev, u32 *addr);
int tisp_g_raw_rw_handler(int dev, u32 *addr);

int tisp_msca_state(void);
/* What lies over the pictures and has changed goes to the scalers' DMA engine. */
void tisp_msca_Shd_ctrl(int dev);

#endif /* __TIZIANO_API_H__ */
