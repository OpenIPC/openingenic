/*
 * Noise reduction of the chroma after the temporal filter (cdns).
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

#define CDNS_BASE(pipe)		(0x1c000 + (pipe) * 0x80)

/* smaller changes of the gain are ignored */
#define CDNS_GAIN_STEP		0x100

struct cdns_param {
	u8 r008;
	u8 r010[TIZ_GAIN_POINTS];
	u8 r020[3][TIZ_GAIN_POINTS];
	u8 r024[3][TIZ_GAIN_POINTS];
	u8 r028[3][TIZ_GAIN_POINTS];
	u8 r02c[3][TIZ_GAIN_POINTS];
	u8 r030[3][TIZ_GAIN_POINTS];
	u8 r034[3][TIZ_GAIN_POINTS];
	u8 r038[3][TIZ_GAIN_POINTS];
	u8 r03c[3][TIZ_GAIN_POINTS];
	u8 r040[TIZ_GAIN_POINTS];
	u8 r040_1[2][TIZ_GAIN_POINTS];
	u8 r040_2[2][TIZ_GAIN_POINTS];
	u8 r050[2][TIZ_GAIN_POINTS];
	u8 wdr_r010[TIZ_GAIN_POINTS];
	u8 wdr_r020[3][TIZ_GAIN_POINTS];
	u8 wdr_r024[3][TIZ_GAIN_POINTS];
	u8 wdr_r028[3][TIZ_GAIN_POINTS];
	u8 wdr_r02c[3][TIZ_GAIN_POINTS];
	u8 wdr_r030[3][TIZ_GAIN_POINTS];
	u8 wdr_r034[3][TIZ_GAIN_POINTS];
	u8 wdr_r038[3][TIZ_GAIN_POINTS];
	u8 wdr_r03c[3][TIZ_GAIN_POINTS];
	u8 wdr_r040[TIZ_GAIN_POINTS];
	u8 wdr_r040_2[2][TIZ_GAIN_POINTS];
	u8 wdr_r050[2][TIZ_GAIN_POINTS];
};

/* the parameters at the current gain */
struct cdns_val {
	u8 r010;
	u8 r020[3];
	u8 r024[3];
	u8 r028[3];
	u8 r02c[3];
	u8 r030[3];
	u8 r034[3];
	u8 r038[3];
	u8 r03c[3];
	u8 r040;
	u8 r040_1[2];
	u8 r040_2[2];
	u8 r050[2];
};

#define CDNS_INTP(name)		TIZ_INTP(struct cdns_param, struct cdns_val, name)
#define CDNS_INTP_WDR(name)	TIZ_INTP_WDR(struct cdns_param, struct cdns_val, name)

static const struct tiz_intp cdns_intp[] = {
	CDNS_INTP_WDR(r010),
	CDNS_INTP_WDR(r020),
	CDNS_INTP_WDR(r024),
	CDNS_INTP_WDR(r028),
	CDNS_INTP_WDR(r02c),
	CDNS_INTP_WDR(r030),
	CDNS_INTP_WDR(r034),
	CDNS_INTP_WDR(r038),
	CDNS_INTP_WDR(r03c),
	CDNS_INTP_WDR(r040),
	CDNS_INTP(r040_1),
	CDNS_INTP_WDR(r040_2),
	CDNS_INTP_WDR(r050),
};

static struct tiz_pipe cdns_pipe[TIZ_PIPE_NUM] = {
	{ .gain = TIZ_GAIN_NONE },
	{ .gain = TIZ_GAIN_NONE },
};

static const struct tiz_module cdns_module = {
	.offset = offsetof(struct tisp_tuning, cdns),
	.param_size = sizeof(struct cdns_param),
	.val_size = sizeof(struct cdns_val),
	.intp = cdns_intp,
	.intp_num = ARRAY_SIZE(cdns_intp),
	.pipe = cdns_pipe,
};

/* the first of eight registers in a row with three values each */
#define CDNS_CURVE		0x20

int tisp_cdns_reg_cfg(int pipe)
{
	const struct cdns_param *p = cdns_pipe[pipe].param;
	const struct cdns_val *v = cdns_pipe[pipe].val;
	const u8 *curve[] = {
		v->r020, v->r024, v->r028, v->r02c, v->r030, v->r034, v->r038, v->r03c,
	};
	u32 base = CDNS_BASE(pipe);
	int lo, hi, slope;
	int i;

	system_reg_write(base + 0x08, p->r008);
	system_reg_write(base + 0x10, v->r010 & 0xf);
	for (i = 0; i < ARRAY_SIZE(curve); i++)
		system_reg_write(base + CDNS_CURVE + i * 4,
				curve[i][0] | curve[i][1] << 8 | curve[i][2] << 16);
	system_reg_write(base + 0x40, v->r040 | v->r040_1[0] << 8 | v->r040_1[1] << 16 |
			(v->r040_2[0] & 3) << 24 | (v->r040_2[1] & 3) << 28);

	/* a ramp from lo to hi, both signed; if they cross, both are the first one */
	lo = (s8)v->r050[0];
	hi = max_t(int, lo, (s8)v->r050[1]);
	slope = hi == lo ? 0 : 0xff0 / (hi - lo);
	system_reg_write(base + 0x50, (lo & 0xff) | (hi << 8 & 0xffff) |
			(slope << 16 & 0xfff0000));

	return 0;
}

/* let the registers take effect */
int tisp_cdns_reg_trig(int pipe)
{
	system_reg_write(CDNS_BASE(pipe) + 0x04, 1);

	return 0;
}

void tisp_cdns_intp(int pipe, u32 gain)
{
	tiz_interpolate(&cdns_module, pipe, gain);
}

int tisp_cdns_wdr_en(int pipe, int en)
{
	cdns_pipe[pipe].wdr = en;

	return 0;
}

int tisp_cdns_all_reg_refresh(int pipe, u32 gain)
{
	tisp_cdns_intp(pipe, gain);
	tisp_cdns_reg_cfg(pipe);
	tisp_cdns_reg_trig(pipe);

	return 0;
}

int tisp_cdns_intp_reg_refresh(int pipe, u32 gain)
{
	return tisp_cdns_all_reg_refresh(pipe, gain);
}

/* new gain, 16.16: skipped while it stays closer than step to the last one */
void tisp_cdns_par_refresh(int pipe, u32 gain, u32 step)
{
	if (tiz_update_gain(&cdns_module, pipe, gain, step) != TIZ_GAIN_KEEP)
		tisp_cdns_all_reg_refresh(pipe, gain);
}

int tisp_cdns_refresh(int pipe, u32 gain)
{
	tisp_cdns_par_refresh(pipe, gain, CDNS_GAIN_STEP);
	/* the gain in use, or the parameters may have changed */
	tisp_cdns_all_reg_refresh(pipe, cdns_pipe[pipe].gain);

	return 0;
}

void tisp_cdns_params_refresh(int pipe)
{
	BUILD_BUG_ON(sizeof(struct cdns_param) != TIZ_SIZEOF(struct tisp_tuning, cdns));

	tiz_param_load(&cdns_module, pipe);
}

static int tisp_cdns_init(int pipe)
{
	int ret = tiz_pipe_init(&cdns_module, pipe);

	if (ret)
		return ret;
	tisp_cdns_params_refresh(pipe);
	cdns_pipe[pipe].gain = TIZ_GAIN_NONE;
	tisp_cdns_refresh(pipe, TIZ_GAIN_1X);

	return 0;
}

int tisp_cdns_main_init(void)
{
	return tisp_cdns_init(TIZ_PIPE_MAIN);
}

int tisp_cdns_main_deinit(void)
{
	tiz_pipe_deinit(&cdns_module, TIZ_PIPE_MAIN);

	return 0;
}

int tisp_cdns_sec_init(void)
{
	return tisp_cdns_init(TIZ_PIPE_SEC);
}

int tisp_cdns_sec_deinit(void)
{
	tiz_pipe_deinit(&cdns_module, TIZ_PIPE_SEC);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_cdns_param_array_get(int pipe, void *buf, u32 *size)
{
	return tiz_param_get(&cdns_module, pipe, buf, size);
}

int tisp_cdns_param_array_set(int pipe, const void *buf)
{
	tiz_param_set(&cdns_module, pipe, buf);
	tisp_cdns_all_reg_refresh(pipe, cdns_pipe[pipe].gain);

	return 0;
}

/* another tuning set is in use: day or night */
int tisp_cdns_dn_params_refresh(int pipe)
{
	tisp_cdns_params_refresh(pipe);
	tisp_cdns_all_reg_refresh(pipe, cdns_pipe[pipe].gain);

	return 0;
}

void cdns_remove(void)
{
	int pipe;

	for (pipe = 0; pipe < TIZ_PIPE_NUM; pipe++) {
		cdns_pipe[pipe].gain = TIZ_GAIN_NONE;
		cdns_pipe[pipe].wdr = 0;
	}
}
