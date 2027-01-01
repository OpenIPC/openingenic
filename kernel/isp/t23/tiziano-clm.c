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

/* what the tuning parameters and the tuning tool's messages have for this module */
struct clm_tuning {
	u8 h_a_lut[CLM_ROWS * CLM_COLS];
	u16 s_a_lut[CLM_ROWS * CLM_COLS];
	u8 h_t_lut[CLM_ROWS * CLM_COLS];
	u16 s_t_lut[CLM_ROWS * CLM_COLS];
	u8 h_d_lut[CLM_ROWS * CLM_COLS];
	u16 s_d_lut[CLM_ROWS * CLM_COLS];
	u8 reserved[2];
	u32 ct_list[3];
	u32 lut_shift;
} __packed;

/*
 * Tables for three lights, by rising colour temperature: a (incandescent), t and
 * d (daylight).  The tables in use, "itp", are one of them or a mix of two.
 */
u8 tiziano_clm_h_a_lut[CLM_ROWS * CLM_COLS];
u16 tiziano_clm_s_a_lut[CLM_ROWS * CLM_COLS];
u8 tiziano_clm_h_t_lut[CLM_ROWS * CLM_COLS];
u16 tiziano_clm_s_t_lut[CLM_ROWS * CLM_COLS];
u8 tiziano_clm_h_d_lut[CLM_ROWS * CLM_COLS];
u16 tiziano_clm_s_d_lut[CLM_ROWS * CLM_COLS];
u8 tiziano_clm_h_itp_lut[CLM_ROWS * CLM_COLS];
u16 tiziano_clm_s_itp_lut[CLM_ROWS * CLM_COLS];
u32 tiziano_clm_lut_shift;

/* the lights' colour temperatures: those of the parameters are not used */
u32 tiziano_clm_ct_list[3];
u32 clm_ct_list[3] = { 2800, 3700, 4700 };
const u16 clm_fixed_delta_ct = CT_DELTA;

/* the place in the list, see ct_list_part(), and the colour temperature: now and last */
int clm_ct_part_now;
int clm_ct_part_old = 255;
u32 clm_ct_value_now = 5000;
u32 clm_ct_value_old = 65535;

u32 tiziano_clm_h_reg[CLM_REGS];
u32 tiziano_clm_s_reg[CLM_REGS];

/* val / 2^shift, rounded */
s64 tisp_round_int64(s64 val, int shift)
{
	if (shift < 1 || shift > 62)
		return val;

	return (val >> shift) + ((val >> (shift - 1)) & 1);
}

/*
 * Sorts the three lights and moves them apart, so that there is room between them.
 * Not all orders come out right in the firmware, and this does the same: the first
 * light is lost if it is the greatest, and with the first two equal nothing is sorted.
 */
int tisp_clm_sort_ct_list(u32 *list)
{
	int i;

	if (list[1] < list[0] && list[2] < list[0]) {
		list[0] = list[2];
	} else if (list[1] > list[0] && list[2] < list[1]) {
		swap(list[1], list[2]);
	}
	if (list[1] < list[0])
		swap(list[0], list[1]);

	for (i = 0; i < 3; i++)
		list[i] = max_t(u32, list[i], (i + 1) * 1024);

	if (list[1] < list[0] + 2 * CT_DELTA)
		list[0] = list[1] - 2 * CT_DELTA - 2;
	if (list[2] < list[1] + 2 * CT_DELTA)
		list[2] = list[1] + 2 * CT_DELTA + 2;

	return 0;
}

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

int tiziano_set_parameter_clm(void)
{
	clm_lut2reg(tiziano_clm_s_itp_lut, tiziano_clm_h_itp_lut,
		    tiziano_clm_s_reg, tiziano_clm_h_reg);
	system_reg_write_clm(1, CLM_LUT_SHIFT, tiziano_clm_lut_shift);

	clm_write_lut(CLM_H_LUT0, tiziano_clm_h_reg);
	clm_write_lut(CLM_H_LUT1, tiziano_clm_h_reg);
	clm_write_lut(CLM_S_LUT0, tiziano_clm_s_reg);
	clm_write_lut(CLM_S_LUT1, tiziano_clm_s_reg);

	return 0;
}

static void clm_load(const struct clm_tuning *t)
{
	memcpy(tiziano_clm_h_a_lut, t->h_a_lut, sizeof(t->h_a_lut));
	memcpy(tiziano_clm_s_a_lut, t->s_a_lut, sizeof(t->s_a_lut));
	memcpy(tiziano_clm_h_t_lut, t->h_t_lut, sizeof(t->h_t_lut));
	memcpy(tiziano_clm_s_t_lut, t->s_t_lut, sizeof(t->s_t_lut));
	memcpy(tiziano_clm_h_d_lut, t->h_d_lut, sizeof(t->h_d_lut));
	memcpy(tiziano_clm_s_d_lut, t->s_d_lut, sizeof(t->s_d_lut));
	memcpy(tiziano_clm_ct_list, t->ct_list, sizeof(t->ct_list));
	tiziano_clm_lut_shift = t->lut_shift;
}

int tiziano_clm_params_refresh(void)
{
	BUILD_BUG_ON(offsetof(struct tisp_tuning, clm_lut_shift) -
		     offsetof(struct tisp_tuning, clm_h_a_lut) !=
		     offsetof(struct clm_tuning, lut_shift));

	clm_load((const struct clm_tuning *)tparams.cur.clm_h_a_lut);

	return 0;
}

/* the new tables come into use with the next colour temperature: "itp" stays */
int tiziano_clm_dn_params_refresh(void)
{
	tiziano_clm_params_refresh();
	tiziano_set_parameter_clm();

	return 0;
}

/* a at ratio 0, b at 4096, rounded */
s16 tisp_clm_itp(s16 a, s16 b, int ratio)
{
	u32 v = (b - a) * ratio;

	return a + (v >> 12) + (v >> 11 & 1);
}

/*
 * The tables for colour temperature ct.  Returns 1 if they may have changed, 0 if
 * ct is near the last one or within the range of the same light; "force" makes
 * them anew in any case.
 */
int tisp_clm_interp_by_ct(int dev, u32 ct, u8 force)
{
	static const struct {
		const u8 *h;
		const u16 *s;
	} light[3] = {
		{ tiziano_clm_h_a_lut, tiziano_clm_s_a_lut },
		{ tiziano_clm_h_t_lut, tiziano_clm_s_t_lut },
		{ tiziano_clm_h_d_lut, tiziano_clm_s_d_lut },
	};
	u32 diff = ct > clm_ct_value_old ? ct - clm_ct_value_old : clm_ct_value_old - ct;
	u32 from, ratio;
	int i, l;

	clm_ct_value_now = ct;
	clm_ct_part_now = ct_list_part(ct, clm_ct_list, 3, clm_ct_part_now);
	if (!force) {
		if (!(clm_ct_part_now & 1) && clm_ct_part_now == clm_ct_part_old)
			return 0;
		if (diff < 32)
			return 0;
	}
	clm_ct_part_old = clm_ct_part_now;
	clm_ct_value_old = ct;

	l = clm_ct_part_now / 2;
	if (clm_ct_part_now & 1) {
		from = clm_ct_list[l] + CT_DELTA;
		ratio = ((ct - from) << 12) / (clm_ct_list[l + 1] - CT_DELTA - from);
		for (i = 0; i < CLM_ROWS * CLM_COLS; i++) {
			tiziano_clm_h_itp_lut[i] = tisp_clm_itp((s8)light[l].h[i],
								(s8)light[l + 1].h[i], ratio);
			tiziano_clm_s_itp_lut[i] = tisp_clm_itp(light[l].s[i],
								light[l + 1].s[i], ratio);
		}
	} else {
		memcpy(tiziano_clm_h_itp_lut, light[l].h, sizeof(tiziano_clm_h_itp_lut));
		memcpy(tiziano_clm_s_itp_lut, light[l].s, sizeof(tiziano_clm_s_itp_lut));
	}

	return 1;
}

int tisp_clm_ct_update(int dev, u32 ct)
{
	if (tisp_clm_interp_by_ct(dev, ct, 0))
		tiziano_set_parameter_clm();

	return 0;
}

int tiziano_clm_init(void)
{
	tiziano_clm_params_refresh();
	tisp_clm_interp_by_ct(0, clm_ct_value_now, 1);
	tiziano_set_parameter_clm();

	return 0;
}

int tisp_clm_param_array_get(int dev, void *buf, int *size)
{
	struct clm_tuning *t = buf;

	memcpy(t->h_a_lut, tiziano_clm_h_a_lut, sizeof(t->h_a_lut));
	memcpy(t->s_a_lut, tiziano_clm_s_a_lut, sizeof(t->s_a_lut));
	memcpy(t->h_t_lut, tiziano_clm_h_t_lut, sizeof(t->h_t_lut));
	memcpy(t->s_t_lut, tiziano_clm_s_t_lut, sizeof(t->s_t_lut));
	memcpy(t->h_d_lut, tiziano_clm_h_d_lut, sizeof(t->h_d_lut));
	memcpy(t->s_d_lut, tiziano_clm_s_d_lut, sizeof(t->s_d_lut));
	memcpy(t->ct_list, tiziano_clm_ct_list, sizeof(t->ct_list));
	t->lut_shift = tiziano_clm_lut_shift;
	*size = sizeof(*t);

	return 0;
}

int tisp_clm_param_array_set(int dev, void *buf)
{
	clm_load(buf);
	tisp_clm_interp_by_ct(0, clm_ct_value_now, 1);
	tiziano_set_parameter_clm();

	return 0;
}
