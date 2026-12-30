/*
 * Tone mapping for WDR (tmo).  For each of 15 x 25 cells of the picture the
 * hardware gives a histogram of 10 bins: how many pixels, and the sum of their
 * luma above the bin's begin.  The firmware makes a grid of brightnesses from
 * it, smoothed over the neighbour cells and bins, which the hardware maps the
 * picture with.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/slab.h>
#include "tiziano-api.h"
#include "tiziano-math.h"
#include "tiziano-tone.h"

/* registers; not per device */
#define TMO_BASE		0x1e000
#define TMO_GRID_START		0x1e008
#define TMO_STAT_BUF(i)		(0x1e010 + (i) * 4)
#define TMO_STAT_ENABLE		0x1e020
#define TMO_STAT_INDEX		0x1e028	/* the buffer that was filled last */
#define TMO_PM_END		0x1e030
#define TMO_RAM_SELECT		0x1e030	/* which half of the memories is in use */
#define TMO_RAM_UPDATE		0x1e034
#define TMO_PM_FIRST2		0x1e038
#define TMO_REG(offset)		(0x1e000 + (offset))
#define TMO_FRAME_WEIGHT	0x1e0e0
#define TMO_FRAME_WEIGHT2	0x1e0e4
#define TMO_LAST		0x1e118

/* memories: control, and data one register higher */
#define TMO_RAM_POINTS		0x50220
#define TMO_RAM_CURVE		0x50240
#define TMO_RAM_GRID		0x50260
#define RAM_WRITE		0x00101
#define RAM_DONE		0x10102

#define TMO_VERSION		0x031c
#define TMO_VERSION_DATE	0x20220705

#define TMO_IRQ			17
#define TMO_EVENT		17

#define TMO_ROWS		15
#define TMO_COLS		25
#define TMO_CELLS		(TMO_ROWS * TMO_COLS)
#define TMO_BINS		10
#define TMO_BIN_WIDTH		819	/* of the luma, 13 bits */
#define TMO_LUMA_MAX		4095
#define TMO_RADIUS_MAX		4	/* cells */
#define TMO_BIN_TAPS		5

#define TMO_STAT_BUFS		2
#define TMO_STAT_BUF_SIZE	0x4000

#define TMO_EV_NUM		10
#define TMO_CURVE_NUM		201
#define TMO_POINT_NUM		99

/* a curve of three points: y[0] below x[0], y[2] from x[2] on */
struct tmo_ramps {
	u8 dark_x[3];			/* over the share of dark pixels, % */
	u8 bright_x[3];			/* over the share of bright pixels */
	u8 dark_y[3];
	u8 bright_y[3];
};

/* the module's part of the tuning parameters, which is used in place */
struct tmo_param {
	u8 reserved0[560];
	/* made by tisp_tmo_fpga(): how wide a cell is smoothed */
	u8 cell_width[TMO_CELLS];	/* over the neighbour cells, 0..10 */
	u8 bin_width[TMO_CELLS];	/* over the neighbour bins, 0..14 */
	u8 reserved1[2];
	u32 ev[TMO_EV_NUM];		/* 0x520 */
	u16 ev_weight[TMO_EV_NUM];
	u16 curve_mode;			/* 0: curves over ev, 1: curve_first by ev_weight */
	u16 reserved2[21];
	u16 curve[8][TMO_CURVE_NUM];	/* 0x588 */
	u16 reg40[12];			/* 0x1218 */
	u16 reg58[6];
	u16 reg70[6];
	u16 cell_rows;			/* the size of a cell; from the picture's */
	u16 cell_cols;
	u16 cell_recip;			/* 2^cell_shift / the cell's area */
	u16 reg98[4];
	u16 rega0[4];
	u16 rega8[7];
	u16 regc0[7];
	u16 regd0[4];
	u16 regd8[4];
	u16 rege8[3];
	u16 points[TMO_POINT_NUM];
	u16 curve_first[TMO_CURVE_NUM];	/* 0x1356 */
	u16 regf4[8];
	u16 reg104[8];
	u16 texture_x[8];		/* 0x1508 */
	u16 texture_y[8];		/* 6 fraction bits */
	u16 curve_second[TMO_CURVE_NUM];
	u8 reg64[6];			/* 0x16ba */
	u8 reg7c;
	u8 cell_shift;
	u8 by_gain_regb4[6][TISP_INTP_NUM];
	u8 regf0[2];
	u8 frame_weight[7];
	u8 reg114[7];
	/* how bin_width is mixed: 4 fraction bits */
	u8 share_mix;
	u8 filled_mix;
	u8 mean_mix;
	struct tmo_ramps share;		/* 0x1717 */
	u8 filled_x[3];			/* over the number of nearly empty bins */
	u8 reserved3[5];
	u8 filled_y[3];
	u8 reserved4[5];
	u8 mean_x[3];			/* over the mean luma */
	u8 mean_y[3];
	u8 width_mode;			/* enum tmo_width */
	u8 manual_bin_width;
	u8 manual_cell_width;
	u8 rising;			/* 1: a bin never gets darker than it begins */
	u8 reserved5[5];
	u8 radius;			/* 0x1742 */
	u8 reserved6;
	u8 by_gain_reg90[8][TISP_INTP_NUM];
};

enum tmo_width {
	TMO_WIDTH_KEEP,
	TMO_WIDTH_MANUAL,
	TMO_WIDTH_AUTO,
};

/* a copy of what goes to the registers: it only changes when a refresh is asked for */
struct tmo_hard {
	u16 reg40[12];
	u16 reg58[6];
	u16 reg70[6];
	u16 cell_rows;
	u16 cell_cols;
	u16 cell_recip;
	u16 reg98[4];
	u16 rega0[4];
	u16 rega8[7];
	u16 regc0[7];
	u16 regd0[4];
	u16 regd8[4];
	u16 rege8[3];
	u16 points[TMO_POINT_NUM];
	u16 curve[TMO_CURVE_NUM];
	u16 regf4[8];
	u16 reg104[8];
	u8 reg90[8];			/* by the gain */
	u8 reg64[6];
	u8 reg7c;
	u8 cell_shift;
	u8 regb4[6];			/* by the gain */
	u8 regf0[2];
	u8 frame_weight[7];
	u8 reg114[7];
};

struct tmo_info {
	struct tmo_param *param;
	u16 curve[TMO_CURVE_NUM];	/* for the exposure */
	struct tmo_hard hard;
	u8 stat_shift;			/* so that a cell's sums fit in 32 bits */
	void *vaddr;			/* TMO_STAT_BUFS buffers for the hardware */
	u64 ev;				/* exposure >> 10 */
	u32 gain;			/* log2, .16 */
};

static struct tmo_info *tmo_info[TISP_PIPE_NUM];

/* the grids; there is one set of them for all devices */
struct tmo_grids {
	u32 out[TMO_BINS][TMO_CELLS];
	u32 last[TMO_BINS][TMO_CELLS];	/* out of the last frame */
	u32 count[TMO_CELLS][TMO_BINS];
	u32 sum[TMO_CELLS][TMO_BINS];
};
static struct tmo_grids *tmo_grids;

/* nothing to smooth with before the first frame since the module was loaded */
static bool tmo_first_frame = true;

/*
 * exp(-d^2 / width) for the neighbour cells at 0..4 rows and columns: the
 * distances (0, 0..4), (1, 1..4), (2, 2..4), (3, 3..4), (4, 4)
 */
static const u8 tmo_cell_weight[][15] = {
	{ 255, 34, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
	{ 255, 105, 7, 0, 0, 43, 3, 0, 0, 0, 0, 0, 0, 0, 0 },
	{ 255, 155, 34, 2, 0, 94, 21, 1, 0, 4, 0, 0, 0, 0, 0 },
	{ 255, 185, 71, 14, 1, 134, 51, 10, 1, 19, 3, 0, 0, 0, 0 },
	{ 255, 204, 105, 34, 7, 164, 84, 27, 5, 43, 14, 3, 4, 0, 0 },
	{ 255, 217, 133, 58, 18, 184, 113, 50, 15, 69, 30, 9, 13, 4, 1 },
	{ 255, 225, 155, 83, 34, 199, 137, 73, 30, 94, 50, 21, 26, 11, 4 },
	{ 255, 236, 185, 124, 71, 218, 171, 115, 65, 134, 90, 51, 60, 34, 19 },
	{ 255, 245, 217, 177, 133, 235, 208, 170, 127, 184, 150, 113, 122, 92, 69 },
	{ 255, 249, 231, 204, 172, 243, 226, 199, 168, 210, 185, 156, 164, 138, 116 },
	{ 255, 252, 242, 225, 204, 248, 238, 222, 202, 229, 213, 193, 199, 180, 164 },
};

/* the same for the neighbour bins, -2..2 */
static const u8 tmo_bin_weight[][TMO_BIN_TAPS] = {
	{ 0, 34, 255, 34, 0 },
	{ 1, 71, 255, 71, 1 },
	{ 7, 105, 255, 105, 7 },
	{ 13, 122, 255, 122, 13 },
	{ 34, 155, 255, 155, 34 },
	{ 52, 172, 255, 172, 52 },
	{ 71, 185, 255, 185, 71 },
	{ 88, 196, 255, 196, 88 },
	{ 105, 204, 255, 204, 105 },
	{ 120, 211, 255, 211, 120 },
	{ 133, 217, 255, 217, 133 },
	{ 140, 220, 255, 220, 140 },
	{ 155, 225, 255, 225, 155 },
	{ 172, 231, 255, 231, 172 },
	{ 185, 236, 255, 236, 185 },
};

/* mixed with curve_first in curve mode 1 */
static const u16 tmo_curve_base[TMO_CURVE_NUM] = {
	0, 508, 1018, 1528, 2038, 2548, 3057, 3566, 4075, 4584,
	4839, 5094, 5350, 5478, 5606, 5733, 5861, 5925, 5989, 6053,
	6117, 6180, 6244, 6308, 6372, 6404, 6436, 6468, 6500, 6532,
	6564, 6596, 6628, 6660, 6692, 6724, 6756, 6788, 6820, 6852,
	6884, 6900, 6917, 6933, 6949, 6965, 6981, 6997, 7013, 7029,
	7045, 7061, 7077, 7093, 7110, 7126, 7142, 7158, 7174, 7190,
	7206, 7222, 7239, 7255, 7271, 7287, 7303, 7319, 7336, 7352,
	7368, 7384, 7400, 7409, 7417, 7425, 7433, 7441, 7449, 7457,
	7465, 7473, 7482, 7490, 7498, 7506, 7514, 7522, 7530, 7538,
	7547, 7555, 7563, 7571, 7579, 7587, 7595, 7603, 7612, 7620,
	7628, 7636, 7644, 7652, 7661, 7669, 7677, 7685, 7693, 7701,
	7710, 7718, 7726, 7734, 7742, 7751, 7759, 7767, 7775, 7784,
	7792, 7800, 7808, 7817, 7825, 7833, 7841, 7850, 7858, 7866,
	7875, 7883, 7891, 7900, 7908, 7916, 7924, 7929, 7933, 7937,
	7941, 7945, 7949, 7954, 7958, 7962, 7966, 7970, 7974, 7979,
	7983, 7987, 7991, 7995, 7999, 8004, 8008, 8012, 8016, 8020,
	8024, 8028, 8033, 8037, 8041, 8045, 8049, 8053, 8058, 8062,
	8066, 8070, 8074, 8078, 8083, 8087, 8091, 8095, 8099, 8103,
	8108, 8112, 8116, 8120, 8124, 8128, 8132, 8137, 8141, 8145,
	8149, 8153, 8157, 8161, 8166, 8170, 8174, 8178, 8182, 8186,
	8191,
};

/* ---- arithmetic ---- */

u32 tisp_tmo_absfun(u32 a, u32 b)
{
	return a < b ? b - a : a - b;
}

/* y at x on the line through two points, rounded */
int tisp_tmo_interplate(int x0, int x1, int y0, int y1, int x)
{
	int dx = x1 - x0;

	return (dx * y0 + (y1 - y0) * (x - x0) + (dx >> 1)) / dx;
}

/* a curve of three points */
static u8 tmo_ramp(const u8 *x, const u8 *y, u32 at)
{
	if (at < x[0])
		return y[0];
	if (at < x[1])
		return tisp_tmo_interplate(x[0], x[1], y[0], y[1], at);
	if (at < x[2])
		return tisp_tmo_interplate(x[1], x[2], y[1], y[2], at);

	return y[2];
}

/* ---- parameters ---- */

/* the size of the cells, for a picture of size[0] x size[1] */
int tisp_tmo_size_update(int dev, const u32 *size)
{
	struct tmo_info *info = tmo_info[dev];
	struct tmo_param *p = info->param;
	u32 rows = (u8)((int)(size[1] + 7) / TMO_ROWS);
	u32 cols = (u8)((int)(size[0] + 12) / TMO_COLS);
	u32 area = rows * cols;
	int bits = 0;

	p->cell_rows = rows;
	p->cell_cols = cols;
	p->cell_recip = 0;
	p->cell_shift = 0;
	/* no picture, or a bigger one than the ISP takes */
	if (area == 0 || area >= 0x8000)
		return 0;

	/* 8 pixels: 0, and one more each time it doubles */
	while (bits < 12 && area >= 8u << bits)
		bits++;
	p->cell_shift = 13 + bits;
	p->cell_recip = (area / 2 + (1u << p->cell_shift)) / area;
	info->stat_shift = bits > 3 ? bits - 3 : 0;

	return 0;
}

int tisp_tmo_params_hard_refresh(int dev)
{
	struct tmo_hard *h = &tmo_info[dev]->hard;
	const struct tmo_param *p = tmo_info[dev]->param;

#define TMO_COPY(field) do {						\
		BUILD_BUG_ON(sizeof(h->field) != sizeof(p->field));	\
		memcpy(&h->field, &p->field, sizeof(h->field));		\
	} while (0)
	TMO_COPY(reg40);
	TMO_COPY(reg58);
	TMO_COPY(reg64);
	TMO_COPY(reg70);
	TMO_COPY(reg7c);
	TMO_COPY(reg98);
	TMO_COPY(rega0);
	TMO_COPY(rega8);
	TMO_COPY(regc0);
	TMO_COPY(regd0);
	TMO_COPY(regd8);
	TMO_COPY(regf0);
	TMO_COPY(rege8);
	TMO_COPY(frame_weight);
	TMO_COPY(points);
	TMO_COPY(regf4);
	TMO_COPY(reg104);
	TMO_COPY(reg114);
#undef TMO_COPY

	return 0;
}

/* the values that depend on the gain */
int tisp_tmo_gain_interp(int dev)
{
	struct tmo_info *info = tmo_info[dev];
	const struct tmo_param *p = info->param;
	u32 index = info->gain >> 16, fraction = info->gain & 0xffff;
	int i;

	for (i = 0; i < ARRAY_SIZE(info->hard.reg90); i++)
		info->hard.reg90[i] = tisp_simple_intp_int8(index, fraction, p->by_gain_reg90[i]);
	for (i = 0; i < ARRAY_SIZE(info->hard.regb4); i++)
		info->hard.regb4[i] = tisp_simple_intp_int8(index, fraction, p->by_gain_regb4[i]);

	return 0;
}

/* only the hardware's copy changes, until a refresh writes it */
int tisp_tmo_gain_update(int dev, u64 gain)
{
	if (!tmo_info[dev])
		return 0;
	tmo_info[dev]->gain = gain;
	tisp_tmo_gain_interp(dev);

	return 0;
}

/* a * weight + b * (1 - weight), 8 fraction bits */
static void tmo_mix_curves(u16 *out, const u16 *a, const u16 *b, int weight)
{
	int i;

	for (i = 0; i < TMO_CURVE_NUM; i++)
		out[i] = (a[i] * weight + b[i] * (256 - weight)) / 256;
}

/* the curve that depends on the exposure */
int tisp_tmo_ev_interp(int dev)
{
	struct tmo_info *info = tmo_info[dev];
	const struct tmo_param *p = info->param;
	const u16 *curves[TMO_EV_NUM] = { p->curve_first, p->curve_second };
	const u32 *evs = p->ev;
	const u16 *y = p->ev_weight;
	u64 ev = info->ev;
	u16 weight = 0;
	int i;

	for (i = 2; i < TMO_EV_NUM; i++)
		curves[i] = p->curve[i - 2];

	for (i = 0; i < TMO_EV_NUM - 1; i++)
		if (ev >= evs[i] && ev < evs[i + 1])
			break;

	if (p->curve_mode == 0) {
		if (i < TMO_EV_NUM - 1)
			weight = ((evs[i + 1] - (u32)ev) << 8) / (evs[i + 1] - evs[i]);
		if (i == TMO_EV_NUM - 1 || ev >= evs[TMO_EV_NUM - 1]) {
			i = TMO_EV_NUM - 2;
			weight = 0;
		}
		if (ev < evs[0]) {
			i = 0;
			weight = 256;
		}
		tmo_mix_curves(info->curve, curves[i], curves[i + 1], weight);
	} else if (p->curve_mode == 1) {
		if (i < TMO_EV_NUM - 1)
			weight = y[i] - (y[i] - y[i + 1]) * ((u32)ev - evs[i]) /
				 (evs[i + 1] - evs[i]);
		if (ev >= evs[TMO_EV_NUM - 1])
			weight = y[TMO_EV_NUM - 1];
		if (ev < evs[0])
			weight = y[0];
		tmo_mix_curves(info->curve, p->curve_first, tmo_curve_base, weight);
	}

	return 0;
}

int tisp_tmo_ev_update(int dev, u64 ev)
{
	if (!tmo_info[dev])
		return 0;
	tmo_info[dev]->ev = ev >> 10;
	tisp_tmo_ev_interp(dev);

	return 0;
}

/* ---- the grid ---- */

/* what the widths of a cell's smoothing are computed from */
struct tmo_cell {
	u32 mean;			/* luma, 8 bits */
	u32 texture;			/* how much the histogram differs from the neighbours' */
	u8 dark;			/* shares, % */
	u8 bright;
	u8 filled;			/* bins that are not nearly empty */
};

static void tmo_get_cell(struct tmo_cell *c, int cell, int shift)
{
	static const s8 around[9] = {
		-TMO_COLS - 1, -1, TMO_COLS - 1, -TMO_COLS, 0, TMO_COLS,
		-TMO_COLS + 1, 1, TMO_COLS + 1,
	};
	const u32 *count = tmo_grids->count[cell], *sum = tmo_grids->sum[cell];
	u16 low = 0, high, total;
	int bin, i;

	memset(c, 0, sizeof(*c));
	for (bin = 0; bin < TMO_BINS; bin++) {
		c->mean += (bin * TMO_BIN_WIDTH * count[bin] + (sum[bin] << 9)) >> shift;
		if ((u16)count[bin] > 150)
			c->filled++;
		for (i = 0; i < ARRAY_SIZE(around); i++)
			c->texture += tisp_tmo_absfun(
				(u16)tmo_grids->count[cell + around[i]][bin], (u16)count[bin]);
	}
	c->mean >>= 12;
	c->texture >>= 6;

	for (bin = 0; bin < 7; bin++)
		low += count[bin];
	high = count[8] + count[9];
	total = low + high + count[7];
	if (total == 0)
		total = 1;
	c->dark = low * 100 / total;
	c->bright = high * 100 / total;
}

/* how wide each cell is smoothed; the ones at the edge like the ones beside them */
static void tmo_get_widths(struct tmo_param *p, int shift)
{
	const struct tmo_ramps *share = &p->share;
	struct tmo_cell c;
	u8 filled = 0, width = 0;
	int row, col, cell, i, v;

	for (row = 1; row < TMO_ROWS - 1; row++) {
		for (col = 1; col < TMO_COLS - 1; col++) {
			cell = row * TMO_COLS + col;
			tmo_get_cell(&c, cell, shift);

			v = tmo_ramp(share->dark_x, share->dark_y, c.dark) +
			    tmo_ramp(share->bright_x, share->bright_y, c.bright);
			v = p->share_mix * ((v + 8) >> 4);

			/* where the points of a table don't rise the last cell's value stays */
			if (c.filled < p->filled_x[0])
				filled = p->filled_y[0];
			else if (c.filled >= p->filled_x[2])
				filled = p->filled_y[2];
			else
				for (i = 0; i < 2; i++)
					if (c.filled >= p->filled_x[i] &&
					    c.filled < p->filled_x[i + 1])
						filled = tisp_tmo_interplate(p->filled_x[i],
							p->filled_x[i + 1], p->filled_y[i],
							p->filled_y[i + 1], c.filled);
			v += p->filled_mix * filled;

			if (c.mean <= p->mean_x[0])
				i = p->mean_y[0];
			else if (c.mean <= p->mean_x[1])
				i = (u8)tisp_tmo_interplate(p->mean_x[0], p->mean_x[1],
						p->mean_y[0], p->mean_y[1], c.mean);
			else if (c.mean <= p->mean_x[2])
				i = (u8)tisp_tmo_interplate(p->mean_x[1], p->mean_x[2],
						p->mean_y[1], p->mean_y[2], c.mean);
			else
				i = p->mean_y[2];
			v += p->mean_mix * i;
			p->bin_width[cell] = (v + 8) >> 4;

			if (c.texture < p->texture_x[0])
				width = p->texture_y[0] >> 6;
			else if (c.texture >= p->texture_x[7])
				width = p->texture_y[7] >> 6;
			else
				for (i = 0; i < 7; i++)
					if (c.texture >= p->texture_x[i] &&
					    c.texture < p->texture_x[i + 1])
						width = (tisp_tmo_interplate(p->texture_x[i],
							p->texture_x[i + 1], p->texture_y[i],
							p->texture_y[i + 1], c.texture) + 32) / 64;
			p->cell_width[cell] = width;
		}
	}
}

static void tmo_copy_edges(u8 *map)
{
	int row;

	memcpy(map, map + TMO_COLS, TMO_COLS);
	memcpy(map + (TMO_ROWS - 1) * TMO_COLS, map + (TMO_ROWS - 2) * TMO_COLS, TMO_COLS);
	for (row = 0; row < TMO_ROWS; row++, map += TMO_COLS) {
		map[0] = map[1];
		map[TMO_COLS - 1] = map[TMO_COLS - 2];
	}
}

/* the weight of the cell at a distance, see tmo_cell_weight */
static u32 tmo_weight(const u8 *weight, int dy, int dx)
{
	static const u8 first[TMO_RADIUS_MAX + 1] = { 0, 4, 7, 9, 10 };

	dy = abs(dy);
	dx = abs(dx);

	return weight[first[min(dy, dx)] + max(dy, dx)];
}

/* a cell's histogram, smoothed over the cells around it; all sums are modulo 2^32 */
static void tmo_smooth_cells(u32 *count, u32 *luma, const u8 *weight, int cell, int radius,
			     int shift)
{
	int row = cell / TMO_COLS, col = cell % TMO_COLS;
	/* the widest one has the biggest sums */
	int extra = radius == TMO_RADIUS_MAX ? 2 : 0;
	const u32 *c, *s;
	int y, x, bin;
	u32 w;

	memset(count, 0, TMO_BINS * sizeof(*count));
	memset(luma, 0, TMO_BINS * sizeof(*luma));
	for (y = max(row - radius, 0); y <= min(row + radius, TMO_ROWS - 1); y++) {
		for (x = max(col - radius, 0); x <= min(col + radius, TMO_COLS - 1); x++) {
			w = tmo_weight(weight, y - row, x - col);
			c = tmo_grids->count[y * TMO_COLS + x];
			s = tmo_grids->sum[y * TMO_COLS + x];
			for (bin = 0; bin < TMO_BINS; bin++) {
				count[bin] += w * c[bin];
				luma[bin] += w * (((s[bin] << 9) +
						   c[bin] * bin * TMO_BIN_WIDTH) >> shift) >> extra;
			}
		}
	}
	for (bin = 0; bin < TMO_BINS; bin++) {
		count[bin] >>= 8;
		luma[bin] >>= 10 - extra;
	}
}

/* the brightness of a bin: the mean luma of it and the bins around it */
static u32 tmo_bin_luma(const u32 *count, const u32 *luma, const u8 *weight, int bin, int shift)
{
	u64 num = 0, den = 0;
	u32 pixels;
	int k, i;

	for (k = 0; k < TMO_BIN_TAPS; k++) {
		i = bin + k - TMO_BIN_TAPS / 2;
		if (i < 0 || i >= TMO_BINS)
			continue;
		num += weight[k] * luma[i] >> 1;
		den += weight[k] * count[i];
	}
	pixels = den >> (shift + 5);

	return ((u32)(num >> 2) / (pixels ? pixels : 1)) >> 1 & 0x7fff;
}

int tisp_tmo_fpga(int dev)
{
	static const u16 begin[TMO_BINS] = {	/* of the bins, 12 bits */
		0, 410, 819, 1229, 1638, 2048, 2457, 2867, 3276, 3686,
	};
	static const u8 none[TMO_BIN_TAPS];
	struct tmo_param *p = tmo_info[dev]->param;
	int shift = tmo_info[dev]->stat_shift;
	u32 count[TMO_BINS], luma[TMO_BINS];
	const u8 *cell_weight, *bin_weight;
	int cell, bin;
	u32 v;

	if (p->width_mode == TMO_WIDTH_MANUAL) {
		memset(p->cell_width, p->manual_cell_width, sizeof(p->cell_width));
		memset(p->bin_width, p->manual_bin_width, sizeof(p->bin_width));
	} else if (p->width_mode == TMO_WIDTH_AUTO) {
		tmo_get_widths(p, shift);
		tmo_copy_edges(p->cell_width);
		tmo_copy_edges(p->bin_width);
	}

	for (cell = 0; cell < TMO_CELLS; cell++) {
		/* the parameters can hold more than the tables have */
		cell_weight = tmo_cell_weight[min_t(int, p->cell_width[cell],
						    ARRAY_SIZE(tmo_cell_weight) - 1)];
		bin_weight = p->bin_width[cell] < ARRAY_SIZE(tmo_bin_weight) ?
			tmo_bin_weight[p->bin_width[cell]] : none;
		tmo_smooth_cells(count, luma, cell_weight, cell,
				 min_t(int, p->radius, TMO_RADIUS_MAX), shift);

		for (bin = 0; bin < TMO_BINS; bin++) {
			v = tmo_bin_luma(count, luma, bin_weight, bin, shift);
			if (p->rising == 1)
				v = max_t(u32, v, begin[bin]);
			v = min_t(u32, v, TMO_LUMA_MAX);
			if (!tmo_first_frame)
				v = (tmo_grids->last[bin][cell] * 15 + v) >> 4;
			tmo_grids->out[bin][cell] = v;
		}
	}
	memcpy(tmo_grids->last, tmo_grids->out, sizeof(tmo_grids->last));

	return 0;
}

/* ---- registers ---- */

static void tmo_write2(u32 reg, const u16 *v, u32 mask)
{
	system_reg_write(reg, (v[1] & mask) << 16 | (v[0] & mask));
}

/* pairs of values into num registers in a row */
static void tmo_write_pairs(u32 reg, const u16 *v, int num, u32 mask)
{
	int i;

	for (i = 0; i < num; i++)
		tmo_write2(reg + i * 4, v + i * 2, mask);
}

/* up to four bytes */
static void tmo_write_bytes(u32 reg, const u8 *v, int num, u32 mask)
{
	u32 value = 0;
	int i;

	for (i = 0; i < num; i++)
		value |= (v[i] & mask) << i * 8;
	system_reg_write(reg, value);
}

/* a memory with an odd number of points: the last one is written twice */
static void tmo_write_ram(u32 ram, const u16 *v, int num, u32 mask)
{
	const u16 last[2] = { v[num - 1], v[num - 1] };
	int i;

	system_reg_write(ram, RAM_WRITE);
	for (i = 0; i < num - 1; i += 2)
		tmo_write2(ram + 4, v + i, mask);
	tmo_write2(ram + 4, last, mask);
	system_reg_write(ram, RAM_DONE);
}

/* the points and the curve, and the grid: into the half that is not in use */
int tisp_tmo_ram_reg_refresh(int dev)
{
	const struct tmo_hard *h = &tmo_info[dev]->hard;
	const u32 (*out)[TMO_CELLS] = (const void *)tmo_grids->out;
	int cell, bin;

	tmo_write_ram(TMO_RAM_POINTS, h->points, TMO_POINT_NUM, 0xfff);
	tmo_write_ram(TMO_RAM_CURVE, h->curve, TMO_CURVE_NUM, 0x1fff);

	/* five values of 12 bits in two words */
	system_reg_write(TMO_RAM_GRID, RAM_WRITE);
	for (cell = 0; cell < TMO_CELLS; cell++) {
		for (bin = 0; bin < TMO_BINS; bin += 5) {
			system_reg_write(TMO_RAM_GRID + 4, (out[bin][cell] & 0xfff) |
					 (out[bin + 1][cell] & 0xfff) << 12 |
					 out[bin + 2][cell] << 24);
			system_reg_write(TMO_RAM_GRID + 4, (out[bin + 2][cell] >> 8 & 0xf) |
					 (out[bin + 3][cell] & 0xfff) << 4 |
					 (out[bin + 4][cell] & 0xfff) << 16);
		}
	}
	system_reg_write(TMO_RAM_GRID, RAM_DONE);

	system_reg_write(TMO_RAM_SELECT, ~system_reg_read(TMO_RAM_SELECT));
	system_reg_write(TMO_RAM_UPDATE, 1);
	system_reg_write(TMO_GRID_START, 1);

	return 0;
}

/* neutral values until there is a frame */
int tisp_tmo_params_fristframe_reg_refresh(int dev)
{
	static const u16 begin[] = {
		0, 255, 511, 767, 1023, 1535, 2047, 2559, 3071, 3583,
	};
	u16 points[TMO_POINT_NUM];
	int i;

	for (i = 0; i < TMO_POINT_NUM; i++)
		points[i] = i < ARRAY_SIZE(begin) ? begin[i] : TMO_LUMA_MAX;
	tmo_write_ram(TMO_RAM_POINTS, points, TMO_POINT_NUM, 0xfff);
	system_reg_write(TMO_FRAME_WEIGHT, 0x40404040);
	system_reg_write(TMO_FRAME_WEIGHT2, 0x00404040);

	return 0;
}

int tisp_tmo_default_reg_refresh(int dev)
{
	const struct tmo_hard *h = &tmo_info[dev]->hard;
	const u16 *v;
	int i;

	tmo_write_pairs(TMO_REG(0x40), h->reg40, 6, 0xfff);
	tmo_write_pairs(TMO_REG(0x58), h->reg58, 3, 0x3ff);
	for (i = 0; i < 3; i++)
		system_reg_write(TMO_REG(0x64 + i * 4), (h->reg64[i * 2 + 1] & 0x7f) << 16 |
				 (h->reg64[i * 2] & 0x7f));
	tmo_write_pairs(TMO_REG(0x70), h->reg70, 3, 0x3ff);
	system_reg_write(TMO_REG(0x7c), h->reg7c & 7);
	system_reg_write(TMO_REG(0x80), (h->cell_recip & 0xfff) << 16 |
			 (h->cell_cols & 0xff) << 8 | (h->cell_rows & 0xff));
	system_reg_write(TMO_REG(0x84), h->cell_shift & 0x1f);
	tmo_write_bytes(TMO_REG(0x90), h->reg90, 4, 0x7f);
	system_reg_write(TMO_REG(0x94), h->reg90[4] | h->reg90[5] << 8 |
			 (h->reg90[6] & 0x7f) << 16 | (h->reg90[7] & 0x7f) << 24);
	tmo_write_pairs(TMO_REG(0x98), h->reg98, 2, 0x3ff);
	tmo_write_pairs(TMO_REG(0xa0), h->rega0, 2, 0x1ff);
	v = h->rega8;
	system_reg_write(TMO_REG(0xa8), (v[0] & 0x7f) | (v[2] & 0x3f) << 8 |
			 (v[3] & 0x7f) << 16 | (v[5] & 0x3f) << 24);
	system_reg_write(TMO_REG(0xac), (v[4] & 0x3ff) << 16 | (v[1] & 0x3ff));
	system_reg_write(TMO_REG(0xb0), v[6] & 0x3ff);
	system_reg_write(TMO_REG(0xb4), (h->regb4[0] & 0x7f) | (h->regb4[1] & 0x7f) << 8 |
			 h->regb4[2] << 16 | (u32)h->regb4[3] << 24);
	system_reg_write(TMO_REG(0xb8), h->regb4[4] | h->regb4[5] << 8);
	tmo_write2(TMO_REG(0xc0), h->regc0, 0x1fff);
	tmo_write2(TMO_REG(0xc4), h->regc0 + 2, 0x3ff);
	tmo_write2(TMO_REG(0xc8), h->regc0 + 4, 0xfff);
	system_reg_write(TMO_REG(0xcc), h->regc0[6]);
	tmo_write_pairs(TMO_REG(0xd0), h->regd0, 2, 0x1fff);
	tmo_write_pairs(TMO_REG(0xd8), h->regd8, 2, 0xfff);
	tmo_write_bytes(TMO_FRAME_WEIGHT, h->frame_weight, 4, 0x7f);
	tmo_write_bytes(TMO_FRAME_WEIGHT2, h->frame_weight + 4, 3, 0x7f);
	tmo_write2(TMO_REG(0xe8), h->rege8, 0x1fff);
	system_reg_write(TMO_REG(0xec), h->rege8[2] & 0x1fff);
	system_reg_write(TMO_REG(0xf0), (h->regf0[1] & 3) << 8 | (h->regf0[0] & 1));
	tmo_write_pairs(TMO_REG(0xf4), h->regf4, 4, 0x1fff);
	tmo_write_pairs(TMO_REG(0x104), h->reg104, 4, 0x1fff);
	tmo_write_bytes(TMO_REG(0x114), h->reg114, 4, 0xf);
	tmo_write_bytes(TMO_REG(0x118), h->reg114 + 4, 3, 0xf);

	return 0;
}

int tisp_tmo_pm_get_regsize(int dev, u32 *num)
{
	*num += (TMO_PM_END - TMO_BASE + TMO_LAST + 4 - TMO_PM_FIRST2) / 4;

	return 0;
}

int tisp_tmo_pm_suspend(int dev, u32 **buf)
{
	u32 reg;

	for (reg = TMO_BASE; reg <= TMO_LAST; reg += 4) {
		if (reg == TMO_PM_END)
			reg = TMO_PM_FIRST2;
		*(*buf)++ = reg;
		*(*buf)++ = system_reg_read(reg);
	}

	return 0;
}

int tisp_tmo_pm_resume(int dev)
{
	if (!tmo_info[dev])
		return 0;
	tisp_tmo_ram_reg_refresh(dev);
	system_reg_write(TMO_RAM_SELECT, 1);
	system_reg_write(TMO_RAM_UPDATE, 1);

	return 0;
}

/* ---- the module ---- */

/* the statistics of a picture are there */
int tisp_tmo_process(int dev)
{
	struct tmo_info *info = tmo_info[dev];

	if (!info)
		return 0;
	tisp_tmo_fpga(dev);
	memcpy(info->hard.curve, info->curve, sizeof(info->hard.curve));
	tisp_tmo_ram_reg_refresh(dev);
	if (!tmo_first_frame) {
		tmo_write_bytes(TMO_FRAME_WEIGHT, info->param->frame_weight, 4, 0x7f);
		tmo_write_bytes(TMO_FRAME_WEIGHT2, info->param->frame_weight + 4, 3, 0x7f);
	}
	tmo_first_frame = false;

	return 0;
}

/* from the hardware: the cells row by row, for each bin the sum and the count */
int tisp_tmo_get_data(int dev, const u16 *buf)
{
	int cell, bin;

	for (cell = 0; cell < TMO_CELLS; cell++) {
		for (bin = 0; bin < TMO_BINS; bin++) {
			tmo_grids->sum[cell][bin] = *buf++;
			tmo_grids->count[cell][bin] = *buf++;
		}
	}

	return 0;
}

int tisp_tmo_interrupt_static(int dev)
{
	u32 index = system_reg_read(TMO_STAT_INDEX);
	struct tisp_event ev;
	void *buf;

	if (tmo_info[dev] && index < TMO_STAT_BUFS) {
		buf = tmo_info[dev]->vaddr + index * TMO_STAT_BUF_SIZE;
		private_dma_cache_sync(NULL, buf, TMO_STAT_BUF_SIZE, 0);
		tisp_tmo_get_data(dev, buf);
	}
	/* always the first device's thread */
	ev.id = TMO_EVENT;
	tisp_event_push(TISP_MAIN, &ev);

	return 1;
}

/* everything again, after a change of the parameters */
static int tmo_refresh(int dev)
{
	if (!tmo_info[dev])
		return 0;
	tisp_tmo_params_hard_refresh(dev);
	tisp_tmo_gain_interp(dev);
	tisp_tmo_ev_interp(dev);
	tisp_tmo_ram_reg_refresh(dev);
	tisp_tmo_default_reg_refresh(dev);

	return 0;
}

int tisp_tmo_wdr_en(int dev)
{
	return tmo_refresh(dev);
}

/* another tuning set is in use: day or night */
int tisp_tmo_dn_params_refresh(int dev)
{
	return tmo_refresh(dev);
}

int tisp_tmo_init(int dev, const u32 *size)
{
	struct tisp_pm_cb *pm = &tpm_cb[TISP_PM_TMO];
	struct tmo_info *info;
	struct tmo_param *p;
	u32 paddr;
	int i;

	BUILD_BUG_ON(sizeof(struct tmo_param) != TISP_TMO_PARAM_SIZE);
	BUILD_BUG_ON(offsetof(struct tmo_param, curve_first) != 0x1356);
	BUILD_BUG_ON(offsetof(struct tmo_param, reg64) != 0x16ba);
	BUILD_BUG_ON(offsetof(struct tmo_param, radius) != 0x1742);

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	memset(info, 0, sizeof(*info));
	info->vaddr = private_kmalloc(TMO_STAT_BUFS * TMO_STAT_BUF_SIZE, GFP_KERNEL);
	if (!info->vaddr) {
		private_kfree(info);
		return -ENOMEM;
	}
	if (!tmo_grids)
		tmo_grids = private_vmalloc(sizeof(*tmo_grids));
	if (!tmo_grids) {
		private_kfree(info->vaddr);
		private_kfree(info);
		return -ENOMEM;
	}
	memset(tmo_grids, 0, sizeof(*tmo_grids));

	paddr = virt_to_phys(info->vaddr);
	for (i = 0; i < TMO_STAT_BUFS; i++)
		system_reg_write(TMO_STAT_BUF(i), paddr + i * TMO_STAT_BUF_SIZE);
	system_reg_write(TMO_STAT_ENABLE, 1);

	p = (struct tmo_param *)tparamsP[dev]->tmo;
	info->param = p;
	tmo_info[dev] = info;
	tisp_tmo_size_update(dev, size);
	info->hard.cell_rows = p->cell_rows;
	info->hard.cell_cols = p->cell_cols;
	info->hard.cell_recip = p->cell_recip;
	info->hard.cell_shift = p->cell_shift;
	tmo_refresh(dev);
	tisp_tmo_params_fristframe_reg_refresh(dev);

	system_irq_func_set(dev, TMO_IRQ + dev * TISP_SEC_IRQ, tisp_tmo_interrupt_static);
	tisp_event_set_cb(dev, TMO_EVENT, tisp_tmo_process);
	system_reg_write(TMO_VERSION, TMO_VERSION_DATE);

	pm->get_regsize = tisp_tmo_pm_get_regsize;
	pm->suspend = tisp_tmo_pm_suspend;
	pm->resume = tisp_tmo_pm_resume;

	return 0;
}

int tisp_tmo_deinit(int dev)
{
	struct tmo_info *info = tmo_info[dev];
	int i;

	if (info) {
		tmo_info[dev] = NULL;
		private_kfree(info->vaddr);
		private_kfree(info);
	}
	/* the other device may still need the grids */
	for (i = 0; i < TISP_PIPE_NUM && !tmo_info[i]; i++)
		;
	if (i == TISP_PIPE_NUM && tmo_grids) {
		private_vfree(tmo_grids);
		tmo_grids = NULL;
	}
	memset(&tpm_cb[TISP_PM_TMO], 0, sizeof(tpm_cb[TISP_PM_TMO]));

	return 0;
}

int tisp_tmo_param_array_get(int dev, void *buf, u32 *size)
{
	const struct tmo_info *info = tmo_info[dev];

	if (!info)
		return -EINVAL;
	memcpy(buf, info->param, sizeof(*info->param));
	memcpy(buf + sizeof(*info->param), info->curve, sizeof(info->curve));
	*size = sizeof(*info->param) + sizeof(info->curve);

	return 0;
}

int tisp_tmo_param_array_set(int dev, const void *buf)
{
	if (!tmo_info[dev])
		return -EINVAL;
	memcpy(tmo_info[dev]->param, buf, sizeof(struct tmo_param));

	return tmo_refresh(dev);
}
