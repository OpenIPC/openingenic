/*
 * Brightness, contrast, saturation and hue: the RGB to YUV conversion (bcsh).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include "tiziano-api.h"
#include "tiziano-tone.h"

#define BCSH_BASE(dev)		(0x11000 + (dev) * 0x100)
#define BCSH_CLIP		0x00	/* the clip values, then the offsets */
#define BCSH_MATRIX		0x24
#define BCSH_CURVES		0x3c

#define BCSH_EV_NUM		9	/* entries of a table over the exposure */
#define BCSH_LIGHTS		3
#define BCSH_NEUTRAL		128	/* of the user's settings */
#define BCSH_HUE_NEUTRAL	60	/* no rotation */
#define BCSH_HUE_MAX		120
#define BCSH_OFFSET_UNITY	1024	/* added to all offsets */
#define BCSH_LUMA_MAX		1023
#define BCSH_SATURATION_MAX	0x1800
#define BCSH_BRIGHTNESS_MAX	1900

/* smaller changes don't count */
#define BCSH_EV_THRES		40
#define BCSH_CT_THRES		100

/* the user's conversion (struct tisp_csc_attr's version) */
enum bcsh_csc {
	BCSH_BT601_FULL,
	BCSH_BT601_LIMITED,
	BCSH_BT709_FULL,
	BCSH_BT709_LIMITED,
	BCSH_CUSTOM = TISP_CSC_USER,
};

/*
 * RGB to YUV and back, 16 fraction bits, the offsets of Y before and after,
 * and pairs of limits: luma, chroma.
 */
s32 as32BT601FullMMatrix[9] = {
	19595, 38470, 7471,
	-11076, -21692, 32768,
	32768, -27460, -5308,
};
s32 as32BT601FullMinvMatrix[9] = {
	65536, -61, 91861,
	65536, -22524, -46804,
	65536, 116140, 65,
};
u16 au16BT601FullOffsetYUVy[2] = { 1024, 1024 };
u16 au16BT601FullClip0[4] = { 0, 1023, 0, 1023 };
u16 au16BT601FullClip1[4] = { 0, 1023, 0, 1023 };
u16 au16BT601FullClip2[4] = { 0, 1023, 0, 1023 };

s32 as32BT601LimitedMMatrix[9] = {
	16843, 33030, 6423,
	-9699, -19071, 28770,
	28770, -24117, -4653,
};
s32 as32BT601LimitedMinvMatrix[9] = {
	76293, -117, 104581,
	76293, -25654, -53312,
	76293, 132240, -82,
};
u16 au16BT601LimitedOffsetYUVy[2] = { 960, 1088 };
u16 au16BT601LimitedClip0[4] = { 64, 940, 64, 960 };
u16 au16BT601LimitedClip1[4] = { 0, 876, 64, 960 };
u16 au16BT601LimitedClip2[4] = { 64, 940, 64, 960 };

s32 as32BT709FullMMatrix[9] = {
	13933, 46871, 4732,
	-7510, -25258, 32768,
	32768, -29766, -3002,
};
s32 as32BT709FullMinvMatrix[9] = {
	65536, -10, 103204,
	65536, -12274, -30679,
	65536, 121609, 7,
};
u16 au16BT709FullOffsetYUVy[2] = { 1024, 1024 };
u16 au16BT709FullClip0[4] = { 0, 1023, 0, 1023 };
u16 au16BT709FullClip1[4] = { 0, 1023, 0, 1023 };
u16 au16BT709FullClip2[4] = { 0, 1023, 0, 1023 };

s32 as32BT709LimitedMMatrix[9] = {
	11967, 40252, 4063,
	-6593, -22190, 28783,
	28783, -26142, -2641,
};
s32 as32BT709LimitedMinvMatrix[9] = {
	76311, 8, 117492,
	76311, -13977, -34928,
	76311, 138443, -16,
};
u16 au16BT709LimitedOffsetYUVy[2] = { 960, 1088 };
u16 au16BT709LimitedClip0[4] = { 64, 940, 64, 960 };
u16 au16BT709LimitedClip1[4] = { 0, 876, 64, 960 };
u16 au16BT709LimitedClip2[4] = { 64, 940, 64, 960 };

struct bcsh_csc_table {
	const u16 *offset;
	const u16 *clip[3];
	const s32 *to_yuv;
	const s32 *to_rgb;
};

#define BCSH_CSC_TABLE(name) {				\
	.offset = au16##name##OffsetYUVy,		\
	.clip = {					\
		au16##name##Clip0,			\
		au16##name##Clip1,			\
		au16##name##Clip2,			\
	},						\
	.to_yuv = as32##name##MMatrix,			\
	.to_rgb = as32##name##MinvMatrix,		\
}

static const struct bcsh_csc_table bcsh_csc_tables[] = {
	[BCSH_BT601_FULL] = BCSH_CSC_TABLE(BT601Full),
	[BCSH_BT601_LIMITED] = BCSH_CSC_TABLE(BT601Limited),
	[BCSH_BT709_FULL] = BCSH_CSC_TABLE(BT709Full),
	[BCSH_BT709_LIMITED] = BCSH_CSC_TABLE(BT709Limited),
};

/*
 * The parameters that exist twice, for linear and for WDR mode.  The lists
 * are over the exposures in ev and give the values for the current one.
 */
struct bcsh_mode {
	u32 ccm[BCSH_LIGHTS][9];	/* from high to low colour temperature */
	u16 hue_range[3][3];		/* dark, bright and low saturation */
	u16 hue_range_list[2][BCSH_EV_NUM];	/* for hue_range[2][1] and [2] */
	u16 align;
	u32 s_thres[3];
	u32 ev[BCSH_EV_NUM];
	u32 s_list[4][BCSH_EV_NUM];
	u32 contrast[5];		/* on, x low, x high, y low, y high */
	u32 contrast_list[4][BCSH_EV_NUM];
	u32 brightness_list[BCSH_EV_NUM];
	u32 rgb_offset[3];
};

struct bcsh_param {
	u16 offset[2];
	u16 clip[3][4];
	struct bcsh_mode linear;
	struct bcsh_mode wdr;
	s32 to_yuv[9];
	s32 to_rgb[9];
	u32 reserved[4][10];
};

/* one sensor's; the user's settings stay when the module ends */
struct bcsh_dev {
	struct bcsh_param *param;
	struct bcsh_mode *mode;		/* the one in use */

	u8 force;			/* update, whatever changed */
	u8 wdr;
	u8 csc;				/* enum bcsh_csc */
	u8 hue;				/* angle + 60 */
	u8 brightness;
	u8 contrast;
	u8 saturation;
	struct tisp_matrix_attr ccm_attr;

	u32 ev;				/* exposure >> 10 */
	u32 ev_last;
	u16 ct;
	u16 ct_last;
	u16 ct_part;			/* see tisp_bcsh_ct_interpolation() */

	/* derived */
	s32 ccm_light[BCSH_LIGHTS][9];
	s32 ccm[9];
	u32 matrix[9];
	u32 hue_slope[3];
	u32 contrast_slope[3];
	u32 s_value[4];
	u32 s_step[2];
	u32 brightness_value;
	u32 rgb_offset_yuv[3];
	u32 offset0[3];
	u32 offset1[3];
};

#define BCSH_DEV_DEFAULT {				\
	.force = 1,					\
	.hue = BCSH_HUE_NEUTRAL,			\
	.brightness = BCSH_NEUTRAL,			\
	.contrast = BCSH_NEUTRAL,			\
	.saturation = BCSH_NEUTRAL,			\
	.ev = 400,					\
	.ev_last = 400,					\
	.ct = 6000,					\
	.ct_last = 6000,				\
	.ct_part = 6,					\
}

static struct bcsh_dev bcsh_dev[TISP_PIPE_NUM] = {
	BCSH_DEV_DEFAULT,
	BCSH_DEV_DEFAULT,
};

/* luma range for JPEG channels, in place of the contrast curve */
static struct {
	u8 mode;
	u8 low;
	u8 high;
} bcsh_mjpeg[TISP_PIPE_NUM] = {
	{ .high = 255 },
	{ .high = 255 },
};

static u32 bcsh_absdiff(u32 a, u32 b)
{
	return a > b ? a - b : b - a;
}

/* the line from (x0, y0) to (x1, y1) at x; x0 and x1 are different */
static u32 bcsh_line(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	u32 d = bcsh_absdiff(x, x0) * bcsh_absdiff(y0, y1) / bcsh_absdiff(x1, x0);

	return y1 < y0 ? y0 - d : y0 + d;
}

/*
 * The line from (x0, y0) to (x1, y1) at x.  It always rises (or, with falling
 * set, always falls to y1), whatever the order of y0 and y1.
 */
u32 tisp_bcsh_StrenCal(u32 x, u32 x0, u32 x1, u32 y0, u32 y1, int falling)
{
	u32 dx = bcsh_absdiff(x1, x0), dy = bcsh_absdiff(y1, y0);

	if (falling)
		return (bcsh_absdiff(x1, x) * dy + dx * y1) / dx;

	return (bcsh_absdiff(x, x0) * dy + dx * y0) / dx;
}

static u32 bcsh_rise(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	return tisp_bcsh_StrenCal(x, x0, x1, y0, y1, 0);
}

static u32 bcsh_fall(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	return tisp_bcsh_StrenCal(x, x0, x1, y0, y1, 1);
}

/* a * b with 16 fraction bits, the magnitude rounded; b is shifted left first */
static s32 bcsh_mul(s32 a, s32 b, int shift)
{
	u32 v = fix_point_mult2_32(16, abs(a), (u32)abs(b) << shift);

	return (a < 0) != (b < 0) ? -v : v;
}

/* v / 64, rounded towards 0 */
static s32 bcsh_drop_fraction(s32 v)
{
	return v < 0 ? -(-v >> 6) : v >> 6;
}

/* ---- parameters ---- */

/* use the parameters for the current mode */
void tisp_bcsh_params_transmit(struct bcsh_dev *bcsh)
{
	if (bcsh->param)
		bcsh->mode = bcsh->wdr ? &bcsh->param->wdr : &bcsh->param->linear;
}

/*
 * Take the parameters, except for the conversion, which the user selects.
 * Of a custom one only the first word of each table is set, to the value for
 * BT.709, and of the user's matrix only the first element is used.
 */
int tisp_bcsh_params_refresh(struct bcsh_dev *bcsh, const void *from)
{
	const u32 word = sizeof(u32);
	struct bcsh_param *p = bcsh->param;
	const struct bcsh_param *tuned = from;
	const struct bcsh_csc_table *csc = &bcsh_csc_tables[BCSH_BT709_FULL];
	bool custom = bcsh->csc == BCSH_CUSTOM;
	int i;

	BUILD_BUG_ON(sizeof(struct bcsh_param) != TISP_BCSH_PARAM_SIZE);
	BUILD_BUG_ON(offsetof(struct bcsh_param, wdr) != 0x254);

	if (!p)
		return -EINVAL;

	if (bcsh->csc < ARRAY_SIZE(bcsh_csc_tables))
		csc = &bcsh_csc_tables[bcsh->csc];
	memcpy(p->offset, csc->offset, sizeof(p->offset));
	for (i = 0; i < ARRAY_SIZE(p->clip); i++)
		memcpy(p->clip[i], csc->clip[i], custom ? word : sizeof(p->clip[i]));
	memcpy(p->to_yuv, csc->to_yuv, custom ? word : sizeof(p->to_yuv));
	memcpy(p->to_rgb, csc->to_rgb, custom ? word : sizeof(p->to_rgb));

	p->linear = tuned->linear;
	p->wdr = tuned->wdr;
	memcpy(p->reserved, tuned->reserved, sizeof(p->reserved));

	if (bcsh->ccm_attr.manual == 1) {
		for (i = 0; i < BCSH_LIGHTS; i++) {
			p->linear.ccm[i][0] = bcsh->ccm_attr.matrix[0];
			p->wdr.ccm[i][0] = bcsh->ccm_attr.matrix[0];
		}
		if (!bcsh->ccm_attr.sat_en) {
			p->linear.s_thres[0] = 0;
			p->wdr.s_thres[0] = 0;
		}
	}

	return 0;
}

/* ---- what depends on the exposure ---- */

void tisp_bcsh_Toffset_RGBYUV(s32 *out, const s32 *m, const s32 *in)
{
	int i, k;

	for (i = 0; i < 3; i++) {
		out[i] = 0;
		for (k = 0; k < 3; k++)
			out[i] += bcsh_mul(m[3 * i + k], in[k], 6);
	}
	for (i = 0; i < 3; i++)
		out[i] = bcsh_drop_fraction(out[i]);
}

void tisp_bcsh_Toffset_RGB2YUV(u32 *out, const u32 *rgb, const s32 *m)
{
	s32 in[3], yuv[3];
	int i;

	for (i = 0; i < 3; i++)
		in[i] = rgb[i] - BCSH_OFFSET_UNITY;
	tisp_bcsh_Toffset_RGBYUV(yuv, m, in);
	for (i = 0; i < 3; i++)
		out[i] = yuv[i] + BCSH_OFFSET_UNITY;
}

/* the contrast curve's two points for the user's setting; low contrast costs saturation */
static void bcsh_set_contrast(struct bcsh_dev *bcsh, int dev)
{
	u32 *c = bcsh->mode->contrast;
	u32 set = bcsh->contrast;
	u32 mid;
	int i;

	if (c[0] && set < BCSH_NEUTRAL) {
		mid = c[3] + (bcsh_absdiff(c[3], c[4]) >> 1);
		c[1] = bcsh_rise(set, 0, 128, 0, c[1]);
		c[2] = bcsh_fall(set, 0, 128, BCSH_LUMA_MAX, c[2]);
		c[3] = bcsh_fall(set, 0, 128, mid, c[3]);
		c[4] = bcsh_rise(set, 0, 128, mid, c[4]);
		for (i = 0; i < 4; i++)
			bcsh->s_value[i] = bcsh_rise(set, 0, 128, 0, bcsh->s_value[i]);
	} else if (c[0] && set > BCSH_NEUTRAL) {
		mid = c[1] + (bcsh_absdiff(c[1], c[2]) >> 1);
		c[1] = bcsh_rise(set, 128, 255, c[1], mid);
		c[2] = bcsh_fall(set, 128, 255, c[2], mid);
		c[3] = bcsh_fall(set, 128, 255, c[3], 0);
		c[4] = bcsh_rise(set, 128, 255, c[4], BCSH_LUMA_MAX);
	}

	if (bcsh_mjpeg[dev].mode == 1) {
		c[0] = 1;
		c[1] = bcsh_mjpeg[dev].low << 2;
		c[2] = (bcsh_mjpeg[dev].high << 2) + 3;
		c[3] = 0;
		c[4] = BCSH_LUMA_MAX;
	}
}

/* its slopes from 0 to x low, to x high and to the end, 10 fraction bits */
static void bcsh_set_contrast_slopes(struct bcsh_dev *bcsh)
{
	u32 *c = bcsh->mode->contrast;
	u32 *slope = bcsh->contrast_slope;
	u32 end = bcsh->param->clip[1][1];

	slope[0] = c[1] ? (c[3] << 10) / c[1] : 0;
	if (c[1] < c[2]) {
		slope[1] = (bcsh_absdiff(c[3], c[4]) << 10) / (c[2] - c[1]);
	} else {
		c[1] = c[2];
		slope[1] = 0;
	}
	if (c[2] < end) {
		slope[2] = (bcsh_absdiff(c[4], end) << 10) / (end - c[2]);
	} else {
		c[2] = end;
		slope[2] = 0;
	}
}

/* from the parameters and the user's settings to register values */
void tisp_bcsh_ev_update_TransitParam(struct bcsh_dev *bcsh, int dev)
{
	const struct bcsh_param *p = bcsh->param;
	struct bcsh_mode *m = bcsh->mode;
	u32 *s = bcsh->s_value;
	u32 *thres = m->s_thres;
	u32 bright;
	u16 *range;
	int i;

	bcsh->offset0[0] = p->offset[0];
	bcsh->offset0[1] = BCSH_OFFSET_UNITY;
	bcsh->offset0[2] = BCSH_OFFSET_UNITY;

	if (bcsh->saturation < BCSH_NEUTRAL)
		for (i = 0; i < 4; i++)
			s[i] = bcsh_rise(bcsh->saturation, 0, 128, 0, s[i]);
	else if (bcsh->saturation > BCSH_NEUTRAL)
		for (i = 0; i < 4; i++)
			s[i] = bcsh_rise(bcsh->saturation, 128, 256, s[i], BCSH_SATURATION_MAX);

	/* a dark picture gets less saturation as well */
	bright = min_t(u32, bcsh->brightness * bcsh->brightness_value >> 7, BCSH_BRIGHTNESS_MAX);
	if (bcsh->brightness < BCSH_NEUTRAL)
		for (i = 0; i < 4; i++)
			s[i] = bcsh_rise(bcsh->brightness, 0, 128, 0, s[i]);
	tisp_bcsh_Toffset_RGB2YUV(bcsh->rgb_offset_yuv, m->rgb_offset, p->to_yuv);
	bcsh->offset1[0] = bcsh->rgb_offset_yuv[0] - 2 * BCSH_OFFSET_UNITY + p->offset[1] + bright;
	bcsh->offset1[1] = bcsh->rgb_offset_yuv[1];
	bcsh->offset1[2] = bcsh->rgb_offset_yuv[2];

	bcsh_set_contrast(bcsh, dev);
	bcsh_set_contrast_slopes(bcsh);

	/* saturation over luma */
	if (thres[1] < thres[2]) {
		bcsh->s_step[0] = bcsh_absdiff(s[0], s[1]) / (thres[2] - thres[1]);
		bcsh->s_step[1] = bcsh_absdiff(s[2], s[3]) / (thres[2] - thres[1]);
	} else {
		thres[1] = thres[2];
		bcsh->s_step[0] = 0;
		bcsh->s_step[1] = 0;
	}

	for (i = 0; i < ARRAY_SIZE(m->hue_range); i++) {
		range = m->hue_range[i];
		if (range[1] < range[2]) {
			bcsh->hue_slope[i] = 1024 / (range[2] - range[1]);
		} else {
			range[1] = range[2];
			bcsh->hue_slope[i] = 0;
		}
	}
}

int tisp_bcsh_ev_set_parameter(struct bcsh_dev *bcsh, int dev)
{
	const struct bcsh_mode *m = bcsh->mode;
	const u32 *c = m->contrast, *slope = bcsh->contrast_slope;
	const u32 *thres = m->s_thres, *s = bcsh->s_value;
	u32 reg = BCSH_BASE(dev) + BCSH_CLIP;
	const u16 *v;
	int i, k;

	for (k = 0; k < 4; k += 2) {
		for (i = 0; i < 3; i++, reg += 4) {
			v = bcsh->param->clip[i] + k;
			system_reg_write(reg, v[0] << 16 | v[1]);
		}
	}
	for (i = 0; i < 3; i++, reg += 4)
		system_reg_write(reg, bcsh->offset1[i] << 16 | bcsh->offset0[i]);

	reg = BCSH_BASE(dev) + BCSH_CURVES;
	for (i = 0; i < 3; i++, reg += 8) {
		v = m->hue_range[i];
		system_reg_write(reg, bcsh->hue_slope[i] << 16 | v[0]);
		system_reg_write(reg + 4, v[2] << 16 | v[1]);
	}
	system_reg_write(reg, slope[0] << 16 | c[0]);
	system_reg_write(reg + 0x04, slope[2] << 16 | slope[1]);
	system_reg_write(reg + 0x08, c[2] << 16 | c[1]);
	system_reg_write(reg + 0x0c, c[4] << 16 | c[3]);
	system_reg_write(reg + 0x10, bcsh->s_step[1] << 16 | bcsh->s_step[0] << 3 | thres[0]);
	system_reg_write(reg + 0x14, thres[2] << 16 | thres[1]);
	system_reg_write(reg + 0x18, s[0] << 16 | s[1]);
	system_reg_write(reg + 0x1c, s[2] << 16 | s[3]);

	return 0;
}

/* the values of the lists for the exposure: between points i and i + 1, or point i */
static void bcsh_interpolate_ev(struct bcsh_dev *bcsh)
{
	struct bcsh_mode *m = bcsh->mode;
	const u32 *x = m->ev;
	u32 ev = bcsh->ev;
	const u16 *list;
	bool between = ev > x[0] && ev < x[BCSH_EV_NUM - 1];
	int i = 0, k;

#define BCSH_AT(y)	(between ? bcsh_line(ev, x[i], x[i + 1], (y)[i], (y)[i + 1]) : (y)[i])
	if (between) {
		while (ev <= x[i] || ev > x[i + 1])
			if (++i == BCSH_EV_NUM - 1)
				return;
	} else if (ev > x[0]) {
		i = BCSH_EV_NUM - 1;
	}

	for (k = 0; k < 2; k++) {
		list = m->hue_range_list[k];
		m->hue_range[2][1 + k] = BCSH_AT(list);
	}
	for (k = 0; k < 4; k++) {
		bcsh->s_value[k] = BCSH_AT(m->s_list[k]);
		m->contrast[1 + k] = BCSH_AT(m->contrast_list[k]);
	}
	bcsh->brightness_value = BCSH_AT(m->brightness_list);
#undef BCSH_AT
}

int tisp_bcsh_ev_update(struct bcsh_dev *bcsh, int dev)
{
	if (!bcsh->param)
		return 0;
	bcsh_interpolate_ev(bcsh);
	tisp_bcsh_ev_update_TransitParam(bcsh, dev);

	return tisp_bcsh_ev_set_parameter(bcsh, dev);
}

/* ---- what depends on the colour temperature ---- */

/* registers have 14 bit two's complement */
void tisp_bcsh_reg2para(s32 *par, const u32 *reg)
{
	int i;

	for (i = 0; i < 9; i++)
		par[i] = reg[i] > 0x1fff ? reg[i] - 0x4000 : reg[i];
}

void tisp_bcsh_para2reg(u32 *reg, const s32 *par)
{
	int i;

	for (i = 0; i < 9; i++)
		reg[i] = par[i] < 0 ? par[i] & 0x3fff : par[i];
}

void tisp_bcsh_Tccm_Comp2Orig(struct bcsh_dev *bcsh)
{
	int i;

	for (i = 0; i < BCSH_LIGHTS; i++)
		tisp_bcsh_reg2para(bcsh->ccm_light[i], bcsh->mode->ccm[i]);
}

/*
 * The matrix for the colour temperature.  ct_part is 0, 2 or 4 for the
 * matrix of one light, from high to low, or 1 or 3 between two of them.
 */
void tisp_bcsh_ct_interpolation(struct bcsh_dev *bcsh)
{
	static const u32 list[4] = { 2850, 3750, 3850, 4950 };
	const s32 *from, *to;
	u32 ct = bcsh->ct;
	u32 x0, range, d;
	int part, i;

	for (part = 0; part < 4; part++)
		if (ct > list[3 - part])
			break;

	/* no change within the range of one light */
	if (!bcsh->force && part == bcsh->ct_part && !(part & 1))
		return;
	bcsh->ct_part = part;

	to = bcsh->ccm_light[part / 2];
	if (!(part & 1)) {
		memcpy(bcsh->ccm, to, sizeof(bcsh->ccm));
		return;
	}
	from = bcsh->ccm_light[part / 2 + 1];
	x0 = list[3 - part];
	range = list[4 - part] - x0;
	for (i = 0; i < 9; i++) {
		d = (ct - x0) * abs(to[i] - from[i]) / range;
		bcsh->ccm[i] = to[i] < from[i] ? from[i] - d : from[i] + d;
	}
}

/*
 * out = to_yuv * ccm * to_rgb, with the chroma rows turned by the hue angle.
 * ccm has 10 fraction bits, the other two 16.
 */
void tisp_bcsh_Tccm_RGBYUV(s32 *out, const s32 *to_yuv, const s32 *ccm, const s32 *to_rgb, u8 hue)
{
	s32 row[3], u, v, us, vs;
	u32 cosv, sinv;
	int i, j, k;

	for (i = 0; i < 3; i++) {
		for (j = 0; j < 3; j++) {
			row[j] = 0;
			for (k = 0; k < 3; k++)
				row[j] += bcsh_mul(to_yuv[3 * i + k], ccm[3 * k + j], 6);
		}
		for (j = 0; j < 3; j++) {
			out[3 * i + j] = 0;
			for (k = 0; k < 3; k++)
				out[3 * i + j] += bcsh_mul(row[k], to_rgb[3 * k + j], 0);
		}
	}

	/* 1 and 0 in the middle, cos 60 and sin 60 at both ends; 16 fraction bits */
	if (hue < BCSH_HUE_NEUTRAL) {
		cosv = bcsh_line(hue, 0, BCSH_HUE_NEUTRAL, 0x8000, 0x10000);
		sinv = bcsh_line(hue, 0, BCSH_HUE_NEUTRAL, 0xddb4, 0);
	} else {
		cosv = bcsh_line(hue, BCSH_HUE_NEUTRAL, BCSH_HUE_MAX, 0x10000, 0x8000);
		sinv = bcsh_line(hue, BCSH_HUE_NEUTRAL, BCSH_HUE_MAX, 0, 0xddb4);
	}

	for (j = 0; j < 3; j++) {
		u = out[3 + j];
		v = out[6 + j];
		us = bcsh_mul(sinv, u, 0);
		vs = bcsh_mul(sinv, v, 0);
		if (hue < BCSH_HUE_NEUTRAL) {
			us = -us;
			vs = -vs;
		}
		out[3 + j] = bcsh_mul(cosv, u, 0) + vs;
		out[6 + j] = bcsh_mul(cosv, v, 0) - us;
	}

	for (i = 0; i < 9; i++)
		out[i] = bcsh_drop_fraction(out[i]);
}

void tisp_bcsh_Tccm_RGB2YUV(struct bcsh_dev *bcsh)
{
	s32 m[9];

	tisp_bcsh_Tccm_RGBYUV(m, bcsh->param->to_yuv, bcsh->ccm, bcsh->param->to_rgb, bcsh->hue);
	tisp_bcsh_para2reg(bcsh->matrix, m);
}

int tisp_bcsh_ct_set_parameter(struct bcsh_dev *bcsh, int dev)
{
	u32 reg = BCSH_BASE(dev) + BCSH_MATRIX;
	const u32 *m;
	int i;

	for (i = 0; i < 3; i++, reg += 8) {
		m = bcsh->matrix + i * 3;
		system_reg_write(reg, m[1] << 16 | m[0]);
		system_reg_write(reg + 4, m[2]);
	}

	return 0;
}

int tisp_bcsh_ct_update(struct bcsh_dev *bcsh, int dev)
{
	if (!bcsh->param)
		return 0;
	tisp_bcsh_Tccm_Comp2Orig(bcsh);
	tisp_bcsh_ct_interpolation(bcsh);
	tisp_bcsh_Tccm_RGB2YUV(bcsh);

	return tisp_bcsh_ct_set_parameter(bcsh, dev);
}

/* ---- the module ---- */

/* everything again */
static void bcsh_update(int dev)
{
	struct bcsh_dev *bcsh = &bcsh_dev[dev];

	bcsh->force = 1;
	tisp_bcsh_ev_update(bcsh, dev);
	tisp_bcsh_ct_update(bcsh, dev);
	bcsh->force = 0;
}

static int bcsh_init(int dev, u8 csc_version)
{
	struct bcsh_dev *bcsh = &bcsh_dev[dev];

	bcsh->param = private_vmalloc(sizeof(*bcsh->param));
	if (!bcsh->param)
		return -ENOMEM;
	memset(bcsh->param, 0, sizeof(*bcsh->param));
	tisp_bcsh_params_transmit(bcsh);
	bcsh->csc = csc_version;
	tisp_bcsh_params_refresh(bcsh, tparamsN[dev]->bcsh);
	tisp_bcsh_ev_update(bcsh, dev);
	tisp_bcsh_ct_update(bcsh, dev);
	bcsh->force = 0;

	return 0;
}

int tisp_bcsh_main_init(u8 csc_version)
{
	return bcsh_init(TISP_MAIN, csc_version);
}

int tisp_bcsh_sec_init(u8 csc_version)
{
	return bcsh_init(TISP_SEC, csc_version);
}

static int bcsh_deinit(int dev)
{
	if (bcsh_dev[dev].param) {
		private_vfree(bcsh_dev[dev].param);
		bcsh_dev[dev].param = NULL;
		bcsh_dev[dev].mode = NULL;
	}

	return 0;
}

int tisp_bcsh_main_deinit(void)
{
	return bcsh_deinit(TISP_MAIN);
}

int tisp_bcsh_sec_deinit(void)
{
	return bcsh_deinit(TISP_SEC);
}

/* the exposure value has 10 fraction bits */
static int bcsh_new_ev(int dev, u64 ev)
{
	struct bcsh_dev *bcsh = &bcsh_dev[dev];

	bcsh->ev = ev >> 10;
	if (bcsh->force == 1 || bcsh_absdiff(bcsh->ev, bcsh->ev_last) > BCSH_EV_THRES) {
		tisp_bcsh_ev_update(bcsh, dev);
		bcsh->force = 0;
		bcsh->ev_last = bcsh->ev;
	}

	return 0;
}

int tisp_bcsh_main_ev_update(u64 ev)
{
	return bcsh_new_ev(TISP_MAIN, ev);
}

int tisp_bcsh_sec_ev_update(u64 ev)
{
	return bcsh_new_ev(TISP_SEC, ev);
}

static int bcsh_new_ct(int dev, u16 ct)
{
	struct bcsh_dev *bcsh = &bcsh_dev[dev];

	bcsh->ct = ct;
	if (bcsh->force == 1 || bcsh_absdiff(ct, bcsh->ct_last) > BCSH_CT_THRES) {
		tisp_bcsh_ct_update(bcsh, dev);
		bcsh->force = 0;
		bcsh->ct_last = ct;
	}

	return 0;
}

int tisp_bcsh_main_ct_update(u64 ct)
{
	return bcsh_new_ct(TISP_MAIN, ct);
}

int tisp_bcsh_sec_ct_update(u64 ct)
{
	return bcsh_new_ct(TISP_SEC, ct);
}

int tisp_bcsh_param_array_get(int dev, void *buf, u32 *size)
{
	if (!bcsh_dev[dev].param)
		return -EINVAL;
	memcpy(buf, bcsh_dev[dev].param, sizeof(struct bcsh_param));
	*size = sizeof(struct bcsh_param);

	return 0;
}

int tisp_bcsh_param_array_set(int dev, const void *buf)
{
	int ret = tisp_bcsh_params_refresh(&bcsh_dev[dev], buf);

	if (ret)
		return ret;
	bcsh_update(dev);

	return 0;
}

/* another tuning set is in use: day or night */
int tisp_bcsh_dn_params_refresh(int dev)
{
	tisp_bcsh_params_transmit(&bcsh_dev[dev]);
	tisp_bcsh_params_refresh(&bcsh_dev[dev], tparamsN[dev]->bcsh);
	bcsh_update(dev);

	return 0;
}

int tisp_bcsh_wdr_en(int dev, int enable)
{
	bcsh_dev[dev].wdr = enable;
	tisp_bcsh_params_transmit(&bcsh_dev[dev]);
	bcsh_update(dev);

	return 0;
}

/* ---- the user's settings ---- */

int tisp_bcsh_contrast(int dev, u8 value)
{
	bcsh_dev[dev].contrast = value;

	return tisp_bcsh_ev_update(&bcsh_dev[dev], dev);
}

int tisp_bcsh_saturation(int dev, u8 value)
{
	bcsh_dev[dev].saturation = value;

	return tisp_bcsh_ev_update(&bcsh_dev[dev], dev);
}

int tisp_bcsh_brightness(int dev, u8 value)
{
	bcsh_dev[dev].brightness = value;

	return tisp_bcsh_ev_update(&bcsh_dev[dev], dev);
}

/* 0..255 to 0..BCSH_HUE_MAX, rounded up */
void tisp_bcsh_s_hue(int dev, u8 value)
{
	struct bcsh_dev *bcsh = &bcsh_dev[dev];

	bcsh->force = 1;
	bcsh->hue = (value * BCSH_HUE_MAX - 1) / 256 + 1;
	tisp_bcsh_ct_update(bcsh, dev);
	bcsh->force = 0;
}

void tisp_bcsh_get_attr(int dev, struct tisp_matrix_attr *attr)
{
	memcpy(attr, &bcsh_dev[dev].ccm_attr, sizeof(*attr));
}

void tisp_bcsh_set_attr(int dev, const struct tisp_matrix_attr *attr)
{
	memcpy(&bcsh_dev[dev].ccm_attr, attr, sizeof(*attr));
	tisp_bcsh_params_refresh(&bcsh_dev[dev], tparamsN[dev]->bcsh);
	bcsh_update(dev);
}

void tisp_bcsh_csc_attr(int dev, const struct tisp_csc_attr *attr)
{
	bcsh_dev[dev].csc = attr->version;
	tisp_bcsh_params_refresh(&bcsh_dev[dev], tparamsN[dev]->bcsh);
	bcsh_update(dev);
}

int tisp_bcsh_set_mjpeg_contrast(int dev, u8 mode, u8 low, u8 high)
{
	bcsh_mjpeg[dev].mode = mode;
	bcsh_mjpeg[dev].low = low;
	bcsh_mjpeg[dev].high = high;
	tisp_bcsh_ev_update(&bcsh_dev[dev], dev);
	tisp_bcsh_ct_update(&bcsh_dev[dev], dev);

	return 0;
}
