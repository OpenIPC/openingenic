/*
 * T21 auto exposure
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_AE_H__
#define __TIZIANO_AE_H__

#include <linux/types.h>
#include "tiziano-core.h"

#define AE_MAX_NODES	15
#define AE_ZONES	(AE_MAX_NODES * AE_MAX_NODES)
#define AE_HIST_BINS	256

/* what the mean luma is made of */
struct ae_wmean_param {
	u32 *dark;		/* sums of luma and pixel counts per zone */
	u32 *medium;
	u32 *bright;
	u32 *ir;
	u32 *dark_cnt;
	u32 *bright_cnt;
	u32 *ae_parameter;
	u32 *zone_weight;
	u32 *exp_parameter;
	u32 *stat;
	u32 *roui_weight;
	u32 *roi_weight;
	u32 *log2_lut;
	u32 *weight_lut;
	u32 *pointpos;
};

/* what the exposure is made of */
struct ae_tune_param {
	u32 *exp_parameter;
	u32 *ev_list;
	u32 *lum_list;
	u32 *at_list;
	u32 *result;
	u32 *reg;
	u32 *stat;
	u32 *wm_q;
	u32 *deflick_lut;
	u32 *deflicker_para;
	u32 *ev_step;
	u32 *scene_mode_th;
	u32 *stable_tol;
	u32 *pointpos;
	u32 *ir_hist;
	u32 *nodes_num;
	u32 *compensation;
};

/* the user's lower limits */
struct tisp_ae_min {
	u32 integration_time;
	u32 again;
};

int tiziano_ae_init(u32 height, u32 width, u32 min_integration_time);
int tiziano_ae_dn_params_refresh(void);
void tiziano_ae_dump(void);
void printf_func(void);

int tisp_ae_g_min(u32 *min);
int tisp_ae_s_min(struct tisp_ae_min min);
int tiziano_ae_s_max_again(u32 gain);
int tiziano_ae_s_max_isp_dgain(u32 gain);
void tiziano_ae_s_ev_start(u32 ev);
int tiziano_ae_compensation_set(u32 comp);
void tisp_ae_get_luma(u8 *luma);
int tisp_ae_get_y_zone(void *buf);
int tisp_ae_get_hist_custome(struct tisp_ae_statis *hist);
int tisp_ae_set_hist_custome(struct tisp_ae_statis hist);
void tiziano_deflicker_expt(u32 freq, u32 fps, u32 vts, u32 hts, u32 *lut, u32 *last);
void tiziano_deflicker_expt_tune(u32 freq, u32 fps, u32 vts, u32 hts);

#endif /* __TIZIANO_AE_H__ */
