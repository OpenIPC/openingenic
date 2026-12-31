/* SPDX-License-Identifier: MIT
 * On-screen display: regions (lines, rectangles, bitmaps, covers, pictures) drawn on the frames that
 * pass a group.
 *
 * Lines, rectangles and bitmaps are written by the CPU, covers and pictures by the 2D unit.  T40 and
 * T41 have a unit for lines and rectangles, too; only slanted lines are left to the CPU.
 *
 * A frame of type FRAME_PARTIAL arrives while the ISP still writes it.  It is drawn in two passes: what
 * the ISP has finished before the frame goes on, the rest from the module's done() callback, waiting for
 * the lines.  Each registration remembers in line[] where the first pass stopped. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "osd_int.h"

#define TAG "OSD"
#define DEV_OSD 4

/* of the base part */
void *fifo_alloc(int count, int size);
void fifo_free(void *);
int fifo_put(void *, const void *);
int fifo_get(void *, void *);
int fifo_clear(void *);
int fifo_pre_get_ptr(void *, int n, void *ptr);
int system_attach(IMPCell *, IMPCell *);
uint32_t read_reg_32_addr(uint32_t);
int VBMLockFrameByPaddr(uint32_t);
int VBMUnlockFrameByPaddr(uint32_t);
int get_cpu_id(void);

struct region {
	int handle;
	IMPOSDRgnAttr attr;
	int created;
	int registered;			/* in how many groups */
	int with_alpha;			/* T10: the global alpha is in the picture */
	struct region *prev, *next;	/* free or used list */
	void *fifo;			/* struct timed_attr, of IMP_OSD_SetRgnAttrWithTimestamp() */
};
struct timed_attr { IMPOSDRgnAttr attr; IMPOSDRgnTimestamp time; };
enum { NR_TIMED = 25 };

struct grp_region {			/* a region in a group */
	int handle;
	int registered;
	IMPOSDGrpRgnAttr attr;
	int line[5];
	struct grp_region *prev, *next;
};

struct osd_group {
	int id;
	struct grp_region rgn[NR_RGN];
	struct grp_region *first, *last;	/* in the order of drawing */
	int started;
	int fifo_prio;			/* the thread got its priority for the second pass */
#ifdef CHIP_T41
	OSD_Frame_CALLBACK callback;
#endif
};

struct osd {
	struct osd_group grp[NR_OSD_GRP];
	struct region rgn[NR_RGN];
	struct region *free_first, *free_last, *first, *last;
	pthread_mutex_t lock;		/* all of the above */
	struct device *device;
	struct osd_mem mem;
#if NEW_API
	int isp_show;			/* of IMP_OSD_SetRgnAttr_ISP(); only told back, but on T40 0 stops all groups */
	pthread_mutex_t isp_lock;
#endif
#ifdef CHIP_T40
	struct { uint32_t vaddr; int width, height; } seen[2];	/* frame before this one, for IMP_OSD_GetRegionLuma() */
#endif
};

static struct osd *gosd;
static int pool_size = OSD_POOL_SIZE;
struct imp_alloc osd_pool;

/* ------------------------------ pixels ------------------------------ */
static int clip(int v, int max) { return v < 0 ? 0 : v > max ? max : v; }
static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }
/* coordinates of a line: negative ones count as too large */
static int outside(int v, int max) { return (unsigned)v > (unsigned)max; }
static int uclip(int v, int max) { return outside(v, max) ? max : v; }

/* bytes from line to line, and lines up to the colours */
static int align(int v, int n) { return (v + n - 1) & -n; }
#ifdef CHIP_T41
static int stride_of(const struct vbm_frame *f) { return align(f->width, f->own_align ? f->width_align : 32); }
static int lines_of(const struct vbm_frame *f) { return align(f->height, f->own_align ? f->height_align : 16); }
#else
static int stride_of(const struct vbm_frame *f) { return align(f->width, 16); }
static int lines_of(const struct vbm_frame *f) { return align(f->height, 16); }
#endif

static uint32_t argb_to_ayuv(uint32_t c)
{
	int r = c >> 16 & 0xff, g = c >> 8 & 0xff, b = c & 0xff;
	int y = (66 * r + 129 * g + 25 * b + 128) >> 8;
	int u = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
	int v = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;

	return (c & 0xff000000) | y << 16 | u << 8 | v;
}

/*
 * From or to the application.  T41's SDK has a header with a smaller struct (colType[20], 256 bytes) than
 * its library (colType[64], 432 bytes): the original's IMP_OSD_GetRgnAttr() writes 176 bytes behind the
 * application's.  What lies there is copied only if the region needs it.
 */
static void copy_attr(IMPOSDRgnAttr *to, const IMPOSDRgnAttr *from, int out)
{
#ifdef CHIP_T41
	enum { LETTERS = 20 };
	size_t n = offsetof(IMPOSDRgnAttr, fontData.colType[LETTERS]);

	if (from->type != OSD_REG_MOSAIC && from->fontData.length < LETTERS) {
		if (!out)
			memset((char *)to + n, 0, sizeof *to - n);
		memcpy(to, from, n);
		return;
	}
#endif
	*to = *from;
}

static int is_t10(void) { return MAY_BE_T10 && (unsigned)get_cpu_id() < 3; }

/* bytes of a region's picture; SIZE_MAX if they cannot be counted, no allocation succeeds with that */
static size_t data_size(const IMPOSDRgnAttr *a)
{
	uint64_t w = llabs((long long)a->rect.p1.x - a->rect.p0.x) + 1, h = llabs((long long)a->rect.p1.y - a->rect.p0.y) + 1, n;

	if (w > INT32_MAX || h > INT32_MAX)
		return SIZE_MAX;
	n = w * h;
	if (is_picture(a->type) && is_t10())
		n *= 4;		/* as the unit wants it */
	else if (is_picture(a->type))
		switch (a->fmt) {
		case PIX_FMT_NV12:
		case PIX_FMT_NV21: n = n * 3 / 2; break;
		case PIX_FMT_RGB555LE:
		case PIX_FMT_BGR555LE: n *= 2; break;
		default: n *= 4;
		}
	return n > INT32_MAX ? SIZE_MAX : n;
}

/*
 * A picture from the application.  T10 needs BGRA: RGB555LE is converted, other formats are left out
 * without a word.  0: nothing was copied.
 */
static int copy_picture(void *to, const void *from, const IMPOSDRgnAttr *a)
{
	size_t size = data_size(a), i;
	const uint16_t *s = from;
	uint32_t *d = to;

	if (a->type == OSD_REG_BITMAP || !is_t10() || a->fmt == PIX_FMT_BGRA) {
		memmove(to, from, size);
	} else if (a->fmt == PIX_FMT_RGB555LE) {
		for (i = 0; i < size / 4; i++) {
			uint32_t c = (s[i] & 0x7c00) << 9 | (s[i] & 0x3e0) << 6 | (s[i] & 0x1f) << 3;

			d[i] = (s[i] & 0x8000 ? 0xff000000 : 0) | c | (c >> 5 & 0x070707);
		}
	} else {
		return 0;
	}
	return 1;
}

static uint32_t ipu_format(int fmt)
{
	if (is_t10())
		return IPU_BGRA8888;
	switch (fmt) {
	case PIX_FMT_YUV420P: return 0x13;
	case PIX_FMT_NV12: return IPU_NV12;
	case PIX_FMT_NV21: return IPU_NV21;
	case PIX_FMT_ARGB: return IPU_ARGB8888;
	case PIX_FMT_RGBA: return IPU_RGBA8888;
	case PIX_FMT_ABGR: return IPU_ABGR8888;
	case PIX_FMT_RGB555LE: return IPU_RGBA5551;
	case PIX_FMT_BGR555LE: return IPU_BGRA5551;
	default: return IPU_BGRA8888;
	}
}

#if HAVE_PARTIAL
enum { FRAME_PARTIAL = 1 };
static int is_partial(const struct vbm_frame *f) { return f->type == FRAME_PARTIAL; }
/* last line the ISP has written of such a frame */
static int lines_done(const struct vbm_frame *f) { return (int)(read_reg_32_addr(f->cpu_reg) >> 16) - 1; }
#else
static int is_partial(const struct vbm_frame *f) { return 0; }
static int lines_done(const struct vbm_frame *f) { return f->height; }
#endif

static int is_rotated(const struct vbm_frame *f)
{
#if HAVE_ROTATED
	return f->rotated == 1;
#else
	return 0;
#endif
}

/* ------------------------------ drawing with the CPU ------------------------------ */
/* rectangle with both corners included */
static void fill(const struct vbm_frame *f, uint32_t yuv, int x0, int y0, int x1, int y1)
{
	int stride = stride_of(f), x, y;
	uint8_t *luma = (uint8_t *)(uintptr_t)f->vaddr, *chroma = luma + stride * lines_of(f);

	if (x0 > x1)
		return;
	for (y = y0; y <= y1; y++) {
		uint8_t *c = chroma + y / 2 * stride;

		memset(luma + y * stride + x0, yuv >> 16, x1 - x0 + 1);
		for (x = x0 & ~1; x <= x1; x += 2) {
			c[x] = yuv >> 8;
			c[x + 1] = yuv;
		}
	}
}

/* a width x width square, its middle at x, y */
static void dot(const struct vbm_frame *f, uint32_t yuv, int x, int y, int width)
{
	int mx = f->width - 1, my = f->height - 1;

	x = clip(x - width / 2, mx);
	y = clip(y - width / 2, my);
	fill(f, yuv, x, y, clip(x + width - 1, mx), clip(y + width - 1, my));
}

static void draw_line(const struct vbm_frame *f, const IMPOSDRgnAttr *a, const IMPOSDGrpRgnAttr *g, int *line, int second)
{
	int mx = f->width - 1, my = f->height - 1, width = a->data.lineRectData.linewidth, x0, y0, x1, y1, dx, i, step;
	uint32_t yuv;
	float slope;

	if (!PLACE_WITH_OFFSET && a->rect.p0.x == a->rect.p1.x && a->rect.p0.y == a->rect.p1.y)
		return;
	x0 = (int)(a->rect.p0.x * g->scalex);
	y0 = (int)(a->rect.p0.y * g->scaley);
	x1 = (int)(a->rect.p1.x * g->scalex);
	y1 = (int)(a->rect.p1.y * g->scaley);
	if (PLACE_WITH_OFFSET) {
		if (outside(x0, mx) || outside(y0, my) || outside(x1, mx) || outside(y1, my))
			LOGW(TAG, "%s:srange((%d,%d),(%d,%d))*scale=(%f,%f)=drange((%d,%d),(%d,%d)) overflow the (w,h)=(%d,%d)\n", "osd_draw_line",
				a->rect.p0.x, a->rect.p0.y, a->rect.p1.x, a->rect.p1.y, g->scalex, g->scaley, x0, y0, x1, y1, f->width, f->height);
	} else {
		x0 = uclip(x0, mx);
		y0 = uclip(y0, my);
		x1 = uclip(x1, mx);
		y1 = uclip(y1, my);
	}
	x0 = clip(x0 + g->offPos.x, mx);
	y0 = clip(y0 + g->offPos.y, my);
	x1 = clip(x1 + g->offPos.x, mx);
	y1 = clip(y1 + g->offPos.y, my);
	dx = abs(x1 - x0);

	if (is_partial(f)) {
		int done;

		if (y0 > y1) {
			i = y0, y0 = y1, y1 = i;
			i = x0, x0 = x1, x1 = i;
		}
		slope = (float)(y1 - y0) / (x1 - x0);
		done = lines_done(f);
		if (!second) {
			*line = done;
			if (done < y0)
				return;
			if (y1 > done) {
				if ((unsigned)dx >= 2u * width)
					x1 = (int)((float)(done - y0) / slope + (float)x0);
				y1 = done;
			}
		} else {
			int from = *line;

			if (y1 < from)
				return;
			while (done < y1) {
				usleep(max(y1 - done, 2) * 6);
				done = lines_done(f);
			}
			if (y0 < from) {
				if ((unsigned)dx >= 2u * width)
					x0 = (int)((float)(from - y0) / slope + (float)x0);
				y0 = from;
			}
		}
	}
	if (a->fmt != PIX_FMT_MONOWHITE)
		return;
	yuv = argb_to_ayuv(a->data.lineRectData.color);

	if ((unsigned)dx < 2u * width) {	/* so steep that it is drawn upright */
		int x = clip((x0 + x1) / 2 - width / 2, mx), top = min(y0, y1) - width / 2, bottom = max(y0, y1) - width / 2 + width - 1;

		fill(f, yuv, x, clip(top, my), clip(x + width - 1, mx), clip(bottom, my));
		return;
	}
	if (y0 == y1 && x0 != x1 && width > 0) {	/* level: the squares of all steps at once; x1 itself has none */
		int left = clip(min(x0, x1 + 1) - width / 2, mx), right = clip(max(x0, x1 - 1) - width / 2, mx), y = clip(y0 - width / 2, my);

		fill(f, yuv, left, y, clip(right + width - 1, mx), clip(y + width - 1, my));
		return;
	}
	slope = (float)(y1 - y0) / (x1 - x0);
	if (abs((int)slope) >= 1) {
		step = y0 < y1 ? 1 : -1;
		for (i = 0; y0 + i != y1; i += step)
			dot(f, yuv, (int)((float)i / slope + (float)x0), y0 + i, width);
	} else {
		step = x0 < x1 ? 1 : -1;
		for (i = 0; x0 + i != x1; i += step)
			dot(f, yuv, x0 + i, (int)((float)i * slope + (float)y0), width);
	}
}

static void draw_rect(const struct vbm_frame *f, const IMPOSDRgnAttr *a, struct grp_region *r, int second)
{
	int x0 = a->rect.p0.x, y0 = a->rect.p0.y, x1 = a->rect.p1.x, y1 = a->rect.p1.y, i;
	const IMPRect side[4] = {
		{ { x0, y0 }, { x1, y0 } }, { { x0, y0 }, { x0, y1 } }, { { x0, y1 }, { x1, y1 } }, { { x1, y0 }, { x1, y1 } },
	};
	IMPOSDRgnAttr l = *a;

	if (!PLACE_WITH_OFFSET && x0 == x1 && y0 == y1)
		return;
	if (is_partial(f)) {
		if (!second) {
			r->line[0] = lines_done(f);
			if (min(y0, y1) > r->line[0])
				return;
		} else if (r->line[0] > max(y0, y1)) {
			return;
		}
	}
	for (i = 0; i < 4; i++) {
		l.rect = side[i];
		draw_line(f, &l, &r->attr, &r->line[1 + i], second);
	}
}

/* where the region itself is not cut */
static void warn_outside(const char *func, const struct vbm_frame *f, const IMPRect *q)
{
	int mx = f->width - 1, my = f->height - 1;

	if (outside(q->p0.x, mx) || outside(q->p0.y, my) || outside(q->p1.x, mx) || outside(q->p1.y, my))
		LOGW(TAG, "%s:srange((%d,%d),(%d,%d)) overflow the (w,h)=(%d,%d)\n", func, q->p0.x, q->p0.y, q->p1.x, q->p1.y, f->width, f->height);
}

/* one byte per pixel: 0 transparent, else the brightness */
static void draw_bitmap(const struct vbm_frame *f, IMPOSDRgnAttr *a, struct grp_region *r, int second)
{
	int stride = stride_of(f), mx = f->width - 1, my = f->height - 1, ex = mx + BEYOND_EDGE, ey = my + BEYOND_EDGE, x0, y0, x1, y1, x, y;
	uint8_t *luma = (uint8_t *)(uintptr_t)f->vaddr, *chroma = luma + stride * lines_of(f);
	const uint8_t *s = a->data.bitmapData;

	if (PLACE_WITH_OFFSET) {
		warn_outside("osd_draw_bitmap", f, &a->rect);
	} else {
		/* The region itself is cut to the picture, IMP_OSD_GetRgnAttr() shows it.  Negative coordinates
		 * become 0; the original makes them the far edge and then reads behind the data. */
		a->rect.p0.x = clip(a->rect.p0.x, mx);
		a->rect.p1.x = clip(a->rect.p1.x, mx);
		a->rect.p0.y = clip(a->rect.p0.y, my);
		a->rect.p1.y = clip(a->rect.p1.y, my);
	}
	y0 = clip(min(a->rect.p0.y, a->rect.p1.y) + r->attr.offPos.y, ey);
	y1 = clip(max(a->rect.p0.y, a->rect.p1.y) + r->attr.offPos.y, ey);

	if (is_partial(f)) {
		int done = lines_done(f);

		if (!second) {
			r->line[0] = done;
			if (done < y0)
				return;
			y1 = min(y1, done);
		} else {
			if (y1 < r->line[0])
				return;
			while (done < y1) {
				usleep(max(y1 - done, 2) * 5);
				done = lines_done(f);
			}
			y0 = max(y0, r->line[0]);
		}
	}
	x0 = clip(min(a->rect.p0.x, a->rect.p1.x) + r->attr.offPos.x, ex);
	x1 = clip(max(a->rect.p0.x, a->rect.p1.x) + r->attr.offPos.x, ex);
	if (!s)
		return;
	/* Rows as wide as what is visible, and the second pass starts with the first row again: both as in
	 * the original, right only for a bitmap inside a picture that is complete. */
	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++, s++)
			if (*s) {
				luma[y * stride + x] = *s;
				chroma[y / 2 * stride + x] = 0x80;
			}
}

#if NEW_API
/* what counts as bright: 1 to 255 */
static unsigned bright_limit(const IMPOSDFontAttrData *t) { return t->luminance > 255 ? 200 : t->luminance; }

#ifndef CHIP_T40
/* A picture made of `length' letters side by side: colType[] tells which of them stand on a bright
 * ground.  The application draws those in another colour. */
static void find_bright_ground(const struct vbm_frame *f, IMPOSDRgnAttr *a)
{
	IMPOSDFontAttrData *t = &a->fontData;
	unsigned w = t->data.fontWidth, h = t->data.fontHeight, limit = bright_limit(t), size = f->width * f->height, i, x, y;
	const uint8_t *luma = (const uint8_t *)(uintptr_t)f->vaddr;
	enum { MAX = sizeof t->colType / sizeof t->colType[0] };

	if (!has_data(a->type)) {
		LOGE(TAG, "rAttr type is not equal OSD_REG_BITMAP/OSD_REG_PIC/OSD_REG_PIC_RMEM\n");
		return;
	}
	if (t->length > MAX) {
		LOGD(TAG, "font length too large, length = %d, array length = %d\n", t->length, MAX);
		return;
	}
	if (w > (unsigned)f->width || h > (unsigned)f->height)
		w = h = 0;
	/* one more than there are letters, as in the original, but not behind colType[] */
	for (i = 0; i <= t->length && i < MAX; i++) {
		unsigned sum = 0;

		/* every other pixel of every other line */
		for (y = 0; y < h; y += 2)
			for (x = 0; x < w; x += 2) {
				unsigned at = ((a->rect.p0.y + 1 + y) & ~1u) * f->width + ((a->rect.p0.x + 1 + i * w + x) & ~1u);

				if (at < size)	/* the original reads outside of the frame */
					sum += luma[at];
			}
		t->colType[i] = w * h >= 4 && sum / (w * h / 4) > limit;
	}
}
#endif

#ifdef CHIP_T41
#define MOSAIC_STRIDE(width) align(width, 32)
#else
#define MOSAIC_STRIDE(width) (width)
#endif
/* each square of mosaic_min_size gets the brightness of its first pixel */
int IMP_OSD_SetMosaic(unsigned char *frame, IMPOSDMosaicAttr *m)
{
	int w = m->mosaic_width, h = m->mosaic_height, stride = MOSAIC_STRIDE(m->frame_width), step = m->mosaic_min_size, x, y;
	unsigned char *p;

	/* the original takes negative places and divides by a step of 0 */
	if (((m->x | m->y | w | h | stride | m->frame_height) & 1) || m->x < 0 || m->y < 0 || w > stride - m->x || h > m->frame_height - m->y || step <= 0) {
		LOGE(TAG, "err: %s,%d, mosaic data error\n", __func__, __LINE__);
		return ERR_SUPPORT;
	}
	p = frame + m->y * stride + m->x;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			p[y * stride + x] = p[(y - y % step) * stride + x - x % step];
	return 0;
}
#endif

/* ------------------------------ drawing with the 2D unit ------------------------------ */
/* tell the regions where their pictures are after the pool moved them */
static void follow_moves(struct osd *o)
{
	struct osd_mem_node *n;
	struct region *r;

	/* Ascending, and pictures only move down: no new address equals an old one still to come. */
	for (n = o->mem.first; n; n = n->next) {
		if (n->addr == n->old)
			continue;
		for (r = o->first; r; r = r->next)
			if (in_pool(r->attr.type) && r->attr.data.picData.pData == (void *)(uintptr_t)n->old) {
				r->attr.data.picData.pData = (void *)(uintptr_t)n->addr;
				break;
			}
		n->old = n->addr;
	}
}

/* T10 has no global alpha for pictures: the CPU puts it into the picture, once.  What the group's
 * attributes say when it is drawn for the first time counts until there is a new picture. */
static void put_alpha_in(struct region *r, const IMPOSDGrpRgnAttr *g)
{
	uint8_t *p = r->attr.data.picData.pData;
	size_t size = data_size(&r->attr), i;

	if (r->with_alpha)
		return;
	for (i = 3; g->gAlphaEn > 0 && i < size; i += 4)
		p[i] = p[i] * (g->fgAlhpa + 1) >> 8;
	r->with_alpha = 1;
}

/* up to four regions for one call of the unit */
struct pass {
	struct ipu_osd p;
	struct region *rgn[IPU_NR_OSD];
	int n;				/* places taken, boxes included */
	int layers;			/* without them */
};

static uint32_t pool_paddr(uint32_t vaddr) { return vaddr - osd_pool.vaddr + osd_pool.paddr; }

/* 0: it cannot be drawn */
static int set_layer(struct ipu_osd *p, int n, const struct vbm_frame *f, const IMPOSDRgnAttr *a, const struct grp_region *r)
{
	struct ipu_layer *l = &p->layer[n];
	const IMPRect *q = &a->rect;
	int mx = f->width - 1, my = f->height - 1, ex = mx + BEYOND_EDGE, ey = my + BEYOND_EDGE, x0 = min(q->p0.x, q->p1.x), y0 = min(q->p0.y, q->p1.y), x1 = max(q->p0.x, q->p1.x), y1 = max(q->p0.y, q->p1.y);
	int cx0, cy0, cx1, cy1;

	if (PLACE_WITH_OFFSET) {
		warn_outside("osd_draw_cover_pic", f, q);
	} else if (outside(x0, mx) || outside(y0, my)) {
		LOGE(TAG, "%s(%d):invalid param  p0(%d,%d)-p1(%d,%d)), (w,h)=(%d,%d),You should keep the smallest coordinates within the picture range!!!\n",
			__func__, __LINE__, q->p0.x, q->p0.y, q->p1.x, q->p1.y, f->width, f->height);
		return 0;
	}
	cx0 = clip(x0 + r->attr.offPos.x, ex);
	cy0 = clip(y0 + r->attr.offPos.y, ey);
	cx1 = clip(x1 + r->attr.offPos.x, ex);
	cy1 = clip(y1 + r->attr.offPos.y, ey);
	/* T30 and older draw what is left of it at the edge */
	if (HAVE_SIZE_CHECK && (cx0 == cx1 || cy0 == cy1)) {
		LOGE(TAG, PLACE_WITH_OFFSET ? "%s(%d):invalid param when correct (%d,%d),(%d,%d)) to (%d,%d),(%d,%d)) when (w,h)=(%d,%d)\n" :
			"%s(%d):invalid param when correct p0(%d,%d)-p1(%d,%d)) to p0(%d,%d)-p1(%d,%d)) when (w,h)=(%d,%d)\n",
			__func__, __LINE__, q->p0.x, q->p0.y, q->p1.x, q->p1.y, cx0, cy0, cx1, cy1, f->width, f->height);
		return 0;
	}
	if (a->type != OSD_REG_COVER && !is_picture(a->type))	/* the region had another type at the time of the frame */
		return 1;
	/* else the offset counts only for this check; the unit gets the region's own place */
	if (PLACE_WITH_OFFSET) {
		x0 = cx0;
		y0 = cy0;
		x1 = cx1;
		y1 = cy1;
	}
	p->cmd |= 1u << n;
	p->w = is_rotated(f) ? f->height : stride_of(f);
	p->h = is_rotated(f) ? f->width : lines_of(f);
	p->fmt = IPU_NV12;
	p->paddr = f->paddr;
	p->vaddr = f->vaddr;
	if (a->type == OSD_REG_COVER) {
		l->ayuv = argb_to_ayuv(a->data.coverData.color);
		if (r->attr.gAlphaEn > 0) {
			uint32_t alpha = (r->attr.fgAlhpa + 1) * (l->ayuv >> 24) >> 8;

			l->ayuv = (l->ayuv & 0xffffff) | (alpha > 0xff ? 0xff : alpha) << 24;
		}
		if (a->fmt != PIX_FMT_BGRA) {
			LOGE(TAG, "%s, COVER cannot support this format!\n", __func__);
			if (is_t10())
				l->alpha = IPU_PIXEL_ALPHA;	/* the place stays taken */
			return 0;
		}
		l->fmt = IPU_BGRA8888;
		l->vaddr = 0;
	} else {
		l->fmt = ipu_format(a->fmt);
		l->vaddr = (uint32_t)(uintptr_t)a->data.picData.pData;
		l->paddr = in_pool(a->type) ? pool_paddr(l->vaddr) : 0;
	}
	l->alpha = r->attr.gAlphaEn > 0 && !is_t10() ? r->attr.fgAlhpa : r->attr.fgAlhpa | IPU_PIXEL_ALPHA;
	l->x = x0;
	l->y = y0;
	l->w = x1 - x0 + 1;
	l->h = y1 - y0 + 1;
	return 1;
}

#if HAVE_DBOX
/* 0: it cannot be drawn.  Cuts the region itself, as IMP_OSD_GetRgnAttr() shows. */
static int set_box(struct dbox_param *p, const struct vbm_frame *f, IMPOSDRgnAttr *a, const struct grp_region *r)
{
	const lineRectData *d = &a->data.lineRectData;
	struct dbox_box *b = &p->box[0];
	int mx = f->width - 1, my = f->height - 1;

	memset(p, 0, sizeof *p);
	p->paddr = f->paddr;
	p->w = stride_of(f);
	p->h = lines_of(f);
	p->nr = 1;
	b->line_width = d->linewidth;
	b->argb = d->color;
	if (a->type == OSD_REG_RECT || a->type == OSD_REG_FOUR_CORNER_RECT) {
		IMPRect *q = &a->rect;
		int x0, y0, x1, y1;

		q->p0.x = uclip(q->p0.x, mx);
		q->p0.y = uclip(q->p0.y, my);
		q->p1.x = uclip(q->p1.x, mx);
		q->p1.y = uclip(q->p1.y, my);
		x0 = clip(min(q->p0.x, q->p1.x) + r->attr.offPos.x, mx);
		y0 = clip(min(q->p0.y, q->p1.y) + r->attr.offPos.y, my);
		x1 = clip(max(q->p0.x, q->p1.x) + r->attr.offPos.x, mx);
		y1 = clip(max(q->p0.y, q->p1.y) + r->attr.offPos.y, my);
		if (x0 == x1 || y0 == y1) {
			LOGE(TAG, "%s(%d):invalid param when correct (%d,%d),(%d,%d)) to (%d,%d),(%d,%d)) when (w,h)=(%d,%d)\n",
				"osd_draw_rect_line", __LINE__, q->p0.x, q->p0.y, q->p1.x, q->p1.y, x0, y0, x1, y1, f->width, f->height);
			return 0;
		}
		b->x = x0;
		b->y = y0;
		b->w = x1 - x0 + 1;
		b->h = y1 - y0 + 1;
		b->type = a->type == OSD_REG_RECT ? DBOX_RECT : DBOX_CORNERS;
		if (b->type == DBOX_CORNERS)
			b->corner_length = d->rectlinelength;
	} else {
		int across = a->type == OSD_REG_HORIZONTAL_LINE, end, side;
		int *from = across ? &a->line.p0.x : &a->line.p0.y, *at = across ? &a->line.p0.y : &a->line.p0.x;

		end = across ? f->width : f->height;
		side = across ? f->height : f->width;
#ifdef CHIP_T40
		end--;
#endif
		if (*from + d->linelength > (unsigned)end)
			a->data.lineRectData.linelength = end - *from;
#ifdef CHIP_T41
		if (*at + (d->linewidth + 1) * 2 > (unsigned)side - 1)
			*at = side - (d->linewidth + 1) * 2;
#endif
		/* the original lets the unit write outside of the frame */
		if (outside(*from, end - 1) || outside(*at, side - 1)) {
			LOGE(TAG, "%s: line at (%d,%d) outside of (w,h)=(%d,%d)\n", __func__, a->line.p0.x, a->line.p0.y, f->width, f->height);
			return 0;
		}
		b->x = a->line.p0.x;
		b->y = a->line.p0.y;
		*(across ? &b->w : &b->h) = d->linelength;
		b->type = across ? DBOX_HORIZONTAL : DBOX_VERTICAL;
	}
	return 1;
}

static void start_dbox(const struct dbox_param *p)
{
	int r = dbox_draw(p);

	if (r)
		LOGE(TAG, "dbox: dbox_osd error ret = %d\n", r);
}
#else
static int set_box(struct dbox_param *p, const struct vbm_frame *f, IMPOSDRgnAttr *a, const struct grp_region *r) { return 0; }
static void start_dbox(const struct dbox_param *p) { }
#endif

static void wait_lines(const struct vbm_frame *f, int line)
{
	int done, last = 0, n = 0;

	for (;; last = done) {
		done = lines_done(f);
		if (!done || done < last) {	/* already the next frame */
			LOGW(TAG, "OSD in bottom part time warning yAvail = %d, yAvail_tmp = %d\n", done, last);
			return;
		}
		if (line <= done)
			return;
		usleep(max(line - done, 2) * 6);
		if (n++ > 100) {
			n = 0;
			LOGE(TAG, "OSD wait too long yAvail = %d, lastLeftLine = %d, frame width = %d, frame height = %d\n", done, line, f->width, f->height);
		}
	}
}

/* Close the gaps of the pool if that makes room for a copy.  The pictures of this pass move, too. */
static void make_room(struct osd *o, struct pass *s)
{
	int i;

	if (ipu_no_room(&s->p, osd_mem_used(&o->mem)) <= ipu_no_room(&s->p, osd_mem_busy(&o->mem)))
		return;
	osd_mem_compact(&o->mem);
	follow_moves(o);
	for (i = 0; i < s->n; i++) {
		struct ipu_layer *l = &s->p.layer[i];

		if (l->paddr) {
			l->vaddr = (uint32_t)(uintptr_t)s->rgn[i]->attr.data.picData.pData;
			l->paddr = pool_paddr(l->vaddr);
		}
	}
}

static void start_ipu(struct osd *o, const struct vbm_frame *f, struct pass *s, int second, int line)
{
	int r;

	if (second)
		wait_lines(f, min(line, f->height - 1));
	make_room(o, s);
	r = ipu_draw(&s->p, osd_mem_used(&o->mem));
	if (r)
		LOGE(TAG, "ipu: ipu_osd error ret = %d\n", r);
	memset(s, 0, sizeof *s);
}

/* what the region shows at the time of the frame; NULL: nothing */
static IMPOSDRgnAttr *attr_now(struct region *r, const struct vbm_frame *f)
{
	struct timed_attr *a, *next;
	uint64_t now = f->timestamp;

	if (!r->fifo)
		return &r->attr;
	for (;;) {
		if (fifo_pre_get_ptr(r->fifo, 0, &a) || now < a->time.ts)
			return NULL;
		if (fifo_pre_get_ptr(r->fifo, 1, &next) || now < next->time.ts)
			return &a->attr;
		fifo_get(r->fifo, NULL);
	}
}

/* covers, pictures, and what is by_dbox() */
static void draw_by_units(struct osd *o, struct osd_group *g, const struct vbm_frame *f, int second)
{
	struct pass s = { 0 };
	struct dbox_param d;
	int batch = is_partial(f) || !HAVE_POOL_PICTURES ? IPU_NR_OSD : 1, line = 0;
	struct grp_region *r;

	for (r = g->first; r; r = r->next) {
		struct region *rgn = &o->rgn[r->handle];
		const IMPOSDRgnAttr *a = &rgn->attr;
		int box = by_dbox(a->type), ok;

		if (!r->attr.show)
			continue;
		if (a->type == OSD_REG_COVER)
			a = attr_now(rgn, f);
		else if (in_pool(a->type) && !HAVE_DBOX)
			batch = IPU_NR_OSD;	/* nothing to copy: collect them */
		else if (!is_picture(a->type) && !box)
			continue;
		if (!a)
			continue;
		if (box) {	/* also has a place in the batch, but is drawn at once */
			ok = set_box(&d, f, &rgn->attr, r);
		} else {
			ok = set_layer(&s.p, s.n, f, a, r);
			s.rgn[s.n] = rgn;
		}
		if (is_t10() && is_picture(a->type))
			put_alpha_in(rgn, &r->attr);
		if (!ok && HAVE_DBOX)
			continue;
		if (is_partial(f)) {
			if (!second) {
				r->line[0] = lines_done(f);
				if (rgn->attr.rect.p0.y > r->line[0])
					continue;
			} else {
				if (r->line[0] > rgn->attr.rect.p1.y)
					continue;
				line = max(line, rgn->attr.rect.p1.y);
			}
		}
		s.layers += !box;
		if (++s.n >= batch) {
			line = min(line, f->height - 1);
			/* the original loses the covers of the batch if a box ends it */
			if (!box || s.layers) {
				start_ipu(o, f, &s, second, line);
			} else {
				if (second)
					wait_lines(f, line);
				memset(&s, 0, sizeof s);
			}
		}
		if (box)
			start_dbox(&d);
	}
	if (s.n)
		start_ipu(o, f, &s, second, line);
}

/* ------------------------------ group ------------------------------ */
static void unlock(void *o) { pthread_mutex_unlock(&((struct osd *)o)->lock); }

static int works(const struct osd *o, const struct osd_group *g)
{
#ifdef CHIP_T40
	return g->started && o->isp_show;
#else
	return g->started;
#endif
}

static struct osd *osd_of(const struct group *grp) { return (struct osd *)grp->device->priv; }

static void draw(struct group *grp, struct vbm_frame *f, int second)
{
	struct osd *o = osd_of(grp);
	struct osd_group *g = &o->grp[grp->id];
	struct grp_region *r;

#ifdef CHIP_T40
	if (grp->output[0]) {
		const struct vbm_frame *l = grp->output[0];
		int n = grp->id != 0;

		pthread_mutex_lock(&o->lock);
		o->seen[n].vaddr = l->vaddr;
		o->seen[n].width = l->width;
		o->seen[n].height = l->height;
		pthread_mutex_unlock(&o->lock);
	}
#endif
	/* The group's thread may be cancelled while it waits for the ISP; it kept the lock then. */
	pthread_mutex_lock(&o->lock);
	pthread_cleanup_push(unlock, o);
	if (works(o, g)) {
		for (r = g->first; r; r = r->next) {
			IMPOSDRgnAttr *a = attr_now(&o->rgn[r->handle], f);

			if (!a)
				continue;
#if NEW_API && !defined CHIP_T40
			if (a->fontData.invertColorSwitch)
				find_bright_ground(f, a);
#endif
			if (!r->attr.show || by_dbox(a->type))
				continue;
#if NEW_API
			if (a->type == OSD_REG_MOSAIC && !grp->id && f->width == a->mosaicAttr.frame_width) {
				if (a->mosaicAttr.frame_height <= lines_of(f))
					IMP_OSD_SetMosaic((unsigned char *)(uintptr_t)f->vaddr, &a->mosaicAttr);
			} else if (a->type == OSD_REG_MOSAIC) {
#ifdef CHIP_T41
				LOGE(TAG, "err: %s,%d, mosaic data [%d] - [%d] not equals\n", "osd_process", __LINE__, f->width, a->mosaicAttr.frame_width);
#endif
			}
#endif
			if (is_line(a->type))
				draw_line(f, a, &r->attr, &r->line[0], second);
			else if (a->type == OSD_REG_RECT)
				draw_rect(f, a, r, second);
			else if (a->type == OSD_REG_BITMAP)
				draw_bitmap(f, a, r, second);
		}
		draw_by_units(o, g, f, second);
	}
#ifdef CHIP_T40
	else {
		static unsigned idle;

		if (idle++ % 15000 == 0)
			LOGW(TAG, "[%s][%d]osd not work,grp->is_work:%d,osd->bISPopenosd:%u\n", "osd_process", __LINE__, g->started, o->isp_show);
	}
#endif
	pthread_cleanup_pop(1);
}

static void lock_frame(struct vbm_frame *f)
{
#if NEW_API
	VBMLockFrameByPaddr(f->paddr);
#else
	VBMLockFrame(f);
#endif
}

#if HAVE_PARTIAL
/* module->done of a group that got a FRAME_PARTIAL: the frame is already on its way */
static void update_rest(struct group *grp, struct vbm_frame *f)
{
	struct osd_group *g = &osd_of(grp)->grp[grp->id];

	if (!g->fifo_prio) {
		struct sched_param s = { .sched_priority = 50 };

		pthread_setschedparam(pthread_self(), SCHED_RR, &s);
		g->fifo_prio = 1;
	}
	if (is_partial(f))
		draw(grp, f, 1);
#if NEW_API
	VBMUnlockFrameByPaddr(f->paddr);
#else
	VBMUnLockFrame(f);
#endif
}
#endif

static int update(struct group *grp, struct vbm_frame *f)
{
	struct module *m = grp->module;
	int i;

#if HAVE_PARTIAL
	if (!m->done && is_partial(f) && m->nr_observers)
		m->done = update_rest;
#endif
	draw(grp, f, 0);
	/* every follower gives back one reference, the first one the reference we were given */
	for (i = 0; i < m->nr_observers; i++) {
		if (i < NR_OUTPUTS)	/* five may follow, the original writes behind output[] */
			grp->output[i] = f;
		if (i)
			lock_frame(f);
	}
#if HAVE_PARTIAL
	if (m->done)
		lock_frame(f);
#endif
#ifdef CHIP_T41
	OSD_Frame_CALLBACK callback = osd_of(grp)->grp[grp->id].callback;

	if (callback)
		callback(grp->id, (IMPFrameInfo *)f);
#endif
	return 0;
}

/* ------------------------------ start and end ------------------------------ */
#define APPEND(first, last, r) do { \
	(r)->next = NULL; (r)->prev = (last); \
	if (last) (last)->next = (r); else (first) = (r); \
	(last) = (r); } while (0)
#define REMOVE(first, last, r) do { \
	if ((r)->prev) (r)->prev->next = (r)->next; else (first) = (r)->next; \
	if ((r)->next) (r)->next->prev = (r)->prev; else (last) = (r)->prev; } while (0)

int OSDExit(void);
int OSDInit(void)
{
	struct device *d;
	struct osd *o;
	int i;

	memset(&osd_pool, 0, sizeof osd_pool);
	if (IMP_Alloc(&osd_pool, pool_size, "osdDev") < 0) {
		LOGE(TAG, "IMP_Alloc(%d) failed\n", pool_size);
		goto fail;
	}
	d = alloc_device("OSD", sizeof *o);
	if (!d) {
		LOGE(TAG, "alloc_device() error\n");
		IMP_Free(&osd_pool, osd_pool.vaddr);
		memset(&osd_pool, 0, sizeof osd_pool);
		goto fail;
	}
	d->id = DEV_OSD;
	d->nr_groups = NR_OSD_GRP;
	o = (struct osd *)d->priv;
	o->device = d;
	osd_mem_init(&o->mem, osd_pool.vaddr, pool_size);
	pthread_mutex_init(&o->lock, NULL);
	for (i = 0; i < NR_RGN; i++) {
		o->rgn[i].handle = i;
		APPEND(o->free_first, o->free_last, &o->rgn[i]);
	}
	gosd = o;
#if NEW_API
	pthread_mutex_init(&o->isp_lock, NULL);
#ifdef CHIP_T40
	o->isp_show = 1;
#endif
	if (isp_osd_init() < 0) {
		OSDExit();
		LOGE(TAG, "IMP_OSD_Init_ISP failed!\n");
		return ERR_CREATE;
	}
#endif
	return 0;
fail:
	LOGE(TAG, "alloc_osd failed!\n");
	return ERR_CREATE;
}

static void free_data(struct osd *o, struct region *r)
{
	void *p = r->attr.data.picData.pData;

	if (p && on_heap(r->attr.type))
		free(p);
	else if (p && in_pool(r->attr.type))
		osd_mem_free(&o->mem, (uint32_t)(uintptr_t)p);
}

int OSDExit(void)
{
	struct osd *o = gosd;
	struct region *r;
	int i;

	if (!o)
		return 0;
	gosd = NULL;
	/* first the threads, then what they use */
	for (i = 0; i < NR_OSD_GRP; i++)
		if (o->device->group[i]) {
			destroy_group(o->device->group[i], DEV_OSD);
			o->device->group[i] = NULL;
		}
	ipu_close();		/* the original left the pool in use */
	for (r = o->first; r; r = r->next) {
		free_data(o, r);
		if (r->fifo)
			fifo_free(r->fifo);
	}
	osd_mem_exit(&o->mem);
#if NEW_API
	isp_osd_exit();
	pthread_mutex_destroy(&o->isp_lock);
#endif
	pthread_mutex_destroy(&o->lock);
	free_device(o->device);
	IMP_Free(&osd_pool, osd_pool.vaddr);
	memset(&osd_pool, 0, sizeof osd_pool);
	return 0;
}

int IMP_OSD_SetPoolSize(int bytes)
{
	LOGI(TAG, "IMP_OSD_SetPoolSize:%d\n", bytes);
	if (bytes <= 0)
		return ERR_PARAM;
	pool_size = bytes;	/* for the next OSDInit() */
	return 0;
}

/* ------------------------------ groups ------------------------------ */
/* these give the error code or 0 */
static int bad_device(const char *func)
{
	if (gosd)
		return 0;
	LOGE(TAG, "func:%s, OSD device hasn't been created\n", func);
	return ERR_UNEXIST;
}

static int bad_group(int grp, const char *func)
{
	if ((unsigned)grp >= NR_OSD_GRP) {
		LOGE(TAG, "%s, Invalidate Group Num\n", func);
		return ERR_CHN;
	}
	return bad_device(func);
}

static int bad_handle(int h, const char *func)
{
	if ((unsigned)h >= NR_RGN) {
		LOGE(TAG, "%s, Invalidate IMPRgnHandle\n", func);
		return ERR_PARAM;
	}
	return bad_device(func);
}
#define BAD_GROUP(grp) bad_group(grp, __func__)
#define BAD_HANDLE(h) bad_handle(h, __func__)
#define CHECK(bad) do { int err_ = (bad); if (err_) return err_; } while (0)

int IMP_OSD_CreateGroup(int grp)
{
	struct osd *o = gosd;
	struct group *g;
	char name[0x30];
	int i;

	if ((unsigned)grp >= NR_OSD_GRP) {
		LOGE(TAG, "func:%s, invalidate grpNum:%d\n", __func__, grp);
		return ERR_CHN;
	}
	CHECK(bad_device(__func__));
	if (o->device->group[grp]) {	/* the original starts a second thread and loses the first */
		LOGW(TAG, "%s: group %d exists\n", __func__, grp);
		return 0;
	}
	snprintf(name, sizeof name, "%s-%d", o->device->name, grp);
	g = create_group(DEV_OSD, grp, name, update);
	if (!g) {
		LOGE(TAG, "create_group %s failed\n", name);
		return ERR_CREATE;
	}
	pthread_mutex_lock(&o->lock);
	for (i = 0; i < NR_RGN; i++) {
		o->grp[grp].rgn[i].handle = i;
		o->grp[grp].rgn[i].attr.layer = 0;
	}
	o->grp[grp].id = grp;
	o->grp[grp].fifo_prio = 0;
	pthread_mutex_unlock(&o->lock);
	g->nr_outputs = NR_OUTPUTS;
	g->device = o->device;
	o->device->group[grp] = g;
	return 0;
}

int IMP_OSD_DestroyGroup(int grp)
{
	struct osd *o = gosd;
	int i;

	if ((unsigned)grp >= NR_OSD_GRP) {
		LOGE(TAG, "func:%s, invalidate grpNum:%d\n", __func__, grp);
		return ERR_CHN;
	}
	CHECK(bad_device(__func__));
	if (!o->device->group[grp]) {
		LOGE(TAG, "Group-%d is not created\n", grp);
		return ERR_UNEXIST;
	}
	destroy_group(o->device->group[grp], DEV_OSD);
	o->device->group[grp] = NULL;
#if HAVE_DBOX	/* T40, T41 */
	o->grp[grp].started = 0;
#endif
#ifdef CHIP_T40
	o->seen[grp != 0].vaddr = 0;
#endif
	for (i = 0; i < NR_OSD_GRP; i++)
		if (o->grp[i].started == 1)
			return 0;
	ipu_close();
	return 0;
}

#ifdef CHIP_T41
/* Called with every frame when it is drawn, until its place is taken by another one or NULL. */
int IMP_OSD_SetGroupCallback(int grp, OSD_Frame_CALLBACK callback)
{
	struct osd *o = gosd;

	if ((unsigned)grp >= NR_OSD_GRP) {
		LOGE(TAG, "func:%s, invalidate grpNum:%d\n", __func__, grp);
		return -1;
	}
	if (!o || !o->device->group[grp]) {
		LOGE(TAG, "Group-%d is not created\n", grp);
		return -1;
	}
	o->grp[grp].callback = callback;
	return 0;
}
#endif

int IMP_OSD_AttachToGroup(IMPCell *from, IMPCell *to)
{
	if (system_attach(from, to) >= 0)
		return 0;
	LOGE(TAG, "%s (device,group,output)=(%d,%d,%d)->(%d,%d,%d) failed\n", __func__,
		from->deviceID, from->groupID, from->outputID, to->deviceID, to->groupID, to->outputID);
	return ERR_SUPPORT;
}

static int start(int grp, int on, const char *func)
{
	CHECK(bad_group(grp, func));
	pthread_mutex_lock(&gosd->lock);
	gosd->grp[grp].started = on;
	pthread_mutex_unlock(&gosd->lock);
	return 0;
}
int IMP_OSD_Start(int grp) { return start(grp, 1, __func__); }
int IMP_OSD_Stop(int grp) { return start(grp, 0, __func__); }

/* ------------------------------ regions ------------------------------ */
static void *rmem_alloc(struct osd *o, size_t size)
{
	void *p = (void *)(uintptr_t)osd_mem_alloc(&o->mem, size);

	follow_moves(o);
	return p;
}

IMPRgnHandle IMP_OSD_CreateRgn(IMPOSDRgnAttr *a)
{
	struct osd *o = gosd;
	struct region *r;
	void *data = NULL;
	int with_data = a && has_data(a->type), err = ERR_UNEXIST;

	CHECK(bad_device(__func__));
	pthread_mutex_lock(&o->lock);
	r = o->free_first;
	if (!r) {
		LOGE(TAG, "osd->freerlist is empty\n");
		goto fail;
	}
	if (with_data) {
		size_t size = data_size(a);

		data = in_pool(a->type) ? rmem_alloc(o, size) : calloc(1, size);
		if (!data) {
			LOGE(TAG, "%s prData failed\n", in_pool(a->type) ? "mem alloc" : "calloc");
			err = ERR_NOMEM;
			goto fail;
		}
		if (a->data.picData.pData)
			copy_picture(data, a->data.picData.pData, a);
	}
	REMOVE(o->free_first, o->free_last, r);
	APPEND(o->first, o->last, r);
	r->created = 1;
	r->fifo = NULL;
	r->with_alpha = 0;
	if (a)
		copy_attr(&r->attr, a, 0);
	else
		memset(&r->attr, 0, sizeof r->attr);
	if (with_data)
		r->attr.data.picData.pData = data;
	pthread_mutex_unlock(&o->lock);
#if defined CHIP_T31 || defined CHIP_T41
	LOGI(TAG, "%s(%d) create handle=%d success\n", __func__, __LINE__, r->handle);
#endif
	return r->handle;
fail:
	pthread_mutex_unlock(&o->lock);
	return err;
}

void IMP_OSD_DestroyRgn(IMPRgnHandle h)
{
	struct osd *o = gosd;
	struct region *r;

	if (BAD_HANDLE(h))
		return;
	r = &o->rgn[h];
	pthread_mutex_lock(&o->lock);
	if (r->created && r->registered < 1) {
		REMOVE(o->first, o->last, r);
		APPEND(o->free_first, o->free_last, r);
		r->created = 0;
		free_data(o, r);
		if (r->fifo)
			fifo_free(r->fifo);
		r->fifo = NULL;
		memset(&r->attr, 0, sizeof r->attr);
	}
	pthread_mutex_unlock(&o->lock);
}

static int not_created(const struct region *r, const char *func)
{
	if (r->created)
		return 0;
	LOGE(TAG, "%s, the region %d hasn't been created\n", func, r->handle);
	return ERR_UNEXIST;
}

/*
 * Memory for the new attributes of a region: the old one, resized, or another.  The region changes only
 * on success; data and type then always fit.  NULL: *why tells, *err is the error code.
 */
static void *new_data(struct osd *o, struct region *r, const IMPOSDRgnAttr *a, size_t size, const char **why, int *err)
{
	int from = r->attr.type, heap = on_heap(from);
	void *p = r->attr.data.picData.pData;

	*err = ERR_NOMEM;
	*why = "malloc pData size=%d failed";
	if (in_pool(a->type)) {
		if (in_pool(from) && data_size(&r->attr) == size)
			return p;
		if (from != OSD_REG_INV) {
			/* from heap to pool, too: the original gave the 2D unit a heap address */
			*why = "err_set_pic_rmem_attr";
			*err = ERR_SUPPORT;
			return NULL;
		}
		return rmem_alloc(o, size);
	}
	if (in_pool(from)) {
		if (a->type == OSD_REG_BITMAP) {
			*why = "err_pic_rmem_change_to_bitmap";
			*err = ERR_SUPPORT;
			return NULL;
		}
		p = malloc(size);
		if (p)
			free_data(o, r);	/* was lost for the pool */
		return p;
	}
	if (heap && p && data_size(&r->attr) == size)
		return p;
	p = realloc(heap ? p : NULL, size);
	if (p && heap)
		r->attr.data.picData.pData = p;
	return p;
}

/* 0 or the error code */
static int set_attr(struct osd *o, struct region *r, const IMPOSDRgnAttr *a)
{
	if (has_data(a->type)) {
		const char *func = a->type == OSD_REG_BITMAP ? "osd_set_rattr_bitmap" : "osd_set_rattr_pic", *why;
		size_t size = data_size(a), had = on_heap(r->attr.type) ? data_size(&r->attr) : 0;
		/* the caller may give back what IMP_OSD_GetRgnAttr() told: realloc() then keeps the contents */
		int own = had && a->data.picData.pData == r->attr.data.picData.pData;
		int err, copied = own;
		void *p = new_data(o, r, a, size, &why, &err);

		if (!p) {
			char text[64];

			snprintf(text, sizeof text, why, (int)size);
			LOGE(TAG, "%s:%s\n", func, text);
			return err;
		}
		if (own)
			memset((char *)p + min(had, size), 0, size - min(had, size));
		else if (a->data.picData.pData)
			copied = copy_picture(p, a->data.picData.pData, a);
		if (!copied)	/* the original shows what malloc() gave */
			memset(p, 0, size);
		r->with_alpha = 0;
		copy_attr(&r->attr, a, 0);
		r->attr.data.picData.pData = p;
		return 0;
	}
	if (in_pool(r->attr.type)) {
		LOGE(TAG, "%s:err_change_to_pic_rmem\n", "osd_set_rattr_nbitmap_and_nopic");
		return ERR_SUPPORT;
	}
	free_data(o, r);
	copy_attr(&r->attr, a, 0);
	return 0;
}

int IMP_OSD_SetRgnAttr(IMPRgnHandle h, IMPOSDRgnAttr *a)
{
	struct osd *o = gosd;
	int ret;

	CHECK(BAD_HANDLE(h));
	if (!a)
		return ERR_NULL;
	pthread_mutex_lock(&o->lock);
	ret = not_created(&o->rgn[h], __func__);
	if (!ret)
		ret = set_attr(o, &o->rgn[h], a);
	pthread_mutex_unlock(&o->lock);
	return ret;
}

int IMP_OSD_SetRgnAttrWithTimestamp(IMPRgnHandle h, IMPOSDRgnAttr *a, IMPOSDRgnTimestamp *t)
{
	struct osd *o = gosd;
	struct timed_attr n;
	struct region *r;
	const char *why = NULL;
	int err = NEW_API ? ERR_NOMEM | ERR_SUPPORT : -1;

	if (!a || !t || !can_be_timed(a->type)) {
		LOGE(TAG, "%d, rgn with ts only support %srect and cover\n", __LINE__, NEW_API ? "" : "line ");
		return ERR_SUPPORT;
	}
	CHECK(BAD_HANDLE(h));
	copy_attr(&n.attr, a, 0);
	n.time = *t;
	r = &o->rgn[h];
	pthread_mutex_lock(&o->lock);
	/* a region that does not exist fails below; it must not get a fifo nobody frees */
	if (r->created) {
		if (!r->fifo)
			r->fifo = fifo_alloc(NR_TIMED, sizeof n);
		if (!r->fifo)
			why = "fifo_alloc";
		else if (fifo_put(r->fifo, &n))
			why = "fifo_put";
	}
	pthread_mutex_unlock(&o->lock);
	if (!why && (err = IMP_OSD_SetRgnAttr(h, a)))
		why = "IMP_OSD_SetRgnAttr";
	if (!why)
		return 0;
	LOGE(TAG, "%d, %s failed\n", __LINE__, why);
	return err;
}

int IMP_OSD_GetRgnAttr(IMPRgnHandle h, IMPOSDRgnAttr *a)
{
	struct osd *o = gosd;
	int ret;

	CHECK(BAD_HANDLE(h));
	if (!a)
		return ERR_NULL;
	pthread_mutex_lock(&o->lock);
	ret = not_created(&o->rgn[h], __func__);
	if (!ret)
		copy_attr(a, &o->rgn[h].attr, 1);
	pthread_mutex_unlock(&o->lock);
	return ret;
}

int IMP_OSD_UpdateRgnAttrData(IMPRgnHandle h, IMPOSDRgnAttrData *d)
{
	struct osd *o = gosd;
	struct region *r;
	int ret;

	CHECK(BAD_HANDLE(h));
	if (!d)
		return ERR_NULL;
	r = &o->rgn[h];
	pthread_mutex_lock(&o->lock);
	ret = not_created(r, __func__);
	if (ret)
		;
	else if (!has_data(r->attr.type))
		r->attr.data = *d;
	else if (d->picData.pData)
		copy_picture(r->attr.data.picData.pData, d->picData.pData, &r->attr);
	else
		ret = ERR_NULL;
	r->with_alpha = 0;
	pthread_mutex_unlock(&o->lock);
	return ret;
}

/* ------------------------------ regions in groups ------------------------------ */
static int not_registered(const struct grp_region *r, int grp, const char *func)
{
	if (r->registered)
		return 0;
	LOGE(TAG, "%s, the region %d hasn't been registed to group %d\n", func, r->handle, grp);
	return ERR_CONFIG;
}

int IMP_OSD_RegisterRgn(IMPRgnHandle h, int grp, IMPOSDGrpRgnAttr *a)
{
	struct osd *o = gosd;
	struct osd_group *g;
	struct grp_region *r;

	CHECK(BAD_HANDLE(h));
	CHECK(BAD_GROUP(grp));
	g = &o->grp[grp];
	r = &g->rgn[h];
	pthread_mutex_lock(&o->lock);
	if (r->registered) {
		pthread_mutex_unlock(&o->lock);
		LOGE(TAG, "the region %d has been registed to group %d\n", h, grp);
		return ERR_CONFIG;
	}
	r->handle = h;		/* also if the group does not exist yet */
	APPEND(g->first, g->last, r);
	r->registered = 1;
	o->rgn[h].registered++;
	if (a)
		r->attr = *a;
	pthread_mutex_unlock(&o->lock);
	return 0;
}

int IMP_OSD_UnRegisterRgn(IMPRgnHandle h, int grp)
{
	struct osd *o = gosd;
	struct osd_group *g;
	struct grp_region *r;

	CHECK(BAD_HANDLE(h));
	CHECK(BAD_GROUP(grp));
	g = &o->grp[grp];
	r = &g->rgn[h];
	pthread_mutex_lock(&o->lock);
	if (!r->registered) {
		pthread_mutex_unlock(&o->lock);
		LOGE(TAG, "the region %d hasn't been registed to group %d\n", h, grp);
		return ERR_CONFIG;
	}
	REMOVE(g->first, g->last, r);
	r->registered = 0;
	o->rgn[h].registered--;
	memset(&r->attr, 0, sizeof r->attr);
	pthread_mutex_unlock(&o->lock);
	return 0;
}

int IMP_OSD_GetGrpRgnAttr(IMPRgnHandle h, int grp, IMPOSDGrpRgnAttr *a)
{
	struct osd *o = gosd;
	int ret;

	CHECK(BAD_HANDLE(h));
	CHECK(BAD_GROUP(grp));
	if (!a)
		return ERR_NULL;
	pthread_mutex_lock(&o->lock);
	ret = not_registered(&o->grp[grp].rgn[h], grp, __func__);
	if (!ret)
		*a = o->grp[grp].rgn[h].attr;
	pthread_mutex_unlock(&o->lock);
	return ret;
}

/* Put a region behind those with the same or a lower layer.  New ones start at the end whatever their
 * layer, so the list need not be sorted. */
static void sort_in(struct osd_group *g, struct grp_region *r)
{
	struct grp_region *p = g->first;

	if (p == r) {
		do
			p = p->next;
		while (p && p->attr.layer > r->attr.layer);
		if (!p)
			return;
	}
	while (p && (p == r || p->attr.layer <= r->attr.layer))
		p = p->next;
	if (p == r->next)
		return;
	REMOVE(g->first, g->last, r);
	if (!p) {
		APPEND(g->first, g->last, r);
		return;
	}
	r->next = p;
	r->prev = p->prev;
	if (p->prev)
		p->prev->next = r;
	else
		g->first = r;
	p->prev = r;
}

int IMP_OSD_SetGrpRgnAttr(IMPRgnHandle h, int grp, IMPOSDGrpRgnAttr *a)
{
	struct osd *o = gosd;
	int ret;

	CHECK(BAD_HANDLE(h));
	CHECK(BAD_GROUP(grp));
	if (!a)
		return ERR_NULL;
	pthread_mutex_lock(&o->lock);
	ret = not_registered(&o->grp[grp].rgn[h], grp, __func__);
	if (!ret) {
		o->grp[grp].rgn[h].attr = *a;
		sort_in(&o->grp[grp], &o->grp[grp].rgn[h]);
	}
	pthread_mutex_unlock(&o->lock);
	return ret;
}

int IMP_OSD_ShowRgn(IMPRgnHandle h, int grp, int show)
{
	struct osd *o = gosd;
	int ret;

	CHECK(BAD_HANDLE(h));
	CHECK(BAD_GROUP(grp));
	pthread_mutex_lock(&o->lock);
	ret = not_registered(&o->grp[grp].rgn[h], grp, __func__);
	if (!ret) {
		o->grp[grp].rgn[h].attr.show = show;
		if (!show && o->rgn[h].fifo)
			fifo_clear(o->rgn[h].fifo);
	}
	pthread_mutex_unlock(&o->lock);
	return ret;
}

#if NEW_API
/* ------------------------------ what T23 added ------------------------------ */
int IMP_OSD_RgnCreate_Query(IMPRgnHandle h, IMPOSDRgnCreateStat *st)
{
	struct osd *o = gosd;

	if (!st) {
		LOGE(TAG, "pstStatus is NULL\n");
		return ERR_NULL;
	}
	CHECK(BAD_HANDLE(h));
	pthread_mutex_lock(&o->lock);
	st->status = o->rgn[h].created;
	pthread_mutex_unlock(&o->lock);
	return 0;
}

int IMP_OSD_RgnRegister_Query(IMPRgnHandle h, int grp, IMPOSDRgnRegisterStat *st)
{
	struct osd *o = gosd;

	if (!st) {
		LOGE(TAG, "pstStatus is NULL\n");
		return ERR_NULL;
	}
	CHECK(BAD_HANDLE(h));
	CHECK(BAD_GROUP(grp));
	pthread_mutex_lock(&o->lock);
	st->status = o->grp[grp].rgn[h].registered;
	pthread_mutex_unlock(&o->lock);
	return 0;
}

#ifndef CHIP_T40
/* physical memory with a copy of the data; nobody frees it */
int IMP_OSD_Alloc(uint32_t *paddr, const void *data, int size)
{
	struct imp_alloc m = { 0 };

	if (IMP_Alloc(&m, size, "osd") < 0)
		return ERR_NOMEM;	/* the original copies to address 0 */
	memcpy((void *)(uintptr_t)m.vaddr, data, size);
	*paddr = m.paddr;
	return 0;
}
#endif

uint32_t IMP_ISPOSD_Alloc(int size)
{
	struct imp_alloc m = { 0 };

	if (IMP_Alloc(&m, size, "IspOsdBuf") >= 0)
		return m.vaddr;
	LOGE(TAG, "IMP_Alloc(%d) failed\n", size);
	return 0;
}

#ifdef CHIP_T40
/*
 * As find_bright_ground() of the other chips, but called by the application and with five points per
 * letter: its middle and two to the left, right, above and below.  handle: not that of a region, but 0
 * for the last frame of group 0, 1 for that of the others.  Does nothing without fontData.istimestamp.
 */
int IMP_OSD_GetRegionLuma(IMPRgnHandle handle, IMPOSDRgnAttr *a)
{
	static const struct { int x, y; } point[5] = { { -2, 0 }, { 0, 0 }, { 2, 0 }, { 0, -4 }, { 0, 4 } };
	struct osd *o = gosd;
	IMPOSDFontAttrData *t;
	const uint8_t *luma;
	unsigned i, k, size, limit;
	int width;

	/* the original reads address 0 for other handles */
	if (!a || !o || (unsigned)handle > 1)
		return -1;
	t = &a->fontData;
	pthread_mutex_lock(&o->lock);
	luma = (const uint8_t *)(uintptr_t)o->seen[handle].vaddr;
	width = o->seen[handle].width;
	size = width * o->seen[handle].height;
	pthread_mutex_unlock(&o->lock);
	if (!luma)
		return -1;
	if (!t->istimestamp)
		return 0;
	if (!has_data(a->type)) {
		LOGD(TAG, "rAttr type is not equal OSD_REG_BITMAP/OSD_REG_PIC/OSD_REG_PIC_RMEM\n");
		return -1;
	}
	if (!t->invertColorSwitch)
		return 0;
	limit = bright_limit(t);
	/* one more than there are letters, as in the original, but not behind colType[] */
	for (i = 0; i <= t->length && i < sizeof t->colType / sizeof t->colType[0]; i++) {
		unsigned sum = 0;

		for (k = 0; k < 5; k++) {
			unsigned at = (a->rect.p0.y + t->data.fontHeight / 2 + point[k].y) * width +
				a->rect.p0.x + i * t->data.fontWidth + t->data.fontWidth / 2 + point[k].x;

			if (at < size)
				sum += luma[at];
		}
		t->colType[i] = (2 * sum + 5) / 10 > limit;	/* rounded */
	}
	return 0;
}
#endif

/* Lines, frames and covers drawn by the ISP of a sensor: only handed over to the tuning functions. */
#if defined CHIP_T23
static int set_draw(int sensor, isp_draw_attr *a) { return sensor ? IMP_ISP_Tuning_SetDrawBlock_Sec(a) : IMP_ISP_Tuning_SetDrawBlock(a); }
static int set_mask(int sensor, isp_mask_attr *a) { return sensor ? IMP_ISP_Tuning_SetMaskBlock_Sec(a) : IMP_ISP_Tuning_SetMaskBlock(a); }
static int get_mask(int sensor, isp_mask_attr *a) { return sensor ? IMP_ISP_Tuning_GetMaskBlock_Sec(a) : IMP_ISP_Tuning_GetMaskBlock(a); }
static int get_osd(int sensor, IMPISPOSDAttr *a) { return sensor ? IMP_ISP_Tuning_GetOSDAttr_Sec(a) : IMP_ISP_Tuning_GetOSDAttr(a); }
static int get_draw(int sensor, isp_draw_attr *a) { return 0; }		/* the application gets nothing here */
#define SET_DRAW "IMP_ISP_Tuning_SetDrawBlock"
#define SET_MASK "IMP_ISP_Tuning_SetMaskBlock"
#elif defined CHIP_T41
#define set_draw IMP_ISP_Tuning_SetDrawBlock
#define get_draw IMP_ISP_Tuning_GetDrawBlock
#define set_mask IMP_ISP_Tuning_SetMaskBlock
#define get_mask IMP_ISP_Tuning_GetMaskBlock
#define get_osd IMP_ISP_Tuning_GetOSDAttr
#define SET_DRAW "IMP_ISP_Tuning_SetDrawBlock"
#define SET_MASK "IMP_ISP_Tuning_SetMaskBlock"
#else
#define set_draw IMP_ISP_SetDrawAttr
#define get_draw IMP_ISP_GetDrawAttr
#define set_mask IMP_ISP_Tuning_SetMask
#define get_mask IMP_ISP_Tuning_GetMask
#define get_osd IMP_ISP_GetOSDAttr
#define SET_DRAW "IMP_ISP_SetDrawAttr"
#define SET_MASK "IMP_ISP_Tuning_SetMask"
#endif

static int set_isp(int sensor, IMPOSDRgnAttr *a, int show, const char *func)
{
	struct osd *o = gosd;
	int ret = 0;

	if (!a) {
		LOGE(TAG, "%s, Invalidate prAttr\n", func);
		return ERR_NULL;
	}
	if (a->type != OSD_REG_ISP_PIC && a->type != OSD_REG_ISP_LINE_RECT && a->type != OSD_REG_ISP_COVER) {
		LOGE(TAG, "%s, prAttr->type:%d != (OSD_REG_ISP_PIC/OSD_REG_ISP_LINE_RECT/OSD_REG_ISP_COVER)\n", func, a->type);
		return ERR_SUPPORT;
	}
	if (!o) {
		LOGE(TAG, "%s, getOsd() error,init osd resource first\n", func);
		return ERR_UNEXIST;
	}
	pthread_mutex_lock(&o->isp_lock);
	o->isp_show = show != 0;
	if (a->type == OSD_REG_ISP_PIC) {
		LOGE(TAG, "%s, Now, OSD_REG_ISP_PIC not use this interface! use IMP_OSD_CreateRgn_ISP \n", func);
		ret = ERR_SUPPORT;
	} else if (a->type == OSD_REG_ISP_LINE_RECT) {
		if (set_draw(sensor, &a->osdispdraw.stDrawAttr) < 0) {
			LOGE(TAG, "%s, " SET_DRAW " error,check param\n", func);
			ret = ERR_SUPPORT;
		}
	} else if (set_mask(sensor, &a->osdispdraw.stCoverAttr) < 0) {
		LOGE(TAG, "%s, " SET_MASK " error,check param\n", func);
		ret = -1;
	}
	pthread_mutex_unlock(&o->isp_lock);
	return ret;
}

static int get_isp(int sensor, IMPOSDRgnAttr *a, int *show, const char *func)
{
	if (!a || !show) {
		LOGE(TAG, "%s, Invalidate prAttr\n", func);
		return ERR_NULL;
	}
	if (!gosd) {
		LOGE(TAG, "%s, getOsd() error,init osd resource first\n", func);
		return ERR_UNEXIST;
	}
	*show = gosd->isp_show;
	if (get_draw(sensor, &a->osdispdraw.stDrawAttr) < 0) {
		LOGE(TAG, "%s, IMP_ISP_GetDrawAttr error,check param\n", func);
		return ERR_SUPPORT;
	}
	/* T23 and T41: the pictures' format goes to the first words of stpicAttr */
	if (get_osd(sensor, (IMPISPOSDAttr *)&a->osdispdraw.stpicAttr) < 0) {
		LOGE(TAG, "%s, IMP_ISP_GetOSDAttr error,check param\n", func);
		return ERR_SUPPORT;
	}
	if (get_mask(sensor, &a->osdispdraw.stCoverAttr) < 0) {
		LOGE(TAG, "%s, IMP_ISP_Tuning_SetMask error,check param\n", func);
		return ERR_SUPPORT;
	}
	return 0;
}

#ifdef CHIP_T23
int IMP_OSD_SetRgnAttr_ISP(IMPOSDRgnAttr *a, int show) { return set_isp(0, a, show, __func__); }
int IMP_OSD_GetRgnAttr_ISP(IMPOSDRgnAttr *a, int *show) { return get_isp(0, a, show, __func__); }
int IMP_OSD_SetRgnAttr_ISP_Sec(IMPOSDRgnAttr *a, int show) { return set_isp(1, a, show, __func__); }
int IMP_OSD_GetRgnAttr_ISP_Sec(IMPOSDRgnAttr *a, int *show) { return get_isp(1, a, show, __func__); }
#else
int IMP_OSD_SetRgnAttr_ISP(int sensor, IMPOSDRgnAttr *a, int show)
{
	if ((unsigned)sensor < 2)
		return set_isp(sensor, a, show, __func__);
	LOGE(TAG, "%s, Invalidate sensornum,ISP draw osd only support chn0 chn1\n", __func__);
	return ERR_CHN;
}

int IMP_OSD_GetRgnAttr_ISP(int sensor, IMPOSDRgnAttr *a, int *show)
{
	if ((unsigned)sensor < 2)
		return get_isp(sensor, a, show, __func__);
	LOGE(TAG, "%s, Invalidate chNum,ISP draw osd only support chn0 chn1\n", __func__);
	return ERR_CHN;
}
#endif
#endif
