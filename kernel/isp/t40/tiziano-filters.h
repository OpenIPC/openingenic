/*
 * The noise filters and the sharpening: mdns (temporal), ydns, cdns, sdns
 * (spatial) and ysp.  What the core calls is in tiziano-modules.h; these are
 * the steps that it consists of.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_FILTERS_H__
#define __TIZIANO_FILTERS_H__

#include <linux/types.h>
#include "tiziano-modules.h"

/* gains are 16.16 fixed point; the int ones return 0, but for ..._equation_dif() */
int tisp_mdns_reg_cfg(int pipe);
int tisp_mdns_reg_cfg_equation_smp(int x0, int x1, int y0, int y1, u8 *y);
int tisp_mdns_reg_cfg_equation_dif(int x0, int x1, int y0, int y1, u8 *y);
int tisp_mdns_func_en(int pipe);
void tisp_mdns_intp(int pipe, u32 gain);
int tisp_mdns_all_reg_refresh(int pipe, u32 gain);
int tisp_mdns_intp_reg_refresh(int pipe, u32 gain);
void tisp_mdns_par_refresh(int pipe, u32 gain, u32 step);
void tisp_mdns_params_refresh(int pipe);
int tiziano_mdns_params_refresh(void);

int tisp_ydns_reg_cfg(int pipe);
int tisp_ydns_reg_trig(int pipe);
void tisp_ydns_intp(int pipe, u32 gain);
int tisp_ydns_all_reg_refresh(int pipe, u32 gain);
int tisp_ydns_intp_reg_refresh(int pipe, u32 gain);
void tisp_ydns_par_refresh(int pipe, u32 gain, u32 step);
void tisp_ydns_params_refresh(int pipe);

int tisp_cdns_reg_cfg(int pipe);
int tisp_cdns_reg_trig(int pipe);
void tisp_cdns_intp(int pipe, u32 gain);
int tisp_cdns_all_reg_refresh(int pipe, u32 gain);
int tisp_cdns_intp_reg_refresh(int pipe, u32 gain);
void tisp_cdns_par_refresh(int pipe, u32 gain, u32 step);
void tisp_cdns_params_refresh(int pipe);

int tisp_sdns_noref_reg_cfg(int pipe);
int tisp_sdns_ref_reg_cfg(int pipe);
int tisp_sdns_reg_trig(int pipe);
void tisp_sdns_intp(int pipe, u32 gain);
int tisp_sdns_all_reg_refresh(int pipe, u32 gain);
int tisp_sdns_intp_reg_refresh(int pipe, u32 gain);
void tisp_sdns_par_refresh(int pipe, u32 gain, u32 step);
void tisp_sdns_params_refresh(int pipe);

int tisp_ysp_noref_reg_cfg(int pipe);
int tisp_ysp_ref_reg_cfg(int pipe);
int tisp_ysp_reg_trig(int pipe);
void tisp_ysp_intp(int pipe, u32 gain);
int tisp_ysp_all_reg_refresh(int pipe, u32 gain);
int tisp_ysp_intp_reg_refresh(int pipe, u32 gain);
void tisp_ysp_par_refresh(int pipe, u32 gain, u32 step);
void tisp_ysp_params_refresh(int pipe);

#endif /* __TIZIANO_FILTERS_H__ */
