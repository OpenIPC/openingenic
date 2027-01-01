/*
 * T23 input correction (GIB): black level and digital gain, and removal of
 * the infrared part from the colours of an RGB-IR sensor (DEIR).
 *
 * The values are per sensor; tisp_gib_all_reg_cfg() writes one sensor's before
 * each of its pictures.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"
#include "tiziano-table.h"

/* registers */
#define GIB_DGAIN_RG		0x1030
#define GIB_DGAIN_BIR		0x1034
#define GIB_LIMIT		0x1038
#define GIB_CONFIG		0x103c
#define GIB_BLC0		0x1060
#define GIB_BLC1		0x1064
#define GIB_BLC2		0x1068
#define GIB_DEIR		0x106c
#define GIB_UPDATE		0x1070	/* 1: take the new values with the next frame */
#define DEIR_CURVE_R		0x80000
#define DEIR_CURVE_G		0x80080
#define DEIR_CURVE_B		0x80100

#define GAIN_NODES		9
#define DEIR_POINTS		33

enum { CH_R, CH_GR, CH_GB, CH_B, CH_IR, CH_NUM };

/* fields of the tuning file's GIB configuration */
enum {
	CFG_LINE, CFG_BIT10, CFG_DEIR_BIT3, CFG_DEIR_EN, CFG_BIT14, CFG_DEIR_BIT0,
	CFG_BIT8, CFG_HIGH, CFG_BIT2, CFG_BIT4, CFG_LIMIT0, CFG_LIMIT1, CFG_NUM
};

u32 tiziano_gib_config_line[TISP_SENSORS][CFG_NUM] = {
	[0 ... TISP_SENSORS - 1] = { 1, 1, 0, 0, 1, 0, 0, 0, 0, 3, 4095, 4095 }
};
u32 tiziano_gib_r_g_linear[TISP_SENSORS][2] = { [0 ... TISP_SENSORS - 1] = { 1024, 1024 } };
u32 tiziano_gib_b_ir_linear[TISP_SENSORS][2] = { [0 ... TISP_SENSORS - 1] = { 1024, 1024 } };
u32 tiziano_gib_deirm_blc_r_linear[TISP_SENSORS][GAIN_NODES] = {
	[0 ... TISP_SENSORS - 1] = { 253, 254, 256, 258, 258, 258, 258, 258, 258 }
};
u32 tiziano_gib_deirm_blc_gr_linear[TISP_SENSORS][GAIN_NODES] = {
	[0 ... TISP_SENSORS - 1] = { 253, 254, 256, 258, 259, 259, 259, 259, 259 }
};
u32 tiziano_gib_deirm_blc_gb_linear[TISP_SENSORS][GAIN_NODES] = {
	[0 ... TISP_SENSORS - 1] = { 253, 254, 254, 257, 257, 257, 257, 257, 257 }
};
u32 tiziano_gib_deirm_blc_b_linear[TISP_SENSORS][GAIN_NODES] = {
	[0 ... TISP_SENSORS - 1] = { 253, 254, 254, 257, 256, 256, 256, 256, 256 }
};
u32 tiziano_gib_deirm_blc_ir_linear[TISP_SENSORS][GAIN_NODES] = {
	[0 ... TISP_SENSORS - 1] = { 65, 63, 67, 66, 63, 63, 63, 63, 63 }
};
u32 gib_ir_point[TISP_SENSORS][4] = {	/* IR levels between the DEIR curves */
	[0 ... TISP_SENSORS - 1] = { 5, 50, 51, 128 }
};
u32 gib_ir_reser[TISP_SENSORS][15];
u32 tiziano_gib_deir_r_h[TISP_SENSORS][DEIR_POINTS];
u32 tiziano_gib_deir_g_h[TISP_SENSORS][DEIR_POINTS];
u32 tiziano_gib_deir_b_h[TISP_SENSORS][DEIR_POINTS];
u32 tiziano_gib_deir_r_m[TISP_SENSORS][DEIR_POINTS] = { [0 ... TISP_SENSORS - 1] = {
	0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960, 1024, 1088, 1152,
	1216, 1280, 1344, 1408, 1472, 1536, 1600, 1664, 1728, 1792, 1856, 1920, 1984, 2048,
} };
u32 tiziano_gib_deir_g_m[TISP_SENSORS][DEIR_POINTS] = { [0 ... TISP_SENSORS - 1] = {
	0, 90, 179, 269, 358, 448, 538, 627, 717, 806, 896, 986, 1075, 1165, 1254, 1344, 1434, 1523, 1613,
	1702, 1792, 1882, 1971, 2061, 2150, 2240, 2330, 2419, 2509, 2598, 2688, 2778, 2867,
} };
u32 tiziano_gib_deir_b_m[TISP_SENSORS][DEIR_POINTS] = { [0 ... TISP_SENSORS - 1] = {
	0, 115, 230, 346, 461, 576, 691, 806, 922, 1037, 1152, 1267, 1382, 1498, 1613, 1728, 1843, 1958,
	2074, 2189, 2304, 2419, 2534, 2650, 2765, 2880, 2995, 3110, 3226, 3341, 3456, 3571, 3686,
} };
u32 tiziano_gib_deir_r_l[TISP_SENSORS][DEIR_POINTS];
u32 tiziano_gib_deir_g_l[TISP_SENSORS][DEIR_POINTS];
u32 tiziano_gib_deir_b_l[TISP_SENSORS][DEIR_POINTS];
u32 tiziano_gib_deir_matrix_h[TISP_SENSORS][15];
u32 tiziano_gib_deir_matrix_m[TISP_SENSORS][15];
u32 tiziano_gib_deir_matrix_l[TISP_SENSORS][15];
u32 gib_ir_value[TISP_SENSORS][2] = {	/* the current one, and that of the last DEIR update */
	[0 ... TISP_SENSORS - 1] = { 45, 45 }
};
u32 gib_ir_mode[TISP_SENSORS][2] = {	/* automatic update, and the least change that causes one */
	[0 ... TISP_SENSORS - 1] = { 1, 0 }
};

u32 bayer_type_value[TISP_SENSORS];	/* order of the sensor's colour filters */
u32 blc_val[TISP_SENSORS][5];		/* fields of GIB_BLC0 to GIB_BLC2, the lower half first */
u32 gib_init_flag[TISP_SENSORS];

static u32 tisp_gib_blc_ag[TISP_SENSORS];
static u32 trig_set_deir[TISP_SENSORS];

static const struct tiz_param gib_params[] = {
	TIZ_PARAM(tiziano_gib_config_line),
	TIZ_PARAM(tiziano_gib_r_g_linear),
	TIZ_PARAM(tiziano_gib_b_ir_linear),
	TIZ_PARAM(tiziano_gib_deirm_blc_r_linear),
	TIZ_PARAM(tiziano_gib_deirm_blc_gr_linear),
	TIZ_PARAM(tiziano_gib_deirm_blc_gb_linear),
	TIZ_PARAM(tiziano_gib_deirm_blc_b_linear),
	TIZ_PARAM(tiziano_gib_deirm_blc_ir_linear),
	TIZ_PARAM(gib_ir_point),
	TIZ_PARAM(gib_ir_reser),
	TIZ_PARAM(tiziano_gib_deir_r_h),
	TIZ_PARAM(tiziano_gib_deir_g_h),
	TIZ_PARAM(tiziano_gib_deir_b_h),
	TIZ_PARAM(tiziano_gib_deir_r_m),
	TIZ_PARAM(tiziano_gib_deir_g_m),
	TIZ_PARAM(tiziano_gib_deir_b_m),
	TIZ_PARAM(tiziano_gib_deir_r_l),
	TIZ_PARAM(tiziano_gib_deir_g_l),
	TIZ_PARAM(tiziano_gib_deir_b_l),
	TIZ_PARAM(tiziano_gib_deir_matrix_h),
	TIZ_PARAM(tiziano_gib_deir_matrix_m),
	TIZ_PARAM(tiziano_gib_deir_matrix_l),
};

static const struct tiz_module gib_module = {
	.offset = offsetof(struct tisp_tuning, gib_config_line),
	.param = gib_params,
	.param_num = ARRAY_SIZE(gib_params),
};

void system_reg_write_gib(int update, u32 reg, u32 value)
{
	if (update == 1)
		system_reg_write(GIB_UPDATE, 1);
	system_reg_write(reg, value);
}

/* The channel that each black level field belongs to, by filter order. 4-7 are not used. */
static const u8 gib_blc_order[24][5] = {
	[ 0] = { CH_R, CH_GR, CH_GB, CH_B, CH_IR },
	[ 1] = { CH_B, CH_GB, CH_GR, CH_R, CH_IR },
	[ 2] = { CH_GR, CH_R, CH_B, CH_GB, CH_IR },
	[ 3] = { CH_GB, CH_B, CH_R, CH_GR, CH_IR },
	[ 8] = { CH_R, CH_GR, CH_IR, CH_B, CH_GB },
	[ 9] = { CH_B, CH_GB, CH_IR, CH_R, CH_GR },
	[10] = { CH_R, CH_IR, CH_GB, CH_B, CH_GR },
	[11] = { CH_B, CH_IR, CH_GR, CH_R, CH_GB },
	[12] = { CH_GR, CH_R, CH_B, CH_IR, CH_GB },
	[13] = { CH_GB, CH_B, CH_R, CH_IR, CH_GR },
	[14] = { CH_IR, CH_R, CH_B, CH_GB, CH_GR },
	[15] = { CH_IR, CH_B, CH_R, CH_GR, CH_GB },
	[16] = { CH_R, CH_GR, CH_GB, CH_IR, CH_B },
	[17] = { CH_B, CH_GB, CH_GR, CH_IR, CH_R },
	[18] = { CH_GR, CH_R, CH_IR, CH_GB, CH_B },
	[19] = { CH_GB, CH_B, CH_IR, CH_GR, CH_R },
	[20] = { CH_GB, CH_IR, CH_R, CH_GR, CH_B },
	[21] = { CH_GR, CH_IR, CH_B, CH_GB, CH_R },
	[22] = { CH_IR, CH_GB, CH_GR, CH_R, CH_B },
	[23] = { CH_IR, CH_GR, CH_GB, CH_B, CH_R },
};

/* black levels for an analog gain (log2, 16 bit fraction) */
int tisp_gib_gain_interpolation(u8 vi, u32 again)
{
	u32 blc[CH_NUM];
	u32 i = again >> 16, frac = again & 0xffff, cfa;

	blc[CH_R] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_r_linear[vi]);
	blc[CH_GR] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_gr_linear[vi]);
	blc[CH_GB] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_gb_linear[vi]);
	blc[CH_B] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_b_linear[vi]);
	blc[CH_IR] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_ir_linear[vi]);

	cfa = bayer_type_value[vi];
	if (cfa < 4 || (cfa >= 8 && cfa < 24)) {
		for (i = 0; i < 5; i++)
			blc_val[vi][i] = blc[gib_blc_order[cfa][i]];
	} else {
		isp_printf(ISP_ERROR_LEVEL, "gib byper error!!!\n");
	}

	tisp_gib_blc_ag[vi] = again;
	return 0;
}

int tiziano_gib_lut_parameter(u8 vi)
{
	const u32 *c = tiziano_gib_config_line[vi];
	const u32 *rg = tiziano_gib_r_g_linear[vi], *bir = tiziano_gib_b_ir_linear[vi];

	system_reg_write(GIB_LIMIT, c[CFG_LIMIT1] << 16 | c[CFG_LIMIT0]);
	system_reg_write(GIB_CONFIG, c[CFG_HIGH] << 16 | c[CFG_BIT14] << 14 | c[CFG_LINE] << 12 |
			 c[CFG_BIT10] << 10 | c[CFG_BIT8] << 8 | c[CFG_BIT4] << 4 | c[CFG_BIT2] << 2);
	system_reg_write_gib(1, GIB_DEIR, c[CFG_DEIR_EN] << 16 | c[CFG_DEIR_BIT3] << 3 | c[CFG_DEIR_BIT0]);
	tisp_gib_gain_interpolation(vi, tisp_gib_blc_ag[vi]);
	/* from then on the digital gains belong to AE and AWB */
	if (!gib_init_flag[vi]) {
		system_reg_write_gib(1, GIB_DGAIN_RG, rg[1] << 16 | rg[0]);
		system_reg_write_gib(1, GIB_DGAIN_BIR, bir[1] << 16 | bir[0]);
		gib_init_flag[vi] = 1;
	}
	return 0;
}

int tiziano_gib_params_refresh(u8 vi)
{
	tiz_param_load(&gib_module, vi, TIZ_LOAD_ALL);
	return 0;
}

/* the removal of infrared is off whatever the tuning file says; the tuning tool can turn it on */
int tiziano_gib_dn_params_refresh(u8 vi)
{
	tiziano_gib_params_refresh(vi);
	tiziano_gib_config_line[vi][CFG_DEIR_EN] = 0;
	tiziano_gib_lut_parameter(vi);
	return 0;
}

void tiziano_gib_deir_reg(u8 vi, const u32 *r, const u32 *g, const u32 *b)
{
	int i;

	for (i = 0; i < DEIR_POINTS - 1; i++) {
		system_reg_write(DEIR_CURVE_R + i * 4, r[i + 1] << 12 | r[i]);
		system_reg_write(DEIR_CURVE_G + i * 4, g[i + 1] << 12 | g[i]);
		system_reg_write(DEIR_CURVE_B + i * 4, b[i + 1] << 12 | b[i]);
	}
}

/* dst = the curve between lo (at x0) and hi (at x1) for x */
void tiziano_gib_deir_interpolate(u8 vi, u32 *dst, u32 x, u32 x1, u32 x0, const u32 *hi, const u32 *lo)
{
	u32 d = x1 + (x1 == x0) - x0;
	int i;

	for (i = 0; i < DEIR_POINTS; i++)
		dst[i] = (lo[i] * d + (hi[i] - lo[i]) * (x - x0)) / d;
}

/*
 * Loads the curves for an IR level. There are three sets, high, middle and
 * low, each good for a range of levels; between two ranges they are mixed.
 */
void tiziano_gib_deir_ir_interpolation(u8 vi, u32 ir)
{
	static u32 deir_flag, deir_flag_last;	/* for both sensors together */
	static u32 r[DEIR_POINTS], g[DEIR_POINTS], b[DEIR_POINTS];
	u32 p[ARRAY_SIZE(gib_ir_point[vi])];

	/* the tuning tool may change them meanwhile */
	memcpy(p, gib_ir_point[vi], sizeof(p));
	if (ir > p[3])
		deir_flag = 0;
	else if (ir > p[2])
		deir_flag = 1;
	else if (ir > p[1])
		deir_flag = 2;
	else if (ir > p[0])
		deir_flag = 3;
	else
		deir_flag = 4;

	/* the pure sets need no second write */
	if (!(deir_flag & 1) && deir_flag == deir_flag_last)
		return;
	deir_flag_last = deir_flag;

	switch (deir_flag) {
	case 0:
		tiziano_gib_deir_reg(vi, tiziano_gib_deir_r_h[vi], tiziano_gib_deir_g_h[vi], tiziano_gib_deir_b_h[vi]);
		break;
	case 1:
		tiziano_gib_deir_interpolate(vi, r, ir, p[3], p[2], tiziano_gib_deir_r_h[vi], tiziano_gib_deir_r_m[vi]);
		tiziano_gib_deir_interpolate(vi, g, ir, p[3], p[2], tiziano_gib_deir_g_h[vi], tiziano_gib_deir_g_m[vi]);
		tiziano_gib_deir_interpolate(vi, b, ir, p[3], p[2], tiziano_gib_deir_b_h[vi], tiziano_gib_deir_b_m[vi]);
		tiziano_gib_deir_reg(vi, r, g, b);
		break;
	case 2:
		tiziano_gib_deir_reg(vi, tiziano_gib_deir_r_m[vi], tiziano_gib_deir_g_m[vi], tiziano_gib_deir_b_m[vi]);
		break;
	case 3:
		tiziano_gib_deir_interpolate(vi, r, ir, p[1], p[0], tiziano_gib_deir_r_m[vi], tiziano_gib_deir_r_l[vi]);
		tiziano_gib_deir_interpolate(vi, g, ir, p[1], p[0], tiziano_gib_deir_g_m[vi], tiziano_gib_deir_g_l[vi]);
		tiziano_gib_deir_interpolate(vi, b, ir, p[1], p[0], tiziano_gib_deir_b_m[vi], tiziano_gib_deir_b_l[vi]);
		tiziano_gib_deir_reg(vi, r, g, b);
		break;
	case 4:
		tiziano_gib_deir_reg(vi, tiziano_gib_deir_r_l[vi], tiziano_gib_deir_g_l[vi], tiziano_gib_deir_b_l[vi]);
		break;
	}
}

int tisp_gib_deir_ir_update(u8 vi, u64 val)
{
	u32 ir = val;
	u32 last = gib_ir_value[vi][1];

	gib_ir_value[vi][0] = ir;
	if (tiziano_gib_config_line[vi][CFG_DEIR_EN] != 1 || gib_ir_mode[vi][0] != 1)
		return 0;
	if ((ir > last ? ir - last : last - ir) > gib_ir_mode[vi][1] || trig_set_deir[vi] == 1) {
		trig_set_deir[vi] = 0;
		tiziano_gib_deir_ir_interpolation(vi, ir);
		gib_ir_value[vi][1] = gib_ir_value[vi][0];
	}
	return 0;
}

int tisp_gib_all_reg_cfg(u8 vi)
{
	const u32 *v = blc_val[vi];

	system_reg_write_gib(1, GIB_BLC0, v[0]);
	system_reg_write_gib(1, GIB_BLC1, v[2] << 16 | v[1]);
	system_reg_write_gib(1, GIB_BLC2, v[4] << 16 | v[3]);
	tiziano_gib_lut_parameter(vi);
	tiziano_gib_deir_reg(vi, tiziano_gib_deir_r_m[vi], tiziano_gib_deir_g_m[vi], tiziano_gib_deir_b_m[vi]);
	return 0;
}

int tisp_gib_init(u8 vi, u32 bayer)
{
	bayer_type_value[vi] = bayer;
	tiziano_gib_dn_params_refresh(vi);
	tiziano_gib_deir_reg(vi, tiziano_gib_deir_r_m[vi], tiziano_gib_deir_g_m[vi], tiziano_gib_deir_b_m[vi]);
	return 0;
}

int tisp_gib_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&gib_module, vi, buf, size);
}

int tisp_gib_param_array_set(u8 vi, void *buf)
{
	tiz_param_set(&gib_module, vi, buf);
	tiziano_gib_lut_parameter(vi);
	trig_set_deir[vi] = 1;
	return 0;
}
