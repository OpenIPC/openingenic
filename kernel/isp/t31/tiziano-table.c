/*
 * Common code of the filter modules: parameter access, interpolation over
 * the gain, 3x3 matrices.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/string.h>
#include "tiziano-modules.h"
#include "tiziano-table.h"

static const struct tiz_param *tiz_param_find(const struct tiz_module *mod, int id)
{
	if (id < mod->first_id || id >= mod->first_id + mod->param_num) {
		isp_printf(2, "%s not support param id %d\n", mod->name, id);
		return NULL;
	}

	return &mod->param[id - mod->first_id];
}

int tiz_param_get(const struct tiz_module *mod, int id, void *buf, int *size)
{
	const struct tiz_param *p = tiz_param_find(mod, id);

	if (!p)
		return -1;

	memcpy(buf, p->data, p->size);
	*size = p->size;

	return 0;
}

int tiz_param_set(const struct tiz_module *mod, int id, const void *buf, int *size)
{
	const struct tiz_param *p = tiz_param_find(mod, id);

	if (!p)
		return -1;

	memcpy(p->data, buf, p->size);
	*size = p->size;

	return 0;
}

void tiz_param_load(const struct tiz_module *mod, int what)
{
	const u8 *src = (const u8 *)&tparams + mod->offset;
	const struct tiz_param *p;

	for (p = mod->param; p < mod->param + mod->param_num; p++) {
		if (what & (p->matrix ? TIZ_LOAD_MATRIX : TIZ_LOAD_FIXED))
			memcpy(p->data, src, p->size);
		src += p->size;
	}
}

/* the tuning file's value of a parameter, whatever became of the module's copy */
const u32 *tiz_param_tuned(const struct tiz_module *mod, const void *param)
{
	const u8 *src = (const u8 *)&tparams + mod->offset;
	const struct tiz_param *p;

	for (p = mod->param; p->data != param; p++)
		src += p->size;

	return (const u32 *)src;
}

void tiz_select_wdr(const struct tiz_module *mod, int wdr)
{
	const struct tiz_intp *t;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++)
		if (t->now)
			*t->now = wdr ? t->wdr_table : t->table;
}

void tiz_interpolate(const struct tiz_module *mod, u32 gain)
{
	const struct tiz_intp *t;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++)
		if (t->out)
			*t->out = tisp_simple_intp((s32)gain >> 16, gain & 0xffff,
						   t->now ? *t->now : t->table);
}

/*
 * Scale the tuned values by ratio / 128.  Above 128 a value moves towards
 * ratio_max instead, and stays if it is there already.
 */
void tiz_apply_ratio(const struct tiz_module *mod, u32 ratio, int wdr)
{
	const struct tiz_intp *t;
	const u32 *src;
	u32 v, room;
	int i;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++) {
		if (!t->ratio_max)
			continue;
		src = tiz_param_tuned(mod, wdr ? t->wdr_table : t->table);
		for (i = 0; i < TIZ_GAIN_POINTS; i++) {
			v = src[i];
			if (ratio <= TIZ_RATIO_UNITY) {
				v = v * ratio >> 7;
			} else {
				room = v < t->ratio_max ? t->ratio_max - v : 0;
				v += room * (ratio - TIZ_RATIO_UNITY) >> 7;
			}
			(*t->now)[i] = v;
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
