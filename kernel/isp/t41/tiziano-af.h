/*
 * T41 autofocus statistics: the layout of its tuning parameters.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_AF_H__
#define __TIZIANO_AF_H__

#include <linux/types.h>
#include "tiziano-3a.h"

#define AF_ZONES	(TISP_MAX_NODES * TISP_MAX_NODES)
#define AF_HISTORY	15	/* frames */
#define AF_LONG_HISTORY	255

struct af_zone_config {
	u16 start_v;
	u16 rows;
	u16 start_h;
	u16 cols;
	u16 h_size[TISP_MAX_NODES];
	u16 v_size[TISP_MAX_NODES];
	u16 ctrl_low;
	u16 ctrl_high;
	u16 reserved[66];
};

/* one of the four high pass filters: how its output is weakened by luma, and its coring */
struct af_filter_tail {
	u16 ldg[8];		/* low: two thresholds, slope, gain; high: the same */
	u16 coring[4];
	u16 coring2[4];		/* two of 8 bits, two of 16 */
};

struct af_fir {			/* vertical */
	u16 coef[5];
	struct af_filter_tail tail;
};

struct af_iir {			/* horizontal */
	u16 coef[10];
	struct af_filter_tail tail;
};

/* the weights of the filters in the focus value */
struct af_tilt {
	u16 alpha[2];		/* of the horizontal filter against the vertical one, per pair */
	u16 delta;		/* of the first pair */
	u16 theta;		/* of the second pair */
	u16 point;		/* number of fraction bits of all these */
	u16 reserved[16];
};

/* the block in struct tisp_tuning; AF works in place, results included */
struct tisp_af_param {
	u32 fv_history[AF_HISTORY];		/* 0x000 */
	u32 fv_alt;
	u32 fv;
	u32 fv_pair[2];
	struct af_zone_config zone;		/* 0x04c */
	struct af_fir fir[2];			/* 0x118 */
	struct af_iir iir[2];			/* 0x16c */
	struct af_tilt tilt;			/* 0x1d4 */
	u8 enable[4];				/* 0x1fe */
	u8 hilight_th;
	u8 ctrl[8];		/* 4 bits each; the first four turn on a filter's ldg */
	u8 ctrl2[8];
	u8 zone_weight[AF_ZONES];		/* 0x213 */
};

/* the last frame's statistics by zone, as the user gets them */
struct tisp_af_statis {
	u32 fird[2][AF_ZONES];
	u32 iird[2][AF_ZONES];
	u32 y_sum[AF_ZONES];
	u32 high_luma_cnt[AF_ZONES];
};

/* which value goes to the long history */
enum af_history_source {
	AF_HISTORY_FV_ALT,
	AF_HISTORY_FV,
	AF_HISTORY_PAIR0,
	AF_HISTORY_PAIR1,
};

/* the state, which the tuning tool sees and can set, too */
struct tisp_af_state {
	struct tisp_af_statis statis;
	u32 frame_num;				/* 0x1518 */
	u32 history[AF_LONG_HISTORY];
	u32 reserved;
	u16 shift;				/* 0x191c, of the statistics */
	u8 zones_written;
	u8 history_source;			/* enum af_history_source */
};

/* tisp_af_param_array_get() and _set() */
struct tisp_af_param_array {
	struct tisp_af_param param;
	struct tisp_af_state state;
};

int tisp_af_init(int dev, const struct tisp_sensor_info *sensor);
void tisp_af_deinit(int dev);
int tisp_af_param_array_get(int dev, void *buf, u32 *size);
int tisp_af_param_array_set(int dev, const void *buf);
void tisp_af_api_set_weight(int dev, const u8 *weight);
void tisp_af_api_get_weight(int dev, u8 *weight);
int tisp_af_api_get_metric(int dev, u32 *fv, u32 *fv_alt, u8 *frame_num);
int tisp_af_api_get_attr(int dev, struct tisp_af_config *attr);
int tisp_af_api_set_attr(int dev, const struct tisp_af_config *attr);
void tisp_af_api_get_statis_info(int dev, struct tisp_af_statis *statis);

#endif /* __TIZIANO_AF_H__ */
