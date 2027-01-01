/*
 * Tone mapping part of the T21 ISP: defog.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_TONE_H__
#define __TIZIANO_TONE_H__

#include <linux/kernel.h>
#include <linux/types.h>

#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-modules.h"

/* y at x on the line from (x0, y0) to (x1, y1), for any order of the values */
static inline u32 tone_interpolate(u32 x, u32 x0, u32 x1, u32 y0, u32 y1)
{
	u32 dx = x1 > x0 ? x1 - x0 : x0 - x1;
	u32 d = x > x0 ? x - x0 : x0 - x;

	return y1 < y0 ? y0 - d * (y0 - y1) / dx : y0 + d * (y1 - y0) / dx;
}

/* ---- defog ---- */

/* what Tiziano_defog_fpga() works on; a curve has five points */
struct tiziano_defog {
	/* the statistics, per block */
	u32 *mean_r;
	u32 *mean_g;
	u32 *mean_b;
	u32 *mean_y;
	u32 *detail;
	u32 *variance;
	/* transmission, in percent, over the luma */
	int *block_t_x;
	int *block_t_y;
	/* the least detail expected, over the luma */
	int *detail_x;
	int *detail_y;
	/* transmission to add, over the variance */
	int *color_var_x;
	int *color_var_y;
	int *para;
	/* the result, per block */
	u32 *transmit_t;
	u32 *air_light_r;
	u32 *air_light_g;
	u32 *air_light_b;
};

void Tiziano_defog_fpga(struct tiziano_defog d);
int tiziano_defog_algorithm(void);
int tisp_defog_process(void);
void tiziano_defog_get_data(const u32 *buf);
int tiziano_defog_interrupt_static(void);
int tiziano_defog_params_init(void);
int tiziano_defog_params_refresh(void);

#endif /* __TIZIANO_TONE_H__ */
