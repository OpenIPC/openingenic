/*
 * Common to the T21 3A (AE, AF, AWB), gamma, black level and lens shading
 * code: the ISP core's services and the tables of tuning parameters.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_3A_H__
#define __TIZIANO_3A_H__

#include <linux/bug.h>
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
 * One tunable array. A module's arrays have consecutive parameter ids, and
 * lie in struct tisp_tuning one after the other in the same order.
 */
struct tisp_param {
	void *data;
	u32 size;
};

#define TISP_PARAM(a)	{ (a), sizeof(a) }		/* an array */
#define TISP_PARAM1(v)	{ &(v), sizeof(v) }	/* one variable */

/* takes a module's arrays from the tuning set in use, where they start at "first" */
static inline void tisp_params_load(const struct tisp_param *p, int n, const void *first)
{
	for (; n; n--, p++) {
		memcpy(p->data, first, p->size);
		first += p->size;
	}
}

/* the array with parameter id "id" in a table that starts at id "first" */
static inline const struct tisp_param *tisp_param_find(const struct tisp_param *p, int n, int first, int id)
{
	return (unsigned int)(id - first) < n ? &p[id - first] : NULL;
}

#endif /* __TIZIANO_3A_H__ */
