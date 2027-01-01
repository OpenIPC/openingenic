/*
 * HLDC: horizontal lens distortion correction.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"
#include "tiziano-math.h"

#define HLDC_BASE	0x15000
#define HLDC_CTRL	0x15044
#define HLDC_VERSION	0x360
#define HLDC_REG_NUM	((HLDC_CTRL - HLDC_BASE) / 4)

/* what the hardware wants, in the order of its registers */
struct hldc_par {
	s16 reserved0[2];
	s16 y_k1;		/* the correction's two coefficients */
	s16 y_k2;
	s16 uv_k1;
	s16 uv_k2;
	s16 y_scale;
	s16 uv_scale;
	s16 y_norm;		/* 2^30 / the largest distance from the centre, squared */
	s16 uv_norm;
	s16 y_centre_x;		/* off the picture's centre */
	s16 y_centre_y;
	s16 uv_centre_x;
	s16 uv_centre_y;
	s16 reserved1[2];
};

/* the geometry of a plane */
struct hldc_plane {
	int norm;
	int scale;
	int centre_x;
	int centre_y;
};

struct hldc_info {
	struct hldc_par *par;	/* in the tuning parameters */
	struct hldc_attr attr;
	u8 custom;		/* tisp_hldc_set_attr() was used */
};

static struct hldc_info *hldc_info[COLOUR_DEV_NUM];

int tisp_hldc_pm_get_regsize(int dev, u32 *num)
{
	*num += HLDC_REG_NUM;

	return 0;
}

int tisp_hldc_pm_resume(int dev)
{
	system_reg_write(HLDC_CTRL, 3);

	return 0;
}

int tisp_hldc_pm_suspend(int dev, u32 **buf)
{
	colour_pm_save(buf, HLDC_BASE, HLDC_CTRL - 4);

	return 0;
}

/* the lower half's sign goes into the upper one, as the tuning expects */
static u32 hldc_pair(s16 lo, s16 hi)
{
	return hi << 16 | lo;
}

int tisp_hldc_write_reg(int dev)
{
	const struct hldc_par *p = hldc_info[dev]->par;

	system_reg_write(HLDC_BASE + 0x00, hldc_pair(p->reserved0[0], p->reserved0[1]));
	system_reg_write(HLDC_BASE + 0x04, hldc_pair(p->y_k1, p->y_k2));
	system_reg_write(HLDC_BASE + 0x08, hldc_pair(p->uv_k1, p->uv_k2));
	system_reg_write(HLDC_BASE + 0x0c, p->y_scale);
	system_reg_write(HLDC_BASE + 0x10, p->uv_scale);
	system_reg_write(HLDC_BASE + 0x14, p->y_norm);
	system_reg_write(HLDC_BASE + 0x18, p->uv_norm);
	system_reg_write(HLDC_BASE + 0x1c, hldc_pair(p->y_centre_x, p->y_centre_y));
	system_reg_write(HLDC_BASE + 0x20, hldc_pair(p->uv_centre_x, p->uv_centre_y));
	system_reg_write(HLDC_BASE + 0x24, p->reserved1[0]);
	system_reg_write(HLDC_BASE + 0x28, p->reserved1[1]);
	system_reg_write(HLDC_CTRL, 3);

	return 0;
}

int tisp_hldc_init(int dev, const struct hldc_size *size)
{
	struct hldc_info *info = private_kmalloc(sizeof(*info), GFP_KERNEL);

	hldc_info[dev] = info;
	if (!info) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d: out of memory\n", __func__, __LINE__);
		return -ENOMEM;
	}
	memset(info, 0, sizeof(*info));

	info->par = (struct hldc_par *)tparamsP[dev]->hldc;
	info->attr.strength = 128;
	info->attr.width = size->width;
	info->attr.height = size->height;
	info->attr.centre_x = size->width >> 1;
	info->attr.centre_y = size->height >> 1;
	info->custom = 0;
	tisp_hldc_write_reg(dev);
	system_reg_write(HLDC_VERSION, 0x20220721);

	tpm_cb[TISP_PM_HLDC].get_regsize = tisp_hldc_pm_get_regsize;
	tpm_cb[TISP_PM_HLDC].suspend = tisp_hldc_pm_suspend;
	tpm_cb[TISP_PM_HLDC].resume = tisp_hldc_pm_resume;

	return 0;
}

int tisp_hldc_deinit(int dev)
{
	if (hldc_info[dev]) {
		private_kfree(hldc_info[dev]);
		hldc_info[dev] = NULL;
	}
	colour_pm_clear(TISP_PM_HLDC);

	return 0;
}

int tisp_hldc_dn_params_refresh(int dev)
{
	tisp_hldc_write_reg(dev);

	return 0;
}

int tisp_hldc_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, hldc_info[dev]->par, sizeof(struct hldc_par));
	*size = sizeof(struct hldc_par);

	return 0;
}

int tisp_hldc_param_array_set(int dev, const void *buf)
{
	memcpy(hldc_info[dev]->par, buf, sizeof(struct hldc_par));
	tisp_hldc_write_reg(dev);

	return 0;
}

/* the coefficients for a strength; 128 leaves the picture as it is */
void tisp_hldc_strength_adjust_k(u32 strength, u16 *k1, u16 *k2)
{
	const u16 k1_list[9] = { 0, 0, 0, 0, 0, 130, 270, 360, 500 };
	const u16 k2_list[9] = { 500, 380, 260, 125, 0, 0, 0, 30, 100 };
	u32 i = strength >> 5, frac = strength & 31;

	*k1 = (k1_list[i + 1] * frac + k1_list[i] * (32 - frac) + 16) >> 5;
	*k2 = (k2_list[i + 1] * frac + k2_list[i] * (32 - frac) + 16) >> 5;
}

/* 1 - k1 * r + k2 * r^2 with r = dist2 * norm, r with 30 and the result with 40 fraction bits */
s64 tisp_hldc_quadratic_func(s64 k1, s64 k2, int dist2, int norm)
{
	int r = dist2 * norm;

	return (1LL << 40) - k1 * r + k2 * ((s64)r * r >> 30);
}

/* 1 if the picture's edges stay in order with these coefficients, -1 if not */
int tisp_hldc_para_validity_judge(u32 k1, u32 k2)
{
	int a = k1, b = k2;

	if (k1 >= 512 || k2 >= 512)
		return -1;
	if (9 * a * a - 20480 * b <= 0)
		return 1;
	if (10 * b >= 3 * a)
		return -1;

	return 5 * b - 3 * a + 1024 > 0 ? 1 : -1;
}

void tisp_hldc_calc_para(int k1, int k2, int width, int height, int centre_x, int centre_y,
			 struct hldc_plane *plane)
{
	int left = centre_x - 1, right = width - centre_x - 1;
	int x_far = max(right, left), x_near = min(right, left);
	int y_far = max(height - centre_y - 1, centre_y - 1);
	int dist2 = x_far * x_far + y_far * y_far;
	int norm = 0x3fffffff / dist2;
	s64 corner, edge;
	int scale;

	/* so that no part of the output lacks a source */
	corner = tisp_hldc_quadratic_func(k1, k2, dist2, norm);
	edge = tisp_hldc_quadratic_func(k1, k2, x_near * x_near, norm);
	scale = fix_point_div_64(0, 1ULL << 51, max(corner, edge));
	scale -= 5;

	plane->scale = max(scale, 1);
	plane->norm = norm;
	plane->centre_x = centre_x - width / 2;
	plane->centre_y = centre_y - height / 2;
}

/* returns what tisp_hldc_para_validity_judge() says */
int tisp_hldc_set_attr(int dev, const struct hldc_attr *attr)
{
	struct hldc_plane y = { 0 }, uv = { 0 };
	struct hldc_info *info;
	struct hldc_par *par;
	u16 k1 = 0, k2 = 0;
	int ret;

	tisp_hldc_strength_adjust_k((u8)attr->strength, &k1, &k2);
	ret = tisp_hldc_para_validity_judge(k1, k2);
	if (ret < 0)
		return ret;

	info = hldc_info[dev];
	memcpy(&info->attr, attr, sizeof(info->attr));
	info->custom = 1;
	tisp_hldc_calc_para(k1, k2, attr->width, attr->height,
			    attr->centre_x, attr->centre_y, &y);
	tisp_hldc_calc_para(k1, k2, attr->width / 2, attr->height / 2,
			    attr->centre_x / 2, attr->centre_y / 2, &uv);
	par = info->par;
	par->y_k1 = k1;
	par->y_k2 = k2;
	par->uv_k1 = k1;
	par->uv_k2 = k2;
	par->y_scale = y.scale;
	par->uv_scale = uv.scale;
	par->y_norm = y.norm;
	par->uv_norm = uv.norm;
	par->y_centre_x = y.centre_x;
	par->y_centre_y = y.centre_y;
	par->uv_centre_x = uv.centre_x;
	par->uv_centre_y = uv.centre_y;
	tisp_hldc_write_reg(dev);

	return ret;
}

int tisp_hldc_get_attr(int dev, struct hldc_attr *attr)
{
	memcpy(attr, &hldc_info[dev]->attr, sizeof(*attr));

	return 0;
}

/* the interface's calls for this module do nothing on this chip */
int tisp_hldc_api_set(void)
{
	return 0;
}

int tisp_hldc_api_get(void)
{
	return 0;
}
