/*
 * Tone mapping (adr): 24 blocks of the picture, 6 across and 4 down, each get
 * a curve that depends on the block's histogram and on the exposure.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include "tiziano-api.h"
#include "tiziano-tone.h"

#define ADR_BASE(dev)		(0x9000 + (dev) * 0x800)
#define ADR_BLOCK_X		0x030	/* the blocks' edges: rows, then columns */
#define ADR_BLOCK_Y		0x03c
#define ADR_BLOCK_WEIGHT	0x04c	/* 5 tables of 32 bytes */
#define ADR_POWER		0x3f4	/* 5 tables of 12 */
#define ADR_SLOPE		0x478
#define ADR_BLOCK_RADIUS	0x49c

/* the statistics' buffers: not per device */
#define ADR_STAT_CTL		0x9510
#define ADR_STAT_BUF(i)		(0x9514 + (i) * 4)
#define ADR_STAT_ADDR		0x9540	/* the one that was filled last */
#define ADR_REG_9550		0x9550
#define ADR_REG_9554		0x9554
#define ADR_PM_FIRST		0x9000
#define ADR_PM_LAST		0x95a0
#define ADR_STAT_BUFS		4
#define ADR_STAT_BUF_SIZE	0x1000

/* the memory with the curves */
#define ADR_RAM_CTL		0x50300
#define ADR_RAM_DATA		0x50304
#define ADR_SHADOW_CTL		0x50400
#define ADR_SHADOW_SIZE		0x50404
#define ADR_SHADOW_START	0x50408
#define ADR_SHADOW_BUSY		0x5040c

#define ADR_VERSION		0x0320
#define ADR_VERSION_DATE	0x20220727

#define ADR_IRQ			9
#define ADR_EVENT		2

#define ADR_ROWS		4
#define ADR_COLS		6
#define ADR_BLOCKS		(ADR_ROWS * ADR_COLS)
#define ADR_RAW_BINS		20
#define ADR_EV_NUM		11	/* entries of a table over the exposure */
#define ADR_CTC1_NUM		21
#define ADR_RADIUS_NUM		31
#define ADR_POWER_NUM		12
#define ADR_SLOPE_NUM		18
#define ADR_LIGHT_NUM		17	/* points of adr_local_light_b_in */
#define ADR_BIN_LIGHTS		8	/* of these the ones in now_light_y */

#define ADR_MAX			0xfff	/* the brightest luma */
#define ADR_STAT_UNITY		10000	/* all pixels, and other shares */

/* weights of the histogram's bins for the dynamic range, and their sum */
int adr_imgDR_w[128] = {
	255, 255, 255, 255, 254, 254, 253, 253, 252, 251, 250, 249, 248, 247, 245, 244,
	242, 241, 239, 237, 235, 233, 231, 229, 227, 225, 223, 220, 218, 216, 213, 210,
	208, 205, 202, 200, 197, 194, 191, 188, 185, 182, 179, 176, 173, 170, 167, 164,
	161, 158, 155, 152, 148, 145, 142, 139, 136, 133, 130, 127, 124, 121, 118, 115,
	112, 110, 107, 104, 101, 98, 96, 93, 90, 88, 85, 83, 80, 78, 76, 73,
	71, 69, 66, 64, 62, 60, 58, 56, 54, 52, 50, 49, 47, 45, 44, 42,
	40, 39, 37, 36, 35, 33, 32, 31, 29, 28, 27, 26, 25, 24, 23, 22,
	21, 20, 19, 18, 17, 17, 16, 15, 14, 14, 13, 12, 12, 11, 11, 10,
};
int sumImgDR_w = 15934;

/* the bend of func_adr_map_curve1() for a contrast; negative: mirrored */
int ai_curve1_y[256] = {
	2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32,
	34, 36, 38, 40, 42, 44, 46, 48, 50, 52, 54, 56, 58, 60, 62, 64,
	66, 68, 70, 72, 74, 76, 78, 80, 82, 84, 86, 88, 90, 92, 94, 96,
	98, 100, 102, 104, 106, 108, 111, 113, 115, 117, 119, 121, 123, 125, 127, 129,
	131, 133, 135, 137, 139, 142, 144, 146, 148, 150, 152, 155, 157, 159, 161, 163,
	166, 168, 170, 173, 175, 178, 180, 183, 185, 188, 191, 194, 197, 200, 203, 206,
	210, 214, 218, 222, 226, 231, 237, 243, 250, 258, 267, 277, 289, 304, 321, 343,
	370, 404, 448, 507, 588, 702, 867, 1119, 1523, 2212, 3496, 6184, 12868, 34878, 160568, 4328775,
	-4328775, -160568, -34878, -12868, -6184, -3496, -2212, -1523, -1119, -867, -702, -588, -507, -448, -404, -370,
	-343, -321, -304, -289, -277, -267, -258, -250, -243, -237, -231, -226, -222, -218, -214, -210,
	-206, -203, -200, -197, -194, -191, -188, -185, -183, -180, -178, -175, -173, -170, -168, -166,
	-163, -161, -159, -157, -155, -152, -150, -148, -146, -144, -142, -139, -137, -135, -133, -131,
	-129, -127, -125, -123, -121, -119, -117, -115, -113, -111, -108, -106, -104, -102, -100, -98,
	-96, -94, -92, -90, -88, -86, -84, -82, -80, -78, -76, -74, -72, -70, -68, -66,
	-64, -62, -60, -58, -56, -54, -52, -50, -48, -46, -44, -42, -40, -38, -36, -34,
	-32, -30, -28, -26, -24, -22, -20, -18, -16, -14, -12, -10, -8, -6, -4, -2,
};

/* squares of the distances where the block weights change, 16 fraction bits */
int adr_5x5_in2[ADR_RADIUS_NUM] = {
	33809, 24810, 20625, 17869, 15810, 14166, 12797, 11625, 10600, 9689, 8869, 8124, 7440, 6810, 6225, 5678,
	5166, 4684, 4229, 3798, 3388, 2998, 2625, 2269, 1928, 1600, 1285, 981, 689, 406, 133,
};

/* luma values where the gamma table, the ctc1 table and the curves have points */
s16 adr_top_gam_x[ADR_GAMMA_NUM] = {
	0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 480,
	512, 544, 576, 608, 640, 672, 704, 736, 768, 800, 832, 864, 896, 928, 960, 992,
	1024, 1056, 1088, 1120, 1152, 1184, 1216, 1248, 1280, 1312, 1344, 1376, 1408, 1440, 1472, 1504,
	1536, 1568, 1600, 1632, 1664, 1696, 1728, 1760, 1792, 1824, 1856, 1888, 1920, 1952, 1984, 2016,
	2048, 2080, 2112, 2144, 2176, 2208, 2240, 2272, 2304, 2336, 2368, 2400, 2432, 2464, 2496, 2528,
	2560, 2592, 2624, 2656, 2688, 2720, 2752, 2784, 2816, 2848, 2880, 2912, 2944, 2976, 3008, 3040,
	3072, 3104, 3136, 3168, 3200, 3232, 3264, 3296, 3328, 3360, 3392, 3424, 3456, 3488, 3520, 3552,
	3584, 3616, 3648, 3680, 3712, 3744, 3776, 3808, 3840, 3872, 3904, 3936, 3968, 4000, 4032, 4064,
	4095,
};
s16 adr_ctc1_x[ADR_CTC1_NUM + 2] = {
	0, 8, 16, 32, 64, 96, 128, 256, 384, 512, 640, 768, 896, 1024, 1280, 1536,
	1792, 2048, 2304, 2560, 3072, 3584, 4096,
};
s16 adr_kneepoint_x[ADR_KNOTS] = {
	0, 8, 16, 32, 64, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 3072, 4096,
};
s16 adr_kneepoint_diff[ADR_KNOTS - 1] = {
	8, 8, 16, 32, 64, 64, 64, 128, 128, 256, 256, 512, 512, 1024, 1024,
};

/* a block's mean luma: the points of the tables that give the strength */
s16 adr_local_light_b_in[ADR_LIGHT_NUM] = {
	16, 64, 128, 192, 256, 384, 512, 640, 768, 1024, 1280, 1536, 2048, 2560, 3072, 3584,
	4095,
};

/* the last weights of func_gauss_local() and what they were computed for */
int adr_gauss_local[ADR_BLOCKS];
s16 adr_gauss_old[10];

/* these are not used */
s16 adr_bin_spl_max[ADR_KNOTS - 1] = {
	120, 225, 416, 800, 1510, 2110, 2570, 3440, 4100, 5200, 6100, 10000, 10000, 10000, 10000,
};
s16 adr_b_out_min[ADR_LIGHT_NUM] = { 512, 470, 400, 290, 150 };
s16 adr_b_out_max[ADR_LIGHT_NUM] = {
	1000, 1000, 1000, 1000, 800, 650, 568, 510, 382, 124, 19, 1,
};
int adr_cut_base_up[11];
int adr_cut_base[9];
int adr_globle_map_sum[8];


/*
 * The module's part of the tuning parameters, which is used in place.  Tables
 * of ADR_EV_NUM entries go over the exposures in ev, now_* have the values for
 * the current exposure.  What nobody uses is called reserved.
 */
struct adr_param {
	u8 reserved0[0x60];
	s16 debug;			/* enum adr_debug */
	s16 reserved1[9];
	s16 width;			/* what the blocks are for */
	s16 height;
	s16 reserved2[88];
	s16 ctl[10];			/* 0x128 */
	u16 x[ADR_ROWS + 1];		/* the blocks' edges */
	u16 y[ADR_COLS + 1];
	s16 reserved3[ADR_KNOTS];
	s16 ctc1[ADR_CTC1_NUM];		/* 0x174 */
	s16 power[5][ADR_POWER_NUM];
	s16 slope[ADR_SLOPE_NUM];
	s16 radius[ADR_RADIUS_NUM];
	u8 enable[7];
	u8 weight[5][32];		/* how much a neighbour block counts at a distance */
	u8 reserved4;
	u64 ev[ADR_EV_NUM];		/* 0x320 */
	s16 light_y3[12];		/* for now_light_y, see tiziano_adr_ev_func() */
	s16 light_y4[12];
	/*
	 * 0: strength, 1-3: the block means where it is highest and its
	 * widths (or the first points of the table), 4 and 5: for
	 * func_adr_map_curve1()
	 */
	s16 now_light[ADR_EV_NUM];	/* 0x3a8 */
	s16 now_cut[ADR_EV_NUM];	/* limits of the slope between the curve's cuts, % */
	s16 light[4][ADR_EV_NUM];
	s16 cut[ADR_EV_NUM][ADR_EV_NUM];
	s16 light7[2][ADR_EV_NUM];
	s16 cut_rise[ADR_EV_NUM];	/* the last curve's rise per section */
	s16 cut_width[ADR_EV_NUM];	/* the widths of these for the gamma curve */
	s16 light_y5[ADR_EV_NUM];
	s16 now_bin[ADR_POINTS];	/* limits of a histogram bin's share, in 1/64 */
	s16 now_light_y[ADR_BIN_LIGHTS];
	s16 bin[ADR_POINTS][ADR_EV_NUM];
	s16 light4[2][ADR_EV_NUM];
	s16 light_y6[ADR_EV_NUM];
	s16 light_y7[12];
	struct {
		s16 val[ADR_POINTS];
		s16 manual;		/* val in place of the tables */
		s16 gauss;		/* less strength away from the centre */
	} bin_ctl;
	s16 gamma[ADR_GAMMA_NUM];	/* 0x766 */
	s16 light_y8[ADR_EV_NUM];
	s16 light_y9[ADR_EV_NUM];
	struct {
		s16 mode;		/* enum adr_strength */
		s16 light[4];
		s16 weight[ADR_ROWS][ADR_COLS];
		s16 reserved[3];
	} strength_ctl;
	struct {
		s16 enable;
		s16 slope[19];		/* % */
	} limit;
	s16 light_y10[20];
	s16 reserved5[33];
	struct {
		s16 y[11];
		s16 reserved[8];
		s16 enable;
	} ctc1_ctl;
	struct {
		s16 y[10];		/* % */
		s16 enable;
	} ct_ctl;
	struct {
		s16 manual;
		s16 val[2];
		s16 reserved[4];
		s16 last;		/* for func_map_y_filter() */
		s16 passes;
		s16 mode;		/* enum adr_filter */
	} filter;
	s16 cut_manual[10];
	struct {
		s16 cut;		/* the last one of cut_manual */
		s16 light[2];
		s16 reserved[2];
		s16 manual;		/* cut_manual and these in place of the tables */
		s16 gauss[4];		/* see func_gauss_local() */
	} cut_ctl;
	struct {
		s16 enable;		/* of the curve for the whole picture */
		s16 share;		/* % */
		s16 amount;
		s16 reserved[2];
		s16 block;		/* enum adr_block_curve */
		s16 weight[3];		/* for ADR_BLOCK_MIXED */
		s16 reserved2;
	} curve_ctl;
	struct {
		s16 enable;		/* the curves change step by step */
		s16 step;
		s16 allow_zero;		/* 9: a step of 0 is possible */
		s16 reserved;
		s16 dark;		/* no tone mapping in bright pictures */
		s16 low;
		s16 high;
		s16 bin;
	} time;
	s16 reg46c[5];
	s16 reg20[4];
	s16 reg28[12];
	s16 power_strength[4];
	struct {
		s16 power;		/* which of the power curves */
		s16 enable;
		s16 x[4];
		s16 y[4];
	} slope_ctl;
	s16 reg9550[4];
	s16 reserved6[7];
};

/*
 * A part of the above in a set from the tuning file.  The file has it twice,
 * for linear and for WDR mode, and it is not laid out as tisp_tuning.
 */
#define ADR_FILE_STRENGTH	0x1399c
#define ADR_FILE_STRENGTH_WDR	(ADR_FILE_STRENGTH + 0x740)

struct adr_strength_param {
	s16 light[4][ADR_EV_NUM];
	s16 cut[ADR_EV_NUM][ADR_EV_NUM];
};

/* what is computed for every picture; the tuning tool reads it too */
struct adr_result {
	s16 debug[ADR_BLOCKS];		/* see enum adr_debug */
	s16 range[10];			/* dynamic range: all, and up to 4 bins */
	s16 ct[ADR_KNOTS];
	s16 curve[ADR_POINTS];
	s16 block_curve[ADR_BLOCKS][ADR_POINTS];
};

enum adr_strength {
	ADR_STRENGTH_EV,		/* func_local_info(), from the tables */
	ADR_STRENGTH_MANUAL,		/* func_local_info(), from strength_ctl */
	ADR_STRENGTH_TABLE,		/* a table over the block's mean */
	ADR_STRENGTH_BLOCK,		/* a weight per block */
};

enum adr_block_curve {
	ADR_BLOCK_CUT,
	ADR_BLOCK_HIST,
	ADR_BLOCK_CONTRAST,
	ADR_BLOCK_MIXED,
};

enum adr_filter {
	ADR_FILTER_3 = 1,		/* func_map_y_filter_sp(), 3 passes */
	ADR_FILTER_FINE,
	ADR_FILTER_KNOTS,		/* func_map_y_filter() */
};

enum adr_debug {
	ADR_DEBUG_ALL,			/* means of the whole picture */
	ADR_DEBUG_RANGE,		/* lowest and highest of the blocks' means */
	ADR_DEBUG_STRENGTH,
	ADR_DEBUG_MEAN,
	ADR_DEBUG_MEAN2,
	ADR_DEBUG_GAUSS,
};

struct adr_stat {
	/* from the hardware */
	u32 hist[ADR_HIST_NUM];
	u32 block_raw[ADR_BLOCKS][ADR_RAW_BINS];
	int block_sum[ADR_BLOCKS];
	int block_sum2[ADR_BLOCKS];
	/* shares of ADR_STAT_UNITY; share is a running sum and has an entry 0 at the end */
	int block_hist[ADR_BLOCKS][ADR_POINTS];
	u32 share[ADR_HIST_NUM + 1];
	int mean[ADR_BLOCKS];
	int mean2[ADR_BLOCKS];
	int mean_all[2];
};

/* one sensor's */
struct adr_dev {
	struct adr_param *param;
	struct adr_result result;
	struct adr_stat stat;
	s16 block_curve_old[ADR_BLOCKS][ADR_POINTS];
	/* for the size of the picture, see adr_restore_blocks() */
	u16 x[ADR_ROWS + 1];
	u16 y[ADR_COLS + 1];
	u8 weight[5][32];
	s16 radius[ADR_RADIUS_NUM];
	void *vaddr;			/* ADR_STAT_BUFS buffers for the hardware */
	u32 paddr;
	int night;			/* the night set is in use */
};

static struct adr_dev *adr_dev[TISP_PIPE_NUM];

static struct adr_param *adr_tuned(struct tisp_tuning *tuning)
{
	BUILD_BUG_ON(sizeof(struct adr_param) != TISP_ADR_PARAM_SIZE);
	BUILD_BUG_ON(sizeof(struct adr_result) != 0x320);
	BUILD_BUG_ON(offsetof(struct adr_param, ev) != 0x320);
	BUILD_BUG_ON(offsetof(struct adr_param, reg9550) != 0xa4a);

	return (struct adr_param *)tuning->adr;
}

/* what stays without a struct adr_dev */
static struct {
	struct mutex lock;		/* of adr_dev, against adr's end */
	int width;
	int height;
	int wdr;
	u64 ev;				/* exposure >> 10 */
	bool ev_changed;
	bool ctc1_changed;
} adr_state[TISP_PIPE_NUM];

/* ---- registers ---- */

/* two values per register, the first one low; an odd last one alone */
static void adr_write_pairs(u32 reg, const void *val, int num, u32 mask)
{
	const u16 *v = val;
	int i;

	for (i = 0; i + 1 < num; i += 2)
		system_reg_write(reg + i * 2, (v[i + 1] & mask) << 16 | (v[i] & mask));
	if (num & 1)
		system_reg_write(reg + i * 2, v[i] & mask);
}

void func_adr_reg_write_one(int dev)
{
	const struct adr_param *p = adr_dev[dev]->param;

	adr_write_pairs(ADR_BASE(dev) + ADR_BLOCK_X, p->x, ARRAY_SIZE(p->x), 0x1fff);
	adr_write_pairs(ADR_BASE(dev) + ADR_BLOCK_Y, p->y, ARRAY_SIZE(p->y), 0x1fff);
}

void func_adr_reg_write_5x5(int dev)
{
	const struct adr_param *p = adr_dev[dev]->param;
	const u8 *w = p->weight[0];
	u32 base = ADR_BASE(dev);
	int i;

	for (i = 0; i < sizeof(p->weight); i += 4)
		system_reg_write(base + ADR_BLOCK_WEIGHT + i,
				 (w[i] & 0x1f) | (w[i + 1] & 0x1f) << 8 |
				 (w[i + 2] & 0x1f) << 16 | (w[i + 3] & 0x1f) << 24);
	adr_write_pairs(base + ADR_BLOCK_RADIUS, p->radius, ADR_RADIUS_NUM, 0xffff);
}

void func_adr_reg_write_sometimes(int dev)
{
	const struct adr_param *p = adr_dev[dev]->param;
	u32 base = ADR_BASE(dev);
	const u16 *v;
	u32 bits = 0;
	int i;

	v = (const u16 *)p->ctl;
	system_reg_write(base + 0x14, v[0]);
	adr_write_pairs(base + 0x4dc, v + 1, 4, 0xfff);
	system_reg_write(base + 0x1c, v[5] & 0xff);
	system_reg_write(base + 0x18, v[6] & 0xff);
	system_reg_write(base + 0x1c, v[7] & 0xff);
	adr_write_pairs(base + 0x10, v + 8, 2, 0xfff);

	for (i = 0; i < 7; i++)
		bits |= (p->enable[i] & 1) << i * 4;
	system_reg_write(base + 0x08, bits);

	v = (const u16 *)p->reg20;
	system_reg_write(base + 0x20, (v[1] & 1) << 1 | (v[0] & 1));
	adr_write_pairs(base + 0x24, v + 2, 2, 0xfff);

	v = (const u16 *)p->reg28;
	system_reg_write(base + 0x28, v[0] & 1);
	adr_write_pairs(base + 0x4e8, v + 1, 4, 0xfff);
	adr_write_pairs(base + 0x4f0, v + 5, 4, 0xff);
	adr_write_pairs(base + 0x4f8, v + 9, 3, 0xf);

	adr_write_pairs(base + ADR_POWER, p->power, 5 * ADR_POWER_NUM, 0x3fff);
	adr_write_pairs(base + 0x46c, p->reg46c, ARRAY_SIZE(p->reg46c), 0xfff);
	adr_write_pairs(base + ADR_SLOPE, p->slope, ADR_SLOPE_NUM, 0xfff);

	v = (const u16 *)p->reg9550;
	system_reg_write(ADR_REG_9550, (v[1] & 0xfff) << 16 | (v[0] & 3));
	system_reg_write(ADR_REG_9554, (v[3] & 0xfff) << 16 | (v[2] & 0xfff));
}

/* the same into the memory with the curves */
static void adr_write_ram(const void *val, int num)
{
	const u16 *v = val;
	int i;

	for (i = 0; i + 1 < num; i += 2)
		system_reg_write(ADR_RAM_DATA, (v[i + 1] & 0xfff) << 16 | (v[i] & 0xfff));
	if (num & 1)
		system_reg_write(ADR_RAM_DATA, v[i] & 0xfff);
}

/* the curves, for every picture; one memory for all devices */
void func_adr_reg_write_every(int dev)
{
	const struct adr_param *p = adr_dev[dev]->param;
	const struct adr_result *r = &adr_dev[dev]->result;

	if (system_reg_read(ADR_SHADOW_BUSY)) {
		isp_printf(0, "Info [ISP] <adr> : shadow ram busy\n");
		return;
	}
	system_reg_write(ADR_SHADOW_CTL, 0xec);
	system_reg_write(ADR_SHADOW_SIZE, 0xc20000);
	system_reg_write(ADR_RAM_CTL, 0x101);
	adr_write_ram(r->ct, ADR_KNOTS);
	adr_write_ram(p->ctc1, ADR_CTC1_NUM);
	adr_write_ram(r->curve, ADR_POINTS);
	adr_write_ram(r->block_curve, ADR_BLOCKS * ADR_POINTS);
	system_reg_write(ADR_RAM_CTL, 0x102);
	system_reg_write(ADR_SHADOW_START, 1);
}

int tisp_adr_pm_get_regsize(int dev, u32 *num)
{
	*num += (ADR_PM_LAST - ADR_PM_FIRST) / 4 + 1;

	return 0;
}

int tisp_adr_pm_suspend(int dev, u32 **buf)
{
	u32 reg;

	for (reg = ADR_PM_FIRST; reg <= ADR_PM_LAST; reg += 4) {
		*(*buf)++ = reg;
		*(*buf)++ = system_reg_read(reg);
	}

	return 0;
}

int tisp_adr_pm_resume(int dev)
{
	if (adr_dev[dev])
		func_adr_reg_write_every(dev);

	return 0;
}

/* ---- arithmetic ---- */

/*
 * The table's inverse: y at x, for rising xs.  Below the first point it is 0.
 */
int func_gam_x2y(const s16 *xs, const s16 *ys, int x)
{
	int dx, i;

	for (i = 0; i < ADR_GAMMA_NUM; i++) {
		if (x >= xs[i])
			continue;
		if (i == 0)
			return 0;
		dx = xs[i] - xs[i - 1];
		return ys[i] - (dx / 2 + (ys[i] - ys[i - 1]) * (xs[i] - x)) / dx;
	}

	return ys[ADR_GAMMA_NUM - 1];
}

/* y at x, for rising xs; constant outside of the table */
int ispint_adr_32(int x, const s32 *xs, const s16 *ys, int num)
{
	int dx, i;

	for (i = 0; i < num; i++) {
		if (x > xs[i])
			continue;
		if (i == 0)
			return ys[0];
		dx = xs[i] - xs[i - 1];
		if (dx == 0)
			return ys[i];
		return ((ys[i] - ys[i - 1]) * (x - xs[i - 1]) + (dx >> 1)) / dx + ys[i - 1];
	}

	return ys[num - 1];
}

/* fix_point_div() has no sign */
static s64 adr_div_signed(s64 a, s64 b)
{
	u64 q = fix_point_div(0, a < 0 ? -a : a, b < 0 ? -b : b);

	return (a < 0) != (b < 0) ? -q : q;
}

/* the same over 64 bit xs */
int ispint_adr_64(s64 x, const s64 *xs, const s16 *ys, int num)
{
	s64 dx, y;
	int i;

	for (i = 0; i < num; i++) {
		if (x > xs[i])
			continue;
		if (i == 0)
			return ys[0];
		dx = xs[i] - xs[i - 1];
		if (dx == 0)
			return ys[i];
		y = (ys[i] - ys[i - 1]) * (x - xs[i - 1]) + (dx >> 1);
		return ys[i - 1] + (int)adr_div_signed(y, dx);
	}

	return ys[num - 1];
}

int ispint_adr_16(int x, const s16 *xs, const s16 *ys, int num)
{
	int dx, i;

	for (i = 0; i < num; i++) {
		if (x > xs[i])
			continue;
		if (i == 0)
			return ys[0];
		dx = xs[i] - xs[i - 1];
		if (dx == 0)
			return ys[i];
		return (s16)(((ys[i] - ys[i - 1]) * (x - xs[i - 1]) + (dx >> 1)) / dx + ys[i - 1]);
	}

	return ys[num - 1];
}

/* the curve through (xs, ys) at all of x */
void func_interp1_short(const s16 *xs, const s16 *ys, const s16 *x, s16 *y, s16 num, s16 num_out)
{
	s16 dx, dy;
	int i, j;

	for (j = 0; j < num_out; j++) {
		for (i = 1; i < num; i++) {
			if (x[j] <= xs[0]) {
				y[j] = ys[0];
				break;
			}
			if (x[j] < xs[i]) {
				dx = xs[i] - xs[i - 1];
				dy = ys[i] - ys[i - 1];
				y[j] = (dx / 2 + dy * (s16)(x[j] - xs[i - 1])) / dx + ys[i - 1];
				if (y[j] > ys[i])
					y[j] = ys[i];
				break;
			}
		}
		if (i == num)
			y[j] = ys[num - 1];
	}
}

/* copies src if it is different; is it? */
int func_matrix_check_short(s16 *dst, const s16 *src, int num)
{
	if (num <= 0 || !memcmp(dst, src, num * sizeof(*dst)))
		return 0;
	memcpy(dst, src, num * sizeof(*dst));

	return 1;
}

/* a share of v in place of from, in % */
static int adr_mix(int from, int v, int share)
{
	return (from * (100 - share) + share * v + 50) / 100;
}

/* e^(square / (2 * width^2)) with 16 fraction bits */
static u32 adr_exp(u32 square, int width)
{
	/* log2(e) */
	u32 log2_e = fix_point_div_32(16, 14427 << 16, 10000 << 16);
	int v;

	v = fix_point_div_32(10, square << 10, width * 2 * width << 10);
	v = fix_point_mult2_32(16, v << 6, log2_e);
	if (v >= 15 << 16)
		v = (15 << 16) - 1;

	return tisp_math_exp2(v, 16, 16);
}

/* print val[first], ... */
void func_adr_pars_display(const int *val, int first, int num, int div)
{
	int in_line = 0;
	int i;

	for (i = first; i < first + num; i++) {
		if (in_line < 13) {
			isp_printf(0, " [%d] = %d ", i, val[i] / div);
			in_line++;
		} else {
			isp_printf(0, " [%d] = %d\n ", i, val[i] / div);
			in_line = 0;
		}
		isp_printf(0, "\n");
	}
}

/* ---- parameters ---- */

/* the gamma table comes from the gamma module's parameters */
void tiziano_adr_gamma_refresh(int dev)
{
	struct tisp_tuning *tuning = tparamsP[dev];
	const struct gamma_params *gamma;

	/* the first device may not be there, see tisp_adr_init() */
	if (!tuning)
		return;
	gamma = (const struct gamma_params *)tuning->gamma;
	BUILD_BUG_ON(sizeof(gamma->lut) != sizeof(adr_tuned(tuning)->gamma));
	memcpy(adr_tuned(tuning)->gamma, gamma->lut, sizeof(gamma->lut));
}

void tiziano_adr_params_refresh(int dev)
{
	tiziano_adr_gamma_refresh(dev);
}

/* the gamma module has a new table */
int tisp_adr_gamma_array_get(const void *lut, int dev)
{
	struct adr_param *p;

	if (!adr_dev[dev])
		return 0;
	p = adr_dev[dev]->param;
	memcpy(p->gamma, lut, sizeof(p->gamma));

	return 0;
}

int tisp_adr_ev_update(int dev, u64 ev)
{
	adr_state[dev].ev_changed = true;
	adr_state[dev].ev = ev >> 10;

	return 0;
}

/* nothing here depends on the gain */
int tisp_adr_tgain_update(int dev, u64 gain)
{
	return 0;
}

void tiziano_adr_tgain_func(int dev)
{
}

/* 256 * (i / 8)^power, for i = 0..8, 16, 32, 64 (less for the powers up to 1.8) */
static const s16 adr_power[][ADR_POWER_NUM] = {
	{ 0, 169, 194, 210, 223, 233, 242, 249, 256, 294, 338, 388 },	/* 0.2 */
	{ 0, 111, 147, 173, 194, 212, 228, 243, 256, 338, 446, 588 },	/* 0.4 */
	{ 0, 74, 111, 142, 169, 193, 215, 236, 256, 388, 588, 891 },	/* 0.6 */
	{ 0, 60, 97, 129, 158, 184, 209, 233, 256, 416, 676, 1097 },	/* 0.7 */
	{ 0, 49, 84, 117, 147, 176, 203, 230, 256, 446, 776, 1351 },	/* 0.8 */
	{ 0, 32, 64, 96, 128, 160, 192, 224, 256, 512, 1024, 2048 },	/* 1 */
	{ 0, 21, 49, 79, 111, 146, 181, 218, 256, 588, 1351, 3104 },	/* 1.2 */
	{ 0, 17, 42, 72, 104, 139, 176, 215, 256, 630, 1552, 3822 },	/* 1.3 */
	{ 0, 14, 37, 65, 97, 133, 171, 212, 256, 676, 1783, 4705 },	/* 1.4 */
	{ 0, 9, 28, 53, 84, 121, 162, 207, 256, 776, 2353, 7132 },	/* 1.6 */
	{ 0, 6, 21, 44, 74, 110, 153, 201, 256, 891, 3104, 10809 },	/* 1.8 */
};

/* sets of five powers, from weak to strong, and the values for ctl with them */
static const struct {
	s16 ctl[6];
	u8 power[5];
} adr_power_set[] = {
	{ { 320, 614, 819, 1024, 1229, 1434 }, { 2, 4, 5, 6, 8 } },
	{ { 213, 410, 717, 1024, 1331, 1638 }, { 1, 3, 5, 7, 9 } },
	{ { 160, 205, 614, 1024, 1434, 1843 }, { 0, 2, 5, 8, 10 } },
};

/*
 * The slopes from slope_ctl: straight lines between four points, in integers.
 * The remainder of a section is spread over its last values.
 */
static void adr_set_slope(s16 *out, const struct adr_param *p)
{
	const s16 *x = p->slope_ctl.x, *y = p->slope_ctl.y;
	s16 dx, dy, step;
	int i, k;

	if (p->slope_ctl.enable != 1) {
		for (i = 0; i < ADR_SLOPE_NUM; i++)
			out[i] = 0x400;
		return;
	}

	for (i = 0; i < ADR_SLOPE_NUM; i++) {
		if (i <= x[0]) {
			out[i] = y[0];
			continue;
		}
		out[i] = out[i - 1];
		for (k = 1; k < 4 && i > x[k]; k++)
			;
		if (k == 4)
			continue;
		dx = x[k] - x[k - 1];
		dy = y[k] - y[k - 1];
		step = dx ? dy / dx : 0;
		if ((s16)(i - x[k - 1]) <= (s16)(dy - step * dx))
			out[i]++;
		out[i] += step;
	}
}

/* what follows from the parameters themselves */
void tiziano_adr_hardpars_ctl(int dev)
{
	struct adr_param *p = adr_dev[dev]->param;
	int set = p->slope_ctl.power == 1 || p->slope_ctl.power == 2 ? p->slope_ctl.power : 0;
	int i;

	adr_state[dev].ctc1_changed = true;

	memcpy(p->ctl, adr_power_set[set].ctl, sizeof(adr_power_set[set].ctl));
	for (i = 0; i < 5; i++)
		memcpy(p->power[i], adr_power[adr_power_set[set].power[i]], sizeof(p->power[i]));

	for (i = 0; i < 2; i++)
		p->power_strength[i] = clamp_t(s16, p->power_strength[i], 0, 128);
	memcpy(p->ctl + 6, p->power_strength, sizeof(p->power_strength));

	adr_set_slope(p->slope, p);
}

int tisp_adr_param_array_get(int dev, void *buf, u32 *size)
{
	const struct adr_dev *adr = adr_dev[dev];

	if (!adr)
		return -EINVAL;
	memcpy(buf, adr->param, sizeof(*adr->param));
	memcpy(buf + sizeof(*adr->param), &adr->result, sizeof(adr->result));
	*size = sizeof(*adr->param) + sizeof(adr->result);

	return 0;
}

int tisp_adr_param_array_set(int dev, const void *buf)
{
	if (!adr_dev[dev])
		return -EINVAL;
	memcpy(adr_dev[dev]->param, buf, sizeof(struct adr_param));
	adr_state[dev].ev_changed = true;
	tiziano_adr_hardpars_ctl(dev);
	func_adr_reg_write_sometimes(dev);
	func_gauss_local(adr_gauss_local, dev);

	return 0;
}

/*
 * A tuned value for the user's ratio, 128 is as tuned.  Down to 0 it goes to
 * base, up to 256 nearly to max; one that isn't between them counts as base,
 * or doesn't rise.
 */
static s16 adr_ratio(s16 v, int ratio, int base, int max)
{
	bool inside = v > base && v < max;

	if (ratio <= 128)
		return ((inside ? v - base : 0) * ratio >> 7) + base;

	return v + ((inside ? max - v : 0) * (ratio - 128) >> 7);
}

/* the user's strength of the tone mapping: 128 is the tuned one, 0 none */
void tisp_s_drc_ratio(int dev)
{
	const struct tisp_ratio *user = &tisp_get_tuning()->ratio[dev].ratio[TISP_RATIO_DRC];
	int ratio = user->enable ? user->ratio : 128;
	const struct adr_strength_param *from;
	struct adr_param *p;
	int i, k;

	if (!adr_dev[dev])
		return;
	p = adr_dev[dev]->param;
	/* it is the other set than the one in use */
	from = (const void *)(adr_dev[dev]->night ? tparams_day[dev] : tparams_night[dev]) +
		(adr_state[dev].wdr ? ADR_FILE_STRENGTH_WDR : ADR_FILE_STRENGTH);

	for (i = 0; i < ADR_EV_NUM; i++) {
		for (k = 0; k < 6; k++)
			p->cut[k][i] = adr_ratio(from->cut[k][i], ratio, 100, 250);
		p->light[0][i] = adr_ratio(from->light[0][i], ratio, 0, 7000);
	}
	adr_state[dev].ev_changed = true;
	tiziano_adr_ev_func(dev);
}

/* ---- the blocks ---- */

/*
 * The class of the distance between two points, 0 to ADR_RADIUS_NUM: how many
 * of the squares in radius, which fall, are at least as big.
 */
int tiziano_adr_5x5_out(int y, int x, int cy, int cx, const s16 *radius)
{
	u32 dy = abs(y - cy) >> 3, dx = abs(x - cx) >> 3;
	int square = dy * dy + dx * dx;
	int i;

	for (i = ADR_RADIUS_NUM; i > 0; i--)
		if (square <= radius[i - 1])
			break;

	return i;
}

/*
 * The weight of a neighbour block is looked up by the pixel's distance class
 * from the centre of its own block.  Here the tables are measured: the mean
 * class of the distance from the neighbour's centre, over a quarter of a
 * block.  There are five directions; a table depends on whether the pixel is
 * nearest to the block at (1, 1), to the one below it or to the one beside it.
 */
void tiziano_adr_5x5_init(int width, int height, const s16 *radius, int dev)
{
	static const struct {
		u8 own;			/* index of own[] */
		u8 cy;			/* the neighbour */
		u8 cx;
	} dir[5] = {
		{ 2, 0, 2 }, { 1, 2, 0 }, { 0, 1, 0 }, { 0, 0, 0 }, { 0, 0, 1 },
	};
	static const u8 own[3][2] = { { 1, 1 }, { 2, 1 }, { 1, 2 } };	/* cy, cx */
	struct adr_param *p = adr_dev[dev]->param;
	int w = (width + 3) / 6, h = (height + 2) / 4;
	int cx[3], cy[3];
	struct {
		int num[3][32];
		int sum[5][32];
	} *t;
	int class[3];
	int x, y, i, k, n;

	t = private_vmalloc(sizeof(*t));
	if (!t)
		return;
	memset(t, 0, sizeof(*t));

	for (i = 0; i < 3; i++) {
		cx[i] = (w + 1) / 2 + i * w;
		cy[i] = (h + 1) / 2 + i * h;
	}

	for (y = 2 * h; y <= 3 * h; y++) {
		for (x = 2 * w; x <= 3 * w; x++) {
			for (k = 0; k < 3; k++) {
				class[k] = tiziano_adr_5x5_out(y, x, cy[own[k][0]],
							       cx[own[k][1]], radius);
				t->num[k][class[k]]++;
			}
			for (k = 0; k < 5; k++)
				t->sum[k][class[dir[k].own]] +=
					tiziano_adr_5x5_out(y, x, cy[dir[k].cy],
							    cx[dir[k].cx], radius);
		}
	}

	/* a class without pixels gets the weight of the one before */
	for (k = 0; k < 5; k++) {
		for (i = 0; i < 32; i++) {
			n = t->num[dir[k].own][i];
			if (n)
				p->weight[k][i] = (n / 2 + t->sum[k][i]) / n;
			else
				p->weight[k][i] = i ? p->weight[k][i - 1] : 0;
		}
	}

	private_vfree(t);
}

/* the blocks for a size of the picture; their sides are even */
void tiziano_adr_base_pars(int width, int height, int dev)
{
	struct adr_param *p = adr_dev[dev]->param;
	int w = width / 6 & ~1, h = height / 4 & ~1;
	int size, i;

	for (i = 0; i < ADR_ROWS; i++)
		p->x[i] = i * h;
	p->x[ADR_ROWS] = height;
	for (i = 0; i < ADR_COLS; i++)
		p->y[i] = i * w;
	p->y[ADR_COLS] = width;

	size = (min((w + 1) / 2, (h + 1) / 2) * 3 + 1) / 2;
	for (i = 0; i < ADR_RADIUS_NUM; i++)
		p->radius[i] = ((s64)size * size * adr_5x5_in2[i] + 0x20000) >> 18;

	tiziano_adr_5x5_init(width, height, p->radius, dev);
}

static void adr_save_blocks(struct adr_dev *adr)
{
	const struct adr_param *p = adr->param;

	memcpy(adr->weight, p->weight, sizeof(adr->weight));
	memcpy(adr->x, p->x, sizeof(adr->x));
	memcpy(adr->y, p->y, sizeof(adr->y));
	memcpy(adr->radius, p->radius, sizeof(adr->radius));
}

/* the parameters were loaded, they may have the blocks for another size */
static void adr_restore_blocks(int dev)
{
	const struct adr_dev *adr = adr_dev[dev];
	struct adr_param *p = adr->param;

	if (p->width == adr_state[dev].width && p->height == adr_state[dev].height)
		return;
	p->width = adr_state[dev].width;
	p->height = adr_state[dev].height;
	memcpy(p->weight, adr->weight, sizeof(p->weight));
	memcpy(p->x, adr->x, sizeof(p->x));
	memcpy(p->y, adr->y, sizeof(p->y));
	memcpy(p->radius, adr->radius, sizeof(p->radius));
}

/* ---- statistics ---- */

static u32 adr_get_bits(const u32 *buf, u32 pos, u32 num)
{
	u32 shift = pos % 32;
	u32 v;

	buf += pos / 32;
	v = buf[0] >> shift;
	if (shift + num > 32)
		v |= buf[1] << (32 - shift);

	return v & ((1 << num) - 1);
}

/*
 * What the hardware wrote, in words: 2 unused; for each block, going down
 * first, 12 with 20 bins of 18 bits (and two values of 12 bits that nobody
 * uses) and 2 with sums of 29 bits; the histogram, 21 bits per bin and three of
 * them in two words.
 */
void tiziano_adr_read_data(const u32 *buf, int dev)
{
	struct adr_stat *stat = &adr_dev[dev]->stat;
	int row, col, block, i;

	buf += 2;
	for (row = 0; row < ADR_ROWS; row++) {
		for (col = 0; col < ADR_COLS; col++) {
			block = col * ADR_ROWS + row;
			for (i = 0; i < ADR_RAW_BINS; i++)
				stat->block_raw[block][i] = adr_get_bits(buf, i * 18, 18);
			stat->block_sum[block] = buf[12] & 0x1fffffff;
			stat->block_sum2[block] = buf[13] & 0x1fffffff;
			buf += 14;
		}
	}

	for (i = 0; i < ADR_HIST_NUM; i++)
		stat->hist[i] = adr_get_bits(buf + i / 3 * 2, i % 3 * 21, 21);
}

/* called for each device, but only the first one has statistics */
int tiziano_adr_interrupt_static(int dev)
{
	const struct adr_dev *adr = adr_dev[TISP_MAIN];
	u32 addr = system_reg_read(ADR_STAT_ADDR);
	struct tisp_event ev;
	int i;

	for (i = 0; adr && i < ADR_STAT_BUFS; i++) {
		if (addr != adr->paddr + i * ADR_STAT_BUF_SIZE)
			continue;
		private_dma_cache_sync(NULL, adr->vaddr + i * ADR_STAT_BUF_SIZE,
				       ADR_STAT_BUF_SIZE, 0);
		tiziano_adr_read_data(adr->vaddr + i * ADR_STAT_BUF_SIZE, TISP_MAIN);
	}
	ev.id = ADR_EVENT;
	tisp_event_push(TISP_MAIN, &ev);

	return 1;
}

/* means and shares; every fourth pixel was counted */
void tiziano_adr_stat_calc(int dev)
{
	/* the raw bins that make one for the curve: the first, and how many */
	static const u8 bins[ADR_POINTS][2] = {
		{ 0, 1 }, { 1, 1 }, { 2, 2 }, { 4, 2 }, { 6, 2 }, { 8, 1 }, { 9, 1 },
		{ 10, 2 }, { 12, 1 }, { 13, 2 }, { 15, 1 }, { 16, 2 }, { 18, 1 }, { 19, 1 },
	};
	struct adr_stat *stat = &adr_dev[dev]->stat;
	int total = max(adr_state[dev].width * adr_state[dev].height / 4, 0x1400);
	int per_block = total / ADR_BLOCKS;
	int sum = 0, sum2 = 0;
	int i, k, v;

	for (i = 0; i < ADR_BLOCKS; i++) {
		sum += stat->block_sum[i];
		sum2 += stat->block_sum2[i];
		stat->mean[i] = stat->block_sum[i] / per_block;
		stat->mean2[i] = stat->block_sum2[i] / per_block;
	}
	stat->mean_all[0] = sum / total;
	stat->mean_all[1] = sum2 / total;

	sum = 0;
	for (i = 0; i < ADR_HIST_NUM; i++) {
		sum = min_t(int, sum + stat->hist[i], total);
		stat->share[i] = (sum << 8) / (total >> 8) * ADR_STAT_UNITY / 0x10000;
	}

	for (i = 0; i < ADR_BLOCKS; i++) {
		for (k = 0; k < ADR_POINTS; k++) {
			v = stat->block_raw[i][bins[k][0]];
			if (bins[k][1] == 2)
				v += stat->block_raw[i][bins[k][0] + 1];
			stat->block_hist[i][k] = v * ADR_STAT_UNITY / per_block;
		}
	}
}

/* ---- the exposure ---- */

/*
 * The values for the current exposure.  now_light[1..3] and now_light_y are
 * the first 11 points of the table for ADR_STRENGTH_TABLE.
 */
void tiziano_adr_ev_func(int dev)
{
	struct adr_param *p = adr_dev[dev]->param;
	const s64 *evs = (const s64 *)p->ev;
	s64 ev = adr_state[dev].ev;
	const s16 *light_y[ADR_BIN_LIGHTS] = {
		p->light_y3, p->light_y4, p->light_y5, p->light_y6,
		p->light_y7, p->light_y8, p->light_y9, p->light_y10,
	};
	int i;

	if (!adr_state[dev].ev_changed)
		return;
	adr_state[dev].ev_changed = false;

	memset(p->now_light_y, 0, sizeof(p->now_light_y));
	if (p->strength_ctl.mode == ADR_STRENGTH_TABLE)
		for (i = 0; i < ADR_BIN_LIGHTS; i++)
			p->now_light_y[i] = ispint_adr_64(ev, evs, light_y[i], ADR_EV_NUM);

	if (p->strength_ctl.mode == ADR_STRENGTH_TABLE || p->strength_ctl.mode == ADR_STRENGTH_EV)
		for (i = 0; i < 4; i++)
			p->now_light[i] = ispint_adr_64(ev, evs, p->light[i], ADR_EV_NUM);
	else
		memcpy(p->now_light, p->strength_ctl.light, sizeof(p->strength_ctl.light));

	for (i = 0; i < 2; i++)
		p->now_light[4 + i] = p->filter.manual ? p->filter.val[i] :
			ispint_adr_64(ev, evs, p->light4[i], ADR_EV_NUM);

	if (p->cut_ctl.manual) {
		memcpy(p->now_cut, p->cut_manual, sizeof(p->cut_manual));
		p->now_cut[10] = p->cut_ctl.cut;
		p->now_light[7] = p->cut_ctl.light[0];
		p->now_light[8] = p->cut_ctl.light[1];
	} else {
		for (i = 0; i < ADR_EV_NUM; i++)
			p->now_cut[i] = ispint_adr_64(ev, evs, p->cut[i], ADR_EV_NUM);
		for (i = 0; i < 2; i++)
			p->now_light[7 + i] = ispint_adr_64(ev, evs, p->light7[i], ADR_EV_NUM);
	}
	p->now_light[9] = 0;
	p->now_light[10] = 0;

	if (p->bin_ctl.manual) {
		memcpy(p->now_bin, p->bin_ctl.val, sizeof(p->now_bin));
	} else {
		for (i = 0; i < ADR_POINTS; i++)
			p->now_bin[i] = ispint_adr_64(ev, evs, p->bin[i], ADR_EV_NUM);
	}
}

/* ---- tone curves ---- */

/* the points out of a curve with 513 or more */
void func_adr_map_curve0(u32 *out, u32 unused, const u32 *curve)
{
	int i;

	for (i = 0; i < ADR_POINTS; i++)
		out[i] = curve[adr_kneepoint_x[i + 1] / 8];
}

/*
 * A curve that bends up in the dark: with x and y from 0 to 256 and
 * s = ai_curve1_y[contrast], a = amount
 *   ((256 - x - a)^3 * (256 - a) + a^4) * x * (s + 256) / ((x + s) * a^3)
 * at 33 points.  For a negative s the curve is mirrored.
 */
void func_adr_map_curve1(int *out, int contrast, int amount)
{
	/* the rest of the points, from x = 256 on */
	static const u8 pos[] = { 2, 3, 4, 6, 8, 12, 16, 24 };
	int a = clamp(amount, 0, 255);
	int s = ai_curve1_y[clamp(contrast, 0, 255)];
	bool mirror = s < 0;
	int inv = 256 - a, a2 = a * a, a3 = a2 * a;
	int y[33];
	int i, x, d;
	s64 num;
	u64 v;

	s = abs(s);
	for (i = 0; i < ARRAY_SIZE(y); i++) {
		x = (mirror ? 32 - i : i) * 8;
		d = 256 - (x + a);
		num = (s64)d * d * inv * d + (s64)a2 * a2;
		num *= (s + 256) * x;
		v = fix_point_div(0, num, (s64)(x + s) * a3);
		if (v > 0x10000)
			v = 0x10000;
		y[i] = mirror ? 0x10000 - (int)v : (int)v;
	}

	/* the first ones are between y[0] and y[1] */
	for (i = 0; i < 4; i++)
		out[i] = (y[0] * ((16 >> i) - 1) + y[1]) * ADR_MAX / (0xffff << (4 - i));
	out[4] = y[1] * ADR_MAX / 0xffff;
	out[5] = (y[1] + y[2]) * ADR_MAX / (2 * 0xffff);
	for (i = 0; i < ARRAY_SIZE(pos); i++)
		out[6 + i] = y[pos[i]] * ADR_MAX / 0xffff;
}

/*
 * Raise the curve floor towards the picture's histogram, through the gamma
 * table if mode is 1.  floor[0] and out[0] are left out.
 */
void func_subsection_light(int strength, const int *hist, const int *floor, int *out,
			   const s16 *gam_y, const s16 *gam_x, int mode)
{
	int i, v;

	if (mode != 0 && mode != 1)
		return;

	for (i = 0; i < ADR_HIST_NUM; i++) {
		v = (hist[i] * ADR_MAX + ADR_STAT_UNITY / 2) / ADR_STAT_UNITY;
		if (mode == 1)
			v = func_gam_x2y(gam_x, gam_y, v);
		v = max(v, floor[i + 1]);
		out[i + 1] = (floor[i + 1] * 100 + (v - floor[i + 1]) * strength + 50) / 100;
	}
}

/* a / b, both integers, with point fraction bits */
static u32 adr_div(u32 point, u32 a, u32 b)
{
	return fix_point_div_32(point, a << point, b << point);
}

/* the curve through (xs, ys) at x; round is half of 1 with point fraction bits */
static int adr_curve_at(const s16 *xs, const s16 *ys, int x, u32 point, int round)
{
	u32 slope;
	int i, d;

	/* below the table: a gamma table can begin above 0 */
	if (x < xs[0])
		return ys[0];

	for (i = 1; i < ADR_GAMMA_NUM; i++) {
		if (x >= xs[i])
			continue;
		slope = adr_div(point, ys[i] - ys[i - 1], xs[i] - xs[i - 1]);
		d = fix_point_mult2_32(point, slope, (xs[i] - x) << point);
		return ys[i] - ((d + round) >> point);
	}

	return ys[ADR_GAMMA_NUM - 1];
}

/*
 * The luma after the gamma table that a share target of the pixels is below,
 * mixed with linear: strength in %, up only if down is not 1.
 */
int subsection_map(int target, int linear, int strength, const s16 *gam_x, const s16 *gam_y,
		   const u32 *hist, int bin, u32 point, u32 point2, int down)
{
	int half = (1 << point2) / 2;
	int best = ADR_STAT_UNITY;
	int num = 0, sum = 0;
	int i, d, y, v;

	/* the mean index of the bins that are nearest */
	for (i = 0; i < ADR_HIST_NUM; i++) {
		d = abs(target - (int)hist[i]);
		if (d < best) {
			best = d;
			num = 0;
			sum = 0;
		}
		if (d == best) {
			sum += i;
			num++;
		}
	}
	num = max(num, 1);
	sum = max(sum, 1);
	v = adr_div(point2, sum, num);
	v = ((v + half) >> point2) * bin - 1;

	y = adr_curve_at(gam_x, gam_y, v, point2, half);

	v = linear * 100;
	if (down == 1 || y <= linear)
		v += (y - linear) * strength;
	v = adr_div(point, v, 100);

	return ((1 << point) / 2 + v) >> point;
}

/* what the cuts of a curve are computed from */
struct adr_cut {
	int strength;
	const s16 *gam_x;
	const s16 *gam_y;
	const u32 *hist;
	int bin;
	u32 point;
	u32 point2;
	int down;
};

#define ADR_CUT_ROUND	0x200

/* the share of the pixels below y */
static int adr_cut_share(const struct adr_cut *c, int y)
{
	u32 i = (int)(adr_div(c->point, y, c->bin) + ADR_CUT_ROUND) >> c->point;

	/* rounding can make y negative */
	return c->hist[min_t(u32, i, ADR_HIST_NUM)];
}

/* one cut: *y is its luma, returned is that after the gamma table.  linear2 is twice linear. */
static int adr_cut(const struct adr_cut *c, int target, int linear2, int *y)
{
	int linear = (int)(adr_div(c->point, linear2, 2) + ADR_CUT_ROUND) >> c->point;
	int x = subsection_map(target, linear, c->strength, c->gam_x, c->gam_y, c->hist,
			       c->bin, c->point, c->point2, c->down);

	*y = adr_curve_at(c->gam_y, c->gam_x, x, c->point, ADR_CUT_ROUND);

	return x;
}

/* the last four of num cuts: right after the one before them, below the end */
static void adr_cut_end(int *out, int num)
{
	int i, first = num - 5;

	for (i = 1; i < 4; i++)
		out[first + i] = out[first] + i;
	if (out[first + 3] >= ADR_MAX)
		for (i = 0; i < 4; i++)
			out[first + i] = ADR_MAX - 4 + i;
	out[num - 1] = ADR_MAX;
}

/*
 * Cut the range of luma into sections that have equal shares of the pixels:
 * first in halves at out[4], then the lower half again and again.  9 cuts.
 */
void subsection(int *out, int strength, const s16 *gam_x, const s16 *gam_y, const u32 *hist,
		int bin, u32 point, u32 point2, int down)
{
	const struct adr_cut c = { strength, gam_x, gam_y, hist, bin, point, point2, down };
	int x4, x2;

	out[0] = 0;
	x4 = adr_cut(&c, ADR_STAT_UNITY / 2, ADR_MAX, &out[4]);
	x2 = adr_cut(&c, adr_cut_share(&c, out[4]) / 2, x4, &out[2]);
	adr_cut(&c, adr_cut_share(&c, out[2]) / 2, x2, &out[1]);
	adr_cut(&c, (adr_cut_share(&c, out[4]) + adr_cut_share(&c, out[2])) / 2, x4 + x2, &out[3]);
	adr_cut_end(out, 9);
}

/* the same with one more level of halves: 11 cuts */
void subsection_up(int *out, int strength, const s16 *gam_x, const s16 *gam_y, const u32 *hist,
		   int bin, u32 point, u32 point2, int down)
{
	const struct adr_cut c = { strength, gam_x, gam_y, hist, bin, point, point2, down };
	int x6, x4, x2;

	out[0] = 0;
	x6 = adr_cut(&c, ADR_STAT_UNITY / 2, ADR_MAX, &out[6]);
	x4 = adr_cut(&c, adr_cut_share(&c, out[6]) / 2, x6, &out[4]);
	x2 = adr_cut(&c, adr_cut_share(&c, out[4]) / 2, x4, &out[2]);
	adr_cut(&c, (adr_cut_share(&c, out[6]) + adr_cut_share(&c, out[4])) / 2, x6 + x4, &out[5]);
	adr_cut(&c, adr_cut_share(&c, out[2]) / 2, x2, &out[1]);
	adr_cut(&c, (adr_cut_share(&c, out[4]) + adr_cut_share(&c, out[2])) / 2, x4 + x2, &out[3]);
	adr_cut_end(out, 11);
}

/* mean of each slope and its neighbours (the one before already done); the new sum */
static s64 adr_smooth_slopes(int *slope, int num)
{
	s64 sum = slope[0] + (s64)slope[num - 1];
	int i;

	for (i = 1; i < num - 1; i++) {
		slope[i] = (slope[i - 1] + slope[i] + slope[i + 1] + 1) / 3;
		sum += slope[i];
	}

	return sum;
}

/* the slope with 1 = ADR_STAT_UNITY, rounded */
static int adr_slope(int dy, int dx)
{
	return (dx / 2 + dy * ADR_STAT_UNITY) / dx;
}

/* scale a slope so that the sum of all is total again; sum is the current one */
static int adr_scale_slope(int slope, s64 total, u64 sum)
{
	return fix_point_div(0, slope * total + (sum >> 1), sum);
}

/*
 * Smooth the curve y at the kneepoints x: its slopes, keeping their sum.
 * After the point "last" it is a straight line to the end.
 */
void func_map_y_filter(s16 *x, int *y, int passes, int last)
{
	int slope[ADR_KNOTS - 1], full[ADR_KNOTS];
	s64 total = 0, sum;
	int i, dx;

	x[ADR_KNOTS - 1] = ADR_MAX;
	full[0] = 0;
	memcpy(full + 1, y, ADR_POINTS * sizeof(*y));
	full[ADR_KNOTS - 1] = ADR_MAX;

	for (i = 0; i < ADR_KNOTS - 1; i++) {
		slope[i] = adr_slope(full[i + 1] - full[i], x[i + 1] - x[i]);
		total += slope[i];
	}

	while (passes-- > 0) {
		sum = adr_smooth_slopes(slope, ADR_KNOTS - 1);
		for (i = 0; i < ADR_KNOTS - 1; i++) {
			dx = x[i + 1] - x[i];
			if (i < last)
				slope[i] = adr_scale_slope(slope[i], total, sum);
			else
				slope[i] = adr_slope(ADR_MAX - full[i], ADR_MAX - x[i]);
			full[i + 1] = min(full[i] + (dx * slope[i] + ADR_STAT_UNITY / 2) /
					  ADR_STAT_UNITY, ADR_MAX);
		}
	}

	memcpy(y, full + 1, ADR_POINTS * sizeof(*y));
}

/* the same at 33 points with equal distances */
#define ADR_FINE_NUM	33

void func_map_y_filter_sp(s16 *x, int *y, int passes)
{
	s16 full[ADR_KNOTS], fine_x[ADR_FINE_NUM], fine_y[ADR_FINE_NUM];
	int slope[ADR_FINE_NUM - 1];
	s64 total = 0, sum;
	int i, dx;

	x[ADR_KNOTS - 1] = ADR_MAX;
	full[0] = 0;
	for (i = 0; i < ADR_POINTS; i++)
		full[i + 1] = y[i];
	full[ADR_KNOTS - 1] = ADR_MAX;

	for (i = 0; i < ADR_FINE_NUM; i++)
		fine_x[i] = min(i * 128, ADR_MAX);
	func_interp1_short(x, full, fine_x, fine_y, ADR_KNOTS, ADR_FINE_NUM);

	for (i = 0; i < ADR_FINE_NUM - 1; i++) {
		slope[i] = adr_slope(fine_y[i + 1] - fine_y[i], fine_x[i + 1] - fine_x[i]);
		total += slope[i];
	}

	while (passes-- > 0) {
		sum = adr_smooth_slopes(slope, ADR_FINE_NUM - 1);
		for (i = 0; i < ADR_FINE_NUM - 1; i++) {
			dx = fine_x[i + 1] - fine_x[i];
			slope[i] = adr_scale_slope(slope[i], total, sum);
			fine_y[i + 1] = min_t(s16, fine_y[i] + (dx * slope[i] +
					ADR_STAT_UNITY / 2) / ADR_STAT_UNITY, ADR_MAX);
		}
	}

	func_interp1_short(fine_x, fine_y, x, full, ADR_FINE_NUM, ADR_KNOTS);
	for (i = 0; i < ADR_POINTS; i++)
		y[i] = full[i + 1];
}

/* ---- strength ---- */

/*
 * The strength for a block with the mean luma: above centre it falls to 0 like
 * a bell curve with the width above, below centre it rises to twice the
 * strength with the width below.  The result is in 1/100.
 */
int func_local_info(int strength, int centre, int below, int above, int luma)
{
	bool brighter;
	int square, part;

	luma = max(luma, 1);
	brighter = luma > centre;
	square = min((luma - centre) * (luma - centre), 0x3ffffc);
	part = fix_point_div_32(16, strength << 16, adr_exp(square, brighter ? above : below));
	if (brighter)
		strength = part >> 16;
	else
		strength += ((strength << 16) - part) >> 16;
	strength = min(strength, ADR_STAT_UNITY);

	return (int)(fix_point_div_32(10, strength << 10, 100 << 10) + 0x200) >> 10;
}

/*
 * Weights for the blocks by their distance from a point: { width, x, y, shape }
 * from the parameters.  The blocks are 100 apart across and, depending on the
 * shape of the picture, 100 to 160 down.  They are kept while these stay the
 * same.
 */
void func_gauss_local(int *weight, int dev)
{
	static const u8 half_row[] = { 50, 60, 70, 80 };
	const struct adr_param *p = adr_dev[dev]->param;
	const s16 now[4] = {
		clamp(p->cut_ctl.gauss[0] + 80, 80, 1104),
		clamp_t(s16, p->cut_ctl.gauss[1], 0, 200),
		clamp_t(s16, p->cut_ctl.gauss[2], 0, 320),
		clamp_t(s16, p->cut_ctl.gauss[3], 0, 5),
	};
	int row = half_row[now[3] <= 3 ? now[3] : 1];
	int x, y, max, i;

	if (!memcmp(adr_gauss_old, now, sizeof(now)))
		return;
	memcpy(adr_gauss_old, now, sizeof(now));

	for (i = 0; i < ADR_BLOCKS; i++) {
		x = i / ADR_ROWS * 100 - 250 - (now[1] - 100);
		y = (3 - i % ADR_ROWS * 2) * row - (now[2] - 2 * row);
		weight[i] = (int)fix_point_div_32(16, ADR_STAT_UNITY << 16,
				adr_exp(min(x * x + y * y, 500000), now[0])) >> 16;
	}

	/* the highest of the four blocks that the point can be nearest to is 1 */
	max = 0;
	for (i = 9; i <= 12; i++)
		max = max(max, weight[i]);
	for (i = 0; i < ADR_BLOCKS; i++)
		weight[i] = weight[i] * ADR_STAT_UNITY / max;
}

/* the strength for a block's mean, from the table in now_light and now_light_y */
static int adr_table_strength(const struct adr_param *p, int luma)
{
	s16 y[ADR_LIGHT_NUM] = { 0 };
	int i;

	for (i = 0; i < 3; i++)
		y[i] = clamp_t(s16, p->now_light[1 + i], 0, 0x400);
	for (i = 0; i < ADR_BIN_LIGHTS; i++)
		y[3 + i] = clamp_t(s16, p->now_light_y[i], 0, 0x400);

	return ispint_adr_16((s16)luma, adr_local_light_b_in, y, ADR_LIGHT_NUM);
}

/* the strength of each block's tone mapping, in % */
static void adr_get_strength(struct adr_dev *adr, int *strength)
{
	const struct adr_param *p = adr->param;
	s16 *debug = adr->result.debug;
	const struct adr_stat *stat = &adr->stat;
	const s16 *light = p->now_light;
	int low = ADR_MAX, high = 0;
	int i, v, mean;

	for (i = 0; i < ADR_BLOCKS; i++) {
		mean = stat->mean[i];
		low = min(low, mean);
		high = max(high, mean);

		switch (p->strength_ctl.mode) {
		case ADR_STRENGTH_BLOCK:
			v = p->strength_ctl.weight[i % ADR_ROWS][i / ADR_ROWS] *
				light[0] / (100 * 512);
			break;
		case ADR_STRENGTH_TABLE:
			v = adr_table_strength(p, mean) * light[0] / (100 * 512);
			break;
		default:
			v = func_local_info(light[0], light[1], light[2], light[3], mean);
			break;
		}
		strength[i] = p->bin_ctl.gauss == 1 ? v * adr_gauss_local[i] / ADR_STAT_UNITY : v;

		switch (p->debug) {
		case ADR_DEBUG_STRENGTH:
			debug[i] = v;
			break;
		case ADR_DEBUG_MEAN:
			debug[i] = mean;
			break;
		case ADR_DEBUG_MEAN2:
			debug[i] = stat->mean2[i];
			break;
		case ADR_DEBUG_GAUSS:
			debug[i] = adr_gauss_local[i];
			break;
		default:
			debug[i] = 0;
			break;
		}
	}

	if (p->debug == ADR_DEBUG_ALL) {
		debug[0] = stat->mean_all[0];
		debug[1] = stat->mean_all[1];
	} else if (p->debug == ADR_DEBUG_RANGE) {
		debug[0] = low;
		debug[1] = high;
	}
}

/* how much of the picture is dark, for the tuning tool */
static void adr_get_range(struct adr_result *r, const u32 *share)
{
	int sum = 0;
	int i;

	for (i = 0; i < ARRAY_SIZE(adr_imgDR_w); i++) {
		sum += (int)(share[i] - (i ? share[i - 1] : 0)) * adr_imgDR_w[i];
		if (i == 16)
			r->range[1] = sum / sumImgDR_w;
		else if (i == 32)
			r->range[2] = sum / sumImgDR_w;
		else if (i == 64)
			r->range[3] = sum / sumImgDR_w;
		else if (i == 96)
			r->range[4] = sum / sumImgDR_w;
	}
	r->range[0] = sum / sumImgDR_w;
}

/* ---- the tables for every picture ---- */

/* the curve for the whole picture */
static void adr_set_curve(struct adr_result *r, const struct adr_param *p)
{
	const s16 *x = adr_kneepoint_x + 1;
	int contrast[ADR_POINTS];
	int share, i;

	if (p->curve_ctl.enable != 1) {
		memcpy(r->curve, x, sizeof(r->curve));
		return;
	}
	share = clamp_t(int, p->curve_ctl.share, 0, 100);
	func_adr_map_curve1(contrast, 30, clamp(p->curve_ctl.amount + 155, 155, 255));
	for (i = 0; i < ADR_POINTS; i++)
		r->curve[i] = adr_mix(x[i], contrast[i], share);
}

/* 0x400 is neutral */
static void adr_set_ct(struct adr_result *r, const struct adr_param *p)
{
	static const s16 x[] = { 8, 16, 32, 64, 128, 256, 512, 1024, 2048 };
	s16 y[ARRAY_SIZE(x)];
	int i;

	if (p->ct_ctl.enable != 1) {
		for (i = 0; i < ADR_KNOTS; i++)
			r->ct[i] = 0x400;
		return;
	}
	for (i = 0; i < ARRAY_SIZE(x); i++)
		y[i] = (clamp_t(int, p->ct_ctl.y[i], 0, 800) << 10) / 100;
	for (i = 0; i < ADR_KNOTS; i++)
		r->ct[i] = ispint_adr_16(adr_kneepoint_x[i], x, y, ARRAY_SIZE(x));
}

/* the curve ctc1_ctl.y, which is for values after the gamma table, for ones before it */
static void adr_set_ctc1(struct adr_param *p)
{
	static const s16 x[] = {
		0, 32, 64, 128, 256, 512, 1024, 1536, 2048, 2560, 3072, 3584, 4095,
	};
	const int num = ARRAY_SIZE(x);
	s16 y[ARRAY_SIZE(x)], a[ARRAY_SIZE(x)], b[ARRAY_SIZE(x)];
	s16 out[ADR_CTC1_NUM + 2];

	if (p->ctc1_ctl.enable != 1) {
		memcpy(p->ctc1, adr_ctc1_x + 1, sizeof(p->ctc1));
		return;
	}
	y[0] = 0;
	memcpy(y + 1, p->ctc1_ctl.y, sizeof(p->ctc1_ctl.y));
	y[num - 1] = ADR_MAX;

	func_interp1_short(adr_top_gam_x, p->gamma, x, a, ADR_GAMMA_NUM, num);
	func_interp1_short(x, y, a, b, num, num);
	func_interp1_short(p->gamma, adr_top_gam_x, b, a, ADR_GAMMA_NUM, num);
	func_interp1_short(x, a, adr_ctc1_x, out, num, ARRAY_SIZE(out));
	memcpy(p->ctc1, out + 1, sizeof(p->ctc1));
}

/*
 * A block's curve from the whole picture's histogram: the luma range is cut
 * in sections with equal shares of the pixels.  Each gets as much of the
 * output as now_cut allows, but not less than it has of the input.
 */
static void adr_curve_from_cuts(struct adr_param *p, const u32 *share, int strength, int *y)
{
	int cut[11];
	s16 in[8], out[8], full[ADR_KNOTS];
	s16 rise, width;
	int i;

	subsection_up(cut, strength, adr_top_gam_x, p->gamma, share, 8, 10, 16, 1);
	cut[0] = max(cut[0], 1);
	for (i = 1; i < ARRAY_SIZE(cut); i++)
		if (cut[i] <= cut[i - 1])
			cut[i] = cut[i - 1] + 1;

	for (i = 0; i < 7; i++)
		in[i] = cut[i];
	in[7] = cut[10];

	out[0] = 0;
	out[7] = ADR_MAX;
	for (i = 0; i < 6; i++) {
		p->now_cut[i] = min_t(s16, p->now_cut[i], 250);
		rise = (p->cut_width[i] * p->now_cut[i] + 50) / 100;
		width = in[i + 1] - in[i];
		out[i + 1] = out[i] + max(rise, width);
		p->cut_rise[i] = rise;
	}
	p->cut_rise[7] = p->cut_rise[0] + p->cut_rise[1];
	p->cut_rise[8] = p->cut_rise[2] + p->cut_rise[3];
	p->cut_rise[9] = p->cut_rise[4];
	p->cut_rise[10] = p->cut_rise[5];

	func_interp1_short(in, out, adr_kneepoint_x, full, ARRAY_SIZE(in), ADR_KNOTS);
	for (i = 0; i < ADR_POINTS; i++)
		y[i] = full[i + 1];
}

/*
 * A block's curve from its own histogram: a bin gets as much of the output as
 * it has pixels, up to now_bin.  An almost empty one shares what is left.
 */
static void adr_curve_from_hist(const struct adr_param *p, const int *hist, int *y)
{
	const s16 *x = adr_kneepoint_x;
	int below = 0;
	int i, bin, limit;

	for (i = 0; i < ADR_POINTS; i++) {
		bin = (hist[i] * ADR_MAX + ADR_STAT_UNITY / 2) / ADR_STAT_UNITY;
		limit = (p->now_bin[i] * adr_kneepoint_diff[i] + 32) / 64;
		if (bin <= limit) {
			limit = bin;
			if (bin < adr_kneepoint_diff[i])
				limit = (ADR_MAX - below) * (x[i + 1] - x[i]) / (ADR_MAX - x[i]);
		}
		below = min(below + limit, ADR_MAX);
		y[i] = below;
	}
}

/* only a share of a curve, and never below the diagonal */
static void adr_weaken_curve(int *y, int share)
{
	const s16 *x = adr_kneepoint_x + 1;
	int i;

	for (i = 0; i < ADR_POINTS; i++)
		y[i] = adr_mix(x[i], max_t(int, y[i], x[i]), share);
}

static void adr_set_block_curve(struct adr_dev *adr, int block, int strength)
{
	struct adr_param *p = adr->param;
	const s16 *weight = p->curve_ctl.weight;
	int cuts[ADR_POINTS], hist[ADR_POINTS], contrast[ADR_POINTS];
	int sum = max(weight[0] + weight[1] + weight[2], 1);
	int *y = cuts;
	int i;

	adr_curve_from_cuts(p, adr->stat.share, strength, cuts);
	adr_curve_from_hist(p, adr->stat.block_hist[block], hist);
	adr_weaken_curve(hist, strength);
	func_adr_map_curve1(contrast, p->now_light[4], p->now_light[5]);
	adr_weaken_curve(contrast, strength);

	switch (p->curve_ctl.block) {
	case ADR_BLOCK_CUT:
		break;
	case ADR_BLOCK_HIST:
		y = hist;
		break;
	case ADR_BLOCK_CONTRAST:
		y = contrast;
		break;
	case ADR_BLOCK_MIXED:
		for (i = 0; i < ADR_POINTS; i++)
			y[i] = (weight[0] * cuts[i] + weight[1] * hist[i] +
				weight[2] * contrast[i]) / sum;
		break;
	default:
		for (i = 0; i < ADR_POINTS; i++)
			y[i] = adr_kneepoint_x[i + 1];
		break;
	}

	switch (p->filter.mode) {
	case ADR_FILTER_3:
		func_map_y_filter_sp(adr_kneepoint_x, y, 3);
		break;
	case ADR_FILTER_FINE:
		func_map_y_filter_sp(adr_kneepoint_x, y, p->filter.passes);
		break;
	case ADR_FILTER_KNOTS:
		func_map_y_filter(adr_kneepoint_x, y, p->filter.passes, p->filter.last);
		break;
	}

	for (i = 0; i < ADR_POINTS; i++)
		adr->result.block_curve[block][i] = y[i];
}

/* let a block's curve get closer to the new one y by at most step */
static void adr_step_curve(s16 *old, s16 *y, int step)
{
	int max = 0, part = 0;
	int i, d;

	for (i = 0; i < ADR_POINTS; i++)
		max = max_t(int, max, abs(old[i] - y[i]));
	if (max > step)
		part = (step << 21) / max;

	for (i = 0; i < ADR_POINTS; i++) {
		if (max > step) {
			d = (abs(y[i] - old[i]) * part + (1 << 20)) >> 21;
			y[i] = old[i] < y[i] ? old[i] + d : old[i] - d;
		}
		/* leave room for the points after this one */
		y[i] = min_t(s16, y[i], ADR_MAX + 1 - ADR_POINTS + i);
		old[i] = y[i];
	}
}

/* the curve must not be steeper than the limits */
static void adr_limit_curve(const struct adr_param *p, s16 *y)
{
	const s16 *x = adr_kneepoint_x;
	int i, dx;
	s16 below = 0;

	for (i = 0; i < ADR_POINTS; i++) {
		dx = x[i + 1] - x[i];
		if (dx == 0)
			dx = 1;
		below = min((p->limit.slope[i] * dx + 50) / 100 + below, (int)y[i]);
		y[i] = below;
	}
}

/* less tone mapping, or none, if a share of dark pixels says so */
static void adr_fade_curves(struct adr_result *r, const struct adr_param *p, const u32 *share)
{
	const s16 *x = adr_kneepoint_x + 1;
	int low = p->time.low, high = p->time.high;
	int v = (s16)share[clamp_t(int, p->time.bin, 0, ADR_HIST_NUM - 1)];
	int i, k;
	s16 *y;

	if (v < low)
		return;
	for (i = 0; i < ADR_BLOCKS; i++) {
		y = r->block_curve[i];
		for (k = 0; k < ADR_POINTS; k++) {
			if (v > high)
				y[k] = x[k];
			else
				y[k] -= (y[k] - x[k]) * (v - low) / (high - low);
		}
	}
}

/* everything that func_adr_reg_write_every() writes */
void Tiziano_adr_fpga(int dev)
{
	struct adr_dev *adr = adr_dev[dev];
	struct adr_param *p = adr->param;
	struct adr_result *r = &adr->result;
	int strength[ADR_BLOCKS];
	int step, i;

	adr_get_range(r, adr->stat.share);
	adr_get_strength(adr, strength);
	adr_set_curve(r, p);
	adr_set_ct(r, p);
	/* the first device's, although tiziano_adr_hardpars_ctl() sets the device's own */
	if (adr_state[TISP_MAIN].ctc1_changed) {
		adr_state[TISP_MAIN].ctc1_changed = false;
		adr_set_ctc1(p);
	}

	for (i = 0; i < ADR_BLOCKS; i++)
		adr_set_block_curve(adr, i, strength[i]);

	if (p->time.enable == 1) {
		step = min_t(int, p->time.step, 512);
		if (p->time.allow_zero != 9)
			step = max(step, 1);
		for (i = 0; i < ADR_BLOCKS; i++)
			adr_step_curve(adr->block_curve_old[i], r->block_curve[i], step);
	} else {
		memcpy(adr->block_curve_old, r->block_curve, sizeof(r->block_curve));
	}

	if (p->limit.enable == 1)
		for (i = 0; i < ADR_BLOCKS; i++)
			adr_limit_curve(p, r->block_curve[i]);
	if (p->time.dark == 1)
		adr_fade_curves(r, p, adr->stat.share);
}

int tiziano_adr_algorithm(int dev)
{
	static const s16 y[] = { 0, 256, 512, 768, 1024, 1536, 2048 };
	struct adr_param *p = adr_dev[dev]->param;
	s16 x[ARRAY_SIZE(y)];
	int i;

	/* what gives these values after the gamma table */
	func_interp1_short(p->gamma, adr_top_gam_x, y, x, ADR_GAMMA_NUM, ARRAY_SIZE(y));
	for (i = 0; i < 6; i++)
		p->cut_width[i] = x[i + 1] - x[i];
	p->cut_width[7] = p->cut_width[0] + p->cut_width[1];
	p->cut_width[8] = p->cut_width[2] + p->cut_width[3];
	p->cut_width[9] = p->cut_width[4];
	p->cut_width[10] = p->cut_width[5];

	Tiziano_adr_fpga(dev);

	return 0;
}

/* ---- the module ---- */

/* the statistics of a picture are there */
int tisp_adr_process_func(int dev)
{
	private_mutex_lock(&adr_state[dev].lock);
	if (adr_dev[dev]) {
		tiziano_adr_stat_calc(dev);
		tiziano_adr_ev_func(dev);
		tiziano_adr_tgain_func(dev);
		tiziano_adr_algorithm(dev);
		func_adr_reg_write_every(dev);
	}
	private_mutex_unlock(&adr_state[dev].lock);

	return 0;
}

static void adr_set_diagonal(s16 *curve, int num)
{
	int i;

	for (i = 0; i < num; i++)
		memcpy(curve + i * ADR_POINTS, adr_kneepoint_x + 1, ADR_POINTS * sizeof(*curve));
}

/* linear or WDR mode */
int tisp_adr_linear_switch(int dev, int enable)
{
	adr_state[dev].wdr = enable;
	if (!adr_dev[dev])
		return 0;
	tiziano_adr_gamma_refresh(dev);
	adr_set_diagonal(adr_dev[dev]->result.curve, 1);
	adr_set_diagonal(adr_dev[dev]->result.block_curve[0], ADR_BLOCKS);
	adr_restore_blocks(dev);
	func_gauss_local(adr_gauss_local, dev);
	func_adr_reg_write_every(dev);
	func_adr_reg_write_sometimes(dev);

	return 0;
}

/* another tuning set is in use */
int tisp_adr_dn_params_refresh(int dev, int night)
{
	if (!adr_dev[dev])
		return 0;
	tiziano_adr_gamma_refresh(dev);
	adr_set_diagonal(adr_dev[dev]->result.curve, 1);
	adr_set_diagonal(adr_dev[dev]->result.block_curve[0], ADR_BLOCKS);
	adr_restore_blocks(dev);
	func_gauss_local(adr_gauss_local, dev);
	func_adr_reg_write_one(dev);
	func_adr_reg_write_5x5(dev);
	func_adr_reg_write_sometimes(dev);
	func_adr_reg_write_every(dev);
	adr_dev[dev]->night = night;

	return 0;
}

int tisp_adr_init(int dev, const u32 *size)
{
	struct tisp_pm_cb *pm = &tpm_cb[TISP_PM_ADR];
	struct adr_dev *adr;
	struct adr_param *p;
	int i;

	adr = private_kmalloc(sizeof(*adr), GFP_KERNEL);
	if (!adr) {
		isp_printf(2, "[%s %d] adr: no memory\n", __func__, __LINE__);
		return -ENOMEM;
	}
	memset(adr, 0, sizeof(*adr));
	adr->vaddr = private_kmalloc(ADR_STAT_BUFS * ADR_STAT_BUF_SIZE, GFP_KERNEL);
	if (!adr->vaddr) {
		private_kfree(adr);
		return -1;
	}
	adr->paddr = virt_to_phys(adr->vaddr);
	p = adr_tuned(tparamsP[dev]);
	adr->param = p;

	for (i = 0; i < ADR_STAT_BUFS; i++)
		system_reg_write(ADR_STAT_BUF(i), adr->paddr + i * ADR_STAT_BUF_SIZE);
	system_reg_write(ADR_STAT_CTL, 3);

	/*
	 * The size, the flag and the gamma table are the first device's, whatever
	 * dev is: the firmware works so, and a second sensor's blocks are for the
	 * size 0 until its parameters fit.
	 */
	private_mutex_init(&adr_state[dev].lock);
	adr_state[TISP_MAIN].width = size[0];
	adr_state[TISP_MAIN].height = size[1];
	adr_state[TISP_MAIN].ctc1_changed = true;
	adr_dev[dev] = adr;

	adr_set_diagonal(adr->block_curve_old[0], ADR_BLOCKS);
	tiziano_adr_gamma_refresh(TISP_MAIN);
	adr_set_diagonal(adr->result.curve, 1);
	adr_set_diagonal(adr->result.block_curve[0], ADR_BLOCKS);

	if (p->width != adr_state[TISP_MAIN].width || p->height != adr_state[TISP_MAIN].height) {
		p->width = adr_state[TISP_MAIN].width;
		p->height = adr_state[TISP_MAIN].height;
		tiziano_adr_base_pars(adr_state[dev].width, adr_state[dev].height, dev);
	}
	adr_save_blocks(adr);

	func_gauss_local(adr_gauss_local, dev);
	func_adr_reg_write_one(dev);
	func_adr_reg_write_5x5(dev);
	func_adr_reg_write_sometimes(dev);
	func_adr_reg_write_every(dev);

	system_irq_func_set(dev, ADR_IRQ + dev * TISP_SEC_IRQ, tiziano_adr_interrupt_static);
	tisp_event_set_cb(dev, ADR_EVENT, tisp_adr_process_func);
	system_reg_write(ADR_VERSION, ADR_VERSION_DATE);

	pm->get_regsize = tisp_adr_pm_get_regsize;
	pm->suspend = tisp_adr_pm_suspend;
	pm->resume = tisp_adr_pm_resume;

	return 0;
}

int tisp_adr_deinit(int dev)
{
	struct adr_dev *adr = adr_dev[dev];

	if (adr) {
		private_mutex_lock(&adr_state[dev].lock);
		adr_dev[dev] = NULL;
		private_kfree(adr->vaddr);
		private_kfree(adr);
		private_mutex_unlock(&adr_state[dev].lock);
	}
	memset(&tpm_cb[TISP_PM_ADR], 0, sizeof(tpm_cb[TISP_PM_ADR]));

	return 0;
}

/* the state for the next start; the module is not in use */
void adr_remove(void)
{
	int dev;

	for (dev = 0; dev < TISP_PIPE_NUM; dev++) {
		adr_state[dev].width = 0;
		adr_state[dev].height = 0;
		adr_state[dev].wdr = 0;
		adr_state[dev].ev = 0;
	}
	/* a second device's flags stay */
	adr_state[TISP_MAIN].ev_changed = false;
	adr_state[TISP_MAIN].ctc1_changed = false;
}
