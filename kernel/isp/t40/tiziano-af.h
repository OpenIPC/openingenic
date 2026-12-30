/*
 * T40 autofocus statistics: the layout of its tuning parameters.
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

struct af_zone_config {
	u16 start_v;
	u16 rows;
	u16 start_h;
	u16 cols;
	u16 h_size[TISP_MAX_NODES];
	u16 v_size[TISP_MAX_NODES];
	u16 ctrl_low;
	u16 ctrl_high;
	u16 reserved[4];
};

/* one of the four high pass filters: how its output is weakened by luma, and its coring */
struct af_filter_tail {
	u16 ldg[8];		/* as struct tisp_af_ldg */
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

/* the hardware's settings */
struct af_filters {
	u8 enable[4];
	u8 hilight_th;
	u8 ctrl[8];		/* 4 bits each; the first four turn on a filter's ldg */
	u8 ctrl2[8];
	u8 reserved;
	struct af_fir fir[2];
	struct af_iir iir[2];
};

/* the weights of the filters in the focus value */
struct af_tilt {
	u16 alpha[2];		/* of the horizontal filter against the vertical one, per pair */
	u16 delta;		/* of the first pair */
	u16 theta;		/* of the second pair */
	u16 point;		/* number of fraction bits of all these */
	u16 reserved[5];
};

struct af_weights {
	u8 zone[AF_ZONES];
	u8 reserved0;
	struct af_tilt tilt;
	u16 shift[11];		/* of the statistics, by the gain */
	u32 reserved1[30];
};

/* the block in struct tisp_tuning; [0] are without and [1] with WDR */
struct tisp_af_param {
	struct af_zone_config zone;		/* 0x000 */
	struct af_filters filters[2];		/* 0x050 */
	u16 pointpos[2];			/* 0x1f4 */
	/* the results */
	u32 fv_history[AF_HISTORY];			/* 0x1f8 */
	u32 fv_alt;
	u32 fv;
	u32 fv_pair[2];
	struct af_weights weights[2];		/* 0x244 */
};

/* the last frame's statistics by zone, as the user gets them */
struct tisp_af_statis {
	u32 fird[2][AF_ZONES];
	u32 iird[2][AF_ZONES];
	u32 y_sum[AF_ZONES];
	u32 high_luma_cnt[AF_ZONES];
};

int tisp_af_get_attr(int dev, struct tisp_af_config *attr);

#endif /* __TIZIANO_AF_H__ */
