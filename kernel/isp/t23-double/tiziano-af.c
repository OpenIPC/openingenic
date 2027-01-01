/*
 * T23 autofocus statistics: the hardware sums the output of two horizontal
 * (IIR) and two vertical (FIR) high pass filters over up to 15 x 15 zones;
 * from this a focus value is made. There is no lens control here.
 *
 * Each of the two sensors has its parameters, statistics and results. But the
 * registers of the zones and filters are only written when parameters change,
 * not before each picture: both sensors' pictures go through the last ones.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include "tiziano-3a.h"
#include "tiziano-af.h"

#define AF_ENABLE		0xb800	/* 1: take the new values */
#define AF_ZONE_CONFIG		0xb804
#define AF_ZONE_H_SIZE		0xb808	/* 4 registers */
#define AF_ZONE_V_SIZE		0xb818	/* 4 registers */
#define AF_CONTROL		0xb828
#define AF_SWITCHES		0xb82c
#define AF_FIR0_V		0xb830	/* 3 registers */
#define AF_FIR1_V		0xb83c	/* 3 registers */
#define AF_IIR0_H		0xb848	/* 4 registers */
#define AF_IIR1_H		0xb858	/* 4 registers */
#define AF_LDG			0xb868	/* 2 registers per filter */
#define AF_CORING		0xb888	/* 2 registers per filter */
#define AF_LAST_REG		0xb8a4
#define AF_DMA_ADDR		0xb8a8	/* 4 registers */
#define AF_DMA_CONTROL		0xb8b8
#define AF_DMA_INDEX		0xb8bc	/* the buffer written last */

#define AF_IRQ			31
#define AF_DMA_SIZE		0x1000
#define AF_DMA_BUFS		4
#define AF_MAX_NODES		15
#define AF_ZONES		(AF_MAX_NODES * AF_MAX_NODES)

/* stAFParam_Zone */
enum {
	ZONE_HSTART, ZONE_ROWS, ZONE_VSTART, ZONE_COLS,
	ZONE_H_SIZE,
	ZONE_V_SIZE = ZONE_H_SIZE + AF_MAX_NODES,
	ZONE_RESERVED = ZONE_V_SIZE + AF_MAX_NODES,	/* was the lowest bits of AF_CONTROL with one sensor */
	ZONE_CTRL_HIGH,
	ZONE_NUM
};

/* stAFParam_ThresEnable: four enable bits, a threshold, and eight 4 bit fields */
enum { TH_EN0, TH_EN1, TH_EN2, TH_EN3, TH_HILIGHT, TH_SW, TH_NUM = TH_SW + 8 };

/* a filter's "ldg" values, 8 bits each */
enum { LDG_NUM = 8 };

/* AFParam_Tile: the weights in the focus value, and their number of fraction bits */
enum { TILT_ALPHA_IIR0, TILT_ALPHA_IIR1, TILT_DELTA, TILT_THETA, TILT_POINT, TILT_NUM };

/* AFParam_Fv */
enum { FV_FIRST, FV_SECOND, FV_ALL, FV_NUM };

static u32 stAFParam_Zone[TISP_SENSORS][ZONE_NUM] = {
	[0 ... TISP_SENSORS - 1] = {
		3, 15, 1, 15, 240, 240, 240, 240, 240, 240, 240, 224, 240, 240, 240, 240, 240,
		240, 240, 134, 134, 134, 134, 134, 134, 134, 131, 134, 134, 134, 134, 134, 134,
		134, 1, 0,
	},
};
static u32 stAFParam_ThresEnable[TISP_SENSORS][TH_NUM] = {
	[0 ... TISP_SENSORS - 1] = { 1, 1, 1, 1, 200, 0, 0, 0, 0, 0, 0, 0, 0 },
};
static u32 stAFParam_FIR0_V[TISP_SENSORS][5] = {
	[0 ... TISP_SENSORS - 1] = { 2026, 128, 300, 128, 2026 },
};
static u32 stAFParam_FIR0_Ldg[TISP_SENSORS][LDG_NUM] = {
	[0 ... TISP_SENSORS - 1] = { 0, 8, 0, 255, 235, 255, 176, 35 },
};
static u32 stAFParam_FIR0_Coring[TISP_SENSORS][4] = {
	[0 ... TISP_SENSORS - 1] = { 255, 510, 16, 255 },
};
static u32 stAFParam_FIR1_V[TISP_SENSORS][5] = {
	[0 ... TISP_SENSORS - 1] = { 2027, 1930, 317, 1930, 2027 },
};
static u32 stAFParam_FIR1_Ldg[TISP_SENSORS][LDG_NUM] = {
	[0 ... TISP_SENSORS - 1] = { 0, 36, 0, 255, 220, 240, 160, 35 },
};
static u32 stAFParam_FIR1_Coring[TISP_SENSORS][4] = {
	[0 ... TISP_SENSORS - 1] = { 255, 510, 16, 255 },
};
static u32 stAFParam_IIR0_H[TISP_SENSORS][10] = {
	[0 ... TISP_SENSORS - 1] = { 38, 256, 512, 256, 214, 1939, 256, 256, 83, 86 },
};
static u32 stAFParam_IIR0_Ldg[TISP_SENSORS][LDG_NUM] = {
	[0 ... TISP_SENSORS - 1] = { 0, 30, 0, 255, 230, 245, 240, 15 },
};
static u32 stAFParam_IIR0_Coring[TISP_SENSORS][4] = {
	[0 ... TISP_SENSORS - 1] = { 255, 510, 16, 255 },
};
static u32 stAFParam_IIR1_H[TISP_SENSORS][10] = {
	[0 ... TISP_SENSORS - 1] = { 238, 256, 1536, 256, 474, 1826, 256, 1792, 222, 239 },
};
static u32 stAFParam_IIR1_Ldg[TISP_SENSORS][LDG_NUM] = {
	[0 ... TISP_SENSORS - 1] = { 0, 25, 0, 255, 220, 250, 128, 15 },
};
static u32 stAFParam_IIR1_Coring[TISP_SENSORS][4] = {
	[0 ... TISP_SENSORS - 1] = { 255, 510, 16, 255 },
};
static u32 AFParam_PointPos[TISP_SENSORS][2] = {
	[0 ... TISP_SENSORS - 1] = { 10, 0 },
};
static u32 AFParam_Tile[TISP_SENSORS][TILT_NUM] = {
	[0 ... TISP_SENSORS - 1] = { 19, 58, 42, 22, 6 },
};
static u32 AFParam_FvWmean[TISP_SENSORS][15] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... 14] = 512 },
};	/* the last frames' focus values */
static u32 AFParam_Fv[TISP_SENSORS][FV_NUM];
static u32 AFWeight_Param[TISP_SENSORS][AF_ZONES] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... AF_ZONES - 1] = 2 },
};

static const struct tisp_param af_params[] = {
	TISP_PARAM_VI(stAFParam_Zone),
	TISP_PARAM_VI(stAFParam_ThresEnable),
	TISP_PARAM_VI(stAFParam_FIR0_V),
	TISP_PARAM_VI(stAFParam_FIR0_Ldg),
	TISP_PARAM_VI(stAFParam_FIR0_Coring),
	TISP_PARAM_VI(stAFParam_FIR1_V),
	TISP_PARAM_VI(stAFParam_FIR1_Ldg),
	TISP_PARAM_VI(stAFParam_FIR1_Coring),
	TISP_PARAM_VI(stAFParam_IIR0_H),
	TISP_PARAM_VI(stAFParam_IIR0_Ldg),
	TISP_PARAM_VI(stAFParam_IIR0_Coring),
	TISP_PARAM_VI(stAFParam_IIR1_H),
	TISP_PARAM_VI(stAFParam_IIR1_Ldg),
	TISP_PARAM_VI(stAFParam_IIR1_Coring),
	TISP_PARAM_VI(AFParam_PointPos),
	TISP_PARAM_VI(AFParam_Tile),
	TISP_PARAM_VI(AFParam_FvWmean),
	TISP_PARAM_VI(AFParam_Fv),
	TISP_PARAM_VI(AFWeight_Param),
};

/* the last frame's statistics, by zone */
u32 af_array_fird0[TISP_SENSORS][AF_ZONES];
u32 af_array_fird1[TISP_SENSORS][AF_ZONES];
u32 af_array_iird0[TISP_SENSORS][AF_ZONES];
u32 af_array_iird1[TISP_SENSORS][AF_ZONES];
u32 af_array_y_sum[TISP_SENSORS][AF_ZONES];
u32 af_array_high_luma_cnt[TISP_SENSORS][AF_ZONES];
u8 frame_num;			/* the frame that they belong to; the last one of either sensor */
u32 FvWmean_num;		/* nobody uses it */

struct af_static_param IspAfStaticParam[TISP_SENSORS];

static u32 AFParam_Fv_Alt[TISP_SENSORS];
static u32 fv_value[TISP_SENSORS][AF_ZONES];
static u32 fv_value_last[TISP_SENSORS][AF_ZONES];	/* of a complete frame, for the user */
static DEFINE_SPINLOCK(slock_af_hist);

static u8 AF_Enable[TISP_SENSORS];
static u32 af_first;		/* the zones' registers are written, for the sensor that was last */
static u8 af_set_trig;		/* the user has set af_attr; a bit per sensor, the original had one for both */
static struct tisp_af_attr af_attr[TISP_SENSORS];

static struct tisp_stat_buf *af_buf_info[TISP_SENSORS];	/* NULL while the sensor is stopped */

static int af_alloc_buf(int vi, int count, u32 control)
{
	struct tisp_stat_buf *b = private_kmalloc(sizeof(*b), GFP_KERNEL);
	void *buf = private_kmalloc(count * AF_DMA_SIZE, GFP_KERNEL);
	int i;

	if (!b || !buf) {	/* the original only said so */
		isp_printf(ISP_ERROR_LEVEL, "%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		private_kfree(b);
		private_kfree(buf);
		return -ENOMEM;
	}
	b->count = count;
	b->vaddr = buf;
	b->paddr = virt_to_phys(buf);
	for (i = 0; i < AF_DMA_BUFS; i++)
		system_reg_write(AF_DMA_ADDR + i * 4, b->paddr + i % count * AF_DMA_SIZE);
	system_reg_write(AF_DMA_CONTROL, control);
	af_buf_info[vi] = b;
	return 0;
}

/* one sensor: the hardware takes the buffers in turn */
int tisp_af_malloc_cfg(int vi)
{
	return af_alloc_buf(vi, AF_DMA_BUFS, 0x10103);
}

/* more: each has one buffer, which it gets before its picture */
int tisp_af_multi_sensor_malloc_cfg(int vi)
{
	return af_alloc_buf(vi, 1, 0x100dc);
}

/* before each picture of the sensor; from the interrupt */
void tisp_af_all_reg_cfg(u8 vi)
{
	int i;

	if (!tisp_vi_valid(vi) || !af_buf_info[vi])	/* stopped: was not checked */
		return;
	for (i = 0; i < AF_DMA_BUFS; i++)
		system_reg_write(AF_DMA_ADDR + i * 4, af_buf_info[vi]->paddr);
	system_reg_write(AF_ENABLE, 1);
}

/*
 * Unpacks the hardware's 16 bytes per zone. The top bits of the first four
 * zones make the frame's number.
 */
void tisp_af_get_statistics(u8 vi, const u32 *p, int rows, int cols)
{
	const u32 *z = p;
	int x, y;

	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++, z += 4) {
			int i = y * AF_MAX_NODES + x;

			af_array_fird0[vi][i] = z[0] & 0x3fffff;
			af_array_fird1[vi][i] = (z[1] & 0xfff) << 10 | z[0] >> 22;
			af_array_iird0[vi][i] = (z[2] & 3) << 20 | z[1] >> 12;
			af_array_iird1[vi][i] = z[2] >> 2 & 0x3fffff;
			af_array_y_sum[vi][i] = (z[3] & 0x7fff) << 8 | z[2] >> 24;
			/* a 15 bit count; the firmware loses its lowest bit */
			af_array_high_luma_cnt[vi][i] = (z[3] & 0x3fff0000) >> 15;
		}
	}
	frame_num = p[15] >> 30 << 6 | p[11] >> 30 << 4 | p[7] >> 30 << 2 | p[3] >> 30;
}

/* a * wa + b * wb */
static u32 af_mix(int q, u32 a, u32 wa, u32 b, u32 wb)
{
	return fix_point_mult2_32(q, a << q, wa) + fix_point_mult2_32(q, b << q, wb);
}

void Tiziano_af_fpga(u8 vi)
{
	const struct af_static_param *p = &IspAfStaticParam[vi];
	int rows = p->zone[ZONE_ROWS], cols = p->zone[ZONE_COLS], q = p->tilt[TILT_POINT];
	const u32 *t = p->tilt;
	u32 one = 1 << q, sum_w = 0, sum0 = 0, sum1 = 0, mean0, mean1, fv, zones;
	unsigned long flags;
	int x, y, i;

	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++) {
			u32 d0, d1, w;

			i = y * AF_MAX_NODES + x;
			w = p->weight[i];
			d0 = af_mix(q, p->iird0[i], t[TILT_ALPHA_IIR0], p->fird0[i], one - t[TILT_ALPHA_IIR0]);
			d1 = af_mix(q, p->iird1[i], t[TILT_ALPHA_IIR1], p->fird1[i], one - t[TILT_ALPHA_IIR1]);
			/* d0 and d1 are shifted a second time here; large ones overflow */
			fv_value[vi][i] = af_mix(q, d0, t[TILT_DELTA], d1, t[TILT_THETA]) >> q;
			sum0 += (d0 >> q) * w;
			sum1 += (d1 >> q) * w;
			sum_w += w;
		}
	}

	private_spin_lock_irqsave(&slock_af_hist, flags);
	memcpy(fv_value_last[vi], fv_value[vi], sizeof(fv_value[vi]));
	private_spin_unlock_irqrestore(&slock_af_hist, flags);

	mean0 = sum0 / sum_w;
	mean1 = sum1 / sum_w;
	fv = af_mix(q, mean0, t[TILT_DELTA], mean1, t[TILT_THETA]) >> q;
	AFParam_Fv_Alt[vi] = af_mix(q, sum0 >> 3, t[TILT_DELTA], sum1 >> 3, t[TILT_THETA]) >> q;

	for (i = 0; i < 14; i++)
		p->fv_wmean[i] = p->fv_wmean[i + 1];
	p->fv_wmean[14] = fv;

	zones = rows * cols;
	p->fv[FV_FIRST] = mean0 * zones;
	p->fv[FV_SECOND] = mean1 * zones;
	p->fv[FV_ALL] = fv * zones;
}

int tisp_af_process_impl(u8 vi)
{
	struct af_static_param *p = &IspAfStaticParam[vi];

	p->zone = stAFParam_Zone[vi];
	p->fird0 = af_array_fird0[vi];
	p->fird1 = af_array_fird1[vi];
	p->iird0 = af_array_iird0[vi];
	p->iird1 = af_array_iird1[vi];
	p->y_sum = af_array_y_sum[vi];
	p->high_luma_cnt = af_array_high_luma_cnt[vi];
	p->weight = AFWeight_Param[vi];
	p->fv = AFParam_Fv[vi];
	p->fv_wmean = AFParam_FvWmean[vi];
	p->tilt = AFParam_Tile[vi];
	p->pointpos = AFParam_PointPos[vi];
	Tiziano_af_fpga(vi);
	return 0;
}

/* the hardware has written a frame's statistics */
int af_interrupt_static(u8 vi)
{
	u32 index = system_reg_read(AF_DMA_INDEX);
	const struct tisp_stat_buf *b;
	void *buf;

	if (!tisp_vi_valid(vi) || !af_buf_info[vi])
		return 1;
	b = af_buf_info[vi];
	/* the index can be that of a picture from before the buffers were set */
	buf = b->vaddr + (index < b->count ? index : 0) * AF_DMA_SIZE;
	private_dma_cache_sync(NULL, buf, AF_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_af_get_statistics(vi, buf, stAFParam_Zone[vi][ZONE_ROWS], stAFParam_Zone[vi][ZONE_COLS]);
	tisp_af_process_impl(vi);
	return 1;
}

int tiziano_af_params_refresh(u8 vi)
{
	tisp_params_load_vi(af_params, ARRAY_SIZE(af_params), vi, tparamsP[vi]->af_zone);
	return 0;
}

void tiziano_af_dump(void)
{
	u32 reg;

	isp_printf(ISP_ERROR_LEVEL, "-----af regs dump-----\n");
	for (reg = AF_ZONE_CONFIG; reg <= AF_LAST_REG; reg += 4)
		isp_printf(ISP_ERROR_LEVEL, "0x%x: 0x%xx\n", reg, system_reg_read(reg));
}

void system_reg_write_af(int update, u32 reg, u32 value)
{
	if (update == 1)
		system_reg_write(AF_ENABLE, 1);
	system_reg_write(reg, value);
}

static u32 pack2(const u32 *v)
{
	return v[1] << 16 | v[0];
}

static u32 pack3(const u32 *v)
{
	return v[2] << 16 | v[1] << 8 | v[0];
}

static u32 pack4(const u32 *v)
{
	return v[3] << 24 | pack3(v);
}

/* equal zones, of an even size, for all of the image but a margin */
static void af_set_zone_sizes(int vi)
{
	u32 *z = stAFParam_Zone[vi];
	u32 size, i;

	/* the user's and the tuning file's values index the zone arrays, which are 15 x 15 */
	z[ZONE_ROWS] = min_t(u32, z[ZONE_ROWS], AF_MAX_NODES);
	z[ZONE_COLS] = min_t(u32, z[ZONE_COLS], AF_MAX_NODES);

	size = (IspAfStaticParam[vi].width - 15) / z[ZONE_COLS] & ~1;
	z[ZONE_H_SIZE] = size;
	for (i = 0; i < z[ZONE_COLS]; i++)
		z[ZONE_H_SIZE + i] = size;
	size = (IspAfStaticParam[vi].height - 3) / z[ZONE_ROWS] & ~1;
	z[ZONE_V_SIZE] = size;
	for (i = 0; i < z[ZONE_ROWS]; i++)
		z[ZONE_V_SIZE + i] = size;
}

static void af_write_iir(u32 reg, const u32 *h)
{
	/* h[1] and h[6] have no place in the registers */
	system_reg_write(reg, h[2] << 16 | h[0]);
	system_reg_write(reg + 4, h[4] << 16 | h[3]);
	system_reg_write(reg + 8, h[7] << 16 | h[5]);
	system_reg_write(reg + 12, h[9] << 16 | h[8]);
}

static void af_write_fir(u32 reg, const u32 *v)
{
	system_reg_write(reg, pack2(v));
	system_reg_write(reg + 4, pack2(v + 2));
	system_reg_write(reg + 8, v[4]);
}

int tiziano_af_set_hardware_param(u8 vi)
{
	const u32 *const ldg[] = {
		stAFParam_FIR0_Ldg[vi], stAFParam_FIR1_Ldg[vi], stAFParam_IIR0_Ldg[vi], stAFParam_IIR1_Ldg[vi],
	};
	const u32 *const coring[] = {
		stAFParam_FIR0_Coring[vi], stAFParam_FIR1_Coring[vi], stAFParam_IIR0_Coring[vi], stAFParam_IIR1_Coring[vi],
	};
	const u32 *z = stAFParam_Zone[vi], *th = stAFParam_ThresEnable[vi];
	u32 v;
	int i;

	af_set_zone_sizes(vi);
	if (!af_first) {
		af_first = 1;
		system_reg_write(AF_ZONE_CONFIG, z[ZONE_COLS] << 28 | z[ZONE_VSTART] << 16 |
				 z[ZONE_ROWS] << 12 | z[ZONE_HSTART]);
		for (i = 0; i < 3; i++)
			system_reg_write(AF_ZONE_H_SIZE + i * 4, pack4(&z[ZONE_H_SIZE + i * 4]));
		system_reg_write(AF_ZONE_H_SIZE + 12, pack3(&z[ZONE_H_SIZE + 12]));
		for (i = 0; i < 3; i++)
			system_reg_write(AF_ZONE_V_SIZE + i * 4, pack4(&z[ZONE_V_SIZE + i * 4]));
		system_reg_write(AF_ZONE_V_SIZE + 12, pack3(&z[ZONE_V_SIZE + 12]));
	}

	system_reg_write_af(1, AF_CONTROL, z[ZONE_CTRL_HIGH] << 16 | th[TH_HILIGHT] << 8 |
			    th[TH_EN3] << 7 | th[TH_EN2] << 6 | th[TH_EN1] << 5 | th[TH_EN0] << 4);
	for (v = 0, i = 0; i < 8; i++)
		v |= th[TH_SW + i] << i * 4;
	system_reg_write(AF_SWITCHES, v);

	af_write_fir(AF_FIR0_V, stAFParam_FIR0_V[vi]);
	af_write_fir(AF_FIR1_V, stAFParam_FIR1_V[vi]);
	af_write_iir(AF_IIR0_H, stAFParam_IIR0_H[vi]);
	af_write_iir(AF_IIR1_H, stAFParam_IIR1_H[vi]);
	for (i = 0; i < 4; i++) {
		system_reg_write(AF_LDG + i * 8, pack4(ldg[i]));
		system_reg_write(AF_LDG + i * 8 + 4, pack4(ldg[i] + 4));
	}
	for (i = 0; i < 4; i++) {
		system_reg_write(AF_CORING + i * 8, pack2(coring[i]));
		system_reg_write(AF_CORING + i * 8 + 4, pack2(coring[i] + 2));
	}
	return 0;
}

int tisp_af_init(u8 vi, u32 height, u32 width, u8 sensor_num)
{
	struct tisp_af_attr *a;
	int ret;

	if (!tisp_vi_valid(vi))
		return -EINVAL;
	af_first = 0;
	tisp_af_deinit(vi);	/* the original lost the memory if it was not stopped before */
	ret = sensor_num == 1 ? tisp_af_malloc_cfg(vi) : tisp_af_multi_sensor_malloc_cfg(vi);
	if (ret)
		return ret;
	tiziano_af_params_refresh(vi);
	IspAfStaticParam[vi].width = width;
	IspAfStaticParam[vi].height = height;
	tiziano_af_set_hardware_param(vi);
	system_irq_func_set(vi, AF_IRQ, af_interrupt_static);

	af_set_trig &= ~(1 << vi);	/* a new start: af_attr has no filters for a refresh */
	a = &af_attr[vi];
	memset(a, 0, sizeof(*a));	/* the original also cleared the other sensor's */
	a->delta = AFParam_Tile[vi][TILT_DELTA];
	a->theta = AFParam_Tile[vi][TILT_THETA];
	a->hilight_th = stAFParam_ThresEnable[vi][TH_HILIGHT];
	a->alpha_iir0 = AFParam_Tile[vi][TILT_ALPHA_IIR0];
	a->alpha_iir1 = AFParam_Tile[vi][TILT_ALPHA_IIR1];
	a->vstart = stAFParam_Zone[vi][ZONE_VSTART];
	a->hstart = stAFParam_Zone[vi][ZONE_HSTART];
	a->cols = stAFParam_Zone[vi][ZONE_COLS];
	a->rows = stAFParam_Zone[vi][ZONE_ROWS];
	private_spin_lock_init(&slock_af_hist);
	return 0;
}

void tisp_af_deinit(u8 vi)
{
	struct tisp_stat_buf *b;

	if (!tisp_vi_valid(vi))
		return;
	b = af_buf_info[vi];
	af_buf_info[vi] = NULL;
	if (b) {
		private_kfree(b->vaddr);
		private_kfree(b);
	}
}

int tisp_af_get_metric(int vi, u32 *fv)
{
	if (!tisp_vi_valid(vi))
		return -1;
	*fv = AFParam_Fv[vi][FV_ALL] >> af_attr[vi].metrics_shift;
	return 0;
}

static void af_get_ldg(struct tisp_af_ldg *a, const u32 *ldg)
{
	a->v0 = ldg[0];
	a->v1 = ldg[1];
	a->v2 = ldg[2];
	a->v3 = ldg[3];
	a->v4 = ldg[4];
	a->v5 = ldg[5];
	a->v6 = ldg[6];
	a->v7 = ldg[7];
}

static void af_set_ldg(u32 *ldg, const struct tisp_af_ldg *a)
{
	ldg[0] = a->v0;
	ldg[1] = a->v1;
	ldg[2] = a->v2;
	ldg[3] = a->v3;
	ldg[4] = a->v4;
	ldg[5] = a->v5;
	ldg[6] = a->v6;
	ldg[7] = a->v7;
}

int tisp_af_get_attr(int vi, struct tisp_af_attr *a)
{
	int i;

	if (!tisp_vi_valid(vi))
		return -1;
	a->fv = AFParam_Fv[vi][FV_ALL] >> af_attr[vi].metrics_shift;
	a->fv_alt = AFParam_Fv_Alt[vi] >> af_attr[vi].metrics_shift;
	a->fv_first = AFParam_Fv[vi][FV_FIRST] >> af_attr[vi].metrics_shift;
	a->fv_second = AFParam_Fv[vi][FV_SECOND] >> af_attr[vi].metrics_shift;
	a->enable = AF_Enable[vi];
	a->metrics_shift = af_attr[vi].metrics_shift;
	for (i = 0; i < 4; i++)
		a->sw[i] = stAFParam_ThresEnable[vi][TH_SW + i];
	a->delta = AFParam_Tile[vi][TILT_DELTA];
	a->theta = AFParam_Tile[vi][TILT_THETA];
	a->hilight_th = stAFParam_ThresEnable[vi][TH_HILIGHT];
	a->alpha_iir0 = AFParam_Tile[vi][TILT_ALPHA_IIR0];
	a->alpha_iir1 = AFParam_Tile[vi][TILT_ALPHA_IIR1];
	a->vstart = stAFParam_Zone[vi][ZONE_VSTART];
	a->hstart = stAFParam_Zone[vi][ZONE_HSTART];
	a->cols = stAFParam_Zone[vi][ZONE_COLS];
	a->rows = stAFParam_Zone[vi][ZONE_ROWS];
	a->frame_num = frame_num;
	af_get_ldg(&a->fir0, stAFParam_FIR0_Ldg[vi]);
	af_get_ldg(&a->fir1, stAFParam_FIR1_Ldg[vi]);
	af_get_ldg(&a->iir0, stAFParam_IIR0_Ldg[vi]);
	af_get_ldg(&a->iir1, stAFParam_IIR1_Ldg[vi]);
	return 0;
}

/* puts the user's settings in place of the tuning file's */
int tisp_af_set_attr_refresh(u8 vi)
{
	const struct tisp_af_attr *a = &af_attr[vi];
	int i;

	AF_Enable[vi] = a->enable;
	for (i = 0; i < 4; i++)
		stAFParam_ThresEnable[vi][TH_SW + i] = a->sw[i];
	AFParam_Tile[vi][TILT_DELTA] = a->delta;
	AFParam_Tile[vi][TILT_THETA] = a->theta;
	stAFParam_ThresEnable[vi][TH_HILIGHT] = a->hilight_th;
	AFParam_Tile[vi][TILT_ALPHA_IIR0] = a->alpha_iir0;
	AFParam_Tile[vi][TILT_ALPHA_IIR1] = a->alpha_iir1;
	stAFParam_Zone[vi][ZONE_VSTART] = a->vstart;
	stAFParam_Zone[vi][ZONE_HSTART] = a->hstart;
	stAFParam_Zone[vi][ZONE_COLS] = a->cols;
	stAFParam_Zone[vi][ZONE_ROWS] = a->rows;
	af_set_ldg(stAFParam_FIR0_Ldg[vi], &a->fir0);
	af_set_ldg(stAFParam_FIR1_Ldg[vi], &a->fir1);
	af_set_ldg(stAFParam_IIR0_Ldg[vi], &a->iir0);
	af_set_ldg(stAFParam_IIR1_Ldg[vi], &a->iir1);
	return tiziano_af_set_hardware_param(vi);
}

/* the original always put it in the first sensor's af_attr, and applied the one of "vi" */
int tisp_af_set_attr(u8 vi, struct tisp_af_attr attr)
{
	if (!tisp_vi_valid(vi))
		return -1;
	af_first = 0;
	memcpy(&af_attr[vi], &attr, sizeof(attr));
	tisp_af_set_attr_refresh(vi);
	af_set_trig |= 1 << vi;
	return 0;
}

int tiziano_af_dn_params_refresh(u8 vi)
{
	if (!tisp_vi_valid(vi))
		return -1;
	af_first = 0;
	tiziano_af_params_refresh(vi);
	if (af_set_trig & 1 << vi)
		tisp_af_set_attr_refresh(vi);
	tiziano_af_set_hardware_param(vi);
	return 0;
}

int tisp_af_param_array_get(u8 vi, void *buf, int *size)
{
	*size = 0;
	if (!tisp_vi_valid(vi))
		return -1;
	tisp_params_store_vi(af_params, ARRAY_SIZE(af_params), vi, buf, size);
	return 0;
}

int tisp_af_param_array_set(u8 vi, void *buf)
{
	if (!tisp_vi_valid(vi))
		return -1;
	tisp_params_load_vi(af_params, ARRAY_SIZE(af_params), vi, buf);
	tiziano_af_set_hardware_param(vi);
	return 0;
}

int tisp_af_get_zone(int vi, void *buf)
{
	if (!tisp_vi_valid(vi))
		return -1;
	memcpy(buf, fv_value_last[vi], sizeof(fv_value_last[vi]));
	return 0;
}

/* for the tuning tool; the hardware does not know the weights */
int tisp_api_af_weight_set(int vi, const void *buf)
{
	if (!tisp_vi_valid(vi))
		return -1;
	memcpy(AFWeight_Param[vi], buf, sizeof(AFWeight_Param[vi]));
	return 0;
}

int tisp_api_af_weight_get(int vi, void *buf, int *size)
{
	*size = 0;
	if (!tisp_vi_valid(vi))
		return -1;
	memcpy(buf, AFWeight_Param[vi], sizeof(AFWeight_Param[vi]));
	*size = sizeof(AFWeight_Param[vi]);
	return 0;
}
