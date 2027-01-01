/*
 * The ISP firmware of T10, T20 and T30: the picture's motion out of its zones'.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>

#include "dis.h"

/*
 * All methods look for the zone whose motion has the most others near it.  A
 * zone counts by exp() of the squared distance.
 */
u32 get_exp(u32 distance, const struct dis_gauss_lut *lut)
{
	return distance < lut->size ? lut->values[distance] : 0;
}

int get_gmv_gauss_init(struct dis_gauss_lut *lut, u32 sigma)
{
	if (!lut)
		return -1;

	switch (sigma) {
	case 2:
		lut->values = exp_lut_2fx;
		break;
	case 4:
		lut->values = exp_lut_4fx;
		break;
	case 8:
		lut->values = exp_lut_8fx;
		break;
	case 16:
		lut->values = exp_lut_16fx;
		break;
	default:
		return -1;
	}
	lut->sigma = sigma;
	lut->size = DIS_GAUSS_LUT_SIZE;
	return 0;
}

static u32 vector_distance(const struct dis_vector *a, const struct dis_vector *b)
{
	s32 dx = a->x - b->x, dy = a->y - b->y;

	return dx * dx + dy * dy;
}

static int dis_block_count(const struct dis_context *ctx)
{
	return min(ctx->settings.cols * ctx->settings.rows, DIS_MAX_BLOCKS);
}

/* Only the valid blocks. */
int get_gmv_gauss_method_fast_v1(struct dis_context *ctx, const struct dis_block *blocks,
				 s32 cols, s32 rows, struct dis_vector *motion)
{
	int i, j, best = -1, n = cols * rows;
	u32 best_sum = 0;

	if (!ctx)
		return -1;

	for (i = 0; i < n; i++) {
		u32 sum = 0;

		if (!blocks[i].valid)
			continue;
		for (j = 0; j < n; j++)
			if (blocks[j].valid)
				sum += get_exp(vector_distance(&blocks[i].motion,
							       &blocks[j].motion), &ctx->lut);
		if (sum > best_sum) {
			best_sum = sum;
			best = i;
		}
	}

	if (best < 0) {
		motion->x = 0;
		motion->y = 0;
	} else {
		*motion = blocks[best].motion;
	}
	return 0;
}

/* All blocks; standing still wins if it has two thirds of the best. */
int get_gmv_gauss_method_fast_v2(struct dis_context *ctx, const struct dis_block *blocks,
				 s32 cols, s32 rows, struct dis_vector *motion)
{
	static const struct dis_vector still;
	int i, j, best = -1, n = dis_block_count(ctx);
	u32 best_sum = 0, still_sum = 0;

	for (i = 0; i < n; i++) {
		u32 sum = 0;

		for (j = 0; j < n; j++)
			if (j != i)
				sum += get_exp(vector_distance(&blocks[j].motion,
							       &blocks[i].motion), &ctx->lut);
		if (sum > best_sum || best < 0) {
			best_sum = sum;
			best = i;
		}
		still_sum += get_exp(vector_distance(&blocks[i].motion, &still), &ctx->lut);
	}

	/* without blocks the words before them were taken */
	if (best < 0 || best_sum < still_sum * 3 >> 1) {
		motion->x = 0;
		motion->y = 0;
	} else {
		*motion = blocks[best].motion;
	}
	return 0;
}

/*
 * The blocks that moved along the last time; the longer a motion, the larger
 * the distances that count.
 */
int get_gmv_gauss_method_fast_v3(struct dis_context *ctx, const struct dis_block *blocks,
				 s32 cols, s32 rows, struct dis_vector *motion)
{
	int i, j, best = -1, n = dis_block_count(ctx);
	const u32 *map = ctx->background;
	u32 best_sum = 0;

	for (i = 0; i < n; i++) {
		static const struct dis_vector still;
		u32 scale, sum;

		if (!(map[i / 32] >> (i % 32) & 1))
			continue;
		scale = (ctx->lut.size << 14) /
			(vector_distance(&blocks[i].motion, &still) + 1) + 1;
		sum = 1;
		for (j = 0; j < n; j++)
			if (j != i && (map[j / 32] >> (j % 32) & 1))
				sum += get_exp(scale * vector_distance(&blocks[j].motion,
								       &blocks[i].motion) >> 14,
					       &ctx->lut);
		if (sum > best_sum) {
			best_sum = sum;
			best = i;
		}
	}

	if (best >= 0) {
		*motion = blocks[best].motion;
		if (dis_update_bg_map(ctx, blocks, motion) >= 20)
			return 0;
	}

	/* too few agree: no motion, and start again with all blocks */
	motion->x = 0;
	motion->y = 0;
	dis_update_bg_map(ctx, blocks, NULL);
	return 0;
}
