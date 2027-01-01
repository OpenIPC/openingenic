/*
 * WDR, wide dynamic range: fusion of a long and a short exposure.  From the
 * histograms of both the driver derives, every frame, the tables that map the
 * long exposure's levels to the short one's, the thresholds that tell motion
 * from noise, and the curve of the fusion weights.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-tone.h"

#define WDR_PARAM_ID		TISP_ID_wdr_para_array	/* the first table, see wdr_params[] */

#define WDR_IRQ			11
#define WDR_EVENT		11
#define WDR_STAT_SIZE		0x2000		/* one of the four statistics buffers */
#define WDR_STAT_ROW		0x400		/* it holds eight rows */
#define WDR_STAT_ROW_USED	0x204
#define WDR_REG_STAT_ADDR	0x2680

#define WDR_HIST_BINS		256
#define WDR_MAP_POINTS		81
#define WDR_LEVELS		27		/* thresholds; 26 steps between them */
#define WDR_STEPS		(WDR_LEVELS - 1)
#define WDR_CURVE_POINTS	33
#define WDR_CURVE_MAX		256
#define WDR_THR_MAX		1200
#define WDR_RANGE_ONE		0x10000
#define WDR_ZONES		225

/* param_wdr_tool_control_array: switches */
enum {
	TOOL_MODE,			/* 1, 2, 3, 8, 9: presets for tests */
	TOOL_RADIUS = 2,		/* ours, not from the tuning file */
	TOOL_CURVE = 4,			/* 1: a line, 9: the default curve */
	TOOL_CURVE_FIRST,
	TOOL_CURVE_LAST,
	TOOL_GAMMA,			/* 0: the gamma module's, 1: linear */
	TOOL_RATIO_SUB_EN,
	TOOL_RATIO_SUB,
	TOOL_RATIO,			/* out: long / short, 12 fraction bits */
	TOOL_RATIO_USED,		/* out */
	TOOL_RATIO_BY_EV,		/* 1: ratio from the tables over exposure */
	TOOL_CURVE_BY_MEAN,		/* 1: curve by brightness, not by exposure */
};

/*
 * param_wdr_gam_y_array is no gamma curve: word 0 chooses how the fusion curve
 * is made, the others are tuning for that.
 */
enum {
	CURVE_MODE,			/* 1: two parts, 2: three parts, else tuned */
	CURVE_TABLE,			/* mode 1: three words for each exposure */
	CURVE_MEAN = 30,		/* out: mean of the brightest zones */
	CURVE_LOW,			/* mode 1: the value left of the bend */
};

/* param_wdr_weightLUT21_array: its end is used for the brightness filter */
enum {
	MEAN_LIMIT_EN = 28,		/* 1: limit the change from frame to frame */
	MEAN_LIMIT,
	MEAN_ZONES = 31,		/* how many of the brightest zones count: 4 to 8 */
};

/* param_wdr_degost_para_array */
#define DEGHOST_WEIGHT		12

/* param_ratioPara_software_in_array */
enum {
	EXP_SHORT,			/* exposure times, from the AE */
	EXP_LONG,
	EXP_RATIO_POSITIVE,		/* limits of long * 128 / short */
	EXP_RATIO_LOW,
	EXP_RATIO_2,
	EXP_RATIO_1_MIN,
	EXP_RATIO_1_MAX,
};

/* param_xy_pix_low_software_in_array */
enum {
	PIX_DARK,			/* dark pixels: x0, x1, y0, y1 of a line */
	PIX_BLEND_MIN = 4,		/* the map's variance: x0, x1 */
	PIX_BLEND_MAX,
	PIX_BLEND_Y0,			/* share of the last map, of 16 */
	PIX_BLEND_Y1,
	PIX_WEIGHT_MIN,			/* the same for the deghost weight */
	PIX_WEIGHT_MAX,
	PIX_WEIGHT_Y0,
	PIX_WEIGHT_Y1,
	PIX_BLEND_EN,
	PIX_WEIGHT_EN,
	PIX_WEIGHT,
	PIX_MAP_LIMIT,			/* the map is judged up to here */
	PIX_DEGHOST_BY_EV,
	PIX_DEGHOST_BY_CHANGE,
	PIX_CHANGE_MAX,
	PIX_CHANGE_MIN,
	PIX_SHORT_MAX,			/* the short exposure time */
	PIX_SHORT_MIN,
};

/* param_motionThrPara_software_in_array */
enum {
	MOTION_STEP_MAX,
	MOTION_RANGE,
	MOTION_CAP_AT,
	MOTION_CAP_LOW,
	MOTION_CAP_HIGH,
	MOTION_BIAS,
	MOTION_LOW_FIRST,
	MOTION_HIGH_FIRST,
	MOTION_HIGH_MUL,
	MOTION_HIGH_DIV,
	MOTION_2_MUL,
	MOTION_2_DIV,
	MOTION_HIGH_COUNT,
	MOTION_PART_1,
	MOTION_PART_2,
	MOTION_EXP_1,
	MOTION_EXP_2,
};

/* param_thrPara_software_in_array: the base threshold over the exposure time */
enum {
	THR_SUB_0,
	THR_DIV_0,
	THR_ADD_1,
	THR_DIV_1,
	THR_MUL_2,
	THR_ADD_3,
	THR_SUB_3,
	THR_DIV_3,
	THR_MUL_3 = 11,
	THR_RATIO = 13,
	THR_EXP_2,
	THR_EXP_3,
	THR_LAST,
	THR_STEP_1,
	THR_STEP_2,
	THR_STEP_3,
};

/* Everything Tiziano_wdr_fpga() reads and writes, passed by value. */
struct tiziano_wdr_fpga {
	const s32 *mode;		/* param_computerModle: four switches */
	s32 *deviation;
	const s32 *ratio;
	const s32 *x_thr;
	const s32 *y_thr;
	const s32 *thr;
	s32 *pix;
	const s32 *motion;
	s32 *normal;			/* 26 steps between the thresholds */
	const s32 *normal1;
	const s32 *normal2;
	s32 *normal_min;
	s32 *normal_exposure;
	s32 *low;
	s32 *high;
	const s32 *hist0[3];		/* long exposure: R, G, B */
	const s32 *hist1[3];		/* short */
	s32 *map_r;
	s32 *map_b;
	s32 *map_g;
	const s32 *label;		/* 27 levels */
	s32 *label_shift;
	s32 *thr_all;			/* 27 thresholds */
	s32 *range;			/* and their reciprocals */
	const s32 *detail_range;
	s32 *detail;
};

/* ---- tuning ---- */

u32 param_wdr_para_array[10] = {
	1, 0, 4095, 1, 7200, 8191, 2330, 2048, 0, 2000,
};
u32 param_wdr_weightLUT20_array[32];
u32 param_wdr_weightLUT02_array[32];
u32 param_wdr_weightLUT12_array[32];
u32 param_wdr_weightLUT22_array[32];
u32 param_wdr_weightLUT21_array[32];
u32 param_wdr_gam_y_array[33];
u32 param_wdr_w_point_weight_x_array[4] = {
	256, 512, 1024, 1536,
};
u32 param_wdr_w_point_weight_y_array[4] = {
	12, 81, 1162, 3235,
};
u32 param_wdr_w_point_weight_pow_array[3] = {
	8, 9, 9,
};
u32 param_fusion1_cure_y_array[33] = {
	35, 39, 44, 49, 55, 61, 68, 75, 83, 91, 99, 108, 117, 126, 136, 145, 155, 164,
	174, 183, 193, 201, 210, 218, 225, 232, 238, 243, 247, 251, 253, 255, 255,
};
u32 param_wdr_detail_th_w_array[7] = {
	0, 0, 8, 64, 64, 1, 8000,
};
u32 param_wdr_contrast_t_y_mux_array[5] = {
	4096, 4096, 4096, 4096, 4096,
};
u32 param_wdr_ct_cl_para_array[4] = {
	0, 4095, 1024, 1024,
};
u32 param_centre5x5_w_distance_array[31];
u32 param_wdr_stat_para_array[7] = {
	7200, 1000, 2000, 3000, 1000, 2000, 3000,
};
u32 param_wdr_degost_para_array[13] = {
	13, 127, 1, 2, 1, 4000, 2000, 4000, 0, 171, 256, 16, 1,
};
u32 param_wdr_darkLable_array[5] = {
	0, 4, 8, 12, 16,
};
u32 param_wdr_darkLableN_array[4] = {
	2, 2, 2, 2,
};
u32 param_wdr_darkWeight_array[5] = {
	0, 4, 8, 12, 16,
};
u32 param_wdr_thrLable_array[27] = {
	0, 31, 63, 95, 127, 191, 255, 383, 511, 639, 767, 895, 1023, 1151, 1279, 1407,
	1535, 1663, 1791, 1919, 2047, 2175, 2303, 2431, 2559, 2687, 2815,
};
u32 param_computerModle_software_in_array[4] = {
	1, 0, 0, 0,
};
u32 param_deviationPara_software_in_array[5] = {
	0, 10, 35, 9, 20,
};
u32 param_ratioPara_software_in_array[7] = {
	1346, 1346, 640, 256, 256, 320, 384,
};
u32 param_x_thr_software_in_array[4] = {
	10, 96, 240, 512,
};
u32 param_y_thr_software_in_array[4] = {
	7, 5, 15, 25,
};
u32 param_thrPara_software_in_array[20] = {
	26, 4, 30, 5, 5, 50, 150, 64, 200, 150, 8, 6, 6, 5, 800, 2048, 9000, 4, 75, 4,
};
u32 param_xy_pix_low_software_in_array[22] = {
	35, 150, 8, 16, 500, 1000, 1, 13, 500, 1500, 32, 0, 1, 0, 32, 230, 1, 1, 1000,
	500, 130, 100,
};
u32 param_motionThrPara_software_in_array[17] = {
	15, 3, 800, 2047, 2047, 3, 4, 36, 2, 1, 1, 2, 10, 3, 5, 100, 500,
};
u32 param_d_thr_normal_software_in_array[26] = {
	31, 32, 32, 32, 64, 64, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
	128, 128, 128, 128, 128, 128, 128, 128, 128,
};
u32 param_d_thr_normal1_software_in_array[26] = {
	31, 32, 8, 8, 16, 16, 16, 32, 32, 32, 32, 64, 64, 64, 64, 128, 128, 128, 128,
	128, 128, 128, 128, 128, 128, 128,
};
u32 param_d_thr_normal2_software_in_array[26] = {
	31, 32, 4, 4, 8, 8, 8, 16, 16, 16, 16, 32, 32, 32, 32, 128, 128, 128, 128, 128,
	128, 128, 128, 128, 128, 128,
};
u32 param_d_thr_normal_min_software_in_array[26] = {
	1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36, 38, 40,
	42, 44, 46, 50, 60,
};
u32 param_multiValueLow_software_in_array[26] = {
	100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100, 1200, 1300, 1400,
	1500, 1600, 1700, 1800, 1900, 2000, 2000, 2047, 2047, 2047, 2047, 2047,
};
u32 param_multiValueHigh_software_in_array[26] = {
	2000, 2000, 2000, 2000, 2000, 2000, 2000, 2000, 2000, 2000, 2000, 2000, 2000,
	2000, 2000, 2000, 2000, 2000, 2000, 2000, 2047, 2047, 2047, 2047, 2047, 2047,
};
u32 param_d_thr_2_software_in_array[26] = {
	31, 16, 16, 16, 32, 32, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
	64, 64, 64, 64, 64, 64,
};
u32 param_wdr_detial_para_software_in_array[8] = {
	340, 20, 20, 440, 20, 20, 12, 0,
};
u32 wdr_thrAll_software_out[27] = {
	74, 82, 90, 120, 130, 186, 187, 406, 562, 750, 970, 1222, 1506, 1822, 2047,
	2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047,
};
u32 param_wdr_dbg_out_array[2];
u32 wdr_ev_list[9] = {
	100, 500, 1000, 1500, 2000, 2500, 3500, 4500, 5500,
};
u32 wdr_weight_b_in_list[9] = {
	7200, 7200, 7200, 7200, 7200, 7200, 7200, 7200, 7200,
};
u32 wdr_weight_p_in_list[9] = {
	7200, 7200, 7200, 7200, 7200, 7200, 7200, 7200, 7200,
};
u32 wdr_ev_list_deghost[9] = {
	500, 1000, 1500, 2000, 2500, 3000, 3500, 4000, 4500,
};
u32 wdr_weight_in_list_deghost[9] = {
	16, 16, 16, 16, 16, 12, 8, 4, 0,
};
u32 wdr_detail_w_in0_list[9];
u32 wdr_detail_w_in1_list[9];
u32 wdr_detail_w_in2_list[9] = {
	32, 32, 32, 32, 32, 32, 32, 32, 32,
};
u32 wdr_detail_w_in3_list[9] = {
	64, 64, 64, 64, 64, 64, 64, 64, 64,
};
u32 wdr_detail_w_in4_list[9] = {
	64, 64, 64, 64, 64, 64, 64, 64, 64,
};
u32 param_wdr_priv_array[16];
u32 param_wdr_tool_control_array[14] = {
	0, 0, 81, 90, 0, 0, 256, 0, 0, 4, 0, 0, 0, 0,
};

/* weights and gamma for the hardware */
u32 param_wdr_weightLUT20_array_def[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
};
u32 param_wdr_weightLUT02_array_def[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
};
u32 param_wdr_weightLUT12_array_def[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1,
};
u32 param_wdr_weightLUT22_array_def[32];
u32 param_wdr_weightLUT21_array_def[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2,
};
u32 param_centre5x5_w_distance_array_def[31] = {
	2902, 2129, 1770, 1534, 1357, 1216, 1098, 998, 910, 832, 761, 697, 639, 585,
	534, 487, 443, 402, 363, 326, 291, 257, 225, 195, 165, 137, 110, 84, 59, 35,
	11,
};
u32 param_wdr_gam_y_array_def[33] = {
	0, 426, 794, 1101, 1369, 1587, 1768, 1923, 2055, 2164, 2266, 2375, 2488, 2596,
	2697, 2795, 2889, 2981, 3069, 3154, 3237, 3318, 3397, 3474, 3549, 3622, 3694,
	3764, 3833, 3900, 3967, 4032, 4095,
};
u16 wdr_gam_y129_array[129];
u32 wdr_gam_y33_array[33];
u32 fusion1_cure_y_tmp[33] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 24, 36, 48, 60, 72, 84, 96, 108, 120, 132,
	144, 156, 168, 180, 192, 204, 216, 228, 240, 252, 256,
};

/* ---- results of Tiziano_wdr_fpga ---- */

u32 wdr_mapR_software_out[81] = {
	21, 96, 176, 256, 352, 432, 512, 576, 656, 736, 800, 880, 960, 1056, 1152,
	1248, 1328, 1488, 1664, 1824, 2000, 2176, 2352, 2528, 2688, 3024, 3344, 3616,
	3824, 4000, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080,
	4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080,
	4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080,
	4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080,
	4080,
};
u32 wdr_mapG_software_out[81] = {
	21, 96, 176, 256, 352, 432, 512, 592, 672, 752, 832, 912, 992, 1072, 1168,
	1248, 1344, 1504, 1664, 1840, 2000, 2176, 2352, 2528, 2672, 3008, 3312, 3552,
	3792, 3952, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016,
	4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016,
	4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016,
	4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016, 4016,
	4016,
};
u32 wdr_mapB_software_out[81] = {
	0, 80, 176, 240, 320, 416, 496, 560, 640, 736, 816, 896, 992, 1072, 1152, 1248,
	1328, 1504, 1664, 1824, 2000, 2176, 2368, 2528, 2704, 3056, 3344, 3616, 3872,
	4048, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080,
	4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080,
	4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080,
	4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080, 4080,
};
u32 wdr_thrLableN_software_out[26] = {
	5, 5, 5, 5, 6, 6, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
};
u32 wdr_thrRangeK_software_out[27] = {
	650, 599, 546, 410, 378, 264, 263, 121, 87, 66, 51, 40, 33, 27, 24, 24, 24, 24,
	24, 24, 24, 24, 24, 24, 24, 24, 24,
};
u32 wdr_detial_para_software_out[9] = {
	340, 1789, 22375, 340, 1789, 22375, 340, 1789, 22375,
};

/* ---- state ---- */

u32 wdr_hist_R0[256];
u32 wdr_hist_G0[256];
u32 wdr_hist_B0[256];
u32 wdr_hist_R1[256];
u32 wdr_hist_G1[256];
u32 wdr_hist_B1[256];
u32 wdr_hist_y0_num[3];
u32 wdr_hist_y1_num[3];
u32 wdr_point_y_sum[4];
u32 wdr_hist_Y0[256];
u32 wdr_hist_Y1[256];
u32 wdr_block_mean0[225];
u32 wdr_block_mean1[225];
u32 wdr_block_mean1_max[8];
u32 wdr_block_mean1_end;
u32 wdr_block_mean1_end_old;
u32 wdr_block_mean1_th;

u32 wdr_lut7_counter[32];
u32 wdr_lut8_counter[32];
u32 wdr_lut12_counter[32];
u32 wdr_lut1_value_sum[32];
u32 wdr_lut2_value_sum[32];
u32 wdr_lut3_value_sum[32];
u32 wdr_lut6_value_sum[32];
u32 wdr_lut11_value_sum[32];

u32 width_wdr_def;
u32 height_wdr_def;
u32 wdr_ev_now;
u32 wdr_ev_old;
u32 wdr_ev_changed;
u32 wdr_ev_changed_deghost;
u32 wdr_ev_out_list[7];
u32 wdr_s2l_ratio;
u32 wdr_exp_ratio_def;
u32 wdr_para_array4;
u32 wdr_para_array5;
u32 wdr_para_init_div4;
u32 wdr_para_init_div5;
u32 wdr_count;
u32 time_short;

struct tiziano_wdr_fpga TizianoWdrFpgaStructMe;

/* Every table by parameter id. */
static const struct tone_param wdr_params[] = {
	TONE_PARAM(param_wdr_para_array),
	TONE_PARAM(param_wdr_weightLUT20_array),
	TONE_PARAM(param_wdr_weightLUT02_array),
	TONE_PARAM(param_wdr_weightLUT12_array),
	TONE_PARAM(param_wdr_weightLUT22_array),
	TONE_PARAM(param_wdr_weightLUT21_array),
	TONE_PARAM(param_wdr_gam_y_array),
	TONE_PARAM(param_wdr_w_point_weight_x_array),
	TONE_PARAM(param_wdr_w_point_weight_y_array),
	TONE_PARAM(param_wdr_w_point_weight_pow_array),
	TONE_PARAM(param_fusion1_cure_y_array),
	TONE_PARAM(param_wdr_detail_th_w_array),
	TONE_PARAM(param_wdr_contrast_t_y_mux_array),
	TONE_PARAM(param_wdr_ct_cl_para_array),
	TONE_PARAM(param_centre5x5_w_distance_array),
	TONE_PARAM(param_wdr_stat_para_array),
	TONE_PARAM(param_wdr_degost_para_array),
	TONE_PARAM(param_wdr_darkLable_array),
	TONE_PARAM(param_wdr_darkLableN_array),
	TONE_PARAM(param_wdr_darkWeight_array),
	TONE_PARAM(param_wdr_thrLable_array),
	TONE_PARAM(param_computerModle_software_in_array),
	TONE_PARAM(param_deviationPara_software_in_array),
	TONE_PARAM(param_ratioPara_software_in_array),
	TONE_PARAM(param_x_thr_software_in_array),
	TONE_PARAM(param_y_thr_software_in_array),
	TONE_PARAM(param_thrPara_software_in_array),
	TONE_PARAM(param_xy_pix_low_software_in_array),
	TONE_PARAM(param_motionThrPara_software_in_array),
	TONE_PARAM(param_d_thr_normal_software_in_array),
	TONE_PARAM(param_d_thr_normal1_software_in_array),
	TONE_PARAM(param_d_thr_normal2_software_in_array),
	TONE_PARAM(param_d_thr_normal_min_software_in_array),
	TONE_PARAM(param_multiValueLow_software_in_array),
	TONE_PARAM(param_multiValueHigh_software_in_array),
	TONE_PARAM(param_d_thr_2_software_in_array),
	TONE_PARAM(param_wdr_detial_para_software_in_array),
	TONE_PARAM(wdr_thrAll_software_out),
	TONE_PARAM(param_wdr_dbg_out_array),
	TONE_PARAM(wdr_ev_list),
	TONE_PARAM(wdr_weight_b_in_list),
	TONE_PARAM(wdr_weight_p_in_list),
	TONE_PARAM(wdr_ev_list_deghost),
	TONE_PARAM(wdr_weight_in_list_deghost),
	TONE_PARAM(wdr_detail_w_in0_list),
	TONE_PARAM(wdr_detail_w_in1_list),
	TONE_PARAM(wdr_detail_w_in2_list),
	TONE_PARAM(wdr_detail_w_in3_list),
	TONE_PARAM(wdr_detail_w_in4_list),
	TONE_PARAM(param_wdr_priv_array),
	TONE_PARAM(param_wdr_tool_control_array),
};

#define WDR_PARAM_COUNT		ARRAY_SIZE(wdr_params)

/* ---- colour matrix, for the CCM module ---- */

/* Sign and magnitude of the elements of two matrices. */
u32 cm_in[18];
u32 s_in[18];

static void cm_split(u32 *out, const s32 *in)
{
	int i;

	for (i = 0; i < 9; i++) {
		out[i * 2] = in[i] < 0 ? -1 : 1;
		out[i * 2 + 1] = abs(in[i]);
	}
}

/*
 * Reduce the saturation of a colour matrix: 256 keeps it, 0 gives grey.  Works by
 * a second matrix, from the luma weights 0.299, 0.587 and 0.114 (16 fraction bits).
 */
void cm_control(const s32 *ccm, u32 saturation, s32 *out)
{
	static const u32 luma[3] = { 0x4c8b, 0x9646, 0x1d2f };
	static const u32 rest[3] = { 0xb375, 0x69ba, 0xe2d1 };
	s32 sat[9];
	int row, col, k;

	for (row = 0; row < 3; row++)
		for (col = 0; col < 3; col++)
			sat[row * 3 + col] = row == col ?
				luma[col] + ((saturation * rest[col]) >> 8) :
				luma[col] - ((saturation * luma[col]) >> 8);
	cm_split(cm_in, ccm);
	cm_split(s_in, sat);

	for (row = 0; row < 3; row++) {
		for (col = 0; col < 3; col++) {
			s32 sum = 0;

			for (k = 0; k < 3; k++) {
				const u32 *a = &cm_in[(row * 3 + k) * 2], *b = &s_in[(k * 3 + col) * 2];

				sum += a[0] * b[0] * fix_point_mult2_32(16, a[1] << 6, b[1]);
			}
			out[row * 3 + col] = sum < 0 ? -(-sum >> 6) : sum >> 6;
		}
	}
}

/* ---- small helpers ---- */

int minFun(int a, int b)
{
	return min(a, b);
}

int maxFun(int a, int b)
{
	return max(a, b);
}

int absFun(int a, int b)
{
	return a > b ? a - b : b - a;
}

/* The base 2 logarithm, rounded up; at most 11. */
int Log2(int v)
{
	int i;

	for (i = 0; i < 11; i++)
		if (v <= 1 << i)
			break;
	return i;
}

/* The value at x of the line through (x0, y0) and (x1, y1), rounded. */
static s32 wdr_line(s32 x, s32 x0, s32 x1, s32 y0, s32 y1)
{
	s32 dx = x1 - x0;

	return (y0 * dx + (y1 - y0) * (x - x0) + dx / 2) / dx;
}

/* ---- statistics ---- */

/* The next three were meant to feed the exposure's statistics into WDR.  The
 * first copies one word of each table only, as the original does. */
int tisp_wdr_rx_ae0_infm(const u32 *hist, const u32 *zones)
{
	memcpy(wdr_hist_Y0, hist, 4);
	memcpy(wdr_block_mean0, zones, 4);
	return 0;
}

int tisp_wdr_rx_ae1_infm(const u32 *hist, const u32 *zones)
{
	memcpy(wdr_hist_Y1, hist, sizeof(wdr_hist_Y1));
	memcpy(wdr_block_mean1, zones, sizeof(wdr_block_mean1));
	return 0;
}

/* grid: columns in word 1, rows in word 3, then 15 widths and 15 heights */
int tisp_wdr_rx_ae0_dms(const s32 *r, const s32 *g, const s32 *b, const s32 *grid)
{
	int i;

	for (i = 0; i < grid[1] * grid[3]; i++)
		wdr_block_mean0[i] = (r[i] + g[i] + b[i]) / (grid[4 + i] * grid[19 + i]);
	return 0;
}

int tisp_wdr_rx_ae1_dms(void)
{
	return 0;
}

/* Three counts of 21 bits in two words. */
static void wdr_unpack(const u32 *p, u32 *a, u32 *b, u32 *c)
{
	*a = p[0] & 0x1fffff;
	*b = (p[1] & 0x3ff) << 11 | p[0] >> 21;
	*c = p[1] >> 10 & 0x1fffff;
}

void tiziano_wdr_get_data(const u32 *p)
{
	int i;

	for (i = 0; i < WDR_HIST_BINS; i++, p += 4) {
		wdr_unpack(p, &wdr_hist_R0[i], &wdr_hist_G0[i], &wdr_hist_B0[i]);
		wdr_unpack(p + 2, &wdr_hist_R1[i], &wdr_hist_G1[i], &wdr_hist_B1[i]);
	}
	wdr_unpack(p, &wdr_hist_y0_num[0], &wdr_hist_y0_num[1], &wdr_hist_y0_num[2]);
	wdr_unpack(p + 2, &wdr_hist_y1_num[0], &wdr_hist_y1_num[1], &wdr_hist_y1_num[2]);
	wdr_point_y_sum[0] = p[4];
	wdr_point_y_sum[1] = p[5] & 1;
	wdr_point_y_sum[2] = p[6];
	wdr_point_y_sum[3] = p[7] & 1;
}

int tiziano_wdr_interrupt_static(void)
{
	struct tisp_event event = { .id = WDR_EVENT };
	u32 addr = system_reg_read(WDR_REG_STAT_ADDR);
	int i, row;

	for (i = 0; i < 4; i++) {
		if (addr == tispinfo.wdr.paddr + i * WDR_STAT_SIZE) {
			u8 *buf = tispinfo.wdr.vaddr + i * WDR_STAT_SIZE;

			/* close the gaps between the rows */
			for (row = 1; row < WDR_STAT_SIZE / WDR_STAT_ROW; row++)
				memmove(buf + row * WDR_STAT_ROW_USED, buf + row * WDR_STAT_ROW,
					WDR_STAT_ROW_USED);
			private_dma_cache_sync(NULL, buf, WDR_STAT_SIZE, DMA_BIDIRECTIONAL);
			tiziano_wdr_get_data((u32 *)buf);
		}
	}

	tisp_event_push(&event);
	return 1;
}

/* ---- the algorithm: level maps and thresholds from the histograms ---- */

static s32 claHistR0[WDR_HIST_BINS], claHistG0[WDR_HIST_BINS], claHistB0[WDR_HIST_BINS];
static s32 claHistR1[WDR_HIST_BINS], claHistG1[WDR_HIST_BINS], claHistB1[WDR_HIST_BINS];
/* the map in bins, and in levels of 12 bits */
static s32 tmpMapR_8bit[WDR_HIST_BINS], tmpMapG_8bit[WDR_HIST_BINS], tmpMapB_8bit[WDR_HIST_BINS];
static s32 tmpMapR[WDR_HIST_BINS], tmpMapG[WDR_HIST_BINS], tmpMapB[WDR_HIST_BINS];
/* the last frame's */
static s32 mapR_before[WDR_MAP_POINTS], mapG_before[WDR_MAP_POINTS], mapB_before[WDR_MAP_POINTS];

static const struct {
	s32 *sum0, *sum1, *map8, *map, *before;
} wdr_channel[3] = {
	{ claHistR0, claHistR1, tmpMapR_8bit, tmpMapR, mapR_before },
	{ claHistG0, claHistG1, tmpMapG_8bit, tmpMapG, mapG_before },
	{ claHistB0, claHistB1, tmpMapB_8bit, tmpMapB, mapB_before },
};

static void wdr_accumulate(s32 *sum, const s32 *hist)
{
	int i;

	sum[0] = hist[0];
	for (i = 1; i < WDR_HIST_BINS; i++)
		sum[i] = sum[i - 1] + hist[i];
}

/* The interval of sum0 in which v lies, or 0. */
static int wdr_find_interval(const s32 *sum0, s32 v)
{
	int i;

	for (i = 1; i < WDR_HIST_BINS; i++)
		if (sum0[i - 1] < v && v <= sum0[i])
			return i;
	return 0;
}

/* The number of the bin whose sum is nearest to v; "own" if none is nearer. */
static int wdr_find_nearest(const s32 *sum0, s32 v, int own)
{
	s32 best = abs(sum0[own - 1] - v);
	int i, bin = own;

	for (i = 2; i <= WDR_HIST_BINS; i++) {
		s32 d = abs(v - sum0[i - 1]);

		if (d < best) {
			best = d;
			bin = i;
		}
	}
	return bin;
}

/* For each bin of the short exposure the one with as many pixels below it in the
 * long exposure; never a darker one. */
static void wdr_match(const s32 *sum0, const s32 *sum1, s32 *map8, s32 *map, bool nearest)
{
	int i;

	for (i = 0; i < WDR_HIST_BINS; i++) {
		int bin = nearest ? wdr_find_nearest(sum0, sum1[i], i + 1) :
				    wdr_find_interval(sum0, sum1[i]);

		map8[i] = max(bin, i + 1);
		map[i] = map8[i] * 16 - 1;
	}
}

/* 81 points of the 256, denser at the dark end; the first is extrapolated later. */
static void wdr_sample_map(s32 *out, const s32 *map)
{
	int i;

	for (i = 0; i < WDR_MAP_POINTS - 1; i++) {
		if (i < 16)
			out[i + 1] = map[i];
		else if (i < 24)
			out[i + 1] = map[i * 2 - 15];
		else
			out[i + 1] = map[i * 4 - 61];
	}
}

/* Variance of the steps (times 10) of a map, below bin 200. */
int getVar(const s32 *map)
{
	int i, n = 0, sum = 0, mean, var = 0;

	for (i = 1; i < WDR_HIST_BINS - 1; i++) {
		if (map[i] < 200 && map[i + 1] < 200) {
			n++;
			sum += (map[i + 1] - map[i - 1] + 1) / 2;
		}
	}
	if (n == 0)		/* the original divides by zero */
		return 0;

	mean = (sum * 10 + (n >> 1)) / n;
	for (i = 1; i <= n; i++) {
		int d = (map[i + 1] - map[i - 1] + 1) / 2 * 10 - mean;

		var += d * d;
	}
	return (var + (n >> 1)) / n;
}

/* Means of x and of the map over the range x - below .. x + above. */
static void wdr_mean_of_range(const s32 *map, s32 x, s32 above, s32 below, s32 *mean_x,
			      s32 *mean_y)
{
	s32 v, n = above + below + 1, sum_x = 0, sum_y = 0;
	int i;

	for (v = x - below; v <= x + above; v++) {
		for (i = 0; i < WDR_HIST_BINS - 1; i++)
			if (v < i * 16 + 31)
				break;
		sum_x += v;
		if (i == WDR_HIST_BINS - 1)
			sum_y += map[i];
		else
			sum_y += (map[i + 1] * 4096 - ((map[i + 1] - map[i]) * (i * 16 + 31 - v) * 4096 +
						       8) / 16 + 2048) / 4096;
	}
	*mean_x = (sum_x + n / 2) / n;
	*mean_y = (sum_y + n / 2) / n;
}

/* The line through a map's means over two ranges: a point and the slope. */
void wdr_detail_para_rgb(s32 *out, const s32 *range, const s32 *map)
{
	s32 x, y;

	wdr_mean_of_range(map, range[0], range[1], range[2], &out[0], &out[1]);
	wdr_mean_of_range(map, range[3], range[4], range[5], &x, &y);
	x -= out[0];
	out[2] = ((y - out[1]) * 4096 + x / 2) / x;
}

/*
 * Compare each point of the maps with the line through its neighbours at the
 * given radius.  Returns the largest distance; *state is set to 1 if one is
 * above the limit.
 */
static s32 wdr_check_maps(s32 radius, s32 count, s32 limit, s32 distance, int *state)
{
	s32 most = 0;
	int i, c;

	for (i = 1; i < min(count, WDR_HIST_BINS); i++) {
		/* the end of the table: the original did not check it */
		int from = max(i - radius, 0), to = min(i + radius, WDR_HIST_BINS - 1);

#define ABOVE(i)	(tmpMapR_8bit[i] > limit || tmpMapG_8bit[i] > limit || tmpMapB_8bit[i] > limit)
		if (ABOVE(i))
			break;
		while (ABOVE(to))
			to--;
#undef ABOVE
		for (c = 0; c < 3; c++) {
			const s32 *map = wdr_channel[c].map8;
			s32 d = abs(map[i] - wdr_line(i, from, to, map[from], map[to]));

			if (d > distance)
				*state = 1;
			most = max(most, d);
		}
	}
	return most;
}

/* The base threshold, a curve of five parts over the short exposure time. */
static s32 wdr_base_threshold(const struct tiziano_wdr_fpga *a, s32 ratio)
{
	const s32 *thr = a->thr, *x = a->x_thr, *y = a->y_thr;
	s32 t = a->ratio[EXP_SHORT];

	if (t <= x[1])
		return (wdr_line(t, x[0], x[1], y[0], y[1]) * 4096 +
			((thr[THR_SUB_0] * 8 - t) * 4 * ratio + thr[THR_DIV_0] / 2) / thr[THR_DIV_0] +
			4) / 8;
	if (t <= x[2])
		return (wdr_line(t, x[1], x[2], y[1], y[2]) * 8192 +
			((thr[THR_ADD_1] * 16 - x[1] * 3 + t) * ratio * 4 + thr[THR_DIV_1] / 2) /
			thr[THR_DIV_1] + 8) / 16;
	if (t <= thr[THR_EXP_2])
		return wdr_line(t, x[2], x[3], y[2], y[3]) * 512 + ratio * 4 * thr[THR_MUL_2];
	if (t <= thr[THR_EXP_3])
		return ((t - thr[THR_SUB_3] + thr[THR_DIV_3] / 2) / thr[THR_DIV_3] + thr[THR_ADD_3]) *
		       512 + ratio * 4 * thr[THR_MUL_3];
	return thr[THR_LAST];
}

/* The tables of steps from the distances of the levels. */
static void wdr_make_steps(const struct tiziano_wdr_fpga *a)
{
	const s32 *motion = a->motion;
	s32 t = a->ratio[EXP_SHORT], t1 = motion[MOTION_EXP_1], t2 = motion[MOTION_EXP_2];
	int i;

	if (a->mode[3] == 1) {
		for (i = 0; i < WDR_STEPS; i++) {
			s32 d = a->label[i + 1] - a->label[i];

			a->normal[i] = d;
			a->normal_min[i] = d;
			a->low[i] = i < 2 ? motion[MOTION_LOW_FIRST] : d;
			a->high[i] = d;
			if (i < 2)
				a->high[i] = motion[MOTION_HIGH_FIRST];
			else if (i < motion[MOTION_HIGH_COUNT])
				a->high[i] = (motion[MOTION_HIGH_MUL] * d + motion[MOTION_HIGH_DIV] / 2) /
					     motion[MOTION_HIGH_DIV];
			a->normal_exposure[i] = (motion[MOTION_2_MUL] * d + motion[MOTION_2_DIV] / 2) /
						motion[MOTION_2_DIV];
		}
	}

	if (a->mode[1] == 1) {
		for (i = 0; i < WDR_STEPS; i++) {
			if (t <= t1)
				a->normal[i] = a->normal1[i];
			else if (t > t2)
				a->normal[i] = a->normal2[i];
			else	/* from t2 on, not t1: as in the original */
				a->normal[i] = (a->normal2[i] * (t2 - t1) +
						(a->normal2[i] - a->normal1[i]) * (t - t2) +
						(t2 - t1) / 2) / (t2 - t1);
		}
	} else if (a->mode[1] == 2) {
		memcpy(a->normal, a->normal_min, WDR_STEPS * sizeof(s32));
	}
}

/* The first two thresholds lie one step apart, below the base. */
static s32 wdr_first_threshold(s32 base, s32 step, int i)
{
	return clamp(base - (3 - i) * step, 0, WDR_THR_MAX);
}

static s32 wdr_range(const struct tiziano_wdr_fpga *a, s32 thr)
{
	return thr ? (thr / 2 + a->motion[MOTION_RANGE] * 0x4000) / thr : WDR_RANGE_ONE;
}

/* The normal steps: fixed ones, or from three polynomials. */
static void wdr_normal_steps(const struct tiziano_wdr_fpga *a, s32 ratio, s32 base, s32 step,
			     s32 cap)
{
	const s32 *thr = a->thr, *motion = a->motion;
	s32 *out = a->thr_all + 1;
	s32 bias = motion[MOTION_BIAS];
	int i;

	if (ratio > a->ratio[EXP_RATIO_1_MIN])
		bias += ratio <= a->ratio[EXP_RATIO_1_MAX];
	else if (ratio > a->ratio[EXP_RATIO_2])
		bias += 2;

	for (i = 0; i < WDR_STEPS; i++) {
		if (i < 2) {
			out[i] = wdr_first_threshold(base, step, i);
		} else if (a->mode[2] == 0) {
			out[i] = min(out[i - 1] + a->normal[i], i < 4 ? WDR_THR_MAX : cap);
		} else if (i <= motion[MOTION_PART_1]) {
			out[i] = min((thr[THR_STEP_1] + i + 1) * i + base, WDR_THR_MAX);
		} else if (i <= motion[MOTION_PART_2]) {
			out[i] = min(thr[THR_STEP_2] + i + 1 + base, cap);
		} else {
			s32 v = (i + 1 - bias) * thr[THR_STEP_3];

			out[i] = min((v + 4) * (v - 1) + base, cap);
		}
	}

	a->normal[0] = out[0];
	for (i = 1; i < WDR_STEPS; i++)
		a->normal[i] = out[i] - out[i - 1];
}

/* Extrapolate y at level 0 from the levels 1 and 2. */
static s32 wdr_at_zero(const s32 *label, const s32 *y)
{
	s32 d = label[2] - label[1];

	return (y[1] * d - (y[2] - y[1]) * label[1] + d / 2) / d;
}

static void wdr_thresholds(const struct tiziano_wdr_fpga *a, s32 ratio, s32 base_thr, s32 uneven,
			   int state)
{
	const s32 *thr = a->thr, *motion = a->motion, *pix = a->pix;
	const s32 *dev = a->deviation;
	const s32 *steps;
	s32 middle = thr[THR_RATIO] * 128;
	s32 base, step, cap, dark;
	int i;

	wdr_make_steps(a);

	base = abs(ratio - middle) * 4;
	if (ratio < a->ratio[EXP_RATIO_POSITIVE])
		base = -base;
	base = ((base + thr[THR_RATIO] / 2) / thr[THR_RATIO] + base_thr + 64) / 128;
	base = max(base, 0);
	cap = motion[base < motion[MOTION_CAP_AT] ? MOTION_CAP_LOW : MOTION_CAP_HIGH];

	dark = (claHistG1[0] + claHistG1[1] + claHistG1[2] + claHistG1[3] + 0x400) / 0x800;
	step = min(wdr_line(dark, pix[PIX_DARK], pix[PIX_DARK + 1], pix[PIX_DARK + 2],
			    pix[PIX_DARK + 3]), motion[MOTION_STEP_MAX]);

	wdr_normal_steps(a, ratio, base, step, cap);

	if (state == 0) {
		steps = a->normal;
	} else if (state == 2) {
		steps = a->normal_exposure;
	} else if (uneven < dev[4]) {
		for (i = 0; i < WDR_STEPS; i++)
			a->normal_min[i] = wdr_line(uneven, dev[3], dev[4], a->low[i], a->high[i]);
		steps = a->normal_min;
	} else {
		steps = a->high;
	}

	for (i = 0; i < WDR_STEPS; i++) {
		s32 *t = &a->thr_all[i + 1];

		if (i >= 2)
			*t = min(t[-1] + steps[i], cap);
		else if (state == 1)
			*t = min((i + 1) * steps[i] + base, WDR_THR_MAX);
		else
			*t = wdr_first_threshold(base, step, i);
		a->range[i + 1] = wdr_range(a, *t);
	}

	for (i = 0; i < WDR_STEPS; i++)
		a->label_shift[i] = Log2(a->label[i + 1] - a->label[i]);

	a->thr_all[0] = max(wdr_at_zero(a->label, a->thr_all), 0);
	a->range[0] = min(wdr_at_zero(a->label, a->range), WDR_RANGE_ONE);
}

void Tiziano_wdr_fpga(struct tiziano_wdr_fpga a)
{
	s32 * const maps[3] = { a.map_r, a.map_g, a.map_b };
	s32 *pix = a.pix;
	const s32 *dev = a.deviation;
	s32 var = 0, blend = 0, ratio, uneven;
	int state = 0;			/* 0: normal, 1: uneven maps, 2: little difference */
	int c, i;

	for (c = 0; c < 3; c++) {
		wdr_accumulate(wdr_channel[c].sum0, a.hist0[c]);
		wdr_accumulate(wdr_channel[c].sum1, a.hist1[c]);
		wdr_match(wdr_channel[c].sum0, wdr_channel[c].sum1, wdr_channel[c].map8,
			  wdr_channel[c].map, a.mode[0]);
		wdr_detail_para_rgb(a.detail + c * 3, a.detail_range, wdr_channel[c].map);
		memcpy(wdr_channel[c].before, maps[c], WDR_MAP_POINTS * sizeof(s32));
		wdr_sample_map(maps[c], wdr_channel[c].map);
		var += getVar(wdr_channel[c].map8);
	}
	var /= 3;

	/* uneven maps: smooth them over time and lower the deghost weight */
	if (pix[PIX_BLEND_EN] == 1 && var >= pix[PIX_BLEND_MIN]) {
		blend = pix[PIX_BLEND_Y1];
		if (var < pix[PIX_BLEND_MAX]) {
			s32 d = pix[PIX_BLEND_MAX] - pix[PIX_BLEND_MIN];

			/* PIX_BLEND_MAX, not PIX_BLEND_Y0: as in the original */
			blend = (pix[PIX_BLEND_MAX] * d + (blend - pix[PIX_BLEND_Y0]) *
				 (var - pix[PIX_BLEND_MIN]) + d / 2) / d;
		}
		for (c = 0; c < 3; c++)
			for (i = 1; i < WDR_MAP_POINTS; i++)
				maps[c][i] = ((16 - blend) * maps[c][i] +
					      blend * wdr_channel[c].before[i] + 8) / 16;
	}
	if (pix[PIX_WEIGHT_EN] == 1 && var >= pix[PIX_WEIGHT_MIN]) {
		if (var < pix[PIX_WEIGHT_MAX])
			pix[PIX_WEIGHT] = wdr_line(var, pix[PIX_WEIGHT_MIN], pix[PIX_WEIGHT_MAX],
						   pix[PIX_WEIGHT_Y0], pix[PIX_WEIGHT_Y1]);
		else
			pix[PIX_WEIGHT] = pix[PIX_WEIGHT_Y1];
	}
	for (c = 0; c < 3; c++)
		maps[c][0] = max((maps[c][1] * 31 - maps[c][2] * 15 + 8) / 16, 0);

	uneven = wdr_check_maps(dev[1], dev[2], pix[PIX_MAP_LIMIT], dev[3], &state);
	uneven = max(uneven, dev[0]);
	ratio = (a.ratio[EXP_LONG] * 128 + a.ratio[EXP_SHORT] / 2) / a.ratio[EXP_SHORT];
	if (ratio < a.ratio[EXP_RATIO_LOW])
		state = 2;
	if (pix[PIX_BLEND_EN] == 1 && blend > 8)
		state = 0;

	if ((u32)a.mode[3] < 2) {
		wdr_thresholds(&a, ratio, wdr_base_threshold(&a, ratio), uneven, state);
	} else {
		for (i = 0; i < WDR_LEVELS; i++)
			a.range[i] = wdr_range(&a, a.thr_all[i]);
	}
}

/* ---- the fusion curve ---- */

/* The first entry of a list over exposure (or brightness) that v does not
 * exceed, 9 if there is none. */
static int wdr_find_entry(const u32 *list, u32 v)
{
	int i;

	for (i = 0; i < 9; i++)
		if (v <= list[i])
			break;
	return i;
}

/* The table's value for v, i from wdr_find_entry(). */
static u32 wdr_by_entry(const u32 *list, u32 v, int i, u32 first, u32 before, u32 at, u32 last)
{
	if (i == 0)
		return first;
	if (i == 9)
		return last;
	return tone_interpolate(v, list[i - 1], list[i], before, at);
}

/*
 * Three straight parts between four points; nine sets of them (x1, x2, x3 and
 * y1 to y4, eight words) lie in the tables that are named after the weights.
 */
static void wdr_curve_of_points(const u32 *list, u32 v)
{
	static const u32 * const sets[9] = {
		param_wdr_weightLUT20_array, param_wdr_weightLUT20_array + 8,
		param_wdr_weightLUT02_array, param_wdr_weightLUT02_array + 8,
		param_wdr_weightLUT12_array, param_wdr_weightLUT12_array + 8,
		param_wdr_weightLUT22_array, param_wdr_weightLUT22_array + 8,
		param_wdr_weightLUT21_array,
	};
	u32 *curve = param_fusion1_cure_y_array;
	int entry = wdr_find_entry(list, v);
	s32 x[4], y[4];
	int i, k;

	for (i = 0; i < 7; i++) {
		s32 *p = i < 3 ? &x[i] : &y[i - 3];

		*p = wdr_by_entry(list, v, entry, sets[0][i + 1], sets[entry ? entry - 1 : 0][i + 1],
				  sets[min(entry, 8)][i + 1], sets[8][i + 1]);
	}
	x[3] = WDR_CURVE_POINTS - 1;

	/* The original did not check the points against the end of the curve. */
	for (k = 0; k <= min(x[0], WDR_CURVE_POINTS - 1); k++)
		curve[k] = y[0];
	for (i = 0; i < 3; i++) {
		s32 dx = x[i + 1] - x[i], dy = y[i + 1] - y[i];

		if (dx <= 0 || x[i] < 0)
			continue;
		/* the first steps are larger by one, for the remainder */
		for (k = 0; k < dx && x[i] + k < WDR_CURVE_POINTS - 1; k++) {
			s32 step = dy / dx;

			if (k < abs(dy % dx))
				step += dy < 0 ? -1 : 1;
			curve[x[i] + k + 1] = curve[x[i] + k] + step;
		}
	}
	for (k = 0; k < WDR_CURVE_POINTS; k++)
		curve[k] = min_t(u32, curve[k], WDR_CURVE_MAX);
}

/* A level part up to a bend, then a straight line. */
static void wdr_curve_with_bend(void)
{
	const u32 *table = &param_wdr_gam_y_array[CURVE_TABLE];
	int k, i = wdr_find_entry(wdr_ev_list, wdr_ev_old), at = min(i, 8) * 3;
	s32 bend = wdr_by_entry(wdr_ev_list, wdr_ev_old, i, table[0], table[i ? at - 3 : 0], table[at],
				table[24]);
	u32 v = 0;

	for (k = 0; k < WDR_CURVE_POINTS; k++) {
		if (k < bend)
			v = param_wdr_gam_y_array[CURVE_LOW];
		else if (k == bend)
			v = table[at + 1];
		else
			v -= (table[at + 1] - table[at + 2]) / (32 - bend);
		v = min_t(u32, v, WDR_CURVE_MAX);
		param_fusion1_cure_y_array[k] = v;
	}
}

int tiziano_wdr_fusion1_curve(void)
{
	if (param_wdr_gam_y_array[CURVE_MODE] == 1) {
		param_wdr_para_array[1] = 3;
		wdr_curve_with_bend();
	} else if (param_wdr_gam_y_array[CURVE_MODE] == 2 &&
		   param_wdr_tool_control_array[TOOL_CURVE_BY_MEAN] != 1) {
		wdr_curve_of_points(wdr_ev_list, wdr_ev_old);
	}
	return 0;
}

/* The curve by the brightness of the zones; its list is another reused table. */
int tiziano_wdr_fusion1_curve_block_mean1(void)
{
	wdr_curve_of_points(param_centre5x5_w_distance_array, wdr_block_mean1_end_old);
	return 0;
}

/* ---- values over exposure ---- */

int tisp_wdr_expTime_updata(void)
{
	param_ratioPara_software_in_array[EXP_SHORT] = (tisp_ae_ctrls.integration_time_short *
						       tisp_ae_ctrls.again_short + 0x200) >> 10;
	param_ratioPara_software_in_array[EXP_LONG] = (tisp_ae_ctrls.integration_time *
						      tisp_ae_ctrls.again + 0x200) >> 10;
	return 0;
}

int tisp_wdr_ev_update(u64 ev)
{
	wdr_ev_now = ev >> 10;
	wdr_ev_changed = 1;
	wdr_ev_changed_deghost = wdr_ev_now > wdr_ev_old ? wdr_ev_now - wdr_ev_old :
							   wdr_ev_old - wdr_ev_now;
	wdr_ev_old = wdr_ev_now;
	return 0;
}

/* The deghost weight: the least of up to three. */
static u32 wdr_deghost_weight(void)
{
	const u32 *pix = param_xy_pix_low_software_in_array;
	const u32 *list = wdr_ev_list_deghost, *weights = wdr_weight_in_list_deghost;
	u32 weight, v;
	int i;

	/* by the short exposure time */
	if (time_short > pix[PIX_SHORT_MAX])
		weight = 0;
	else if (time_short <= pix[PIX_SHORT_MIN])
		weight = weights[0];
	else
		weight = tone_interpolate(time_short, pix[PIX_SHORT_MIN], pix[PIX_SHORT_MAX],
					  weights[0], 0);

	if (pix[PIX_DEGHOST_BY_EV] == 1) {
		if (wdr_ev_now <= list[0]) {
			v = weights[0];
		} else if (wdr_ev_now > list[8]) {
			v = weights[8];
		} else {
			for (i = 0; i < 7; i++)
				if (list[i] < wdr_ev_now && wdr_ev_now <= list[i + 1])
					break;
			v = list[i + 1] - list[i];
			v = ((weights[i + 1] - weights[i]) * (wdr_ev_now - list[i]) + weights[i] * v +
			     (v >> 1)) / v;
		}
		weight = min(weight, v);
	}

	if (pix[PIX_DEGHOST_BY_CHANGE] == 1) {
		u32 most = pix[PIX_CHANGE_MAX], least = pix[PIX_CHANGE_MIN];

		if (!wdr_ev_changed)
			wdr_ev_changed_deghost = 0;
		if (wdr_ev_changed_deghost >= most)
			v = 0;
		else if (wdr_ev_changed_deghost < least)
			v = 32;
		else
			v = ((most - wdr_ev_changed_deghost) * 32 + ((most - least) >> 1)) /
			    (most - least);
		weight = min(weight, v);
	}
	return weight;
}

int tisp_wdr_ev_calculate(void)
{
	static const u32 * const lists[7] = {
		wdr_detail_w_in0_list, wdr_detail_w_in1_list, wdr_detail_w_in2_list,
		wdr_detail_w_in3_list, wdr_detail_w_in4_list, wdr_weight_b_in_list,
		wdr_weight_p_in_list,
	};
	int i, k;

	time_short = tisp_ae_ctrls.integration_time_short;
	param_wdr_degost_para_array[DEGHOST_WEIGHT] = wdr_deghost_weight();

	if (wdr_ev_changed == 1) {
		wdr_ev_changed = 0;
		i = wdr_find_entry(wdr_ev_list, wdr_ev_old);
		for (k = 0; k < ARRAY_SIZE(lists); k++)
			wdr_ev_out_list[k] = wdr_by_entry(wdr_ev_list, wdr_ev_old, i, lists[k][0],
							  lists[k][i ? i - 1 : 0], lists[k][min(i, 8)],
							  lists[k][8]);
		tiziano_wdr_fusion1_curve();
	}

	memcpy(param_wdr_detail_th_w_array, wdr_ev_out_list, 5 * sizeof(u32));
	wdr_s2l_ratio = wdr_ev_out_list[5];

	/* two levels and their reciprocals, 24 fraction bits */
	wdr_para_array4 = 0x1ffe;
	wdr_para_array5 = max((s32)wdr_ev_out_list[6], 0x401);
	wdr_para_init_div4 = 0x801;
	wdr_para_init_div5 = min(((s32)wdr_para_array5 / 2 + 0x1000000) / (s32)wdr_para_array5, 0x1fff);
	param_wdr_para_array[4] = wdr_para_array4;
	param_wdr_para_array[5] = wdr_para_array5;
	param_wdr_para_array[6] = wdr_para_init_div4;
	param_wdr_para_array[7] = wdr_para_init_div5;
	return 0;
}

/* ---- every frame ---- */

/*
 * The mean of the brightest zones of the short exposure.  Not quite the
 * brightest: what a new maximum pushes down is replaced by the first zones'
 * values, as in the original.
 */
static void wdr_update_mean(void)
{
	u32 *most = wdr_block_mean1_max, *tuning = param_wdr_weightLUT21_array;
	u32 sum = 0, end;
	int i, k;

	memset(most, 0, sizeof(wdr_block_mean1_max));
	for (i = 0; i < WDR_ZONES; i++) {
		for (k = 0; k < 8; k++)
			if (most[k] < wdr_block_mean1[i])
				break;
		if (k == 8)
			continue;
		memcpy(&most[k + 1], &wdr_block_mean1[k], (7 - k) * sizeof(u32));
		most[k] = wdr_block_mean1[i];
	}

	tuning[MEAN_ZONES] = clamp(tuning[MEAN_ZONES], 4u, 8u);
	for (i = 0; i < tuning[MEAN_ZONES]; i++)
		sum += most[i];
	end = sum / tuning[MEAN_ZONES];

	wdr_block_mean1_end = end;
	wdr_block_mean1_th = end - wdr_block_mean1_end_old;
	if (tuning[MEAN_LIMIT_EN] == 1) {
		bool down = (s32)wdr_block_mean1_th < 0;

		if (down)
			wdr_block_mean1_th = -wdr_block_mean1_th;
		if (wdr_block_mean1_th > tuning[MEAN_LIMIT])
			end = down ? wdr_block_mean1_end_old - tuning[MEAN_LIMIT] :
				     wdr_block_mean1_end_old + tuning[MEAN_LIMIT];
	}
	wdr_block_mean1_end_old = end;
	param_wdr_gam_y_array[CURVE_MEAN] = wdr_block_mean1_end;
}

int tiziano_wdr_algorithm(void)
{
	struct tiziano_wdr_fpga *a = &TizianoWdrFpgaStructMe;
	const u32 *list = wdr_ev_list_deghost;
	u32 *tool = param_wdr_tool_control_array;
	int i;

	tisp_wdr_expTime_updata();
	tisp_wdr_ev_calculate();

	/* thresholds for the case that Tiziano_wdr_fpga() does not make any */
	for (i = 0; i < WDR_LEVELS; i++) {
		int from = min(i, WDR_STEPS - 1);
		u32 low = param_multiValueLow_software_in_array[from];
		u32 high = param_multiValueHigh_software_in_array[from];

		if (wdr_ev_now <= list[0])
			wdr_thrAll_software_out[i] = low;
		else if (wdr_ev_now >= list[4])
			wdr_thrAll_software_out[i] = high;
		else
			wdr_thrAll_software_out[i] = tone_interpolate(wdr_ev_now, list[0], list[4], low,
								      high);
	}
	param_xy_pix_low_software_in_array[PIX_WEIGHT] = param_wdr_degost_para_array[DEGHOST_WEIGHT];

	a->mode = (s32 *)param_computerModle_software_in_array;
	a->deviation = (s32 *)param_deviationPara_software_in_array;
	a->ratio = (s32 *)param_ratioPara_software_in_array;
	a->x_thr = (s32 *)param_x_thr_software_in_array;
	a->y_thr = (s32 *)param_y_thr_software_in_array;
	a->thr = (s32 *)param_thrPara_software_in_array;
	a->pix = (s32 *)param_xy_pix_low_software_in_array;
	a->motion = (s32 *)param_motionThrPara_software_in_array;
	a->normal = (s32 *)param_d_thr_normal_software_in_array;
	a->normal1 = (s32 *)param_d_thr_normal1_software_in_array;
	a->normal2 = (s32 *)param_d_thr_normal2_software_in_array;
	a->normal_min = (s32 *)param_d_thr_normal_min_software_in_array;
	a->normal_exposure = (s32 *)param_d_thr_2_software_in_array;
	a->low = (s32 *)param_multiValueLow_software_in_array;
	a->high = (s32 *)param_multiValueHigh_software_in_array;
	a->hist0[0] = (s32 *)wdr_hist_R0;
	a->hist0[1] = (s32 *)wdr_hist_G0;
	a->hist0[2] = (s32 *)wdr_hist_B0;
	a->hist1[0] = (s32 *)wdr_hist_R1;
	a->hist1[1] = (s32 *)wdr_hist_G1;
	a->hist1[2] = (s32 *)wdr_hist_B1;
	a->map_r = (s32 *)wdr_mapR_software_out;
	a->map_b = (s32 *)wdr_mapB_software_out;
	a->map_g = (s32 *)wdr_mapG_software_out;
	a->label = (s32 *)param_wdr_thrLable_array;
	a->label_shift = (s32 *)wdr_thrLableN_software_out;
	a->thr_all = (s32 *)wdr_thrAll_software_out;
	a->range = (s32 *)wdr_thrRangeK_software_out;
	a->detail_range = (s32 *)param_wdr_detial_para_software_in_array;
	a->detail = (s32 *)wdr_detial_para_software_out;
	Tiziano_wdr_fpga(*a);

	if (tool[TOOL_MODE] == 1)
		param_wdr_degost_para_array[DEGHOST_WEIGHT] = 0;

	tool[TOOL_RATIO] = (param_ratioPara_software_in_array[EXP_LONG] << 12) /
			   (param_ratioPara_software_in_array[EXP_SHORT] + 1);
	wdr_exp_ratio_def = tool[TOOL_RATIO_BY_EV] == 1 ? wdr_s2l_ratio : tool[TOOL_RATIO];
	tool[TOOL_RATIO_USED] = wdr_exp_ratio_def;

	/* the same line for R, G and B: only the slope, not Tiziano_wdr_fpga()'s */
	for (i = 0; i < 9; i += 3) {
		wdr_detial_para_software_out[i] = 0;
		wdr_detial_para_software_out[i + 1] = 0;
		wdr_detial_para_software_out[i + 2] = wdr_exp_ratio_def -
			(tool[TOOL_RATIO_SUB_EN] == 1 ? tool[TOOL_RATIO_SUB] : 0);
	}

	wdr_update_mean();
	if (param_wdr_gam_y_array[CURVE_MODE] == 2 && tool[TOOL_CURVE_BY_MEAN] == 1)
		tiziano_wdr_fusion1_curve_block_mean1();
	return 0;
}

static void wdr_write_map(u32 reg, const u32 *map)
{
	write_pairs(reg, map, WDR_MAP_POINTS - 1, 0xfff);
	system_reg_write(reg + (WDR_MAP_POINTS - 1) * 2, map[WDR_MAP_POINTS - 1] & 0xfff);
}

/* Hand the hardware what changes from frame to frame. */
int tiziano_wdr_soft_para_out(void)
{
	const u32 *detail = wdr_detial_para_software_out, *deghost = param_wdr_degost_para_array;
	int i;

	system_reg_write(0x2604, (wdr_para_array5 & 0x1fff) << 16 | (wdr_para_array4 & 0x1fff));
	system_reg_write(0x2608, (wdr_para_init_div5 & 0x3fff) << 16 | (wdr_para_init_div4 & 0x3fff));
	write_pairs(0x24e8, param_wdr_detail_th_w_array, 4, 0x7f);
	system_reg_write(0x24f0, param_wdr_detail_th_w_array[4] & 0x7f);
	write_pairs(0x24a4, param_fusion1_cure_y_array, 32, 0x1ff);
	system_reg_write(0x24e4, param_fusion1_cure_y_array[32] & 0x1ff);
	system_reg_write(0x2040, (deghost[DEGHOST_WEIGHT] & 0x3f) << 24 | (deghost[3] & 0xf) << 16 |
				 (deghost[2] & 0x1f) << 8 | (deghost[1] & 0xff));
	wdr_write_map(0x2050, wdr_mapR_software_out);
	wdr_write_map(0x20f4, wdr_mapG_software_out);
	wdr_write_map(0x2198, wdr_mapB_software_out);
	write_pairs(0x2274, wdr_thrLableN_software_out, WDR_STEPS, 0xf);
	write_pairs(0x22a8, wdr_thrAll_software_out, WDR_LEVELS - 1, 0x7ff);
	system_reg_write(0x22dc, wdr_thrAll_software_out[WDR_LEVELS - 1] & 0x7ff);
	for (i = 0; i < WDR_LEVELS; i++)
		system_reg_write(0x22e0 + i * 4, wdr_thrRangeK_software_out[i] & 0x1ffff);
	for (i = 0; i < 3; i++)
		write_pairs(0x2614 + i * 4, detail + i * 3, 2, 0xfff);
	for (i = 0; i < 3; i++)
		system_reg_write(0x2620 + i * 4, detail[i * 3 + 2] & 0x7ffff);
	return 0;
}

int tisp_wdr_process(void)
{
	tiziano_wdr_algorithm();
	tiziano_wdr_soft_para_out();
	if (++wdr_count == 30)
		wdr_count = 0;
	return 0;
}

/* ---- set-up ---- */

int tiziano_wdr_5x5_param_distance(int y, int x, int cy, int cx, const u32 *radius)
{
	return tone_distance_class(y, x, cy, cx, radius, 4);
}

int tiziano_wdr_5x5_param(void)
{
	static const struct tone_weights weights = {
		.unit = 4,
		.radius = param_centre5x5_w_distance_array_def,
		.count = { wdr_lut7_counter, wdr_lut8_counter, wdr_lut12_counter },
		.sum = { wdr_lut1_value_sum, wdr_lut2_value_sum, wdr_lut6_value_sum,
			 wdr_lut3_value_sum, wdr_lut11_value_sum },
		.lut = { param_wdr_weightLUT22_array_def, param_wdr_weightLUT12_array_def,
			 param_wdr_weightLUT21_array_def, param_wdr_weightLUT02_array_def,
			 param_wdr_weightLUT20_array_def },
	};

	tone_block_weights(&weights, (width_wdr_def + 8) >> 4, (height_wdr_def + 5) / 10,
			   param_wdr_tool_control_array[TOOL_RADIUS]);
	return 0;
}

static void wdr_select_gamma(void)
{
	int i;

	if (param_wdr_tool_control_array[TOOL_GAMMA] == 0) {
		memcpy(param_wdr_gam_y_array_def, wdr_gam_y33_array, sizeof(param_wdr_gam_y_array_def));
	} else if (param_wdr_tool_control_array[TOOL_GAMMA] == 1) {
		for (i = 0; i < 32; i++)
			param_wdr_gam_y_array_def[i] = i * 128;
		param_wdr_gam_y_array_def[32] = 4095;
	}
}

/* Fetch the WDR gamma curve, every fourth point of it. */
int tiziano_wdr_gamma_refresh(void)
{
	int size = 0;
	int i;

	tisp_gamma_param_array_get(TISP_ID_gamma_rgb_lut_wdr_saddr, wdr_gam_y129_array, &size);
	if (size != sizeof(wdr_gam_y129_array)) {
		isp_printf(2, "get gamma error!!!");
		return -1;
	}
	for (i = 0; i < 33; i++)
		wdr_gam_y33_array[i] = wdr_gam_y129_array[i * 4];
	wdr_select_gamma();
	return 0;
}

static void wdr_level_curve(u32 first, s32 step)
{
	int i;

	for (i = 0; i < WDR_CURVE_POINTS; i++)
		param_fusion1_cure_y_array[i] = first + i * step;
}

static void wdr_default_curve(void)
{
	memcpy(param_fusion1_cure_y_array, fusion1_cure_y_tmp, sizeof(param_fusion1_cure_y_array));
}

/* Presets that show one exposure alone or switch parts off. */
static void wdr_apply_mode(void)
{
	u32 *pix = param_xy_pix_low_software_in_array;
	u32 mode = param_wdr_tool_control_array[TOOL_MODE];

	switch (mode) {
	case 1:
	case 2:
	case 3:
		param_wdr_para_array[1] = mode == 1 ? 3 : mode;
		param_wdr_detail_th_w_array[5] = 0;
		wdr_level_curve(WDR_CURVE_MAX, 0);
		break;
	case 8:
	case 9:
		param_wdr_para_array[1] = 0;
		param_wdr_detail_th_w_array[5] = mode == 8;
		wdr_default_curve();
		break;
	default:
		return;
	}
	param_wdr_gam_y_array[CURVE_MODE] = 0;
	if (mode == 1)
		param_wdr_degost_para_array[DEGHOST_WEIGHT] = 0;
	if (mode == 1 || mode == 8) {
		pix[PIX_BLEND_EN] = 0;
		pix[PIX_WEIGHT_EN] = 0;
		pix[PIX_DEGHOST_BY_EV] = 0;
		pix[PIX_DEGHOST_BY_CHANGE] = 0;
	}
}

int tiziano_wdr_params_init(void)
{
	const u32 *tool = param_wdr_tool_control_array, *deghost = param_wdr_degost_para_array;
	const u32 *para = param_wdr_para_array, *stat = param_wdr_stat_para_array;
	const u32 *pow = param_wdr_w_point_weight_pow_array;

	wdr_apply_mode();
	if (tool[TOOL_CURVE] == 1)
		wdr_level_curve(tool[TOOL_CURVE_FIRST],
				(s32)(tool[TOOL_CURVE_LAST] - tool[TOOL_CURVE_FIRST]) / WDR_CURVE_POINTS);
	else if (tool[TOOL_CURVE] == 9)
		wdr_default_curve();
	wdr_select_gamma();

	system_reg_write(0x2030, (deghost[6] & 0xfff) << 16 | (deghost[5] & 0xfff));
	system_reg_write(0x2034, (deghost[8] & 0xff) << 16 | (deghost[7] & 0xfff));
	system_reg_write(0x2038, (deghost[10] & 0x3ff) << 16 | (deghost[9] & 0x1ff));
	system_reg_write(0x203c, (deghost[4] & 0x3f) << 8 | (deghost[0] & 0x3f));
	system_reg_write(0x236c, deghost[11] & 0xff);
	write_pairs(0x223c, param_wdr_thrLable_array, WDR_LEVELS - 1, 0xfff);
	system_reg_write(0x2270, param_wdr_thrLable_array[WDR_LEVELS - 1] & 0xfff);
	write_pairs(0x234c, param_wdr_darkLable_array, 4, 0xff);
	system_reg_write(0x2354, param_wdr_darkLable_array[4] & 0xff);
	write_pairs(0x2358, param_wdr_darkLableN_array, 4, 0x7);
	write_pairs(0x2360, param_wdr_darkWeight_array, 4, 0x1f);
	system_reg_write(0x2368, param_wdr_darkWeight_array[4] & 0x1f);
	write_pairs(0x244c, param_wdr_gam_y_array_def, 32, 0xfff);
	system_reg_write(0x248c, param_wdr_gam_y_array_def[32] & 0xfff);
	write_pairs(0x2490, param_wdr_w_point_weight_x_array, 4, 0x1fff);
	write_pairs(0x2498, param_wdr_w_point_weight_y_array, 4, 0x7fff);
	system_reg_write(0x24a0, (pow[2] & 0xf) << 16 | (pow[1] & 0xf) << 8 | (pow[0] & 0xf));
	write_pairs(0x24f4, param_wdr_contrast_t_y_mux_array, 4, 0xffff);
	system_reg_write(0x24fc, param_wdr_contrast_t_y_mux_array[4] & 0xffff);
	write_pairs(0x2630, param_wdr_ct_cl_para_array, 4, 0xfff);
	system_reg_write(0x2600, (para[2] & 0xfff) << 16 | (para[8] & 1) << 12 | (para[3] & 1) << 8 |
				 (para[1] & 3) << 4 | (para[0] & 1));
	system_reg_write(0x260c, para[9] & 0xfff);
	system_reg_write(0x2610, param_wdr_detail_th_w_array[6] << 16 |
				 (param_wdr_detail_th_w_array[5] & 1));
	write_pairs(0x2650, stat + 1, 2, 0xfff);
	system_reg_write(0x2654, stat[3] & 0xfff);
	write_pairs(0x2658, stat + 4, 2, 0xfff);
	system_reg_write(0x265c, stat[6] & 0xfff);
	system_reg_write(0x2684, (param_wdr_dbg_out_array[1] & 0x1fff) << 4 |
				 (param_wdr_dbg_out_array[0] & 0x1fff));
	return 0;
}

/* Copy the switches, but not our own radius. */
static void wdr_set_tool_control(const u32 *v)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(param_wdr_tool_control_array); i++)
		if (i != TOOL_RADIUS)
			param_wdr_tool_control_array[i] = v[i];
}

int tiziano_wdr_params_refresh(void)
{
	const u8 *src = (const u8 *)&tparams.cur + offsetof(struct tisp_tuning, wdr_para_array);
	int i;

	for (i = 0; i < WDR_PARAM_COUNT; i++) {
		if (WDR_PARAM_ID + i == TISP_ID_wdr_tool_control_array)
			wdr_set_tool_control((const u32 *)src);
		else
			memcpy(wdr_params[i].data, src, wdr_params[i].size);
		src += wdr_params[i].size;
	}
	tiziano_wdr_gamma_refresh();
	return 0;
}

int tiziano_wdr_dn_params_refresh(void)
{
	tiziano_wdr_params_refresh();
	return 0;
}

static void wdr_write_weightlut(u32 reg, const u32 *lut)
{
	int i, k;

	for (i = 0; i < 32; i += 4) {
		u32 v[4];

		for (k = 0; k < 4; k++)
			v[k] = lut[i + k] & 0x1f;
		write_quad(reg + i, v);
	}
}

/* 2 ^ shift / area, for areas counted in fours */
static u32 wdr_area_reciprocal(u32 w, u32 h, u32 one)
{
	u32 area = w * h + 2;

	return ((area >> 3) + one) / (area >> 2);
}

/* The left (upper) edges of n blocks of the given size, and the image's end. */
static void wdr_write_grid(u32 reg, u32 step, int n, u32 end)
{
	int i;

	for (i = 0; i < n; i += 2)
		system_reg_write(reg + i * 2, (step * (i + 1) & 0xfff) << 16 | (step * i & 0xfff));
	system_reg_write(reg + n * 2, end & 0xfff);
}

int tiziano_wdr_init(u32 width, u32 height)
{
	/* 16 x 10 blocks of even size; the last ones take the rest */
	u32 w = ((width + 8) >> 4) & ~1, h = (height + 5) / 10 & ~1;
	u32 last_w = width - w * 15, last_h = height - h * 9;
	u32 shift = 0, one = 0;
	int i;

	for (i = 0; i < 10; i++) {
		if ((w * h >> 2) + 1 < 256 << i) {
			shift = i + 18;
			one = 1 << shift;
			break;
		}
	}

	width_wdr_def = width;
	height_wdr_def = height;
	tiziano_wdr_params_refresh();
	param_wdr_tool_control_array[TOOL_RADIUS] = (min((h + 1) >> 1, (w + 1) >> 1) * 3 + 1) >> 1;
	tiziano_wdr_5x5_param();

	wdr_write_weightlut(0x23ac, param_wdr_weightLUT20_array_def);
	wdr_write_weightlut(0x23cc, param_wdr_weightLUT02_array_def);
	wdr_write_weightlut(0x23ec, param_wdr_weightLUT12_array_def);
	wdr_write_weightlut(0x240c, param_wdr_weightLUT22_array_def);
	wdr_write_weightlut(0x242c, param_wdr_weightLUT21_array_def);
	write_pairs(0x2500, param_centre5x5_w_distance_array_def, 30, 0xffff);
	system_reg_write(0x253c, param_centre5x5_w_distance_array_def[30] & 0xffff);

	tiziano_wdr_params_init();
	tiziano_wdr_soft_para_out();
	wdr_write_grid(0x2370, h, 10, height);
	wdr_write_grid(0x2388, w, 16, width);
	system_reg_write(0x2640, (wdr_area_reciprocal(w, last_h, one) & 0xfff) << 16 |
				 (wdr_area_reciprocal(w, h, one) & 0xfff));
	system_reg_write(0x2644, (wdr_area_reciprocal(last_w, last_h, one) & 0xfff) << 16 |
				 (wdr_area_reciprocal(last_w, h, one) & 0xfff));
	system_reg_write(0x2648, shift);

	system_irq_func_set(WDR_IRQ, tiziano_wdr_interrupt_static);
	tisp_event_set_cb(WDR_EVENT, tisp_wdr_process);
	return 0;
}

/* ---- parameters ---- */

int tisp_wdr_param_array_get(int id, void *buf, int *size)
{
	const struct tone_param *p;

	if (id < WDR_PARAM_ID || id >= WDR_PARAM_ID + WDR_PARAM_COUNT) {
		isp_printf(2, "%s, %d: wdr not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}

	p = &wdr_params[id - WDR_PARAM_ID];
	memcpy(buf, p->data, p->size);
	*size = p->size;
	return 0;
}

int tisp_wdr_param_array_set(int id, void *buf, int *size)
{
	const struct tone_param *p;

	if (id < WDR_PARAM_ID || id >= WDR_PARAM_ID + WDR_PARAM_COUNT) {
		isp_printf(2, "%s, %d: wdr not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}

	p = &wdr_params[id - WDR_PARAM_ID];
	if (id == TISP_ID_wdr_tool_control_array) {
		/* the last table of a tuning update: all are in place now */
		wdr_set_tool_control(buf);
		tiziano_wdr_params_init();
		wdr_ev_changed = 1;
	} else {
		memcpy(p->data, buf, p->size);
	}
	*size = p->size;
	return 0;
}
