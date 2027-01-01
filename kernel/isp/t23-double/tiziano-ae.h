/*
 * T23 auto exposure. "vi" is the sensor's index.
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
	u32 reserved1;			/* the caller's: frame rate */
	u32 reserved2[3];		/* 1 */
	u8 zone_hor;
	u8 zone_ver;
	u8 reserved3[2];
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

extern u32 dgain_double[TISP_SENSORS];	/* the ISP's gain for the next picture */

int tisp_ae_init(int vi, u32 height, u32 width, u16 min_integration_time, u32 unused,
		 u16 min_integration_time_short, u32 unused_short, u8 sensor_num);
void tisp_ae_deinit(u8 vi);
int tiziano_ae_dn_params_refresh(u8 vi);
int tisp_ae_trig(u8 vi);
void tisp_ae_par_sensor_trig(u8 vi);	/* the sensor's limits have changed */
void tisp_ae_all_reg_cfg(u8 vi);

/* for the user */
int tisp_ae_manual_set(u8 vi, struct tisp_ae_ctrls s);
int tisp_ae_manual_get(u8 vi, struct tisp_ae_ctrls *ctrls);
int tisp_ae_min_max_set(u8 vi, struct tisp_ae_ctrls s);
int tisp_ae_state_get(u8 vi, struct tisp_ae_state *state);
int tisp_ae_g_min(u8 vi, u32 *min);
int tisp_ae_s_min(u8 vi, struct tisp_ae_min min);
int tiziano_ae_s_max_again(u8 vi, u32 gain);
int tiziano_ae_s_max_isp_dgain(u8 vi, u32 gain);
void tiziano_ae_s_ev_start(u8 vi, u32 ev);
int tisp_ae_s_comp(u8 vi, u32 comp);
void tisp_ae_g_comp(u8 vi, u8 *comp);
int tisp_ae_s_at_list(u8 vi, struct tisp_ae_at_list list);
int tisp_ae_g_at_list(u8 vi, struct tisp_ae_at_list *list);
void tisp_ae_g_luma(u8 vi, u8 *luma);
void tisp_ae_mean_update(u8 vi, u32 *mean, u32 *dgain);
int tisp_ae_get_y_zone(u8 vi, void *buf);
int tisp_ae_get_hist_custome(u8 vi, struct tisp_ae_statis *hist);
int tisp_ae_set_hist_custome(u8 vi, struct tisp_ae_statis hist);
int tisp_ae_get_antiflicker_step(u8 vi, u32 *step, u32 *num);
void tiziano_deflicker_expt_tune(u8 vi, u32 freq, u32 fps, u32 vts, u32 hts);

/* for an algorithm in user space; "init" is only used if en is 1 */
void tisp_ae_algo_init(u8 vi, int en, struct tisp_ae_algo_init *init);
void tisp_ae_algo_handle(u8 vi, const struct tisp_ae_algo_attr *attr);

/* parts of the parameters; get tells the size */
int tisp_api_ae_deflick_para_set(int vi, const void *buf);
int tisp_api_ae_flick_t_set(int vi, const void *buf);
int tisp_api_ae_scene_pare_set(int vi, const void *buf);
int tisp_api_ae_scene_pare_get(int vi, void *buf, int *size);
int tisp_api_ae_roi_weight_set(int vi, const void *buf);
int tisp_api_ae_roi_weight_get(int vi, void *buf, int *size);
int tisp_api_ae_roui_weight_set(int vi, const void *buf);
int tisp_api_ae_zone_weight_set(int vi, const void *buf);
int tisp_api_ae_zone_weight_get(int vi, void *buf, int *size);

#endif /* __TIZIANO_AE_H__ */
