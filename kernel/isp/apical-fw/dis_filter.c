/*
 * The ISP firmware of T10, T20 and T30: low passes that tell shaking from panning.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/string.h>

#include <apical-isp/apical_isp_config.h>

#include "dis.h"

int iir_filter_reset(struct dis_context *ctx)
{
	if (!ctx)
		return -1;
	memset(&ctx->filter, 0, sizeof(ctx->filter));
	ctx->filter.limit_low = 20;
	ctx->filter.limit_high = 40;
	return 0;
}

/* These registers are free: they show the filters' values. */
static void iir_filter_show(s32 x, s32 y)
{
	apical_isp_mve_active_width_write(x);
	apical_isp_mve_active_height_write(y);
}

/*
 * One dimension of each filter.  path is the camera's way, the sum of all
 * motions; the output is what is left of it after a low pass.  The filters'
 * memory is not the context's: iir_filter_reset() does not clear it.
 */
struct iir_v2 {
	s32 path;
	s32 sum;
	s32 sum2;
};

static s32 iir_filter_v2_step(struct iir_v2 *f, s32 motion)
{
	f->path += motion;
	f->sum = f->sum * 7 / 8 + f->path;
	f->sum2 += f->sum - f->sum2 / 2;
	return f->path - f->sum2 / 16;
}

struct iir_v3 {
	s32 path;
	s32 smooth;
	s32 speed;
};

static s32 iir_filter_v3_step(struct iir_v3 *f, s32 motion, s32 *diff)
{
	f->path += motion;
	*diff = f->path - f->smooth;
	f->speed = (f->speed * 31 + *diff) / 32;
	f->smooth += f->speed;
	return f->path - f->smooth;
}

struct iir_v4 {
	s32 path;
	s32 average;
	s32 smooth;
	s32 speed;
};

static s32 iir_filter_v4_step(struct iir_v4 *f, s32 motion, s32 *diff)
{
	f->path += motion;
	f->average = (f->average * 31 + f->path) / 32;
	*diff = f->average - f->smooth;
	f->speed = (f->speed * 3 + *diff) / 4;
	f->smooth += f->speed;
	return f->path - f->smooth;
}

int iir_filter_v2(struct dis_context *ctx, struct dis_vector motion, struct dis_vector *out)
{
	static struct iir_v2 x, y;

	out->x = iir_filter_v2_step(&x, motion.x);
	out->y = iir_filter_v2_step(&y, motion.y);
	iir_filter_show(motion.x, motion.y);
	return 0;
}

int iir_filter_v4(struct dis_context *ctx, struct dis_vector motion, struct dis_vector *out)
{
	static struct iir_v4 x, y;
	struct dis_vector diff;

	out->x = iir_filter_v4_step(&x, motion.x, &diff.x);
	out->y = iir_filter_v4_step(&y, motion.y, &diff.y);
	iir_filter_show(diff.x, diff.y);
	return 0;
}

int iir_filter_v3(struct dis_context *ctx, struct dis_vector motion, struct dis_vector *out)
{
	static struct iir_v3 x, y;
	struct dis_vector diff;

	out->x = iir_filter_v3_step(&x, motion.x, &diff.x);
	out->y = iir_filter_v3_step(&y, motion.y, &diff.y);
	iir_filter_show(diff.x, diff.y);
	return 0;
}
