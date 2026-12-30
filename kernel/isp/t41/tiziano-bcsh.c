/*
 * Brightness, contrast, saturation and hue: the RGB to YUV conversion (bcsh).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/slab.h>
#include "tiziano-api.h"
#include "tiziano-colour.h"
#include "tiziano-tone.h"

/* not per device */
#define BCSH_BASE		0x11000
#define BCSH_Y_RANGE		0x11000	/* of the matrix's input, then the output's */
#define BCSH_Y_LIMIT		0x11008
#define BCSH_UV_RANGE		0x1100c
#define BCSH_UV_LIMIT		0x11014
#define BCSH_OFFSET(i)		(0x11018 + (i) * 4)
#define BCSH_MATRIX(row)	(0x11024 + (row) * 8)
#define BCSH_RAMP(i)		(0x1103c + (i) * 8)
#define BCSH_CONTRAST		0x11054
#define BCSH_SAT		0x11064
#define BCSH_LAST		0x11070

#define BCSH_VERSION		0x0334
#define BCSH_VERSION_DATE	0x20220803

#define BCSH_IRQ		52	/* the end of a frame */

#define BCSH_EV_NUM		9	/* entries of a table over the exposure */
#define BCSH_NORMAL		128	/* the user's settings in the middle */
#define BCSH_CCM_ONE		(1 << 10)
#define BCSH_LUMA_MAX		1023

struct bcsh_ramp {
	u16 enable;
	u16 x0;
	u16 x1;
};

/* what the tables over the exposure give, see struct bcsh_param */
struct bcsh_by_ev {
	u16 ramp[2];			/* x0 and x1 of the last ramp */
	u16 sat[4];
	u16 contrast_x[2];		/* contrast: luma x0..x1 becomes y0..y1 */
	u16 contrast_y[2];
	u16 brightness;
};
#define BCSH_EV_TABLES		(sizeof(struct bcsh_by_ev) / sizeof(u16))

/* the module's part of the tuning parameters, which is used in place */
struct bcsh_param {
	u32 ev[BCSH_EV_NUM];
	u16 ct[6];			/* where one matrix ends and the next begins */
	struct bcsh_ramp ramp[3];
	u16 by_ev_ramp[2][BCSH_EV_NUM];
	u16 sat_enable;
	u16 sat_x[2];
	u16 by_ev_sat[4][BCSH_EV_NUM];
	u16 contrast_ctl;
	u16 reserved0[4];
	u16 by_ev_contrast[5][BCSH_EV_NUM];	/* the last one is the brightness */
	u16 offset_rgb[3];		/* 1024 is 0 */
	s16 ccm[4][9];			/* 10 fraction bits, by colour temperature */
	u8 ccm_enable;
	u8 reserved1;
};

/* as the hardware wants it */
struct bcsh_hard {
	s32 matrix[9];
	u16 y_range[4];			/* min, max, 0, max - min */
	u16 y_limit[2];
	u16 uv_range[4];
	u16 uv_limit[2];
	u16 offset[3][2];		/* of Y, U and V; the first one is constant */
	struct {
		u16 slope;		/* 10 fraction bits */
		u16 x0;
		u16 x1;
	} ramp[3];
	u16 contrast_ctl;
	u16 contrast_slope[3];		/* below x0, up to x1, above; 10 fraction bits */
	u16 contrast_x[2];
	u16 contrast_y[2];
	u16 sat_slope[2];
	u16 sat_x[2];
	u16 sat_y[4];			/* two lines, 0 and 1, 2 and 3 */
	u8 ramp_enable[3];
	u8 sat_enable;
};

struct bcsh_info {
	struct bcsh_param *param;
	s16 ccm[9];			/* for the colour temperature */
	struct bcsh_by_ev now;		/* for the exposure */
	struct bcsh_hard hard;
	struct bcsh_ccm_attr attr;
	struct csc_info csc;
	u16 offset_rgb[3];		/* the user's */
	u32 ct;
	u32 ct_step;			/* smaller changes are ignored */
	u32 ev;
	u32 ev_step;
	s8 ct_zone;			/* see tisp_bcsh_interp_by_ct() */
	u8 brightness;
	u8 contrast;
	u8 saturation;
	u8 hue;
	bool offset_manual;
	s8 write;			/* the hardware needs the new values */
};

static struct bcsh_info *bcsh_info[TISP_PIPE_NUM];

/* ---- suspend ---- */

int tisp_bcsh_pm_get_regsize(int dev, u32 *num)
{
	*num += (BCSH_LAST - BCSH_BASE) / 4 + 1;

	return 0;
}

int tisp_bcsh_pm_suspend(int dev, u32 **buf)
{
	u32 reg;

	for (reg = BCSH_BASE; reg <= BCSH_LAST; reg += 4) {
		*(*buf)++ = reg;
		*(*buf)++ = system_reg_read(reg);
	}

	return 0;
}

int tisp_bcsh_pm_resume(int dev)
{
	return 0;
}

/* ---- registers ---- */

/* the registers are written at the end of the next frame */
int tisp_bcsh_set_write_reg_event(int dev)
{
	if (bcsh_info[dev])
		bcsh_info[dev]->write = 1;

	return 0;
}

int tisp_bcsh_cancel_write_reg_flag(int dev)
{
	if (bcsh_info[dev])
		bcsh_info[dev]->write = 0;

	return 0;
}

static void bcsh_write(u32 reg, u32 high, u32 low, u32 mask)
{
	system_reg_write(reg, (high & mask) << 16 | (low & mask));
}

/* a value and a switch */
static void bcsh_write_enable(u32 reg, u32 high, u32 enable, u32 mask)
{
	system_reg_write(reg, (high & mask) << 16 | (enable & 1));
}

int tisp_bcsh_write_reg(int dev)
{
	const struct bcsh_hard *h = &bcsh_info[dev]->hard;
	int i;

	bcsh_write(BCSH_Y_RANGE, h->y_range[0], h->y_range[1], 0x3ff);
	bcsh_write(BCSH_Y_RANGE + 4, h->y_range[2], h->y_range[3], 0x3ff);
	bcsh_write(BCSH_Y_LIMIT, h->y_limit[0], h->y_limit[1], 0x3ff);
	bcsh_write(BCSH_UV_RANGE, h->uv_range[0], h->uv_range[1], 0x3ff);
	bcsh_write(BCSH_UV_RANGE + 4, h->uv_range[2], h->uv_range[3], 0x3ff);
	bcsh_write(BCSH_UV_LIMIT, h->uv_limit[0], h->uv_limit[1], 0x3ff);
	for (i = 0; i < 3; i++)
		bcsh_write(BCSH_OFFSET(i), h->offset[i][1], h->offset[i][0], 0x7ff);

	for (i = 0; i < 3; i++) {
		bcsh_write(BCSH_MATRIX(i), h->matrix[i * 3 + 1], h->matrix[i * 3], 0x3fff);
		system_reg_write(BCSH_MATRIX(i) + 4, h->matrix[i * 3 + 2] & 0x3fff);
	}

	for (i = 0; i < 3; i++) {
		bcsh_write_enable(BCSH_RAMP(i), h->ramp[i].slope, h->ramp_enable[i], 0x3ff);
		bcsh_write(BCSH_RAMP(i) + 4, h->ramp[i].x1, h->ramp[i].x0, 0x3ff);
	}

	bcsh_write_enable(BCSH_CONTRAST, h->contrast_slope[0], h->contrast_ctl, 0x7fff);
	bcsh_write(BCSH_CONTRAST + 4, h->contrast_slope[2], h->contrast_slope[1], 0x7fff);
	bcsh_write(BCSH_CONTRAST + 8, h->contrast_x[1], h->contrast_x[0], 0x3ff);
	bcsh_write(BCSH_CONTRAST + 12, h->contrast_y[1], h->contrast_y[0], 0x3ff);

	system_reg_write(BCSH_SAT, (h->sat_slope[1] & 0x1fff) << 16 |
			 (h->sat_slope[0] & 0x1fff) << 3 | (h->sat_enable & 1));
	bcsh_write(BCSH_SAT + 4, h->sat_x[1], h->sat_x[0], 0x3ff);
	bcsh_write(BCSH_SAT + 8, h->sat_y[0], h->sat_y[1], 0x1fff);
	bcsh_write(BCSH_SAT + 12, h->sat_y[2], h->sat_y[3], 0x1fff);

	return 0;
}

int tisp_bcsh_fra_down_interrupt(int dev)
{
	struct bcsh_info *info = bcsh_info[dev];

	if (!info)
		return 1;
	if (info->write == 1)
		tisp_bcsh_write_reg(dev);
	info->write = 0;

	return 1;
}

/* ---- arithmetic ---- */

/* y at x, between (x0, y0) and (x1, y1); constant outside */
u32 tisp_bcsh_itp(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	u32 dx = x1 - x0;

	if (x0 >= x1 || x <= x0)
		return y0;
	if (x >= x1)
		return y1;

	return ((x1 - x) * y0 + dx / 2 + (x - x0) * y1) / dx;
}

/* v / 2^shift, rounded away from 0 from the half on */
static s32 bcsh_round(s64 v, int shift)
{
	s64 half = 1LL << (shift - 1);

	return v >= 0 ? (s32)((v + half) >> shift) : -(s32)((half - v) >> shift);
}

/* out = a * b / 2^shift, for matrices of 3 x 3 */
int tisp_bcsh_matrix_multi(s32 *out, const s32 *a, const s32 *b, int shift)
{
	int row, col, i;
	s64 sum;

	for (row = 0; row < 3; row++) {
		for (col = 0; col < 3; col++) {
			sum = 0;
			for (i = 0; i < 3; i++)
				sum += (s64)a[row * 3 + i] * b[i * 3 + col];
			out[row * 3 + col] = bcsh_round(sum, shift);
		}
	}

	return 0;
}

/* ---- the exposure and the colour temperature ---- */

/* the values for an exposure; returns 1 if it is about the last one, so nothing changes */
int tisp_bcsh_interp_by_ev(int dev, u64 ev, u8 force)
{
	struct bcsh_info *info = bcsh_info[dev];
	const struct bcsh_param *p = info->param;
	const u16 *tables[BCSH_EV_TABLES] = {
		p->by_ev_ramp[0], p->by_ev_ramp[1],
		p->by_ev_sat[0], p->by_ev_sat[1], p->by_ev_sat[2], p->by_ev_sat[3],
		p->by_ev_contrast[0], p->by_ev_contrast[1],
		p->by_ev_contrast[2], p->by_ev_contrast[3], p->by_ev_contrast[4],
	};
	u16 *out = (u16 *)&info->now;
	u32 low = ev;
	u32 diff = ev > info->ev ? low - info->ev : info->ev - low;
	int i, k;

	if (diff <= info->ev_step && !force)
		return 1;
	info->ev = low;

	for (i = 0; i < BCSH_EV_NUM && ev >= p->ev[i]; i++)
		;
	for (k = 0; k < BCSH_EV_TABLES; k++) {
		if (i == 0)
			out[k] = tables[k][0];
		else if (i == BCSH_EV_NUM)
			out[k] = tables[k][BCSH_EV_NUM - 1];
		else
			out[k] = tisp_bcsh_itp(low, p->ev[i - 1], p->ev[i],
					       tables[k][i - 1], tables[k][i]);
	}

	return 0;
}

/*
 * The colour matrix for a colour temperature.  Six limits make seven zones:
 * in an even one it is one of the four matrices, in an odd one something
 * between two.  Returns 1 if nothing changes.  The user's matrix is only taken
 * in an odd zone.
 */
int tisp_bcsh_interp_by_ct(int dev, u64 new_ct, u8 force)
{
	struct bcsh_info *info = bcsh_info[dev];
	const struct bcsh_param *p = info->param;
	int ct = (s16)new_ct, old = (s16)info->ct;
	s16 diff = old < ct ? ct - old : old - ct;
	const s16 *from, *to;
	int zone, dx, x, v, i;

	if (info->ct_step >= (u32)(int)diff && !force)
		return 1;
	info->ct = ct;

	for (zone = 0; zone < ARRAY_SIZE(p->ct) && ct > p->ct[zone]; zone++)
		;
	if (!(zone & 1) && info->ct_zone == zone && !force)
		return 1;
	info->ct_zone = zone;

	from = p->ccm[zone / 2];
	if (!(zone & 1)) {
		memcpy(info->ccm, from, sizeof(info->ccm));
		return 0;
	}

	to = p->ccm[zone / 2 + 1];
	dx = p->ct[zone] - p->ct[zone - 1];
	x = ct - p->ct[zone - 1];
	if (dx <= 0)
		return -1;

	for (i = 0; i < ARRAY_SIZE(info->ccm); i++) {
		if (info->attr.manual) {
			v = (s16)tisp_round_int64(info->attr.matrix[i], 6);
			info->ccm[i] = clamp(v, -8192, 8191);
			continue;
		}
		v = from[i] * (dx - x) + to[i] * x;
		info->ccm[i] = (v > 0 ? v + (dx >> 1) : v - (dx >> 1)) / dx;
	}

	return 0;
}

/* ---- the hardware's values ---- */

/* a table value for the user's setting: 0 to y0, 128 the value, max to y1 */
static u32 bcsh_adjust(u32 setting, u32 max, u32 y0, u32 value, u32 y1)
{
	if (setting > BCSH_NORMAL)
		return tisp_bcsh_itp(setting, BCSH_NORMAL, max, value, y1);
	if (setting < BCSH_NORMAL)
		return tisp_bcsh_itp(setting, 0, BCSH_NORMAL, y0, value);

	return value;
}

/* three lines: from (0, 0) to (x0, y0) to (x1, y1) to the end */
static void bcsh_set_contrast(struct bcsh_hard *h)
{
	u16 *x = h->contrast_x, *y = h->contrast_y;

	if (x[0] < x[1] && y[0] <= y[1]) {
		h->contrast_slope[0] = x[0] ? (y[0] << 10) / x[0] : 0;
		h->contrast_slope[1] = ((y[1] - y[0]) << 10) / (x[1] - x[0]);
		h->contrast_slope[2] = x[1] != BCSH_LUMA_MAX ?
			((BCSH_LUMA_MAX - y[1]) << 10) / (BCSH_LUMA_MAX - x[1]) : 0;
		return;
	}
	h->contrast_slope[0] = 0;
	h->contrast_slope[1] = 1 << 10;
	h->contrast_slope[2] = 0;
	x[0] = 0;
	x[1] = BCSH_LUMA_MAX;
	y[0] = 0;
	y[1] = BCSH_LUMA_MAX;
}

/* brightness, contrast and saturation */
int tisp_bcsh_BCS_adjust(int dev)
{
	struct bcsh_info *info = bcsh_info[dev];
	const struct bcsh_param *p = info->param;
	const struct bcsh_by_ev *now = &info->now;
	const u16 *rgb = info->offset_manual ? info->offset_rgb : p->offset_rgb;
	const u16 *x = now->contrast_x, *y = now->contrast_y;
	struct bcsh_hard *h = &info->hard;
	u32 contrast = info->contrast;
	u32 sat = info->saturation;
	s32 yuv[3];
	int half, dx, i, k;
	s64 sum;

	for (i = 0; i < 3; i++) {
		sum = 0;
		for (k = 0; k < 3; k++)
			sum += (s32)((u32)info->csc.rgb2yuv.coef[i * 3 + k] * (rgb[k] - 1024));
		yuv[i] = bcsh_round(sum, 16);
	}
	h->offset[0][1] = yuv[0] + (info->csc.rgb2yuv.offset[0] << 2) +
			  ((now->brightness * info->brightness + 64) >> 7);
	h->offset[1][1] = yuv[1] + 1024;
	h->offset[2][1] = yuv[2] + 1024;

	/* less brightness or contrast take saturation too */
	if (info->brightness < BCSH_NORMAL)
		sat = tisp_bcsh_itp(info->brightness, 0, BCSH_NORMAL, 0, sat);
	if (contrast > BCSH_NORMAL) {
		half = (x[1] - x[0]) >> 1;
		h->contrast_x[0] = bcsh_adjust(contrast, 256, 0, x[0], x[0] + half);
		h->contrast_x[1] = bcsh_adjust(contrast, 256, 0, x[1], x[1] - half);
		h->contrast_y[0] = bcsh_adjust(contrast, 256, 0, y[0], 0);
		h->contrast_y[1] = bcsh_adjust(contrast, 256, 0, y[1], BCSH_LUMA_MAX);
	} else {
		half = (y[1] - y[0]) >> 1;
		h->contrast_x[0] = bcsh_adjust(contrast, 256, 0, x[0], 0);
		h->contrast_x[1] = bcsh_adjust(contrast, 256, BCSH_LUMA_MAX, x[1], 0);
		h->contrast_y[0] = bcsh_adjust(contrast, 256, y[0] + half, y[0], 0);
		h->contrast_y[1] = bcsh_adjust(contrast, 256, y[1] - half, y[1], 0);
		if (contrast < BCSH_NORMAL)
			sat = tisp_bcsh_itp(contrast, 0, BCSH_NORMAL, 0, sat);
	}
	h->contrast_ctl = p->contrast_ctl;
	bcsh_set_contrast(h);

	for (i = 0; i < 4; i++)
		h->sat_y[i] = bcsh_adjust(sat, 255, 0, now->sat[i], 6144);
	h->sat_enable = p->sat_enable;
	h->sat_x[0] = p->sat_x[0];
	h->sat_x[1] = p->sat_x[1];
	if (h->sat_x[0] < h->sat_x[1] &&
	    h->sat_y[0] <= h->sat_y[1] && h->sat_y[2] <= h->sat_y[3]) {
		dx = h->sat_x[1] - h->sat_x[0];
		h->sat_slope[0] = (h->sat_y[1] - h->sat_y[0]) / dx;
		h->sat_slope[1] = (h->sat_y[3] - h->sat_y[2]) / dx;
	} else {
		h->sat_x[0] = 0;
		h->sat_x[1] = 1;
		for (i = 0; i < 4; i++)
			h->sat_y[i] = 1024;
		h->sat_slope[0] = 0;
		h->sat_slope[1] = 0;
	}

	return 0;
}

/* |sin| with 16 fraction bits, t in 1/8 of half a turn */
static u32 bcsh_sin(u32 t)
{
	static const s32 sine[] = { 0, 25080, 46341, 60547, 65536 };

	t &= 7;

	return sine[t < ARRAY_SIZE(sine) ? t : 8 - t];
}

/*
 * The matrix: the colour correction between the two conversions, then U and V
 * are turned by the hue.  128 is no turn, 0 and 256 are half a turn away.
 */
int tisp_bcsh_H_adjust(int dev)
{
	struct bcsh_info *info = bcsh_info[dev];
	s32 ccm[9] = { BCSH_CCM_ONE, 0, 0, 0, BCSH_CCM_ONE, 0, 0, 0, BCSH_CCM_ONE };
	s32 tmp[9], m[9];
	u32 hue = info->hue;
	s64 sine, cosine;
	int i;

	if (info->param->ccm_enable == 1)
		for (i = 0; i < ARRAY_SIZE(ccm); i++)
			ccm[i] = info->ccm[i];
	tisp_bcsh_matrix_multi(tmp, info->csc.rgb2yuv.coef, ccm, 10);
	tisp_bcsh_matrix_multi(m, tmp, info->csc.yuv2rgb.coef, 16);

	sine = tisp_bcsh_itp(hue & 15, 0, 16, bcsh_sin(hue >> 4), bcsh_sin((hue >> 4) + 1));
	cosine = tisp_bcsh_itp(hue & 15, 0, 16, bcsh_sin((hue >> 4) + 4),
			       bcsh_sin((hue >> 4) + 5));
	if (hue < 128)
		sine = -sine;
	if (hue < 64 || hue >= 192)
		cosine = -cosine;

	for (i = 0; i < 3; i++) {
		info->hard.matrix[i] = bcsh_round(m[i], 6);
		info->hard.matrix[3 + i] = bcsh_round(m[3 + i] * cosine + m[6 + i] * sine, 22);
		info->hard.matrix[6 + i] = bcsh_round(m[6 + i] * cosine - m[3 + i] * sine, 22);
	}

	return 0;
}

static void bcsh_set_range(u16 *range, u16 *limit, int min, int max, int hard_max)
{
	range[0] = min << 2;
	range[1] = max == 255 ? BCSH_LUMA_MAX : hard_max;
	range[2] = 0;
	range[3] = (max - min) << 2;
	limit[0] = range[0];
	limit[1] = range[1];
}

/* everything that tisp_bcsh_write_reg() writes */
int tisp_bcsh_aitp_to_hard(int dev)
{
	struct bcsh_info *info = bcsh_info[dev];
	const struct csc_matrix *csc = &info->csc.rgb2yuv;
	struct bcsh_param *p = info->param;
	struct bcsh_hard *h = &info->hard;
	u16 x0, x1;
	int i;

	bcsh_set_range(h->y_range, h->y_limit, csc->y_min, csc->y_max, 940);
	bcsh_set_range(h->uv_range, h->uv_limit, csc->uv_min, csc->uv_max, 960);
	h->offset[0][0] = (256 - csc->offset[0]) << 2;
	h->offset[1][0] = 1024;
	h->offset[2][0] = 1024;

	tisp_bcsh_BCS_adjust(dev);
	tisp_bcsh_H_adjust(dev);

	/* the first two ramps are parameters, the last one is for the exposure */
	for (i = 0; i < 3; i++) {
		x0 = i < 2 ? p->ramp[i].x0 : info->now.ramp[0];
		x1 = i < 2 ? p->ramp[i].x1 : info->now.ramp[1];
		h->ramp_enable[i] = p->ramp[i].enable;
		h->ramp[i].slope = 0;
		if (x0 < x1)
			h->ramp[i].slope = 1024 / (x1 - x0);
		else
			swap(x0, x1);
		h->ramp[i].x0 = p->ramp[i].x0 = x0;
		h->ramp[i].x1 = p->ramp[i].x1 = x1;
	}

	return 0;
}

/* everything again, for the exposure and the colour temperature of the last time */
static int bcsh_refresh(int dev)
{
	struct bcsh_info *info = bcsh_info[dev];

	tisp_bcsh_interp_by_ev(dev, info->ev, 1);
	tisp_bcsh_interp_by_ct(dev, info->ct, 1);
	tisp_bcsh_aitp_to_hard(dev);
	info->write = 1;

	return 0;
}

int tisp_bcsh_ev_update(int dev, u64 ev)
{
	if (!bcsh_info[dev])
		return 0;
	if (!tisp_bcsh_interp_by_ev(dev, min_t(u64, ev >> 10, 0xffffffff), 0)) {
		tisp_bcsh_aitp_to_hard(dev);
		bcsh_info[dev]->write = 1;
	}

	return 0;
}

int tisp_bcsh_ct_update(int dev, u64 ct)
{
	if (!bcsh_info[dev])
		return 0;
	if (bcsh_info[dev]->attr.manual == 1)
		return 1;
	if (!tisp_bcsh_interp_by_ct(dev, ct, 0)) {
		tisp_bcsh_aitp_to_hard(dev);
		bcsh_info[dev]->write = 1;
	}

	return 0;
}

/* ---- the module ---- */

int tisp_bcsh_wdr_en(int dev, int enable)
{
	return bcsh_info[dev] ? bcsh_refresh(dev) : 0;
}

/* another tuning set is in use: day or night */
int tisp_bcsh_dn_params_refresh(int dev)
{
	return bcsh_info[dev] ? bcsh_refresh(dev) : 0;
}

/* the conversion was changed */
int tisp_bcsh_refresh_by_csc(int dev)
{
	if (!bcsh_info[dev])
		return 0;
	tisp_csc_api_get(dev, &bcsh_info[dev]->csc);

	return bcsh_refresh(dev);
}

int tisp_bcsh_init(int dev)
{
	struct tisp_pm_cb *pm = &tpm_cb[TISP_PM_BCSH];
	struct bcsh_info *info;
	int i;

	BUILD_BUG_ON(sizeof(struct bcsh_param) != TISP_BCSH_PARAM_SIZE);
	BUILD_BUG_ON(offsetof(struct bcsh_param, contrast_ctl) != 180);
	BUILD_BUG_ON(offsetof(struct bcsh_param, ccm) != 286);

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	memset(info, 0, sizeof(*info));
	tisp_csc_api_get(dev, &info->csc);
	info->param = (struct bcsh_param *)tparamsP[dev]->bcsh;

	info->attr.sat_en = 1;
	for (i = 0; i < 9; i += 4)
		info->attr.matrix[i] = 1 << 16;
	memcpy(info->offset_rgb, info->param->offset_rgb, sizeof(info->offset_rgb));
	info->ct = 5000;
	info->ct_step = 64;
	info->ev_step = 16;
	info->ct_zone = -1;
	info->brightness = BCSH_NORMAL;
	info->contrast = BCSH_NORMAL;
	info->saturation = BCSH_NORMAL;
	info->hue = BCSH_NORMAL;
	bcsh_info[dev] = info;

	tisp_bcsh_interp_by_ev(dev, info->ev, 1);
	tisp_bcsh_interp_by_ct(dev, info->ct, 1);
	tisp_bcsh_aitp_to_hard(dev);
	tisp_bcsh_write_reg(dev);

	system_irq_func_set(dev, BCSH_IRQ + dev * TISP_SEC_IRQ, tisp_bcsh_fra_down_interrupt);
	system_reg_write(BCSH_VERSION, BCSH_VERSION_DATE);

	pm->get_regsize = tisp_bcsh_pm_get_regsize;
	pm->suspend = tisp_bcsh_pm_suspend;
	pm->resume = tisp_bcsh_pm_resume;

	return 0;
}

int tisp_bcsh_deinit(int dev)
{
	struct bcsh_info *info = bcsh_info[dev];

	if (info) {
		bcsh_info[dev] = NULL;
		private_kfree(info);
	}
	memset(&tpm_cb[TISP_PM_BCSH], 0, sizeof(tpm_cb[TISP_PM_BCSH]));

	return 0;
}

/* ---- the tuning tool and the user ---- */

int tisp_bcsh_param_array_get(int dev, void *buf, u32 *size)
{
	if (!bcsh_info[dev])
		return -EINVAL;
	memcpy(buf, bcsh_info[dev]->param, sizeof(struct bcsh_param));
	*size = sizeof(struct bcsh_param);

	return 0;
}

int tisp_bcsh_param_array_set(int dev, const void *buf)
{
	if (!bcsh_info[dev])
		return -EINVAL;
	memcpy(bcsh_info[dev]->param, buf, sizeof(struct bcsh_param));

	return bcsh_refresh(dev);
}

#define BCSH_API(name)							\
int tisp_bcsh_api_set_##name(int dev, const u8 *value)			\
{									\
	if (!bcsh_info[dev])						\
		return -EINVAL;						\
	bcsh_info[dev]->name = *value;					\
	tisp_bcsh_aitp_to_hard(dev);					\
	bcsh_info[dev]->write = 1;					\
									\
	return 0;							\
}									\
									\
int tisp_bcsh_api_get_##name(int dev, u8 *value)			\
{									\
	if (!bcsh_info[dev])						\
		return -EINVAL;						\
	*value = bcsh_info[dev]->name;					\
									\
	return 0;							\
}

BCSH_API(brightness)
BCSH_API(contrast)
BCSH_API(saturation)
BCSH_API(hue)

/* the user's colour matrix */
int tisp_bcsh_api_set_ccm(int dev, const struct bcsh_ccm_attr *attr)
{
	if (!bcsh_info[dev])
		return -EINVAL;
	bcsh_info[dev]->attr = *attr;

	return bcsh_refresh(dev);
}

int tisp_bcsh_api_get_ccm(int dev, struct bcsh_ccm_attr *attr)
{
	if (!bcsh_info[dev])
		return -EINVAL;
	*attr = bcsh_info[dev]->attr;

	return 0;
}

/* added to R, G and B; 1024 is 0 */
int tisp_bcsh_api_set_offset_rgb(int dev, const u16 *offset)
{
	struct bcsh_info *info = bcsh_info[dev];

	if (!info)
		return -EINVAL;
	memcpy(info->offset_rgb, offset, sizeof(info->offset_rgb));
	info->offset_manual = true;
	memcpy(info->param->offset_rgb, offset, sizeof(info->param->offset_rgb));
	tisp_bcsh_aitp_to_hard(dev);
	info->write = 1;

	return 0;
}

int tisp_bcsh_api_get_offset_rgb(int dev, u16 *offset)
{
	if (!bcsh_info[dev])
		return -EINVAL;
	memcpy(offset, bcsh_info[dev]->offset_rgb, sizeof(bcsh_info[dev]->offset_rgb));

	return 0;
}
