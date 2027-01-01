/*
 * T41 input correction (GIB), for sensors with infrared pixels too: black level
 * and digital gain, and removal of the infrared part from the colours (DEIR).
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
#define GIB_DGAIN		0x8000	/* two registers */
#define GIB_OVEREXP_TH		0x8008
#define GIB_CONFIG		0x800c
#define GIB_MATRIX		0x8010	/* six registers for the factors */
#define GIB_OFFSET		0x8028	/* and two for the constant parts */
#define GIB_BLC			0x8030	/* three registers */
#define GIB_DGAIN_SHIFT		0x803c
#define GIB_UPDATE		0x8040	/* 1: take the new values */
#define GIB_VERSION		0x0310
#define GIB_VERSION_DATE	0x20220721

/* the DEIR curves: a control and a data register for each colour */
#define DEIR_CURVE(colour)	(0x50140 + (colour) * 0x10)
#define DEIR_CURVE_DATA		0x4
#define DEIR_CURVE_BEGIN	0x101
#define DEIR_CURVE_END		((DEIR_POINTS - 2) << 16 | 0x102)

#define GIB_GAIN_STEP		0x100	/* smaller changes of the gain are ignored */
#define DEIR_POINTS		33

/* 3 rows of 4 factors and a constant */
#define DEIR_ROW		5
#define DEIR_CONSTANT		4
#define DEIR_MATRIX_NUM		(3 * DEIR_ROW)

/* the DEIR curves and matrix for a level of infrared light */
#define DEIR_SETS		3

/* the parameters, as in the tuning file */
struct gib_tool_para {
	u16 blc[GIB_COLOURS][LENS_GAIN_POINTS];		/* over the analog gain */
	u16 deir_overexp_ir_thr;
	u16 deir_overexp_rgb_thr;
	u16 ir_point[4];				/* not used */
	u16 deir_curve[DEIR_SETS][3][DEIR_POINTS];
	s16 deir_matrix[DEIR_SETS][DEIR_MATRIX_NUM];
	u8 line;
	u8 bit10;
	u8 deir_en;
	u8 deir_type;
	u8 deir_overexp_en;
	u8 deir_overexp_num;
};

struct gib_deir_para {
	u16 curve[3][DEIR_POINTS];
	s16 matrix[DEIR_MATRIX_NUM];
};

struct gib_info {
	struct gib_tool_para *tool;
	struct gib_deir_para *deir;	/* only with infrared pixels */
	u32 again;
	u32 again_step;
	int self_gain;			/* gives the full range again, 4096 is 1.0 */
	u16 blc[GIB_COLOURS];
	u16 value[GIB_COLOURS];		/* in the order of the colour filters */
	u8 bayer;
	u8 rgbir;			/* the sensor has infrared pixels */
	u8 manual;			/* the black levels are the user's */
};

static struct gib_info *gib_info[TISP_PIPE_NUM];

int tisp_gib_pm_get_regsize(int dev, u32 *num)
{
	*num += (GIB_UPDATE - GIB_DGAIN) / 4;
	return 0;
}

int tisp_gib_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, GIB_DGAIN, GIB_DGAIN_SHIFT);
	return 0;
}

int tisp_gib_calc_self_gain(int dev, int r, int gr, int gb, u16 b, u16 ir)
{
	int blc = max(max(r, gr), max_t(int, gb, b));

	if (gib_info[dev]->rgbir == 1)
		blc = max_t(int, blc, ir);

	return lens_self_gain(blc);
}

void tisp_gib_rgb2channel(int dev)
{
	/* the colour of each value, by the order of the sensor's colour filters */
	static const u8 order[TISP_BAYER_RGBIR + 8][GIB_COLOURS] = {
		{ GIB_R, GIB_GR, GIB_GB, GIB_B, GIB_IR },
		{ GIB_B, GIB_GB, GIB_GR, GIB_R, GIB_IR },
		{ GIB_GR, GIB_R, GIB_B, GIB_GB, GIB_IR },
		{ GIB_GB, GIB_B, GIB_R, GIB_GR, GIB_IR },
		{ GIB_R, GIB_GR, GIB_GB, GIB_IR, GIB_B },
		{ GIB_B, GIB_GB, GIB_GR, GIB_IR, GIB_R },
		{ GIB_GR, GIB_R, GIB_IR, GIB_GB, GIB_B },
		{ GIB_GB, GIB_B, GIB_IR, GIB_GR, GIB_R },
		{ GIB_GR, GIB_IR, GIB_R, GIB_GB, GIB_B },
		{ GIB_GB, GIB_IR, GIB_B, GIB_GR, GIB_R },
		{ GIB_IR, GIB_GR, GIB_GB, GIB_R, GIB_B },
		{ GIB_IR, GIB_GB, GIB_GR, GIB_B, GIB_R },
	};
	struct gib_info *info = gib_info[dev];
	u32 bayer = info->bayer;
	int i;

	if (bayer >= TISP_BAYER_NUM)	/* the original read behind the table */
		bayer = 0;
	else if (bayer >= ARRAY_SIZE(order))
		bayer -= 8;
	if (info->manual)
		return;
	for (i = 0; i < GIB_COLOURS; i++)
		info->value[i] = info->blc[order[bayer][i]];
}

static void gib_write_deir(const struct gib_deir_para *deir)
{
	const s16 *m = deir->matrix;
	int i, c;

	for (i = 0; i < 3; i++) {
		const s16 *row = m + i * DEIR_ROW;

		lens_write_pair(GIB_MATRIX + i * 8, row[0], row[1], 0x3ff);
		lens_write_pair(GIB_MATRIX + i * 8 + 4, row[2], row[3], 0x3ff);
	}
	lens_write_pair(GIB_OFFSET, m[DEIR_CONSTANT], m[DEIR_ROW + DEIR_CONSTANT], 0xfff);
	system_reg_write(GIB_OFFSET + 4, m[2 * DEIR_ROW + DEIR_CONSTANT] & 0xfff);
	system_reg_write(GIB_UPDATE, 1);

	for (c = 0; c < 3; c++)
		system_reg_write(DEIR_CURVE(c), DEIR_CURVE_BEGIN);
	/* the hardware interpolates, and gets each point with the next one */
	for (i = 0; i < DEIR_POINTS - 1; i++)
		for (c = 0; c < 3; c++)
			system_reg_write(DEIR_CURVE(c) + DEIR_CURVE_DATA,
					 (deir->curve[c][i + 1] & 0xfff) << 12 |
					 (deir->curve[c][i] & 0xfff));
	for (c = 0; c < 3; c++)
		system_reg_write(DEIR_CURVE(c), DEIR_CURVE_END);
}

int tisp_gib_write_reg(int dev, u32 what)
{
	const struct gib_info *info = gib_info[dev];
	const struct gib_tool_para *tool = info->tool;

	if (what == GIB_WRITE_ALL || what == GIB_WRITE_CONFIG) {
		lens_write_pair(GIB_OVEREXP_TH, tool->deir_overexp_ir_thr,
				tool->deir_overexp_rgb_thr, 0xfff);
		system_reg_write(GIB_CONFIG, (tool->deir_overexp_en & 1) << 2 |
				 (tool->deir_overexp_num & 0xf) << 4 | (tool->deir_en & 1) << 8 |
				 (tool->bit10 & 1) << 10 | (tool->line & 1) << 12 | 1 << 14 |
				 (tool->deir_type & 1) << 16);
		system_reg_write(GIB_UPDATE, 1);
	}
	if (what == GIB_WRITE_ALL || what == GIB_WRITE_BLC) {
		system_reg_write(GIB_BLC, info->value[0] & 0xfff);
		lens_write_pair(GIB_BLC + 4, info->value[1], info->value[2], 0xfff);
		lens_write_pair(GIB_BLC + 8, info->value[3], info->value[4], 0xfff);
		system_reg_write(GIB_UPDATE, 1);
	}
	if (info->rgbir && (what == GIB_WRITE_ALL || what == GIB_WRITE_DEIR))
		gib_write_deir(info->deir);
	return 0;
}

int tisp_gib_pm_resume(int dev)
{
	tisp_gib_write_reg(dev, GIB_WRITE_ALL);
	system_reg_write(GIB_UPDATE, 1);
	return 0;
}

/* The black levels at an analog gain. Returns 1 if there is nothing to change. */
int tisp_gib_interp_by_again(int dev, u32 again, int force)
{
	struct gib_info *info = gib_info[dev];
	u32 diff = info->again < again ? again - info->again : info->again - again;
	int i;

	if (diff <= info->again_step && !force)
		return 1;
	info->again = again;
	if (info->manual)
		return 0;
	for (i = 0; i < GIB_COLOURS; i++)
		info->blc[i] = tisp_simple_intp_int16(again >> 16, again & 0xffff, info->tool->blc[i]);
	info->self_gain = tisp_gib_calc_self_gain(dev, info->blc[GIB_R], info->blc[GIB_GR],
						  info->blc[GIB_GB], info->blc[GIB_B],
						  info->blc[GIB_IR]);
	return 0;
}

/* only the first set of the DEIR parameters is used, for all levels of infrared light */
int tisp_gib_interp_by_ir(int dev)
{
	struct gib_info *info = gib_info[dev];

	if (info->rgbir) {
		memcpy(info->deir->curve, info->tool->deir_curve[0], sizeof(info->deir->curve));
		memcpy(info->deir->matrix, info->tool->deir_matrix[0], sizeof(info->deir->matrix));
	}
	return 0;
}

int tisp_gib_a_gain_update(int dev, u64 again)
{
	/* AE's events may come after deinit */
	if (!gib_info[dev] || gib_info[dev]->manual == 1)
		return 0;
	if (tisp_gib_interp_by_again(dev, again, 0))
		return 1;
	tisp_gib_rgb2channel(dev);
	tisp_gib_write_reg(dev, GIB_WRITE_BLC);
	return 0;
}

int tisp_gib_ir_hist_update(void)
{
	return 0;
}

int tisp_gib_dn_params_refresh(int dev, int night)
{
	struct gib_info *info = gib_info[dev];

	if (night == 1)
		info->tool->deir_en = 0;
	tisp_gib_interp_by_again(dev, info->again, 1);
	tisp_gib_rgb2channel(dev);
	tisp_gib_write_reg(dev, GIB_WRITE_ALL);
	return 0;
}

int tisp_gib_init(int dev, const struct tisp_sensor_info *sensor)
{
	struct gib_info *info;

	BUILD_BUG_ON(sizeof(struct gib_tool_para) != TISP_GIB_PARAM_SIZE);

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	gib_info[dev] = info;
	if (!info)	/* the original did not look, neither below */
		return -ENOMEM;
	memset(info, 0, sizeof(*info));
	info->tool = (struct gib_tool_para *)tparamsP[dev]->gib;
	info->bayer = sensor->bayer & 0x1f;
	info->rgbir = info->bayer >= TISP_BAYER_RGBIR;
	info->again_step = GIB_GAIN_STEP;
	info->tool->deir_en &= info->rgbir;
	if (info->rgbir) {
		info->deir = private_kmalloc(sizeof(*info->deir), GFP_KERNEL);
		if (!info->deir) {
			private_kfree(info);
			gib_info[dev] = NULL;
			return -ENOMEM;
		}
	}
	tisp_gib_interp_by_again(dev, info->again, 1);
	tisp_gib_interp_by_ir(dev);
	tisp_gib_rgb2channel(dev);
	tisp_gib_write_reg(dev, GIB_WRITE_ALL);
	system_reg_write(GIB_VERSION, GIB_VERSION_DATE);
	tisp_pm_set(TISP_PM_GIB, tisp_gib_pm_get_regsize, tisp_gib_pm_suspend, tisp_gib_pm_resume);
	return 0;
}

int tisp_gib_deinit(int dev)
{
	struct gib_info *info = gib_info[dev];

	if (info) {
		if (info->deir)
			private_kfree(info->deir);
		private_kfree(info);
		gib_info[dev] = NULL;
	}
	tisp_pm_set(TISP_PM_GIB, NULL, NULL, NULL);
	return 0;
}

int tisp_gib_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, gib_info[dev]->tool, sizeof(struct gib_tool_para));
	*size = sizeof(struct gib_tool_para);
	return 0;
}

int tisp_gib_param_array_set(int dev, const void *buf)
{
	struct gib_info *info = gib_info[dev];

	memcpy(info->tool, buf, sizeof(*info->tool));
	tisp_gib_interp_by_again(dev, info->again, 1);
	tisp_gib_interp_by_ir(dev);
	tisp_gib_rgb2channel(dev);
	tisp_gib_write_reg(dev, GIB_WRITE_ALL);
	return 0;
}

/* The final gains: AE's by the one for the black level. */
int tisp_gib_ae_write_dgain(int dev, u32 r, u32 g, u32 b, u32 ir)
{
	const struct gib_info *info = gib_info[dev];
	u32 gain[4] = { r, g, b, ir }, max = 0;
	int shift, i;

	if (!info)	/* AE's thread may be later than deinit */
		return 0;
	for (i = 0; i < 4; i++) {
		gain[i] = lens_mult_gain(info->self_gain, gain[i]);
		if (i < 3 || info->rgbir)
			max = max(max, gain[i]);
	}
	shift = lens_gain_shift(max);
	for (i = 0; i < 4; i++)
		gain[i] = lens_gain_field(gain[i], shift);

	system_reg_write(GIB_DGAIN_SHIFT, shift);
	system_reg_write(GIB_DGAIN, gain[1] << 16 | gain[0]);
	system_reg_write(GIB_DGAIN + 4, gain[3] << 16 | gain[2]);
	system_reg_write(GIB_UPDATE, 1);
	return 0;
}

/* The user's black levels are kept, but tisp_gib_rgb2channel() doesn't take them. */
int tisp_gib_api_set_blc(int dev, const struct tisp_gib_attr *attr)
{
	struct gib_info *info = gib_info[dev];

	if (!info)
		return -1;
	info->manual = attr->manual;
	if (attr->manual == 1)
		memcpy(info->blc, attr->blc, sizeof(info->blc));
	else
		tisp_gib_interp_by_again(dev, info->again, 1);
	tisp_gib_rgb2channel(dev);
	tisp_gib_write_reg(dev, GIB_WRITE_BLC);
	return 0;
}

int tisp_gib_api_get_blc(int dev, struct tisp_gib_attr *attr)
{
	const struct gib_info *info = gib_info[dev];

	if (!info)
		return -1;
	attr->manual = info->manual;
	memcpy(attr->blc, info->blc, sizeof(attr->blc));
	return 0;
}
