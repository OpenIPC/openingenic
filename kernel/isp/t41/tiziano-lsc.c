/*
 * T41 lens shading correction: gains that rise to the picture's borders, by the
 * colour temperature, in one of two forms: a mesh over the picture, or curves
 * over the distance from the optical centre ("ring").
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <asm/div64.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-lens.h"
#include "tiziano-3a.h"

/* registers; there is one set, for both pipelines */
#define LSC_MESH_SIZE		0x3000
#define LSC_MESH_CTL		0x3004
#define LSC_MESH_Y		0x3008
#define LSC_MESH_X		0x300c
#define LSC_STRENGTH		0x3010
#define LSC_RING_CENTER		0x3014
#define LSC_RING_RADIUS		0x3018
#define LSC_RING_CTL		0x301c
#define LSC_MODE		0x3020
#define LSC_REG_END		0x3100
#define LSC_UPDATE		0x3100	/* 1: take the new values */
#define LSC_VERSION		0x0314
#define LSC_VERSION_DATE	0x20230531

/* the table: a control and a data register */
#define LSC_LUT			0x50020
#define LSC_LUT_DATA		0x50024
#define LSC_LUT_BEGIN		0x101
#define LSC_LUT_END		0x102

#define LSC_IRQ(dev)		((dev) * TISP_SEC_IRQ + 36)	/* a frame is done */

#define LSC_LIGHTS		3	/* by rising colour temperature */
#define LSC_MESH_POINTS		0x900
#define LSC_RING_POINTS		0x241
#define LSC_LUT_WORDS		0x480
#define LSC_RING_WORDS		(LSC_RING_POINTS - 1)
#define LSC_PART_NONE		5
#define LSC_CT_DEFAULT		5000
#define LSC_CT_STEP		16	/* smaller changes are ignored */
#define LSC_GAIN_STEP		0x100

enum { LSC_R, LSC_G, LSC_B, LSC_MESH_COLOURS };
enum { LSC_RING_R, LSC_RING_GR, LSC_RING_GB, LSC_RING_IR, LSC_RING_COLOURS };

/* the parameters, as in the tuning file */
struct lsc_tuning {
	/* the picture's upper left corner, seen from the optical centre */
	u32 radius;			/* the distance's square */
	s32 y;
	s32 x;
	u16 mesh_scale_y;
	u16 mesh_scale_x;
	/* light i's table holds from ct[2 * i - 1] to ct[2 * i] */
	u16 ct[2 * (LSC_LIGHTS - 1)];
	u16 lut_num;			/* words of the mesh */
	u8 ring;			/* the form in use */
	/* two strengths over the gain, without and with WDR */
	u8 strength[2][2][LENS_GAIN_POINTS];
	u8 mode;
	u8 mesh_y_en;
	u8 mesh_x_en;
	u8 mesh_y_size;
	u8 mesh_x_size;
	u8 mesh_y_shift;
	u8 mesh_x_shift;
	u8 mesh_height;			/* of a field, in pixels */
	u8 mesh_width;
	u8 mesh_stride;			/* words to the next row */
	u8 mesh_mode;
	u8 ring_mode;
	/* the gains are shifted by this */
	u8 ring_shift[LSC_LIGHTS][LSC_RING_COLOURS];
	u8 mesh_shift[LSC_LIGHTS][LSC_MESH_COLOURS];
	u16 ring_lut[LSC_LIGHTS][LSC_RING_COLOURS][LSC_RING_POINTS];
	u16 mesh_lut[LSC_LIGHTS][LSC_MESH_COLOURS][LSC_MESH_POINTS];
};

#define LSC_HEAD_SIZE	offsetof(struct lsc_tuning, ring_lut)

struct lsc_info {
	struct lsc_tuning *tuning;
	int height;
	int width;
	u32 ct;
	u32 part;			/* the place in tuning->ct */
	u32 ct_step;
	u32 gain;
	u32 gain_step;
	u32 lut[LSC_LUT_WORDS][3];	/* packed for the hardware: 72 bits each */
	const u8 *strength[2];
	union {				/* between two lights */
		u16 mesh[LSC_MESH_COLOURS][LSC_MESH_POINTS];
		u16 ring[LSC_RING_COLOURS][0x400];
	} mix;
	u8 rgbir;			/* the sensor has infrared pixels */
	u8 strength_now[2];
	u8 pending;			/* the table waits for the end of the frame */
	u8 ring_shift[LSC_RING_COLOURS];
	u8 mesh_shift[LSC_MESH_COLOURS];
	u8 mirror;			/* what the meshes were turned for */
	u8 flip;
};

static struct lsc_info *lsc_info[TISP_PIPE_NUM];
spinlock_t lsc_slock[TISP_PIPE_NUM];
u32 lsc_color;
u32 lsc_reg_para_type;

int tisp_lsc_pm_get_regsize(int dev, u32 *num)
{
	*num += (LSC_REG_END - LSC_MESH_SIZE) / 4;
	return 0;
}

int tisp_lsc_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, LSC_MESH_SIZE, LSC_REG_END - 4);
	return 0;
}

/* the points that a mesh with fields of this size needs for the picture */
static u16 lsc_mesh_points(int size, u32 field)
{
	u64 fields = (s64)size;
	u16 rest = do_div(fields, field);

	return (u16)fields + (rest ? 2 : 1);
}

/* Returns 1, or -1 for a mesh that doesn't fit the picture or the table. */
int tisp_lsc_lut_valid_judge(int height, int width, u32 mesh_h, u32 mesh_w, u16 half_stride)
{
	static const u8 sizes[] = { 16, 20, 24, 28, 32, 36, 40, 48, 64, 80 };
	bool known = false;
	u16 rows, stride;
	int i;

	for (i = 0; i < ARRAY_SIZE(sizes); i++)
		if (sizes[i] == mesh_h || sizes[i] == mesh_w)
			known = true;
	/* one good size is enough; the original divided by a 0 then */
	if (!known || !mesh_h || !mesh_w) {
		isp_printf(ISP_WARNING_LEVEL, "\n---- [func:%s line:%d] LSC mesh size is error ----\n",
			   __func__, __LINE__);
		return -1;
	}

	rows = lsc_mesh_points(height, mesh_h);
	stride = lsc_mesh_points(width, mesh_w);
	stride += stride & 1;
	if (stride != half_stride << 1) {
		isp_printf(ISP_WARNING_LEVEL, "\n---- [func:%s line:%d] LSC mesh line offset is error ----\n",
			   __func__, __LINE__);
		return -1;
	}
	if ((u16)(rows * half_stride) > LSC_LUT_WORDS) {
		isp_printf(ISP_WARNING_LEVEL, "\n---- [func:%s line:%d] LSC mesh lut size is error ----\n",
			   __func__, __LINE__);
		return -1;
	}
	return 1;
}

void tisp_lsc_prepare_write_lut(int dev)
{
	lsc_info[dev]->pending++;
}

int tisp_lsc_real_write_lut(int dev)
{
	const struct lsc_info *info = lsc_info[dev];
	unsigned long flags = 0;
	u32 num, i, words;

	if (!info)
		return 0;
	if (!info->tuning->ring)
		num = info->tuning->lut_num;
	else
		num = info->rgbir ? 2 * LSC_RING_WORDS : LSC_RING_WORDS;
	words = num && num < LSC_LUT_WORDS ? num : LSC_LUT_WORDS;

	system_reg_write(LSC_LUT, LSC_LUT_BEGIN);
	private_spin_lock_irqsave(&lsc_slock[dev], flags);
	for (i = 0; i < words; i++) {
		system_reg_write(LSC_LUT_DATA, info->lut[i][0]);
		system_reg_write(LSC_LUT_DATA, info->lut[i][1]);
		system_reg_write(LSC_LUT_DATA, info->lut[i][2] & 0xff);
	}
	private_spin_unlock_irqrestore(&lsc_slock[dev], flags);
	system_reg_write(LSC_LUT, (num - 1) << 16 | LSC_LUT_END);
	return 0;
}

int tisp_lsc_pm_resume(int dev)
{
	tisp_lsc_real_write_lut(dev);
	system_reg_write(LSC_UPDATE, 1);
	return 0;
}

static void lsc_write_config(const struct lsc_tuning *p)
{
	system_reg_write(LSC_MESH_SIZE, (p->mesh_height & 0x7f) << 16 | (p->mesh_width & 0x7f));
	system_reg_write(LSC_MESH_Y, p->mesh_y_en << 31 | (p->mesh_scale_y & 0x3ff) << 16 |
			 p->mesh_y_shift << 8 | p->mesh_y_size);
	system_reg_write(LSC_MESH_X, p->mesh_x_en << 31 | (p->mesh_scale_x & 0x3ff) << 16 |
			 p->mesh_x_shift << 8 | p->mesh_x_size);
	system_reg_write(LSC_RING_CENTER, p->y << 16 | (p->x & 0xffff));
	system_reg_write(LSC_RING_RADIUS, p->radius & 0x7fffff);
	system_reg_write(LSC_MODE, (p->mode & 1) << 16 | (p->ring & 1));
}

static void lsc_write_scale(const struct lsc_info *info)
{
	const struct lsc_tuning *p = info->tuning;
	const u8 *mesh = info->mesh_shift, *ring = info->ring_shift;

	system_reg_write(LSC_MESH_CTL, p->mesh_stride << 16 | (p->mesh_mode & 3) << 12 |
			 (mesh[LSC_B] & 3) << 8 | (mesh[LSC_G] & 3) << 4 | (mesh[LSC_R] & 3));
	system_reg_write(LSC_RING_CTL, (p->ring_mode & 7) << 16 | (ring[LSC_RING_IR] & 3) << 12 |
			 (ring[LSC_RING_GB] & 3) << 8 | (ring[LSC_RING_GR] & 3) << 4 |
			 (ring[LSC_RING_R] & 3));
}

int tisp_lsc_write_reg(int dev, u32 what)
{
	const struct lsc_info *info = lsc_info[dev];

	if (what == LSC_WRITE_ALL)
		lsc_write_config(info->tuning);
	if (what == LSC_WRITE_ALL || what == LSC_WRITE_STRENGTH)
		system_reg_write(LSC_STRENGTH, info->strength_now[1] << 16 | info->strength_now[0]);
	if (what == LSC_WRITE_ALL || what == LSC_WRITE_SCALE)
		lsc_write_scale(info);
	system_reg_write(LSC_UPDATE, 1);
	return 0;
}

/* called at the end of each frame, for the main pipeline's table only */
int tisp_lsc_fra_down_interrupt(void)
{
	struct lsc_info *info = lsc_info[TISP_MAIN];

	/* the interrupt is not taken back at deinit */
	if (info && info->pending) {
		tisp_lsc_write_reg(TISP_MAIN, LSC_WRITE_SCALE);
		tisp_lsc_real_write_lut(TISP_MAIN);
		info->pending = 0;
	}
	return 1;
}

/* between a and b, a weight of 4096 is all of b */
u16 tisp_lsc_itp(int a, int b, int weight)
{
	return a + ((u32)((b - a) * weight) >> 12);
}

/* the same for two tables, which are brought to the larger of their shifts before */
static void lsc_mix(u16 *out, const u16 *a, int shift_a, const u16 *b, int shift_b, int num,
		    int weight)
{
	int down_a = shift_a < shift_b ? (shift_b - shift_a) & 31 : 0;
	int down_b = shift_b < shift_a ? (shift_a - shift_b) & 31 : 0;
	int i;

	for (i = 0; i < num; i++)
		out[i] = tisp_lsc_itp(a[i] >> down_a, b[i] >> down_b, weight);
}

/* six values of 12 bits */
static void lsc_pack(u32 *word, const u16 *a, const u16 *b, const u16 *c)
{
	word[0] = b[0] << 24 | (a[1] & 0xfff) << 12 | (a[0] & 0xfff);
	word[1] = (b[0] & 0xfff) >> 8 | (b[1] & 0xfff) << 4;
	word[2] = 0;
	if (c) {
		word[1] |= (c[0] & 0xfff) << 16 | c[1] << 28;
		word[2] = (c[1] & 0xfff) >> 4;
	}
}

static u32 lsc_ct_part(const u16 *points, u32 ct)
{
	if (ct <= points[0])
		return 0;
	if (ct < points[1])
		return 1;
	if (ct <= points[2])
		return 2;

	return ct < points[3] ? 3 : 4;
}

/*
 * The table for a colour temperature: a light's, or something between two
 * lights'. Returns 1 if there is nothing to change.
 */
int tisp_lsc_ct_interp(int dev, u32 ct, int force)
{
	struct lsc_info *info = lsc_info[dev];
	const struct lsc_tuning *p = info->tuning;
	u32 part = lsc_ct_part(p->ct, ct);
	u32 diff = info->ct < ct ? ct - info->ct : info->ct - ct;
	int a = part / 2, b = (part + 1) / 2;	/* the lights */
	const u16 *lut[LSC_RING_COLOURS];
	unsigned long flags = 0;
	int i, weight = 0, num;

	if (!force && ((part == info->part && a == b) || diff <= info->ct_step))
		return 1;
	info->ct = ct;
	info->part = part;

	for (i = 0; i < LSC_RING_COLOURS; i++)
		info->ring_shift[i] = max(p->ring_shift[a][i], p->ring_shift[b][i]);
	for (i = 0; i < LSC_MESH_COLOURS; i++)
		info->mesh_shift[i] = max(p->mesh_shift[a][i], p->mesh_shift[b][i]);
	if (a != b)
		weight = ((ct - p->ct[part - 1]) << 12) / (p->ct[part] - p->ct[part - 1]);

	if (!p->ring) {
		/* the original wrote behind the table if the number was too large */
		num = min_t(int, p->lut_num * 2, LSC_MESH_POINTS);
		for (i = 0; i < LSC_MESH_COLOURS; i++) {
			lut[i] = a == b ? p->mesh_lut[a][i] : info->mix.mesh[i];
			if (a != b)
				lsc_mix(info->mix.mesh[i], p->mesh_lut[a][i], p->mesh_shift[a][i],
					p->mesh_lut[b][i], p->mesh_shift[b][i], num, weight);
		}
		private_spin_lock_irqsave(&lsc_slock[dev], flags);
		for (i = 0; i < LSC_LUT_WORDS; i++)
			lsc_pack(info->lut[i], lut[LSC_R] + 2 * i, lut[LSC_G] + 2 * i,
				 lut[LSC_B] + 2 * i);
		private_spin_unlock_irqrestore(&lsc_slock[dev], flags);
		return 0;
	}

	for (i = 0; i < LSC_RING_COLOURS; i++) {
		lut[i] = a == b ? p->ring_lut[a][i] : info->mix.ring[i];
		if (a != b && (i != LSC_RING_IR || info->rgbir))
			lsc_mix(info->mix.ring[i], p->ring_lut[a][i], p->ring_shift[a][i],
				p->ring_lut[b][i], p->ring_shift[b][i], LSC_RING_POINTS, weight);
	}
	private_spin_lock_irqsave(&lsc_slock[dev], flags);
	for (i = 0; i < LSC_RING_WORDS; i++) {
		lsc_pack(info->lut[i], lut[LSC_RING_R] + i, lut[LSC_RING_GR] + i,
			 lut[LSC_RING_GB] + i);
		lsc_pack(info->lut[LSC_RING_WORDS + i], lut[LSC_RING_IR] + i,
			 lut[LSC_RING_GR] + i, NULL);
	}
	private_spin_unlock_irqrestore(&lsc_slock[dev], flags);
	return 0;
}

int tisp_lsc_ct_update(int dev, u64 ct)
{
	/* events may come after deinit */
	if (lsc_info[dev] && tisp_lsc_ct_interp(dev, ct, 0) == 0)
		tisp_lsc_prepare_write_lut(dev);
	return 0;
}

/* The strengths at a gain. Returns 1 if there is nothing to change. */
int tisp_lsc_gain_interp(int dev, u32 gain, int force)
{
	struct lsc_info *info = lsc_info[dev];
	u32 diff = gain < info->gain ? info->gain - gain : gain - info->gain;
	int i;

	if (diff < info->gain_step && !force)
		return 1;
	info->gain = gain;
	for (i = 0; i < ARRAY_SIZE(info->strength); i++)
		info->strength_now[i] = tisp_simple_intp_int8(gain >> 16, gain & 0xffff,
							      info->strength[i]);
	return 0;
}

int tisp_lsc_gain_update(int dev, u64 gain)
{
	if (!lsc_info[dev] || tisp_lsc_gain_interp(dev, gain, 0))
		return 1;
	tisp_lsc_write_reg(dev, LSC_WRITE_STRENGTH);
	return 0;
}

static void lsc_set_strength(struct lsc_info *info, u32 wdr)
{
	const u8 (*strength)[LENS_GAIN_POINTS] = info->tuning->strength[wdr == 1];

	info->strength[0] = strength[0];
	info->strength[1] = strength[1];
}

/* computes and writes everything */
static void lsc_refresh(int dev)
{
	tisp_lsc_gain_interp(dev, lsc_info[dev]->gain, 1);
	tisp_lsc_ct_interp(dev, lsc_info[dev]->ct, 1);
	tisp_lsc_write_reg(dev, LSC_WRITE_ALL);
	tisp_lsc_real_write_lut(dev);
}

int tisp_lsc_wdr_en(int dev, int enable)
{
	lsc_set_strength(lsc_info[dev], enable);
	lsc_refresh(dev);
	return 0;
}

int tisp_lsc_init(int dev, const struct tisp_sensor_info *sensor)
{
	struct lsc_info *info;
	const struct lsc_tuning *p;

	BUILD_BUG_ON(sizeof(struct lsc_tuning) != TISP_LSC_PARAM_SIZE);
	BUILD_BUG_ON(LSC_HEAD_SIZE != 0x68);

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	lsc_info[dev] = info;
	if (!info)	/* the original did not look */
		return -ENOMEM;
	memset(info, 0, sizeof(*info));
	p = (struct lsc_tuning *)tparamsP[dev]->lsc;
	info->tuning = (struct lsc_tuning *)p;
	info->height = sensor->height;
	info->width = sensor->width;
	info->rgbir = (sensor->bayer & 0x1f) >= TISP_BAYER_RGBIR;
	info->strength_now[0] = 0xff;
	info->strength_now[1] = 0xff;
	info->ct = LSC_CT_DEFAULT;
	info->part = LSC_PART_NONE;
	info->ct_step = LSC_CT_STEP;
	info->gain_step = LSC_GAIN_STEP;

	if (tisp_lsc_lut_valid_judge(info->height, info->width, p->mesh_height, p->mesh_width,
				     p->mesh_stride) < 0) {
		if (system_reg_read(ISP_TOP_BYPASS(dev)) & TOP_BYPASS_LSC)
			isp_printf(ISP_WARNING_LEVEL, " [ LSC ] LUT is invalid\n");
		else
			ISP_ERROR(" [ LSC ] LUT is invalid\n");
	}

	lsc_set_strength(info, sensor->wdr_en);
	private_spin_lock_init(&lsc_slock[dev]);
	lsc_refresh(dev);
	system_irq_func_set(dev, LSC_IRQ(dev), tisp_lsc_fra_down_interrupt);
	system_reg_write(LSC_VERSION, LSC_VERSION_DATE);
	tisp_pm_set(TISP_PM_LSC, tisp_lsc_pm_get_regsize, tisp_lsc_pm_suspend, tisp_lsc_pm_resume);
	return 0;
}

int tisp_lsc_deinit(int dev)
{
	if (lsc_info[dev])
		private_kfree(lsc_info[dev]);
	lsc_info[dev] = NULL;
	tisp_pm_set(TISP_PM_LSC, NULL, NULL, NULL);
	return 0;
}

/* without the tables */
int tisp_lsc_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, lsc_info[dev]->tuning, LSC_HEAD_SIZE);
	*size = LSC_HEAD_SIZE;
	return 0;
}

void lsc_exchange_data(u16 *lut, int a, int b)
{
	u16 value = lut[a];

	lut[a] = lut[b];
	lut[b] = value;
}

/* turns the parameters of the centre and the meshes */
static void lsc_turn(struct lsc_tuning *p, int width, int height, int rows, int cols, bool flip,
		     bool mirror)
{
	int stride = (cols + 1) & ~1;
	int row, col, from, to, light, c;

	if (flip)
		p->y = -height - p->y;
	if (mirror)
		p->x = -width - p->x;
	p->radius = p->y * p->y + p->x * p->x;

	for (row = 0; row < rows; row++) {
		for (col = 0; col < cols; col++) {
			from = row * stride + col;
			to = (flip ? rows - 1 - row : row) * stride + (mirror ? cols - 1 - col : col);
			if (from >= to)		/* done, or in the middle */
				continue;
			for (light = 0; light < LSC_LIGHTS; light++)
				for (c = 0; c < LSC_MESH_COLOURS; c++)
					lsc_exchange_data(p->mesh_lut[light][c], from, to);
		}
	}
}

/* The sensor of the main pipeline turns the picture; returns -1 if the mesh is not good. */
int tisp_lsc_mirror_flip(int width, int height, u32 flip, u32 mirror)
{
	struct lsc_info *info = lsc_info[TISP_MAIN];
	struct lsc_tuning *p = info->tuning;
	int mesh_h = p->mesh_height, mesh_w = p->mesh_width;
	u32 bypass = system_reg_read(ISP_TOP_BYPASS_MAIN);
	int valid = tisp_lsc_lut_valid_judge(height, width, mesh_h, mesh_w, p->mesh_stride);

	if (bypass & TOP_BYPASS_LSC) {
		if (valid >= 0)
			return 0;
		isp_printf(ISP_WARNING_LEVEL, " [ LSC ] LUT is invalid\n");
		return -1;
	}
	if (valid < 0) {
		ISP_ERROR(" [ LSC ] LUT is invalid\n");
		return -1;
	}

	if (info->flip != flip || info->mirror != mirror)
		lsc_turn(p, width, height, height / mesh_h + 1 + (height % mesh_h > 0),
			 width / mesh_w + 1 + (width % mesh_w > 0),
			 info->flip != flip, info->mirror != mirror);
	info->part = LSC_PART_NONE;
	tisp_lsc_ct_interp(TISP_MAIN, info->ct, 1);
	tisp_lsc_write_reg(TISP_MAIN, LSC_WRITE_ALL);
	tisp_lsc_real_write_lut(TISP_MAIN);
	info->mirror = mirror;
	info->flip = flip;
	return 0;
}

/* turns new parameters as the last ones were */
static void lsc_turn_again(void)
{
	struct lsc_info *info = lsc_info[TISP_MAIN];
	u8 mirror = info->mirror, flip = info->flip;

	info->mirror = 0;
	info->flip = 0;
	tisp_lsc_mirror_flip(info->width, info->height, flip, mirror);
}

int tisp_lsc_dn_params_refresh(int dev)
{
	lsc_turn_again();
	lsc_refresh(dev);
	return 0;
}

/* The tuning tool sends the parameters in five parts; the first and the last one make them used. */
int tisp_lsc_param_array_set(int dev, int part, const void *buf)
{
	struct lsc_tuning *p = lsc_info[dev]->tuning;

	switch (part) {
	case LSC_PART_HEAD:
		memcpy(p, buf, LSC_HEAD_SIZE);
		break;
	case LSC_PART_RING:
		memcpy(p->ring_lut, buf, sizeof(p->ring_lut));
		return 0;
	case LSC_PART_MESH0:
	case LSC_PART_MESH1:
		memcpy(p->mesh_lut[part - LSC_PART_MESH0], buf, sizeof(p->mesh_lut[0]));
		return 0;
	case LSC_PART_MESH2:
		memcpy(p->mesh_lut[2], buf, sizeof(p->mesh_lut[2]));
		lsc_turn_again();
		break;
	default:
		return 0;
	}
	tisp_lsc_gain_interp(dev, lsc_info[dev]->gain, 1);
	tisp_lsc_ct_interp(dev, lsc_info[dev]->ct, 1);
	tisp_lsc_write_reg(dev, LSC_WRITE_ALL);
	tisp_lsc_prepare_write_lut(dev);
	return 0;
}
