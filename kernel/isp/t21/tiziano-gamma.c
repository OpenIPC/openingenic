/*
 * The gamma curve of the T21 ISP firmware.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define GAMMA_POINTS		129

/* one table of 128 words per colour; a word has a point and the next one */
#define GAMMA_REG_R		0x8a00
#define GAMMA_REG_G		0x8c00
#define GAMMA_REG_B		0x8e00

u32 tiziano_gamma_lut[GAMMA_POINTS];

static const struct tiz_param gamma_param[] = {
	TIZ_PARAM(tiziano_gamma_lut),
};

static const struct tiz_module gamma_module = {
	.name = "gamma",
	.first_id = TISP_ID_gamma_rgb_lut_saddr,
	.offset = offsetof(struct tisp_tparams, cur.gamma_rgb_lut_saddr),
	.param = gamma_param,
	.param_num = ARRAY_SIZE(gamma_param),
};

int tiziano_gamma_lut_parameter(void)
{
	const u32 *p = tiziano_gamma_lut;
	int i;

	for (i = 0; i < GAMMA_POINTS - 1; i++, p++) {
		system_reg_write(GAMMA_REG_R + i * 4, p[1] << 12 | p[0]);
		system_reg_write(GAMMA_REG_G + i * 4, p[1] << 12 | p[0]);
		system_reg_write(GAMMA_REG_B + i * 4, p[1] << 12 | p[0]);
	}
	return 0;
}

int tiziano_gamma_params_refresh(void)
{
	tiz_param_load(&gamma_module);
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
	tiziano_gamma_params_refresh();
	tiziano_gamma_lut_parameter();
	return 0;
}

int tisp_gamma_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&gamma_module, id, buf, size);
}

int tisp_gamma_param_array_set(int id, void *buf, int *size)
{
	if (tiz_param_set(&gamma_module, id, buf) < 0)
		return -1;
	tiziano_gamma_lut_parameter();
	return 0;
}
