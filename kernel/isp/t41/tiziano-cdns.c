/*
 * Noise reduction of the colour (cdns).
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

#define CDNS_BASE(dev)		(0x1c000 + (dev) * 0x80)
#define CDNS_TRIG		0x04
#define CDNS_CURVE(n)		(0x20 + (n) * 4)
#define CDNS_REG_LAST		0x50
#define CDNS_REG_NUM		(CDNS_REG_LAST / 4)	/* all but CDNS_TRIG */
#define CDNS_VERSION		0x35c

/* smaller changes of the gain are ignored */
#define CDNS_GAIN_STEP		0x100

struct cdns_param {
	u8 r008;
	u8 r040_1[2][TIZ_GAIN_POINTS];
	u8 r010[TIZ_GAIN_POINTS];
	u8 curve[8][3][TIZ_GAIN_POINTS];
	u8 r040[TIZ_GAIN_POINTS];
	u8 r040_2[2][TIZ_GAIN_POINTS];
	u8 r050[2][TIZ_GAIN_POINTS];
};

/* the parameters at the current gain */
struct cdns_val {
	u8 r040_1[2];
	u8 r010;
	u8 curve[8][3];
	u8 r040;
	u8 r040_2[2];
	u8 r050[2];
};

#define CDNS_INTP(name)		TIZ_INTP(struct cdns_param, struct cdns_val, name)

static const struct tiz_intp cdns_intp[] = {
	CDNS_INTP(r040_1),
	CDNS_INTP(r010),
	CDNS_INTP(curve),
	CDNS_INTP(r040),
	CDNS_INTP(r040_2),
	CDNS_INTP(r050),
};

static struct tiz_pipe cdns_pipe[TIZ_PIPE_NUM];

static const struct tiz_module cdns_module = {
	.offset = offsetof(struct tisp_tuning, cdns),
	.param_size = sizeof(struct cdns_param),
	.val_size = sizeof(struct cdns_val),
	.intp = cdns_intp,
	.intp_num = ARRAY_SIZE(cdns_intp),
	.pipe = cdns_pipe,
};

int tisp_cdns_reg_cfg(int dev)
{
	const struct cdns_param *p = cdns_pipe[dev].param;
	const struct cdns_val *v = cdns_pipe[dev].val;
	u32 base = CDNS_BASE(dev);
	int lo, hi, slope;
	int i;

	if (!v)
		return -1;

	system_reg_write(base + 0x08, p->r008);
	system_reg_write(base + 0x10, v->r010 & 0xf);
	for (i = 0; i < ARRAY_SIZE(v->curve); i++)
		system_reg_write(base + CDNS_CURVE(i), v->curve[i][0] |
				v->curve[i][1] << 8 | v->curve[i][2] << 16);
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
int tisp_cdns_reg_trig(int dev)
{
	system_reg_write(CDNS_BASE(dev) + CDNS_TRIG, 1);

	return 0;
}

int tisp_cdns_pm_get_regsize(int dev, u32 *num)
{
	*num += CDNS_REG_NUM;

	return 0;
}

int tisp_cdns_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, CDNS_BASE(0), CDNS_BASE(0));
	tisp_pm_save(buf, CDNS_BASE(0) + CDNS_TRIG + 4, CDNS_BASE(0) + CDNS_REG_LAST);

	return 0;
}

int tisp_cdns_pm_resume(int dev)
{
	tisp_cdns_reg_trig(0);

	return 0;
}

void tisp_cdns_intp(int dev, u32 gain)
{
	tiz_interpolate(&cdns_module, dev, gain);
}

int tisp_cdns_all_reg_refresh(int dev, u32 gain)
{
	tisp_cdns_intp(dev, gain);
	tisp_cdns_reg_cfg(dev);
	tisp_cdns_reg_trig(dev);

	return 0;
}

int tisp_cdns_intp_reg_refresh(int dev, u32 gain)
{
	return tisp_cdns_all_reg_refresh(dev, gain);
}

/* new gain, 16.16: skipped while it stays closer than step to the last one */
void tisp_cdns_par_refresh(int dev, u32 gain, u32 step)
{
	if (tiz_update_gain(&cdns_module, dev, gain, step) != TIZ_GAIN_KEEP)
		tisp_cdns_all_reg_refresh(dev, gain);
}

int tisp_cdns_refresh(int dev, u32 gain)
{
	tisp_cdns_par_refresh(dev, gain, CDNS_GAIN_STEP);

	return 0;
}

int tisp_cdns_init(int dev)
{
	int ret;

	BUILD_BUG_ON(sizeof(struct cdns_param) != TISP_CDNS_PARAM_SIZE);

	ret = tiz_pipe_init(&cdns_module, dev);
	if (ret)
		return ret;
	tisp_cdns_refresh(dev, TIZ_GAIN_1X);
	system_reg_write(CDNS_VERSION, 0x20220702);

	tisp_pm_set(TISP_PM_CDNS, tisp_cdns_pm_get_regsize, tisp_cdns_pm_suspend, tisp_cdns_pm_resume);

	return 0;
}

int tisp_cdns_deinit(int dev)
{
	tiz_pipe_deinit(&cdns_module, dev);
	tisp_pm_set(TISP_PM_CDNS, NULL, NULL, NULL);

	return 0;
}

/* all parameters at once, for tiziano-params.c */
int tisp_cdns_param_array_get(int dev, void *buf, u32 *size)
{
	return tiz_param_get(&cdns_module, dev, buf, size);
}

int tisp_cdns_param_array_set(int dev, const void *buf)
{
	tiz_param_set(&cdns_module, dev, buf);
	tisp_cdns_all_reg_refresh(dev, cdns_pipe[dev].gain);

	return 0;
}

/* another tuning set is in use: day or night */
int tisp_cdns_dn_params_refresh(int dev)
{
	tisp_cdns_all_reg_refresh(dev, cdns_pipe[dev].gain);

	return 0;
}

void cdns_remove(void)
{
	cdns_pipe[0].gain = TIZ_GAIN_NONE;
}
