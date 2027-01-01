/*
 * T21 lens shading correction: a grid of gains for each colour, made of the
 * tables for up to three kinds of light by the colour temperature, and
 * weakened at high gain.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"

/* registers */
#define LSC_MESH_SIZE		0x0510
#define LSC_MESH_SCALE		0x0514
#define LSC_LUT_STRIDE		0x0518
#define LSC_LUT			0x6000	/* 8 bytes per 3 table words */

/*
 * A table word has two 8 bit gains: of two horizontal neighbours, the first
 * one in the low byte. Three words in a row are for the three colours.
 */
#define LSC_LUT_WORDS		2047
#define GAIN_NODES		9
#define CT_HYSTERESIS		300
#define GAIN_HYSTERESIS		0x100
#define GAIN_NONE		0xffffffff

static u32 lut_num;			/* words of a table in use */
static u32 mesh_scale;			/* gain format: 1.0 is 128 >> scale */
static u32 lut_stride;
static u32 mesh_size[2];		/* of a grid cell, horizontal and vertical */
static u32 tiziano_lsc_ct_points[4] = { 2900, 3500, 4700, 5500 };
/* with room to round up to whole groups of three words */
static u32 a_linear[LSC_LUT_WORDS + 2];	/* warm light, up to tiziano_lsc_ct_points[0] */
static u32 t_linear[LSC_LUT_WORDS + 2];	/* between points 1 and 2 */
static u32 d_linear[LSC_LUT_WORDS + 2];	/* daylight, above point 3 */
static u32 mesh_lsc_str[GAIN_NODES];	/* strength by gain, 4096 is full */

static const struct tisp_param lsc_params[] = {
	TISP_PARAM1(lut_num),
	TISP_PARAM1(mesh_scale),
	TISP_PARAM1(lut_stride),
	TISP_PARAM(mesh_size),
	TISP_PARAM(tiziano_lsc_ct_points),
	{ a_linear, LSC_LUT_WORDS * sizeof(u32) },
	{ t_linear, LSC_LUT_WORDS * sizeof(u32) },
	{ d_linear, LSC_LUT_WORDS * sizeof(u32) },
	TISP_PARAM(mesh_lsc_str),
};

static u32 lsc_gain_old = GAIN_NONE;	/* analog gain, log2 with a 16 bit fraction */
static u32 ct = 5000;
static u32 ct_last = 5000;
static u32 lsc_change_flag;		/* 0, 2, 4: one table; 1, 3: a mix of two */
static u32 lsc_change_flag_last;
static u32 gain_no_change;		/* 0: write the grid whatever the colour temperature */

/* the tables have no more words than this */
static u32 lsc_words(void)
{
	return min_t(u32, lut_num, LSC_LUT_WORDS);
}

static void lsc_write_geometry(void)
{
	system_reg_write(LSC_MESH_SCALE, mesh_scale);
	system_reg_write(LSC_LUT_STRIDE, lut_stride);
	system_reg_write(LSC_MESH_SIZE, mesh_size[1] << 16 | mesh_size[0]);
}

/* the six gains of a group of three words */
static void lsc_write_group(u32 group, u32 w0, u32 w1, u32 w2)
{
	system_reg_write(LSC_LUT + group * 8, (w1 & 0xff) << 16 | (w0 & 0xffff));
	system_reg_write(LSC_LUT + group * 8 + 4, (w2 & 0xffff) << 8 | (w1 >> 8 & 0xff));
}

/* starts with the daylight table */
void tiziano_lsc_lut_parameter(void)
{
	const u32 *w = d_linear;
	u32 i, n = lsc_words();

	lsc_write_geometry();
	for (i = 0; i < n; i += 3, w += 3)
		lsc_write_group(i / 3, w[0], w[1], w[2]);
}

/* the two gains of a word between lo (at x0) and hi (at x1) for x */
u32 jz_isp_lsc_interpolate(u32 x, u32 x1, u32 x0, u32 hi, u32 lo)
{
	u32 d = x1 - x0, h, l;

	x -= x0;
	h = ((lo >> 8) * d + ((hi >> 8) - (lo >> 8)) * x) / d;
	l = ((lo & 0xff) * d + ((hi & 0xff) - (lo & 0xff)) * x) / d;
	return h << 8 | l;
}

/* a gain with the strength str: one is no correction, 0x1000 all of it */
u32 jz_isp_lsc_inter_str(u32 str, u32 one, u32 gain)
{
	u32 v = (one * 0x1000 + (gain - one) * str) >> 12;

	return min_t(u32, v, 0xff);
}

static u32 lsc_weaken(u32 word, u32 str, u32 one)
{
	return jz_isp_lsc_inter_str(str, one, word >> 8 & 0xff) << 8 |
	       jz_isp_lsc_inter_str(str, one, word & 0xff);
}

/* makes the grid for the colour temperature and gain, if they need another one */
int jz_isp_lsc_ct(void)
{
	u32 p[ARRAY_SIZE(tiziano_lsc_ct_points)];
	u32 str = 0x1000, one = 0, n = lsc_words(), i, j, w[3];
	bool same;

	/* the tuning tool may change them meanwhile */
	memcpy(p, tiziano_lsc_ct_points, sizeof(p));
	if (lsc_gain_old != GAIN_NONE)
		str = tisp_simple_intp(lsc_gain_old >> 16, lsc_gain_old & 0xffff, mesh_lsc_str);

	if (ct > p[3])
		lsc_change_flag = 0;
	else if (ct > p[2])
		lsc_change_flag = 1;
	else if (ct > p[1])
		lsc_change_flag = 2;
	else if (ct > p[0])
		lsc_change_flag = 3;
	else
		lsc_change_flag = 4;

	if (lsc_change_flag & 1)
		same = (ct > ct_last ? ct - ct_last : ct_last - ct) < CT_HYSTERESIS;
	else
		same = lsc_change_flag == lsc_change_flag_last;

	if (!same || !gain_no_change) {
		for (i = 0; i < n; i += 3) {
			for (j = 0; j < 3; j++) {
				u32 a = a_linear[i + j], t = t_linear[i + j], d = d_linear[i + j];

				switch (lsc_change_flag) {
				case 0:
					w[j] = d;
					break;
				case 1:
					w[j] = jz_isp_lsc_interpolate(ct, p[3], p[2], d, t);
					break;
				case 2:
					w[j] = t;
					break;
				case 3:
					w[j] = jz_isp_lsc_interpolate(ct, p[1], p[0], t, a);
					break;
				default:
					w[j] = a;
					break;
				}
			}

			if (mesh_scale < 4)
				one = 0x80 >> mesh_scale;
			else
				isp_printf(ISP_ERROR_LEVEL, "mesh scale is failed\n");

			lsc_write_group(i / 3, lsc_weaken(w[0], str, one), lsc_weaken(w[1], str, one),
					lsc_weaken(w[2], str, one));
		}
	}
	lsc_change_flag_last = lsc_change_flag;
	return 0;
}

int tisp_lsc_ct_update(u32 value)
{
	ct = value;
	jz_isp_lsc_ct();
	ct_last = ct;
	return 0;
}

int jz_isp_lsc_gain(void)
{
	return 0;
}

int tisp_lsc_gain_update(u64 gain)
{
	if (lsc_gain_old == GAIN_NONE) {
		lsc_gain_old = gain;
		return 0;
	}
	if ((u32)(gain > lsc_gain_old ? gain - lsc_gain_old : lsc_gain_old - gain) >= GAIN_HYSTERESIS) {
		lsc_gain_old = gain;
		gain_no_change = 0;
		jz_isp_lsc_ct();
		gain_no_change = 1;
	}
	return 0;
}

int tiziano_lsc_params_refresh(void)
{
	tisp_params_load(lsc_params, ARRAY_SIZE(lsc_params), &tparams.cur.lsc_lut_num);
	return 0;
}

int tiziano_lsc_dn_params_refresh(void)
{
	tiziano_lsc_params_refresh();
	return 0;
}

int tiziano_lsc_init(void)
{
	lsc_gain_old = GAIN_NONE;
	tiziano_lsc_params_refresh();
	tiziano_lsc_lut_parameter();
	return 0;
}

int tisp_lsc_param_array_get(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(lsc_params, ARRAY_SIZE(lsc_params), TISP_ID_lsc_lut_num, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: lsc not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	memcpy(buf, p->data, p->size);
	*size = p->size;
	return 0;
}

int tisp_lsc_param_array_set(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(lsc_params, ARRAY_SIZE(lsc_params), TISP_ID_lsc_lut_num, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: lsc not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	memcpy(p->data, buf, p->size);

	lsc_write_geometry();
	/* all of the grid */
	lsc_change_flag_last = 5;
	ct_last = ct + 500;
	gain_no_change = 0;
	jz_isp_lsc_ct();
	gain_no_change = 1;
	return 0;
}
