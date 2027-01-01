/*
 * T23 auto white balance
 *
 * The hardware splits the frame into up to 15 x 15 zones and sums the red,
 * green and blue of each zone's pixels that are neither too dark nor too
 * bright. JZ_Isp_Awb() weighs the zones by how likely their colour is that
 * of something white, takes the mean R/G and B/G as the white point, and
 * moves the red and blue gains there within some frames.
 *
 * Colour ratios are 256 for 1.0, and have pointpos[0] = 10 fraction bits
 * more in between. The arithmetic is modulo 2^32.
 *
 * Each sensor has its parameters, state and statistics, which exist from
 * tisp_awb_init() to tisp_awb_deinit(). The gains are kept there, and
 * tisp_awb_set_all_reg_cfg() writes them before each of the sensor's pictures.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/gfp.h>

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
#define AWB_DMA_ADDR		0xb03c	/* 4 registers: the buffers */
#define AWB_DMA_NUM		0xb04c	/* the last of them that is used */
#define AWB_DMA_INDEX		0xb050	/* the buffer written last */
#define AWB_LAST_REG		0xb058
#define GB_UPDATE		0x1800
#define GB_GAIN			0x1804	/* 4 registers: red and blue, twice */
#define GB_GAIN_GREEN		(0x400 << 16)
#define GB_GAIN_MAX		0x3fff

#define AWB_IRQ			30
#define AWB_DMA_SIZE		0x1000
#define AWB_DMA_BUFS		4
#define AWB_ZONE_LAYOUT		0xf001f001	/* as in AWB_ZONE_CONFIG: 15 x 15 zones */

#define AWB_HISTORY		15	/* frames */
#define AWB_CT_DEFAULT		5000
#define AWB_MAX_LIGHTS		10	/* that light_src has room for */
#define AWB_LIGHT_LUT_SIZE	514
#define WB_ONE			256

/* parameter: the zones, and the hardware's thresholds */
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

/* mf_para: the way of the gains to their target */
enum {
	MF_MOVING, MF_STEP,
	MF_TARGET,		/* 2: red and blue gain */
	MF_NOW = MF_TARGET + 2,	/* 2 */
	MF_NUM = MF_NOW + 2
};

/* light_src: pairs, and at the end 1 for the "grey world" algorithm */
#define LIGHT_GREY_WORLD	19

/* mode: exposure values, .10: below the first is outdoors, above the second indoors, */
/* above the third very dark */
enum { MODE_EV_OUTDOOR, MODE_EV_INDOOR, MODE_EV_DARK, MODE_NUM };

/* cluster */
enum {
	CL_ENABLE,
	CL_SEARCH_R2,		/* squared radius of a cluster while it is searched, */
	CL_MERGE_R2,		/* below which two are one, */
	CL_ZONE_R2,		/* and within which a zone belongs to it */
	CL_TOLERANCE, CL_PASSES,
	CL_MOVING_EN = 8,	/* use the next one instead of cof[1] */
	CL_MOVING_TH,
	CL_NUM
};

/* the ioctl that waits for the statistics */
extern struct completion awb_algo_comp;

/* ---- tuning parameters ---- */

/* as in struct tisp_tuning, and in the tuning tool's messages */
struct awb_param {
	u32 parameter[AWBP_NUM];
	u32 pixel_cnt_th;
	u32 lowlight_rg_th[2];
	u32 pointpos[2];	/* fraction bits; the least change of a zone that counts */
	u32 cof[2];		/* frames to smooth over; the least change of the gains */
	u32 mf_para[MF_NUM];
	u32 mode[MODE_NUM];
	u32 ct;
	u32 ct_last;
	u32 wb_static[2];
	u32 light_src[LIGHT_GREY_WORLD + 1];
	u32 light_src_num;
	u32 rg_pos[AWB_MAX_NODES];
	u32 bg_pos[AWB_MAX_NODES];
	u32 ct_th_ot_luxhigh[4];
	u32 ct_th_ot_luxlow[4];
	u32 ct_th_in[4];
	u32 ct_para_ot[2];
	u32 ct_para_in[2];
	u32 dis_tw[3];
	u32 rgbg_weight[AWB_ZONES];
	u32 color_temp_mesh[AWB_ZONES];
	u32 wght[AWB_ZONES];
	u32 rgbg_weight_ot[AWB_ZONES];
	u32 ls_w_lut[AWB_LIGHT_LUT_SIZE];
};

/* for "grey world"; not in the tuning file */
static u32 _rgbg_weight_global[AWB_ZONES] = {
	[0 ... AWB_ZONES - AWB_MAX_NODES - 1] = 128
};

/* ---- state ---- */

struct awb_state {
	u32 moa;		/* the user changed something: write the gains again */
	u32 trend_ct;		/* the colour temperature that the trend was last used for */
	u32 frz;		/* the user does not want new gains */
	u32 first;		/* the zones have been set */
	u32 custom_en;		/* an algorithm in user space does the AWB */
	u32 dn_refresh_flag;	/* keep the gains when the parameters are loaded again */
	u32 ct_manual;
	u32 gain_original[2];	/* the white point that the gains were set for */
	u32 first_frame;
	u32 mode_flag;		/* 1: very dark */
	/* the last results */
	u32 rg[AWB_HISTORY];
	u32 bg[AWB_HISTORY];
	u32 cts[AWB_HISTORY];
	u32 gain_reg[2];	/* red and blue, for GB_GAIN */
	/* the ct_th and ct_para in use */
	u32 ct_th_inter[4];
	u32 ct_wgt_inter[2];
};

/* the user's settings */
struct awb_api {
	u32 cluster[CL_NUM];
	u32 trend[7];		/* on, then struct tisp_awb_ct_trend */
};

struct awb_arrays {
	/* the statistics: sums of the colours, pixel counts and sums of the infrared */
	u32 r[AWB_ZONES];
	u32 g[AWB_ZONES];
	u32 b[AWB_ZONES];
	u32 p[AWB_ZONES];
	u32 ir[AWB_ZONES];
	/*
	 * The zones' R/G, and after the last one B/G. Unlike all other tables
	 * these have rows as long as there are columns.
	 */
	u32 zone_rgbg_last[2 * AWB_ZONES];
	u32 zone_rgbg[2 * AWB_ZONES];
	u32 zone_pix_cnt[AWB_ZONES];	/* packed too */
};

struct awb_info {
	struct awb_param *param;
	struct awb_state *state;
	struct awb_api *api;
	struct awb_arrays *array;
	u32 ev;
};

struct awb_state awb_cpt_init = {
	.first_frame = 1,
	.rg = { [0 ... AWB_HISTORY - 1] = 1024 },
	.bg = { [0 ... AWB_HISTORY - 1] = 1024 },
	.cts = { [0 ... AWB_HISTORY - 1] = 5000 },
};
static struct awb_api awb_api_init = {
	.cluster = { 0, 300, 300, 300, 2, 10, 0, 0, 0, 32 },
	.trend = { 1, 1024, 1024, 1024, 1024, 1024, 1024 },
};

/* NULL without a stream */
static struct awb_info *awb_info[TISP_SENSORS];
static struct tisp_stat_buf *awb_buf_info[TISP_SENSORS];

struct awb_ct_param IspAwbCtDetectParam[TISP_SENSORS];
struct awb_fpga_param IspAwbFpgaParam[TISP_SENSORS];

/*
 * Working memory of one calculation, for all sensors: only the event thread
 * uses it.
 * The zones' weights: by the number of pixels, by the colour, and the latter
 * without the outliers.
 */
u32 zone_pix_wgh[AWB_ZONES];
u32 rgbg_wght[AWB_ZONES];
u32 rgbg_d_wght[AWB_ZONES];
u32 rgbg_dis[AWB_ZONES];		/* squared distance to the mean */
u32 Cluster_rgbg_weight[AWB_ZONES];	/* not used */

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

static struct tisp_awb_zone tisp_wb_zone_attr[TISP_SENSORS];

/* stat: the mean colour, and the gains in use */
static struct tisp_wb_attr tisp_wb_attr[TISP_SENSORS];

/* the original did not look if there is any */
static struct awb_info *awb_get(int vi)
{
	return tisp_vi_valid(vi) ? awb_info[vi] : NULL;
}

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
static void awb_write_dark_limits(const struct awb_param *pm)
{
	awb_write_limits(AWB_RG_TH, pm->lowlight_rg_th);
	system_reg_write_awb(1, AWB_BG_TH, 0x3ff << 16 | 1);
}

int tiziano_awb_set_lum_th_freq(u8 vi)
{
	const struct awb_info *info = awb_get(vi);
	const u32 *p;
	u32 mean = 0, dgain = 1024;

	if (!info)
		return -ENODEV;
	p = info->param->parameter;
	tisp_ae_mean_update(vi, &mean, &dgain);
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

int tiziano_awb_set_hardware_param(u8 vi)
{
	const struct awb_info *info = awb_get(vi);
	const struct awb_param *pm;
	struct awb_state *st;
	const u32 *p;

	if (!info)
		return -ENODEV;
	pm = info->param;
	st = info->state;
	p = pm->parameter;

	if (!st->first) {
		st->first = 1;
		system_reg_write(AWB_ZONE_CONFIG, p[AWBP_COLS] << 28 | p[AWBP_VSTART] << 16 |
				 p[AWBP_ROWS] << 12 | p[AWBP_HSTART]);
		awb_write_sizes(AWB_ZONE_H_SIZE, &p[AWBP_H_SIZE]);
		awb_write_sizes(AWB_ZONE_V_SIZE, &p[AWBP_V_SIZE]);
	}
	if (pm->light_src[LIGHT_GREY_WORLD]) {
		/* everything counts */
		system_reg_write_awb(1, AWB_RG_TH, 0xfff << 16 | 1);
		system_reg_write_awb(1, AWB_BG_TH, 0xfff << 16 | 1);
		system_reg_write_awb(1, AWB_LUMA_TH, 0x100);
		system_reg_write_awb(1, AWB_LUMA_TH2, 0xffff0100);
		return 0;
	}
	if (st->mode_flag == 1) {
		awb_write_dark_limits(pm);
	} else if (st->mode_flag == 0) {
		awb_write_limits(AWB_RG_TH, &p[AWBP_RG_LOW]);
		awb_write_limits(AWB_BG_TH, &p[AWBP_BG_LOW]);
	}
	awb_write_limits(AWB_LUMA_TH, &p[AWBP_LUMA_LOW]);
	awb_write_limits(AWB_LUMA_TH2, &p[AWBP_LUMA2_LOW]);
	tiziano_awb_set_lum_th_freq(vi);
	return 0;
}

/* the reverse: 14 register values to struct awb_param's parameter */
void JZ_Isp_Awb_Reg2par(u8 vi, u32 *p, const u32 *regs)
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

/*
 * The two gain registers for gains with 256 for 1.0. The correction for the
 * colour temperature only counts when that changed, or the user something.
 */
void JZ_Isp_Awb_Awbg2reg(u8 vi, const u32 *gain, u32 *regs)
{
	const struct awb_info *info = awb_info[vi];
	const u32 *trend = info->api->trend;
	struct awb_state *st = info->state;
	u32 r = gain[0] * 4, b = gain[1] * 4;

	if (trend[0] == 1) {
		u32 ct = ACCESS_ONCE(info->param->ct), red = 1024, blue = 1024;

		if (awb_abs_diff(ct, st->trend_ct) >= 200 || st->moa == 1) {
			/* pairs for a high, a medium and a low temperature */
			const u32 *t = &trend[ct >= 5000 ? 1 : ct > 3000 ? 3 : 5];

			st->trend_ct = ct;
			red = t[0];
			blue = t[1];
		}
		r += red - 1024;
		b += blue - 1024;
	}
	regs[0] = GB_GAIN_GREEN | min_t(u32, r, GB_GAIN_MAX);
	regs[1] = GB_GAIN_GREEN | min_t(u32, b, GB_GAIN_MAX);
}

/*
 * Keeps the gains mf[MF_NOW], corrected for this sensor's difference to the
 * tuned one, or the user's, for the sensor's next picture.
 */
void Tiziano_awb_set_gain(u8 vi, const u32 *mf, u32 q, const u32 *wb_static)
{
	struct awb_state *st = awb_info[vi]->state;
	u32 half = 1 << (q - 1), gain[2], regs[2];
	int i;

	for (i = 0; i < 2; i++) {
		gain[i] = (fix_point_mult2_32(q, mf[MF_NOW + i] << q, wb_static[i]) + half) >> q;
		tisp_wb_attr[vi].stat[2 + i] = (WB_ONE << 8) / gain[i];
	}
	if (tisp_wb_attr[vi].mode >= 1 && tisp_wb_attr[vi].mode <= 8) {
		gain[0] = tisp_wb_attr[vi].rgain;
		gain[1] = tisp_wb_attr[vi].bgain;
	} else if (tisp_wb_attr[vi].mode == 9) {
		gain[0] = (tisp_wb_attr[vi].rgain + 64) * gain[0] >> 6;
		gain[1] = (tisp_wb_attr[vi].bgain + 64) * gain[1] >> 6;
	}
	JZ_Isp_Awb_Awbg2reg(vi, gain, regs);
	if (!st->frz)
		memcpy(st->gain_reg, regs, sizeof(regs));
	st->moa = 0;
}

/* writes the sensor's values, before each of its pictures */
int tisp_awb_set_all_reg_cfg(u8 vi)
{
	const struct awb_info *info = awb_get(vi);
	int i;

	if (!info)
		return -ENODEV;
	for (i = 0; i < AWB_DMA_BUFS; i++)
		system_reg_write(AWB_DMA_ADDR + i * 4, awb_buf_info[vi]->paddr);
	system_reg_write(AWB_UPDATE, 1);
	for (i = 0; i < 4; i++)
		system_reg_write_awb(2, GB_GAIN + i * 4, info->state->gain_reg[i % 2]);
	return tiziano_awb_set_hardware_param(vi);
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
void JZ_Isp_Get_Awb_Statistics(u8 vi, const u32 *p, u32 layout)
{
	struct awb_arrays *a = awb_info[vi]->array;
	u32 rows = layout >> 12 & 0xf, cols = layout >> 28, x, y;

	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++, p += 4) {
			u32 i = y * AWB_MAX_NODES + x;

			a->r[i] = p[0] & 0x1fffff;
			a->g[i] = (p[1] & 0x3ff) << 11 | p[0] >> 21;
			a->b[i] = p[1] >> 10 & 0x1fffff;
			a->ir[i] = (p[2] & 0xfffff) << 1 | p[1] >> 31;
			a->p[i] = (p[3] & 1) << 12 | p[2] >> 20;
		}
	}
}

int awb_interrupt_static(int vi)
{
	struct tisp_event event = { .id = TISP_EVENT_AWB };
	void *buf;

	if (!awb_get(vi))
		return 1;
	buf = awb_buf_info[vi]->vaddr + system_reg_read(AWB_DMA_INDEX) * AWB_DMA_SIZE;
	private_dma_cache_sync(NULL, buf, AWB_DMA_SIZE, DMA_BIDIRECTIONAL);
	JZ_Isp_Get_Awb_Statistics(vi, buf, AWB_ZONE_LAYOUT);
	tiziano_awb_set_lum_th_freq(vi);
	tisp_event_push(vi, &event);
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
static void awb_update_global(u8 vi, u32 q, u32 n, const u32 *wb_static)
{
	const struct awb_arrays *a = awb_info[vi]->array;
	u32 rg = 0, bg = 0, rg_cnt = 0, bg_cnt = 0, i;

	for (i = 0; i < n; i++) {
		rg += a->zone_rgbg[i];
		bg += a->zone_rgbg[n + i];
		rg_cnt += a->zone_rgbg[i] != 0;
		bg_cnt += a->zone_rgbg[n + i] != 0;
	}
	rg = fix_point_div(q, rg, wb_static[0]) >> q;
	bg = fix_point_div(q, bg, wb_static[1]) >> q;
	tisp_wb_attr[vi].stat[0] = rg_cnt ? rg / rg_cnt : WB_ONE;
	tisp_wb_attr[vi].stat[1] = bg_cnt ? bg / bg_cnt : WB_ONE;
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

void Tiziano_awb_fpga(u8 vi, const struct awb_fpga_param *p, const struct awb_ct_param *ct_param)
{
	struct awb_info *info = awb_info[vi];
	struct awb_param *pm = info->param;
	struct awb_state *st = info->state;
	struct awb_arrays *a = info->array;
	u32 q = p->pointpos[0], cols = p->parameter[AWBP_COLS], rows = p->parameter[AWBP_ROWS];
	u32 n = rows * cols, scale[2], white[2], target[2], diff, frames, x, y, i;
	u32 *mf = p->mf_para, last[MF_NUM], th;
	int none;

	scale[0] = fix_point_mult2_32(q, WB_ONE << q, p->wb_static[0]);
	scale[1] = fix_point_mult2_32(q, WB_ONE << q, p->wb_static[1]);
	for (i = 0; i < n; i++) {
		if (p->g[i]) {
			a->zone_rgbg[i] = fix_point_mult2_32(q, (p->r[i] << q) / p->g[i], scale[0]);
			a->zone_rgbg[n + i] = fix_point_mult2_32(q, (p->b[i] << q) / p->g[i], scale[1]);
			a->zone_pix_cnt[i] = p->cnt[i];
		} else {
			a->zone_rgbg[i] = 0;
			a->zone_rgbg[n + i] = 0;
			a->zone_pix_cnt[i] = 0;
		}
	}
	awb_update_global(vi, q, n, p->wb_static);
	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++) {
			u32 zone = y * AWB_MAX_NODES + x;

			i = y * cols + x;
			tisp_wb_zone_attr[vi].r[zone] = p->cnt[i] ? p->r[i] / p->cnt[i] : 0;
			tisp_wb_zone_attr[vi].g[zone] = p->cnt[i] ? p->g[i] / p->cnt[i] : 0;
			tisp_wb_zone_attr[vi].b[zone] = p->cnt[i] ? p->b[i] / p->cnt[i] : 0;
		}
	}
	for (i = 0; i < n; i++) {
		if (p->cnt[i] <= p->pixel_cnt_th) {
			a->zone_rgbg[i] = 0;
			a->zone_rgbg[n + i] = 0;
			a->zone_pix_cnt[i] = 0;
		}
	}

	/* nothing to do if the picture stays the same */
	if (!st->first_frame) {
		diff = 0;
		for (i = 0; i < 2 * n; i++)
			diff += awb_abs_diff(a->zone_rgbg_last[i], a->zone_rgbg[i]);
		if ((diff >> q) / n < p->pointpos[1] && tisp_wb_attr[vi].mode == 0 && !st->moa)
			return;
	}
	memcpy(a->zone_rgbg_last, a->zone_rgbg, 2 * n * sizeof(u32));

	none = Tiziano_Awb_Ct_Detect(a->zone_rgbg, a->zone_pix_cnt, ct_param, white);
	if (st->first_frame) {
		for (i = 0; i < AWB_HISTORY; i++) {
			st->rg[i] = white[0];
			st->bg[i] = white[1];
			st->cts[i] = pm->ct;
		}
		st->first_frame = 0;
		frames = 1;
	} else {
		frames = clamp_t(u32, p->cof[0], 1, AWB_HISTORY);
		white[0] = awb_smooth(st->rg, frames, white[0]);
		white[1] = awb_smooth(st->bg, frames, white[1]);
		pm->ct = awb_smooth(st->cts, frames, pm->ct);
		if (white[0] == st->gain_original[0] && white[1] == st->gain_original[1] &&
		    tisp_wb_attr[vi].mode == 0 && !st->moa &&
		    mf[MF_TARGET] == mf[MF_NOW] && mf[MF_TARGET + 1] == mf[MF_NOW + 1])
			return;
	}
	st->gain_original[0] = white[0];
	st->gain_original[1] = white[1];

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
	Tiziano_awb_set_gain(vi, mf, q, p->wb_static);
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
static void awb_set_ct_range(const struct awb_param *pm, struct awb_state *st, u32 ev)
{
	const u32 outdoor = pm->mode[MODE_EV_OUTDOOR], indoor = pm->mode[MODE_EV_INDOOR];
	const u32 step = (int)(indoor - outdoor) / 3;
	const u16 ot_on = pm->ct_para_ot[0], in_on = pm->ct_para_in[0];
	const u32 ot_wgt = pm->ct_para_ot[1], in_wgt = pm->ct_para_in[1];
	u32 *th = st->ct_th_inter, *wgt = st->ct_wgt_inter;

	if (ot_on == 1) {
		if (ev < outdoor) {
			memcpy(th, pm->ct_th_ot_luxhigh, sizeof(st->ct_th_inter));
		} else if (ev < outdoor + step) {
			awb_mix_range(th, pm->ct_th_ot_luxhigh, pm->ct_th_ot_luxlow, ev - outdoor, step);
		} else if (ev < indoor) {
			memcpy(th, pm->ct_th_ot_luxlow, sizeof(st->ct_th_inter));
		} else if (ev < indoor + step) {
			awb_mix_range(th, pm->ct_th_ot_luxlow, pm->ct_th_in, ev - indoor, step);
			wgt[1] = awb_mix(ot_wgt, in_wgt, ev - indoor, step);
		} else {
			memcpy(th, pm->ct_th_in, sizeof(st->ct_th_inter));
		}
		if (in_on)
			return;
		if (ev >= indoor + step) {
			wgt[0] = 0;
			wgt[1] = WB_ONE;
			memcpy(th, pm->ct_th_ot_luxlow, sizeof(st->ct_th_inter));
		} else if (ev >= indoor) {
			wgt[0] = ot_on;
			wgt[1] = awb_mix(ot_wgt, WB_ONE, ev - indoor, step);
			memcpy(th, pm->ct_th_ot_luxlow, sizeof(st->ct_th_inter));
		}
	} else if (ot_on == 0) {
		memcpy(th, pm->ct_th_in, sizeof(st->ct_th_inter));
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
int JZ_Isp_Awb(u8 vi)
{
	struct awb_info *info = awb_get(vi);
	struct awb_param *pm;
	struct awb_state *st;
	struct awb_arrays *a;
	struct awb_ct_param *c;
	struct awb_fpga_param *f;
	struct tisp_event event = { .id = TISP_EVENT_CT };
	const u32 *para;
	int dark;
	u32 ev;

	/* the event may be older than the end of the stream */
	if (!info)
		return -ENODEV;
	pm = info->param;
	st = info->state;
	a = info->array;
	c = &IspAwbCtDetectParam[vi];
	f = &IspAwbFpgaParam[vi];
	ev = info->ev;

	pm->ct_last = pm->ct;
	if (ev >= pm->mode[MODE_EV_INDOOR] << 10 && ev >= pm->mode[MODE_EV_OUTDOOR] << 10) {
		c->light_num = pm->light_src_num;
		c->weight = pm->rgbg_weight;
		para = pm->ct_para_in;
	} else {
		c->light_num = 0;
		c->weight = pm->rgbg_weight_ot;
		para = pm->ct_para_ot;
	}
	c->ct_th = st->ct_th_inter;
	c->ct_para = st->ct_wgt_inter;
	st->ct_wgt_inter[0] = para[0] & 0xffff;
	st->ct_wgt_inter[1] = para[1];
	awb_set_ct_range(pm, st, ev >> 10);
	if (pm->light_src[LIGHT_GREY_WORLD] == 1)
		c->weight = _rgbg_weight_global;
	c->light_src = pm->light_src;
	c->cols = pm->parameter[AWBP_COLS];
	c->rows = pm->parameter[AWBP_ROWS];
	c->rg_pos = pm->rg_pos;
	c->bg_pos = pm->bg_pos;
	c->ct_mesh = pm->color_temp_mesh;
	c->zone_weight = pm->wght;
	c->dis_tw = pm->dis_tw;
	c->ct = &pm->ct;
	c->light_lut = pm->ls_w_lut;
	c->pointpos = pm->pointpos;
	c->cluster = info->api->cluster;

	f->r = a->r;
	f->g = a->g;
	f->b = a->b;
	f->cnt = a->p;
	f->cof = pm->cof;
	f->mf_para = pm->mf_para;
	f->parameter = pm->parameter;
	f->pixel_cnt_th = pm->pixel_cnt_th;
	f->wb_static = pm->wb_static;
	f->pointpos = pm->pointpos;
	f->cluster = info->api->cluster;
	Tiziano_awb_fpga(vi, f, c);

	if (st->custom_en == 1)
		private_complete(&awb_algo_comp);

	/* with manual gains the colour temperature is the user's or the last automatic one */
	if (tisp_wb_attr[vi].mode == 0)
		st->ct_manual = pm->ct;
	else if (tisp_wb_attr[vi].mode == 1 && st->ct_manual)
		pm->ct = st->ct_manual;

	if (pm->light_src[LIGHT_GREY_WORLD] == 0) {
		dark = ev > pm->mode[MODE_EV_DARK] << 10;
		if (dark && st->mode_flag == 0) {
			st->mode_flag = 1;
			if (!st->frz)
				awb_write_dark_limits(pm);
		} else if (!dark && st->mode_flag == 1) {
			st->mode_flag = 0;
			if (!st->frz) {
				awb_write_limits(AWB_RG_TH, &pm->parameter[AWBP_RG_LOW]);
				awb_write_limits(AWB_BG_TH, &pm->parameter[AWBP_BG_LOW]);
			}
		}
	}
	event.arg[0] = pm->ct;
	tisp_event_push(vi, &event);
	return 0;
}

int tisp_awb_ev_update(u8 vi, u64 ev)
{
	struct awb_info *info = awb_get(vi);

	if (!info)
		return -ENODEV;
	info->ev = ev;
	return 0;
}

/* ---- set-up ---- */

int tiziano_awb_params_refresh(u8 vi)
{
	struct awb_info *info = awb_get(vi);
	u32 mf[MF_NUM], ct, ct_last;
	struct awb_param *pm;

	BUILD_BUG_ON(sizeof(*pm) != offsetof(struct tisp_tuning, awb_ls_w_lut) +
		     sizeof(((struct tisp_tuning *)0)->awb_ls_w_lut) -
		     offsetof(struct tisp_tuning, awb_awb_parameter));
	if (!info)
		return -ENODEV;
	pm = info->param;
	/* AWB goes on from its last state when only the day/night set changes */
	memcpy(mf, pm->mf_para, sizeof(mf));
	ct = pm->ct;
	ct_last = pm->ct_last;
	memcpy(pm, tparamsP[vi]->awb_awb_parameter, sizeof(*pm));
	if (info->state->dn_refresh_flag) {
		memcpy(pm->mf_para, mf, sizeof(mf));
		pm->ct = ct;
		pm->ct_last = ct_last;
	}
	info->state->dn_refresh_flag = 0;
	return 0;
}

int tiziano_awb_dn_params_refresh(u8 vi)
{
	struct awb_info *info = awb_get(vi);

	if (!info)
		return -ENODEV;
	info->state->first_frame = 1;
	info->state->dn_refresh_flag = 1;
	tiziano_awb_params_refresh(vi);
	tiziano_awb_set_hardware_param(vi);
	return 0;
}

static int awb_alloc_dma(u8 vi, u32 count)
{
	struct tisp_stat_buf *buf = private_kmalloc(sizeof(*buf), GFP_KERNEL);

	if (!buf)
		return -ENOMEM;
	buf->vaddr = private_kmalloc(count * AWB_DMA_SIZE, GFP_KERNEL);
	if (!buf->vaddr) {
		private_kfree(buf);
		return -ENOMEM;
	}
	buf->count = count;
	buf->paddr = virt_to_phys(buf->vaddr);
	awb_buf_info[vi] = buf;
	return 0;
}

/* for a sensor that has the ISP for itself: four buffers in turn */
int tisp_awb_malloc_cfg(u8 vi)
{
	int i, ret = awb_alloc_dma(vi, AWB_DMA_BUFS);

	if (ret)
		return ret;
	for (i = 0; i < AWB_DMA_BUFS; i++)
		system_reg_write(AWB_DMA_ADDR + i * 4, awb_buf_info[vi]->paddr + i * AWB_DMA_SIZE);
	system_reg_write(AWB_DMA_NUM, AWB_DMA_BUFS - 1);
	return 0;
}

/* each of several sensors has one buffer */
int tisp_awb_multi_sensor_malloc_cfg(u8 vi)
{
	int i, ret = awb_alloc_dma(vi, 1);

	if (ret)
		return ret;
	for (i = 0; i < AWB_DMA_BUFS; i++)
		system_reg_write(AWB_DMA_ADDR + i * 4, awb_buf_info[vi]->paddr);
	system_reg_write(AWB_DMA_NUM, 0);
	return 0;
}

static void *awb_alloc(size_t size, const void *init)
{
	void *p = private_kmalloc(size, GFP_KERNEL);

	if (p && init)
		memcpy(p, init, size);
	else if (p)
		memset(p, 0, size);
	return p;
}

static void awb_free_info(struct awb_info *info)
{
	private_kfree(info->param);
	private_kfree(info->state);
	private_kfree(info->api);
	private_kfree(info->array);
	private_kfree(info);
}

static void awb_free_dma(u8 vi)
{
	struct tisp_stat_buf *buf = awb_buf_info[vi];

	awb_buf_info[vi] = NULL;
	if (buf) {
		private_kfree(buf->vaddr);
		private_kfree(buf);
	}
}

static struct awb_info *awb_alloc_info(void)
{
	struct awb_info *info = awb_alloc(sizeof(*info), NULL);

	if (!info)
		return NULL;
	info->ev = 400 << 10;
	info->state = awb_alloc(sizeof(*info->state), &awb_cpt_init);
	info->api = awb_alloc(sizeof(*info->api), &awb_api_init);
	info->array = awb_alloc(sizeof(*info->array), NULL);
	info->param = awb_alloc(sizeof(*info->param), NULL);
	if (info->state && info->api && info->array && info->param)
		return info;
	awb_free_info(info);
	return NULL;
}

int tisp_awb_init(u8 vi, u32 height, u32 width, u8 single)
{
	struct awb_info *info;
	struct awb_param *pm;
	u32 *p, i;
	int ret;

	ret = single == 1 ? tisp_awb_malloc_cfg(vi) : tisp_awb_multi_sensor_malloc_cfg(vi);
	if (ret)
		goto err;
	memset(&tisp_wb_attr[vi], 0, sizeof(tisp_wb_attr[vi]));
	memset(&tisp_wb_zone_attr[vi], 0, sizeof(tisp_wb_zone_attr[vi]));
	info = awb_alloc_info();
	if (!info) {
		awb_free_dma(vi);
		ret = -ENOMEM;
		goto err;
	}
	awb_info[vi] = info;
	pm = info->param;
	p = pm->parameter;
	tiziano_awb_params_refresh(vi);
	/* the zones fill the image, which is counted in 2 x 2 pixels */
	for (i = 0; i < min_t(u32, p[AWBP_COLS], AWB_MAX_NODES); i++)
		p[AWBP_H_SIZE + i] = (width >> 1) / p[AWBP_COLS];
	for (i = 0; i < min_t(u32, p[AWBP_ROWS], AWB_MAX_NODES); i++)
		p[AWBP_V_SIZE + i] = (height >> 1) / p[AWBP_ROWS];
	if (!info->state->frz) {
		tiziano_awb_set_hardware_param(vi);
		Tiziano_awb_set_gain(vi, pm->mf_para, pm->pointpos[0], pm->wb_static);
	}
	tisp_event_set_cb(vi, TISP_EVENT_AWB, JZ_Isp_Awb);
	system_irq_func_set(vi, AWB_IRQ, awb_interrupt_static);
	return 0;

err:
	/* the original went on without the memory */
	isp_printf(ISP_ERROR_LEVEL, "%s:%d Kmalloc error!!!\n", __func__, __LINE__);
	return ret;
}

/* the interrupt and the event thread must not run for this sensor any more */
int tisp_awb_deinit(u8 vi)
{
	struct awb_info *info = awb_get(vi);

	if (info) {
		awb_info[vi] = NULL;
		awb_free_info(info);
		awb_free_dma(vi);
	}
	return 0;
}

int tisp_awb_param_array_get(u8 vi, void *buf, int *size)
{
	const struct awb_info *info = awb_get(vi);

	*size = 0;
	if (!info)
		return -ENODEV;
	memcpy(buf, info->param, sizeof(*info->param));
	*size = sizeof(*info->param);
	return 0;
}

int tisp_awb_param_array_set(u8 vi, void *buf)
{
	const struct awb_info *info = awb_get(vi);

	if (!info)
		return -ENODEV;
	memcpy(info->param, buf, sizeof(*info->param));
	return 0;
}

/* ---- the user's settings ---- */

int tisp_g_wb_mode(int vi, struct tisp_wb_attr *attr)
{
	const struct tisp_wb_attr *now;

	if (!tisp_vi_valid(vi))
		return -EINVAL;
	now = &tisp_wb_attr[vi];
	memcpy(attr, now, sizeof(*attr));
	/* there are no gains yet before the first stream; the original divided by 0 */
	if (now->mode == 0 && now->stat[2] && now->stat[3]) {
		attr->rgain = (WB_ONE << 8) / now->stat[2];
		attr->bgain = (WB_ONE << 8) / now->stat[3];
	}
	return 0;
}

void tisp_awb_set_frz(int vi, u32 freeze)
{
	struct awb_info *info = awb_get(vi);

	if (info)
		info->state->frz = freeze & 0xff;
}

void tisp_awb_get_frz(int vi, u8 *freeze)
{
	const struct awb_info *info = awb_get(vi);

	*freeze = info ? info->state->frz : 0;
}

/* mode 0: automatic, 1: these gains, 2-8: for a kind of light, 9: automatic and corrected by these */
int tisp_s_wb_mode(int vi, struct tisp_wb_attr attr)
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
	struct awb_info *info = awb_get(vi);
	struct tisp_wb_attr *now;

	if (!info)
		return -ENODEV;
	now = &tisp_wb_attr[vi];
	if (attr.mode > 9) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d::Can not support this mode!!!\n", __func__, __LINE__);
	} else {
		now->mode = attr.mode;
		if (attr.mode == 1 || attr.mode == 9) {
			now->rgain = attr.rgain;
			now->bgain = attr.bgain;
		} else if (attr.mode != 0) {
			now->rgain = light[attr.mode][0];
			now->bgain = light[attr.mode][1];
		}
	}
	info->state->moa = 1;
	return 0;
}

/* 1: "grey world", 0 and 2: with all of the weights */
int tiziano_s_wb_algo(int vi, u32 mode)
{
	struct awb_info *info = awb_get(vi);

	if (!info)
		return -ENODEV;
	if (mode > 2) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d::Can not support this awb algo mode!!!\n", __func__, __LINE__);
		return -1;
	}
	info->param->light_src[LIGHT_GREY_WORLD] = mode == 1;
	tiziano_awb_set_hardware_param(vi);
	return 0;
}

void tisp_awb_get_ct(int vi, u32 *ct)
{
	const struct awb_info *info = awb_get(vi);

	*ct = info ? info->param->ct : AWB_CT_DEFAULT;
}

void tisp_awb_set_ct(int vi, const u32 *ct)
{
	struct awb_info *info = awb_get(vi);

	if (info)
		info->state->ct_manual = *ct;
}

/* the gains to start with, also after the parameters are loaded again */
void tiziano_s_awb_start(int vi, u32 rgain, u32 bgain)
{
	struct awb_info *info = awb_get(vi);
	struct awb_param *pm;
	u32 *mf;

	if (!info)
		return;
	pm = info->param;
	mf = pm->mf_para;
	mf[MF_TARGET] = rgain;
	mf[MF_TARGET + 1] = bgain;
	mf[MF_NOW] = rgain;
	mf[MF_NOW + 1] = bgain;
	if (tparamsP[vi])
		memcpy(&tparamsP[vi]->awb_mf_para[MF_TARGET], &mf[MF_TARGET], 4 * sizeof(u32));
	Tiziano_awb_set_gain(vi, mf, pm->pointpos[0], pm->wb_static);
}

int tiziano_g_awb_start(int vi, u32 *gain)
{
	const struct awb_info *info = awb_get(vi);

	gain[0] = info ? info->param->mf_para[MF_TARGET] : WB_ONE;
	gain[1] = info ? info->param->mf_para[MF_TARGET + 1] : WB_ONE;
	return gain[1];
}

int tisp_awb_get_zone(int vi, struct tisp_awb_zone *zone)
{
	if (!tisp_vi_valid(vi))
		return -EINVAL;
	memcpy(zone, &tisp_wb_zone_attr[vi], sizeof(*zone));
	return 0;
}

int tisp_awb_set_cluster_awb_params(int vi, struct tisp_awb_cluster cluster)
{
	struct awb_info *info = awb_get(vi);
	u32 *c;

	if (!info)
		return -ENODEV;
	c = info->api->cluster;
	c[CL_ENABLE] = cluster.enable;
	memcpy(&c[CL_ENABLE + 1], cluster.param, sizeof(cluster.param));
	c[CL_MOVING_EN] = cluster.moving_en;
	c[CL_MOVING_TH] = cluster.moving_th;
	return 0;
}

int tisp_awb_get_cluster_awb_params(int vi, struct tisp_awb_cluster *cluster)
{
	const struct awb_info *info = awb_get(vi);
	const u32 *c = info ? info->api->cluster : awb_api_init.cluster;

	cluster->enable = c[CL_ENABLE];
	memcpy(cluster->param, &c[CL_ENABLE + 1], sizeof(cluster->param));
	cluster->moving_en = c[CL_MOVING_EN];
	cluster->moving_th = c[CL_MOVING_TH];
	return 0;
}

int tisp_awb_set_ct_trend(int vi, struct tisp_awb_ct_trend trend)
{
	struct awb_info *info = awb_get(vi);

	if (!info)
		return -ENODEV;
	memcpy(&info->api->trend[1], trend.trend, sizeof(trend.trend));
	info->state->moa = 1;
	return 0;
}

int tisp_awb_get_ct_trend(int vi, struct tisp_awb_ct_trend *trend)
{
	const struct awb_info *info = awb_get(vi);

	memcpy(trend->trend, info ? &info->api->trend[1] : &awb_api_init.trend[1], sizeof(trend->trend));
	return 0;
}

/* ---- AWB in user space, for the first sensor ---- */

void tisp_awb_algo_init(u32 en)
{
	struct awb_info *info = awb_get(0);

	if (info)
		info->state->custom_en = en;
}

void tisp_awb_algo_handle(const struct tisp_awb_algo_attr *a)
{
	struct tisp_wb_attr attr = { .mode = 1, .rgain = a->rgain, .bgain = a->bgain };

	if (a->change == 1)
		tisp_s_wb_attr(0, attr);
}
