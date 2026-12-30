/*
 * T41 black level correction: takes the sensor's black level off, for the long
 * and the short exposure each, and makes up for the lost range with a digital
 * gain, which is also the place for AE's digital gain.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-lens.h"
#include "tiziano-3a.h"

/* registers; there is one set, for both pipelines */
#define BLC_UPDATE		0x2000	/* 1: take the new values */
#define BLC_VALUE(frame)	(0x2004 + (frame) * 0x10)	/* three registers */
#define BLC_MIN(frame)		(0x2010 + (frame) * 0x10)
#define BLC_DGAIN(frame)	(0x2024 + (frame) * 0x0c)	/* two registers, the second: */
#define BLC_DGAIN_UNUSED	(0x400 << 16)
#define BLC_DGAIN_SHIFT(frame)	(0x202c + (frame) * 0x0c)
#define BLC_REG_LAST		0x2038
#define BLC_VERSION		0x030c
#define BLC_VERSION_DATE	0x20220721

/* the parameters of a frame, as in the tuning file */
struct blc_tool_para {
	u16 blc[BLC_COLOURS][LENS_GAIN_POINTS];		/* over the analog gain */
};

struct blc_channel {
	u32 again;
	int self_gain;			/* gives the full range again, 4096 is 1.0 */
	u32 reserved;
	u16 blc[BLC_COLOURS];
	u16 value[BLC_COLOURS + 1];	/* in the order of the colour filters, the first once more */
	u16 reserved1;
};

struct blc_info {
	struct blc_tool_para *tool[BLC_FRAMES];
	struct blc_channel ch[BLC_FRAMES];
	u8 bayer;
	u8 manual;			/* the black levels are the user's */
};

static struct blc_info *blc_info[TISP_PIPE_NUM];

int tisp_blc_pm_get_regsize(int dev, u32 *num)
{
	*num += (BLC_REG_LAST - BLC_VALUE(0)) / 4 + 1;
	return 0;
}

int tisp_blc_pm_resume(int dev)
{
	system_reg_write(BLC_UPDATE, 1);
	return 0;
}

int tisp_blc_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, BLC_VALUE(0), BLC_REG_LAST);
	return 0;
}

int tisp_blc_calc_self_gain(int r, int gr, int gb, int b)
{
	return lens_self_gain(max(max(r, gr), max(gb, b)));
}

void tisp_blc_rgb2channel(int dev, int frame)
{
	/* the colour of each value, by the order of the sensor's colour filters */
	static const u8 order[4][BLC_COLOURS] = {
		{ BLC_R, BLC_GR, BLC_GB, BLC_B },
		{ BLC_B, BLC_GB, BLC_GR, BLC_R },
		{ BLC_GR, BLC_R, BLC_B, BLC_GB },
		{ BLC_GB, BLC_B, BLC_R, BLC_GR },
	};
	struct blc_channel *ch = &blc_info[dev]->ch[frame];
	int i;

	for (i = 0; i < BLC_COLOURS; i++)
		ch->value[i] = ch->blc[order[blc_info[dev]->bayer][i]];
	ch->value[BLC_COLOURS] = ch->value[0];
}

int tisp_blc_write_reg(int dev, int frame)
{
	const u16 *value = blc_info[dev]->ch[frame].value;
	u32 reg = BLC_VALUE(frame);

	lens_write_pair(reg, value[0], value[1], 0xfff);
	lens_write_pair(reg + 4, value[2], value[3], 0xfff);
	system_reg_write(reg + 8, value[4] & 0xfff);
	system_reg_write(BLC_UPDATE, 1);
	return 0;
}

/* the black levels at the analog gain */
int tisp_blc_ag_interp(int dev, int frame)
{
	struct blc_info *info = blc_info[dev];
	struct blc_channel *ch = &info->ch[frame];
	int i;

	if (info->manual)
		return 0;
	for (i = 0; i < BLC_COLOURS; i++)
		ch->blc[i] = tisp_simple_intp_int16(ch->again >> 16, ch->again & 0xffff,
						    info->tool[frame]->blc[i]);
	ch->self_gain = tisp_blc_calc_self_gain(ch->blc[BLC_R], ch->blc[BLC_GR],
						ch->blc[BLC_GB], ch->blc[BLC_B]);
	return 0;
}

int tisp_blc_again_update(int dev, int frame, u64 again)
{
	struct blc_info *info = blc_info[dev];

	/* AE's events may come after deinit */
	if (!info || info->manual == 1)
		return 0;
	info->ch[frame].again = again;
	tisp_blc_ag_interp(dev, frame);
	tisp_blc_rgb2channel(dev, frame);
	tisp_blc_write_reg(dev, frame);
	return 0;
}

static void blc_write_all(int dev)
{
	int frame;

	for (frame = 0; frame < BLC_FRAMES; frame++)
		tisp_blc_rgb2channel(dev, frame);
	for (frame = 0; frame < BLC_FRAMES; frame++)
		tisp_blc_write_reg(dev, frame);
}

int tisp_blc_dn_params_refresh(int dev)
{
	tisp_blc_ag_interp(dev, BLC_LONG);
	tisp_blc_ag_interp(dev, BLC_SHORT);
	blc_write_all(dev);
	return 0;
}

int tisp_blc_init(int dev, const struct tisp_sensor_info *sensor)
{
	struct blc_info *info;
	int frame;

	BUILD_BUG_ON(sizeof(struct blc_tool_para) * BLC_FRAMES != TISP_BLC_PARAM_SIZE);

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	blc_info[dev] = info;
	if (!info)	/* the original did not look */
		return -ENOMEM;
	memset(info, 0, sizeof(*info));
	info->bayer = sensor->bayer & 3;
	for (frame = 0; frame < BLC_FRAMES; frame++) {
		info->tool[frame] = (struct blc_tool_para *)tparamsP[dev]->blc + frame;
		info->ch[frame].self_gain = 0x1000;
	}
	tisp_blc_dn_params_refresh(dev);

	system_reg_write(BLC_MIN(BLC_LONG), 0);
	system_reg_write(BLC_MIN(BLC_SHORT), 0);
	for (frame = 0; frame < BLC_FRAMES; frame++) {
		system_reg_write(BLC_DGAIN(frame), LENS_GAIN_ONE << 16 | LENS_GAIN_ONE);
		system_reg_write(BLC_DGAIN(frame) + 4, BLC_DGAIN_UNUSED | LENS_GAIN_ONE);
		system_reg_write(BLC_DGAIN_SHIFT(frame), 0);
	}
	system_reg_write(BLC_UPDATE, 1);
	system_reg_write(BLC_VERSION, BLC_VERSION_DATE);
	tisp_pm_set(TISP_PM_BLC, tisp_blc_pm_get_regsize, tisp_blc_pm_suspend, tisp_blc_pm_resume);
	return 0;
}

int tisp_blc_deinit(int dev)
{
	if (blc_info[dev])
		private_kfree(blc_info[dev]);
	blc_info[dev] = NULL;
	tisp_pm_set(TISP_PM_BLC, NULL, NULL, NULL);
	return 0;
}

int tisp_blc_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, blc_info[dev]->tool[0], TISP_BLC_PARAM_SIZE);
	*size = TISP_BLC_PARAM_SIZE;
	return 0;
}

int tisp_blc_param_array_set(int dev, const void *buf)
{
	memcpy(blc_info[dev]->tool[0], buf, TISP_BLC_PARAM_SIZE);
	tisp_blc_dn_params_refresh(dev);
	return 0;
}

/* The final gains: AE's by the one for the black level. */
int tisp_blc_ae_write_dgain(int dev, int frame, u32 r, u32 g, u32 b)
{
	const struct blc_info *info = blc_info[dev];
	int shift, self_gain;

	if (!info)	/* AE's thread may be later than deinit */
		return 0;
	self_gain = info->ch[frame].self_gain;
	r = lens_mult_gain(self_gain, r);
	g = lens_mult_gain(self_gain, g);
	b = lens_mult_gain(self_gain, b);
	shift = lens_gain_shift(max3(r, g, b));
	r = lens_gain_field(r, shift);
	b = lens_gain_field(b, shift);

	/* green gets the gain of blue; AE gives the same for all colours */
	system_reg_write(BLC_DGAIN(frame), b << 16 | r);
	system_reg_write(BLC_DGAIN(frame) + 4, BLC_DGAIN_UNUSED | b);
	system_reg_write(BLC_DGAIN_SHIFT(frame), shift);
	system_reg_write(BLC_UPDATE, 1);
	return 0;
}

int tisp_blc_api_set(int dev, const struct tisp_blc_attr *attr)
{
	struct blc_info *info = blc_info[dev];

	if (attr->manual == 1) {
		info->manual = 1;
		memcpy(info->ch[BLC_LONG].blc, attr->blc, sizeof(attr->blc));
		memcpy(info->ch[BLC_SHORT].blc, attr->blc, sizeof(attr->blc));
	} else {
		info->manual = 0;
		tisp_blc_ag_interp(dev, BLC_LONG);
		tisp_blc_ag_interp(dev, BLC_SHORT);
	}
	blc_write_all(dev);
	return 0;
}

int tisp_blc_api_get(int dev, struct tisp_blc_attr *attr)
{
	const struct blc_info *info = blc_info[dev];

	if (!info)
		return -1;
	attr->manual = info->manual;
	memcpy(attr->blc, info->ch[BLC_LONG].blc, sizeof(attr->blc));
	return 0;
}
