/*
 * Sharpening of the luma (ysp).
 *
 * Where nothing better is known, a parameter is named after the register that
 * it goes to, "_1" and so on for more of that register's.  The parameters
 * with a table over the gain are interpolated; wdr_ ones replace the ones
 * without wdr_ in WDR mode.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include "tiziano-core.h"
#include "tiziano-filters.h"
#include "tiziano-table.h"

#define YSP_BASE(pipe)		(0x13000 + (pipe) * 0x200)

/* tables in a row */
#define YSP_R0C8		0xc8
#define YSP_R128		0x128
#define YSP_R188		0x188
#define YSP_R1B8		0x1b8

/* smaller changes of the gain are ignored */
#define YSP_GAIN_STEP		0x100

/* a parameter that adds to another one or to a slope: this is 0 */
#define YSP_ADJ_ZERO		128

#define YSP_CURVE_POINTS	8

struct ysp_param {
	u8 r020_1;
	u8 r018_1[2];
	u8 r020_2[2];
	u8 r028_1[2];
	u8 r01c[4];
	u8 r014[2][TIZ_GAIN_POINTS];
	u16 r018[TIZ_GAIN_POINTS];
	u16 r020[TIZ_GAIN_POINTS];
	u16 r028[TIZ_GAIN_POINTS];
	u8 r02c[TIZ_GAIN_POINTS];
	u8 r004[2];
	u8 r07c_1;
	u16 r008[TIZ_GAIN_POINTS];
	u16 r07c[TIZ_GAIN_POINTS];
	u8 r038[2];
	u8 r03c_1;
	u8 r04c;
	u8 r0b8_adj[8];
	u8 r178_adj[8];
	u8 r0b8[8][TIZ_GAIN_POINTS];
	u8 r178[8][TIZ_GAIN_POINTS];
	u8 r0a8[16];
	u8 r038_1[3];
	u8 r088[3][TIZ_GAIN_POINTS];
	u8 r098[3][TIZ_GAIN_POINTS];
	u8 r0a0[3][TIZ_GAIN_POINTS];
	u8 r080[8];
	u8 r090[8];
	u8 r02c_2;
	u8 r044_1;
	u8 r050_1;
	u8 r02c_1[TIZ_GAIN_POINTS];
	u16 r048_1[TIZ_GAIN_POINTS];
	u16 r054_1[TIZ_GAIN_POINTS];
	u8 r0e8[3][TIZ_GAIN_POINTS];
	u8 r0f0[3][TIZ_GAIN_POINTS];
	u8 r100[3][TIZ_GAIN_POINTS];
	u8 r108[3][TIZ_GAIN_POINTS];
	u8 r0e8_adj[12];
	u8 r03c_2[3];
	u8 r040[4];
	u16 r188[16][TIZ_GAIN_POINTS];
	u8 r03c[TIZ_GAIN_POINTS];
	u8 r044[TIZ_GAIN_POINTS];
	u16 r048[TIZ_GAIN_POINTS];
	u16 r1d8[TIZ_GAIN_POINTS];
	u8 r0c8[32];
	u8 r034[8];
	u8 r04c_1[5];
	u8 r050_2;
	u16 r1b8[16][TIZ_GAIN_POINTS];
	u8 r050[TIZ_GAIN_POINTS];
	u16 r054[TIZ_GAIN_POINTS];
	u16 r1d8_1[TIZ_GAIN_POINTS];
	u8 r128[32];
	u8 r1dc_1[10];
	u8 r1dc[TIZ_GAIN_POINTS];
	u8 r000_1;
	u8 r004_1;
	u8 r000[TIZ_GAIN_POINTS];
	u8 r00c_1;
	u8 r010_1;
	u8 r07c_2;
	u8 r00c_2;
	u16 r008_1[TIZ_GAIN_POINTS];
	u16 r00c[2][TIZ_GAIN_POINTS];
	u8 r010[4][TIZ_GAIN_POINTS];
	u8 wdr_r014[2][TIZ_GAIN_POINTS];
	u16 wdr_r018[TIZ_GAIN_POINTS];
	u16 wdr_r020[TIZ_GAIN_POINTS];
	u16 wdr_r028[TIZ_GAIN_POINTS];
	u8 wdr_r02c[TIZ_GAIN_POINTS];
	u8 wdr_r01c[4];
	u16 wdr_r008[TIZ_GAIN_POINTS];
	u16 wdr_r07c[TIZ_GAIN_POINTS];
	u8 wdr_r0b8_adj[8];
	u8 wdr_r178_adj[8];
	u8 wdr_r0b8[8][TIZ_GAIN_POINTS];
	u8 wdr_r178[8][TIZ_GAIN_POINTS];
	u8 wdr_r038_1[3];
	u8 wdr_r088[3][TIZ_GAIN_POINTS];
	u8 wdr_r098[3][TIZ_GAIN_POINTS];
	u8 wdr_r0a0[3][TIZ_GAIN_POINTS];
	u8 wdr_r02c_1[TIZ_GAIN_POINTS];
	u16 wdr_r048_1[TIZ_GAIN_POINTS];
	u16 wdr_r054_1[TIZ_GAIN_POINTS];
	u8 wdr_r0e8[3][TIZ_GAIN_POINTS];
	u8 wdr_r0f0[3][TIZ_GAIN_POINTS];
	u8 wdr_r100[3][TIZ_GAIN_POINTS];
	u8 wdr_r108[3][TIZ_GAIN_POINTS];
	u8 wdr_r0e8_adj[12];	/* not used */
	u16 wdr_r188[16][TIZ_GAIN_POINTS];
	u8 wdr_r03c[TIZ_GAIN_POINTS];
	u8 wdr_r044[TIZ_GAIN_POINTS];
	u16 wdr_r048[TIZ_GAIN_POINTS];
	u16 wdr_r1d8[TIZ_GAIN_POINTS];
	u8 wdr_r0c8[32];
	u8 wdr_r034[8];
	u16 wdr_r1b8[16][TIZ_GAIN_POINTS];
	u8 wdr_r050[TIZ_GAIN_POINTS];
	u16 wdr_r054[TIZ_GAIN_POINTS];
	u16 wdr_r1d8_1[TIZ_GAIN_POINTS];
	u8 wdr_r128[32];
	u8 wdr_r1dc_1[10];
	u8 wdr_r1dc[TIZ_GAIN_POINTS];
	u8 wdr_r000[TIZ_GAIN_POINTS];
	u16 wdr_r008_1[TIZ_GAIN_POINTS];
	u16 wdr_r00c[2][TIZ_GAIN_POINTS];
	u8 wdr_r010[4][TIZ_GAIN_POINTS];
};

/* the parameters at the current gain */
struct ysp_val {
	u8 r000;
	u16 r008;
	u16 r008_1;
	u16 r00c[2];
	u8 r010[4];
	u8 r014[2];
	u16 r018;
	u16 r020;
	u16 r028;
	u8 r02c;
	u8 r02c_1;
	u8 r03c;
	u8 r044;
	u16 r048;
	u16 r1d8;
	u16 r048_1;
	u8 r050;
	u16 r054;
	u16 r1d8_1;
	u16 r054_1;
	u8 r088[3];
	u8 r098[3];
	u8 r0a0[3];
	u16 r188[16];
	u8 r0b8[8];
	u8 r178[8];
	u16 r1b8[16];
	u8 r0e8[3];
	u8 r0f0[3];
	u8 r100[3];
	u8 r108[3];
	u16 r07c;
	u8 r1dc;
};

#define YSP_INTP(name)		TIZ_INTP(struct ysp_param, struct ysp_val, name)
#define YSP_INTP_WDR(name)	TIZ_INTP_WDR(struct ysp_param, struct ysp_val, name)

static const struct tiz_intp ysp_intp[] = {
	YSP_INTP_WDR(r000),
	YSP_INTP_WDR(r008),
	YSP_INTP_WDR(r008_1),
	YSP_INTP_WDR(r00c),
	YSP_INTP_WDR(r010),
	YSP_INTP_WDR(r014),
	YSP_INTP_WDR(r018),
	YSP_INTP_WDR(r020),
	YSP_INTP_WDR(r028),
	YSP_INTP_WDR(r02c),
	YSP_INTP_WDR(r02c_1),
	YSP_INTP_WDR(r03c),
	YSP_INTP_WDR(r044),
	YSP_INTP_WDR(r048),
	YSP_INTP_WDR(r1d8),
	YSP_INTP_WDR(r048_1),
	YSP_INTP_WDR(r050),
	YSP_INTP_WDR(r054),
	YSP_INTP_WDR(r1d8_1),
	YSP_INTP_WDR(r054_1),
	YSP_INTP_WDR(r088),
	YSP_INTP_WDR(r098),
	YSP_INTP_WDR(r0a0),
	YSP_INTP_WDR(r188),
	YSP_INTP_WDR(r0b8),
	YSP_INTP_WDR(r178),
	YSP_INTP_WDR(r1b8),
	YSP_INTP_WDR(r0e8),
	YSP_INTP_WDR(r0f0),
	YSP_INTP_WDR(r100),
	YSP_INTP_WDR(r108),
	YSP_INTP_WDR(r07c),
	YSP_INTP_WDR(r1dc),
};

static struct tiz_pipe ysp_pipe[TIZ_PIPE_NUM] = {
	{ .gain = TIZ_GAIN_NONE },
	{ .gain = TIZ_GAIN_NONE },
};

static const struct tiz_module ysp_module = {
	.offset = offsetof(struct tisp_tuning, ysp),
	.param_size = sizeof(struct ysp_param),
	.val_size = sizeof(struct ysp_val),
	.intp = ysp_intp,
	.intp_num = ARRAY_SIZE(ysp_intp),
	.pipe = ysp_pipe,
};

static void ysp_write_pack8(u32 reg, const u8 *val, int n)
{
	int i;

	for (i = 0; i < n; i += 4)
		system_reg_write(reg + i, tiz_pack8(&val[i]));
}

static void ysp_write_pack16(u32 reg, const u16 *val, int n)
{
	int i;

	for (i = 0; i < n; i += 2)
		system_reg_write(reg + i * 2, tiz_pack16(val[i], val[i + 1]));
}

/* the registers that don't follow the gain */
int tisp_ysp_noref_reg_cfg(int pipe)
{
	const struct ysp_param *p = ysp_pipe[pipe].param;
	int wdr = ysp_pipe[pipe].wdr;
	const u8 *r034 = wdr ? p->wdr_r034 : p->r034;
	const u8 *r038 = wdr ? p->wdr_r038_1 : p->r038_1;
	const u8 *r1dc = wdr ? p->wdr_r1dc_1 : p->r1dc_1;
	u32 base = YSP_BASE(pipe);

	system_reg_write(base + 0x04, p->r004_1 | p->r004[0] << 16 | p->r004[1] << 20);
	system_reg_write(base + 0x30, r034[5] | r034[6] << 8 | r034[7] << 12);
	system_reg_write(base + 0x34, r034[0] | r034[1] << 4 | r034[2] << 8 |
			r034[3] << 12 | r034[4] << 16);
	system_reg_write(base + 0x38, r038[0] | r038[1] << 4 | r038[2] << 8 |
			p->r038[0] << 12 | p->r038[1] << 16);
	system_reg_write(base + 0x40, p->r040[0] | p->r040[1] << 4 | p->r040[2] << 8 |
			p->r040[3] << 16);
	system_reg_write(base + 0x4c, p->r04c | p->r04c_1[0] << 4 | p->r04c_1[1] << 8 |
			p->r04c_1[2] << 12 | p->r04c_1[3] << 16 | p->r04c_1[4] << 24);
	ysp_write_pack8(base + 0x80, p->r080, ARRAY_SIZE(p->r080));
	ysp_write_pack8(base + 0x90, p->r090, ARRAY_SIZE(p->r090));
	ysp_write_pack8(base + 0xa8, p->r0a8, ARRAY_SIZE(p->r0a8));
	ysp_write_pack8(base + YSP_R0C8, wdr ? p->wdr_r0c8 : p->r0c8, ARRAY_SIZE(p->r0c8));
	ysp_write_pack8(base + YSP_R128, wdr ? p->wdr_r128 : p->r128, ARRAY_SIZE(p->r128));
	system_reg_write(base + 0x1e0, r1dc[2] | r1dc[3] << 6 | r1dc[4] << 16 |
			r1dc[5] << 24);
	system_reg_write(base + 0x1e4, r1dc[6] | r1dc[7] << 6 | r1dc[8] << 16 |
			r1dc[9] << 24);

	return 0;
}

/* the slope's sign says from which side the limit applies */
static int ysp_limit(int val, int slope, int limit)
{
	return slope < 0 ? max(val, limit) : min(val, limit);
}

/* a line from first on that stays at the limit once it gets there */
static void ysp_curve(int *y, int first, int slope, int limit)
{
	int i;

	y[0] = first;
	for (i = 1; i < YSP_CURVE_POINTS; i++)
		y[i] = ysp_limit(y[i - 1] + slope, slope, limit);
}

/* a value below 0 or too large runs into the other fields */
static void ysp_write_curve8(u32 reg, const int *y)
{
	int i;

	for (i = 0; i < YSP_CURVE_POINTS; i += 4)
		system_reg_write(reg + i, y[i] | y[i + 1] << 8 | y[i + 2] << 16 |
				y[i + 3] << 24);
}

static void ysp_write_curve10(u32 reg, const int *y)
{
	int i;

	for (i = 0; i < YSP_CURVE_POINTS; i += 2)
		system_reg_write(reg + i * 2, y[i] << 2 | y[i + 1] << 18);
}

/* par: first value, slope and limit */
static void ysp_curve_plain(int *y, const u8 *par)
{
	int slope = par[1] - YSP_ADJ_ZERO;

	ysp_curve(y, ysp_limit(par[0], slope, par[2]), slope, par[2]);
}

/* the first value isn't limited here, and rising curves end at 128 */
static void ysp_curve_128(int *y, const u8 *par)
{
	int slope = par[1] - YSP_ADJ_ZERO;

	ysp_curve(y, par[0], slope, slope < 0 ? par[2] : min_t(int, par[2], 128));
}

/* the same as ysp_curve_plain() with an adjustment for each of the three */
static void ysp_curve_adj(int *y, const u8 *par, const u8 *adj)
{
	int first = par[0] + adj[0] - YSP_ADJ_ZERO;
	int slope = par[1] + adj[1] - 2 * YSP_ADJ_ZERO;
	int limit = par[2] + adj[2] - YSP_ADJ_ZERO;

	limit = slope < 0 ? max(limit, 0) : min(limit, 255);
	ysp_curve(y, ysp_limit(first, slope, limit), slope, limit);
}

static int ysp_adjust(int val, int adj, int shift, int max)
{
	return clamp((val + adj - YSP_ADJ_ZERO) << shift, 0, max);
}

/* those that do */
int tisp_ysp_ref_reg_cfg(int pipe)
{
	const struct ysp_param *p = ysp_pipe[pipe].param;
	const struct ysp_val *v = ysp_pipe[pipe].val;
	int wdr = ysp_pipe[pipe].wdr;
	const u8 *r01c = wdr ? p->wdr_r01c : p->r01c;
	const u8 *r0b8_adj = wdr ? p->wdr_r0b8_adj : p->r0b8_adj;
	const u8 *r178_adj = wdr ? p->wdr_r178_adj : p->r178_adj;
	const u8 *r1dc = wdr ? p->wdr_r1dc_1 : p->r1dc_1;
	u32 base = YSP_BASE(pipe);
	int y[YSP_CURVE_POINTS];
	int i;

	system_reg_write(base, v->r000 | p->r000_1 << 16);
	system_reg_write(base + 0x08, v->r008 | v->r008_1 << 16);
	system_reg_write(base + 0x0c, v->r00c[0] | p->r00c_1 << 12 | v->r00c[1] << 16 |
			p->r00c_2 << 28);
	system_reg_write(base + 0x10, tiz_pack8(v->r010) | p->r010_1 << 30);
	system_reg_write(base + 0x14, v->r014[0] | v->r014[1] << 16);
	system_reg_write(base + 0x18, v->r018 | p->r018_1[1] << 16 | p->r018_1[0] << 24);
	system_reg_write(base + 0x1c, ysp_adjust(v->r014[0], r01c[0], 0, 255) |
			ysp_adjust(v->r014[1], r01c[1], 0, 255) << 16);
	system_reg_write(base + 0x20, v->r020 | p->r020_1 << 12 | p->r020_2[1] << 16 |
			p->r020_2[0] << 24);
	/* no upper limit for these two */
	system_reg_write(base + 0x24, ysp_adjust(v->r014[0], r01c[2], 0, INT_MAX) |
			ysp_adjust(v->r014[1], r01c[3], 0, INT_MAX) << 16);
	system_reg_write(base + 0x28, v->r028 | p->r028_1[1] << 16 | p->r028_1[0] << 24);
	system_reg_write(base + 0x2c, v->r02c | v->r02c_1 << 16 | p->r02c_2 << 24);
	system_reg_write(base + 0x3c, p->r03c_2[0] | p->r03c_1 << 2 | p->r03c_2[1] << 4 |
			p->r03c_2[2] << 8 | v->r03c << 17);
	system_reg_write(base + 0x44, v->r044 | p->r044_1 << 12);
	system_reg_write(base + 0x48, v->r048 | v->r048_1 << 16);
	system_reg_write(base + 0x50, v->r050 | p->r050_1 << 12 | p->r050_2 << 16);
	system_reg_write(base + 0x54, v->r054 | v->r054_1 << 16);
	system_reg_write(base + 0x7c, p->r07c_1 | p->r07c_2 << 8 | v->r07c << 16);

	ysp_curve_128(y, v->r088);
	ysp_write_curve8(base + 0x88, y);
	ysp_curve_128(y, v->r098);
	ysp_write_curve8(base + 0x98, y);
	ysp_curve_128(y, v->r0a0);
	ysp_write_curve8(base + 0xa0, y);

	for (i = 0; i < ARRAY_SIZE(v->r0b8); i += 2)
		system_reg_write(base + 0xb8 + i * 2,
				ysp_adjust(v->r0b8[i], r0b8_adj[i], 0, 255) |
				ysp_adjust(v->r0b8[i + 1], r0b8_adj[i + 1], 0, 255) << 16);

	/* the adjustment is always the one for normal mode */
	ysp_curve_adj(y, v->r0e8, &p->r0e8_adj[0]);
	ysp_write_curve8(base + 0xe8, y);
	ysp_curve_adj(y, v->r0f0, &p->r0e8_adj[3]);
	ysp_write_curve10(base + 0xf0, y);
	ysp_curve_adj(y, v->r100, &p->r0e8_adj[6]);
	ysp_write_curve8(base + 0x100, y);
	ysp_curve_adj(y, v->r108, &p->r0e8_adj[9]);
	/* only here and only every other register is kept within its fields */
	for (i = 0; i < YSP_CURVE_POINTS; i += 4) {
		system_reg_write(base + 0x108 + i * 2, y[i] << 2 | y[i + 1] << 18);
		system_reg_write(base + 0x10c + i * 2, tiz_pack10(y[i + 2], y[i + 3]));
	}

	for (i = 0; i < ARRAY_SIZE(v->r0b8); i += 2)
		system_reg_write(base + 0x118 + i * 2, tiz_pack16(v->r0b8[i], v->r0b8[i + 1]));

	ysp_curve_plain(y, v->r0e8);
	ysp_write_curve8(base + 0x148, y);
	ysp_curve_plain(y, v->r0f0);
	ysp_write_curve10(base + 0x150, y);
	ysp_curve_plain(y, v->r100);
	ysp_write_curve8(base + 0x160, y);
	ysp_curve_plain(y, v->r108);
	ysp_write_curve10(base + 0x168, y);

	for (i = 0; i < ARRAY_SIZE(v->r178); i += 2)
		system_reg_write(base + 0x178 + i * 2,
				ysp_adjust(v->r178[i], r178_adj[i], 2, 1023) |
				ysp_adjust(v->r178[i + 1], r178_adj[i + 1], 2, 1023) << 16);
	ysp_write_pack16(base + YSP_R188, v->r188, ARRAY_SIZE(v->r188));
	for (i = 0; i < ARRAY_SIZE(v->r178); i += 2)
		system_reg_write(base + 0x1a8 + i * 2, tiz_pack10(v->r178[i], v->r178[i + 1]));
	ysp_write_pack16(base + YSP_R1B8, v->r1b8, ARRAY_SIZE(v->r1b8));
	system_reg_write(base + 0x1d8, v->r1d8 | v->r1d8_1 << 16);
	system_reg_write(base + 0x1dc, r1dc[0] | r1dc[1] << 16 | v->r1dc << 25);

	return 0;
}

/* let the registers take effect */
int tisp_ysp_reg_trig(int pipe)
{
	system_reg_write(YSP_BASE(pipe) + 0x78, 1);

	return 0;
}

void tisp_ysp_intp(int pipe, u32 gain)
{
	tiz_interpolate(&ysp_module, pipe, gain);
}

int tisp_ysp_wdr_en(int pipe, int en)
{
	ysp_pipe[pipe].wdr = en;

	return 0;
}

int tisp_ysp_all_reg_refresh(int pipe, u32 gain)
{
	tisp_ysp_intp(pipe, gain);
	tisp_ysp_noref_reg_cfg(pipe);
	tisp_ysp_ref_reg_cfg(pipe);
	tisp_ysp_reg_trig(pipe);

	return 0;
}

int tisp_ysp_intp_reg_refresh(int pipe, u32 gain)
{
	tisp_ysp_intp(pipe, gain);
	tisp_ysp_ref_reg_cfg(pipe);
	tisp_ysp_reg_trig(pipe);

	return 0;
}

/* new gain, 16.16: skipped while it stays closer than step to the last one */
void tisp_ysp_par_refresh(int pipe, u32 gain, u32 step)
{
	switch (tiz_update_gain(&ysp_module, pipe, gain, step)) {
	case TIZ_GAIN_FIRST:
		tisp_ysp_all_reg_refresh(pipe, gain);
		break;
	case TIZ_GAIN_MOVED:
		tisp_ysp_intp_reg_refresh(pipe, gain);
		break;
	case TIZ_GAIN_KEEP:
		break;
	}
}

int tisp_ysp_refresh(int pipe, u32 gain)
{
	tisp_ysp_par_refresh(pipe, gain, YSP_GAIN_STEP);
	/* the gain in use, or the parameters may have changed */
	tisp_ysp_all_reg_refresh(pipe, ysp_pipe[pipe].gain);

	return 0;
}

void tisp_ysp_params_refresh(int pipe)
{
	BUILD_BUG_ON(sizeof(struct ysp_param) != TIZ_SIZEOF(struct tisp_tuning, ysp));

	tiz_param_load(&ysp_module, pipe);
}

static int tisp_ysp_init(int pipe)
{
	int ret = tiz_pipe_init(&ysp_module, pipe);

	if (ret)
		return ret;
	tisp_ysp_params_refresh(pipe);
	ysp_pipe[pipe].gain = TIZ_GAIN_NONE;
	tisp_ysp_refresh(pipe, TIZ_GAIN_1X);

	return 0;
}

int tisp_ysp_main_init(void)
{
	return tisp_ysp_init(TIZ_PIPE_MAIN);
}

int tisp_ysp_main_deinit(void)
{
	tiz_pipe_deinit(&ysp_module, TIZ_PIPE_MAIN);

	return 0;
}

int tisp_ysp_sec_init(void)
{
	return tisp_ysp_init(TIZ_PIPE_SEC);
}

int tisp_ysp_sec_deinit(void)
{
	tiz_pipe_deinit(&ysp_module, TIZ_PIPE_SEC);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_ysp_param_array_get(int pipe, void *buf, u32 *size)
{
	return tiz_param_get(&ysp_module, pipe, buf, size);
}

int tisp_ysp_param_array_set(int pipe, const void *buf)
{
	tiz_param_set(&ysp_module, pipe, buf);
	tisp_ysp_all_reg_refresh(pipe, ysp_pipe[pipe].gain);

	return 0;
}

/* another tuning set is in use: day or night */
int tisp_ysp_dn_params_refresh(int pipe)
{
	tisp_ysp_params_refresh(pipe);
	tisp_ysp_all_reg_refresh(pipe, ysp_pipe[pipe].gain);

	return 0;
}
