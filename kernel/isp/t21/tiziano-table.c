/*
 * Common code of the filter modules: parameter access, interpolation over
 * the gain, curves.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/string.h>
#include "tiziano-filters.h"
#include "tiziano-math.h"
#include "tiziano-table.h"
#include "tiziano-tparams.h"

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

int tiz_param_set(const struct tiz_module *mod, int id, const void *buf)
{
	const struct tiz_param *p = tiz_param_find(mod, id);

	if (!p)
		return -1;

	memcpy(p->data, buf, p->size);

	return p->apply;
}

void tiz_param_load(const struct tiz_module *mod)
{
	const u8 *src = (const u8 *)&tparams + mod->offset;
	const struct tiz_param *p;

	for (p = mod->param; p < mod->param + mod->param_num; p++) {
		memcpy(p->data, src, p->size);
		src += p->size;
	}
}

void tiz_interpolate(const struct tiz_module *mod, u32 gain)
{
	const struct tiz_intp *t;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++)
		*t->out = tisp_simple_intp((s32)gain >> 16, gain & 0xffff, t->table);
}

void tiz_write_curve(u32 reg, const u32 *curve, int n, int bits, u32 stren)
{
	int per_reg = 32 / bits;
	int i, j;
	u32 val;

	for (i = 0; i < n; i += per_reg) {
		val = 0;
		for (j = 0; j < per_reg && i + j < n; j++)
			val |= curve[i + j] * stren << (j * bits);
		system_reg_write(reg, val);
		reg += 4;
	}
}
