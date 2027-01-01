/*
 * The settings of the T23 ISP firmware, as the driver's tuning interface uses
 * them.  "vi" is the sensor's index; the callers check it.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_API_H__
#define __TIZIANO_API_H__

#include "tiziano-ae.h"
#include "tiziano-af.h"
#include "tiziano-awb.h"
#include "tiziano-core.h"

#define TISP_ZONE_NUM	225	/* 15 x 15 */

/* the user's part of the exposure settings */
struct tisp_ae_attr {
	u32 integration_time;
	u32 reserved[11];
	u32 manual;
};

struct tisp_ev_attr {
	u32 integration_time;	/* lines */
	u32 ev;
	u32 integration_time_us;
	u32 ev_log2;		/* .16, the other logarithms .5 */
	u32 again_log2;
	u32 isp_dgain_log2;
	u32 tgain_db;
	u32 total_gain;		/* .8 */
	u32 max_again_log2;
	u32 max_isp_dgain_log2;
	u32 dgain_log2;
	u32 max_dgain_log2;
	u32 manual;
	u32 reserved0[14];
	u16 min_integration_time;
	u16 max_integration_time;
	u32 reserved1[3];
	u16 line_us;
};

/* a colour matrix of the user's, for all lights */
struct tisp_matrix_attr {
	s8 manual;
	s8 sat_en;
	s32 matrix[9];
};

struct tisp_csc {
	s32 coef[9];		/* rows Y, U, V; 10 fraction bits */
	u32 y_offset;
	u32 uv_offset;
	u32 y_min;
	u32 y_max;
	u32 uv_min;
	u32 uv_max;
};

struct tisp_csc_attr {
	u32 version;		/* TISP_CSC_USER: what follows is used */
	struct tisp_csc csc;
};
#define TISP_CSC_USER	4

enum tisp_csc_version {
	TISP_CSC_BT601_FULL,
	TISP_CSC_BT601_CLIP,
	TISP_CSC_BT709_FULL,
	TISP_CSC_BT709_CLIP,
	TISP_CSC_MANUAL,
};

/* per channel */
struct tisp_autozoom {
	u32 scaler_enable[TISP_CHANNEL_NUM];
	u32 scaler_width[TISP_CHANNEL_NUM];
	u32 scaler_height[TISP_CHANNEL_NUM];
	u32 crop_enable[TISP_CHANNEL_NUM];
	u32 crop_x[TISP_CHANNEL_NUM];
	u32 crop_y[TISP_CHANNEL_NUM];
	u32 crop_width[TISP_CHANNEL_NUM];
	u32 crop_height[TISP_CHANNEL_NUM];
};

int tisp_day_or_night_s_ctrl(int vi, int mode);
int tisp_day_or_night_g_ctrl(int vi);
void tisp_hv_flip_enable(int vi, int mode);
void tisp_hv_flip_get(int vi, u8 *mode);
int tisp_set_fps(int vi, int fps);
void tisp_set_brightness(int vi, u8 value);
void tisp_set_contrast(int vi, u8 value);
void tisp_set_saturation(int vi, u8 value);
void tisp_set_sharpness(int vi, u8 value);
int tisp_get_brightness(int vi);
int tisp_get_contrast(int vi);
int tisp_get_saturation(int vi);
int tisp_get_sharpness(int vi);
void tisp_top_sel(int vi);	/* the next picture of the sensor takes the settings over */
u32 tisp_top_read(int vi);
int tisp_s_Hilightdepress(int vi, u32 strength);
int tisp_g_Hilightdepress(int vi, u32 *strength);
int tisp_g_wb_attr(int vi, struct tisp_wb_attr *attr);
int tisp_s_wb_attr(int vi, struct tisp_wb_attr attr);
int tisp_g_ae_hist(int vi, struct tisp_ae_statis *hist);
int tisp_s_ae_hist(int vi, struct tisp_ae_statis hist);
int tisp_s_wdr_en(int vi, int enable);
int tisp_g_wdr_en(int vi, u32 *enable);
void tisp_s_fcrop_control(int vi, struct tisp_fcrop crop);
void tisp_g_fcrop_control(int vi, struct tisp_fcrop *crop);
void tisp_s_module_control(int vi, u32 control);
void tisp_g_module_control(int vi, u32 *control);
int tisp_g_ae_min(int vi, u32 *min);
int tisp_g_ev_attr(int vi, void *attr);
int tisp_g_wb_ct(int vi, u32 *ct);
int tisp_g_awb_start(int vi, u32 *gain);
int tisp_get_antiflicker_step(int vi, u32 *step, u32 *num);

int tisp_set_ae_attr(int vi, struct tisp_ae_ctrls *ctrls);
int tisp_get_ae_attr(int vi, struct tisp_ae_ctrls *ctrls);
int tisp_get_ae_state(int vi, void *state);
int tisp_set_ae_freeze(int vi, int freeze);
void tisp_set_ae_comp(int vi, u8 comp);
void tisp_get_ae_comp(int vi, u8 *comp);
void tisp_get_ae_luma(int vi, u8 *luma);
int tisp_s_ae_attr(int vi, struct tisp_ae_attr attr);
int tisp_g_ae_attr(int vi, struct tisp_ae_attr *attr);
int tisp_s_ae_min(int vi, struct tisp_ae_min min);
int tisp_s_ae_it_max(int vi, u32 lines);
int tisp_g_ae_it_max(int vi, u32 *lines);
int tisp_s_ae_at_list(int vi, struct tisp_ae_at_list list);
int tisp_g_ae_at_list(int vi, struct tisp_ae_at_list *list);
int tisp_g_ae_zone(int vi, void *zone);
int tisp_s_aezone_weight(int vi, const u32 *weight);
int tisp_g_aezone_weight(int vi, u32 *weight);
int tisp_s_aeroi_weight(int vi, const u32 *weight);
int tisp_g_aeroi_weight(int vi, u32 *weight);
void tisp_s_max_again(int vi, u32 gain);
void tisp_s_max_isp_dgain(int vi, u32 gain);
void tisp_s_ev_start(int vi, u32 ev);
int tisp_s_antiflick(int vi, int hz);
int tisp_s_BacklightComp(int vi, u32 strength);
int tisp_g_BacklightComp(int vi, u32 *strength);
void tisp_ae_algo_deinit(int vi);

int tisp_s_wb_ct(int vi, u32 *ct);
int tisp_g_wb_zone(int vi, void *zone);
int tisp_s_awb_cluster(int vi, struct tisp_awb_cluster cluster);
int tisp_g_awb_cluster(int vi, struct tisp_awb_cluster *cluster);
int tisp_s_awb_ct_trend(int vi, struct tisp_awb_ct_trend trend);
int tisp_g_awb_ct_trend(int vi, struct tisp_awb_ct_trend *trend);
void tisp_s_wb_frz(int vi, u8 freeze);
void tisp_g_wb_frz(int vi, u8 *freeze);
void tisp_s_awb_start(int vi, u32 rgain, u32 bgain);
int tisp_s_awb_algo(int vi, int algo);
void tisp_awb_algo_deinit(int vi);

int tisp_s_af_weight(int vi, const u32 *weight);
int tisp_g_af_weight(int vi, u32 *weight);
int tisp_g_af_zone(int vi, void *zone);
int tisp_g_af_metric(int vi, u32 *fv);
int tisp_g_af_attr(int vi, struct tisp_af_attr *attr);
int tisp_s_af_attr(int vi, struct tisp_af_attr attr);

int tisp_s_Gamma(int vi, const u16 *lut);
int tisp_g_Gamma(int vi, u16 *lut);
int tisp_g_ccm_attr(int vi, struct tisp_matrix_attr *attr);
int tisp_s_ccm_attr(int vi, struct tisp_matrix_attr *attr);
int tisp_set_csc_attr(int vi, const struct tisp_csc_attr *attr);
int tisp_get_csc_attr(int vi, struct tisp_csc_attr *attr);
void tisp_set_hue(int vi, u8 value);
int tisp_get_bcsh_hue(int vi, u8 *value);
int tisp_set_bcsh_fixed_contrast(int vi, const u8 *contrast);
int tisp_s_rgb_coefft(int vi, const u16 *offset);
int tisp_g_rgb_coefft(int vi, u16 *offset);

int tisp_s_3dns_ratio(int vi, u32 ratio);
u32 tisp_g_3dns_ratio(int vi);
int tisp_s_2dns_ratio(int vi, u32 ratio);
u32 tisp_g_2dns_ratio(int vi);
int tisp_s_dpc_strength(int vi, u32 strength);
int tisp_g_dpc_strength(int vi, u32 *strength);
int tisp_s_drc_strength(int vi, u32 strength);
int tisp_g_drc_strength(int vi, u32 *strength);
int tisp_set_defog_strength(int vi, const u8 *strength);
int tisp_get_defog_strength(int vi, u8 *strength);
int tisp_s_adr_enable(int vi, int enable);
int tisp_s_defog_enable(int vi, int enable);
int tisp_s_wdr_init_en(int vi, int enable);
int tisp_set_wdr_output_mode(int vi, const int *mode);
int tisp_get_wdr_output_mode(int vi, int *mode);
int tisp_get_blc_attr(int vi, void *attr);
int tisp_g_ncuinfo(void *info);
int tisp_lsc_hvflip(int vi, int width, int height, int flip, int mirror);

int tisp_s_autozoom_control(int vi, const struct tisp_autozoom *zoom);
int tisp_g_autozoom_control(int vi, struct tisp_autozoom *zoom);
void tisp_s_scaler_level_control(int vi, int channel, int method, int level);
int tisp_set_scaler_level_control(int vi);
int tisp_set_frame_drop(int vi, int channel, const struct tisp_frame_drop *drop);
int tisp_get_frame_drop(int vi, int channel, struct tisp_frame_drop *drop);
int tisp_s_mscaler_mask_attr(int vi, void *attr);
int tisp_g_mscaler_mask_attr(int vi, void *attr);
int tisp_s_mscaler_mask_block_attr(int vi, const struct tisp_mask_block *mask);
int tisp_g_mscaler_mask_block_attr(int vi, struct tisp_mask_block *mask);
int tisp_s_osd_attr(int vi, const struct tisp_osd_attr *attr);
int tisp_g_osd_attr(int vi, struct tisp_osd_attr *attr);
int tisp_s_osd_block_attr(int vi, const struct tisp_osd_block *block);
int tisp_g_osd_block_attr(int vi, struct tisp_osd_block *block);
int tisp_s_draw_block_attr(int vi, const struct tisp_draw_block *draw);
int tisp_g_draw_block_attr(int vi, struct tisp_draw_block *draw);
extern struct tisp_autozoom *tisp_tattr;

/*
 * What the tuning tool reads and sets of the user's settings: "id" tells which,
 * buf has TISP_API_BUF_SIZE bytes.
 */
#define TISP_API_BUF_SIZE	0x488
void tisp_api_param_array_get(u8 vi, void *buf, int *size, u16 id);
void tisp_api_param_array_set(int vi, const void *buf, u16 id);

/*
 * The part of the picture a channel is made of: is it inside the picture, and can
 * the scaler make width x height of it?  The mutex is held from the check until
 * what was checked is set: channels may start meanwhile.  channel: 0 to 5.
 */
extern struct mutex tisp_fcrop_mlock;
extern struct tisp_line_rate line_rate[TISP_SENSORS];
u32 ispcore_clk_rate(void);
bool tisp_fcrop_is_inside(int vi, u32 left, u32 top, u32 width, u32 height);
bool tisp_fcrop_fits(int channel, u32 fcrop_width, u32 fcrop_height, u32 width, u32 height);
bool tisp_channel_may_start(int channel);

int tisp_msca_state(void);
void tisp_msca_Shd_ctrl(int vi);

#endif /* __TIZIANO_API_H__ */
