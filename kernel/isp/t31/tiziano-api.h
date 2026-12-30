/*
 * The settings of the T31 ISP firmware that tiziano-core.h does not have, as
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

struct tisp_autozoom {
	int channel;
	u32 scaler_enable;
	u32 scaler_width;
	u32 scaler_height;
	u32 crop_enable;
	u32 crop_x;
	u32 crop_y;
	u32 crop_width;
	u32 crop_height;
};

struct tisp_blc_attr {
	u32 level[5];		/* R, Gr, Gb, B, IR */
};

int tisp_set_ae_attr(struct tisp_ae_ctrls *ctrls);
int tisp_get_ae_attr(struct tisp_ae_ctrls *ctrls);
int tisp_get_ae_state(void *state);
int tisp_set_ae_freeze(int freeze);
void tisp_set_ae_comp(u8 comp);
void tisp_get_ae_comp(u8 *comp);
void tisp_get_ae_luma(u8 *luma);
int tisp_s_ae_attr(struct tisp_ae_attr attr);
int tisp_g_ae_attr(struct tisp_ae_attr *attr);
int tisp_s_ae_min(struct tisp_ae_min min);
int tisp_s_ae_it_max(u32 lines);
int tisp_g_ae_it_max(u32 *lines);
int tisp_s_ae_at_list(struct tisp_ae_at_list list);
int tisp_g_ae_at_list(struct tisp_ae_at_list *list);
int tisp_g_ae_zone(void *zone);
int tisp_s_aezone_weight(const u32 *weight);
int tisp_g_aezone_weight(u32 *weight);
int tisp_s_aeroi_weight(const u32 *weight);
int tisp_g_aeroi_weight(u32 *weight);
void tisp_s_max_again(u32 gain);
void tisp_s_max_isp_dgain(u32 gain);
void tisp_s_ev_start(u32 ev);
int tisp_s_antiflick(int hz);
int tisp_s_BacklightComp(u32 strength);
int tisp_g_BacklightComp(u32 *strength);
void tisp_ae_algo_deinit(void);

int tisp_s_wb_ct(u32 *ct);
int tisp_g_wb_zone(void *zone);
int tisp_s_awb_cluster(struct tisp_awb_cluster cluster);
int tisp_g_awb_cluster(struct tisp_awb_cluster *cluster);
int tisp_s_awb_ct_trend(struct tisp_awb_ct_trend trend);
int tisp_g_awb_ct_trend(struct tisp_awb_ct_trend *trend);
void tisp_s_wb_frz(u8 freeze);
void tisp_g_wb_frz(u8 *freeze);
void tisp_s_awb_start(u32 rgain, u32 bgain);
int tisp_s_awb_algo(int algo);
void tisp_awb_algo_deinit(void);

int tisp_s_af_weight(const u32 *weight);
int tisp_g_af_weight(u32 *weight);
int tisp_g_af_zone(void *zone);
int tisp_g_af_metric(u32 *fv);
int tisp_g_af_attr(struct tisp_af_attr *attr);
int tisp_s_af_attr(struct tisp_af_attr attr);

int tisp_s_Gamma(const u16 *lut);
int tisp_g_Gamma(u16 *lut);
int tisp_g_ccm_attr(struct tisp_matrix_attr *attr);
int tisp_s_ccm_attr(struct tisp_matrix_attr *attr);
int tisp_set_csc_attr(const struct tisp_csc_attr *attr);
int tisp_get_csc_attr(struct tisp_csc_attr *attr);
void tisp_set_bcsh_hue(u8 value);
int tisp_get_bcsh_hue(u8 *value);
int tisp_set_bcsh_fixed_contrast(const u8 *contrast);
int tisp_s_rgb_coefft(const u16 *offset);
int tisp_g_rgb_coefft(u16 *offset);

int tisp_s_3dns_ratio(u32 ratio);
int tisp_s_2dns_ratio(u32 ratio);
int tisp_s_dpc_strength(u32 strength);
int tisp_g_dpc_strength(u32 *strength);
int tisp_s_drc_strength(u32 strength);
int tisp_g_drc_strength(u32 *strength);
int tisp_set_defog_strength(const u8 *strength);
int tisp_get_defog_strength(u8 *strength);
int tisp_s_adr_enable(int enable);
int tisp_s_defog_enable(int enable);
int tisp_s_wdr_init_en(int enable);
int tisp_set_wdr_output_mode(const int *mode);
int tisp_get_wdr_output_mode(int *mode);
int tisp_get_blc_attr(struct tisp_blc_attr *attr);
int tisp_g_ncuinfo(void *info);
void tisp_s_module_control(u32 control);
int tisp_lsc_hvflip(int width, int height, int flip, int mirror);

void tisp_s_autozoom_control(struct tisp_autozoom zoom);
void tisp_g_autozoom_control(struct tisp_autozoom *zoom);
int tisp_s_scaler_level_control(u8 channel, int method, u8 level);
int tisp_set_frame_drop(int channel, const struct tisp_frame_drop *drop);
int tisp_get_frame_drop(int channel, struct tisp_frame_drop *drop);
int tisp_s_mscaler_mask_attr(struct tisp_mask_attr attr);
int tisp_g_mscaler_mask_attr(struct tisp_mask_attr *attr);
void tisp_s_mscaler_hvflip_mask(u8 mode);

#endif /* __TIZIANO_API_H__ */
