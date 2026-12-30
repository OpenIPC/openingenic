/*
 * T40 black level correction: takes the sensor's black level off, for the long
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
#include "tiziano-math.h"
#include "tiziano-modules.h"

/* registers */
#define BLC_REG(dev)		(((dev) + 0x40) * 0x80)
#define BLC_UPDATE		0x00	/* 1: take the new values */
#define BLC_VALUE(frame)	(0x04 + (frame) * 0x10)	/* two registers */
#define BLC_MIN(frame)		(0x10 + (frame) * 0x10)
#define BLC_DGAIN(frame)	(0x24 + (frame) * 0x0c)	/* two registers, the second: */
#define BLC_DGAIN_UNUSED	(0x400 << 16)
#define BLC_DGAIN_SHIFT(frame)	(0x2c + (frame) * 0x0c)

enum { BLC_LONG, BLC_SHORT, BLC_FRAMES };
enum { BLC_R, BLC_GR, BLC_GB, BLC_B, BLC_COLOURS };

#define BLC_AGAIN_STEP		0x400	/* smaller changes of the gain are ignored */
#define BLC_AGAIN_DEFAULT	0x400

/* what tisp_blc_write_reg() is to write */
enum { BLC_WRITE_ALL, BLC_WRITE_VALUE, BLC_WRITE_DGAIN };

/* the parameters, as in the tuning file */
struct blc_tool_para {
	u8 d_gain_bsft[2];
	u32 d_gain_l[4];
	u32 d_gain_s[4];
	u16 blc[BLC_COLOURS][LENS_GAIN_POINTS];		/* over the analog gain */
	u16 blc_i[LENS_GAIN_POINTS];
	u8 min_en[2];
	u16 min_value[LENS_GAIN_POINTS];
	u32 preserved_l[10];
	u32 preserved_s[10];
};

/* a frame's values for the hardware */
struct blc_channel {
	u16 blc_value[BLC_COLOURS];	/* in the order of the colour filters */
	u16 max_blc;
	u16 self_gain;			/* gives the full range again, 4096 is 1.0 */
	u8 d_gain_bsft;			/* the hardware's shift of the final gain */
	u32 ae_gain[3];
	u16 final_gain[3];
};

struct blc_hard_para {
	struct blc_channel ch[BLC_FRAMES];
};

static struct blc_tool_para *blc_tool_para[TISP_PIPE_NUM];
static struct blc_hard_para *blc_hard_para[TISP_PIPE_NUM];
static u32 s_blc_again[TISP_PIPE_NUM][BLC_FRAMES] = {
	{ BLC_AGAIN_DEFAULT, BLC_AGAIN_DEFAULT }, { BLC_AGAIN_DEFAULT, BLC_AGAIN_DEFAULT },
};
static u8 s_blc_bayer_type[TISP_PIPE_NUM];

static inline int blc_pipe(int dev)
{
	return dev != 0;
}

/* ---- for debugging ---- */

static void blc_print(const char *name, const void *data, int size, int num)
{
	int i;

	isp_printf(ISP_WARNING_LEVEL, "\n < %18s[%2d] > : ", name, num);
	for (i = 0; i < num; i++)
		isp_printf(ISP_WARNING_LEVEL, "%d, ", size == 1 ? ((const u8 *)data)[i] :
			   size == 2 ? ((const u16 *)data)[i] : ((const u32 *)data)[i]);
	isp_printf(ISP_WARNING_LEVEL, "\n");
}

#define BLC_PRINT(p, field)	blc_print(#field, (p)->field, sizeof((p)->field[0]), ARRAY_SIZE((p)->field))
#define BLC_PRINT1(p, field)	blc_print(#field, &(p)->field, sizeof((p)->field), 1)

void tisp_blc_print_tool_para(int dev)
{
	const struct blc_tool_para *p = blc_tool_para[blc_pipe(dev)];

	BLC_PRINT(p, d_gain_bsft);
	BLC_PRINT(p, d_gain_l);
	BLC_PRINT(p, d_gain_s);
	BLC_PRINT(p, blc[BLC_R]);
	BLC_PRINT(p, blc[BLC_GR]);
	BLC_PRINT(p, blc[BLC_GB]);
	BLC_PRINT(p, blc[BLC_B]);
	BLC_PRINT(p, blc_i);
	BLC_PRINT(p, min_en);
	BLC_PRINT(p, min_value);
	BLC_PRINT(p, preserved_l);
	BLC_PRINT(p, preserved_s);
}

void tisp_blc_print_hard_para(int dev)
{
	const struct blc_channel *c = blc_hard_para[blc_pipe(dev)]->ch;
	int i;

	for (i = 0; i < BLC_FRAMES; i++, c++) {
		BLC_PRINT(c, blc_value);
		BLC_PRINT1(c, max_blc);
		BLC_PRINT1(c, self_gain);
		BLC_PRINT1(c, d_gain_bsft);
		BLC_PRINT(c, ae_gain);
		BLC_PRINT(c, final_gain);
	}
}

/* ---- */

/* The black levels at an analog gain. Returns 1 if there is nothing to change. */
int tisp_blc_ag_interp(int dev, int frame, u32 again, int force)
{
	/* the colour of each value, by the order of the sensor's colour filters */
	static const u8 order[4][BLC_COLOURS] = {
		{ BLC_R, BLC_GR, BLC_GB, BLC_B },
		{ BLC_B, BLC_GB, BLC_GR, BLC_R },
		{ BLC_GR, BLC_R, BLC_B, BLC_GB },
		{ BLC_GB, BLC_B, BLC_R, BLC_GR },
	};
	int pipe = blc_pipe(dev), i;
	const struct blc_tool_para *tool = blc_tool_para[pipe];
	struct blc_channel *ch = &blc_hard_para[pipe]->ch[frame];
	u32 *last = &s_blc_again[pipe][frame];
	u32 diff = *last > again ? *last - again : again - *last;
	u16 blc[BLC_COLOURS], max = 0, gain;

	if (diff < BLC_AGAIN_STEP && !force)
		return 1;
	*last = again;

	for (i = 0; i < BLC_COLOURS; i++) {
		blc[i] = tisp_simple_intp_int16(again >> 16, again & 0xffff, tool->blc[i]);
		max = max(max, blc[i]);
	}
	for (i = 0; i < BLC_COLOURS; i++)
		ch->blc_value[i] = blc[order[s_blc_bayer_type[pipe]][i]];

	/* not more than 2.0 */
	if (max >> 11 == 1) {
		ch->self_gain = 0x2000;
	} else {
		gain = (0x1000 << 13) / (0x1000 - max);
		ch->self_gain = (gain >> 1) + (gain & 1);
	}
	ch->max_blc = max;
	return 0;
}

/*
 * The final gains: AE's by the one for the black level. The register fields
 * have 15 bits, larger gains are shifted down and by the hardware up again.
 */
int tisp_blc_calc_digital_gain(int dev, int frame)
{
	struct blc_channel *ch = &blc_hard_para[blc_pipe(dev)]->ch[frame];
	u32 gain[3], max = 0;
	int i, shift;

	for (i = 0; i < 3; i++) {
		gain[i] = ch->self_gain * ch->ae_gain[i];
		max = max(max, gain[i] >> 12);
	}
	for (shift = 4; shift > 0; shift--)
		if (max >> (14 + shift) == 1)
			break;
	for (i = 0; i < 3; i++)
		ch->final_gain[i] = shift == 0 && max < 0x400 ? 0x400 : gain[i] >> (12 + shift);
	ch->d_gain_bsft = min(shift, 3);
	return 0;
}

int tisp_blc_write_reg(int dev, int frame, u32 what)
{
	const struct blc_channel *ch = &blc_hard_para[blc_pipe(dev)]->ch[frame];
	u32 reg = BLC_REG(dev);

	if (what == BLC_WRITE_ALL || what == BLC_WRITE_VALUE) {
		system_reg_write(reg + BLC_VALUE(frame),
				 (ch->blc_value[1] & 0xfff) << 16 | (ch->blc_value[0] & 0xfff));
		system_reg_write(reg + BLC_VALUE(frame) + 4,
				 (ch->blc_value[3] & 0xfff) << 16 | (ch->blc_value[2] & 0xfff));
	}
	if (what == BLC_WRITE_ALL || what == BLC_WRITE_DGAIN) {
		system_reg_write(reg + BLC_DGAIN(frame),
				 (ch->final_gain[1] & 0x7fff) << 16 | (ch->final_gain[0] & 0x7fff));
		system_reg_write(reg + BLC_DGAIN(frame) + 4,
				 BLC_DGAIN_UNUSED | (ch->final_gain[2] & 0x7fff));
		system_reg_write(reg + BLC_DGAIN_SHIFT(frame), ch->d_gain_bsft & 3);
	}
	system_reg_write(reg + BLC_UPDATE, 1);
	return 0;
}

static int blc_ag_update(int dev, int frame, u32 again)
{
	/* AE's events may come after deinit */
	if (blc_tool_para[blc_pipe(dev)] && tisp_blc_ag_interp(dev, frame, again, 0) == 0) {
		tisp_blc_calc_digital_gain(dev, frame);
		tisp_blc_write_reg(dev, frame, BLC_WRITE_VALUE);
	}
	return 0;
}

int tisp_blc_ag_long_frame_update(int dev, u64 again)
{
	return blc_ag_update(dev, BLC_LONG, again);
}

int tisp_blc_ag_short_frame_update(int dev, u64 again)
{
	return blc_ag_update(dev, BLC_SHORT, again);
}

static void blc_calc_all(int dev)
{
	int pipe = blc_pipe(dev);

	tisp_blc_ag_interp(dev, BLC_LONG, s_blc_again[pipe][BLC_LONG], 1);
	tisp_blc_ag_interp(dev, BLC_SHORT, s_blc_again[pipe][BLC_SHORT], 1);
	tisp_blc_calc_digital_gain(dev, BLC_LONG);
	tisp_blc_calc_digital_gain(dev, BLC_SHORT);
}

static void blc_write_all(int dev)
{
	tisp_blc_write_reg(dev, BLC_LONG, BLC_WRITE_ALL);
	tisp_blc_write_reg(dev, BLC_SHORT, BLC_WRITE_ALL);
}

/* starts again with the tuning file's parameters */
static void blc_load(int dev)
{
	int pipe = blc_pipe(dev), frame, i;
	struct blc_hard_para *hard = blc_hard_para[pipe];

	memcpy(blc_tool_para[pipe], tparamsN[pipe]->blc, sizeof(*blc_tool_para[pipe]));
	memset(hard, 0, sizeof(*hard));
	for (frame = 0; frame < BLC_FRAMES; frame++) {
		s_blc_again[pipe][frame] = BLC_AGAIN_DEFAULT;
		for (i = 0; i < 3; i++)
			hard->ch[frame].ae_gain[i] = 0x400;
	}
	blc_calc_all(dev);
}

int tisp_blc_init(int dev)
{
	int pipe = blc_pipe(dev);
	u32 reg = BLC_REG(dev);

	BUILD_BUG_ON(sizeof(struct blc_tool_para) != TISP_BLC_PARAM_SIZE);

	s_blc_bayer_type[pipe] = system_reg_read(ISP_BAYER(dev)) & 3;
	blc_tool_para[pipe] = private_kmalloc(sizeof(*blc_tool_para[pipe]), GFP_KERNEL);
	blc_hard_para[pipe] = private_kmalloc(sizeof(*blc_hard_para[pipe]), GFP_KERNEL);
	if (!blc_tool_para[pipe] || !blc_hard_para[pipe]) {	/* the original did not look */
		tisp_blc_deinit(dev);
		return -ENOMEM;
	}
	blc_load(dev);
	system_reg_write(reg + BLC_MIN(BLC_LONG), 0);
	system_reg_write(reg + BLC_MIN(BLC_SHORT), 0);
	blc_write_all(dev);
	return 0;
}

int tisp_blc_deinit(int dev)
{
	int pipe = blc_pipe(dev);

	/* the original kept the pointers, and AE could write to freed memory */
	if (blc_tool_para[pipe])
		private_kfree(blc_tool_para[pipe]);
	blc_tool_para[pipe] = NULL;
	if (blc_hard_para[pipe])
		private_kfree(blc_hard_para[pipe]);
	blc_hard_para[pipe] = NULL;
	return 0;
}

int tisp_blc_dn_params_refresh(int dev)
{
	s_blc_bayer_type[blc_pipe(dev)] = system_reg_read(ISP_BAYER(dev)) & 3;
	blc_load(dev);
	blc_write_all(dev);
	return 0;
}

int tisp_blc_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, blc_tool_para[blc_pipe(dev)], sizeof(struct blc_tool_para));
	*size = sizeof(struct blc_tool_para);
	return 0;
}

int tisp_blc_param_array_set(int dev, const void *buf)
{
	memcpy(blc_tool_para[blc_pipe(dev)], buf, sizeof(struct blc_tool_para));
	blc_calc_all(dev);
	blc_write_all(dev);
	return 0;
}

int tisp_blc_ae_write_dgain(int dev, int frame, u32 r, u32 g, u32 b)
{
	struct blc_hard_para *hard = blc_hard_para[blc_pipe(dev)];
	struct blc_channel *ch;

	if (!hard)
		return -1;
	/* any other number means the long frame, here as well as in what follows */
	frame = frame == BLC_SHORT;
	ch = &hard->ch[frame];
	ch->ae_gain[0] = r & 0x7fff;
	ch->ae_gain[1] = g & 0x7fff;
	ch->ae_gain[2] = b & 0x7fff;
	tisp_blc_calc_digital_gain(dev, frame);
	tisp_blc_write_reg(dev, frame, BLC_WRITE_DGAIN);
	return 0;
}
