/*
 * What the T31 ISP firmware's core calls in the modules (AE, AWB, the
 * filters, tone mapping).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_MODULES_H__
#define __TIZIANO_MODULES_H__

#include "tiziano-api.h"
#include "tiziano-filters.h"

/* start */
int tiziano_gamma_init(void);
int tiziano_gib_init(void);
int tiziano_lsc_init(void);
int tiziano_hldc_init(void);
int tiziano_defog_init(u32 width, u32 height);
int tiziano_adr_init(u32 width, u32 height);
int tiziano_wdr_init(u32 width, u32 height);
int tisp_gb_init(void);

void tisp_lsc_wdr_en(int enable);
int tisp_gamma_wdr_en(int enable);
int tisp_adr_wdr_en(int enable);
int tisp_defog_wdr_en(int enable);

int tisp_gib_gain_interpolation(u32 gain);
int tisp_gb_blc_again_interp(u32 gain, int is_short);
int tisp_lsc_gain_update(u32 gain);
int tisp_adr_ev_update(u64 ev);
int tisp_defog_ev_update(u64 ev);
int tisp_wdr_ev_update(u64 ev);
int tisp_lsc_ct_update(u32 ct);
int tisp_gib_deir_ir_update(u32 ir);
int tisp_lsc_write_lut_datas(void);

/* another set of tuning parameters is in use */
int tiziano_defog_dn_params_refresh(void);
int tiziano_gib_dn_params_refresh(void);
int tiziano_lsc_dn_params_refresh(void);
int tiziano_gamma_dn_params_refresh(void);
int tiziano_adr_dn_params_refresh(void);

/* tone mapping and noise reduction */
int tisp_g_adr_str_internal(u32 *strength);
int tisp_s_adr_str_internal(u32 strength);
int tisp_g_defog_str_internal(u8 *strength);
int tisp_s_defog_str_internal(const u8 *strength);
int tisp_wdr_rx_ae0_infm(const u32 *hist, const u32 *zones);
int tisp_wdr_rx_ae1_infm(const u32 *hist, const u32 *zones);
int tiziano_adr_gamma_refresh(void);
int tiziano_wdr_gamma_refresh(void);
int tisp_lsc_mirror_flip(int width, int height, int flip, int mirror);

#endif /* __TIZIANO_MODULES_H__ */
