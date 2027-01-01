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
#define TISP_PARAM_VI(a) { (a), sizeof((a)[0]) }	/* one per sensor, for the functions with "vi" */

/* takes a module's arrays from "from": the tuning set in use, or a message */
static inline void tisp_params_load_vi(const struct tisp_param *p, int n, int vi, const void *from)
{
	for (; n; n--, p++) {
		memcpy(p->data + vi * p->size, from, p->size);
		from += p->size;
	}
}

/* writes a module's arrays to buf, and their size to *size */
static inline void tisp_params_store_vi(const struct tisp_param *p, int n, int vi, void *buf, int *size)
{
	*size = 0;
	for (; n; n--, p++) {
		memcpy(buf + *size, p->data + vi * p->size, p->size);
		*size += p->size;
	}
}

/* the same for arrays that exist once */
static inline void tisp_params_load(const struct tisp_param *p, int n, const void *from)
{
	tisp_params_load_vi(p, n, 0, from);
}

static inline void tisp_params_store(const struct tisp_param *p, int n, void *buf, int *size)
{
	tisp_params_store_vi(p, n, 0, buf, size);
}

#endif /* __TIZIANO_3A_H__ */
