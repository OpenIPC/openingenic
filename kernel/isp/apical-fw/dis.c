/*
 * The ISP firmware of T10, T20 and T30: the image stabilisation's steps.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>
#include <linux/string.h>

#include "dis.h"

#define FLOAT_0_1	0x3dcccccd
#define FLOAT_0_45	0x3ee66666

static struct dis_context dis_global_static;

int dis_get_default_settings(struct dis_settings *settings)
{
	if (!settings)
		return -1;
	settings->method = 0;
	settings->cols = 16;
	settings->rows = 16;
	settings->max_x = 200;
	settings->max_y = 140;
	settings->reserved = 5;
	settings->sigma = 2;
	settings->reserved2 = 5;
	return 0;
}

int dis_reset(struct dis_context *ctx)
{
	if (!ctx || iir_filter_reset(ctx))
		return -1;
	return 0;
}

int dis_set_settings(struct dis_context *ctx, const struct dis_settings *settings)
{
	if (!ctx || !settings)
		return -1;
	ctx->settings = *settings;
	return 0;
}

int dis_get_settings(struct dis_context *ctx, struct dis_settings *settings)
{
	if (!ctx || !settings)
		return -1;
	*settings = ctx->settings;
	return 0;
}

int dis_check_settings(struct dis_settings settings)
{
	return 0;
}

int dis_open(struct dis_context **ctx, struct dis_settings settings, u32 type)
{
	struct dis_context *new = &dis_global_static;

	/* there is one context, for type 1; another type wrote through NULL */
	if (!ctx || type != 1)
		return -1;

	memset(new, 0, sizeof(*new));
	new->type = type;
	*ctx = new;
	new->settings = settings;
	new->damping_x = FLOAT_0_45;
	new->damping_y = FLOAT_0_45;
	new->filter.gain = FLOAT_0_1;
	new->filter.limit_low = 20;
	new->filter.limit_high = 40;
	new->estimate = get_gmv_gauss_method_fast_v2;
	if (settings.method)
		return 0;
	return get_gmv_gauss_init(&new->lut, settings.sigma);
}

int dis_close(struct dis_context *ctx)
{
	return ctx ? 0 : -1;
}

int dis_clip_gmv_vector(struct dis_context *ctx, struct dis_vector *vec)
{
	if (!ctx)
		return -1;
	/* in this order: a negative limit gives itself */
	vec->x = min(max(vec->x, -ctx->settings.max_x), ctx->settings.max_x);
	vec->y = min(max(vec->y, -ctx->settings.max_y), ctx->settings.max_y);
	return 0;
}

/* From the zones' motion to the picture's and to how it is to be corrected. */
int dis_analyze(struct dis_context *ctx, struct dis_block *blocks,
		struct dis_vector *correction, struct dis_vector *motion)
{
	struct dis_vector raw = { 0, 0 }, out = { 0, 0 };
	s32 cols, rows;
	int ret;

	if (!ctx)
		return -1;
	cols = ctx->settings.cols;
	rows = ctx->settings.rows;
	if (validate_motion_vectors(ctx, blocks, cols, rows))
		return -1;
	if (ctx->estimate(ctx, blocks, cols, rows, &raw))
		return -1;

	ret = iir_filter_v2(ctx, raw, &out);
	dis_clip_gmv_vector(ctx, &out);
	*correction = out;
	*motion = raw;
	return ret;
}

/* Mark the blocks within a quarter of a motion; without one, all. */
int dis_update_bg_map(struct dis_context *ctx, const struct dis_block *blocks,
		      const struct dis_vector *motion)
{
	int i, count, n = min(ctx->settings.cols * ctx->settings.rows, DIS_MAX_BLOCKS);
	s32 x, y, dx, dy, x_min, x_max, y_min, y_max;

	memset(ctx->background, 0xff, sizeof(ctx->background));
	if (!motion)
		return n;

	x = motion->x << 8;
	y = motion->y << 8;
	dx = abs(motion->x) << 6;
	dy = abs(motion->y) << 6;
	x_min = (x - dx) / 256;
	x_max = (x + dx) / 256;
	y_min = (y - dy) / 256;
	y_max = (y + dy) / 256;

	count = n;
	for (i = 0; i < n; i++) {
		const struct dis_vector *v = &blocks[i].motion;

		if (v->x < x_min || v->x > x_max || v->y < y_min || v->y > y_max) {
			ctx->background[i / 32] &= ~(1u << (i % 32));
			count--;
		}
	}
	return count;
}
