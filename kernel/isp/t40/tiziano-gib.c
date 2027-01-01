/*
 * T40 input correction (GIB) for sensors with infrared pixels: black level and
 * digital gain, and removal of the infrared part from the colours (DEIR).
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
#define GIB_REG(dev)		(((dev) + 0x100) * 0x80)
#define GIB_DGAIN		0x00	/* two registers */
#define GIB_OVEREXP_TH		0x08
#define GIB_CONFIG		0x0c
#define GIB_MATRIX		0x10	/* six registers for the factors */
#define GIB_OFFSET		0x28	/* and two for the constant parts */
#define GIB_BLC			0x30	/* three registers */
#define GIB_DGAIN_SHIFT		0x3c
#define GIB_UPDATE		0x40	/* 1: take the new values */

/* the DEIR curves: a control and a data register for each colour */
#define DEIR_CURVE(dev, colour)	(0x50140 + (dev) * 0x30 + (colour) * 0x10)
#define DEIR_CURVE_DATA		0x4
#define DEIR_CURVE_BEGIN	0x101
#define DEIR_CURVE_END		((DEIR_POINTS - 2) << 16 | 0x102)

#define GIB_GAIN_STEP		0x400	/* smaller changes of the gain are ignored */
#define GIB_DEFAULT		0x400
#define DEIR_POINTS		33
#define DEIR_MATRIX_NUM		15

enum { GIB_R, GIB_GR, GIB_GB, GIB_B, GIB_IR, GIB_COLOURS };

/* what tisp_gib_write_reg() is to write */
enum { GIB_WRITE_ALL, GIB_WRITE_CONFIG, GIB_WRITE_DGAIN, GIB_WRITE_BLC, GIB_WRITE_DEIR };

/* the DEIR curves and matrices for much, some and little infrared light */
enum { DEIR_HIGH, DEIR_MIDDLE, DEIR_LOW, DEIR_SETS };

/* 3 rows of 4 factors and a constant */
#define DEIR_ROW	5
#define DEIR_CONSTANT	4

struct gib_blc_para {
	u8 line;
	u8 bit10;
	u8 blc_min_en;
	u8 blc_min_value;
};

struct gib_deir_para {
	u16 deir_en;
	u16 deir_type;
	u16 deir_overexp_en;
	u16 deir_overexp_num;
	u16 deir_overexp_ir_thr;
	u16 deir_overexp_rgb_thr;
};

/* the parameters, as in the tuning file */
struct gib_tool_para {
	struct gib_blc_para blc;
	u8 reserved0[4];
	u16 gib_dgain_para[8];				/* [0]: on */
	struct gib_deir_para deir;
	u16 reserved1[2];
	u16 gib_blc[GIB_COLOURS][LENS_GAIN_POINTS];	/* over the analog gain */
	u16 gib_ir_point[4];				/* infrared levels between the sets below */
	u16 gib_deir_preserved[15];
	u16 gib_deir_curve[DEIR_SETS][3][DEIR_POINTS];
	s16 gib_deir_matrix[DEIR_SETS][DEIR_MATRIX_NUM];
};

/* the values for the hardware */
struct gib_real_para {
	struct gib_blc_para blc;
	u16 blc_value[GIB_COLOURS];	/* in the order of the colour filters */
	struct gib_deir_para deir;
	u8 dgain_en;
	u8 dgain_bsft;			/* the hardware's shift of the final gain */
	u16 max_blc_value;
	u16 self_gain;			/* gives the full range again, 4096 is 1.0 */
	u32 ae_gain[4];
	u16 final_gain[4];
	u16 deir_curve[3][DEIR_POINTS];
	s16 deir_matrix[DEIR_MATRIX_NUM];
};

static struct gib_tool_para *gib_tool_para[TISP_PIPE_NUM];
static struct gib_real_para *gib_real_para[TISP_PIPE_NUM];
static u32 gib_AG[TISP_PIPE_NUM] = { GIB_DEFAULT, GIB_DEFAULT };
static u32 gib_IR[TISP_PIPE_NUM] = { GIB_DEFAULT, GIB_DEFAULT };	/* nothing changes it */
static u8 GIB_IR_MODE[TISP_PIPE_NUM];	/* 1: the sensor has infrared pixels */

static inline int gib_pipe(int dev)
{
	return dev != 0;
}

/* ---- for debugging ---- */

static void gib_print(const char *name, const void *data, int size, int num)
{
	int i;

	isp_printf(ISP_WARNING_LEVEL, "\n < %18s[%2d] > : ", name, num);
	for (i = 0; i < num; i++)
		isp_printf(ISP_WARNING_LEVEL, "%d, ", size == 1 ? ((const u8 *)data)[i] :
			   size == 2 ? ((const u16 *)data)[i] : ((const u32 *)data)[i]);
	isp_printf(ISP_WARNING_LEVEL, "\n");
}

static void gib_print_matrix(const s16 *m)
{
	int i;

	isp_printf(ISP_WARNING_LEVEL, "\n < %18s[%2d] > : ", "deir_matrix", DEIR_MATRIX_NUM);
	for (i = 0; i < DEIR_MATRIX_NUM; i++)
		isp_printf(ISP_WARNING_LEVEL, "%d, ", m[i]);
	isp_printf(ISP_WARNING_LEVEL, "\n");
}

#define GIB_PRINT(p, field)	gib_print(#field, (p)->field, sizeof((p)->field[0]), ARRAY_SIZE((p)->field))
#define GIB_PRINT1(p, field)	gib_print(#field, &(p)->field, sizeof((p)->field), 1)

static void gib_print_config(const struct gib_blc_para *blc, const struct gib_deir_para *deir)
{
	GIB_PRINT1(blc, line);
	GIB_PRINT1(blc, bit10);
	GIB_PRINT1(blc, blc_min_en);
	GIB_PRINT1(blc, blc_min_value);
	GIB_PRINT1(deir, deir_en);
	GIB_PRINT1(deir, deir_type);
	GIB_PRINT1(deir, deir_overexp_en);
	GIB_PRINT1(deir, deir_overexp_num);
	GIB_PRINT1(deir, deir_overexp_ir_thr);
	GIB_PRINT1(deir, deir_overexp_rgb_thr);
}

void tisp_gib_print_tool_para(int dev)
{
	const struct gib_tool_para *p = gib_tool_para[gib_pipe(dev)];
	int i;

	gib_print_config(&p->blc, &p->deir);
	GIB_PRINT(p, gib_dgain_para);
	GIB_PRINT(p, gib_blc[GIB_R]);
	GIB_PRINT(p, gib_blc[GIB_GR]);
	GIB_PRINT(p, gib_blc[GIB_GB]);
	GIB_PRINT(p, gib_blc[GIB_B]);
	GIB_PRINT(p, gib_blc[GIB_IR]);
	GIB_PRINT(p, gib_ir_point);
	GIB_PRINT(p, gib_deir_preserved);
	for (i = 0; i < DEIR_SETS; i++)
		gib_print_matrix(p->gib_deir_matrix[i]);
}

void tisp_gib_print_real_para(int dev)
{
	const struct gib_real_para *p = gib_real_para[gib_pipe(dev)];

	gib_print_config(&p->blc, &p->deir);
	GIB_PRINT(p, blc_value);
	GIB_PRINT1(p, dgain_en);
	GIB_PRINT1(p, dgain_bsft);
	GIB_PRINT1(p, max_blc_value);
	GIB_PRINT1(p, self_gain);
	GIB_PRINT(p, ae_gain);
	GIB_PRINT(p, final_gain);
	gib_print_matrix(p->deir_matrix);
}

/* ---- */

/* the values that don't depend on anything */
int tisp_gib_tool_2_real(int dev)
{
	const struct gib_tool_para *tool = gib_tool_para[gib_pipe(dev)];
	struct gib_real_para *real = gib_real_para[gib_pipe(dev)];

	if (!tool || !real)
		return -1;
	real->blc = tool->blc;
	real->deir = tool->deir;
	real->dgain_en = tool->gib_dgain_para[0];
	return 0;
}

/* The black levels at an analog gain. Returns 1 if there is nothing to change. */
int tisp_gib_interp_by_gain(int dev, u32 gain, int force)
{
	/* the colour of each value, by the order of the sensor's colour filters */
	static const u8 order[TISP_BAYER_NUM][GIB_COLOURS] = {
		{ GIB_R, GIB_GR, GIB_GB, GIB_B, GIB_IR },
		{ GIB_B, GIB_GB, GIB_GR, GIB_R, GIB_IR },
		{ GIB_GR, GIB_R, GIB_B, GIB_GB, GIB_IR },
		{ GIB_GB, GIB_B, GIB_R, GIB_GR, GIB_IR },
		{ GIB_R, GIB_GR, GIB_IR, GIB_B, GIB_GB },
		{ GIB_B, GIB_GB, GIB_IR, GIB_R, GIB_GR },
		{ GIB_R, GIB_IR, GIB_GB, GIB_B, GIB_GR },
		{ GIB_B, GIB_IR, GIB_GR, GIB_R, GIB_GB },
		{ GIB_GR, GIB_R, GIB_B, GIB_IR, GIB_GB },
		{ GIB_GB, GIB_B, GIB_R, GIB_IR, GIB_GR },
		{ GIB_IR, GIB_R, GIB_B, GIB_GB, GIB_GR },
		{ GIB_IR, GIB_B, GIB_R, GIB_GR, GIB_GB },
		{ GIB_R, GIB_GR, GIB_GB, GIB_IR, GIB_B },
		{ GIB_B, GIB_GB, GIB_GR, GIB_IR, GIB_R },
		{ GIB_GR, GIB_R, GIB_IR, GIB_GB, GIB_B },
		{ GIB_GB, GIB_B, GIB_IR, GIB_GR, GIB_R },
		{ GIB_GB, GIB_IR, GIB_R, GIB_GR, GIB_B },
		{ GIB_GR, GIB_IR, GIB_B, GIB_GB, GIB_R },
		{ GIB_IR, GIB_GB, GIB_GR, GIB_R, GIB_B },
		{ GIB_IR, GIB_GR, GIB_GB, GIB_B, GIB_R },
	};
	int pipe = gib_pipe(dev), i;
	const struct gib_tool_para *tool = gib_tool_para[pipe];
	struct gib_real_para *real = gib_real_para[pipe];
	u32 diff = gib_AG[pipe] > gain ? gib_AG[pipe] - gain : gain - gib_AG[pipe];
	u32 bayer = tisp_par_info.sensor[pipe].bayer & 0x1f;
	u16 blc[GIB_COLOURS];

	if (diff < GIB_GAIN_STEP && !force)
		return 1;
	gib_AG[pipe] = gain;

	for (i = 0; i < GIB_COLOURS; i++)
		blc[i] = tisp_simple_intp_int16(gain >> 16, gain & 0xffff, tool->gib_blc[i]);
	if (bayer >= TISP_BAYER_NUM)
		bayer = 0;
	for (i = 0; i < GIB_COLOURS; i++)
		real->blc_value[i] = blc[order[bayer][i]];
	return 0;
}

int tisp_gib_blc_value_to_self_gain(int dev)
{
	struct gib_real_para *real = gib_real_para[gib_pipe(dev)];
	u16 max = 0, gain;
	int i;

	for (i = 0; i < GIB_COLOURS; i++)
		max = max(max, real->blc_value[i]);
	/* not more than 2.0 */
	if (max >> 11 == 1) {
		real->self_gain = 0x2000;
	} else {
		gain = (0x1000 << 13) / (0x1000 - max);
		real->self_gain = (gain >> 1) + (gain & 1);
	}
	real->max_blc_value = max;
	return 0;
}

/*
 * The final gains: AE's by the one for the black level. The register fields
 * have 15 bits, larger gains are shifted down and by the hardware up again.
 */
int tisp_gib_calc_digital_gain(int dev)
{
	int pipe = gib_pipe(dev), i, shift;
	struct gib_real_para *real = gib_real_para[pipe];
	u32 gain[4], max = 0;

	for (i = 0; i < 4; i++) {
		gain[i] = real->self_gain * real->ae_gain[i];
		/* the last one is for infrared */
		if (i < 3 || GIB_IR_MODE[pipe] == 1)
			max = max(max, gain[i] >> 12);
	}
	shift = 4;
	if (max >> 18 == 0)
		while (--shift > 0 && max >> (14 + shift) != 1)
			;
	for (i = 0; i < 4; i++)
		real->final_gain[i] = shift == 0 && max < 0x400 ? 0x400 : gain[i] >> (12 + shift);
	real->dgain_bsft = min(shift, 3);
	return 0;
}

/* between the values of sets a and b: x of n steps from b to a */
static void gib_deir_mix(struct gib_real_para *real, const struct gib_tool_para *tool, int a, int b,
			 int x, int n)
{
	int c, i;

	for (c = 0; c < 3; c++)
		for (i = 0; i < DEIR_POINTS; i++)
			real->deir_curve[c][i] = (tool->gib_deir_curve[a][c][i] * x +
						  tool->gib_deir_curve[b][c][i] * (n - x)) / n;
	for (i = 0; i < DEIR_MATRIX_NUM; i++)
		real->deir_matrix[i] = (tool->gib_deir_matrix[a][i] * x +
					tool->gib_deir_matrix[b][i] * (n - x)) / n;
}

static void gib_deir_copy(struct gib_real_para *real, const struct gib_tool_para *tool, int set)
{
	memcpy(real->deir_curve, tool->gib_deir_curve[set], sizeof(real->deir_curve));
	memcpy(real->deir_matrix, tool->gib_deir_matrix[set], sizeof(real->deir_matrix));
}

/*
 * The DEIR curves and matrix for an infrared level: each of the three sets is
 * good for a range of levels, and between two ranges they are mixed. Returns 1
 * if there is nothing to change.
 */
int tisp_gib_interp_by_ir(int dev, u64 ir64, u8 force)
{
	int pipe = gib_pipe(dev);
	const struct gib_tool_para *tool = gib_tool_para[pipe];
	struct gib_real_para *real = gib_real_para[pipe];
	const u16 *p = tool->gib_ir_point;
	u32 ir = ir64;

	if (!GIB_IR_MODE[pipe] || (gib_IR[pipe] == ir && !force))
		return 1;

	if (ir > p[3])
		gib_deir_copy(real, tool, DEIR_HIGH);
	else if (ir > p[2])
		gib_deir_mix(real, tool, DEIR_HIGH, DEIR_MIDDLE, ir - p[2], p[3] - p[2]);
	else if (ir > p[1])
		gib_deir_copy(real, tool, DEIR_MIDDLE);
	else if (ir > p[0])
		gib_deir_mix(real, tool, DEIR_MIDDLE, DEIR_LOW, ir - p[0], p[1] - p[0]);
	else
		gib_deir_copy(real, tool, DEIR_LOW);
	return 0;
}

static void gib_write_config(u32 reg, const struct gib_real_para *p)
{
	system_reg_write(reg + GIB_CONFIG, (p->deir.deir_type & 1) << 16 | (p->dgain_en & 1) << 14 |
			 (p->blc.line & 1) << 12 | (p->blc.bit10 & 1) << 10 | (p->deir.deir_en & 1) << 8 |
			 (p->deir.deir_overexp_num & 0xf) << 4 | (p->deir.deir_overexp_en & 1) << 2);
}

static void gib_write_pair(u32 reg, u32 low, u32 high, u32 mask)
{
	system_reg_write(reg, (high & mask) << 16 | (low & mask));
}

static void gib_write_curves(int dev, const struct gib_real_para *p)
{
	int c, i;

	for (c = 0; c < 3; c++)
		system_reg_write(DEIR_CURVE(dev, c), DEIR_CURVE_BEGIN);
	for (i = 0; i < DEIR_POINTS - 1; i++)
		for (c = 0; c < 3; c++)
			system_reg_write(DEIR_CURVE(dev, c) + DEIR_CURVE_DATA,
					 (p->deir_curve[c][i + 1] & 0xfff) << 12 |
					 (p->deir_curve[c][i] & 0xfff));
	for (c = 0; c < 3; c++)
		system_reg_write(DEIR_CURVE(dev, c), DEIR_CURVE_END);
}

int tisp_gib_write_reg(int dev, u32 what)
{
	const struct gib_real_para *p = gib_real_para[gib_pipe(dev)];
	const s16 *m = p->deir_matrix;
	u32 reg = GIB_REG(dev);
	int i;

	if (what == GIB_WRITE_ALL || what == GIB_WRITE_CONFIG)
		gib_write_config(reg, p);
	if (what == GIB_WRITE_ALL || what == GIB_WRITE_DGAIN) {
		gib_write_pair(reg + GIB_DGAIN, p->final_gain[0], p->final_gain[1], 0x7fff);
		gib_write_pair(reg + GIB_DGAIN + 4, p->final_gain[2], p->final_gain[3], 0x7fff);
		system_reg_write(reg + GIB_DGAIN_SHIFT, p->dgain_bsft & 3);
	}
	if (what == GIB_WRITE_ALL || what == GIB_WRITE_BLC) {
		system_reg_write(reg + GIB_BLC, p->blc_value[0] & 0xfff);
		gib_write_pair(reg + GIB_BLC + 4, p->blc_value[1], p->blc_value[2], 0xfff);
		gib_write_pair(reg + GIB_BLC + 8, p->blc_value[3], p->blc_value[4], 0xfff);
	}
	if (what == GIB_WRITE_ALL || what == GIB_WRITE_DEIR) {
		gib_write_config(reg, p);
		gib_write_pair(reg + GIB_OVEREXP_TH, p->deir.deir_overexp_ir_thr,
			       p->deir.deir_overexp_rgb_thr, 0xfff);
		for (i = 0; i < 3; i++) {
			const s16 *row = m + i * DEIR_ROW;

			gib_write_pair(reg + GIB_MATRIX + i * 8, row[0], row[1], 0x3ff);
			gib_write_pair(reg + GIB_MATRIX + i * 8 + 4, row[2], row[3], 0x3ff);
		}
		gib_write_pair(reg + GIB_OFFSET, m[DEIR_CONSTANT], m[DEIR_ROW + DEIR_CONSTANT], 0xfff);
		system_reg_write(reg + GIB_OFFSET + 4, m[2 * DEIR_ROW + DEIR_CONSTANT] & 0xfff);
		if (GIB_IR_MODE[gib_pipe(dev)] == 1)
			gib_write_curves(gib_pipe(dev), p);
	}
	system_reg_write(reg + GIB_UPDATE, 1);
	return 0;
}

int tisp_gib_a_gian_update(int dev, u32 gain)
{
	/* AE's events may come after deinit */
	if (!gib_tool_para[gib_pipe(dev)] || tisp_gib_interp_by_gain(dev, gain, 0) == 1)
		return 1;
	tisp_gib_blc_value_to_self_gain(dev);
	tisp_gib_write_reg(dev, GIB_WRITE_BLC);
	return 0;
}

int tisp_gib_ir_update(int dev, u64 ir)
{
	if (!gib_tool_para[gib_pipe(dev)])
		return 0;
	tisp_gib_interp_by_ir(dev, ir, 0);
	tisp_gib_write_reg(dev, GIB_WRITE_DEIR);
	return 0;
}

/* takes new parameters */
static void gib_load(int dev, const void *para)
{
	int pipe = gib_pipe(dev);

	memcpy(gib_tool_para[pipe], para, sizeof(*gib_tool_para[pipe]));
	tisp_gib_tool_2_real(dev);
	tisp_gib_interp_by_gain(dev, gib_AG[pipe], 1);
	tisp_gib_blc_value_to_self_gain(dev);
	tisp_gib_calc_digital_gain(dev);
	if (GIB_IR_MODE[pipe])
		tisp_gib_interp_by_ir(dev, gib_IR[pipe], 1);
	tisp_gib_write_reg(dev, GIB_WRITE_ALL);
}

int tisp_gib_dn_params_refresh(int dev)
{
	int pipe = gib_pipe(dev);

	GIB_IR_MODE[pipe] = (tisp_par_info.sensor[pipe].bayer & 0x1f) >= TISP_BAYER_RGBIR;
	gib_load(dev, tparamsN[pipe]->gib);
	return 0;
}

int tisp_gib_init(int dev)
{
	int pipe = gib_pipe(dev), i;

	BUILD_BUG_ON(sizeof(struct gib_tool_para) != TISP_GIB_PARAM_SIZE);

	GIB_IR_MODE[pipe] = (system_reg_read(ISP_BAYER(pipe)) & 0x1f) >= TISP_BAYER_RGBIR;
	gib_tool_para[pipe] = private_kmalloc(sizeof(*gib_tool_para[pipe]), GFP_KERNEL);
	gib_real_para[pipe] = private_kmalloc(sizeof(*gib_real_para[pipe]), GFP_KERNEL);
	if (!gib_tool_para[pipe] || !gib_real_para[pipe]) {	/* the original did not look */
		tisp_gib_deinit(dev);
		return -ENOMEM;
	}
	memset(gib_real_para[pipe], 0, sizeof(*gib_real_para[pipe]));
	for (i = 0; i < 4; i++)
		gib_real_para[pipe]->ae_gain[i] = GIB_DEFAULT;
	gib_load(dev, tparamsN[pipe]->gib);
	return 0;
}

int tisp_gib_deinit(int dev)
{
	int pipe = gib_pipe(dev);

	/* the original kept the pointers, and AE could write to freed memory */
	if (gib_tool_para[pipe])
		private_kfree(gib_tool_para[pipe]);
	gib_tool_para[pipe] = NULL;
	if (gib_real_para[pipe])
		private_kfree(gib_real_para[pipe]);
	gib_real_para[pipe] = NULL;
	return 0;
}

int tisp_gib_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, gib_tool_para[gib_pipe(dev)], sizeof(struct gib_tool_para));
	*size = sizeof(struct gib_tool_para);
	return 0;
}

int tisp_gib_param_array_set(int dev, const void *buf)
{
	gib_load(dev, buf);
	return 0;
}

/* the state as it was when the driver was loaded */
void gib_remove(void)
{
	int i;

	for (i = 0; i < TISP_PIPE_NUM; i++) {
		gib_AG[i] = GIB_DEFAULT;
		gib_IR[i] = GIB_DEFAULT;
		GIB_IR_MODE[i] = 0;
	}
}

/* AE's digital gains, 1024 is 1.0 */
int tisp_gib_ae_write_dgain(int dev, u32 r, u32 g, u32 b, u32 ir)
{
	struct gib_real_para *real = gib_real_para[gib_pipe(dev)];

	if (!real) {
		isp_printf(ISP_WARNING_LEVEL, "\n ---- < %s > --- [ %d ] ----\n", __func__, __LINE__);
		return -1;
	}
	real->ae_gain[0] = r;
	real->ae_gain[1] = g;
	real->ae_gain[2] = b;
	real->ae_gain[3] = ir;
	tisp_gib_calc_digital_gain(dev);
	tisp_gib_write_reg(dev, GIB_WRITE_DGAIN);
	return 0;
}
