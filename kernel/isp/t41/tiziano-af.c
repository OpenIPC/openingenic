/*
 * T41 autofocus statistics: the hardware sums the output of two horizontal
 * (IIR) and two vertical (FIR) high pass filters over up to 15 x 15 zones;
 * from this a focus value is made. There is no lens control here.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"
#include "tiziano-af.h"

/* registers */
#define AF_VERSION_REG		0x0308
#define AF_VERSION		0x20220722
#define AF_ENABLE		0x1a000	/* 1: take the new values */
#define AF_ZONE_CONFIG		0x1a004
#define AF_ZONE_H_SIZE		0x1a008	/* 8 registers, 16 bits per size */
#define AF_ZONE_V_SIZE		0x1a028	/* 4 registers, 8 bits per size */
#define AF_CONTROL		0x1a038
#define AF_SWITCHES		0x1a03c
#define AF_FIR_V		0x1a040	/* 3 registers per filter */
#define AF_IIR_H		0x1a058	/* 4 registers per filter */
#define AF_LDG			0x1a078	/* 2 registers per filter, */
#define AF_LDG_GAIN		0x1a098	/* 1 per pair */
#define AF_CORING		0x1a0a0	/* 1 per filter */
#define AF_SWITCHES2		0x1a0b0
#define AF_CORING2		0x1a0b4	/* 1 per pair, */
#define AF_CORING2_HIGH		0x1a0bc	/* 1 per filter */
#define AF_DMA_ADDR		0x1a0cc	/* 4 registers */
#define AF_DMA_CTL		0x1a0dc
#define AF_DMA_ENABLE		0x10103
#define AF_DMA_INDEX		0x1a0e0	/* the buffer written last */
#define AF_FRAME_NUM		0x1a120
#define AF_PM_REG_NUM		72

#define AF_IRQ			6	/* for device 1 plus TISP_SEC_IRQ */
#define AF_DMA_NUM		4
#define AF_DMA_SIZE		0x1000

/* a zone's bits in the DMA buffer */
#define AF_ZONE_BITS		136
#define AF_FILTER_BITS		23
#define AF_LUMA_BITS		24
#define AF_COUNT_BITS		16

struct af_info {
	struct tisp_af_param *param;	/* in the tuning parameters in use */
	struct tisp_af_state *state;
	u32 reserved;
	u16 width, height;		/* of the picture */
};

static struct af_info *af_info[TISP_PIPE_NUM];
static struct tisp_stat_buf *af_buf_info[TISP_PIPE_NUM];

/* the user's settings; only .enable and .metrics_shift are used from here */
static struct tisp_af_config af_par_attr[TISP_PIPE_NUM] = {
	{
		.enable = 1, .delta = 42, .theta = 22, .hilight_th = 200,
		.alpha_alt = 19, .start_h = 1, .start_v = 3, .node_h = 15,
		.node_v = 15, .belta_alt = 58,
	},
};

/* ---- suspend and resume ---- */

int tisp_af_pm_get_regsize(int dev, u32 *num)
{
	*num += AF_PM_REG_NUM;
	return 0;
}

int tisp_af_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, AF_ZONE_CONFIG, AF_FRAME_NUM);
	return 0;
}

int tisp_af_pm_resume(int dev)
{
	system_reg_write(AF_ENABLE, 1);
	return 0;
}

/* ---- registers and the interrupt ---- */

static int tisp_af_malloc_cfg(int dev)
{
	struct tisp_stat_buf *info;
	void *buf;
	int i;

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	af_buf_info[dev] = info;
	if (!info) {
		ISP_ERROR("%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		return -ENOMEM;
	}
	memset(info, 0, sizeof(*info));
	buf = private_kmalloc(AF_DMA_NUM * AF_DMA_SIZE, GFP_KERNEL);
	if (!buf) {
		ISP_ERROR("%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		return -ENOMEM;
	}
	info->count = AF_DMA_NUM;
	info->vaddr = buf;
	info->paddr = TISP_DMA_ADDR(buf);
	for (i = 0; i < AF_DMA_NUM; i++)
		system_reg_write(AF_DMA_ADDR + i * 4, info->paddr + i * AF_DMA_SIZE);
	system_reg_write(AF_DMA_CTL, AF_DMA_ENABLE);
	return 0;
}

void system_reg_write_af(int update, int dev, u32 reg, u32 value)
{
	if (update == 1)
		system_reg_write(AF_ENABLE, 1);
	system_reg_write(reg, value);
}

/* eight fields of 4 bits */
static u32 af_pack_ctrl(const u8 *ctrl)
{
	u32 v = 0;
	int i;

	for (i = 0; i < 8; i++)
		v |= ctrl[i] << i * 4;
	return v;
}

/* equal zones, of an even size, for all of the picture but a margin */
static void af_set_zone_sizes(const struct af_info *af)
{
	struct af_zone_config *z = &af->param->zone;
	int rows = tisp_node_num(z->rows), cols = tisp_node_num(z->cols), i;
	u16 h = (af->width - z->start_h - 14) / cols & ~1;
	u16 v = (af->height - z->start_v - 2) / rows & ~1;

	for (i = 0; i < cols; i++)
		z->h_size[i] = h;
	for (i = 0; i < rows; i++)
		z->v_size[i] = v;
}

static void af_write_zones(const struct af_zone_config *z)
{
	int i;

	system_reg_write(AF_ZONE_CONFIG, z->cols << 28 | z->start_h << 16 | z->rows << 12 | z->start_v);
	for (i = 0; i < 7; i++)
		system_reg_write(AF_ZONE_H_SIZE + i * 4, tisp_pack2(&z->h_size[i * 2]));
	system_reg_write(AF_ZONE_H_SIZE + 28, z->h_size[14]);
	for (i = 0; i < 3; i++)
		system_reg_write(AF_ZONE_V_SIZE + i * 4, tisp_pack4(&z->v_size[i * 4]));
	system_reg_write(AF_ZONE_V_SIZE + 12, tisp_pack3(&z->v_size[12]));
}

static void af_write_filters(const struct tisp_af_param *p)
{
	const struct af_filter_tail *t[4] = {
		&p->fir[0].tail, &p->fir[1].tail, &p->iir[0].tail, &p->iir[1].tail,
	};
	int i;

	for (i = 0; i < 2; i++) {
		const u16 *c = p->fir[i].coef;
		u32 reg = AF_FIR_V + i * 12;

		system_reg_write(reg, tisp_pack2(c));
		system_reg_write(reg + 4, tisp_pack2(c + 2));
		system_reg_write(reg + 8, c[4]);
	}
	for (i = 0; i < 2; i++) {
		const u16 *c = p->iir[i].coef;
		u32 reg = AF_IIR_H + i * 16;

		/* c[1] and c[6] have no place in the registers */
		system_reg_write(reg, c[2] << 16 | c[0]);
		system_reg_write(reg + 4, tisp_pack2(c + 3));
		system_reg_write(reg + 8, c[7] << 16 | c[5]);
		system_reg_write(reg + 12, tisp_pack2(c + 8));
	}
	for (i = 0; i < 4; i++) {
		system_reg_write(AF_LDG + i * 8, tisp_pack3(t[i]->ldg));
		system_reg_write(AF_LDG + i * 8 + 4, tisp_pack3(t[i]->ldg + 4));
	}
	for (i = 0; i < 4; i += 2)
		system_reg_write(AF_LDG_GAIN + i * 2, t[i + 1]->ldg[7] << 24 | t[i + 1]->ldg[3] << 16 |
				 t[i]->ldg[7] << 8 | t[i]->ldg[3]);
	for (i = 0; i < 4; i++)
		system_reg_write(AF_CORING + i * 4, tisp_pack4(t[i]->coring));
	system_reg_write(AF_SWITCHES2, af_pack_ctrl(p->ctrl2));
	for (i = 0; i < 4; i += 2)
		system_reg_write(AF_CORING2 + i * 2, t[i + 1]->coring2[1] << 24 |
				 t[i + 1]->coring2[0] << 16 | t[i]->coring2[1] << 8 | t[i]->coring2[0]);
	for (i = 0; i < 4; i++)
		system_reg_write(AF_CORING2_HIGH + i * 4, tisp_pack2(t[i]->coring2 + 2));
}

/* the zones are written only once */
static void tisp_af_set_hardware_param(int dev)
{
	const struct af_info *af = af_info[dev];
	const struct tisp_af_param *p = af->param;
	const struct af_zone_config *z = &p->zone;

	if (!af->state->zones_written) {
		af->state->zones_written = 1;
		af_set_zone_sizes(af);
		af_write_zones(z);
	}
	system_reg_write_af(1, dev, AF_CONTROL, z->ctrl_high << 16 | p->hilight_th << 8 |
			    p->enable[3] << 7 | p->enable[2] << 6 | p->enable[1] << 5 |
			    p->enable[0] << 4 | z->ctrl_low);
	system_reg_write(AF_SWITCHES, af_pack_ctrl(p->ctrl));
	af_write_filters(p);
}

/* n bits (at most 32) at a bit address of the DMA buffer */
static u32 af_get_bits(const u32 *p, u32 pos, u32 n)
{
	u32 shift = pos % 32, v;

	p += pos / 32;
	v = p[0] >> shift;
	if (shift + n > 32)
		v |= p[1] << (32 - shift);
	return v & ((1 << n) - 1);
}

/* unpacks the hardware's 17 bytes per zone; a row of zones is padded to 8 */
static void tisp_af_get_statistics(int dev, u32 *buf)
{
	const struct af_zone_config *z = &af_info[dev]->param->zone;
	struct tisp_af_state *st = af_info[dev]->state;
	struct tisp_af_statis *s = &st->statis;
	int rows = min_t(u16, z->rows, TISP_MAX_NODES), cols = min_t(u16, z->cols, TISP_MAX_NODES);
	u32 row_bits = DIV_ROUND_UP(cols * AF_ZONE_BITS, 64) * 64;
	int x, y;

	for (y = 0; y < rows; y++) {
		for (x = 0; x < cols; x++) {
			u32 pos = y * row_bits + x * AF_ZONE_BITS;
			int i = y * TISP_MAX_NODES + x;

			s->fird[0][i] = af_get_bits(buf, pos, AF_FILTER_BITS);
			s->fird[1][i] = af_get_bits(buf, pos + AF_FILTER_BITS, AF_FILTER_BITS);
			s->iird[0][i] = af_get_bits(buf, pos + AF_FILTER_BITS * 2, AF_FILTER_BITS);
			s->iird[1][i] = af_get_bits(buf, pos + AF_FILTER_BITS * 3, AF_FILTER_BITS);
			pos += AF_FILTER_BITS * 4;
			s->y_sum[i] = af_get_bits(buf, pos, AF_LUMA_BITS);
			s->high_luma_cnt[i] = af_get_bits(buf, pos + AF_LUMA_BITS, AF_COUNT_BITS);
		}
	}
	st->frame_num = system_reg_read(AF_FRAME_NUM) & 0xffff;
	memset(buf, 0, AF_DMA_SIZE);
}

/* sic: the first device's buffers and event queue also for the second one */
int tisp_af_interrupt_static(int dev)
{
	void *buf = af_buf_info[TISP_MAIN]->vaddr + system_reg_read(AF_DMA_INDEX) * AF_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AF_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_af_get_statistics(dev, buf);
	tisp_push_event1(TISP_MAIN, TISP_EVENT_AF, 0);
	return 1;
}

/* ---- the focus value ---- */

/* a * wa + b * wb */
static u32 af_mix(int q, u32 a, u32 wa, u32 b, u32 wb)
{
	return fix_point_mult2_32(q, a << q, wa) + fix_point_mult2_32(q, b << q, wb);
}

static void tisp_af_alogrithm(int dev)
{
	struct tisp_af_param *p = af_info[dev]->param;
	struct tisp_af_state *st = af_info[dev]->state;
	const struct tisp_af_statis *s = &st->statis;
	const struct af_tilt *t = &p->tilt;
	int rows = min_t(u16, p->zone.rows, TISP_MAX_NODES);
	int cols = min_t(u16, p->zone.cols, TISP_MAX_NODES);
	int q = t->point, shift = st->shift, zones = rows * cols;
	u32 one = 1 << q, sum_w = 0, sum[2] = { 0, 0 }, mean[2], fv;
	int x, y, i, n;

	for (y = 0; y < rows; y++) {
		for (x = 0; x < cols; x++) {
			i = y * TISP_MAX_NODES + x;
			for (n = 0; n < 2; n++) {
				u32 d = af_mix(q, s->iird[n][i] >> shift, t->alpha[n],
					       s->fird[n][i] >> shift, one - t->alpha[n]);

				sum[n] += ((d + (int)one / 2) >> q) * p->zone_weight[i];
			}
			sum_w += p->zone_weight[i];
		}
	}

	mean[0] = tisp_mean(sum[0], sum_w);
	mean[1] = tisp_mean(sum[1], sum_w);
	fv = af_mix(q, mean[0], t->delta, mean[1], t->theta) >> q;
	for (i = 0; i < AF_HISTORY - 1; i++)
		p->fv_history[i] = p->fv_history[i + 1];
	p->fv_history[AF_HISTORY - 1] = fv;

	p->fv_alt = af_mix(q, sum[0] >> 3, t->delta, sum[1] >> 3, t->theta) >> q;
	p->fv = zones * fv;
	p->fv_pair[0] = zones * mean[0];
	p->fv_pair[1] = zones * mean[1];

	switch (st->history_source) {
	case AF_HISTORY_FV_ALT:
		fv = p->fv_alt;
		break;
	case AF_HISTORY_FV:
		fv = p->fv;
		break;
	case AF_HISTORY_PAIR0:
		fv = p->fv_pair[0];
		break;
	case AF_HISTORY_PAIR1:
		fv = p->fv_pair[1];
		break;
	default:
		return;
	}
	for (i = 0; i < AF_LONG_HISTORY - 1; i++)
		st->history[i] = st->history[i + 1];
	st->history[AF_LONG_HISTORY - 1] = fv;
}

/* the event of new statistics */
int tisp_af_calc_process(int dev)
{
	tisp_af_alogrithm(dev);
	return 0;
}

/* ---- start and end ---- */

int tisp_af_init(int dev, const struct tisp_sensor_info *sensor)
{
	struct tisp_af_state *st;
	struct af_info *af;
	int ret;

	ret = tisp_af_malloc_cfg(dev);
	if (ret)
		goto fail;
	ret = -ENOMEM;
	af = private_kmalloc(sizeof(*af), GFP_KERNEL);
	af_info[dev] = af;
	if (!af) {
		ISP_ERROR("%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		goto fail;
	}
	memset(af, 0, sizeof(*af));
	st = private_kmalloc(sizeof(*st), GFP_KERNEL);
	af->state = st;
	if (!st) {
		ISP_ERROR("%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		goto fail;
	}
	memset(st, 0, sizeof(*st));

	af->param = (void *)tparamsP[dev]->af;
	st->history_source = AF_HISTORY_FV_ALT;
	af->width = sensor->width;
	af->height = sensor->height;
	tisp_af_set_hardware_param(dev);
	system_irq_func_set(dev, dev * TISP_SEC_IRQ + AF_IRQ, tisp_af_interrupt_static);
	tisp_event_set_cb(dev, TISP_EVENT_AF, tisp_af_calc_process);
	system_reg_write(AF_VERSION_REG, AF_VERSION);
	tisp_pm_set(TISP_PM_AF, tisp_af_pm_get_regsize, tisp_af_pm_suspend, tisp_af_pm_resume);
	return 0;

fail:
	tisp_af_deinit(dev);
	return ret;
}

void tisp_af_deinit(int dev)
{
	if (af_buf_info[dev]) {
		if (af_buf_info[dev]->vaddr)
			private_kfree(af_buf_info[dev]->vaddr);
		private_kfree(af_buf_info[dev]);
		af_buf_info[dev] = NULL;
	}
	if (af_info[dev]) {
		if (af_info[dev]->state)
			private_kfree(af_info[dev]->state);
		private_kfree(af_info[dev]);
		af_info[dev] = NULL;
	}
	tisp_pm_set(TISP_PM_AF, NULL, NULL, NULL);
}

/* ---- the user's settings ---- */

int tisp_af_param_array_get(int dev, void *buf, u32 *size)
{
	struct tisp_af_param_array *to = buf;

	BUILD_BUG_ON(sizeof(to->param) != sizeof(tparamsP[dev]->af));
	BUILD_BUG_ON(sizeof(to->state) != 0x1920);
	memcpy(&to->param, af_info[dev]->param, sizeof(to->param));
	memcpy(&to->state, af_info[dev]->state, sizeof(to->state));
	*size = sizeof(*to);
	return 0;
}

int tisp_af_param_array_set(int dev, const void *buf)
{
	const struct tisp_af_param_array *from = buf;

	memcpy(af_info[dev]->param, &from->param, sizeof(from->param));
	memcpy(af_info[dev]->state, &from->state, sizeof(from->state));
	return 0;
}

void tisp_af_api_set_weight(int dev, const u8 *weight)
{
	memcpy(af_info[dev]->param->zone_weight, weight, AF_ZONES);
}

void tisp_af_api_get_weight(int dev, u8 *weight)
{
	memcpy(weight, af_info[dev]->param->zone_weight, AF_ZONES);
}

int tisp_af_api_get_metric(int dev, u32 *fv, u32 *fv_alt, u8 *frame_num)
{
	const struct tisp_af_param *p = af_info[dev]->param;
	u32 shift = af_par_attr[dev].metrics_shift;

	*fv = p->fv >> shift;
	*fv_alt = p->fv_alt >> shift;
	*frame_num = af_info[dev]->state->frame_num;
	return 0;
}

int tisp_af_api_get_attr(int dev, struct tisp_af_config *attr)
{
	const struct tisp_af_param *p = af_info[dev]->param;
	const struct tisp_af_config *a = &af_par_attr[dev];

	attr->fv = p->fv >> a->metrics_shift;
	attr->fv_alt = p->fv_alt >> a->metrics_shift;
	attr->enable = a->enable;
	attr->metrics_shift = a->metrics_shift;
	attr->delta = p->tilt.delta;
	attr->theta = p->tilt.theta;
	attr->hilight_th = p->hilight_th;
	attr->alpha_alt = p->tilt.alpha[0];
	attr->start_h = p->zone.start_h;
	attr->start_v = p->zone.start_v;
	attr->node_h = p->zone.cols;
	attr->node_v = p->zone.rows;
	attr->belta_alt = p->tilt.alpha[1];
	return 0;
}

/* sic: the zones' registers keep the ones of tisp_af_init() */
int tisp_af_api_set_attr(int dev, const struct tisp_af_config *attr)
{
	struct tisp_af_param *p = af_info[dev]->param;

	af_par_attr[dev] = *attr;
	p->tilt.delta = attr->delta;
	p->tilt.theta = attr->theta;
	p->hilight_th = attr->hilight_th;
	p->tilt.alpha[0] = attr->alpha_alt;
	p->zone.start_h = attr->start_h;
	p->zone.start_v = attr->start_v;
	p->zone.cols = attr->node_h;
	p->zone.rows = attr->node_v;
	p->tilt.alpha[1] = attr->belta_alt;
	tisp_af_set_hardware_param(dev);
	return 0;
}

void tisp_af_api_get_statis_info(int dev, struct tisp_af_statis *statis)
{
	memcpy(statis, &af_info[dev]->state->statis, sizeof(*statis));
}
