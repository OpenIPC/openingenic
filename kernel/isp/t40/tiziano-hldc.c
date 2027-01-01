/*
 * HLDC: horizontal lens distortion correction.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"
#include "tiziano-math.h"

#define HLDC_BASE(dev)	(0x15000 + (dev) * 0x80)
#define HLDC_REG_CTRL	0x44

/* what the hardware wants, in the order of its registers */
struct tisp_hldc_par {
	u16 reserved0[2];
	u16 y_k1;		/* the correction's two coefficients */
	u16 y_k2;
	u16 uv_k1;
	u16 uv_k2;
	u16 y_scale;
	u16 uv_scale;
	u16 y_norm;		/* 2^30 / the largest distance from the centre, squared */
	u16 uv_norm;
	u16 y_centre_x;		/* off the picture's centre */
	u16 y_centre_y;
	u16 uv_centre_x;
	u16 uv_centre_y;
	u16 reserved1[2];
};

/* the geometry of a plane */
struct hldc_plane {
	int norm;
	int scale;
	int centre_x;
	int centre_y;
};

static struct tisp_hldc_par *main_hldc_para;
static struct tisp_hldc_par *sec_hldc_para;

static struct tisp_hldc_attr main_hldc_attr_para = { 128, 1920, 1080, 960, 540 };
static struct tisp_hldc_attr sec_hldc_attr_para = { 128, 1920, 1080, 960, 540 };

static struct tisp_hldc_par *hldc_par(int dev)
{
	return dev ? sec_hldc_para : main_hldc_para;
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

int tisp_hldc_con_par_cfg(int dev)
{
	const u16 *p = (const u16 *)hldc_par(dev);
	u32 reg = HLDC_BASE(dev);

	system_reg_write(reg + 0x00, p[1] << 16 | p[0]);
	system_reg_write(reg + 0x04, p[3] << 16 | p[2]);
	system_reg_write(reg + 0x08, p[5] << 16 | p[4]);
	system_reg_write(reg + 0x0c, p[6]);
	system_reg_write(reg + 0x10, p[7]);
	system_reg_write(reg + 0x14, p[8]);
	system_reg_write(reg + 0x18, p[9]);
	system_reg_write(reg + 0x1c, p[11] << 16 | p[10]);
	system_reg_write(reg + 0x20, p[13] << 16 | p[12]);
	system_reg_write(reg + 0x24, p[14]);
	system_reg_write(reg + 0x28, p[15]);

	return 0;
}

void tiziano_hldc_params_refresh(int dev)
{
	memcpy(hldc_par(dev), tparamsN[dev]->hldc, sizeof(struct tisp_hldc_par));
}

int tisp_hldc_par_refresh(int dev, int enable)
{
	tisp_hldc_con_par_cfg(dev);
	if (enable == 1)
		system_reg_write(HLDC_BASE(dev) + HLDC_REG_CTRL, 3);

	return 0;
}

static int hldc_init(int dev, struct tisp_hldc_par **par)
{
	*par = private_kmalloc(sizeof(**par), GFP_KERNEL);
	if (!*par) {
		isp_printf(ISP_ERROR_LEVEL, "kmalloc is error!!!\n");
		return -1;
	}
	tiziano_hldc_params_refresh(dev);
	tisp_hldc_par_refresh(dev, 1);

	return 0;
}

static void hldc_deinit(struct tisp_hldc_par **par)
{
	if (*par) {
		private_kfree(*par);
		*par = NULL;
	}
}

int tisp_hldc_main_init(void)
{
	return hldc_init(0, &main_hldc_para);
}

int tisp_hldc_main_deinit(void)
{
	hldc_deinit(&main_hldc_para);

	return 0;
}

int tisp_hldc_sec_init(void)
{
	return hldc_init(1, &sec_hldc_para);
}

int tisp_hldc_sec_deinit(void)
{
	hldc_deinit(&sec_hldc_para);

	return 0;
}

int tisp_hldc_dn_params_refresh(int dev)
{
	tiziano_hldc_params_refresh(dev);

	return tisp_hldc_par_refresh(dev, 1);
}

int tisp_hldc_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, hldc_par(dev), sizeof(struct tisp_hldc_par));
	*size = sizeof(struct tisp_hldc_par);

	return 0;
}

int tisp_hldc_param_array_set(int dev, const void *buf)
{
	memcpy(hldc_par(dev), buf, sizeof(struct tisp_hldc_par));

	return tisp_hldc_par_refresh(dev, 1);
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
	if (9 * a * a - 20480 * b < 0)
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
int tisp_hldc_set_attr(int dev, const struct tisp_hldc_attr *attr)
{
	struct tisp_hldc_par *par = hldc_par(dev);
	struct hldc_plane y, uv;
	u16 k1, k2;
	int ret;

	tisp_hldc_strength_adjust_k((u8)attr->strength, &k1, &k2);
	ret = tisp_hldc_para_validity_judge(k1, k2);
	if (ret < 0) {
		isp_printf(ISP_WARNING_LEVEL, "\n < %20s %5d > %20s  value is %10d ",
			   __func__, __LINE__, "work_en", ret);
		return ret;
	}

	memcpy(dev ? &sec_hldc_attr_para : &main_hldc_attr_para, attr, sizeof(*attr));
	tisp_hldc_calc_para(k1, k2, attr->width, attr->height,
			    attr->center_w, attr->center_h, &y);
	tisp_hldc_calc_para(k1, k2, attr->width / 2, attr->height / 2,
			    attr->center_w / 2, attr->center_h / 2, &uv);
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
	tisp_hldc_par_refresh(dev, 1);

	return ret;
}

int tisp_hldc_get_attr(int dev, struct tisp_hldc_attr *attr)
{
	memcpy(attr, dev ? &sec_hldc_attr_para : &main_hldc_attr_para, sizeof(*attr));

	return 0;
}
