/*
 * T21 input correction (GIB): black level and digital gain, and removal of
 * the infrared part from the colours of an RGB-IR sensor (DEIR).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"

/* registers */
#define GIB_CONFIG		0x0404
#define GIB_DGAIN_RG		0x0408
#define GIB_DGAIN_BIR		0x040c
#define GIB_BLC_R_GR		0x0434
#define GIB_BLC_GB_B		0x0438
#define GIB_BLC_IR		0x043c
#define DEIR_CURVE_R		0x8000
#define DEIR_CURVE_G		0x8080
#define DEIR_CURVE_B		0x8100

#define GAIN_NODES		9
#define DEIR_POINTS		33

/* fields of the tuning file's GIB configuration */
enum {
	CFG_BIT20, CFG_BIT16, CFG_BIT12, CFG_DEIR_EN, CFG_BIT4, CFG_BIT0, CFG_NUM
};

u32 tiziano_gib_config_line[CFG_NUM];
u32 tiziano_gib_r_g_linear[2];
u32 tiziano_gib_b_ir_linear[2];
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

static void gib_write_blc(u32 r, u32 gr, u32 gb, u32 b, u32 ir)
{
	system_reg_write(GIB_BLC_R_GR, gr << 16 | r);
	system_reg_write(GIB_BLC_GB_B, b << 16 | gb);
	system_reg_write(GIB_BLC_IR, ir);
}

/* black levels for an analog gain (log2, 16 bit fraction) */
int tisp_gib_gain_interpolation(u32 again)
{
	u32 i = again >> 16, frac = again & 0xffff;

	gib_write_blc(tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_r_linear),
		      tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_gr_linear),
		      tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_gb_linear),
		      tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_b_linear),
		      tisp_simple_intp(i, frac, tiziano_gib_deirm_blc_ir_linear));
	return 0;
}

int tiziano_gib_lut_parameter(void)
{
	static int init;
	const u32 *c = tiziano_gib_config_line;

	system_reg_write(GIB_CONFIG, c[CFG_BIT20] << 20 | c[CFG_BIT16] << 16 | c[CFG_BIT12] << 12 |
			 c[CFG_DEIR_EN] << 8 | c[CFG_BIT4] << 4 | c[CFG_BIT0]);
	/* the black levels for no gain, until the gain changes */
	gib_write_blc(tiziano_gib_deirm_blc_r_linear[0], tiziano_gib_deirm_blc_gr_linear[0],
		      tiziano_gib_deirm_blc_gb_linear[0], tiziano_gib_deirm_blc_b_linear[0],
		      tiziano_gib_deirm_blc_ir_linear[0]);
	/* from then on the digital gains belong to AE and AWB */
	if (!init) {
		system_reg_write(GIB_DGAIN_RG, tiziano_gib_r_g_linear[1] << 16 | tiziano_gib_r_g_linear[0]);
		system_reg_write(GIB_DGAIN_BIR, tiziano_gib_b_ir_linear[1] << 16 | tiziano_gib_b_ir_linear[0]);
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
	static u32 gib_deir_r[DEIR_POINTS], gib_deir_g[DEIR_POINTS], gib_deir_b[DEIR_POINTS];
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
		tiziano_gib_deir_interpolate(gib_deir_r, ir, p[3], p[2], tiziano_gib_deir_r_h, tiziano_gib_deir_r_m);
		tiziano_gib_deir_interpolate(gib_deir_g, ir, p[3], p[2], tiziano_gib_deir_g_h, tiziano_gib_deir_g_m);
		tiziano_gib_deir_interpolate(gib_deir_b, ir, p[3], p[2], tiziano_gib_deir_b_h, tiziano_gib_deir_b_m);
		tiziano_gib_deir_reg(gib_deir_r, gib_deir_g, gib_deir_b);
		break;
	case 2:
		tiziano_gib_deir_reg(tiziano_gib_deir_r_m, tiziano_gib_deir_g_m, tiziano_gib_deir_b_m);
		break;
	case 3:
		tiziano_gib_deir_interpolate(gib_deir_r, ir, p[1], p[0], tiziano_gib_deir_r_m, tiziano_gib_deir_r_l);
		tiziano_gib_deir_interpolate(gib_deir_g, ir, p[1], p[0], tiziano_gib_deir_g_m, tiziano_gib_deir_g_l);
		tiziano_gib_deir_interpolate(gib_deir_b, ir, p[1], p[0], tiziano_gib_deir_b_m, tiziano_gib_deir_b_l);
		tiziano_gib_deir_reg(gib_deir_r, gib_deir_g, gib_deir_b);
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
	return 0;
}
