/*
 * T40 autofocus statistics: the hardware sums the output of two horizontal
 * (IIR) and two vertical (FIR) high pass filters over up to 15 x 15 zones;
 * from this a focus value is made. There is no lens control here.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"
#include "tiziano-af.h"

/* registers; those of device 1 are AF_REGS further */
#define AF_REGS			0x200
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
#define AF_DMA_INDEX		0x1a0e0	/* the buffer written last */

#define AF_MAIN_IRQ		6
#define AF_SEC_IRQ		48
#define AF_DMA_SIZE		0x1000

/* the statistics are there */
#define TISP_EVENT_MAIN_AF	18
#define TISP_EVENT_SEC_AF	19

/* a zone's bits in the DMA buffer */
#define AF_ZONE_BITS		136
#define AF_FILTER_BITS		23
#define AF_LUMA_BITS		24
#define AF_COUNT_BITS		16

/* a device's autofocus */
struct af_pipe {
	int dev;
	struct tisp_af_param *param;		/* a copy of the tuning parameters, and the results */
	struct af_filters *filters;		/* the ones in use */
	struct af_weights *weights;
	u16 width, height;			/* of the picture */
	u16 shift;				/* of the statistics, by the gain */
	u8 frame_num;
	bool started;
	bool zones_written;
	bool attr_set;				/* the user has set attr */
	struct tisp_af_config attr;
	struct tisp_af_statis statis;
};

#define AF_DEFAULT_ATTR	{						\
	.enable = 1, .delta = 42, .theta = 22, .hilight_th = 200,	\
	.alpha_alt = 19, .start_h = 1, .start_v = 3, .node_h = 15,	\
	.node_v = 15, .belta_alt = 58,					\
}

static struct af_pipe af_pipes[TISP_PIPE_NUM] = {
	{ .dev = TISP_MAIN, .attr = AF_DEFAULT_ATTR },
	{ .dev = TISP_SEC, .attr = AF_DEFAULT_ATTR },
};

/* the high half of the frame number, if the hardware gives only four bits; shared by the devices */
u8 frameNumTmp;

static struct af_pipe *af_get_pipe(int dev)
{
	return &af_pipes[dev != TISP_MAIN];
}

static const void *af_tuning(struct tisp_tuning *const *set, int dev)
{
	return set[dev]->af;
}

/* there is no code that would turn on the parameters for WDR */
static void tisp_af_params_transmit(struct af_pipe *af)
{
	af->filters = &af->param->filters[0];
	af->weights = &af->param->weights[0];
}

/* equal zones, of an even size, for all of the picture but a margin */
static void af_set_zone_sizes(struct af_pipe *af)
{
	struct af_zone_config *z = &af->param->zone;
	u16 h, v;
	int i;

	z->rows = tisp_node_num(z->rows);
	z->cols = tisp_node_num(z->cols);
	h = (af->width - z->start_h - 14) / z->cols & ~1;
	v = (af->height - z->start_v - 2) / z->rows & ~1;
	for (i = 0; i < z->cols; i++)
		z->h_size[i] = h;
	for (i = 0; i < z->rows; i++)
		z->v_size[i] = v;
}

/* takes the parameters from the tuning set in use or from a message; the results only at the start */
static void tisp_af_params_refresh(struct af_pipe *af, const struct tisp_af_param *from, bool results)
{
	struct tisp_af_param *to = af->param;

	to->zone = from->zone;
	memcpy(to->filters, from->filters, sizeof(to->filters));
	memcpy(to->pointpos, from->pointpos, sizeof(to->pointpos));
	if (results) {
		memcpy(to->fv_history, from->fv_history, sizeof(to->fv_history));
		to->fv_alt = from->fv_alt;
		to->fv = from->fv;
		memcpy(to->fv_pair, from->fv_pair, sizeof(to->fv_pair));
	}
	memcpy(to->weights, from->weights, sizeof(to->weights));
	af_set_zone_sizes(af);
}

void system_reg_write_af(int update, int dev, u32 reg, u32 value)
{
	if (update == 1)
		system_reg_write(AF_ENABLE + (dev ? AF_REGS : 0), 1);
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

static void af_write_zones(u32 base, const struct af_zone_config *z)
{
	int i;

	system_reg_write(AF_ZONE_CONFIG + base, z->cols << 28 | z->start_h << 16 | z->rows << 12 | z->start_v);
	for (i = 0; i < 7; i++)
		system_reg_write(AF_ZONE_H_SIZE + base + i * 4, tisp_pack2(&z->h_size[i * 2]));
	system_reg_write(AF_ZONE_H_SIZE + base + 28, z->h_size[14]);
	for (i = 0; i < 3; i++)
		system_reg_write(AF_ZONE_V_SIZE + base + i * 4, tisp_pack4(&z->v_size[i * 4]));
	system_reg_write(AF_ZONE_V_SIZE + base + 12, tisp_pack3(&z->v_size[12]));
}

static void af_write_filters(u32 base, const struct af_filters *f)
{
	const struct af_filter_tail *t[4] = {
		&f->fir[0].tail, &f->fir[1].tail, &f->iir[0].tail, &f->iir[1].tail,
	};
	int i;

	for (i = 0; i < 2; i++) {
		const u16 *c = f->fir[i].coef;
		u32 reg = AF_FIR_V + base + i * 12;

		system_reg_write(reg, tisp_pack2(c));
		system_reg_write(reg + 4, tisp_pack2(c + 2));
		system_reg_write(reg + 8, c[4]);
	}
	for (i = 0; i < 2; i++) {
		const u16 *c = f->iir[i].coef;
		u32 reg = AF_IIR_H + base + i * 16;

		/* c[1] and c[6] have no place in the registers */
		system_reg_write(reg, c[2] << 16 | c[0]);
		system_reg_write(reg + 4, tisp_pack2(c + 3));
		system_reg_write(reg + 8, c[7] << 16 | c[5]);
		system_reg_write(reg + 12, tisp_pack2(c + 8));
	}
	for (i = 0; i < 4; i++) {
		system_reg_write(AF_LDG + base + i * 8, tisp_pack3(t[i]->ldg));
		system_reg_write(AF_LDG + base + i * 8 + 4, tisp_pack3(t[i]->ldg + 4));
	}
	for (i = 0; i < 4; i += 2)
		system_reg_write(AF_LDG_GAIN + base + i * 2, t[i + 1]->ldg[7] << 24 | t[i + 1]->ldg[3] << 16 |
				 t[i]->ldg[7] << 8 | t[i]->ldg[3]);
	for (i = 0; i < 4; i++)
		system_reg_write(AF_CORING + base + i * 4, tisp_pack4(t[i]->coring));
	system_reg_write(AF_SWITCHES2 + base, af_pack_ctrl(f->ctrl2));
	for (i = 0; i < 4; i += 2)
		system_reg_write(AF_CORING2 + base + i * 2, t[i + 1]->coring2[1] << 24 |
				 t[i + 1]->coring2[0] << 16 | t[i]->coring2[1] << 8 | t[i]->coring2[0]);
	for (i = 0; i < 4; i++)
		system_reg_write(AF_CORING2_HIGH + base + i * 4, tisp_pack2(t[i]->coring2 + 2));
}

static void tisp_af_set_hardware_param(struct af_pipe *af)
{
	const struct af_zone_config *z = &af->param->zone;
	const struct af_filters *f = af->filters;
	u32 base = af->dev * AF_REGS;

	if (!af->zones_written) {
		af->zones_written = true;
		af_write_zones(base, z);
	}
	system_reg_write_af(1, af->dev, AF_CONTROL + base, z->ctrl_high << 16 | f->hilight_th << 8 |
			    f->enable[3] << 7 | f->enable[2] << 6 | f->enable[1] << 5 |
			    f->enable[0] << 4 | z->ctrl_low);
	system_reg_write(AF_SWITCHES + base, af_pack_ctrl(f->ctrl));
	af_write_filters(base, f);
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

/*
 * Unpacks the hardware's 17 bytes per zone; a row of zones is padded to 8.
 * The frame's number follows the first row, or what is left of its last word.
 */
static void tisp_af_get_statistics(u32 *buf, struct af_pipe *af)
{
	const struct af_zone_config *z = &af->param->zone;
	struct tisp_af_statis *s = &af->statis;
	u32 row_bits = DIV_ROUND_UP(z->cols * AF_ZONE_BITS, 64) * 64;
	u8 num;
	int x, y, i;

	for (y = 0; y < z->rows; y++) {
		for (x = 0; x < z->cols; x++) {
			u32 pos = y * row_bits + x * AF_ZONE_BITS;

			i = y * TISP_MAX_NODES + x;
			s->fird[0][i] = af_get_bits(buf, pos, AF_FILTER_BITS);
			s->fird[1][i] = af_get_bits(buf, pos + AF_FILTER_BITS, AF_FILTER_BITS);
			s->iird[0][i] = af_get_bits(buf, pos + AF_FILTER_BITS * 2, AF_FILTER_BITS);
			s->iird[1][i] = af_get_bits(buf, pos + AF_FILTER_BITS * 3, AF_FILTER_BITS);
			pos += AF_FILTER_BITS * 4;
			s->y_sum[i] = af_get_bits(buf, pos, AF_LUMA_BITS);
			s->high_luma_cnt[i] = af_get_bits(buf, pos + AF_LUMA_BITS, AF_COUNT_BITS);
		}
	}

	if (z->cols == 8) {
		/* no byte is left: count on */
		num = af_get_bits(buf, 8 * AF_ZONE_BITS - 4, 4);
		num += frameNumTmp << 4;
		if ((num & 0xf) == 0xf)
			frameNumTmp = (frameNumTmp + 1) & 0xf;
	} else {
		num = af_get_bits(buf, z->cols * AF_ZONE_BITS, 8);
	}
	for (i = 0; i < TISP_PIPE_NUM; i++)
		if (af_pipes[i].started)
			af_pipes[i].frame_num = num;
	memset(buf, 0, AF_DMA_SIZE);
}

static void af_interrupt_static(struct af_pipe *af, const struct tisp_info *info, u32 event)
{
	void *buf = info->af.vaddr + system_reg_read(AF_DMA_INDEX + af->dev * AF_REGS) * AF_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AF_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_af_get_statistics(buf, af);
	tisp_push_event1(af->dev, event, 0);
}

int tisp_af_main_interrupt_static(void)
{
	af_interrupt_static(&af_pipes[TISP_MAIN], &tispinfo, TISP_EVENT_MAIN_AF);
	return 1;
}

int tisp_af_sec_interrupt_static(void)
{
	af_interrupt_static(&af_pipes[TISP_SEC], &tispSecdInfo, TISP_EVENT_SEC_AF);
	return 1;
}

/* a * wa + b * wb */
static u32 af_mix(int q, u32 a, u32 wa, u32 b, u32 wb)
{
	return fix_point_mult2_32(q, a << q, wa) + fix_point_mult2_32(q, b << q, wb);
}

static void tisp_af_alogrithm(struct af_pipe *af)
{
	struct tisp_af_param *p = af->param;
	const struct tisp_af_statis *s = &af->statis;
	const struct af_tilt *t = &af->weights->tilt;
	int rows = p->zone.rows, cols = p->zone.cols, zones = rows * cols;
	int q = t->point, shift = af->shift;
	u32 one = 1 << q, sum_w = 0, sum[2] = { 0, 0 }, mean[2], fv;
	int x, y, i, n;

	for (y = 0; y < rows; y++) {
		for (x = 0; x < cols; x++) {
			i = y * TISP_MAX_NODES + x;
			for (n = 0; n < 2; n++) {
				u32 d = af_mix(q, s->iird[n][i] >> shift, t->alpha[n],
					       s->fird[n][i] >> shift, one - t->alpha[n]);

				sum[n] += ((d + (int)one / 2) >> q) * af->weights->zone[i];
			}
			sum_w += af->weights->zone[i];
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
}

int tisp_af_main_process(void)
{
	tisp_af_alogrithm(&af_pipes[TISP_MAIN]);
	return 0;
}

int tisp_af_sec_process(void)
{
	tisp_af_alogrithm(&af_pipes[TISP_SEC]);
	return 0;
}

static int af_init(struct af_pipe *af, u16 width, u16 height)
{
	af->param = private_vmalloc(sizeof(*af->param));
	if (!af->param)
		return -ENOMEM;
	memset(af->param, 0, sizeof(*af->param));
	tisp_af_params_transmit(af);
	af->width = width;
	af->height = height;
	af->attr_set = false;
	af->zones_written = false;
	tisp_af_params_refresh(af, af_tuning(tparamsN, af->dev), true);
	tisp_af_set_hardware_param(af);
	af->started = true;
	return 0;
}

int tisp_af_main_init(u16 width, u16 height)
{
	int ret = af_init(&af_pipes[TISP_MAIN], width, height);

	if (ret)
		return ret;
	system_irq_func_set(AF_MAIN_IRQ, tisp_af_main_interrupt_static);
	tisp_event_set_cb(TISP_MAIN, TISP_EVENT_MAIN_AF, tisp_af_main_process);
	return 0;
}

int tisp_af_sec_init(u16 width, u16 height)
{
	int ret = af_init(&af_pipes[TISP_SEC], width, height);

	if (ret)
		return ret;
	system_irq_func_set(AF_SEC_IRQ, tisp_af_sec_interrupt_static);
	tisp_event_set_cb(TISP_SEC, TISP_EVENT_SEC_AF, tisp_af_sec_process);
	return 0;
}

static int af_deinit(struct af_pipe *af)
{
	if (af->param) {
		private_vfree(af->param);
		af->param = NULL;
	}
	return 0;
}

int tisp_af_main_deinit(void)
{
	return af_deinit(&af_pipes[TISP_MAIN]);
}

int tisp_af_sec_deinit(void)
{
	return af_deinit(&af_pipes[TISP_SEC]);
}

/* puts the user's settings in place of the tuning file's */
static void tisp_af_set_attr_refresh(struct af_pipe *af)
{
	const struct tisp_af_config *a = &af->attr;
	struct af_zone_config *z = &af->param->zone;
	struct af_filters *f = af->filters;
	struct af_tilt *t = &af->weights->tilt;
	u16 *ldg[4] = {
		f->fir[0].tail.ldg, f->fir[1].tail.ldg, f->iir[0].tail.ldg, f->iir[1].tail.ldg,
	};
	int i;

	t->delta = a->delta;
	t->theta = a->theta;
	t->alpha[0] = a->alpha_alt;
	t->alpha[1] = a->belta_alt;
	f->hilight_th = a->hilight_th;
	z->start_h = a->start_h;
	z->start_v = a->start_v;
	z->cols = tisp_node_num(a->node_h);
	z->rows = tisp_node_num(a->node_v);
	for (i = 0; i < 4; i++) {
		f->ctrl[i] = a->ldg_enable[i];
		ldg[i][0] = a->ldg[i].th_low1;
		ldg[i][1] = a->ldg[i].th_low2;
		ldg[i][2] = a->ldg[i].slope_low;
		ldg[i][3] = a->ldg[i].gain_low;
		ldg[i][4] = a->ldg[i].th_high1;
		ldg[i][5] = a->ldg[i].th_high2;
		ldg[i][6] = a->ldg[i].slope_high;
		ldg[i][7] = a->ldg[i].gain_high;
	}
}

int tisp_af_set_attr(int dev, const struct tisp_af_config *attr)
{
	struct af_pipe *af = af_get_pipe(dev);

	af->zones_written = false;
	af->attr = *attr;
	tisp_af_set_attr_refresh(af);
	tisp_af_set_hardware_param(af);
	af->attr_set = true;
	return 0;
}

/* leaves out the filters' ldg */
int tisp_af_get_attr(int dev, struct tisp_af_config *attr)
{
	const struct af_pipe *af = af_get_pipe(dev);
	const struct af_tilt *t = &af->weights->tilt;
	const struct af_zone_config *z = &af->param->zone;

	attr->fv = af->param->fv >> af->attr.metrics_shift;
	attr->fv_alt = af->param->fv_alt >> af->attr.metrics_shift;
	attr->enable = af->attr.enable;
	attr->metrics_shift = af->attr.metrics_shift;
	attr->delta = t->delta;
	attr->theta = t->theta;
	attr->hilight_th = af->filters->hilight_th;
	attr->alpha_alt = t->alpha[0];
	attr->start_h = z->start_h;
	attr->start_v = z->start_v;
	attr->node_h = z->cols;
	attr->node_v = z->rows;
	attr->belta_alt = t->alpha[1];
	return 0;
}

int tisp_af_dn_params_refresh(int dev)
{
	struct af_pipe *af = af_get_pipe(dev);

	af->zones_written = false;
	tisp_af_params_transmit(af);
	tisp_af_params_refresh(af, af_tuning(tparamsN, dev), false);
	if (af->attr_set)
		tisp_af_set_attr_refresh(af);
	tisp_af_set_hardware_param(af);
	return 0;
}

int tisp_af_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, af_get_pipe(dev)->param, sizeof(struct tisp_af_param));
	*size = sizeof(struct tisp_af_param);
	return 0;
}

int tisp_af_param_array_set(int dev, const void *buf)
{
	struct af_pipe *af = af_get_pipe(dev);

	af->zones_written = false;
	tisp_af_params_refresh(af, buf, false);
	tisp_af_set_hardware_param(af);
	return 0;
}

/* the total gain has changed (log2, .16) */
static void af_tg_update(struct af_pipe *af, u32 gain)
{
	af->shift = tisp_simple_intp_int16(gain >> 16, gain & 0xffff, af->weights->shift);
}

void tisp_af_main_tg_update(u64 gain)
{
	af_tg_update(&af_pipes[TISP_MAIN], gain);
}

void tisp_af_sec_tg_update(u64 gain)
{
	af_tg_update(&af_pipes[TISP_SEC], gain);
}

void tisp_af_get_statis_info(int dev, void *zones)
{
	memcpy(zones, &af_get_pipe(dev)->statis, sizeof(struct tisp_af_statis));
}

/* the zones' weights go into all the tuning sets, so that they stay */
void tisp_af_set_weight(int dev, const u8 *weight)
{
	struct tisp_tuning *const sets[] = { tparamsN[dev], tparams_day[dev], tparams_night[dev] };
	struct af_pipe *af = af_get_pipe(dev);
	int i, n;

	af->zones_written = false;
	for (i = 0; i < ARRAY_SIZE(sets); i++) {
		struct tisp_af_param *p = (void *)sets[i]->af;

		for (n = 0; n < ARRAY_SIZE(p->weights); n++)
			memcpy(p->weights[n].zone, weight, AF_ZONES);
	}
	tisp_af_params_refresh(af, af_tuning(tparamsN, dev), false);
	tisp_af_set_hardware_param(af);
}

void tisp_af_get_weight(int dev, u8 *weight)
{
	const struct tisp_af_param *p = af_tuning(tparamsN, dev);

	memcpy(weight, p->weights[0].zone, AF_ZONES);
}

void tisp_af_get_metric(int dev, u32 *fv, u32 *fv_alt, u8 *frame_num, u32 *wl, u32 *wh)
{
	const struct af_pipe *af = af_get_pipe(dev);
	const struct tisp_af_param *p = af->param;
	u32 shift = af->attr.metrics_shift;

	*fv = p->fv >> shift;
	*fv_alt = p->fv_alt >> shift;
	*frame_num = af->frame_num;
	*wl = p->fv_pair[0] >> shift;
	*wh = p->fv_pair[1] >> shift;
}
