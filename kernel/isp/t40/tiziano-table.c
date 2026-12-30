/*
 * Common code of the tuning modules: parameter access, interpolation over
 * the gain.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-table.h"
#include "tiziano-tparams.h"

int tiz_pipe_init(const struct tiz_module *mod, int pipe)
{
	struct tiz_pipe *p = &mod->pipe[pipe];

	p->param = private_vmalloc(mod->param_size);
	p->val = private_vmalloc(mod->val_size);
	if (!p->param || !p->val) {
		tiz_pipe_deinit(mod, pipe);
		return -ENOMEM;
	}
	memset(p->param, 0, mod->param_size);
	memset(p->val, 0, mod->val_size);

	return 0;
}

void tiz_pipe_deinit(const struct tiz_module *mod, int pipe)
{
	struct tiz_pipe *p = &mod->pipe[pipe];

	if (p->param)
		private_vfree(p->param);
	p->param = NULL;
	if (p->val)
		private_vfree(p->val);
	p->val = NULL;
}

int tiz_param_get(const struct tiz_module *mod, int pipe, void *buf, int *size)
{
	memcpy(buf, mod->pipe[pipe].param, mod->param_size);
	*size = mod->param_size;

	return 0;
}

void tiz_param_set(const struct tiz_module *mod, int pipe, const void *buf)
{
	memcpy(mod->pipe[pipe].param, buf, mod->param_size);
}

/* the module's parameters in the tuning file */
static const void *tiz_param_tuned(const struct tiz_module *mod, int pipe)
{
	return (const u8 *)tparamsN[pipe] + mod->offset;
}

void tiz_param_load(const struct tiz_module *mod, int pipe)
{
	memcpy(mod->pipe[pipe].param, tiz_param_tuned(mod, pipe), mod->param_size);
}

u32 tiz_lookup(const void *table, int size, u32 gain)
{
	int index = (s32)gain >> 16;
	int fraction = gain & 0xffff;

	switch (size) {
	case 1:
		return tisp_simple_intp_int8(index, fraction, table);
	case 2:
		return tisp_simple_intp_int16(index, fraction, table);
	default:
		return tisp_simple_intp(index, fraction, table);
	}
}

void tiz_interpolate(const struct tiz_module *mod, int pipe, u32 gain)
{
	const struct tiz_pipe *p = &mod->pipe[pipe];
	const struct tiz_intp *t;
	const u8 *table;
	u8 *out;
	u32 val;
	int i;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++) {
		table = (const u8 *)p->param + (p->wdr ? t->wdr_table : t->table);
		out = (u8 *)p->val + t->out;
		for (i = 0; i < t->num; i++) {
			val = tiz_lookup(table, t->size, gain);
			if (t->size == 1)
				*out = val;
			else if (t->size == 2)
				*(u16 *)out = val;
			else
				*(u32 *)out = val;
			table += t->size * TIZ_GAIN_POINTS;
			out += t->size;
		}
	}
}

void tiz_apply_ratio(const struct tiz_module *mod, int pipe, u32 ratio)
{
	const struct tiz_pipe *p = &mod->pipe[pipe];
	const u8 *tuned = tiz_param_tuned(mod, pipe);
	const struct tiz_intp *t;
	const u8 *src;
	u8 *dst;
	int room;
	int i;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++) {
		if (!t->ratio_max)
			continue;
		/* only tables of bytes are scaled */
		src = tuned + (p->wdr ? t->wdr_table : t->table);
		dst = (u8 *)p->param + (p->wdr ? t->wdr_table : t->table);
		for (i = 0; i < t->num * TIZ_GAIN_POINTS; i++) {
			if (ratio <= TIZ_RATIO_UNITY) {
				dst[i] = src[i] * ratio >> 7;
			} else {
				room = src[i] < t->ratio_max ? t->ratio_max - src[i] : 0;
				dst[i] = src[i] + ((ratio - TIZ_RATIO_UNITY) * room >> 7);
			}
		}
	}
}

enum tiz_gain_change tiz_update_gain(const struct tiz_module *mod, int pipe, u32 gain,
				     u32 step)
{
	struct tiz_pipe *p = &mod->pipe[pipe];
	bool first = p->gain == TIZ_GAIN_NONE;

	if (!first && tiz_absdiff(gain, p->gain) < step)
		return TIZ_GAIN_KEEP;
	p->gain = gain;

	return first ? TIZ_GAIN_FIRST : TIZ_GAIN_MOVED;
}
