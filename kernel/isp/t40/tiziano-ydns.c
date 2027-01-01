/*
 * Noise reduction of the luma after the temporal filter (ydns).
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

#define YDNS_BASE(pipe)		(0x10000 + (pipe) * 0x100)

/* smaller changes of the gain are ignored */
#define YDNS_GAIN_STEP		0x100

struct ydns_param {
	u8 r008;
	u8 r010[2];
	u8 r020[3][TIZ_GAIN_POINTS];
	u8 r024[4][TIZ_GAIN_POINTS];
	u8 r028[4][TIZ_GAIN_POINTS];
	u8 r040[TIZ_GAIN_POINTS];
	u8 r040_1[2][TIZ_GAIN_POINTS];
	u8 r044[4][TIZ_GAIN_POINTS];
	u8 r048[4][TIZ_GAIN_POINTS];
	u8 wdr_r020[3][TIZ_GAIN_POINTS];
	u8 wdr_r024[4][TIZ_GAIN_POINTS];
	u8 wdr_r028[4][TIZ_GAIN_POINTS];
	u8 wdr_r040[TIZ_GAIN_POINTS];
	u8 wdr_r044[4][TIZ_GAIN_POINTS];
	u8 wdr_r048[4][TIZ_GAIN_POINTS];
};

/* the parameters at the current gain */
struct ydns_val {
	u8 r020[3];
	u8 r024[4];
	u8 r028[4];
	u8 r040;
	u8 r040_1[2];
	u8 r044[4];
	u8 r048[4];
};

#define YDNS_INTP(name)		TIZ_INTP(struct ydns_param, struct ydns_val, name)
#define YDNS_INTP_WDR(name)	TIZ_INTP_WDR(struct ydns_param, struct ydns_val, name)

static const struct tiz_intp ydns_intp[] = {
	YDNS_INTP_WDR(r020),
	YDNS_INTP_WDR(r024),
	YDNS_INTP_WDR(r028),
	YDNS_INTP_WDR(r040),
	YDNS_INTP(r040_1),
	YDNS_INTP_WDR(r044),
	YDNS_INTP_WDR(r048),
};

static struct tiz_pipe ydns_pipe[TIZ_PIPE_NUM] = {
	{ .gain = TIZ_GAIN_NONE },
	{ .gain = TIZ_GAIN_NONE },
};

static const struct tiz_module ydns_module = {
	.offset = offsetof(struct tisp_tuning, ydns),
	.param_size = sizeof(struct ydns_param),
	.val_size = sizeof(struct ydns_val),
	.intp = ydns_intp,
	.intp_num = ARRAY_SIZE(ydns_intp),
	.pipe = ydns_pipe,
};

int tisp_ydns_reg_cfg(int pipe)
{
	const struct ydns_param *p = ydns_pipe[pipe].param;
	const struct ydns_val *v = ydns_pipe[pipe].val;
	u32 base = YDNS_BASE(pipe);

	system_reg_write(base + 0x08, p->r008);
	system_reg_write(base + 0x10, (p->r010[0] & 1) | (p->r010[1] & 1) << 4);
	system_reg_write(base + 0x20, v->r020[0] | (v->r020[1] & 3) << 8 |
			(v->r020[2] & 3) << 12);
	system_reg_write(base + 0x24, tiz_pack8(v->r024));
	system_reg_write(base + 0x28, tiz_pack8(v->r028));
	system_reg_write(base + 0x40, v->r040 | v->r040_1[0] << 8 | v->r040_1[1] << 16);
	system_reg_write(base + 0x44, tiz_pack8(v->r044));
	system_reg_write(base + 0x48, tiz_pack8(v->r048));

	return 0;
}

/* let the registers take effect */
int tisp_ydns_reg_trig(int pipe)
{
	system_reg_write(YDNS_BASE(pipe) + 0x04, 1);

	return 0;
}

void tisp_ydns_intp(int pipe, u32 gain)
{
	tiz_interpolate(&ydns_module, pipe, gain);
}

int tisp_ydns_wdr_en(int pipe, int en)
{
	ydns_pipe[pipe].wdr = en;

	return 0;
}

int tisp_ydns_all_reg_refresh(int pipe, u32 gain)
{
	tisp_ydns_intp(pipe, gain);
	tisp_ydns_reg_cfg(pipe);
	tisp_ydns_reg_trig(pipe);

	return 0;
}

int tisp_ydns_intp_reg_refresh(int pipe, u32 gain)
{
	return tisp_ydns_all_reg_refresh(pipe, gain);
}

/* new gain, 16.16: skipped while it stays closer than step to the last one */
void tisp_ydns_par_refresh(int pipe, u32 gain, u32 step)
{
	if (tiz_update_gain(&ydns_module, pipe, gain, step) != TIZ_GAIN_KEEP)
		tisp_ydns_all_reg_refresh(pipe, gain);
}

int tisp_ydns_refresh(int pipe, u32 gain)
{
	tisp_ydns_par_refresh(pipe, gain, YDNS_GAIN_STEP);
	/* the gain in use, or the parameters may have changed */
	tisp_ydns_all_reg_refresh(pipe, ydns_pipe[pipe].gain);

	return 0;
}

void tisp_ydns_params_refresh(int pipe)
{
	BUILD_BUG_ON(sizeof(struct ydns_param) != TIZ_SIZEOF(struct tisp_tuning, ydns));

	tiz_param_load(&ydns_module, pipe);
}

static int tisp_ydns_init(int pipe)
{
	int ret = tiz_pipe_init(&ydns_module, pipe);

	if (ret)
		return ret;
	tisp_ydns_params_refresh(pipe);
	ydns_pipe[pipe].gain = TIZ_GAIN_NONE;
	tisp_ydns_refresh(pipe, TIZ_GAIN_1X);

	return 0;
}

int tisp_ydns_main_init(void)
{
	return tisp_ydns_init(TIZ_PIPE_MAIN);
}

int tisp_ydns_main_deinit(void)
{
	tiz_pipe_deinit(&ydns_module, TIZ_PIPE_MAIN);

	return 0;
}

int tisp_ydns_sec_init(void)
{
	return tisp_ydns_init(TIZ_PIPE_SEC);
}

int tisp_ydns_sec_deinit(void)
{
	tiz_pipe_deinit(&ydns_module, TIZ_PIPE_SEC);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_ydns_param_array_get(int pipe, void *buf, u32 *size)
{
	return tiz_param_get(&ydns_module, pipe, buf, size);
}

int tisp_ydns_param_array_set(int pipe, const void *buf)
{
	tiz_param_set(&ydns_module, pipe, buf);
	tisp_ydns_all_reg_refresh(pipe, ydns_pipe[pipe].gain);

	return 0;
}

/* another tuning set is in use: day or night */
int tisp_ydns_dn_params_refresh(int pipe)
{
	tisp_ydns_params_refresh(pipe);
	tisp_ydns_all_reg_refresh(pipe, ydns_pipe[pipe].gain);

	return 0;
}
