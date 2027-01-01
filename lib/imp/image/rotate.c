/* SPDX-License-Identifier: MIT
 * NV12 rotation by 90 degrees.  Only whole blocks of 32x32 luma pixels are
 * turned; the lines and columns that remain are left as they are. */
#include "image.h"
#include "mxu2.h"

static int width, height;

void nv12_rotate_init(int w, int h)
{
	width = w;
	height = h;
}

/* Line j of s becomes column j of d, 16 bytes each, in units of c bytes. */
static void transpose(uint8_t *d, int dstep, const uint8_t *s, int sstep, int c)
{
#ifdef MXU2
	if (c == 1) mxu_turn16(d, dstep, s, sstep);
	else mxu_turn8(d, dstep, s, sstep);
#else
	int x, y, n = 16/c;
	for (y=0; y<n; y++, s += sstep, d += c) for (x=0; x<n; x++) {
		d[x*dstep] = s[c*x];
		if (c == 2) d[x*dstep+1] = s[2*x+1];
	}
#endif
}

/* Turn a plane of w x h units of c bytes, in tiles that fit the data cache.
 * Unit (x,y) goes to line x, or w-1-x if left, and to column h-1-y, or y if
 * left. */
static void turn(uint8_t *dst, int dstride, const uint8_t *src, int sstride,
	int w, int h, int c, int left)
{
	int x, y, n = 16/c;

	for (y=0; y<h; y+=n) for (x=0; x<w; x+=n) {
		const uint8_t *s = src + y*sstride + x*c;
		if (left) transpose(dst + (w-1-x)*dstride + y*c, -dstride, s, sstride, c);
		else transpose(dst + x*dstride + (h-n-y)*c, dstride, s + (n-1)*sstride, -sstride, c);
	}
}

static void rotate(const uint8_t *src, uint8_t *dst, int left)
{
	int w = width/32*32, h = height/32*32;
	turn(dst, height, src, width, w, h, 1, left);
	/* The original turned left puts most of the chroma one line too low if height/32
	 * is odd, the last one behind the frame. */
	turn(dst+width*height, height, src+width*height, width, w/2, h/2, 2, left);
}

void nv12_left_rotate_90(void *unused, const uint8_t *src, uint8_t *dst)
{
	mxu_unlock();
	rotate(src, dst, 1);
}

void nv12_right_rotate_90(void *unused, const uint8_t *src, uint8_t *dst)
{
	mxu_unlock();
	rotate(src, dst, 0);
}
