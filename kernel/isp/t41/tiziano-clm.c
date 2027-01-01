/*
 * The hue and saturation correction by colour (clm): tables of 30 x 35 entries for
 * three lights, mixed for the current colour temperature.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"

#define CLM_TRIG	0x12000
#define CLM_EDGE	0x12004
#define CLM_YUV2RGB	0x12008	/* two registers */
#define CLM_RGB2YUV	0x12010	/* two registers */
#define CLM_RANGE	0x12018
#define CLM_REG_LAST	0x12028
#define CLM_VERSION	0x338

/* the memories with the packed tables: a control register, data to write at + 4 */
#define CLM_RAM(i)	(0x500c0 + (i) * 0x20)
#define CLM_RAM_DATA(i)	(0x500c4 + (i) * 0x20)
#define CLM_RAM_NUM	4	/* two copies for the hue, two for the saturation */
#define CLM_RAM_WRITE	0x101
#define CLM_RAM_END	((CLM_NUM / CLM_PACK - 1) << 16 | 0x102)

#define CLM_NUM		(30 * 35)
#define CLM_PACK	5	/* so many entries go into two registers */
#define CLM_LIGHTS	3

struct clm_tuning {
	u16 edge;
	/* light i's table holds from ct_list[2 * i - 1] to ct_list[2 * i] */
	u16 ct_list[2 * (CLM_LIGHTS - 1)];
	s16 sat[CLM_LIGHTS][CLM_NUM];
	s8 hue[CLM_LIGHTS][CLM_NUM];
};

struct clm_info {
	struct clm_tuning *tuning;
	struct csc_info csc;
	u32 ct;
	s16 sat[CLM_NUM];
	u16 ct_thres;		/* smaller changes don't count */
	s8 hue[CLM_NUM];
	u8 part;		/* the place in ct_list */
};

static struct clm_info *clm_info[COLOUR_DEV_NUM];

int tisp_clm_pm_get_regsize(int dev, u32 *num)
{
	*num += (CLM_REG_LAST - CLM_EDGE) / 4 + 1;

	return 0;
}

int tisp_clm_pm_suspend(int dev, u32 **buf)
{
	colour_pm_save(buf, CLM_EDGE, CLM_REG_LAST);

	return 0;
}

/* the conversions around this block: it works on hue and saturation of RGB */
void tisp_clm_write_csc_para(int dev)
{
	const struct csc_matrix *yuv = &clm_info[dev]->csc.rgb2yuv;
	const s32 *rgb = clm_info[dev]->csc.yuv2rgb.coef;
	int i;

	system_reg_write(CLM_YUV2RGB, (csc_coef(rgb[7], 6) & 0xfff) << 16 |
			 (csc_coef(rgb[2], 6) & 0xfff));
	system_reg_write(CLM_YUV2RGB + 4, (csc_coef(rgb[5], 6) & 0x3ff) << 16 |
			 (csc_coef(rgb[4], 6) & 0x3ff));
	for (i = 0; i < 2; i++) {
		const s32 *row = &yuv->coef[3 + i * 3];

		system_reg_write(CLM_RGB2YUV + i * 4, (csc_coef(row[0], 8) & 0xff) |
				 (csc_coef(row[1], 8) & 0xff) << 8 |
				 (csc_coef(row[2], 8) & 0xff) << 16);
	}
	system_reg_write(CLM_RANGE, (csc_coef(rgb[3], 8) & 0x1ff) << 16 |
			 (yuv->y_min != 0) << 8 | yuv->offset[0]);
	system_reg_write(CLM_TRIG, 1);
}

/* 7 bits for each hue, 9 for each saturation */
int tisp_clm_write_lut(int dev)
{
	const struct clm_info *info = clm_info[dev];
	const u8 *h = (const u8 *)info->hue;
	const u16 *s = (const u16 *)info->sat;
	u32 value;
	int i;

	for (i = 0; i < CLM_RAM_NUM; i++)
		system_reg_write(CLM_RAM(i), CLM_RAM_WRITE);

	for (i = 0; i < CLM_NUM; i += CLM_PACK, h += CLM_PACK, s += CLM_PACK) {
		value = (h[0] & 0x7f) | (h[1] & 0x7f) << 7 | (h[2] & 0x7f) << 14 |
			(h[3] & 0x7f) << 21 | h[4] << 28;
		system_reg_write(CLM_RAM_DATA(0), value);
		system_reg_write(CLM_RAM_DATA(1), value);
		value = (h[4] & 0x7f) >> 4;
		system_reg_write(CLM_RAM_DATA(0), value);
		system_reg_write(CLM_RAM_DATA(1), value);

		value = (s[0] & 0x1ff) | (s[1] & 0x1ff) << 9 | (s[2] & 0x1ff) << 18 | s[3] << 27;
		system_reg_write(CLM_RAM_DATA(2), value);
		system_reg_write(CLM_RAM_DATA(3), value);
		value = (s[3] & 0x1ff) >> 5 | (s[4] & 0x1ff) << 4;
		system_reg_write(CLM_RAM_DATA(2), value);
		system_reg_write(CLM_RAM_DATA(3), value);
	}

	for (i = 0; i < CLM_RAM_NUM; i++)
		system_reg_write(CLM_RAM(i), CLM_RAM_END);
	system_reg_write(CLM_EDGE, info->tuning->edge & 0x7ff);
	system_reg_write(CLM_TRIG, 1);

	return 0;
}

int tisp_clm_pm_resume(int dev)
{
	tisp_clm_write_lut(0);
	system_reg_write(CLM_TRIG, 1);

	return 0;
}

/* from y0 to y1, frac with 12 fraction bits; the product's sign is lost, but not in 16 bits */
s16 tisp_clm_itp(int y0, int y1, int frac)
{
	return y0 + (s16)tisp_round_int64((u32)((y1 - y0) * frac), 12);
}

/*
 * The colour temperature's place in the list: 0, 2 and 4 are where a light's own
 * table holds, 1 and 3 between two lights.
 */
static int clm_part(u32 ct, const u16 *list)
{
	int part;

	for (part = 0; part < 2 * (CLM_LIGHTS - 1); part += 2) {
		if (ct <= list[part])
			return part;
		if (ct < list[part + 1])
			return part + 1;
	}

	return part;
}

/* the tables for a colour temperature; 0 if they are new, 1 if nothing changed */
int tisp_clm_ct_interp(int dev, u32 ct, int force)
{
	struct clm_info *info = clm_info[dev];
	const struct clm_tuning *t = info->tuning;
	int part = clm_part(ct, t->ct_list), light = part / 2;
	u32 from, to, frac;
	int i;

	if (!force) {
		if (info->part == part && !(part & 1))
			return 1;
		if ((int)(ct > info->ct ? ct - info->ct : info->ct - ct) <= info->ct_thres)
			return 1;
	}
	info->ct = ct;
	info->part = part;

	if (!(part & 1)) {
		memcpy(info->hue, t->hue[light], sizeof(info->hue));
		memcpy(info->sat, t->sat[light], sizeof(info->sat));
		return 0;
	}

	from = t->ct_list[part - 1];
	to = t->ct_list[part];
	frac = ((ct - from) << 12) / (to - from);
	for (i = 0; i < CLM_NUM; i++) {
		info->hue[i] = tisp_clm_itp(t->hue[light][i], t->hue[light + 1][i], frac);
		info->sat[i] = tisp_clm_itp(t->sat[light][i], t->sat[light + 1][i], frac);
	}

	return 0;
}

int tisp_clm_ct_update(int dev, u64 ct)
{
	int ret = tisp_clm_ct_interp(dev, ct, 0);

	if (!ret)
		tisp_clm_write_lut(dev);

	return ret;
}

int tisp_clm_dn_params_refresh(int dev)
{
	struct clm_info *info = clm_info[dev];

	tisp_csc_api_get(dev, &info->csc);
	tisp_clm_write_csc_para(dev);
	tisp_clm_ct_interp(dev, info->ct, 1);
	tisp_clm_write_lut(dev);

	return 0;
}

int tisp_clm_init(int dev)
{
	struct clm_info *info = private_kmalloc(sizeof(*info), GFP_KERNEL);

	BUILD_BUG_ON(sizeof(struct clm_tuning) != TISP_CLM_PARAM_SIZE);

	clm_info[dev] = info;
	if (!info) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d: out of memory\n", __func__, __LINE__);
		return -ENOMEM;
	}
	memset(info, 0, sizeof(*info));

	info->tuning = (struct clm_tuning *)tparamsP[dev]->clm;
	tisp_csc_api_get(dev, &info->csc);
	info->ct = 5000;
	info->part = 5;		/* none */
	info->ct_thres = 16;
	tisp_clm_write_csc_para(dev);
	tisp_clm_ct_interp(dev, info->ct, 1);
	tisp_clm_write_lut(dev);
	system_reg_write(CLM_VERSION, 0x20220721);

	tpm_cb[TISP_PM_CLM].get_regsize = tisp_clm_pm_get_regsize;
	tpm_cb[TISP_PM_CLM].suspend = tisp_clm_pm_suspend;
	tpm_cb[TISP_PM_CLM].resume = tisp_clm_pm_resume;

	return 0;
}

int tisp_clm_deinit(int dev)
{
	if (clm_info[dev]) {
		private_kfree(clm_info[dev]);
		clm_info[dev] = NULL;
	}
	colour_pm_clear(TISP_PM_CLM);

	return 0;
}

int tisp_clm_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, clm_info[dev]->tuning, sizeof(struct clm_tuning));
	*size = sizeof(struct clm_tuning);

	return 0;
}

int tisp_clm_param_array_set(int dev, const void *buf)
{
	struct clm_info *info = clm_info[dev];

	memcpy(info->tuning, buf, sizeof(struct clm_tuning));
	tisp_clm_ct_interp(dev, info->ct, 1);
	tisp_clm_write_lut(dev);

	return 0;
}

/* the RGB to YUV conversion has changed */
int tisp_clm_refresh_by_csc(int dev)
{
	tisp_csc_api_get(dev, &clm_info[dev]->csc);
	tisp_clm_write_csc_para(dev);

	return 0;
}
