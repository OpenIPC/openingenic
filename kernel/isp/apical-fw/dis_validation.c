/*
 * The ISP firmware of T10, T20 and T30: which zones' motion can be trusted.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>

#include "dis.h"

/*
 * The mean difference and the largest of the best ones.  Each row adds its
 * first block cols times, and the next row begins one block further on.
 */
int get_common_estimations(const struct dis_block *blocks, u32 cols, u32 rows,
			   u32 *mean_diff, s32 *max_min_diff)
{
	u32 row, col, sum = 0;
	s32 largest = 0;

	if (!blocks)
		return -1;
	for (row = 0; row < rows; row++, blocks++)
		for (col = 0; col < cols; col++) {
			sum += blocks->max_diff;
			largest = max(largest, blocks->min_diff);
		}
	*mean_diff = sum / (rows * cols);
	*max_min_diff = largest;
	return 0;
}

/* Smooth areas look the same everywhere. */
int validate_smooth_test(const struct dis_block *block, s32 threshold)
{
	return block->max_diff - block->min_diff > threshold;
}

/* threshold: percent */
int validate_complexity_test(const struct dis_block *block, s32 threshold)
{
	return (block->max_diff - block->min_diff) * 100 / (block->max_diff + 1) > threshold;
}

/* 1 in the corners of the picture. */
int validate_borders(s32 x, s32 y, s32 width, s32 height, s32 border)
{
	return (x < border || x > width - border) &&
	       (y < border || y > height - border);
}

int validate_motion_vectors(struct dis_context *ctx, struct dis_block *blocks, s32 cols, s32 rows)
{
	int i, n;

	if (!ctx || !blocks)
		return -1;

	/* the hardware can have more zones than there are blocks */
	n = min(cols * rows, DIS_MAX_BLOCKS);
	for (i = 0; i < n; i++)
		blocks[i].valid = validate_smooth_test(&blocks[i], 10) &&
				  validate_complexity_test(&blocks[i], 75);
	return 0;
}
