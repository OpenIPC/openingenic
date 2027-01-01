/*
 * ADR, adaptive dynamic range: local tone mapping of a single exposure.  The
 * hardware measures a histogram and an 8 x 6 grid of blocks (mean and a coarse
 * histogram each).  Every frame the driver derives one tone curve for each of
 * the 24 inner blocks from their brightness, and two curves for the whole image.
 * All tables exist once per sensor.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/slab.h>
#include "tiziano-tone.h"

#define ADR_IRQ			18
#define ADR_EVENT		2
#define ADR_REG_STAT_CTRL	0x4490		/* and the buffers' addresses */
#define ADR_REG_STAT_ADDR	0x44b0		/* of the last one filled */

#define ADR_ROWS		8		/* measured blocks */
#define ADR_COLS		6
#define ADR_MAPS		24		/* 6 x 4 inner blocks have a curve */
#define ADR_MAP_POINTS		11		/* points of each */
#define ADR_CTC_POINTS		9
#define ADR_BASE_POINTS		9
#define ADR_HIST_BINS		512
#define ADR_LEVEL_MAX		4095
#define ADR_STRENGTHS		8

/* param_adr_tool_control_array: switches */
enum {
	TOOL_MANUAL_WEIGHTS,		/* 1: weights from the tuning file, 0: ours */
	TOOL_RADIUS,			/* ours, not from the tuning file */
	TOOL_CTC_BY_EV = 3,		/* 1: ctc curve from the exposure */
	TOOL_SMOOTH_ZERO = 11,		/* 9: a step of 0 is allowed */
	TOOL_SMOOTH,			/* 1: limit the change from frame to frame */
	TOOL_SMOOTH_STEP,		/* to this */
};

/*
 * adr_light_end.  With LE_LIMIT the brightness figures are kept in ranges from
 * here and not in fixed ones.
 */
enum {
	LE_SLOPE,			/* 11 limits of the curves' slope */
	LE_MEAN = 11,			/* out: image mean */
	LE_MAX,				/* out: brightest block, value * 1000 + index */
	LE_MIN,				/* out: darkest */
	LE_SIMPLE,			/* 1: curves without the image's percentiles */
	LE_CENTRE,			/* out: the figures in use */
	LE_LOW,
	LE_HIGH,
	LE_LIMIT,
	LE_CENTRE_MIN,
	LE_CENTRE_MAX,
	LE_LOW_MIN,
	LE_LOW_MAX,
	LE_HIGH_MIN,
	LE_HIGH_MAX,
	LE_SLOPE_LIMIT,			/* 1: use LE_SLOPE */
	LE_BOTH_WAYS,			/* 1: percentiles may also raise a point */
	LE_GAIN = 28,			/* strength for the darkest blocks, 100 = 1 */
};

/* adr_block_light */
enum {
	BL_CENTRE_MODE,			/* 1: mean, 2: MM_CENTRE, 3: a mix, else BL_CENTRE */
	BL_LOW_MODE,
	BL_CENTRE,
	BL_LOW,
	BL_HIGH,
	BL_MIN_STRENGTH = 6,		/* percent */
	BL_CTC_STRENGTH,
	BL_WIDTH,
	BL_HEIGHT,
	BL_STEP,			/* least height of the curves' first four parts */
	BL_FOLD = 14,			/* 1: border blocks count for the next inner one */
};

/* adr_map_mode */
enum {
	MM_CENTRE,
	MM_CENTRE_WEIGHT,		/* of 256 */
	MM_LOW,
	MM_LOW_WEIGHT,
	MM_HIGH_MODE,
	MM_HIGH,
	MM_HIGH_WEIGHT,
	MM_DARK,			/* 1: fade out when dark pixels dominate */
	MM_DARK_START,			/* share of 10000 */
	MM_DARK_END,
	MM_DARK_BIN,			/* bins up to here are dark */
};

/* Everything Tiziano_adr_fpga() reads and writes, passed by value. */
struct tiziano_adr_fpga {
	const s32 *ctc_x;
	s32 *ctc_y;
	const s32 *min_x;
	s32 *min_y;
	const s32 *map_x;
	s32 *map_y;
	const s32 *hist;
	const s32 *block_y;
	const s32 *block_hist;
	const s32 *base;		/* a tone curve at nine levels */
	const s16 *gamma_x;
	const s16 *gamma_y;
	const s32 *cut;
	const s32 *map_mode;
	s32 *light_end;
	const s32 *block_light;
};

/* ---- constant tables: weights for the usual sizes ---- */

const u32 param_adr_centre_w_dis_array_tmp_1080P[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	5315, 3900, 3242, 2809, 2485, 2227, 2012, 1827, 1666, 1523, 1394, 1277, 1170,
	1071, 979, 893, 812, 736, 665, 597, 533, 471, 413, 357, 303, 252, 202, 154,
	108, 64, 21,
} };
const u32 param_adr_weight_20_lut_array_tmp_1080P[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4,
	4, 4, 4, 4, 4, 4,
} };
const u32 param_adr_weight_02_lut_array_tmp_1080P[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weight_12_lut_array_tmp_1080P[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weight_22_lut_array_tmp_1080P[TISP_SENSORS][32];
const u32 param_adr_weight_21_lut_array_tmp_1080P[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
} };

const u32 param_adr_centre_w_dis_array_tmp_3M[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	8125, 5963, 4957, 4294, 3800, 3405, 3076, 2794, 2547, 2328, 2131, 1952, 1788,
	1637, 1496, 1365, 1242, 1126, 1016, 913, 814, 720, 631, 545, 463, 385, 309,
	236, 166, 98, 32,
} };
const u32 param_adr_weight_20_lut_array_tmp_3M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5,
	5, 5, 5, 5, 5, 5,
} };
const u32 param_adr_weight_02_lut_array_tmp_3M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weight_12_lut_array_tmp_3M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weight_22_lut_array_tmp_3M[TISP_SENSORS][32];
const u32 param_adr_weight_21_lut_array_tmp_3M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
} };

const u32 param_adr_centre_w_dis_array_tmp_5M[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	13623, 9996, 8310, 7200, 6370, 5708, 5156, 4684, 4271, 3904, 3573, 3273, 2998,
	2744, 2508, 2288, 2082, 1887, 1704, 1530, 1365, 1208, 1058, 914, 777, 645, 518,
	395, 278, 164, 54,
} };
const u32 param_adr_weight_20_lut_array_tmp_5M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3,
	3, 3, 3, 3, 3, 3,
} };
const u32 param_adr_weight_02_lut_array_tmp_5M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4,
	4, 4, 4, 4, 4, 4,
} };
const u32 param_adr_weight_12_lut_array_tmp_5M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
} };
const u32 param_adr_weight_22_lut_array_tmp_5M[TISP_SENSORS][32];
const u32 param_adr_weight_21_lut_array_tmp_5M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };

const u32 param_adr_centre_w_dis_array_tmp_4M[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	10039, 7367, 6124, 5306, 4695, 4206, 3800, 3452, 3148, 2877, 2633, 2412, 2209,
	2022, 1848, 1686, 1534, 1391, 1256, 1128, 1006, 890, 780, 674, 572, 475, 382,
	291, 205, 121, 40,
} };
const u32 param_adr_weight_20_lut_array_tmp_4M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5,
	5, 5, 5, 5, 5, 5,
} };
const u32 param_adr_weight_02_lut_array_tmp_4M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weight_12_lut_array_tmp_4M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weight_22_lut_array_tmp_4M[TISP_SENSORS][32];
const u32 param_adr_weight_21_lut_array_tmp_4M[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4,
	4, 4, 4, 4, 4, 4,
} };

const u32 param_adr_centre_w_dis_array_tmp_5MA[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	13290, 9752, 8107, 7024, 6214, 5568, 5030, 4570, 4166, 3808, 3486, 3193, 2925,
	2677, 2447, 2232, 2031, 1841, 1662, 1493, 1332, 1178, 1032, 892, 758, 629, 505,
	386, 271, 160, 52,
} };
const u32 param_adr_weight_20_lut_array_tmp_5MA[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weight_02_lut_array_tmp_5MA[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4,
	4, 4, 4, 4, 4, 4,
} };
const u32 param_adr_weight_12_lut_array_tmp_5MA[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
} };
const u32 param_adr_weight_22_lut_array_tmp_5MA[TISP_SENSORS][32];
const u32 param_adr_weight_21_lut_array_tmp_5MA[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };

const u32 param_adr_centre_w_dis_array_tmp_720P[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	2492, 1829, 1520, 1317, 1165, 1044, 943, 857, 781, 714, 654, 599, 548, 502,
	459, 419, 381, 345, 312, 280, 250, 221, 194, 167, 142, 118, 95, 72, 51, 30, 10,
} };
const u32 param_adr_weight_20_lut_array_tmp_720P[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5,
	5, 5, 5, 5, 5, 5,
} };
const u32 param_adr_weight_02_lut_array_tmp_720P[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weight_12_lut_array_tmp_720P[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weight_22_lut_array_tmp_720P[TISP_SENSORS][32];
const u32 param_adr_weight_21_lut_array_tmp_720P[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
} };

const u32 param_adr_centre_w_dis_array_tmp_1728_972[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	4558, 3345, 2781, 2409, 2132, 1910, 1725, 1567, 1429, 1306, 1196, 1095, 1003,
	918, 839, 766, 697, 632, 570, 512, 457, 404, 354, 306, 260, 216, 173, 132, 93,
	55, 18,
} };
const u32 param_adr_weigth_20_lut_array_tmp_1728_972[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5,
	5, 5, 5, 5, 5, 5,
} };
const u32 param_adr_weigth_02_lut_array_tmp_1728_972[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weigth_12_lut_array_tmp_1728_972[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
const u32 param_adr_weigth_22_lut_array_tmp_1728_972[TISP_SENSORS][32];
const u32 param_adr_weigth_21_lut_array_tmp_1728_972[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4,
	4, 4, 4, 4, 4, 4,
} };

const u32 param_adr_centre_w_dis_array_tmp_1080_1440[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	5211, 3824, 3179, 2754, 2437, 2183, 1972, 1792, 1634, 1493, 1367, 1252, 1147,
	1050, 959, 875, 796, 722, 652, 585, 522, 462, 405, 350, 297, 247, 198, 151,
	106, 63, 21,
} };
const u32 param_adr_weigth_20_lut_array_tmp_1080_1440[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1,
} };
const u32 param_adr_weigth_02_lut_array_tmp_1080_1440[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 3, 3, 3, 4, 4, 5, 6, 6, 7, 7, 8, 9, 9, 10,
	11, 12, 12, 12, 12, 12,
} };
const u32 param_adr_weigth_12_lut_array_tmp_1080_1440[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 1, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 6, 6, 7, 8, 8, 8, 8, 8, 8, 8, 8,
	8, 8, 8, 8, 8, 8,
} };
const u32 param_adr_weigth_22_lut_array_tmp_1080_1440[TISP_SENSORS][32];
const u32 param_adr_weigth_21_lut_array_tmp_1080_1440[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1,
} };

const u32 param_adr_centre_w_dis_array_tmp_1072_1440[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	5211, 3824, 3179, 2754, 2437, 2183, 1972, 1792, 1634, 1493, 1367, 1252, 1147,
	1050, 959, 875, 796, 722, 652, 585, 522, 462, 405, 350, 297, 247, 198, 151,
	106, 63, 21,
} };
const u32 param_adr_weigth_20_lut_array_tmp_1072_1440[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1,
} };
const u32 param_adr_weigth_02_lut_array_tmp_1072_1440[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 3, 3, 3, 4, 4, 5, 6, 6, 7, 7, 8, 9, 9, 10,
	11, 12, 12, 12, 12, 12,
} };
const u32 param_adr_weigth_12_lut_array_tmp_1072_1440[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 7, 7, 8, 9, 9, 9, 9, 9, 9, 9,
	9, 9, 9, 9, 9, 9,
} };
const u32 param_adr_weigth_22_lut_array_tmp_1072_1440[TISP_SENSORS][32];
const u32 param_adr_weigth_21_lut_array_tmp_1072_1440[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1,
} };

/* ---- tuning: normal, _wdr, and the set in use ---- */

u32 param_adr_para_array[TISP_SENSORS][8] = { [0 ... TISP_SENSORS - 1] = {
	10, 0, 614, 819, 1024, 1229, 1434, 320,
} };
u32 param_adr_weight_20_lut_array[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 5, 6, 6,
	7, 8, 8, 8, 8, 8,
} };
u32 param_adr_weight_02_lut_array[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
u32 param_adr_weight_12_lut_array[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1,
} };
u32 param_adr_weight_22_lut_array[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	1, 1, 1, 1, 1, 1,
} };
u32 param_adr_weight_21_lut_array[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5,
	5, 5, 5, 5, 5, 5,
} };
u32 param_adr_ctc_kneepoint_array[TISP_SENSORS][17] = { [0 ... TISP_SENSORS - 1] = {
	0, 128, 256, 512, 1024, 1536, 2560, 3584, 3840, 7, 7, 8, 9, 9, 10, 10, 8,
} };
u32 param_adr_min_kneepoint_array[TISP_SENSORS][23] = { [0 ... TISP_SENSORS - 1] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 5, 5, 6, 6, 6, 7, 7, 8,
	8, 9, 9, 11,
} };
u32 param_adr_map_kneepoint_array[TISP_SENSORS][23] = { [0 ... TISP_SENSORS - 1] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 5, 5, 6, 6, 6, 7, 7, 8,
	8, 9, 9, 11,
} };
u32 param_adr_coc_kneepoint_y1_array[TISP_SENSORS][12] = { [0 ... TISP_SENSORS - 1] = {
	0, 32, 64, 96, 128, 160, 192, 224, 256, 512, 1024, 2048,
} };
u32 param_adr_coc_kneepoint_y2_array[TISP_SENSORS][12] = { [0 ... TISP_SENSORS - 1] = {
	0, 32, 64, 96, 128, 160, 192, 224, 256, 512, 1024, 2048,
} };
u32 param_adr_coc_kneepoint_y3_array[TISP_SENSORS][12] = { [0 ... TISP_SENSORS - 1] = {
	0, 32, 64, 96, 128, 160, 192, 224, 256, 512, 1024, 2048,
} };
u32 param_adr_coc_kneepoint_y4_array[TISP_SENSORS][12] = { [0 ... TISP_SENSORS - 1] = {
	0, 32, 64, 96, 128, 160, 192, 224, 256, 512, 1024, 2048,
} };
u32 param_adr_coc_kneepoint_y5_array[TISP_SENSORS][12] = { [0 ... TISP_SENSORS - 1] = {
	0, 32, 64, 96, 128, 160, 192, 224, 256, 512, 1024, 2048,
} };
u32 param_adr_coc_adjust_array[TISP_SENSORS][14] = { [0 ... TISP_SENSORS - 1] = {
	1024, 1024, 1536, 2048, 2048, 1229, 1229, 1229, 1229, 1229, 0, 9, 9, 0,
} };
u32 param_adr_centre_w_dis_array[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	5634, 4134, 3437, 2977, 2634, 2360, 2132, 1937, 1766, 1614, 1478, 1354, 1240,
	1135, 1037, 946, 861, 781, 705, 633, 565, 500, 437, 378, 321, 267, 214, 164,
	115, 68, 22,
} };
u32 param_adr_stat_block_hist_diff_array[TISP_SENSORS][4] = { [0 ... TISP_SENSORS - 1] = {
	157, 350, 608, 1017,
} };
u32 adr_tm_base_lut[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	0, 203, 394, 645, 1018, 1557, 2267, 3136, 4095,
} };
u16 param_adr_gam_x_array[TISP_SENSORS][129] = { [0 ... TISP_SENSORS - 1] = {
	0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 480, 512,
	544, 576, 608, 640, 672, 704, 736, 768, 800, 832, 864, 896, 928, 960, 992,
	1024, 1056, 1088, 1120, 1152, 1184, 1216, 1248, 1280, 1312, 1344, 1376, 1408,
	1440, 1472, 1504, 1536, 1568, 1600, 1632, 1664, 1696, 1728, 1760, 1792, 1824,
	1856, 1888, 1920, 1952, 1984, 2016, 2048, 2080, 2112, 2144, 2176, 2208, 2240,
	2272, 2304, 2336, 2368, 2400, 2432, 2464, 2496, 2528, 2560, 2592, 2624, 2656,
	2688, 2720, 2752, 2784, 2816, 2848, 2880, 2912, 2944, 2976, 3008, 3040, 3072,
	3104, 3136, 3168, 3200, 3232, 3264, 3296, 3328, 3360, 3392, 3424, 3456, 3488,
	3520, 3552, 3584, 3616, 3648, 3680, 3712, 3744, 3776, 3808, 3840, 3872, 3904,
	3936, 3968, 4000, 4032, 4064, 4095,
} };
u16 param_adr_gam_y_array[TISP_SENSORS][129] = { [0 ... TISP_SENSORS - 1] = {
	0, 59, 133, 218, 304, 392, 480, 570, 660, 748, 837, 921, 1001, 1076, 1146,
	1215, 1280, 1344, 1406, 1468, 1528, 1584, 1638, 1688, 1737, 1782, 1824, 1866,
	1907, 1945, 1983, 2020, 2055, 2090, 2124, 2159, 2191, 2224, 2256, 2287, 2317,
	2348, 2378, 2407, 2435, 2463, 2490, 2517, 2543, 2569, 2594, 2619, 2645, 2668,
	2693, 2716, 2741, 2765, 2789, 2812, 2835, 2858, 2881, 2903, 2924, 2947, 2968,
	2990, 3012, 3033, 3054, 3075, 3096, 3116, 3136, 3156, 3176, 3196, 3215, 3235,
	3254, 3273, 3292, 3311, 3329, 3348, 3367, 3386, 3403, 3422, 3440, 3458, 3476,
	3494, 3513, 3530, 3548, 3566, 3584, 3601, 3619, 3637, 3654, 3672, 3690, 3707,
	3724, 3742, 3759, 3777, 3794, 3811, 3827, 3844, 3862, 3879, 3895, 3912, 3929,
	3945, 3962, 3979, 3995, 4012, 4028, 4045, 4061, 4078, 4095,
} };
u32 adr_ctc_map2cut_y[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	717, 1061, 1399, 2077, 2175, 2048, 2048, 2048, 2048,
} };
u32 adr_light_end[TISP_SENSORS][29] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 930, 45, 0, 40, 1000, 200, 40, 100, 20, 25, 1000, 1800, 30, 120, 40,
	60, 110, 160, 670, 600, 442, 100, 70, 0, 0, 5500,
} };
u32 adr_block_light[TISP_SENSORS][15] = { [0 ... TISP_SENSORS - 1] = {
	30, 30, 500, 200, 260, 100, 30, 25, 1920, 1080, 253, 190, 230, 373, 1,
} };
u32 adr_map_mode[TISP_SENSORS][11] = { [0 ... TISP_SENSORS - 1] = {
	0, 10000, 10000, 300, 200, 300, 64, 200, 200, 200, 64,
} };
u32 histSub_4096_diff[TISP_SENSORS][8] = { [0 ... TISP_SENSORS - 1] = {
	197, 200, 277, 404, 558, 687, 818, 954,
} };
u32 param_adr_tool_control_array[TISP_SENSORS][14] = { [0 ... TISP_SENSORS - 1] = {
	0, 203, 209, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 50,
} };
u32 adr_ev_list[TISP_SENSORS][9];
u32 adr_ligb_list[TISP_SENSORS][9];
u32 adr_mapb1_list[TISP_SENSORS][9];
u32 adr_mapb2_list[TISP_SENSORS][9];
u32 adr_mapb3_list[TISP_SENSORS][9];
u32 adr_mapb4_list[TISP_SENSORS][9];
u32 adr_ctc_map2cut_y_wdr[TISP_SENSORS][9];
u32 adr_light_end_wdr[TISP_SENSORS][29];
u32 adr_block_light_wdr[TISP_SENSORS][15];
u32 adr_map_mode_wdr[TISP_SENSORS][11];
u32 adr_ev_list_wdr[TISP_SENSORS][9];
u32 adr_ligb_list_wdr[TISP_SENSORS][9];
u32 adr_mapb1_list_wdr[TISP_SENSORS][9];
u32 adr_mapb2_list_wdr[TISP_SENSORS][9];
u32 adr_mapb3_list_wdr[TISP_SENSORS][9];
u32 adr_mapb4_list_wdr[TISP_SENSORS][9];
u32 adr_blp2_list_wdr[TISP_SENSORS][9];
u32 adr_blp2_list[TISP_SENSORS][9];
u16 param_adr_gam_y_array_def[TISP_SENSORS][129] = { [0 ... TISP_SENSORS - 1] = {
	0, 59, 133, 218, 304, 392, 480, 570, 660, 748, 837, 921, 1001, 1076, 1146,
	1215, 1280, 1344, 1406, 1468, 1528, 1584, 1638, 1688, 1737, 1782, 1824, 1866,
	1907, 1945, 1983, 2020, 2055, 2090, 2124, 2159, 2191, 2224, 2256, 2287, 2317,
	2348, 2378, 2407, 2435, 2463, 2490, 2517, 2543, 2569, 2594, 2619, 2645, 2668,
	2693, 2716, 2741, 2765, 2789, 2812, 2835, 2858, 2881, 2903, 2924, 2947, 2968,
	2990, 3012, 3033, 3054, 3075, 3096, 3116, 3136, 3156, 3176, 3196, 3215, 3235,
	3254, 3273, 3292, 3311, 3329, 3348, 3367, 3386, 3403, 3422, 3440, 3458, 3476,
	3494, 3513, 3530, 3548, 3566, 3584, 3601, 3619, 3637, 3654, 3672, 3690, 3707,
	3724, 3742, 3759, 3777, 3794, 3811, 3827, 3844, 3862, 3879, 3895, 3912, 3929,
	3945, 3962, 3979, 3995, 4012, 4028, 4045, 4061, 4078, 4095,
} };
u32 param_adr_min_kneepoint_array_def[TISP_SENSORS][23] = { [0 ... TISP_SENSORS - 1] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 5, 5, 6, 6, 6, 7, 7, 8,
	8, 9, 9, 11,
} };

u32 *adr_ctc_map2cut_y_now[TISP_SENSORS] = { adr_ctc_map2cut_y[0], adr_ctc_map2cut_y[1] };
u32 *adr_light_end_now[TISP_SENSORS] = { adr_light_end[0], adr_light_end[1] };
u32 *adr_block_light_now[TISP_SENSORS] = { adr_block_light[0], adr_block_light[1] };
u32 *adr_map_mode_now[TISP_SENSORS] = { adr_map_mode[0], adr_map_mode[1] };
u32 *adr_ev_list_now[TISP_SENSORS] = { adr_ev_list[0], adr_ev_list[1] };
u32 *adr_ligb_list_now[TISP_SENSORS] = { adr_ligb_list[0], adr_ligb_list[1] };
u32 *adr_mapb1_list_now[TISP_SENSORS] = { adr_mapb1_list[0], adr_mapb1_list[1] };
u32 *adr_mapb2_list_now[TISP_SENSORS] = { adr_mapb2_list[0], adr_mapb2_list[1] };
u32 *adr_mapb3_list_now[TISP_SENSORS] = { adr_mapb3_list[0], adr_mapb3_list[1] };
u32 *adr_mapb4_list_now[TISP_SENSORS] = { adr_mapb4_list[0], adr_mapb4_list[1] };
u32 *adr_blp2_list_now[TISP_SENSORS] = { adr_blp2_list[0], adr_blp2_list[1] };

/* weights for this image size */
u32 param_adr_centre_w_dis_array_tmp[TISP_SENSORS][31] = { [0 ... TISP_SENSORS - 1] = {
	5634, 4134, 3437, 2977, 2634, 2360, 2132, 1937, 1766, 1614, 1478, 1354, 1240,
	1135, 1037, 946, 861, 781, 705, 633, 565, 500, 437, 378, 321, 267, 214, 164,
	115, 68, 22,
} };
u32 param_adr_weight_20_lut_array_tmp[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 5, 6, 6,
	7, 8, 8, 8, 8, 8,
} };
u32 param_adr_weight_02_lut_array_tmp[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
} };
u32 param_adr_weight_12_lut_array_tmp[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1,
} };
u32 param_adr_weight_22_lut_array_tmp[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	1, 1, 1, 1, 1, 1,
} };
u32 param_adr_weight_21_lut_array_tmp[TISP_SENSORS][32] = { [0 ... TISP_SENSORS - 1] = {
	0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5,
	5, 5, 5, 5, 5, 5,
} };

/* ---- state ---- */

u32 min_kneepoint_x[TISP_SENSORS][11];
u32 min_kneepoint_y[TISP_SENSORS][11] = { [0 ... TISP_SENSORS - 1] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048,
} };
u32 map_kneepoint_x[TISP_SENSORS][11];
u32 map_kneepoint_y[TISP_SENSORS][264] = { [0 ... TISP_SENSORS - 1] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256,
	384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024,
	1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64,
	128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384,
	512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536,
	2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192,
	256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768,
	1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32,
	64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384,
	512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536,
	2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192,
	256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768,
	1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32,
	64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384,
	512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536,
	2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192,
	256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768,
	1024, 1536, 2048,
} };
u32 map_kneepoint_y_pre[TISP_SENSORS][264] = { [0 ... TISP_SENSORS - 1] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256,
	384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024,
	1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64,
	128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384,
	512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536,
	2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192,
	256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768,
	1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32,
	64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384,
	512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536,
	2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192,
	256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768,
	1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32,
	64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384,
	512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536,
	2048, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192,
	256, 384, 512, 768, 1024, 1536, 2048, 32, 64, 128, 192, 256, 384, 512, 768,
	1024, 1536, 2048,
} };
u32 ctc_kneepoint_x[TISP_SENSORS][9];
u32 ctc_kneepoint_y[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	1024, 1024, 1024, 1024, 1024, 1024, 1024, 1024, 1024,
} };
u32 min_kneepoint_y_tmp[TISP_SENSORS][11] = { [0 ... TISP_SENSORS - 1] = {
	32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048,
} };
u32 histSub_4096[TISP_SENSORS][9] = { [0 ... TISP_SENSORS - 1] = {
	0, 512, 1024, 1536, 2048, 2560, 3072, 3584, 4095,
} };
u32 histSub_4096_out[TISP_SENSORS][9];

u32 adr_hist[TISP_SENSORS][512];
u32 adr_block_y[TISP_SENSORS][48];
u32 adr_block_hist[TISP_SENSORS][240];
static s32 adr_prod[512 + 1];		/* see subsection() for the last one */
static s32 adr_block_y_24[24];
static s32 block_mean_y[24];

u32 adr_lut7_counter[TISP_SENSORS][32];
u32 adr_lut8_counter[TISP_SENSORS][32];
u32 adr_lut12_counter[TISP_SENSORS][32];
u32 adr_lut1_value_sum[TISP_SENSORS][32];
u32 adr_lut2_value_sum[TISP_SENSORS][32];
u32 adr_lut3_value_sum[TISP_SENSORS][32];
u32 adr_lut6_value_sum[TISP_SENSORS][32];
u32 adr_lut11_value_sum[TISP_SENSORS][32];

static u32 adr_ratio[TISP_SENSORS] = { 128, 128 };
static u32 width_def[TISP_SENSORS] = { 1920, 1920 };
static u32 height_def[TISP_SENSORS] = { 1080, 1080 };
static u32 adr_wdr_en[TISP_SENSORS];
static u32 ev_changed[TISP_SENSORS];
static u32 ev_now[TISP_SENSORS];
static struct tone_stat_buf *adr_buf_info[TISP_SENSORS];

struct tiziano_adr_fpga TizianoAdrFpgaStructMe[TISP_SENSORS];

/* Every table, in the tuning file's order. */
static const struct tone_param adr_params[] = {
	TONE_PARAM(param_adr_para_array),
	TONE_PARAM(param_adr_weight_20_lut_array),
	TONE_PARAM(param_adr_weight_02_lut_array),
	TONE_PARAM(param_adr_weight_12_lut_array),
	TONE_PARAM(param_adr_weight_22_lut_array),
	TONE_PARAM(param_adr_weight_21_lut_array),
	TONE_PARAM(param_adr_ctc_kneepoint_array),
	TONE_PARAM(param_adr_min_kneepoint_array),
	TONE_PARAM(param_adr_map_kneepoint_array),
	TONE_PARAM(param_adr_coc_kneepoint_y1_array),
	TONE_PARAM(param_adr_coc_kneepoint_y2_array),
	TONE_PARAM(param_adr_coc_kneepoint_y3_array),
	TONE_PARAM(param_adr_coc_kneepoint_y4_array),
	TONE_PARAM(param_adr_coc_kneepoint_y5_array),
	TONE_PARAM(param_adr_coc_adjust_array),
	TONE_PARAM(param_adr_centre_w_dis_array),
	TONE_PARAM(param_adr_stat_block_hist_diff_array),
	TONE_PARAM(adr_tm_base_lut),
	TONE_PARAM(param_adr_gam_x_array),
	TONE_PARAM(param_adr_gam_y_array),
	TONE_PARAM(adr_ctc_map2cut_y),
	TONE_PARAM(adr_light_end),
	TONE_PARAM(adr_block_light),
	TONE_PARAM(adr_map_mode),
	TONE_PARAM(histSub_4096_diff),
	TONE_PARAM(param_adr_tool_control_array),
	TONE_PARAM(adr_ev_list),
	TONE_PARAM(adr_ligb_list),
	TONE_PARAM(adr_mapb1_list),
	TONE_PARAM(adr_mapb2_list),
	TONE_PARAM(adr_mapb3_list),
	TONE_PARAM(adr_mapb4_list),
	TONE_PARAM(adr_ctc_map2cut_y_wdr),
	TONE_PARAM(adr_light_end_wdr),
	TONE_PARAM(adr_block_light_wdr),
	TONE_PARAM(adr_map_mode_wdr),
	TONE_PARAM(adr_ev_list_wdr),
	TONE_PARAM(adr_ligb_list_wdr),
	TONE_PARAM(adr_mapb1_list_wdr),
	TONE_PARAM(adr_mapb2_list_wdr),
	TONE_PARAM(adr_mapb3_list_wdr),
	TONE_PARAM(adr_mapb4_list_wdr),
	TONE_PARAM(adr_blp2_list_wdr),
	TONE_PARAM(adr_blp2_list),
};

#define ADR_PARAM_COUNT		ARRAY_SIZE(adr_params)

/* The tables that TOOL_MANUAL_WEIGHTS chooses, and our values for them. */
static const struct {
	u32 *data;			/* the first sensor's */
	u32 *own;
	u32 size;
} adr_weights[] = {
#define ADR_WEIGHTS(x)	{ x[0], x##_tmp[0], sizeof(x[0]) }
	ADR_WEIGHTS(param_adr_centre_w_dis_array),
	ADR_WEIGHTS(param_adr_weight_20_lut_array),
	ADR_WEIGHTS(param_adr_weight_02_lut_array),
	ADR_WEIGHTS(param_adr_weight_12_lut_array),
	ADR_WEIGHTS(param_adr_weight_22_lut_array),
	ADR_WEIGHTS(param_adr_weight_21_lut_array),
};

static void adr_use_own_weights(u8 vi)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(adr_weights); i++) {
		u32 size = adr_weights[i].size;

		memcpy(tone_table(adr_weights[i].data, vi, size),
		       tone_table(adr_weights[i].own, vi, size), size);
	}
}

static bool adr_is_weight(const void *data)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(adr_weights); i++)
		if (adr_weights[i].data == data)
			return true;
	return false;
}

int tisp_adr_ev_update(u64 ev, u8 vi)
{
	if (!tisp_vi_valid(vi))		/* was not checked */
		return -EINVAL;

	ev_changed[vi] = 1;
	ev_now[vi] = ev >> 10;
	return 0;
}

/* ---- statistics ---- */

void tone_stat_write_addr(const struct tone_stat_buf *stat, u32 ctrl_reg)
{
	int i;

	if (!stat)
		return;
	for (i = 0; i < TONE_STAT_BUFS; i++)
		system_reg_write(ctrl_reg + 4 + i * 4, stat->paddr);
}

int tone_stat_alloc(struct tone_stat_buf **stat, int count, u32 ctrl_reg)
{
	struct tone_stat_buf *s = *stat;
	void *buf;
	int i;

	/* The block was turned on again: keep the buffers, the original lost them. */
	if (s && s->count != count) {
		tone_stat_free(stat);
		s = NULL;
	}
	if (!s) {
		s = private_kmalloc(sizeof(*s), GFP_KERNEL);
		buf = private_kmalloc(count * TONE_STAT_SIZE, GFP_KERNEL);
		if (!s || !buf) {	/* the original went on without memory */
			isp_printf(2, "%s:%d Kmalloc error!!!\n", __func__, __LINE__);
			private_kfree(buf);
			private_kfree(s);
			return -ENOMEM;
		}
		s->count = count;
		s->vaddr = buf;
		s->paddr = virt_to_phys(buf);
	}

	/* the hardware has four addresses; a single buffer takes them all */
	for (i = 0; i < TONE_STAT_BUFS; i++)
		system_reg_write(ctrl_reg + 4 + i * 4, s->paddr + i % count * TONE_STAT_SIZE);
	system_reg_write(ctrl_reg, count - 1);
	*stat = s;
	return 0;
}

void tone_stat_free(struct tone_stat_buf **stat)
{
	struct tone_stat_buf *s = *stat;

	if (!s)
		return;
	*stat = NULL;
	private_kfree(s->vaddr);
	private_kfree(s);
}

void *tone_stat_filled(const struct tone_stat_buf *stat, u32 addr)
{
	int i;

	if (!stat)
		return NULL;
	/* Not behind the last one: with two sensors that is the other one's buffer. */
	for (i = 0; i < stat->count; i++) {
		void *buf = stat->vaddr + i * TONE_STAT_SIZE;

		if (addr == stat->paddr + i * TONE_STAT_SIZE) {
			private_dma_cache_sync(NULL, buf, TONE_STAT_SIZE, DMA_BIDIRECTIONAL);
			return buf;
		}
	}
	return NULL;
}

void tiziano_adr_get_data(const u32 *buf, u8 vi)
{
	const u32 *p = buf + 2;
	int row, col, i;

	/* four words a block, column by column */
	for (col = 0; col < ADR_COLS; col++) {
		for (row = 0; row < ADR_ROWS; row++, p += 4) {
			u32 *hist = &adr_block_hist[vi][(row * ADR_COLS + col) * 5];

			hist[0] = p[0] & 0xffff;
			hist[1] = p[0] >> 16;
			hist[2] = p[1] & 0xffff;
			hist[3] = p[1] >> 16;
			hist[4] = p[3] & 0xffff;
			adr_block_y[vi][row * ADR_COLS + col] = p[2] & 0xfffffff;
		}
	}

	/* the histogram: three counts of 21 bits in two words */
	for (i = 0; i < ADR_HIST_BINS; i += 3, p += 2) {
		adr_hist[vi][i] = p[0] & 0x1fffff;
		adr_hist[vi][i + 1] = (p[1] & 0x3ff) << 11 | p[0] >> 21;
		if (i + 2 < ADR_HIST_BINS)
			adr_hist[vi][i + 2] = p[1] >> 10 & 0x1fffff;
	}
}

/* Hand the hardware the curves. */
void tisp_adr_set_params(u8 vi)
{
	write_pairs(0x4390, min_kneepoint_y[vi], 10, 0xffffffff);
	system_reg_write(0x43a4, min_kneepoint_y[vi][10]);
	write_pairs(0x4354, ctc_kneepoint_y[vi], 8, 0xffffffff);
	system_reg_write(0x4364, ctc_kneepoint_y[vi][8]);
	write_pairs(0x4084, map_kneepoint_y[vi], ADR_MAPS * ADR_MAP_POINTS, 0xffffffff);
}

int tiziano_adr_interrupt_static(u8 vi)
{
	struct tisp_event event = { .id = ADR_EVENT };
	void *buf = tone_stat_filled(adr_buf_info[vi], system_reg_read(ADR_REG_STAT_ADDR));

	if (buf)
		tiziano_adr_get_data(buf, vi);

	tisp_event_push(vi, &event);
	return 1;
}

/* ---- the algorithm: curves from the histogram ---- */

#define ADR_POINT	10			/* fraction bits of most of the maths */

/*
 * Subtract from y1, the value at x1, the part of the rise dy over dx that lies
 * between x and x1.
 */
static s32 adr_before(s32 x, s32 x1, u32 dx, s32 y1, u32 dy)
{
	u32 slope = fix_point_div_32(ADR_POINT, dy << ADR_POINT, dx << ADR_POINT);

	return y1 - ((s32)(fix_point_mult2_32(ADR_POINT, slope, (x1 - x) << ADR_POINT) + 0x200) >>
		     ADR_POINT);
}

/* The line through (x0, y0) and (x1, y1) at x, measured from (x1, y1). */
static s32 adr_line(s32 x, s32 x0, s32 x1, s32 y0, s32 y1)
{
	if (y1 >= y0)
		return adr_before(x, x1, x1 - x0, y1, y1 - y0);
	return y1 * 2 - adr_before(x, x1, x1 - x0, y1, y0 - y1);
}

/* The same measured from (x0, y0), with other roundings. */
static s32 adr_line_from(s32 x, s32 x0, s32 x1, s32 y0, s32 y1)
{
	u32 slope = fix_point_div_32(ADR_POINT, abs(y1 - y0) << ADR_POINT, (x1 - x0) << ADR_POINT);
	s32 d = (s32)(fix_point_mult2_32(ADR_POINT, slope, (x - x0) << ADR_POINT) + 0x200) >>
		ADR_POINT;

	return y0 < y1 ? y0 + d : y0 - d;
}

int interpolate_adr_x8_y12(int x0, int x1, int y0, int y1, int x)
{
	int d = abs(y1 - y0) * (x - x0) * 1024 / (x1 - x0);

	return (y0 * 1024 + (y0 < y1 ? d : -d) + 512) / 1024;
}

/* "to" where the rising table "from" reaches v; both have 129 entries and start
 * at the origin, also if their first entry is above it. */
static s32 adr_table_lookup(const s16 *from, const s16 *to, s32 v, u32 point, u32 round)
{
	s32 from0, to0;
	u32 d;
	int i;

	for (i = 0; i < 129; i++)
		if (v < from[i])
			break;
	if (i == 129)
		return to[128];

	/* the original relied on the zero padding before the tables */
	from0 = i ? from[i - 1] : 0;
	to0 = i ? to[i - 1] : 0;
	d = fix_point_div_32(point, (to[i] - to0) << point, (from[i] - from0) << point);
	d = fix_point_mult2_32(point, d, (from[i] - v) << point);
	return to[i] - ((s32)(d + round) >> point);
}

/* The bin where the cumulative histogram is nearest to target; the sum of the
 * bins and their number if there are several. */
static void adr_nearest_bins(const s32 *prod, s32 target, s32 *sum, s32 *count)
{
	s32 best = 10000;
	int i;

	*sum = 0;
	*count = 0;
	for (i = 0; i < ADR_HIST_BINS; i++) {
		s32 d = abs(prod[i] - target);

		if (d < best) {
			best = d;
			*sum = i;
			*count = 1;
		} else if (d == best) {
			*sum += i;
			(*count)++;
		}
	}
}

/*
 * Move cur towards the gamma of the level that the share "target" of the pixels
 * does not exceed, by "strength" percent.  Unless "both" is 1 it is not raised.
 */
int subsection_map(int target, int cur, int strength, const s16 *gamma_x, const s16 *gamma_y,
		   const s32 *prod, int bin_size, u32 point, u32 gamma_point, int both)
{
	s32 sum, count, level, y, v = cur * 100;
	u32 round = (1 << gamma_point) / 2;

	adr_nearest_bins(prod, target, &sum, &count);
	sum = max(sum, 1);
	count = max(count, 1);
	level = fix_point_div_32(gamma_point, sum << gamma_point, count << gamma_point) + round;
	level = (level >> gamma_point) * bin_size - 1;

	y = adr_table_lookup(gamma_x, gamma_y, level, gamma_point, round);
	if (both == 1 || cur >= y)
		v += (y - cur) * strength;
	return (s32)(fix_point_div_32(point, v << point, 100 << point) + (1 << point) / 2) >> point;
}

/*
 * A curve for one strength.  Its middle point goes where half of the pixels are
 * darker, the others split the rest in halves.
 */
void subsection(s32 *out, int strength, const s16 *gamma_x, const s16 *gamma_y, const s32 *prod,
		int bin_size, u32 point, u32 gamma_point, int both)
{
#define ROUNDED(x)	((s32)((x) + 0x200) >> point)
#define HALF(v)		ROUNDED(fix_point_div_32(point, (v) << point, 2 << point))
#define MAP(share, v)	subsection_map(share, HALF(v), strength, gamma_x, gamma_y, prod,	\
				       bin_size, point, gamma_point, both)
#define LEVEL(v)	adr_table_lookup(gamma_y, gamma_x, v, point, 0x200)
	s32 y1, y2, y3, y4, share2, share4;
	u32 bin;

	out[0] = 0;
	out[8] = ADR_LEVEL_MAX;

	y4 = MAP(5000, ADR_LEVEL_MAX);
	out[4] = LEVEL(y4);

	/* The top levels round to bin 512, which is no share: prod has one entry more
	 * for this, see Tiziano_adr_fpga(). */
	bin = ROUNDED(fix_point_div_32(point, out[4] << point, bin_size << point));
	share4 = prod[bin];
	y2 = MAP(share4 / 2, y4);
	out[2] = LEVEL(y2);

	bin = ROUNDED(fix_point_div_32(point, out[2] << point, bin_size << point));
	share2 = prod[bin];
	y1 = MAP(share2 / 2, y2);
	out[1] = LEVEL(y1);

	y3 = MAP((share4 + share2) / 2, y4 + y2);
	out[3] = LEVEL(y3);

	if (out[4] + 3 >= ADR_LEVEL_MAX)
		out[4] = ADR_LEVEL_MAX - 4;
	out[5] = out[4] + 1;
	out[6] = out[4] + 2;
	out[7] = out[4] + 3;
#undef ROUNDED
#undef HALF
#undef MAP
#undef LEVEL
}

/* The levels that the given shares of the pixels do not exceed. */
void subsection_up(s32 *out, const s32 *share, const s32 *prod, int bin_size)
{
	s32 sum, count;
	int i;

	out[0] = 0;
	out[8] = ADR_LEVEL_MAX;
	for (i = 1; i < 8; i++) {
		adr_nearest_bins(prod, share[i], &sum, &count);
		out[i] = ((sum << 12) / max(count, 1) + 0x800) / 0x1000 * bin_size - 1;
	}
}

/* Mix "level" and "base": weight (of 1000) moves from the larger to the smaller. */
void subsection_light(const s32 *level, const s32 *base, int weight, s32 *out)
{
	int i;

	for (i = 0; i < ADR_BASE_POINTS; i++)
		out[i] = (max(level[i], base[i]) * 1000 - abs(base[i] - level[i]) * weight) / 1000;
}

/* ---- the algorithm ---- */

static const s32 adr_strength[ADR_STRENGTHS] = { 0, 30, 40, 50, 60, 70, 80, 100 };

/*
 * The curve for this strength from those for adr_strength[].  Between two of
 * them only the points 1 to 4 are set.
 */
static void adr_pick_curve(s32 *out, s32 curve[ADR_STRENGTHS][ADR_BASE_POINTS], int strength,
			   int (*line)(int x0, int x1, int y0, int y1, int x))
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
	for (k = 1; k <= 4; k++) {
		if (line)
			out[k] = line(adr_strength[i - 1], adr_strength[i], curve[i - 1][k],
				      curve[i][k], strength);
		else
			out[k] = adr_line_from(strength, adr_strength[i - 1], adr_strength[i],
					       curve[i - 1][k], curve[i][k]);
	}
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

/*
 * The colour curve: a->cut at the points px.  Below the first one it is level
 * or, with from_zero, goes to zero; then the last output point is left alone,
 * as in the original firmware.
 */
static void adr_ctc_curve(const struct tiziano_adr_fpga *a, const s32 *px, bool from_zero)
{
	const s32 *cut = a->cut;
	int i, k;

	for (i = 0; i < (from_zero ? ADR_CTC_POINTS - 1 : ADR_CTC_POINTS); i++) {
		s32 x = a->ctc_x[i];

		for (k = 0; k < ADR_BASE_POINTS; k++)
			if (x < px[k])
				break;
		if (k == ADR_BASE_POINTS)
			a->ctc_y[i] = cut[8];
		else if (k)
			a->ctc_y[i] = adr_line(x, px[k - 1], px[k], cut[k - 1], cut[k]);
		else if (!from_zero)
			a->ctc_y[i] = cut[0];
		else if (cut[0] >= 0)
			a->ctc_y[i] = adr_before(x, px[0], px[0], cut[0], cut[0]);
		else
			a->ctc_y[i] = cut[i];
	}
}

/* One of three brightness figures; mode 1: measured, 2: tuned, 3: mixed. */
static s32 adr_figure(int mode, s32 fixed, s32 measured, s32 tuned, s32 weight, int div)
{
	switch (mode) {
	case 1:
		return measured / div;
	case 2:
		return tuned;
	case 3:
		return (tuned * weight + measured / div * (256 - weight)) / 256;
	default:
		return fixed;
	}
}

/* The strength (percent) for a block: a Gauss curve around the centre. */
static s32 adr_block_strength(s32 mean, s32 centre, s32 low, s32 high, s32 gain)
{
	const u32 log2_e = 0x17154;		/* 16 fraction bits */
	s32 width = centre < mean ? high : low;
	s32 d = mean - centre;
	s32 e, s;

	d = min(d * d, 0x3ffffc);
	/* 2 ^ (d^2 / (2 width^2) * log2(e)) */
	e = fix_point_div_32(ADR_POINT, d << ADR_POINT, width * 2 * width * 1024);
	e = min_t(s32, fix_point_mult2_32(16, e << 6, log2_e), 0xeffff);
	s = fix_point_div_32(16, gain << 16, tisp_math_exp2(e, 16, 16));
	if (centre < mean)
		s >>= 16;
	else
		s = (((gain << 16) - s) >> 16) + gain;

	s = min(s, 10000);
	return (s32)(fix_point_div_32(ADR_POINT, s << ADR_POINT, 100 << ADR_POINT) + 0x200) >>
	       ADR_POINT;
}

/* Keep the slope up to point i within limit (16 fraction bits). */
static void adr_limit_slope(const s32 *x, s32 *y, int i, s32 limit)
{
	if (i == 0) {
		if (limit < (y[0] << 16) / x[0])
			y[0] = x[0] * limit / 0x10000;
	} else if (limit < (y[i] - y[i - 1]) * 0x10000 / (x[i] - x[i - 1])) {
		y[i] = ((x[i] - x[i - 1]) * limit + y[i - 1] * 0x10000) / 0x10000;
	}
}

/* Fade all curves into "no change" as the share of dark pixels grows. */
static void adr_fade_dark(const struct tiziano_adr_fpga *a)
{
	s32 start = a->map_mode[MM_DARK_START], end = a->map_mode[MM_DARK_END];
	/* the tuning file's index is not checked anywhere else */
	s32 share = adr_prod[min_t(u32, a->map_mode[MM_DARK_BIN], ADR_HIST_BINS - 1)];
	int i;

	if (share < start)
		return;
	for (i = 0; i < ADR_MAPS * ADR_MAP_POINTS; i++) {
		s32 x = a->map_x[i % ADR_MAP_POINTS], y = a->map_y[i];

		if (share > end)
			a->map_y[i] = x;
		else
			a->map_y[i] = (y * 1024 - (y - x) * (share - start) * 1024 / (end - start)) /
				      1024;
	}
}

void Tiziano_adr_fpga(struct tiziano_adr_fpga a)
{
	static const s32 share[ADR_BASE_POINTS] = {
		0, 1250, 2500, 3750, 5000, 6250, 7500, 8750, 10000,
	};
	static const s32 base[ADR_BASE_POINTS] = {
		0, 157, 350, 608, 1017, 1621, 2309, 3133, 4095,
	};
	const s32 *mm = a.map_mode, *bl = a.block_light;
	s32 *le = a.light_end;
	s32 curve[ADR_STRENGTHS][ADR_BASE_POINTS], px[ADR_BASE_POINTS], py[ADR_BASE_POINTS];
	s32 pixels, sum, mean, max_y, min_y, max_i, min_i, centre, low, high;
	int i, k, row, col;

	/* the histogram as shares of 10000 of the pixels it counts, one in four */
	pixels = max(bl[BL_WIDTH] * bl[BL_HEIGHT] / 4, 5120);
	sum = 0;
	for (i = 0; i < ADR_ROWS * ADR_COLS; i++)
		sum += a.block_y[i];
	mean = sum / pixels;
	le[LE_MEAN] = mean;

	sum = 0;
	for (i = 0; i < ADR_HIST_BINS; i++) {
		sum = min(sum + a.hist[i], pixels);
		adr_prod[i] = (sum << 8) / (pixels >> 8) * 10000 / 0x10000;
	}
	/* Not a share, but what follows the table in the original firmware, and
	 * subsection() reads it: the first count of the first inner block. */
	adr_prod[ADR_HIST_BINS] = a.block_hist[(ADR_COLS + 1) * 5];

	/* the inner blocks */
	for (row = 0; row < ADR_ROWS - 2; row++) {
		for (col = 0; col < ADR_COLS - 2; col++) {
			adr_block_y_24[row * 4 + col] = a.block_y[(row + 1) * ADR_COLS + col + 1];
		}
	}
	if (bl[BL_FOLD] == 1) {
		for (row = 0; row < ADR_ROWS; row++) {
			for (col = 0; col < ADR_COLS; col++) {
				int r = clamp(row, 1, ADR_ROWS - 2), c = clamp(col, 1, ADR_COLS - 2);

				if (r != row || c != col)
					adr_block_y_24[(r - 1) * 4 + c - 1] +=
						a.block_y[row * ADR_COLS + col];
			}
		}
	}

	max_y = 0;
	max_i = 0;
	min_y = ADR_LEVEL_MAX;
	min_i = 0;
	for (i = 0; i < ADR_MAPS; i++) {
		s32 y = adr_block_y_24[i] / (pixels / ADR_MAPS);

		block_mean_y[i] = y;
		if (y > max_y) {
			max_y = y;
			max_i = i;
		}
		if (y < min_y) {
			min_y = y;
			min_i = i;
		}
	}
	le[LE_MAX] = max_y * 1000 + max_i;
	le[LE_MIN] = min_y * 1000 + min_i;

	for (i = 0; i < ADR_STRENGTHS; i++)
		subsection(curve[i], adr_strength[i], a.gamma_x, a.gamma_y, adr_prod, 8, ADR_POINT, 16,
			   le[LE_BOTH_WAYS]);

	/* the two curves for the whole image */
	if (le[LE_SIMPLE] == 1) {
		s32 level[ADR_BASE_POINTS];

		subsection_up(level, share, adr_prod, 8);
		subsection_light(level, base, bl[BL_CTC_STRENGTH] * 10, px);
		px[0] = max(px[0], 0);
		adr_make_rising(px);
		adr_min_curve(&a, px);

		subsection_light(level, base, 0, px);
		adr_ctc_curve(&a, px, false);
	} else {
		memcpy(px, a.base, sizeof(px));
		/* Above 100 percent the original used stack garbage as a curve. */
		adr_pick_curve(px, curve, min(bl[BL_MIN_STRENGTH], 100), interpolate_adr_x8_y12);
		px[0] = max(px[0], 0);
		adr_make_rising(px);
		adr_min_curve(&a, px);

		memcpy(px, a.base, sizeof(px));
		adr_pick_curve(px, curve, bl[BL_CTC_STRENGTH], NULL);
		px[1] = max(px[1], 1);
		adr_make_rising(px);
		adr_ctc_curve(&a, px, true);
	}

	/* which brightness gets the full effect, and how fast it falls off */
	centre = adr_figure(bl[BL_CENTRE_MODE], bl[BL_CENTRE], mean, mm[MM_CENTRE],
			    mm[MM_CENTRE_WEIGHT], 1);
	if (le[LE_LIMIT] == 1)
		centre = min(max(centre, le[LE_CENTRE_MIN]), le[LE_CENTRE_MAX]);
	else
		centre = clamp(centre, 20, 4000);
	low = adr_figure(bl[BL_LOW_MODE], bl[BL_LOW], centre - min_y, mm[MM_LOW],
			 mm[MM_LOW_WEIGHT], 2);
	if (le[LE_LIMIT] == 1)
		low = min(max(low, le[LE_LOW_MIN]), le[LE_LOW_MAX]);
	else
		low = clamp(low, 20, 600);
	high = adr_figure(mm[MM_HIGH_MODE], mm[MM_HIGH], bl[BL_HIGH] + 200,
			  mm[MM_HIGH_MODE] == 2 ? bl[BL_HIGH] : mm[MM_HIGH],
			  mm[MM_HIGH_WEIGHT], 2);
	if (le[LE_LIMIT] == 1)
		high = min(max(high, le[LE_HIGH_MIN]), le[LE_HIGH_MAX]);
	else
		high = clamp(high, 20, 600);
	le[LE_CENTRE] = centre;
	le[LE_LOW] = low;
	le[LE_HIGH] = high;

	/* a curve for every block; px[5] to px[7] stay from block to block */
	memcpy(px, a.base, sizeof(px));
	py[0] = a.base[0];
	py[8] = a.base[8];
	for (i = 0; i < ADR_MAPS; i++) {
		s32 *y = a.map_y + i * ADR_MAP_POINTS;

		block_mean_y[i] = max(block_mean_y[i], 1);
		adr_pick_curve(px, curve, adr_block_strength(block_mean_y[i], centre, low, high,
							     le[LE_GAIN]), NULL);
		px[0] = max(px[0], 1);
		adr_make_rising(px);

		for (k = 1; k <= 4; k++)
			py[k] = py[k - 1] + max(bl[BL_STEP + k - 1], px[k] - px[k - 1]);

		for (k = 0; k < ADR_MAP_POINTS; k++) {
			y[k] = adr_curve_at(a.map_x[k], px, py);
			if (le[LE_SLOPE_LIMIT] == 1)
				adr_limit_slope(a.map_x, y, k, le[LE_SLOPE + k]);
		}
	}

	if (mm[MM_DARK] == 1)
		adr_fade_dark(&a);
}

/* Interpolate the tables over exposure for the current one. */
static void adr_update_ev(u8 vi)
{
	const u32 *ev = adr_ev_list_now[vi];
	u32 now = ev_now[vi];
	const u32 *centre = &param_adr_min_kneepoint_array[vi][1];
	const u32 *low = &param_adr_min_kneepoint_array[vi][14];
	const struct {
		u32 *to;
		const u32 *list;
	} by_ev[] = {
		{ &adr_map_mode_now[vi][MM_CENTRE], centre },
		{ &adr_map_mode_now[vi][MM_LOW], low },
		{ &adr_map_mode_now[vi][MM_HIGH], adr_blp2_list_now[vi] },
		{ &adr_light_end_now[vi][LE_GAIN], adr_ligb_list_now[vi] },
		{ &adr_block_light_now[vi][BL_STEP], adr_mapb1_list_now[vi] },
		{ &adr_block_light_now[vi][BL_STEP + 1], adr_mapb2_list_now[vi] },
		{ &adr_block_light_now[vi][BL_STEP + 2], adr_mapb3_list_now[vi] },
		{ &adr_block_light_now[vi][BL_STEP + 3], adr_mapb4_list_now[vi] },
	};
	int i, k;

	for (i = 0; i < 9; i++)
		if (now <= ev[i])
			break;

	for (k = 0; k < ARRAY_SIZE(by_ev); k++) {
		const u32 *list = by_ev[k].list;

		if (i == 0 || i == 9)
			*by_ev[k].to = list[i ? 8 : 0];
		else
			*by_ev[k].to = tone_interpolate(now, ev[i - 1], ev[i], list[i - 1], list[i]);
	}

	if (param_adr_tool_control_array[vi][TOOL_CTC_BY_EV] != 1)
		return;

	/* here the "gamma" table holds nine colour curves, three to 32 entries */
#define CTC_CURVE(n)	(&param_adr_gam_y_array[vi][(n) / 3 * 32 + (n) % 3 * 10])
	for (k = 0; k < ADR_CTC_POINTS; k++) {
		if (i == 0 || i == 9)
			adr_ctc_map2cut_y_now[vi][k] = CTC_CURVE(i ? 8 : 0)[k];
		else
			adr_ctc_map2cut_y_now[vi][k] = tone_interpolate(now, ev[i - 1], ev[i],
								    CTC_CURVE(i - 1)[k],
								    CTC_CURVE(i)[k]);
	}
#undef CTC_CURVE
}

/* Limit the change of the blocks' curves against the last frame. */
static void adr_smooth(u8 vi)
{
	u32 *tool = param_adr_tool_control_array[vi];
	u32 step = tool[TOOL_SMOOTH_STEP];
	int i, k;

	if (step > 512)
		step = 512;
	else if (step == 0 && tool[TOOL_SMOOTH_ZERO] != 9)
		step = 1;
	tool[TOOL_SMOOTH_STEP] = step;

	for (i = 0; i < ADR_MAPS; i++) {
		u32 *now = &map_kneepoint_y[vi][i * ADR_MAP_POINTS];
		u32 *last = &map_kneepoint_y_pre[vi][i * ADR_MAP_POINTS];
		s32 change = 0;

		for (k = 0; k < ADR_MAP_POINTS; k++) {
			s32 d = now[k] > last[k] ? now[k] - last[k] : last[k] - now[k];

			change = max(change, d);
		}

		for (k = 0; k < ADR_MAP_POINTS; k++) {
			u32 limit = ADR_LEVEL_MAX + 1 - ADR_MAP_POINTS + k;
			u32 v = now[k];

			if (step < change) {
				u32 part = (step << 21) / (u32)change;

				if (last[k] < v)
					v = last[k] + (s32)((v - last[k]) * part + (1 << 20)) / (1 << 21);
				else
					v = last[k] - (s32)((last[k] - v) * part + (1 << 20)) / (1 << 21);
			}
			now[k] = min(v, limit);
			last[k] = now[k];
		}
	}
}

int tiziano_adr_algorithm(u8 vi)
{
	struct tiziano_adr_fpga *a = &TizianoAdrFpgaStructMe[vi];

	if (ev_changed[vi] == 1) {
		ev_changed[vi] = 0;
		adr_update_ev(vi);
	}

	memcpy(min_kneepoint_x[vi], param_adr_min_kneepoint_array_def[vi], sizeof(min_kneepoint_x[vi]));
	memcpy(map_kneepoint_x[vi], param_adr_map_kneepoint_array[vi], sizeof(map_kneepoint_x[vi]));
	memcpy(ctc_kneepoint_x[vi], param_adr_ctc_kneepoint_array[vi], sizeof(ctc_kneepoint_x[vi]));

	a->ctc_x = (s32 *)ctc_kneepoint_x[vi];
	a->ctc_y = (s32 *)ctc_kneepoint_y[vi];
	a->min_x = (s32 *)min_kneepoint_x[vi];
	a->min_y = (s32 *)min_kneepoint_y[vi];
	a->map_x = (s32 *)map_kneepoint_x[vi];
	a->map_y = (s32 *)map_kneepoint_y[vi];
	a->hist = (s32 *)adr_hist[vi];
	a->block_y = (s32 *)adr_block_y[vi];
	a->block_hist = (s32 *)adr_block_hist[vi];
	a->base = (s32 *)adr_tm_base_lut[vi];
	a->gamma_x = (s16 *)param_adr_gam_x_array[vi];
	a->gamma_y = (s16 *)param_adr_gam_y_array_def[vi];
	a->cut = (s32 *)adr_ctc_map2cut_y_now[vi];
	a->map_mode = (s32 *)adr_map_mode_now[vi];
	a->light_end = (s32 *)adr_light_end_now[vi];
	a->block_light = (s32 *)adr_block_light_now[vi];
	Tiziano_adr_fpga(*a);

	if (param_adr_tool_control_array[vi][TOOL_SMOOTH] == 1)
		adr_smooth(vi);
	return 0;
}

int tisp_adr_process(u8 vi)
{
	tiziano_adr_algorithm(vi);
	return 0;
}

/* ---- set-up ---- */

/*
 * The number of table entries that the squared distance does not exceed, counted
 * from the end.  "unit" is that of the distance, in pixels.
 */
int tone_distance_class(int y, int x, int cy, int cx, const u32 *radius, int unit)
{
	int dy = abs(y - cy) / unit, dx = abs(x - cx) / unit;
	int i;

	for (i = 30; i >= 0; i--)
		if (dy * dy + dx * dx <= (int)radius[i])
			break;
	return i + 1;
}

/* vi is not used */
int tiziano_adr_5x5_param_distance(u8 vi, int y, int x, int cy, int cx, const u32 *radius)
{
	return tone_distance_class(y, x, cy, cx, radius, 8);
}

/* Mean of the i-th class, or the entry before if the class is empty. */
static void tone_mean_or_last(u32 *lut, const u32 *sum, const u32 *count, int i)
{
	int n = count[i];

	if (n)
		lut[i] = (int)(n / 2 + sum[i]) / n;
	else
		lut[i] = i ? lut[i - 1] : 0;
}

/*
 * Weights for the interpolation between blocks of w x h pixels: for each class
 * of distance to one block's centre the mean class of the distance to another.
 */
void tone_block_weights(const struct tone_weights *t, int w, int h, u32 size)
{
	static const u32 radius[31] = {
		33809, 24810, 20625, 17869, 15810, 14166, 12797, 11625, 10600, 9689, 8869, 8124,
		7440, 6810, 6225, 5678, 5166, 4684, 4229, 3798, 3388, 2998, 2625, 2269, 1928, 1600,
		1285, 981, 689, 406, 133,
	};
	int shift = t->unit == 8 ? 18 : 16;
	int cy[3], cx[3];
	int i, x, y;

	for (i = 0; i < 31; i++)
		t->radius[i] = ((u64)size * size * radius[i] + (1 << (shift - 1))) >> shift;
	for (i = 0; i < 3; i++) {
		cy[i] = i * h + ((h + 1) >> 1);
		cx[i] = i * w + ((w + 1) >> 1);
	}
	for (i = 0; i < ARRAY_SIZE(t->count); i++)
		memset(t->count[i], 0, 32 * sizeof(u32));
	for (i = 0; i < ARRAY_SIZE(t->sum); i++)
		memset(t->sum[i], 0, 32 * sizeof(u32));

#define DIST(row, col)	tone_distance_class(y, x, cy[row], cx[col], t->radius, t->unit)
	for (y = h * 2; y <= h * 3; y++) {
		for (x = w * 2; x <= w * 3; x++) {
			i = DIST(1, 1);
			t->count[0][i]++;
			t->sum[0][i] += DIST(0, 0);
			t->sum[1][i] += DIST(1, 0);
			t->sum[2][i] += DIST(0, 1);
			i = DIST(2, 1);
			t->count[1][i]++;
			t->sum[3][i] += DIST(2, 0);
			i = DIST(1, 2);
			t->count[2][i]++;
			t->sum[4][i] += DIST(0, 2);
		}
	}
#undef DIST

	for (i = 0; i < 32; i++) {
		tone_mean_or_last(t->lut[0], t->sum[0], t->count[0], i);
		tone_mean_or_last(t->lut[1], t->sum[1], t->count[0], i);
		tone_mean_or_last(t->lut[2], t->sum[2], t->count[0], i);
		tone_mean_or_last(t->lut[3], t->sum[3], t->count[1], i);
		tone_mean_or_last(t->lut[4], t->sum[4], t->count[2], i);
	}
}

/* Weights for an image size that has no ready table. */
int tiziano_adr_5x5_param(u8 vi)
{
	const struct tone_weights weights = {
		.unit = 8,
		.radius = param_adr_centre_w_dis_array_tmp[vi],
		.count = { adr_lut7_counter[vi], adr_lut8_counter[vi], adr_lut12_counter[vi] },
		.sum = { adr_lut1_value_sum[vi], adr_lut2_value_sum[vi], adr_lut6_value_sum[vi],
			 adr_lut3_value_sum[vi], adr_lut11_value_sum[vi] },
		.lut = { param_adr_weight_22_lut_array_tmp[vi],
			 param_adr_weight_12_lut_array_tmp[vi],
			 param_adr_weight_21_lut_array_tmp[vi],
			 param_adr_weight_02_lut_array_tmp[vi],
			 param_adr_weight_20_lut_array_tmp[vi] },
	};

	tone_block_weights(&weights, (width_def[vi] + 3) / 6, (height_def[vi] + 2) >> 2,
			   param_adr_tool_control_array[vi][TOOL_RADIUS]);
	return 0;
}

static void adr_select_params(u8 vi)
{
	bool wdr = adr_wdr_en[vi];

	adr_ctc_map2cut_y_now[vi] = wdr ? adr_ctc_map2cut_y_wdr[vi] : adr_ctc_map2cut_y[vi];
	adr_light_end_now[vi] = wdr ? adr_light_end_wdr[vi] : adr_light_end[vi];
	adr_block_light_now[vi] = wdr ? adr_block_light_wdr[vi] : adr_block_light[vi];
	adr_map_mode_now[vi] = wdr ? adr_map_mode_wdr[vi] : adr_map_mode[vi];
	adr_ev_list_now[vi] = wdr ? adr_ev_list_wdr[vi] : adr_ev_list[vi];
	adr_ligb_list_now[vi] = wdr ? adr_ligb_list_wdr[vi] : adr_ligb_list[vi];
	adr_mapb1_list_now[vi] = wdr ? adr_mapb1_list_wdr[vi] : adr_mapb1_list[vi];
	adr_mapb2_list_now[vi] = wdr ? adr_mapb2_list_wdr[vi] : adr_mapb2_list[vi];
	adr_mapb3_list_now[vi] = wdr ? adr_mapb3_list_wdr[vi] : adr_mapb3_list[vi];
	adr_mapb4_list_now[vi] = wdr ? adr_mapb4_list_wdr[vi] : adr_mapb4_list[vi];
	adr_blp2_list_now[vi] = wdr ? adr_blp2_list_wdr[vi] : adr_blp2_list[vi];
}

static void adr_write_weightlut(u32 reg, const u32 *lut)
{
	int i;

	for (i = 0; i < 32; i += 4)
		write_quad(reg + i, lut + i);
}

/* Eleven points and the base-2 logarithms of their distances. */
static void adr_write_kneepoints(u32 reg_x, u32 reg_log, const u32 *v)
{
	int i;

	write_pairs(reg_x, v, 10, 0xffffffff);
	system_reg_write(reg_x + 20, v[10]);
	for (i = 0; i < 3; i++)
		write_quad(reg_log + i * 4, v + 11 + i * 4);
}

int tiziano_adr_params_init(u8 vi)
{
	const u32 *p = param_adr_para_array[vi];
	const u32 *coc = param_adr_coc_adjust_array[vi];

	adr_select_params(vi);

	system_reg_write(0x4004, p[7] << 16 | p[0] << 4 | p[1]);
	write_pairs(0x4448, p + 2, 4, 0xffffffff);
	system_reg_write(0x4450, p[6]);
	write_pairs(0x402c, param_adr_centre_w_dis_array[vi], 30, 0xffffffff);
	system_reg_write(0x4068, param_adr_centre_w_dis_array[vi][30]);

	write_pairs(0x4340, param_adr_ctc_kneepoint_array[vi], 8, 0xffffffff);
	system_reg_write(0x4350, param_adr_ctc_kneepoint_array[vi][8]);
	write_pairs(0x4368, param_adr_ctc_kneepoint_array[vi] + 9, 8, 0xffffffff);
	adr_write_kneepoints(0x406c, 0x4334, param_adr_map_kneepoint_array[vi]);

	adr_write_weightlut(0x4294, param_adr_weight_20_lut_array[vi]);
	adr_write_weightlut(0x42b4, param_adr_weight_02_lut_array[vi]);
	adr_write_weightlut(0x42d4, param_adr_weight_12_lut_array[vi]);
	adr_write_weightlut(0x4314, param_adr_weight_22_lut_array[vi]);
	adr_write_weightlut(0x42f4, param_adr_weight_21_lut_array[vi]);
	adr_write_kneepoints(0x4378, 0x43a8, param_adr_min_kneepoint_array_def[vi]);

	write_pairs(0x43b4, param_adr_coc_kneepoint_y1_array[vi], 12, 0xffffffff);
	write_pairs(0x43cc, param_adr_coc_kneepoint_y2_array[vi], 12, 0xffffffff);
	write_pairs(0x43e4, param_adr_coc_kneepoint_y3_array[vi], 12, 0xffffffff);
	write_pairs(0x43fc, param_adr_coc_kneepoint_y4_array[vi], 12, 0xffffffff);
	write_pairs(0x4414, param_adr_coc_kneepoint_y5_array[vi], 12, 0xffffffff);
	write_pairs(0x442c, coc, 4, 0xffffffff);
	system_reg_write(0x4434, coc[4]);
	write_pairs(0x4438, coc + 5, 4, 0xffffffff);
	system_reg_write(0x4440, coc[9]);
	write_quad(0x4444, coc + 10);
	write_pairs(0x4484, param_adr_stat_block_hist_diff_array[vi], 4, 0xffffffff);

	adr_block_light[vi][BL_WIDTH] = width_def[vi];
	adr_block_light[vi][BL_HEIGHT] = height_def[vi];
	adr_block_light_wdr[vi][BL_WIDTH] = width_def[vi];
	adr_block_light_wdr[vi][BL_HEIGHT] = height_def[vi];
	return 0;
}

/* The sensor vi is next: give the hardware its buffers, curves and parameters. */
int tisp_adr_all_reg_cfg(u8 vi)
{
	tone_stat_write_addr(adr_buf_info[vi], ADR_REG_STAT_CTRL);
	tisp_adr_set_params(vi);
	tiziano_adr_params_init(vi);
	return 0;
}

/* Turn the gamma curve into the base curve: the levels that it maps to nine
 * equally spaced ones. */
int tiziano_adr_gamma_refresh(u8 vi)
{
	const u16 *x = param_adr_gam_x_array[vi], *y = param_adr_gam_y_array_def[vi];
	u32 *out = histSub_4096_out[vi];
	int i, k;

	tisp_push_gamma_for_adr(vi, param_adr_gam_y_array_def[vi]);

	for (i = 0; i < 9; i++) {
		u32 v = histSub_4096[vi][i];

		for (k = 0; k < 129; k++)
			if (v <= y[k])
				break;
		if (k == 0)
			out[i] = x[0];
		else if (k == 129)
			out[i] = x[128];
		else
			out[i] = tone_interpolate(v, y[k - 1], y[k], x[k - 1], x[k]);
		adr_tm_base_lut[vi][i] = out[i];
	}
	for (i = 0; i < 8; i++)
		histSub_4096_diff[vi][i] = out[i + 1] - out[i];
	return 0;
}

/* Take all tables from "from", but not our own radius and maybe not the weights. */
static void adr_load_params(u8 vi, const void *from, bool weights)
{
	u32 radius = param_adr_tool_control_array[vi][TOOL_RADIUS];
	int i;

	for (i = 0; i < ADR_PARAM_COUNT; i++) {
		const struct tone_param *p = &adr_params[i];

		if (weights || !adr_is_weight(p->data))
			memcpy(tone_table(p->data, vi, p->size), from, p->size);
		from += p->size;
	}
	param_adr_tool_control_array[vi][TOOL_RADIUS] = radius;
}

int tiziano_adr_params_refresh(u8 vi)
{
	const struct tisp_tuning *t = tparamsP[vi];
	u32 manual;

	if (!t)				/* no tisp_init() yet: was not checked */
		return -1;

	manual = t->adr_tool_control_array[TOOL_MANUAL_WEIGHTS];
	adr_load_params(vi, (const u8 *)t + offsetof(struct tisp_tuning, adr_para_array),
			manual == 1);
	if (manual > 1) {
		isp_printf(2, "ADR TOOL CTL[0] overflow!!!\n");
		return -1;
	}
	if (!manual)
		adr_use_own_weights(vi);

	if (adr_ratio[vi] != 128)
		tisp_s_adr_str_internal(vi, adr_ratio[vi]);
	tiziano_adr_gamma_refresh(vi);
	ev_changed[vi] = 1;
	return 0;
}

int tiziano_adr_dn_params_refresh(u8 vi)
{
	tiziano_adr_params_refresh(vi);
	tiziano_adr_params_init(vi);
	return 0;
}

/* The registers follow when it is the sensor's turn. */
int tisp_adr_wdr_en(u8 vi, int enable)
{
	adr_wdr_en[vi] = enable;
	adr_select_params(vi);
	return tiziano_adr_params_refresh(vi);
}

/* Four buffers in turn for a sensor that is alone. */
int tisp_adr_malloc_cfg(int vi)
{
	return tone_stat_alloc(&adr_buf_info[vi], TONE_STAT_BUFS, ADR_REG_STAT_CTRL);
}

/* One buffer for each of two sensors. */
int tisp_adr_multi_sensor_malloc_cfg(int vi)
{
	return tone_stat_alloc(&adr_buf_info[vi], 1, ADR_REG_STAT_CTRL);
}

void tisp_adr_deinit(u8 vi)
{
	tone_stat_free(&adr_buf_info[vi]);
}

static u32 round_down_even(u32 v)
{
	return v & ~1;
}

/* "single" is 1 if the sensor has the hardware for itself. */
int tisp_adr_init(u8 vi, u32 width, u32 height, u8 single)
{
	static const struct {
		u16 width, height;
		const u32 *weights[ARRAY_SIZE(adr_weights)];
	} known[] = {
#define ADR_KNOWN(w, h, weight, size)							\
		{ w, h, { param_adr_centre_w_dis_array_tmp_##size[0],			\
			  param_adr_##weight##_20_lut_array_tmp_##size[0],		\
			  param_adr_##weight##_02_lut_array_tmp_##size[0],		\
			  param_adr_##weight##_12_lut_array_tmp_##size[0],		\
			  param_adr_##weight##_22_lut_array_tmp_##size[0],		\
			  param_adr_##weight##_21_lut_array_tmp_##size[0] } }
		ADR_KNOWN(1920, 1080, weight, 1080P),
		ADR_KNOWN(2304, 1296, weight, 3M),
		ADR_KNOWN(2592, 1944, weight, 5M),
		ADR_KNOWN(2560, 1440, weight, 4M),
		ADR_KNOWN(2560, 1920, weight, 5MA),
		ADR_KNOWN(1280, 720, weight, 720P),
		ADR_KNOWN(1728, 972, weigth, 1728_972),
		ADR_KNOWN(1080, 1440, weigth, 1080_1440),
		ADR_KNOWN(1072, 1440, weigth, 1072_1440),
	};
	/* the image has 4 x 6 curves, the statistics blocks are smaller */
	u32 h = round_down_even(height >> 2), w = round_down_even(width / 6);
	u32 margin_y = max(round_down_even(h >> 2), 20u);
	u32 margin_x = max(round_down_even(w >> 2), 20u);
	u32 *tool = param_adr_tool_control_array[vi];
	int i, k, ret;

	if (single == 1)
		ret = tisp_adr_malloc_cfg(vi);
	else
		ret = tisp_adr_multi_sensor_malloc_cfg(vi);
	if (ret)
		return ret;

	adr_block_light[vi][BL_WIDTH] = width;
	adr_block_light[vi][BL_HEIGHT] = height;
	width_def[vi] = width;
	height_def[vi] = height;

	system_reg_write(0x4000, h << 16 | w);
	system_reg_write(0x4010, h << 16);
	system_reg_write(0x4014, (h * 3) << 16 | h * 2);
	system_reg_write(0x4018, height);
	system_reg_write(0x401c, w << 16);
	system_reg_write(0x4020, (w * 3) << 16 | w * 2);
	system_reg_write(0x4024, (w * 5) << 16 | w * 4);
	system_reg_write(0x4028, width);
	system_reg_write(0x4454, (height - margin_y) << 16 | margin_y);
	system_reg_write(0x4458, (width - margin_x) << 16 | margin_x);

	tiziano_adr_params_refresh(vi);
	tool[TOOL_RADIUS] = (min((h + 1) >> 1, (w + 1) >> 1) * 3 + 1) >> 1;

	for (i = 0; i < ARRAY_SIZE(known); i++)
		if (width == known[i].width && height == known[i].height)
			break;
	if (i < ARRAY_SIZE(known)) {
		for (k = 0; k < ARRAY_SIZE(adr_weights); k++) {
			u32 size = adr_weights[k].size;

			memcpy(tone_table(adr_weights[k].own, vi, size),
			       tone_table(known[i].weights[k], vi, size), size);
		}
	} else {
		tiziano_adr_5x5_param(vi);
	}
	if (tool[TOOL_MANUAL_WEIGHTS] == 0)
		adr_use_own_weights(vi);

	system_irq_func_set(vi, ADR_IRQ, tiziano_adr_interrupt_static);
	tisp_event_set_cb(vi, ADR_EVENT, tisp_adr_process);
	return 0;
}

/* ---- parameters and strength ---- */

int tisp_adr_param_array_get(u8 vi, void *buf, int *size)
{
	if (!tisp_vi_valid(vi))		/* was not checked */
		return -EINVAL;

	tone_params_store(adr_params, ADR_PARAM_COUNT, vi, buf, size);
	return 0;
}

/*
 * The original firmware takes the switches from four times their offset in the
 * message, far behind its end (but within the buffer), and so does this.
 */
#define ADR_MSG_TOOL_CONTROL	(2200 * 4)

int tisp_adr_param_array_set(u8 vi, void *buf)
{
	const u32 *from = buf + ADR_MSG_TOOL_CONTROL;
	u32 *tool;
	int i;

	if (!tisp_vi_valid(vi))		/* was not checked */
		return -EINVAL;

	adr_load_params(vi, buf, true);
	tool = param_adr_tool_control_array[vi];
	for (i = 0; i < ARRAY_SIZE(param_adr_tool_control_array[vi]); i++)
		if (i != TOOL_RADIUS)
			tool[i] = from[i];
	if (tool[TOOL_MANUAL_WEIGHTS] == 0)
		adr_use_own_weights(vi);
	ev_changed[vi] = 1;
	return 0;
}

int tisp_g_adr_str_internal(u8 vi, u32 *strength)
{
	if (!tisp_vi_valid(vi))		/* was not checked */
		return -EINVAL;

	*strength = adr_ratio[vi];
	return 0;
}

/* Scale the least heights of the curves' parts: 128 is the tuned value. */
int tisp_s_adr_str_internal(u8 vi, u32 strength)
{
	static const u32 most[4] = { 400, 500, 600, 600 };
	const struct tisp_tuning *t;
	const u32 *tuned[4];
	u32 *now[4];
	int i, k;

	if (!tisp_vi_valid(vi))		/* was not checked */
		return -EINVAL;

	adr_ratio[vi] = strength;
	t = tparamsP[vi];
	if (!t)				/* tiziano_adr_params_refresh() does the rest */
		return 0;

	tuned[0] = adr_wdr_en[vi] ? t->adr_mapb1_list_wdr : t->adr_mapb1_list;
	tuned[1] = adr_wdr_en[vi] ? t->adr_mapb2_list_wdr : t->adr_mapb2_list;
	tuned[2] = adr_wdr_en[vi] ? t->adr_mapb3_list_wdr : t->adr_mapb3_list;
	tuned[3] = adr_wdr_en[vi] ? t->adr_mapb4_list_wdr : t->adr_mapb4_list;
	now[0] = adr_mapb1_list_now[vi];
	now[1] = adr_mapb2_list_now[vi];
	now[2] = adr_mapb3_list_now[vi];
	now[3] = adr_mapb4_list_now[vi];

	for (i = 0; i < 9; i++) {
		for (k = 0; k < 4; k++) {
			u32 v = tuned[k][i];

			if (strength > 128)
				v += ((v < most[k] ? most[k] - v : 0) * (strength - 128)) >> 7;
			else
				v = (strength * v) >> 7;
			now[k][i] = max(v, histSub_4096_diff[vi][k]);
		}
	}
	ev_changed[vi] = 1;
	return 0;
}
