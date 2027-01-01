/*
 * WDR, wide dynamic range: the parameters and the state of the fusion of a
 * long and a short exposure, see tiziano-wdr.c.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_WDR_H__
#define __TIZIANO_WDR_H__

#include <linux/types.h>
#include "tiziano-core.h"

#define WDR_HIST_BINS		256
#define WDR_MAP_POINTS		81
#define WDR_LEVELS		27	/* thresholds; 26 steps between them */
#define WDR_STEPS		(WDR_LEVELS - 1)
#define WDR_ZONES		15	/* in each direction */
#define WDR_ZONE_NUM		(WDR_ZONES * WDR_ZONES)
#define WDR_MEANS		256	/* room for the most that mean_zones can be */
#define WDR_LUMA_BINS		160
#define WDR_CURVE_POINTS	25
#define WDR_CURVE_NUM		5
#define WDR_MAX_NUM		5
#define WDR_FIX_KNOTS		5
#define WDR_FIX_POINTS		33

/* colours, in the order of the histograms */
enum {
	WDR_R,
	WDR_G,
	WDR_B,
	WDR_COLORS,
};

/* the two exposures of a frame */
enum {
	WDR_LONG,
	WDR_SHORT,
	WDR_EXPOSURES,
};

/* wdr_result.exposure[]: times, but the last one is a gain */
enum {
	WDR_EXP_SHORT,
	WDR_EXP_LONG,
	WDR_EXP_LONG_LAST,		/* the last frame's */
	WDR_EXP_GAIN_SHORT,
	WDR_EXP_NUM,
};

/* wdr_params.output */
enum {
	WDR_OUTPUT_LONG = 1,		/* the long exposure alone */
	WDR_OUTPUT_FUSED = 3,
};

/*
 * A value over another one, y[] at the points x[], interpolated between them.
 * Whatever is called "enable" is on if it is 1.
 */
struct wdr_offset {
	u16 x[5];
	u16 enable;
	u16 y[5];			/* signed */
};

struct wdr_table5 {
	u16 enable;
	u16 x[5];
	u16 off;			/* the value if not enabled */
	u16 y[5];
};

struct wdr_table9 {
	u16 enable;
	u16 x[9];
	u16 off;
	u16 y[9];
};

struct wdr_table11 {
	u16 enable;
	u16 x[11];
	u16 off;
	u16 y[11];
};

/* the deghost weight over the exposure, and its change since the last frame */
struct wdr_deghost_ev {
	u16 ev_enable;
	u16 change_enable;
	u16 change_max;			/* no weight from here on */
	u16 change_min;			/* the full weight below */
	u16 gain_max;			/* of the short exposure */
};

/*
 * The parameters as in the tuning file.  Those marked "out" are calculated for
 * every frame.
 */
struct wdr_params {
	u32 ratio_x[2];
	u32 reserved0[9];
	u32 deghost_ev[8];		/* 0x2c */
	u32 reserved1;
	u32 control_bit8;		/* 0x50, for WDR_REG_CTL */
	u32 reserved2[4];
	/* the long exposure alone, if it is long enough */
	u8 switch_enable;		/* 0x64 */
	u8 reserved3[3];
	u32 switch_frames;		/* look at the exposure this often... */
	u32 switch_step;		/* or when it changed by more */
	u32 switch_ev;
	u32 reserved4[2];
	/* long exposure times that the tables with two or four sets are for */
	u32 thr_ev[4];			/* 0x7c */
	u32 weight_ev[2];
	u32 max_ev[2];
	u32 curve_ev[2];

	/* deghost: against the ghosts of things that moved between the exposures */
	u16 deghost_reg[11];		/* 0xa4, fields of the registers */
	u16 deghost_weight;		/* out */
	u16 reserved5[27];
	u16 deghost_x[5];

	u16 weight_x[2];		/* 0xfc, out: where the weight of the exposures changes */
	u16 weight_scale;
	u16 edge_x[2];
	u16 edge_shift;			/* out: log2 of x[1] - x[0], as all the shifts */
	u16 smooth_x[2];
	u16 smooth_y[2];
	u16 smooth_shift;		/* out */
	u16 output;			/* out with switch_enable */
	u16 gain[5];
	u16 pair0[2];			/* 0x11e */
	u16 pair0_shift;		/* out */
	u16 pair0_y[2];
	u16 pair1[2];
	u16 pair1_shift;		/* out */
	u16 pair1_y[2];
	u16 out_scale[2];
	u16 zone_height;		/* these two are ours, not the tuning file's */
	u16 zone_width;
	u16 luma[WDR_CURVE_POINTS];	/* 0x13a */
	u16 reserved6[58];

	u16 map_enable;			/* 0x1e0, 0: a map of levels from the ratio only */
	u16 blend_min;			/* variance of an uneven map */
	u16 reserved7[3];
	/* the deghost weight over the variance of the map */
	u16 var_enable;
	u16 var_x[2];
	u16 var_y[2];
	u16 weight_by_var;		/* out */
	struct wdr_deghost_ev by_ev;
	u16 weight_by_ev;		/* out */
	u16 deghost_ev_weight[8];	/* 0x202 */
	u16 thr[4][WDR_LEVELS];		/* 0x212, thresholds between motion and noise */

	u16 ratio_max;			/* 0x2ea */
	u16 reserved8;
	u16 short_max_enable;		/* measure short_max */
	u16 mean_zones;			/* for mean_short and mean_long: how many */
	struct wdr_offset offset[2];	/* of ratio, over the ratio */

	/* max: the mean of these and of max_by_ratio, weighted by the exposure */
	u16 luma_count[3];		/* 0x31e, for the brightness: pixels above it */
	struct wdr_table11 max_by_luma;
	struct wdr_table11 max_by_short;	/* mean_short, mean_long */
	struct wdr_table11 max_by_long;
	struct wdr_table5 max_by_bright;	/* the bright pixels, falling */

	/* tone curves, for five levels at two exposures */
	u16 curve_level[WDR_CURVE_NUM + 1];	/* 0x3cc */
	s16 curve[2][WDR_CURVE_NUM][WDR_CURVE_POINTS];
	u16 level_x[4];			/* the offset of level, over max */
	u16 level_y[4];

	/* the fix curve, of straight lines */
	u16 fix_x[WDR_FIX_KNOTS];	/* 0x5dc */
	u16 fix_enable;			/* make fix_y of fix[] */
	u16 fix_y[WDR_FIX_KNOTS];
	u16 reserved9[5];
	u16 fix_range[3][2];
	struct {			/* over the short mean, the ratio, the bright pixels */
		u16 y[2][WDR_FIX_KNOTS];	/* at both ends of fix_range */
		u16 reserved[3];
		u16 weight[3];		/* only in fix[0], .4 */
		u16 reserved1[4];
	} fix[3];

	u16 noise_enable;		/* 0x680: offset[0] over the brightness */
	u16 noise_luma[4];
	u16 reserved10;
	u16 noise_offset[4];		/* signed */
	u16 by_ratio_enable;
	u16 by_ratio_x[4];
	u16 by_ratio;			/* out */
	u16 by_ratio_y[4];
	struct wdr_table9 max_by_ratio;

	u16 dark_curve_enable;		/* 0x6d0: the base curve for a dark scene */
	u16 dark_luma[2];
	u16 dark_share[2];
	s16 max_weight[2][WDR_MAX_NUM];
	u8 deghost_shift[4];		/* 0x6ee, not used: calculated for the registers */
	/* weight_x over the count of bright pixels, at two exposures */
	struct {
		s16 bright[3];		/* pixels / 10000, falling */
		s16 weight_x[2][3];
	} weight_at[2];
	u8 deghost_y[5];
	u8 range_scale;
	u8 reserved11[7];
	u8 deghost_enable;		/* 0x723 */
	u8 stat_enable;			/* get the histograms of the colours */
	u8 weight_enable;		/* weight_x follows the exposure */
	u8 reserved12;
	u8 luma_weight[3];
	u8 reserved13[2];
};

/* What the driver made of a frame; the tuning tool gets it with the parameters. */
struct wdr_result {
	u32 exposure[WDR_EXP_NUM];
	u32 ratio[2];			/* long / short less an offset, .8 */
	u32 ratio_slope;
	u32 weight_slope;
	u32 level_share;
	u16 thr[WDR_LEVELS];
	u16 max;			/* the largest value after the fusion */
	u16 short_max;			/* the short exposure's */
	u16 max_wanted;			/* max before it is limited */
	u16 luma;
	u16 level;			/* chooses the tone curve */
	u16 luma_mean;
	u16 mean_short;			/* of the short exposure's brightest zones */
	u16 mean_long;			/* of the long one's darkest zones */
	u16 bright;			/* pixels / 10000 */
	u16 mean_ratio;
	u16 reserved;
};

/* what the hardware measured */
struct wdr_stat {
	u32 hist[WDR_EXPOSURES][WDR_COLORS][WDR_HIST_BINS];
	u32 short_max[4];		/* the largest values */
	u32 bright[2];			/* counts of bright pixels */
	u32 zone[WDR_EXPOSURES][WDR_ZONE_NUM];	/* sums */
	u32 luma_hist[WDR_LUMA_BINS];	/* of the short exposure */
};

struct wdr_state {
	struct wdr_params *param;	/* in use, in tparamsP */
	struct wdr_params shadow;	/* as the registers have them */
	bool running;			/* false: the first frame */
	struct wdr_result res;
	struct wdr_stat stat;
	u16 map[WDR_COLORS][WDR_MAP_POINTS];	/* long exposure's levels over the short one's */
	u16 curve[WDR_CURVE_POINTS];
	u16 fix[WDR_FIX_POINTS];
	u16 mean[WDR_EXPOSURES][WDR_MEANS];	/* of the zones, .4 */
	/* the picture */
	u16 zone_area[2][2];		/* [last row][last column] */
	u16 pixels;			/* / 10000 */
};

/* the global brightness for LCE, 12 bits */
extern u32 wdr_lce_para;

int tisp_wdr_init(int dev, const struct tisp_sensor_info *sensor);
int tisp_wdr_deinit(int dev);
void tisp_wdr_process_init(void);
void tisp_wdr_process_deinit(void);
int tisp_wdr_process(int dev);
int tisp_wdr_interrupt_static(int dev);
void tisp_wdr_frame_out(int dev);

/* from the AE: exposures with 10 fraction bits, gains with 16 */
int tisp_wdr_long_ev_update(int dev, u64 ev);
int tisp_wdr_short_ev_update(int dev, u64 ev);
int tisp_wdr_long_tgain_update(int dev, u64 gain);
int tisp_wdr_short_tgain_update(int dev, u64 gain);

int tisp_wdr_params_hard_refresh(int dev);
int tisp_wdr_default_reg_refresh(int dev);
int tisp_wdr_direct_reg_refresh(int dev);
int tisp_wdr_softout_reg_refresh(int dev);
int tisp_wdr_hardware_reg_refresh(int dev);
int tisp_wdr_dn_params_refresh(int dev);
int tisp_wdr_param_array_get(int dev, void *buf, u32 *size);
int tisp_wdr_param_array_set(int dev, const void *buf);

int tisp_wdr_pm_get_regsize(int dev, u32 *num);
int tisp_wdr_pm_suspend(int dev, u32 **buf);
int tisp_wdr_pm_resume(int dev);

void tisp_wdr_get_data(int dev, const void *data);
void Tiziano_wdr_fusion_fpga(int dev);
void Tiziano_wdr_deghost_fpga(int dev);

int tisp_wdr_absfun(u32 a, u32 b);
int tisp_wdr_minFun(int a, int b);
int tisp_wdr_maxFun(int a, int b);
int tisp_wdr_log2(int v);
int tisp_wdr_interplate(int x0, int x1, int y0, int y1, int x);
u32 tisp_wdr_exptime_update(u32 *exposure);
u32 tisp_wdr_degweight_ev(const struct wdr_deghost_ev *p, const u32 *ev, const u16 *weight,
			  u32 change, const u32 *exposure);
u32 tisp_wdr_get_map(const u32 *r0, const u32 *g0, const u32 *b0,
		     const u32 *r1, const u32 *g1, const u32 *b1,
		     u16 *map_r, u16 *map_g, u16 *map_b,
		     u16 *bin_r, u16 *bin_g, u16 *bin_b);
u32 tisp_wdr_getVar(const u16 *map);
void tisp_wdr_get_lum_s(const u32 *hist, const u16 *count, u16 *luma, const u8 *weight,
			const u16 *levels);
void tisp_wdr_quicksort(u16 *v, int first, int last);
void tisp_wdr_paixu(u16 *v, u32 num, int ascending);

#endif /* __TIZIANO_WDR_H__ */
