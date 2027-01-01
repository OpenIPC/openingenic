/*
 * Spatial (2D) noise reduction of the luma (sdns).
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
#include <linux/kernel.h>
#include "tiziano-3a.h"
#include "tiziano-core.h"
#include "tiziano-filters.h"
#include "tiziano-table.h"

#define SDNS_BASE(dev)		(0x14000 + (dev) * 0x400)
#define SDNS_TRIG		0x54
/* tables in a row: 10-bit fields with 8-bit values, two in a register */
#define SDNS_R_S		0x100
#define SDNS_R_MV		0x120
#define SDNS_R16C		0x16c
/* four bytes in a register */
#define SDNS_H_S		0x140
#define SDNS_H_MV		0x150
#define SDNS_REG_LAST		0x198
#define SDNS_REG_NUM		(SDNS_REG_LAST / 4)	/* all but SDNS_TRIG */
#define SDNS_VERSION		0x358

/* smaller changes of the gain are ignored */
#define SDNS_GAIN_STEP		0x100

struct sdns_param {
	u32 r08c;
	u32 r090;
	u8 r000[2];
	u8 r088_1;
	u8 r00c[2][TIZ_GAIN_POINTS];
	u8 r020_1;
	u8 r_s[15];
	u8 r_mv[15];
	u8 r088;
	u8 r018_2;
	u8 r020;
	u8 r034[2];
	u8 r024_1;
	u8 r02c_1;
	u8 r030_1;
	u8 r16c[7];
	u8 r17c[8];
	u8 reserved;
	u16 r010[TIZ_GAIN_POINTS];
	u8 r004[2][TIZ_GAIN_POINTS];
	u8 r010_1[2][TIZ_GAIN_POINTS];
	u8 r184[4][TIZ_GAIN_POINTS];
	u8 r188[4][TIZ_GAIN_POINTS];
	u8 h_s[16][TIZ_GAIN_POINTS];
	u8 h_mv[16][TIZ_GAIN_POINTS];
	u8 r01c[TIZ_GAIN_POINTS];
	u8 r018[TIZ_GAIN_POINTS];
	u8 r01c_1[TIZ_GAIN_POINTS];
	u8 r160[3][2][TIZ_GAIN_POINTS];
	u8 r18c[4][TIZ_GAIN_POINTS];
	u8 r190[4][TIZ_GAIN_POINTS];
	u8 r018_1[TIZ_GAIN_POINTS];
	u32 r194[2];
	u8 r094[TIZ_GAIN_POINTS];
	u8 r030[TIZ_GAIN_POINTS];
	u8 r038[2][TIZ_GAIN_POINTS];
	u8 r024[TIZ_GAIN_POINTS];
	u8 r028[2][TIZ_GAIN_POINTS];
	u8 r02c[2][TIZ_GAIN_POINTS];
};

/* the parameters at the current gain */
struct sdns_val {
	u8 r00c[2];
	u16 r010;
	u8 r004[2];
	u8 r010_1[2];
	u8 r184[4];
	u8 r188[4];
	u8 h_s[16];
	u8 h_mv[16];
	u8 r01c;
	u8 r018;
	u8 r01c_1;
	u8 r160[3][2];
	u8 r18c[4];
	u8 r190[4];
	u8 r018_1;
	u8 r094;
	u8 r030;
	u8 r038[2];
	u8 r024;
	u8 r028[2];
	u8 r02c[2];
};

#define SDNS_INTP(name)		TIZ_INTP(struct sdns_param, struct sdns_val, name)

static const struct tiz_intp sdns_intp[] = {
	SDNS_INTP(r00c),
	SDNS_INTP(r010),
	SDNS_INTP(r004),
	SDNS_INTP(r010_1),
	SDNS_INTP(r184),
	SDNS_INTP(r188),
	SDNS_INTP(h_s),
	SDNS_INTP(h_mv),
	SDNS_INTP(r01c),
	SDNS_INTP(r018),
	SDNS_INTP(r01c_1),
	SDNS_INTP(r160),
	SDNS_INTP(r18c),
	SDNS_INTP(r190),
	SDNS_INTP(r018_1),
	SDNS_INTP(r094),
	SDNS_INTP(r030),
	SDNS_INTP(r038),
	SDNS_INTP(r024),
	SDNS_INTP(r028),
	SDNS_INTP(r02c),
};

static struct tiz_pipe sdns_pipe[TIZ_PIPE_NUM];

static const struct tiz_module sdns_module = {
	.offset = offsetof(struct tisp_tuning, sdns),
	.param_size = sizeof(struct sdns_param),
	.val_size = sizeof(struct sdns_val),
	.intp = sdns_intp,
	.intp_num = ARRAY_SIZE(sdns_intp),
	.pipe = sdns_pipe,
};

/* the strength that the user set, TIZ_RATIO_UNITY for the tuned one */
static u32 sdns_ratio[TIZ_PIPE_NUM];

/* n values, an odd number; the last one alone */
static void sdns_write_pack10(u32 reg, const u8 *val, int n)
{
	int i;

	for (i = 0; i < n - 1; i += 2)
		system_reg_write(reg + i * 2, tiz_pack10(val[i], val[i + 1]));
	system_reg_write(reg + i * 2, tiz_pack10(val[i], 0));
}

static void sdns_write_pack8(u32 reg, const u8 *val, int n)
{
	int i;

	for (i = 0; i < n; i += 4)
		system_reg_write(reg + i, tiz_pack8(&val[i]));
}

/* the registers that don't follow the gain */
int tisp_sdns_noref_reg_cfg(int dev)
{
	const struct sdns_param *p = sdns_pipe[dev].param;
	u32 base = SDNS_BASE(dev);

	system_reg_write(base, p->r000[0] | p->r000[1] << 16);
	system_reg_write(base + 0x20, p->r020 | p->r020_1 << 8);
	sdns_write_pack10(base + SDNS_R_S, p->r_s, ARRAY_SIZE(p->r_s));
	sdns_write_pack10(base + SDNS_R_MV, p->r_mv, ARRAY_SIZE(p->r_mv));
	system_reg_write(base + 0x194, p->r194[0]);
	system_reg_write(base + 0x198, p->r194[1]);
	sdns_write_pack10(base + SDNS_R16C, p->r16c, ARRAY_SIZE(p->r16c));
	sdns_write_pack8(base + 0x17c, p->r17c, ARRAY_SIZE(p->r17c));
	system_reg_write(base + 0x8c, p->r08c);
	system_reg_write(base + 0x90, p->r090);
	system_reg_write(base + 0x34, p->r034[0] | p->r034[1] << 16);

	return 0;
}

/* those that do */
int tisp_sdns_ref_reg_cfg(int dev)
{
	const struct sdns_param *p = sdns_pipe[dev].param;
	const struct sdns_val *v = sdns_pipe[dev].val;
	u32 base = SDNS_BASE(dev);
	int i;

	if (!v)
		return -1;

	system_reg_write(base + 0x04, v->r004[0] << 2 | v->r004[1] << 20);
	system_reg_write(base + 0x0c, v->r00c[0] << 1 | v->r00c[1] << 18);
	system_reg_write(base + 0x10, v->r010 | v->r010_1[0] << 16 | v->r010_1[1] << 24);
	system_reg_write(base + 0x184, tiz_pack8(v->r184));
	system_reg_write(base + 0x188, tiz_pack8(v->r188));
	sdns_write_pack8(base + SDNS_H_S, v->h_s, ARRAY_SIZE(v->h_s));
	sdns_write_pack8(base + SDNS_H_MV, v->h_mv, ARRAY_SIZE(v->h_mv));
	system_reg_write(base + 0x1c, v->r01c | v->r01c_1 << 8);
	system_reg_write(base + 0x18, v->r018_1 | v->r018 << 8 | p->r018_2 << 16);
	for (i = 0; i < ARRAY_SIZE(v->r160); i++)
		system_reg_write(base + 0x160 + i * 4, tiz_pack10(v->r160[i][0], v->r160[i][1]));
	system_reg_write(base + 0x18c, tiz_pack8(v->r18c));
	system_reg_write(base + 0x190, tiz_pack8(v->r190));
	system_reg_write(base + 0x94, v->r094);
	system_reg_write(base + 0x30, p->r030_1 << 4 | v->r030 << 18);
	system_reg_write(base + 0x38, tiz_pack10(v->r038[0], v->r038[1]));
	system_reg_write(base + 0x24, p->r024_1 | v->r024 << 18);
	system_reg_write(base + 0x28, tiz_pack10(v->r028[0], v->r028[1]));
	system_reg_write(base + 0x2c, p->r02c_1 | v->r02c[0] << 8 | v->r02c[1] << 18);
	system_reg_write(base + 0x88, p->r088_1 << 16 | p->r088 << 24);

	return 0;
}

/* let the registers take effect */
int tisp_sdns_reg_trig(int dev)
{
	system_reg_write(SDNS_BASE(dev) + SDNS_TRIG, 1);

	return 0;
}

int tisp_sdns_pm_get_regsize(int dev, u32 *num)
{
	*num += SDNS_REG_NUM;

	return 0;
}

int tisp_sdns_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, SDNS_BASE(0), SDNS_BASE(0) + SDNS_TRIG - 4);
	tisp_pm_save(buf, SDNS_BASE(0) + SDNS_TRIG + 4, SDNS_BASE(0) + SDNS_REG_LAST);

	return 0;
}

int tisp_sdns_pm_resume(int dev)
{
	tisp_sdns_reg_trig(0);

	return 0;
}

void tisp_sdns_intp(int dev, u32 gain)
{
	struct sdns_val *v = sdns_pipe[dev].val;
	u32 ratio = sdns_ratio[dev];
	int i;

	if (!v)
		return;

	tiz_interpolate(&sdns_module, dev, gain);

	for (i = 0; i < ARRAY_SIZE(v->h_s); i++)
		v->h_s[i] = tisp_ratio(ratio, v->h_s[i], 16);
	v->r02c[1] = tisp_ratio(ratio, v->r02c[1], 200);
}

int tisp_sdns_all_reg_refresh(int dev, u32 gain)
{
	tisp_sdns_intp(dev, gain);
	tisp_sdns_noref_reg_cfg(dev);
	tisp_sdns_ref_reg_cfg(dev);
	tisp_sdns_reg_trig(dev);

	return 0;
}

int tisp_sdns_intp_reg_refresh(int dev, u32 gain)
{
	tisp_sdns_intp(dev, gain);
	tisp_sdns_ref_reg_cfg(dev);
	tisp_sdns_reg_trig(dev);

	return 0;
}

/* new gain, 16.16: skipped while it stays closer than step to the last one */
void tisp_sdns_par_refresh(int dev, u32 gain, u32 step)
{
	switch (tiz_update_gain(&sdns_module, dev, gain, step)) {
	case TIZ_GAIN_FIRST:
		tisp_sdns_all_reg_refresh(dev, gain);
		break;
	case TIZ_GAIN_MOVED:
		tisp_sdns_intp_reg_refresh(dev, gain);
		break;
	case TIZ_GAIN_KEEP:
		break;
	}
}

int tisp_sdns_refresh(int dev, u32 gain)
{
	tisp_sdns_par_refresh(dev, gain, SDNS_GAIN_STEP);
	/* the gain in use, or the parameters may have changed */
	tisp_sdns_all_reg_refresh(dev, sdns_pipe[dev].gain);

	return 0;
}

int tisp_sdns_init(int dev)
{
	int ret;

	BUILD_BUG_ON(sizeof(struct sdns_param) != TISP_SDNS_PARAM_SIZE);

	ret = tiz_pipe_init(&sdns_module, dev);
	if (ret)
		return ret;
	sdns_ratio[dev] = TIZ_RATIO_UNITY;
	/* leaves the gain open: the next refresh is the first one */
	tisp_sdns_all_reg_refresh(dev, TIZ_GAIN_1X);
	system_reg_write(SDNS_VERSION, 0x20220702);

	tisp_pm_set(TISP_PM_SDNS, tisp_sdns_pm_get_regsize, tisp_sdns_pm_suspend, tisp_sdns_pm_resume);

	return 0;
}

int tisp_sdns_deinit(int dev)
{
	tiz_pipe_deinit(&sdns_module, dev);
	tisp_pm_set(TISP_PM_SDNS, NULL, NULL, NULL);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_sdns_param_array_get(int dev, void *buf, u32 *size)
{
	return tiz_param_get(&sdns_module, dev, buf, size);
}

int tisp_sdns_param_array_set(int dev, const void *buf)
{
	tiz_param_set(&sdns_module, dev, buf);
	tisp_sdns_refresh(dev, sdns_pipe[dev].gain);

	return 0;
}

/* another tuning set is in use: day or night */
int tisp_sdns_dn_params_refresh(int dev)
{
	tisp_sdns_all_reg_refresh(dev, sdns_pipe[dev].gain);

	return 0;
}

void tisp_s_sdns_ratio(int dev)
{
	const struct tisp_ratio *r = &tisp_get_tuning()->ratio[dev].ratio[TISP_RATIO_SDNS];

	sdns_ratio[dev] = r->enable ? r->ratio : TIZ_RATIO_UNITY;
	tisp_sdns_refresh(dev, sdns_pipe[dev].gain);
}
