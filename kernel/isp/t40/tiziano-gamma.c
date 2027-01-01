/*
 * Gamma correction.  The curve is the tuning file's, one of our own or the
 * user's; in the dark it is blended with a straight line.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-core.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"

/* the lookup tables of the three colours */
#define GAMMA_CHANNEL_NUM	3
#define GAMMA_CTL(dev, i)	(0x50040 + (dev) * 0x10 + (i) * 0x20)
#define GAMMA_DATA(dev, i)	(GAMMA_CTL(dev, i) + 4)
#define GAMMA_LOAD		0x101
#define GAMMA_LOAD_END		0x7f0102

#define GAMMA_POINTS		129
#define GAMMA_EV_POINTS		10

#define GAMMA_STRENGTH_FULL	255

/* smaller changes of the exposure are ignored */
#define GAMMA_EV_STEP		100

enum {
	GAMMA_TUNED,		/* tisp_gamma_attr.type */
	GAMMA_SRGB,
	GAMMA_HDR,
	GAMMA_USER,
};

/* as in the tuning file */
struct gamma_params {
	u16 lut[GAMMA_POINTS];
	u16 wdr_lut[GAMMA_POINTS];
	u32 ev[GAMMA_EV_POINTS];
	u8 strength[GAMMA_EV_POINTS];	/* at these exposures */
	u8 reserved0[2];
	u32 wdr_ev[GAMMA_EV_POINTS];
	u8 wdr_strength[GAMMA_EV_POINTS];
	u8 reserved1[2];
};

struct gamma_state {
	struct gamma_params *params;
	/* the ones of the mode in use */
	const u16 *lut;
	const u32 *ev_list;
	const u8 *strength_list;
	u32 ev;
	u8 strength;
	u8 last_strength;
	u8 type;
	u8 wdr_en;
	u16 user_lut[GAMMA_POINTS];
};

#define GAMMA_CURVE {							\
	0, 144, 288, 412, 526, 625, 714, 796, 871, 941,			\
	1007, 1070, 1129, 1186, 1240, 1293, 1343, 1392, 1440, 1486,	\
	1530, 1574, 1616, 1657, 1697, 1737, 1775, 1813, 1850, 1886,	\
	1922, 1957, 1991, 2025, 2058, 2091, 2123, 2155, 2186, 2217,	\
	2247, 2277, 2306, 2336, 2364, 2393, 2421, 2449, 2476, 2503,	\
	2530, 2557, 2583, 2609, 2635, 2660, 2685, 2710, 2735, 2760,	\
	2784, 2808, 2832, 2855, 2879, 2902, 2925, 2948, 2970, 2993,	\
	3015, 3037, 3059, 3081, 3103, 3124, 3146, 3167, 3188, 3209,	\
	3229, 3250, 3270, 3291, 3311, 3331, 3351, 3371, 3390, 3410,	\
	3429, 3449, 3468, 3487, 3506, 3525, 3543, 3562, 3581, 3599,	\
	3617, 3636, 3654, 3672, 3690, 3708, 3725, 3743, 3761, 3778,	\
	3795, 3813, 3830, 3847, 3864, 3881, 3898, 3915, 3932, 3948,	\
	3965, 3981, 3998, 4014, 4031, 4047, 4063, 4079, 4095,		\
}

static const u16 gamma_srgb[GAMMA_POINTS] = GAMMA_CURVE;
static const u16 gamma_hdr[GAMMA_POINTS] = GAMMA_CURVE;

static struct gamma_state gamma_state[TIZ_PIPE_NUM] = {
	[0 ... TIZ_PIPE_NUM - 1] = {
		.ev = 100,
		.strength = GAMMA_STRENGTH_FULL,
		.last_strength = GAMMA_STRENGTH_FULL,
		.user_lut = GAMMA_CURVE,
	},
};

/*
 * The second device's table is only written in its interrupt: the values, and
 * how often they are still to be written.
 */
static u32 reg_gamma[GAMMA_POINTS - 1];
static int reg_write;

static void gamma_write_ctl(int dev, u32 value)
{
	int i;

	for (i = 0; i < GAMMA_CHANNEL_NUM; i++)
		system_reg_write(GAMMA_CTL(dev, i), value);
}

static void gamma_write_data(int dev, u32 value)
{
	int i;

	for (i = 0; i < GAMMA_CHANNEL_NUM; i++)
		system_reg_write(GAMMA_DATA(dev, i), value);
}

/* called in the interrupt */
void tisp_gamma_set_hardware_param_reg(int dev)
{
	int i;

	if (dev != TISP_SEC || reg_write <= 0)
		return;

	gamma_write_ctl(dev, GAMMA_LOAD);
	for (i = 0; i < ARRAY_SIZE(reg_gamma); i++)
		gamma_write_data(dev, reg_gamma[i]);
	gamma_write_ctl(dev, GAMMA_LOAD_END);
	reg_write--;
}

/* a point of the curve, blended with the line */
static u32 gamma_point(const struct gamma_state *g, int i)
{
	int line = min(i * 32, 4095);

	if (g->strength == GAMMA_STRENGTH_FULL)
		return g->lut[i];

	return ((g->lut[i] - line) * g->strength + line * 255) / 255 & 0xfff;
}

void tisp_gamma_set_hardware_param(int dev)
{
	const struct gamma_state *g = &gamma_state[dev];
	u32 value;
	int i;

	if (dev == TISP_MAIN)
		gamma_write_ctl(dev, GAMMA_LOAD);
	for (i = 0; i < GAMMA_POINTS - 1; i++) {
		value = gamma_point(g, i) | gamma_point(g, i + 1) << 12;
		if (dev == TISP_MAIN)
			gamma_write_data(dev, value);
		else
			reg_gamma[i] = value;
	}
	if (dev == TISP_MAIN)
		gamma_write_ctl(dev, GAMMA_LOAD_END);
	else
		reg_write++;
}

/* the strength at the current exposure */
void tisp_gamma_stren_inter(struct gamma_state *g)
{
	const u32 *ev = g->ev_list;
	const u8 *strength = g->strength_list;
	int i;

	if (g->ev <= ev[0]) {
		g->strength = strength[0];
		return;
	}
	if (g->ev >= ev[GAMMA_EV_POINTS - 1]) {
		g->strength = strength[GAMMA_EV_POINTS - 1];
		return;
	}

	for (i = 0; i < GAMMA_EV_POINTS - 1; i++) {
		u32 offset = g->ev - ev[i];
		u32 range = ev[i + 1] - ev[i];

		if (g->ev <= ev[i] || g->ev > ev[i + 1])
			continue;
		if (strength[i + 1] < strength[i])
			g->strength = strength[i] -
				      (strength[i] - strength[i + 1]) * offset / range;
		else
			g->strength = strength[i] +
				      (strength[i + 1] - strength[i]) * offset / range;
		return;
	}
}

/* use the tables of the mode */
void tisp_gamma_params_transmit(struct gamma_state *g)
{
	const struct gamma_params *p = g->params;

	g->lut = g->wdr_en ? p->wdr_lut : p->lut;
	g->ev_list = g->wdr_en ? p->wdr_ev : p->ev;
	g->strength_list = g->wdr_en ? p->wdr_strength : p->strength;
}

/* take over parameters, the curves only if the user didn't choose another one */
int tisp_gamma_params_refresh(struct gamma_state *g, const struct gamma_params *src)
{
	struct gamma_params *p = g->params;
	const u16 *lut = NULL;

	switch (g->type) {
	case GAMMA_SRGB:
		lut = gamma_srgb;
		break;
	case GAMMA_HDR:
		lut = gamma_hdr;
		break;
	case GAMMA_USER:
		lut = g->user_lut;
		break;
	}

	memcpy(p->lut, lut ?: src->lut, sizeof(p->lut));
	memcpy(p->wdr_lut, lut ?: src->wdr_lut, sizeof(p->wdr_lut));
	memcpy(p->ev, src->ev, sizeof(p->ev));
	memcpy(p->strength, src->strength, sizeof(p->strength));
	memcpy(p->wdr_ev, src->wdr_ev, sizeof(p->wdr_ev));
	memcpy(p->wdr_strength, src->wdr_strength, sizeof(p->wdr_strength));

	return 0;
}

static void gamma_update(int dev, const struct gamma_params *params)
{
	struct gamma_state *g = &gamma_state[dev];

	tisp_gamma_params_refresh(g, params);
	tisp_gamma_stren_inter(g);
	tisp_gamma_set_hardware_param(dev);
}

static const struct gamma_params *gamma_tuned(int dev)
{
	return (const void *)tparamsN[dev]->gamma;
}

static int gamma_init(int dev)
{
	struct gamma_state *g = &gamma_state[dev];

	BUILD_BUG_ON(sizeof(struct gamma_params) != TISP_GAMMA_PARAM_SIZE);

	g->params = private_kmalloc(sizeof(*g->params), GFP_KERNEL);
	if (!g->params)
		return -ENOMEM;
	memset(g->params, 0, sizeof(*g->params));

	tisp_gamma_params_transmit(g);
	gamma_update(dev, gamma_tuned(dev));

	return 0;
}

static int gamma_deinit(int dev)
{
	if (gamma_state[dev].params) {
		private_kfree(gamma_state[dev].params);
		gamma_state[dev].params = NULL;
	}

	return 0;
}

int tisp_gamma_main_init(void)
{
	return gamma_init(TISP_MAIN);
}

int tisp_gamma_sec_init(void)
{
	return gamma_init(TISP_SEC);
}

int tisp_gamma_main_deinit(void)
{
	return gamma_deinit(TISP_MAIN);
}

int tisp_gamma_sec_deinit(void)
{
	return gamma_deinit(TISP_SEC);
}

int tisp_gamma_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, gamma_state[dev].params, sizeof(struct gamma_params));
	*size = sizeof(struct gamma_params);

	return 0;
}

int tisp_gamma_param_array_set(int dev, const void *buf)
{
	struct gamma_state *g = &gamma_state[dev];
	const struct gamma_params *params = buf;

	if (g->type == GAMMA_USER)
		memcpy(g->user_lut, g->wdr_en ? params->wdr_lut : params->lut,
		       sizeof(g->user_lut));
	gamma_update(dev, params);

	return 0;
}

void tisp_gamma_get_attr(int dev, struct tisp_gamma_attr *attr)
{
	memcpy(attr->lut, gamma_state[dev].user_lut, sizeof(attr->lut));
	attr->type = gamma_state[dev].type;
}

void tisp_gamma_set_attr(int dev, const struct tisp_gamma_attr *attr)
{
	struct gamma_state *g = &gamma_state[dev];

	g->type = attr->type;
	if (attr->type == GAMMA_USER)
		memcpy(g->user_lut, attr->lut, sizeof(g->user_lut));
	gamma_update(dev, gamma_tuned(dev));
}

int tisp_gamma_wdr_en(int dev, int enable)
{
	struct gamma_state *g = &gamma_state[dev];

	g->wdr_en = enable;
	tisp_gamma_params_transmit(g);
	tisp_gamma_stren_inter(g);
	tisp_gamma_set_hardware_param(dev);

	return 0;
}

/* another set of tuning parameters is in use */
int tisp_gamma_dn_params_refresh(int dev)
{
	tisp_gamma_params_transmit(&gamma_state[dev]);
	gamma_update(dev, gamma_tuned(dev));

	return 0;
}

/* a new exposure value */
int tisp_gamma_ev_stren(int dev, u64 ev)
{
	struct gamma_state *g = &gamma_state[dev];
	u32 value = ev >> 10;

	if (tiz_absdiff(value, g->ev) <= GAMMA_EV_STEP)
		return 0;

	g->ev = value;
	tisp_gamma_stren_inter(g);
	if (g->last_strength != g->strength) {
		g->last_strength = g->strength;
		tisp_gamma_set_hardware_param(dev);
	}

	return 0;
}

/* at module exit */
void gamma_remove(void)
{
	reg_write = 0;
}
