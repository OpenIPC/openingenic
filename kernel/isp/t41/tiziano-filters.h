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

/* gains are 16.16 fixed point; the int ones return 0, or -1 without memory */

int tisp_mdns_pm_get_regsize(int dev, u32 *num);
int tisp_mdns_pm_suspend(int dev, u32 **buf);
int tisp_mdns_pm_resume(int dev);
int tisp_mdns_reg_cfg_equation_smp(int x0, int x1, int y0, int y1, u8 *y);
/* returns x0 */
int tisp_mdns_reg_cfg_equation_dif(int x0, int x1, int y0, int y1, u8 *y);
int tisp_mdns_func_en(int dev);
int tisp_mdns_reg_cfg(int dev);
void tisp_mdns_intp(int dev, u32 gain);
int tisp_mdns_all_reg_refresh(int dev, u32 gain);
void tisp_mdns_par_refresh(int dev, u32 gain, u32 step);

int tisp_ydns_pm_get_regsize(int dev, u32 *num);
int tisp_ydns_pm_suspend(int dev, u32 **buf);
int tisp_ydns_pm_resume(int dev);
int tisp_ydns_reg_cfg(int dev);
int tisp_ydns_reg_trig(int dev);
void tisp_ydns_intp(int dev, u32 gain);
int tisp_ydns_all_reg_refresh(int dev, u32 gain);
int tisp_ydns_intp_reg_refresh(int dev, u32 gain);
void tisp_ydns_par_refresh(int dev, u32 gain);

int tisp_cdns_pm_get_regsize(int dev, u32 *num);
int tisp_cdns_pm_suspend(int dev, u32 **buf);
int tisp_cdns_pm_resume(int dev);
int tisp_cdns_reg_cfg(int dev);
int tisp_cdns_reg_trig(int dev);
void tisp_cdns_intp(int dev, u32 gain);
int tisp_cdns_all_reg_refresh(int dev, u32 gain);
int tisp_cdns_intp_reg_refresh(int dev, u32 gain);
void tisp_cdns_par_refresh(int dev, u32 gain, u32 step);
void cdns_remove(void);

int tisp_sdns_pm_get_regsize(int dev, u32 *num);
int tisp_sdns_pm_suspend(int dev, u32 **buf);
int tisp_sdns_pm_resume(int dev);
int tisp_sdns_noref_reg_cfg(int dev);
int tisp_sdns_ref_reg_cfg(int dev);
int tisp_sdns_reg_trig(int dev);
void tisp_sdns_intp(int dev, u32 gain);
int tisp_sdns_all_reg_refresh(int dev, u32 gain);
int tisp_sdns_intp_reg_refresh(int dev, u32 gain);
void tisp_sdns_par_refresh(int dev, u32 gain, u32 step);
int tisp_sdns_dn_params_refresh(int dev);

int tisp_ysp_pm_get_regsize(int dev, u32 *num);
int tisp_ysp_pm_suspend(int dev, u32 **buf);
int tisp_ysp_pm_resume(int dev);
int tisp_ysp_noref_reg_cfg(int dev);
int tisp_ysp_ref_reg_cfg(int dev);
int tisp_ysp_reg_trig(int dev);
void tisp_ysp_intp(int dev, u32 gain);
int tisp_ysp_all_reg_refresh(int dev, u32 gain);
int tisp_ysp_intp_reg_refresh(int dev, u32 gain);
void tisp_ysp_par_refresh(int dev, u32 gain, u32 step);

#endif /* __TIZIANO_FILTERS_H__ */
