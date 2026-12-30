/*
 * T40 auto exposure: the layout of its tuning parameters, and the interface
 * of an algorithm in user space.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_AE_H__
#define __TIZIANO_AE_H__

#include <linux/types.h>
#include "tiziano-3a.h"

#define AE_ZONES		(TISP_MAX_NODES * TISP_MAX_NODES)
#define AE_HIST_BINS		256
#define AE_NODES		10	/* points of a curve */
#define AE_HISTORY		15	/* frames */
#define AE_FLICKER_NODES	120

/* the two exposures of a frame; without WDR there is only the first one */
enum { AE_LONG, AE_SHORT, AE_EXPOSURES };

/* the zones, and the hardware's thresholds */
struct ae_zone_config {
	u16 start_v;
	u16 rows;
	u16 start_h;
	u16 cols;
	u16 h_size[TISP_MAX_NODES];
	u16 v_size[TISP_MAX_NODES];
	u16 low_th;		/* below it a pixel is dark */
	u16 high_th;		/* above it a pixel is bright */
	u16 ctrl2;
	u16 ctrl3;
	u16 reserved[4];
};

/* time in lines, linear gains */
struct ae_gains {
	u32 integration_time;
	u32 again;
	u32 dgain;		/* the sensor's; not used */
	u32 isp_dgain;
};

struct ae_limits {
	struct ae_gains max;
	struct ae_gains min;
};

/* the settings of an exposure; "dgain" is all but the sensor's analog gain */
struct ae_set {
	u32 integration_time;
	u32 again;
	u32 dgain;
};

/* the control loop's state */
struct ae_stat {
	u16 target;
	u16 stable;
	u16 mean;
	u16 scene;		/* 0 normal, 1 dark, 2 bright */
	u16 limit_cnt;
};

struct ae_exp_param {
	u16 min_integration_time;	/* lines at least, before the analog gain goes over 1 */
	u16 limit_frames;	/* frames at the limit until AE counts as stable */
	u16 mean_frames;	/* frames in the mean luma */
	u16 reserved[4];
	u16 tune;		/* adaptive steps: without and with anti-flicker */
	u16 tune_deflicker;
	u16 roi_trend;		/* weigh the zones by their contrast */
	u16 delay;		/* frames until a setting takes effect */
};

/* how far the exposure value goes in a frame */
struct ae_step {
	u16 up;
	u16 down;
	u16 min;
	u16 up_th;
	u16 down_th;
};

/* when to leave (limits of target / mean) and to enter (luma) the stable state */
struct ae_stable_tol {
	u16 ratio_high;
	u16 ratio_low;
	u16 below;
	u16 above;
};

struct ae_deflicker {
	u16 enable;
	u16 below;		/* what to do if the time is below one period */
	u16 below_luma;
	u16 reserved[3];
};

struct ae_flicker_t {
	u32 freq;
	u32 fps;		/* numerator << 16 | denominator */
	u32 total_height;
	u32 total_width;
	u32 reserved[2];
};

/* additional weights of the dark and of the bright pixels */
struct ae_dark_bright {
	u32 dark;
	u32 bright;
};

struct ae_scene {
	u32 mode;		/* 0 plain mean, 1 raised by the highlights, other by the scene */
	u32 high_bin;
	u32 high_cnt;
	u32 low_bin;
	u32 low_cnt;
	struct ae_dark_bright weights[3];	/* for the scenes 2, 1 and 0 */
};

struct ae_scene_th {
	u16 ratio[4];		/* to tell the scenes */
	u16 dark;		/* the weights in mode 1 */
	u16 bright;
	u16 divisor;		/* of all these weights */
	u16 reserved[5];
};

/* the user's correction of the curves, 128 is 1.0 */
struct ae_comp {
	u16 enable;
	u16 ev;
	u16 luma;
	u16 ev_short;
	u16 wdr_ratio;		/* long : short exposure; 0: by the curve */
	u16 same_again;		/* the sensor has one analog gain for both exposures */
	u16 reserved[2];
};

/* the parameters that are different with WDR */
struct ae_mode {
	struct ae_exp_param exp;		/* 0x000 */
	struct ae_step step;			/* 0x016 */
	struct ae_stable_tol tol;		/* 0x020 */
	u32 lum_list[AE_NODES];			/* 0x028 */
	u32 ev_list[AE_NODES];			/* 0x050, the target luma's curve */
	u16 at_list[AE_NODES];			/* 0x078 */
	struct ae_deflicker deflicker;		/* 0x08c */
	struct ae_flicker_t flicker_t;		/* 0x098 */
	struct ae_scene scene;			/* 0x0b0 */
	struct ae_scene_th scene_th;		/* 0x0dc */
	struct ae_comp comp;			/* 0x0f4 */
	u16 extra_at_list[AE_NODES];		/* 0x104 */
	u8 zone_weight[AE_ZONES];		/* 0x118 */
	u8 roui_weight[AE_ZONES];		/* 0x1f9, of what is not in the region of interest */
	u8 roi_weight[AE_ZONES];		/* 0x2da */
	u32 reserved[200];			/* 0x3bc */
};

/* the block in struct tisp_tuning; the second ones of "zone" and "mode" are for WDR */
struct tisp_ae_param {
	struct ae_zone_config zone[2];		/* 0x000 */
	struct ae_limits limits[AE_EXPOSURES];	/* 0x0a8 */
	u32 reserved0[4];
	u16 pointpos[11];			/* 0x0f8, [0]: number of fraction bits */
	struct ae_set result[AE_EXPOSURES];	/* 0x110 */
	struct ae_stat stat;			/* 0x128 */
	u32 mean_history[AE_HISTORY];		/* 0x134 */
	u32 log2_lut[20];
	u32 weight_lut[10];
	u32 comp_ev_list[AE_NODES];		/* 0x1e8, results */
	u32 comp_at_list[AE_NODES];
	u32 short_ev_list[AE_NODES];		/* 0x238 */
	u32 short_comp_ev_list[AE_NODES];	/* a result */
	struct ae_mode mode[2];			/* 0x288 */
};

/*
 * What tisp_ae_param_now_get() gives: where the parameters in use are.
 * Only the ones with names are for others.
 */
struct tisp_ae_param_now {
	const void *reserved0[0x41];
	u32 *ev_init_en;	/* a byte */
	u32 *ev_init;
	const void *reserved1[11];
	struct ae_deflicker *deflicker;
	struct ae_flicker_t *flicker_t;
	struct ae_scene *scene;
	struct ae_scene_th *scene_th;
	const void *reserved2[7];
};

/* the histogram for the user */
struct tisp_ae_statis {
	u32 hist[AE_HIST_BINS];
	u32 hist_5bin[5];	/* the shares of the ranges between the nodes, the sum is 65535 */
	u8 hist_nodes[4];
	u8 zone_hor;
	u8 zone_ver;
};

/* for the start of an algorithm in user space: the settings of now and their limits */
struct tisp_ae_algo_init {
	u32 reserved0[2];
	u32 ver;
	struct ae_gains now;
	struct ae_gains min;
	struct ae_gains max;
	struct ae_gains now_short;
	struct ae_gains min_short;
	struct ae_gains max_short;
	u32 reserved1;
	struct tisp_ae_statis_config statis;
};

/* what it wants */
struct tisp_ae_algo_attr {
	u32 reserved0[4];
	struct ae_gains set;
	struct ae_gains set_short;
};

void tisp_ae_algo_init(int dev, int enable, struct tisp_ae_algo_init *init);
void tisp_ae_algo_handle(int dev, const struct tisp_ae_algo_attr *attr);

/* the last means of the luma, 256 of each device */
extern u16 *aeShowPar[TISP_PIPE_NUM];

#endif /* __TIZIANO_AE_H__ */
