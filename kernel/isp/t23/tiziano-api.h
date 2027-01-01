/*
 * The settings of the T23 ISP firmware that tiziano-core.h does not have, as
 * the driver's tuning interface uses them.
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

int tisp_set_ae_attr(int dev, struct tisp_ae_ctrls *ctrls);
int tisp_get_ae_attr(int dev, struct tisp_ae_ctrls *ctrls);
int tisp_get_ae_state(int dev, void *state);
int tisp_set_ae_freeze(int dev, int freeze);
void tisp_set_ae_comp(int dev, u8 comp);
void tisp_get_ae_comp(int dev, u8 *comp);
void tisp_get_ae_luma(int dev, u8 *luma);
int tisp_s_ae_attr(int dev, struct tisp_ae_attr attr);
int tisp_g_ae_attr(int dev, struct tisp_ae_attr *attr);
int tisp_s_ae_min(int dev, struct tisp_ae_min min);
int tisp_s_ae_it_max(int dev, u32 lines);
int tisp_g_ae_it_max(int dev, u32 *lines);
int tisp_s_ae_at_list(int dev, struct tisp_ae_at_list list);
int tisp_g_ae_at_list(int dev, struct tisp_ae_at_list *list);
int tisp_g_ae_zone(int dev, void *zone);
int tisp_s_aezone_weight(int dev, const u32 *weight);
int tisp_g_aezone_weight(int dev, u32 *weight);
int tisp_s_aeroi_weight(int dev, const u32 *weight);
int tisp_g_aeroi_weight(int dev, u32 *weight);
void tisp_s_max_again(int dev, u32 gain);
void tisp_s_max_isp_dgain(int dev, u32 gain);
void tisp_s_ev_start(int dev, u32 ev);
int tisp_s_antiflick(int dev, int hz);
int tisp_s_BacklightComp(int dev, u32 strength);
int tisp_g_BacklightComp(int dev, u32 *strength);
void tisp_ae_algo_deinit(int dev);

int tisp_s_wb_ct(int dev, u32 *ct);
int tisp_g_wb_zone(int dev, void *zone);
int tisp_s_awb_cluster(int dev, struct tisp_awb_cluster cluster);
int tisp_g_awb_cluster(int dev, struct tisp_awb_cluster *cluster);
int tisp_s_awb_ct_trend(int dev, struct tisp_awb_ct_trend trend);
int tisp_g_awb_ct_trend(int dev, struct tisp_awb_ct_trend *trend);
void tisp_s_wb_frz(int dev, u8 freeze);
void tisp_g_wb_frz(int dev, u8 *freeze);
void tisp_s_awb_start(int dev, u32 rgain, u32 bgain);
int tisp_s_awb_algo(int dev, int algo);
void tisp_awb_algo_deinit(int dev);

int tisp_s_af_weight(int dev, const u32 *weight);
int tisp_g_af_weight(int dev, u32 *weight);
int tisp_g_af_zone(int dev, void *zone);
int tisp_g_af_metric(int dev, u32 *fv);
int tisp_g_af_attr(int dev, struct tisp_af_attr *attr);
int tisp_s_af_attr(int dev, struct tisp_af_attr attr);

int tisp_s_Gamma(int dev, const u16 *lut);
int tisp_g_Gamma(int dev, u16 *lut);
int tisp_g_ccm_attr(int dev, struct tisp_matrix_attr *attr);
int tisp_s_ccm_attr(int dev, struct tisp_matrix_attr *attr);
int tisp_set_csc_attr(int dev, const struct tisp_csc_attr *attr);
int tisp_get_csc_attr(int dev, struct tisp_csc_attr *attr);
void tisp_set_bcsh_hue(int dev, u8 value);
int tisp_get_bcsh_hue(int dev, u8 *value);
int tisp_set_bcsh_fixed_contrast(int dev, const u8 *contrast);
int tisp_s_rgb_coefft(int dev, const u16 *offset);
int tisp_g_rgb_coefft(int dev, u16 *offset);

int tisp_s_3dns_ratio(int dev, u32 ratio);
int tisp_s_2dns_ratio(int dev, u32 ratio);
int tisp_s_dpc_strength(int dev, u32 strength);
int tisp_g_dpc_strength(int dev, u32 *strength);
int tisp_s_drc_strength(int dev, u32 strength);
int tisp_g_drc_strength(int dev, u32 *strength);
int tisp_set_defog_strength(int dev, const u8 *strength);
int tisp_get_defog_strength(int dev, u8 *strength);
int tisp_s_adr_enable(int dev, int enable);
int tisp_s_defog_enable(int dev, int enable);
int tisp_s_wdr_init_en(int dev, int enable);
int tisp_set_wdr_output_mode(int dev, const int *mode);
int tisp_get_wdr_output_mode(int dev, int *mode);
int tisp_get_blc_attr(int dev, void *attr);
int tisp_g_ncuinfo(void *info);
int tisp_lsc_hvflip(int dev, int width, int height, int flip, int mirror);

int tisp_s_autozoom_control(int dev, const struct tisp_autozoom *zoom);
int tisp_g_autozoom_control(int dev, struct tisp_autozoom *zoom);
void tisp_s_scaler_level_control(int dev, int channel, int method, int level);
int tisp_set_scaler_level_control(int dev);
int tisp_set_frame_drop(int dev, int channel, const struct tisp_frame_drop *drop);
int tisp_get_frame_drop(int dev, int channel, struct tisp_frame_drop *drop);
int tisp_s_mscaler_mask_attr(int dev, void *attr);
int tisp_g_mscaler_mask_attr(int dev, void *attr);
void tisp_s_mscaler_hvflip_mask(int dev, u8 mode);
int tisp_s_mscaler_mask_block_attr(int dev, const struct tisp_mask_block *mask);
int tisp_g_mscaler_mask_block_attr(int dev, struct tisp_mask_block *mask);
int tisp_s_osd_attr(int dev, const struct tisp_osd_attr *attr);
int tisp_g_osd_attr(int dev, struct tisp_osd_attr *attr);
int tisp_s_osd_block_attr(int dev, const struct tisp_osd_block *block);
int tisp_g_osd_block_attr(int dev, struct tisp_osd_block *block);
int tisp_s_draw_block_attr(int dev, const struct tisp_draw_block *draw);
int tisp_g_draw_block_attr(int dev, struct tisp_draw_block *draw);
extern struct tisp_autozoom *tisp_tattr;

void tisp_mscaler_mask_change(int change);
int tisp_mscaler_mask_setreg(void);
int tisp_msca_state(void);
bool tisp_msca_is_ready(void);
void tisp_msca_Shd_ctrl(int dev);

#endif /* __TIZIANO_API_H__ */
