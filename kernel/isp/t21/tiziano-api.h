/*
 * The settings of the T21 ISP firmware that tiziano-core.h does not have, as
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
	u32 reserved[3];
};

/* the sizes and the noise reduction buffer's addresses, for the encoder */
struct tisp_ncu_info {
	u32 width;
	u32 height;
	u32 stride;
	u32 y_addr;
	u32 uv_addr;
};

void tisp_g_ae_luma(u8 *luma);
int tisp_s_ae_attr(struct tisp_ae_attr attr);
int tisp_g_ae_attr(struct tisp_ae_attr *attr);
int tisp_s_ae_min(struct tisp_ae_min min);
int tisp_g_ae_zone(void *zone);
int tisp_s_aezone_weight(const u32 *weight);
int tisp_g_aezone_weight(u32 *weight);
int tisp_s_aeroi_weight(const u32 *weight);
int tisp_g_aeroi_weight(u32 *weight);
void tisp_s_max_again(u32 gain);
void tisp_s_max_isp_dgain(u32 gain);
void tisp_s_ev_start(u32 ev);
int tisp_s_antiflick(int hz);

void tisp_s_wb_frz(u8 freeze);
void tisp_g_wb_frz(u8 *freeze);

int tisp_s_af_weight(const u32 *weight);
int tisp_g_af_weight(u32 *weight);
int tisp_g_af_metric(u32 *fv);
int tisp_g_af_attr(struct tisp_af_attr *attr);
int tisp_s_af_attr(struct tisp_af_attr attr);

int tisp_s_Gamma(const u32 *lut);
int tisp_g_Gamma(u32 *lut);

int tisp_s_3dns_ratio(u32 ratio);
int tisp_s_drc_strength(u32 strength);
int tisp_g_drc_strength(u32 *strength);
int tisp_g_ncuinfo(struct tisp_ncu_info *info);
void tisp_s_module_control(u32 control);

#endif /* __TIZIANO_API_H__ */
