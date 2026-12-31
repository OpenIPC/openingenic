/*
 * T23 auto white balance
 *
 * The hardware splits the frame into up to 15 x 15 zones and sums the red,
 * green and blue of each zone's pixels that are neither too dark nor too
 * bright. JZ_Isp_Awb() weighs the zones by how likely their colour is that
 * of something white, takes the mean R/G and B/G as the white point, and
 * moves the red and blue gains there within some frames.
 *
 * Colour ratios are 256 for 1.0, and have _AwbPointPos[0] = 10 fraction bits
 * more in between. The arithmetic is modulo 2^32.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"
#include "tiziano-ae.h"
#include "tiziano-awb.h"

#define AWB_UPDATE		0xb000	/* 1: take the new values */
#define AWB_ZONE_CONFIG		0xb004
#define AWB_ZONE_H_SIZE		0xb008	/* 4 registers */
#define AWB_ZONE_V_SIZE		0xb018	/* 4 registers */
#define AWB_RG_TH		0xb028	/* limits of the pixels counted: high << 16 | low */
#define AWB_BG_TH		0xb02c
#define AWB_LUMA_TH		0xb030
#define AWB_LUMA_TH2		0xb034
#define AWB_LUM_FREQ		0xb038
#define AWB_DMA_INDEX		0xb050	/* the buffer written last */
#define AWB_LAST_REG		0xb058
#define GB_UPDATE		0x1800
#define GB_GAIN			0x1804	/* 4 registers: red and blue, twice */
#define GB_GAIN_GREEN		(0x400 << 16)
#define GB_GAIN_MAX		0x3fff

#define AWB_IRQ			30
#define AWB_DMA_SIZE		0x1000
#define AWB_ZONE_LAYOUT		0xf001f001	/* as in AWB_ZONE_CONFIG: 15 x 15 zones */

#define AWB_HISTORY		15	/* frames */
#define AWB_CT_DEFAULT		5000
#define AWB_MAX_LIGHTS		10	/* that _light_src has room for */
#define AWB_LIGHT_LUT_SIZE	514
#define WB_ONE			256

/* _awb_parameter: the zones, and the hardware's thresholds */
enum {
	AWBP_HSTART, AWBP_ROWS, AWBP_VSTART, AWBP_COLS,
	AWBP_H_SIZE,
	AWBP_V_SIZE = AWBP_H_SIZE + AWB_MAX_NODES,
	AWBP_RG_LOW = AWBP_V_SIZE + AWB_MAX_NODES, AWBP_RG_HIGH,
	AWBP_BG_LOW, AWBP_BG_HIGH,
	AWBP_LUMA_LOW, AWBP_LUMA_HIGH,
	AWBP_LUMA2_LOW, AWBP_LUMA2_HIGH,
	AWBP_MAX_MEAN,		/* the most that AE's mean luma counts for AWB_LUM_FREQ */
	AWBP_FREQ1, AWBP_FREQ2,
	AWBP_NUM
};

/* _awb_mf_para: the way of the gains to their target */
enum {
	MF_MOVING, MF_STEP,
	MF_TARGET,		/* 2: red and blue gain */
	MF_NOW = MF_TARGET + 2,	/* 2 */
	MF_NUM = MF_NOW + 2
};

/* _light_src: pairs, and at the end 1 for the "grey world" algorithm */
#define LIGHT_GREY_WORLD	19

/* _awb_mode: exposure values, .10: below the first is outdoors, above the second indoors, */
/* above the third very dark */
enum { MODE_EV_OUTDOOR, MODE_EV_INDOOR, MODE_EV_DARK, MODE_NUM };

/* _awb_cluster */
enum {
	CL_ENABLE,
	CL_SEARCH_R2,		/* squared radius of a cluster while it is searched, */
	CL_MERGE_R2,		/* below which two are one, */
	CL_ZONE_R2,		/* and within which a zone belongs to it */
	CL_TOLERANCE, CL_PASSES,
	CL_MOVING_EN = 8,	/* use the next one instead of _awb_cof[1] */
	CL_MOVING_TH,
	CL_NUM
};

/* the ioctl that waits for the statistics */
extern struct completion awb_algo_comp;

/* ---- tuning parameters ---- */

u32 _awb_parameter[AWBP_NUM] = {
	1, 15, 1, 15, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 36, 36, 36, 36, 36, 36,
	36, 36, 36, 36, 36, 36, 36, 36, 36, 128, 512, 128, 512, 256, 0, 256, 4095, 16, 240, 1,
};
u32 _pixel_cnt_th = 25;
u32 _awb_lowlight_rg_th[2] = { 65, 390 };
u32 _AwbPointPos[2] = { 10, 0 };	/* fraction bits; the least change of a zone that counts */
u32 _awb_cof[2] = { 1, 4 };		/* frames to smooth over; the least change of the gains */
u32 _awb_mf_para[MF_NUM] = { 0, 0, 256, 256, 256, 256 };
u32 _awb_mode[MODE_NUM] = { 12, 100, 20000 };
u32 _awb_ct = 5000;
u32 _awb_ct_last = 5000;
u32 _wb_static[2] = { 1772, 1836 };
u32 _light_src[LIGHT_GREY_WORLD + 1] = {
	256, 229, 212, 252, 447, 154, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
u32 _light_src_num = 3;
u32 _rg_pos[AWB_MAX_NODES] = {
	168, 183, 201, 218, 236, 256, 271, 289, 307, 325, 342, 360, 378, 395, 432,
};
u32 _bg_pos[AWB_MAX_NODES] = {
	160, 180, 199, 217, 236, 256, 273, 292, 310, 329, 348, 366, 385, 403, 436,
};
u32 _awb_ct_th_ot_luxhigh[4] = { 5000, 4500, 6500, 7000 };
u32 _awb_ct_th_ot_luxlow[4] = { 4800, 3800, 6500, 7000 };
u32 _awb_ct_th_in[4] = { 1000, 500, 12500, 13000 };
u32 _awb_ct_para_ot[2] = { 1, 8 };
u32 _awb_ct_para_in[2] = { 0, 8 };
u32 _awb_dis_tw[3] = { 0, 2048, 1536 };
u32 _rgbg_weight[AWB_ZONES] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 8, 57,
	0, 0, 0, 0, 0, 1, 3, 7, 9, 12, 19, 47, 114, 256, 236,
	0, 0, 0, 0, 2, 11, 30, 69, 98, 140, 256, 249, 236, 142, 13,
	0, 0, 0, 4, 21, 67, 126, 256, 241, 255, 210, 123, 41, 7, 0,
	0, 0, 2, 23, 107, 220, 256, 256, 152, 71, 25, 6, 1, 0, 0,
	0, 1, 9, 61, 216, 256, 249, 79, 11, 1, 0, 0, 0, 0, 0,
	0, 2, 24, 118, 256, 256, 68, 5, 0, 0, 0, 0, 0, 0, 0,
	1, 8, 61, 206, 256, 143, 15, 0, 0, 0, 0, 0, 0, 0, 0,
	2, 23, 123, 256, 256, 46, 2, 0, 0, 0, 0, 0, 0, 0, 0,
	3, 38, 198, 256, 182, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	5, 70, 256, 256, 55, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	13, 256, 256, 132, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	19, 195, 209, 31, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	20, 256, 99, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	59, 234, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
u32 _color_temp_mesh[AWB_ZONES] = {
	220, 220, 229, 244, 260, 274, 274, 296, 319, 342, 364, 384, 405, 425, 435,
	220, 220, 220, 232, 248, 265, 274, 286, 309, 332, 353, 375, 395, 415, 435,
	220, 220, 220, 221, 236, 254, 267, 276, 299, 322, 344, 366, 386, 406, 435,
	218, 220, 220, 220, 226, 243, 256, 272, 290, 313, 334, 357, 378, 397, 435,
	205, 210, 216, 220, 220, 232, 245, 260, 280, 303, 325, 347, 368, 388, 435,
	192, 197, 202, 208, 213, 220, 233, 248, 264, 293, 314, 337, 359, 378, 421,
	181, 185, 191, 196, 202, 208, 213, 238, 254, 284, 306, 329, 351, 370, 413,
	168, 173, 178, 184, 189, 196, 200, 206, 242, 258, 296, 319, 342, 361, 403,
	150, 161, 166, 172, 177, 184, 188, 194, 200, 247, 262, 310, 332, 354, 395,
	131, 139, 149, 159, 165, 171, 176, 181, 187, 193, 250, 300, 323, 344, 385,
	112, 120, 130, 140, 150, 160, 163, 169, 175, 180, 185, 191, 313, 335, 376,
	97, 102, 112, 122, 132, 143, 152, 160, 163, 168, 174, 179, 185, 325, 368,
	90, 92, 94, 103, 113, 124, 133, 143, 153, 160, 161, 167, 172, 178, 358,
	81, 83, 85, 87, 90, 92, 115, 125, 135, 145, 155, 222, 160, 166, 353,
	75, 75, 75, 75, 75, 76, 78, 80, 83, 85, 122, 132, 142, 151, 336,
};
u32 _awb_wght[AWB_ZONES] = { [0 ... AWB_ZONES - 1] = 1 };
u32 _rgbg_weight_ot[AWB_ZONES] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 45, 40, 25, 4, 2, 0, 0, 0, 0,
	0, 1, 2, 18, 39, 53, 193, 179, 150, 70, 1, 0, 0, 0, 0,
	5, 2, 81, 145, 179, 193, 232, 206, 90, 24, 1, 0, 0, 0, 0,
	13, 94, 172, 243, 255, 256, 240, 103, 26, 4, 0, 0, 0, 0, 0,
	20, 137, 232, 255, 256, 256, 83, 20, 3, 0, 0, 0, 0, 0, 0,
	24, 149, 238, 256, 256, 139, 17, 2, 0, 0, 0, 0, 0, 0, 0,
	25, 150, 232, 255, 167, 38, 2, 0, 0, 0, 0, 0, 0, 0, 0,
	13, 145, 214, 213, 56, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 157, 188, 107, 17, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 131, 130, 55, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
u32 _ls_w_lut[AWB_LIGHT_LUT_SIZE] = {
	256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
	256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 254, 252, 250, 248, 246, 244, 242, 240, 238,
	236, 234, 233, 231, 229, 227, 225, 224, 222, 220, 218, 217, 215, 213, 212, 210, 208, 207, 205,
	203, 202, 200, 199, 197, 195, 194, 192, 191, 189, 188, 186, 185, 183, 182, 181, 179, 178, 176,
	175, 174, 172, 171, 170, 168, 167, 166, 164, 163, 162, 160, 159, 158, 157, 155, 154, 153, 152,
	151, 149, 148, 147, 146, 145, 144, 142, 141, 140, 139, 138, 137, 136, 135, 134, 133, 132, 131,
	130, 129, 128, 127, 126, 125, 124, 123, 122, 121, 120, 119, 118, 117, 116, 115, 114, 113, 112,
	112, 111, 110, 109, 108, 107, 106, 106, 105, 104, 103, 102, 101, 101, 100, 99, 98, 98, 97, 96, 95,
	94, 94, 93, 92, 92, 91, 90, 89, 89, 88, 87, 87, 86, 85, 85, 84, 83, 83, 82, 81, 81, 80, 79, 79,
	78, 78, 77, 76, 76, 75, 75, 74, 73, 73, 72, 72, 71, 71, 70, 69, 69, 68, 68, 67, 67, 66, 66, 65,
	65, 64, 64, 63, 63, 62, 62, 61, 61, 60, 60, 59, 59, 58, 58, 57, 57, 57, 56, 56, 55, 55, 54, 54,
	53, 53, 53, 52, 52, 51, 51, 51, 50, 50, 49, 49, 49, 48, 48, 48, 47, 47, 46, 46, 46, 45, 45, 45,
	44, 44, 44, 43, 43, 43, 42, 42, 42, 41, 41, 41, 40, 40, 40, 39, 39, 39, 38, 38, 38, 37, 37, 37,
	37, 36, 36, 36, 35, 35, 35, 35, 34, 34, 34, 34, 33, 33, 33, 33, 32, 32, 32, 32, 31, 31, 31, 31,
	30, 30, 30, 30, 29, 29, 29, 29, 28, 28, 28, 28, 28, 27, 27, 27, 27, 26, 26, 26, 26, 26, 25, 25,
	25, 25, 25, 24, 24, 24, 24, 24, 24, 23, 23, 23, 23, 23, 22, 22, 22, 22, 22, 22, 21, 21, 21, 21,
	21, 21, 20, 20, 20, 20, 20, 20, 19, 19, 19, 19, 19, 19, 19, 18, 18, 18, 18, 18, 18, 18, 17, 17,
	17, 17, 17, 17, 17, 16, 16, 16, 16, 16, 16, 16, 16, 15, 15, 15, 15, 15, 15, 15, 15, 15, 14, 14,
	14, 14, 14, 14, 14, 14, 14, 13, 13, 13, 13, 13, 13, 13, 13, 13, 12, 12, 12, 12, 12, 12, 12, 12,
	12, 12, 12, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 10, 10, 10, 10, 10, 10, 10, 10, 10,
	10, 10, 10, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
	8, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
	6, 6, 6, 6, 6, 6, 6,
};
/* not in the tuning file */
u32 _rgbg_weight_global[AWB_ZONES] = { [0 ... AWB_ZONES - 1] = 128 };
u32 _awb_cluster[CL_NUM] = { 0, 300, 300, 300, 2, 10, 0, 0, 0, 32 };
u32 _awb_trend[7] = { 1, 1024, 1024, 1024, 1024, 1024, 1024 };	/* on, then struct tisp_awb_ct_trend */

/* the tuning file's version of these two, and which of the versions counts */
u32 awb_cluster_api_para[CL_NUM] = { 0, 300, 300, 300, 2, 10, 0, 0, 0, 32 };
u32 awb_trend_api_para[7] = { 1, 1024, 1024, 1024, 1024, 1024, 1024 };
enum {
	API_STATUS,	/* API_FILE, API_USER, or else the last one set */
	API_LAST,	/* API_USER after the user set something */
	API_NUM
};
enum { API_FILE = 1, API_USER = 2 };
u32 awb_cluster_api_status[API_NUM];
u32 awb_trend_api_status[API_NUM];

/* in the order of struct tisp_tuning */
static const struct tisp_param awb_params[] = {
	TISP_PARAM(_awb_parameter),
	TISP_PARAM1(_pixel_cnt_th),
	TISP_PARAM(_awb_lowlight_rg_th),
	TISP_PARAM(_AwbPointPos),
	TISP_PARAM(_awb_cof),
	TISP_PARAM(_awb_mf_para),
	TISP_PARAM(_awb_mode),
	TISP_PARAM1(_awb_ct),
	TISP_PARAM1(_awb_ct_last),
	TISP_PARAM(_wb_static),
	TISP_PARAM(_light_src),
	TISP_PARAM1(_light_src_num),
	TISP_PARAM(_rg_pos),
	TISP_PARAM(_bg_pos),
	TISP_PARAM(_awb_ct_th_ot_luxhigh),
	TISP_PARAM(_awb_ct_th_ot_luxlow),
	TISP_PARAM(_awb_ct_th_in),
	TISP_PARAM(_awb_ct_para_ot),
	TISP_PARAM(_awb_ct_para_in),
	TISP_PARAM(_awb_dis_tw),
	TISP_PARAM(_rgbg_weight),
	TISP_PARAM(_color_temp_mesh),
	TISP_PARAM(_awb_wght),
	TISP_PARAM(_rgbg_weight_ot),
	TISP_PARAM(_ls_w_lut),
	TISP_PARAM(awb_cluster_api_status),
	TISP_PARAM(awb_cluster_api_para),
	TISP_PARAM(awb_trend_api_status),
	TISP_PARAM(awb_trend_api_para),
};

/* ---- state ---- */

/* the statistics: sums of the colours, of the infrared and pixel counts */
u32 awb_array_r[AWB_ZONES];
u32 awb_array_g[AWB_ZONES];
u32 awb_array_b[AWB_ZONES];
u32 awb_array_ir[AWB_ZONES];
u32 awb_array_p[AWB_ZONES];

/* the ct_th and ct_para in use */
u32 _awb_ct_th_inter[4];
u32 _awb_ct_wgt_inter[2];

struct awb_ct_param IspAwbCtDetectParam;
struct awb_fpga_param IspAwbFpgaParam;

/*
 * The zones' R/G, and after the last one B/G. Unlike all other tables this
 * has rows as long as there are columns.
 */
u32 zone_rgbg[2 * AWB_ZONES];
u32 zone_rgbg_last[2 * AWB_ZONES];
u32 zone_pix_cnt[AWB_ZONES];	/* packed too */

/* the zones' weights: by the number of pixels, by the colour, and the latter without the outliers */
u32 zone_pix_wgh[AWB_ZONES];
u32 rgbg_wght[AWB_ZONES];
u32 rgbg_d_wght[AWB_ZONES];
u32 rgbg_dis[AWB_ZONES];		/* squared distance to the mean */

/* zones whose colour is in a cell of the mesh */
#define AWB_CELLS	(AWB_MAX_NODES - 1)
u32 Cluster_rgbg_index_num[AWB_CELLS][AWB_CELLS];

/* the most frequent cells, which are the starting points of the clusters */
#define AWB_TOP_CELLS		12
#define AWB_CLUSTERS		(AWB_TOP_CELLS * 5)	/* four corners and the centre */
struct {
	u32 rg[AWB_TOP_CELLS];
	u32 bg[AWB_TOP_CELLS];
	u32 num[AWB_TOP_CELLS];
} Cluster_rgbg_index_max;

struct {
	u32 rg[AWB_CLUSTERS];
	u32 bg[AWB_CLUSTERS];
	u32 cnt[AWB_CLUSTERS];
} Cluster_rgbg_value1;

struct {
	u32 rg[AWB_CLUSTERS];
	u32 bg[AWB_CLUSTERS];
	u32 cnt[AWB_CLUSTERS];		/* later the cluster's weight */
	u32 weight[AWB_CLUSTERS];
} Cluster_rgbg_value2;

/* the last results */
static u32 AWBRgI[AWB_HISTORY] = { [0 ... AWB_HISTORY - 1] = 1024 };
static u32 AWBBgI[AWB_HISTORY] = { [0 ... AWB_HISTORY - 1] = 1024 };
static u32 AWBCTI[AWB_HISTORY] = { [0 ... AWB_HISTORY - 1] = 5000 };
static u32 first_frame = 1;
static u32 awb_gain_original[2];	/* the white point that the gains were set for */

/* sums over all zones and their number */
static u32 awb_rg_global, awb_bg_global;
static u32 awb_pix_cnt[2];

static struct tisp_awb_zone tisp_wb_zone_attr;

/* stat: the mean colour, and the gains in use */
static struct tisp_wb_attr tisp_wb_attr;
static u32 _ev = 400 << 10;
static u32 awb_moa;			/* the user changed something: write the gains again */
static u32 awb_frz;			/* the user does not want new gains */
static u32 awb_ct_manual;
static u32 awb_first;			/* the zones have been set */
static u32 awb_dn_refresh_flag;		/* keep the state when the parameters are loaded again */
static u32 ModeFlag;			/* 1: very dark */
static u32 tawb_custom_en;		/* an algorithm in user space does the AWB */

u32 awb_gr_offset = 1024, awb_gb_offset = 1024;
u32 _awb_ct_last_offset;		/* not used */

static u32 awb_abs_diff(u32 a, u32 b)
{
	return a > b ? a - b : b - a;
}

/* ---- registers ---- */

/* block 1: AWB, 2: the gains, other: no update needed */
void system_reg_write_awb(int block, u32 reg, u32 value)
{
	if (block == 1)
		system_reg_write(AWB_UPDATE, 1);
	else if (block == 2)
		system_reg_write(GB_UPDATE, 1);
	system_reg_write(reg, value);
}

static void awb_write_limits(u32 reg, const u32 *limits)
{
	system_reg_write_awb(1, reg, limits[1] << 16 | limits[0]);
}

/* in the dark every blue is taken */
static void awb_write_dark_limits(void)
{
	awb_write_limits(AWB_RG_TH, _awb_lowlight_rg_th);
	system_reg_write_awb(1, AWB_BG_TH, 0x3ff << 16 | 1);
}

int tiziano_awb_set_lum_th_freq(void)
{
	const u32 *p = _awb_parameter;
	u32 mean = 0, dgain = 1024;

	tisp_ae_mean_update(&mean, &dgain);
	mean = min(mean, p[AWBP_MAX_MEAN]) * dgain >> 10;
	if (mean == 0)
		mean = 1;
	system_reg_write_awb(1, AWB_LUM_FREQ, p[AWBP_FREQ2] << 16 | p[AWBP_FREQ1] << 8 | mean);
	return 0;
}

static void awb_write_sizes(u32 reg, const u32 *size)
{
	int i;

	for (i = 0; i < 3; i++, size += 4)
		system_reg_write(reg + i * 4, size[3] << 24 | size[2] << 16 | size[1] << 8 | size[0]);
	system_reg_write(reg + 12, size[2] << 16 | size[1] << 8 | size[0]);
}

int tiziano_awb_set_hardware_param(void)
{
	const u32 *p = _awb_parameter;

	if (!awb_first) {
		awb_first = 1;
		system_reg_write(AWB_ZONE_CONFIG, p[AWBP_COLS] << 28 | p[AWBP_VSTART] << 16 |
				 p[AWBP_ROWS] << 12 | p[AWBP_HSTART]);
		awb_write_sizes(AWB_ZONE_H_SIZE, &p[AWBP_H_SIZE]);
		awb_write_sizes(AWB_ZONE_V_SIZE, &p[AWBP_V_SIZE]);
	}
	if (_light_src[LIGHT_GREY_WORLD]) {
		/* everything counts */
		system_reg_write_awb(1, AWB_RG_TH, 0xfff << 16 | 1);
		system_reg_write_awb(1, AWB_BG_TH, 0xfff << 16 | 1);
		system_reg_write_awb(1, AWB_LUMA_TH, 0x100);
		system_reg_write_awb(1, AWB_LUMA_TH2, 0xffff0100);
		return 0;
	}
	if (ModeFlag == 1) {
		awb_write_dark_limits();
	} else if (ModeFlag == 0) {
		awb_write_limits(AWB_RG_TH, &p[AWBP_RG_LOW]);
		awb_write_limits(AWB_BG_TH, &p[AWBP_BG_LOW]);
	}
	awb_write_limits(AWB_LUMA_TH, &p[AWBP_LUMA_LOW]);
	awb_write_limits(AWB_LUMA_TH2, &p[AWBP_LUMA2_LOW]);
	tiziano_awb_set_lum_th_freq();
	return 0;
}

/* the reverse: 14 register values to _awb_parameter's layout */
void JZ_Isp_Awb_Reg2par(u32 *p, const u32 *regs)
{
	int i;

	p[AWBP_HSTART] = regs[0] & 0x7ff;
	p[AWBP_ROWS] = regs[0] >> 12 & 0xf;
	p[AWBP_VSTART] = regs[0] >> 16 & 0x7ff;
	p[AWBP_COLS] = regs[0] >> 28;
	for (i = 0; i < AWB_MAX_NODES; i++) {
		p[AWBP_H_SIZE + i] = regs[1 + i / 4] >> i % 4 * 8 & 0x7f;
		p[AWBP_V_SIZE + i] = regs[5 + i / 4] >> i % 4 * 8 & 0x7f;
	}
	p[AWBP_RG_LOW] = regs[9] & 0xfff;
	p[AWBP_RG_HIGH] = regs[9] >> 16 & 0xfff;
	p[AWBP_BG_LOW] = regs[10] & 0xfff;
	p[AWBP_BG_HIGH] = regs[10] >> 16 & 0xfff;
	p[AWBP_LUMA_LOW] = regs[11] & 0xffff;
	p[AWBP_LUMA_HIGH] = regs[11] >> 16;
	p[AWBP_LUMA2_LOW] = regs[12] & 0xffff;
	p[AWBP_LUMA2_HIGH] = regs[12] >> 16;
	p[AWBP_MAX_MEAN] = regs[13] & 0xff;
	p[AWBP_FREQ1] = regs[13] >> 8 & 0xff;
	p[AWBP_FREQ2] = regs[13] >> 16 & 0xf;
}

/* do the user's settings count, not the tuning file's? */
static bool awb_api_is_user(const u32 *status)
{
	return status[API_STATUS] == API_USER ||
	       (status[API_STATUS] != API_FILE && status[API_LAST] == API_USER);
}

/* the two gain registers for gains with 256 for 1.0, corrected for the colour temperature */
void JZ_Isp_Awb_Awbg2reg(const u32 *gain, u32 *regs)
{
	u32 r = gain[0] * 4, b = gain[1] * 4;
	const u32 *trend = awb_api_is_user(awb_trend_api_status) ? _awb_trend : awb_trend_api_para;

	if (trend[0] == 1) {
		/* pairs for a high, a medium and a low temperature */
		u32 ct = ACCESS_ONCE(_awb_ct);
		const u32 *t = &trend[ct >= 5000 ? 1 : ct > 3000 ? 3 : 5];

		awb_gr_offset = t[0];
		awb_gb_offset = t[1];
		r += awb_gr_offset - 1024;
		b += awb_gb_offset - 1024;
	}
	regs[0] = GB_GAIN_GREEN | min_t(u32, r, GB_GAIN_MAX);
	regs[1] = GB_GAIN_GREEN | min_t(u32, b, GB_GAIN_MAX);
}

/* sets the gains mf[MF_NOW], corrected for this sensor's difference to the tuned one, or the user's */
void Tiziano_awb_set_gain(const u32 *mf, u32 q, const u32 *wb_static)
{
	u32 half = 1 << (q - 1), gain[2], regs[2];
	int i;

	for (i = 0; i < 2; i++) {
		gain[i] = (fix_point_mult2_32(q, mf[MF_NOW + i] << q, wb_static[i]) + half) >> q;
		tisp_wb_attr.stat[2 + i] = (WB_ONE << 8) / gain[i];
	}
	if (tisp_wb_attr.mode >= 1 && tisp_wb_attr.mode <= 8) {
		gain[0] = tisp_wb_attr.rgain;
		gain[1] = tisp_wb_attr.bgain;
	} else if (tisp_wb_attr.mode == 9) {
		gain[0] = (tisp_wb_attr.rgain + 64) * gain[0] >> 6;
		gain[1] = (tisp_wb_attr.bgain + 64) * gain[1] >> 6;
	}
	JZ_Isp_Awb_Awbg2reg(gain, regs);
	if (!awb_frz)
		for (i = 0; i < 4; i++)
			system_reg_write_awb(2, GB_GAIN + i * 4, regs[i % 2]);
	awb_moa = 0;
}

void tiziano_awb_dump(void)
{
	static int DumpNum;
	u32 reg;

	if (DumpNum)
		return;
	DumpNum = 1;
	isp_printf(ISP_ERROR_LEVEL, "-----awb regs dump-----\n");
	for (reg = AWB_UPDATE; reg <= AWB_LAST_REG; reg += 4)
		isp_printf(ISP_ERROR_LEVEL, "0x%x: 0x%xx\n", reg, system_reg_read(reg));
}

/* ---- statistics ---- */

/* unpacks the hardware's 16 bytes per zone */
void JZ_Isp_Get_Awb_Statistics(const u32 *p, u32 layout)
{
	u32 rows = layout >> 12 & 0xf, cols = layout >> 28, x, y;

	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++, p += 4) {
			u32 i = y * AWB_MAX_NODES + x;

			awb_array_r[i] = p[0] & 0x1fffff;
			awb_array_g[i] = (p[1] & 0x3ff) << 11 | p[0] >> 21;
			awb_array_b[i] = p[1] >> 10 & 0x1fffff;
			awb_array_ir[i] = (p[2] & 0xfffff) << 1 | p[1] >> 31;
			awb_array_p[i] = (p[3] & 1) << 12 | p[2] >> 20;
		}
	}
}

int awb_interrupt_static(void)
{
	void *buf = tispinfo.awb.vaddr + system_reg_read(AWB_DMA_INDEX) * AWB_DMA_SIZE;
	struct tisp_event event = { .id = TISP_EVENT_AWB };

	private_dma_cache_sync(NULL, buf, AWB_DMA_SIZE, DMA_BIDIRECTIONAL);
	JZ_Isp_Get_Awb_Statistics(buf, AWB_ZONE_LAYOUT);
	tiziano_awb_set_lum_th_freq();
	tisp_event_push(0, &event);
	return 1;
}

/* ---- the white point ---- */

/* y(v) on the line through (x0, y0) and (x1, y1); the y have q fraction bits as v, the x none */
u32 ISPAWBInterpolation2(u32 q, u32 v, u32 x0, u32 x1, u32 y0, u32 y1)
{
	u32 d = fix_point_mult2_32(q, awb_abs_diff(y0, y1), v - (x0 << q));

	d = fix_point_div_32(q, d, (x1 - x0) << q);
	return y1 < y0 ? y0 - d : y0 + d;
}

/* the same for integer y; the result has q fraction bits */
u32 ISPAWBInterpolation1(u32 q, u32 v, u32 x0, u32 x1, u32 y0, u32 y1)
{
	return ISPAWBInterpolation2(q, v, x0, x1, y0 << q, y1 << q);
}

/* after awb_clamp_colour() only possible if the positions are not in order */
static bool awb_outside(u32 q, u32 v, const u32 *pos)
{
	return v < pos[0] << q || v > pos[AWB_MAX_NODES - 1] << q;
}

/* the first i with pos[i - 1] <= v < pos[i], or AWB_MAX_NODES for the last point or none */
static int awb_find_cell(u32 q, u32 v, const u32 *pos)
{
	int i;

	if (v != pos[AWB_MAX_NODES - 1] << q)
		for (i = 1; i < AWB_MAX_NODES; i++)
			if (v >= pos[i - 1] << q && v < pos[i] << q)
				return i;
	return AWB_MAX_NODES;
}

/* the value of a mesh, whose rows are values of B/G, at a colour in the cell (ir, ib) */
static u32 awb_mesh_value(const struct awb_ct_param *p, const u32 *mesh, u32 rg, u32 bg, int ir, int ib)
{
	u32 q = p->pointpos[0], y0, y1;
	const u32 *m = &mesh[(ib - 1) * AWB_MAX_NODES + ir - 1], *next = m + AWB_MAX_NODES;
	const u32 *xr = &p->rg_pos[ir - 1], *xb = &p->bg_pos[ib - 1];

	if (ir == AWB_MAX_NODES && ib == AWB_MAX_NODES)
		return m[0] << q;
	if (ir == AWB_MAX_NODES)
		return ISPAWBInterpolation1(q, bg, xb[0], xb[1], m[0], next[0]);
	if (ib == AWB_MAX_NODES)
		return ISPAWBInterpolation1(q, rg, xr[0], xr[1], m[0], m[1]);
	y0 = ISPAWBInterpolation1(q, rg, xr[0], xr[1], m[0], m[1]);
	y1 = ISPAWBInterpolation1(q, rg, xr[0], xr[1], next[0], next[1]);
	return ISPAWBInterpolation2(q, bg, xb[0], xb[1], y0, y1);
}

/* reduces a weight by how far colour temperature ct is off the range th, see struct awb_ct_param */
u32 func_zone_ct_weight(u32 ct, const u32 *th, u32 outside, u32 q, u32 weight, u32 slope_high, u32 slope_low)
{
	u32 w = outside << q;

	if (ct < th[3] && ct > th[1]) {
		if (ct > th[2])
			w += fix_point_mult2_32(q, (th[3] - ct) << q, slope_high);
		else if (ct < th[0])
			w += fix_point_mult2_32(q, (ct - th[1]) << q, slope_low);
		else
			w = WB_ONE << q;
	}
	return fix_point_div_32(q, fix_point_mult2_32(q, weight, w), WB_ONE << q);
}

static u32 awb_clamp_colour(u32 q, u32 v, const u32 *pos)
{
	u32 last = pos[AWB_MAX_NODES - 1] << q;

	return v > last ? last : max(v, pos[0] << q);
}

/* squared distance of a zone's colour, with q fraction bits, from an integer one */
static u32 awb_distance2(u32 q, const u32 *zrg, const u32 *zbg, u32 rg, u32 bg)
{
	u32 half = 1 << (q - 1);
	u32 dr = awb_abs_diff((*zrg + half) >> q, rg), db = awb_abs_diff((*zbg + half) >> q, bg);

	return dr * dr + db * db;
}

/* weighs the zones by the mesh, and by the colour temperature if so wanted */
static void awb_weigh_by_mesh(const struct awb_ct_param *p, const u32 *rgbg)
{
	u32 q = p->pointpos[0], n = p->rows * p->cols, x, y;
	const u32 *th = p->ct_th;
	u32 slope_high = 0, slope_low = 0;

	if (p->ct_para[0] == 1) {
		u32 rise = (WB_ONE - p->ct_para[1]) << q;

		slope_high = fix_point_div_32(q, rise, (th[3] - th[2]) << q);
		slope_low = fix_point_div_32(q, rise, (th[0] - th[1]) << q);
	}
	for (y = 0; y != p->rows; y++) {
		for (x = 0; x != p->cols; x++, rgbg++) {
			u32 rg = rgbg[0], bg = rgbg[n], w = 0;
			int ir = awb_find_cell(q, rg, p->rg_pos), ib = awb_find_cell(q, bg, p->bg_pos);
			bool rg_out = awb_outside(q, rg, p->rg_pos), bg_out = awb_outside(q, bg, p->bg_pos);

			/*
			 * The original takes column -1 for a zone outside in R/G:
			 * the last one of the row before.  It also counts in front
			 * of the table, where there is no such row; not here.
			 */
			if (rg_out && !bg_out && min(ib, AWB_CELLS) > 1)
				Cluster_rgbg_index_num[min(ib, AWB_CELLS) - 2][AWB_CELLS - 1]++;
			if (!rg_out && !bg_out) {
				Cluster_rgbg_index_num[min(ib, AWB_CELLS) - 1][min(ir, AWB_CELLS) - 1]++;
				w = awb_mesh_value(p, p->weight, rg, bg, ir, ib);
				if (p->ct_para[0] == 1) {
					u32 mired = awb_mesh_value(p, p->ct_mesh, rg, bg, ir, ib) >> q;

					w = func_zone_ct_weight(1000000 / mired, th, p->ct_para[1], q, w,
								slope_high, slope_low);
				}
			}
			rgbg_wght[y * AWB_MAX_NODES + x] = w;
		}
	}
}

/* raises the weight of the zones near a known white point */
static void awb_weigh_by_lights(const struct awb_ct_param *p, const u32 *rgbg)
{
	static const u32 far[] = { 0x21c, 0x23c, 0x267, 0x2a7, 0x332 };	/* weights 5, 4 ... 1 */
	u32 q = p->pointpos[0], n = p->rows * p->cols, x, y, d, w;
	/* a longer list than the table would overrun it */
	int num = min_t(u32, p->light_num, AWB_MAX_LIGHTS), i, k;

	for (k = 0; k < num; k++) {
		const u32 *light = &p->light_src[k * 2], *z = rgbg;

		for (y = 0; y != p->rows; y++) {
			for (x = 0; x != p->cols; x++, z++) {
				u32 *weight = &rgbg_wght[y * AWB_MAX_NODES + x];

				d = awb_distance2(q, z, z + n, light[0] - 1, light[1] - 1);
				if (d < AWB_LIGHT_LUT_SIZE) {
					w = p->light_lut[d];
				} else {
					for (i = 0; i < ARRAY_SIZE(far) && d >= far[i]; i++)
						;
					w = ARRAY_SIZE(far) - i;
				}
				*weight = max(*weight, w << q);
			}
		}
	}
}

/* takes the cells with the most zones and puts five clusters in each */
static void awb_init_clusters(const struct awb_ct_param *p)
{
	int k, r, b, i, j;
	u32 *rg = Cluster_rgbg_value1.rg, *bg = Cluster_rgbg_value1.bg;

	for (k = 0; k < AWB_TOP_CELLS; k++) {
		u32 *top_rg = &Cluster_rgbg_index_max.rg[k], *top_bg = &Cluster_rgbg_index_max.bg[k];
		u32 *top_num = &Cluster_rgbg_index_max.num[k];

		for (b = 0; b < AWB_CELLS; b++) {
			for (r = 0; r < AWB_CELLS; r++) {
				if (Cluster_rgbg_index_num[b][r] > *top_num) {
					*top_rg = r;
					*top_bg = b;
					*top_num = Cluster_rgbg_index_num[b][r];
				}
			}
		}
		Cluster_rgbg_index_num[*top_bg][*top_rg] = 0;
	}

	for (k = 0; k < AWB_TOP_CELLS; k++, rg += 5, bg += 5) {
		const u32 *xr = &p->rg_pos[Cluster_rgbg_index_max.rg[k]];
		const u32 *xb = &p->bg_pos[Cluster_rgbg_index_max.bg[k]];

		rg[0] = xr[0];
		bg[0] = xb[0];
		rg[1] = xr[0];
		bg[1] = xb[1];
		rg[2] = (xr[0] + 1 + xr[1]) >> 1;
		bg[2] = (xb[0] + 1 + xb[1]) >> 1;
		rg[3] = xr[1];
		bg[3] = xb[0];
		rg[4] = xr[1];
		bg[4] = xb[1];
	}

	/* neighbour cells have corners in common */
	rg = Cluster_rgbg_value1.rg;
	bg = Cluster_rgbg_value1.bg;
	for (i = 0; i < AWB_CLUSTERS; i++) {
		if (!rg[i] || !bg[i])
			continue;
		for (j = i + 1; j < AWB_CLUSTERS; j++) {
			if (rg[i] == rg[j] && bg[i] == bg[j]) {
				rg[j] = 0;
				bg[j] = 0;
			}
		}
	}
}

/* moves a cluster to the mean of the zones near it, until it stays */
static void awb_move_cluster(const struct awb_ct_param *p, const u32 *rgbg, u32 *rg, u32 *bg, u32 *cnt)
{
	u32 q = p->pointpos[0], tolerance = p->cluster[CL_TOLERANCE], pass, x, y;

	for (pass = 1; ; pass++) {
		u32 n = 0, rsum = 0, bsum = 0, r, b;

		for (y = 0; y != p->rows; y++) {
			const u32 *z = &rgbg[y * AWB_MAX_NODES];

			for (x = 0; x != p->cols; x++, z++) {
				if (awb_distance2(q, z, z + AWB_ZONES, *rg, *bg) <= p->cluster[CL_SEARCH_R2]) {
					rsum += z[0];
					bsum += z[AWB_ZONES];
					n++;
				}
			}
		}
		if (n == 0)
			break;
		r = (rsum + (n >> 1)) / n >> q;
		b = (bsum + (n >> 1)) / n >> q;
		if (awb_abs_diff(r, *rg) <= tolerance && awb_abs_diff(b, *bg) <= tolerance)
			break;
		if (pass > p->cluster[CL_PASSES])
			break;
		*rg = r;
		*bg = b;
		*cnt = n;
	}
}

/* takes the largest cluster, adds all those near it, and so on */
static void awb_merge_clusters(const struct awb_ct_param *p)
{
	typeof(Cluster_rgbg_value1) *from = &Cluster_rgbg_value1;
	typeof(Cluster_rgbg_value2) *to = &Cluster_rgbg_value2;
	int i, j;

	for (i = 0; i < AWB_CLUSTERS; i++) {
		u32 n = 0, rsum = 0, bsum = 0;

		for (j = 0; j < AWB_CLUSTERS; j++) {
			if (from->cnt[j] > to->cnt[i]) {
				to->cnt[i] = from->cnt[j];
				to->rg[i] = from->rg[j];
				to->bg[i] = from->bg[j];
			}
		}
		if (to->cnt[i] == 0)
			break;
		for (j = 0; j < AWB_CLUSTERS; j++) {
			u32 dr = awb_abs_diff(to->rg[i], from->rg[j]), db = awb_abs_diff(to->bg[i], from->bg[j]);

			if (from->cnt[j] && dr * dr + db * db <= p->cluster[CL_MERGE_R2]) {
				n += from->cnt[j];
				rsum += from->cnt[j] * from->rg[j];
				bsum += from->cnt[j] * from->bg[j];
				from->cnt[j] = 0;
			}
		}
		if (n) {
			to->cnt[i] = 0;
			to->rg[i] = (rsum + (n >> 1)) / n;
			to->bg[i] = (bsum + (n >> 1)) / n;
		}
	}
}

/*
 * Finds the main colours of the picture, and multiplies the zones' weights
 * with the importance of the colour that they belong to: the number of its
 * zones and their mean weight.
 */
static void awb_weigh_by_clusters(const struct awb_ct_param *p, const u32 *rgbg)
{
	typeof(Cluster_rgbg_value2) *c = &Cluster_rgbg_value2;
	u32 q = p->pointpos[0], r2 = p->cluster[CL_ZONE_R2], max = 0, x, y;
	int i;

	awb_init_clusters(p);
	for (i = 0; i < AWB_CLUSTERS; i++)
		if (Cluster_rgbg_value1.rg[i] && Cluster_rgbg_value1.bg[i])
			awb_move_cluster(p, rgbg, &Cluster_rgbg_value1.rg[i], &Cluster_rgbg_value1.bg[i],
					 &Cluster_rgbg_value1.cnt[i]);
	awb_merge_clusters(p);

	for (i = 0; i < AWB_CLUSTERS; i++) {
		if (!c->rg[i] || !c->bg[i])
			continue;
		c->cnt[i] = 0;
		c->weight[i] = 0;
		for (y = 0; y != p->rows; y++) {
			for (x = 0; x != p->cols; x++) {
				const u32 *z = &rgbg[y * AWB_MAX_NODES + x];
				u32 w = rgbg_wght[y * AWB_MAX_NODES + x];

				if (w && awb_distance2(q, z, z + AWB_ZONES, c->rg[i], c->bg[i]) <= r2) {
					c->cnt[i]++;
					c->weight[i] += w;
				}
			}
		}
	}
	for (i = 0; i < AWB_CLUSTERS; i++)
		if (c->cnt[i])
			c->weight[i] = ((c->cnt[i] >> 1) + c->weight[i]) / c->cnt[i];
	for (i = 0; i < AWB_CLUSTERS; i++)
		max = max(max, c->weight[i]);
	for (i = 0; i < AWB_CLUSTERS; i++)
		if (c->cnt[i])
			c->cnt[i] = (c->cnt[i] * c->weight[i] + (max >> 1)) / max;

	max = 0;
	for (i = 0; i < AWB_CLUSTERS; i++)
		max = max(max, c->cnt[i]);
	for (y = 0; y != p->rows; y++) {
		for (x = 0; x != p->cols; x++) {
			const u32 *z = &rgbg[y * AWB_MAX_NODES + x];
			u32 *w = &rgbg_wght[y * AWB_MAX_NODES + x];
			int best = -1;

			for (i = 0; i < AWB_CLUSTERS; i++)
				if (c->rg[i] && c->bg[i] &&
				    awb_distance2(q, z, z + AWB_ZONES, c->rg[i], c->bg[i]) <= r2 &&
				    (best < 0 || c->cnt[i] > c->cnt[best]))
					best = i;
			if (best >= 0)
				*w *= c->cnt[best];
			*w = ((max >> 1) + *w) / max;
		}
	}
}

/* the zones' mean colour, weighted with "weight" and the other two weights; 0 if all are 0 */
static u64 awb_mean_colour(const struct awb_ct_param *p, const u32 *rgbg, const u32 *weight, u32 *rg, u32 *bg)
{
	u32 q = p->pointpos[0], n = p->rows * p->cols, x, y, w;
	u64 rsum = 0, bsum = 0, wsum = 0;

	for (y = 0; y != p->rows; y++) {
		for (x = 0; x != p->cols; x++, rgbg++) {
			u32 i = y * AWB_MAX_NODES + x;

			w = fix_point_mult3_32(q, weight[i], zone_pix_wgh[i], p->zone_weight[i] << q);
			rsum += fix_point_mult2_32(q, rgbg[0], w);
			bsum += fix_point_mult2_32(q, rgbg[n], w);
			wsum += w;
		}
	}
	if (wsum == 0)
		return 0;
	*rg = fix_point_div_64(q, rsum, wsum);
	*bg = fix_point_div_64(q, bsum, wsum);
	return wsum;
}

/* takes the mean again without the zones that are far from it, compared to the mean distance */
static void awb_drop_outliers(const struct awb_ct_param *p, const u32 *rgbg, u32 *rg, u32 *bg, u32 weights)
{
	u32 q = p->pointpos[0], n = p->rows * p->cols, x, y, i, d, sum = 0;
	u32 high = p->dis_tw[1], low = p->dis_tw[2];

	for (y = 0; y != p->rows; y++) {
		for (x = 0; x != p->cols; x++) {
			const u32 *z = &rgbg[y * p->cols + x];
			u32 dr = awb_abs_diff(*rg, z[0]), db = awb_abs_diff(*bg, z[n]);

			i = y * AWB_MAX_NODES + x;
			rgbg_dis[i] = fix_point_mult2_32(q, dr, dr) + fix_point_mult2_32(q, db, db);
			if (rgbg_wght[i] && zone_pix_wgh[i] && p->zone_weight[i]) {
				d = fix_point_mult3_32(q, rgbg_dis[i], rgbg_wght[i], zone_pix_wgh[i]);
				sum += fix_point_mult2_32(q, d, p->zone_weight[i] << q);
			}
		}
	}
	sum = fix_point_div_32(q, sum, weights);
	if (sum == 0)
		return;

	for (y = 0; y != p->rows; y++) {
		for (x = 0; x != p->cols; x++) {
			i = y * AWB_MAX_NODES + x;
			d = fix_point_div_32(q, rgbg_dis[i], sum);
			if (d > high)
				rgbg_d_wght[i] = 0;
			else if (d < low)
				rgbg_d_wght[i] = rgbg_wght[i];
			else
				rgbg_d_wght[i] = fix_point_mult2_32(q, rgbg_wght[i],
						(1 << q) - fix_point_div_32(q, d - low, high - low));
		}
	}
	awb_mean_colour(p, rgbg, rgbg_d_wght, rg, bg);
}

/*
 * The white point and its colour temperature. Returns 0, or 1 if there is
 * none; the results are defaults then.
 */
int Tiziano_Awb_Ct_Detect(u32 *rgbg, const u32 *pix_cnt, const struct awb_ct_param *p, u32 *white)
{
	u32 q = p->pointpos[0], n = p->rows * p->cols, half = 1 << (q - 1);
	u32 max = pix_cnt[0], sum = 0, rg, bg, mired, x, y, i;
	u64 weights;

	for (i = 0; i < n; i++)
		max = max(max, pix_cnt[i]);
	if (max == 0) {
		zone_pix_wgh[0] = 0;
		goto none;
	}
	for (y = 0; y != p->rows; y++)
		for (x = 0; x != p->cols; x++)
			zone_pix_wgh[y * AWB_MAX_NODES + x] =
				fix_point_div_32(q, pix_cnt[y * p->cols + x] << q, max << q);
	for (i = 0; i < n; i++) {
		rgbg[i] = awb_clamp_colour(q, rgbg[i], p->rg_pos);
		rgbg[n + i] = awb_clamp_colour(q, rgbg[n + i], p->bg_pos);
	}

	awb_weigh_by_mesh(p, rgbg);
	awb_weigh_by_lights(p, rgbg);
	if (p->cluster[CL_ENABLE] == 1)
		awb_weigh_by_clusters(p, rgbg);

	for (y = 0; y != p->rows; y++)
		for (x = 0; x != p->cols; x++)
			sum += rgbg_wght[y * AWB_MAX_NODES + x];
	if (sum == 0)
		goto none;
	weights = awb_mean_colour(p, rgbg, rgbg_wght, &rg, &bg);
	if (weights == 0)
		goto none;
	if (p->dis_tw[0] == 1)
		awb_drop_outliers(p, rgbg, &rg, &bg, weights);

	rg = awb_clamp_colour(q, rg, p->rg_pos);
	bg = awb_clamp_colour(q, bg, p->bg_pos);
	mired = awb_mesh_value(p, p->ct_mesh, rg, bg, awb_find_cell(q, rg, p->rg_pos),
			       awb_find_cell(q, bg, p->bg_pos));
	*p->ct = mired ? (half + fix_point_div_32(q, 1000000 << q, mired)) >> q : AWB_CT_DEFAULT;
	white[0] = (rg + half) >> q;
	white[1] = (bg + half) >> q;
	return 0;

none:
	*p->ct = AWB_CT_DEFAULT;
	white[0] = WB_ONE;
	white[1] = WB_ONE;
	return 1;
}

/* ---- the gains ---- */

/* the picture's mean colour for the user, R/G and B/G without this sensor's correction */
static void awb_update_global(u32 q, u32 n, const u32 *wb_static)
{
	u32 i;

	awb_rg_global = 0;
	awb_bg_global = 0;
	awb_pix_cnt[0] = 0;
	awb_pix_cnt[1] = 0;
	for (i = 0; i < n; i++) {
		awb_rg_global += zone_rgbg[i];
		awb_bg_global += zone_rgbg[n + i];
		awb_pix_cnt[0] += zone_rgbg[i] != 0;
		awb_pix_cnt[1] += zone_rgbg[n + i] != 0;
	}
	awb_rg_global = fix_point_div(q, awb_rg_global, wb_static[0]) >> q;
	awb_bg_global = fix_point_div(q, awb_bg_global, wb_static[1]) >> q;
	tisp_wb_attr.stat[0] = awb_pix_cnt[0] ? awb_rg_global / awb_pix_cnt[0] : WB_ONE;
	tisp_wb_attr.stat[1] = awb_pix_cnt[1] ? awb_bg_global / awb_pix_cnt[1] : WB_ONE;
}

/* takes v into a history and returns the weighted mean of the last n */
static u32 awb_smooth(u32 *history, u32 n, u32 v)
{
	u32 sum = 0, weights = 0, i;

	memmove(history, history + 1, (AWB_HISTORY - 1) * sizeof(*history));
	history[AWB_HISTORY - 1] = v;
	for (i = AWB_HISTORY - n; i < AWB_HISTORY; i++) {
		sum += (i + 1) * history[i];
		weights += i + 1;
	}
	return ((weights >> 1) + sum) / weights;
}

/* one of "steps" steps from "from" to "to" */
static u32 awb_step(u32 now, u32 from, u32 to, u32 steps)
{
	return (int)(to - from) / (int)steps + now;
}

void Tiziano_awb_fpga(const struct awb_fpga_param *p, const struct awb_ct_param *ct_param)
{
	u32 q = p->pointpos[0], cols = p->parameter[AWBP_COLS], rows = p->parameter[AWBP_ROWS];
	u32 n = rows * cols, scale[2], white[2], target[2], diff, frames, x, y, i;
	u32 *mf = p->mf_para, last[MF_NUM], th;
	int none;

	scale[0] = fix_point_mult2_32(q, WB_ONE << q, p->wb_static[0]);
	scale[1] = fix_point_mult2_32(q, WB_ONE << q, p->wb_static[1]);
	for (i = 0; i < n; i++) {
		if (p->g[i]) {
			zone_rgbg[i] = fix_point_mult2_32(q, (p->r[i] << q) / p->g[i], scale[0]);
			zone_rgbg[n + i] = fix_point_mult2_32(q, (p->b[i] << q) / p->g[i], scale[1]);
			zone_pix_cnt[i] = p->cnt[i];
		} else {
			zone_rgbg[i] = 0;
			zone_rgbg[n + i] = 0;
			zone_pix_cnt[i] = 0;
		}
	}
	awb_update_global(q, n, p->wb_static);
	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++) {
			u32 zone = y * AWB_MAX_NODES + x;

			i = y * cols + x;
			tisp_wb_zone_attr.r[zone] = p->cnt[i] ? p->r[i] / p->cnt[i] : 0;
			tisp_wb_zone_attr.g[zone] = p->cnt[i] ? p->g[i] / p->cnt[i] : 0;
			tisp_wb_zone_attr.b[zone] = p->cnt[i] ? p->b[i] / p->cnt[i] : 0;
		}
	}
	for (i = 0; i < n; i++) {
		if (p->cnt[i] <= p->pixel_cnt_th) {
			zone_rgbg[i] = 0;
			zone_rgbg[n + i] = 0;
			zone_pix_cnt[i] = 0;
		}
	}

	/* nothing to do if the picture stays the same */
	if (!first_frame) {
		diff = 0;
		for (i = 0; i < 2 * n; i++)
			diff += awb_abs_diff(zone_rgbg_last[i], zone_rgbg[i]);
		if ((diff >> q) / n < p->pointpos[1] && tisp_wb_attr.mode == 0 && !awb_moa)
			return;
	}
	memcpy(zone_rgbg_last, zone_rgbg, 2 * n * sizeof(u32));

	none = Tiziano_Awb_Ct_Detect(zone_rgbg, zone_pix_cnt, ct_param, white);
	if (first_frame) {
		for (i = 0; i < AWB_HISTORY; i++) {
			AWBRgI[i] = white[0];
			AWBBgI[i] = white[1];
			AWBCTI[i] = _awb_ct;
		}
		first_frame = 0;
		frames = 1;
	} else {
		frames = clamp_t(u32, p->cof[0], 1, AWB_HISTORY);
		white[0] = awb_smooth(AWBRgI, frames, white[0]);
		white[1] = awb_smooth(AWBBgI, frames, white[1]);
		_awb_ct = awb_smooth(AWBCTI, frames, _awb_ct);
		if (white[0] == awb_gain_original[0] && white[1] == awb_gain_original[1] &&
		    tisp_wb_attr.mode == 0 && !awb_moa &&
		    mf[MF_TARGET] == mf[MF_NOW] && mf[MF_TARGET + 1] == mf[MF_NOW + 1])
			return;
	}
	awb_gain_original[0] = white[0];
	awb_gain_original[1] = white[1];

	memcpy(last, mf, sizeof(last));
	for (i = 0; i < 2; i++)
		target[i] = ((1 << (q + 16)) / white[i] + (1 << (q - 1))) >> q;
	diff = awb_abs_diff(last[MF_TARGET], target[0]) + awb_abs_diff(last[MF_TARGET + 1], target[1]);
	if (none)
		for (i = MF_TARGET; i < MF_NUM; i++)
			mf[i] = WB_ONE;

	/* a new target needs a larger difference when the gains are at rest */
	th = !last[MF_MOVING] && p->cluster[CL_MOVING_EN] ? p->cluster[CL_MOVING_TH] : p->cof[1];
	if (diff > th && !none) {
		mf[MF_MOVING] = 1;
		mf[MF_STEP] = 1;
		for (i = 0; i < 2; i++) {
			u32 from = last[MF_MOVING] ? last[MF_NOW + i] : last[MF_TARGET + i];

			mf[MF_TARGET + i] = target[i];
			mf[MF_NOW + i] = awb_step(last[MF_NOW + i], from, target[i], frames);
		}
	} else if (!last[MF_MOVING]) {
		mf[MF_MOVING] = 0;
		mf[MF_STEP] = 0;
	} else {
		u32 left = frames - last[MF_STEP];

		mf[MF_MOVING] = left != 1 && frames != 1;
		for (i = 0; i < 2; i++)
			mf[MF_NOW + i] = mf[MF_MOVING] ?
				awb_step(last[MF_NOW + i], last[MF_NOW + i], target[i], left) :
				mf[MF_TARGET + i];
		mf[MF_STEP]++;
	}
	Tiziano_awb_set_gain(mf, q, p->wb_static);
}

/* a + (b - a) * x / n */
static u32 awb_mix(u32 a, u32 b, u32 x, u32 n)
{
	return (a * n + (b - a) * x) / n;
}

static void awb_mix_range(u32 *th, const u32 *a, const u32 *b, u32 x, u32 n)
{
	int i;

	for (i = 0; i < 4; i++)
		th[i] = awb_mix(a[i], b[i], x, n);
}

/*
 * The colour temperatures expected at an exposure value, and the weight of
 * others. They go over from outdoors, bright and dark, to indoors, each time
 * within a third of the way between the two limits. If the range is off for
 * one of the two, its weight goes to 1.0 there.
 */
static void awb_set_ct_range(u32 ev)
{
	const u32 outdoor = _awb_mode[MODE_EV_OUTDOOR], indoor = _awb_mode[MODE_EV_INDOOR];
	const u32 step = (int)(indoor - outdoor) / 3;
	const u16 ot_on = _awb_ct_para_ot[0], in_on = _awb_ct_para_in[0];
	const u32 ot_wgt = _awb_ct_para_ot[1], in_wgt = _awb_ct_para_in[1];
	u32 *th = _awb_ct_th_inter, *wgt = _awb_ct_wgt_inter;

	if (ot_on == 1) {
		if (ev < outdoor) {
			memcpy(th, _awb_ct_th_ot_luxhigh, sizeof(_awb_ct_th_inter));
		} else if (ev < outdoor + step) {
			awb_mix_range(th, _awb_ct_th_ot_luxhigh, _awb_ct_th_ot_luxlow, ev - outdoor, step);
		} else if (ev < indoor) {
			memcpy(th, _awb_ct_th_ot_luxlow, sizeof(_awb_ct_th_inter));
		} else if (ev < indoor + step) {
			awb_mix_range(th, _awb_ct_th_ot_luxlow, _awb_ct_th_in, ev - indoor, step);
			wgt[1] = awb_mix(ot_wgt, in_wgt, ev - indoor, step);
		} else {
			memcpy(th, _awb_ct_th_in, sizeof(_awb_ct_th_inter));
		}
		if (in_on)
			return;
		if (ev >= indoor + step) {
			wgt[0] = 0;
			wgt[1] = WB_ONE;
			memcpy(th, _awb_ct_th_ot_luxlow, sizeof(_awb_ct_th_inter));
		} else if (ev >= indoor) {
			wgt[0] = ot_on;
			wgt[1] = awb_mix(ot_wgt, WB_ONE, ev - indoor, step);
			memcpy(th, _awb_ct_th_ot_luxlow, sizeof(_awb_ct_th_inter));
		}
	} else if (ot_on == 0) {
		memcpy(th, _awb_ct_th_in, sizeof(_awb_ct_th_inter));
		wgt[1] = WB_ONE;
		if (in_on != 1)
			return;
		if (ev >= indoor + step)
			wgt[1] = in_wgt;
		else if (ev >= indoor)
			wgt[1] = awb_mix(WB_ONE, in_wgt, ev - indoor, step);
	}
}

/* a frame's statistics are there */
int JZ_Isp_Awb(void)
{
	struct awb_ct_param *c = &IspAwbCtDetectParam;
	struct awb_fpga_param *f = &IspAwbFpgaParam;
	struct tisp_event event = { .id = TISP_EVENT_CT };
	u32 ev = _ev;
	const u32 *para;
	int dark;

	_awb_ct_last = _awb_ct;
	if (ev >= _awb_mode[MODE_EV_INDOOR] << 10 && ev >= _awb_mode[MODE_EV_OUTDOOR] << 10) {
		c->light_num = _light_src_num;
		c->weight = _rgbg_weight;
		para = _awb_ct_para_in;
	} else {
		c->light_num = 0;
		c->weight = _rgbg_weight_ot;
		para = _awb_ct_para_ot;
	}
	c->ct_th = _awb_ct_th_inter;
	c->ct_para = _awb_ct_wgt_inter;
	_awb_ct_wgt_inter[0] = para[0] & 0xffff;
	_awb_ct_wgt_inter[1] = para[1];
	awb_set_ct_range(ev >> 10);
	if (_light_src[LIGHT_GREY_WORLD] == 1)
		c->weight = _rgbg_weight_global;
	c->light_src = _light_src;
	c->cols = _awb_parameter[AWBP_COLS];
	c->rows = _awb_parameter[AWBP_ROWS];
	c->rg_pos = _rg_pos;
	c->bg_pos = _bg_pos;
	c->ct_mesh = _color_temp_mesh;
	c->zone_weight = _awb_wght;
	c->dis_tw = _awb_dis_tw;
	c->ct = &_awb_ct;
	c->light_lut = _ls_w_lut;
	c->pointpos = _AwbPointPos;
	c->cluster = awb_api_is_user(awb_cluster_api_status) ? _awb_cluster : awb_cluster_api_para;

	f->r = awb_array_r;
	f->g = awb_array_g;
	f->b = awb_array_b;
	f->cnt = awb_array_p;
	f->cof = _awb_cof;
	f->mf_para = _awb_mf_para;
	f->parameter = _awb_parameter;
	f->pixel_cnt_th = _pixel_cnt_th;
	f->wb_static = _wb_static;
	f->pointpos = _AwbPointPos;
	f->cluster = _awb_cluster;
	Tiziano_awb_fpga(f, c);

	if (tawb_custom_en == 1)
		private_complete(&awb_algo_comp);

	/* with manual gains the colour temperature is the user's or the last automatic one */
	if (tisp_wb_attr.mode == 0)
		awb_ct_manual = _awb_ct;
	else if (tisp_wb_attr.mode == 1 && awb_ct_manual)
		_awb_ct = awb_ct_manual;

	if (_light_src[LIGHT_GREY_WORLD] == 0) {
		dark = ev > _awb_mode[MODE_EV_DARK] << 10;
		if (dark && ModeFlag == 0) {
			ModeFlag = 1;
			if (!awb_frz)
				awb_write_dark_limits();
		} else if (!dark && ModeFlag == 1) {
			ModeFlag = 0;
			if (!awb_frz) {
				awb_write_limits(AWB_RG_TH, &_awb_parameter[AWBP_RG_LOW]);
				awb_write_limits(AWB_BG_TH, &_awb_parameter[AWBP_BG_LOW]);
			}
		}
	}
	event.arg[0] = _awb_ct;
	tisp_event_push(0, &event);
	return 0;
}

int tisp_awb_ev_update(u64 ev)
{
	_ev = ev;
	return 0;
}

/* ---- set-up ---- */

/* the tuning file's settings go over the user's, unless only the latter count */
static void awb_use_file_params(u32 last)
{
	awb_cluster_api_status[API_LAST] = last;
	awb_trend_api_status[API_LAST] = last;
	if (awb_cluster_api_status[API_STATUS] != API_USER)
		memcpy(_awb_cluster, awb_cluster_api_para, sizeof(_awb_cluster));
	if (awb_trend_api_status[API_STATUS] != API_USER)
		memcpy(_awb_trend, awb_trend_api_para, sizeof(_awb_trend));
}

int tiziano_awb_params_refresh(void)
{
	u32 mf[MF_NUM], ct = _awb_ct, ct_last = _awb_ct_last;

	/* AWB goes on from its last state when only the day/night set changes */
	memcpy(mf, _awb_mf_para, sizeof(mf));
	tisp_params_load(awb_params, ARRAY_SIZE(awb_params), tparams.cur.awb_awb_parameter);
	if (awb_dn_refresh_flag) {
		memcpy(_awb_mf_para, mf, sizeof(mf));
		_awb_ct = ct;
		_awb_ct_last = ct_last;
	}
	awb_dn_refresh_flag = 0;
	awb_use_file_params(0);
	return 0;
}

int tiziano_awb_dn_params_refresh(void)
{
	first_frame = 1;
	awb_dn_refresh_flag = 1;
	tiziano_awb_params_refresh();
	tiziano_awb_set_hardware_param();
	return 0;
}

int tiziano_awb_init(u32 height, u32 width)
{
	u32 *p = _awb_parameter, i;

	awb_first = 0;
	first_frame = 1;	/* the gains are set anew, even for the same picture */
	memset(&tisp_wb_attr, 0, sizeof(tisp_wb_attr));
	tiziano_awb_params_refresh();
	/* the zones fill the image, which is counted in 2 x 2 pixels */
	for (i = 0; i < min_t(u32, p[AWBP_COLS], AWB_MAX_NODES); i++)
		p[AWBP_H_SIZE + i] = (width >> 1) / p[AWBP_COLS];
	for (i = 0; i < min_t(u32, p[AWBP_ROWS], AWB_MAX_NODES); i++)
		p[AWBP_V_SIZE + i] = (height >> 1) / p[AWBP_ROWS];
	if (!awb_frz) {
		tiziano_awb_set_hardware_param();
		Tiziano_awb_set_gain(_awb_mf_para, _AwbPointPos[0], _wb_static);
	}
	tisp_event_set_cb(0, TISP_EVENT_AWB, JZ_Isp_Awb);
	system_irq_func_set(0, AWB_IRQ, awb_interrupt_static);
	return 0;
}

int tisp_awb_param_array_get(int dev, void *buf, int *size)
{
	tisp_params_store(awb_params, ARRAY_SIZE(awb_params), buf, size);
	return 0;
}

int tisp_awb_param_array_set(int dev, void *buf)
{
	tisp_params_load(awb_params, ARRAY_SIZE(awb_params), buf);
	awb_use_file_params(1);
	tiziano_awb_set_hardware_param();
	return 0;
}

/* ---- the user's settings ---- */

int tisp_g_wb_mode(struct tisp_wb_attr *attr)
{
	memcpy(attr, &tisp_wb_attr, sizeof(*attr));
	if (tisp_wb_attr.mode == 0) {
		attr->rgain = (WB_ONE << 8) / tisp_wb_attr.stat[2];
		attr->bgain = (WB_ONE << 8) / tisp_wb_attr.stat[3];
	}
	return 0;
}

/* mode 0: automatic, 1: these gains, 2-8: for a kind of light, 9: automatic and corrected by these */
int tisp_s_wb_mode(struct tisp_wb_attr attr)
{
	static const u32 light[][2] = {
		[2] = { 0x180, 0x180 },
		[3] = { 0x1b6, 0x12f },
		[4] = { 0x0db, 0x2b2 },
		[5] = { 0x0f0, 0x234 },
		[6] = { 0x13b, 0x1cb },
		[7] = { 0x1d4, 0x117 },
		[8] = { 0x0f0, 0x178 },
	};

	if (attr.mode > 9) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d::Can not support this mode!!!\n", __func__, __LINE__);
	} else {
		tisp_wb_attr.mode = attr.mode;
		if (attr.mode == 1 || attr.mode == 9) {
			tisp_wb_attr.rgain = attr.rgain;
			tisp_wb_attr.bgain = attr.bgain;
		} else if (attr.mode != 0) {
			tisp_wb_attr.rgain = light[attr.mode][0];
			tisp_wb_attr.bgain = light[attr.mode][1];
		}
	}
	awb_moa = 1;
	return 0;
}

/* 1: "grey world", 0 and 2: with all of the weights */
int tiziano_s_wb_algo(int dev, u32 mode)
{
	if (mode > 2) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d::Can not support this awb algo mode!!!\n", __func__, __LINE__);
		return -1;
	}
	_light_src[LIGHT_GREY_WORLD] = mode == 1;
	tiziano_awb_set_hardware_param();
	return 0;
}

void tisp_awb_set_frz(int dev, u32 freeze)
{
	awb_frz = freeze & 0xff;
}

void tisp_awb_get_frz(int dev, u8 *freeze)
{
	*freeze = awb_frz;
}

void tisp_awb_get_ct(int dev, u32 *ct)
{
	*ct = _awb_ct;
}

void tisp_awb_set_ct(int dev, const u32 *ct)
{
	awb_ct_manual = *ct;
}

/* the gains to start with, also after a change to the day set */
void tiziano_s_awb_start(int dev, u32 rgain, u32 bgain)
{
	u32 *mf = _awb_mf_para;

	mf[MF_TARGET] = rgain;
	mf[MF_TARGET + 1] = bgain;
	mf[MF_NOW] = rgain;
	mf[MF_NOW + 1] = bgain;
	if (tparams_day)	/* NULL before the parameters are loaded */
		memcpy(&tparams_day->awb_mf_para[MF_TARGET], &mf[MF_TARGET], 4 * sizeof(u32));
	Tiziano_awb_set_gain(mf, _AwbPointPos[0], _wb_static);
}

int tiziano_g_awb_start(int dev, u32 *gain)
{
	gain[0] = _awb_mf_para[MF_TARGET];
	gain[1] = _awb_mf_para[MF_TARGET + 1];
	return gain[1];
}

int tisp_awb_get_zone(int dev, struct tisp_awb_zone *zone)
{
	memcpy(zone, &tisp_wb_zone_attr, sizeof(*zone));
	return 0;
}

int tisp_awb_set_cluster_awb_params(int dev, struct tisp_awb_cluster cluster)
{
	_awb_cluster[CL_ENABLE] = cluster.enable;
	memcpy(&_awb_cluster[CL_ENABLE + 1], cluster.param, sizeof(cluster.param));
	_awb_cluster[CL_MOVING_EN] = cluster.moving_en;
	_awb_cluster[CL_MOVING_TH] = cluster.moving_th;
	awb_cluster_api_status[API_LAST] = API_USER;
	if (awb_cluster_api_status[API_STATUS] != API_FILE)
		memcpy(awb_cluster_api_para, _awb_cluster, sizeof(awb_cluster_api_para));
	return 0;
}

int tisp_awb_get_cluster_awb_params(int dev, struct tisp_awb_cluster *cluster)
{
	cluster->enable = _awb_cluster[CL_ENABLE];
	memcpy(cluster->param, &_awb_cluster[CL_ENABLE + 1], sizeof(cluster->param));
	cluster->moving_en = _awb_cluster[CL_MOVING_EN];
	cluster->moving_th = _awb_cluster[CL_MOVING_TH];
	return 0;
}

int tisp_awb_set_ct_trend(int dev, struct tisp_awb_ct_trend trend)
{
	_awb_trend[0] = 1;
	memcpy(&_awb_trend[1], trend.trend, sizeof(trend.trend));
	awb_trend_api_status[API_LAST] = API_USER;
	if (awb_trend_api_status[API_STATUS] != API_FILE)
		memcpy(awb_trend_api_para, _awb_trend, sizeof(awb_trend_api_para));
	return 0;
}

int tisp_awb_get_ct_trend(int dev, struct tisp_awb_ct_trend *trend)
{
	memcpy(trend->trend, &_awb_trend[1], sizeof(trend->trend));
	return 0;
}

/* ---- AWB in user space ---- */

int tisp_awb_deinit(void)
{
	if (tawb_custom_en == 1)
		tawb_custom_en = 0;
	return 0;
}

void tisp_awb_algo_init(u32 en)
{
	tawb_custom_en = en;
}

void tisp_awb_algo_handle(const struct tisp_awb_algo_attr *a)
{
	struct tisp_wb_attr attr = { .mode = 1, .rgain = a->rgain, .bgain = a->bgain };

	if (a->change == 1)
		tisp_s_wb_attr(0, attr);
}
