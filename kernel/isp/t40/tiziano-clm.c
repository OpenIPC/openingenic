/*
 * Hue and saturation tables by colour temperature (clm).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"

#define CLM_CTRL(dev)	(0x12000 + (dev) * 0x80)
#define CLM_EDGE(dev)	(0x12004 + (dev) * 0x80)

/* four memories with the packed tables, each written through a control and a data register */
#define CLM_RAM(dev, i)	(0x500c0 + (dev) * 0x10 + (i) * 0x20)
#define CLM_RAM_DATA	0x04
#define CLM_RAM_NUM	4	/* two copies for the hue, two for the saturation */

#define CLM_ROWS	30
#define CLM_COLS	35
#define CLM_NUM		(CLM_ROWS * CLM_COLS)
#define CLM_REG_NUM	(CLM_NUM / 5 * 2)	/* 5 values in 2 registers */
#define CLM_LIGHTS	3

/* a light's own table holds this far around its colour temperature */
#define CLM_CT_DELTA	100

/* The tuning parameters: tables for the lights d (daylight), t and a (incandescent). */
struct clm_day {
	u16 edge[CLM_LIGHTS];
	s8 h_d[CLM_NUM];
	s16 s_d[CLM_NUM];
};

struct clm_lights {
	s8 h_t[CLM_NUM];
	s8 h_a[CLM_NUM];
	s16 s_t[CLM_NUM];
	s16 s_a[CLM_NUM];
};

struct clm_tuning {
	struct clm_day day_linear, day_wdr;
	struct clm_lights lights_linear, lights_wdr;
	u16 ct_list_linear[CLM_LIGHTS];		/* d, t and a: falling */
	u16 ct_list_wdr[CLM_LIGHTS];
};

/* the state */
struct clm_inter {
	u32 h_reg[CLM_REG_NUM];
	u32 s_reg[CLM_REG_NUM];
	s8 h[CLM_NUM];
	s16 s[CLM_NUM];
	u16 edge;
	u32 ct_range[4];	/* where the lights' own tables end: a, t (both sides), d */
	int part;		/* 0, 2 and 4 are at the lights d, t and a, 1 and 3 between them */
	int part_old;
	u32 ct;
	u32 ct_old;
	u8 force;
	u8 wdr;
};

/* a pipe: its state and the tables in use */
struct clm_pipe {
	struct clm_inter *inter;
	const struct clm_day *day;
	const struct clm_lights *lights;
	const u16 *ct_list;
};

static struct clm_inter stMainClmInterOri = { .ct = 5000, .ct_old = 5000, .force = 1 };
static struct clm_inter stSecClmInterOri = { .ct = 5000, .ct_old = 5000, .force = 1 };
static struct clm_tuning *stMainClmOuter;
static struct clm_tuning *stSecClmOuter;
static struct clm_pipe clm_pipe[2];

void tisp_clm_params_transmit(struct clm_pipe *pipe, const struct clm_tuning *tuning,
			      struct clm_inter *inter)
{
	pipe->inter = inter;
	pipe->day = inter->wdr ? &tuning->day_wdr : &tuning->day_linear;
	pipe->lights = inter->wdr ? &tuning->lights_wdr : &tuning->lights_linear;
	pipe->ct_list = inter->wdr ? tuning->ct_list_wdr : tuning->ct_list_linear;
}

static int clm_deinit(struct clm_tuning **tuning)
{
	if (*tuning) {
		private_vfree(*tuning);
		*tuning = NULL;
	}

	return 0;
}

int tisp_clm_main_deinit(void)
{
	return clm_deinit(&stMainClmOuter);
}

int tisp_clm_sec_deinit(void)
{
	return clm_deinit(&stSecClmOuter);
}

int tisp_clm_params_refresh(struct clm_pipe *pipe, struct clm_tuning *dst,
			    const struct clm_tuning *src)
{
	memcpy(dst, src, sizeof(*dst));

	return 0;
}

int system_reg_write_clm_trig(int enable, int dev)
{
	if (enable != 1)
		return 1;

	return system_reg_write(CLM_CTRL(dev), 1);
}

/* packs the tables: 7 bits for each hue, 9 for each saturation */
void clm_lut2reg(struct clm_pipe *pipe, u32 *s_reg, u32 *h_reg)
{
	const u8 *h = (const u8 *)pipe->inter->h;
	const u16 *s = (const u16 *)pipe->inter->s;
	int i;

	for (i = 0; i < CLM_REG_NUM; i += 2) {
		s_reg[i] = (s[0] & 0x1ff) | (s[1] & 0x1ff) << 9 | (s[2] & 0x1ff) << 18 |
			   s[3] << 27;
		s_reg[i + 1] = (s[3] & 0x1ff) >> 5 | (s[4] & 0x1ff) << 4;
		h_reg[i] = (h[0] & 0x7f) | (h[1] & 0x7f) << 7 | (h[2] & 0x7f) << 14 |
			   (h[3] & 0x7f) << 21 | h[4] << 28;
		h_reg[i + 1] = (h[4] & 0x7f) >> 4;
		s += 5;
		h += 5;
	}
}

static void clm_blend(struct clm_inter *inter, u32 x0, u32 x1, const s8 *h0, const s16 *s0,
		      const s8 *h1, const s16 *s1)
{
	int i;

	for (i = 0; i < CLM_NUM; i++) {
		inter->h[i] = tisp_line_at(inter->ct, x0, x1, h0[i], h1[i]);
		inter->s[i] = tisp_line_at(inter->ct, x0, x1, s0[i], s1[i]);
	}
}

static void clm_copy(struct clm_inter *inter, const s8 *h, const s16 *s)
{
	memcpy(inter->h, h, sizeof(inter->h));
	memcpy(inter->s, s, sizeof(inter->s));
}

/* the tables for the colour temperature */
void tisp_ct_clm_interpolation(struct clm_pipe *pipe)
{
	const struct clm_lights *l = pipe->lights;
	const struct clm_day *d = pipe->day;
	struct clm_inter *inter = pipe->inter;
	const u16 *list = pipe->ct_list;
	u32 *range = inter->ct_range;
	u32 ct = inter->ct;

	range[0] = list[2] + CLM_CT_DELTA;
	range[1] = list[1] - CLM_CT_DELTA;
	range[2] = list[1] + CLM_CT_DELTA;
	range[3] = list[0] - CLM_CT_DELTA;
	if (ct > range[3])
		inter->part = 0;
	else if (ct > range[2])
		inter->part = 1;
	else if (ct > range[1])
		inter->part = 2;
	else if (ct > range[0])
		inter->part = 3;
	else
		inter->part = 4;

	/* no change within the range of one light */
	if (!inter->force && inter->part == inter->part_old && !(inter->part & 1))
		return;
	inter->part_old = inter->part;

	switch (inter->part) {
	case 0:
		clm_copy(inter, d->h_d, d->s_d);
		break;
	case 1:
		clm_blend(inter, range[2], range[3], l->h_t, l->s_t, d->h_d, d->s_d);
		break;
	case 2:
		clm_copy(inter, l->h_t, l->s_t);
		break;
	case 3:
		clm_blend(inter, range[0], range[1], l->h_a, l->s_a, l->h_t, l->s_t);
		break;
	case 4:
		clm_copy(inter, l->h_a, l->s_a);
		break;
	}
	inter->edge = d->edge[inter->part == 0 ? 0 : inter->part == 4 ? 2 : 1];
	inter->force = 0;
}

/* computes and writes the tables for the current colour temperature */
int tisp_clm_set_params(struct clm_pipe *pipe, int dev)
{
	struct clm_inter *inter = pipe->inter;
	/* the hardware gets the value of the last time */
	u16 edge = inter->edge;
	int i;

	tisp_ct_clm_interpolation(pipe);
	system_reg_write(CLM_EDGE(dev), edge);
	system_reg_write_clm_trig(1, dev);
	clm_lut2reg(pipe, inter->s_reg, inter->h_reg);

	for (i = 0; i < CLM_RAM_NUM; i++)
		system_reg_write(CLM_RAM(dev, i), 0x101);
	for (i = 0; i < CLM_REG_NUM; i++) {
		system_reg_write(CLM_RAM(dev, 0) + CLM_RAM_DATA, inter->h_reg[i]);
		system_reg_write(CLM_RAM(dev, 1) + CLM_RAM_DATA, inter->h_reg[i]);
		system_reg_write(CLM_RAM(dev, 2) + CLM_RAM_DATA, inter->s_reg[i]);
		system_reg_write(CLM_RAM(dev, 3) + CLM_RAM_DATA, inter->s_reg[i]);
	}
	for (i = 0; i < CLM_RAM_NUM; i++)
		system_reg_write(CLM_RAM(dev, i), (CLM_REG_NUM - 1) << 16 | 0x102);

	return 0;
}

static struct clm_tuning *clm_outer(int dev)
{
	return dev ? stSecClmOuter : stMainClmOuter;
}

static struct clm_inter *clm_inter(int dev)
{
	return dev ? &stSecClmInterOri : &stMainClmInterOri;
}

static const struct clm_tuning *clm_tuned(int dev)
{
	return (const void *)tparamsN[dev]->clm;
}

static int clm_init(int dev, struct clm_tuning **tuning)
{
	*tuning = private_vmalloc(sizeof(**tuning));
	if (!*tuning)
		return -1;
	tisp_clm_params_transmit(&clm_pipe[dev], *tuning, clm_inter(dev));
	tisp_clm_params_refresh(&clm_pipe[dev], *tuning, clm_tuned(dev));

	return tisp_clm_set_params(&clm_pipe[dev], dev);
}

int tisp_clm_main_init(void)
{
	return clm_init(0, &stMainClmOuter);
}

int tisp_clm_sec_init(void)
{
	return clm_init(1, &stSecClmOuter);
}

int tisp_clm_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, clm_outer(dev), sizeof(struct clm_tuning));
	*size = sizeof(struct clm_tuning);

	return 0;
}

int tisp_clm_param_array_set(int dev, const void *buf)
{
	clm_pipe[dev].inter->force = 1;
	tisp_clm_params_refresh(&clm_pipe[dev], clm_outer(dev), buf);

	return tisp_clm_set_params(&clm_pipe[dev], dev);
}

int tisp_clm_dn_params_refresh(int dev)
{
	struct clm_pipe *pipe = &clm_pipe[dev];

	pipe->inter->force = 1;
	tisp_clm_params_transmit(pipe, clm_outer(dev), clm_inter(dev));
	tisp_clm_params_refresh(pipe, clm_outer(dev), clm_tuned(dev));

	return tisp_clm_set_params(pipe, dev);
}

int tisp_clm_wdr_en(int dev, int enable)
{
	struct clm_pipe *pipe = &clm_pipe[dev];

	pipe->inter->wdr = enable;
	pipe->inter->force = 1;
	tisp_clm_params_transmit(pipe, clm_outer(dev), clm_inter(dev));

	return tisp_clm_set_params(pipe, dev);
}

/* only noted here: tisp_clm_set_hardware_param_reg() writes the tables */
int tisp_clm_ct_update(int dev, u64 ct)
{
	clm_inter(dev)->ct = ct;

	return 0;
}

void tisp_clm_set_hardware_param_reg(int dev)
{
	struct clm_inter *inter = clm_inter(dev);

	if (tiz_absdiff(inter->ct, inter->ct_old) > CLM_CT_DELTA) {
		tisp_clm_set_params(&clm_pipe[dev], dev);
		inter->ct_old = inter->ct;
	}
}
