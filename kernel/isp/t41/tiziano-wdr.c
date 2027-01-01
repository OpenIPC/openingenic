/*
 * WDR, wide dynamic range: fusion of a long and a short exposure.  From the
 * histograms, the zones and the exposure times of a frame the driver derives
 * the map of the short exposure's levels to the long one's, thresholds that
 * tell motion from noise, and the curves of the fusion.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/errno.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-core.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"
#include "tiziano-wdr.h"

#define WDR_IRQ			11
#define WDR_EVENT		13
#define WDR_STAT_SIZE		0x1800
#define WDR_STAT_BUFS		4
#define WDR_VERSION		0x20220702

#define WDR_REG_VERSION		0x318
#define WDR_REG_BASE		0x6000
#define WDR_REG_START		0x6008
#define WDR_REG_CTL		0x600c
#define WDR_REG_STAT_ADDR	0x6010
#define WDR_REG_ZONE		0x602c
#define WDR_REG_STAT_SLOT	0x6030
#define WDR_REG_OUTPUT		0x6040
#define WDR_REG_OUT_SCALE	0x6048
#define WDR_REG_DEGHOST		0x604c
#define WDR_REG_LABEL		0x624c
#define WDR_REG_LABEL_SHIFT	0x6284
#define WDR_REG_DEGHOST_X	0x635c
#define WDR_REG_DEGHOST_SHIFT	0x6368
#define WDR_REG_DEGHOST_Y	0x6370
#define WDR_REG_LUMA		0x6380
#define WDR_REG_SMOOTH_X	0x6464
#define WDR_REG_SMOOTH_Y	0x6468
#define WDR_REG_SMOOTH_SHIFT	0x646c
#define WDR_REG_PAIR0		0x6470
#define WDR_REG_PAIR1_Y		0x6474
#define WDR_REG_PAIR0_Y		0x6478
#define WDR_REG_PAIR1		0x647c
#define WDR_REG_END		0x6480

/* the shadow RAM for what follows the picture: written as a stream of words */
#define WDR_RAM_CTL		0x50310
#define WDR_RAM_BEGIN		0x101
#define WDR_RAM_END		0x102
#define WDR_RAM_DATA		0x50314
#define WDR_RAM_ADDR		0x50410
#define WDR_RAM_SIZE		0x50414		/* words << 16 */
#define WDR_RAM_START		0x50418
#define WDR_RAM_BUSY		0x5041c

#define WDR_MAX_12BIT		0xfff
#define WDR_RANGE_ONE		0x10000
#define WDR_MAX_STEP		50	/* change of the maximum from frame to frame */
#define WDR_DEGHOST_WEIGHT_MAX	32
#define WDR_LUMA_BRIGHT		3900

/*
 * The statistics as the hardware stores them; the zones and the brightness are
 * packed in three bytes each.  The zones' rows are of the long and the short
 * exposure in turn.
 */
struct wdr_stat_buf {
	u8 zone[WDR_ZONES][WDR_EXPOSURES][WDR_ZONES * 3];
	u8 reserved0[2];
	u16 short_max[4];
	u32 bright[2];
	u8 luma_hist[WDR_LUMA_BINS * 3];
	/* three counts of 21 bits in two words */
	u32 hist[WDR_EXPOSURES][WDR_HIST_BINS][2];
};

/* memory for the level maps */
struct wdr_map_scratch {
	u16 bin[WDR_COLORS][WDR_HIST_BINS];
	/* of one colour */
	u32 sum_long[WDR_HIST_BINS];
	u32 sum_short[WDR_HIST_BINS];
	u16 map[WDR_HIST_BINS];
};

/* One device.  What the exposure control sets is used from the next frame on. */
static struct wdr_dev {
	struct wdr_state *state;	/* NULL while it is off */
	void *stat_buf;			/* WDR_STAT_BUFS times WDR_STAT_SIZE */
	u32 ev_long;
	u32 ev_short;
	u8 ev_changed;			/* since the start */
	bool enable_deghost;		/* after the first frame */
} wdr_dev[2];

/* these exist once for both devices */
static struct wdr_map_scratch *wdr_scratch;
static u64 wdr_tgain_short;
static bool wdr_running;		/* there was a frame, maybe before a restart */
static u16 wdr_last_max;		/* the last frame's wdr_result.max_wanted */
static u16 wdr_fix_y[WDR_FIX_KNOTS];	/* the fix curve in use */
static struct {
	u16 ev;				/* at the last look */
	u8 frames;			/* since then */
} wdr_switch;



/* the brightness of the bins of the short exposure's histogram */
static const u16 wdr_luma_levels[WDR_LUMA_BINS] = {
	63, 127, 191, 255, 319, 383, 447, 511, 575, 639,
	703, 767, 831, 895, 959, 1023, 1087, 1151, 1215, 1279,
	1343, 1407, 1471, 1535, 1599, 1663, 1727, 1791, 1855, 1919,
	1983, 2047, 2063, 2079, 2095, 2111, 2127, 2143, 2159, 2175,
	2191, 2207, 2223, 2239, 2255, 2271, 2287, 2303, 2319, 2335,
	2351, 2367, 2383, 2399, 2415, 2431, 2447, 2463, 2479, 2495,
	2511, 2527, 2543, 2559, 2575, 2591, 2607, 2623, 2639, 2655,
	2671, 2687, 2703, 2719, 2735, 2751, 2767, 2783, 2799, 2815,
	2831, 2847, 2863, 2879, 2895, 2911, 2927, 2943, 2959, 2975,
	2991, 3007, 3023, 3039, 3055, 3071, 3087, 3103, 3119, 3135,
	3151, 3167, 3183, 3199, 3215, 3231, 3247, 3263, 3279, 3295,
	3311, 3327, 3343, 3359, 3375, 3391, 3407, 3423, 3439, 3455,
	3471, 3487, 3503, 3519, 3535, 3551, 3567, 3583, 3599, 3615,
	3631, 3647, 3663, 3679, 3695, 3711, 3727, 3743, 3759, 3775,
	3791, 3807, 3823, 3839, 3855, 3871, 3887, 3903, 3919, 3935,
	3951, 3967, 3983, 3999, 4015, 4031, 4047, 4063, 4079, 4095,
};

/* the tone curve that the tuned ones start from */
static const u16 wdr_curve_base[WDR_CURVE_POINTS] = {
	0, 255, 511, 1023, 2047, 3071, 4095, 4095, 4095, 4095,
	4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
	4095, 4095, 4095, 4095, 4095,
};

/* the levels that the points of a map are for */
static const u16 wdr_map_levels[WDR_MAP_POINTS] = {
	0, 15, 31, 47, 63, 79, 95, 111, 127, 143,
	159, 175, 191, 207, 223, 239, 255, 287, 319, 351,
	383, 415, 447, 479, 511, 575, 639, 703, 767, 831,
	895, 959, 1023, 1087, 1151, 1215, 1279, 1343, 1407, 1471,
	1535, 1599, 1633, 1727, 1791, 1855, 1919, 1983, 2047, 2111,
	2175, 2239, 2303, 2367, 2431, 2495, 2559, 2623, 2687, 2751,
	2815, 2879, 2943, 3007, 3071, 3135, 3199, 3263, 3327, 3391,
	3455, 3519, 3583, 3647, 3711, 3775, 3839, 3903, 3967, 4031,
	4095,
};

/* the levels that the thresholds are for */
static const u16 wdr_label[WDR_LEVELS] = {
	0, 31, 63, 95, 127, 191, 255, 383, 511, 639,
	767, 895, 1023, 1151, 1279, 1407, 1535, 1663, 1791, 1919,
	2047, 2175, 2303, 2431, 2559, 2687, 2815,
};

/* log2 of the steps between them */
static const u8 wdr_label_shift[WDR_STEPS] = {
	5, 5, 5, 5, 6, 6, 7, 7, 7, 7,
	7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
	7, 7, 7, 7, 7, 7,
};

/* ---- small helpers ---- */

int tisp_wdr_absfun(u32 a, u32 b)
{
	return tiz_absdiff(a, b);
}

int tisp_wdr_minFun(int a, int b)
{
	return min(a, b);
}

int tisp_wdr_maxFun(int a, int b)
{
	return max(a, b);
}

/* The base 2 logarithm, rounded up: 1 to 15. */
int tisp_wdr_log2(int v)
{
	int i;

	for (i = 1; i < 15; i++)
		if (v <= 1 << i)
			break;
	return i;
}

/* The value at x of the line through (x0, y0) and (x1, y1), rounded. */
int tisp_wdr_interplate(int x0, int x1, int y0, int y1, int x)
{
	int dx = x1 - x0;

	return ((y1 - y0) * (x - x0) + (dx >> 1)) / dx + y0;
}

/*
 * The same without signs: the quotient is wrong where the line falls.  Some of
 * the tables have always been used like that, and are tuned for it.
 */
static u32 wdr_line_unsigned(u32 x0, u32 x1, u32 y0, u32 y1, u32 x)
{
	u32 dx = x1 - x0;

	return ((y1 - y0) * (x - x0) + (dx >> 1)) / dx + y0;
}

/* The segment of x[n] in which v lies, given x[0] <= v < x[n - 1]. */
static int wdr_segment(const u16 *x, int n, u32 v)
{
	int i;

	for (i = 1; i < n - 1; i++)
		if (v < x[i])
			break;
	return i - 1;
}

/* The value of a table at v. */
static u16 wdr_lookup(const u16 *x, const u16 *y, int n, u32 v)
{
	int i;

	if (v < x[0])
		return y[0];
	if (v >= x[n - 1])
		return y[n - 1];
	i = wdr_segment(x, n, v);
	return tisp_wdr_interplate(x[i], x[i + 1], y[i], y[i + 1], v);
}

static u16 wdr_lookup_unsigned(const u16 *x, const u16 *y, int n, u32 v)
{
	int i;

	if (v < x[0])
		return y[0];
	if (v >= x[n - 1])
		return y[n - 1];
	i = wdr_segment(x, n, v);
	return wdr_line_unsigned(x[i], x[i + 1], y[i], y[i + 1], v);
}

#define WDR_TABLE(t, v) \
	((t).enable == 1 ? wdr_lookup((t).x, (t).y, ARRAY_SIZE((t).x), v) : (t).off)

/* The value for a number of bright pixels, from three numbers that fall. */
static u32 wdr_by_bright(const u32 *x, const int *y, u32 v)
{
	u32 dx;
	int i;

	if (v > x[0])
		return y[0];
	if (v <= x[2])
		return y[2];
	i = v <= x[1];
	dx = x[i] - x[i + 1];
	return ((y[i + 1] - y[i]) * (x[i] - v) + (dx >> 1)) / dx + y[i];
}

/* The change of the long exposure since the last call. */
u32 tisp_wdr_exptime_update(u32 *exposure)
{
	u32 change = tiz_absdiff(exposure[WDR_EXP_LONG_LAST], exposure[WDR_EXP_LONG]);

	exposure[WDR_EXP_LONG_LAST] = exposure[WDR_EXP_LONG];
	return change;
}

/*
 * The mean of the brightness, from the levels that three shares of the pixels
 * are above.
 */
void tisp_wdr_get_lum_s(const u32 *hist, const u16 *count, u16 *luma, const u8 *weight,
			const u16 *levels)
{
	int i, bin = WDR_LUMA_BINS;
	u16 sum = 0;

	for (i = 0; i < 3; i++) {
		while (--bin >= 0) {
			sum += hist[bin];
			if (sum >= count[i]) {
				luma[i] = levels[bin];
				break;
			}
		}
	}
	luma[3] = (weight[0] * luma[0] + weight[1] * luma[1] + weight[2] * luma[2] + 5) / 10;
}

void tisp_wdr_quicksort(u16 *v, int first, int last)
{
	while (first < last) {
		int i = first, j;

		for (j = first + 1; j <= last; j++) {
			if (v[j] < v[first]) {
				i++;
				swap(v[i], v[j]);
			}
		}
		swap(v[first], v[i]);
		tisp_wdr_quicksort(v, first, i - 1);
		first = i + 1;
	}
}

/* Move the smallest or the largest num of the zones to the front, sorted. */
void tisp_wdr_paixu(u16 *v, u32 num, int ascending)
{
	int i, j;

	for (i = 0; i < num && i < WDR_ZONE_NUM; i++)
		for (j = i + 1; j < WDR_ZONE_NUM; j++)
			if (ascending ? v[j] < v[i] : v[j] > v[i])
				swap(v[i], v[j]);
}

/* ---- exposure, from the AE ---- */

int tisp_wdr_long_ev_update(int dev, u64 ev)
{
	wdr_dev[dev].ev_long = ev >> 10;
	wdr_dev[dev].ev_changed = 1;
	return 0;
}

int tisp_wdr_short_ev_update(int dev, u64 ev)
{
	wdr_dev[dev].ev_short = ev >> 10;
	return 0;
}

int tisp_wdr_long_tgain_update(int dev, u64 gain)
{
	return 0;
}

int tisp_wdr_short_tgain_update(int dev, u64 gain)
{
	wdr_tgain_short = gain >> 16;
	return 0;
}

/* ---- deghost ---- */

/* The weight by the exposure and by its change; none above gain_max. */
u32 tisp_wdr_degweight_ev(const struct wdr_deghost_ev *p, const u32 *ev, const u16 *weight,
			  u32 change, const u32 *exposure)
{
	u32 exp = exposure[WDR_EXP_LONG], w, v;
	int i;

	w = exposure[WDR_EXP_GAIN_SHORT] <= p->gain_max ? weight[0] : 0;

	if (p->ev_enable == 1) {
		if (exp <= ev[0]) {
			v = weight[0];
		} else if (exp > ev[7]) {
			v = weight[7];
		} else {
			for (i = 0; i < 7; i++)
				if (ev[i] < exp && exp <= ev[i + 1])
					break;
			v = i == 7 ? 0 : wdr_line_unsigned(ev[i], ev[i + 1], weight[i],
							   weight[i + 1], exp);
		}
		w = min(w, v);
	}

	if (p->change_enable == 1) {
		u32 range = p->change_max - p->change_min;

		if (change >= p->change_max)
			v = 0;
		else if (change >= p->change_min)
			v = ((p->change_max - change) * WDR_DEGHOST_WEIGHT_MAX +
			     (range >> 1)) / range;
		else
			v = WDR_DEGHOST_WEIGHT_MAX;
		w = min(w, v);
	}

	return w;
}

/*
 * One colour: for each bin of the short exposure the one with as many pixels
 * below it in the long exposure.  bin[] gets its number from 1 on, map[] the
 * levels at WDR_MAP_POINTS points, more of them at the dark end.  map[0] is
 * left out.
 */
static void wdr_match(struct wdr_map_scratch *t, const u32 *hist_long, const u32 *hist_short,
		      u16 *map, u16 *bin)
{
	int i, j, best = 0;

	t->sum_long[0] = hist_long[0];
	t->sum_short[0] = hist_short[0];
	for (i = 1; i < WDR_HIST_BINS; i++) {
		t->sum_long[i] = t->sum_long[i - 1] + hist_long[i];
		t->sum_short[i] = t->sum_short[i - 1] + hist_short[i];
	}

	for (i = 0; i < WDR_HIST_BINS; i++) {
		int distance = tiz_absdiff(t->sum_long[best], t->sum_short[i]);

		for (j = best + 1; j < WDR_HIST_BINS; j++) {
			int d = tiz_absdiff(t->sum_long[j], t->sum_short[i]);

			if (d <= distance) {
				distance = d;
				best = j;
			}
		}
		bin[i] = best + 1;
		t->map[i] = bin[i] * 16 - 1;
	}

	for (i = 0; i < WDR_MAP_POINTS - 1; i++) {
		if (i < 16)
			map[i + 1] = t->map[i];
		else if (i < 24)
			map[i + 1] = t->map[i * 2 - 15];
		else
			map[i + 1] = t->map[i * 4 - 61];
	}
}

/* The maps of all colours; returns a measure of the short exposure's dark pixels. */
u32 tisp_wdr_get_map(const u32 *r0, const u32 *g0, const u32 *b0,
		     const u32 *r1, const u32 *g1, const u32 *b1,
		     u16 *map_r, u16 *map_g, u16 *map_b,
		     u16 *bin_r, u16 *bin_g, u16 *bin_b)
{
	if (!wdr_scratch)
		return 0;

	wdr_match(wdr_scratch, r0, r1, map_r, bin_r);
	wdr_match(wdr_scratch, b0, b1, map_b, bin_b);
	wdr_match(wdr_scratch, g0, g1, map_g, bin_g);
	return (wdr_scratch->sum_short[0] + wdr_scratch->sum_short[1] +
		wdr_scratch->sum_short[2] + wdr_scratch->sum_short[3] + 0x400) >> 11;
}

/* The variance of the steps (times 10) of a map, below bin 200. */
u32 tisp_wdr_getVar(const u16 *map)
{
	int i, sum = 0, var = 0;
	u32 n = 1, mean;

	/* the original went on to the last bin, and compared what is behind the map */
	for (i = 1; i < WDR_HIST_BINS - 1; i++) {
		if (map[i] < 200 && map[i + 1] < 200) {
			n++;
			sum += (map[i] - map[i - 1] + 1) / 2;
		}
	}

	mean = (sum * 10 + (n >> 1)) / n;
	for (i = 1; i <= n && i < WDR_HIST_BINS - 1; i++) {
		int d = (map[i + 1] - map[i - 1] + 1) / 2 * 10 - mean;

		var += d * d;
	}
	return ((n >> 1) + var) / n;
}

/* The level maps.  Returns the variance of the map, 0 without one. */
static u32 wdr_deghost_map(struct wdr_state *s)
{
	const struct wdr_params *p = s->param;
	u32 (*hist)[WDR_COLORS][WDR_HIST_BINS] = s->stat.hist;
	u16 (*bin)[WDR_HIST_BINS] = wdr_scratch->bin;
	u16 *map = s->map[WDR_G];
	u32 var = 0;
	int i;

	if (p->map_enable == 1) {
		tisp_wdr_get_map(hist[WDR_LONG][WDR_R], hist[WDR_LONG][WDR_G],
				 hist[WDR_LONG][WDR_B], hist[WDR_SHORT][WDR_R],
				 hist[WDR_SHORT][WDR_G], hist[WDR_SHORT][WDR_B],
				 s->map[WDR_R], s->map[WDR_G], s->map[WDR_B],
				 bin[WDR_R], bin[WDR_G], bin[WDR_B]);
		var = tisp_wdr_getVar(bin[WDR_G]);
		/*
		 * An uneven map was to be blended with the last frame's, but what
		 * was taken for that one is the new map.  What is left of it is that
		 * the long exposure is never the darker one.
		 */
		if (var >= p->blend_min)
			for (i = 1; i < WDR_MAP_POINTS; i++)
				map[i] = max(map[i], wdr_map_levels[i]);
		/* map[0] by the line through the next two */
		map[0] = min(((map[1] * 31 + 8 - map[2] * 15) & 0xfffff) >> 4, 15);
	} else if (p->map_enable == 0) {
		const u32 *exp = s->res.exposure;
		u32 ratio = (exp[WDR_EXP_LONG] * 128 + (exp[WDR_EXP_SHORT] >> 1)) /
			    max_t(u32, exp[WDR_EXP_SHORT], 1);

		for (i = 0; i < WDR_MAP_POINTS; i++)
			map[i] = min_t(u32, ratio * wdr_map_levels[i] >> 7, WDR_MAX_12BIT);
	} else {
		return 0;
	}

	/* the green one is used for all colours */
	memcpy(s->map[WDR_R], map, sizeof(s->map[WDR_R]));
	memcpy(s->map[WDR_B], map, sizeof(s->map[WDR_B]));
	return var;
}

/* The thresholds between motion and noise. */
static void wdr_deghost_thresholds(struct wdr_state *s)
{
	const struct wdr_params *p = s->param;
	u32 exp = s->res.exposure[WDR_EXP_LONG];
	const u32 *ev = p->thr_ev;
	int i, k;

	for (k = 0; k < ARRAY_SIZE(p->thr_ev); k++)
		if (exp < ev[k])
			break;

	if (k == 0 || k == ARRAY_SIZE(p->thr_ev)) {
		memcpy(s->res.thr, p->thr[k ? k - 1 : 0], sizeof(s->res.thr));
		return;
	}
	for (i = 0; i < WDR_LEVELS; i++)
		s->res.thr[i] = tisp_wdr_interplate(ev[k - 1], ev[k], p->thr[k - 1][i],
						    p->thr[k][i], exp);
}

/* The smaller one of the weights that are in use. */
static void wdr_set_deghost_weight(struct wdr_params *p)
{
	const struct wdr_deghost_ev *t = &p->by_ev;
	bool by_ev = t->ev_enable == 1 || t->change_enable == 1 || wdr_tgain_short > t->gain_max;

	if (p->var_enable == 1)
		p->deghost_weight = by_ev ? min(p->weight_by_ev, p->weight_by_var) :
					    p->weight_by_var;
	else if (p->var_enable == 0 && by_ev)
		p->deghost_weight = p->weight_by_ev;
}

void Tiziano_wdr_deghost_fpga(int dev)
{
	struct wdr_state *s = wdr_dev[dev].state;
	struct wdr_params *p = s->param;
	u32 *exposure = s->res.exposure;
	u32 var;

	p->weight_by_ev = tisp_wdr_degweight_ev(&p->by_ev, p->deghost_ev, p->deghost_ev_weight,
						(u16)tisp_wdr_exptime_update(exposure), exposure);

	var = wdr_deghost_map(s);
	if (p->var_enable == 1 && s->running && var >= p->var_x[0]) {
		if (var < p->var_x[1])
			p->weight_by_var = wdr_line_unsigned(p->var_x[0], p->var_x[1],
							     p->var_y[0], p->var_y[1], var);
		else
			p->weight_by_var = p->var_y[1];
	}

	wdr_deghost_thresholds(s);
}

/* ---- fusion ---- */

/* A value at the exposure from two, at exposures ev[0] and ev[1]. */
static int wdr_between(const u32 *ev, u32 exp, int low, int high)
{
	if (exp < ev[0])
		return low;
	if (exp >= ev[1])
		return high;
	return tisp_wdr_interplate(ev[0], ev[1], low, high, exp);
}

/* Where the weight of the exposures changes. */
static void wdr_weight(struct wdr_params *p, u32 exp, u32 bright, u32 pixels)
{
	u32 x[3];
	int y[3];
	int i, k;

	for (i = 0; i < 3; i++)
		x[i] = (s16)wdr_between(p->weight_ev, exp, p->weight_at[0].bright[i],
					p->weight_at[1].bright[i]) * pixels;
	for (k = 0; k < 2; k++) {
		for (i = 0; i < 3; i++)
			y[i] = (s16)wdr_between(p->weight_ev, exp, p->weight_at[0].weight_x[k][i],
						p->weight_at[1].weight_x[k][i]);
		p->weight_x[k] = wdr_by_bright(x, y, bright);
	}
}

/* The first offset of the ratio in a noisy scene; it limits the table's third value. */
static s16 wdr_noise_offset(struct wdr_params *p, u32 v, s16 offset)
{
	const u16 *x = p->noise_luma;
	u16 *y = p->noise_offset;

	if (offset < y[2])
		y[2] = offset;

	/* the first two values count as negative; the others are not signed in between */
	if (v < x[0])
		return -y[0];
	if (v < x[1])
		return -tisp_wdr_interplate(x[0], x[1], y[0], y[1], v);
	if (v < x[2])
		return tisp_wdr_interplate(x[1], x[2], -(s16)y[1], y[2], v);
	if (v < x[3])
		return tisp_wdr_interplate(x[2], x[3], y[2], y[3], v);
	return y[3];
}

/* The brightness of the short exposure: three levels and their mean. */
static void wdr_measure_luma(struct wdr_state *s, u16 *luma)
{
	const struct wdr_params *p = s->param;

	tisp_wdr_get_lum_s(s->stat.luma_hist, p->luma_count, luma, p->luma_weight,
			   wdr_luma_levels);
}

/* The ratio of the exposures (.8), and what the fusion uses for it. */
static u32 wdr_ratio(struct wdr_state *s, u16 *luma)
{
	struct wdr_params *p = s->param;
	const struct wdr_offset *o = p->offset;
	const u32 *exposure = s->res.exposure;
	u32 ratio = (exposure[WDR_EXP_LONG] * 256 + (exposure[WDR_EXP_SHORT] >> 1)) /
		    max_t(u32, exposure[WDR_EXP_SHORT], 1);
	s16 offset = 0;

	ratio = min_t(u32, ratio & 0xffff, p->ratio_max << 8) & 0xffff;

	if (o[0].enable == 1) {
		offset = wdr_lookup(o[0].x, o[0].y, ARRAY_SIZE(o[0].x), ratio);
		if (p->noise_enable == 1) {
			wdr_measure_luma(s, luma);
			offset = wdr_noise_offset(p, luma[3], offset);
		}
	}
	s->res.ratio[0] = ratio - offset;
	if (o[1].enable == 1)
		offset = wdr_lookup(o[1].x, o[1].y, ARRAY_SIZE(o[1].x), ratio);
	s->res.ratio[1] = ratio - offset;

	return ratio;
}

/*
 * The means of the long exposure's darkest and the short one's brightest zones,
 * and their ratio.
 */
static void wdr_zone_means(struct wdr_state *s, u32 exposure_ratio)
{
	struct wdr_params *p = s->param;
	u32 num = p->mean_zones & 0xff, sum[WDR_EXPOSURES] = { 0, 0 };
	u32 ratio;
	int i, k;

	memset(s->mean, 0, sizeof(s->mean));
	for (i = 0; i < WDR_ZONE_NUM; i++) {
		bool last_row = i / WDR_ZONES == WDR_ZONES - 1;
		bool last_column = i % WDR_ZONES == WDR_ZONES - 1;
		int area = s->zone_area[last_row][last_column];

		for (k = 0; k < WDR_EXPOSURES; k++)
			s->mean[k][i] = (int)(s->stat.zone[k][i] * 16 + (area >> 1)) / area;
	}
	tisp_wdr_paixu(s->mean[WDR_LONG], num, 1);
	tisp_wdr_paixu(s->mean[WDR_SHORT], 10, 0);
	for (k = 0; k < WDR_EXPOSURES; k++)
		for (i = 0; i < num; i++)
			sum[k] += s->mean[k][i];

	/* the second one is right for ten zones only */
	s->res.mean_long = ((num >> 1) + sum[WDR_LONG]) / max_t(u32, num, 1) + 1;
	s->res.mean_short = (sum[WDR_SHORT] + 5) / 10;

	ratio = (int)(exposure_ratio * s->res.mean_short) / max_t(int, s->res.mean_long, 1) >> 8;
	if (p->by_ratio_enable == 1)
		p->by_ratio = wdr_lookup(p->by_ratio_x, p->by_ratio_y, ARRAY_SIZE(p->by_ratio_x),
					 ratio);
	s->res.mean_ratio = min_t(u32, ratio, 0xffff);
}

/* The largest value after the fusion, not smoothed or limited. */
static u32 wdr_wanted_max(struct wdr_state *s, u32 bright, u16 *luma)
{
	const struct wdr_params *p = s->param;
	const struct wdr_table5 *t = &p->max_by_bright;
	u32 value[WDR_MAX_NUM], sum = 8;
	int i;

	if (p->max_by_luma.enable == 1 && p->noise_enable == 0)
		wdr_measure_luma(s, luma);
	value[0] = WDR_TABLE(p->max_by_luma, luma[3]);
	value[1] = WDR_TABLE(p->max_by_short, s->res.mean_short);
	value[2] = WDR_TABLE(p->max_by_long, s->res.mean_long);
	value[4] = WDR_TABLE(p->max_by_ratio, s->res.mean_ratio);

	if (t->enable != 1) {
		value[3] = t->off;
	} else if (t->x[0] * s->pixels < bright) {
		value[3] = t->y[0];
	} else if (t->x[4] * s->pixels >= bright) {
		value[3] = t->y[4];
	} else {
		u32 x;

		for (i = 1; i < 4; i++)
			if (t->x[i] * s->pixels < bright)
				break;
		x = t->x[i] * s->pixels;
		value[3] = (u16)((t->y[i - 1] - t->y[i]) * (bright - x) /
				 (t->x[i - 1] * s->pixels - x) + t->y[i]);
	}

	for (i = 0; i < WDR_MAX_NUM; i++)
		sum += value[i] * wdr_between(p->max_ev, s->res.exposure[WDR_EXP_LONG],
					      p->max_weight[0][i], p->max_weight[1][i]);
	return sum >> 4;
}

/* It changes by WDR_MAX_STEP in a frame. */
static u32 wdr_smooth_max(u32 max, bool running)
{
	if (running) {
		if (wdr_last_max < max)
			max = wdr_last_max + min_t(u16, max - wdr_last_max, WDR_MAX_STEP);
		else
			max = wdr_last_max - min_t(u16, wdr_last_max - max, WDR_MAX_STEP);
	}
	wdr_last_max = max;
	return max;
}

/* The fix curve, a mean of three that lie each between two; it follows by one a frame. */
static void wdr_fix_knots(struct wdr_state *s)
{
	struct wdr_params *p = s->param;
	const u16 value[] = { s->res.mean_short, s->res.mean_ratio, s->res.bright };
	u32 sum;
	int i, k;

	for (i = 0; i < WDR_FIX_KNOTS; i++) {
		sum = 0;
		for (k = 0; k < ARRAY_SIZE(value); k++) {
			const u16 *x = p->fix_range[k];
			u16 y;

			if (value[k] <= x[0])
				y = p->fix[k].y[0][i];
			else if (value[k] > x[1])
				y = p->fix[k].y[1][i];
			else
				y = tisp_wdr_interplate(x[0], x[1], p->fix[k].y[0][i],
							p->fix[k].y[1][i], value[k]);
			sum += y * p->fix[0].weight[k];
		}
		p->fix_y[i] = sum >> 4;

		if (wdr_fix_y[i] < p->fix_y[i])
			wdr_fix_y[i]++;
		else if (wdr_fix_y[i] > p->fix_y[i])
			wdr_fix_y[i]--;
		p->fix_y[i] = wdr_fix_y[i];
	}
}

/* Use the long exposure alone if it is long enough. */
static void wdr_switch_output(struct wdr_params *p, u32 exp, bool running)
{
	if (!running)
		wdr_switch.ev = exp;
	if (p->switch_step < (u16)tiz_absdiff(exp, wdr_switch.ev) || wdr_switch.frames == 0) {
		p->output = exp < p->switch_ev ? WDR_OUTPUT_FUSED : WDR_OUTPUT_LONG;
		wdr_switch.ev = exp;
	}
	if (++wdr_switch.frames > p->switch_frames)
		wdr_switch.frames = 0;
}

/* The level: how much brighter the result gets than the short exposure, .5 */
static void wdr_level(struct wdr_state *s, u32 max)
{
	const struct wdr_params *p = s->param;
	u32 share = 32;
	u16 level;

	if (max > WDR_MAX_12BIT)
		share = (u16)((max * 32 + (s->res.short_max >> 1)) /
			      max_t(u32, s->res.short_max, 1));
	level = share - wdr_lookup_unsigned(p->level_x, p->level_y, ARRAY_SIZE(p->level_x), max);
	s->res.level = level;
	s->res.level_share = (u16)((int)(level * 256 + (share >> 1)) / max_t(int, share, 1));
}

/*
 * The tone curve for a level above the first one: one of the tuned ones, or
 * between two, or below them between "base" and the first one.  The distances
 * of the first four are fixed, whatever curve_level[] says.
 */
static void wdr_curve_at_level(const struct wdr_params *p, const s16 (*curve)[WDR_CURVE_POINTS],
			       const u16 *base, u32 level, u16 *out)
{
	static const u8 shift[] = { 5, 6, 7, 7 };
	int i, k, d, dx;

	for (k = 1; k <= WDR_CURVE_NUM; k++)
		if (level <= p->curve_level[k])
			break;
	if (k > WDR_CURVE_NUM) {
		memcpy(out, curve[WDR_CURVE_NUM - 1], sizeof(*curve));
		return;
	}

	d = (u16)(level - p->curve_level[k - 1]);
	dx = p->curve_level[k] - p->curve_level[k - 1];
	for (i = 0; i < WDR_CURVE_POINTS; i++) {
		int low = k == 1 ? base[i] : curve[k - 2][i];
		int v = (curve[k - 1][i] - low) * d;

		if (k <= ARRAY_SIZE(shift))
			out[i] = ((v + (1 << shift[k - 1] >> 1)) >> shift[k - 1]) + low;
		else
			out[i] = (v + (dx >> 1)) / dx + low;
	}
}

/*
 * The tone curve, between those for two exposures.  Above the first exposure
 * the last frame's curve is the base of the first level, and stays below it.
 */
static void wdr_tone_curve(struct wdr_state *s)
{
	const struct wdr_params *p = s->param;
	u32 exp = s->res.exposure[WDR_EXP_LONG], level = s->res.level;
	u16 low[WDR_CURVE_POINTS], high[WDR_CURVE_POINTS];
	int i, d, dx;

	if (level <= p->curve_level[0]) {
		if (exp <= p->curve_ev[0] || exp > p->curve_ev[1])
			memcpy(s->curve, wdr_curve_base, sizeof(s->curve));
		return;
	}
	if (exp <= p->curve_ev[0]) {
		wdr_curve_at_level(p, p->curve[0], wdr_curve_base, level, s->curve);
		return;
	}
	if (exp > p->curve_ev[1]) {
		wdr_curve_at_level(p, p->curve[1], s->curve, level, s->curve);
		return;
	}

	wdr_curve_at_level(p, p->curve[0], s->curve, level, low);
	wdr_curve_at_level(p, p->curve[1], s->curve, level, high);
	d = (u16)(exp - p->curve_ev[0]);
	dx = p->curve_ev[1] - p->curve_ev[0];
	for (i = 0; i < WDR_CURVE_POINTS; i++)
		s->curve[i] = (((s16)high[i] - (s16)low[i]) * d + (dx >> 1)) / dx + low[i];
}

/* In a dark scene the base curve, or a part of it. */
static void wdr_dark_curve(struct wdr_state *s, u16 *luma)
{
	const struct wdr_params *p = s->param;
	u16 share = 128;
	int i;

	if (p->noise_enable == 0 && p->max_by_luma.enable == 0)
		wdr_measure_luma(s, luma);
	if (luma[0] > WDR_LUMA_BRIGHT)
		luma[2] = (luma[2] + luma[1]) >> 1;
	if (luma[2] > p->dark_luma[1])
		return;
	if (luma[2] > p->dark_luma[0])
		share = tisp_wdr_interplate(p->dark_luma[0], p->dark_luma[1],
					    p->dark_share[0], p->dark_share[1], luma[2]);

	for (i = 0; i < WDR_CURVE_POINTS; i++)
		s->curve[i] = min_t(u16, (wdr_curve_base[i] * share +
					  (128 - share) * s->curve[i]) >> 7, WDR_MAX_12BIT);
}

/* The fix curve for the hardware: straight lines, 128 levels to a point. */
static void wdr_fix_curve(const struct wdr_params *p, u16 *out)
{
	u16 x[WDR_FIX_KNOTS] = { 0 };
	s16 slope[WDR_FIX_KNOTS - 1];
	int i, k;

	for (i = 0; i < WDR_FIX_KNOTS - 1; i++) {
		int dx;

		x[i + 1] = (p->fix_x[i + 1] + 0x40) >> 7;
		dx = x[i + 1] - x[i];
		slope[i] = 0;
		/* knots at the same point: the original divided by zero */
		if (p->fix_x[i + 1] != p->fix_x[i] && dx)
			slope[i] = ((p->fix_y[i + 1] - p->fix_y[i]) * 16 + dx / 2) / dx;
	}

	out[0] = p->fix_y[0] << 4;
	for (i = 1; i < WDR_FIX_POINTS; i++) {
		for (k = 0; k < WDR_FIX_KNOTS - 2; k++)
			if (i <= x[k + 1])
				break;
		out[i] = out[i - 1] + slope[k];
	}
	for (i = 0; i < WDR_FIX_POINTS; i++)
		out[i] >>= 4;
}

/* The slopes and shifts of the fusion's parameters. */
static void wdr_slopes(struct wdr_state *s)
{
	struct wdr_params *p = s->param;
	int dx;

	/* the original divided by zero if ratio_x[] are the same */
	dx = max_t(int, p->ratio_x[1] - p->ratio_x[0], 1);
	s->res.ratio_slope = ((s->res.ratio[1] - s->res.ratio[0]) * 0x400 + (dx >> 1)) / dx;
	dx = max(p->weight_x[1] - p->weight_x[0], 1);
	s->res.weight_slope = (p->weight_scale * 0x1000 + (dx >> 1)) / dx;

	p->pair0_shift = tisp_wdr_log2(p->pair0[1] - p->pair0[0]);
	p->pair1_shift = tisp_wdr_log2(p->pair1[1] - p->pair1[0]);
	p->smooth_shift = tisp_wdr_log2(p->smooth_x[1] - p->smooth_x[0]);
	p->edge_shift = tisp_wdr_log2(p->edge_x[1] - p->edge_x[0]);
}

void Tiziano_wdr_fusion_fpga(int dev)
{
	struct wdr_state *s = wdr_dev[dev].state;
	struct wdr_params *p = s->param;
	struct wdr_result *res = &s->res;
	u32 exp = res->exposure[WDR_EXP_LONG], bright = s->stat.bright[1];
	u32 ratio, short_max = WDR_MAX_12BIT, max;
	u16 luma[4] = { 0 };		/* three levels and their mean */

	if (p->weight_enable == 1)
		wdr_weight(p, exp, bright, s->pixels);
	ratio = wdr_ratio(s, luma);
	if (p->short_max_enable == 1)
		short_max = ((s->stat.short_max[0] + s->stat.short_max[1] + s->stat.short_max[2] +
			      s->stat.short_max[3]) & 0x3ffff) >> 2;

	wdr_zone_means(s, ratio);
	bright = min_t(u32, bright, 0xffff);
	res->bright = bright / max_t(u32, s->pixels, 1);
	max = wdr_smooth_max(wdr_wanted_max(s, bright, luma), s->running);
	res->max_wanted = max;
	if (p->weight_x[0] <= WDR_MAX_12BIT) {
		max = min(max, (res->ratio[0] * short_max + 0x80) >> 8);
	} else {
		short_max = WDR_MAX_12BIT;
		max = WDR_MAX_12BIT;
	}
	res->max = max;
	res->short_max = short_max;
	res->luma = luma[0];
	res->luma_mean = luma[3];

	if (!s->running)
		memcpy(wdr_fix_y, p->fix_y, sizeof(wdr_fix_y));
	if (p->fix_enable == 1)
		wdr_fix_knots(s);
	if (p->switch_enable == 1)
		wdr_switch_output(p, exp, s->running);

	wdr_level(s, max);
	wdr_tone_curve(s);
	if (p->dark_curve_enable == 1)
		wdr_dark_curve(s, luma);
	wdr_fix_curve(p, s->fix);
	wdr_slopes(s);
}

/* ---- registers ---- */

/* two of num values to a register, a last one alone */
static void wdr_write16(u32 reg, const u16 *v, int num, u32 mask)
{
	int i;

	for (i = 0; i < num; i += 2, reg += 4)
		system_reg_write(reg, i + 1 < num ? tiz_pack16(v[i] & mask, v[i + 1] & mask) :
						    v[i] & mask);
}

static void wdr_write8(u32 reg, const u8 *v, int num, u32 mask)
{
	int i;

	for (i = 0; i < num; i += 2, reg += 4)
		system_reg_write(reg, i + 1 < num ? tiz_pack16(v[i] & mask, v[i + 1] & mask) :
						    v[i] & mask);
}

/* the same to the shadow RAM */
static void wdr_ram16(const u16 *v, int num, u32 mask)
{
	int i;

	for (i = 0; i < num; i += 2)
		wdr_write16(WDR_RAM_DATA, v + i, min(num - i, 2), mask);
}

static void wdr_ram8(const u8 *v, int num, u32 mask)
{
	int i;

	for (i = 0; i < num; i += 2)
		wdr_write8(WDR_RAM_DATA, v + i, min(num - i, 2), mask);
}

static void wdr_ram(u32 v)
{
	system_reg_write(WDR_RAM_DATA, v);
}

static void wdr_get_deghost_shift(const struct wdr_params *p, u8 *shift)
{
	int i;

	for (i = 0; i < 4; i++)
		shift[i] = tisp_wdr_log2(p->deghost_x[i + 1] - p->deghost_x[i]);
}

static void wdr_write_ctl(const struct wdr_params *shadow, u32 deghost)
{
	system_reg_write(WDR_REG_CTL, (shadow->control_bit8 & 1) << 8 |
				      (shadow->stat_enable & 1) << 4 | (deghost & 1));
}

/* Take over the parameters for the registers. */
int tisp_wdr_params_hard_refresh(int dev)
{
	struct wdr_state *s = wdr_dev[dev].state;

	s->shadow = *s->param;
	return 0;
}

/* The registers of the levels and the zones, which are never changed later. */
int tisp_wdr_default_reg_refresh(int dev)
{
	const struct wdr_state *s = wdr_dev[dev].state;

	if (s->param->deghost_enable == 1) {
		wdr_write16(WDR_REG_LABEL, wdr_label, WDR_LEVELS, 0xfff);
		wdr_write8(WDR_REG_LABEL_SHIFT, wdr_label_shift, WDR_STEPS, 0xf);
	}
	system_reg_write(WDR_REG_ZONE,
			 tiz_pack16(s->shadow.zone_height & 0xff, s->shadow.zone_width & 0x1ff));
	return 0;
}

/* The registers that are parameters. */
int tisp_wdr_direct_reg_refresh(int dev)
{
	const struct wdr_state *s = wdr_dev[dev].state;
	const struct wdr_params *p = &s->shadow;
	const u16 *r = p->deghost_reg;
	u8 shift[4];

	if (s->param->deghost_enable == 1) {
		wdr_get_deghost_shift(p, shift);
		system_reg_write(WDR_REG_DEGHOST, tiz_pack16(r[5] & 0xfff, r[6] & 0xfff));
		system_reg_write(WDR_REG_DEGHOST + 4, tiz_pack16(r[7] & 0xfff, r[8] & 0xff));
		system_reg_write(WDR_REG_DEGHOST + 8, tiz_pack16(r[9] & 0x1ff, r[10] & 0x3ff));
		system_reg_write(WDR_REG_DEGHOST + 12, (r[0] & 0x3f) | (r[4] & 0x3f) << 8);
		system_reg_write(WDR_REG_DEGHOST + 16,
				 (r[1] & 0xff) | (r[2] & 0x1f) << 8 | (r[3] & 0xf) << 16 |
				 (p->deghost_weight & 0x3f) << 24);
		wdr_write16(WDR_REG_DEGHOST_X, p->deghost_x, 5, 0xfff);
		wdr_write8(WDR_REG_DEGHOST_SHIFT, shift, 4, 0xf);
		wdr_write8(WDR_REG_DEGHOST_Y, p->deghost_y, 5, 0x1f);
	}

	wdr_write_ctl(p, p->deghost_enable);
	system_reg_write(WDR_REG_START, 1);
	system_reg_write(WDR_REG_OUTPUT, p->output & 3);
	system_reg_write(WDR_REG_OUT_SCALE,
			 tiz_pack16(p->out_scale[1] & 0xfff, p->out_scale[0] & 0xfff));
	wdr_write16(WDR_REG_SMOOTH_X, p->smooth_x, 2, 0xfff);
	wdr_write16(WDR_REG_SMOOTH_Y, p->smooth_y, 2, 0x7ff);
	system_reg_write(WDR_REG_SMOOTH_SHIFT, p->smooth_shift & 0xf);
	system_reg_write(WDR_REG_PAIR0, (p->pair0[0] & 0xfff) | (p->pair0[1] & 0xfff) << 16 |
					p->pair0_shift << 28);
	system_reg_write(WDR_REG_PAIR1_Y, tiz_pack16(p->pair1_y[0] & 0xf, p->pair1_y[1] & 0x7f));
	wdr_write16(WDR_REG_PAIR0_Y, p->pair0_y, 2, 0x7f);
	system_reg_write(WDR_REG_PAIR1, (p->pair1[0] & 0xfff) | (p->pair1[1] & 0xfff) << 16 |
					p->pair1_shift << 28);
	wdr_write16(WDR_REG_LUMA, p->luma, WDR_CURVE_POINTS, 0xfff);
	return 0;
}

/* The deghost part of the shadow RAM. */
static void wdr_ram_deghost(const struct wdr_state *s)
{
	const struct wdr_params *p = &s->shadow;
	u8 shift[4];
	int i;

	wdr_get_deghost_shift(p, shift);
	wdr_ram16(s->map[WDR_R], WDR_MAP_POINTS, 0xfff);
	wdr_ram16(s->map[WDR_G], WDR_MAP_POINTS, 0xfff);
	wdr_ram16(s->map[WDR_B], WDR_MAP_POINTS, 0xfff);
	wdr_ram16(wdr_label, WDR_LEVELS, 0xfff);
	wdr_ram8(wdr_label_shift, WDR_STEPS, 0xf);
	wdr_ram16(s->res.thr, WDR_LEVELS, 0xfff);
	for (i = 0; i < WDR_LEVELS; i++) {
		int thr = s->res.thr[i];	/* their reciprocals */

		wdr_ram((thr ? ((thr >> 1) + s->param->range_scale * 0x4000) / thr : WDR_RANGE_ONE) &
			0x1ffff);
	}
	wdr_ram16(p->deghost_x, 5, 0xfff);
	wdr_ram8(shift, 4, 0xf);
	wdr_ram8(p->deghost_y, 5, 0x1f);
	wdr_ram(0);
}

/* The global brightness: the fix curve's mean, mixed with where the weight changes. */
static void wdr_set_lce_para(const struct wdr_params *p)
{
	int i, v = 0;

	for (i = 0; i < WDR_FIX_KNOTS; i++)
		v += p->fix_y[i];
	v = min((0x100 - v / 5) * 16, WDR_MAX_12BIT);
	wdr_lce_para = (v * p->gain[4] + (0x100 - p->gain[4]) * p->weight_x[0]) / 0x100;
}

/* What follows the picture. */
int tisp_wdr_softout_reg_refresh(int dev)
{
	const struct wdr_state *s = wdr_dev[dev].state;
	const struct wdr_params *p = &s->shadow;
	const struct wdr_result *res = &s->res;
	bool deghost = s->param->deghost_enable == 1;

	wdr_set_lce_para(s->param);
	if (system_reg_read(WDR_RAM_BUSY)) {
		isp_printf(ISP_WARNING_LEVEL, "Info [ISP] <wdr> : shadow ram busy\n");
		return 0;
	}

	/* without deghost its part, which comes first, is left out */
	system_reg_write(WDR_RAM_ADDR, deghost ? 96 : 896);
	system_reg_write(WDR_RAM_SIZE, (deghost ? 257 : 57) << 16);
	system_reg_write(WDR_RAM_CTL, WDR_RAM_BEGIN);
	if (deghost)
		wdr_ram_deghost(s);
	wdr_ram16(p->luma, WDR_CURVE_POINTS, 0xfff);
	wdr_ram16(s->curve, WDR_CURVE_POINTS, 0xfff);
	wdr_ram16(s->fix, WDR_FIX_POINTS, 0x1ff);
	wdr_ram16(p->gain, ARRAY_SIZE(p->gain), 0x1ff);
	wdr_ram16(p->weight_x, 2, 0xfff);
	wdr_ram((p->weight_scale & 0x1fff) << 16);
	wdr_ram16(p->edge_x, 2, 0x1fff);
	wdr_ram(p->edge_shift & 0xf);
	wdr_ram(res->max);
	wdr_ram(res->short_max & 0xfff);
	wdr_ram(tiz_pack16(p->ratio_x[0] & 0xfff, p->ratio_x[1] & 0xfff));
	wdr_ram(tiz_pack16(res->ratio[0] & 0x1fff, res->ratio[1] & 0x1fff));
	wdr_ram(res->ratio_slope & 0xffffff);
	wdr_ram(res->weight_slope & 0x1ffffff);
	wdr_ram(res->level_share & 0x1ff);
	system_reg_write(WDR_RAM_CTL, WDR_RAM_END);
	system_reg_write(WDR_RAM_START, 1);
	system_reg_write(WDR_REG_OUTPUT, p->output & 3);
	return 0;
}

int tisp_wdr_hardware_reg_refresh(int dev)
{
	tisp_wdr_default_reg_refresh(dev);
	tisp_wdr_direct_reg_refresh(dev);
	tisp_wdr_softout_reg_refresh(dev);
	return 0;
}

/* The long exposure alone. */
void tisp_wdr_frame_out(int dev)
{
	system_reg_write(WDR_REG_OUTPUT, WDR_OUTPUT_LONG);
	system_reg_write(WDR_REG_CTL, (wdr_dev[dev].state->param->stat_enable & 1) << 4);
}

/* ---- parameters ---- */

/* The parameters for a tuning tool, and behind them the results. */
int tisp_wdr_param_array_get(int dev, void *buf, u32 *size)
{
	const struct wdr_state *s = wdr_dev[dev].state;

	if (!s)		/* started without WDR; was not checked */
		return -EINVAL;
	memcpy(buf, s->param, sizeof(*s->param));
	memcpy(buf + sizeof(*s->param), &s->res, sizeof(s->res));
	*size = sizeof(*s->param) + sizeof(s->res);
	return 0;
}

int tisp_wdr_param_array_set(int dev, const void *buf)
{
	if (!wdr_dev[dev].state)
		return -EINVAL;
	memcpy(wdr_dev[dev].state->param, buf, sizeof(struct wdr_params));
	tisp_wdr_params_hard_refresh(dev);
	return tisp_wdr_direct_reg_refresh(dev);
}

/* The day and night sets changed. */
int tisp_wdr_dn_params_refresh(int dev)
{
	tisp_wdr_params_hard_refresh(dev);
	return tisp_wdr_hardware_reg_refresh(dev);
}

/* ---- statistics ---- */

static u32 wdr_get24(const u8 *v)
{
	return v[0] | v[1] << 8 | v[2] << 16;
}

/* Take over a buffer of the hardware's. */
void tisp_wdr_get_data(int dev, const void *data)
{
	const struct wdr_stat_buf *buf = data;
	struct wdr_state *s = wdr_dev[dev].state;
	struct wdr_stat *stat = &s->stat;
	/*
	 * The original meant the mean with the last frame's values here, but it
	 * clears those first.
	 */
	int shift = wdr_running;
	int i, k, row;

	BUILD_BUG_ON(sizeof(*buf) > WDR_STAT_SIZE);

	for (row = 0; row < WDR_ZONES; row++)
		for (k = 0; k < WDR_EXPOSURES; k++)
			for (i = 0; i < WDR_ZONES; i++)
				stat->zone[k][row * WDR_ZONES + i] =
					wdr_get24(&buf->zone[row][k][i * 3]);
	for (i = 0; i < ARRAY_SIZE(stat->short_max); i++)
		stat->short_max[i] = (buf->short_max[i] & 0xfff) >> shift;
	for (i = 0; i < ARRAY_SIZE(stat->bright); i++)
		stat->bright[i] = (buf->bright[i] & 0x7fffff) >> shift;
	for (i = 0; i < WDR_LUMA_BINS; i++)
		stat->luma_hist[i] = wdr_get24(&buf->luma_hist[i * 3]);

	if (s->param->stat_enable != 1)
		return;
	for (k = 0; k < WDR_EXPOSURES; k++) {
		for (i = 0; i < WDR_HIST_BINS; i++) {
			const u32 *v = buf->hist[k][i];

			stat->hist[k][WDR_R][i] = v[0] & 0x1fffff;
			stat->hist[k][WDR_G][i] = (v[1] & 0x3ff) << 11 | v[0] >> 21;
			stat->hist[k][WDR_B][i] = v[1] >> 10 & 0x1fffff;
		}
	}
}

int tisp_wdr_interrupt_static(int dev)
{
	struct tisp_event event = { .id = WDR_EVENT };
	u8 *buf;

	if (!wdr_dev[dev].state)	/* stopped */
		return 1;
	buf = wdr_dev[dev].stat_buf + system_reg_read(WDR_REG_STAT_SLOT) * WDR_STAT_SIZE;

	private_dma_cache_sync(NULL, buf, WDR_STAT_SIZE, DMA_BIDIRECTIONAL);
	tisp_wdr_get_data(dev, buf);
	tisp_event_push(0, &event);
	return 1;
}

/* ---- a frame ---- */

/* The event's callback. */
int tisp_wdr_process(int dev)
{
	struct wdr_dev *d = &wdr_dev[dev];
	struct wdr_state *s = d->state;
	u32 *exposure;

	if (!s)				/* stopped */
		return 0;
	s->running = wdr_running;

	/* the exposure is always the first device's */
	if (wdr_dev[0].ev_changed == 1) {
		exposure = s->res.exposure;
		exposure[WDR_EXP_LONG_LAST] = exposure[WDR_EXP_LONG];
		exposure[WDR_EXP_GAIN_SHORT] = wdr_tgain_short;
		exposure[WDR_EXP_SHORT] = wdr_dev[0].ev_short;
		exposure[WDR_EXP_LONG] = wdr_dev[0].ev_long;
		if (!s->running)
			exposure[WDR_EXP_LONG_LAST] = exposure[WDR_EXP_LONG];
	}

	if (s->param->deghost_enable == 1) {
		Tiziano_wdr_deghost_fpga(dev);
		wdr_set_deghost_weight(s->param);
	}
	Tiziano_wdr_fusion_fpga(dev);
	if (d->enable_deghost) {
		system_reg_write(WDR_REG_START, 1);
		d->enable_deghost = false;
		wdr_write_ctl(&s->shadow, s->param->deghost_enable);
	}
	tisp_wdr_params_hard_refresh(dev);
	tisp_wdr_softout_reg_refresh(dev);
	wdr_running = true;
	return 0;
}

/* ---- power management ---- */

int tisp_wdr_pm_get_regsize(int dev, u32 *num)
{
	if (global_wdr_en[dev])
		*num += (WDR_REG_END - WDR_REG_BASE) / 4;
	return 0;
}

int tisp_wdr_pm_suspend(int dev, u32 **buf)
{
	u32 reg;

	if (!global_wdr_en[dev])
		return 0;
	for (reg = WDR_REG_BASE; reg < WDR_REG_END; reg += 4) {
		*(*buf)++ = reg;
		*(*buf)++ = system_reg_read(reg);
	}
	return 0;
}

int tisp_wdr_pm_resume(int dev)
{
	if (global_wdr_en[dev])
		tisp_wdr_softout_reg_refresh(0);
	return 0;
}

/* ---- start and stop ---- */

/* what both devices need */
void tisp_wdr_process_init(void)
{
	if (!wdr_scratch)
		wdr_scratch = private_kmalloc(sizeof(*wdr_scratch), GFP_KERNEL);
}

void tisp_wdr_process_deinit(void)
{
	private_kfree(wdr_scratch);
	wdr_scratch = NULL;
}

/* The sizes of the zones and of the picture, h * w. */
static void wdr_set_size(struct wdr_state *s, u32 height, u32 width)
{
	u16 h = (height - 1) / WDR_ZONES + 1, w = (width - 1) / WDR_ZONES + 1;
	u16 last_h = height - h * (WDR_ZONES - 1), last_w = width - w * (WDR_ZONES - 1);

	s->param->zone_height = h;
	s->param->zone_width = w;
	s->zone_area[0][0] = h * w;
	s->zone_area[0][1] = h * last_w;
	s->zone_area[1][0] = last_h * w;
	s->zone_area[1][1] = last_h * last_w;
	s->pixels = (width * height + 5000) / 10000;
}

int tisp_wdr_init(int dev, const struct tisp_sensor_info *sensor)
{
	struct wdr_dev *d = &wdr_dev[dev];
	struct wdr_state *s;
	int i;

	BUILD_BUG_ON(sizeof(struct wdr_params) != TISP_WDR_PARAM_SIZE);

	s = private_kmalloc(sizeof(*s), GFP_KERNEL);
	d->stat_buf = private_kmalloc(WDR_STAT_BUFS * WDR_STAT_SIZE, GFP_KERNEL);
	tisp_wdr_process_init();
	if (!s || !d->stat_buf || !wdr_scratch) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d: out of memory\n", __func__, __LINE__);
		private_kfree(s);
		private_kfree(d->stat_buf);
		d->stat_buf = NULL;
		return -ENOMEM;
	}
	memset(s, 0, sizeof(*s));
	s->param = (struct wdr_params *)tparamsP[dev]->wdr;
	d->state = s;

	for (i = 0; i < WDR_STAT_BUFS; i++)
		system_reg_write(WDR_REG_STAT_ADDR + i * 4,
				 virt_to_phys(d->stat_buf) + i * WDR_STAT_SIZE);
	system_reg_write(WDR_REG_STAT_SLOT, 3);

	wdr_set_size(s, sensor->height, sensor->width);
	tisp_wdr_params_hard_refresh(dev);
	/* the long exposure alone until the first frame or new parameters */
	s->shadow.deghost_enable = 0;
	s->shadow.output = WDR_OUTPUT_LONG;
	tisp_wdr_default_reg_refresh(dev);
	tisp_wdr_direct_reg_refresh(dev);
	d->enable_deghost = true;

	system_irq_func_set(dev, dev * TISP_SEC_IRQ + WDR_IRQ, tisp_wdr_interrupt_static);
	tisp_event_set_cb(dev, WDR_EVENT, tisp_wdr_process);
	system_reg_write(WDR_REG_VERSION, WDR_VERSION);

	tpm_cb[TISP_PM_WDR].get_regsize = tisp_wdr_pm_get_regsize;
	tpm_cb[TISP_PM_WDR].suspend = tisp_wdr_pm_suspend;
	tpm_cb[TISP_PM_WDR].resume = tisp_wdr_pm_resume;
	return 0;
}

int tisp_wdr_deinit(int dev)
{
	struct wdr_dev *d = &wdr_dev[dev];

	private_kfree(d->state);
	private_kfree(d->stat_buf);
	d->state = NULL;
	d->stat_buf = NULL;
	memset(&tpm_cb[TISP_PM_WDR], 0, sizeof(tpm_cb[TISP_PM_WDR]));
	return 0;
}
