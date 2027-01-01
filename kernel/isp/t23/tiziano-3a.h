/*
 * Common to the T23 3A (AE, AF, AWB), gamma, black level and lens shading
 * code: the ISP core's services and the tables of tuning parameters.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_3A_H__
#define __TIZIANO_3A_H__

#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/errno.h>
#include "include/tx-isp-debug.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"
#include "tiziano-tparams.h"
#include "tiziano-core.h"

/*
 * One tunable array. A module's arrays lie in struct tisp_tuning, and in the
 * tuning tool's messages, one after the other in the same order.
 */
struct tisp_param {
	void *data;
	u32 size;
};

#define TISP_PARAM(a)	{ (a), sizeof(a) }		/* an array */
#define TISP_PARAM1(v)	{ &(v), sizeof(v) }	/* one variable */

/* takes a module's arrays from "from": the tuning set in use, or a message */
static inline void tisp_params_load(const struct tisp_param *p, int n, const void *from)
{
	for (; n; n--, p++) {
		memcpy(p->data, from, p->size);
		from += p->size;
	}
}

/* writes a module's arrays to buf, and their size to *size */
static inline void tisp_params_store(const struct tisp_param *p, int n, void *buf, int *size)
{
	*size = 0;
	for (; n; n--, p++) {
		memcpy(buf + *size, p->data, p->size);
		*size += p->size;
	}
}

#endif /* __TIZIANO_3A_H__ */
