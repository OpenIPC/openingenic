/*
 * T23 lens shading correction: a grid of gains for each colour, made of the
 * tables for up to three kinds of light by the colour temperature, and
 * weakened at high gain.
 *
 * All of it is per sensor; tisp_lsc_set_all_reg_cfg() writes one sensor's grid
 * before each of its pictures.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"
#include "tiziano-table.h"

#define LSC_MESH_SIZE		0x3800
#define LSC_MESH_CONFIG		0x3804
#define LSC_LUT			0x28000	/* 16 bytes per 3 table words */

/*
 * A table word has two 12 bit gains: of two horizontal neighbours, the first
 * one in the low half. Three words in a row are for the three colours.
 */
#define LSC_LUT_WORDS		2047
#define GAIN_NODES		9
#define CT_HYSTERESIS		4

static u32 lsc_lut_num[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 1953 };	/* words of a table in use */
static u32 lsc_mesh_scale[TISP_SENSORS];	/* gain format: 1.0 is 2048 >> scale */
static u32 lsc_lut_stride[TISP_SENSORS] = { 21, 16 };
/* of a grid cell, horizontal and vertical */
static int lsc_mesh_size[TISP_SENSORS][2] = { { 48, 36 }, { 64, 36 } };
static u32 lsc_ct_points[TISP_SENSORS][4] = {
	[0 ... TISP_SENSORS - 1] = { 2986, 3615, 4015, 5058 }
};
static u32 lsc_a_lut[TISP_SENSORS][LSC_LUT_WORDS];	/* warm light, up to lsc_ct_points[0] */
static u32 lsc_t_lut[TISP_SENSORS][LSC_LUT_WORDS];	/* between points 1 and 2 */
static u32 lsc_d_lut[TISP_SENSORS][LSC_LUT_WORDS];	/* daylight, from point 3 */
/* strength by gain, 4096 is full */
static u32 lsc_mesh_str[TISP_SENSORS][GAIN_NODES] = {
	[0 ... TISP_SENSORS - 1] = { [0 ... GAIN_NODES - 1] = 4095 }
};
static u32 lsc_mesh_str_wdr[TISP_SENSORS][GAIN_NODES] = {	/* not used */
	[0 ... TISP_SENSORS - 1] = { [0 ... GAIN_NODES - 1] = 4095 }
};
static u32 lsc_mean_en[TISP_SENSORS];

static const struct tiz_param lsc_params[] = {
	TIZ_PARAM(lsc_lut_num),
	TIZ_PARAM(lsc_mesh_scale),
	TIZ_PARAM(lsc_lut_stride),
	TIZ_PARAM(lsc_mesh_size),
	TIZ_PARAM(lsc_ct_points),
	TIZ_PARAM(lsc_a_lut),
	TIZ_PARAM(lsc_t_lut),
	TIZ_PARAM(lsc_d_lut),
	TIZ_PARAM(lsc_mesh_str),
	TIZ_PARAM(lsc_mesh_str_wdr),
	TIZ_PARAM(lsc_mean_en),
};

/* what the tuning tool gets, and sets as part 0; it sets the tables as parts 1 to 3 */
static const struct tiz_param lsc_tool_params[] = {
	TIZ_PARAM(lsc_lut_num),
	TIZ_PARAM(lsc_mesh_scale),
	TIZ_PARAM(lsc_lut_stride),
	TIZ_PARAM(lsc_mesh_size),
	TIZ_PARAM(lsc_ct_points),
	TIZ_PARAM(lsc_mesh_str),
	TIZ_PARAM(lsc_mesh_str_wdr),
	TIZ_PARAM(lsc_mean_en),
};

static const struct tiz_module lsc_module = {
	.offset = offsetof(struct tisp_tuning, lsc_lut_num),
	.param = lsc_params,
	.param_num = ARRAY_SIZE(lsc_params),
};

static const struct tiz_module lsc_tool_module = {
	.param = lsc_tool_params,
	.param_num = ARRAY_SIZE(lsc_tool_params),
};

static u32 lsc_final_lut[TISP_SENSORS][LSC_LUT_WORDS];

static u32 lsc_ct_curr[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 5000 };
static u32 lsc_ct_last[TISP_SENSORS];
/* 0, 2, 4: one table; 1, 3: a mix of two */
static u32 lsc_ct_part_curr[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 3 };
static u32 lsc_ct_part_last[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 5 };	/* 5: none yet */
static u32 lsc_gain_curr[TISP_SENSORS];
static int lsc_curr_str[TISP_SENSORS];
static int lsc_last_str[TISP_SENSORS];

static u8 lsc_ct_update_flag[TISP_SENSORS];
static u8 lsc_gain_update_flag[TISP_SENSORS];
static u8 lsc_force_update_flag[TISP_SENSORS] = { [0 ... TISP_SENSORS - 1] = 1 };
static u8 lsc_api_flag[TISP_SENSORS];

/* there is no WDR mode */
void tisp_lsc_wdr_en(u8 vi, int en)
{
}

int tisp_lsc_ct_update(u8 vi, u64 ct)
{
	lsc_ct_curr[vi] = ct;
	return 0;
}

int tisp_lsc_gain_update(u8 vi, u64 gain)
{
	lsc_gain_curr[vi] = gain;
	return 0;
}

int tiziano_lsc_params_refresh(u8 vi)
{
	tiz_param_load(&lsc_module, vi, TIZ_LOAD_ALL);
	return 0;
}

int tiziano_lsc_dn_params_refresh(u8 vi)
{
	tiziano_lsc_params_refresh(vi);
	lsc_force_update_flag[vi] = 1;
	return 0;
}

int tisp_lsc_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&lsc_tool_module, vi, buf, size);
}

/* does the colour temperature need other tables than the last time? */
int tisp_lsc_judge_ct_update_flag(u8 vi)
{
	u32 part;

	if (lsc_ct_update_flag[vi] == 1)
		return 0;

	for (part = 0; part < 4 && lsc_ct_curr[vi] > lsc_ct_points[vi][part]; part++)
		;
	lsc_ct_part_curr[vi] = part;

	if (part == lsc_ct_part_last[vi]) {
		if (!(part & 1)) {
			lsc_ct_last[vi] = lsc_ct_curr[vi];
			return 0;
		}
		if (lsc_ct_curr[vi] > lsc_ct_last[vi] ? lsc_ct_curr[vi] < lsc_ct_last[vi] + CT_HYSTERESIS :
						lsc_ct_last[vi] < lsc_ct_curr[vi] + CT_HYSTERESIS)
			return 0;
	}
	lsc_ct_part_last[vi] = part;
	lsc_ct_last[vi] = lsc_ct_curr[vi];
	return 1;
}

int tisp_lsc_judge_gain_update_flag(u8 vi)
{
	if (lsc_gain_update_flag[vi] == 1)
		return 0;

	lsc_curr_str[vi] = tisp_simple_intp(lsc_gain_curr[vi] >> 16, lsc_gain_curr[vi] & 0xffff, lsc_mesh_str[vi]);
	if (lsc_curr_str[vi] == lsc_last_str[vi])
		return 0;
	lsc_last_str[vi] = lsc_curr_str[vi];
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

static void lsc_mix_luts(u8 vi, const u32 *a, const u32 *b, const u32 *points)
{
	u32 w = (lsc_ct_curr[vi] - points[0]) * 4096 / (points[1] - points[0]);
	/* the tables have no more words than this */
	u32 i, n = min_t(u32, lsc_lut_num[vi], LSC_LUT_WORDS);

	for (i = 0; i < n; i++)
		lsc_final_lut[vi][i] = lsc_clamp(lsc_blend((int)a[i] >> 12, (int)b[i] >> 12, w)) << 12 |
				   lsc_clamp(lsc_blend(a[i] & 0xfff, b[i] & 0xfff, w));
}

/* brings the grid up to date if something changed */
int tisp_lsc_write_lut_datas(u8 vi)
{
	/* the tables have no more words than this */
	u32 i, j, n = min_t(u32, lsc_lut_num[vi], LSC_LUT_WORDS);
	int one;

	if (!lsc_api_flag[vi]) {
		lsc_ct_update_flag[vi] = tisp_lsc_judge_ct_update_flag(vi);
		lsc_gain_update_flag[vi] = tisp_lsc_judge_gain_update_flag(vi);
	}

	if (lsc_ct_update_flag[vi] == 1 || lsc_force_update_flag[vi] == 1 || lsc_api_flag[vi] == 1) {
		switch (lsc_ct_part_curr[vi]) {
		case 0:
			memcpy(lsc_final_lut[vi], lsc_a_lut[vi], sizeof(lsc_a_lut[vi]));
			break;
		case 1:
			lsc_mix_luts(vi, lsc_a_lut[vi], lsc_t_lut[vi], &lsc_ct_points[vi][0]);
			break;
		case 2:
			memcpy(lsc_final_lut[vi], lsc_t_lut[vi], sizeof(lsc_t_lut[vi]));
			break;
		case 3:
			lsc_mix_luts(vi, lsc_t_lut[vi], lsc_d_lut[vi], &lsc_ct_points[vi][2]);
			break;
		default:
			memcpy(lsc_final_lut[vi], lsc_d_lut[vi], sizeof(lsc_d_lut[vi]));
			break;
		}
	}

	one = lsc_mesh_scale[vi] < 3 ? 2048 >> lsc_mesh_scale[vi] : 256;
	if (lsc_gain_update_flag[vi] == 1 || lsc_ct_update_flag[vi] == 1 ||
	    lsc_force_update_flag[vi] == 1 || lsc_api_flag[vi] == 1) {
		for (i = 0; i * 3 < n; i++) {
			for (j = 0; j < 3; j++) {
				/* the last group is not full */
				u32 k = i * 3 + j, v = k < LSC_LUT_WORDS ? lsc_final_lut[vi][k] : 0;

				system_reg_write(LSC_LUT + i * 16 + j * 4,
						 lsc_clamp(lsc_blend(one, v >> 12, lsc_curr_str[vi])) << 12 |
						 lsc_clamp(lsc_blend(one, v & 0xfff, lsc_curr_str[vi])));
			}
		}
		/* the fourth word of a group makes the hardware take the table */
		system_reg_write(LSC_LUT + 12, 0);
	}

	if (!lsc_api_flag[vi]) {
		lsc_ct_update_flag[vi] = 0;
		lsc_gain_update_flag[vi] = 0;
		lsc_force_update_flag[vi] = 0;
	}
	return 0;
}

/* the next tisp_lsc_write_lut_datas() after a change of parameters judges anew */
static void lsc_forget_last(u8 vi)
{
	lsc_ct_part_last[vi] = 5;
	lsc_last_str[vi] = 0;
}

int tisp_lsc_init(u8 vi)
{
	tiziano_lsc_params_refresh(vi);
	lsc_forget_last(vi);
	lsc_force_update_flag[vi] = 1;
	return 0;
}

int tisp_lsc_set_all_reg_cfg(u8 vi)
{
	system_reg_write(LSC_MESH_SIZE, lsc_mesh_size[vi][1] << 16 | lsc_mesh_size[vi][0]);
	system_reg_write(LSC_MESH_CONFIG, lsc_lut_stride[vi] << 16 | lsc_mean_en[vi] << 15 | lsc_mesh_scale[vi]);
	lsc_force_update_flag[vi] = 1;
	return tisp_lsc_write_lut_datas(vi);
}

/* part 0: all but the tables, 1 to 3: one of them */
int tisp_lsc_param_array_set(u8 vi, void *buf, u16 part)
{
	u32 *const luts[] = { lsc_a_lut[vi], lsc_t_lut[vi], lsc_d_lut[vi] };

	if (part == 0)
		tiz_param_set(&lsc_tool_module, vi, buf);
	else if (part <= ARRAY_SIZE(luts))
		memcpy(luts[part - 1], buf, LSC_LUT_WORDS * sizeof(u32));
	lsc_forget_last(vi);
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
 * Turns the tables over for an image of this size: each call that asks for it
 * does, whatever the last one did.
 */
int tisp_lsc_mirror_flip(u8 vi, int width, int height, int flip, int mirror)
{
	u32 *const luts[] = { lsc_a_lut[vi], lsc_t_lut[vi], lsc_d_lut[vi] };
	int rows, cols, stride, i, x, y;

	/* the parameters can hold anything */
	if (!lsc_mesh_size[vi][0] || !lsc_mesh_size[vi][1])
		return -EINVAL;

	rows = height / lsc_mesh_size[vi][1] + 1 + (height % lsc_mesh_size[vi][1] > 0);
	cols = width / lsc_mesh_size[vi][0] + 1 + (width % lsc_mesh_size[vi][0] > 0);
	stride = cols + (cols & 1);
	/* a grid that the tables can't hold; the original wrote past their end */
	if (rows <= 0 || cols <= 0 || rows > LSC_LUT_WORDS || stride > LSC_LUT_WORDS ||
	    rows * stride / 2 * 3 > LSC_LUT_WORDS)
		return -EINVAL;

	if (flip == 1)
		for (i = 0; i < ARRAY_SIZE(luts); i++)
			tisp_lsc_upside_down_lut(luts[i], rows, stride);

	if (mirror == 1) {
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

	lsc_api_flag[vi] = 1;
	lsc_force_update_flag[vi] = 1;
	tisp_lsc_write_lut_datas(vi);
	lsc_api_flag[vi] = 0;
	return 0;
}
