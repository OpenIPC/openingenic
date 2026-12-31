/* SPDX-License-Identifier: MIT
 * The 2D unit behind /dev/ipu: draws up to four pictures or rectangles on a frame, converts frames.
 *
 * The driver takes physical addresses.  Pictures in the application's memory are copied to the OSD's
 * pool first, behind the pictures that stay there. */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "osd_int.h"

#define IOCTL_IPU_START		_IO('I', 106)
#define IOCTL_IPU_BUF_FLUSH_CACHE _IO('I', 118)

struct ipu_drv_layer { uint32_t fmt, para, ayuv, x, y, w, h, paddr; };
struct ipu_drv_param {
	uint32_t cmd, bg_w, bg_h, bg_fmt, bg_paddr, out_fmt;
	struct ipu_drv_layer layer[IPU_NR_OSD];
};
_Static_assert(sizeof(struct ipu_drv_param) == 0x98, "ipu_drv_param");
struct ipu_flush { uint32_t vaddr, size; };
#define FLUSH_SIZE 0x100000		/* more than the cache: the driver writes all of it back */

/* ipu_drv_layer.para */
enum {
	PARA_ENABLE = 1 << 0,
	PARA_GLOBAL_ALPHA = 1 << 1,	/* 2 and 4: which alpha counts besides the global one */
	PARA_PIXEL_ALPHA = 1 << 2,
	PARA_ALPHA_SHIFT = 3,		/* 8 bits */
	PARA_ORDER_SHIFT = 11,		/* 7 bits: arrangement of the bytes */
	PARA_CSC_SHIFT = 24,		/* 2 bits: 1 YUV to RGB, 2 RGB to YUV */
	PARA_FILL = 1 << 23,		/* no picture, one colour */
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int ipu_fd = -1;

static int open_locked(void)
{
	if (ipu_fd >= 0)
		return 0;
	ipu_fd = open("/dev/ipu", O_RDWR);
	if (ipu_fd < 0) {
		puts("ipu: Cann't open /dev/ipu");
		return -1;
	}
	return 0;
}

static void close_locked(void)
{
	if (ipu_fd >= 0)
		close(ipu_fd);
	ipu_fd = -1;
}

void ipu_close(void)
{
	pthread_mutex_lock(&lock);
	close_locked();
	pthread_mutex_unlock(&lock);
}

static int flush(void)
{
	struct ipu_flush f = { osd_pool.vaddr, FLUSH_SIZE };
	int r = ioctl(ipu_fd, IOCTL_IPU_BUF_FLUSH_CACHE, &f);

	if (r < 0)
		printf("ioctl IOCTL_IPU_BUF_FLUSH_CACHE error ret = %d\n", r);
	return r;
}

static int is_yuv(uint32_t fmt)
{
	return (fmt >= IPU_YUV422SP && fmt <= IPU_YUV420I) || fmt == IPU_NV12 || fmt == IPU_NV21 ||
		fmt == IPU_YUV420B || fmt == IPU_JZ_YUV420P || fmt == IPU_JZ_YUV420B;
}

static uint32_t alpha_bits(uint32_t alpha, uint32_t pixel_mode)
{
	return PARA_ENABLE | (alpha & 0xff) << PARA_ALPHA_SHIFT | (alpha & IPU_PIXEL_ALPHA ? 0 : pixel_mode);
}

static uint32_t fill_para(uint32_t alpha)
{
	return 2 << PARA_CSC_SHIFT | PARA_FILL | alpha_bits(alpha, PARA_PIXEL_ALPHA);
}

static int picture_para(uint32_t *para, const struct ipu_layer *l, uint32_t bg_fmt)
{
	uint32_t order, csc = is_yuv(bg_fmt) ? 2 : 0, mode = PARA_PIXEL_ALPHA;

	switch (l->fmt) {
	case IPU_ARGB8888: order = 0x00; break;
	case IPU_ABGR8888: order = 0x28; break;
	case IPU_RGBA8888:
	case IPU_RGBX8888: order = 0x40; break;
	case IPU_RGBA5551: order = 0x44; break;
	case IPU_BGRA8888:
	case IPU_BGRX8888: order = 0x68; break;
	case IPU_BGRA5551: order = 0x6c; break;
	case IPU_NV12:
	case IPU_NV21:
		order = l->fmt == IPU_NV12 ? 0x6a : 0x6b;
		csc = is_yuv(bg_fmt) ? 0 : 1;
		if (NV12_GLOBAL_ALPHA)
			mode = PARA_GLOBAL_ALPHA;	/* these have no alpha of their own */
		break;
	default:
		return -1;
	}
	*para = csc << PARA_CSC_SHIFT | order << PARA_ORDER_SHIFT | alpha_bits(l->alpha, mode);
	return 0;
}

static size_t picture_size(const struct ipu_layer *l)
{
	size_t n = l->w * l->h;

	switch (l->fmt) {
	case IPU_NV12:
	case IPU_NV21: return n * 3 / 2;	/* the original reads 4 bytes a pixel for NV21 */
	case IPU_RGBA5551:
	case IPU_BGRA5551: return n * 2;
	default: return n * 4;
	}
}

/* room in the pool for a copy, behind *used; -1 if there is none */
static int64_t reserve(size_t size, uint32_t *used)
{
	uint32_t at = (*used + 3) & ~3u;

	if (at > osd_pool.size || size > osd_pool.size - at)
		return -1;
	*used = at + size;
	return at;
}

int ipu_no_room(const struct ipu_osd *o, uint32_t used)
{
	const struct ipu_layer *l;
	uint32_t para;
	int i, n = 0;

	for (i = 0; i < IPU_NR_OSD; i++) {
		l = &o->layer[i];
		if ((o->cmd >> i & 1) && l->vaddr && !l->paddr && picture_para(&para, l, o->fmt) == 0)
			n += reserve(picture_size(l), &used) < 0;
	}
	return n;
}

static int set_layer(struct ipu_drv_layer *d, const struct ipu_layer *l, uint32_t bg_fmt, uint32_t *used)
{
	d->fmt = l->fmt;
	d->x = l->x;
	d->y = l->y;
	d->w = l->w;
	d->h = l->h;
	if (!l->vaddr) {
		d->para = fill_para(l->alpha);
		d->ayuv = l->ayuv;	/* on T21 and T23 the original gives all the colour of the last one */
		return 0;
	}
	if (picture_para(&d->para, l, bg_fmt) < 0) {
		puts("ipu: err osd fmt not support ");
		printf("ipu: %s,%d error _ipu_set_osdx_para\n", "ipu_osd", __LINE__);
		return -1;
	}
	d->paddr = l->paddr;
	if (!l->paddr) {
		size_t size = picture_size(l);
		int64_t at = reserve(size, used);

		if (at < 0) {
			printf("ipu: %s,%d error ipu buffer too small, OSD need Buffer size is %zu\n", "ipu_osd", __LINE__, *used + size);
			return -1;
		}
		memcpy((void *)(uintptr_t)(osd_pool.vaddr + (uint32_t)at), (void *)(uintptr_t)l->vaddr, size);
		d->paddr = osd_pool.paddr + (uint32_t)at;
	}
	return 0;
}

int ipu_draw(const struct ipu_osd *o, uint32_t used)
{
	struct ipu_drv_param p = { .cmd = o->cmd & 0xf, .bg_w = o->w, .bg_h = o->h, .bg_fmt = o->fmt, .bg_paddr = o->paddr, .out_fmt = o->fmt };
	int i, r, cancel, lost = 0;

	/* open() and printf() may end the group's thread, which must not take the lock along */
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancel);
	pthread_mutex_lock(&lock);
	if (open_locked() < 0) {
		printf("ipu: error ipu_init ret = %d\n", -1);
		pthread_mutex_unlock(&lock);
		pthread_setcancelstate(cancel, NULL);
		return -1;
	}
	/* The original gives up at the first bad picture, and the covers of the same pass are missing. */
	for (i = 0; i < IPU_NR_OSD; i++)
		if ((o->cmd >> i & 1) && set_layer(&p.layer[i], &o->layer[i], o->fmt, &used) < 0) {
			memset(&p.layer[i], 0, sizeof p.layer[i]);
			p.cmd &= ~(1u << i);
			lost = 1;
		}
	if (lost && !p.cmd)
		goto out;
	r = flush();
	if (r >= 0 && (r = ioctl(ipu_fd, IOCTL_IPU_START, &p)))
		printf("ioctl error ret = %d\n", r);
	if (r)
		close_locked();		/* the next call opens it anew */
	lost |= r;
out:
	pthread_mutex_unlock(&lock);
	pthread_setcancelstate(cancel, NULL);
	return lost ? -1 : 0;
}

/* ---- conversion of whole NV12 frames, for the frame source; physical addresses ---- */
static int convert(uint32_t src, uint32_t dst, int w, int h, uint32_t fmt)
{
	int whole = !MAY_BE_T10 || fmt != IPU_HSV;	/* T10, T20: that one leaves the cache to the caller */
	struct ipu_drv_param p = { .cmd = IPU_CMD_CSC, .bg_w = w, .bg_h = h, .bg_fmt = IPU_NV12, .bg_paddr = src, .out_fmt = fmt };
	int r;

	p.layer[0].paddr = dst;
	pthread_mutex_lock(&lock);
	if ((r = open_locked()) < 0) {
		printf("ipu: error ipu_init ret = %d\n", r);
	} else if ((r = whole ? flush() : 0) >= 0) {
		r = ioctl(ipu_fd, IOCTL_IPU_START, &p);
		if (r < 0)
			printf("ioctl test error: ret = %d\n", r);
		else if (whole)
			r = flush();
	}
	pthread_mutex_unlock(&lock);
	return r < 0 ? -1 : 0;
}

int ipu_csc_nv12_to_hsv(uint32_t src, uint32_t dst, int w, int h) { return convert(src, dst, w, h, IPU_HSV); }
#if !defined CHIP_T31 && !defined CHIP_T21
int ipu_csc_nv12_to_bgra(uint32_t src, uint32_t dst, int w, int h) { return convert(src, dst, w, h, IPU_BGRA8888); }
#else
int ipu_csc_nv12_to_rgba(uint32_t src, uint32_t dst, int w, int h) { return convert(src, dst, w, h, IPU_RGBA8888); }
#endif
int ipu_csc_nv12_to_nv21(uint32_t src, uint32_t dst, int w, int h) { return convert(src, dst, w, h, IPU_NV21); }
