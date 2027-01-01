/*
 * Common code of the filter modules: parameter access, interpolation over
 * the gain, 3x3 matrices.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/string.h>
#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-table.h"

/* the sensor's copy of a parameter */
static void *tiz_param_data(const struct tiz_param *p, int vi)
{
	return (u8 *)p->data + vi * p->size;
}

int tiz_param_get(const struct tiz_module *mod, int vi, void *buf, int *size)
{
	const struct tiz_param *p;

	*size = 0;
	for (p = mod->param; p < mod->param + mod->param_num; p++) {
		memcpy((u8 *)buf + *size, tiz_param_data(p, vi), p->size);
		*size += p->size;
	}

	return 0;
}

const void *tiz_param_set_range(const struct tiz_module *mod, int vi, int first, int end,
				const void *buf)
{
	const struct tiz_param *p;
	const u8 *src = buf;

	for (p = mod->param + first; p < mod->param + end; p++) {
		memcpy(tiz_param_data(p, vi), src, p->size);
		src += p->size;
	}

	return src;
}

void tiz_param_set(const struct tiz_module *mod, int vi, const void *buf)
{
	tiz_param_set_range(mod, vi, 0, mod->param_num, buf);
}

void tiz_param_load(const struct tiz_module *mod, int vi, int what)
{
	const u8 *src = (const u8 *)tparamsP[vi] + mod->offset;
	const struct tiz_param *p;

	for (p = mod->param; p < mod->param + mod->param_num; p++) {
		if (what & (p->matrix ? TIZ_LOAD_MATRIX : TIZ_LOAD_FIXED))
			memcpy(tiz_param_data(p, vi), src, p->size);
		src += p->size;
	}
}

/* the tuning file's value of a parameter, whatever became of the module's copy */
const u32 *tiz_param_tuned(const struct tiz_module *mod, int vi, const void *param)
{
	const u8 *src = (const u8 *)tparamsP[vi] + mod->offset;
	const struct tiz_param *p;

	for (p = mod->param; p->data != param; p++)
		src += p->size;

	return (const u32 *)src;
}

void tiz_select_wdr(const struct tiz_module *mod, int vi, int wdr)
{
	const struct tiz_intp *t;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++)
		if (t->now)
			t->now[vi] = wdr ? t->wdr_table[vi] : t->table[vi];
}

void tiz_interpolate(const struct tiz_module *mod, int vi, u32 gain)
{
	const struct tiz_intp *t;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++)
		if (t->out)
			t->out[vi] = tisp_simple_intp((s32)gain >> 16, gain & 0xffff,
						      t->now ? t->now[vi] : t->table[vi]);
}

/*
 * Scale the tuned values by ratio / 128.  Above 128 a value moves towards
 * ratio_max instead, and stays if it is there already.
 */
void tiz_apply_ratio(const struct tiz_module *mod, int vi, u32 ratio, int wdr)
{
	const struct tiz_intp *t;
	const u32 *src;
	u32 v, room;
	int i;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++) {
		if (!t->ratio_max)
			continue;
		src = tiz_param_tuned(mod, vi, wdr ? t->wdr_table : t->table);
		for (i = 0; i < TIZ_GAIN_POINTS; i++) {
			v = src[i];
			if (ratio <= TIZ_RATIO_UNITY) {
				v = v * ratio >> 7;
			} else {
				room = v < t->ratio_max ? t->ratio_max - v : 0;
				v += room * (ratio - TIZ_RATIO_UNITY) >> 7;
			}
			t->now[vi][i] = v;
		}
	}
}

u32 tiz_line(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	if (y1 < y0)
		return y0 - (x - x0) * (y0 - y1) / (x1 - x0);

	return y0 + (x - x0) * (y1 - y0) / (x1 - x0);
}

void tiz_matrix_from_reg(s32 *dst, const u32 *src)
{
	int i;

	for (i = 0; i < 9; i++)
		dst[i] = src[i] < 0x2000 ? src[i] : src[i] - 0x4000;
}

void tiz_matrix_to_reg(u32 *dst, const s32 *src)
{
	int i;

	for (i = 0; i < 9; i++)
		dst[i] = src[i] < 0 ? src[i] & 0x3fff : src[i];
}

/* m0 + (m1 - m0) * num / den, each step rounded towards m0 */
void tiz_matrix_blend(s32 *dst, const s32 *m0, const s32 *m1, u32 num, u32 den)
{
	int i;

	for (i = 0; i < 9; i++) {
		if (m1[i] < m0[i])
			dst[i] = m0[i] - (m0[i] - m1[i]) * num / den;
		else
			dst[i] = m0[i] + (m1[i] - m0[i]) * num / den;
	}
}
