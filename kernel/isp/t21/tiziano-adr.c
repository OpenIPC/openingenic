/*
 * ADR, adaptive dynamic range: local tone mapping. The hardware measures a
 * histogram of the picture and a grid of 5 x 4 blocks, for each the sum of the
 * luma and a histogram of five classes. For every frame the driver derives one
 * tone curve for each block, and two curves for the whole picture.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/dma-mapping.h>
#include <linux/kernel.h>
#include <linux/string.h>

#include "include/tx-isp-debug.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"
#include "tiziano-tone.h"

/* registers */
#define ADR_BLOCK_Y		0x0a10	/* the borders between the blocks */
#define ADR_BLOCK_X		0x0a1c
#define ADR_CENTRE_W_DIS	0x0a28
#define ADR_MAP_X		0x0a68	/* the points of the blocks' curves: levels, ... */
#define ADR_MAP_Y(i)		(0x0a80 + (i) * 24)	/* ... values ... */
#define ADR_MAP_POW		0x0d00	/* ... and the logarithms of the distances */
#define ADR_WEIGHT_20		0x0c60
#define ADR_WEIGHT_02		0x0c80
#define ADR_WEIGHT_12		0x0ca0
#define ADR_WEIGHT_22		0x0cc0
#define ADR_WEIGHT_21		0x0ce0
#define ADR_CTC_X		0x0d10
#define ADR_CONTRAST_W_DIS	0x0d20
#define ADR_CTC_MUX		0x0da0
#define ADR_CT_PAR0		0x0da8
#define ADR_MIN_X		0x0db0
#define ADR_MIN_Y		0x0dc8
#define ADR_MIN_POW		0x0de0
#define ADR_COC_X		0x0df0
#define ADR_CT_PAR1		0x0e08
#define ADR_CT_PAR2		0x0e10
#define ADR_COC_POW		0x0e14
#define ADR_HIST_DIFF		0x0e20
#define ADR_STAT_ADDR		0x0e3c

#define ADR_IRQ			20
#define ADR_STAT_SIZE		0x1000		/* one of the four statistics buffers */

#define ADR_ROWS		4
#define ADR_COLS		5
#define ADR_MAPS		(ADR_ROWS * ADR_COLS)
#define ADR_CLASSES		5		/* of a block's histogram */
#define ADR_MAP_POINTS		11		/* points of a curve in the registers */
#define ADR_CTC_POINTS		4
#define ADR_BASE_POINTS		9		/* and of one here: 0 to 4 and 8 count */
#define ADR_GAMMA_POINTS	129
#define ADR_HIST_BINS		512
#define ADR_BIN_SIZE		8		/* levels in a bin */
#define ADR_LEVEL_MAX		4095
#define ADR_STRENGTHS		8
#define ADR_EV_POINTS		9

/* adr_light_end */
enum {
	LE_SLOPE,			/* 11 limits of the curves' slope */
	LE_GAMMA0 = 23,			/* these two: see tiziano_adr_params_refresh() */
	LE_GAMMA1,
	LE_SLOPE_LIMIT,			/* 1: use LE_SLOPE */
	LE_GAIN = 28,			/* strength for the darkest blocks, 100 = 1 */
	LE_NUM
};

/* adr_block_light */
enum {
	BL_CENTRE_MODE,			/* 1: mean, 2: mean + offset, 3: mean - offset */
	BL_CENTRE_OFFSET,
	BL_CENTRE,			/* for another mode */
	BL_LOW,				/* how fast the strength changes below the centre */
	BL_HIGH,			/* and above */
	BL_MIN_STRENGTH = 6,		/* percent */
	BL_CTC_STRENGTH,
	BL_WIDTH,
	BL_HEIGHT,
	BL_STEP,			/* least height of the curves' first four parts */
	BL_CONTRAST = 14,		/* 0: no contrast weights, 1: from the picture */
	BL_NUM
};

/* adr_map_mode */
enum {
	MM_MODE,			/* 1: by the block's histogram, 2: for dark blocks */
	MM_SHARE,			/* mode 1: share of a class that counts in full */
	MM_SHARE_WIDTH,
	MM_CENTRE,			/* mode 1: the first point's height by the mean */
	MM_LOW,
	MM_HIGH,
	MM_HEIGHT,
	MM_DARK,			/* mode 2: the mean below which a block is dark */
	MM_DARK_WIDTH,
	MM_DARK_HEIGHT = 10,
	MM_NUM
};

/* Everything Tiziano_adr_fpga() reads and writes, passed by value. */
struct tiziano_adr_fpga {
	s32 *ctc_x;
	s32 *ctc_mux;
	const s32 *min_x;
	s32 *min_y;
	const s32 *map_x;
	s32 *map_y;
	s32 *contrast;
	const s32 *hist;
	const s32 *block_y;
	const s32 *block_hist;
	const s32 *base;		/* a tone curve at nine levels */
	const s32 *gamma_x;
	const s32 *gamma_y;
	const s32 *map_mode;
	const s32 *light_end;
	const s32 *block_light;
};

/* ---- tuning ---- */

u32 param_adr_ct_par_array[8];
u32 param_adr_weight_20_lut_array[32];
u32 param_adr_weight_02_lut_array[32];
u32 param_adr_weight_12_lut_array[32];
u32 param_adr_weight_22_lut_array[32];
u32 param_adr_weight_21_lut_array[32];
u32 param_adr_ctc_kneepoint_array[8];
u32 param_adr_min_kneepoint_array[23];
u32 param_adr_map_kneepoint_array[23];
u32 param_adr_coc_kneepoint_array[21];
u32 param_adr_centre_w_dis_array[31];
u32 param_adr_contrast_w_dis_array[32];
u32 param_adr_stat_block_hist_diff_array[4];
u32 adr_tm_base_lut[ADR_BASE_POINTS] = {
	0, 203, 394, 645, 1018, 1557, 2267, 3136, 4095,
};
u32 adr_gam_x[ADR_GAMMA_POINTS] = {
	0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 480, 512,
	544, 576, 608, 640, 672, 704, 736, 768, 800, 832, 864, 896, 928, 960, 992, 1024,
	1056, 1088, 1120, 1152, 1184, 1216, 1248, 1280, 1312, 1344, 1376, 1408, 1440,
	1472, 1504, 1536, 1568, 1600, 1632, 1664, 1696, 1728, 1760, 1792, 1824, 1856,
	1888, 1920, 1952, 1984, 2016, 2048, 2080, 2112, 2144, 2176, 2208, 2240, 2272,
	2304, 2336, 2368, 2400, 2432, 2464, 2496, 2528, 2560, 2592, 2624, 2656, 2688,
	2720, 2752, 2784, 2816, 2848, 2880, 2912, 2944, 2976, 3008, 3040, 3072, 3104,
	3136, 3168, 3200, 3232, 3264, 3296, 3328, 3360, 3392, 3424, 3456, 3488, 3520,
	3552, 3584, 3616, 3648, 3680, 3712, 3744, 3776, 3808, 3840, 3872, 3904, 3936,
	3968, 4000, 4032, 4064, 4095,
};
u32 adr_gam_y[ADR_GAMMA_POINTS] = {
	0, 59, 133, 218, 304, 392, 480, 570, 660, 748, 837, 921, 1001, 1076, 1146, 1215,
	1280, 1344, 1406, 1468, 1528, 1584, 1638, 1688, 1737, 1782, 1824, 1866, 1907,
	1945, 1983, 2020, 2055, 2090, 2124, 2159, 2191, 2224, 2256, 2287, 2317, 2348,
	2378, 2407, 2435, 2463, 2490, 2517, 2543, 2569, 2594, 2619, 2645, 2668, 2693,
	2716, 2741, 2765, 2789, 2812, 2835, 2858, 2881, 2903, 2924, 2947, 2968, 2990,
	3012, 3033, 3054, 3075, 3096, 3116, 3136, 3156, 3176, 3196, 3215, 3235, 3254,
	3273, 3292, 3311, 3329, 3348, 3367, 3386, 3403, 3422, 3440, 3458, 3476, 3494,
	3513, 3530, 3548, 3566, 3584, 3601, 3619, 3637, 3654, 3672, 3690, 3707, 3724,
	3742, 3759, 3777, 3794, 3811, 3827, 3844, 3862, 3879, 3895, 3912, 3929, 3945,
	3962, 3979, 3995, 4012, 4028, 4045, 4061, 4078, 4095,
};
u32 adr_light_end[LE_NUM] = {
	0, 0, 0, 930, 45, 0, 40, 1000, 200, 40, 100, 20, 25, 1000, 1800, 30, 120, 40, 60,
	110, 160, 670, 600, 442, 100, 70, 0, 0, 5500,
};
u32 adr_block_light[BL_NUM] = {
	30, 30, 500, 200, 260, 100, 30, 25, 1920, 1080, 253, 190, 230, 373, 1,
};
u32 adr_map_mode[MM_NUM] = {
	0, 10000, 10000, 300, 200, 300, 64, 200, 200, 200, 64,
};
/* over the exposure: LE_GAIN, BL_STEP and BL_HIGH */
u32 adr_ev_list[ADR_EV_POINTS];
u32 adr_ligb_list[ADR_EV_POINTS];
u32 adr_mapb1_list[ADR_EV_POINTS];
u32 adr_mapb2_list[ADR_EV_POINTS];
u32 adr_mapb3_list[ADR_EV_POINTS];
u32 adr_mapb4_list[ADR_EV_POINTS];
u32 adr_blp2_list[ADR_EV_POINTS];

/* ---- the curves: here and in the registers ---- */

u32 ctc_kneepoint_x[ADR_CTC_POINTS] = {
	154, 339, 589, 958,
};
u32 ctc_kneepoint_mux[ADR_CTC_POINTS] = {
	6809, 5668, 4194, 2842,
};
u32 min_kneepoint_x[ADR_MAP_POINTS] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048,
};
u32 min_kneepoint_y[ADR_MAP_POINTS] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048,
};
u32 map_kneepoint_x[ADR_MAP_POINTS] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048,
};
#define IDENTITY	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048
u32 map_kneepoint_y[ADR_MAPS * ADR_MAP_POINTS] = {
	IDENTITY, IDENTITY, IDENTITY, IDENTITY, IDENTITY,
	IDENTITY, IDENTITY, IDENTITY, IDENTITY, IDENTITY,
	IDENTITY, IDENTITY, IDENTITY, IDENTITY, IDENTITY,
	IDENTITY, IDENTITY, IDENTITY, IDENTITY, IDENTITY,
};
#undef IDENTITY
u32 contrast_w_distance[32] = {
	336987, 247968, 206577, 179313, 158950, 142690, 129154, 117558, 107417, 98404,
	90295, 82923, 76167, 69931, 64141, 58737, 53671, 48903, 44401, 40135, 36083,
	32224, 28540, 25016, 21640, 18398, 15281, 12280, 9386, 6591, 3890, 1276,
};
u32 histSub_4096[ADR_BASE_POINTS] = {
	0, 512, 1024, 1536, 2048, 2560, 3072, 3584, 4095,
};
u32 histSub_4096_out[ADR_BASE_POINTS];
u32 histSub_4096_diff[8] = {
	197, 200, 277, 404, 558, 687, 818, 954,
};
/* defaults that nothing uses: the tuning file has its own */
u32 adr_para[12] = {
	4, 5, 270, 384, 26, 38, 13, 0, 1023, 2047, 1023, 1432,
};
u32 adr_block_coord_n[6] = {
	0, 384, 768, 1152, 1536, 1920,
};
u32 adr_block_coord_m[5] = {
	0, 270, 540, 810, 1080,
};
u32 adr_stat_block_hist_diff[4] = {
	157, 350, 608, 1017,
};
u32 centre_w_distance[31] = {
	7123, 5227, 4345, 3764, 3331, 2984, 2696, 2449, 2233, 2041, 1868, 1711, 1567,
	1435, 1311, 1196, 1088, 987, 891, 800, 714, 632, 553, 478, 406, 337, 271, 207,
	145, 86, 28,
};
u32 min_kneepoint_pow[12] = {
	5, 5, 6, 6, 6, 7, 7, 8, 8, 9, 9, 11,
};
u32 map_kneepoint_pow[12] = {
	5, 5, 6, 6, 6, 7, 7, 8, 8, 9, 9, 11,
};
u32 coc_kneepoint_x[11] = {
	0, 32, 64, 96, 128, 160, 192, 224, 256, 512, 5120,
};
u32 coc_kneepoint_pow[10] = {
	5, 5, 5, 5, 5, 5, 5, 5, 8, 8,
};
u32 adr_hist[ADR_HIST_BINS];
u32 adr_block_y[ADR_MAPS];
u32 adr_block_hist[ADR_MAPS * ADR_CLASSES];

static u32 adr_ratio = 128;
static u32 width_def = 1920;
static u32 height_def = 1080;
static u32 ev_changed;
static u32 ev_now;

struct tiziano_adr_fpga TizianoAdrFpgaStructMe;

static const struct tiz_param adr_param[] = {
	TIZ_PARAM(param_adr_ct_par_array),
	TIZ_PARAM(param_adr_weight_20_lut_array),
	TIZ_PARAM(param_adr_weight_02_lut_array),
	TIZ_PARAM(param_adr_weight_12_lut_array),
	TIZ_PARAM(param_adr_weight_22_lut_array),
	TIZ_PARAM(param_adr_weight_21_lut_array),
	TIZ_PARAM(param_adr_ctc_kneepoint_array),
	TIZ_PARAM(param_adr_min_kneepoint_array),
	TIZ_PARAM(param_adr_map_kneepoint_array),
	TIZ_PARAM(param_adr_coc_kneepoint_array),
	TIZ_PARAM(param_adr_centre_w_dis_array),
	TIZ_PARAM(param_adr_contrast_w_dis_array),
	TIZ_PARAM(param_adr_stat_block_hist_diff_array),
	TIZ_PARAM(adr_tm_base_lut),
	TIZ_PARAM(adr_gam_x),
	TIZ_PARAM(adr_gam_y),
	TIZ_PARAM(adr_light_end),
	TIZ_PARAM(adr_block_light),
	TIZ_PARAM(adr_map_mode),
	TIZ_PARAM(adr_ev_list),
	TIZ_PARAM(adr_ligb_list),
	TIZ_PARAM(adr_mapb1_list),
	TIZ_PARAM(adr_mapb2_list),
	TIZ_PARAM(adr_mapb3_list),
	TIZ_PARAM(adr_mapb4_list),
	TIZ_PARAM_APPLY(adr_blp2_list),
};

static const struct tiz_module adr_module = {
	.name = "Adr",
	.first_id = TISP_ID_adr_ct_par_array,
	.offset = offsetof(struct tisp_tparams, cur.adr_ct_par_array),
	.param = adr_param,
	.param_num = ARRAY_SIZE(adr_param),
};

int tisp_adr_ev_update(u64 ev)
{
	ev_changed = 1;
	ev_now = ev >> 10;
	return 0;
}

/* ---- registers ---- */

/* n values of 16 bits, two in a register */
static void adr_write_pairs(u32 reg, const u32 *v, int n)
{
	int i;

	for (i = 0; i < n; i += 2)
		system_reg_write(reg + i * 2, i + 1 < n ? v[i + 1] << 16 | v[i] : v[i]);
}

/* n values of 8 bits, four in a register */
static void adr_write_quads(u32 reg, const u32 *v, int n)
{
	int i;

	for (i = 0; i < n; i += 4)
		system_reg_write(reg + i, v[i + 3] << 24 | v[i + 2] << 16 | v[i + 1] << 8 | v[i]);
}

/* The curves, and what goes with them. */
static void adr_write_curves(const u32 *ctc_x, const u32 *ctc_mux, const u32 *contrast)
{
	int i;

	for (i = 0; i < ADR_MAPS; i++)
		adr_write_pairs(ADR_MAP_Y(i), &map_kneepoint_y[i * ADR_MAP_POINTS], ADR_MAP_POINTS);
	adr_write_pairs(ADR_MIN_Y, min_kneepoint_y, ADR_MAP_POINTS);

	adr_write_pairs(ADR_CTC_X, ctc_x + 1, 3);
	system_reg_write(ADR_CTC_MUX, ctc_mux[2]);
	system_reg_write(ADR_CTC_MUX + 4, ctc_mux[3]);
	for (i = 0; i < 32; i++)
		system_reg_write(ADR_CONTRAST_W_DIS + i * 4, contrast[i]);
	system_reg_write(ADR_CT_PAR0, param_adr_ct_par_array[2] << 16 |
			 param_adr_ct_par_array[1] << 8 | param_adr_ct_par_array[0]);
}

/* Eleven levels and the base-2 logarithms of their distances. */
static void adr_write_kneepoints(u32 reg_x, u32 reg_pow, const u32 *v)
{
	adr_write_pairs(reg_x, v, ADR_MAP_POINTS);
	adr_write_quads(reg_pow, v + ADR_MAP_POINTS, 12);
}

int tiziano_adr_params_init(void)
{
	const u32 *coc = param_adr_coc_kneepoint_array;
	const u32 *ct = param_adr_ct_par_array;

	adr_write_pairs(ADR_CENTRE_W_DIS, param_adr_centre_w_dis_array, 31);
	adr_write_kneepoints(ADR_MAP_X, ADR_MAP_POW, param_adr_map_kneepoint_array);

	adr_write_quads(ADR_WEIGHT_20, param_adr_weight_20_lut_array, 32);
	adr_write_quads(ADR_WEIGHT_02, param_adr_weight_02_lut_array, 32);
	adr_write_quads(ADR_WEIGHT_12, param_adr_weight_12_lut_array, 32);
	adr_write_quads(ADR_WEIGHT_22, param_adr_weight_22_lut_array, 32);
	adr_write_quads(ADR_WEIGHT_21, param_adr_weight_21_lut_array, 32);
	adr_write_kneepoints(ADR_MIN_X, ADR_MIN_POW, param_adr_min_kneepoint_array);

	adr_write_pairs(ADR_COC_X, coc, ADR_MAP_POINTS);
	adr_write_quads(ADR_COC_POW, coc + ADR_MAP_POINTS, 8);
	system_reg_write(ADR_COC_POW + 8, coc[20] << 8 | coc[19]);
	adr_write_pairs(ADR_CT_PAR1, ct + 4, 4);
	system_reg_write(ADR_CT_PAR2, ct[3]);
	adr_write_pairs(ADR_HIST_DIFF, param_adr_stat_block_hist_diff_array, 4);
	return 0;
}

/* ---- statistics ---- */

/*
 * A buffer: a head of two words; for each block, row by row, the sum of the
 * luma (24 bits) and five counts of 8 bits; then the picture's histogram,
 * twelve bits a count, five counts in two words.
 */
void tiziano_adr_get_data(const u32 *buf)
{
	const u32 *p = buf + 2;
	int row, col, i;

	for (row = 0; row < ADR_ROWS; row++) {
		for (col = 0; col < ADR_COLS; col++, p += 2) {
			u32 *hist;

			i = col * ADR_ROWS + row;
			hist = &adr_block_hist[i * ADR_CLASSES];
			adr_block_y[i] = p[0] & 0xffffff;
			hist[4] = p[0] >> 24;
			hist[3] = p[1] & 0xff;
			hist[2] = p[1] >> 8 & 0xff;
			hist[1] = p[1] >> 16 & 0xff;
			hist[0] = p[1] >> 24;
		}
	}

	for (i = 0; i < ADR_HIST_BINS - 2; i += 5, p += 2) {
		adr_hist[i] = p[1] >> 16 & 0xfff;
		adr_hist[i + 1] = p[1] >> 4 & 0xfff;
		adr_hist[i + 2] = (p[1] & 0xf) << 8 | p[0] >> 24;
		adr_hist[i + 3] = p[0] >> 12 & 0xfff;
		adr_hist[i + 4] = p[0] & 0xfff;
	}
	/* the last two counts */
	adr_hist[i] = p[1] >> 16 & 0xfff;
	adr_hist[i + 1] = p[1] >> 4 & 0xfff;
}

int tiziano_adr_interrupt_static(void)
{
	struct tisp_event event = { .id = TISP_EVENT_ADR };
	u32 addr = system_reg_read(ADR_STAT_ADDR);
	int i;

	for (i = 0; i < 4; i++) {
		if (addr == tispinfo.adr.paddr + i * ADR_STAT_SIZE) {
			void *buf = tispinfo.adr.vaddr + i * ADR_STAT_SIZE;

			dma_cache_sync(NULL, buf, ADR_STAT_SIZE, DMA_BIDIRECTIONAL);
			tiziano_adr_get_data(buf);
		}
	}
	tisp_event_push(&event);
	return 1;
}

/* ---- the algorithm: curves from the histogram ---- */

#define ADR_POINT	10			/* fraction bits of most of the maths */
#define ADR_ONE		(1 << ADR_POINT)
#define ADR_ROUND(x)	((s32)((x) + ADR_ONE / 2) >> ADR_POINT)

/* a * b / c, with ADR_POINT fraction bits in between */
static u32 adr_part(u32 a, u32 b, u32 c)
{
	return fix_point_mult2_32(ADR_POINT, fix_point_div_32(ADR_POINT, a << ADR_POINT, c << ADR_POINT),
				  b << ADR_POINT);
}

/*
 * Subtract from y1, the value at x1, the part of the rise dy over dx that lies
 * between x and x1.
 */
static s32 adr_before(s32 x, s32 x1, s32 dx, s32 y1, s32 dy)
{
	return y1 - ADR_ROUND(adr_part(dy, x1 - x, dx));
}

/* The line through (x0, y0) and (x1, y1) at x. */
static s32 adr_line(s32 x, s32 x0, s32 x1, s32 y0, s32 y1)
{
	s32 d = ADR_ROUND(adr_part(abs(y1 - y0), x - x0, x1 - x0));

	return y0 < y1 ? y0 + d : y0 - d;
}

/*
 * For a value below a gamma table's first entry the original interpolates from
 * what lies in memory before the table: that is this, for the two tables.
 */
static s32 adr_gamma_before(const s32 *table)
{
	return table == (s32 *)adr_gam_y ? adr_light_end[LE_GAIN] : adr_gam_y[ADR_GAMMA_POINTS - 1];
}

/* "to" where the rising table "from" reaches v, or "above" if it does not */
static s32 adr_gamma_lookup(const s32 *from, const s32 *to, s32 v, u32 point, u32 round, s32 above)
{
	s32 from0, to0;
	u32 d;
	int i;

	for (i = 0; i < ADR_GAMMA_POINTS; i++)
		if (v < from[i])
			break;
	if (i == ADR_GAMMA_POINTS)
		return above;

	from0 = i ? from[i - 1] : adr_gamma_before(from);
	to0 = i ? to[i - 1] : adr_gamma_before(to);
	d = fix_point_div_32(point, (to[i] - to0) << point, (from[i] - from0) << point);
	d = fix_point_mult2_32(point, d, (from[i] - v) << point);
	return to[i] - ((s32)(d + round) >> point);
}

/*
 * Move cur towards the gamma of the level that the share "target" of the pixels
 * does not exceed, by "strength" percent. This is the bin where the cumulative
 * histogram is nearest to target, or the mean of several.
 */
int subsection_map(int target, int cur, int strength, const s32 *gamma_x, const s32 *gamma_y,
		   const s32 *hist, int bin_size, u32 point, u32 gamma_point)
{
	s32 best = 10000, sum = 0, count = 0, level, y, v;
	u32 round = (1 << gamma_point) / 2;
	int i;

	for (i = 0; i < ADR_HIST_BINS; i++) {
		s32 d = abs(hist[i] - target);

		if (d < best) {
			best = d;
			sum = i;
			count = 1;
		} else if (d == best) {
			sum += i;
			count++;
		}
	}
	count = max(count, 1);
	level = fix_point_div_32(gamma_point, sum << gamma_point, count << gamma_point) + round;
	level = (level >> gamma_point) * bin_size - 1;

	y = adr_gamma_lookup(gamma_x, gamma_y, level, gamma_point, round,
			     gamma_y[ADR_GAMMA_POINTS - 1]);
	v = cur * 100 + (y - cur) * strength;
	return (s32)(fix_point_div_32(point, v << point, 100 << point) + (1 << point) / 2) >> point;
}

/* The share of the pixels up to a level. */
static s32 adr_share(const s32 *hist, s32 level, int bin_size, u32 point)
{
	u32 bin = (s32)(fix_point_div_32(point, level << point, bin_size << point) + 0x200) >> point;

	/*
	 * The top levels round to the bin after the last one, which the caller
	 * has. A level of -1, from a dark picture, was read from far beyond.
	 */
	return hist[level < 0 ? 0 : min_t(u32, bin, ADR_HIST_BINS)];
}

/*
 * A curve for one strength. Its middle point goes where half of the pixels are
 * darker, the others split the rest in halves. hist has one entry more than
 * there are bins, see adr_share().
 */
void subsection(s32 *out, int strength, const s32 *gamma_x, const s32 *gamma_y, const s32 *hist,
		int bin_size, u32 point, u32 gamma_point)
{
#define HALF(v)		((s32)(fix_point_div_32(point, (v) << point, 2 << point) + 0x200) >> point)
#define MAP(share, v)	subsection_map(share, HALF(v), strength, gamma_x, gamma_y, hist,	\
				       bin_size, point, gamma_point)
#define LEVEL(v, above)	adr_gamma_lookup(gamma_y, gamma_x, v, point, 0x200, above)
	s32 y1, y2, y3, y4, share2, share4;

	out[0] = 0;
	out[8] = ADR_LEVEL_MAX;

	y4 = MAP(5000, ADR_LEVEL_MAX);
	out[4] = LEVEL(y4, gamma_x[ADR_GAMMA_POINTS - 1]);

	share4 = adr_share(hist, out[4], bin_size, point);
	y2 = MAP(share4 / 2, y4);
	out[2] = LEVEL(y2, out[4]);

	share2 = adr_share(hist, out[2], bin_size, point);
	y1 = MAP(share2 / 2, y2);
	out[1] = LEVEL(y1, out[2]);

	y3 = MAP((share4 + share2) / 2, y4 + y2);
	out[3] = LEVEL(y3, out[1]);

	if (out[4] + 3 >= ADR_LEVEL_MAX)
		out[4] = ADR_LEVEL_MAX - 4;
	out[5] = out[4] + 1;
	out[6] = out[4] + 2;
	out[7] = out[4] + 3;
#undef HALF
#undef MAP
#undef LEVEL
}

static const s32 adr_strength[ADR_STRENGTHS] = { 0, 30, 40, 50, 60, 70, 80, 100 };

/*
 * The curve for this strength from those for adr_strength[]. Between two of
 * them only the points 1 to 4 are set, above 100 percent none.
 */
static void adr_pick_curve(s32 *out, s32 curve[ADR_STRENGTHS][ADR_BASE_POINTS], int strength)
{
	int i, k;

	for (i = 0; i < ADR_STRENGTHS; i++)
		if (strength <= adr_strength[i])
			break;
	if (i == ADR_STRENGTHS)
		return;

	if (i == 0 || strength == adr_strength[i]) {
		memcpy(out, curve[i], sizeof(curve[i]));
		return;
	}
	for (k = 1; k <= 4; k++)
		out[k] = adr_line(strength, adr_strength[i - 1], adr_strength[i],
				  curve[i - 1][k], curve[i][k]);
}

/* Make the points rise. */
static void adr_make_rising(s32 *v)
{
	int i;

	for (i = 1; i < ADR_BASE_POINTS; i++)
		if (v[i] <= v[i - 1])
			v[i] = v[i - 1] + 1;
}

/* A curve of six parts at x: from 0 to the points 0 to 4 and 8 of (px, py). */
static s32 adr_curve_at(s32 x, const s32 *px, const s32 *py)
{
	static const u8 point[] = { 0, 1, 2, 3, 4, 8 };
	int i;

	for (i = 0; i < ARRAY_SIZE(point); i++) {
		int p = point[i], q = i ? point[i - 1] : 0;

		if (x >= px[p])
			continue;
		if (i == 0)
			return adr_before(x, px[0], px[0], py[0], py[0]);
		return adr_before(x, px[p], px[p] - px[q], py[p], py[p] - py[q]);
	}
	return py[8];
}

/* The curve for the darkest channel: the base curve, moved to the points px. */
static void adr_min_curve(const struct tiziano_adr_fpga *a, const s32 *px)
{
	s32 py[ADR_BASE_POINTS];
	int i;

	py[0] = a->base[0];
	for (i = 1; i <= 4; i++)
		py[i] = py[i - 1] + max(a->base[i] - a->base[i - 1], px[i] - px[i - 1]);
	py[4] = min(py[4], ADR_LEVEL_MAX);
	py[8] = a->base[8];

	for (i = 0; i < ADR_MAP_POINTS; i++)
		a->min_y[i] = adr_curve_at(a->min_x[i], px, py);
}

/* Four levels, and 2 ^ 20 through their distances. */
static void adr_ctc_curve(const struct tiziano_adr_fpga *a, const s32 *px)
{
	int i;

	for (i = 0; i < ADR_CTC_POINTS; i++) {
		a->ctc_x[i] = px[i + 1];
		a->ctc_mux[i] = 0xfffff / (i ? px[i + 1] - px[i] : px[1]);
	}
}

/* Weights that fall with the distance, the further the higher the level. */
static void adr_contrast(const struct tiziano_adr_fpga *a, s32 level)
{
	static const s32 weight[32] = {		/* of 10000 */
		41589, 30603, 25494, 22130, 19617, 17610, 15939, 14508, 13257, 12144,
		11144, 10234, 9400, 8630, 7916, 7249, 6624, 6035, 5480, 4953, 4453, 3977,
		3522, 3087, 2671, 2271, 1886, 1515, 1158, 813, 480, 157,
	};
	u32 v;
	int i;

	if (a->block_light[BL_CONTRAST] == 0) {
		for (i = 0; i < 32; i++)
			a->contrast[i] = 0xfffff - i;
	} else if (a->block_light[BL_CONTRAST] == 1) {
		/* 2 * (level * 38 / 64) ^ 2 */
		v = fix_point_mult2_32(ADR_POINT, 38 << ADR_POINT, level << ADR_POINT);
		v = fix_point_div_32(ADR_POINT, v, 64 << ADR_POINT);
		v = fix_point_mult2_32(ADR_POINT, v, v);
		v = fix_point_mult2_32(ADR_POINT, v, 2 << ADR_POINT);
		for (i = 0; i < 32; i++)
			a->contrast[i] = ADR_ROUND(fix_point_mult2_32(ADR_POINT, v,
						   fix_point_div_32(ADR_POINT, weight[i] << ADR_POINT,
								    10000 << ADR_POINT)));
	}
}

/* ---- the algorithm: a curve for a block ---- */

#define LOG2_E		0x17154			/* 16 fraction bits */

/* The strength (percent) for a block: a Gauss curve around the centre. */
static s32 adr_block_strength(s32 mean, s32 centre, s32 low, s32 high, s32 gain)
{
	s32 width = centre < mean ? high : low;
	s32 d = mean - centre;
	s32 e, s;

	d = min(d * d, 0x3ffffc);
	/* 2 ^ (d^2 / (2 width^2) * log2(e)) */
	e = fix_point_div_32(ADR_POINT, d << ADR_POINT, width * width << (ADR_POINT + 1));
	e = min_t(s32, fix_point_mult2_32(16, e << 6, LOG2_E), 0xeffff);
	s = fix_point_div_32(16, gain << 16, tisp_math_exp2(e, 16, 16));
	if (centre < mean)
		s >>= 16;
	else
		s = (((gain << 16) - s) >> 16) + gain;

	s = min(s, 10000);
	return ADR_ROUND(fix_point_div_32(ADR_POINT, s << ADR_POINT, 100 << ADR_POINT));
}

/* height * exp(-d^2 / (2 width^2)), 16 fraction bits */
static s32 adr_gauss(s32 d, s32 width, u32 height)
{
	u32 e = fix_point_div_32(16, d * d << 16, width * width << 17);

	e = fix_point_mult2_32(16, e, LOG2_E);
	return fix_point_div_32(16, height << 16, tisp_math_exp2(e, 16, 16));
}

/* v * factor / 64; factor has 16 fraction bits */
static s32 adr_scale(s32 v, s32 factor)
{
	u32 p = fix_point_mult2_32(ADR_POINT, v << ADR_POINT, factor >> 6);

	return (s32)fix_point_div_32(ADR_POINT, p, 64 << ADR_POINT) >> ADR_POINT;
}

/* from + d * part / whole */
static s32 adr_advance(s32 from, s32 d, s32 part, s32 whole)
{
	return (s32)((from << ADR_POINT) + adr_part(part, d, whole)) >> ADR_POINT;
}

/*
 * Mode 1: bring the first point near the least height, the more the further the
 * block's mean is above MM_CENTRE, and follow the curve px from there, but only
 * as far as the classes of the block's histogram are filled.
 */
static void adr_points_by_hist(const struct tiziano_adr_fpga *a, s32 *q, const s32 *px, s32 mean,
			       const s32 *share)
{
	const s32 *mm = a->map_mode;
	s32 first = a->base[0] + a->block_light[BL_STEP];
	s32 v, y, d;
	u32 weight;
	int k;

	if (mean < mm[MM_CENTRE])
		v = adr_gauss(mm[MM_CENTRE] - mean, mm[MM_LOW], mm[MM_HEIGHT]);
	else
		v = (mm[MM_HEIGHT] << 17) - adr_gauss(mean - mm[MM_CENTRE], mm[MM_HIGH],
						      mm[MM_HEIGHT]);
	q[1] = min(px[1], first);
	q[1] = min(adr_scale(first, v), q[1]);

	for (k = 2; k <= 4; k++) {
		y = adr_advance(q[k - 1], px[4] - q[1], px[k] - px[k - 1], px[4] - px[1]);
		weight = ADR_ONE;
		d = share[k - 1] - mm[MM_SHARE];
		if (d > 0)
			weight = (s32)(0x10000 - adr_gauss(d, mm[MM_SHARE_WIDTH], 1)) >> 6;
		weight = fix_point_mult2_32(ADR_POINT, weight, (y - q[k - 1]) << ADR_POINT);
		q[k] = (s32)((q[k - 1] << ADR_POINT) + weight) >> ADR_POINT;
	}
}

/* Mode 2: no point above the base curve's, and lower ones if the block is dark. */
static void adr_points_dark(const struct tiziano_adr_fpga *a, s32 *q, const s32 *px, s32 mean)
{
	const s32 *mm = a->map_mode;
	s32 first = a->base[0] + a->block_light[BL_STEP];
	s32 y;
	int k;

	if (mean < mm[MM_DARK])
		first = min(first, adr_scale(first, adr_gauss(mm[MM_DARK] - mean, mm[MM_DARK_WIDTH],
							      mm[MM_DARK_HEIGHT])));
	q[1] = min(px[1], first);
	for (k = 2; k <= 4; k++) {
		y = adr_advance(q[k - 1], px[4] - q[1], px[k] - px[k - 1], px[4] - px[1]);
		q[k] = min(min(px[k], a->base[k]), y);
	}
}

/* Keep the slope up to point i within limit (16 fraction bits). */
static void adr_limit_slope(const s32 *x, s32 *y, int i, s32 limit)
{
	if (i == 0) {
		if (limit < (y[0] << 16) / x[0])
			y[0] = x[0] * limit / 0x10000;
	} else if (limit < ((y[i] - y[i - 1]) << 16) / (x[i] - x[i - 1])) {
		y[i] = ((x[i] - x[i - 1]) * limit + (y[i - 1] << 16)) / 0x10000;
	}
}

/* the cumulative histogram, in 1/10000 of the pixels */
static s32 adr_prod[ADR_HIST_BINS + 1];

void Tiziano_adr_fpga(struct tiziano_adr_fpga a)
{
	const s32 *mm = a.map_mode, *le = a.light_end, *bl = a.block_light;
	s32 share[ADR_MAPS * ADR_CLASSES];		/* the same for the blocks */
	s32 mean[ADR_MAPS], all;
	s32 curve[ADR_STRENGTHS][ADR_BASE_POINTS];
	s32 px[ADR_BASE_POINTS], q[ADR_BASE_POINTS], py[ADR_BASE_POINTS];
	s32 pixels, centre, sum;
	int i, k;

	/* one pixel in four is measured, one in 16 for the means */
	pixels = max(bl[BL_WIDTH] * bl[BL_HEIGHT] >> 2, 5120);
	sum = 0;
	for (i = 0; i < ADR_MAPS; i++) {
		mean[i] = (a.block_y[i] << 4) / (pixels / ADR_MAPS);
		sum += a.block_y[i];
	}
	all = (sum << 4) / pixels;

	/* the counts are in units of 256 pixels */
	pixels >>= 8;
#define SHARE(n, total)	((s32)fix_point_mult2_32(16, fix_point_div_32(16, (n) << 16, (total) << 16), \
						 10000 << 16) >> 16)
	for (i = 0; i < ADR_HIST_BINS; i++)
		adr_prod[i] = SHARE(a.hist[i], pixels);
	for (i = 0; i < ADR_MAPS * ADR_CLASSES; i++)
		share[i] = SHARE(a.block_hist[i], pixels / ADR_MAPS);
#undef SHARE
	/* What the original has after the table, see adr_share(). */
	adr_prod[ADR_HIST_BINS] = share[0];

	for (i = 0; i < ADR_STRENGTHS; i++)
		subsection(curve[i], adr_strength[i], a.gamma_x, a.gamma_y, adr_prod, ADR_BIN_SIZE,
			   ADR_POINT, 16);

	/* the two curves for the whole picture */
	memcpy(px, a.base, sizeof(px));
	adr_pick_curve(px, curve, bl[BL_MIN_STRENGTH]);
	px[0] = max(px[0], 1);
	adr_make_rising(px);
	adr_min_curve(&a, px);

	memcpy(px, a.base, sizeof(px));
	adr_pick_curve(px, curve, bl[BL_CTC_STRENGTH]);
	px[1] = max(px[1], 1);
	adr_make_rising(px);
	adr_ctc_curve(&a, px);
	adr_contrast(&a, px[2]);

	/* the brightness that gets the full effect */
	switch (bl[BL_CENTRE_MODE]) {
	case 1:
		centre = all;
		break;
	case 2:
		centre = all + bl[BL_CENTRE_OFFSET];
		break;
	case 3:
		centre = all - bl[BL_CENTRE_OFFSET];
		break;
	default:
		centre = bl[BL_CENTRE];
		break;
	}
	centre = clamp(centre, 50, 4000);

	/* a curve for every block; px[0] and px[5] to px[8] stay from block to block */
	memcpy(px, a.base, sizeof(px));
	py[0] = a.base[0];
	py[8] = a.base[8];
	for (i = 0; i < ADR_MAPS; i++) {
		s32 *y = a.map_y + i * ADR_MAP_POINTS;

		mean[i] = max(mean[i], 1);
		adr_pick_curve(px, curve, adr_block_strength(mean[i], centre, bl[BL_LOW], bl[BL_HIGH],
							     le[LE_GAIN]));
		px[0] = max(px[0], 1);
		adr_make_rising(px);

		memcpy(q, px, sizeof(q));
		if (mm[MM_MODE] == 1)
			adr_points_by_hist(&a, q, px, mean[i], &share[i * ADR_CLASSES]);
		else if (mm[MM_MODE] == 2)
			adr_points_dark(&a, q, px, mean[i]);

		for (k = 1; k <= 4; k++)
			py[k] = py[k - 1] + max(bl[BL_STEP + k - 1], q[k] - q[k - 1]);

		for (k = 0; k < ADR_MAP_POINTS; k++) {
			y[k] = adr_curve_at(a.map_x[k], q, py);
			if (le[LE_SLOPE_LIMIT] == 1)
				adr_limit_slope(a.map_x, y, k, le[LE_SLOPE + k]);
		}
	}
}

/* ---- every frame ---- */

/* Interpolate the tables over exposure for the current one. */
static void adr_update_ev(void)
{
	static const struct {
		u32 *to;
		const u32 *list;
	} by_ev[] = {
		{ &adr_light_end[LE_GAIN], adr_ligb_list },
		{ &adr_block_light[BL_HIGH], adr_blp2_list },
		{ &adr_block_light[BL_STEP], adr_mapb1_list },
		{ &adr_block_light[BL_STEP + 1], adr_mapb2_list },
		{ &adr_block_light[BL_STEP + 2], adr_mapb3_list },
		{ &adr_block_light[BL_STEP + 3], adr_mapb4_list },
	};
	const u32 *ev = adr_ev_list;
	int i, k;

	for (i = 0; i < ADR_EV_POINTS; i++)
		if (ev_now <= ev[i])
			break;

	for (k = 0; k < ARRAY_SIZE(by_ev); k++) {
		const u32 *list = by_ev[k].list;

		if (i == 0 || i == ADR_EV_POINTS)
			*by_ev[k].to = list[i ? ADR_EV_POINTS - 1 : 0];
		else
			*by_ev[k].to = tone_interpolate(ev_now, ev[i - 1], ev[i], list[i - 1], list[i]);
	}
}

int tiziano_adr_algorithm(void)
{
	struct tiziano_adr_fpga *a = &TizianoAdrFpgaStructMe;

	if (ev_changed == 1) {
		ev_changed = 0;
		adr_update_ev();
	}

	a->ctc_x = (s32 *)ctc_kneepoint_x;
	a->ctc_mux = (s32 *)ctc_kneepoint_mux;
	a->min_x = (s32 *)min_kneepoint_x;
	a->min_y = (s32 *)min_kneepoint_y;
	a->map_x = (s32 *)map_kneepoint_x;
	a->map_y = (s32 *)map_kneepoint_y;
	a->contrast = (s32 *)contrast_w_distance;
	a->hist = (s32 *)adr_hist;
	a->block_y = (s32 *)adr_block_y;
	a->block_hist = (s32 *)adr_block_hist;
	a->base = (s32 *)adr_tm_base_lut;
	a->gamma_x = (s32 *)adr_gam_x;
	a->gamma_y = (s32 *)adr_gam_y;
	a->map_mode = (s32 *)adr_map_mode;
	a->light_end = (s32 *)adr_light_end;
	a->block_light = (s32 *)adr_block_light;
	Tiziano_adr_fpga(*a);
	return 0;
}

int tisp_adr_process(void)
{
	tiziano_adr_algorithm();
	adr_write_curves(ctc_kneepoint_x, ctc_kneepoint_mux, contrast_w_distance);
	return 0;
}

/* ---- set-up ---- */

/* Turn the gamma curve into the base curve: the levels that it maps to nine
 * equally spaced ones. */
int tiziano_adr_gamma_refresh(void)
{
	const u32 *x = adr_gam_x, *y = adr_gam_y;
	int size = 0;
	int i, k;

	tisp_gamma_param_array_get(TISP_ID_gamma_rgb_lut_saddr, adr_gam_y, &size);
	if (size != sizeof(adr_gam_y)) {
		printk("get gamma error!!!");
		return -1;
	}

	for (i = 0; i < ADR_BASE_POINTS; i++) {
		u32 v = histSub_4096[i];

		for (k = 0; k < ADR_GAMMA_POINTS; k++)
			if (v <= y[k])
				break;
		if (k == 0)
			histSub_4096_out[i] = x[0];
		else if (k == ADR_GAMMA_POINTS)
			histSub_4096_out[i] = x[ADR_GAMMA_POINTS - 1];
		else
			histSub_4096_out[i] = tone_interpolate(v, y[k - 1], y[k], x[k - 1], x[k]);
		adr_tm_base_lut[i] = histSub_4096_out[i];
	}
	for (i = 0; i < ARRAY_SIZE(histSub_4096_diff); i++)
		histSub_4096_diff[i] = histSub_4096_out[i + 1] - histSub_4096_out[i];
	return 0;
}

int tiziano_adr_params_refresh(void)
{
	tiz_param_load(&adr_module);
	adr_block_light[BL_WIDTH] = width_def;
	adr_block_light[BL_HEIGHT] = height_def;
	if (adr_ratio != 128)
		tisp_s_adr_str_internal(adr_ratio);
	/* with these two values the file's own curves stay */
	if (adr_light_end[LE_GAMMA0] != 2020 || adr_light_end[LE_GAMMA1] != 427)
		tiziano_adr_gamma_refresh();
	return 0;
}

int tiziano_adr_dn_params_refresh(void)
{
	tiziano_adr_params_refresh();
	tiziano_adr_params_init();
	return 0;
}

int tiziano_adr_init(u32 width, u32 height)
{
	u32 w = width / ADR_COLS, h = height / ADR_ROWS;

	width_def = width;
	height_def = height;
	adr_block_light[BL_WIDTH] = width;
	adr_block_light[BL_HEIGHT] = height;
	tiziano_adr_params_refresh();

	system_reg_write(ADR_BLOCK_Y, h << 16);
	system_reg_write(ADR_BLOCK_Y + 4, (h * 3) << 16 | h * 2);
	system_reg_write(ADR_BLOCK_Y + 8, h * 4);
	system_reg_write(ADR_BLOCK_X, w << 16);
	system_reg_write(ADR_BLOCK_X + 4, (w * 3) << 16 | w * 2);
	system_reg_write(ADR_BLOCK_X + 8, (w * 5) << 16 | w * 4);
	adr_write_curves(param_adr_ctc_kneepoint_array, param_adr_ctc_kneepoint_array + 4,
			 param_adr_contrast_w_dis_array);
	tiziano_adr_params_init();

	system_irq_func_set(ADR_IRQ, tiziano_adr_interrupt_static);
	tisp_event_set_cb(TISP_EVENT_ADR, tisp_adr_process);
	return 0;
}

/* ---- parameters and strength ---- */

int tisp_adr_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&adr_module, id, buf, size);
}

int tisp_adr_param_array_set(int id, void *buf, int *size)
{
	int apply = tiz_param_set(&adr_module, id, buf);

	if (apply < 0)
		return -1;
	if (apply)
		tiziano_adr_params_init();
	return 0;
}

int tisp_g_adr_str_internal(u32 *strength)
{
	*strength = adr_ratio;
	return 0;
}

/* Scale the least heights of the curves' parts: 128 is the tuned value. */
int tisp_s_adr_str_internal(u32 strength)
{
	static const struct {
		u32 *to;
		const u32 *tuned;
		u32 most;
	} list[] = {
		{ adr_mapb1_list, tparams.cur.adr_mapb1_list, 450 },
		{ adr_mapb2_list, tparams.cur.adr_mapb2_list, 500 },
		{ adr_mapb3_list, tparams.cur.adr_mapb3_list, 600 },
		{ adr_mapb4_list, tparams.cur.adr_mapb4_list, 800 },
	};
	int i, k;

	adr_ratio = strength;
	for (k = 0; k < ARRAY_SIZE(list); k++) {
		for (i = 0; i < ADR_EV_POINTS; i++) {
			u32 v = list[k].tuned[i];

			if (strength > 128)
				v += (list[k].most - v) * (strength - 128) >> 7;
			else
				v = max(strength * v >> 7, 5u);
			list[k].to[i] = v;
		}
	}
	tiziano_adr_params_init();
	ev_changed = 1;
	return 0;
}
