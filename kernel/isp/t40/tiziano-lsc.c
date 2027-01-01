/*
 * T40 lens shading correction: a grid of gains for the corners of the picture.
 * There is a grid for each of three light colours, mixed by the colour
 * temperature of the white balance; its strength follows the gain.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-lens.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

/* registers */
#define LSC_REG(dev)		(0x3000 + (dev) * 0x80)
#define LSC_MESH_SIZE		0x00
#define LSC_SCALE		0x04
#define LSC_CONFIG_A		0x08
#define LSC_CONFIG_B		0x0c
#define LSC_STRENGTH		0x10

/* the grid's memory: a control and a data register */
#define LSC_LUT(dev)		(0x50020 + (dev) * 0x10)
#define LSC_LUT_DATA		0x4
#define LSC_LUT_BEGIN		0x101
#define LSC_LUT_END		0x102	/* | (points - 1) << 16 */

#define LSC_LUT_NUM		(TISP_LSC_LUT_SIZE / 4)
#define LSC_CT_STEP		300	/* smaller changes don't change a mixed grid */

/* the grids in the parameters: for warm, middle and cold light */
enum { LSC_A, LSC_T, LSC_D, LSC_LUTS };

struct lsc_fade {
	u16 enable;
	u16 low;
	u16 high;
	u16 reserved;
};

/* the parameters, as in the tuning file */
struct lsc_param {
	u16 scale;
	u16 lut_stride;
	u16 mesh_size[2];
	struct lsc_fade fade[2];
	struct lsc_mode {
		u16 strength[2][LENS_GAIN_POINTS];
		u16 mean_en[2];
	} mode[2];				/* normal and WDR */
	u16 lut_num;				/* points of the grids, a multiple of 3 */
	u16 ct_points[4];			/* the colour temperatures, see lsc_ct_part() */
	u16 reserved0;
	u8 reserved1[4][0x28];
	u32 lut[LSC_LUTS][LSC_LUT_NUM];		/* two values of 12 bits each */
};

struct lsc_state {
	u8 ct_part;				/* the range the colour temperature is in */
	u8 last_part;
	u8 force;				/* write the grid in any case */
	u16 ct;
	u16 last_ct;				/* the grid's */
	u32 gain;
	u32 last_gain;				/* the strength's */
	u32 gain_step;				/* smaller changes don't change the strength */
	u8 wdr;
	struct lsc_param *param;
};

#define LSC_STATE_INIT {	\
	.last_part = 5,		\
	.force = 1,		\
	.ct = 6000,		\
	.last_ct = 2000,	\
	.last_gain = 0xffffffff,\
	.gain_step = 0x199a,	\
}

static struct lsc_state lsc_state[TISP_PIPE_NUM] = { LSC_STATE_INIT, LSC_STATE_INIT };
static u32 lsc_ct[TISP_PIPE_NUM];	/* at the last tisp_lsc_set_hardware_param_reg() */

static inline int lsc_pipe(int dev)
{
	return dev != 0;
}

static void lsc_set_strength(int pipe)
{
	const struct lsc_state *s = &lsc_state[pipe];
	const struct lsc_mode *mode = &s->param->mode[s->wdr != 0];
	u32 low, high;

	low = tisp_simple_intp_int16(s->gain >> 16, s->gain & 0xffff, mode->strength[0]);
	high = tisp_simple_intp_int16(s->gain >> 16, s->gain & 0xffff, mode->strength[1]);
	system_reg_write(LSC_REG(pipe) + LSC_STRENGTH, high << 16 | low);
}

/*
 * The range of a colour temperature. The even ones use one grid: 0 the cold,
 * 2 the middle, 4 the warm light's; the odd ones are the ranges between them.
 */
static int lsc_ct_part(const struct lsc_param *p, u32 ct)
{
	int part;

	for (part = 0; part < 4; part++)
		if (ct > p->ct_points[3 - part])
			break;
	return part;
}

/* both 12-bit halves of a point, between y0 at x0 and y1 at x1 */
static u32 lsc_mix(u32 x, u32 x1, u32 x0, u32 y1, u32 y0)
{
	u32 dx = x1 - x0;
	u32 h0 = y0 >> 12, l0 = y0 & 0xfff;
	u32 high = (dx * h0 + ((y1 >> 12) - h0) * (x - x0)) / dx;
	u32 low = (dx * l0 + ((y1 & 0xfff) - l0) * (x - x0)) / dx;

	return high << 12 | low;
}

static u32 lsc_lut_point(const struct lsc_state *s, int i)
{
	const struct lsc_param *p = s->param;
	const u16 *point = p->ct_points;

	switch (s->ct_part) {
	case 0:
		return p->lut[LSC_D][i];
	case 1:
		return lsc_mix(s->ct, point[3], point[2], p->lut[LSC_D][i], p->lut[LSC_T][i]);
	case 2:
		return p->lut[LSC_T][i];
	case 3:
		return lsc_mix(s->ct, point[1], point[0], p->lut[LSC_T][i], p->lut[LSC_A][i]);
	default:
		return p->lut[LSC_A][i];
	}
}

/* writes the grid if the colour temperature needs another one */
static void lsc_set_lut(int pipe)
{
	struct lsc_state *s = &lsc_state[pipe];
	u32 ctl = LSC_LUT(pipe), data = ctl + LSC_LUT_DATA, num = s->param->lut_num, i;
	int change;

	s->ct_part = lsc_ct_part(s->param, s->ct);
	if (s->ct_part & 1)
		change = abs(s->ct - s->last_ct) >= LSC_CT_STEP;
	else
		change = s->ct_part != s->last_part;

	if (change || s->force) {
		s->last_ct = s->ct;
		s->force = 0;

		system_reg_write(ctl, LSC_LUT_BEGIN);
		/* three points of 24 bits, packed; the original read on behind the grid */
		for (i = 0; i < min_t(u32, num, LSC_LUT_NUM); i += 3) {
			u32 p0 = lsc_lut_point(s, i);
			u32 p1 = lsc_lut_point(s, i + 1);
			u32 p2 = lsc_lut_point(s, i + 2);

			system_reg_write(data, p1 << 24 | p0);
			system_reg_write(data, p2 << 16 | p1 >> 8);
			system_reg_write(data, p2 >> 16);
		}
		system_reg_write(ctl, (num - 1) << 16 | LSC_LUT_END);
	}
	s->last_part = s->ct_part;
}

static void lsc_set_fade(u32 reg, const struct lsc_fade *f)
{
	u32 low = f->high, slope = 0x100;

	if (f->low < f->high) {
		low = f->low;
		slope = (0x400 / (f->high - f->low)) & 0xffff;
	}
	system_reg_write(reg, f->enable << 31 | f->high << 8 | low | slope << 16);
}

static void lsc_set_hardware_param(int pipe)
{
	const struct lsc_state *s = &lsc_state[pipe];
	const struct lsc_param *p = s->param;
	u32 reg = LSC_REG(pipe);

	system_reg_write(reg + LSC_MESH_SIZE, p->mesh_size[1] << 16 | p->mesh_size[0]);
	system_reg_write(reg + LSC_SCALE,
			 p->mode[s->wdr != 0].mean_en[0] << 15 | p->lut_stride << 16 | p->scale);
	lsc_set_fade(reg + LSC_CONFIG_A, &p->fade[0]);
	lsc_set_fade(reg + LSC_CONFIG_B, &p->fade[1]);
	lsc_set_strength(pipe);
	lsc_set_lut(pipe);
}

static void lsc_load(int pipe)
{
	memcpy(lsc_state[pipe].param, tparamsN[pipe]->lsc, sizeof(struct lsc_param));
	lsc_set_hardware_param(pipe);
}

static int lsc_init(int pipe)
{
	BUILD_BUG_ON(offsetof(struct lsc_param, lut) != TISP_LSC_HEAD_SIZE);
	BUILD_BUG_ON(sizeof(struct lsc_param) != TISP_LSC_PARAM_SIZE);

	lsc_state[pipe].param = private_vmalloc(sizeof(struct lsc_param));
	if (!lsc_state[pipe].param)	/* the original did not look */
		return -ENOMEM;
	lsc_load(pipe);
	return 0;
}

int tisp_lsc_main_init(void)
{
	return lsc_init(TISP_MAIN);
}

int tisp_lsc_sec_init(void)
{
	return lsc_init(TISP_SEC);
}

static int lsc_deinit(int pipe)
{
	if (lsc_state[pipe].param) {
		private_vfree(lsc_state[pipe].param);
		lsc_state[pipe].param = NULL;
	}
	return 0;
}

int tisp_lsc_main_deinit(void)
{
	return lsc_deinit(TISP_MAIN);
}

int tisp_lsc_sec_deinit(void)
{
	return lsc_deinit(TISP_SEC);
}

int tisp_lsc_dn_params_refresh(int dev)
{
	int pipe = lsc_pipe(dev);

	lsc_state[pipe].force = 1;
	lsc_load(pipe);
	return 0;
}

int tisp_lsc_wdr_en(int dev, int enable)
{
	int pipe = lsc_pipe(dev);

	lsc_state[pipe].wdr = enable;
	lsc_state[pipe].force = 1;
	/* without parameters only remember it; the original used them anyway */
	if (lsc_state[pipe].param)
		lsc_set_hardware_param(pipe);
	return 0;
}

int tisp_lsc_main_ct_update(u64 ct)
{
	lsc_state[TISP_MAIN].ct = ct;
	return 0;
}

int tisp_lsc_sec_ct_update(u64 ct)
{
	lsc_state[TISP_SEC].ct = ct;
	return 0;
}

static int lsc_gain_update(int pipe, u64 gain)
{
	struct lsc_state *s = &lsc_state[pipe];
	u64 diff = gain > s->last_gain ? gain - s->last_gain : s->last_gain - gain;

	s->gain = gain;
	/* the original used the parameters even after they were freed */
	if (diff >= s->gain_step && s->param) {
		s->last_gain = gain;
		lsc_set_strength(pipe);
	}
	return 0;
}

int tisp_lsc_main_gain_update(u64 gain)
{
	return lsc_gain_update(TISP_MAIN, gain);
}

int tisp_lsc_sec_gain_update(u64 gain)
{
	return lsc_gain_update(TISP_SEC, gain);
}

void tisp_lsc_set_hardware_param_reg(int dev)
{
	int pipe = lsc_pipe(dev);

	if (lsc_state[pipe].param && lsc_ct[pipe] != lsc_state[pipe].ct) {
		lsc_set_lut(pipe);
		lsc_ct[pipe] = lsc_state[pipe].ct;
	}
}

int tisp_lsc_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, lsc_state[lsc_pipe(dev)].param, TISP_LSC_HEAD_SIZE);
	*size = TISP_LSC_HEAD_SIZE;
	return 0;
}

int tisp_lsc_param_array_set(int dev, int part, const void *buf)
{
	int pipe = lsc_pipe(dev);
	struct lsc_param *p = lsc_state[pipe].param;

	if (part == 0)
		memcpy(p, buf, TISP_LSC_HEAD_SIZE);
	else if (part >= 1 && part <= LSC_LUTS)
		memcpy(p->lut[part - 1], buf, TISP_LSC_LUT_SIZE);
	else
		isp_printf(ISP_WARNING_LEVEL, "lsc id error !!! \n");
	lsc_state[pipe].force = 1;
	lsc_set_hardware_param(pipe);
	return 0;
}

void lsc_remove(void)
{
	lsc_ct[TISP_MAIN] = 0;
	lsc_ct[TISP_SEC] = 0;
}
