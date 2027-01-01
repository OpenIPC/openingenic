/* SPDX-License-Identifier: MIT
 * Per-block noise reduction strength from the difference of two frames
 * (T10, T20, T30). */
#include <stdlib.h>
#include <string.h>
#include "image.h"

static int min(int a, int b) { return a < b ? a : b; }

/*
 * The frame, without its first eight lines and columns, is divided into
 * blocks, and those into cells of stepx x stepy.  A cell counts how many
 * frames it has been still, up to limit; the count becomes both nibbles of
 * the cell's bytes in map, which has half the width of the frame.
 */
struct grid { int bh, bw, stepy, stepx, r, hot, cell, busy; };

/* |sum of a - sum of b| over n x n pixels */
static int window(const uint8_t *a, const uint8_t *b, int stride, int n)
{
	int x, y, sum = 0;
	for (y=0; y<n; y++, a+=stride, b+=stride)
		for (x=0; x<n; x++) sum += a[x] - b[x];
	return abs(sum);
}

static void borders(uint8_t *map, int w, int h, int right, int bottom)
{
	int y, half = w/2, first = (w-right)/2;
	for (y=0; y<8; y++) memcpy(map + y*half, map + 8*half, half);
	for (y=h-bottom; y<h; y++) memcpy(map + y*half, map + (h-bottom-1)*half, half);
	for (y=0; y<h; y++, map+=half) {
		memset(map, map[4], 4);
		if (right) memset(map+first, map[first-1], half-first);
	}
}

static void filter(uint8_t *map, uint8_t *still, const uint8_t *img,
	const uint8_t *ref, int w, int h, const struct grid *g, int hits, int limit, int tiles)
{
	int n = tiles ? 2*g->r & ~7 : 2*g->r;
	int ny = (g->bh - 2*g->r)/g->stepy + 1, nx = (g->bw - 2*g->r)/g->stepx + 1;
	int rows = (h-8)/g->bh, cols = (w-8)/g->bw;
	int area = 4*g->r*g->r, busy = 0, by, bx, y, x, j;

	for (by=0; by<rows; by++) for (bx=0; bx<cols; bx++) {
		int y0 = 8 + by*g->bh, x0 = 8 + bx*g->bw, hot = 0, moving;
		for (y=0; y<ny; y++) for (x=0; x<nx; x++) {
			int at = (y0 + y*g->stepy)*w + x0 + x*g->stepx;
			hot += window(img+at, ref+at, w, n) > area*g->hot;
		}
		moving = hot >= hits;
		busy += moving;
		for (y=0; y<ny; y++) for (x=0; x<nx; x++) {
			uint8_t *s = still + ((by*ny + y)*cols + bx)*nx + x;
			int at = (y0 + y*g->stepy)*w + x0 + x*g->stepx;
			if (moving && (busy > g->busy || window(img+at, ref+at, w, n) > area*g->cell)) *s = 0;
			else if (*s < limit) ++*s;
			else if (!tiles) *s = limit;
			/* large steps may lead out of the frame: not in the original */
			int left = (x0 + x*g->stepx)/2, len = min(g->stepx/2, w/2 - left);
			for (j=y0+y*g->stepy; j<min(y0+(y+1)*g->stepy, h) && len>0; j++)
				memset(map + j*(w/2) + left, *s | *s<<4, len);
		}
	}
	borders(map, w, h, (w-8)%g->bw, (h-8)%g->bh);
}

#define ARGS uint8_t *map, uint8_t *still, const uint8_t *img, const uint8_t *ref, int w, int h, \
	int bh, int bw, int stepy, int stepx, int r, int hot, int cell, int hits, int wide, int unused, \
	int limit, int busy, int bh2, int bw2, int stepy2, int stepx2, int r2, int less, int busy2
#define GRID w == wide ? (struct grid){ bh, bw, stepy, stepx, r, hot, cell, busy } \
	: (struct grid){ bh2, bw2, stepy2, stepx2, r2, hot-less, cell-less, busy2 }

/* The first grid is for frames of width wide, the second for all others. */
void filter2D(ARGS)
{
	struct grid g = GRID;
	filter(map, still, img, ref, w, h, &g, hits, limit, 0);
}

/* The same with windows cut down to tiles of 8x8 pixels. */
void filter2D_SIMD(ARGS)
{
	struct grid g = GRID;
	filter(map, still, img, ref, w, h, &g, hits, limit, 1);
}

/* Mark each block of 32x32 pixels that differs by more than thr on average.
 * map is for a frame three times as wide and high, two pixels per byte. */
void ncuSAD(uint8_t *map, const uint8_t *a, const uint8_t *b, int w, int h, int thr)
{
	int bx, by, x, y;
	for (by=0; by<h/32; by++) for (bx=0; bx<w/32; bx++) {
		int sum = 0;
		for (y=by*32; y<by*32+32; y++) for (x=bx*32; x<bx*32+32; x++) sum += abs(a[y*w+x] - b[y*w+x]);
		for (y=0; y<96; y++) memset(map + (by*96+y)*w*3/2 + bx*48, sum>>10 > thr ? 0x11 : 0, 48);
	}
}
