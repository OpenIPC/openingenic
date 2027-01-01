/*
 * T31 input correction: black level and digital gain of the Bayer (GB) and
 * of the RGB-IR (GIB) path, and removal of the infrared part from the colours
 * of an RGB-IR sensor (DEIR).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"

/* registers */
#define ISP_CFA_PATTERN		0x0008	/* bits 0-4: order of the sensor's colour filters */
#define GB_DGAIN_RG_L		0x1000
#define GB_DGAIN_BIR_L		0x1004
#define GB_DGAIN_SHIFT		0x1008
#define GB_DGAIN_RG_S		0x100c
#define GB_DGAIN_BIR_S		0x1010
#define GB_BLC_MIN_EN		0x1014
#define GB_BLC_LONG		0x1018	/* 3 registers */
#define GB_BLC_SHORT		0x1024	/* 3 registers */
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

/* ---- GIB ---- */

/* fields of the tuning file's GIB configuration */
enum {
	CFG_LINE, CFG_BIT10, CFG_DEIR_BIT3, CFG_DEIR_EN, CFG_BIT14, CFG_DEIR_BIT0,
	CFG_BIT8, CFG_HIGH, CFG_BIT2, CFG_BIT4, CFG_LIMIT0, CFG_LIMIT1, CFG_NUM
};

u32 tiziano_gib_config_line[CFG_NUM] = { 1, 1, 0, 0, 1, 0, 0, 0, 0, 3, 4095, 4095 };
u32 tiziano_gib_r_g_linear[2] = { 1024, 1024 };
u32 tiziano_gib_b_ir_linear[2] = { 1024, 1024 };
u32 tiziano_gib_deirm_blc_r_linear[GAIN_NODES] = { 253, 254, 256, 258, 258, 258, 258, 258, 258 };
u32 tiziano_gib_deirm_blc_gr_linear[GAIN_NODES] = { 253, 254, 256, 258, 259, 259, 259, 259, 259 };
u32 tiziano_gib_deirm_blc_gb_linear[GAIN_NODES] = { 253, 254, 254, 257, 257, 257, 257, 257, 257 };
u32 tiziano_gib_deirm_blc_b_linear[GAIN_NODES] = { 253, 254, 254, 257, 256, 256, 256, 256, 256 };
u32 tiziano_gib_deirm_blc_ir_linear[GAIN_NODES] = { 65, 63, 67, 66, 63, 63, 63, 63, 63 };
u32 gib_ir_point[4] = { 5, 50, 51, 128 };	/* IR levels between the DEIR curves */
u32 gib_ir_reser[15];
u32 tiziano_gib_deir_r_h[DEIR_POINTS];
u32 tiziano_gib_deir_g_h[DEIR_POINTS];
u32 tiziano_gib_deir_b_h[DEIR_POINTS];
u32 tiziano_gib_deir_r_m[DEIR_POINTS] = {
	0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960, 1024, 1088, 1152,
	1216, 1280, 1344, 1408, 1472, 1536, 1600, 1664, 1728, 1792, 1856, 1920, 1984, 2048,
};
u32 tiziano_gib_deir_g_m[DEIR_POINTS] = {
	0, 90, 179, 269, 358, 448, 538, 627, 717, 806, 896, 986, 1075, 1165, 1254, 1344, 1434, 1523, 1613,
	1702, 1792, 1882, 1971, 2061, 2150, 2240, 2330, 2419, 2509, 2598, 2688, 2778, 2867,
};
u32 tiziano_gib_deir_b_m[DEIR_POINTS] = {
	0, 115, 230, 346, 461, 576, 691, 806, 922, 1037, 1152, 1267, 1382, 1498, 1613, 1728, 1843, 1958,
	2074, 2189, 2304, 2419, 2534, 2650, 2765, 2880, 2995, 3110, 3226, 3341, 3456, 3571, 3686,
};
u32 tiziano_gib_deir_r_l[DEIR_POINTS];
u32 tiziano_gib_deir_g_l[DEIR_POINTS];
u32 tiziano_gib_deir_b_l[DEIR_POINTS];
u32 tiziano_gib_deir_matrix_h[15];
u32 tiziano_gib_deir_matrix_m[15];
u32 tiziano_gib_deir_matrix_l[15];
u32 gib_ir_value[2] = { 45, 45 };	/* the current one, and that of the last DEIR update */
u32 gib_ir_mode[2] = { 1, 0 };		/* automatic update, and the least change that causes one */

static u32 tisp_gib_blc_ag;
static u32 trig_set_deir;

static const struct tisp_param gib_params[] = {
	TISP_PARAM(tiziano_gib_config_line),
	TISP_PARAM(tiziano_gib_r_g_linear),
	TISP_PARAM(tiziano_gib_b_ir_linear),
	TISP_PARAM(tiziano_gib_deirm_blc_r_linear),
	TISP_PARAM(tiziano_gib_deirm_blc_gr_linear),
	TISP_PARAM(tiziano_gib_deirm_blc_gb_linear),
	TISP_PARAM(tiziano_gib_deirm_blc_b_linear),
	TISP_PARAM(tiziano_gib_deirm_blc_ir_linear),
	TISP_PARAM(gib_ir_point),
	TISP_PARAM(gib_ir_reser),
	TISP_PARAM(tiziano_gib_deir_r_h),
	TISP_PARAM(tiziano_gib_deir_g_h),
	TISP_PARAM(tiziano_gib_deir_b_h),
	TISP_PARAM(tiziano_gib_deir_r_m),
	TISP_PARAM(tiziano_gib_deir_g_m),
	TISP_PARAM(tiziano_gib_deir_b_m),
	TISP_PARAM(tiziano_gib_deir_r_l),
	TISP_PARAM(tiziano_gib_deir_g_l),
	TISP_PARAM(tiziano_gib_deir_b_l),
	TISP_PARAM(tiziano_gib_deir_matrix_h),
	TISP_PARAM(tiziano_gib_deir_matrix_m),
	TISP_PARAM(tiziano_gib_deir_matrix_l),
};

void system_reg_write_gib(int update, u32 reg, u32 value)
{
	if (update == 1)
		system_reg_write(GIB_UPDATE, 1);
	system_reg_write(reg, value);
}

/* The channel that each black level field belongs to, by filter order. 4-7 are not used. */
static const u8 gib_blc_order[24][5] = {
	[ 0] = { CH_R, CH_GB, CH_GR, CH_IR, CH_B },
	[ 1] = { CH_B, CH_GR, CH_GB, CH_IR, CH_R },
	[ 2] = { CH_GR, CH_B, CH_R, CH_IR, CH_GB },
	[ 3] = { CH_GB, CH_R, CH_B, CH_IR, CH_GR },
	[ 8] = { CH_R, CH_IR, CH_GR, CH_GB, CH_B },
	[ 9] = { CH_B, CH_IR, CH_GB, CH_GR, CH_R },
	[10] = { CH_R, CH_GB, CH_IR, CH_GR, CH_B },
	[11] = { CH_B, CH_GR, CH_IR, CH_GB, CH_R },
	[12] = { CH_GR, CH_B, CH_R, CH_GB, CH_IR },
	[13] = { CH_GB, CH_R, CH_B, CH_GR, CH_IR },
	[14] = { CH_IR, CH_B, CH_R, CH_GR, CH_GB },
	[15] = { CH_IR, CH_R, CH_B, CH_GB, CH_GR },
	[16] = { CH_R, CH_GB, CH_GR, CH_B, CH_IR },
	[17] = { CH_B, CH_GR, CH_GB, CH_R, CH_IR },
	[18] = { CH_GR, CH_IR, CH_R, CH_B, CH_GB },
	[19] = { CH_GB, CH_IR, CH_B, CH_R, CH_GR },
	[20] = { CH_GB, CH_R, CH_IR, CH_B, CH_GR },
	[21] = { CH_GR, CH_B, CH_IR, CH_R, CH_GB },
	[22] = { CH_IR, CH_GR, CH_GB, CH_B, CH_R },
	[23] = { CH_IR, CH_GB, CH_GR, CH_R, CH_B },
};

/* black levels for an analog gain (log2, 16 bit fraction) */
int tisp_gib_gain_interpolation(u32 again)
{
	u32 blc[CH_NUM], v[5] = { 0 };
	u32 i = again >> 16, frac = again & 0xffff, cfa;

	blc[CH_R] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_r_linear);
	blc[CH_GR] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_gr_linear);
	blc[CH_GB] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_gb_linear);
	blc[CH_B] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_b_linear);
	blc[CH_IR] = tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_ir_linear);

	cfa = system_reg_read(ISP_CFA_PATTERN) & 0x1f;
	if (cfa < 4 || (cfa >= 8 && cfa < 24)) {
		for (i = 0; i < 5; i++)
			v[i] = blc[gib_blc_order[cfa][i]];
	} else {
		isp_printf(ISP_ERROR_LEVEL, "gib byper error!!!\n");
	}

	system_reg_write_gib(1, GIB_BLC0, v[0]);
	system_reg_write_gib(1, GIB_BLC1, v[1] << 16 | v[2]);
	system_reg_write_gib(1, GIB_BLC2, v[3] << 16 | v[4]);
	tisp_gib_blc_ag = again;
	return 0;
}

int tiziano_gib_lut_parameter(void)
{
	static int init;
	const u32 *c = tiziano_gib_config_line;

	system_reg_write(GIB_LIMIT, c[CFG_LIMIT1] << 16 | c[CFG_LIMIT0]);
	system_reg_write(GIB_CONFIG, c[CFG_HIGH] << 16 | c[CFG_BIT14] << 14 | c[CFG_LINE] << 12 |
			 c[CFG_BIT10] << 10 | c[CFG_BIT8] << 8 | c[CFG_BIT4] << 4 | c[CFG_BIT2] << 2);
	system_reg_write_gib(1, GIB_DEIR, c[CFG_DEIR_EN] << 16 | c[CFG_DEIR_BIT3] << 3 | c[CFG_DEIR_BIT0]);
	tisp_gib_gain_interpolation(tisp_gib_blc_ag);
	/* from then on the digital gains belong to AE and AWB */
	if (!init) {
		system_reg_write_gib(1, GIB_DGAIN_RG, tiziano_gib_r_g_linear[1] << 16 | tiziano_gib_r_g_linear[0]);
		system_reg_write_gib(1, GIB_DGAIN_BIR, tiziano_gib_b_ir_linear[1] << 16 | tiziano_gib_b_ir_linear[0]);
		init = 1;
	}
	return 0;
}

int tiziano_gib_params_refresh(void)
{
	tisp_params_load(gib_params, ARRAY_SIZE(gib_params), &tparams.cur.gib_config_line);
	return 0;
}

/* there is infrared to remove by day only: at night the IR light is wanted */
int tiziano_gib_dn_params_refresh(void)
{
	tiziano_gib_params_refresh();
	tiziano_gib_config_line[CFG_DEIR_EN] = deir_en == 1 && day_night == 0;
	tiziano_gib_lut_parameter();
	return 0;
}

void tiziano_gib_deir_reg(const u32 *r, const u32 *g, const u32 *b)
{
	int i;

	for (i = 0; i < DEIR_POINTS - 1; i++) {
		system_reg_write(DEIR_CURVE_R + i * 4, r[i + 1] << 12 | r[i]);
		system_reg_write(DEIR_CURVE_G + i * 4, g[i + 1] << 12 | g[i]);
		system_reg_write(DEIR_CURVE_B + i * 4, b[i + 1] << 12 | b[i]);
	}
}

/* dst = the curve between lo (at x0) and hi (at x1) for x */
void tiziano_gib_deir_interpolate(u32 *dst, u32 x, u32 x1, u32 x0, const u32 *hi, const u32 *lo)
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
void tiziano_gib_deir_ir_interpolation(u32 ir)
{
	static u32 deir_flag, deir_flag_last;
	static u32 r[DEIR_POINTS], g[DEIR_POINTS], b[DEIR_POINTS];
	u32 p[ARRAY_SIZE(gib_ir_point)];

	/* the tuning tool may change them meanwhile */
	memcpy(p, gib_ir_point, sizeof(p));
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
		tiziano_gib_deir_reg(tiziano_gib_deir_r_h, tiziano_gib_deir_g_h, tiziano_gib_deir_b_h);
		break;
	case 1:
		tiziano_gib_deir_interpolate(r, ir, p[3], p[2], tiziano_gib_deir_r_h, tiziano_gib_deir_r_m);
		tiziano_gib_deir_interpolate(g, ir, p[3], p[2], tiziano_gib_deir_g_h, tiziano_gib_deir_g_m);
		tiziano_gib_deir_interpolate(b, ir, p[3], p[2], tiziano_gib_deir_b_h, tiziano_gib_deir_b_m);
		tiziano_gib_deir_reg(r, g, b);
		break;
	case 2:
		tiziano_gib_deir_reg(tiziano_gib_deir_r_m, tiziano_gib_deir_g_m, tiziano_gib_deir_b_m);
		break;
	case 3:
		tiziano_gib_deir_interpolate(r, ir, p[1], p[0], tiziano_gib_deir_r_m, tiziano_gib_deir_r_l);
		tiziano_gib_deir_interpolate(g, ir, p[1], p[0], tiziano_gib_deir_g_m, tiziano_gib_deir_g_l);
		tiziano_gib_deir_interpolate(b, ir, p[1], p[0], tiziano_gib_deir_b_m, tiziano_gib_deir_b_l);
		tiziano_gib_deir_reg(r, g, b);
		break;
	case 4:
		tiziano_gib_deir_reg(tiziano_gib_deir_r_l, tiziano_gib_deir_g_l, tiziano_gib_deir_b_l);
		break;
	}
}

int tisp_gib_deir_ir_update(u32 ir)
{
	u32 last = gib_ir_value[1];

	gib_ir_value[0] = ir;
	if (tiziano_gib_config_line[CFG_DEIR_EN] != 1 || gib_ir_mode[0] != 1)
		return 0;
	if ((ir > last ? ir - last : last - ir) > gib_ir_mode[1] || trig_set_deir == 1) {
		trig_set_deir = 0;
		tiziano_gib_deir_ir_interpolation(ir);
		gib_ir_value[1] = gib_ir_value[0];
	}
	return 0;
}

int tiziano_gib_init(void)
{
	tiziano_gib_dn_params_refresh();
	tiziano_gib_deir_reg(tiziano_gib_deir_r_m, tiziano_gib_deir_g_m, tiziano_gib_deir_b_m);
	return 0;
}

int tisp_gib_param_array_get(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(gib_params, ARRAY_SIZE(gib_params), TISP_ID_gib_config_line, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: gib not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	memcpy(buf, p->data, p->size);
	*size = p->size;
	return 0;
}

int tisp_gib_param_array_set(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(gib_params, ARRAY_SIZE(gib_params), TISP_ID_gib_config_line, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: gib not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	memcpy(p->data, buf, p->size);
	tiziano_gib_lut_parameter();
	trig_set_deir = 1;
	*size = p->size;
	return 0;
}

/* ---- GB ---- */

u32 tisp_gb_dgain_shift[2];		/* long, short exposure */
u32 tisp_gb_dgain_rgbir_l[4] = { 1024, 1024, 1024, 1024 };
u32 tisp_gb_dgain_rgbir_s[4] = { 1024, 1024, 1024, 1024 };
u32 tisp_gb_blc_r[GAIN_NODES] = { 65, 63, 67, 66, 63, 63, 63, 63, 63 };
u32 tisp_gb_blc_gr[GAIN_NODES] = { 65, 63, 67, 66, 63, 63, 63, 63, 63 };
u32 tisp_gb_blc_gb[GAIN_NODES] = { 65, 63, 67, 66, 63, 63, 63, 63, 63 };
u32 tisp_gb_blc_b[GAIN_NODES] = { 65, 63, 67, 66, 63, 63, 63, 63, 63 };
u32 tisp_gb_blc_ir[GAIN_NODES] = { 65, 63, 67, 66, 63, 63, 63, 63, 63 };
u32 tisp_gb_blc_min_en[2];
u32 tisp_gb_blc_min[GAIN_NODES];
u32 tisp_gb_blc_ag[2];			/* analog gain of the long and short exposure */

static const struct tisp_param gb_params[] = {
	TISP_PARAM(tisp_gb_dgain_shift),
	TISP_PARAM(tisp_gb_dgain_rgbir_l),
	TISP_PARAM(tisp_gb_dgain_rgbir_s),
	TISP_PARAM(tisp_gb_blc_r),
	TISP_PARAM(tisp_gb_blc_gr),
	TISP_PARAM(tisp_gb_blc_gb),
	TISP_PARAM(tisp_gb_blc_b),
	TISP_PARAM(tisp_gb_blc_ir),
	TISP_PARAM(tisp_gb_blc_min_en),
	TISP_PARAM(tisp_gb_blc_min),
};

void system_reg_write_gb(int update, u32 reg, u32 value)
{
	if (update == 1)
		system_reg_write(GIB_UPDATE, 1);
	system_reg_write(reg, value);
}

/* as gib_blc_order[] */
static const u8 gb_blc_order[24][5] = {
	[ 0] = { CH_GR, CH_R, CH_B, CH_GB, CH_IR },
	[ 1] = { CH_GB, CH_B, CH_R, CH_GR, CH_IR },
	[ 2] = { CH_R, CH_GR, CH_GB, CH_B, CH_IR },
	[ 3] = { CH_B, CH_GB, CH_GR, CH_R, CH_IR },
	[ 8] = { CH_GR, CH_R, CH_B, CH_IR, CH_GB },
	[ 9] = { CH_GB, CH_B, CH_R, CH_IR, CH_GR },
	[10] = { CH_IR, CH_R, CH_B, CH_GB, CH_GR },
	[11] = { CH_IR, CH_B, CH_R, CH_GR, CH_GB },
	[12] = { CH_R, CH_GR, CH_IR, CH_B, CH_GB },
	[13] = { CH_B, CH_GB, CH_IR, CH_R, CH_GR },
	[14] = { CH_R, CH_IR, CH_GB, CH_B, CH_GR },
	[15] = { CH_B, CH_IR, CH_GR, CH_R, CH_GB },
	[16] = { CH_GR, CH_R, CH_IR, CH_GB, CH_B },
	[17] = { CH_GB, CH_B, CH_IR, CH_GR, CH_R },
	[18] = { CH_R, CH_GR, CH_GB, CH_IR, CH_B },
	[19] = { CH_B, CH_GB, CH_GR, CH_IR, CH_R },
	[20] = { CH_IR, CH_GB, CH_GR, CH_R, CH_B },
	[21] = { CH_IR, CH_GR, CH_GB, CH_B, CH_R },
	[22] = { CH_GB, CH_IR, CH_R, CH_GR, CH_B },
	[23] = { CH_GR, CH_IR, CH_B, CH_GB, CH_R },
};

/* black levels of the long (0) or short (1) exposure for an analog gain */
int tisp_gb_blc_again_interp(u32 again, int is_short)
{
	u32 blc[CH_NUM], v[5] = { 0 };
	u32 i = again >> 16, frac = again & 0xffff, min, reg = GB_BLC_LONG, cfa;

	blc[CH_R] = tisp_simple_intp(i, frac, tisp_gb_blc_r);
	blc[CH_GR] = tisp_simple_intp(i, frac, tisp_gb_blc_gr);
	blc[CH_GB] = tisp_simple_intp(i, frac, tisp_gb_blc_gb);
	blc[CH_B] = tisp_simple_intp(i, frac, tisp_gb_blc_b);
	blc[CH_IR] = tisp_simple_intp(i, frac, tisp_gb_blc_ir);
	min = tisp_simple_intp(i, frac, tisp_gb_blc_min);

	if (is_short == 0) {
		tisp_gb_blc_ag[0] = again;
	} else if (is_short == 1) {
		tisp_gb_blc_ag[1] = again;
		reg = GB_BLC_SHORT;
	}

	cfa = system_reg_read(ISP_CFA_PATTERN) & 0x1f;
	if (cfa < 4 || (cfa >= 8 && cfa < 24)) {
		for (i = 0; i < 5; i++)
			v[i] = blc[gb_blc_order[cfa][i]];
	} else {
		isp_printf(ISP_ERROR_LEVEL, "blc byper error!!!\n");
	}

	system_reg_write(GB_BLC_MIN_EN, tisp_gb_blc_min_en[1] << 16 | tisp_gb_blc_min_en[0]);
	system_reg_write(reg, v[0] << 16 | v[1]);
	system_reg_write(reg + 4, v[2] << 16 | v[3]);
	system_reg_write(reg + 8, min << 16 | v[4]);
	return 0;
}

int tisp_gb_init_reg(void)
{
	static int init;
	const u32 *l = tisp_gb_dgain_rgbir_l, *s = tisp_gb_dgain_rgbir_s;

	system_reg_write_gb(1, GB_DGAIN_SHIFT, tisp_gb_dgain_shift[1] << 2 | tisp_gb_dgain_shift[0]);
	/* from then on the gains belong to AE and AWB */
	if (!init) {
		system_reg_write_gb(1, GB_DGAIN_RG_L, l[1] << 16 | l[0]);
		system_reg_write_gb(1, GB_DGAIN_BIR_L, l[3] << 16 | l[2]);
		system_reg_write_gb(1, GB_DGAIN_RG_S, s[1] << 16 | s[0]);
		system_reg_write_gb(1, GB_DGAIN_BIR_S, s[3] << 16 | s[2]);
	}
	tisp_gb_blc_again_interp(tisp_gb_blc_ag[0], 0);
	tisp_gb_blc_again_interp(tisp_gb_blc_ag[1], 1);
	init = 1;
	return 0;
}

int tisp_gb_params_refresh(void)
{
	tisp_params_load(gb_params, ARRAY_SIZE(gb_params), &tparams.cur.gb_dgain_shift);
	return 0;
}

int tisp_gb_dn_params_refresh(void)
{
	tisp_gb_params_refresh();
	tisp_gb_init_reg();
	return 0;
}

int tisp_gb_init(void)
{
	return tisp_gb_dn_params_refresh();
}

int tisp_gb_param_array_get(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(gb_params, ARRAY_SIZE(gb_params), TISP_ID_gb_dgain_shift, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: gb not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	memcpy(buf, p->data, p->size);
	*size = p->size;
	return 0;
}

int tisp_gb_param_array_set(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(gb_params, ARRAY_SIZE(gb_params), TISP_ID_gb_dgain_shift, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: gb not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	memcpy(p->data, buf, p->size);
	/* the registers change with the last array only */
	if (p->data == tisp_gb_blc_min)
		tisp_gb_init_reg();
	*size = p->size;
	return 0;
}
