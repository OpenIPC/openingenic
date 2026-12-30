/*
 * T23 gamma: one curve of 129 points for the three colours, and another for
 * WDR mode.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-3a.h"

#define GAMMA_POINTS		129

/* one table of 128 words per colour; a word has a point and the next one */
#define GAMMA_REG_R		0x40000
#define GAMMA_REG_G		0x48000
#define GAMMA_REG_B		0x50000

u16 tiziano_gamma_lut[GAMMA_POINTS];
u16 tiziano_gamma_lut_wdr[GAMMA_POINTS];
u16 *tiziano_gamma_lut_now = tiziano_gamma_lut;
static u32 gamma_wdr_en;

static const struct tisp_param gamma_params[] = {
	TISP_PARAM(tiziano_gamma_lut),
	TISP_PARAM(tiziano_gamma_lut_wdr),
};

int tiziano_gamma_lut_parameter(void)
{
	int i;

	for (i = 0; i < GAMMA_POINTS - 1; i++) {
		const u16 *p = &tiziano_gamma_lut_now[i];

		system_reg_write(GAMMA_REG_R + i * 4, p[1] << 12 | p[0]);
		system_reg_write(GAMMA_REG_G + i * 4, p[1] << 12 | p[0]);
		system_reg_write(GAMMA_REG_B + i * 4, p[1] << 12 | p[0]);
	}
	return 0;
}

int tiziano_gamma_params_refresh(void)
{
	tisp_params_load(gamma_params, ARRAY_SIZE(gamma_params), &tparams.cur.gamma_rgb_lut_saddr);
	return 0;
}

int tisp_gamma_wdr_en(int en)
{
	gamma_wdr_en = en;
	tiziano_gamma_lut_now = en ? tiziano_gamma_lut_wdr : tiziano_gamma_lut;
	return 0;
}

int tiziano_gamma_dn_params_refresh(void)
{
	tiziano_gamma_params_refresh();
	tiziano_gamma_lut_parameter();
	return 0;
}

int tiziano_gamma_init(void)
{
	tiziano_gamma_lut_now = gamma_wdr_en ? tiziano_gamma_lut_wdr : tiziano_gamma_lut;
	tiziano_gamma_params_refresh();
	tiziano_gamma_lut_parameter();
	return 0;
}

int tisp_gamma_param_array_get(int dev, void *buf, int *size)
{
	tisp_params_store(gamma_params, ARRAY_SIZE(gamma_params), buf, size);
	return 0;
}

int tisp_gamma_param_array_set(int dev, void *buf)
{
	tisp_params_load(gamma_params, ARRAY_SIZE(gamma_params), buf);
	tiziano_gamma_lut_parameter();
	/* ADR has the inverse of this curve */
	tiziano_adr_gamma_refresh();
	return 0;
}

/* the user's curve; the hardware gets it with tiziano_gamma_lut_parameter() */
int tisp_api_gamma_param_set(int dev, const void *lut)
{
	memcpy(tiziano_gamma_lut, lut, sizeof(tiziano_gamma_lut));
	return 0;
}

int tisp_api_gamma_param_get(int dev, void *lut, int *size)
{
	memcpy(lut, tiziano_gamma_lut, sizeof(tiziano_gamma_lut));
	*size = sizeof(tiziano_gamma_lut);
	return 0;
}
