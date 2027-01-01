/*
 * T41 auto exposure: the layout of its tuning parameters and of its state,
 * and its interface.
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
#define AE_NODES		15	/* points of a curve */
#define AE_HISTORY		256	/* means of the luma */
#define AE_LIST_NUM		16
#define AE_FLICKER_NODES	120

/* the two exposures of a frame; without WDR there is only the first one */
enum { AE_LONG, AE_SHORT, AE_EXPOSURES };

/* time in lines, linear gains */
struct ae_gains {
	u32 integration_time;
	u32 again;
	u32 dgain;		/* the sensor's; only a user's algorithm sets it */
	u32 isp_dgain;
};

struct ae_limits {
	struct ae_gains min;
	struct ae_gains max;
};

/* the same as flags: this one is the user's */
struct ae_flags {
	u8 integration_time;
	u8 again;
	u8 dgain;
	u8 isp_dgain;
};

/* a point of an exposure list, a way to split the exposure value */
struct ae_list_entry {
	u32 reserved;
	u32 time;		/* tuning parameters: microseconds, at work: lines */
	u32 again;
	u32 isp_dgain;
};

struct ae_zone_config {
	u16 start_v;
	u16 rows;
	u16 start_h;
	u16 cols;
	u16 low_th;		/* below it a pixel is dark */
	u16 high_th;		/* above it a pixel is bright */
	u16 ctrl2;
	u16 ctrl3;
	u16 reserved[34];
};

/* how far the exposure value goes in a frame */
struct ae_step {
	u16 up;			/* the picture is too bright, */
	u16 down;		/* or too dark */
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

struct ae_scene_th {
	u16 ratio[4];		/* to tell the scenes */
	u16 dark;		/* additional weights of the dark and the bright pixels in mode 1 */
	u16 bright;
	u16 divisor;		/* of these two */
	u16 reserved[5];
};

/* the user's correction of the curves, 128 is 1.0 */
struct ae_comp {
	u16 enable;
	u16 ev;
	u16 luma;
	u16 ev_short;
	u16 reserved[4];
};

/*
 * The block in struct tisp_tuning; AE works in place, results included.
 * Exposure values have no fraction bits here.
 */
struct tisp_ae_param {
	u64 short_ev_list[AE_NODES];		/* 0x000, WDR: from ev_list to the short exposure */
	u64 comp_ev_list[AE_NODES];		/* 0x078, results */
	u64 short_comp_ev_list[AE_NODES];
	u64 ev_start;				/* 0x168 */
	u32 reserved0[18];
	struct ae_limits limits[AE_EXPOSURES];	/* 0x1b8 */
	u32 reserved1[4];
	u32 comp_at_list[AE_NODES];		/* 0x208, a result */
	struct ae_list_entry list[AE_LIST_NUM];	/* 0x244 */
	u32 reserved2[16];
	struct ae_list_entry list_short[AE_LIST_NUM];	/* 0x384 */
	u32 reserved3[16];
	u16 wdr_ratio_en;			/* 0x4c4, a fixed ratio long : short */
	u16 wdr_ratio;
	u16 same_again;		/* the sensor has one analog gain for both exposures */
	u16 reserved4[8];
	struct {		/* 0x4da, these limits are the user's */
		struct ae_flags min;
		struct ae_flags max;
	} manual_limits[AE_EXPOSURES];
	u8 reserved5[4];
	u8 roi_weight[AE_ZONES];		/* 0x4ee, 0..8 */
	u64 ev_list[AE_NODES];			/* 0x5d0, the target luma's curve */
	u32 reserved6;
	u32 limit_frames;	/* frames at the limit until AE counts as stable */
	u32 reserved7[5];
	u32 tune;		/* 0x664, adaptive steps: with anti-flicker */
	u32 tune_normal;	/* and without */
	u32 reserved8;
	u32 delay;		/* 0x670, frames until a setting takes effect */
	u32 hz;			/* of the light */
	u32 fps;		/* wanted, with pointpos fraction bits */
	u32 max_fps;		/* numerator << 16 | denominator */
	u32 min_fps;
	u32 reserved9[2];
	u32 scene_mode;		/* 0x68c: 0 plain mean, 1 raised by the highlights, 2 by the scene */
	u32 high_bin;
	u32 high_cnt;
	u32 low_bin;
	u32 low_cnt;
	u32 reserved10[8];
	u32 pointpos;		/* 0x6c0, number of fraction bits */
	u32 list_mode;		/* 1: split the exposure value by the list */
	u32 list_raw;		/* 1: don't limit the list */
	u32 reserved11[15];
	struct ae_zone_config zone;		/* 0x708 */
	struct ae_step step;			/* 0x75c */
	struct ae_stable_tol tol;		/* 0x766 */
	u16 at_list[AE_NODES];			/* 0x76e */
	u16 reserved12[10];
	struct ae_deflicker deflicker;		/* 0x7a0 */
	struct ae_scene_th scene_th;		/* 0x7ac */
	struct ae_comp comp;			/* 0x7c4 */
	u16 extra_at_list[AE_NODES];		/* 0x7d4 */
	u16 reserved13[30];
	u8 zone_weight[AE_ZONES];		/* 0x82e */
	u8 reserved14;
};

/* sums of luma and pixel counts per zone */
struct ae_zone_statis {
	u32 dark[AE_ZONES];
	u32 medium[AE_ZONES];
	u32 bright[AE_ZONES];
	u32 dark_cnt[AE_ZONES];
	u32 bright_cnt[AE_ZONES];
	u32 ir[AE_ZONES];
};

struct ae_manual {
	struct ae_flags one[AE_EXPOSURES];	/* only this one is the user's */
	u8 all;
};

/* The state, which the tuning tool sees and can set, too. "ev" has pointpos fraction bits. */
struct tisp_ae_state {
	u32 hist[AE_HIST_BINS];
	u32 ir_hist[AE_HIST_BINS];
	struct ae_zone_statis zones;		/* 0x0800 */
	u32 roi[6];				/* 0x1d18, of the rectangle: the first three are sums of luma */
	u64 ev;					/* 0x1d30, what is told to the other modules */
	u64 tgain;				/* log2, .16, as the other gains here */
	u64 again;
	u64 reserved0;
	u64 ev_short;
	u64 tgain_short;
	u64 again_short;
	u64 reserved1;
	struct ae_limits sensor[AE_EXPOSURES];	/* 0x1d70 */
	u32 reserved2[4];
	struct ae_gains result[AE_EXPOSURES];	/* 0x1dc0 */
	u32 zone_luma[AE_ZONES];		/* 0x1de0 */
	u16 width;				/* 0x2164 */
	u16 height;
	u16 pattern;
	u16 total_height;
	u16 total_width;
	u16 reserved3[4];
	u16 started;				/* 0x2176 */
	u16 stable;
	u16 target;
	u16 mean;
	u16 scene;				/* 0 normal, 1 dark, 2 bright */
	u16 list_last;				/* 0x2180, the last different entry of the list */
	u16 reserved4[14];
	u8 frame_num;
	u8 reserved5;
	struct ae_gains set[AE_EXPOSURES];	/* 0x21a0, the user's */
	u32 reserved6[10];
	u32 line_us;				/* 0x21e8 */
	u32 max_time;				/* lines, at the lowest frame rate */
	u32 normal_max_time;			/* at the normal one */
	u32 normal_fps;
	u32 blank;
	u16 h_size[TISP_MAX_NODES];		/* 0x21fc */
	u16 v_size[TISP_MAX_NODES];
	u16 mean_history[AE_HISTORY];		/* 0x2238 */
	u16 deflick_lut[AE_FLICKER_NODES];	/* 0x2438, times without flicker, in lines */
	u8 roui_weight[AE_ZONES];		/* 0x2528, 8 - roi_weight */
	struct ae_manual manual;		/* 0x2609 */
	u8 nodes_num;				/* the last one of deflick_lut */
	u8 reserved7[5];
};

/* tisp_ae_param_array_get() and _set() */
struct tisp_ae_param_array {
	struct tisp_ae_param param;
	struct tisp_ae_state state;
};

/* the histogram for the user */
struct tisp_ae_statis {
	u32 hist[AE_HIST_BINS];
	u32 hist_5bin[5];	/* the shares of the ranges between the nodes, the sum is 65535 */
	u8 hist_nodes[4];
	u8 zone_hor;
	u8 zone_ver;
};

/* a point of the user's exposure list */
struct tisp_ae_exp_point {
	u32 reserved0;
	u32 time;		/* microseconds */
	u32 again;
	u32 isp_dgain;
	u32 reserved1;
};

/* for the start of an algorithm in user space: the settings of now and their limits */
struct tisp_ae_algo_init {
	u32 reserved0[2];
	u32 ver;
	struct ae_gains now;
	struct ae_limits limits;
	struct ae_gains now_short;
	struct ae_limits limits_short;
	u32 reserved1;
	struct tisp_ae_statis_config statis;
};

/* what it wants */
struct tisp_ae_algo_attr {
	u32 reserved0[4];
	struct ae_gains set;
	struct ae_gains set_short;
};

int tisp_ae_init(int dev, const struct tisp_sensor_info *sensor);
void tisp_ae_deinit(int dev);
int tisp_ae_param_array_get(int dev, void *buf, u32 *size);
int tisp_ae_param_array_set(int dev, const void *buf);
void tisp_ae_par_sensor_trig(int dev);		/* the sensor has changed */
void api_ae_dn_par_refresh(int dev);		/* the parameters have changed */
void tisp_ae_clac_deflicker_cfg(int dev);

int api_ae_get_hist_bin(int dev, struct tisp_ae_statis *hist);
int api_ae_set_hist_bin(int dev, const u8 *nodes);
int api_ae_get_y_zone(int dev, u32 *zone);
void api_ae_get_weight(int dev, struct tisp_ae_weight_attr *attr);
void api_ae_set_weight(int dev, const struct tisp_ae_weight_attr *attr);
void api_ae_get_exprinfo_attr(int dev, struct tisp_ae_exprinfo *info);
void api_ae_set_exprinfo_attr(int dev, const struct tisp_ae_exprinfo *info);
void api_ae_get_tgain(int dev, u32 *tgain);
int api_ae_get_antiflicker_step(int dev, void *steps, u16 *num);
void tisp_ae_api_set_ev_start(int dev, int enable, u64 ev);
void tisp_ae_api_get_luma(int dev, u8 *luma);
void tisp_ae_api_get_antiflick(int dev, struct tisp_antiflick_attr *attr);
void tisp_ae_api_set_antiflick(int dev, const struct tisp_antiflick_attr *attr);
void tisp_ae_api_set_comp(int dev, int comp);
void tisp_ae_api_set_scene_par(int dev, const struct tisp_ae_scence_attr *attr);
int tisp_ae_api_get_scene_par(int dev, struct tisp_ae_scence_attr *attr);
void tisp_ae_api_get_scene_luma(int dev, u32 *luma);
int tisp_ae_api_set_exp_list(int dev, u32 mode, const struct tisp_ae_exp_point *list);
int tisp_ae_api_get_exp_list(int dev, u32 *mode, struct tisp_ae_exp_point *list);
int tisp_ae_api_get_faceae(int dev, struct tisp_face_attr *face);
void tisp_ae_sepc_area(int dev, struct tisp_face_attr *face);

void tisp_ae_algo_init(int dev, int enable, struct tisp_ae_algo_init *init);
void tisp_ae_algo_handle(int dev, const struct tisp_ae_algo_attr *attr);
void tisp_ae_algo_deinit_internal(int dev);

#endif /* __TIZIANO_AE_H__ */
