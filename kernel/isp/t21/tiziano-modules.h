/*
 * What the T21 ISP firmware's core calls in the modules (AE, AWB, the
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
int tiziano_ccm_init(void);
int tiziano_clm_init(void);

int tisp_gib_gain_interpolation(u32 gain);
int tisp_lsc_gain_update(u64 gain);
int tisp_adr_ev_update(u64 ev);
int tisp_defog_ev_update(u64 ev);
int tisp_ccm_ev_update(u32 ev);
int tisp_ccm_ct_update(u32 ct);
int tisp_lsc_ct_update(u32 ct);
int tisp_gib_deir_ir_update(u32 ir);

/* another set of tuning parameters is in use */
int tiziano_defog_dn_params_refresh(void);
int tiziano_gib_dn_params_refresh(void);
int tiziano_lsc_dn_params_refresh(void);
int tiziano_gamma_dn_params_refresh(void);
int tiziano_adr_dn_params_refresh(void);
int tiziano_ccm_dn_params_refresh(void);
int tiziano_clm_dn_params_refresh(void);

/* tone mapping */
int tisp_g_adr_str_internal(u32 *strength);
int tisp_s_adr_str_internal(u32 strength);
int tiziano_adr_gamma_refresh(void);

#endif /* __TIZIANO_MODULES_H__ */
