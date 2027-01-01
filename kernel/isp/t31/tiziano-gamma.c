/*
 * T31 gamma: one curve of 129 points for the three colours, and another for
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

int tisp_gamma_param_array_get(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(gamma_params, ARRAY_SIZE(gamma_params), TISP_ID_gamma_rgb_lut_saddr, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: gamma not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	memcpy(buf, p->data, p->size);
	*size = p->size;
	return 0;
}

int tisp_gamma_param_array_set(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(gamma_params, ARRAY_SIZE(gamma_params), TISP_ID_gamma_rgb_lut_saddr, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: gamma not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	*size = p->size;
	memcpy(p->data, buf, p->size);
	tiziano_gamma_lut_parameter();
	/* ADR and WDR have the inverse of this curve */
	tiziano_adr_gamma_refresh();
	tiziano_wdr_gamma_refresh();
	return 0;
}
