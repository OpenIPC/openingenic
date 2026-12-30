/*
 * Tone and colour adjustment of the T41 ISP: the tone mapping by blocks (adr)
 * and for WDR (tmo), and brightness, contrast, saturation and hue (bcsh).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_TONE_H__
#define __TIZIANO_TONE_H__

#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/string.h>
#include <linux/errno.h>

#include <txx-funcs.h>

#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

/* ---- adr ---- */

/* points of a curve that the hardware gets; 0 and the end are fixed */
#define ADR_POINTS		14
#define ADR_KNOTS		(ADR_POINTS + 2)
#define ADR_GAMMA_NUM		129
/* bins of the histogram of the whole picture */
#define ADR_HIST_NUM		512

/* a curve through (xs, ys) at x */
int func_gam_x2y(const s16 *xs, const s16 *ys, int x);
int ispint_adr_32(int x, const s32 *xs, const s16 *ys, int num);
int ispint_adr_64(s64 x, const s64 *xs, const s16 *ys, int num);
int ispint_adr_16(int x, const s16 *xs, const s16 *ys, int num);
void func_interp1_short(const s16 *xs, const s16 *ys, const s16 *x, s16 *y, s16 num, s16 num_out);
int func_matrix_check_short(s16 *dst, const s16 *src, int num);

/* tone curves */
void func_adr_map_curve0(u32 *out, u32 unused, const u32 *curve);
void func_adr_map_curve1(int *out, int contrast, int amount);
void func_subsection_light(int strength, const int *hist, const int *floor, int *out,
			   const s16 *gam_y, const s16 *gam_x, int mode);
int subsection_map(int target, int linear, int strength, const s16 *gam_x, const s16 *gam_y,
		   const u32 *hist, int bin, u32 point, u32 point2, int down);
void subsection(int *out, int strength, const s16 *gam_x, const s16 *gam_y, const u32 *hist,
		int bin, u32 point, u32 point2, int down);
void subsection_up(int *out, int strength, const s16 *gam_x, const s16 *gam_y, const u32 *hist,
		   int bin, u32 point, u32 point2, int down);
void func_map_y_filter(s16 *x, int *y, int passes, int last);
void func_map_y_filter_sp(s16 *x, int *y, int passes);

/* how strong the tone mapping is */
int func_local_info(int strength, int centre, int below, int above, int luma);
void func_gauss_local(int *weight, int dev);

int tiziano_adr_5x5_out(int y, int x, int cy, int cx, const s16 *radius);
void tiziano_adr_5x5_init(int width, int height, const s16 *radius, int dev);
void tiziano_adr_base_pars(int width, int height, int dev);

void func_adr_pars_display(const int *val, int first, int num, int div);
void func_adr_reg_write_one(int dev);
void func_adr_reg_write_5x5(int dev);
void func_adr_reg_write_sometimes(int dev);
void func_adr_reg_write_every(int dev);

void tiziano_adr_gamma_refresh(int dev);
void tiziano_adr_params_refresh(int dev);
void tiziano_adr_hardpars_ctl(int dev);
void tiziano_adr_read_data(const u32 *buf, int dev);
int tiziano_adr_interrupt_static(int dev);
void tiziano_adr_stat_calc(int dev);
void tiziano_adr_ev_func(int dev);
void tiziano_adr_tgain_func(int dev);
void Tiziano_adr_fpga(int dev);
int tiziano_adr_algorithm(int dev);
int tisp_adr_process_func(int dev);

int tisp_adr_pm_get_regsize(int dev, u32 *num);
int tisp_adr_pm_suspend(int dev, u32 **buf);
int tisp_adr_pm_resume(int dev);

int tisp_adr_init(int dev, const u32 *size);		/* width, height */
int tisp_adr_deinit(int dev);
void adr_remove(void);
int tisp_adr_linear_switch(int dev, int enable);
int tisp_adr_dn_params_refresh(int dev, int night);
int tisp_adr_gamma_array_get(const void *lut, int dev);
int tisp_adr_ev_update(int dev, u64 ev);
int tisp_adr_tgain_update(int dev, u64 gain);
int tisp_adr_param_array_get(int dev, void *buf, u32 *size);
int tisp_adr_param_array_set(int dev, const void *buf);
void tisp_s_drc_ratio(int dev);

/* ---- bcsh ---- */

struct bcsh_ccm_attr {
	u8 manual;		/* 1: this matrix, not the ones by colour temperature */
	u8 sat_en;		/* nobody uses it here */
	s32 matrix[9];		/* 16 fraction bits */
};

u32 tisp_bcsh_itp(u32 x, u32 x0, u32 x1, u32 y0, u32 y1);
int tisp_bcsh_matrix_multi(s32 *out, const s32 *a, const s32 *b, int shift);
int tisp_bcsh_write_reg(int dev);
int tisp_bcsh_fra_down_interrupt(int dev);
int tisp_bcsh_interp_by_ev(int dev, u64 ev, u8 force);
int tisp_bcsh_interp_by_ct(int dev, u64 ct, u8 force);
int tisp_bcsh_BCS_adjust(int dev);
int tisp_bcsh_H_adjust(int dev);
int tisp_bcsh_aitp_to_hard(int dev);

int tisp_bcsh_pm_get_regsize(int dev, u32 *num);
int tisp_bcsh_pm_suspend(int dev, u32 **buf);
int tisp_bcsh_pm_resume(int dev);

int tisp_bcsh_init(int dev);
int tisp_bcsh_deinit(int dev);
int tisp_bcsh_wdr_en(int dev, int enable);
int tisp_bcsh_dn_params_refresh(int dev);
int tisp_bcsh_refresh_by_csc(int dev);
int tisp_bcsh_ev_update(int dev, u64 ev);
int tisp_bcsh_ct_update(int dev, u64 ct);
int tisp_bcsh_param_array_get(int dev, void *buf, u32 *size);
int tisp_bcsh_param_array_set(int dev, const void *buf);
int tisp_bcsh_set_write_reg_event(int dev);
int tisp_bcsh_cancel_write_reg_flag(int dev);

int tisp_bcsh_api_set_brightness(int dev, const u8 *value);
int tisp_bcsh_api_get_brightness(int dev, u8 *value);
int tisp_bcsh_api_set_contrast(int dev, const u8 *value);
int tisp_bcsh_api_get_contrast(int dev, u8 *value);
int tisp_bcsh_api_set_saturation(int dev, const u8 *value);
int tisp_bcsh_api_get_saturation(int dev, u8 *value);
int tisp_bcsh_api_set_hue(int dev, const u8 *value);
int tisp_bcsh_api_get_hue(int dev, u8 *value);
int tisp_bcsh_api_set_ccm(int dev, const struct bcsh_ccm_attr *attr);
int tisp_bcsh_api_get_ccm(int dev, struct bcsh_ccm_attr *attr);
int tisp_bcsh_api_set_offset_rgb(int dev, const u16 *offset);
int tisp_bcsh_api_get_offset_rgb(int dev, u16 *offset);

/* ---- tmo ---- */

int tisp_tmo_size_update(int dev, const u32 *size);
int tisp_tmo_params_fristframe_reg_refresh(int dev);
int tisp_tmo_params_hard_refresh(int dev);
int tisp_tmo_gain_interp(int dev);
int tisp_tmo_ev_interp(int dev);
u32 tisp_tmo_absfun(u32 a, u32 b);
int tisp_tmo_interplate(int x0, int x1, int y0, int y1, int x);
int tisp_tmo_fpga(int dev);
int tisp_tmo_ram_reg_refresh(int dev);
int tisp_tmo_default_reg_refresh(int dev);
int tisp_tmo_get_data(int dev, const u16 *buf);
int tisp_tmo_interrupt_static(int dev);
int tisp_tmo_process(int dev);

int tisp_tmo_pm_get_regsize(int dev, u32 *num);
int tisp_tmo_pm_suspend(int dev, u32 **buf);
int tisp_tmo_pm_resume(int dev);

int tisp_tmo_init(int dev, const u32 *size);		/* width, height */
int tisp_tmo_deinit(int dev);
int tisp_tmo_wdr_en(int dev);
int tisp_tmo_dn_params_refresh(int dev);
int tisp_tmo_ev_update(int dev, u64 ev);
int tisp_tmo_gain_update(int dev, u64 gain);
int tisp_tmo_param_array_get(int dev, void *buf, u32 *size);
int tisp_tmo_param_array_set(int dev, const void *buf);

#endif /* __TIZIANO_TONE_H__ */
