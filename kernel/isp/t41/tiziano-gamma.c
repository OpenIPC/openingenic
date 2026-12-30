/*
 * Gamma correction.  The curve is the tuning file's, one of our own or the
 * user's; in the dark the tuned one is blended with a straight line.  Infrared
 * pictures have a curve of their own.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-core.h"
#include "tiziano-modules.h"

#define GAMMA_VERSION		0x328

/* the lookup tables of the three colours, and the one for infrared */
#define GAMMA_CTL_1		0x50040
#define GAMMA_CTL_2		0x50060
#define GAMMA_CTL_3		0x50080
#define GAMMA_CTL_IR		0x50280
#define GAMMA_DATA(ctl)		((ctl) + 4)
#define GAMMA_LOAD		0x101
#define GAMMA_LOAD_END		0x7f0102

#define GAMMA_MAX		4095

#define GAMMA_STRENGTH_FULL	255

enum gamma_type {
	GAMMA_TUNED,
	GAMMA_SRGB,
	GAMMA_REC709,
	GAMMA_HDR,
	GAMMA_USER,
};

/* the user's settings */
struct gamma_attr {
	u32 type;		/* enum gamma_type */
	u16 lut[GAMMA_POINTS];
};

struct gamma_info {
	struct gamma_params *params;	/* the ones in use */
	struct gamma_attr rgb_attr;
	struct gamma_attr ir_attr;
	u32 ev;
	u32 strength;
	/* what the hardware has */
	u16 rgb_lut[GAMMA_POINTS];
	u16 ir_lut[GAMMA_POINTS];
	u8 rgb_manual;		/* the curve is not the tuned one */
};

static struct gamma_info *gamma_info[TISP_PIPE_NUM];

const u16 static_srgb_gamma[GAMMA_POINTS] = {
	0, 347, 538, 679, 794, 894, 982, 1062, 1136, 1204,
	1268, 1329, 1386, 1441, 1493, 1543, 1591, 1638, 1683, 1726,
	1768, 1809, 1849, 1888, 1926, 1962, 1998, 2034, 2068, 2102,
	2135, 2168, 2199, 2231, 2261, 2292, 2321, 2351, 2379, 2408,
	2436, 2463, 2490, 2517, 2543, 2570, 2595, 2621, 2646, 2670,
	2695, 2719, 2743, 2767, 2790, 2813, 2836, 2859, 2881, 2903,
	2925, 2947, 2969, 2990, 3011, 3032, 3053, 3074, 3094, 3114,
	3134, 3154, 3174, 3194, 3213, 3232, 3252, 3271, 3289, 3308,
	3327, 3345, 3363, 3382, 3400, 3418, 3435, 3453, 3471, 3488,
	3505, 3523, 3540, 3557, 3574, 3590, 3607, 3624, 3640, 3656,
	3673, 3689, 3705, 3721, 3737, 3753, 3769, 3784, 3800, 3815,
	3831, 3846, 3861, 3876, 3891, 3906, 3921, 3936, 3951, 3966,
	3980, 3995, 4009, 4024, 4038, 4053, 4067, 4081, 4095,
};

const u16 static_rec709_gamma[GAMMA_POINTS] = {
	0, 144, 288, 426, 541, 641, 730, 812, 887, 957,
	1024, 1086, 1146, 1203, 1257, 1310, 1360, 1409, 1456, 1502,
	1547, 1590, 1632, 1673, 1713, 1753, 1791, 1829, 1866, 1902,
	1937, 1972, 2006, 2040, 2073, 2106, 2138, 2169, 2200, 2231,
	2261, 2291, 2320, 2349, 2378, 2406, 2434, 2462, 2489, 2516,
	2543, 2569, 2595, 2621, 2647, 2672, 2697, 2722, 2746, 2771,
	2795, 2819, 2842, 2866, 2889, 2912, 2935, 2958, 2980, 3003,
	3025, 3047, 3068, 3090, 3112, 3133, 3154, 3175, 3196, 3217,
	3237, 3257, 3278, 3298, 3318, 3338, 3358, 3377, 3397, 3416,
	3435, 3454, 3474, 3492, 3511, 3530, 3549, 3567, 3585, 3604,
	3622, 3640, 3658, 3676, 3694, 3711, 3729, 3746, 3764, 3781,
	3798, 3815, 3833, 3850, 3866, 3883, 3900, 3917, 3933, 3950,
	3966, 3983, 3999, 4015, 4031, 4047, 4063, 4079, 4095,
};

const u16 static_hdr_gamma[GAMMA_POINTS] = {
	0, 144, 288, 412, 526, 625, 714, 796, 871, 941,
	1007, 1070, 1129, 1186, 1240, 1293, 1343, 1392, 1440, 1486,
	1530, 1574, 1616, 1657, 1697, 1737, 1775, 1813, 1850, 1886,
	1922, 1957, 1991, 2025, 2058, 2091, 2123, 2155, 2186, 2217,
	2247, 2277, 2306, 2336, 2364, 2393, 2421, 2449, 2476, 2503,
	2530, 2557, 2583, 2609, 2635, 2660, 2685, 2710, 2735, 2760,
	2784, 2808, 2832, 2855, 2879, 2902, 2925, 2948, 2970, 2993,
	3015, 3037, 3059, 3081, 3103, 3124, 3146, 3167, 3188, 3209,
	3229, 3250, 3270, 3291, 3311, 3331, 3351, 3371, 3390, 3410,
	3429, 3449, 3468, 3487, 3506, 3525, 3543, 3562, 3581, 3599,
	3617, 3636, 3654, 3672, 3690, 3708, 3725, 3743, 3761, 3778,
	3795, 3813, 3830, 3847, 3864, 3881, 3898, 3915, 3932, 3948,
	3965, 3981, 3998, 4014, 4031, 4047, 4063, 4079, 4095,
};

int tisp_gamma_pm_get_regsize(int dev, u32 *num)
{
	return 0;
}

int tisp_gamma_pm_suspend(int dev, u32 **buf)
{
	return 0;
}

/* two points of a curve in each word */
static u32 gamma_pair(const u16 *lut, int i)
{
	return (lut[i] & 0xfff) | (lut[i + 1] & 0xfff) << 12;
}

int tisp_gamma_write_lut_rgb(int dev)
{
	const u16 *lut = gamma_info[dev]->rgb_lut;
	int i;

	system_reg_write(GAMMA_CTL_1, GAMMA_LOAD);
	system_reg_write(GAMMA_CTL_3, GAMMA_LOAD);
	system_reg_write(GAMMA_CTL_2, GAMMA_LOAD);
	for (i = 0; i < GAMMA_POINTS - 1; i++) {
		system_reg_write(GAMMA_DATA(GAMMA_CTL_1), gamma_pair(lut, i));
		system_reg_write(GAMMA_DATA(GAMMA_CTL_3), gamma_pair(lut, i));
		system_reg_write(GAMMA_DATA(GAMMA_CTL_2), gamma_pair(lut, i));
	}
	system_reg_write(GAMMA_CTL_1, GAMMA_LOAD_END);
	system_reg_write(GAMMA_CTL_3, GAMMA_LOAD_END);
	system_reg_write(GAMMA_CTL_2, GAMMA_LOAD_END);

	return 0;
}

int tisp_gamma_write_lut_ir(int dev)
{
	const u16 *lut = gamma_info[dev]->ir_lut;
	int i;

	system_reg_write(GAMMA_CTL_IR, GAMMA_LOAD);
	for (i = 0; i < GAMMA_POINTS - 1; i++)
		system_reg_write(GAMMA_DATA(GAMMA_CTL_IR), gamma_pair(lut, i));
	system_reg_write(GAMMA_CTL_IR, GAMMA_LOAD_END);

	return 0;
}

/* the memory of the tables is not kept */
int tisp_gamma_pm_resume(int dev)
{
	tisp_gamma_write_lut_rgb(0);
	tisp_gamma_write_lut_ir(0);

	return 0;
}

/* blend the tuned curve with a line, 255 is all curve; 1: it isn't in use */
int tisp_gamma_strength_transform(int dev)
{
	struct gamma_info *g = gamma_info[dev];
	const u16 *lut = g->params->lut;
	u32 strength;
	u32 line;
	int i;

	if (g->rgb_manual == 1)
		return 1;

	strength = g->strength + (g->strength >> 7);	/* 0..256 */
	line = 32 * 256 - 32 * strength;
	for (i = 0; i < GAMMA_POINTS - 1; i++)
		g->rgb_lut[i] = tisp_round_int64((u32)(lut[i] * strength + i * line), 8);
	g->rgb_lut[i] = GAMMA_MAX;

	return 0;
}

/*
 * The strength at an exposure value.  0: it is a new one, or force is set;
 * 1: it stays; 2: the tuned exposures are wrong.
 */
int tisp_gamma_interp_by_ev(int dev, u64 ev, u8 force)
{
	struct gamma_info *g = gamma_info[dev];
	const struct gamma_params *p = g->params;
	u32 strength = p->strength[GAMMA_EV_POINTS - 1];
	u32 range, offset;
	int i;

	g->ev = ev;
	for (i = 0; i < GAMMA_EV_POINTS; i++) {
		if (ev >= p->ev[i])
			continue;
		if (i == 0) {
			strength = p->strength[0];
			break;
		}
		range = p->ev[i] - p->ev[i - 1];
		if (range == 0)
			return 2;
		offset = (u32)ev - p->ev[i - 1];
		strength = (p->strength[i - 1] * (range - offset) +
			    p->strength[i] * offset + range / 2) / range;
		break;
	}

	if (strength == g->strength && !force)
		return 1;
	g->strength = strength;

	return 0;
}

/* a new exposure value, .10 */
int tisp_gamma_ev_update(int dev, u64 ev)
{
	ev >>= 10;
	if (ev >> 32)
		ev = 0xffffffff;

	if (gamma_info[dev]->rgb_manual)
		return 0;
	if (tisp_gamma_interp_by_ev(dev, ev, 0) == 0) {
		tisp_gamma_strength_transform(dev);
		tisp_gamma_write_lut_rgb(dev);
	}

	return 0;
}

static void gamma_refresh(int dev)
{
	tisp_gamma_interp_by_ev(dev, gamma_info[dev]->ev, 1);
	tisp_gamma_strength_transform(dev);
	tisp_gamma_write_lut_rgb(dev);
	tisp_gamma_write_lut_ir(dev);
}

int tisp_gamma_wdr_en(int dev, int enable)
{
	gamma_refresh(dev);

	return 0;
}

/* another set of tuning parameters is in use */
int tisp_gamma_dn_params_refresh(int dev, int mode)
{
	gamma_refresh(dev);

	return 0;
}

int tisp_gamma_init(int dev)
{
	struct gamma_params *p;
	struct gamma_info *g;

	BUILD_BUG_ON(sizeof(struct gamma_params) != TISP_GAMMA_PARAM_SIZE);

	g = private_kmalloc(sizeof(*g), GFP_KERNEL);
	gamma_info[dev] = g;
	if (!g)
		return -ENOMEM;
	memset(g, 0, sizeof(*g));

	p = (struct gamma_params *)tparamsP[dev]->gamma;
	g->params = p;
	g->rgb_attr.type = GAMMA_TUNED;
	memcpy(g->rgb_attr.lut, p->lut, sizeof(p->lut));
	g->ir_attr.type = GAMMA_TUNED;
	memcpy(g->ir_attr.lut, p->ir_lut, sizeof(p->ir_lut));
	g->strength = GAMMA_STRENGTH_FULL;
	memcpy(g->ir_lut, p->ir_lut, sizeof(p->ir_lut));
	gamma_refresh(dev);
	system_reg_write(GAMMA_VERSION, 0x20220803);

	tpm_cb[TISP_PM_GAMMA].get_regsize = tisp_gamma_pm_get_regsize;
	tpm_cb[TISP_PM_GAMMA].suspend = tisp_gamma_pm_suspend;
	tpm_cb[TISP_PM_GAMMA].resume = tisp_gamma_pm_resume;

	return 0;
}

int tisp_gamma_deinit(int dev)
{
	if (gamma_info[dev]) {
		private_kfree(gamma_info[dev]);
		gamma_info[dev] = NULL;
	}
	memset(&tpm_cb[TISP_PM_GAMMA], 0, sizeof(tpm_cb[TISP_PM_GAMMA]));

	return 0;
}

int tisp_gamma_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, gamma_info[dev]->params, sizeof(struct gamma_params));
	*size = sizeof(struct gamma_params);

	return 0;
}

int tisp_gamma_param_array_set(int dev, const void *buf)
{
	struct gamma_info *g = gamma_info[dev];

	memcpy(g->params, buf, sizeof(*g->params));
	g->rgb_manual = 0;
	memcpy(g->ir_lut, g->params->ir_lut, sizeof(g->ir_lut));
	gamma_refresh(dev);

	return 0;
}

/* the curve that the user wants, NULL if it isn't known; not for GAMMA_TUNED */
static const u16 *gamma_find(const struct gamma_attr *attr)
{
	switch (attr->type) {
	case GAMMA_SRGB:
		return static_srgb_gamma;
	case GAMMA_REC709:
		return static_rec709_gamma;
	case GAMMA_HDR:
		return static_hdr_gamma;
	case GAMMA_USER:
		return attr->lut;
	default:
		isp_printf(ISP_WARNING_LEVEL, "\n Gamma API set error \n ");
		return NULL;
	}
}

static void gamma_set_rgb(int dev, const struct gamma_attr *attr)
{
	struct gamma_info *g = gamma_info[dev];
	struct gamma_params *p = g->params;
	const u16 *lut;

	g->rgb_attr = *attr;
	if (attr->type == GAMMA_TUNED) {
		g->rgb_manual = 0;
		tisp_gamma_interp_by_ev(dev, g->ev, 1);
		tisp_gamma_strength_transform(dev);
	} else {
		lut = gamma_find(attr);
		if (lut) {
			g->rgb_manual = 1;
			memcpy(g->rgb_lut, lut, sizeof(g->rgb_lut));
		}
		/* it takes the place of the tuned one */
		memcpy(p->lut, g->rgb_lut, sizeof(p->lut));
		memset(p->strength, GAMMA_STRENGTH_FULL, sizeof(p->strength));
		g->strength = GAMMA_STRENGTH_FULL;
	}
	tisp_gamma_write_lut_rgb(dev);
}

static void gamma_set_ir(int dev, const struct gamma_attr *attr)
{
	struct gamma_info *g = gamma_info[dev];
	const u16 *lut;

	g->ir_attr = *attr;
	if (attr->type != GAMMA_TUNED) {
		lut = gamma_find(attr);
		if (lut)
			memcpy(g->ir_lut, lut, sizeof(g->ir_lut));
	}
	/* the user's points, whatever the type is */
	memcpy(g->params->ir_lut, attr->lut, sizeof(g->params->ir_lut));
	tisp_gamma_write_lut_ir(dev);
}

int tisp_gamma_set_attr(int dev, const struct gamma_attr *attr, int ir)
{
	if (ir)
		gamma_set_ir(dev, attr);
	else
		gamma_set_rgb(dev, attr);

	return 0;
}

int tisp_gamma_get_attr(int dev, struct gamma_attr *attr, int ir)
{
	struct gamma_info *g = gamma_info[dev];

	if (ir) {
		memcpy(g->ir_attr.lut, g->ir_lut, sizeof(g->ir_lut));
		*attr = g->ir_attr;
	} else {
		memcpy(g->rgb_attr.lut, g->rgb_lut, sizeof(g->rgb_lut));
		*attr = g->rgb_attr;
	}

	return 0;
}

int tisp_gamma_api_set(void)
{
	return 0;
}

int tisp_gamma_api_get(void)
{
	return 0;
}
