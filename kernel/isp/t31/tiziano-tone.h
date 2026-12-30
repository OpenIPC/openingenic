/*
 * Tone mapping part of the T31 ISP: lens distortion correction (HLDC), defog,
 * adaptive dynamic range (ADR) and wide dynamic range (WDR).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_TONE_H__
#define __TIZIANO_TONE_H__

#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/string.h>
#include <linux/errno.h>

#include <tx-isp-debug.h>
#include <txx-funcs.h>

#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

/* ---- parameters ---- */

/*
 * One tuning table.  The tables of a module lie in the tuning file one after
 * the other, in the order of their parameter ids.
 */
struct tone_param {
	void *data;
	u32 size;
};

#define TONE_PARAM(x)	{ (x), sizeof(x) }

static inline void write_pairs(u32 reg, const u32 *v, int n, u32 mask)
{
	int i;

	for (i = 0; i < n; i += 2)
		system_reg_write(reg + i * 2, (v[i + 1] & mask) << 16 | (v[i] & mask));
}

/* four fields at bits 0, 8, 16 and 24 */
static inline void write_quad(u32 reg, const u32 *v)
{
	system_reg_write(reg, v[3] << 24 | v[2] << 16 | v[1] << 8 | v[0]);
}

/* y at x on the line from (x0, y0) to (x1, y1), for any order of the values */
static inline u32 tone_interpolate(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	u32 dx = x1 > x0 ? x1 - x0 : x0 - x1;
	u32 d = x > x0 ? x - x0 : x0 - x;

	return y1 < y0 ? y0 - d * (y0 - y1) / dx : y0 + d * (y1 - y0) / dx;
}

/* ---- HLDC ---- */

int tisp_hldc_con_par_cfg(void);
int tisp_hldc_par_refresh(int enable);
int tiziano_hldc_params_refresh(void);

/* ---- defog ---- */

int tisp_defog_process(void);

/* ---- ADR ---- */

/* Tables of tone_block_weights(), each of 32 entries (radius: 31). */
struct tone_weights {
	int unit;			/* of the distances: 8 or 4 pixels */
	u32 *radius;
	u32 *count[3];			/* scratch */
	u32 *sum[5];			/* scratch */
	u32 *lut[5];			/* the result: 22, 12, 21, 02, 20 */
};

int tone_distance_class(int y, int x, int cy, int cx, const u32 *radius, int unit);
void tone_block_weights(const struct tone_weights *t, int w, int h, u32 size);

int tisp_adr_process(void);
int tiziano_adr_params_refresh(void);

/* ---- WDR ---- */

int tisp_wdr_process(void);
int tiziano_wdr_params_refresh(void);
int tiziano_wdr_dn_params_refresh(void);

#endif
