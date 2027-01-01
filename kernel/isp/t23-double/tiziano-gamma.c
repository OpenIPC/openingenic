/*
 * T23 gamma: one curve of 129 points for the three colours, and another for
 * WDR mode.  Each of the two sensors has its own.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>
#include <linux/string.h>
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define GAMMA_POINTS		129

/* one table of 128 words per colour; a word has a point and the next one */
#define GAMMA_REG_R		0x40000
#define GAMMA_REG_G		0x48000
#define GAMMA_REG_B		0x50000

u16 tiziano_gamma_lut[TISP_SENSORS][GAMMA_POINTS];
u16 tiziano_gamma_lut_wdr[TISP_SENSORS][GAMMA_POINTS];
u16 *tiziano_gamma_lut_now[TISP_SENSORS] = { tiziano_gamma_lut[0], tiziano_gamma_lut[1] };
static u32 gamma_wdr_en;	/* both sensors' */

static const struct tiz_param gamma_params[] = {
	TIZ_PARAM(tiziano_gamma_lut),
	TIZ_PARAM(tiziano_gamma_lut_wdr),
};

static const struct tiz_module gamma_module = {
	.offset = offsetof(struct tisp_tuning, gamma_rgb_lut_saddr),
	.param = gamma_params,
	.param_num = ARRAY_SIZE(gamma_params),
};

int tisp_gamma_lut_parameter(u8 vi)
{
	const u16 *p = tiziano_gamma_lut_now[vi];
	int i;

	for (i = 0; i < GAMMA_POINTS - 1; i++, p++) {
		system_reg_write(GAMMA_REG_R + i * 4, p[1] << 12 | p[0]);
		system_reg_write(GAMMA_REG_G + i * 4, p[1] << 12 | p[0]);
		system_reg_write(GAMMA_REG_B + i * 4, p[1] << 12 | p[0]);
	}
	return 0;
}

int tiziano_gamma_params_refresh(u8 vi)
{
	tiz_param_load(&gamma_module, vi, TIZ_LOAD_ALL);
	return 0;
}

int tisp_gamma_wdr_en(u8 vi, int en)
{
	gamma_wdr_en = en;
	tiziano_gamma_lut_now[vi] = en ? tiziano_gamma_lut_wdr[vi] : tiziano_gamma_lut[vi];
	return 0;
}

int tiziano_gamma_dn_params_refresh(u8 vi)
{
	tiziano_gamma_params_refresh(vi);
	tisp_gamma_lut_parameter(vi);
	return 0;
}

int tisp_gamma_init(u8 vi)
{
	tiziano_gamma_lut_now[vi] = gamma_wdr_en ? tiziano_gamma_lut_wdr[vi] : tiziano_gamma_lut[vi];
	tiziano_gamma_params_refresh(vi);
	tisp_gamma_lut_parameter(vi);
	return 0;
}

int tisp_gamma_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&gamma_module, vi, buf, size);
}

/* the hardware gets it before the sensor's next picture */
int tisp_gamma_param_array_set(u8 vi, void *buf)
{
	tiz_param_set(&gamma_module, vi, buf);
	return 0;
}

int tisp_api_gamma_param_set(int vi, const void *lut)
{
	memcpy(tiziano_gamma_lut[vi], lut, sizeof(tiziano_gamma_lut[vi]));
	return 0;
}

int tisp_api_gamma_param_get(int vi, void *lut, int *size)
{
	memcpy(lut, tiziano_gamma_lut[vi], sizeof(tiziano_gamma_lut[vi]));
	*size = sizeof(tiziano_gamma_lut[vi]);
	return 0;
}

/* ADR has the inverse of this curve */
int tisp_push_gamma_for_adr(u8 vi, u16 *lut)
{
	memcpy(lut, tiziano_gamma_lut[vi], sizeof(tiziano_gamma_lut[vi]));
	return 0;
}
