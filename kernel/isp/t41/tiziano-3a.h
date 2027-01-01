/*
 * Common to the T41 3A code (AE, AF, AWB): the ISP core's services and types.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_3A_H__
#define __TIZIANO_3A_H__

#include <linux/completion.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>
#include <txx-funcs.h>
#include "tiziano-math.h"
#include "tiziano-modules.h"
#include "tiziano-tparams.h"
#include "tiziano-core.h"

/* for an algorithm in user space, by device: there are new statistics */
extern struct completion ae_algo_comp[];

/* the black level's and the green balance's part of the digital gain, .10 linear */
int tisp_blc_ae_write_dgain(int dev, int exposure, u32 r, u32 g, u32 b);
int tisp_gib_ae_write_dgain(int dev, u32 r, u32 g, u32 b, u32 ir);

/* the zone statistics' grid is up to 15 x 15 */
#define TISP_MAX_NODES	15

/* the buffers with statistics are in KSEG0 */
#define TISP_DMA_ADDR(vaddr)	((u32)(vaddr) - 0x80000000)

static inline void tisp_push_event1(int dev, u32 id, u64 arg)
{
	struct tisp_event event = { .id = id, .arg = { arg } };

	tisp_event_push(dev, &event);
}

/* two or four values to a register */
static inline u32 tisp_pack2(const u16 *v)
{
	return v[1] << 16 | v[0];
}

static inline u32 tisp_pack3(const u16 *v)
{
	return v[2] << 16 | v[1] << 8 | v[0];
}

static inline u32 tisp_pack4(const u16 *v)
{
	return v[3] << 24 | v[2] << 16 | v[1] << 8 | v[0];
}

/* a mean; the weights are the user's and can all be 0, where the result was undefined */
static inline u32 tisp_mean(u32 sum, u32 weights)
{
	return weights ? sum / weights : 0;
}

/* the number of zones in a direction: it indexes the zone tables, and divides */
static inline u16 tisp_node_num(u16 num)
{
	return clamp_t(u16, num, 1, TISP_MAX_NODES);
}

/* for tisp_pm_cb.suspend: the registers from first to last, as pairs of address and value */
static inline void tisp_pm_save(u32 **buf, u32 first, u32 last)
{
	u32 reg;

	for (reg = first; reg <= last; reg += 4) {
		*(*buf)++ = reg;
		*(*buf)++ = system_reg_read(reg);
	}
}

static inline void tisp_pm_set(enum tisp_pm_module module, int (*get_regsize)(int dev, u32 *num),
			       int (*suspend)(int dev, u32 **buf), int (*resume)(int dev))
{
	tpm_cb[module].get_regsize = get_regsize;
	tpm_cb[module].suspend = suspend;
	tpm_cb[module].resume = resume;
}

#endif /* __TIZIANO_3A_H__ */
