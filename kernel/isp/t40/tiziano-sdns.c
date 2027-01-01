/*
 * Spatial noise reduction of the luma (sdns).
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

#define SDNS_BASE(pipe)		(0x14000 + (pipe) * 0x400)

/* tables in a row: 10-bit fields with 8-bit values, two in a register */
#define SDNS_R_S		0x100
#define SDNS_R_MV		0x120
#define SDNS_R184		0x184
/* four bytes in a register */
#define SDNS_H_S		0x140
#define SDNS_H_MV		0x150
#define SDNS_R16C		0x16c
#define SDNS_R1D4		0x1d4

/* smaller changes of the gain are ignored */
#define SDNS_GAIN_STEP		0x100

struct sdns_param {
	u8 r000[2];
	u8 r088_1;
	u8 r004[2][TIZ_GAIN_POINTS];
	u8 r00c[2][TIZ_GAIN_POINTS];
	u16 r010[TIZ_GAIN_POINTS];
	u8 r010_1[2][TIZ_GAIN_POINTS];
	u8 r020;
	u8 r19c[4][TIZ_GAIN_POINTS];
	u8 r1a0[4][TIZ_GAIN_POINTS];
	u16 r014[TIZ_GAIN_POINTS];
	u8 r_s[15];
	u8 r_mv[15];
	u8 r160[11];
	u8 h_s[16][TIZ_GAIN_POINTS];
	u8 h_mv[16][TIZ_GAIN_POINTS];
	u8 r16c[12][TIZ_GAIN_POINTS];
	u8 r088_2;
	u8 r018_2;
	u8 r01c[TIZ_GAIN_POINTS];
	u8 r018[TIZ_GAIN_POINTS];
	u8 r01c_1[TIZ_GAIN_POINTS];
	u8 r178[2][TIZ_GAIN_POINTS];
	u8 r17c[2][TIZ_GAIN_POINTS];
	u8 r180[2][TIZ_GAIN_POINTS];
	u8 r1a4[4][TIZ_GAIN_POINTS];
	u8 r1a8[4][TIZ_GAIN_POINTS];
	u8 r018_1[TIZ_GAIN_POINTS];
	u8 r1ac[8];
	u8 r094[TIZ_GAIN_POINTS];
	u8 r020_1;
	u8 r034[2];
	u8 r024_1;
	u8 r02c_1;
	u8 r030_1;
	u8 reserved0[2];
	u32 r08c;
	u32 r090;
	u8 r184[7];
	u8 r194[8];
	u8 r030[TIZ_GAIN_POINTS];
	u8 r038[2][TIZ_GAIN_POINTS];
	u8 r024[TIZ_GAIN_POINTS];
	u8 r028[2][TIZ_GAIN_POINTS];
	u8 r02c[2][TIZ_GAIN_POINTS];
	u8 reserved1;
	u8 r03c_1;
	u8 r088_3;
	u8 r03c[2][TIZ_GAIN_POINTS];
	u8 r040[4][TIZ_GAIN_POINTS];
	u8 r088[TIZ_GAIN_POINTS];
	u8 r094_2[3];
	u16 r098;
	u8 r094_1[TIZ_GAIN_POINTS];
	u8 r09c[4][TIZ_GAIN_POINTS];
	u8 r1b4[2][TIZ_GAIN_POINTS];
	u8 r1b8[2][TIZ_GAIN_POINTS];
	u8 r1bc[TIZ_GAIN_POINTS];
	u8 r1c0[TIZ_GAIN_POINTS];
	u8 r1c4[2][TIZ_GAIN_POINTS];
	u8 r1c8[2][TIZ_GAIN_POINTS];
	u8 r1cc[TIZ_GAIN_POINTS];
	u8 r1d0[TIZ_GAIN_POINTS];
	u8 r1f4[4][TIZ_GAIN_POINTS];
	u8 r1f8[2][TIZ_GAIN_POINTS];
	u8 r1fc[4][TIZ_GAIN_POINTS];
	u8 r200[2][TIZ_GAIN_POINTS];
	u8 r1d4[32];
	u8 wdr_r004[2][TIZ_GAIN_POINTS];
	u16 wdr_r010[TIZ_GAIN_POINTS];
	u8 wdr_r010_1[2][TIZ_GAIN_POINTS];
	u8 wdr_r19c[4][TIZ_GAIN_POINTS];
	u8 wdr_r1a0[4][TIZ_GAIN_POINTS];
	u16 wdr_r014[TIZ_GAIN_POINTS];
	u8 wdr_h_s[16][TIZ_GAIN_POINTS];
	u8 wdr_h_mv[16][TIZ_GAIN_POINTS];
	u8 wdr_r16c[12][TIZ_GAIN_POINTS];
	u8 wdr_r01c[TIZ_GAIN_POINTS];
	u8 wdr_r018[TIZ_GAIN_POINTS];
	u8 wdr_r01c_1[TIZ_GAIN_POINTS];
	u8 wdr_r178[2][TIZ_GAIN_POINTS];
	u8 wdr_r17c[2][TIZ_GAIN_POINTS];
	u8 wdr_r180[2][TIZ_GAIN_POINTS];
	u8 wdr_r1a4[4][TIZ_GAIN_POINTS];
	u8 wdr_r1a8[4][TIZ_GAIN_POINTS];
	u8 wdr_r018_1[TIZ_GAIN_POINTS];
	u8 wdr_r1ac[8];
	u8 wdr_r094[TIZ_GAIN_POINTS];
	u8 wdr_r030[TIZ_GAIN_POINTS];
	u8 wdr_r038[2][TIZ_GAIN_POINTS];
	u8 wdr_r024[TIZ_GAIN_POINTS];
	u8 wdr_r028[2][TIZ_GAIN_POINTS];
	u8 wdr_r02c[2][TIZ_GAIN_POINTS];
	u8 reserved2;
	u8 wdr_r03c_1;
	u8 wdr_r03c[2][TIZ_GAIN_POINTS];
	u8 wdr_r040[4][TIZ_GAIN_POINTS];
	u8 wdr_r088[TIZ_GAIN_POINTS];
	u8 wdr_r094_1[TIZ_GAIN_POINTS];
	u8 wdr_r09c[4][TIZ_GAIN_POINTS];
	u8 wdr_r1b4[2][TIZ_GAIN_POINTS];
	u8 wdr_r1b8[2][TIZ_GAIN_POINTS];
	u8 wdr_r1bc[TIZ_GAIN_POINTS];
	u8 wdr_r1c0[TIZ_GAIN_POINTS];
	u8 wdr_r1c4[2][TIZ_GAIN_POINTS];
	u8 wdr_r1c8[2][TIZ_GAIN_POINTS];
	u8 wdr_r1cc[TIZ_GAIN_POINTS];
	u8 wdr_r1d0[TIZ_GAIN_POINTS];
	u8 wdr_r1f4[4][TIZ_GAIN_POINTS];
	u8 wdr_r1f8[2][TIZ_GAIN_POINTS];
	u8 wdr_r1fc[4][TIZ_GAIN_POINTS];
	u8 wdr_r200[2][TIZ_GAIN_POINTS];
	u8 wdr_r1d4[32];
};

/* the parameters at the current gain */
struct sdns_val {
	u8 r004[2];
	u8 r00c[2];
	u16 r010;
	u8 r010_1[2];
	u8 r19c[4];
	u8 r1a0[4];
	u16 r014;
	u8 h_s[16];
	u8 h_mv[16];
	u8 r16c[12];
	u8 r01c;
	u8 r018;
	u8 r01c_1;
	u8 r178[2];
	u8 r17c[2];
	u8 r180[2];
	u8 r1a4[4];
	u8 r1a8[4];
	u8 r018_1;
	u8 r094;
	u8 r030;
	u8 r038[2];
	u8 r024;
	u8 r028[2];
	u8 r02c[2];
	u8 r03c[2];
	u8 r040[4];
	u8 r088;
	u8 r094_1;
	u8 r09c[4];
	u8 r1b4[2];
	u8 r1b8[2];
	u8 r1bc;
	u8 r1c0;
	u8 r1c4[2];
	u8 r1c8[2];
	u8 r1cc;
	u8 r1d0;
	u8 r1f4[4];
	u8 r1f8[2];
	u8 r1fc[4];
	u8 r200[2];
};

#define SDNS_INTP(name)		TIZ_INTP(struct sdns_param, struct sdns_val, name)
#define SDNS_INTP_WDR(name)	TIZ_INTP_WDR(struct sdns_param, struct sdns_val, name)
#define SDNS_INTP_RATIO(name, max) \
				TIZ_INTP_RATIO(struct sdns_param, struct sdns_val, name, max)

static const struct tiz_intp sdns_intp[] = {
	SDNS_INTP_WDR(r004),
	SDNS_INTP(r00c),
	SDNS_INTP_WDR(r010),
	SDNS_INTP_WDR(r010_1),
	SDNS_INTP_WDR(r19c),
	SDNS_INTP_WDR(r1a0),
	SDNS_INTP_WDR(r014),
	SDNS_INTP_RATIO(h_s, 16),
	SDNS_INTP_WDR(h_mv),
	SDNS_INTP_WDR(r16c),
	SDNS_INTP_WDR(r01c),
	SDNS_INTP_WDR(r018),
	SDNS_INTP_WDR(r01c_1),
	SDNS_INTP_WDR(r178),
	SDNS_INTP_WDR(r17c),
	SDNS_INTP_WDR(r180),
	SDNS_INTP_WDR(r1a4),
	SDNS_INTP_WDR(r1a8),
	SDNS_INTP_WDR(r018_1),
	SDNS_INTP_WDR(r094),
	SDNS_INTP_WDR(r030),
	SDNS_INTP_WDR(r038),
	SDNS_INTP_WDR(r024),
	SDNS_INTP_WDR(r028),
	SDNS_INTP_WDR(r02c[0]),
	SDNS_INTP_RATIO(r02c[1], 200),
	SDNS_INTP_WDR(r03c),
	SDNS_INTP_WDR(r040),
	SDNS_INTP_WDR(r088),
	SDNS_INTP_WDR(r094_1),
	SDNS_INTP_WDR(r09c),
	SDNS_INTP_WDR(r1b4),
	SDNS_INTP_WDR(r1b8),
	SDNS_INTP_WDR(r1bc),
	SDNS_INTP_WDR(r1c0),
	SDNS_INTP_WDR(r1c4),
	SDNS_INTP_WDR(r1c8),
	SDNS_INTP_WDR(r1cc),
	SDNS_INTP_WDR(r1d0),
	SDNS_INTP_WDR(r1f4),
	SDNS_INTP_WDR(r1f8),
	SDNS_INTP_WDR(r1fc),
	SDNS_INTP_WDR(r200),
};

static struct tiz_pipe sdns_pipe[TIZ_PIPE_NUM] = {
	{ .gain = TIZ_GAIN_NONE },
	{ .gain = TIZ_GAIN_NONE },
};

static const struct tiz_module sdns_module = {
	.offset = offsetof(struct tisp_tuning, sdns),
	.param_size = sizeof(struct sdns_param),
	.val_size = sizeof(struct sdns_val),
	.intp = sdns_intp,
	.intp_num = ARRAY_SIZE(sdns_intp),
	.pipe = sdns_pipe,
};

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
int tisp_sdns_noref_reg_cfg(int pipe)
{
	const struct sdns_param *p = sdns_pipe[pipe].param;
	int wdr = sdns_pipe[pipe].wdr;
	const u8 *r1ac = wdr ? p->wdr_r1ac : p->r1ac;
	const u8 *r1d4 = wdr ? p->wdr_r1d4 : p->r1d4;
	u32 base = SDNS_BASE(pipe);

	system_reg_write(base, p->r000[0] | p->r000[1] << 16);
	system_reg_write(base + 0x20, p->r020_1 | p->r020 << 8);
	sdns_write_pack10(base + SDNS_R_S, p->r_s, ARRAY_SIZE(p->r_s));
	sdns_write_pack10(base + SDNS_R_MV, p->r_mv, ARRAY_SIZE(p->r_mv));
	system_reg_write(base + 0x160, tiz_pack8(p->r160));
	system_reg_write(base + 0x164, tiz_pack8(&p->r160[4]));
	system_reg_write(base + 0x168, p->r160[8] | p->r160[9] << 8 | p->r160[10] << 16);
	sdns_write_pack8(base + 0x1ac, r1ac, ARRAY_SIZE(p->r1ac));
	sdns_write_pack10(base + SDNS_R184, p->r184, ARRAY_SIZE(p->r184));
	sdns_write_pack8(base + 0x194, p->r194, ARRAY_SIZE(p->r194));
	system_reg_write(base + 0x8c, p->r08c);
	system_reg_write(base + 0x90, p->r090);
	system_reg_write(base + 0x34, p->r034[0] | p->r034[1] << 16);
	system_reg_write(base + 0x98, p->r098);
	sdns_write_pack8(base + SDNS_R1D4, r1d4, ARRAY_SIZE(p->r1d4));

	return 0;
}

/* those that do */
int tisp_sdns_ref_reg_cfg(int pipe)
{
	const struct sdns_param *p = sdns_pipe[pipe].param;
	const struct sdns_val *v = sdns_pipe[pipe].val;
	u32 base = SDNS_BASE(pipe);

	system_reg_write(base + 0x04, v->r004[0] << 2 | v->r004[1] << 20);
	system_reg_write(base + 0x0c, v->r00c[0] << 1 | v->r00c[1] << 18);
	system_reg_write(base + 0x10, v->r010 | v->r010_1[0] << 16 | v->r010_1[1] << 24);
	system_reg_write(base + 0x19c, tiz_pack8(v->r19c));
	system_reg_write(base + 0x1a0, tiz_pack8(v->r1a0));
	system_reg_write(base + 0x14, v->r014);
	sdns_write_pack8(base + SDNS_H_S, v->h_s, ARRAY_SIZE(v->h_s));
	sdns_write_pack8(base + SDNS_H_MV, v->h_mv, ARRAY_SIZE(v->h_mv));
	sdns_write_pack8(base + SDNS_R16C, v->r16c, ARRAY_SIZE(v->r16c));
	system_reg_write(base + 0x1c, v->r01c | v->r01c_1 << 8);
	system_reg_write(base + 0x18, v->r018_1 | v->r018 << 8 | p->r018_2 << 16);
	system_reg_write(base + 0x178, tiz_pack10(v->r178[0], v->r178[1]));
	system_reg_write(base + 0x17c, tiz_pack10(v->r17c[0], v->r17c[1]));
	system_reg_write(base + 0x180, tiz_pack10(v->r180[0], v->r180[1]));
	system_reg_write(base + 0x1a4, tiz_pack8(v->r1a4));
	system_reg_write(base + 0x1a8, tiz_pack8(v->r1a8));
	system_reg_write(base + 0x94, v->r094 | p->r094_2[0] << 8 | p->r094_2[1] << 16 |
			p->r094_2[2] << 24 | v->r094_1 << 28);
	system_reg_write(base + 0x30, p->r030_1 << 4 | v->r030 << 18);
	system_reg_write(base + 0x38, tiz_pack10(v->r038[0], v->r038[1]));
	system_reg_write(base + 0x24, p->r024_1 | v->r024 << 18);
	system_reg_write(base + 0x28, tiz_pack10(v->r028[0], v->r028[1]));
	system_reg_write(base + 0x2c, p->r02c_1 | v->r02c[0] << 8 | v->r02c[1] << 18);
	system_reg_write(base + 0x3c, (sdns_pipe[pipe].wdr ? p->wdr_r03c_1 : p->r03c_1) |
			v->r03c[0] << 8 | v->r03c[1] << 16);
	system_reg_write(base + 0x40, tiz_pack8(v->r040));
	system_reg_write(base + 0x88, p->r088_3 | v->r088 << 8 | p->r088_1 << 16 |
			p->r088_2 << 24);
	system_reg_write(base + 0x9c, tiz_pack8(v->r09c));
	system_reg_write(base + 0x1b4, tiz_pack10(v->r1b4[0], v->r1b4[1]));
	system_reg_write(base + 0x1b8, tiz_pack10(v->r1b8[0], v->r1b8[1]));
	system_reg_write(base + 0x1bc, tiz_pack10(v->r1bc, v->r1bc));
	system_reg_write(base + 0x1c0, tiz_pack10(v->r1c0, v->r1c0));
	system_reg_write(base + 0x1c4, tiz_pack10(v->r1c4[0], v->r1c4[1]));
	system_reg_write(base + 0x1c8, tiz_pack10(v->r1c8[0], v->r1c8[1]));
	system_reg_write(base + 0x1cc, tiz_pack10(v->r1cc, v->r1cc));
	system_reg_write(base + 0x1d0, tiz_pack10(v->r1d0, v->r1d0));
	system_reg_write(base + 0x1f4, tiz_pack8(v->r1f4));
	system_reg_write(base + 0x1f8, v->r1f8[0] | v->r1f8[0] << 8 | v->r1f8[1] << 16 |
			v->r1f8[1] << 24);
	system_reg_write(base + 0x1fc, tiz_pack8(v->r1fc));
	system_reg_write(base + 0x200, v->r200[0] | v->r200[0] << 8 | v->r200[1] << 16 |
			v->r200[1] << 24);

	return 0;
}

/* let the registers take effect */
int tisp_sdns_reg_trig(int pipe)
{
	system_reg_write(SDNS_BASE(pipe) + 0x54, 1);

	return 0;
}

void tisp_sdns_intp(int pipe, u32 gain)
{
	tiz_interpolate(&sdns_module, pipe, gain);
}

int tisp_sdns_wdr_en(int pipe, int en)
{
	sdns_pipe[pipe].wdr = en;

	return 0;
}

int tisp_sdns_all_reg_refresh(int pipe, u32 gain)
{
	tisp_sdns_intp(pipe, gain);
	tisp_sdns_noref_reg_cfg(pipe);
	tisp_sdns_ref_reg_cfg(pipe);
	tisp_sdns_reg_trig(pipe);

	return 0;
}

int tisp_sdns_intp_reg_refresh(int pipe, u32 gain)
{
	tisp_sdns_intp(pipe, gain);
	tisp_sdns_ref_reg_cfg(pipe);
	tisp_sdns_reg_trig(pipe);

	return 0;
}

/* new gain, 16.16: skipped while it stays closer than step to the last one */
void tisp_sdns_par_refresh(int pipe, u32 gain, u32 step)
{
	switch (tiz_update_gain(&sdns_module, pipe, gain, step)) {
	case TIZ_GAIN_FIRST:
		tisp_sdns_all_reg_refresh(pipe, gain);
		break;
	case TIZ_GAIN_MOVED:
		tisp_sdns_intp_reg_refresh(pipe, gain);
		break;
	case TIZ_GAIN_KEEP:
		break;
	}
}

int tisp_sdns_refresh(int pipe, u32 gain)
{
	tisp_sdns_par_refresh(pipe, gain, SDNS_GAIN_STEP);
	/* the gain in use, or the parameters may have changed */
	tisp_sdns_all_reg_refresh(pipe, sdns_pipe[pipe].gain);

	return 0;
}

void tisp_sdns_params_refresh(int pipe)
{
	BUILD_BUG_ON(sizeof(struct sdns_param) != TIZ_SIZEOF(struct tisp_tuning, sdns));

	tiz_param_load(&sdns_module, pipe);
}

/* the strength that the user set, TIZ_RATIO_UNITY for the tuned one */
void tisp_s_sdns_ratio(int pipe)
{
	const struct tisp_ratio *r = &tisp_get_tuning()->ratio[pipe].ratio[TISP_RATIO_SDNS];

	tiz_apply_ratio(&sdns_module, pipe, r->enable ? r->ratio : TIZ_RATIO_UNITY);
	tisp_sdns_refresh(pipe, sdns_pipe[pipe].gain);
}

static int tisp_sdns_init(int pipe)
{
	int ret = tiz_pipe_init(&sdns_module, pipe);

	if (ret)
		return ret;
	tisp_sdns_params_refresh(pipe);
	tisp_sdns_wdr_en(pipe, 0);
	/* the gain stays unset, for the first tisp_sdns_refresh() */
	tisp_sdns_all_reg_refresh(pipe, TIZ_GAIN_1X);

	return 0;
}

int tisp_sdns_main_init(void)
{
	return tisp_sdns_init(TIZ_PIPE_MAIN);
}

int tisp_sdns_main_deinit(void)
{
	tiz_pipe_deinit(&sdns_module, TIZ_PIPE_MAIN);

	return 0;
}

int tisp_sdns_sec_init(void)
{
	return tisp_sdns_init(TIZ_PIPE_SEC);
}

int tisp_sdns_sec_deinit(void)
{
	tiz_pipe_deinit(&sdns_module, TIZ_PIPE_SEC);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_sdns_param_array_get(int pipe, void *buf, u32 *size)
{
	return tiz_param_get(&sdns_module, pipe, buf, size);
}

int tisp_sdns_param_array_set(int pipe, const void *buf)
{
	tiz_param_set(&sdns_module, pipe, buf);
	tisp_sdns_refresh(pipe, sdns_pipe[pipe].gain);

	return 0;
}

/* another tuning set is in use: day or night */
int tisp_sdns_dn_params_refresh(int pipe)
{
	tisp_sdns_params_refresh(pipe);
	tisp_sdns_all_reg_refresh(pipe, sdns_pipe[pipe].gain);
	tisp_s_sdns_ratio(pipe);

	return 0;
}
