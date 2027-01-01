/*
 * What the T23 ISP firmware's core calls in the modules (AE, AWB, the
 * filters, tone mapping).  The first argument "vi" is the sensor's index.
 *
 * For most modules: tisp_*_init() at the start of a sensor, tiziano_*_dn_params_refresh()
 * when another set of tuning parameters is in use, tisp_*_all_reg_cfg() before each
 * picture of the sensor.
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
#include "tiziano-tone.h"

/* tiziano-gamma.c */
int tisp_gamma_lut_parameter(u8 vi);
int tiziano_gamma_params_refresh(u8 vi);
int tiziano_gamma_dn_params_refresh(u8 vi);
int tisp_gamma_init(u8 vi);
int tisp_gamma_wdr_en(u8 vi, int enable);
int tisp_api_gamma_param_set(int vi, const void *lut);
int tisp_api_gamma_param_get(int vi, void *lut, int *size);
int tisp_push_gamma_for_adr(u8 vi, u16 *lut);	/* 129 points */

/* tiziano-csc.c */
int tisp_set_csc_version(int vi, u8 version);
int tisp_set_user_csc(int vi, const struct tisp_csc *csc);
void tisp_get_current_csc(int vi, u32 *version, struct tisp_csc *csc);
int tisp_csc_dn_params_refresh(u8 vi, u8 mode);	/* mode: 0 day, 1 night */
void tisp_csc_switch_reg(u8 vi);

/* tiziano-gib.c */
int tisp_gib_init(u8 vi, u32 bayer);
int tisp_gib_gain_interpolation(u8 vi, u32 gain);
int tisp_gib_deir_ir_update(u8 vi, u64 ir);
int tiziano_gib_dn_params_refresh(u8 vi);
int tisp_gib_all_reg_cfg(u8 vi);

/* tiziano-lsc.c */
int tisp_lsc_init(u8 vi);
void tisp_lsc_wdr_en(u8 vi, int enable);
int tisp_lsc_gain_update(u8 vi, u64 gain);
int tisp_lsc_ct_update(u8 vi, u64 ct);
int tisp_lsc_write_lut_datas(u8 vi);
int tiziano_lsc_dn_params_refresh(u8 vi);
int tisp_lsc_mirror_flip(u8 vi, int width, int height, int flip, int mirror);
int tisp_lsc_set_all_reg_cfg(u8 vi);

/* a part of the AF parameters, for the user; get tells the size */
int tisp_api_af_weight_set(int vi, const void *weight);
int tisp_api_af_weight_get(int vi, void *weight, int *size);

#endif /* __TIZIANO_MODULES_H__ */
