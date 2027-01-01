/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include <string.h>

#include "helix_t20.h"

#define BLOCK 32

static bool changed(const uint8_t *a, const uint8_t *b, int stride, int limit)
{
	int x, y, sum = 0;

	for (y = 0; y < BLOCK; y++, a += stride, b += stride)
		for (x = 0; x < BLOCK; x++)
			sum += abs(a[x] - b[x]);
	return sum / (BLOCK * BLOCK) > limit;
}

void ncu_mark_changes(uint8_t *mark, const uint8_t *before, const uint8_t *now,
		      int width, int height, int limit)
{
	int bx, by, y;

	for (by = 0; by < height / BLOCK; by++)
		for (bx = 0; bx < width / BLOCK; bx++) {
			int at = by * BLOCK * width + bx * BLOCK;
			int value = changed(before + at, now + at, width, limit) ? 0x11 : 0;

			/* 96 lines of 48 bytes, width * 3 / 2 apart */
			for (y = 0; y < 3 * BLOCK; y++)
				memset(mark + by * width * 144 + bx * 48 + y * (width * 3) / 2, value, 48);
		}
}
