/*
 * Colour lookup mapping: a hue and a saturation table over hue and luma (clm).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-tone.h"

#define CLM_CTRL	0x6800
#define CLM_LUT_SHIFT	0x6804
/* the tables are in the hardware twice */
#define CLM_H_LUT0	0x60000
#define CLM_H_LUT1	0x68000
#define CLM_S_LUT0	0x70000
#define CLM_S_LUT1	0x78000

#define CLM_ROWS	30
#define CLM_COLS	35
/* 5 entries take 2 registers */
#define CLM_REGS	(CLM_ROWS * CLM_COLS / 5 * 2)

/* the tuning tool's message */
struct clm_message {
	u8 h_lut[CLM_ROWS * CLM_COLS];
	u16 s_lut[CLM_ROWS * CLM_COLS];
	u32 lut_shift;
} __packed;

/*
 * The parameters of either sensor are loaded into the first one's tables, but
 * the registers are made from the sensor's own: the original firmware does
 * this, and so a second sensor has tables of zeros.
 */
#define CLM_LOADED	0

u8 tiziano_clm_h_lut[TISP_SENSORS][CLM_ROWS * CLM_COLS];
u16 tiziano_clm_s_lut[TISP_SENSORS][CLM_ROWS * CLM_COLS];
u32 tiziano_clm_lut_shift[TISP_SENSORS];

u32 tiziano_clm_h_reg[TISP_SENSORS][CLM_REGS];
u32 tiziano_clm_s_reg[TISP_SENSORS][CLM_REGS];

int system_reg_write_clm(int enable, u32 reg, u32 value)
{
	if (enable == 1)
		system_reg_write(CLM_CTRL, 1);
	system_reg_write(reg, value);

	return 0;
}

/* pack 9-bit saturation and 7-bit hue entries, five to two registers */
void clm_lut2reg(const u16 *s, const u8 *h, u32 *s_reg, u32 *h_reg)
{
	int i;

	for (i = 0; i < CLM_REGS; i += 2) {
		s_reg[i] = (s[0] & 0x1ff) | (s[1] & 0x1ff) << 9 | (s[2] & 0x1ff) << 18 |
			   (u32)s[3] << 27;
		s_reg[i + 1] = (s[3] & 0x1e0) >> 5 | (s[4] & 0x1ff) << 4;

		h_reg[i] = (h[0] & 0x7f) | (h[1] & 0x7f) << 7 | (h[2] & 0x7f) << 14 |
			   (h[3] & 0x7f) << 21 | (u32)h[4] << 28;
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

/* It is the sensor's turn: write its registers again. */
void tisp_clm_set_all_reg_cfg(u8 vi)
{
	system_reg_write_clm(1, CLM_LUT_SHIFT, tiziano_clm_lut_shift[vi]);

	clm_write_lut(CLM_H_LUT0, tiziano_clm_h_reg[vi]);
	clm_write_lut(CLM_H_LUT1, tiziano_clm_h_reg[vi]);
	clm_write_lut(CLM_S_LUT0, tiziano_clm_s_reg[vi]);
	clm_write_lut(CLM_S_LUT1, tiziano_clm_s_reg[vi]);
}

int tiziano_set_parameter_clm(u8 vi)
{
	clm_lut2reg(tiziano_clm_s_lut[vi], tiziano_clm_h_lut[vi],
		    tiziano_clm_s_reg[vi], tiziano_clm_h_reg[vi]);
	tisp_clm_set_all_reg_cfg(vi);

	return 0;
}

int tiziano_clm_params_refresh(u8 vi)
{
	const struct tisp_tuning *t = tparamsP[vi];

	memcpy(tiziano_clm_h_lut[CLM_LOADED], t->clm_h_lut, sizeof(t->clm_h_lut));
	memcpy(tiziano_clm_s_lut[CLM_LOADED], t->clm_s_lut, sizeof(t->clm_s_lut));
	tiziano_clm_lut_shift[CLM_LOADED] = t->clm_lut_shift[0];

	return 0;
}

int tisp_clm_init(u8 vi)
{
	tiziano_clm_params_refresh(vi);
	tiziano_set_parameter_clm(vi);

	return 0;
}

int tiziano_clm_dn_params_refresh(u8 vi)
{
	return tisp_clm_init(vi);
}

int tisp_clm_param_array_get(u8 vi, void *buf, int *size)
{
	struct clm_message *m = buf;

	memcpy(m->h_lut, tiziano_clm_h_lut[CLM_LOADED], sizeof(m->h_lut));
	memcpy(m->s_lut, tiziano_clm_s_lut[CLM_LOADED], sizeof(m->s_lut));
	m->lut_shift = tiziano_clm_lut_shift[CLM_LOADED];
	*size = sizeof(*m);

	return 0;
}

int tisp_clm_param_array_set(u8 vi, void *buf)
{
	const struct clm_message *m = buf;

	if (!tisp_vi_valid(vi))		/* was not checked */
		return -EINVAL;

	memcpy(tiziano_clm_h_lut[CLM_LOADED], m->h_lut, sizeof(m->h_lut));
	memcpy(tiziano_clm_s_lut[CLM_LOADED], m->s_lut, sizeof(m->s_lut));
	tiziano_clm_lut_shift[CLM_LOADED] = m->lut_shift;
	tiziano_set_parameter_clm(vi);

	return 0;
}
