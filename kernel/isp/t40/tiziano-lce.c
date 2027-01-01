/*
 * Local contrast enhancement (lce): the tone curves of 8 x 4 blocks of the picture,
 * from the histograms of 9 x 5 zones.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"
#include "tiziano-math.h"

#define LCE_IRQ_MAIN		8
#define LCE_IRQ_SEC		(8 + TISP_SEC_IRQ)
#define LCE_EVENT_MAIN		16
#define LCE_EVENT_SEC		17

#define LCE_ZONE_SIZE(dev)	(0xe000 + (dev) * 0x100)
#define LCE_ZONE_REST(dev)	(0xe004 + (dev) * 0x100)
#define LCE_BLOCK_NORM(dev)	(0xe008 + (dev) * 0x100)	/* two registers */
#define LCE_STAT_CLEAR(dev)	(0xe010 + (dev) * 0x100)
#define LCE_STAT_STATE(dev)	(0xe014 + (dev) * 0x100)
#define LCE_CURVE_START(dev)	(0xe080 + (dev) * 0x100)
#define LCE_CURVE_END(dev)	(0xe084 + (dev) * 0x100)

/* LCE_STAT_STATE and LCE_STAT_CLEAR: the two buffers with statistics */
#define LCE_STAT_BUF0		(1 << 0)
#define LCE_STAT_BUF1		(1 << 8)
#define LCE_STAT_BUF1_NEWER	(1 << 16)
#define LCE_STAT_CLEAR_BUF0	(1 << 0)
#define LCE_STAT_CLEAR_BUF1	(1 << 16)

/* memories: a control register, data to write at + 4 and to read at + 8 */
#define LCE_RAM_HIST(i)		(0x501c0 + (i) * 0x10)
#define LCE_RAM_CURVE(dev)	(0x501e0 + (dev) * 0x10)
#define LCE_RAM_LUMA(i)		(0x50200 + (i) * 0x10)
#define LCE_RAM_WRITE		0x101
#define LCE_RAM_WRITE_END(n)	(((n) - 1) << 16 | 0x102)
#define LCE_RAM_READ		0x201
#define LCE_RAM_READ_END(n)	(((n) - 1) << 16 | 0x202)

#define LCE_TSTP_CTRL(dev)	(0x60030 + (dev) * 0x100)

/* the zones with statistics; a block is made of the four zones around its centre */
#define LCE_ZONE_ROWS		5
#define LCE_ZONE_COLS		9
#define LCE_ZONES		(LCE_ZONE_ROWS * LCE_ZONE_COLS)
#define LCE_BLOCK_ROWS		(LCE_ZONE_ROWS - 1)
#define LCE_BLOCK_COLS		(LCE_ZONE_COLS - 1)
#define LCE_BLOCKS		(LCE_BLOCK_ROWS * LCE_BLOCK_COLS)

/* the bins of a histogram; it is scaled to a sum of LCE_SUM */
#define LCE_BINS		32
#define LCE_BIN_MEAN		0x8000		/* of each bin, if all are the same */
#define LCE_SUM			(LCE_BINS * LCE_BIN_MEAN)

#define LCE_CURVE_NUM		16		/* points of a curve in the hardware */
#define LCE_WEIGHT_UNITY	128
#define LCE_LOCK_UNITY		0x400
#define LCE_LOCK_STEP		4		/* per picture */

#define LCE_WIDTH_BLOCKS	(LCE_ZONE_COLS * 2)	/* a zone's width is even */
#define LCE_ZONE_AREA_MIN	0x4000

/* how much of the state is thrown away with the next picture */
enum lce_refresh {
	LCE_REFRESH_NONE,
	LCE_REFRESH_WDR,
	LCE_REFRESH_PARAM,	/* new parameters: the curves still move slowly to the new ones */
	LCE_REFRESH_RESTART,	/* the same, from straight lines */
	LCE_REFRESH_ALL,	/* at once */
};

/* which bin is taken as the histogram's centre */
enum lce_centre {
	LCE_CENTRE_PEAK		= 0,
	LCE_CENTRE_MEDIAN	= 1,
	LCE_CENTRE_FIXED	= 3,
	/* others: the mean luma's */
};

/* the limits of the contrast; each follows the gain */
enum lce_strength {
	LCE_LIMIT_BASE,		/* of a bin */
	LCE_LIMIT_CENTRE,	/* added at the centre, less far from it */
	LCE_SPREAD_BASE,	/* the same for the counts that are given to all bins */
	LCE_SPREAD_CENTRE,
	LCE_STRENGTH,
	LCE_STRENGTH_NUM,
};

struct lce_centre_param {
	u8 mode;		/* enum lce_centre */
	u8 fixed;
	u8 range_en;		/* leave out empty bins at the ends */
	u8 range_low;		/* the part of all pixels that is "empty" */
	u8 range_high;
};

/* a curve's way to a new one, per picture */
struct lce_converge {
	u8 weight;		/* of the distance, 128 is all of it */
	u8 min;
	u8 max;
};

/* corrects how much brighter or darker the whole gets */
struct lce_light {
	u8 enable;
	u8 limit_en;
	u8 limit;		/* the largest distance from a straight line */
	u8 above_en;
	u8 below_en;
};

/* the parameters of a kind of curve as in the tuning file */
struct lce_curve_tuning {
	struct lce_centre_param centre;
	u8 strength[LCE_STRENGTH_NUM][TISP_INTP_NUM];
	struct lce_converge converge;
	struct lce_light light;
	u8 above[LCE_BINS];	/* weights for the parts above and below the straight line */
	u8 below[LCE_BINS];
};

/* the same at the current gain */
struct lce_curve_param {
	struct lce_centre_param centre;
	u8 strength[LCE_STRENGTH_NUM];
	struct lce_converge converge;
	struct lce_light light;
	u8 above[LCE_BINS];
	u8 below[LCE_BINS];
};

struct lce_general {
	u32 global_weight;	/* of the whole picture's curve against the block's, of 128 */
	u32 smooth;		/* new parameters come in slowly */
	u32 enable;
	u32 show;		/* the zones' borders in the picture */
	u32 reserved;
};

/* linear or WDR */
struct lce_set {
	struct lce_general general;
	struct lce_curve_tuning block;
	struct lce_curve_tuning global;
};

/* an unchanged picture keeps its curves */
struct lce_hold {
	u8 enable;
	u8 global_thres;
	u8 block_thres;
	u8 reserved[2];
};

/* less contrast in blocks that are mostly brighter than what the long exposure can show */
struct lce_lock {
	u16 enable;
	u16 manual;		/* "bin" isn't the WDR's */
	u16 bin;		/* where these pixels begin */
	u16 low;		/* parts of the block's pixels, .10: from here the lock begins */
	u16 mid;		/* here it is LCE_LOCK_UNITY */
	u16 high;		/* and here at its end */
	u16 extra;		/* above unity */
	u16 reserved;
};

/* the zone and the block that the tuning tool shows */
struct lce_select {
	s8 mode;		/* 0 the picture, 1 the zone, 2 the block */
	s8 zone_only;		/* mode 1: only the zone's own histogram; mode 2: the four zones' */
	s8 zone_row;
	s8 zone_col;
	s8 block_row;
	s8 block_col;
};

struct lce_tuning {
	struct lce_set set[2];			/* linear, WDR */
	u8 filter[5];				/* 0x238: smoothes histograms */
	struct lce_hold hold;
	struct lce_lock lock;
	u8 reserved[32];
	struct lce_select select;		/* 0x272 */
	/* not parameters, but what the tool gets */
	u8 show_curve[6][LCE_CURVE_NUM];	/* 0x278 */
	u16 show_hist[4][LCE_BINS];		/* 0x2d8 */
};

/* the parts of the picture in hardware units */
struct lce_geometry {
	u32 pixels;
	u32 norm;		/* scales a histogram of all pixels: * norm >> norm_shift */
	u32 norm_shift;
	u32 rest_rows;		/* so many rows and columns of zones are 2 lines (pixels) larger */
	u32 rest_cols;
	u32 area[4];		/* pixels of a zone: large, high, wide, small */
	u32 block_norm[9];	/* for the pixels of a block, by the sizes of its zones */
};

struct lce_used {
	struct lce_geometry geo;
	struct lce_general general;
	struct lce_curve_param block;
	struct lce_curve_param global;
	u8 filter[5];
	struct lce_hold hold;
	struct lce_lock lock;
	struct lce_select select;
};

/* the statistics, the curves and what they are made of */
struct lce_state {
	u32 hist[LCE_ZONES][LCE_BINS];
	u32 luma[LCE_ZONES];
	u8 curve[LCE_BLOCKS][LCE_CURVE_NUM];		/* 0x1734, for the hardware */
	u32 block_hist[LCE_BLOCKS][LCE_BINS];		/* 0x1934: when the curve was made */
	u32 global_hist[LCE_BINS];
	u16 global_curve[LCE_BINS];			/* 0x29b4: now, and the one to come to */
	u16 global_target[LCE_BINS];
	u16 block_curve[LCE_BLOCKS][LCE_BINS];
	u16 block_target[LCE_BLOCKS][LCE_BINS];
	u8 block_low[LCE_BLOCKS];			/* 0x3a34: the histogram's range */
	u8 block_centre[LCE_BLOCKS];
	u8 block_high[LCE_BLOCKS];
	u8 global_low;
	u8 global_centre;
	u8 global_high;
	/* for the tuning tool */
	u32 show_global[3][LCE_BINS];			/* 0x3a98: raw, equalised, corrected */
	u32 show_block[3][LCE_BINS];			/* equalised, corrected, locked */
	u32 work[LCE_BINS];				/* 0x3d98 */
	u32 work2[LCE_BINS];
	s16 lock[LCE_BLOCKS];
};

/* a device */
struct lce_pipe {
	struct lce_tuning *tuning;
	struct lce_state *state;
	struct lce_used *used;
	/* the interrupt puts the statistics here */
	u32 *hist;
	u32 *luma;
};
static struct lce_pipe lce_pipe[TISP_PIPE_NUM];

/* the borders of the zones, for the test picture's lines */
static struct lce_lines {
	u16 y[LCE_ZONE_ROWS + 1];
	u16 x[LCE_ZONE_COLS + 1];
} lce_lines[TISP_PIPE_NUM];

/* the brightest value of the long exposure, that WDR replaces from the short one; 12 bits */

static u32 lce_sensor_tolal_num = 1;
static int lce_wdr_save_duan[TISP_PIPE_NUM] = { 31, 31 };
static u32 lce_tgain[TISP_PIPE_NUM];
static int lce_data_refresh_flag[TISP_PIPE_NUM];	/* enum lce_refresh */
static int lce_frm_num[TISP_PIPE_NUM];
static int lce_wdr_en[TISP_PIPE_NUM];

/* interrupts with one sensor: without statistics, and with both buffers full */
static struct {
	u32 none;
	u32 both;
} lce_debug;

/* ---- histograms ---- */

/* the sum of the differences; pictures of which it is small are the same */
u32 get_distance_1dim(const u32 *a, const u32 *b, int num)
{
	u32 sum = 0;
	int i;

	for (i = 0; i < num; i++)
		sum += tiz_absdiff(a[i], b[i]);

	return sum >> 9;
}

/* add the same to all bins, so that the sum is LCE_SUM */
static void lce_spread(u32 *hist, s32 sum)
{
	u32 rest = LCE_SUM - sum, i;

	for (i = 0; i < LCE_BINS; i++)
		hist[i] += ((s32)rest >> 5) + (i < (rest & 31));
}

/* take the same from all bins that have so much */
static void lce_shrink(u32 *hist, s32 rest)
{
	int num = LCE_BINS, i;
	u32 part;

	for (i = 0; i < LCE_BINS; i++)
		if (!hist[i])
			num--;
	part = rest / num;
	while (rest >= num) {
		num = LCE_BINS;
		for (i = 0; i < LCE_BINS; i++) {
			if (hist[i] > part) {
				hist[i] -= part;
				rest -= part;
			} else {
				rest -= hist[i];
				hist[i] = 0;
				num--;
			}
		}
		if (num > 0)
			part = rest / num;
	}
	for (i = 0; i < LCE_BINS && rest > 0; i++) {
		if (hist[i]) {
			hist[i]--;
			rest--;
		}
	}
}

/* smoothes the histogram and looks for its highest bin and its median */
void lce_hist_filter_and_judge(const u32 *hist, u32 *out, const u8 *filter, u32 *result)
{
	u32 h[LCE_BINS] = { 0 }, total = 0, peak = 0, median = 0, sum, weight;
	bool found = false;
	int i, k;

	for (i = 0; i < LCE_BINS; i++) {
		sum = 0;
		weight = 0;
		for (k = max(i - 2, 0); k <= min(i + 2, LCE_BINS - 1); k++) {
			weight += filter[k - i + 2];
			sum += filter[k - i + 2] * hist[k];
		}
		h[i] = weight ? (sum + (weight >> 1)) / weight : 0;
		total += h[i];
	}
	if (total > LCE_SUM)
		lce_shrink(h, total - LCE_SUM);
	else if (total < LCE_SUM)
		lce_spread(h, total);
	memcpy(out, h, sizeof(h));

	sum = 0;
	for (i = 0; i < LCE_BINS; i++) {
		if (h[i] > h[peak])
			peak = i;
		if (found)
			continue;
		sum += h[i];
		if (sum > LCE_SUM / 2) {
			found = true;
			median = i;
			if (sum * 2 > h[i] + LCE_SUM)
				median = (u8)(i - 1);
		}
	}
	result[0] = peak;
	result[1] = median;
}

/* the first and the last bin that aren't empty; low and high tell what counts as empty */
void lce_head_tail_search(const u32 *hist, int low, int high, u32 *result)
{
	int head, tail;
	u32 sum = 0;

	for (head = 0; head < LCE_BINS; head++) {
		sum += hist[head];
		if (sum > (u32)(low << 11))
			break;
	}
	if (head == LCE_BINS)
		head = 0;

	sum = 0;
	for (tail = LCE_BINS - 1; tail >= head; tail--) {
		sum += hist[tail];
		if (sum > (u32)(high << 11))
			break;
	}
	if (tail < head)
		tail = LCE_BINS - 1;

	result[0] = head;
	result[1] = tail;
}

struct lce_method {
	int low;		/* the histogram's range and centre */
	int centre;
	int high;
	int strength[LCE_STRENGTH_NUM];
};

/*
 * Limits the bins, the more the further they are from the centre, and spreads what
 * is cut off: the curve from the result has a limited slope.
 */
void lce_hist_method(const s32 *in, s32 *out, const struct lce_method *m)
{
	int low = m->low, centre = m->centre, high = m->high, num = high - low + 1;
	const int *s = m->strength;
	s32 spread[LCE_BINS], h[LCE_BINS];
	int spread_sum = 0, sum = 0, total = 0, rest, limit, i;

	for (i = 0; i < LCE_BINS; i++) {
		if (i == centre) {
			spread[i] = s[LCE_SPREAD_BASE] + s[LCE_SPREAD_CENTRE];
			limit = (s[LCE_LIMIT_CENTRE] + s[LCE_LIMIT_BASE]) * 256;
		} else if (i < low || i > high) {
			spread[i] = 0;
			limit = 0;
		} else if (i < centre) {
			spread[i] = i * s[LCE_SPREAD_CENTRE] / centre + s[LCE_SPREAD_BASE];
			limit = i * (s[LCE_LIMIT_CENTRE] * 256) / centre +
				s[LCE_LIMIT_BASE] * 256;
		} else {
			spread[i] = (31 - i) * s[LCE_SPREAD_CENTRE] / (31 - centre) +
				    s[LCE_SPREAD_BASE];
			limit = (31 - i) * (s[LCE_LIMIT_CENTRE] * 256) / (31 - centre) +
				s[LCE_LIMIT_BASE] * 256;
		}
		spread_sum += spread[i];
		h[i] = min(((in[i] - LCE_BIN_MEAN) * s[LCE_STRENGTH] >> 7) + LCE_BIN_MEAN, limit);
		sum += h[i];
	}

	rest = num * LCE_BIN_MEAN - sum;
	for (i = 0; i < LCE_BINS; i++) {
		if (i < low || i > high)
			h[i] = LCE_BIN_MEAN;
		else if (rest < 0)
			h[i] = (h[i] << 11) / ((sum / num >> 4) + 1);
		else
			h[i] += rest * spread[i] / spread_sum;
		total += h[i];
	}

	if (total != LCE_SUM) {
		if (total > LCE_SUM)
			isp_printf(ISP_WARNING_LEVEL, "\n---- lce method hist-sum error -----\n");
		rest = LCE_SUM - total;
		for (i = low; i <= high; i++)
			h[i] += rest / num + (i < low + rest % num);
	}
	memcpy(out, h, sizeof(h));
}

/* the curve that makes the histogram flat */
void lce_pdf_to_cdf(const u32 *hist, u16 *curve)
{
	u32 sum = 0;
	int i;

	for (i = 0; i < LCE_BINS; i++) {
		sum = min_t(u32, sum, LCE_SUM - 1);
		curve[i] = sum >> 10;
		sum += hist[i];
	}
}

/* pulls the curve to the straight line where it is above or below, and smoothes it */
static void lce_light_weight(const s32 *in, s32 *out, const struct lce_light *light,
			     const u8 *above, const u8 *below)
{
	static const int filter[5] = { 1, 2, 2, 2, 1 };
	s32 sum[LCE_BINS + 1], h[LCE_BINS], smallest = 0, total = 0, acc, weight;
	const u8 *w;
	int i, k;

	sum[0] = 0;
	for (i = 0; i < LCE_BINS; i++)
		sum[i + 1] = sum[i] + in[i];
	for (i = 1; i <= LCE_BINS; i++) {
		if (sum[i] > i * LCE_BIN_MEAN)
			w = light->above_en ? above : NULL;
		else
			w = light->below_en ? below : NULL;
		if (w)
			sum[i] = (s32)(sum[i] * w[i - 1] +
				       (LCE_WEIGHT_UNITY - w[i - 1]) * i * LCE_BIN_MEAN) >> 7;
		h[i - 1] = sum[i] - sum[i - 1];
	}

	for (i = 0; i < LCE_BINS; i++) {
		acc = 0;
		weight = 0;
		for (k = max(i - 2, 0); k <= min(i + 2, LCE_BINS - 1); k++) {
			weight += filter[k - i + 2];
			acc += filter[k - i + 2] * h[k];
		}
		out[i] = acc / weight;
		total += out[i];
		smallest = min(smallest, out[i]);
	}
	if (smallest) {
		total -= smallest * LCE_BINS;
		for (i = 0; i < LCE_BINS; i++)
			out[i] -= smallest;
	}
	if (total == LCE_SUM)
		return;

	acc = 0;
	for (i = 0; i < LCE_BINS; i++) {
		out[i] = (out[i] << 10) / ((total >> 10) + 1);
		acc += out[i];
	}
	if (acc > LCE_SUM)
		isp_printf(ISP_WARNING_LEVEL, "\n ------ lce light cor func error ------\n");
	lce_spread((u32 *)out, acc);
}

void lce_self_light_correct(const s32 *in, s32 *out, const struct lce_light *light,
			    const u8 *above, const u8 *below)
{
	u32 largest = 0, scale;
	s32 h[LCE_BINS], sum = 0;
	int i;

	if (light->above_en || light->below_en)
		lce_light_weight(in, h, light, above, below);
	else
		memcpy(h, in, sizeof(h));

	if (light->limit_en == 1) {
		for (i = 0; i < LCE_BINS; i++) {
			sum += h[i] - LCE_BIN_MEAN;
			largest = max_t(u32, largest, abs(sum));
		}
		if (largest > light->limit << 12) {
			scale = ((light->limit << 19) + (largest >> 1)) / largest;
			sum = 0;
			for (i = 0; i < LCE_BINS; i++) {
				h[i] = ((s32)((h[i] - LCE_BIN_MEAN) * scale) >> 7) + LCE_BIN_MEAN;
				sum += h[i];
			}
			lce_spread((u32 *)h, sum);
		}
	}
	memcpy(out, h, sizeof(h));
}

/* one picture's step from the curve "now" to "target" */
void lce_16bit_data_converge(int weight, int min, int max, int num, const u16 *now,
			     const u16 *target, u16 *out)
{
	int i, dist, step;

	for (i = 0; i < num; i++) {
		dist = target[i] - now[i];
		if (abs(dist) <= min) {
			out[i] = target[i];
			continue;
		}
		step = (abs(dist) * weight + 0x40) >> 7;
		if (step < min)
			step = min;
		else if (step > max)
			step = max;
		out[i] = dist < 0 ? now[i] - step : now[i] + step;
	}
}

/* a zone's number of pixels, by the place */
static u32 lce_zone_area(const struct lce_geometry *geo, int row, int col)
{
	return geo->area[(row < (int)geo->rest_rows ? 0 : 2) +
			 (col < (int)geo->rest_cols ? 0 : 1)];
}

/* how much to lock the blocks: the largest of their zones' values */
void lce_wdr_light_lock(const u32 (*hist)[LCE_BINS], const struct lce_geometry *geo,
			const struct lce_lock *lock, s16 *out)
{
	int value[LCE_ZONE_ROWS][LCE_ZONE_COLS];
	int row, col, i, area, num, low, mid;

	for (row = 0; row < LCE_ZONE_ROWS; row++) {
		for (col = 0; col < LCE_ZONE_COLS; col++, hist++) {
			num = 0;
			for (i = lock->bin; i < LCE_BINS; i++)
				num += (*hist)[i];
			area = (int)lce_zone_area(geo, row, col) >> 1;
			low = lock->low * area >> 10;
			mid = lock->mid * area >> 10;
			if (num < low)
				value[row][col] = 0;
			else if (num < mid)
				value[row][col] = (num - low) * LCE_LOCK_UNITY /
						  ((lock->mid - lock->low) * area >> 10);
			else if (num < lock->high * area >> 10)
				value[row][col] = (num - mid) * lock->extra /
						  ((lock->high - lock->mid) * area >> 10) +
						  LCE_LOCK_UNITY;
			else
				value[row][col] = LCE_LOCK_UNITY + lock->extra;
		}
	}
	for (row = 0; row < LCE_BLOCK_ROWS; row++)
		for (col = 0; col < LCE_BLOCK_COLS; col++)
			*out++ = max(max(value[row][col], value[row][col + 1]),
				     max(value[row + 1][col], value[row + 1][col + 1]));
}

/* raises the bins above "bin", if they have less than their share, and takes it from the others */
void lce_light_lock_adjust_hist(const s32 *in, s32 *out, int bin, int lock)
{
	int above = 0, raised = 0, below = 0, i, scale, rest;
	s32 h[LCE_BINS];

	if (bin < LCE_BINS - 1 && lock > 0) {
		for (i = LCE_BINS - 1; i > bin; i--)
			above += in[i];
	}
	if (bin >= LCE_BINS - 1 || lock <= 0 || above > (LCE_BINS - 1 - bin) * LCE_BIN_MEAN) {
		memcpy(out, in, sizeof(h));
		return;
	}

	for (i = 0; i < LCE_BINS; i++) {
		h[i] = in[i];
		if (i <= bin)
			continue;
		if (lock >= LCE_LOCK_UNITY)
			h[i] = ((lock - LCE_LOCK_UNITY) * in[i] >> 10) + LCE_BIN_MEAN;
		else if (in[i] < LCE_BIN_MEAN)
			h[i] = ((LCE_LOCK_UNITY - lock) * in[i] + lock * LCE_BIN_MEAN + 0x3ff) >> 10;
		raised += h[i];
	}
	if (raised < above)
		isp_printf(ISP_WARNING_LEVEL, "\n --- lce light-lock sum error -----\n");

	scale = (LCE_SUM - raised) * 1024 / (LCE_SUM - above);
	for (i = 0; i <= bin; i++) {
		h[i] = scale * h[i] >> 10;
		below += h[i];
	}
	rest = LCE_SUM - raised - below;
	for (i = 0; i <= bin; i++)
		h[i] += rest / (bin + 1) + (i < rest % (bin + 1));
	memcpy(out, h, sizeof(h));
}

/* scales a histogram to the sum LCE_SUM */
void lce_std_hist_transform(u32 *hist, u32 norm, u32 shift)
{
	u32 h[LCE_BINS];
	s32 sum = 0;
	int i;

	for (i = 0; i < LCE_BINS; i++) {
		h[i] = ((u64)norm * hist[i]) >> shift;
		sum += h[i];
	}
	if (sum == LCE_SUM) {
		/* it stays as it was */
		isp_printf(ISP_WARNING_LEVEL, "\n !!! error : LCE Hist Data Standard Error !!! \n");
		return;
	}
	if (sum < LCE_SUM)
		lce_spread(h, sum);
	memcpy(hist, h, sizeof(h));
}

/* ---- the curves ---- */

/* the range and the centre of the last picture move by one bin at most */
static u8 lce_step(u8 last, u8 now, bool smooth)
{
	if (!smooth || last == now)
		return now;

	return last < now ? last + 1 : last - 1;
}

struct lce_range {
	u8 *low;
	u8 *centre;
	u8 *high;
};

/*
 * Makes the curve's histogram in w2 from the scaled one in w: finds its range and
 * centre and limits it.  "mean" is the bin of the mean luma.
 */
static void lce_equalise(u32 *w, u32 *w2, const u8 *filter, const struct lce_curve_param *par,
			 const struct lce_range *range, u8 mean, bool smooth)
{
	struct lce_method method = { .low = 0, .high = LCE_BINS - 1 };
	u32 found[2];
	u8 centre;
	int i;

	lce_hist_filter_and_judge(w, w2, filter, found);
	switch (par->centre.mode) {
	case LCE_CENTRE_PEAK:
		centre = found[0];
		break;
	case LCE_CENTRE_MEDIAN:
		centre = found[1];
		break;
	case LCE_CENTRE_FIXED:
		centre = par->centre.fixed;
		break;
	default:
		centre = mean;
		break;
	}
	/* no tuning may leave the histogram */
	centre = lce_step(*range->centre, min_t(u8, centre, LCE_BINS - 1), smooth);
	*range->centre = centre;

	if (par->centre.range_en) {
		lce_head_tail_search(w2, par->centre.range_low, par->centre.range_high, found);
		*range->low = min(lce_step(*range->low, found[0], smooth), centre);
		*range->high = max(lce_step(*range->high, found[1], smooth), centre);
		method.low = *range->low;
		method.high = *range->high;
	}
	method.centre = centre;
	for (i = 0; i < LCE_STRENGTH_NUM; i++)
		method.strength[i] = par->strength[i];
	lce_hist_method((s32 *)w, (s32 *)w2, &method);
}

/* makes the whole picture's curve; returns false if the picture is the same as before */
static bool lce_global(const struct lce_used *used, struct lce_state *s, int refresh)
{
	const struct lce_curve_param *par = &used->global;
	const struct lce_range range = { &s->global_low, &s->global_centre, &s->global_high };
	u32 *w = s->work, *w2 = s->work2, luma = 0;
	u16 curve[LCE_BINS];
	bool changed = true;
	int zone, i;

	memset(w, 0, sizeof(s->work));
	memset(w2, 0, sizeof(s->work2));
	for (zone = 0; zone < LCE_ZONES; zone++) {
		for (i = 0; i < LCE_BINS; i++)
			w[i] += s->hist[zone][i];
		luma += s->luma[zone];
	}
	lce_std_hist_transform(w, used->geo.norm, used->geo.norm_shift);
	memcpy(s->show_global[0], w, sizeof(s->work));

	if (used->hold.enable) {
		if (refresh == LCE_REFRESH_NONE)
			changed = get_distance_1dim(s->global_hist, w, LCE_BINS) >
				  used->hold.global_thres;
		if (changed)
			memcpy(s->global_hist, w, sizeof(s->work));
	}

	if (changed) {
		luma += (int)used->geo.pixels >> 2;
		luma /= (int)used->geo.pixels >> 1;
		lce_equalise(w, w2, used->filter, par, &range, (luma & 0x7ff) >> 3,
			     refresh < LCE_REFRESH_PARAM);
		memcpy(s->show_global[1], w2, sizeof(s->work));
		if (par->light.enable == 1) {
			lce_self_light_correct((s32 *)w2, (s32 *)w, &par->light,
					       par->above, par->below);
			w2 = w;
		}
		memcpy(s->show_global[2], w2, sizeof(s->work));
		lce_pdf_to_cdf(s->show_global[2], curve);
		memcpy(s->global_target, curve, sizeof(curve));
	}
	if (refresh != LCE_REFRESH_ALL)
		lce_16bit_data_converge(par->converge.weight, par->converge.min,
					par->converge.max, LCE_BINS, s->global_curve,
					s->global_target, curve);
	memcpy(s->global_curve, curve, sizeof(curve));

	return changed;
}

/* makes a block's new curve to come to, from its histogram in s->work */
static void lce_block_target(const struct lce_used *used, struct lce_state *s, int row, int col,
			     u32 norm, int refresh)
{
	const u32 *luma = &s->luma[row * LCE_ZONE_COLS + col];
	const struct lce_curve_param *par = &used->block;
	int block = row * LCE_BLOCK_COLS + col;
	const struct lce_range range = {
		&s->block_low[block], &s->block_centre[block], &s->block_high[block]
	};
	bool show = used->select.block_row == row && used->select.block_col == col;
	u32 *w = s->work, *w2 = s->work2, sum;
	u64 mean;

	sum = luma[0] + luma[1] + luma[LCE_ZONE_COLS] + luma[LCE_ZONE_COLS + 1];
	mean = (u64)sum * norm * 4;
	mean = ((mean >> 32) + ((u32)mean >> 31)) & 0x7ff;
	lce_equalise(w, w2, used->filter, par, &range, (u32)mean >> 3,
		     refresh < LCE_REFRESH_PARAM);

	if (show)
		memcpy(s->show_block[0], w2, sizeof(s->work));
	if (par->light.enable) {
		lce_self_light_correct((s32 *)w2, (s32 *)w, &par->light, par->above, par->below);
		memcpy(w2, w, sizeof(s->work));
	}
	if (show)
		memcpy(s->show_block[1], w2, sizeof(s->work));
	if (used->lock.enable == 1 && s->lock[block] > 0) {
		lce_light_lock_adjust_hist((s32 *)w2, (s32 *)w, used->lock.bin, s->lock[block]);
		memcpy(w2, w, sizeof(s->work));
	}
	if (show)
		memcpy(s->show_block[2], w2, sizeof(s->work));

	lce_pdf_to_cdf(w2, s->block_target[block]);
}

static void lce_block(const struct lce_used *used, struct lce_state *s, int row, int col,
		      bool global_changed, int refresh)
{
	const struct lce_geometry *geo = &used->geo;
	const struct lce_converge *conv = &used->block.converge;
	int zone = row * LCE_ZONE_COLS + col, block = row * LCE_BLOCK_COLS + col, size, i;
	int weight = LCE_WEIGHT_UNITY - used->general.global_weight;
	int global_weight = used->general.global_weight;
	u32 *w = s->work, v;
	u16 curve[LCE_BINS];

	for (i = 0; i < LCE_BINS; i++)
		w[i] = s->hist[zone][i] + s->hist[zone + 1][i] +
		       s->hist[zone + LCE_ZONE_COLS][i] + s->hist[zone + LCE_ZONE_COLS + 1][i];
	/* the block's zones are large, some of them or none */
	size = row + 1 < (int)geo->rest_rows ? 0 : row + 1 == geo->rest_rows ? 3 : 6;
	size += col + 1 < (int)geo->rest_cols ? 0 : col + 1 == geo->rest_cols ? 1 : 2;
	lce_std_hist_transform(w, geo->block_norm[size], 10);

	if (global_changed || get_distance_1dim(s->block_hist[block], w, LCE_BINS) >
			      used->hold.block_thres) {
		memcpy(s->block_hist[block], w, sizeof(s->work));
		lce_block_target(used, s, row, col, geo->block_norm[size], refresh);
	}
	if (refresh != LCE_REFRESH_ALL) {
		lce_16bit_data_converge(conv->weight, conv->min, conv->max, LCE_BINS,
					s->block_curve[block], s->block_target[block], curve);
		memcpy(s->block_curve[block], curve, sizeof(curve));
	} else {
		memcpy(s->block_curve[block], s->block_target[block], sizeof(curve));
	}

	/* a locked block has less of the whole picture's curve */
	if (used->lock.enable == 1 && s->lock[block] > 0) {
		global_weight = s->lock[block] > LCE_LOCK_UNITY ? 0 :
			(LCE_LOCK_UNITY - s->lock[block]) * global_weight >> 10;
		weight = LCE_WEIGHT_UNITY - global_weight;
	}
	for (i = 0; i < LCE_CURVE_NUM; i++) {
		v = s->block_curve[block][i * 2] * weight + s->global_curve[i * 2] * global_weight;
		s->curve[block][i] = min_t(u32, (v >> 9) + (v >> 8 & 1), 0xff);
	}
}

/* makes the curves from the statistics in *s */
void Tisp_lce_soft(const struct lce_used *used, struct lce_state *s, int refresh)
{
	s16 lock[LCE_BLOCKS];
	int row, col, i;
	bool changed;

	if (used->lock.enable == 1) {
		lce_wdr_light_lock((const u32 (*)[LCE_BINS])s->hist, &used->geo, &used->lock, lock);
		for (i = 0; i < LCE_BLOCKS; i++) {
			if (refresh != LCE_REFRESH_ALL)
				lock[i] = clamp_t(int, lock[i], s->lock[i] - LCE_LOCK_STEP,
						  s->lock[i] + LCE_LOCK_STEP);
			s->lock[i] = lock[i];
		}
	}

	changed = lce_global(used, s, refresh);
	for (row = 0; row < LCE_BLOCK_ROWS; row++)
		for (col = 0; col < LCE_BLOCK_COLS; col++)
			lce_block(used, s, row, col, changed, refresh);
}

/* ---- hardware ---- */

static void lce_clear_ram(int ram)
{
	int i;

	system_reg_write(LCE_RAM_HIST(ram), LCE_RAM_WRITE);
	for (i = 0; i < LCE_ZONES * LCE_BINS; i++)
		system_reg_write(LCE_RAM_HIST(ram) + 4, 0);
	system_reg_write(LCE_RAM_HIST(ram), LCE_RAM_WRITE_END(LCE_ZONES * LCE_BINS));
}

void tisp_lce_clr_ram0(void)
{
	lce_clear_ram(0);
}

void tisp_lce_clr_ram1(void)
{
	lce_clear_ram(1);
}

/* one sensor uses both memories in turn, two have one each */
void tisp_lce_clear_stat_ram(int dev)
{
	if (lce_sensor_tolal_num == 1 || dev == 0)
		tisp_lce_clr_ram0();
	if (lce_sensor_tolal_num == 1 || dev != 0)
		tisp_lce_clr_ram1();
}

int tisp_lce_write_all_reg(int dev)
{
	const u8 *curve = lce_pipe[!!dev].state->curve[0];
	u32 ram = LCE_RAM_CURVE(!!dev);
	int i;

	system_reg_write(LCE_CURVE_START(!!dev), 1);
	system_reg_write(ram, LCE_RAM_WRITE);
	for (i = 0; i < LCE_BLOCKS * LCE_CURVE_NUM; i += 4)
		system_reg_write(ram + 4, tiz_pack8(curve + i));
	system_reg_write(ram, LCE_RAM_WRITE_END(LCE_BLOCKS * LCE_CURVE_NUM / 4));
	system_reg_write(LCE_CURVE_END(!!dev), 1);

	return 0;
}

static int lce_process(int dev)
{
	struct lce_pipe *pipe = &lce_pipe[dev];
	struct lce_lock *lock = &pipe->used->lock;
	u32 bin = wdr_lce_para[dev] >> 7;

	/* the brightest that the long exposure has has changed */
	if (bin != lce_wdr_save_duan[dev]) {
		lce_wdr_save_duan[dev] = bin;
		if (lock->enable == 1 && !lock->manual) {
			lock->bin = bin;
			lce_data_refresh_flag[dev] = LCE_REFRESH_ALL;
		}
	}
	memcpy(pipe->state->hist, pipe->hist, sizeof(pipe->state->hist));
	memcpy(pipe->state->luma, pipe->luma, sizeof(pipe->state->luma));
	Tisp_lce_soft(pipe->used, pipe->state, (u8)lce_data_refresh_flag[dev]);
	lce_data_refresh_flag[dev] = LCE_REFRESH_NONE;
	tisp_lce_write_all_reg(dev);
	if (++lce_frm_num[dev] == 0x1fffffff)
		lce_frm_num[dev] = 15;

	return 0;
}

int tisp_lce_main_process(void)
{
	return lce_process(0);
}

int tisp_lce_seco_process(void)
{
	return lce_process(1);
}

/* straight lines */
void tisp_lce_curve_init_default(int dev)
{
	struct lce_state *s = lce_pipe[!!dev].state;
	int block, i;

	for (block = 0; block < LCE_BLOCKS; block++)
		for (i = 0; i < LCE_CURVE_NUM; i++)
			s->curve[block][i] = i * 16;
	tisp_lce_write_all_reg(dev);
	for (i = 0; i < LCE_BINS; i++)
		s->global_curve[i] = i * 32;
	for (block = 0; block < LCE_BLOCKS; block++)
		memcpy(s->block_curve[block], s->global_curve, sizeof(s->global_curve));
}

/* the block is about to be switched on or off */
void tisp_lce_top_change_state(int dev)
{
	if (lce_pipe[!!dev].tuning->set[0].general.enable != 1) {
		lce_data_refresh_flag[dev] = LCE_REFRESH_ALL;
		return;
	}
	lce_data_refresh_flag[dev] = LCE_REFRESH_RESTART;
	tisp_lce_curve_init_default(dev);
}

/* ---- parameters ---- */

/* the parameters for linear or WDR pictures */
const struct lce_set *tisp_lce_tool_to_awdr(int dev)
{
	return &lce_pipe[!!dev].tuning->set[lce_wdr_en[dev] != 0];
}

static void lce_interp(struct lce_curve_param *par, const struct lce_curve_tuning *tuning,
		       u32 gain)
{
	int i;

	for (i = 0; i < LCE_STRENGTH_NUM; i++)
		par->strength[i] = tisp_simple_intp_int8((s32)gain >> 16, gain & 0xffff,
							 tuning->strength[i]);
}

/* the strengths at the current gain */
void tisp_lce_tgain_interp_strength(int dev)
{
	struct lce_pipe *pipe = &lce_pipe[!!dev];
	const struct lce_set *set = tisp_lce_tool_to_awdr(dev);

	lce_interp(&pipe->used->block, &set->block, lce_tgain[dev]);
	lce_interp(&pipe->used->global, &set->global, lce_tgain[dev]);
}

static void lce_copy_param(struct lce_curve_param *par, const struct lce_curve_tuning *tuning)
{
	par->centre = tuning->centre;
	par->converge = tuning->converge;
	par->light = tuning->light;
	memcpy(par->above, tuning->above, sizeof(par->above));
	memcpy(par->below, tuning->below, sizeof(par->below));
}

/* the parameters in use from the tuning */
void tisp_lce_awdr_to_used(int dev)
{
	const struct lce_set *set = tisp_lce_tool_to_awdr(dev);
	struct lce_pipe *pipe = &lce_pipe[!!dev];
	struct lce_tuning *tuning = pipe->tuning;
	struct lce_used *used = pipe->used;

	used->general = set->general;
	lce_copy_param(&used->block, &set->block);
	lce_copy_param(&used->global, &set->global);
	memcpy(used->filter, tuning->filter, sizeof(used->filter));
	used->hold = tuning->hold;
	used->lock = tuning->lock;
	used->select = tuning->select;
	if (!lce_wdr_en[dev]) {
		used->lock.enable = 0;
	} else if (!used->lock.manual) {
		used->lock.bin = wdr_lce_para[dev] >> 7;
		tuning->lock.bin = used->lock.bin;
	}
	tisp_lce_tgain_interp_strength(dev);
}

int tisp_lce_wdr_en(int dev, int enable)
{
	lce_wdr_en[dev] = enable;
	lce_data_refresh_flag[dev] = LCE_REFRESH_WDR;
	tisp_lce_awdr_to_used(dev);

	return 0;
}

int tisp_lce_dn_params_refresh(int dev)
{
	memcpy(lce_pipe[!!dev].tuning, tparamsN[dev]->lce, sizeof(struct lce_tuning));
	tisp_lce_awdr_to_used(dev);
	tisp_lce_clear_stat_ram(dev);
	tisp_lce_curve_init_default(dev);
	lce_data_refresh_flag[dev] = LCE_REFRESH_RESTART;

	return 0;
}

int tisp_lce_tgain_update(int dev, u32 gain)
{
	if (tiz_absdiff(gain, lce_tgain[dev]) >= 0x80) {
		lce_tgain[dev] = gain;
		tisp_lce_tgain_interp_strength(dev);
	}

	return 0;
}

/* ---- the tuning tool ---- */

/* mode 0: a curve as the hardware has it, else a histogram */
void lce_compress_data(int mode, const void *in, void *out)
{
	const u16 *curve = in;
	const u32 *hist = in;
	int i;

	if (mode) {
		for (i = 0; i < LCE_BINS; i++)
			((u16 *)out)[i] = hist[i] >> 5;
	} else {
		for (i = 0; i < LCE_CURVE_NUM; i++)
			((u8 *)out)[i] = curve[i * 2] >> 2;
	}
}

/* the selection, never outside of the picture */
static struct lce_select lce_selected(const struct lce_tuning *tuning)
{
	struct lce_select sel = tuning->select;

	sel.zone_row = clamp_t(int, sel.zone_row, 0, LCE_ZONE_ROWS - 1);
	sel.zone_col = clamp_t(int, sel.zone_col, 0, LCE_ZONE_COLS - 1);
	sel.block_row = clamp_t(int, sel.block_row, 0, LCE_BLOCK_ROWS - 1);
	sel.block_col = clamp_t(int, sel.block_col, 0, LCE_BLOCK_COLS - 1);

	return sel;
}

/* the sum of the histograms of four zones; the rows and the columns needn't be neighbours */
static void lce_show_zones(const struct lce_state *s, int row0, int row1, int col0, int col1,
			   u16 *out)
{
	u32 sum[LCE_BINS];
	int i;

	row0 *= LCE_ZONE_COLS;
	row1 *= LCE_ZONE_COLS;
	for (i = 0; i < LCE_BINS; i++)
		sum[i] = s->hist[row0 + col0][i] + s->hist[row0 + col1][i] +
			 s->hist[row1 + col0][i] + s->hist[row1 + col1][i];
	lce_compress_data(1, sum, out);
}

/* fills in the curves and histograms for the tool */
void tisp_lce_get_show_data(struct lce_tuning *tuning, const struct lce_state *s)
{
	struct lce_select sel = lce_selected(tuning);
	u16 (*hist)[LCE_BINS] = tuning->show_hist;
	u8 (*curve)[LCE_CURVE_NUM] = tuning->show_curve;
	/* the blocks that a zone belongs to */
	int row = sel.zone_row, col = sel.zone_col;
	int row0 = max(row - 1, 0), row1 = min(row, LCE_BLOCK_ROWS - 1);
	int col0 = max(col - 1, 0), col1 = min(col, LCE_BLOCK_COLS - 1);
	int brow = sel.block_row, bcol = sel.block_col, zone, i;

	lce_compress_data(0, s->global_target, curve[0]);
	lce_compress_data(0, s->block_target[brow * LCE_BLOCK_COLS + bcol], curve[1]);
	lce_compress_data(0, s->block_target[row0 * LCE_BLOCK_COLS + col0], curve[2]);
	lce_compress_data(0, s->block_target[row0 * LCE_BLOCK_COLS + col1], curve[3]);
	lce_compress_data(0, s->block_target[row1 * LCE_BLOCK_COLS + col0], curve[4]);
	lce_compress_data(0, s->block_target[row1 * LCE_BLOCK_COLS + col1], curve[5]);

	switch (sel.mode) {
	case 0:
		lce_compress_data(1, s->show_global[0], hist[0]);
		for (i = 0; i < 3; i++)
			lce_compress_data(1, s->show_global[i], hist[i + 1]);
		break;
	case 1:
		if (sel.zone_only) {
			for (i = 0; i < 4; i++)
				lce_compress_data(1, s->hist[row * LCE_ZONE_COLS + col], hist[i]);
			break;
		}
		lce_show_zones(s, row0, row, col0, col, hist[0]);
		lce_show_zones(s, row0, row, col, col1 + 1, hist[1]);
		lce_show_zones(s, row, row1 + 1, col0, col, hist[2]);
		lce_show_zones(s, row, row1 + 1, col, col1 + 1, hist[3]);
		break;
	default:
		if (sel.zone_only) {
			zone = brow * LCE_ZONE_COLS + bcol;
			lce_compress_data(1, s->hist[zone], hist[0]);
			lce_compress_data(1, s->hist[zone + 1], hist[1]);
			lce_compress_data(1, s->hist[zone + LCE_ZONE_COLS], hist[2]);
			lce_compress_data(1, s->hist[zone + LCE_ZONE_COLS + 1], hist[3]);
			break;
		}
		lce_show_zones(s, brow, brow + 1, bcol, bcol + 1, hist[0]);
		for (i = 0; i < 3; i++)
			lce_compress_data(1, s->show_block[i], hist[i + 1]);
		break;
	}
}

/* marks the zones and the selected one or block in the picture */
void tisp_lce_draw_lines(int dev)
{
	const struct lce_tuning *tuning = lce_pipe[!!dev].tuning;
	const struct lce_lines *l = &lce_lines[dev];
	struct lce_select sel = lce_selected(tuning);
	int top, bottom, left, right;

	if (tisp_lce_tool_to_awdr(dev)->general.show != 1) {
		tisp_tstp_mark1_func(dev, 0, 0, 0, l->x, 0, l->y);
		tisp_tstp_mark2_func(dev, 0, 0, 0, 0, 0, 0);
		return;
	}
	tisp_tstp_mark1_func(dev, 1, 3, ARRAY_SIZE(l->x), l->x, ARRAY_SIZE(l->y), l->y);
	if (!sel.mode) {
		tisp_tstp_mark2_func(dev, 0, 3, 0, 0, 0, 0);
		return;
	}

	system_reg_write(LCE_TSTP_CTRL(dev), 0x110);
	if (sel.mode != 1) {
		top = sel.block_row;
		bottom = top + 2;
		left = sel.block_col;
		right = left + 2;
	} else if (sel.zone_only) {
		top = sel.zone_row;
		bottom = top + 1;
		left = sel.zone_col;
		right = left + 1;
	} else {
		top = max(sel.zone_row - 1, 0);
		bottom = min(sel.zone_row + 2, LCE_ZONE_ROWS);
		left = max(sel.zone_col - 1, 0);
		right = min(sel.zone_col + 2, LCE_ZONE_COLS);
	}
	tisp_tstp_mark2_func(dev, 1, 3, l->x[left], l->x[right], l->y[top], l->y[bottom]);
}

int tisp_lce_param_array_get(int dev, void *buf, u32 *size)
{
	struct lce_pipe *pipe = &lce_pipe[!!dev];

	tisp_lce_get_show_data(pipe->tuning, pipe->state);
	memcpy(buf, pipe->tuning, sizeof(*pipe->tuning));
	*size = sizeof(*pipe->tuning);

	return 0;
}

int tisp_lce_param_array_set(int dev, const void *buf)
{
	struct lce_pipe *pipe = &lce_pipe[!!dev];

	memcpy(pipe->tuning, buf, sizeof(*pipe->tuning));
	tisp_lce_awdr_to_used(dev);
	lce_data_refresh_flag[dev] = pipe->used->general.smooth ? LCE_REFRESH_PARAM :
								  LCE_REFRESH_ALL;
	tisp_lce_draw_lines(dev);

	return 0;
}

void tisp_lce_get_debug(void *buf)
{
	memcpy(buf, &lce_debug, sizeof(lce_debug));
}

/* ---- interrupts ---- */

/* reads a memory with statistics */
void tisp_lce_get_data(int dev, int ram)
{
	struct lce_pipe *pipe = &lce_pipe[0];
	int i;

	if (lce_sensor_tolal_num >= 2) {
		ram = !!dev;
		pipe = &lce_pipe[ram];
	}
	system_reg_write(LCE_RAM_HIST(ram), LCE_RAM_READ);
	for (i = 0; i < LCE_ZONES * LCE_BINS; i++)
		pipe->hist[i] = system_reg_read(LCE_RAM_HIST(ram) + 8);
	system_reg_write(LCE_RAM_HIST(ram), LCE_RAM_READ_END(LCE_ZONES * LCE_BINS));
	system_reg_write(LCE_RAM_LUMA(ram), LCE_RAM_READ);
	for (i = 0; i < LCE_ZONES; i++)
		pipe->luma[i] = system_reg_read(LCE_RAM_LUMA(ram) + 8);
	system_reg_write(LCE_RAM_LUMA(ram), LCE_RAM_READ_END(LCE_ZONES));
}

int tisp_lce_main_interrupt_static(void)
{
	static const u32 clear[2] = { LCE_STAT_CLEAR_BUF0, LCE_STAT_CLEAR_BUF1 };
	u32 state = system_reg_read(LCE_STAT_STATE(0));
	bool full0 = state & LCE_STAT_BUF0, full1 = state & LCE_STAT_BUF1;
	struct tisp_event event;
	int buf = 0;

	if (lce_sensor_tolal_num != 1) {
		if (!full0) {
			isp_printf(ISP_WARNING_LEVEL, "\n !!! WARN : LCE Buffer State Error !!! < dual sensor -main->\n");
			return 1;
		}
	} else if (!full0 && !full1) {
		lce_debug.none++;
		return 1;
	} else if (full0 && full1) {
		/* leave out the older one */
		lce_debug.both++;
		buf = state & LCE_STAT_BUF1_NEWER ? 1 : 0;
		if (buf)
			tisp_lce_clr_ram0();
		else
			tisp_lce_clr_ram1();
		system_reg_write(LCE_STAT_CLEAR(0), clear[!buf]);
	} else {
		buf = full1;
	}
	tisp_lce_get_data(0, buf);
	system_reg_write(LCE_STAT_CLEAR(0), clear[buf]);

	event.id = LCE_EVENT_MAIN;
	tisp_event_push(0, &event);

	return 1;
}

int tisp_lce_seco_interrupt_static(void)
{
	struct tisp_event event;

	if (!(system_reg_read(LCE_STAT_STATE(1)) & LCE_STAT_BUF1)) {
		isp_printf(ISP_WARNING_LEVEL, "\n !!! WARN : LCE Buffer State Error !!! < dual sensor -seco- >\n");
		return 1;
	}
	tisp_lce_get_data(1, 1);
	system_reg_write(LCE_STAT_CLEAR(1), LCE_STAT_CLEAR_BUF1);

	event.id = LCE_EVENT_SEC;
	tisp_event_push(1, &event);

	return 1;
}

/* ---- start and end ---- */

static int lce_alloc(int dev)
{
	struct lce_pipe *pipe = &lce_pipe[!!dev];

	pipe->tuning = private_vmalloc(sizeof(*pipe->tuning));
	pipe->state = private_vmalloc(sizeof(*pipe->state));
	pipe->used = private_vmalloc(sizeof(*pipe->used));
	pipe->hist = private_vmalloc(sizeof(pipe->state->hist));
	pipe->luma = private_vmalloc(sizeof(pipe->state->luma));
	if (!pipe->tuning || !pipe->state || !pipe->used || !pipe->hist || !pipe->luma) {
		isp_printf(ISP_ERROR_LEVEL, "%s: no memory\n", __func__);
		tisp_lce_deinit(dev);
		return -1;
	}
	memset(pipe->state, 0, sizeof(*pipe->state));
	memset(pipe->used, 0, sizeof(*pipe->used));
	memset(pipe->hist, 0, sizeof(pipe->state->hist));
	memset(pipe->luma, 0, sizeof(pipe->state->luma));

	return 0;
}

/* divides the picture into zones of zone_w x zone_h, or up to 2 more */
static void lce_init_geometry(struct lce_geometry *geo, u32 width, u32 height,
			      u32 zone_w, u32 zone_h)
{
	int i, top, bottom, left, right;

	geo->pixels = width * height;
	geo->norm = 0x80000000 / (geo->pixels >> 2);
	geo->norm_shift = 12;
	geo->rest_rows = height % LCE_ZONE_ROWS;
	geo->rest_cols = width / 2 % LCE_ZONE_COLS;
	geo->area[0] = (zone_h + 1) * (zone_w + 2);
	geo->area[1] = (zone_h + 1) * zone_w;
	geo->area[2] = zone_h * (zone_w + 2);
	geo->area[3] = zone_h * zone_w;
	for (i = 0; i < ARRAY_SIZE(geo->block_norm); i++) {
		/* the larger zones come first */
		top = i / 3 == 2 ? 2 : 0;
		bottom = i / 3 == 0 ? 0 : 2;
		left = i % 3 == 2;
		right = i % 3 != 0;
		geo->block_norm[i] = 0x40000000 /
			((geo->area[top + left] + geo->area[top + right] +
			  geo->area[bottom + left] + geo->area[bottom + right]) >> 1);
	}
}

static void lce_write_geometry(int dev, const struct lce_geometry *geo, u32 zone_w, u32 zone_h)
{
	const u32 *area = geo->area;
	u32 shift, norm[4];
	int i;

	shift = area[3] <= 0x8000 ? 3 : area[3] <= 0x10000 ? 2 : area[3] <= 0x20000 ? 1 : 0;
	for (i = 0; i < 4; i++)
		norm[i] = (((area[i] >> 1) + (0x40000000 >> shift)) / area[i]) & 0x1fff;

	system_reg_write(LCE_ZONE_SIZE(dev), (zone_h & 0x1ff) << 16 | (zone_w & 0x1ff));
	system_reg_write(LCE_ZONE_REST(dev), geo->rest_rows << 8 | geo->rest_cols | 0x10000 |
			 shift << 20);
	system_reg_write(LCE_BLOCK_NORM(dev), norm[1] << 16 | norm[0]);
	system_reg_write(LCE_BLOCK_NORM(dev) + 4, norm[3] << 16 | norm[2]);
}

int tisp_lce_init(int dev, u32 width, u32 height, u32 sensor_num)
{
	u32 zone_w = width / LCE_WIDTH_BLOCKS * 2, zone_h = height / LCE_ZONE_ROWS;
	struct lce_pipe *pipe = &lce_pipe[!!dev];
	struct lce_lines *l = &lce_lines[dev];
	int i;

	BUILD_BUG_ON(sizeof(struct lce_tuning) != TISP_LCE_PARAM_SIZE);

	lce_sensor_tolal_num = sensor_num;
	if (zone_w * zone_h < LCE_ZONE_AREA_MIN) {
		isp_printf(ISP_INFO_LEVEL, " ISP-LCE[%s:%d]: The image resolution must not be less than 720P.The LCE module is bypass!!!\n",
			   __func__, __LINE__);
		return -1;
	}
	if (lce_alloc(dev))
		return -1;
	memcpy(pipe->tuning, tparamsN[dev]->lce, sizeof(*pipe->tuning));
	tisp_lce_awdr_to_used(dev);
	lce_init_geometry(&pipe->used->geo, width, height, zone_w, zone_h);
	lce_write_geometry(!!dev, &pipe->used->geo, zone_w, zone_h);
	tisp_lce_curve_init_default(dev);

	for (i = 0; i < LCE_ZONE_ROWS; i++)
		l->y[i] = height * i / LCE_ZONE_ROWS;
	l->y[i] = height - 1;
	for (i = 0; i < LCE_ZONE_COLS; i++)
		l->x[i] = width * i / LCE_ZONE_COLS;
	l->x[i] = width - 1;

	tisp_lce_clear_stat_ram(dev);
	if (dev == 0) {
		system_irq_func_set(LCE_IRQ_MAIN, tisp_lce_main_interrupt_static);
		tisp_event_set_cb(0, LCE_EVENT_MAIN, tisp_lce_main_process);
	} else {
		system_irq_func_set(LCE_IRQ_SEC, tisp_lce_seco_interrupt_static);
		tisp_event_set_cb(1, LCE_EVENT_SEC, tisp_lce_seco_process);
	}

	return 0;
}

int tisp_lce_deinit(int dev)
{
	struct lce_pipe *pipe = &lce_pipe[!!dev];

	if (pipe->tuning)
		private_vfree(pipe->tuning);
	if (pipe->state)
		private_vfree(pipe->state);
	if (pipe->used)
		private_vfree(pipe->used);
	if (pipe->hist)
		private_vfree(pipe->hist);
	if (pipe->luma)
		private_vfree(pipe->luma);
	memset(pipe, 0, sizeof(*pipe));

	return 0;
}

void tisp_lce_remove(void)
{
	int dev;

	for (dev = 0; dev < TISP_PIPE_NUM; dev++) {
		lce_wdr_en[dev] = 0;
		lce_wdr_save_duan[dev] = 31;
		lce_frm_num[dev] = 0;
		lce_data_refresh_flag[dev] = LCE_REFRESH_NONE;
		lce_tgain[dev] = 0;
	}
	lce_sensor_tolal_num = 1;
}
