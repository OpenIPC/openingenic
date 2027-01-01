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

int tiz_pipe_init(const struct tiz_module *mod, int dev)
{
	struct tiz_pipe *p = &mod->pipe[dev];

	p->param = (u8 *)tparamsP[dev] + mod->offset;
	p->gain = TIZ_GAIN_NONE;
	p->val = private_vmalloc(mod->val_size);
	if (!p->val) {
		ISP_ERROR("no memory\n");
		return -ENOMEM;
	}
	memset(p->val, 0, mod->val_size);

	return 0;
}

void tiz_pipe_deinit(const struct tiz_module *mod, int dev)
{
	struct tiz_pipe *p = &mod->pipe[dev];

	if (p->val)
		private_vfree(p->val);
	p->val = NULL;
	p->param = NULL;
}

int tiz_param_get(const struct tiz_module *mod, int dev, void *buf, u32 *size)
{
	memcpy(buf, mod->pipe[dev].param, mod->param_size);
	*size = mod->param_size;

	return 0;
}

void tiz_param_set(const struct tiz_module *mod, int dev, const void *buf)
{
	memcpy(mod->pipe[dev].param, buf, mod->param_size);
}

void tiz_interpolate(const struct tiz_module *mod, int dev, u32 gain)
{
	const struct tiz_pipe *p = &mod->pipe[dev];
	/* beyond the last point it is that one's value, for negative gains too */
	u32 index = (s32)gain >> 16;
	int fraction = gain & 0xffff;
	const struct tiz_intp *t;
	int i;

	/* there was no memory for them */
	if (!p->val)
		return;

	for (t = mod->intp; t < mod->intp + mod->intp_num; t++) {
		const void *table = (const u8 *)p->param + t->table;
		void *out = (u8 *)p->val + t->out;

		for (i = 0; i < t->num; i++) {
			if (t->size == 1)
				((u8 *)out)[i] = tisp_simple_intp_int8(index, fraction,
						(const u8 *)table + i * TIZ_GAIN_POINTS);
			else
				((u16 *)out)[i] = tisp_simple_intp_int16(index, fraction,
						(const u16 *)table + i * TIZ_GAIN_POINTS);
		}
	}
}

enum tiz_gain_change tiz_update_gain(const struct tiz_module *mod, int dev, u32 gain,
				     u32 step)
{
	struct tiz_pipe *p = &mod->pipe[dev];
	bool first = p->gain == TIZ_GAIN_NONE;

	if (!first && tiz_absdiff(gain, p->gain) < step)
		return TIZ_GAIN_KEEP;
	p->gain = gain;

	return first ? TIZ_GAIN_FIRST : TIZ_GAIN_MOVED;
}
