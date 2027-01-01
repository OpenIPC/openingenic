/*
 * Colour lookup mapping: hue and saturation tables over hue and luma (clm).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define CLM_LUT_SHIFT	0x1804
/* the tables are in the hardware twice */
#define CLM_H_LUT0	0xa000
#define CLM_H_LUT1	0xa800
#define CLM_S_LUT0	0xb000
#define CLM_S_LUT1	0xb800

#define CLM_ROWS	30
#define CLM_COLS	35
/* 5 entries take 2 registers */
#define CLM_REGS	(CLM_ROWS * CLM_COLS / 5 * 2)

/* tuning parameters */
u32 tiziano_clm_h_lut[CLM_ROWS * CLM_COLS];
u32 tiziano_clm_s_lut[CLM_ROWS * CLM_COLS];
u32 tiziano_clm_lut_shift;

u32 tiziano_clm_h_reg[CLM_REGS];
u32 tiziano_clm_s_reg[CLM_REGS];

static const struct tiz_param clm_param[] = {
	TIZ_PARAM(tiziano_clm_h_lut),
	TIZ_PARAM(tiziano_clm_s_lut),
	/* the last one: all of them are written in a row */
	TIZ_PARAM_APPLY(tiziano_clm_lut_shift),
};

static const struct tiz_module clm_module = {
	.name = "clm",
	.first_id = TISP_ID_clm_h_lut,
	.offset = offsetof(struct tisp_tparams, cur.clm_h_lut),
	.param = clm_param,
	.param_num = ARRAY_SIZE(clm_param),
};

/* pack 9-bit saturation and 7-bit hue entries, five to two registers */
void clm_lut2reg(const u32 *s, const u32 *h, u32 *s_reg, u32 *h_reg)
{
	int i;

	for (i = 0; i < CLM_REGS; i += 2) {
		s_reg[i] = (s[0] & 0x1ff) | (s[1] & 0x1ff) << 9 | (s[2] & 0x1ff) << 18 |
			   s[3] << 27;
		s_reg[i + 1] = (s[3] & 0x1e0) >> 5 | (s[4] & 0x1ff) << 4;

		h_reg[i] = (h[0] & 0x7f) | (h[1] & 0x7f) << 7 | (h[2] & 0x7f) << 14 |
			   (h[3] & 0x7f) << 21 | h[4] << 28;
		h_reg[i + 1] = (h[4] & 0x70) >> 4;
		s += 5;
		h += 5;
	}
}

static void clm_write_lut(u32 reg, const u32 *lut)
{
	int i;

	for (i = 0; i < CLM_REGS; i++)
		system_reg_write(reg + i * 4, lut[i]);
}

int tiziano_set_parameter_clm(void)
{
	clm_lut2reg(tiziano_clm_s_lut, tiziano_clm_h_lut, tiziano_clm_s_reg, tiziano_clm_h_reg);
	system_reg_write(CLM_LUT_SHIFT, tiziano_clm_lut_shift);

	clm_write_lut(CLM_H_LUT0, tiziano_clm_h_reg);
	clm_write_lut(CLM_H_LUT1, tiziano_clm_h_reg);
	clm_write_lut(CLM_S_LUT0, tiziano_clm_s_reg);
	clm_write_lut(CLM_S_LUT1, tiziano_clm_s_reg);

	return 0;
}

int tiziano_clm_params_refresh(void)
{
	tiz_param_load(&clm_module);

	return 0;
}

int tiziano_clm_dn_params_refresh(void)
{
	tiziano_clm_params_refresh();
	tiziano_set_parameter_clm();

	return 0;
}

int tiziano_clm_init(void)
{
	tiziano_clm_params_refresh();
	tiziano_set_parameter_clm();

	return 0;
}

int tisp_clm_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&clm_module, id, buf, size);
}

int tisp_clm_param_array_set(int id, void *buf, int *size)
{
	int apply = tiz_param_set(&clm_module, id, buf);

	if (apply < 0)
		return -1;
	if (apply)
		tiziano_set_parameter_clm();

	return 0;
}
