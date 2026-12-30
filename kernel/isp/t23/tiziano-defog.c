/*
 * Defog.  The hardware measures an 18 x 10 grid of blocks: the sum of each
 * colour and a dark and a bright pixel count.  Every frame the driver turns
 * them into a transmission and an air light value per block, which the
 * hardware interpolates between the blocks.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/slab.h>
#include "tiziano-tone.h"

#define DEFOG_ROWS		10
#define DEFOG_COLS		18
#define DEFOG_BLOCKS		(DEFOG_ROWS * DEFOG_COLS)

#define DEFOG_IRQ		20
#define DEFOG_EVENT		3
#define DEFOG_STAT_SIZE		0x1000		/* one of the four statistics buffers */

#define DEFOG_REG_SIZEM		0x5800
#define DEFOG_REG_SIZEN		0x5820
#define DEFOG_REG_CENT3		0x5850
#define DEFOG_REG_CENT5		0x5880
#define DEFOG_REG_WEI02		0x58c0
#define DEFOG_REG_WEI20		0x58e0
#define DEFOG_REG_WEI21		0x5900
#define DEFOG_REG_WEI12		0x5920
#define DEFOG_REG_WEI22		0x5940
#define DEFOG_REG_STAT_ADDR	0x5ba4
#define DEFOG_REG_BLOCKS	0x58000

/* defog_rgbra_list: switches */
enum {
	RGBRA_MANUAL_WEIGHTS,		/* 1: weights from the tuning file, 0: ours */
	RGBRA_WEIGHT_RADIUS,		/* percent */
	RGBRA_EV_ONLY,			/* 1: strength from the exposure alone */
	RGBRA_GREY_AIR = 6,
	RGBRA_UNUSED,
	RGBRA_DETAIL,
};

/* param_defog_fpga_para_array */
enum {
	FPGA_DARK_THR = 1,
	FPGA_BRIGHT_THR,
	FPGA_AIR_R,
	FPGA_AIR_G,
	FPGA_AIR_B,
	FPGA_AIR_MIN,
	FPGA_AIR_MAX,
};

/* defog_manual_ctrl: the haze estimate */
enum {
	CTRL_FIXED,			/* 1: CTRL_LEVEL is given, 0: computed */
	CTRL_LEVEL,
	CTRL_R,
	CTRL_G,
	CTRL_B,
	CTRL_Y,
	CTRL_REGION,
};

/* defog_update_paras */
enum {
	UPD_DETAIL,			/* keep the strength up in blocks that change */
	UPD_DETAIL_DIV,
	UPD_DETAIL_MIN,
	UPD_DETAIL_MAX,
	UPD_GREY_AIR,			/* one air light value for all colours */
	UPD_UNUSED,
};

/* Everything tisp_defog_soft_process() reads and writes, passed by value. */
struct tiziano_defog {
	const u32 *hist;		/* per block: dark, middle, bright count */
	const u32 *sum_r;
	const u32 *sum_g;
	const u32 *sum_b;
	u32 *mean_y_last;
	const u32 *t_x;			/* transmission curve: luma */
	u32 *t_y;			/* and percent, set here */
	const u32 *area_div;		/* 2^36 / pixels of a block */
	const u32 *area_index;		/* first small row and column */
	const u32 *fpga;
	u32 *transmit;
	u32 *air_r;
	u32 *air_g;
	u32 *air_b;
	const u32 *level_list;
	const u32 *t_list[5];
	const u32 *mean_score;
	const u32 *region_score;
	u32 *ctrl;
	const u32 *update;
};

/* ---- constant tables: block borders and weights for the usual sizes ---- */

static const u32 block_sizem_720[11] = {
	0, 72, 144, 216, 288, 360, 432, 504, 576, 648, 720,
};
static const u32 block_sizem_1080[11] = {
	0, 108, 216, 324, 432, 540, 648, 756, 864, 972, 1080,
};
static const u32 block_sizem_1296[11] = {
	0, 130, 260, 390, 520, 650, 780, 909, 1038, 1167, 1296,
};
static const u32 block_sizem_1440[11] = {
	0, 144, 288, 432, 576, 720, 864, 1008, 1152, 1296, 1440,
};
static const u32 block_sizem_1920[11] = {
	0, 192, 384, 576, 768, 960, 1152, 1344, 1536, 1728, 1920,
};
static const u32 block_sizem_1944[11] = {
	0, 195, 390, 585, 780, 974, 1168, 1362, 1556, 1750, 1944,
};
static const u32 block_sizen_1280[19] = {
	0, 72, 144, 215, 286, 357, 428, 499, 570, 641, 712, 783, 854, 925, 996, 1067,
	1138, 1209, 1280,
};
static const u32 block_sizen_1920[19] = {
	0, 107, 214, 321, 428, 535, 642, 749, 856, 963, 1070, 1177, 1284, 1390, 1496,
	1602, 1708, 1814, 1920,
};
static const u32 block_sizen_2304[19] = {
	0, 128, 256, 384, 512, 640, 768, 896, 1024, 1152, 1280, 1408, 1536, 1664, 1792,
	1920, 2048, 2176, 2304,
};
static const u32 block_sizen_2560[19] = {
	0, 143, 286, 429, 572, 714, 856, 998, 1140, 1282, 1424, 1566, 1708, 1850, 1992,
	2134, 2276, 2418, 2560,
};
static const u32 block_sizen_2592[19] = {
	0, 144, 288, 432, 576, 720, 864, 1008, 1152, 1296, 1440, 1584, 1728, 1872,
	2016, 2160, 2304, 2448, 2592,
};

static const u32 weight3_1280_720[24] = {
	7, 14, 22, 30, 39, 48, 57, 67, 78, 89, 101, 114, 128, 144, 161, 180, 201, 225,
	254, 288, 330, 387, 474, 661,
};
static const u32 weight5_1280_720[31] = {
	15, 30, 46, 63, 80, 98, 116, 136, 156, 177, 199, 222, 246, 272, 299, 328, 359,
	392, 428, 466, 508, 555, 606, 664, 730, 808, 901, 1007, 1173, 1409, 1918,
};
static const u32 weight3_1920_1080[24] = {
	16, 33, 50, 68, 87, 107, 129, 151, 175, 200, 228, 257, 289, 324, 362, 404, 452,
	507, 571, 647, 744, 872, 1067, 1487,
};
static const u32 weight5_1920_1080[31] = {
	34, 68, 104, 142, 180, 220, 262, 305, 351, 398, 448, 500, 554, 612, 674, 739,
	808, 883, 963, 1050, 1144, 1249, 1365, 1495, 1644, 1818, 2027, 2266, 2639,
	3171, 4316,
};
static const u32 weight3_2304_1296[24] = {
	23, 47, 72, 98, 126, 155, 185, 218, 252, 289, 328, 370, 416, 466, 521, 583,
	652, 730, 822, 933, 1071, 1256, 1537, 2142,
};
static const u32 weight5_2304_1296[31] = {
	48, 98, 150, 204, 259, 317, 377, 440, 505, 573, 645, 719, 799, 882, 970, 1064,
	1164, 1271, 1387, 1512, 1648, 1799, 1965, 2153, 2368, 2619, 2920, 3264, 3802,
	4568, 6217,
};
static const u32 weight3_2560_1440[24] = {
	28, 58, 89, 121, 155, 191, 228, 268, 311, 356, 405, 457, 514, 575, 643, 719,
	804, 901, 1015, 1151, 1321, 1550, 1897, 2643,
};
static const u32 weight5_2560_1440[31] = {
	60, 122, 185, 251, 320, 391, 465, 543, 623, 707, 795, 888, 985, 1088, 1197,
	1313, 1436, 1569, 1711, 1866, 2034, 2219, 2425, 2657, 2922, 3231, 3603, 4028,
	4691, 5637, 7671,
};
static const u32 weight3_2560_1920[24] = {
	38, 77, 118, 161, 207, 254, 305, 358, 415, 475, 540, 609, 685, 767, 858, 959,
	1072, 1202, 1353, 1535, 1762, 2067, 2529, 3524,
};
static const u32 weight5_2560_1920[31] = {
	80, 162, 247, 335, 427, 522, 620, 723, 831, 943, 1061, 1184, 1314, 1451, 1597,
	1751, 1915, 2092, 2282, 2488, 2712, 2959, 3234, 3543, 3896, 4309, 4804, 5371,
	6255, 7517, 10229,
};
static const u32 weight3_2592_1944[24] = {
	39, 79, 121, 166, 212, 261, 312, 367, 425, 487, 553, 625, 702, 787, 880, 983,
	1099, 1232, 1387, 1573, 1806, 2119, 2593, 3613,
};
static const u32 weight5_2592_1944[31] = {
	82, 166, 253, 344, 437, 535, 636, 742, 852, 967, 1087, 1214, 1347, 1488, 1637,
	1795, 1963, 2145, 2339, 2550, 2780, 3034, 3315, 3632, 3994, 4417, 4925, 5506,
	6413, 7705, 10486,
};

static const u32 wei22_16_9[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
};
static const u32 wei12_16_9[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 5, 5, 6, 7, 8, 9, 11, 11, 11,
	11, 11, 11, 11, 11, 11, 11,
};
static const u32 wei21_16_9[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 6, 7, 8, 9, 10, 10, 10,
	10, 10, 10, 10, 10, 10, 10,
};
static const u32 wei20_16_9[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 7, 7, 8, 9, 10, 11,
	12, 13, 13, 13, 13, 13, 13,
};
static const u32 wei02_16_9[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 11, 11,
	12, 13, 13, 13, 13, 13, 13,
};
static const u32 wei22_4_3[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
};
static const u32 wei12_4_3[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 4, 4, 5, 6, 7, 8, 9, 11, 13, 15, 15, 15,
	15, 15, 15, 15, 15, 15, 15,
};
static const u32 wei21_4_3[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 7, 7, 7,
	7, 7, 7, 7, 7, 7,
};
static const u32 wei20_4_3[32] = {
	0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 6, 6, 7, 7, 8,
	8, 8, 8, 8, 8, 8,
};
static const u32 wei02_4_3[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 3, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
	15, 17, 18, 19, 20, 20, 20, 20,
};
static const u32 weight3_2048_1536[24] = {
	24, 49, 76, 103, 132, 163, 195, 229, 265, 304, 345, 390, 438, 491, 549,
	613, 686, 769, 866, 982, 1128, 1323, 1618, 2255,
};
static const u32 weight5_2048_1536[31] = {
	51, 104, 158, 215, 273, 334, 397, 463, 532, 603, 679, 758, 841, 929,
	1022, 1120, 1226, 1339, 1460, 1592, 1736, 1894, 2069, 2267, 2493, 2757,
	3074, 3437, 4003, 4810, 6545,
};
static const u32 wei22_2048_1536[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3,
	3, 3, 3, 3, 3, 3, 3, 3,
};
static const u32 wei12_2048_1536[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 4, 4, 5, 6, 7, 8, 9, 11, 13, 15,
	15, 15, 15, 15, 15, 15, 15, 15, 15,
};
static const u32 wei21_2048_1536[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 7,
	7, 7, 7, 7, 7, 7, 7, 7,
};
static const u32 wei20_2048_1536[32] = {
	0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 6, 6, 7,
	7, 8, 8, 8, 8, 8, 8, 8,
};
static const u32 wei02_2048_1536[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 3, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 11, 12, 13,
	14, 15, 16, 18, 19, 20, 20, 20, 20,
};
static const u32 weight3_1296_1296[24] = {
	13, 26, 40, 55, 71, 87, 104, 122, 142, 162, 184, 208, 234, 262, 293,
	327, 366, 410, 462, 524, 602, 706, 864, 1204,
};
static const u32 weight5_1296_1296[31] = {
	27, 55, 84, 115, 146, 178, 212, 247, 284, 322, 362, 404, 449, 496, 545,
	598, 654, 715, 779, 850, 926, 1011, 1105, 1210, 1331, 1472, 1641, 1835,
	2137, 2567, 3494,
};
static const u32 wei22_1296_1296[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 2, 2, 2, 2,
};
static const u32 wei12_1296_1296[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 3, 3, 4, 4, 5, 6, 7, 8, 10, 12, 15, 18,
	18, 18, 18, 18, 18, 18, 18, 18, 18, 18,
};
static const u32 wei21_1296_1296[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4,
	4, 4, 4, 4, 4, 4, 4, 4,
};
static const u32 wei20_1296_1296[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4,
	4, 4, 4, 4, 4, 4, 4, 4,
};
static const u32 wei02_1296_1296[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 5, 6, 7, 7, 8, 9, 10, 11, 13, 14, 16,
	17, 18, 19, 21, 22, 24, 26, 27, 27, 27,
};

/* ---- tuning: normal, _wdr, and the set in use ---- */

static u32 param_defog_weightlut20[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 7, 7, 8, 9, 10, 11,
	12, 13, 13, 13, 13, 13, 13,
};
static u32 param_defog_weightlut02[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 10, 11,
	12, 13, 13, 13, 13, 13, 13,
};
static u32 param_defog_weightlut12[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 5, 5, 6, 7, 8, 9, 11, 11, 11,
	11, 11, 11, 11, 11, 11, 11,
};
static u32 param_defog_weightlut22[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
};
static u32 param_defog_weightlut21[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 6, 7, 8, 9, 10, 10, 10,
	10, 10, 10, 10, 10, 10, 10,
};
static u32 param_defog_col_ct_array[14];
u32 param_defog_cent3_w_dis_array[24] = {
	16, 33, 50, 68, 87, 107, 129, 151, 175, 200, 228, 257, 289, 324, 362, 404, 452,
	507, 571, 647, 744, 872, 1067, 1487,
};
u32 param_defog_cent5_w_dis_array[31] = {
	34, 68, 104, 142, 180, 220, 262, 305, 351, 398, 448, 500, 554, 612, 674, 739,
	808, 883, 963, 1050, 1144, 1249, 1365, 1495, 1644, 1818, 2027, 2266, 2639,
	3171, 4316,
};
u32 defog_ev_list[9];
u32 defog_trsy0_list[9];
u32 defog_trsy1_list[9];
u32 defog_trsy2_list[9];
u32 defog_trsy3_list[9];
u32 defog_trsy4_list[9];
u32 defog_rgbra_list[9] = {
	0, 100, 0, 0, 0, 1, 1, 1, 1,
};
static u32 param_defog_main_para_array[11] = {
	72, 242, 1, 8, 16, 16, 16, 16, 16, 16, 16,
};
static u32 param_defog_color_control_array[14] = {
	8, 24, 32, 40, 56, 60, 60, 60, 60, 60, 4, 3, 3, 4,
};
static u32 param_defog_lc_s_array[10] = {
	3, 3, 3, 3, 8, 16, 24, 10, 28, 32,
};
static u32 param_defog_lc_v_array[10] = {
	5, 5, 6, 7, 32, 64, 128, 8, 26, 32,
};
static u32 param_defog_cc_s_array[8] = {
	3, 2, 4, 12, 16, 31, 6, 0,
};
static u32 param_defog_cc_v_array[9] = {
	6, 5, 5, 64, 96, 128, 5, 24, 32,
};
static u32 param_defog_dark_l1_array[10] = {
	5, 5, 6, 32, 64, 128, 18, 24, 32, 32,
};
static u32 param_defog_dark_l2_array[10] = {
	5, 5, 6, 32, 64, 128, 22, 25, 32, 32,
};
u32 param_defog_block_t_x_array[5] = {
	60, 90, 140, 190, 220,
};
u32 param_defog_block_t_y_array[5] = {
	95, 80, 75, 65, 75,
};
u32 defog_t_par_list1[11] = {
	55, 90, 130, 170, 210, 0, 2, 4, 7, 8, 4,
};
u32 defog_t_par_list2[29] = {
	110, 320, 512, 750, 0, 0, 0, 0, 0, 0, 0, 0, 40, 80, 0, 160, 240, 280, 200, 280,
	280, 320, 280, 240, 280, 320, 320, 280, 240,
};
u32 defog_manual_ctrl[7];
u32 defog_ev_list_wdr[9];
u32 defog_trsy0_list_wdr[9];
u32 defog_trsy1_list_wdr[9];
u32 defog_trsy2_list_wdr[9];
u32 defog_trsy3_list_wdr[9];
u32 defog_trsy4_list_wdr[9];
static u32 param_defog_main_para_wdr_array[11];
u32 param_defog_block_t_x_wdr_array[5];
u32 param_defog_fpga_para_wdr_array[16];
u32 param_defog_fpga_para_array[16] = {
	0, 84, 171, 64, 64, 64, 20, 240, 15, 40, 20, 40, 50, 50, 50, 50,
};

u32 *defog_ev_list_now = defog_ev_list_wdr;
u32 *defog_trsy0_list_now = defog_trsy0_list_wdr;
u32 *defog_trsy1_list_now = defog_trsy1_list_wdr;
u32 *defog_trsy2_list_now = defog_trsy2_list_wdr;
u32 *defog_trsy3_list_now = defog_trsy3_list_wdr;
u32 *defog_trsy4_list_now = defog_trsy4_list_wdr;
u32 *param_defog_block_t_x_array_now = param_defog_block_t_x_array;
u32 *param_defog_fpga_para_array_now = param_defog_fpga_para_array;
u32 *param_defog_main_para_array_now = param_defog_main_para_array;

/* weights for this image size */
u32 param_defog_cent3_w_dis_array_tmp[24] = {
	16, 33, 50, 68, 87, 107, 129, 151, 175, 200, 228, 257, 289, 324, 362, 404, 452,
	507, 571, 647, 744, 872, 1067, 1487,
};
u32 param_defog_cent5_w_dis_array_tmp[31] = {
	34, 68, 104, 142, 180, 220, 262, 305, 351, 398, 448, 500, 554, 612, 674, 739,
	808, 883, 963, 1050, 1144, 1249, 1365, 1495, 1644, 1818, 2027, 2266, 2639,
	3171, 4316,
};
u32 param_defog_weightlut22_tmp[32] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3,
	3, 3, 3, 3, 3, 3,
};
u32 param_defog_weightlut12_tmp[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 5, 5, 6, 7, 8, 9, 11, 11, 11,
	11, 11, 11, 11, 11, 11, 11,
};
u32 param_defog_weightlut21_tmp[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 6, 7, 8, 9, 10, 10, 10,
	10, 10, 10, 10, 10, 10, 10,
};
u32 param_defog_weightlut20_tmp[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 7, 7, 8, 9, 10, 11,
	12, 13, 13, 13, 13, 13, 13,
};
u32 param_defog_weightlut02_tmp[32] = {
	0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 10, 11,
	12, 13, 13, 13, 13, 13, 13,
};

/* ---- state ---- */

u32 defog_block_sizem[11] = {
	0, 108, 216, 324, 432, 540, 648, 756, 864, 972, 1080,
};
u32 defog_block_sizen[19] = {
	0, 107, 214, 321, 428, 535, 642, 749, 856, 963, 1070, 1177, 1284, 1390, 1496,
	1602, 1708, 1814, 1920,
};
static u32 defog_block_area_index[2] = {
	0, 12,
};
static u32 defog_block_area_div[4] = {
	0x5abd19, 0x5b983e, 0x5abd19, 0x5b983e,
};
u32 defog_update_paras[6] = {
	0, 1320, 300, 4000, 1, 1,
};
u32 defog_block_transmit_t[180] = {
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230, 230,
	230, 230, 230, 230,
};
u32 defog_block_air_light_r[180] = {
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200,
};
u32 defog_block_air_light_g[180] = {
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200,
};
u32 defog_block_air_light_b[180] = {
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200,
	200, 200, 200, 200,
};
u32 defog_block_hist_info[540];
u32 defog_sum_block_r[180];
u32 defog_sum_block_g[180];
u32 defog_sum_block_b[180];
u32 defog_block_mean_y_last[180];
static u32 defog_strength_attr = 128;
static u32 defog_frm_num;
static u32 defog_wdr_en;
static u32 ev_now;

struct tiziano_defog TizianoDefogStructMe;

/* Every table, in the tuning file's order. */
static const struct tisp_param defog_params[] = {
	TISP_PARAM(param_defog_weightlut20),
	TISP_PARAM(param_defog_weightlut02),
	TISP_PARAM(param_defog_weightlut12),
	TISP_PARAM(param_defog_weightlut22),
	TISP_PARAM(param_defog_weightlut21),
	TISP_PARAM(param_defog_col_ct_array),
	TISP_PARAM(param_defog_cent3_w_dis_array),
	TISP_PARAM(param_defog_cent5_w_dis_array),
	TISP_PARAM(defog_ev_list),
	TISP_PARAM(defog_trsy0_list),
	TISP_PARAM(defog_trsy1_list),
	TISP_PARAM(defog_trsy2_list),
	TISP_PARAM(defog_trsy3_list),
	TISP_PARAM(defog_trsy4_list),
	TISP_PARAM(defog_rgbra_list),
	TISP_PARAM(param_defog_main_para_array),
	TISP_PARAM(param_defog_color_control_array),
	TISP_PARAM(param_defog_lc_s_array),
	TISP_PARAM(param_defog_lc_v_array),
	TISP_PARAM(param_defog_cc_s_array),
	TISP_PARAM(param_defog_cc_v_array),
	TISP_PARAM(param_defog_dark_l1_array),
	TISP_PARAM(param_defog_dark_l2_array),
	TISP_PARAM(param_defog_block_t_x_array),
	TISP_PARAM(param_defog_block_t_y_array),
	TISP_PARAM(defog_t_par_list1),
	TISP_PARAM(defog_t_par_list2),
	TISP_PARAM(defog_manual_ctrl),
	TISP_PARAM(defog_ev_list_wdr),
	TISP_PARAM(defog_trsy0_list_wdr),
	TISP_PARAM(defog_trsy1_list_wdr),
	TISP_PARAM(defog_trsy2_list_wdr),
	TISP_PARAM(defog_trsy3_list_wdr),
	TISP_PARAM(defog_trsy4_list_wdr),
	TISP_PARAM(param_defog_main_para_wdr_array),
	TISP_PARAM(param_defog_block_t_x_wdr_array),
	TISP_PARAM(param_defog_fpga_para_wdr_array),
	TISP_PARAM(param_defog_fpga_para_array),
};

/* The tables that RGBRA_MANUAL_WEIGHTS chooses, and our values for them. */
static const struct {
	u32 *data;
	const u32 *own;
	u32 size;
} defog_weights[] = {
#define DEFOG_WEIGHTS(x)	{ x, x##_tmp, sizeof(x) }
	DEFOG_WEIGHTS(param_defog_cent3_w_dis_array),
	DEFOG_WEIGHTS(param_defog_cent5_w_dis_array),
	DEFOG_WEIGHTS(param_defog_weightlut22),
	DEFOG_WEIGHTS(param_defog_weightlut12),
	DEFOG_WEIGHTS(param_defog_weightlut21),
	DEFOG_WEIGHTS(param_defog_weightlut20),
	DEFOG_WEIGHTS(param_defog_weightlut02),
};

static void defog_use_own_weights(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(defog_weights); i++)
		memcpy(defog_weights[i].data, defog_weights[i].own, defog_weights[i].size);
}

static bool defog_is_weight(const void *data)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(defog_weights); i++)
		if (defog_weights[i].data == data)
			return true;
	return false;
}

int tisp_defog_ev_update(u64 ev)
{
	ev_now = ev >> 10;
	return 0;
}

/* ---- statistics ---- */

/*
 * Four words a block, little endian bit fields:
 * blue 24, green 24, red 12 + (4 unused) + 12, and three counts of 16 bits.
 */
void tiziano_defog_get_data(const void *buf)
{
	const u32 *p = buf + 8;
	int i;

	for (i = 0; i < DEFOG_BLOCKS; i++, p += 4) {
		defog_sum_block_b[i] = p[0] & 0xffffff;
		defog_sum_block_g[i] = (p[1] & 0xffff) << 8 | p[0] >> 24;
		defog_sum_block_r[i] = (p[3] >> 16 & 0xfff) << 12 | (p[1] >> 16 & 0xfff);
		defog_block_hist_info[i * 3] = p[2] & 0xffff;
		defog_block_hist_info[i * 3 + 1] = p[2] >> 16;
		defog_block_hist_info[i * 3 + 2] = p[3] & 0xffff;
	}
}

/* Hand the hardware the result for each block, column by column. */
void tiziano_defog_set_reg_params(void)
{
	int row, col;

	for (col = 0; col < DEFOG_COLS; col++) {
		for (row = 0; row < DEFOG_ROWS; row++) {
			int i = row * DEFOG_COLS + col;

			system_reg_write(DEFOG_REG_BLOCKS + (col * DEFOG_ROWS + row) * 4,
					 defog_block_air_light_r[i] << 24 |
					 (defog_block_air_light_g[i] & 0xff) << 16 |
					 (defog_block_air_light_b[i] & 0xff) << 8 |
					 (defog_block_transmit_t[i] & 0xff));
		}
	}
}

int tiziano_defog_interrupt_static(void)
{
	struct tisp_event event = { .id = DEFOG_EVENT };
	u32 addr;
	int i;

	tiziano_defog_set_reg_params();
	addr = system_reg_read(DEFOG_REG_STAT_ADDR);

	for (i = 0; i < 4; i++) {
		if (addr == tispinfo.defog.paddr + i * DEFOG_STAT_SIZE) {
			void *buf = tispinfo.defog.vaddr + i * DEFOG_STAT_SIZE;

			private_dma_cache_sync(NULL, buf, DEFOG_STAT_SIZE, DMA_BIDIRECTIONAL);
			tiziano_defog_get_data(buf);
		}
	}

	tisp_event_push(0, &event);
	return 1;
}

/* ---- the algorithm ---- */

/* Largest value among a block and its neighbours; src and dst may be the same. */
void tisp_defog_max_filter3(const u8 *src, u8 *dst)
{
	u8 tmp[DEFOG_BLOCKS];
	int row, col, r, c;

	for (row = 0; row < DEFOG_ROWS; row++) {
		for (col = 0; col < DEFOG_COLS; col++) {
			u8 max = 0;

			for (r = max(row - 1, 0); r <= min(row + 1, DEFOG_ROWS - 1); r++)
				for (c = max(col - 1, 0); c <= min(col + 1, DEFOG_COLS - 1); c++)
					max = max(max, src[r * DEFOG_COLS + c]);
			tmp[row * DEFOG_COLS + col] = max;
		}
	}
	memcpy(dst, tmp, sizeof(tmp));
}

/* Weighted mean of a block and its neighbours with a 3 x 3 kernel. */
void tisp_defog_img_filter5(const u8 *src, u8 *dst, const u32 *kernel)
{
	u8 tmp[DEFOG_BLOCKS];
	int row, col, r, c;

	for (row = 0; row < DEFOG_ROWS; row++) {
		for (col = 0; col < DEFOG_COLS; col++) {
			u32 sum = 0, weights = 0;

			for (r = max(row - 1, 0); r <= min(row + 1, DEFOG_ROWS - 1); r++) {
				for (c = max(col - 1, 0); c <= min(col + 1, DEFOG_COLS - 1); c++) {
					u32 w = kernel[(r - row + 1) * 3 + c - col + 1];

					weights += w;
					sum += w * src[r * DEFOG_COLS + c];
				}
			}
			tmp[row * DEFOG_COLS + col] = (sum + (weights >> 1)) / weights;
		}
	}
	memcpy(dst, tmp, sizeof(tmp));
}

static int defog_clip(int v)
{
	return clamp(v, 0, 255);
}

/* The score of a block mean: list holds five rising limits, then six scores. */
static u32 defog_mean_score(const u32 *list, u32 mean)
{
	int i;

	for (i = 0; i < 5; i++)
		if (mean < list[i])
			break;
	return list[5 + i];
}

/* The class of a pixel count, 0 is the highest: list holds four rising limits. */
static int defog_count_class(const u32 *list, u32 count)
{
	int i;

	for (i = 3; i >= 0; i--)
		if (count > list[i])
			break;
	return 3 - i;
}

/* sum * div / 2^16, rounded */
static u32 defog_mean16(u32 sum, u32 div)
{
	u64 v = (u64)sum * div;

	return (u32)(v >> 16) + ((u32)v >> 15 & 1);
}

/*
 * Fifteen overlapping windows of 4 x 4 blocks are classed by their share of
 * dark and bright pixels; each pair of classes has a score.
 */
static u32 defog_region_score(const struct tiziano_defog *d, const u32 *dark, const u32 *bright,
			      s32 *dark_sum, s32 *bright_sum)
{
	static const u8 first_col[5] = { 0, 4, 7, 10, 14 };
	u32 score = 0;
	int win, r, c;

	for (win = 0; win < 15; win++) {
		int first = win / 5 * 3 * DEFOG_COLS + first_col[win % 5];
		u32 n_dark, n_bright;

		for (r = 0; r < 4; r++) {
			for (c = 0; c < 4; c++) {
				dark_sum[win] += dark[first + r * DEFOG_COLS + c];
				bright_sum[win] += bright[first + r * DEFOG_COLS + c];
			}
		}
		n_dark = ((dark_sum[win] >> 6) + 1) / 3;
		n_bright = ((bright_sum[win] >> 6) + 1) / 3;
		score += d->region_score[4 + defog_count_class(d->region_score, n_dark) * 5 +
					 defog_count_class(d->region_score, n_bright)];
	}
	return score;
}

/*
 * How much a block has changed against its surroundings (5 x 5) since the last
 * frame, 0 to 255.  "var" is the square of the last block only, not a sum: this
 * is what the original firmware computes.
 */
static u8 defog_change(const struct tiziano_defog *d, const s16 *diff, int row, int col)
{
	int r0 = max(row - 2, 0), r1 = min(row + 2, DEFOG_ROWS - 1);
	int c0 = max(col - 2, 0), c1 = min(col + 2, DEFOG_COLS - 1);
	int n = (r1 - r0 + 1) * (c1 - c0 + 1);
	int lo = d->update[UPD_DETAIL_MIN], hi = d->update[UPD_DETAIL_MAX];
	int div = d->update[UPD_DETAIL_DIV];
	int sum = 0, abs_sum = 0, var = 0;
	int r, c, v;

	for (r = r0; r <= r1; r++) {
		for (c = c0; c <= c1; c++) {
			v = diff[r * DEFOG_COLS + c];
			sum += v;
			abs_sum += v > 0 ? v : -v;
		}
	}
	for (r = r0; r <= r1; r++) {
		for (c = c0; c <= c1; c++) {
			v = diff[r * DEFOG_COLS + c] - sum / n;
			var = v * v;
		}
	}

	v = (var / n + div) * ((abs_sum << 6) / n) / div;
	if (v > hi)
		return 255;
	if (v < lo)
		return 0;
	return ((v - lo) << 8) / (lo < hi ? hi - lo : 1);
}

/* The transmission curve for this haze level. */
static void defog_curve(const struct tiziano_defog *d, u32 level)
{
	int i, k;

	for (i = 0; i < 9; i++)
		if (level < d->level_list[i])
			break;

	for (k = 0; k < 5; k++) {
		const u32 *t = d->t_list[k];
		int up, down;

		if (i == 0 || i == 9) {
			d->t_y[k] = t[i ? 8 : 0];
			continue;
		}
		up = level - d->level_list[i - 1];
		down = d->level_list[i] - level;
		d->t_y[k] = (up * t[i] + down * t[i - 1] + ((up + down) >> 1)) / (u32)(up + down);
	}
}

/* That curve at luma y. */
static int defog_transmission(const struct tiziano_defog *d, u32 y)
{
	int i;

	for (i = 0; i < 5; i++)
		if (y < d->t_x[i])
			break;
	if (i == 0)
		return d->t_y[0];
	if (i == 5)
		return d->t_y[4];
	return (int)((d->t_y[i] - d->t_y[i - 1]) * (y - d->t_x[i - 1])) /
	       (int)(d->t_x[i] - d->t_x[i - 1]) + d->t_y[i - 1];
}

void tisp_defog_soft_process(struct tiziano_defog d)
{
	static const u32 kernel[9] = { 56, 72, 56, 72, 93, 72, 56, 72, 56 };
	u32 dark_div = max((int)d.fpga[FPGA_DARK_THR] + 1, 2);
	u32 bright_div = max(256 - (int)d.fpga[FPGA_BRIGHT_THR], 2);
	int air_max = min((int)d.fpga[FPGA_AIR_MAX], 255);
	int air_min = max(min((int)d.fpga[FPGA_AIR_MIN], air_max), 0);
	int air_range = air_max - air_min;
	u32 score_r = 0, score_g = 0, score_b = 0, score_y = 0;
	u32 *dark, *bright;
	s32 *dark_sum, *bright_sum;
	u8 *luma, *change;
	s16 *diff;
	u32 level;
	int i;

	luma = kmalloc(DEFOG_BLOCKS, GFP_ATOMIC);
	diff = kmalloc(DEFOG_BLOCKS * sizeof(*diff), GFP_ATOMIC);
	dark = kzalloc(DEFOG_BLOCKS * sizeof(*dark), GFP_ATOMIC);
	bright = kzalloc(DEFOG_BLOCKS * sizeof(*bright), GFP_ATOMIC);
	dark_sum = kzalloc(15 * sizeof(*dark_sum), GFP_ATOMIC);
	bright_sum = kzalloc(15 * sizeof(*bright_sum), GFP_ATOMIC);
	change = kzalloc(DEFOG_BLOCKS, GFP_ATOMIC);
	/* without memory the last result stays */
	if (!luma || !diff || !dark || !bright || !dark_sum || !bright_sum || !change)
		goto out;

	for (i = 0; i < DEFOG_BLOCKS; i++) {
		int row = i / DEFOG_COLS, col = i % DEFOG_COLS;
		u32 div = d.area_div[(row >= d.area_index[0]) * 2 + (col >= d.area_index[1])];
		u32 r = (u64)div * d.sum_r[i] >> 36;
		u32 g = (u64)div * d.sum_g[i] >> 36;
		u32 b = (u64)div * d.sum_b[i] >> 36;
		u32 y = defog_clip((int)(r * 19 + g * 38 + b * 7) >> 6);

		if (d.update[UPD_GREY_AIR] == 1) {
			d.air_r[i] = air_min + ((int)(air_range * y) >> 8);
			d.air_g[i] = d.air_r[i];
			d.air_b[i] = d.air_r[i];
		} else {
			d.air_r[i] = air_min +
				(defog_clip(r + d.fpga[FPGA_AIR_R] - 64) * air_range >> 8);
			d.air_g[i] = air_min +
				(defog_clip(g + d.fpga[FPGA_AIR_G] - 64) * air_range >> 8);
			d.air_b[i] = air_min +
				(defog_clip(b + d.fpga[FPGA_AIR_B] - 64) * air_range >> 8);
		}

		luma[i] = y;
		diff[i] = y - d.mean_y_last[i];
		d.mean_y_last[i] = y;

		if (d.ctrl[CTRL_FIXED])
			continue;
		score_r += defog_mean_score(d.mean_score, r);
		score_g += defog_mean_score(d.mean_score, g);
		score_b += defog_mean_score(d.mean_score, b);
		score_y += defog_mean_score(d.mean_score, y);
		dark[i] = defog_mean16(d.hist[i * 3], div) / dark_div;
		bright[i] = defog_mean16(d.hist[i * 3 + 2], div) / bright_div;
	}

	if (d.ctrl[CTRL_FIXED]) {
		level = d.ctrl[CTRL_LEVEL];
	} else {
		u32 region = defog_region_score(&d, dark, bright, dark_sum, bright_sum);

		level = score_r + score_g + score_b + score_y + region;
		d.ctrl[CTRL_REGION] = region;
		d.ctrl[CTRL_R] = score_r;
		d.ctrl[CTRL_LEVEL] = level;
		d.ctrl[CTRL_G] = score_g;
		d.ctrl[CTRL_B] = score_b;
		d.ctrl[CTRL_Y] = score_y;
	}
	defog_curve(&d, level);

	if (d.update[UPD_DETAIL] == 1) {
		for (i = 0; i < DEFOG_BLOCKS; i++)
			change[i] = defog_change(&d, diff, i / DEFOG_COLS, i % DEFOG_COLS);
		tisp_defog_max_filter3(change, change);
		tisp_defog_img_filter5(change, change, kernel);
	}

	for (i = 0; i < DEFOG_BLOCKS; i++) {
		/* percent to 0..255 */
		int t = defog_clip((int)(defog_transmission(&d, luma[i]) * 655) >> 8);

		if (d.update[UPD_DETAIL] == 1)
			t += (255 - t) * change[i] >> 8;
		d.transmit[i] = t;
	}
out:
	kfree(luma);
	kfree(diff);
	kfree(dark);
	kfree(bright);
	kfree(dark_sum);
	kfree(bright_sum);
	kfree(change);
}

int tiziano_defog_algorithm(void)
{
	struct tiziano_defog *d = &TizianoDefogStructMe;

	defog_update_paras[UPD_DETAIL] = defog_frm_num >= 2 && defog_rgbra_list[RGBRA_DETAIL];
	defog_update_paras[UPD_DETAIL_DIV] = 1320;
	defog_update_paras[UPD_DETAIL_MIN] = 300;
	defog_update_paras[UPD_DETAIL_MAX] = 4000;
	defog_update_paras[UPD_GREY_AIR] = defog_rgbra_list[RGBRA_GREY_AIR] != 0;
	defog_update_paras[UPD_UNUSED] = defog_rgbra_list[RGBRA_UNUSED] != 0;

	if (defog_rgbra_list[RGBRA_EV_ONLY] == 1) {
		defog_manual_ctrl[CTRL_FIXED] = 1;
		defog_manual_ctrl[CTRL_LEVEL] = ev_now;
	}

	d->hist = defog_block_hist_info;
	d->sum_r = defog_sum_block_r;
	d->sum_g = defog_sum_block_g;
	d->sum_b = defog_sum_block_b;
	d->mean_y_last = defog_block_mean_y_last;
	d->t_x = param_defog_block_t_x_array_now;
	d->t_y = param_defog_block_t_y_array;
	d->area_div = defog_block_area_div;
	d->area_index = defog_block_area_index;
	d->fpga = param_defog_fpga_para_array_now;
	d->transmit = defog_block_transmit_t;
	d->air_r = defog_block_air_light_r;
	d->air_g = defog_block_air_light_g;
	d->air_b = defog_block_air_light_b;
	d->level_list = defog_ev_list_now;
	d->t_list[0] = defog_trsy0_list_now;
	d->t_list[1] = defog_trsy1_list_now;
	d->t_list[2] = defog_trsy2_list_now;
	d->t_list[3] = defog_trsy3_list_now;
	d->t_list[4] = defog_trsy4_list_now;
	d->mean_score = defog_t_par_list1;
	d->region_score = defog_t_par_list2;
	d->ctrl = defog_manual_ctrl;
	d->update = defog_update_paras;
	tisp_defog_soft_process(*d);

	/* the count only has to stay above the first frames */
	if (++defog_frm_num == 0x10000)
		defog_frm_num = 0x80;
	return 0;
}

int tisp_defog_process(void)
{
	tiziano_defog_algorithm();
	return 0;
}

/* ---- set-up ---- */

/* n fields at bits 0, 8, 16 and 24 */
static void defog_write_fields(u32 reg, const u32 *v, int n, u32 mask)
{
	u32 val = 0;

	while (n--)
		val = val << 8 | (v[n] & mask);
	system_reg_write(reg, val);
}

static void defog_write_weightlut(u32 reg, const u32 *lut)
{
	int i;

	for (i = 0; i < 32; i += 4)
		defog_write_fields(reg + i, lut + i, 4, 0x1f);
}

int tiziano_defog_params_init(void)
{
	static const struct {
		u32 reg;
		const u32 *v;
		u8 n;
		u8 mask;
	} fields[] = {
		{ 0x5a20, param_defog_lc_s_array, 4, 0x07 },
		{ 0x5a24, param_defog_lc_s_array + 4, 3, 0x1f },
		{ 0x5a28, param_defog_lc_s_array + 7, 3, 0x3f },
		{ 0x5a30, param_defog_lc_v_array, 4, 0x07 },
		{ 0x5a34, param_defog_lc_v_array + 4, 3, 0xff },
		{ 0x5a38, param_defog_lc_v_array + 7, 3, 0x3f },
		{ 0x5a40, param_defog_cc_s_array, 2, 0x07 },
		{ 0x5a44, param_defog_cc_s_array + 2, 3, 0x1f },
		{ 0x5a48, param_defog_cc_s_array + 5, 3, 0x3f },
		{ 0x5a50, param_defog_cc_v_array, 3, 0x07 },
		{ 0x5a54, param_defog_cc_v_array + 3, 3, 0xff },
		{ 0x5a58, param_defog_cc_v_array + 6, 3, 0x3f },
		{ 0x5a60, param_defog_dark_l1_array, 3, 0x07 },
		{ 0x5a64, param_defog_dark_l1_array + 3, 3, 0xff },
		{ 0x5a68, param_defog_dark_l1_array + 6, 4, 0x3f },
		{ 0x5a70, param_defog_dark_l2_array, 3, 0x07 },
		{ 0x5a74, param_defog_dark_l2_array + 3, 3, 0xff },
		{ 0x5a78, param_defog_dark_l2_array + 6, 4, 0x3f },
	};
	const u32 *m = param_defog_main_para_array_now;
	const u32 *c = param_defog_color_control_array;
	int i;

	write_pairs(DEFOG_REG_CENT3, param_defog_cent3_w_dis_array, 24, 0x7fff);
	write_pairs(DEFOG_REG_CENT5, param_defog_cent5_w_dis_array, 30, 0x7fff);
	system_reg_write(DEFOG_REG_CENT5 + 60, param_defog_cent5_w_dis_array[30] & 0x7fff);

	defog_write_weightlut(DEFOG_REG_WEI02, param_defog_weightlut02);
	defog_write_weightlut(DEFOG_REG_WEI20, param_defog_weightlut20);
	defog_write_weightlut(DEFOG_REG_WEI21, param_defog_weightlut21);
	defog_write_weightlut(DEFOG_REG_WEI12, param_defog_weightlut12);
	defog_write_weightlut(DEFOG_REG_WEI22, param_defog_weightlut22);

	defog_write_fields(0x5a00, m, 2, 0xff);
	system_reg_write(0x5a04, (m[6] & 0x1f) << 24 | (m[5] & 0x1f) << 16 | (m[4] & 0x1f) << 8 |
				 (m[3] & 0xf) << 2 | (m[2] & 1));
	defog_write_fields(0x5a08, m + 7, 4, 0x1f);

	defog_write_fields(0x5a10, c, 4, 0xff);
	defog_write_fields(0x5a14, c + 5, 4, 0x3f);
	system_reg_write(0x5a18, (c[9] & 0x3f) << 16 | (c[4] & 0xff));
	defog_write_fields(0x5a1c, c + 10, 4, 0x07);

	for (i = 0; i < ARRAY_SIZE(fields); i++)
		defog_write_fields(fields[i].reg, fields[i].v, fields[i].n, fields[i].mask);

	system_reg_write(0x5b10, (param_defog_fpga_para_array_now[FPGA_BRIGHT_THR] & 0xff) << 16 |
				 (param_defog_fpga_para_array_now[FPGA_DARK_THR] & 0xff));
	return 0;
}

int tiziano_defog_params_refresh(void)
{
	const u8 *src = (const u8 *)&tparams.cur + offsetof(struct tisp_tuning, defog_weightlut20);
	bool manual;
	int i;

	memcpy(defog_rgbra_list, tparams.cur.defog_rgbra_list, sizeof(defog_rgbra_list));

	if (defog_rgbra_list[RGBRA_MANUAL_WEIGHTS] > 1)
		return -1;
	manual = defog_rgbra_list[RGBRA_MANUAL_WEIGHTS];
	if (!manual)
		defog_use_own_weights();

	for (i = 0; i < ARRAY_SIZE(defog_params); i++) {
		const struct tisp_param *p = &defog_params[i];

		/* the original firmware leaves out the colour table, too */
		if (p->data != param_defog_col_ct_array && (manual || !defog_is_weight(p->data)))
			memcpy(p->data, src, p->size);
		src += p->size;
	}
	return 0;
}

static void defog_select_params(void)
{
	bool wdr = defog_wdr_en;

	defog_ev_list_now = wdr ? defog_ev_list_wdr : defog_ev_list;
	defog_trsy0_list_now = wdr ? defog_trsy0_list_wdr : defog_trsy0_list;
	defog_trsy1_list_now = wdr ? defog_trsy1_list_wdr : defog_trsy1_list;
	defog_trsy2_list_now = wdr ? defog_trsy2_list_wdr : defog_trsy2_list;
	defog_trsy3_list_now = wdr ? defog_trsy3_list_wdr : defog_trsy3_list;
	defog_trsy4_list_now = wdr ? defog_trsy4_list_wdr : defog_trsy4_list;
	param_defog_block_t_x_array_now = wdr ? param_defog_block_t_x_wdr_array :
						param_defog_block_t_x_array;
	param_defog_fpga_para_array_now = wdr ? param_defog_fpga_para_wdr_array :
						param_defog_fpga_para_array;
	param_defog_main_para_array_now = wdr ? param_defog_main_para_wdr_array :
						param_defog_main_para_array;
}

int tiziano_defog_dn_params_refresh(void)
{
	tiziano_defog_params_refresh();
	tiziano_defog_params_init();
	tiziano_defog_set_reg_params();
	return 0;
}

int tisp_defog_wdr_en(int enable)
{
	defog_wdr_en = enable;
	defog_select_params();
	return tiziano_defog_dn_params_refresh();
}

/*
 * Turn a map of weights (0..63) over the distance map idx into a rising
 * table: lut[k] is the mean of the weights where idx is k.
 */
int defog_wei_interpcot(int height, int width, const u32 *idx, const u32 *val, u32 *lut)
{
	u32 count[32] = { 0 }, sum[32] = { 0 };
	int i;

	/* no effect on the table, but the original firmware does write them here */
	tiziano_defog_set_reg_params();

	for (i = 0; i < height * width; i++) {
		count[idx[i]]++;
		sum[idx[i]] += val[i];
	}
	for (i = 0; i < 32; i++) {
		lut[i] = count[i] ? min((sum[i] + (count[i] >> 1)) / count[i], 31u) : 0;
		if (i)
			lut[i] = max(lut[i], lut[i - 1]);
	}
	return 0;
}

/*
 * Weights for an image size that has no ready table: computed over one block
 * for its own centre and those of its neighbours.
 */
int defog_3x3_5x5_params_init(u32 width, u32 height)
{
	/* squared radius of each step, for a block area of 2^14 and 2^13 */
	static const u32 radius3[24] = {
		255, 521, 799, 1090, 1395, 1717, 2057, 2417, 2799, 3207, 3643, 4114,
		4624, 5180, 5792, 6471, 7237, 8111, 9133, 10359, 11896, 13953, 17075, 23792,
	};
	static const u32 radius5[63] = {
		133, 269, 407, 547, 689, 834, 982, 1132, 1285, 1440, 1599, 1761, 1926, 2094,
		2266, 2442, 2621, 2804, 2991, 3183, 3379, 3580, 3785, 3996, 4213, 4435, 4663,
		4898, 5140, 5389, 5645, 5910, 6183, 6465, 6758, 7061, 7375, 7702, 8042, 8397,
		8767, 9155, 9562, 9989, 10440, 10916, 11421, 11959, 12534, 13152, 13819, 14544,
		15338, 16216, 17197, 18130, 19595, 21114, 22974, 25371, 28750, 34526, 40368,
	};
	/* maps of the weight for the centre "dy dx" blocks away, then distance maps */
	enum { M22, M21, M20, M12, M11, M10, M02, M01, D22, D21, D12, D20, D02, MAPS };
	u32 *map[MAPS];
	u32 limit[63];
	int h = (height + 5) / 10, w = (width + 9) / 18;
	u32 area = ((width * height + 1012) / 2025 * defog_rgbra_list[RGBRA_WEIGHT_RADIUS] + 50) /
		   100;
	int i, k, m, x, y, ret = 0;

	for (i = 0; i < ARRAY_SIZE(radius3); i++)
		param_defog_cent3_w_dis_array_tmp[i] = (area * radius3[i] + 0x2000) >> 14;
	for (i = 0; i < ARRAY_SIZE(radius5); i++)
		limit[i] = (area * radius5[i] + 0x1000) >> 13;
	for (i = 0; i < ARRAY_SIZE(param_defog_cent5_w_dis_array_tmp); i++)
		param_defog_cent5_w_dis_array_tmp[i] = limit[i * 2 + 1];

	for (m = 0; m < MAPS; m++) {
		map[m] = private_vmalloc(h * w * sizeof(u32));
		if (!map[m])
			ret = -ENOMEM;
	}
	if (ret)
		goto out;

	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			i = y * w + x;
			for (m = M22; m <= M01; m++) {
				/* in half pixels */
				int dy = h * (5 - m / 3 * 2) - 1 - y * 2;
				int dx = w * (5 - m % 3 * 2) - 1 - x * 2;
				u32 dist = (dy * dy + dx * dx + 32) >> 6;

				for (k = 0; k < 63; k++)
					if (dist < limit[k])
						break;
				map[m][i] = 63 - k;
			}
			map[D22][i] = map[M11][i] >> 1;
			map[D21][i] = (map[M11][i] + map[M10][i]) >> 2;
			map[D12][i] = (map[M11][i] + map[M01][i]) >> 2;
			map[D20][i] = map[M10][i] >> 1;
			map[D02][i] = map[M01][i] >> 1;
		}
	}

	defog_wei_interpcot(h, w, map[D22], map[M22], param_defog_weightlut22_tmp);
	defog_wei_interpcot(h, w, map[D21], map[M21], param_defog_weightlut21_tmp);
	defog_wei_interpcot(h, w, map[D12], map[M12], param_defog_weightlut12_tmp);
	defog_wei_interpcot(h, w, map[D20], map[M20], param_defog_weightlut20_tmp);
	defog_wei_interpcot(h, w, map[D02], map[M02], param_defog_weightlut02_tmp);
out:
	for (m = 0; m < MAPS; m++)
		private_vfree(map[m]);
	return ret;
}

struct defog_borders {
	u32 size;
	u32 large;		/* number of blocks that are one pixel larger */
	const u32 *borders;
};

/* Split size into n blocks. */
static u32 defog_split(u32 *border, int n, u32 size, const struct defog_borders *known, int n_known)
{
	int i;

	for (i = 0; i < n_known; i++) {
		if (size == known[i].size) {
			memcpy(border, known[i].borders, (n + 1) * sizeof(*border));
			return known[i].large;
		}
	}
	for (i = 1; i <= n; i++)
		border[i] = border[i - 1] + size / n + (i <= size % n);
	return size % n;
}

int tiziano_defog_init(int dev, u32 width, u32 height)
{
	static const struct defog_borders rows[] = {
		{ 720, 0, block_sizem_720 },
		{ 1080, 0, block_sizem_1080 },
		{ 1296, 6, block_sizem_1296 },
		{ 1440, 0, block_sizem_1440 },
		{ 1920, 0, block_sizem_1920 },
		{ 1944, 4, block_sizem_1944 },
	};
	static const struct defog_borders cols[] = {
		{ 1280, 2, block_sizen_1280 },
		{ 1920, 12, block_sizen_1920 },
		{ 2304, 0, block_sizen_2304 },
		{ 2560, 4, block_sizen_2560 },
		{ 2592, 0, block_sizen_2592 },
	};
	static const struct {
		u32 pixels;
		const u32 *cent3, *cent5;
		const u32 *w22, *w12, *w21, *w20, *w02;
		u32 area_div[4];
	} known[] = {
#define DEFOG_KNOWN(w, h, ratio, ...)							\
		{ w * h, weight3_##w##_##h, weight5_##w##_##h, wei22_##ratio,		\
		  wei12_##ratio, wei21_##ratio, wei20_##ratio, wei02_##ratio, { __VA_ARGS__ } }
		DEFOG_KNOWN(1280, 720, 16_9, 0xc78031, 0xca4f85, 0xca4587, 0xcd1ed9),
		DEFOG_KNOWN(1920, 1080, 16_9, 0x59e7fd, 0x5ac11e, 0x5abd19, 0x5b983e),
		DEFOG_KNOWN(2304, 1296, 16_9, 0x3e86e2, 0x3f03f0, 0x3f02f8, 0x3f80fe),
		DEFOG_KNOWN(2560, 1440, 16_9, 0x329202, 0x32ed2d, 0x32ebe9, 0x3347b6),
		DEFOG_KNOWN(2560, 1920, 4_3, 0x25fe46, 0x2642c5, 0x2630ef, 0x2675c9),
		DEFOG_KNOWN(2592, 1944, 4_3, 0x2515bd, 0x2557ab, 0x2546ad, 0x2588f2),
		DEFOG_KNOWN(2048, 1536, 2048_1536, 0x3bba3d, 0x3c418d, 0x3c1e2d, 0x3ca65f),
		DEFOG_KNOWN(1296, 1296, 1296_1296, 0x6e7e23, 0x700700, 0x6f5969, 0x70e551),
	};
	int i;

	defog_frm_num = 0;
	defog_select_params();
	tiziano_defog_params_refresh();

	defog_block_area_index[0] = defog_split(defog_block_sizem, DEFOG_ROWS, height,
						rows, ARRAY_SIZE(rows));
	defog_block_area_index[1] = defog_split(defog_block_sizen, DEFOG_COLS, width,
						cols, ARRAY_SIZE(cols));

	for (i = 0; i < ARRAY_SIZE(known); i++)
		if (known[i].pixels == width * height)
			break;
	if (i < ARRAY_SIZE(known)) {
		memcpy(param_defog_cent3_w_dis_array_tmp, known[i].cent3, sizeof(param_defog_cent3_w_dis_array_tmp));
		memcpy(param_defog_cent5_w_dis_array_tmp, known[i].cent5, sizeof(param_defog_cent5_w_dis_array_tmp));
		memcpy(param_defog_weightlut22_tmp, known[i].w22, sizeof(param_defog_weightlut22_tmp));
		memcpy(param_defog_weightlut12_tmp, known[i].w12, sizeof(param_defog_weightlut12_tmp));
		memcpy(param_defog_weightlut21_tmp, known[i].w21, sizeof(param_defog_weightlut21_tmp));
		memcpy(param_defog_weightlut20_tmp, known[i].w20, sizeof(param_defog_weightlut20_tmp));
		memcpy(param_defog_weightlut02_tmp, known[i].w02, sizeof(param_defog_weightlut02_tmp));
		memcpy(defog_block_area_div, known[i].area_div, sizeof(defog_block_area_div));
	} else {
		u32 h = height / 10, w = width / 18;

		defog_3x3_5x5_params_init(width, height);
		defog_block_area_div[0] = fix_point_div_64(0, 1ULL << 36, (h + 1) * (w + 1));
		defog_block_area_div[1] = fix_point_div_64(0, 1ULL << 36, (h + 1) * w);
		defog_block_area_div[2] = fix_point_div_64(0, 1ULL << 36, h * (w + 1));
		defog_block_area_div[3] = fix_point_div_64(0, 1ULL << 36, h * w);
	}
	if (defog_rgbra_list[RGBRA_MANUAL_WEIGHTS] == 0)
		defog_use_own_weights();

	system_reg_write(0x5b04, 0);
	system_reg_write(0x5b0c, 0xffffffff);
	system_reg_write(0x5b00, 0);
	write_pairs(DEFOG_REG_SIZEM, defog_block_sizem, DEFOG_ROWS, 0xfff);
	system_reg_write(DEFOG_REG_SIZEM + DEFOG_ROWS * 2, defog_block_sizem[DEFOG_ROWS] & 0xfff);
	write_pairs(DEFOG_REG_SIZEN, defog_block_sizen, DEFOG_COLS, 0xfff);
	system_reg_write(DEFOG_REG_SIZEN + DEFOG_COLS * 2, defog_block_sizen[DEFOG_COLS] & 0xfff);
	tiziano_defog_params_init();
	tiziano_defog_set_reg_params();

	system_irq_func_set(0, DEFOG_IRQ, tiziano_defog_interrupt_static);
	tisp_event_set_cb(0, DEFOG_EVENT, tisp_defog_process);
	return 0;
}

/* ---- parameters and strength ---- */

int tisp_defog_param_array_get(int dev, void *buf, int *size)
{
	tisp_params_store(defog_params, ARRAY_SIZE(defog_params), buf, size);
	return 0;
}

int tisp_defog_param_array_set(int dev, void *buf)
{
	tisp_params_load(defog_params, ARRAY_SIZE(defog_params), buf);
	if (defog_rgbra_list[RGBRA_MANUAL_WEIGHTS] == 0)
		defog_use_own_weights();
	tiziano_defog_params_init();
	return 0;
}

/*
 * A transmission (percent) for a strength of 0..255: 100 (no effect) at 0, the
 * tuned value at 128, half way from there to "max" (0..255) at the end.
 */
int defog_itp(int strength, int max, int tuned)
{
	if (strength >= 128)
		return ((384 - strength) * tuned + max * 100 / 255 * (strength - 128)) >> 8;
	return (strength * tuned + (128 - strength) * 100) >> 7;
}

int tisp_g_defog_str_internal(int dev, u8 *strength)
{
	*strength = defog_strength_attr;
	return 0;
}

int tisp_s_defog_str_internal(int dev, const u8 *strength)
{
	u32 * const now[5] = {
		defog_trsy0_list_now, defog_trsy1_list_now, defog_trsy2_list_now,
		defog_trsy3_list_now, defog_trsy4_list_now,
	};
	/* With WDR the first list gets the fifth's values, as in the original firmware. */
	static const u32 * const tuned[2][5] = {
		{
			tparams.cur.defog_trsy0_list, tparams.cur.defog_trsy1_list,
			tparams.cur.defog_trsy2_list, tparams.cur.defog_trsy3_list,
			tparams.cur.defog_trsy4_list,
		}, {
			tparams.cur.defog_trsy4_list_wdr, tparams.cur.defog_trsy1_list_wdr,
			tparams.cur.defog_trsy2_list_wdr, tparams.cur.defog_trsy3_list_wdr,
			tparams.cur.defog_trsy4_list_wdr,
		},
	};
	int max = max((int)param_defog_main_para_array_now[0], 31);
	int i, k;

	defog_strength_attr = *strength;
	for (i = 0; i < 9; i++)
		for (k = 0; k < 5; k++)
			now[k][i] = defog_itp(defog_strength_attr, max, tuned[!!defog_wdr_en][k][i]);
	return 0;
}
