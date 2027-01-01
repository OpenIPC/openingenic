/*
 * T41 auto white balance: what the core and the tuning interface use.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_AWB_H__
#define __TIZIANO_AWB_H__

#include "tiziano-api.h"
#include "tiziano-core.h"

int tisp_awb_init(int dev, const struct tisp_sensor_info *sensor);
int tisp_awb_deinit(int dev);
int tisp_awb_dn_params_refresh(int dev);
int tisp_awb_param_array_get(int dev, void *buf, u32 *size);	/* 0x1700 bytes */
int tisp_awb_param_array_set(int dev, const void *buf);

int tisp_awb_pm_get_regsize(int dev, u32 *num);
int tisp_awb_pm_suspend(int dev, u32 **buf);
int tisp_awb_pm_resume(int dev);

/* from AE: the exposure value with 10 fraction bits, and the total gain, log2, .16 */
int tisp_awb_ev_update(int dev, u64 ev);
void tisp_awb_tgain_update(int dev, u64 gain);

int tisp_awb_set_mode(int dev, const struct tisp_wb_mode *mode);
int tisp_awb_get_mode(int dev, struct tisp_wb_mode *mode);
int tisp_awb_get_attr(int dev, struct tisp_wb_attr *attr);
void tisp_awb_set_start(int dev, const struct tisp_wb_gain *gain);
void tisp_awb_set_frz(int dev, u8 freeze);
void tisp_awb_get_frz(int dev, u8 *freeze);
void tisp_awb_set_ct(int dev, const u32 *ct);

/* one weight per zone */
void tisp_awb_set_weight(int dev, const u8 *weight);
void tisp_awb_get_weight(int dev, u8 *weight);
/* the zones' mean colours: u32 [3][TISP_ZONE_NUM] */
void tisp_awb_get_zone(int dev, void *zone);
int tisp_awb_get_global_statis(int dev, struct tisp_wb_global_statis *statis);
void tisp_awb_set_statis_localtion(int dev, const struct tisp_statis_location *location);

/* the hardware takes the colour of the skin's area */
int tisp_awb_face_pos(int dev, int enable, u32 x0, u32 x1, u16 y0, u16 y1);

void tisp_awb_algo_deinit_internal(int dev);

#endif /* __TIZIANO_AWB_H__ */
