/* SPDX-License-Identifier: MIT
 * Fast scaling down of NV12 frames: a small box filter for luma, nearest
 * pixel for chroma.  The last 15 lines and columns are not filtered. */
#include <string.h>
#include "image.h"

/* where filtering ends; 16 bits wide as in the original, so that nothing is
 * left out if n < 15 */
static unsigned inner(unsigned n) { return (n-15) & 0xffff; }

/* eight lines more, copies of the last one */
static void pad_lines(uint8_t *dy, uint8_t *duv, unsigned dw, unsigned dh)
{
	int i;
	if (!dh) return;	/* there is no last line to copy */
	dy += dw*dh;
	for (i=0; i<8; i++, dy += dw) memcpy(dy, dy-dw, dw);
	if (dh < 2) return;
	duv += dh/2*dw;
	for (i=0; i<4; i++, duv += dw) memcpy(duv, duv-dw, dw);
}

/* the eight neighbours of p */
static unsigned ring(const uint8_t *p, int stride)
{
	const uint8_t *a = p-stride, *b = p+stride;
	return a[-1]+a[0]+a[1] + p[-1]+p[1] + b[-1]+b[0]+b[1];
}

/* 4x4 pixels, p being the second of the second line */
static unsigned box(const uint8_t *p, int stride)
{
	unsigned s = 0;
	int i;
	for (i=0, p-=stride; i<4; i++, p+=stride) s += p[-1]+p[0]+p[1]+p[2];
	return s;
}

static int scale(const uint8_t *sy, uint8_t *dy, const uint8_t *suv, uint8_t *duv,
	unsigned stride, unsigned dw, unsigned dh, unsigned xstep, unsigned ystep,
	int pad, unsigned (*sum)(const uint8_t *, int), int shift)
{
	uint8_t *d = dy;
	unsigned x, y;

	for (y=0; y<dh; y++) {
		const uint8_t *s = sy + ((y*ystep>>4)+1)*stride + 1;
		for (x=0; x<dw; x++) {
			const uint8_t *p = s + (x*xstep>>4);
			*d++ = y<=inner(dh) && x<=inner(dw) ? sum(p, stride)>>shift : *p;
		}
	}
	for (y=0, d=duv; y<dh/2; y++) {
		const uint8_t *s = suv + ((y*ystep>>4)+1)*stride + 2;
		for (x=0; x<dw/2; x++) {
			const uint8_t *p = s + (x*xstep>>4)*2;
			*d++ = p[0];
			*d++ = p[1];
		}
	}
	if (pad == 1) pad_lines(dy, duv, dw, dh);
	return 0;
}

int nv12_scaler_16(const uint8_t *sy, uint8_t *dy, const uint8_t *suv, uint8_t *duv,
	uint16_t stride, int unused, uint16_t dw, uint16_t dh, uint8_t xstep,
	uint8_t ystep, uint8_t pad)
{
	return scale(sy, dy, suv, duv, stride, dw, dh, xstep, ystep, pad, box, 4);
}

int nv12_scaler_8(const uint8_t *sy, uint8_t *dy, const uint8_t *suv, uint8_t *duv,
	uint16_t stride, int unused, uint16_t dw, uint16_t dh, uint8_t xstep,
	uint8_t ystep, uint8_t pad)
{
	return scale(sy, dy, suv, duv, stride, dw, dh, xstep, ystep, pad, ring, 3);
}

#if defined(T21) || defined(T23)

/* the four corners of the ring */
static unsigned corners(const uint8_t *p, int stride)
{
	return p[-stride-1]+p[-stride+1]+p[stride-1]+p[stride+1];
}

static int position(int i, unsigned n, unsigned dn)
{
	uint16_t p = (unsigned)((i+0.5)*((float)n/(float)dn) - 0.5);
	return p < n ? p : n-1;
}

/* Fill the tables of nv12_scaler_8_v3: for each line the offsets of three
 * successive source lines (three arrays of dh), for each column its source. */
void nv12_scaler_8_init(uint16_t sw, uint16_t sh, uint16_t dw, uint16_t dh,
	int stride, int *rows, int *cols)
{
	int i, k, y;
	for (i=0; i<dh; i++) for (k=0, y=position(i, sh, dh); k<3; k++) {
		rows[k*dh+i] = y*stride;
		if (y < sh-1) y++;
	}
	for (i=0; i<dw; i++) cols[i] = position(i, sw, dw);
}

/* Filtered columns are ring, corners, ring, ... of the 3x3 pixels that start
 * at the table's position. */
int nv12_scaler_8_v3(const uint8_t *sy, uint8_t *dy, const uint8_t *suv, uint8_t *duv,
	int unused1, int unused2, uint16_t dw, uint16_t dh, const int *rows,
	const int *cols, uint8_t pad)
{
	/* below 15 the original's limits wrap around and it runs wild */
	unsigned h = dh<15 ? 0 : dh-15, w = dw<15 ? 0 : (dw-14)/2*2, x, y;
	uint8_t *d = dy;

	for (y=0; y<dh; y++) {
		const uint8_t *a = sy+rows[y], *b = sy+rows[dh+y], *c = sy+rows[2*dh+y];
		for (x=0; y<h && x<w; x+=2) {
			int p = cols[x], q = cols[x+1];
			*d++ = (a[p]+a[p+1]+a[p+2] + b[p]+b[p+2] + c[p]+c[p+1]+c[p+2]) >> 3;
			*d++ = (a[q]+a[q+2]+c[q]+c[q+2]) >> 2;
		}
		for (; x<dw; x++) *d++ = b[cols[x]];
	}
	for (y=0, d=duv; y<dh/2; y++) for (x=0; x<dw/2; x++) {
		const uint8_t *p = suv + rows[y] + cols[x]*2;
		*d++ = p[0];
		*d++ = p[1];
	}
	if (pad == 1) pad_lines(dy, duv, dw, dh);
	return 0;
}

/* Whole steps; filtered lines are ring, corners, ring, ...  As in the original
 * the unfiltered lines at the bottom come one line too high: they replace the
 * last filtered line, and the last line of dst is not written. */
int nv12_scaler_8_v4(const uint8_t *sy, uint8_t *dy, const uint8_t *suv, uint8_t *duv,
	uint16_t stride, int unused, uint16_t dw, uint16_t dh, uint8_t xstep,
	uint8_t ystep, uint8_t pad)
{
	/* below 15 the original's limits wrap around and it runs wild */
	unsigned h = dh<17 ? 0 : (dh-15)/2*2, w = dw<15 ? 0 : dw-15, x, y;
	const uint8_t *s = sy+stride;
	uint8_t *d = dy;

	for (y=0; y<h; y++, s += ystep*stride) {
		for (x=0; x<w; x++) {
			const uint8_t *p = s + x*xstep + 1;
			*d++ = y&1 ? corners(p, stride)>>2 : ring(p, stride)>>3;
		}
		for (; x<dw; x++) *d++ = s[x*xstep];
	}
	if (h) d -= dw;
	for (; y<dh; y++, s += ystep*stride) for (x=0; x<dw; x++) *d++ = s[x*xstep];

	suv += (stride & ~1) + 2;
	for (y=0, d=duv; y<dh/2; y++, suv += ystep*stride & ~1) for (x=0; x<dw/2; x++) {
		*d++ = suv[x*xstep*2];
		*d++ = suv[x*xstep*2+1];
	}
	if (pad == 1) pad_lines(dy, duv, dw, dh);
	return 0;
}
#endif
