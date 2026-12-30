/*
 * T23 lens shading correction: a grid of gains for each colour, made of the
 * tables for up to three kinds of light by the colour temperature, and
 * weakened at high gain.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"

#define LSC_MESH_SIZE		0x3800
#define LSC_MESH_CONFIG		0x3804
#define LSC_LUT			0x28000	/* 16 bytes per 3 table words */

/*
 * A table word has two 12 bit gains: of two horizontal neighbours, the first
 * one in the low half. Three words in a row are for the three colours.
 */
#define LSC_LUT_WORDS		2047
#define LSC_MAX_GROUPS		1152	/* of 3 words, that the hardware takes */
#define GAIN_NODES		9
#define CT_HYSTERESIS		30

static u32 lsc_lut_num = 1;		/* words of a table in use */
static u32 lsc_mesh_scale;		/* gain format: 1.0 is 2048 >> scale */
static u32 lsc_lut_stride = 1;
static int lsc_mesh_size[2];		/* of a grid cell, horizontal and vertical */
static u32 lsc_ct_points[4] = { 500, 2000, 2500, 3500 };
static u32 lsc_a_lut[LSC_LUT_WORDS];	/* warm light, up to lsc_ct_points[0] */
static u32 lsc_t_lut[LSC_LUT_WORDS];	/* between points 1 and 2 */
static u32 lsc_d_lut[LSC_LUT_WORDS];	/* daylight, from point 3 */
static u32 lsc_mesh_str[GAIN_NODES];	/* strength by gain, 4096 is full */
static u32 lsc_mesh_str_wdr[GAIN_NODES];
static u32 lsc_mean_en;

static const struct tisp_param lsc_params[] = {
	TISP_PARAM1(lsc_lut_num),
	TISP_PARAM1(lsc_mesh_scale),
	TISP_PARAM1(lsc_lut_stride),
	TISP_PARAM(lsc_mesh_size),
	TISP_PARAM(lsc_ct_points),
	TISP_PARAM(lsc_a_lut),
	TISP_PARAM(lsc_t_lut),
	TISP_PARAM(lsc_d_lut),
	TISP_PARAM(lsc_mesh_str),
	TISP_PARAM(lsc_mesh_str_wdr),
	TISP_PARAM1(lsc_mean_en),
};

/* what the tuning tool gets, and sets as part 0; it sets the tables as parts 1 to 3 */
static const struct tisp_param lsc_tool_params[] = {
	TISP_PARAM1(lsc_lut_num),
	TISP_PARAM1(lsc_mesh_scale),
	TISP_PARAM1(lsc_lut_stride),
	TISP_PARAM(lsc_mesh_size),
	TISP_PARAM(lsc_ct_points),
	TISP_PARAM(lsc_mesh_str),
	TISP_PARAM(lsc_mesh_str_wdr),
	TISP_PARAM1(lsc_mean_en),
};

static u32 *lsc_mesh_str_now = lsc_mesh_str;
static u32 lsc_final_lut[LSC_LUT_WORDS + 2];	/* rounded up to whole groups of 3 */
static u32 lsc_count;
static u32 lsc_wdr_en;

static u32 lsc_ct_curr = 5000;
static u32 lsc_ct_last;
static u32 lsc_ct_part_curr = 3;	/* 0, 2, 4: one table; 1, 3: a mix of two */
static u32 lsc_ct_part_last = 5;	/* 5: none yet */
static u32 lsc_gain_curr;
static int lsc_curr_str;
static int lsc_last_str;

static u8 lsc_ct_update_flag;
static u8 lsc_gain_update_flag;
static u8 lsc_force_update_flag = 1;
static u8 lsc_api_flag;
static u32 last_status_flip_en;	/* how the tables are turned over now */
static u32 last_status_mirror_en;

void tisp_lsc_wdr_en(int en)
{
	lsc_wdr_en = en;
	lsc_mesh_str_now = en ? lsc_mesh_str_wdr : lsc_mesh_str;
	lsc_force_update_flag = 1;
}

int tisp_lsc_ct_update(u32 ct)
{
	lsc_ct_curr = ct;
	return 0;
}

int tisp_lsc_gain_update(u32 gain)
{
	lsc_gain_curr = gain;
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
	lsc_force_update_flag = 1;
	return 0;
}

int tisp_lsc_param_array_get(int dev, void *buf, int *size)
{
	tisp_params_store(lsc_tool_params, ARRAY_SIZE(lsc_tool_params), buf, size);
	return 0;
}

/* does the colour temperature need other tables than the last time? */
int tisp_lsc_judge_ct_update_flag(void)
{
	u32 part;

	if (lsc_ct_update_flag == 1)
		return 0;

	for (part = 0; part < 4 && lsc_ct_curr > lsc_ct_points[part]; part++)
		;
	lsc_ct_part_curr = part;

	if (part == lsc_ct_part_last) {
		if (!(part & 1)) {
			lsc_ct_last = lsc_ct_curr;
			return 0;
		}
		if (lsc_ct_curr > lsc_ct_last ? lsc_ct_curr < lsc_ct_last + CT_HYSTERESIS :
						lsc_ct_last < lsc_ct_curr + CT_HYSTERESIS)
			return 0;
	}
	lsc_ct_part_last = part;
	lsc_ct_last = lsc_ct_curr;
	return 1;
}

int tisp_lsc_judge_gain_update_flag(void)
{
	if (lsc_gain_update_flag == 1)
		return 0;

	lsc_curr_str = tisp_simple_intp(lsc_gain_curr >> 16, lsc_gain_curr & 0xffff, lsc_mesh_str_now);
	if (lsc_curr_str == lsc_last_str)
		return 0;
	lsc_last_str = lsc_curr_str;
	return 1;
}

static inline u32 lsc_clamp(int v)
{
	return v < 0 ? 0 : v > 0xfff ? 0xfff : v;
}

/* a + (b - a) * w / 4096, in unsigned arithmetic as far as the shift */
static inline int lsc_blend(int a, int b, u32 w)
{
	return a + ((int)((b - a) * w) >> 12);
}

static void lsc_mix_luts(const u32 *a, const u32 *b, const u32 *points)
{
	u32 w = (lsc_ct_curr - points[0]) * 4096 / (points[1] - points[0]);
	/* the tables have no more words than this */
	u32 i, n = min_t(u32, lsc_lut_num, LSC_LUT_WORDS);

	for (i = 0; i < n; i++)
		lsc_final_lut[i] = lsc_clamp(lsc_blend((int)a[i] >> 12, (int)b[i] >> 12, w)) << 12 |
				   lsc_clamp(lsc_blend(a[i] & 0xfff, b[i] & 0xfff, w));
}

/* called for every frame: brings the grid up to date if something changed */
int tisp_lsc_write_lut_datas(void)
{
	/* the tables have no more words than this */
	u32 i, j, n = min_t(u32, lsc_lut_num, LSC_LUT_WORDS);
	int one;

	lsc_count++;
	if (!lsc_api_flag) {
		lsc_ct_update_flag = tisp_lsc_judge_ct_update_flag();
		lsc_gain_update_flag = tisp_lsc_judge_gain_update_flag();
	}

	if (lsc_ct_update_flag == 1 || lsc_force_update_flag == 1 || lsc_api_flag == 1) {
		switch (lsc_ct_part_curr) {
		case 0:
			memcpy(lsc_final_lut, lsc_a_lut, sizeof(lsc_a_lut));
			break;
		case 1:
			lsc_mix_luts(lsc_a_lut, lsc_t_lut, &lsc_ct_points[0]);
			break;
		case 2:
			memcpy(lsc_final_lut, lsc_t_lut, sizeof(lsc_t_lut));
			break;
		case 3:
			lsc_mix_luts(lsc_t_lut, lsc_d_lut, &lsc_ct_points[2]);
			break;
		default:
			memcpy(lsc_final_lut, lsc_d_lut, sizeof(lsc_d_lut));
			break;
		}
	}

	one = lsc_mesh_scale < 3 ? 2048 >> lsc_mesh_scale : 256;
	if (lsc_gain_update_flag == 1 || lsc_ct_update_flag == 1 ||
	    lsc_force_update_flag == 1 || lsc_api_flag == 1) {
		for (i = 0; i * 3 < n; i++) {
			for (j = 0; j < 3; j++) {
				u32 v = lsc_final_lut[i * 3 + j];

				system_reg_write(LSC_LUT + i * 16 + j * 4,
						 lsc_clamp(lsc_blend(one, v >> 12, lsc_curr_str)) << 12 |
						 lsc_clamp(lsc_blend(one, v & 0xfff, lsc_curr_str)));
			}
		}
		/* the fourth word of a group makes the hardware take the table */
		system_reg_write(LSC_LUT + 12, 0);
	}

	if (!lsc_api_flag) {
		lsc_ct_update_flag = 0;
		lsc_gain_update_flag = 0;
		lsc_force_update_flag = 0;
	}
	return 0;
}

static bool lsc_mesh_known(u32 size)
{
	static const u8 sizes[] = { 16, 20, 24, 28, 32, 36, 40, 48, 64, 80 };
	int i;

	for (i = 0; i < ARRAY_SIZE(sizes); i++)
		if (sizes[i] == size)
			return true;
	return false;
}

/*
 * Can the hardware do an image with a grid of this cell size and with this
 * many word groups per row? Returns 1 or -1.
 */
int tisp_lsc_lut_valid_judge(u32 height, u32 width, u16 mesh_height, u16 mesh_width, u16 stride)
{
	u16 rows, cols, groups;

	/* one known size is enough; the original divided by 0 if the other one was 0 */
	if ((!lsc_mesh_known(mesh_height) && !lsc_mesh_known(mesh_width)) || !mesh_height || !mesh_width) {
		isp_printf(ISP_WARNING_LEVEL, "\n---- [func:%s line:%d] LSC mesh size is error ----\n",
			   __func__, __LINE__);
		return -1;
	}
	rows = (u16)(height / mesh_height) + 1 + (height % mesh_height != 0);
	cols = (u16)(width / mesh_width) + 1 + (width % mesh_width != 0);
	cols += cols & 1;
	if (cols != stride * 2) {
		isp_printf(ISP_WARNING_LEVEL, "\n---- [func:%s line:%d] LSC mesh line offset is error ----\n",
			   __func__, __LINE__);
		return -1;
	}
	groups = rows * stride;
	if (groups > LSC_MAX_GROUPS) {
		isp_printf(ISP_WARNING_LEVEL, "\n---- [func:%s line:%d] LSC mesh lut size is error ----\n",
			   __func__, __LINE__);
		return -1;
	}
	return 1;
}

/* an invalid table is a mistake only if the block is on */
static void lsc_report_invalid(bool off)
{
	isp_printf(off ? ISP_WARNING_LEVEL : ISP_ERROR_LEVEL, " [ LSC ] LUT is invalid\n");
}

/* writes the grid's geometry, and has the next tisp_lsc_write_lut_datas() write all of the table */
static void lsc_setup(void)
{
	system_reg_write(LSC_MESH_SIZE, lsc_mesh_size[1] << 16 | lsc_mesh_size[0]);
	system_reg_write(LSC_MESH_CONFIG, lsc_lut_stride << 16 | lsc_mean_en << 15 | lsc_mesh_scale);
	lsc_ct_part_last = 5;
	lsc_last_str = 0;
	lsc_force_update_flag = 1;
}

int tiziano_lsc_init(u32 height, u32 width)
{
	lsc_mesh_str_now = lsc_wdr_en ? lsc_mesh_str_wdr : lsc_mesh_str;
	tiziano_lsc_params_refresh();
	lsc_setup();
	if (tisp_lsc_lut_valid_judge(height, width, lsc_mesh_size[1], lsc_mesh_size[0], lsc_lut_stride) < 0)
		lsc_report_invalid(system_reg_read(ISP_TOP_BYPASS) & TOP_BYPASS_LSC);
	tisp_lsc_write_lut_datas();
	return 0;
}

/* part 0: all but the tables, 1 to 3: one of them */
int tisp_lsc_param_array_set(int dev, void *buf, int part)
{
	u32 *const luts[] = { lsc_a_lut, lsc_t_lut, lsc_d_lut };

	if (part == 0)
		tisp_params_load(lsc_tool_params, ARRAY_SIZE(lsc_tool_params), buf);
	else if (part <= ARRAY_SIZE(luts))
		memcpy(luts[part - 1], buf, LSC_LUT_WORDS * sizeof(u32));
	lsc_setup();
	tisp_lsc_write_lut_datas();
	return 0;
}

/* swaps the rows of a table; cols is even */
int tisp_lsc_upside_down_lut(u32 *lut, int rows, int cols)
{
	int words = cols * 3 / 2, size = cols * 6, i;
	u32 *tmp = private_vmalloc(size), *last = lut + (rows - 1) * words;

	if (!tmp)	/* the original did not look */
		return -ENOMEM;
	memset(tmp, 0, size);
	for (i = 0; i != rows >> 1; i++) {
		memcpy(tmp, lut, size);
		memmove(lut, last, size);
		memcpy(last, tmp, size);
		lut += words;
		last -= words;
	}
	private_vfree(tmp);
	return 0;
}

/* swaps the gain in half ha (0 low, 1 high) of word a and the one in half hb of word b */
void tisp_lsc_lut_mirror_exchange(u32 *lut, int a, int b, int ha, int hb)
{
	u32 va = lut[a], vb = lut[b];

	lut[a] = ((vb >> hb * 12 & 0xfff) << ha * 12 | (0xfff << (1 - ha) * 12 & va)) & 0xffffff;
	lut[b] = ((va >> ha * 12 & 0xfff) << hb * 12 | (0xfff << (1 - hb) * 12 & vb)) & 0xffffff;
}

/*
 * Turns the tables over for an image of this size, as the sensor's image is
 * turned. With the block off there is nothing to do.
 */
int tisp_lsc_mirror_flip(int dev, int width, int height, int flip, int mirror)
{
	u32 *const luts[] = { lsc_a_lut, lsc_t_lut, lsc_d_lut };
	int valid, off, rows, cols, stride, i, x, y;

	valid = tisp_lsc_lut_valid_judge(height, width, lsc_mesh_size[1], lsc_mesh_size[0], lsc_lut_stride);
	off = system_reg_read(ISP_TOP_BYPASS) & TOP_BYPASS_LSC;
	if (off && valid >= 0)
		return 0;
	if (valid < 0) {
		lsc_report_invalid(off);
		return -1;
	}

	rows = height / lsc_mesh_size[1] + 1 + (height % lsc_mesh_size[1] > 0);
	cols = width / lsc_mesh_size[0] + 1 + (width % lsc_mesh_size[0] > 0);
	stride = cols + (cols & 1);
	/* a grid that the tables can't hold; the original wrote past their end */
	if (rows <= 0 || cols <= 0 || rows > LSC_LUT_WORDS || stride > LSC_LUT_WORDS ||
	    rows * stride / 2 * 3 > LSC_LUT_WORDS)
		return -EINVAL;

	if (flip != last_status_flip_en)
		for (i = 0; i < ARRAY_SIZE(luts); i++)
			tisp_lsc_upside_down_lut(luts[i], rows, stride);

	if (mirror != last_status_mirror_en) {
		for (y = 0; y < rows; y++) {
			for (x = 0; x < cols >> 1; x++) {
				int x2 = cols - 1 - x;
				int a = (y * stride + x) / 2 * 3, b = (y * stride + x2) / 2 * 3;
				int c;

				for (i = 0; i < ARRAY_SIZE(luts); i++)
					for (c = 0; c < 3; c++)
						tisp_lsc_lut_mirror_exchange(luts[i], a + c, b + c, x & 1, x2 & 1);
			}
		}
	}

	lsc_api_flag = 1;
	lsc_force_update_flag = 1;
	tisp_lsc_write_lut_datas();
	lsc_api_flag = 0;
	last_status_flip_en = flip;
	last_status_mirror_en = mirror;
	return 0;
}
