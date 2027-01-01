/*
 * Sharpening of the luma (ysp).
 *
 * Where nothing better is known, a parameter is named after the register that
 * it goes to, "_1" and so on for more of that register's.  The parameters
 * with a table over the gain are interpolated.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include "tiziano-3a.h"
#include "tiziano-core.h"
#include "tiziano-filters.h"
#include "tiziano-table.h"

/* one set of registers; dev only chooses the parameters */
#define YSP_BASE		0x13000
#define YSP_SEG			0x50
#define YSP_TRIG		0x80
/* tables in a row */
#define YSP_R0AC		0xac
#define YSP_STRENGTH		0x12c
#define YSP_R16C		0x16c
#define YSP_REG_LAST		0x18c
#define YSP_REG_NUM		(YSP_REG_LAST / 4 + 1)	/* one more than are saved */
#define YSP_VERSION		0x354

/* smaller changes of the gain are ignored */
#define YSP_GAIN_STEP		0x100

/* a slope: this is 0 */
#define YSP_SLOPE_ZERO		128

#define YSP_CURVE_POINTS	8

struct ysp_param {
	u8 r18c;
	u8 r000_1;
	u8 r004[3];
	u8 r008_2;
	u8 r00c[3];
	u8 r084[8];
	u8 r094[8];
	u8 r040_2;
	u8 r018[3];
	u8 r020_2;
	u8 r038_1;
	u8 r03c[4];
	u16 r008[TIZ_GAIN_POINTS];
	u16 r040_1[TIZ_GAIN_POINTS];
	u16 r010[TIZ_GAIN_POINTS];
	u16 r014[2][TIZ_GAIN_POINTS];
	u16 r02c[TIZ_GAIN_POINTS];
	u16 r034[TIZ_GAIN_POINTS];
	u16 seg[3][TIZ_GAIN_POINTS];
	u16 r0ac[64][TIZ_GAIN_POINTS];
	u8 r000[TIZ_GAIN_POINTS];
	u8 r044[3];
	u8 r048[5];
	u8 r008_1[TIZ_GAIN_POINTS];
	u8 r08c[3][TIZ_GAIN_POINTS];
	u8 r09c[3][TIZ_GAIN_POINTS];
	u8 r0a4[3][TIZ_GAIN_POINTS];
	u8 r040[TIZ_GAIN_POINTS];
	u8 strength[32][TIZ_GAIN_POINTS];
	u8 r01c[TIZ_GAIN_POINTS];
	u8 r020[TIZ_GAIN_POINTS];
	u8 r01c_1[TIZ_GAIN_POINTS];
	u8 r020_1[TIZ_GAIN_POINTS];
	u8 r028[2];
	u8 r030[2];
	u8 r038[2];
	u8 r024[3][TIZ_GAIN_POINTS];
	u8 r02c_1[2][TIZ_GAIN_POINTS];
	u8 r034_1[2][TIZ_GAIN_POINTS];
	u8 r04c[4][TIZ_GAIN_POINTS];
	u8 r16c[32][TIZ_GAIN_POINTS];
	u8 reserved;
};

/* the parameters at the current gain */
struct ysp_val {
	u16 r008;
	u16 r040_1;
	u16 r010;
	u16 r014[2];
	u16 r02c;
	u16 r034;
	u16 seg[3];
	u16 r0ac[64];
	u8 r000;
	u8 r008_1;
	u8 r08c[3];
	u8 r09c[3];
	u8 r0a4[3];
	u8 r040;
	u8 strength[32];
	u8 r01c;
	u8 r020;
	u8 r01c_1;
	u8 r020_1;
	u8 r024[3];
	u8 r02c_1[2];
	u8 r034_1[2];
	u8 r04c[4];
	u8 r16c[32];
};

#define YSP_INTP(name)		TIZ_INTP(struct ysp_param, struct ysp_val, name)

static const struct tiz_intp ysp_intp[] = {
	YSP_INTP(r008),
	YSP_INTP(r040_1),
	YSP_INTP(r010),
	YSP_INTP(r014),
	YSP_INTP(r02c),
	YSP_INTP(r034),
	YSP_INTP(seg),
	YSP_INTP(r0ac),
	YSP_INTP(r000),
	YSP_INTP(r008_1),
	YSP_INTP(r08c),
	YSP_INTP(r09c),
	YSP_INTP(r0a4),
	YSP_INTP(r040),
	YSP_INTP(strength),
	YSP_INTP(r01c),
	YSP_INTP(r020),
	YSP_INTP(r01c_1),
	YSP_INTP(r020_1),
	YSP_INTP(r024),
	YSP_INTP(r02c_1),
	YSP_INTP(r034_1),
	YSP_INTP(r04c),
	YSP_INTP(r16c),
};

static struct tiz_pipe ysp_pipe[TIZ_PIPE_NUM];

static const struct tiz_module ysp_module = {
	.offset = offsetof(struct tisp_tuning, ysp),
	.param_size = sizeof(struct ysp_param),
	.val_size = sizeof(struct ysp_val),
	.intp = ysp_intp,
	.intp_num = ARRAY_SIZE(ysp_intp),
	.pipe = ysp_pipe,
};

/* the parameters as they were at the start, for tisp_ysp_sharpness_set() */
struct ysp_param *ysp_paramsP;

/* the registers that don't follow the gain */
int tisp_ysp_noref_reg_cfg(int dev)
{
	const struct ysp_param *p = ysp_pipe[dev].param;

	system_reg_write(YSP_BASE + 0x04, (p->r004[0] & 3) | (p->r004[1] & 7) << 16 |
			(p->r004[2] & 3) << 20);
	system_reg_write(YSP_BASE + 0x0c, (p->r00c[0] & 3) | (p->r00c[1] & 3) << 10 |
			(p->r00c[2] & 3) << 20);
	system_reg_write(YSP_BASE + 0x18, (p->r018[0] & 3) | (p->r018[1] & 0xf) << 11 |
			p->r018[2] << 21);
	system_reg_write(YSP_BASE + 0x28, p->r028[0] | p->r028[1] << 10);
	system_reg_write(YSP_BASE + 0x30, p->r030[0] | p->r030[1] << 10);
	system_reg_write(YSP_BASE + 0x38, p->r038[0] | p->r038[1] << 10 |
			(p->r038_1 & 0x1f) << 21);
	system_reg_write(YSP_BASE + 0x3c, (p->r03c[0] & 1) | (p->r03c[1] & 3) << 5 |
			(p->r03c[2] & 3) << 9 | (p->r03c[3] & 3) << 14);
	system_reg_write(YSP_BASE + 0x44, (p->r044[0] & 0x1f) | (p->r044[1] & 7) << 8 |
			(p->r044[2] & 7) << 12);
	system_reg_write(YSP_BASE + 0x48, (p->r048[0] & 7) | (p->r048[1] & 7) << 4 |
			(p->r048[2] & 7) << 8 | (p->r048[3] & 7) << 12 |
			(p->r048[4] & 0xf) << 16);
	system_reg_write(YSP_BASE + 0x84, tiz_pack8(p->r084));
	system_reg_write(YSP_BASE + 0x88, tiz_pack8(&p->r084[4]));
	system_reg_write(YSP_BASE + 0x94, tiz_pack8(p->r094));
	system_reg_write(YSP_BASE + 0x98, tiz_pack8(&p->r094[4]));

	return 0;
}

/*
 * A point of a tone curve, .12: the output, .16, and the output's reciprocal.
 * The curve starts as a line and gets twice as steep every 512 from 1024 on.
 */
static u32 ysp_segment(int x, bool last_full)
{
	int shift = clamp((x - 512) >> 9, 0, 6);
	int y = (x - 512 * shift) << shift;

	if (last_full && x >= 0xfff)
		y = 0xffff;

	return (y & 0xffff) | (y ? (0x2000 + (y >> 1)) / y : 0x2000) << 17;
}

/* par: first value, slope and limit; the line stays at the limit once it gets there */
static void ysp_write_curve(u32 reg, const u8 *par)
{
	int slope = par[1] - YSP_SLOPE_ZERO;
	int limit = slope < 0 ? min(par[0], par[2]) : max(par[0], par[2]);
	u8 y[YSP_CURVE_POINTS];
	int i;

	for (i = 0; i < YSP_CURVE_POINTS; i++) {
		int val = par[0] + i * slope;

		y[i] = slope < 0 ? max(val, limit) : min(val, limit);
	}
	system_reg_write(reg, tiz_pack8(y));
	system_reg_write(reg + 4, tiz_pack8(&y[4]));
}

/* four values of 7 bits */
static u32 ysp_pack7(const u8 *v)
{
	return tiz_pack8(v) & 0x7f7f7f7f;
}

/* those that do */
int tisp_ysp_ref_reg_cfg(int dev)
{
	const struct ysp_param *p = ysp_pipe[dev].param;
	const struct ysp_val *v = ysp_pipe[dev].val;
	int i, x;

	if (!v)
		return -1;

	system_reg_write(YSP_BASE, (v->r000 & 7) | (p->r000_1 & 0x1f) << 16);
	system_reg_write(YSP_BASE + 0x08, (v->r008 & 0x3fff) | (p->r008_2 & 1) << 15 |
			v->r008_1 << 19);
	system_reg_write(YSP_BASE + 0x10, v->r010 & 0xfff);
	system_reg_write(YSP_BASE + 0x14, (v->r014[0] & 0xfff) | (v->r014[1] & 0xfff) << 15);
	system_reg_write(YSP_BASE + 0x1c, v->r01c | v->r01c_1 << 11);
	system_reg_write(YSP_BASE + 0x20, (v->r020 & 0x7f) | (v->r020_1 & 0x7f) << 10 |
			(p->r020_2 & 3) << 20);
	system_reg_write(YSP_BASE + 0x24, v->r024[0] | v->r024[1] << 12 |
			(v->r024[2] & 0x1f) << 22);
	system_reg_write(YSP_BASE + 0x2c, (v->r02c & 0x1ff) | v->r02c_1[0] << 12 |
			(v->r02c_1[1] & 0x1f) << 22);
	system_reg_write(YSP_BASE + 0x34, (v->r034 & 0x1ff) | v->r034_1[0] << 12 |
			(v->r034_1[1] & 0x1f) << 22);
	system_reg_write(YSP_BASE + 0x40, v->r040 << 1 | (v->r040_1 & 0xfff) << 11 |
			(p->r040_2 & 3) << 25);
	system_reg_write(YSP_BASE + 0x4c, ysp_pack7(v->r04c));

	/* the first point is one, the others are distances */
	for (i = 0, x = 0; i < ARRAY_SIZE(v->seg); i++) {
		x += v->seg[i];
		system_reg_write(YSP_BASE + YSP_SEG + i * 4, ysp_segment(x, i > 0));
	}

	ysp_write_curve(YSP_BASE + 0x8c, v->r08c);
	ysp_write_curve(YSP_BASE + 0x9c, v->r09c);
	ysp_write_curve(YSP_BASE + 0xa4, v->r0a4);

	for (i = 0; i < ARRAY_SIZE(v->r0ac); i += 2)
		system_reg_write(YSP_BASE + YSP_R0AC + i * 2,
				tiz_pack16(v->r0ac[i] & 0x3ff, v->r0ac[i + 1] & 0x3ff));
	for (i = 0; i < ARRAY_SIZE(v->strength); i += 2)
		system_reg_write(YSP_BASE + YSP_STRENGTH + i * 2,
				tiz_pack10(v->strength[i], v->strength[i + 1]));
	for (i = 0; i < ARRAY_SIZE(v->r16c); i += 4)
		system_reg_write(YSP_BASE + YSP_R16C + i, ysp_pack7(&v->r16c[i]));
	system_reg_write(YSP_BASE + 0x18c, p->r18c & 0xf);

	return 0;
}

/* let the registers take effect */
int tisp_ysp_reg_trig(int dev)
{
	system_reg_write(YSP_BASE + YSP_TRIG, 1);

	return 0;
}

int tisp_ysp_pm_get_regsize(int dev, u32 *num)
{
	*num += YSP_REG_NUM;

	return 0;
}

int tisp_ysp_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, YSP_BASE, YSP_BASE + YSP_TRIG - 4);
	tisp_pm_save(buf, YSP_BASE + YSP_TRIG + 4, YSP_BASE + YSP_REG_LAST);

	return 0;
}

int tisp_ysp_pm_resume(int dev)
{
	tisp_ysp_reg_trig(dev);

	return 0;
}

void tisp_ysp_intp(int dev, u32 gain)
{
	tiz_interpolate(&ysp_module, dev, gain);
}

int tisp_ysp_all_reg_refresh(int dev, u32 gain)
{
	tisp_ysp_intp(dev, gain);
	tisp_ysp_noref_reg_cfg(dev);
	tisp_ysp_ref_reg_cfg(dev);
	tisp_ysp_reg_trig(dev);

	return 0;
}

int tisp_ysp_intp_reg_refresh(int dev, u32 gain)
{
	tisp_ysp_intp(dev, gain);
	tisp_ysp_ref_reg_cfg(dev);
	tisp_ysp_reg_trig(dev);

	return 0;
}

/* new gain, 16.16: skipped while it stays closer than step to the last one */
void tisp_ysp_par_refresh(int dev, u32 gain, u32 step)
{
	switch (tiz_update_gain(&ysp_module, dev, gain, step)) {
	case TIZ_GAIN_FIRST:
		tisp_ysp_all_reg_refresh(dev, gain);
		break;
	case TIZ_GAIN_MOVED:
		tisp_ysp_intp_reg_refresh(dev, gain);
		break;
	case TIZ_GAIN_KEEP:
		break;
	}
}

int tisp_ysp_refresh(int dev, u32 gain)
{
	tisp_ysp_par_refresh(dev, gain, YSP_GAIN_STEP);

	return 0;
}

int tisp_ysp_init(int dev)
{
	int ret;

	BUILD_BUG_ON(sizeof(struct ysp_param) != TISP_YSP_PARAM_SIZE);

	ret = tiz_pipe_init(&ysp_module, dev);
	if (ret)
		return ret;
	/* there is only one, the last device's */
	if (!ysp_paramsP)
		ysp_paramsP = private_vmalloc(sizeof(*ysp_paramsP));
	if (!ysp_paramsP) {
		ISP_ERROR("no memory\n");
		tiz_pipe_deinit(&ysp_module, dev);
		return -ENOMEM;
	}
	memcpy(ysp_paramsP, ysp_pipe[dev].param, sizeof(*ysp_paramsP));

	tisp_ysp_refresh(dev, TIZ_GAIN_1X);
	system_reg_write(YSP_VERSION, 0x20230309);

	tisp_pm_set(TISP_PM_YSP, tisp_ysp_pm_get_regsize, tisp_ysp_pm_suspend, tisp_ysp_pm_resume);

	return 0;
}

int tisp_ysp_deinit(int dev)
{
	tiz_pipe_deinit(&ysp_module, dev);
	if (ysp_paramsP)
		private_vfree(ysp_paramsP);
	ysp_paramsP = NULL;
	tisp_pm_set(TISP_PM_YSP, NULL, NULL, NULL);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_ysp_param_array_get(int dev, void *buf, u32 *size)
{
	return tiz_param_get(&ysp_module, dev, buf, size);
}

int tisp_ysp_param_array_set(int dev, const void *buf)
{
	tiz_param_set(&ysp_module, dev, buf);
	tisp_ysp_all_reg_refresh(dev, ysp_pipe[dev].gain);

	return 0;
}

/* another tuning set is in use: day or night */
int tisp_ysp_dn_params_refresh(int dev)
{
	tisp_ysp_all_reg_refresh(dev, ysp_pipe[dev].gain);

	return 0;
}

/*
 * The user's sharpness: TIZ_RATIO_UNITY is the tuned one, below it the strengths
 * go towards 0, above it towards 255.
 */
int tisp_ysp_sharpness_set(int dev, int value)
{
	struct ysp_param *p = ysp_pipe[dev].param;
	const u8 *tuned;
	u8 *used;
	int i;

	/* not started */
	if (!p || !ysp_paramsP)
		return -1;

	tuned = ysp_paramsP->strength[0];
	used = p->strength[0];
	for (i = 0; i < sizeof(p->strength); i++) {
		if (value <= TIZ_RATIO_UNITY)
			used[i] = value * tuned[i] >> 7;
		else
			used[i] = tuned[i] + ((value - TIZ_RATIO_UNITY) * (255 - tuned[i]) >> 7);
	}

	return tisp_ysp_all_reg_refresh(dev, ysp_pipe[dev].gain);
}
