/*
 * What the T23 ISP firmware's core calls in the modules (AE, AWB, the
 * filters, tone mapping).  The first argument "dev" is the sensor's number;
 * the hardware has one pipeline, and the modules don't use it.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_MODULES_H__
#define __TIZIANO_MODULES_H__

#include "tiziano-api.h"
#include "tiziano-colour.h"
#include "tiziano-filters.h"
#include "tiziano-msca.h"

/* start; the other modules' are in their headers */
int tiziano_gib_init(void);
int tiziano_lsc_init(u32 height, u32 width);
int tiziano_hldc_init(void);
int tiziano_defog_init(int dev, u32 width, u32 height);
int tiziano_adr_init(int dev, u32 width, u32 height);

void tisp_lsc_wdr_en(int enable);
int tisp_adr_wdr_en(int enable);
int tisp_defog_wdr_en(int enable);

int tisp_gib_gain_interpolation(u32 gain);
int tisp_lsc_gain_update(u32 gain);
int tisp_adr_ev_update(u64 ev);
int tisp_defog_ev_update(u64 ev);
int tisp_lsc_ct_update(u32 ct);
int tisp_gib_deir_ir_update(u32 ir);
int tisp_lsc_write_lut_datas(void);

/* another set of tuning parameters is in use */
int tiziano_defog_dn_params_refresh(void);
int tiziano_gib_dn_params_refresh(void);
int tiziano_lsc_dn_params_refresh(void);
int tiziano_adr_dn_params_refresh(void);

/* tone mapping */
int tisp_g_adr_str_internal(int dev, u32 *strength);
int tisp_s_adr_str_internal(u32 strength);
int tisp_g_defog_str_internal(int dev, u8 *strength);
int tisp_s_defog_str_internal(int dev, const u8 *strength);
int tiziano_adr_gamma_refresh(void);
int tisp_lsc_mirror_flip(int dev, int width, int height, int flip, int mirror);

/* parts of the AE and AF parameters, for the user; get tells the size */
int tisp_api_ae_deflick_para_set(int dev, const void *para);
int tisp_api_ae_deflick_para_get(int dev, void *para, int *size);
int tisp_api_ae_flick_t_set(int dev, const void *para);
int tisp_api_ae_flick_t_get(int dev, void *para, int *size);
int tisp_api_ae_scene_pare_set(int dev, const void *para);
int tisp_api_ae_scene_pare_get(int dev, void *para, int *size);
int tisp_api_ae_roi_weight_set(int dev, const void *weight);
int tisp_api_ae_roi_weight_get(int dev, void *weight, int *size);
int tisp_api_ae_roui_weight_set(int dev, const void *weight);
int tisp_api_ae_roui_weight_get(int dev, void *weight, int *size);
int tisp_api_ae_zone_weight_set(int dev, const void *weight);
int tisp_api_ae_zone_weight_get(int dev, void *weight, int *size);
int tisp_api_af_weight_set(int dev, const void *weight);
int tisp_api_af_weight_get(int dev, void *weight, int *size);

#endif /* __TIZIANO_MODULES_H__ */
