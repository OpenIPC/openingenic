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

#define WDR_HIST_BINS		256
#define WDR_MAP_POINTS		81
#define WDR_LEVELS		27	/* thresholds; 26 steps between them */
#define WDR_STEPS		(WDR_LEVELS - 1)
#define WDR_ZONES		15	/* in each direction */
#define WDR_ZONE_NUM		(WDR_ZONES * WDR_ZONES)
#define WDR_MEANS		256	/* room for the most that mean_zones can be */
#define WDR_LUMA_BINS		160
#define WDR_LUMA_POINTS		97
#define WDR_CURVE_KNOTS		33	/* of the tuned tone curves */
#define WDR_CURVE_POINTS	99	/* of the hardware's */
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

/* wdr_tuning.exposure[]: times, but the last one is a gain */
enum {
	WDR_EXP_SHORT,
	WDR_EXP_LONG,
	WDR_EXP_LONG_LAST = 7,		/* the last frame's */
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

/* deghost: against the ghosts of things that moved between the exposures */
struct wdr_deghost {
	u16 map_enable;			/* 0: a map of levels from the ratio only */
	u16 blend_min;			/* variance of an uneven map */
	u16 reserved0[3];
	/* the weight over the variance of the map */
	u16 var_enable;
	u16 var_x[2];
	u16 var_y[2];
	u16 weight_by_var;		/* out */
	/* and over the exposure, and its change since the last frame */
	u16 ev_enable;
	u16 change_enable;
	u16 change_max;			/* no weight from here on */
	u16 change_min;			/* the full weight below */
	u16 gain_max;			/* of the short exposure */
	u16 weight_by_ev;		/* out */
	u16 reserved1;
};

struct wdr_deghost_ev {
	u32 ev[8];
	u16 weight[8];
};

/* the thresholds at four exposure times */
struct wdr_thresholds {
	u16 thr[4][WDR_LEVELS];
	u32 ev[4];
};

/* The parameters of the fusion; "out": calculated for every frame. */
struct wdr_params {
	u16 weight_x[2];		/* where the weight of the exposures changes */
	u16 weight_scale;
	u16 weight_enable;		/* weight_x follows the exposure, out */
	u16 limit[2];
	u16 limit_enable;		/* so does limit, out */
	u16 smooth_x[2];
	u16 smooth_y[2];
	u16 smooth_shift;		/* out: log2 of x[1] - x[0] */
	u16 reserved0;
	u16 edge_x[2];
	u16 edge_shift;			/* out */
	u16 reserved1;
	u16 ratio[2];			/* out: long / short less an offset, .8 */
	u16 ratio_x[2];
	u16 level_share;		/* out */
	u16 max;			/* out: the largest value after the fusion */
	u16 short_max;			/* out: the short exposure's */
	u16 max_wanted;			/* out: max before it is limited */
	u16 short_max_enable;		/* measure short_max */
	u16 ratio_max;
	u16 detail_x[3];
	u16 detail_y[3];
	u16 reserved2;
	u16 noise_x[3];
	u16 noise_y[3];
	u16 reserved3;
	u8 log_start;			/* 0..15 */
	u8 log[4];
	u8 reserved4;
	u16 dark_x[2];
	u16 dark_shift;			/* out */
	u16 level;			/* out: chooses the tone curve */
	u16 gain[6];
	/* for registers only */
	u16 pair0[2];
	u16 pair0_shift;		/* out */
	u16 pair0_y[2];
	u16 pair1[2];
	u16 pair1_shift;		/* out */
	u16 pair1_y;
	u16 out_scale[2];
	u16 zone_height;		/* these two are ours, not the tuning file's */
	u16 zone_width;
	u16 mean_zones;			/* for mean_short and mean_long: how many */
	u8 output;
	u8 deghost_enable;
	u8 stat_enable;			/* get the histograms of the colours */
	u8 reserved5;

	/* 0x524: weight_x over the count of bright pixels, at two exposures */
	u32 weight_ev[2];
	struct {
		s16 bright[3];		/* pixels / 10000, falling */
		s16 weight_x[2][3];
	} weight_at[2];
	/* limit over the bright pixels and over the exposure: the higher one */
	u16 limit_bright[3];
	u16 limit_by_bright[2][3];
	u16 limit_ev[4];
	u16 limit_by_ev[2][4];
	struct wdr_offset offset[2];	/* of ratio, over the ratio */

	/* levels of the short exposure that so many pixels are above */
	u16 luma[3];			/* 0x5a6, out */
	u16 luma_mean;			/* out */
	u8 luma_weight[3];
	u8 reserved6;
	u16 luma_count[3];

	/* max: the mean of these and of max_by_ratio, weighted by the exposure */
	struct wdr_table11 max_by_luma;
	struct wdr_table11 max_by_short;	/* mean_short, mean_long */
	struct wdr_table11 max_by_long;
	struct wdr_table5 max_by_bright;	/* the bright pixels, falling */
	s16 max_weight[2][WDR_MAX_NUM];
	u32 max_ev[2];

	/* tone curves, for five levels at two exposures */
	u32 curve_ev[2];
	u16 curve_level[WDR_CURVE_NUM + 1];
	s16 curve[2][WDR_CURVE_NUM][WDR_CURVE_KNOTS];
	u16 level_x[4];			/* the offset of level, over max */
	u16 level_y[4];

	/* the fix curve, of straight lines */
	u16 fix_x[WDR_FIX_KNOTS];
	u16 fix_enable;			/* make fix_y of fix[] */
	u16 fix_y[WDR_FIX_KNOTS];	/* .4 */
	u16 reserved7;
	u16 mean_short;			/* 0x94c, out: of the short exposure's brightest zones */
	u16 mean_long;			/* out: of the long one's darkest zones */
	u16 bright;			/* out: pixels / 10000 */
	u16 mean_ratio;			/* out */
	u16 fix_range[3][2];
	struct {			/* over the short mean, the ratio, the bright pixels */
		u16 y[2][WDR_FIX_KNOTS];	/* at both ends of fix_range */
		u16 value[3];		/* only in fix[0], out */
		u16 weight[3];		/* only in fix[0], .4 */
		u16 reserved[4];
	} fix[3];

	u16 noise_enable;		/* 0x9d8: offset[0] over the brightness */
	u16 noise_luma[4];
	u16 reserved8;
	u16 noise_offset[4];		/* signed */
	u16 by_ratio_enable;
	u16 by_ratio_x[4];
	u16 by_ratio;			/* out */
	u16 by_ratio_y[4];
	struct wdr_table9 max_by_ratio;

	u16 dark_curve_enable;		/* 0xa28: a steeper curve for a dark scene */
	u16 dark_luma[2];
	u16 dark_share[2];
	u16 reserved9;

	/* the long exposure alone, if it is long enough */
	u32 reserved10[4];		/* 0xa34 */
	u32 switch_ev[2];
	u8 switch_enable;
	u8 reserved11[7];
	u32 switch_mode;		/* 0: gradually, 1: at once */
	u32 switch_frames;		/* look at the exposure this often... */
	u32 switch_step;		/* or when it changed by more */
	u32 reserved12[3];
};

/* The parameters as in the tuning file. */
struct wdr_tuning {
	u16 deghost_reg[12];		/* fields of the registers */
	u16 deghost_weight;		/* from the driver when WDR runs */
	u16 deghost_x[5];
	u8 deghost_shift[4];		/* out: log2 of the differences */
	u8 deghost_y[5];
	u8 reserved0[11];
	u32 exposure[WDR_EXP_NUM];	/* 0x38 */
	struct wdr_deghost deghost;	/* 0x5c */
	u8 reserved1[16];
	struct wdr_deghost_ev deghost_ev;	/* 0x90 */
	u8 reserved2[0x6c];
	u32 range_scale;		/* 0x12c */
	u8 reserved3[0x1a8];
	u16 label[WDR_LEVELS];		/* 0x2d8 */
	u16 thr[WDR_LEVELS];		/* out */
	u32 range[WDR_LEVELS];		/* 0x344, out: the reciprocals of thr */
	struct wdr_thresholds thr_ev;	/* 0x3b0 */
	struct wdr_params p;		/* 0x498 */
};

/* what the hardware measured */
struct wdr_stat {
	u32 hist[WDR_EXPOSURES][WDR_COLORS][WDR_HIST_BINS];
	u32 short_max[4];		/* the largest values */
	u32 bright[2];			/* counts of bright pixels */
	u32 zone[WDR_EXPOSURES][WDR_ZONE_NUM];	/* sums */
	u32 luma_hist[WDR_LUMA_BINS];	/* of the short exposure */
};

/* values for the registers that follow the picture */
struct wdr_result {
	u16 map[WDR_COLORS][WDR_MAP_POINTS];	/* long exposure's levels over the short one's */
	u32 ratio_slope;
	u32 weight_slope;
	u32 max_rcp;
	u32 detail_slope[2];
	u32 noise_rcp[2];
	u32 noise_slope[2];
	u32 limit_rcp;
	u32 max_log_rcp;
	u32 start_log_rcp;
	u16 luma[WDR_LUMA_POINTS];
	u16 curve[WDR_CURVE_POINTS];
	u16 fix[WDR_FIX_POINTS];
	u16 weight_x[2];
	u16 limit[2];
	u16 smooth_x[2];
	u16 smooth_y[2];
	u16 smooth_shift;
	u16 edge_x[2];
	u16 edge_shift;
	u16 ratio[2];
	u16 max;
	u16 short_max;
	u16 detail_x[2];
	u16 detail_y[2];
	u16 noise_x[3];
	u16 noise_y[3];
	u16 log_start;
	u16 log[4];
	u16 dark_x[2];
	u16 dark_shift;
	u16 gain[5];
	u16 weight_scale;
	u16 level_share;
	u16 pair0_y[2];
	u16 ratio_x[2];
};

struct wdr_state {
	bool running;			/* false: the first frame */
	struct wdr_tuning cur;		/* the parameters with the calculated ones */
	struct wdr_stat stat;
	struct wdr_result out;
	u16 mean[WDR_EXPOSURES][WDR_MEANS];	/* of the zones, .4 */
	/* the picture */
	u16 zone_area[2][2];		/* [last row][last column] */
	u16 pixels;			/* / 10000 */
};

/* the global brightness for LCE, 12 bits */
extern u32 wdr_lce_para[2];

/* log2 in both directions, by lines between these points */
extern u16 value_log2line[122];
extern u16 value_line2log[216];
extern u16 label_line2log[216];

int tisp_wdr_seco_init(u32 width, u32 height);
int tisp_wdr_main_process(void);
void tisp_wdr_seco_process(void);
void tisp_wdr_process_init(void);
void tisp_wdr_frame_out(int dev);
int tisp_wdr_main_interrupt_static(void);
int tisp_wdr_seco_interrupt_static(void);

int tisp_wdr_params_tool_refresh(int dev);
int tisp_wdr_params_used_refresh(int dev);
int tisp_wdr_default_reg_refresh(int dev);
int tisp_wdr_direct_reg_refresh(int dev);
int tisp_wdr_softout_reg_refresh(int dev);
int tisp_wdr_param_array_set_intel(int dev, const void *buf, u32 size);

void tisp_wdr_get_data(const void *data, int dev);
void Tiziano_wdr_fusion_fpga(struct wdr_state *s);
void Tiziano_wdr_deghost_fpga(struct wdr_state *s);

int tisp_wdr_absfun(u32 a, u32 b);
int tisp_wdr_minFun(int a, int b);
int tisp_wdr_maxFun(int a, int b);
int tisp_wdr_log2(int v);
int tisp_wdr_interplate(int x0, int x1, int y0, int y1, int x);
u32 tisp_wdr_exptime_update(u32 *exposure);
u32 tisp_wdr_degweight_ev(const struct wdr_deghost *p, const u32 *ev, const u16 *weight,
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
void u3bw(u32 *out, const u8 *in, u32 size);

#endif /* __TIZIANO_WDR_H__ */
