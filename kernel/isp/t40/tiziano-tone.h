/*
 * Tone and colour adjustment of the T40 ISP: the tone mapping (adr), and
 * brightness, contrast, saturation and hue (bcsh).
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

struct adr_dev;

/* a curve through (xs, ys) at x */
int func_gam_x2y(const s16 *xs, const s16 *ys, int x);
int ispint_adr_32(int x, const s32 *xs, const s16 *ys, int num);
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

void tiziano_adr_params_refresh(int dev);
void tiziano_adr_hardpars_ctl(int dev);
void tiziano_adr_read_data(const u32 *buf, int dev);
int tiziano_adr_main_interrupt_static(void);
int tiziano_adr_sec_interrupt_static(void);
void tiziano_adr_stat_calc(int dev);
void tiziano_adr_ev_func(int dev);
void tiziano_adr_tgain_func(int dev);
void Tiziano_adr_fpga(struct adr_dev *adr, int dev);
int tiziano_adr_algorithm(int dev);
int tisp_adr_main_process(void);
int tisp_adr_sec_process(void);
int tisp_adr_gamma_array_get(const void *lut, int dev);

/* ---- bcsh ---- */

struct bcsh_dev;

u32 tisp_bcsh_StrenCal(u32 x, u32 x0, u32 x1, u32 y0, u32 y1, int falling);
void tisp_bcsh_params_transmit(struct bcsh_dev *bcsh);
int tisp_bcsh_params_refresh(struct bcsh_dev *bcsh, const void *from);

void tisp_bcsh_Toffset_RGBYUV(s32 *out, const s32 *m, const s32 *in);
void tisp_bcsh_Toffset_RGB2YUV(u32 *out, const u32 *rgb, const s32 *m);
void tisp_bcsh_ev_update_TransitParam(struct bcsh_dev *bcsh, int dev);
int tisp_bcsh_ev_set_parameter(struct bcsh_dev *bcsh, int dev);
int tisp_bcsh_ev_update(struct bcsh_dev *bcsh, int dev);

void tisp_bcsh_reg2para(s32 *par, const u32 *reg);
void tisp_bcsh_para2reg(u32 *reg, const s32 *par);
void tisp_bcsh_Tccm_Comp2Orig(struct bcsh_dev *bcsh);
void tisp_bcsh_ct_interpolation(struct bcsh_dev *bcsh);
void tisp_bcsh_Tccm_RGBYUV(s32 *out, const s32 *to_yuv, const s32 *ccm, const s32 *to_rgb, u8 hue);
void tisp_bcsh_Tccm_RGB2YUV(struct bcsh_dev *bcsh);
int tisp_bcsh_ct_set_parameter(struct bcsh_dev *bcsh, int dev);
int tisp_bcsh_ct_update(struct bcsh_dev *bcsh, int dev);

#endif /* __TIZIANO_TONE_H__ */
