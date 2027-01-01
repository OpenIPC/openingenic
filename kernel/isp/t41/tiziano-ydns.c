/*
 * Noise reduction of the luma after the temporal filter (ydns).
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

#define YDNS_BASE(dev)		(0x10000 + (dev) * 0x100)
#define YDNS_TRIG		0x04
#define YDNS_REG_LAST		0x48
#define YDNS_REG_NUM		(YDNS_REG_LAST / 4 + 1)
#define YDNS_VERSION		0x350

/* smaller changes of the gain are ignored */
#define YDNS_GAIN_STEP		0x100

struct ydns_param {
	u8 r008;
	u8 r010[2];
	u8 r040_1[2][TIZ_GAIN_POINTS];
	u8 r020[3][TIZ_GAIN_POINTS];
	u8 r024[4][TIZ_GAIN_POINTS];
	u8 r028[4][TIZ_GAIN_POINTS];
	u8 r040[TIZ_GAIN_POINTS];
	u8 r044[4][TIZ_GAIN_POINTS];
	u8 r048[4][TIZ_GAIN_POINTS];
};

/* the parameters at the current gain */
struct ydns_val {
	u8 r040_1[2];
	u8 r020[3];
	u8 r024[4];
	u8 r028[4];
	u8 r040;
	u8 r044[4];
	u8 r048[4];
};

#define YDNS_INTP(name)		TIZ_INTP(struct ydns_param, struct ydns_val, name)

static const struct tiz_intp ydns_intp[] = {
	YDNS_INTP(r040_1),
	YDNS_INTP(r020),
	YDNS_INTP(r024),
	YDNS_INTP(r028),
	YDNS_INTP(r040),
	YDNS_INTP(r044),
	YDNS_INTP(r048),
};

static struct tiz_pipe ydns_pipe[TIZ_PIPE_NUM];

static const struct tiz_module ydns_module = {
	.offset = offsetof(struct tisp_tuning, ydns),
	.param_size = sizeof(struct ydns_param),
	.val_size = sizeof(struct ydns_val),
	.intp = ydns_intp,
	.intp_num = ARRAY_SIZE(ydns_intp),
	.pipe = ydns_pipe,
};

int tisp_ydns_reg_cfg(int dev)
{
	const struct ydns_param *p = ydns_pipe[dev].param;
	const struct ydns_val *v = ydns_pipe[dev].val;
	u32 base = YDNS_BASE(dev);

	if (!v)
		return -1;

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
int tisp_ydns_reg_trig(int dev)
{
	system_reg_write(YDNS_BASE(dev) + YDNS_TRIG, 1);

	return 0;
}

int tisp_ydns_pm_get_regsize(int dev, u32 *num)
{
	*num += YDNS_REG_NUM;

	return 0;
}

int tisp_ydns_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, YDNS_BASE(0), YDNS_BASE(0) + YDNS_REG_LAST);

	return 0;
}

int tisp_ydns_pm_resume(int dev)
{
	tisp_ydns_reg_trig(dev);

	return 0;
}

void tisp_ydns_intp(int dev, u32 gain)
{
	tiz_interpolate(&ydns_module, dev, gain);
}

int tisp_ydns_all_reg_refresh(int dev, u32 gain)
{
	tisp_ydns_intp(dev, gain);
	tisp_ydns_reg_cfg(dev);
	tisp_ydns_reg_trig(dev);

	return 0;
}

int tisp_ydns_intp_reg_refresh(int dev, u32 gain)
{
	return tisp_ydns_all_reg_refresh(dev, gain);
}

/* new gain, 16.16: skipped while it stays closer than YDNS_GAIN_STEP to the last one */
void tisp_ydns_par_refresh(int dev, u32 gain)
{
	if (tiz_update_gain(&ydns_module, dev, gain, YDNS_GAIN_STEP) != TIZ_GAIN_KEEP)
		tisp_ydns_all_reg_refresh(dev, gain);
}

int tisp_ydns_refresh(int dev, u32 gain)
{
	tisp_ydns_par_refresh(dev, gain);
	/* the gain in use, or the parameters may have changed */
	tisp_ydns_all_reg_refresh(dev, ydns_pipe[dev].gain);

	return 0;
}

int tisp_ydns_init(int dev)
{
	int ret;

	BUILD_BUG_ON(sizeof(struct ydns_param) != TISP_YDNS_PARAM_SIZE);

	ret = tiz_pipe_init(&ydns_module, dev);
	if (ret)
		return ret;
	tisp_ydns_refresh(dev, TIZ_GAIN_1X);
	system_reg_write(YDNS_VERSION, 0x20220702);

	tisp_pm_set(TISP_PM_YDNS, tisp_ydns_pm_get_regsize, tisp_ydns_pm_suspend, tisp_ydns_pm_resume);

	return 0;
}

int tisp_ydns_deinit(int dev)
{
	tiz_pipe_deinit(&ydns_module, dev);
	tisp_pm_set(TISP_PM_YDNS, NULL, NULL, NULL);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_ydns_param_array_get(int dev, void *buf, u32 *size)
{
	return tiz_param_get(&ydns_module, dev, buf, size);
}

int tisp_ydns_param_array_set(int dev, const void *buf)
{
	tiz_param_set(&ydns_module, dev, buf);
	tisp_ydns_all_reg_refresh(dev, ydns_pipe[dev].gain);

	return 0;
}

/* another tuning set is in use: day or night */
int tisp_ydns_dn_params_refresh(int dev)
{
	tisp_ydns_all_reg_refresh(dev, ydns_pipe[dev].gain);

	return 0;
}
