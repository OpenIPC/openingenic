/*
 * T23 auto exposure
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

/* the hardware's statistics: sums of luma and pixel counts per zone */
struct ae0_static {
	u32 dark[AE_ZONES];
	u32 medium[AE_ZONES];
	u32 bright[AE_ZONES];
	u32 ir[AE_ZONES];
	u32 dark_cnt[AE_ZONES];
	u32 bright_cnt[AE_ZONES];
	u32 hist[AE_HIST_BINS];
	u32 ir_hist[AE_HIST_BINS];
};

struct ae1_static {
	u32 dark[AE_ZONES];
	u32 medium[AE_ZONES];
	u32 bright[AE_ZONES];
	u32 dark_cnt[AE_ZONES];
	u32 bright_cnt[AE_ZONES];
	u32 hist[AE_HIST_BINS];
};

struct ae_static {
	struct ae0_static ae0;
	struct ae1_static ae1;
	/* the zones' mean luma, and a copy that is always complete */
	u32 ae0_zone[AE_ZONES];
	u32 ae0_zone_last[AE_ZONES];
	u32 ae1_zone[AE_ZONES];
	u32 ae1_zone_last[AE_ZONES];
};

/* what the mean luma is made of */
struct ae_wmean_param {
	u32 *dark;
	u32 *medium;
	u32 *bright;
	u32 *ir;
	u32 *dark_cnt;
	u32 *bright_cnt;
	u32 *hist;
	u32 *zone;
	u32 *zone_last;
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
	u32 *ae_parameter;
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
	u32 *scene_para;
	u32 *scene_mode_th;
	u32 *stable_tol;
	u32 *pointpos;
	u32 *ir_hist;
	u32 *nodes_num;
	u32 *comp_param;
	u32 *comp_ev_list;
	u32 *comp_at_list;
	u32 *extra_at_list;
	u32 *ae1_comp_ev_list;
};

/* the target luma's curve */
struct tisp_ae_at_list {
	u32 luma[10];
};

/* the user's lower limits */
struct tisp_ae_min {
	u32 integration_time;
	u32 again;
	u32 integration_time_short;
	u32 again_short;
};

struct tisp_ae_state {
	u8 stable;
	u32 luma_target;
	u32 luma;
};

/* for the start of an algorithm in user space: the settings of now and their limits */
struct tisp_ae_algo_init {
	u32 reserved0[2];
	u32 ver;
	u32 integration_time;
	u32 again;
	u32 dgain;
	u32 isp_dgain;
	u32 min_integration_time;
	u32 min_again;
	u32 min_dgain;
	u32 min_isp_dgain;
	u32 max_integration_time;
	u32 max_again;
	u32 max_dgain;
	u32 max_isp_dgain;
	u32 integration_time_short;
	u32 again_short;
	u32 dgain_short;
	u32 isp_dgain_short;
	u32 min_integration_time_short;
	u32 min_again_short;
	u32 min_dgain_short;
	u32 min_isp_dgain_short;
	u32 max_integration_time_short;
	u32 max_again_short;
	u32 max_dgain_short;
	u32 max_isp_dgain_short;
	u32 reserved1;
	u8 hist_nodes[4];
	u16 hist_5bin[5];
	u8 zone_hor;
	u8 zone_ver;
};

/* what it wants */
struct tisp_ae_algo_attr {
	u32 reserved0[4];
	u32 integration_time;
	u32 again;
	u32 dgain;
	u32 isp_dgain;
	u32 integration_time_short;
	u32 again_short;
	u32 dgain_short;
	u32 isp_dgain_short;
};

int tiziano_ae_init(u32 height, u32 width, u32 min_integration_time, u32 unused,
		    u32 min_integration_time_short, u32 unused_short);
int tiziano_ae_dn_params_refresh(void);
void tiziano_ae_dump(void);
int tisp_ae_wdr_en(u32 en);
int tisp_ae_trig(void);

int tisp_ae_manual_get(int dev, struct tisp_ae_ctrls *ctrls);
int tisp_ae_state_get(int dev, struct tisp_ae_state *state);
int tisp_ae_g_min(int dev, u32 *min);
int tisp_ae_s_min(int dev, struct tisp_ae_min min);
int tiziano_ae_s_max_again(int dev, u32 gain);
int tiziano_ae_s_max_isp_dgain(int dev, u32 gain);
void tiziano_ae_s_ev_start(int dev, u32 ev);
int tisp_ae_s_comp(u32 comp);
void tisp_ae_g_comp(int dev, u8 *comp);
int tisp_ae_s_at_list(int dev, struct tisp_ae_at_list list);
int tisp_ae_g_at_list(int dev, struct tisp_ae_at_list *list);
void tisp_ae_g_luma(u8 *luma);
void tisp_ae_g_scene_luma(u32 *luma);
void tisp_ae_mean_update(u32 *mean, u32 *dgain);
int tisp_ae_get_y_zone(int dev, void *buf);
int tisp_ae_get_hist_custome(struct tisp_ae_statis *hist);
int tisp_ae_set_hist_custome(int dev, struct tisp_ae_statis hist);
int tisp_ae_get_antiflicker_step(int dev, u32 *step, u32 *num);
void tiziano_deflicker_expt(u32 freq, u32 fps, u32 vts, u32 hts, u32 *lut, u32 *last);
void tiziano_deflicker_expt_tune(u32 freq, u32 fps, u32 vts, u32 hts);

void tisp_ae_deinit(void);
void tisp_ae_algo_init(int en, struct tisp_ae_algo_init *init);
void tisp_ae_algo_handle(const struct tisp_ae_algo_attr *attr);

#endif /* __TIZIANO_AE_H__ */
