/* SPDX-License-Identifier: MIT
 * NV12 scaling: bilinear, with a few nearest-neighbour special cases. */
#include <stdlib.h>
#include <string.h>
#include "image.h"
#include "mxu2.h"

/* One axis: destination position i takes (16-f)/16 of source position p[i]
 * and f/16 of the next one; w[i] is 16-f << 16 | f.  The last of the n source
 * positions is its own next one. */
struct axis { uint32_t *w; uint16_t *p; int n; };
#define NEAREST 0x100000

static void set(struct axis *a, int i, float x)
{
	int p = x, f = (int)((x-p)*16.0f + 0.5);
	a->w[i] = (16-f) << 16 | f;
	a->p[i] = p < a->n ? p : a->n-1;	/* chroma of an odd size */
}

/* upper left corners of the pixels coincide */
static void corner(struct axis *a, int dn, int n, float scale)
{
	int i;
	a->n = n;
	for (i=0; i<dn; i++) set(a, i, i*scale);
}

/* All sums below stay under 65536, so that two of them fit into a word. */
static uint32_t mix(uint32_t a, uint32_t b, unsigned f)
{
	return a*16 + (b-a)*f;
}

/* n destination pixels of c interleaved components */
static void line(uint8_t *d, const uint8_t *r, const uint8_t *s, const struct axis *a, int n, int c, unsigned fy)
{
	const uint16_t *restrict pos = a->p;
	const uint32_t *restrict w = a->w;
	int i, end = n;
	while (end && a->p[end-1] >= a->n-1) end--;
	if (c == 1) for (i=0; i<end; i++) {
		int p = pos[i];
		d[i] = mix(r[p] | r[p+1]<<16, s[p] | s[p+1]<<16, fy) * w[i] >> 24;
	} else for (i=0; i<end; i++) {
		int p = 2*pos[i];
		uint32_t x = mix(mix(r[p] | r[p+1]<<16, s[p] | s[p+1]<<16, fy),
			mix(r[p+2] | r[p+3]<<16, s[p+2] | s[p+3]<<16, fy), w[i]&0xffff);
		d[2*i] = x>>8;
		d[2*i+1] = x>>24;
	}
	for (i=end*c; i<n*c; i++) {
		int p = (a->n-1)*c + i%c;
		d[i] = mix(r[p], s[p], fy) >> 4;
	}
}

static void lines(uint8_t *d, const uint8_t *s, int stride, const struct axis *x,
	const struct axis *y, int dw, int dh, int c)
{
	int i;
	for (i=0; i<dh; i++, d += dw) {
		const uint8_t *r = s + y->p[i]*stride;
		line(d, r, y->p[i] < y->n-1 ? r+stride : r, x, dw/c, c, y->w[i]&0xffff);
	}
}

#ifdef MXU2
/* Divide n destination pixels into steps whose source lies in 32 bytes; the
 * line has at least that many.  Without t only count them. */
static int steps(struct step *t, const struct axis *x, int n, int c)
{
	int i = 0, j, k, count;

	for (count=0; i<n; count++) {
		int off = x->p[i]*c, last = x->n*c-32;
		if (off > last) off = last;
		if (t) memset(t, 0, sizeof *t);
		for (k=0; i<n && k<8; i++) {
			int p = x->p[i], q = p < x->n-1 ? p+1 : p;
			if (q*c+c-1-off > 31) break;
			for (j=0; j<c; j++, k++) if (t) {
				t->at[2*k] = AT(p*c+j-off);
				t->at[2*k+1] = AT(q*c+j-off);
				t->weight[2*k] = x->w[i]>>16;
				t->weight[2*k+1] = x->w[i];
			}
		}
		if (!t) continue;
		t->off = off;
		t->len = 2*k;
		t++;
	}
	return count;
}

/* The same as lines(), but each source line is scaled horizontally once. */
static int lines_mxu(uint8_t *d, const uint8_t *s, int stride, const struct axis *x,
	const struct axis *y, int dw, int dh, int c)
{
	int i, j, n, size = ((dw+15) & -16) + 8, have[2] = { -1, -1 };
	struct step *t;
	uint16_t *v;

	if (x->n*c < 32 || dw < c) return -1;
	n = steps(0, x, dw/c, c);
	t = malloc(n*sizeof *t + 2*size*sizeof *v);
	if (!t) return -1;
	v = (void *)(t+n);
	steps(t, x, dw/c, c);
	for (i=0; i<dh; i++, d += dw) {
		int p = y->p[i], q = p < y->n-1 ? p+1 : p, f = y->w[i]&0xffff;
		const uint16_t *a = v+(p&1)*size, *b = v+(q&1)*size;
		for (j=p; j<=q; j++) if (have[j&1] != j) {
			mxu_spread(v+(j&1)*size, s+j*stride, t, n);
			have[j&1] = j;
		}
		j = dw/c*c & -16;
		if (j) mxu_blend(d, a, b, j, 16-f, f);
		for (; j<dw/c*c; j++) d[j] = mix(a[j], b[j], f) >> 8;
	}
	free(t);
	return 0;
}
#endif

static void plane(uint8_t *d, const uint8_t *s, int stride, const struct axis *x,
	const struct axis *y, int dw, int dh, int c, int simd)
{
#ifdef MXU2
	if (simd && !lines_mxu(d, s, stride, x, y, dw, dh, c)) return;
#endif
	lines(d, s, stride, x, y, dw, dh, c);
}

static void copy(uint8_t *d, const uint8_t *s, int stride, int w, int h)
{
	for (; h>0; h--, d += w, s += stride) memcpy(d, s, w);
}

/* 1280x720 to 1280x960: lines are repeated */
static void repeat_lines(const uint8_t *src, uint8_t *dst)
{
	int i;
	for (i=0; i<960; i++) memcpy(dst+i*1280, src+i*3/4*1280, 1280);
	src += 1280*720;
	dst += 1280*960;
	for (i=0; i<480; i++) memcpy(dst+i*1280, src+i*3/4*1280, 1280);
}

struct job {
	const uint8_t *src, *uv;
	uint8_t *dst;
	int stride, w, h, dw, dh;
	uint16_t *tmp;
};

/* apply the window; returns 1 if the job was a mere copy */
static int prepare(struct job *j, const uint8_t *src, uint8_t *dst, int w, int h,
	int dw, int dh, int crop, int off, int cw, int ch, uint16_t *tmp)
{
	int uvline = h - off/(2*w);
	if (crop) {
		src += off;
		j->w = cw;
		j->h = ch;
	} else {
		j->w = w;
		j->h = h;
	}
	j->src = src;
	j->uv = src + uvline*w;
	j->dst = dst;
	j->stride = w;
	j->dw = dw;
	j->dh = dh;
	j->tmp = tmp;
	if (j->w != dw || j->h != dh) return 0;
	copy(dst, src, w, dw, dh);
	copy(dst+dw*dh, j->uv, w, dw, dh/2);
	return 1;
}

static void axes(struct job *j, struct axis *x, struct axis *y, float *sx, float *sy)
{
	int dw = j->dw, dh = j->dh;
	x->w = (void *)j->tmp;
	y->w = x->w + dw;
	x->p = (void *)(y->w + dh);
	y->p = x->p + dw;
	*sx = (double)j->w/dw;
	*sy = (double)j->h/dh;
}

static void bilinear(struct job *j, int simd)
{
	int dw = j->dw, dh = j->dh;
	float sx, sy;
	struct axis x, y;

	axes(j, &x, &y, &sx, &sy);
	corner(&x, dw, j->w, sx);
	corner(&y, dh, j->h, sy);
	plane(j->dst, j->src, j->stride, &x, &y, dw, dh, 1, simd);
	if (j->w < 2 || j->h < 2) return;
	corner(&x, dw/2, j->w/2, sx);
	corner(&y, dh/2, j->h/2, sy);
	plane(j->dst+dw*dh, j->uv, j->stride, &x, &y, dw, dh/2, 2, simd);
}

void c_resize_c(const uint8_t *src, uint8_t *dst, int w, int h, int dw, int dh,
	uint8_t crop, int off, int cw, int ch, int unused, uint16_t *tmp)
{
	struct job j;
	if (prepare(&j, src, dst, w, h, dw, dh, crop, off, cw, ch, tmp)) return;
	if (j.w==1280 && dw==1280 && j.h==720 && dh==960) repeat_lines(j.src, dst);
	else bilinear(&j, 0);
}

#if defined(T10) || defined(T20) || defined(T30) || defined(T31)

/* Centres of the pixels coincide.  The weights belong to the source position:
 * where an axis is stretched, all destination positions that start from one
 * source position use the weight of the last of them. */
static void centre(struct axis *a, int dn, int n, float scale)
{
	int i;
	a->n = n;
	for (i=0; i<dn; i++) set(a, i, (i+0.5)*scale - 0.5);
	for (i=dn-2; i>=0; i--) if (a->p[i] == a->p[i+1]) a->w[i] = a->w[i+1];
}

/* The original blends 16 source bytes at a time and finishes a line pixel by
 * pixel.  Return how many of the dw/2 chroma pixels belong to whole blocks:
 * all blocks, or only those that leave 16 of the lim bytes free. */
static int in_blocks(const struct axis *x, int dw, int w, int lim)
{
	int k, i = 0, r = 0;
	for (k=1; k<=w/16; k++) {
		while (i<dw/2 && x->p[i] < k*8) i++;
		if (!lim || lim-2*i >= 16) r = i;
	}
	return r;
}

/* Fewer columns, any number of lines.  In the chroma plane the original limits
 * the second position by the size of the destination instead of the source, so
 * that much of it is not interpolated: vertically in the lower part, and
 * horizontally in the pixels after the last whole block. */
static void shrink(struct job *j)
{
	int dw = j->dw, dh = j->dh, w2 = dw/2, h2 = dh/2, all, last, i;
	int inplace = j->src == j->dst;
	float sx, sy;
	struct axis x, y;
	uint8_t *d = j->dst;

	axes(j, &x, &y, &sx, &sy);
	centre(&x, dw, j->w, sx);
	centre(&y, dh, j->h, sy);
	plane(d, j->src, j->stride, &x, &y, dw, dh, 1, 1);
	if (!h2 || j->h < 2) return;

	d += dw*dh;
	centre(&x, w2, j->w/2, sx);
	centre(&y, h2, j->h/2, sy);
	last = in_blocks(&x, dw, j->w, inplace ? j->w : dw);
	all = inplace ? last : in_blocks(&x, dw, j->w, 0);
	for (i=0; i<h2; i++) if (y.p[i] >= h2-1) y.w[i] = NEAREST;
	for (i=all; i<w2; i++) if (x.p[i] >= w2-1) x.w[i] = NEAREST;
	plane(d, j->uv, j->stride, &x, &y, dw, h2-1, 2, 1);
	for (i=last; i<all; i++) if (x.p[i] >= w2-1) x.w[i] = NEAREST;
	y.w += h2-1;
	y.p += h2-1;
	plane(d+(h2-1)*dw, j->uv, j->stride, &x, &y, dw, 1, 2, 1);
}

static void pick(uint8_t *d, const uint8_t *s, int stride, const uint16_t *x,
	const uint16_t *y, int dw, int dh, int c)
{
	int i, k;
	for (; dh; dh--, y++) {
		const uint8_t *r = s + *y*stride;
		for (i=0; i<dw/c; i++) for (k=0; k<c; k++) *d++ = r[x[i]*c+k];
	}
}

/* 1280x720 to 720x576, nearest */
static void hd_to_pal(struct job *j)
{
	uint16_t *x = j->tmp, *y = x+720;
	int i;
	for (i=0; i<720; i++) x[i] = (float)((i+0.5)*(double)(1280/720.0f) - 0.5);
	for (i=0; i<576; i++) y[i] = (float)((i+0.5)*1.25 - 0.5);
	pick(j->dst, j->src, j->stride, x, y, 720, 576, 1);
	pick(j->dst+720*576, j->uv, j->stride, x, y, 720, 288, 2);
}

#ifdef T31
/* 2560x1440 to 1920x1088, nearest: 3 of 4 pixels, 34 of 45 lines */
static void qhd_to_fhd(const uint8_t *src, uint8_t *dst, uint16_t *tmp)
{
	uint16_t *x = tmp, *y = x+1920;
	int i;
	for (i=0; i<1920; i++) x[i] = i/3*4 + i%3 + (i%3==2);
	for (i=0; i<1088; i++) y[i] = (i*45+15)/34;
	pick(dst, src, 2560, x, y, 1920, 1088, 1);
	pick(dst+1920*1088, src+2560*1440, 2560, x, y, 1920, 544, 2);
}
#endif

void c_resize_simd(const uint8_t *src, uint8_t *dst, int w, int h, int dw, int dh,
	uint8_t crop, int off, int cw, int ch, int unused, uint16_t *tmp)
{
	struct job j;
	mxu_unlock();
	if (prepare(&j, src, dst, w, h, dw, dh, crop, off, cw, ch, tmp)) return;
	if (j.w==1280 && dw==1280 && j.h==720 && dh==960) repeat_lines(j.src, dst);
	else if (j.w==1280 && dw==720 && j.h==720 && dh==576) hd_to_pal(&j);
#ifdef T31
	else if (j.w==2560 && dw==1920 && j.h==1440 && dh==1088) qhd_to_fhd(j.src, dst, tmp);
#endif
	else if (dw < j.w) shrink(&j);
	else bilinear(&j, 1);
}
#endif
