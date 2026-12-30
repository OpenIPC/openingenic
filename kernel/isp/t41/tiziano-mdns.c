/*
 * Temporal (3D) noise reduction of luma and chroma (mdns).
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
#include <linux/mutex.h>
#include <txx-funcs.h>
#include "tiziano-3a.h"
#include "tiziano-core.h"
#include "tiziano-filters.h"
#include "tiziano-table.h"

#define MDNS_BASE(dev)		(0xf000 + (dev) * 0x800)
#define MDNS_TRIG		0x04
#define MDNS_START		0x08
#define MDNS_CTRL		0x0c
#define MDNS_CTRL_EN		0x40
#define MDNS_FUNC_Y		0x20
#define MDNS_FUNC_C		0x24
#define MDNS_FUNC_C_ON		(1 << 28)
#define MDNS_BUF_ADDR		0x40	/* the first plane's; the ISP driver sets it */
#define MDNS_REG_LAST		0x2b0
#define MDNS_REG_NUM		(MDNS_REG_LAST / 4 + 1)
#define MDNS_VERSION		0x34c

/* smaller changes of the gain are ignored */
#define MDNS_GAIN_STEP		0x100

struct mdns_param {
	u8 r020[2];
	u8 r024[7];
	u8 r00c;
	u8 r114_1[TIZ_GAIN_POINTS];
	u8 blk_size[TIZ_GAIN_POINTS];
	u8 r104[2][TIZ_GAIN_POINTS];
	u8 r110[2][TIZ_GAIN_POINTS];
	u8 r118_1[3][TIZ_GAIN_POINTS];
	u8 r11c_1[3][TIZ_GAIN_POINTS];
	u8 r13c_1[TIZ_GAIN_POINTS];
	u8 r120[2][TIZ_GAIN_POINTS];
	u8 r124[4][TIZ_GAIN_POINTS];
	u8 r130[4][TIZ_GAIN_POINTS];
	u8 r1c4[2][TIZ_GAIN_POINTS];
	u8 r1c8[4][TIZ_GAIN_POINTS];
	u8 lut[8];
	u8 r16c[4];
	u8 r17c[6][TIZ_GAIN_POINTS];
	u8 r188[4][TIZ_GAIN_POINTS];
	u8 r194[4][TIZ_GAIN_POINTS];
	u8 r1d8[4][TIZ_GAIN_POINTS];
	u8 r210[3][TIZ_GAIN_POINTS];
	u8 r230_1[2][TIZ_GAIN_POINTS];
	u8 r278[3][TIZ_GAIN_POINTS];
	u8 r114_2[TIZ_GAIN_POINTS];
	/* from here on a tuning file has a second copy, for WDR */
	u8 r114[3][TIZ_GAIN_POINTS];
	u8 r118[3][TIZ_GAIN_POINTS];
	u8 r11c[3][TIZ_GAIN_POINTS];
	u8 r13c[3][TIZ_GAIN_POINTS];
	u8 r170[4][TIZ_GAIN_POINTS];
	u8 r198[5][TIZ_GAIN_POINTS];
	u8 r150[2][TIZ_GAIN_POINTS];
	u8 r20c[TIZ_GAIN_POINTS];
	u8 r1f0[2][TIZ_GAIN_POINTS];
	u8 r1b0[TIZ_GAIN_POINTS];
	u8 r1b4[4][TIZ_GAIN_POINTS];
	u8 r1b8[TIZ_GAIN_POINTS];
	u8 r1b0_1[TIZ_GAIN_POINTS];
	u8 r1f4[4][TIZ_GAIN_POINTS];
	u8 r1f8[4][TIZ_GAIN_POINTS];
	u8 r1fc[4][TIZ_GAIN_POINTS];
	u8 r214[4][TIZ_GAIN_POINTS];
	u8 r230[TIZ_GAIN_POINTS];
	u8 r230_2[TIZ_GAIN_POINTS];
	u8 r234[2][TIZ_GAIN_POINTS];
	u8 r274[TIZ_GAIN_POINTS];
	u8 r24c[4][TIZ_GAIN_POINTS];
	u8 r238[2][TIZ_GAIN_POINTS];
	u8 r244[TIZ_GAIN_POINTS];
	u8 r264[4][TIZ_GAIN_POINTS];
	u8 r27c[4][TIZ_GAIN_POINTS];
	u8 r2a0[3][TIZ_GAIN_POINTS];
	u8 r2a4[4][TIZ_GAIN_POINTS];
	u8 r2a8[2][TIZ_GAIN_POINTS];
	u8 r2ac[2][TIZ_GAIN_POINTS];
	u8 r2b0[4][TIZ_GAIN_POINTS];
};

/* the parameters at the current gain */
struct mdns_val {
	u8 r114[3];
	u8 r114_1;
	u8 blk_size;
	u8 r104[2];
	u8 r110[2];
	u8 r118[3];
	u8 r118_1[3];
	u8 r11c[3];
	u8 r11c_1[3];
	u8 r114_2;
	u8 r13c[3];
	u8 r13c_1;
	u8 r120[2];
	u8 r124[4];
	u8 r130[4];
	u8 r1c4[2];
	u8 r1c8[4];
	u8 r170[4];
	u8 r17c[6];
	u8 r188[4];
	u8 r194[4];
	u8 r198[5];
	u8 r150[2];
	u8 r20c;
	u8 r1f0[2];
	u8 r1d8[4];
	u8 r1b0;
	u8 r1b4[4];
	u8 r1b8;
	u8 r1b0_1;
	u8 r1f4[4];
	u8 r1f8[4];
	u8 r1fc[4];
	u8 r210[3];
	u8 r214[4];
	u8 r230;
	u8 r230_1[2];
	u8 r230_2;
	u8 r234[2];
	u8 r274;
	u8 r24c[4];
	u8 r238[2];
	u8 r244;
	u8 r264[4];
	u8 r278[3];
	u8 r27c[4];
	u8 r2a0[3];
	u8 r2a4[4];
	u8 r2a8[2];
	u8 r2ac[2];
	u8 r2b0[4];
};

#define MDNS_INTP(name)		TIZ_INTP(struct mdns_param, struct mdns_val, name)

static const struct tiz_intp mdns_intp[] = {
	MDNS_INTP(r114),
	MDNS_INTP(r114_1),
	MDNS_INTP(blk_size),
	MDNS_INTP(r104),
	MDNS_INTP(r110),
	MDNS_INTP(r118),
	MDNS_INTP(r118_1),
	MDNS_INTP(r11c),
	MDNS_INTP(r11c_1),
	MDNS_INTP(r114_2),
	MDNS_INTP(r13c),
	MDNS_INTP(r13c_1),
	MDNS_INTP(r120),
	MDNS_INTP(r124),
	MDNS_INTP(r130),
	MDNS_INTP(r1c4),
	MDNS_INTP(r1c8),
	MDNS_INTP(r170),
	MDNS_INTP(r17c),
	MDNS_INTP(r188),
	MDNS_INTP(r194),
	MDNS_INTP(r198),
	MDNS_INTP(r150),
	MDNS_INTP(r20c),
	MDNS_INTP(r1f0),
	MDNS_INTP(r1d8),
	MDNS_INTP(r1b0),
	MDNS_INTP(r1b4),
	MDNS_INTP(r1b8),
	MDNS_INTP(r1b0_1),
	MDNS_INTP(r1f4),
	MDNS_INTP(r1f8),
	MDNS_INTP(r1fc),
	MDNS_INTP(r210),
	MDNS_INTP(r214),
	MDNS_INTP(r230),
	MDNS_INTP(r230_1),
	MDNS_INTP(r230_2),
	MDNS_INTP(r234),
	MDNS_INTP(r274),
	MDNS_INTP(r24c),
	MDNS_INTP(r238),
	MDNS_INTP(r244),
	MDNS_INTP(r264),
	MDNS_INTP(r278),
	MDNS_INTP(r27c),
	MDNS_INTP(r2a0),
	MDNS_INTP(r2a4),
	MDNS_INTP(r2a8),
	MDNS_INTP(r2ac),
	MDNS_INTP(r2b0),
};

static struct tiz_pipe mdns_pipe[TIZ_PIPE_NUM];

static const struct tiz_module mdns_module = {
	.offset = offsetof(struct tisp_tuning, mdns),
	.param_size = sizeof(struct mdns_param),
	.val_size = sizeof(struct mdns_val),
	.intp = mdns_intp,
	.intp_num = ARRAY_SIZE(mdns_intp),
	.pipe = mdns_pipe,
};

static struct {
	int width;		/* the picture */
	int height;
	int wdr;
	int night;		/* the last switch was to night */
} mdns_info[TIZ_PIPE_NUM];

/* for the buffer while somebody else has it */
static struct mutex mdns_buf_lock[TIZ_PIPE_NUM] = {
	__MUTEX_INITIALIZER(mdns_buf_lock[0]),
	__MUTEX_INITIALIZER(mdns_buf_lock[1]),
};

int tisp_mdns_pm_get_regsize(int dev, u32 *num)
{
	*num += MDNS_REG_NUM;

	return 0;
}

int tisp_mdns_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, MDNS_BASE(0), MDNS_BASE(0) + MDNS_REG_LAST);

	return 0;
}

int tisp_mdns_pm_resume(int dev)
{
	tisp_mdns_start(dev);

	return 0;
}

/* the hardware's curves: eight points, the first one at x = 0 */
#define MDNS_CURVE_POINTS	8

/* dist away from y0 towards y1, but not beyond it */
static u8 mdns_curve_point(int y0, int y1, int dist)
{
	return y0 < y1 ? min(y0 + dist, y1) : max(y0 - dist, y1);
}

/* x are point numbers: y0 up to x0, then a line to y1 at x1; the last point is y1 */
int tisp_mdns_reg_cfg_equation_smp(int x0, int x1, int y0, int y1, u8 *y)
{
	int start = min(x0, MDNS_CURVE_POINTS - 2);
	int end = min(max(x1, start + 1), MDNS_CURVE_POINTS - 1);
	int step = abs(y1 - y0) / (end - start);
	int i;

	for (i = 0; i < MDNS_CURVE_POINTS - 1; i++)
		y[i] = mdns_curve_point(y0, y1, max(i - start, 0) * step);
	y[MDNS_CURVE_POINTS - 1] = y1;

	return 0;
}

/* x are values, 0 to 255: y0 up to x0, then a line that reaches y1 at x1; returns x0 */
int tisp_mdns_reg_cfg_equation_dif(int x0, int x1, int y0, int y1, u8 *y)
{
	int start = min(x0, 254);
	int end = max(x1, start + 1);
	int step = (abs(y1 - y0) << 13) / (end - start);
	/* the points divide the rest of the range */
	int dist = (256 - x0) / (MDNS_CURVE_POINTS - 1);
	int i;

	for (i = 0; i < MDNS_CURVE_POINTS; i++)
		y[i] = mdns_curve_point(y0, y1, (i * dist * step) >> 13);

	return start;
}

/* par: x0, x1, y0, y1; to num sets of two registers */
static void mdns_write_smp(u32 reg, const u8 *par, int num)
{
	u8 y[MDNS_CURVE_POINTS];

	tisp_mdns_reg_cfg_equation_smp(par[0], par[1], par[2], par[3], y);
	for (; num; num--, reg += 8) {
		system_reg_write(reg, tiz_pack8(y));
		system_reg_write(reg + 4, tiz_pack8(&y[4]));
	}
}

/* to num sets of three registers; ctrl are more bits for the first one */
static void mdns_write_dif(u32 reg, const u8 *par, u32 ctrl, int num)
{
	u8 y[MDNS_CURVE_POINTS];
	int cut;

	cut = tisp_mdns_reg_cfg_equation_dif(par[0], par[1], par[2], par[3], y);
	for (; num; num--, reg += 12) {
		system_reg_write(reg, cut << 8 | ctrl);
		system_reg_write(reg + 4, tiz_pack8(y));
		system_reg_write(reg + 8, tiz_pack8(&y[4]));
	}
}

/* from up to 128, to at least 8 higher, and the slope between them */
static u32 mdns_ramp(const u8 *par)
{
	int from = min_t(int, par[0], 128);
	int to = par[1];

	if (to - from < 8)
		to += 8;

	return from | (to << 8 & 0xffff) | (1024 / (to - from) << 16 & 0xff0000);
}

static int mdns_mean(const u8 *val)
{
	return (val[0] + val[1]) >> 1;
}

/* the registers from 0x68 to 0x110: the picture in blocks */
static void mdns_blk_cfg(u32 base, const struct mdns_val *v, int width, int height)
{
	int blk = v->blk_size;
	/* what is left out at the sides */
	int skip_x = v->r104[0] * blk + width % blk;
	int skip_y = v->r104[1] * blk + height % blk;

	system_reg_write(base + 0x68, height * DIV_ROUND_UP(width, 16));
	system_reg_write(base + 0x6c, (u32)(height * DIV_ROUND_UP(width, 32)) >> 1);
	system_reg_write(base + 0x100, blk);
	system_reg_write(base + 0x104, (skip_x / 2 & 0xff) | (skip_y / 2 << 8 & 0xffff));
	system_reg_write(base + 0x108, ((width - skip_x) & 0xffff) | (height - skip_y) << 16);
	system_reg_write(base + 0x10c, ((width - skip_x) / blk & 0xffff) |
			(height - skip_y) / blk << 16);
	system_reg_write(base + 0x110, ((blk + 2048) / (blk * 2) & 0xff) |
			(v->r110[0] & 3) << 8 | (v->r110[1] & 3) << 16);
}

int tisp_mdns_reg_cfg(int dev)
{
	const struct mdns_param *p = mdns_pipe[dev].param;
	const struct mdns_val *v = mdns_pipe[dev].val;
	u32 base = MDNS_BASE(dev);
	int i;

	if (!v)
		return -1;

	mdns_blk_cfg(base, v, mdns_info[dev].width, mdns_info[dev].height);

	system_reg_write(base + 0x114, v->r114[0] | v->r114[1] << 8 |
			(v->r114[2] & 0xf) << 16 | (v->r114_2 & 1) << 23 |
			v->r114_1 << 24);
	system_reg_write(base + 0x118, v->r118[0] | v->r118[1] << 8 |
			(v->r118[2] & 0xf) << 16 | (v->r118_1[0] & 7) << 20 |
			(v->r118_1[2] & 1) << 23 | v->r118_1[1] << 24);
	system_reg_write(base + 0x11c, v->r11c[0] | v->r11c[1] << 8 |
			(v->r11c[2] & 0xf) << 16 | (v->r11c_1[0] & 7) << 20 |
			(v->r11c_1[2] & 1) << 23 | v->r11c_1[1] << 24);
	system_reg_write(base + 0x120, v->r120[0] | v->r120[1] << 16);
	mdns_write_dif(base + 0x124, v->r124, 0, 1);
	mdns_write_dif(base + 0x130, v->r130, 0, 1);
	system_reg_write(base + 0x13c, v->r13c[0] | v->r13c[1] << 8 |
			(v->r13c[2] & 0xf) << 16 | (v->r13c_1 & 7) << 20);

	/* the same table for each of three */
	system_reg_write(base + 0x150, v->r150[0] | v->r150[1] << 8 | p->lut[0] << 16 |
			p->lut[1] << 24);
	for (i = 0; i < 3; i++) {
		system_reg_write(base + 0x154 + i * 8, tiz_pack8(p->lut));
		system_reg_write(base + 0x158 + i * 8, tiz_pack8(&p->lut[4]));
	}
	system_reg_write(base + 0x16c, tiz_pack8(p->r16c));
	mdns_write_dif(base + 0x170, v->r170, 0, 1);
	mdns_write_dif(base + 0x17c, &v->r17c[2], (v->r17c[0] & 3) << 16 | v->r17c[1] << 24, 1);
	mdns_write_dif(base + 0x188, v->r188, 0, 1);
	system_reg_write(base + 0x194, tiz_pack8(v->r194));
	system_reg_write(base + 0x198, v->r198[0] | v->r198[1] << 8 | v->r198[2] << 16 |
			(v->r198[3] & 0xf) << 24 | v->r198[4] << 28);

	system_reg_write(base + 0x1b0, v->r1b0 << 8 | v->r1b0_1 << 16);
	system_reg_write(base + 0x1b4, tiz_pack8(v->r1b4));
	system_reg_write(base + 0x1b8, v->r1b8 * 0x01010101);
	/* the table between its points; the first one is fixed */
	system_reg_write(base + 0x1bc, 20 | mdns_mean(&p->lut[1]) << 8 |
			mdns_mean(&p->lut[2]) << 16 | mdns_mean(&p->lut[3]) << 24);
	system_reg_write(base + 0x1c0, mdns_mean(&p->lut[4]) | mdns_mean(&p->lut[5]) << 8 |
			mdns_mean(&p->lut[6]) << 16);
	system_reg_write(base + 0x1c4, (v->r1c4[0] & 3) | (v->r1c4[1] & 3) << 8);
	mdns_write_smp(base + 0x1c8, v->r1c8, 2);
	mdns_write_dif(base + 0x1d8, v->r1d8, 0, 2);
	system_reg_write(base + 0x1f0, v->r1f0[0] | (v->r1f0[1] & 1) << 8 |
			v->r1f0[0] << 16 | (v->r1f0[1] & 1) << 24);
	system_reg_write(base + 0x1f4, tiz_pack8(v->r1f4));
	system_reg_write(base + 0x1f8, tiz_pack8(v->r1f8));
	mdns_write_smp(base + 0x1fc, v->r1fc, 2);
	system_reg_write(base + 0x20c, v->r20c);
	system_reg_write(base + 0x210, v->r210[0] | v->r210[1] << 8 | v->r210[2] << 16);
	mdns_write_smp(base + 0x214, v->r214, 1);

	system_reg_write(base + 0x230, (v->r230_1[1] & 0xf) | v->r230 << 8 |
			(v->r230_2 & 0xf) << 16 | (v->r230_1[0] & 7) << 20);
	system_reg_write(base + 0x234, v->r234[0] | v->r234[1] << 8 | p->lut[0] << 16 |
			p->lut[1] << 24);
	system_reg_write(base + 0x238, (v->r238[0] & 3) | v->r238[0] << 8 | v->r238[1] << 16);
	system_reg_write(base + 0x23c, v->r238[0] * 0x01010101);
	system_reg_write(base + 0x240, v->r238[0] * 0x01010101);
	system_reg_write(base + 0x244, v->r244 * 0x01010101);
	system_reg_write(base + 0x248, v->r244 * 0x01010101);
	mdns_write_dif(base + 0x24c, v->r24c, 0, 2);
	mdns_write_smp(base + 0x264, v->r264, 2);
	system_reg_write(base + 0x274, v->r274);
	system_reg_write(base + 0x278, v->r278[0] | v->r278[1] << 8 | v->r278[2] << 16);
	mdns_write_smp(base + 0x27c, v->r27c, 1);

	system_reg_write(base + 0x2a0, v->r2a0[0] | v->r2a0[1] << 8 | v->r2a0[2] << 16);
	system_reg_write(base + 0x2a4, tiz_pack8(v->r2a4));
	system_reg_write(base + 0x2a8, mdns_ramp(v->r2a8));
	system_reg_write(base + 0x2ac, mdns_ramp(v->r2ac));
	system_reg_write(base + 0x2b0, tiz_pack8(v->r2b0));

	system_reg_write(base + MDNS_CTRL, (p->r00c & 0x3f) | MDNS_CTRL_EN);

	return 0;
}

/* to be called at each frame */
void tisp_mdns_start(int dev)
{
	system_reg_write(MDNS_BASE(dev) + MDNS_START, 1);
}

/* let the registers take effect */
void tisp_mdns_reg_trig(int dev)
{
	system_reg_write(MDNS_BASE(dev) + MDNS_TRIG, 1);
}

void tisp_mdns_intp(int dev, u32 gain)
{
	tiz_interpolate(&mdns_module, dev, gain);
}

int tisp_mdns_wdr_en(int dev, int enable)
{
	mdns_info[dev].wdr = enable;

	return 0;
}

/* the switches in the parameters */
int tisp_mdns_func_en(int dev)
{
	const struct mdns_param *p = mdns_pipe[dev].param;
	u32 base = MDNS_BASE(dev);

	system_reg_write(base + MDNS_FUNC_Y, (p->r020[0] & 1) | (p->r020[1] & 1) << 4);
	system_reg_write(base + MDNS_FUNC_C, (p->r024[0] & 1) | (p->r024[1] & 1) << 4 |
			(p->r024[3] & 1) << 8 | (p->r024[4] & 1) << 12 |
			(p->r024[2] & 3) << 16 | (p->r024[5] & 3) << 20 |
			(p->r024[6] & 1) << 24 | MDNS_FUNC_C_ON);

	return 0;
}

/* unlike the other modules' it leaves out tisp_mdns_reg_trig() */
int tisp_mdns_all_reg_refresh(int dev, u32 gain)
{
	tisp_mdns_intp(dev, gain);

	return tisp_mdns_reg_cfg(dev);
}

/* the switches and everything else, and take it into use */
static void mdns_apply(int dev, u32 gain)
{
	tisp_mdns_func_en(dev);
	tisp_mdns_all_reg_refresh(dev, gain);
	tisp_mdns_start(dev);
	tisp_mdns_reg_trig(dev);
}

/* new gain, 16.16: skipped while it stays closer than step to the last one */
void tisp_mdns_par_refresh(int dev, u32 gain, u32 step)
{
	switch (tiz_update_gain(&mdns_module, dev, gain, step)) {
	case TIZ_GAIN_FIRST:
		mdns_apply(dev, gain);
		break;
	case TIZ_GAIN_MOVED:
		tisp_mdns_all_reg_refresh(dev, gain);
		tisp_mdns_reg_trig(dev);
		break;
	case TIZ_GAIN_KEEP:
		break;
	}
}

int tisp_mdns_refresh(int dev, u32 gain)
{
	tisp_mdns_par_refresh(dev, gain, MDNS_GAIN_STEP);
	/* the gain in use, or the parameters may have changed */
	tisp_mdns_all_reg_refresh(dev, mdns_pipe[dev].gain);

	return 0;
}

int tisp_mdns_init(int dev, const struct tisp_sensor_info *sensor)
{
	int ret;

	BUILD_BUG_ON(sizeof(struct mdns_param) != TISP_MDNS_PARAM_SIZE);

	ret = tiz_pipe_init(&mdns_module, dev);
	if (ret)
		return ret;
	mdns_info[dev].width = sensor->width;
	mdns_info[dev].height = sensor->height;
	mdns_info[dev].wdr = sensor->wdr_en;
	mdns_info[dev].night = 0;
	tisp_mdns_refresh(dev, TIZ_GAIN_1X);
	system_reg_write(MDNS_VERSION, 0x20220702);

	tisp_pm_set(TISP_PM_MDNS, tisp_mdns_pm_get_regsize, tisp_mdns_pm_suspend,
		    tisp_mdns_pm_resume);

	return 0;
}

int tisp_mdns_deinit(int dev)
{
	tiz_pipe_deinit(&mdns_module, dev);
	tisp_pm_set(TISP_PM_MDNS, NULL, NULL, NULL);

	return 0;
}

/* another tuning set is in use; mode is 0 for the day's, 1 for the night's */
int tisp_mdns_dn_params_refresh(int dev, int mode)
{
	mdns_apply(dev, mdns_pipe[dev].gain);
	mdns_info[dev].night = mode;

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_mdns_param_array_get(int dev, void *buf, u32 *size)
{
	return tiz_param_get(&mdns_module, dev, buf, size);
}

int tisp_mdns_param_array_set(int dev, const void *buf)
{
	tiz_param_set(&mdns_module, dev, buf);
	mdns_apply(dev, mdns_pipe[dev].gain);

	return 0;
}

/*
 * A strength below TIZ_RATIO_UNITY scales towards 0, one above it towards the
 * limit.  Values from the limit on become 0, or stay with the latter.
 */
static u8 mdns_scale(u32 val, u32 ratio, u32 limit)
{
	if (ratio <= TIZ_RATIO_UNITY)
		return val < limit ? val * ratio >> 7 : 0;
	if (!val || val >= limit)
		return val;

	return val + ((ratio - TIZ_RATIO_UNITY) * (limit - val) >> 7);
}

/* the tables that the strength scales */
static const struct {
	u16 table;
	u8 limit;
} mdns_ratio_tables[] = {
	{ offsetof(struct mdns_param, r114[0]), 128 },
	{ offsetof(struct mdns_param, r118[0]), 128 },
	{ offsetof(struct mdns_param, r11c[0]), 128 },
	{ offsetof(struct mdns_param, r150[0]), 180 },
	{ offsetof(struct mdns_param, r198[2]), 255 },
};

/* the strength that the user set, TIZ_RATIO_UNITY for the tuned one */
void tisp_s_mdns_ratio(int dev)
{
	const struct tisp_ratio *r = &tisp_get_tuning()->ratio[dev].ratio[TISP_RATIO_MDNS];
	u32 ratio = r->enable ? r->ratio : TIZ_RATIO_UNITY;
	/* the source is the night's set by day, and the other way round */
	const u8 *tuned = (const u8 *)(mdns_info[dev].night ? tparams_day : tparams_night)[dev] +
			TISP_SET_MDNS;
	u8 *used = mdns_pipe[dev].param;
	int i, k;

	if (mdns_info[dev].wdr)
		tuned += sizeof(struct mdns_param) - offsetof(struct mdns_param, r114);

	for (i = 0; i < ARRAY_SIZE(mdns_ratio_tables); i++) {
		int table = mdns_ratio_tables[i].table;

		for (k = table; k < table + TIZ_GAIN_POINTS; k++)
			used[k] = mdns_scale(tuned[k], ratio, mdns_ratio_tables[i].limit);
	}
	tisp_mdns_refresh(dev, mdns_pipe[dev].gain);
}

/*
 * The filter's buffer for somebody else, such as a raw picture.  The first word
 * tells whether the hardware wrote to it in the meantime.
 */
#define MDNS_BUF_MARK		0xffffffff
#define MDNS_BUF_HEAD		32	/* bytes before what the user gets */

static u32 *mdns_buf(int dev, u32 *paddr)
{
	*paddr = system_reg_read(MDNS_BASE(dev) + MDNS_BUF_ADDR);

	return *paddr ? phys_to_virt(*paddr) : NULL;
}

/* turns the filter off and waits until the current frame is done */
int tisp_mdns_addr_alloc(int dev, void **vaddr, unsigned int *paddr)
{
	u32 bypass, addr, fps;
	u32 *buf;
	int ret = 0;

	private_mutex_lock(&mdns_buf_lock[dev]);
	buf = mdns_buf(dev, &addr);
	if (tisp_state_lock(dev))
		tisp_state_unlock();
	else
		buf = NULL;	/* the register keeps the address of memory that is given back */
	tisp_g_module_control(dev, &bypass);
	if (!buf) {
		ISP_WARNING("[%s %d] Allocation failed. The MDNS module is not enabled !!!\n",
			__func__, __LINE__);
		ret = -ENXIO;
	} else if (bypass & TOP_BYPASS_MDNS) {
		ISP_WARNING("[%s %d] Allocation failed. The address is already occupied !!!\n",
			__func__, __LINE__);
		ret = -EBUSY;
	}
	if (ret) {
		*vaddr = NULL;
		*paddr = 0;
		goto unlock;
	}

	tisp_s_module_control(dev, bypass | TOP_BYPASS_MDNS);
	if (!tisp_state_lock(dev)) {	/* stopped meanwhile */
		*vaddr = NULL;
		*paddr = 0;
		ret = -ENXIO;
		goto unlock;
	}
	*buf = MDNS_BUF_MARK;
	tisp_state_unlock();
	*paddr = addr + MDNS_BUF_HEAD;
	*vaddr = (u8 *)buf + MDNS_BUF_HEAD;
	fps = tisp_par_info.sensor[dev].fps;
	private_mdelay((fps & 0xffff) * 1000 / (fps >> 16) + 1);
unlock:
	private_mutex_unlock(&mdns_buf_lock[dev]);

	return ret;
}

void tisp_mdns_addr_free(int dev)
{
	u32 bypass, addr;
	u32 *buf;

	private_mutex_lock(&mdns_buf_lock[dev]);
	buf = mdns_buf(dev, &addr);
	tisp_g_module_control(dev, &bypass);
	if (!buf) {
		ISP_WARNING("[%s %d] Free failed. The MDNS module is not enabled !!!\n",
			__func__, __LINE__);
		goto unlock;
	}
	if (!tisp_state_lock(dev))	/* stopped, the memory may be somebody else's */
		goto unlock;
	if (*buf != MDNS_BUF_MARK)
		ISP_INFO("[%s %d] Free failed. MDNS is turned on and the data has been changed !!!\n",
			__func__, __LINE__);
	*buf = 0;
	tisp_state_unlock();
	tisp_s_module_control(dev, bypass & ~TOP_BYPASS_MDNS);
unlock:
	private_mutex_unlock(&mdns_buf_lock[dev]);
}
