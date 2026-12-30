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
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-core.h"
#include "tiziano-tparams.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"
#include "tiziano-wdr.h"

#define WDR_IRQ			11
#define WDR_EVENT		15
#define WDR_STAT_SIZE		0x1800

#define WDR_REG(dev)		(0x6000 + (dev) * 0x800)
#define WDR_REG_OUTPUT		0x040
#define WDR_REG_OUT_SCALE	0x048
#define WDR_REG_DEGHOST		0x04c
#define WDR_REG_DEGHOST_WEIGHT	0x05c
#define WDR_REG_MAP_R		0x060
#define WDR_REG_MAP_G		0x104
#define WDR_REG_MAP_B		0x1a8
#define WDR_REG_LABEL		0x24c
#define WDR_REG_LABEL_SHIFT	0x284
#define WDR_REG_THR		0x2b8
#define WDR_REG_RANGE		0x2f0
#define WDR_REG_DEGHOST_X	0x35c
#define WDR_REG_DEGHOST_SHIFT	0x368
#define WDR_REG_DEGHOST_Y	0x370
#define WDR_REG_DEGHOST_MODE	0x37c
#define WDR_REG_DETAIL_X	0x380
#define WDR_REG_DETAIL_Y	0x384
#define WDR_REG_DETAIL_SLOPE	0x388
#define WDR_REG_LOG		0x390
#define WDR_REG_RATIO_X		0x394
#define WDR_REG_RATIO		0x39c
#define WDR_REG_RATIO_SLOPE	0x3a0
#define WDR_REG_WEIGHT_X	0x3a4
#define WDR_REG_WEIGHT_SLOPE	0x3a8
#define WDR_REG_MAX		0x3ac
#define WDR_REG_MAX_RCP		0x3b0
#define WDR_REG_SHORT_MAX	0x3b4
#define WDR_REG_START_LOG_RCP	0x3b8
#define WDR_REG_LIMIT		0x3bc
#define WDR_REG_LIMIT_RCP	0x3c0
#define WDR_REG_SMOOTH_X	0x3c4
#define WDR_REG_SMOOTH_Y	0x3c8
#define WDR_REG_SMOOTH_SHIFT	0x3cc
#define WDR_REG_EDGE_X		0x3d0
#define WDR_REG_EDGE_SHIFT	0x3d4
#define WDR_REG_LOG_START	0x3d8
#define WDR_REG_MAX_LOG_RCP	0x3dc
#define WDR_REG_NOISE_X		0x3e0
#define WDR_REG_NOISE_X2	0x3e4
#define WDR_REG_NOISE_Y		0x3e8
#define WDR_REG_DARK_X		0x3ec
#define WDR_REG_DARK_SHIFT	0x3f0
#define WDR_REG_NOISE_SLOPE	0x3f4
#define WDR_REG_NOISE_RCP	0x3fc
#define WDR_REG_SHARE		0x404
#define WDR_REG_PAIR0		0x408
#define WDR_REG_PAIR1		0x40c
#define WDR_REG_PAIR_Y		0x410
#define WDR_REG_LUMA		0x420
#define WDR_REG_CURVE		0x4e4
#define WDR_REG_FIX		0x5ac
#define WDR_REG_GAIN		0x5f0
#define WDR_REG_WEIGHT_SCALE	0x5fc
#define WDR_REG_ZONE		0x600
#define WDR_REG_ENABLE		0x604

#define WDR_MAX_12BIT		0xfff
#define WDR_RANGE_ONE		0x10000
#define WDR_MAX_STEP		50	/* change of the maximum from frame to frame */
#define WDR_FIX_FRAMES		21	/* the fix curve moves a step this often */
#define WDR_DEGHOST_WEIGHT_MAX	32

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
	struct wdr_tuning *tuning;	/* the parameters as they were set */
	struct wdr_state *state;	/* NULL while it is off */
	u32 ev_long;
	u32 ev_short;
	u64 tgain_short;
	u8 ev_changed;			/* since the start */
	u8 running;			/* there was a frame, maybe before a restart */
	u16 zone_height;
	u16 zone_width;
} wdr_dev[2];

/* these exist once for both devices */
static struct wdr_map_scratch *wdr_scratch;
static u16 wdr_last_max;		/* the last frame's wdr_params.max_wanted */
static u16 wdr_fix_y[WDR_FIX_KNOTS];	/* the fix curve in use */
static u8 wdr_fix_frames;
static struct {
	u16 ev;				/* at the last look */
	u16 change;			/* since then */
	u16 max;
	u16 weight_x[2];
	u8 frames;
} wdr_switch = {
	.max = WDR_MAX_12BIT,
};

u32 wdr_lce_para[2] = {
	WDR_MAX_12BIT, WDR_MAX_12BIT,
};

u16 value_log2line[122] = {
	256, 265, 275, 285, 296, 306, 318, 329, 341, 354,
	367, 380, 394, 409, 424, 439, 455, 472, 489, 507,
	526, 545, 565, 586, 607, 629, 652, 676, 701, 727,
	753, 781, 810, 839, 870, 902, 935, 969, 1005, 1041,
	1080, 1119, 1160, 1203, 1247, 1292, 1340, 1389, 1440, 1492,
	1547, 1604, 1662, 1723, 1786, 1852, 1920, 1990, 2063, 2139,
	2217, 2298, 2382, 2470, 2560, 2654, 2751, 2852, 2956, 3065,
	3177, 3293, 3414, 3539, 3669, 3803, 3942, 4087, 4236, 4392,
	4552, 4719, 4892, 5071, 5257, 5450, 5649, 5856, 6071, 6293,
	6524, 6763, 7010, 7267, 7533, 7809, 8095, 8392, 8699, 9018,
	9348, 9691, 10046, 10414, 10795, 11191, 11601, 12026, 12466, 12923,
	13396, 13887, 14396, 14923, 15470, 16037, 16624, 17233, 17864, 18519,
	19197, 19197,
};

u16 value_line2log[216] = {
	0, 4817, 6109, 6849, 7370, 7773, 8101, 8378, 8617, 8828,
	9017, 9187, 9343, 9486, 9619, 9742, 9857, 10067, 10256, 10426,
	10581, 10724, 10856, 10979, 11094, 11816, 12328, 12726, 13050, 13325,
	13562, 13772, 13959, 14129, 14284, 14426, 14558, 14681, 14796, 14904,
	15005, 15102, 15193, 15280, 15362, 15441, 15517, 15590, 15660, 15727,
	15791, 15854, 15914, 15973, 16029, 16084, 16137, 16188, 16239, 16287,
	16335, 16381, 16426, 16470, 16513, 16555, 16596, 16636, 16675, 16713,
	16750, 16787, 16823, 16858, 16893, 16927, 16960, 16993, 17025, 17056,
	17087, 17117, 17147, 17177, 17206, 17234, 17262, 17290, 17317, 17344,
	17370, 17396, 17422, 17447, 17472, 17496, 17520, 17544, 17568, 17591,
	17614, 17637, 17659, 17681, 17703, 17725, 17746, 17767, 17788, 17808,
	17829, 17849, 17869, 17888, 17908, 17927, 17946, 17965, 17983, 18002,
	18020, 18038, 18056, 18074, 18091, 18109, 18126, 18143, 18160, 18176,
	18193, 18209, 18226, 18242, 18258, 18273, 18289, 18305, 18320, 18335,
	18351, 18366, 18380, 18395, 18410, 18424, 18439, 18453, 18467, 18481,
	18495, 18523, 18550, 18577, 18603, 18629, 18655, 18680, 18705, 18729,
	18753, 18777, 18801, 18824, 18847, 18870, 18892, 18914, 18936, 18958,
	18979, 19000, 19021, 19041, 19062, 19082, 19102, 19121, 19141, 19160,
	19179, 19198, 19217, 19235, 19253, 19271, 19289, 19307, 19324, 19342,
	19359, 19376, 19393, 19409, 19426, 19442, 19459, 19475, 19491, 19507,
	19522, 19538, 19553, 19568, 19584, 19599, 19613, 19628, 19643, 19657,
	19672, 19686, 19700, 19714, 19728, 19728,
};

u16 label_line2log[216] = {
	1, 15, 31, 47, 63, 79, 95, 111, 127, 143,
	159, 175, 191, 207, 223, 239, 255, 287, 319, 351,
	383, 415, 447, 479, 511, 767, 1023, 1279, 1535, 1791,
	2047, 2303, 2559, 2815, 3071, 3327, 3583, 3839, 4095, 4351,
	4607, 4863, 5119, 5375, 5631, 5887, 6143, 6399, 6655, 6911,
	7167, 7423, 7679, 7935, 8191, 8447, 8703, 8959, 9215, 9471,
	9727, 9983, 10239, 10495, 10751, 11007, 11263, 11519, 11775, 12031,
	12287, 12543, 12799, 13055, 13311, 13567, 13823, 14079, 14335, 14591,
	14847, 15103, 15359, 15615, 15871, 16127, 16383, 16639, 16895, 17151,
	17407, 17663, 17919, 18175, 18431, 18687, 18943, 19199, 19455, 19711,
	19967, 20223, 20479, 20735, 20991, 21247, 21503, 21759, 22015, 22271,
	22527, 22783, 23039, 23295, 23551, 23807, 24063, 24319, 24575, 24831,
	25087, 25343, 25599, 25855, 26111, 26367, 26623, 26879, 27135, 27391,
	27647, 27903, 28159, 28415, 28671, 28927, 29183, 29439, 29695, 29951,
	30207, 30463, 30719, 30975, 31231, 31487, 31743, 31999, 32255, 32511,
	32767, 33279, 33791, 34303, 34815, 35327, 35839, 36351, 36863, 37375,
	37887, 38399, 38911, 39423, 39935, 40447, 40959, 41471, 41983, 42495,
	43007, 43519, 44031, 44543, 45055, 45567, 46079, 46591, 47103, 47615,
	48127, 48639, 49151, 49663, 50175, 50687, 51199, 51711, 52223, 52735,
	53247, 53759, 54271, 54783, 55295, 55807, 56319, 56831, 57343, 57855,
	58367, 58879, 59391, 59903, 60415, 60927, 61439, 61951, 62463, 62975,
	63487, 63999, 64511, 65023, 65535, 65535,
};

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

static const u16 wdr_luma_curve[WDR_LUMA_POINTS] = {
	0, 96, 192, 280, 360, 440, 510, 580, 650, 710,
	770, 830, 892, 953, 1013, 1073, 1131, 1185, 1235, 1285,
	1342, 1409, 1484, 1556, 1618, 1668, 1714, 1765, 1826, 1889,
	1946, 1993, 2033, 2072, 2115, 2162, 2210, 2253, 2291, 2325,
	2359, 2395, 2433, 2472, 2511, 2546, 2578, 2607, 2636, 2666,
	2696, 2727, 2758, 2787, 2815, 2842, 2867, 2891, 2914, 2936,
	2958, 2980, 3002, 3024, 3047, 3088, 3122, 3155, 3195, 3234,
	3267, 3302, 3341, 3373, 3398, 3428, 3464, 3497, 3526, 3555,
	3589, 3625, 3659, 3693, 3728, 3757, 3778, 3801, 3830, 3864,
	3898, 3932, 3965, 3998, 4031, 4063, 4095,
};

/* the tone curve that the tuned ones start from */
static const s16 wdr_curve_base[WDR_CURVE_KNOTS] = {
	0, 16, 32, 48, 64, 96, 128, 160, 192, 224,
	256, 320, 384, 448, 512, 640, 768, 896, 1024, 1152,
	1280, 1408, 1536, 1792, 2048, 2304, 2560, 2816, 3072, 3328,
	3584, 3840, 4095,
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

/* log2 of the steps between the levels of the thresholds */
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

/* Unpack numbers of three bytes; size is in bytes, four numbers at once. */
void u3bw(u32 *out, const u8 *in, u32 size)
{
	const u8 *end = in + size;
	int i;

	for (; in < end; in += 12)
		for (i = 0; i < 4; i++)
			*out++ = in[i * 3] | in[i * 3 + 1] << 8 | in[i * 3 + 2] << 16;
}

/* ---- exposure, from the AE ---- */

/* the arguments are 10 (exposure) and 16 (gain) fraction bits */
static int wdr_set_ev_long(int dev, u64 ev)
{
	wdr_dev[dev].ev_long = ev >> 10;
	wdr_dev[dev].ev_changed = 1;
	return 0;
}

int tisp_wdr_main_long_ev_update(u64 ev)
{
	return wdr_set_ev_long(0, ev);
}

int tisp_wdr_sec_long_ev_update(u64 ev)
{
	return wdr_set_ev_long(1, ev);
}

int tisp_wdr_main_short_ev_update(u64 ev)
{
	wdr_dev[0].ev_short = ev >> 10;
	return 0;
}

int tisp_wdr_sec_short_ev_update(u64 ev)
{
	wdr_dev[1].ev_short = ev >> 10;
	return 0;
}

int tisp_wdr_main_long_tgain_update(u64 gain)
{
	return 0;
}

int tisp_wdr_sec_long_tgain_update(u64 gain)
{
	return 0;
}

int tisp_wdr_main_short_tgain_update(u64 gain)
{
	wdr_dev[0].tgain_short = gain >> 16;
	return 0;
}

int tisp_wdr_sec_short_tgain_update(u64 gain)
{
	wdr_dev[1].tgain_short = gain >> 16;
	return 0;
}

/* ---- deghost ---- */

/* The weight by the exposure and by its change; full above gain_max. */
u32 tisp_wdr_degweight_ev(const struct wdr_deghost *p, const u32 *ev, const u16 *weight,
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
	const struct wdr_deghost *p = &s->cur.deghost;
	u32 (*hist)[WDR_COLORS][WDR_HIST_BINS] = s->stat.hist;
	u16 (*bin)[WDR_HIST_BINS];
	u16 *map = s->out.map[WDR_G];
	u32 var = 0;
	int i;

	if (!s->running || !wdr_scratch)
		return 0;

	if (p->map_enable == 1) {
		bin = wdr_scratch->bin;
		tisp_wdr_get_map(hist[WDR_LONG][WDR_R], hist[WDR_LONG][WDR_G],
				 hist[WDR_LONG][WDR_B], hist[WDR_SHORT][WDR_R],
				 hist[WDR_SHORT][WDR_G], hist[WDR_SHORT][WDR_B],
				 s->out.map[WDR_R], s->out.map[WDR_G], s->out.map[WDR_B],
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
		const u32 *exp = s->cur.exposure;
		u32 ratio = (exp[WDR_EXP_LONG] * 128 + (exp[WDR_EXP_SHORT] >> 1)) /
			    max_t(u32, exp[WDR_EXP_SHORT], 1);

		for (i = 0; i < WDR_MAP_POINTS; i++)
			map[i] = min_t(u32, ratio * wdr_map_levels[i] >> 7, WDR_MAX_12BIT);
	} else {
		return 0;
	}

	/* the green one is used for all colours */
	memcpy(s->out.map[WDR_R], map, sizeof(s->out.map[WDR_R]));
	memcpy(s->out.map[WDR_B], map, sizeof(s->out.map[WDR_B]));
	return var;
}

/* The thresholds between motion and noise, and their reciprocals. */
static void wdr_deghost_thresholds(struct wdr_state *s)
{
	const struct wdr_thresholds *t = &s->cur.thr_ev;
	u32 exp = s->cur.exposure[WDR_EXP_LONG];
	u16 *thr = s->cur.thr;
	int i, k;

	for (k = 0; k < 4; k++)
		if (exp < t->ev[k])
			break;

	for (i = 0; i < WDR_LEVELS; i++) {
		if (k == 0)
			thr[i] = t->thr[0][i];
		else if (k == 4)
			thr[i] = t->thr[3][i];
		else
			thr[i] = tisp_wdr_interplate(t->ev[k - 1], t->ev[k], t->thr[k - 1][i],
						     t->thr[k][i], exp);
		s->cur.range[i] = thr[i] ? ((thr[i] >> 1) + s->cur.range_scale * 0x4000) / thr[i] :
					   WDR_RANGE_ONE;
	}
}

void Tiziano_wdr_deghost_fpga(struct wdr_state *s)
{
	struct wdr_deghost *p = &s->cur.deghost;
	u32 var;

	p->weight_by_ev = tisp_wdr_degweight_ev(p, s->cur.deghost_ev.ev, s->cur.deghost_ev.weight,
						(u16)tisp_wdr_exptime_update(s->cur.exposure),
						s->cur.exposure);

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

static void wdr_limit(struct wdr_params *p, u32 exp, u32 bright, u32 pixels)
{
	u32 x[3];
	int y[3];
	int i, k;

	for (i = 0; i < 3; i++)
		x[i] = p->limit_bright[i] * pixels;
	for (k = 0; k < 2; k++) {
		for (i = 0; i < 3; i++)
			y[i] = p->limit_by_bright[k][i];
		p->limit[k] = max((u16)wdr_by_bright(x, y, bright),
				  wdr_lookup_unsigned(p->limit_ev, p->limit_by_ev[k],
						      ARRAY_SIZE(p->limit_ev), exp));
	}
}

/* The first offset of the ratio in a noisy scene; it limits the table's third value. */
static s16 wdr_noise_offset(struct wdr_params *p, s16 offset)
{
	const u16 *x = p->noise_luma;
	u16 *y = p->noise_offset;
	u32 v = p->luma_mean;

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

/* The ratio of the exposures (.8), and what the fusion uses for it. */
static u32 wdr_ratio(struct wdr_params *p, const u32 *exposure)
{
	const struct wdr_offset *o = p->offset;
	u32 ratio = (exposure[WDR_EXP_LONG] * 256 + (exposure[WDR_EXP_SHORT] >> 1)) /
		    max_t(u32, exposure[WDR_EXP_SHORT], 1);
	s16 offset = 0;

	ratio = min_t(u32, ratio & 0xffff, p->ratio_max << 8) & 0xffff;

	if (o[0].enable == 1) {
		offset = wdr_lookup(o[0].x, o[0].y, ARRAY_SIZE(o[0].x), ratio);
		if (p->noise_enable == 1)
			offset = wdr_noise_offset(p, offset);
	}
	p->ratio[0] = ratio - offset;
	if (o[1].enable == 1)
		offset = wdr_lookup(o[1].x, o[1].y, ARRAY_SIZE(o[1].x), ratio);
	p->ratio[1] = ratio - offset;

	return ratio;
}

/*
 * The means of the long exposure's darkest and the short one's brightest zones,
 * and their ratio.
 */
static void wdr_zone_means(struct wdr_state *s, u32 exposure_ratio)
{
	struct wdr_params *p = &s->cur.p;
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
	p->mean_long = ((num >> 1) + sum[WDR_LONG]) / max_t(u32, num, 1) + 1;
	p->mean_short = (sum[WDR_SHORT] + 5) / 10;

	ratio = (int)(exposure_ratio * p->mean_short) / max_t(int, p->mean_long, 1) >> 8;
	if (p->by_ratio_enable == 1)
		p->by_ratio = wdr_lookup(p->by_ratio_x, p->by_ratio_y, ARRAY_SIZE(p->by_ratio_x),
					 ratio);
	p->mean_ratio = min_t(u32, ratio, 0xffff);
}

/* The largest value after the fusion, not smoothed or limited. */
static u32 wdr_wanted_max(struct wdr_params *p, u32 exp, u32 bright, u32 pixels)
{
	const struct wdr_table5 *t = &p->max_by_bright;
	u32 value[WDR_MAX_NUM], sum = 8;
	int i;

	value[0] = WDR_TABLE(p->max_by_luma, p->luma_mean);
	value[1] = WDR_TABLE(p->max_by_short, p->mean_short);
	value[2] = WDR_TABLE(p->max_by_long, p->mean_long);
	value[4] = WDR_TABLE(p->max_by_ratio, p->mean_ratio);

	if (t->enable != 1) {
		value[3] = t->off;
	} else if (t->x[0] * pixels < bright) {
		value[3] = t->y[0];
	} else if (t->x[4] * pixels >= bright) {
		value[3] = t->y[4];
	} else {
		u32 x;

		for (i = 1; i < 4; i++)
			if (t->x[i] * pixels < bright)
				break;
		x = t->x[i] * pixels;
		value[3] = (u16)((t->y[i - 1] - t->y[i]) * (bright - x) /
				 (t->x[i - 1] * pixels - x) + t->y[i]);
	}

	for (i = 0; i < WDR_MAX_NUM; i++)
		sum += value[i] * wdr_between(p->max_ev, exp, p->max_weight[0][i],
					      p->max_weight[1][i]);
	return sum >> 4;
}

/* The fix curve, a mean of three that lie each between two; it follows slowly. */
static void wdr_fix_knots(struct wdr_params *p, bool running)
{
	u16 y[3];
	int i, k;

	p->fix[0].value[0] = p->mean_short;
	p->fix[0].value[1] = p->mean_ratio;
	p->fix[0].value[2] = p->bright;

	for (i = 0; i < WDR_FIX_KNOTS; i++) {
		for (k = 0; k < 3; k++) {
			const u16 *x = p->fix_range[k];
			u16 v = p->fix[0].value[k];

			if (v <= x[0])
				y[k] = p->fix[k].y[0][i];
			else if (v > x[1])
				y[k] = p->fix[k].y[1][i];
			else
				y[k] = tisp_wdr_interplate(x[0], x[1], p->fix[k].y[0][i],
							   p->fix[k].y[1][i], v);
		}
		p->fix_y[i] = (y[0] * p->fix[0].weight[0] + y[1] * p->fix[0].weight[1] +
			       y[2] * p->fix[0].weight[2]) >> 4;

		if (!running) {
			wdr_fix_y[i] = p->fix_y[i];
			continue;
		}
		if (wdr_fix_frames == 0) {
			if (wdr_fix_y[i] < p->fix_y[i])
				wdr_fix_y[i]++;
			else if (wdr_fix_y[i] > p->fix_y[i])
				wdr_fix_y[i]--;
		}
		p->fix_y[i] = wdr_fix_y[i];
	}

	if (running && ++wdr_fix_frames >= WDR_FIX_FRAMES)
		wdr_fix_frames = 0;
}

/*
 * Use the long exposure alone if it is long enough: gradually by moving the
 * weights and the maximum and removing the fix curve, or by the output.
 * Returns the maximum.
 */
static u32 wdr_switch_to_long(struct wdr_params *p, u32 exp, u32 max)
{
	static const u16 fix_y[WDR_FIX_KNOTS] = { 0, 50, 100, 150, 200 };
	bool look = p->switch_step < wdr_switch.change || wdr_switch.frames == 0;
	const u32 *ev = p->switch_ev;
	int i;

	if (p->switch_mode > 1)
		return max;

	if (look) {
		wdr_switch.ev = exp;
		if (p->switch_mode == 1) {
			p->output = exp < ev[1] ? WDR_OUTPUT_FUSED : WDR_OUTPUT_LONG;
		} else {
			for (i = 0; i < WDR_FIX_KNOTS; i++) {
				p->fix_y[i] = wdr_between(ev, exp, fix_y[i], 0);
				p->gain[i] = wdr_between(ev, exp, 0, 0x100);
			}
			wdr_switch.weight_x[0] = wdr_between(ev, exp, p->weight_x[0], 0xffd);
			wdr_switch.weight_x[1] = wdr_between(ev, exp, p->weight_x[1], 0xfff);
			wdr_switch.max = wdr_between(ev, exp, max, WDR_MAX_12BIT);
		}
	}

	wdr_switch.change = tiz_absdiff(exp, wdr_switch.ev);
	if (++wdr_switch.frames > p->switch_frames)
		wdr_switch.frames = 0;

	if (p->switch_mode == 1)
		return max;
	p->weight_x[0] = wdr_switch.weight_x[0];
	p->weight_x[1] = wdr_switch.weight_x[1];
	return wdr_switch.max;
}

/* The change of the maximum is limited, too. */
static u32 wdr_smooth_max(struct wdr_params *p, u32 max, bool running)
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

/*
 * The tone curve for a level: one of the tuned ones, or between two.  The
 * distances of the first four are fixed, whatever curve_level[] says.
 */
static void wdr_curve_at_level(const struct wdr_params *p, const s16 (*curve)[WDR_CURVE_KNOTS],
			       u32 level, s16 *out)
{
	static const u8 shift[] = { 5, 6, 7, 7 };
	const s16 *low = wdr_curve_base;
	int i, k, d, dx;

	for (k = 0; k <= WDR_CURVE_NUM; k++)
		if (level <= p->curve_level[k])
			break;
	if (k > 1)
		low = curve[k - 2];
	if (k == 0 || k > WDR_CURVE_NUM) {
		memcpy(out, low, sizeof(wdr_curve_base));
		return;
	}

	d = (u16)(level - p->curve_level[k - 1]);
	dx = p->curve_level[k] - p->curve_level[k - 1];
	for (i = 0; i < WDR_CURVE_KNOTS; i++) {
		int v = (curve[k - 1][i] - low[i]) * d;

		if (k <= ARRAY_SIZE(shift))
			out[i] = ((v + (1 << shift[k - 1] >> 1)) >> shift[k - 1]) + low[i];
		else
			out[i] = (v + (dx >> 1)) / dx + low[i];
	}
}

static void wdr_tone_curve(struct wdr_params *p, u32 exp, u32 level, s16 *out)
{
	s16 high[WDR_CURVE_KNOTS];
	int i, d, dx;

	if (exp > p->curve_ev[1]) {
		wdr_curve_at_level(p, p->curve[1], level, out);
		return;
	}
	wdr_curve_at_level(p, p->curve[0], level, out);
	if (exp <= p->curve_ev[0])
		return;

	wdr_curve_at_level(p, p->curve[1], level, high);
	d = (u16)(exp - p->curve_ev[0]);
	dx = p->curve_ev[1] - p->curve_ev[0];
	for (i = 0; i < WDR_CURVE_KNOTS; i++)
		out[i] = ((high[i] - out[i]) * d + (dx >> 1)) / dx + out[i];
}

/* In a dark scene a curve that is steeper by the level, or a part of it. */
static void wdr_dark_curve(struct wdr_params *p, u32 level, s16 *curve)
{
	u16 v, share = 128;
	int i;

	if (p->luma[0] > 0xf3c)
		p->luma[2] = (p->luma[2] + p->luma[1]) >> 1;
	if (p->luma[2] > p->dark_luma[1])
		return;
	if (p->luma[2] > p->dark_luma[0])
		share = tisp_wdr_interplate(p->dark_luma[0], p->dark_luma[1],
					    p->dark_share[0], p->dark_share[1], p->luma[2]);

	for (i = 0; i < WDR_CURVE_KNOTS; i++) {
		v = min_t(u16, (wdr_curve_base[i] * level + 0x10) >> 5, WDR_MAX_12BIT);
		curve[i] = min_t(u16, (v * share + (128 - share) * curve[i]) >> 7, WDR_MAX_12BIT);
	}
}

/*
 * The hardware's curve of 99 points from the 33 knots: one, two, four and
 * eight points for each.  All steps of the second part are of the size of its
 * first one, as if it was a line.
 */
static void wdr_expand_curve(u16 *out, const s16 *knot)
{
	static const struct {
		u8 knots, points, shift;
		bool line;
	} part[] = {
		{ 10, 1, 0 }, { 4, 2, 1, true }, { 8, 4, 2 }, { 2, 8, 3 }, { 8, 4, 2 },
	};
	static const u8 round[] = { 0, 2, 3, 5 };
	int i, k, n;
	u16 v = knot[0];

	*out++ = min_t(u16, v, WDR_MAX_12BIT);
	for (i = 0; i < ARRAY_SIZE(part); i++) {
		for (k = 0; k < part[i].knots; k++) {
			const s16 *from = part[i].line ? knot : knot + k;
			s16 step = (from[1] - from[0] + round[part[i].shift]) >> part[i].shift;

			for (n = 0; n < part[i].points; n++) {
				v += step;
				*out++ = min_t(u16, v, WDR_MAX_12BIT);
			}
		}
		knot += part[i].knots;
	}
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

	out[0] = p->fix_y[0];
	for (i = 1; i < WDR_FIX_POINTS; i++) {
		for (k = 0; k < 3; k++)
			if (i <= x[k + 1])
				break;
		out[i] = out[i - 1] + slope[k];
	}
	for (i = 1; i < WDR_FIX_POINTS; i++)
		out[i] >>= 4;
}

/* dy * one / dx, rounded; falling or empty ranges count as 1 */
static u32 wdr_slope(int dy, u32 one, int dx)
{
	dx = max(dx, 1);
	return (int)(dy * one + (dx >> 1)) / dx;
}

/* log2 of a 16-bit value, by the table */
static u16 wdr_log2_of(u32 v)
{
	int i;

	if (v < 2)
		i = 0;
	else if (v < 0x100)
		i = v >> 4;
	else if (v < 0x200)
		i = (v >> 5) + 8;
	else if (v < 0x8000)
		i = (v >> 8) + 0x16;
	else
		i = (v >> 9) + 0x56;

	return tisp_wdr_interplate(label_line2log[i], label_line2log[i + 1], value_line2log[i],
				   value_line2log[i + 1], v);
}

/* The reciprocals, slopes and shifts of the fusion's parameters. */
static void wdr_slopes(struct wdr_params *p, struct wdr_result *out)
{
	int i, dx;

	/* the original divided by zero if ratio_x[] are the same */
	out->ratio_slope = wdr_slope(p->ratio[1] - p->ratio[0], 0x400,
				     p->ratio_x[1] - p->ratio_x[0]);
	out->weight_slope = wdr_slope(p->weight_scale, 0x1000, p->weight_x[1] - p->weight_x[0]);
	out->max_rcp = wdr_slope(1, 0x4000000, p->max);
	out->limit_rcp = wdr_slope(1, 0x1000000, p->limit[1] - p->limit[0]);
	for (i = 0; i < 2; i++) {
		out->detail_slope[i] = wdr_slope(p->detail_y[i + 1] - p->detail_y[i], 0x4000,
						 p->detail_x[i + 1] - p->detail_x[i]);
		dx = p->noise_x[i + 1] - p->noise_x[i];
		out->noise_rcp[i] = wdr_slope(1, 0x80000, dx);
		out->noise_slope[i] = wdr_slope(p->noise_y[i + 1] - p->noise_y[i], 0x4000, dx);
	}

	out->max_log_rcp = wdr_slope(1, 0x40000000, wdr_log2_of(p->output == WDR_OUTPUT_FUSED ?
								p->short_max : p->max));
	/* the register has four bits, and the table ends there */
	out->start_log_rcp = wdr_slope(1, 0x1000000,
				       value_log2line[min(p->log_start & 0x7f, 15) * 8]);

	p->pair0_shift = tisp_wdr_log2(p->pair0[1] - p->pair0[0]);
	p->pair1_shift = tisp_wdr_log2(p->pair1[1] - p->pair1[0]);
	p->dark_shift = tisp_wdr_log2(p->dark_x[1] - p->dark_x[0]);
	p->smooth_shift = tisp_wdr_log2(p->smooth_x[1] - p->smooth_x[0]);
	p->edge_shift = tisp_wdr_log2(p->edge_x[1] - p->edge_x[0]);
}

/* The level: how much brighter the result gets than the short exposure, .5 */
static void wdr_level(struct wdr_params *p, u32 max)
{
	u32 share = 32;
	u16 level;

	if (max > WDR_MAX_12BIT)
		share = (u16)((max * 32 + (p->short_max >> 1)) / max_t(u32, p->short_max, 1));
	level = share - wdr_lookup_unsigned(p->level_x, p->level_y, ARRAY_SIZE(p->level_x), max);
	p->level = level;
	p->level_share = (int)(level * 256 + (share >> 1)) / max_t(int, share, 1);
}

/*
 * Is one of the users of luma[] enabled?  With the noise offset it is only
 * measured if that is in use; the others get old values then.
 */
static bool wdr_needs_luma(const struct wdr_params *p)
{
	if (p->noise_enable == 1)
		return p->offset[0].enable == 1;
	if (p->noise_enable != 0)
		return false;
	return p->max_by_luma.enable == 1 ||
	       (p->max_by_luma.enable == 0 && p->dark_curve_enable == 1);
}

#define WDR_COPY(dst, src) do {							\
	BUILD_BUG_ON(sizeof(dst) > sizeof(src));				\
	memcpy(dst, src, sizeof(dst));						\
} while (0)

void Tiziano_wdr_fusion_fpga(struct wdr_state *s)
{
	struct wdr_params *p = &s->cur.p;
	struct wdr_result *out = &s->out;
	const u32 *exposure = s->cur.exposure;
	u32 exp = exposure[WDR_EXP_LONG], bright = s->stat.bright[1];
	u32 ratio, short_max = WDR_MAX_12BIT, max;
	s16 curve[WDR_CURVE_KNOTS];
	int i;

	tisp_wdr_exptime_update(s->cur.exposure);

	if (wdr_needs_luma(p))
		tisp_wdr_get_lum_s(s->stat.luma_hist, p->luma_count, p->luma, p->luma_weight,
				   wdr_luma_levels);

	if (p->weight_enable == 1)
		wdr_weight(p, exp, bright, s->pixels);
	if (p->limit_enable == 1)
		wdr_limit(p, exp, bright, s->pixels);
	ratio = wdr_ratio(p, exposure);
	if (p->short_max_enable == 1)
		short_max = ((s->stat.short_max[0] + s->stat.short_max[1] + s->stat.short_max[2] +
			      s->stat.short_max[3]) & 0x3ffff) >> 2;

	wdr_zone_means(s, ratio);
	bright = min_t(u32, bright, 0xffff);
	p->bright = bright / max_t(u32, s->pixels, 1);
	max = wdr_smooth_max(p, wdr_wanted_max(p, exp, bright, s->pixels), s->running);
	p->max_wanted = max;
	if (p->weight_x[0] <= WDR_MAX_12BIT) {
		max = min(max, (u32)((int)(p->ratio[0] * short_max + 0x80) >> 8));
	} else {
		short_max = WDR_MAX_12BIT;
		max = WDR_MAX_12BIT;
	}

	if (p->fix_enable == 1)
		wdr_fix_knots(p, s->running);
	if (p->switch_enable == 1)
		max = wdr_switch_to_long(p, exp, max);
	p->max = max;
	p->short_max = short_max;

	wdr_level(p, max);
	wdr_tone_curve(p, exp, p->level, curve);
	if (p->dark_curve_enable == 1)
		wdr_dark_curve(p, p->level, curve);

	memcpy(out->luma, wdr_luma_curve, sizeof(out->luma));
	wdr_expand_curve(out->curve, curve);
	wdr_fix_curve(p, out->fix);
	wdr_slopes(p, out);

	WDR_COPY(out->weight_x, p->weight_x);
	WDR_COPY(out->limit, p->limit);
	WDR_COPY(out->smooth_x, p->smooth_x);
	WDR_COPY(out->smooth_y, p->smooth_y);
	WDR_COPY(out->edge_x, p->edge_x);
	WDR_COPY(out->ratio, p->ratio);
	WDR_COPY(out->ratio_x, p->ratio_x);
	WDR_COPY(out->detail_x, p->detail_x);
	WDR_COPY(out->detail_y, p->detail_y);
	WDR_COPY(out->noise_x, p->noise_x);
	WDR_COPY(out->noise_y, p->noise_y);
	WDR_COPY(out->dark_x, p->dark_x);
	WDR_COPY(out->gain, p->gain);
	WDR_COPY(out->pair0_y, p->pair0_y);
	for (i = 0; i < ARRAY_SIZE(out->log); i++)
		out->log[i] = p->log[i];
	out->log_start = p->log_start;
	out->smooth_shift = p->smooth_shift;
	out->edge_shift = p->edge_shift;
	out->dark_shift = p->dark_shift;
	out->max = p->max;
	out->short_max = p->short_max;
	out->weight_scale = p->weight_scale;
	out->level_share = p->level_share;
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

static void wdr_write32(u32 reg, const u32 *v, int num, u32 mask)
{
	int i;

	for (i = 0; i < num; i++)
		system_reg_write(reg + i * 4, v[i] & mask);
}

static void wdr_write_enable(int dev)
{
	const struct wdr_params *p = &wdr_dev[dev].tuning->p;

	system_reg_write(WDR_REG(dev) + WDR_REG_ENABLE,
			 (p->stat_enable & 1) << 4 | (p->deghost_enable & 1));
}

static void wdr_write_deghost_weight(int dev)
{
	const struct wdr_tuning *t = wdr_dev[dev].tuning;

	system_reg_write(WDR_REG(dev) + WDR_REG_DEGHOST_WEIGHT,
			 (t->deghost_reg[1] & 0xff) | (t->deghost_reg[2] & 0x1f) << 8 |
			 (t->deghost_reg[3] & 0xf) << 16 | (t->deghost_weight & 0x3f) << 24);
}

/* The registers of the levels, which are never changed later. */
int tisp_wdr_default_reg_refresh(int dev)
{
	const struct wdr_tuning *t = wdr_dev[dev].tuning;
	u32 base = WDR_REG(dev);

	if (t->p.deghost_enable == 1) {
		wdr_write16(base + WDR_REG_LABEL, t->label, WDR_LEVELS, 0xfff);
		wdr_write8(base + WDR_REG_LABEL_SHIFT, wdr_label_shift, WDR_STEPS, 0xf);
	}
	return 0;
}

/* The registers that are parameters. */
int tisp_wdr_direct_reg_refresh(int dev)
{
	struct wdr_tuning *t = wdr_dev[dev].tuning;
	const u16 *r = t->deghost_reg;
	struct wdr_params *p = &t->p;
	u32 base = WDR_REG(dev);
	int i;

	if (p->deghost_enable == 1) {
		for (i = 0; i < ARRAY_SIZE(t->deghost_shift); i++)
			t->deghost_shift[i] = tisp_wdr_log2(t->deghost_x[i + 1] - t->deghost_x[i]);
		/* without deghost they stay as they are in the parameters */
		p->pair0_shift = tisp_wdr_log2(p->pair0[1] - p->pair0[0]);
		p->pair1_shift = tisp_wdr_log2(p->pair1[1] - p->pair1[0]);

		system_reg_write(base + WDR_REG_DEGHOST, tiz_pack16(r[5] & 0xfff, r[6] & 0xfff));
		system_reg_write(base + WDR_REG_DEGHOST + 4,
				 tiz_pack16(r[7] & 0xfff, r[8] & 0xff));
		system_reg_write(base + WDR_REG_DEGHOST + 8,
				 tiz_pack16(r[9] & 0x1ff, r[10] & 0x3ff));
		system_reg_write(base + WDR_REG_DEGHOST + 12, (r[0] & 0x3f) | (r[4] & 0x3f) << 8);
		wdr_write_deghost_weight(dev);
		wdr_write16(base + WDR_REG_DEGHOST_X, t->deghost_x, 5, 0xfff);
		wdr_write8(base + WDR_REG_DEGHOST_SHIFT, t->deghost_shift, 4, 0xf);
		wdr_write8(base + WDR_REG_DEGHOST_Y, t->deghost_y, 5, 0x1f);
		system_reg_write(base + WDR_REG_DEGHOST_MODE, r[11] & 0xff);
	}

	wdr_write_enable(dev);
	system_reg_write(base + WDR_REG_OUTPUT, p->output & 3);
	system_reg_write(base + WDR_REG_OUT_SCALE,
			 tiz_pack16(p->out_scale[1] & 0xfff, p->out_scale[0] & 0xfff));
	system_reg_write(base + WDR_REG_PAIR0, (p->pair0[0] & 0xfff) | (p->pair0[1] & 0xfff) << 16 |
					       p->pair0_shift << 28);
	system_reg_write(base + WDR_REG_PAIR1, (p->pair1[0] & 0xfff) | (p->pair1[1] & 0xfff) << 16 |
					       p->pair1_shift << 28);
	system_reg_write(base + WDR_REG_PAIR_Y, p->pair1_y & 0xff);
	return 0;
}

/* The registers that follow the picture. */
int tisp_wdr_softout_reg_refresh(int dev)
{
	const struct wdr_tuning *t = wdr_dev[dev].tuning;
	const struct wdr_state *s = wdr_dev[dev].state;
	const struct wdr_result *o = &s->out;
	u32 base = WDR_REG(dev);
	int i, lce = 0;

	/* the fix curve's mean, mixed with where the weight changes */
	for (i = 0; i < WDR_FIX_KNOTS; i++)
		lce += t->p.fix_y[i];
	lce = min((0x100 - lce / 5) * 16, WDR_MAX_12BIT);
	wdr_lce_para[dev] = (lce * o->gain[4] + (0x100 - o->gain[4]) * o->weight_x[0]) / 0x100;

	system_reg_write(base + WDR_REG_OUTPUT, s->cur.p.output & 3);
	if (t->p.deghost_enable == 1) {
		wdr_write_deghost_weight(dev);
		wdr_write16(base + WDR_REG_MAP_R, o->map[WDR_R], WDR_MAP_POINTS, 0xfff);
		wdr_write16(base + WDR_REG_MAP_G, o->map[WDR_G], WDR_MAP_POINTS, 0xfff);
		wdr_write16(base + WDR_REG_MAP_B, o->map[WDR_B], WDR_MAP_POINTS, 0xfff);
		wdr_write16(base + WDR_REG_THR, s->cur.thr, WDR_LEVELS, 0xfff);
		wdr_write32(base + WDR_REG_RANGE, s->cur.range, WDR_LEVELS, 0x1ffff);
	}

	wdr_write16(base + WDR_REG_DETAIL_X, o->detail_x, 2, 0xfff);
	wdr_write16(base + WDR_REG_DETAIL_Y, o->detail_y, 2, 0x7f);
	wdr_write32(base + WDR_REG_DETAIL_SLOPE, o->detail_slope, 2, 0x3fffff);
	system_reg_write(base + WDR_REG_LOG, (o->log[1] & 0x7f) | (o->log[2] & 0x7f) << 8 |
					     (o->log[0] & 0x3f) << 16);
	wdr_write16(base + WDR_REG_RATIO_X, o->ratio_x, 2, 0xfff);
	wdr_write16(base + WDR_REG_RATIO, o->ratio, 2, 0x3fff);
	system_reg_write(base + WDR_REG_RATIO_SLOPE, o->ratio_slope & 0x1ffffff);
	wdr_write16(base + WDR_REG_WEIGHT_X, o->weight_x, 2, 0xfff);
	system_reg_write(base + WDR_REG_WEIGHT_SLOPE, o->weight_slope & 0x1ffffff);
	system_reg_write(base + WDR_REG_MAX, o->max);
	system_reg_write(base + WDR_REG_MAX_RCP, o->max_rcp & 0x7ffffff);
	system_reg_write(base + WDR_REG_SHORT_MAX, o->short_max & 0xfff);
	system_reg_write(base + WDR_REG_START_LOG_RCP, o->start_log_rcp & 0x1ffff);
	system_reg_write(base + WDR_REG_LIMIT, tiz_pack16(o->limit[0] & 0x1fff, o->limit[1]));
	system_reg_write(base + WDR_REG_LIMIT_RCP, o->limit_rcp & 0x1ffffff);
	wdr_write16(base + WDR_REG_SMOOTH_X, o->smooth_x, 2, 0xfff);
	wdr_write16(base + WDR_REG_SMOOTH_Y, o->smooth_y, 2, 0xfff);
	system_reg_write(base + WDR_REG_SMOOTH_SHIFT, o->smooth_shift & 0xf);
	wdr_write16(base + WDR_REG_EDGE_X, o->edge_x, 2, 0x1fff);
	system_reg_write(base + WDR_REG_EDGE_SHIFT, o->edge_shift & 0xf);
	system_reg_write(base + WDR_REG_LOG_START, o->log_start & 0xf);
	system_reg_write(base + WDR_REG_MAX_LOG_RCP, o->max_log_rcp & 0x7fffffff);
	wdr_write16(base + WDR_REG_NOISE_X, o->noise_x, 3, 0x7ff);
	system_reg_write(base + WDR_REG_NOISE_Y,
			 (o->noise_y[0] & 0x3f) | (o->noise_y[1] & 0x3f) << 10 |
			 (o->noise_y[2] & 0x3f) << 20);
	wdr_write16(base + WDR_REG_DARK_X, o->dark_x, 2, 0x1fff);
	system_reg_write(base + WDR_REG_DARK_SHIFT, o->dark_shift & 0xf);
	wdr_write32(base + WDR_REG_NOISE_SLOPE, o->noise_slope, 2, 0x1fffff);
	wdr_write32(base + WDR_REG_NOISE_RCP, o->noise_rcp, 2, 0xfffff);
	system_reg_write(base + WDR_REG_SHARE,
			 (o->level_share & 0x1ff) | (o->pair0_y[0] & 0x7f) << 16 |
			 (o->pair0_y[1] & 0x7f) << 24);
	wdr_write16(base + WDR_REG_LUMA, o->luma, WDR_LUMA_POINTS, 0xfff);
	wdr_write16(base + WDR_REG_CURVE, o->curve, WDR_CURVE_POINTS, 0xfff);
	wdr_write16(base + WDR_REG_FIX, o->fix, WDR_FIX_POINTS, 0x1ff);
	wdr_write16(base + WDR_REG_GAIN, o->gain, 5, 0x1ff);
	system_reg_write(base + WDR_REG_WEIGHT_SCALE, o->weight_scale & 0x1fff);
	return 0;
}

/* Until there are statistics: the long exposure alone. */
void tisp_wdr_frame_out(int dev)
{
	system_reg_write(WDR_REG(dev) + WDR_REG_OUTPUT, WDR_OUTPUT_LONG);
	wdr_write_enable(dev);
}

/* ---- parameters ---- */

/* from the tuning file */
int tisp_wdr_params_tool_refresh(int dev)
{
	BUILD_BUG_ON(sizeof(struct wdr_tuning) != TISP_WDR_PARAM_SIZE);
	memcpy(wdr_dev[dev].tuning, tparamsN[dev]->wdr, sizeof(struct wdr_tuning));
	return 0;
}

/* Start again with new parameters: no results until the next frame. */
int tisp_wdr_params_used_refresh(int dev)
{
	const struct wdr_tuning *t = wdr_dev[dev].tuning;
	struct wdr_state *s = wdr_dev[dev].state;
	u32 exposure[WDR_EXP_NUM];

	memcpy(exposure, s->cur.exposure, sizeof(exposure));
	s->cur = *t;
	exposure[WDR_EXP_SHORT] = t->exposure[WDR_EXP_SHORT];
	exposure[WDR_EXP_LONG] = t->exposure[WDR_EXP_LONG];
	memcpy(s->cur.exposure, exposure, sizeof(exposure));
	memset(&s->out, 0, sizeof(s->out));
	return 0;
}

/* The parameters for a tuning tool, with the values now in use. */
int tisp_wdr_param_array_get(int dev, void *buf, u32 *size)
{
	struct wdr_tuning *t = wdr_dev[dev].tuning;
	const struct wdr_tuning *cur = &wdr_dev[dev].state->cur;

	if (t->p.deghost_enable == 1) {
		t->exposure[WDR_EXP_LONG_LAST] = cur->exposure[WDR_EXP_LONG_LAST];
		t->deghost.weight_by_var = cur->deghost.weight_by_var;
		memcpy(t->thr, cur->thr, sizeof(t->thr));
	}
	t->exposure[WDR_EXP_SHORT] = cur->exposure[WDR_EXP_SHORT];
	t->exposure[WDR_EXP_LONG] = cur->exposure[WDR_EXP_LONG];
	t->p = cur->p;

	memcpy(buf, t, sizeof(*t));
	*size = sizeof(*t);
	return 0;
}

int tisp_wdr_param_array_set_intel(int dev, const void *buf, u32 size)
{
	struct wdr_tuning *t = wdr_dev[dev].tuning;
	struct wdr_tuning *cur = &wdr_dev[dev].state->cur;

	memcpy(t, buf, size);
	if (t->p.deghost_enable == 1) {
		cur->deghost = t->deghost;
		cur->deghost_ev = t->deghost_ev;
		cur->thr_ev = t->thr_ev;
	}
	cur->exposure[WDR_EXP_SHORT] = t->exposure[WDR_EXP_SHORT];
	cur->exposure[WDR_EXP_LONG] = t->exposure[WDR_EXP_LONG];
	cur->exposure[WDR_EXP_LONG_LAST] = t->exposure[WDR_EXP_LONG_LAST];
	cur->p = t->p;

	return tisp_wdr_direct_reg_refresh(dev);
}

int tisp_wdr_param_array_set(int dev, const void *buf)
{
	tisp_wdr_param_array_set_intel(dev, buf, sizeof(struct wdr_tuning));
	return 0;
}

/* The day and night sets changed. */
int tisp_wdr_dn_params_refresh(int dev)
{
	struct wdr_dev *d = &wdr_dev[dev];

	tisp_wdr_params_tool_refresh(dev);
	d->tuning->p.zone_height = d->zone_height;
	d->tuning->p.zone_width = d->zone_width;
	tisp_wdr_params_used_refresh(dev);
	tisp_wdr_default_reg_refresh(dev);
	tisp_wdr_direct_reg_refresh(dev);
	tisp_wdr_softout_reg_refresh(dev);
	return 0;
}

/* ---- statistics ---- */

/* Take over a buffer of the hardware's; only the first device has any. */
void tisp_wdr_get_data(const void *data, int dev)
{
	const struct wdr_stat_buf *buf = data;
	struct wdr_stat *stat = &wdr_dev[0].state->stat;
	/*
	 * The original meant the mean with the last frame's values here, but it
	 * clears those first.
	 */
	int shift = wdr_dev[0].running;
	int i, k, row;

	BUILD_BUG_ON(sizeof(*buf) > WDR_STAT_SIZE);

	for (row = 0; row < WDR_ZONES; row++)
		for (k = 0; k < WDR_EXPOSURES; k++)
			for (i = 0; i < WDR_ZONES; i++) {
				const u8 *v = &buf->zone[row][k][i * 3];

				stat->zone[k][row * WDR_ZONES + i] = v[0] | v[1] << 8 | v[2] << 16;
			}
	for (i = 0; i < ARRAY_SIZE(stat->short_max); i++)
		stat->short_max[i] = (buf->short_max[i] & 0xfff) >> shift;
	for (i = 0; i < ARRAY_SIZE(stat->bright); i++)
		stat->bright[i] = (buf->bright[i] & 0x7fffff) >> shift;
	u3bw(stat->luma_hist, buf->luma_hist, sizeof(buf->luma_hist));

	if (wdr_dev[0].tuning->p.stat_enable != 1)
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

int tisp_wdr_main_interrupt_static(void)
{
	struct tisp_event event = { .id = WDR_EVENT };
	u8 *buf;

	if (!wdr_dev[0].state)		/* stopped */
		return 1;
	buf = tispinfo.wdr.vaddr + system_reg_read(ISP_WDR_STAT_CTL) * WDR_STAT_SIZE;

	private_dma_cache_sync(NULL, buf, WDR_STAT_SIZE, DMA_BIDIRECTIONAL);
	tisp_wdr_get_data(buf, 0);
	tisp_event_push(0, &event);
	return 1;
}

int tisp_wdr_seco_interrupt_static(void)
{
	return 1;
}

/* ---- a frame ---- */

static void wdr_begin_frame(const struct wdr_dev *d)
{
	struct wdr_state *s = d->state;
	u32 *exposure = s->cur.exposure;

	s->running = d->running;
	if (d->ev_changed != 1)
		return;
	exposure[WDR_EXP_SHORT] = d->ev_short;
	exposure[WDR_EXP_LONG] = d->ev_long;
	exposure[WDR_EXP_GAIN_SHORT] = d->tgain_short;
	if (!s->running)
		exposure[WDR_EXP_LONG_LAST] = d->ev_long;
}

/* The smaller one of the weights that are in use. */
static void wdr_set_deghost_weight(struct wdr_dev *d)
{
	const struct wdr_deghost *p = &d->state->cur.deghost;
	bool by_ev = p->ev_enable == 1 || p->change_enable == 1 || d->tgain_short > p->gain_max;

	if (p->var_enable == 1)
		d->tuning->deghost_weight = by_ev ? min(p->weight_by_ev, p->weight_by_var) :
						    p->weight_by_var;
	else if (p->var_enable == 0 && by_ev)
		d->tuning->deghost_weight = p->weight_by_ev;
}

int tisp_wdr_main_process(void)
{
	struct wdr_dev *d = &wdr_dev[0];

	if (!d->state)			/* stopped */
		return 0;
	wdr_begin_frame(d);
	if (d->tuning->p.deghost_enable == 1) {
		Tiziano_wdr_deghost_fpga(d->state);
		wdr_set_deghost_weight(d);
	}
	Tiziano_wdr_fusion_fpga(d->state);
	tisp_wdr_softout_reg_refresh(0);
	d->running = 1;
	return 0;
}

/* without deghost; it has no statistics of its own yet, and nothing calls this */
void tisp_wdr_seco_process(void)
{
	struct wdr_dev *d = &wdr_dev[1];

	wdr_begin_frame(d);
	Tiziano_wdr_fusion_fpga(d->state);
	tisp_wdr_softout_reg_refresh(1);
	d->running = 1;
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

static int wdr_deinit(int dev)
{
	struct wdr_dev *d = &wdr_dev[dev];

	private_kfree(d->tuning);
	private_kfree(d->state);
	d->tuning = NULL;
	d->state = NULL;
	return 0;
}

static int wdr_init(int dev, u32 width, u32 height)
{
	struct wdr_dev *d = &wdr_dev[dev];
	u16 h = (height - 1) / WDR_ZONES + 1, w = (width - 1) / WDR_ZONES + 1;
	u16 last_h = height - h * (WDR_ZONES - 1), last_w = width - w * (WDR_ZONES - 1);
	struct wdr_state *s;

	d->tuning = private_kmalloc(sizeof(*d->tuning), GFP_KERNEL);
	d->state = private_kmalloc(sizeof(*d->state), GFP_KERNEL);
	tisp_wdr_process_init();
	if (!d->tuning || !d->state || !wdr_scratch) {
		wdr_deinit(dev);
		return -ENOMEM;
	}
	s = d->state;
	memset(s, 0, sizeof(*s));

	tisp_wdr_params_tool_refresh(dev);
	d->zone_height = h;
	d->zone_width = w;
	d->tuning->p.zone_height = h;
	d->tuning->p.zone_width = w;
	s->zone_area[0][0] = h * w;
	s->zone_area[0][1] = h * last_w;
	s->zone_area[1][0] = last_h * w;
	s->zone_area[1][1] = last_h * last_w;
	s->pixels = (width * height + 5000) / 10000;

	tisp_wdr_params_used_refresh(dev);
	tisp_wdr_default_reg_refresh(dev);
	tisp_wdr_direct_reg_refresh(dev);
	tisp_wdr_softout_reg_refresh(dev);
	return 0;
}

int tisp_wdr_main_init(u32 width, u32 height)
{
	int ret = wdr_init(0, width, height);

	if (ret)
		return ret;
	system_reg_write(WDR_REG(0) + WDR_REG_ZONE,
			 (wdr_dev[0].zone_width & 0x1ff) << 16 | (wdr_dev[0].zone_height & 0xff));
	tisp_wdr_frame_out(0);
	system_irq_func_set(WDR_IRQ, tisp_wdr_main_interrupt_static);
	tisp_event_set_cb(0, WDR_EVENT, tisp_wdr_main_process);
	return 0;
}

int tisp_wdr_main_deinit(void)
{
	return wdr_deinit(0);
}

int tisp_wdr_seco_init(u32 width, u32 height)
{
	int ret = wdr_init(1, width, height);

	if (ret)
		return ret;
	system_reg_write(WDR_REG(1) + WDR_REG_ZONE,
			 (wdr_dev[1].zone_width & 0x1ff) << 16 | wdr_dev[1].zone_height);
	tisp_wdr_frame_out(1);
	return 0;
}

int tisp_wdr_seco_deinit(void)
{
	return wdr_deinit(1);
}
