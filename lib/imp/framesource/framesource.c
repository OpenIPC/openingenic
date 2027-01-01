/* SPDX-License-Identifier: MIT
 * Frame source: channels of the ISP (/dev/framechan%d) and channels made from them.
 *
 * Physical channel: the tick thread waits for the driver to finish a picture and posts the group's
 * thread, which fetches it (VBMGetFrame -> get_frame -> DQBUF), works on it in update() and hands it
 * to whoever is bound.  The last one to release it gives it back to the driver (release_frame -> QBUF).
 * Extension channel: its frames are filled by the group's thread of the channel it is made from.
 * On T40 and T41 nobody fills them; i2d.c, ipc.c and inject.c have what is new there.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "framesource.h"

#define CPU_T31_720P	0xb		/* get_cpu_id() of the chip limited to 1280x720 */
#define MAX_DELAY	100
#ifdef CHIP_T41
#define CREATE_ALIGN	8		/* of the width; IMP_FrameSource_SetChnAttr() wants 8 on both */
#elif defined CHIP_T40
#define CREATE_ALIGN	16
#endif
#ifdef T4X
#define ISP_REG		0x1331675c	/* the line the ISP writes */
#elif defined CHIP_T31
#define ISP_REG		0x13309888
#endif

struct ext {
	int nr;
	unsigned seq;
	uint16_t *tmp;			/* for the scaler */
	int *steps;			/* tables of the scaler of T23 and T21 */
	struct imp_alloc buf;		/* scaled NV12 picture before the colour conversion */
	struct { enum { SLOT_FREE, SLOT_FILLING, SLOT_READY, SLOT_TAKEN } state; unsigned seq; } slot[];
};

/* What the library of 1.1.6 is given by IMP_FrameSource_EnableChnUndistort(); not in the SDK's headers. */
struct undistort {
	int arg;
	int r4[2];
	const int *map;
	int r10;
	int (*run)(uint32_t src, int stride, uint32_t dst, int, int, int, int width, int height, int arg);
};

struct fs_dev *fs;
struct fs_state fs_state[NR_CHANNELS] = { [0 ... NR_CHANNELS - 1] = {
	.lock = PTHREAD_MUTEX_INITIALIZER, .feed = PTHREAD_MUTEX_INITIALIZER,
	.ready = PTHREAD_COND_INITIALIZER, .timed = PTHREAD_COND_INITIALIZER, .snapped = PTHREAD_COND_INITIALIZER,
#ifdef T4X
	.i2d_ready = PTHREAD_COND_INITIALIZER, .ex_done = PTHREAD_COND_INITIALIZER,
#endif
} };

/* Locks, outermost first: fs_api_lock, feed, fs_state.lock, the frame's lock in vbm.c, slot_lock. */
pthread_mutex_t fs_api_lock[NR_CHANNELS] = { [0 ... NR_CHANNELS - 1] = PTHREAD_MUTEX_INITIALIZER };	/* create ... destroy */
static pthread_mutex_t pool_lock = PTHREAD_MUTEX_INITIALIZER;	/* vbm.c's table of frames, counters in *fs */
#ifndef T4X
static pthread_mutex_t kernel_lock = PTHREAD_MUTEX_INITIALIZER;	/* rotation and scalers have global state */
#endif
static pthread_mutex_t slot_lock = PTHREAD_MUTEX_INITIALIZER;	/* fs_state.ext and its slots */

#ifndef T4X
static resize_fn *resize;
#endif
#ifdef ISP_REG
static uint32_t isp_reg;		/* mapped once, on the first frame of channel 0 */
#endif
#if HAVE_ATTR_CHECKS
static int sensor_width, sensor_height;
#endif
struct vbm_frame *fs_tick = (struct vbm_frame *)&fs_tick;	/* posted to a group: "a frame is there" */

static const struct { uint32_t fourcc; uint8_t mul, div; } formats[] = {
#ifdef T4X
	/* The original knows no size of NV21 and copies pictures of that format into buffers of 0 bytes. */
	[PIX_FMT_YUYV422] = { ~0u, 2, 1 },
	[PIX_FMT_UYVY422] = { ~0u, 2, 1 },
	[PIX_FMT_NV12] = { FOURCC_NV12, 3, 2 },
	[PIX_FMT_NV21] = { FOURCC_NV21, 3, 2 },
	[PIX_FMT_RGB565BE] = { ~0u, 2, 1 },
	[PIX_FMT_BGR0] = { ~0u, 4, 1 },
	[PIX_FMT_RAW] = { 7, 2, 1 },
	[PIX_FMT_YUV422] = { 2, 2, 1 },	/* in two planes */
	[PIX_FMT_YVU422] = { 3, 2, 1 },
	[PIX_FMT_UVY422] = { 4, 2, 1 },
	[PIX_FMT_VUY422] = { 5, 2, 1 },
	[PIX_FMT_RAW8] = { 6, 1, 1 },
	[PIX_FMT_RAW16] = { 7, 2, 1 },
#else
	[PIX_FMT_YUYV422] = { 0x56595559, 2, 1 },
	[PIX_FMT_UYVY422] = { 0x59565955, 2, 1 },
	[PIX_FMT_NV12] = { FOURCC_NV12, 3, 2 },
	[PIX_FMT_BGR24] = { 0x33524742, 3, 1 },
#ifdef T10_T20
	[PIX_FMT_BGRA] = { ~0u, 4, 1 },
	[PIX_FMT_RGB565BE] = { 0x50424752, 2, 1 },
	[PIX_FMT_HSV] = { ~0u, 4, 1 },
#else
	[PIX_FMT_RGB565BE] = { 0x34524742, 4, 1 },	/* the driver's 32 bit format, whatever the name says */
#endif
	[PIX_FMT_BGR0] = { 0x34524742, 4, 1 },
#endif
};

static uint32_t fourcc(unsigned fmt)
{
	return fmt < sizeof formats / sizeof *formats && formats[fmt].mul ? formats[fmt].fourcc : ~0u;
}

static uint32_t picture_size(unsigned fmt, uint32_t pixels)
{
	return fmt < sizeof formats / sizeof *formats && formats[fmt].mul ? pixels * formats[fmt].mul / formats[fmt].div : 0;
}

#ifdef T4X
static int is_raw(int fmt) { return fmt == PIX_FMT_RAW || fmt == PIX_FMT_RAW8 || fmt == PIX_FMT_RAW16; }

static int64_t now_ms(void)
{
	struct timeval t;

	gettimeofday(&t, NULL);
	return t.tv_sec * 1000LL + t.tv_usec / 1000;
}
#endif

#ifdef CHIP_T31
static int64_t now_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
#endif

struct fs_chn *fs_get_channel(int chn, const char *func, int line, bool number)
{
	char which[16] = "";

	if (number) snprintf(which, sizeof which, "[chn%d]", chn);
	if (chn < 0 || chn >= NR_CHANNELS)
		imp_log_fun(6, IMP_Log_Get_Option(), 2, TAG, __FILE__, line, func, "%s(): Invalid chnNum %d\n", func, chn);
	else if (!fs)
		imp_log_fun(6, IMP_Log_Get_Option(), 2, TAG, __FILE__, line, func, "%s():%s FrameSource is invalid,maybe system was not inited yet.\n", func, which);
	else return &fs->chn[chn];
	return NULL;
}

/* ---------------------------------------------------------------- frames of a physical channel */

/* The original's VBMGetFrame() does not look at our result: it goes on with the frame of this index, or on
 * T31, T40 and T41 with one of its own that is in no pool, if the type is 2; T31 reads that one word too far. */
static void no_frame(struct vbm_frame *f)
{
	f->index = 0;
#ifdef CHIP_T31
	f->type = 2;
	f->cpu_reg = 2;
#elif defined T4X
	own(f)->type = 2;
#endif
	fs_state[f->pool].got = 0;
}

/* what vbm.c takes over from f into the frame of the pool */
static void describe_frame(const struct fs_chn *c, struct fs_frame *f, const struct fs_buffer *b)
{
#if defined CHIP_T31
	int64_t t = now_us();

	f->type = b->reserved;
	f->r3e6 = b->reserved >> 16;
	f->cpu_reg = f->pool == 0 ? isp_reg : 0;
	memcpy(f->get_ts, &t, sizeof f->get_ts);
#elif defined T4X
	f->type = b->reserved;
	f->lines = b->reserved >> 16;
	f->cpu_reg = f->pool == 0 ? isp_reg : 0;
	f->get_ms = now_ms();
#elif defined CHIP_T23
	f->type = b->reserved;
	f->lines = b->reserved >> 16;
	f->reserved2 = b->reserved2;
	f->threshold = c->threshold;
#elif !defined T10_T20
	f->sequence = b->sequence;
#endif
}

static int get_frame(struct vbm_frame *f, void *priv)
{
	struct fs_chn *c = &fs->chn[f->pool];
	struct fs_buffer b = { .type = FS_CAPTURE, .memory = FS_USERPTR };

#ifdef ISP_REG
	if (f->pool == 0 && !isp_reg) {
		uint32_t map, len;

		if (get_mapped_addr(ISP_REG, 32, 0, &isp_reg, &map, &len) < 0) isp_reg = ~0u;
	}
#endif
	no_frame(f);
	if (ioctl(c->fd, FS_DQBUF, &b) == -1) {
		ERR("%s: VIDIOC_DQBUF failed, channel->fs_fd = %d, chnNum=%d\n", __func__, c->fd, f->pool);
		return -1;
	}
	if (b.index >= (uint32_t)(c->attr.a.nrVBs + fs_state[f->pool].max_delay)) {
		ERR("%s: buf.index >= total_buf_nums \n", __func__);
		return -1;
	}
	f->index = b.index;
	f->size = b.length;
	own(f)->timestamp = b.sec * 1000000LL + b.usec - timestamp_base;
	describe_frame(c, own(f), &b);
	fs_state[f->pool].got = 1;
#ifndef T10_T20
	struct vbm_frame *pooled;

	if ((pooled = VBMGetFrameInstance(f->pool, b.index))) GETS(own(pooled))++;
	else ERR("%s: true frame is null \n", __func__);
#endif
	IMP_LOG(2, TAG, "get cluster:%d \n", b.index);
	return 0;
}

static int release_frame(struct vbm_frame *f, void *priv)
{
	struct fs_chn *c = &fs->chn[f->pool];
	struct fs_buffer b = { .type = FS_CAPTURE, .memory = FS_USERPTR };

#ifdef CHIP_T31
	struct fs_state *s = &fs_state[f->pool];
	int64_t t = now_us();

	if (f->type == 2) return 0;
	/* Turning a picture sets its size without the lines that fill up the last macroblocks; the
	 * driver takes a buffer only with the size of the format. */
	if (s->buf_size) f->size = s->buf_size;
	memcpy(f->rel_ts, &t, sizeof f->rel_ts);
#elif defined T4X
	if (own(f)->type == 2) return 0;
	own(f)->rel_ms = now_ms();
#endif
	b.index = f->index;
	b.userptr = f->paddr;
#if HAVE_DIRECT
	if (!has_memory(c)) b.userptr = own(f)->direct_paddr;
#endif
	b.length = f->size;
	if (ioctl(c->fd, FS_QBUF, &b) == -1) {
		ERR("%s: VIDIOC_QBUF failed, poolid = %d index = %d\n", "release_Frame", f->pool, f->index);
		return -1;
	}
	IMP_LOG(2, TAG, "release cluster:%d \n", b.index);
#ifndef T10_T20
	own(f)->releases++;
#endif
	return 0;
}

static void *tick_thread(void *arg)
{
	struct fs_chn *c = arg;
	unsigned failed = 0;
	char name[32];

	sprintf(name, "FS(%d)-tick", c->index);
	prctl(PR_SET_NAME, name);
	/* It can end only while it waits: in the middle of a log message it would leave the log locked. */
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
	for (;;) {
		int frames = -1, r, err;

		IMP_LOG(2, TAG, "Tick Channel-%d\n", c->index);
		pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
		pthread_testcancel();
		/* In uClibc ioctl() can be cancelled, in musl and glibc it cannot: without this
		 * IMP_FrameSource_DisableChn() waits for ever if no picture comes any more. */
		pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);
		r = ioctl(c->fd, FS_LISTEN, &frames);
		err = errno;
		pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, NULL);
		if (r >= 0) {
			failed = 0;
			c->group->module->put(c->group->module, &fs_tick);
			pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
			continue;
		}
		pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
		/* The driver may be gone for good: do not spin, do not fill the log (then about once a minute). */
		if (failed++ % 600 == 0) LOGW(TAG, "%s(%d) ready_bufs = %d: %s\n", __func__, __LINE__, frames, strerror(err));
		pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
		usleep(failed < 7 ? 1000 << failed : 100000);
		pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
	}
	return NULL;
}

/* ---------------------------------------------------------------- frames of an extension channel */
static int ext_get_frame(struct vbm_frame *f, void *priv)
{
	struct ext *e;
	int n = -1;

	no_frame(f);
	pthread_mutex_lock(&slot_lock);
	/* the oldest one nobody has; the original takes the first in the table, also one that is still
	 * at work further down, and so gives one picture twice and another too late */
	if ((e = fs_state[f->pool].ext)) {
		for (int i = 0; i < e->nr; i++)
			if (e->slot[i].state == SLOT_READY && (n < 0 || (int)(e->slot[i].seq - e->slot[n].seq) < 0)) n = i;
		if (n >= 0) e->slot[n].state = SLOT_TAKEN;
	}
	pthread_mutex_unlock(&slot_lock);
	if (n < 0) return -1;
#ifdef T4X
	f->index = n;
	own(f)->timestamp = own(VBMGetFrameInstance(f->pool, n))->timestamp;	/* the original's is random */
#else
	memcpy(f, VBMGetFrameInstance(f->pool, n), sizeof(fs_info));
#endif
	describe_frame(&fs->chn[f->pool], own(f), &(struct fs_buffer){ 0 });
	fs_state[f->pool].got = 1;
	return 0;
}

static int ext_release_frame(struct vbm_frame *f, void *priv)
{
	struct ext *e;

	pthread_mutex_lock(&slot_lock);
	if ((e = fs_state[f->pool].ext) && f->index < e->nr) {
		e->slot[f->index].state = SLOT_FREE;
		e->slot[f->index].seq = ++e->seq;
	}
	pthread_mutex_unlock(&slot_lock);
	return 0;
}

struct ext *ext_alloc(int nr)
{
	struct ext *e = nr > 0 ? calloc(1, sizeof *e + nr * sizeof *e->slot) : NULL;

	if (e) e->nr = nr;
	return e;
}

void ext_set(struct fs_state *s, struct ext *e)
{
	struct ext *old;

	pthread_mutex_lock(&slot_lock);
	old = s->ext;
	s->ext = e;
	pthread_mutex_unlock(&slot_lock);
	if (!old) return;
	if (old->buf.vaddr) IMP_Free(&old->buf, old->buf.vaddr);
	free(old->tmp);
	free(old->steps);
	free(old);
}

#if HAVE_INJECT
/* the frame that has been free for the longest time */
int ext_take_free(struct fs_state *s)
{
	struct ext *e;
	int n = -1;

	pthread_mutex_lock(&slot_lock);
	if ((e = s->ext)) {
		for (int i = 0; i < e->nr; i++)
			if (e->slot[i].state == SLOT_FREE && (n < 0 || (int)(e->slot[i].seq - e->slot[n].seq) < 0)) n = i;
		if (n >= 0) e->slot[n].state = SLOT_FILLING;
	}
	pthread_mutex_unlock(&slot_lock);
	return n;
}

int ext_put_ready(struct fs_state *s, int n)
{
	struct ext *e;
	int r = -1;

	pthread_mutex_lock(&slot_lock);
	/* The original also takes a frame twice, or one it has not given out. */
	if ((e = s->ext) && n >= 0 && n < e->nr && e->slot[n].state == SLOT_FILLING) {
		e->slot[n].state = SLOT_READY;
		e->slot[n].seq = ++e->seq;
		r = 0;
	}
	pthread_mutex_unlock(&slot_lock);
	return r;
}
#endif

#ifndef T4X
static int same_size(const struct vbm_frame *a, const struct vbm_frame *b) { return a->width == b->width && a->height == b->height; }

/* the picture of src, or a part of it, in the size of dst as NV12 */
static int scale(struct ext *e, const IMPFSChnCrop *crop, const struct vbm_frame *src, const struct vbm_frame *dst, uint32_t to)
{
	int h = ALIGN16(src->height), dh = ALIGN16(dst->height), ch = ALIGN16(crop->height);

	if (crop->enable && (crop->left < 0 || crop->top < 0 || crop->width <= 0 || crop->height <= 0 ||
			     crop->left + crop->width > src->width || crop->top + ch > h)) {
		ERR("channel %d: crop %d,%d %dx%d is not inside %dx%d\n", dst->pool, crop->left, crop->top, crop->width, crop->height, src->width, src->height);
		return -1;
	}
	pthread_mutex_lock(&kernel_lock);
	resize(ptr(src->vaddr), ptr(to), src->width, h, dst->width, dh, crop->enable != 0,
	       crop->top * src->width + crop->left, crop->width, ch, 0, e->tmp);
	pthread_mutex_unlock(&kernel_lock);
	return 0;
}

/* The NV12 picture for a conversion to the size of dst: src itself or a scaled copy; 0: failed. */
static uint32_t scaled(struct ext *e, const IMPFSChnCrop *crop, const struct vbm_frame *src, const struct vbm_frame *dst)
{
	if (same_size(src, dst)) return src->paddr;
	if (!e->buf.vaddr && (IMP_Alloc(&e->buf, ALIGN16(dst->height) * dst->width * 3 / 2, "user") < 0 || !e->buf.vaddr)) return 0;
	return scale(e, crop, src, dst, e->buf.vaddr) < 0 ? 0 : e->buf.paddr;
}

/* make dst, a frame of channel c, from src */
static int convert(struct fs_chn *c, struct ext *e, const struct vbm_frame *src, struct vbm_frame *dst)
{
	uint32_t w = src->width, h = src->height, dw = dst->width, dh = dst->height, paddr;

	switch (c->attr.a.pixFmt) {
	case PIX_FMT_YUYV422:
		if (same_size(src, dst)) nv12_copyto_yuyv422(ptr(src->vaddr), ptr(dst->vaddr), w, ALIGN16(h));
		else puts("err: extfs yuyv422 resolution should be same to source");
		return 0;
	case PIX_FMT_HSV:
	case FMT_32BIT:
		if (!(paddr = scaled(e, &c->attr.a.crop, src, dst))) return -1;
		if (c->attr.a.pixFmt == PIX_FMT_HSV) ipu_csc_nv12_to_hsv(paddr, dst->paddr, dw, ALIGN16(dh));
		else ipu_csc_nv12_to_rgb32(paddr, dst->paddr, dw, ALIGN16(dh));
		return 0;
	default:
		if (!dw || !dh) return -1;
#ifdef CHIP_T31
		pthread_mutex_lock(&kernel_lock);
		nv12_scaler_16(ptr(src->vaddr), ptr(dst->vaddr), ptr(chroma(src)), ptr(chroma(dst)), w, h, dw, dh,
			       (w << 4) / dw, (h << 4) / dh, (dh & 15) != 0);
		pthread_mutex_unlock(&kernel_lock);
#elif !(defined CHIP_T23 || defined CHIP_T21)
		if (scale(e, &c->attr.a.crop, src, dst, dst->vaddr) < 0) return -1;
#else
		nv12_scaler_8_init(w, h, dw, dh, w, e->steps, e->steps + dh * 3);
		nv12_scaler_8_v3(ptr(src->vaddr), ptr(dst->vaddr), ptr(chroma(src)), ptr(chroma(dst)), w, h, dw, dh,
				 e->steps, e->steps + dh * 3, (dh & 15) != 0);
#endif
		return 0;
	}
}

/* give the picture to the extension channels made from this one */
static void feed_channels(int source, const struct vbm_frame *f)
{
	for (int i = FIRST_EXT; i < NR_CHANNELS; i++) {
		struct fs_chn *c = &fs->chn[i];
		struct fs_state *s = &fs_state[i];
		struct vbm_frame *dst;
		struct ext *e;
		int n;

		if (s->source != source || c->state != FS_ENABLED || c->attr.a.type != FS_EXT_CHANNEL) continue;
		pthread_mutex_lock(&s->feed);
		if (c->state != FS_ENABLED || !(e = s->ext)) goto next;
		pthread_mutex_lock(&slot_lock);
		for (n = 0; n < e->nr && e->slot[n].state != SLOT_FREE; n++) ;
		pthread_mutex_unlock(&slot_lock);
		if (n == e->nr || !(dst = VBMGetFrameInstance(i, n))) goto next;	/* its users are too slow: no picture */
		if (convert(c, e, f, dst) < 0) goto next;
		dst->index = n;
		dst->size = picture_size(c->attr.a.pixFmt, c->attr.a.picWidth * ALIGN16(c->attr.a.picHeight));
		own(dst)->timestamp = own(f)->timestamp;
		pthread_mutex_lock(&slot_lock);
		e->slot[n].state = SLOT_READY;
		e->slot[n].seq = e->seq++;
		pthread_mutex_unlock(&slot_lock);
		c->group->module->put(c->group->module, &fs_tick);
next:
		pthread_mutex_unlock(&s->feed);
	}
}

#endif

/* ---------------------------------------------------------------- delay */
static struct vbm_frame *ring_at(struct fs_state *s, int i) { return s->ring[(s->head + i) % (s->max_delay + 1)]; }

static struct vbm_frame *ring_get(struct fs_state *s)
{
	struct vbm_frame *f = ring_at(s, 0);

	s->head = (s->head + 1) % (s->max_delay + 1);
	s->count--;
	return f;
}

/* The next frame to work on.  0: none this time, the channel is still filling its delay.
 * FIFO_CACHE_PRIORITY gives out frames late, FIFO_DATA_PRIORITY at once and keeps references to the
 * last ones for IMP_FrameSource_GetTimedFrame(). */
static int next_frame(int chn, struct vbm_frame **out)
{
	struct fs_state *s = &fs_state[chn];
	struct vbm_frame *f = NULL;
	int r;

	pthread_mutex_lock(&s->lock);
	if (s->ring && s->fifo_type == FIFO_CACHE_PRIORITY && s->count > s->delay) f = ring_get(s);	/* the delay became shorter */
	pthread_mutex_unlock(&s->lock);
	if (f) { *out = f; return 1; }

	if ((r = VBMGetFrame(chn, &f)) < 0) {
		ERR("VBMGetFrame() error:%d, group->group_index = %d\n", r, chn);
		return -1;
	}
	if (!s->got) return -1;			/* the original's VBMGetFrame() does not tell */
#ifdef T4X
	if (own(f)->type == 2) { puts("err frame_work_exit"); return -1; }
#endif
	pthread_mutex_lock(&s->lock);
	if (s->ring) {
		if (s->fifo_type == FIFO_DATA_PRIORITY) {
			while (s->count && s->count >= s->delay) VBMUnLockFrame(ring_get(s));
			VBMLockFrame(f);
		}
		s->ring[(s->head + s->count++) % (s->max_delay + 1)] = f;
		if (s->fifo_type == FIFO_CACHE_PRIORITY) f = s->count > s->delay ? ring_get(s) : NULL;
		if (s->timed_wait) pthread_cond_broadcast(&s->timed);
	}
	pthread_mutex_unlock(&s->lock);
	*out = f;
	return f != NULL;
}

/* ---------------------------------------------------------------- work on the picture */
static void snap(struct fs_chn *c, struct fs_state *s, struct vbm_frame *f)
{
	uint32_t wh = f->width * f->height;
	uint8_t *dst = s->snap_data;

	if (s->snap != SNAP_WANTED) return;
	/* IMP_FrameSource_SetChnAttr() may have changed what SnapFrame() compares with */
	if (wh > s->snap_pixels) return;
	if (!has_memory(c)) ;			/* only the time and the numbers */
	else if (c->attr.a.pixFmt == PIX_FMT_NV12) {
		if (s->snap_fmt == PIX_FMT_YUYV422) nv12_copyto_yuyv422(ptr(f->vaddr), dst, f->width, f->height);
		else if (s->snap_fmt == PIX_FMT_NV12) {
			memcpy(dst, ptr(f->vaddr), wh);
			memcpy(dst + wh, ptr(chroma(f)), wh / 2);
		}
	} else if (SNAP_CHECKS_FORMAT && c->attr.a.pixFmt == FMT_32BIT) memcpy(dst, ptr(f->vaddr), wh * 4);
	if (s->snap_info) memcpy(s->snap_info, f, sizeof(fs_info));
	s->snap = SNAP_DONE;
	pthread_cond_broadcast(&s->snapped);
}

/* repeat the last lines up to a whole macroblock for the encoder */
static void fill_lines(struct vbm_frame *f)
{
	int w = f->width, missing = ALIGN16(f->height) - f->height;
	uint8_t *y = ptr(f->vaddr + w * f->height), *uv = ptr(chroma(f) + w * (f->height / 2));

	for (int i = 0; i < missing; i++) memcpy(y + i * w, y - w, w);
	for (int i = 0; i < missing / 2; i++) memcpy(uv + i * w, uv - w, w);
}

/* shift the lines of a plane by dx bytes, dy lines; what comes in gets the value fill */
static void move_plane(uint8_t *p, int w, int h, int dx, int dy, int fill)
{
	int ax = abs(dx), ay = abs(dy), n = w * (h - ay);

	if (dy > 0) {
		memmove(p + w * ay, p, n);
		memset(p, fill, w * ay);
		p += w * ay;
	} else if (dy < 0) {
		memmove(p, p + w * ay, n);
		memset(p + n, fill, w * ay);
	}
	if (dx) for (int y = 0; y < h - ay; y++, p += w) {
		if (dx > 0) { memmove(p + ax, p, w - ax); memset(p, fill, ax); }
		else { memmove(p, p + ax, w - ax); memset(p + w - ax, fill, ax); }
	}
}

static void move_picture(struct vbm_frame *f, int dx, int dy)
{
	int w = f->width, h = f->height;

	if (!dx && !dy) return;
	IMP_LOG(2, TAG, "%s: offx=%d offy=%d\n", __func__, dx, dy);
	if (dx < -w || dx > w || dy < -h || dy > h) return;	/* would write outside */
	move_plane(ptr(f->vaddr), w, h, dx, dy, 0);
	move_plane(ptr(f->vaddr + w * h), w, h / 2, dx, dy / 2, 0x80);
}

/* The library's caller brings the function; it writes into the frame before this one, which goes out
 * in its place.  Returns NULL when there is none yet. */
static struct vbm_frame *undistort(struct fs_state *s, struct vbm_frame *f)
{
	struct vbm_frame *prev;
	struct undistort *u;

	pthread_mutex_lock(&s->lock);
	prev = s->undistort_prev;
	if ((u = s->undistort)) {
		if (prev) u->run(f->vaddr, f->width, prev->vaddr, u->map[1], u->map[2], u->map[0], f->width, f->height, s->undistort_arg);
		s->undistort_prev = f;
		f = prev;
	} else if (prev) {	/* switched off; a frame goes back with its last reference */
		VBMLockFrame(prev);
		VBMUnLockFrame(prev);
		s->undistort_prev = NULL;
	}
	pthread_mutex_unlock(&s->lock);
	return f;
}

#if HAVE_T31_API
static void rotate(struct fs_state *s, struct vbm_frame *f)
{
	uint32_t size = f->width * f->height * 3 / 2, need;
	int dir, w, h;

	pthread_mutex_lock(&s->lock);
	dir = s->rotate; w = s->rot_width; h = s->rot_height;
	pthread_mutex_unlock(&s->lock);
	f->rotated = 0;
	if ((dir != 1 && dir != 2) || !is_nv12(f)) return;
	if (w <= 0 || h <= 0 || w > 0x4000 || h > 0x4000) return;
	need = w * h * 3 / 2;
	if (need > f->size) return;		/* would read and write outside */
	if (need < size) need = size;
	pthread_mutex_lock(&kernel_lock);
	if (s->rot_size < need) {
		if (s->rot_buf) video_vbm_free(s->rot_buf);
		s->rot_buf = video_vbm_malloc(need, 0x100);
		s->rot_size = s->rot_buf ? need : 0;
	}
	if (s->rot_buf) {
		s->buf_size = f->size;
		f->size = size;
		f->rotated = 1;
		/* each time: the kernels keep one size for all channels */
		nv12_rotate_init(w, h);
		(dir == 1 ? nv12_left_rotate_90 : nv12_right_rotate_90)(size, ptr(f->vaddr), ptr(s->rot_buf));
		memcpy(ptr(f->vaddr), ptr(s->rot_buf), size);
	}
	pthread_mutex_unlock(&kernel_lock);
}
#endif

/* Give the frame to the modules bound to this channel; if there is none, back to where it is from. */
int fs_hand_out(struct fs_chn *c, struct fs_state *s, struct group *g, struct vbm_frame *f)
{
	struct module *m = g->module;
	int users = 0;

	/* One reference for each module notify_observers() is going to give the frame to.  The original
	 * sets as many outputs as there are modules: past the end of the table with more than three. */
	for (int i = 0; i < m->nr_observers && i < NR_OBSERVERS; i++)
		if (m->observer[i].frame) users++;
	for (int i = 0; i < (users ? users : 1); i++) VBMLockFrame(f);
#ifdef T4X
	/* one push for each of them, as in the original; a frame without memory is for the encoder only */
	for (int i = 0; has_memory(c) && i < (users ? users : 1); i++) share_frame(c, s, f);
#endif
	if (users) {
		for (int i = 0; i < NR_OUTPUTS; i++) g->output[i] = f;
		return 0;
	}
	VBMUnLockFrame(f);
	return -1;
}

/* The group's thread: one frame is there.  Negative: nothing to pass on. */
static int update(struct group *g, struct vbm_frame *unused)
{
	struct fs_chn *c = &fs->chn[g->id];
	struct fs_state *s = &fs_state[g->id];
	struct module *m = g->module;
	struct vbm_frame *f;
	int r, dx, dy;

	IMP_LOG(2, TAG, "[%s][%s] update\n", g->device->name, m->name);
	for (int i = 0; i < NR_OUTPUTS; i++) g->output[i] = NULL;
	if ((r = next_frame(g->id, &f)) <= 0) return r;
#ifdef T4X
	if (s->i2d_pool && i2d_run(c, s, &f) < 0) return -1;
#endif

	pthread_mutex_lock(&s->lock);
	snap(c, s, f);
	depth_add(c, s, f);
	dx = s->offx; dy = s->offy;
	pthread_mutex_unlock(&s->lock);

	if (is_nv12(f)) {
		if (has_memory(c)) {
#ifdef CHIP_T41
			if (!c->align.enable)
#endif
				fill_lines(f);
#ifndef T4X
			feed_channels(g->id, f);
#endif
			move_picture(f, dx, dy);
		}
		FPS(own(f))[0] = fs->fps[0];	/* frames per second, for the encoder */
		FPS(own(f))[1] = fs->fps[1];
#if HAVE_NCU
		if (fs->wait > 0) {
			fs->wait--;
			own(f)->ncu_valid = 0;
		}
#endif
		if (has_memory(c) && !(f = undistort(s, f))) return 0;
	}
#if HAVE_T31_API
	rotate(s, f);
#endif

	return fs_hand_out(c, s, g, f);
}

/* ---------------------------------------------------------------- start and end */
int FrameSourceInit(void)
{
	struct device *d;

	if (fs) return 0;
	if (!(d = alloc_device("Framesource", sizeof *fs))) {
		ERR("alloc_device() error\n");
		ERR("Failed to alloc framesource!\n");
		return FAIL(NO_MEM);
	}
	d->id = DEV_ID_FS;
	d->nr_groups = NR_CHANNELS;
	for (int i = 0; i < NR_CHANNELS; i++) {
		fs_state[i].offx = fs_state[i].offy = 0;
		fs_state[i].source = 0;
		fs_state[i].undistort = NULL;
	}
#ifdef T4X
	fs = (struct fs_dev *)d->priv;
	for (int i = 0; i < NR_CHANNELS; i++) pthread_mutex_init(&fs->chn[i].i2d_free.lock, NULL);
	fs->fps[0] = 25;
	fs->fps[1] = 1;
#elif !(defined CHIP_T23 || defined CHIP_T21)
	resize = is_has_simd128() ? c_resize_simd : c_resize_c;
#else
	resize = c_resize_c;
#endif
	fs = (struct fs_dev *)d->priv;
	fs->device = d;
	fs->state = 1;
#ifdef T4X
	int r = mpc_init();

	if (r) {
		ERR("[%s][%d]sharemem_init error\n", __func__, __LINE__);
		free_device(d);
		fs = NULL;
		return r;
	}
	g_ismainprocess = 1;
#endif
	return 0;
}

int FrameSourceExit(void)
{
	if (!fs) return 0;
	if (fs->state > 1) {
		ERR("Failed to exit, because a Framechannel hasn't be destroy!");
		return FAIL(BAD_PARAM);
	}
#ifdef T4X
	mpc_deinit();
#endif
	free_device(fs->device);
	fs = NULL;
	return 0;
}

void fs_count_state(int state, int running)
{
	pthread_mutex_lock(&pool_lock);
	fs->state += state;
#if HAVE_RATE_WAIT
	fs->running += running;
#endif
	pthread_mutex_unlock(&pool_lock);
}

/* for the ISP API */
int set_framesource_fps(int num, int den)
{
	if (!fs) return FAIL(NOT_INITED);
	fs->fps[0] = num;
	fs->fps[1] = den;
	return 0;
}

#if HAVE_RATE_WAIT
/* The noise statistics of the next frames do not fit; only T21 has them, T40 and T41 keep the mark. */
int set_framesource_changewait_cnt(void)
{
	if (!fs) {
#ifdef T4X
		ERR("[ %s:%d ] get_ispdev error !\n", __func__, __LINE__);
#endif
		return FAIL(NOT_INITED);
	}
#if HAVE_NCU
	if (!fs->fps[1]) return -1;	/* the original divides by it */
	fs->wait = fs->fps[0] / fs->fps[1] * fs->running;
#endif
	return 0;
}
#endif

#if HAVE_ATTR_CHECKS
int set_sensor_resolution(int width, int height)
{
	if (width & 15 || height & 7) {
		ERR("Invalid sensor resolution(%dx%d)\n", width, height);
		return -1;
	}
	sensor_width = width;
	sensor_height = height;
	return 0;
}

int get_sensor_resolution(int *width, int *height)
{
	*width = sensor_width;
	*height = sensor_height;
	return 0;
}

static int crop_ok(int chn, const IMPFSChnAttr *a)
{
	const IMPFSChnCrop *c = &a->crop;
	const IMPFSChnScaler *z = &a->scaler;

	if (c->left & 1 || c->top & 1)
		ERR("chnNum=%d, if crop enble, crop.left=%d must be multiples of 2 and crop.top=%d must be multiples of 2\n", chn, c->left, c->top);
	else if (c->width & 15 || c->height & 7)
		ERR("chnNum=%d, if crop enble, crop.width=%d must be multiples of 16 and crop.height=%d must be multiples of 8\n", chn, c->width, c->height);
	else if (z->enable && (c->left + c->width > z->outwidth || c->top + c->height > z->outheight))
		ERR("chnNum=%d, if crop and scaler enble, crop.left=%d+crop.width=%d>scaler.outwidth=%d or crop.top=%d+crop.height=%d>scaler.outheight=%d\n",
		    chn, c->left, c->width, z->outwidth, c->top, c->height, z->outheight);
	else if (c->width != a->picWidth || c->height != a->picHeight)
		ERR("chnNum=%d, if crop enble, (crop.width, crop.height)=(%d,%d) must equal to (picWidth, picHeight)=(%d,%d)\n",
		    chn, c->width, c->height, a->picWidth, a->picHeight);
	else return 1;
	return 0;
}

static int attr_ok(int chn, const IMPFSChnAttr *a)
{
	const IMPFSChnScaler *z = &a->scaler;
	int w = a->picWidth, h = a->picHeight, aw = a->crop.enable ? 4 : 16, ah = a->crop.enable ? 4 : 8;

	if (a->pixFmt != PIX_FMT_RAW && (w & 15 || h & 7)) {
		ERR("chnNum=%d, picWidth=%d should be align to 16 and picHeight=%d should align to 8\n", chn, w, h);
		return 0;
	}
	if (w < 16 || h < 8) { ERR("chnNum=%d, too small fs resolution(%dx%d)\n", chn, w, h); return 0; }
#ifdef CHIP_T21
	if (z->enable && z->outwidth == sensor_width && z->outheight == sensor_height) {
		ERR("chnNum=%d scaler.enable should be 0 for scaler resolution equals to sensors\n", chn);
		return 0;
	}
#endif
	if (z->enable && (z->outwidth & (aw - 1) || z->outheight & (ah - 1))) {
		ERR("chnNum=%d, scaler.outwidth=%d must be multiples of %d, scaler.outheight=%d must be multiples of %d\n", chn, z->outwidth, aw, z->outheight, ah);
		return 0;
	}
	if (a->crop.enable) return crop_ok(chn, a);
	if (z->enable && (z->outwidth != w || z->outheight != h)) {
		ERR("chnNum=%d, if scaler enable crop disable, (scaler.outwidth, scaler.outheight)=(%d,%d) must equal to (picWidth, picHeight)=(%d,%d)\n",
		    chn, z->outwidth, z->outheight, w, h);
		return 0;
	}
	if (!z->enable && (w != sensor_width || h != sensor_height))
		LOGD(TAG, "chnNum=%d,invalid picture resolution(%dx%d),but sensor resolution(%dx%d) when crop and scaler all disabled\n",
		     chn, w, h, sensor_width, sensor_height);
	return 1;
}
#endif

/* checks IMP_FrameSource_CreateChn() and IMP_FrameSource_SetChnAttr() have in common */
static int type_ok(int chn, const IMPFSChnAttr *a)
{
#if defined CHIP_T30 || defined T10_T20
	if (a->type == (chn < FIRST_EXT ? FS_PHY_CHANNEL : FS_EXT_CHANNEL)) return 1;
	ERR(chn < FIRST_EXT ? "Chn-%d cannot be set as ext channel\n" : "Chn-%d cannot be set as phy channel\n", chn);
	return 0;
#endif
	if (chn || a->type == FS_PHY_CHANNEL) return 1;
	ERR("chnNum=%d type=%d must be set to FS_PHY_CHANNEL(%d)\n", chn, a->type, FS_PHY_CHANNEL);
	return 0;
}

#if HAVE_DIRECT
static int open_ivdc(struct fs_chn *c, int chn)
{
	c->direct = 0;
	c->ivdc = -1;
#ifdef CHIP_T41
	if (chn != 0) return 0;
#else
	if (chn != 0 && chn != 3) return 0;
#endif
	if ((c->ivdc = open("/dev/misc-ivdc", O_RDONLY | O_CLOEXEC)) < 0) { ERR("open misc-ivdc failed\n"); return FAIL(NOT_READY); }
	if (ioctl(c->ivdc, IVDC_GET_DIRECT, &c->direct) < 0) {
		ERR("%s(%d): TISP_VIDIOC_GET_DIRECT failed\n", __func__, __LINE__);
		close(c->ivdc);
		c->ivdc = -1;
		return FAIL(NOT_READY);
	}
#ifdef CHIP_T23
	if (c->direct == 2) c->threshold = 300;
#endif
	return 0;
}

/* The lines between the ISP and the encoder: as many as the driver says, or a quarter of the picture. */
static int alloc_ivdc(struct fs_chn *c)
{
	int lines = 0, size = (c->attr.a.picWidth + 255) & ~255, pool;
	struct imp_alloc *m;

	if (ioctl(c->ivdc, IVDC_MEM_LINE, &lines) < 0) { ERR("[%s][%d] TISP_VIDIOC_MEM_LINE failed\n", __func__, __LINE__); return FAIL(NOT_READY); }
	size = lines ? size * lines * 3 / 2 : size * c->attr.a.picHeight * 3 / 8;
	if (!(m = calloc(1, sizeof *m))) { ERR("[%s][%d] malloc ivdc_alloc_addr failed\n", __func__, __LINE__); return FAIL(NO_MEM); }
	pool = IMP_FrameSource_GetPool(c->index);
	if ((pool < 0 ? IMP_Alloc(m, size, "ivdc") : IMP_PoolAlloc(pool, m, size, "ivdc")) < 0) {
		ERR("[%s][%d] IMP_ALLOC failed size = %d \n", __func__, __LINE__, size);
		free(m);
		return FAIL(NO_MEM);
	}
	c->ivdc_buf = m;
	if (ioctl(c->ivdc, IVDC_SET_PADDR, &m->paddr) < 0) { ERR("[%s][%d] TISP_VIDIOC_SET_PADDR failed\n", __func__, __LINE__); return FAIL(NOT_READY); }
	return 0;
}

static void free_ivdc(struct fs_chn *c)
{
	struct imp_alloc *m = c->ivdc_buf;
	int pool;

	if (!m) return;
	pool = IMP_FrameSource_GetPool(c->index);
	if (pool < 0) IMP_Free(m, m->vaddr);
	else IMP_PoolFree(pool, m, m->vaddr);
	free(m);
	c->ivdc_buf = NULL;
}
#endif

/* Makes the group, whose thread calls update.  1: done, 0: the channel was there already. */
int fs_create(int chn, struct fs_chn *c, const fs_attr *a, int (*update)(struct group *, struct vbm_frame *))
{
	struct fs_state *s = &fs_state[chn];
	struct group *g;
	char name[40];

	if (c->state != FS_NONE) return 0;
	IMP_FrameSource_SetFrameDepth(chn, 0);
#if HAVE_COPY_TYPE
	IMP_FrameSource_SetFrameDepthCopyType(chn, 0);
#endif
	snprintf(name, sizeof name, "%s-%d", fs->device->name, chn);
	if (!(g = create_group(DEV_ID_FS, chn, name, update))) return FAIL(NO_MEM);
	g->device = fs->device;
	g->nr_outputs = NR_OUTPUTS;
	fs->device->group[chn] = g;
	c->index = chn;
	c->group = g;
	c->attr = *a;
	s->max_delay = s->delay = 0;
#ifdef T4X
	s->inject = 0;
#endif
	c->state = FS_CREATED;
	fs_count_state(1, 0);
	return 1;
}

void fs_destroy(int chn, struct fs_chn *c)
{
	IMP_FrameSource_SetFrameDepth(chn, 0);
#if HAVE_COPY_TYPE
	IMP_FrameSource_SetFrameDepthCopyType(chn, 0);
#endif
#if HAVE_T31_API
	fs_state[chn].rotate = 0;
	if (fs_state[chn].rot_buf) video_vbm_free(fs_state[chn].rot_buf);
	fs_state[chn].rot_buf = fs_state[chn].rot_size = 0;
#endif
#if HAVE_DIRECT
	if (c->ivdc >= 0) close(c->ivdc);
	c->ivdc = -1;
#endif
#ifdef T4X
	pthread_mutex_lock(&fs_state[chn].lock);
	ex_give_up(&fs_state[chn]);
	pthread_mutex_unlock(&fs_state[chn].lock);
#endif
	destroy_group(c->group, DEV_ID_FS);
	fs->device->group[chn] = NULL;
	c->group = NULL;
	c->state = FS_NONE;
	fs_count_state(-1, 0);
}

int IMP_FrameSource_CreateChn(int chn, IMPFSChnAttr *attr)
{
	struct fs_chn *c;
	int r = 0;

#ifdef CHIP_T31
	if (!attr) { ERR("chnNum=%d, chnAttr is NULL\n", chn); return -1; }
	if (get_cpu_id() == CPU_T31_720P && (attr->picWidth > 1280 || attr->picHeight > 720)) {
		ERR("Error: width/height is too large!!!! frame->width = %d, frame->height = %d\n", attr->picWidth, attr->picHeight);
		return -1;
	}
	if (chn < 0 || chn >= NR_CHANNELS) { ERR("Invalid channel num%d\n", chn); return -1; }
	if (attr->picWidth & 15) { ERR("chnNum=%d, chnAttr->picWidth should be align to 16\n", chn); return -1; }
	if (!type_ok(chn, attr) || !(c = CHANNEL(chn))) return -1;
#elif defined T4X
	const IMPFSChnAttr *a = attr ? &((const fs_attr *)attr)->a : NULL;

	if (get_cpu_id() == -1) {
		ERR("\x1b[31m This version of SDK does not support this chip. Please update the SDK!!!!!!!! \x1b[37m\n");
		puts("\x1b[31m Error: This version of SDK does not support this chip. Please update the SDK!!!!!!!! \x1b[37m");
#ifdef CHIP_T40
		return -1;
#endif
	}
	if (chn < 0 || chn >= NR_CHANNELS) { ERR("Invalid channel num%d\n", chn); return FAIL(BAD_CHN); }
	if (!a) { ERR("chnNum=%d, chnAttr is NULL\n", chn); return FAIL(IS_NULL); }
	if (a->picWidth & (CREATE_ALIGN - 1)) {
		ERR("chnNum=%d, chnAttr->picWidth should be align to %d\n", chn, CREATE_ALIGN);
		return FAIL(NOT_NOW);
	}
	if (!type_ok(chn, a)) return FAIL(NOT_NOW);
	if (!(c = CHANNEL(chn))) return no_channel(chn);
#elif defined CHIP_T30 || defined T10_T20
	if (chn < 0 || chn >= NR_CHANNELS) { ERR("Invalid channel num%d\n", chn); return -1; }
	if (!attr) { ERR("chnNum=%d, chnAttr is NULL\n", chn); return -1; }
	if (attr->picWidth & 15) { ERR("chnNum=%d, chnAttr->picWidth should be align to 16\n", chn); return -1; }
	if (!type_ok(chn, attr) || !(c = CHANNEL(chn))) return -1;
#else
	if (chn < 0 || chn >= NR_CHANNELS) { ERR("Invalid channel num%d\n", chn); return -1; }
	if (!attr) { ERR("chnNum=%d, chnAttr is NULL\n", chn); return -1; }
	if (!(c = CHANNEL(chn)) || !type_ok(chn, attr)) return -1;
	if (!attr_ok(chn, attr)) { ERR("%s:chnNum=%d, check_framesource_chn_attr failed\n", __func__, chn); return -1; }
#endif

	pthread_mutex_lock(&fs_api_lock[chn]);
#if HAVE_DIRECT
	if (c->state == FS_NONE && (r = open_ivdc(c, chn)) < 0) goto out;
#endif
	r = fs_create(chn, c, (const fs_attr *)attr, update);
#if HAVE_DIRECT
	if (r < 0 && c->ivdc >= 0) {
		close(c->ivdc);
		c->ivdc = -1;
	}
out:
#endif
#if HAVE_T31_API
	if (c->attr.a.type == FS_EXT_CHANNEL) fs_state[chn].source = 0;
#endif
	pthread_mutex_unlock(&fs_api_lock[chn]);
	CALLED("chn%d\n", __func__, __LINE__, chn);
	return r < 0 ? r : 0;
}

int IMP_FrameSource_DestroyChn(int chn)
{
	struct fs_chn *c;
	int r = 0;

	if (chn < 0 || chn >= NR_CHANNELS) { ERR("Invalid channel num%d\n", chn); return FAIL(BAD_CHN); }
	if (!(c = CHANNEL(chn))) return no_channel(chn);
	pthread_mutex_lock(&fs_api_lock[chn]);
	if (c->state == FS_ENABLED) {
		ERR("channel num%d is busy, please disable it firstly\n", chn);
		r = FAIL(BAD_PARAM);
	} else if (c->state == FS_CREATED) fs_destroy(chn, c);
	pthread_mutex_unlock(&fs_api_lock[chn]);
	CALLED("chn%d\n", __func__, __LINE__, chn);
	return r;
}

static int open_device(int chn)
{
	char path[32];
	int fd;

#ifdef T10_T20
	sprintf(path, "/dev/video%d", chn + 1);		/* 0 is the ISP's */
#else
	sprintf(path, "/dev/framechan%d", chn);
#endif
	for (int i = 0; (fd = open(path, O_RDWR | O_CLOEXEC, 0)) < 0; i++) {
		if (i == 256) {
			ERR("Failed to open channel num%d:%s\n", chn, strerror(errno));
			return -1;
		}
		usleep(10000);
	}
	return fd;
}

#ifdef T4X
static int raw_channel(const struct fs_chn *c)
{
#ifdef CHIP_T40
	return c->index % 3 == 0;	/* the first of each sensor */
#else
	return 1;
#endif
}
#endif

#ifdef T4X
#define S_FMT_NAME "TISP_VIDIOC_S_FMT"
#define STREAM_NAME "TISP_VIDIOC_FRAME_STREAM"
#else
#define S_FMT_NAME "VIDIOC_S_FMT"
#define STREAM_NAME "VIDIOC_STREAM"
#endif

#ifdef T10_T20
/* The part of the sensor's picture; without crop zeros, which switch it off. */
static int set_crop(struct fs_chn *c, const IMPFSChnCrop *crop)
{
	struct fs_crop s = { FS_CAPTURE };
	struct fs_cropcap cap = { FS_CAPTURE };

	if (crop->enable) {
		if (ioctl(c->fd, FS_CROPCAP, &cap) < 0) { ERR("%s():[chn%d] Failed to cropcap!\n", "do_reset_channel_attr", c->index); return -1; }
		s.c = (struct fs_rect){ crop->left, crop->top, crop->width, crop->height };
		if (s.c.left < cap.bounds.left || s.c.top < cap.bounds.top || s.c.left + s.c.width > cap.bounds.left + cap.bounds.width ||
		    s.c.top + s.c.height > cap.bounds.top + cap.bounds.height) {
			ERR("%s():[chn%d] the parameters of IMPFSChnCrop is invalid!\n", "do_reset_channel_attr", c->index);
			return -1;
		}
	}
	if (ioctl(c->fd, FS_S_CROP, &s) < 0) { ERR("%s():[chn%d] Failed to set crop!\n", "do_reset_channel_attr", c->index); return -1; }
	return 0;
}

static int set_scaler(struct fs_chn *c, const IMPFSChnScaler *a)
{
	struct fs_scaler s = { 0 };
	uint16_t limits[4] = { 0 };

	if (ioctl(c->fd, FS_SCALERCAP, limits)) return 0;	/* this channel has none */
	if (a->enable) s = (struct fs_scaler){ a->outwidth, a->outheight };
	if (ioctl(c->fd, FS_S_SCALER, &s)) {
		fprintf(stderr, "[chn%d]: VIDIOC_SET_SCALER error\n", c->index);
		return -1;
	}
	printf("[chn%d] scaler->outwidth = %d scaler->outheight = %d, sscaler.outwidth = %d sscaler.outheight = %d\n",
	       c->index, a->outwidth, a->outheight, s.out_width, s.out_height);
	return 0;
}

static int set_format(struct fs_chn *c, struct fs_format *f)
{
	const IMPFSChnAttr *a = &c->attr.a;
	struct fs_format n = *f, raw = { FS_CAPTURE };

	n.width = a->picWidth;
	n.height = a->picHeight;
	n.fourcc = fourcc(a->pixFmt);
	if (a->pixFmt == PIX_FMT_RAW) {
		if (c->index) { ERR("RAW is only channel == 0 !\n"); return -1; }
		if (ioctl(c->fd, FS_G_FMT, &raw)) { puts("***** Failed to get format of fr! *****"); return -1; }
		n.width = raw.width;
		n.height = raw.height;
		n.fourcc = raw.fourcc;
		c->frame_size = raw.sizeimage;
	} else if (a->pixFmt == PIX_FMT_HSV || a->pixFmt == FMT_32BIT) {
		ERR("FS_PHY_CHANNEL do not support HSV == 0 !\n");
		return -1;
	} else {
		c->frame_size = picture_size(a->pixFmt, a->picWidth * a->picHeight);
		if (set_crop(c, &a->crop) < 0 || set_scaler(c, &a->scaler) < 0) return -1;
	}
	n.type = FS_CAPTURE;
	n.field = 0;
	if (ioctl(c->fd, FS_TRY_FMT, &n)) { ERR("[chn%d] VIDIOC_TRY_FMT error\n", c->index); return -1; }
	if (ioctl(c->fd, FS_S_FMT, &n)) { ERR("[chn%d]: VIDIOC_S_FMT error\n", c->index); return -1; }
	LOGI(TAG, "[chn%d]: width = %d height = %d\n", c->index, n.width, n.height);
	*f = n;
	return 0;
}
#else
/* what the driver is asked for */
static int fill_format(struct fs_chn *c, const fs_attr *a, struct fs_format *f)
{
	const IMPFSChnCrop *crop = &a->a.crop;
	uint32_t pixels = a->a.picWidth * a->a.picHeight;

	memset(f, 0, sizeof *f);
	f->type = FS_CAPTURE;
#ifdef T4X
	if (a->a.pixFmt == PIX_FMT_HSV || a->a.pixFmt == FMT_32BIT) {
		ERR("FS_PHY_CHANNEL do not support HSV == 0 !\n");
		return -1;
	}
	if (!raw_channel(c) && is_raw(a->a.pixFmt)) { ERR("RAW is only channel == 0 !\n"); return -1; }
	f->fourcc = fourcc(a->a.pixFmt);
	if (ioctl(c->fd, FS_G_FMT, f)) { puts("***** Failed to get format of fr! *****"); return -1; }
	if (is_raw(a->a.pixFmt) || f->sizeimage) {	/* the sensor's picture as it is: the driver knows its size */
		if (!raw_channel(c)) { ERR("RAW is only channel == 0 !\n"); return -1; }
		c->frame_size = f->sizeimage;
	} else
#else
	if (a->a.pixFmt == PIX_FMT_RAW) {
		if (c->index) { ERR("RAW is only channel == 0 !\n"); return -1; }
		if (ioctl(c->fd, FS_G_FMT, f)) { puts("***** Failed to get format of fr! *****"); return -1; }
		c->frame_size = f->sizeimage;
	} else if (a->a.pixFmt == PIX_FMT_HSV || a->a.pixFmt == FMT_32BIT) {
		ERR("FS_PHY_CHANNEL do not support HSV == 0 !\n");
		return -1;
	} else
#endif
	{
#if defined CHIP_T31 || defined T4X
		/* T31 1.1.6, T40, T41 have a crop after the scaler; left and top stand as in IMPFSChnCrop */
		const IMPFSChnCrop *fcrop = (const IMPFSChnCrop *)&a->fcrop;

		f->fcrop_enable = fcrop->enable != 0;
		f->fcrop = (struct fs_rect){ fcrop->top, fcrop->left, fcrop->width, fcrop->height };
#endif
#ifdef CHIP_T41
		f->mirr_enable = a->mirr_enable != 0;
#endif
		c->frame_size = picture_size(a->a.pixFmt, pixels);
		f->width = a->a.picWidth;
		f->height = a->a.picHeight;
#ifndef T4X
		f->fourcc = fourcc(a->a.pixFmt);
#endif
		f->crop_enable = crop->enable != 0;
		f->crop = (struct fs_rect){ crop->top, crop->left, crop->width, crop->height };
		f->scaler_enable = a->a.scaler.enable != 0;
		f->out_width = a->a.scaler.outwidth;
		f->out_height = a->a.scaler.outheight;
	}
	f->colorspace = FS_SRGB;
	f->rate_bits = 0;
	f->rate_mask = 1;
	return 0;
}

static int set_format(struct fs_chn *c, struct fs_format *f)
{
	const fs_attr *a = &c->attr;
	const IMPFSChnCrop *crop = &a->a.crop;

	if (fill_format(c, a, f) < 0) return -1;
	if (ioctl(c->fd, FS_S_FMT, f)) {
		ERR("[chn%d]: " S_FMT_NAME " error\n", c->index);
#ifdef T4X
		ERR("[chn%d]: chn_attr.picWidth=%d, chn_attr.picHeight=%d, chn_attr.pixFmt=%d\n", c->index, f->width, f->height,
		    f->sizeimage ? (int)f->fourcc : a->a.pixFmt);
#else
		ERR("[chn%d]: chn_attr.picWidth=%d, chn_attr.picHeight=%d, chn_attr.pixFmt=%d\n", c->index, a->a.picWidth, a->a.picHeight, a->a.pixFmt);
#endif
		ERR("[chn%d]: chn_attr.crop.enable=%d, chn_attr.crop.top=%d, chn_attr.crop.left=%d, chn_attr.crop.width=%d, chn_attr.crop.height=%d\n",
		    c->index, crop->enable, crop->top, crop->left, crop->width, crop->height);
#if defined CHIP_T31 || defined T4X
		ERR("[chn%d]: chn_attr.fcrop.enable=%d, chn_attr.fcrop.top=%d, chn_attr.fcrop.left=%d, chn_attr.fcrop.width=%d, chn_attr.fcrop.height=%d\n",
		    c->index, f->fcrop_enable, f->fcrop.top, f->fcrop.left, f->fcrop.width, f->fcrop.height);
#endif
		ERR("[chn%d]: chn_attr.scaler.enable=%d, chn_attr.scaler.outwidth=%d, chn_attr.scaler.outheight=%d\n",
		    c->index, a->a.scaler.enable, a->a.scaler.outwidth, a->a.scaler.outheight);
		return -1;
	}
	LOGI(TAG, "[chn%d]: width = %d height = %d\n", c->index, f->width, f->height);
	return 0;
}
#endif

static struct vbm_format pool_format(struct fs_chn *c)
{
	struct vbm_format v = { 0 };

	memcpy(&v, &c->fmt, FS_FORMAT_HEAD);
	if (c->attr.a.pixFmt == PIX_FMT_RAW && c->attr.a.type == FS_PHY_CHANNEL) {
		c->attr.a.picWidth = v.width;
		c->attr.a.picHeight = v.height;
	}
	v.width = c->attr.a.picWidth;
	v.height = c->attr.a.picHeight;
	v.nr = c->attr.a.nrVBs + fs_state[c->index].max_delay;
	return v;
}

static int create_pool(struct fs_chn *c, struct vbm_ops *ops, uint32_t size)
{
	struct vbm_format v = pool_format(c);
	int r;

#ifdef CHIP_T31
	if (size) v.sizeimage = size;
#else
	if (size) v.sizeimage = 0;		/* an extension channel: VBMCreatePool() knows */
#endif
	pthread_mutex_lock(&pool_lock);
	r = VBMCreatePool(c->index, &v, ops, fs);
	pthread_mutex_unlock(&pool_lock);
	if (r < 0) ERR("IMP_FrameSource_EnableChn(): Failed to VBMCreatePool!\n");
	return r < 0 ? FAIL(NO_MEM) : 0;
}

void fs_close_pool(int chn)
{
	pthread_mutex_lock(&pool_lock);
	VBMDestroyPool(chn);
	pthread_mutex_unlock(&pool_lock);
}

static int stream_on(struct fs_chn *c)
{
	if (ioctl(c->fd, FS_STREAMON, &(int){ 1 }) != -1) return 0;
	ERR("[chn%d] " STREAM_NAME "ON failed\n", c->index);
	return -1;
}

#ifdef T4X
/* the 2D unit and its pool */
static int start_i2d(struct fs_chn *c, struct fs_state *s)
{
	struct vbm_format v = pool_format(c);
	int r;

	pthread_mutex_lock(&pool_lock);
	r = i2d_create(c, s, &v);
	pthread_mutex_unlock(&pool_lock);
	if (r < 0) {
		ERR("IMP_FrameSource_EnableChn(): Failed to VBMCreatePool!\n");
		return FAIL(NO_MEM);
	}
	pthread_mutex_lock(&s->lock);
	s->i2d_pool = 1;
	pthread_mutex_unlock(&s->lock);
	return 0;
}

static void stop_i2d(struct fs_chn *c, struct fs_state *s)
{
	if (!s->i2d_pool) return;
	pthread_mutex_lock(&s->lock);
	s->i2d_pool = 0;
	pthread_mutex_unlock(&s->lock);
	pthread_mutex_lock(&pool_lock);
	i2d_destroy(c, s);
	pthread_mutex_unlock(&pool_lock);
}
#endif

static int start_physical(struct fs_chn *c, struct fs_state *s)
{
	struct vbm_ops ops = { get_frame, release_frame };
	int nr = c->attr.a.nrVBs + s->max_delay, chn = c->index, r;
	struct fs_reqbufs req = { nr, FS_CAPTURE, FS_USERPTR };

	if (set_format(c, &c->fmt) < 0) {
		ERR("IMP_FrameSource_EnableChn(): chn %d reset channel attr error\n", chn);
		return FAIL(START_FAILED);
	}
#ifndef T10_T20
	c->fmt_set = c->fmt;
#endif
	s->buf_size = 0;
	if ((r = create_pool(c, &ops, 0)) < 0) return r;
#ifdef T4X
	if (s->i2d_fd >= 0 && (r = start_i2d(c, s)) < 0) {
		fs_close_pool(chn);
		return r;
	}
#endif
#ifdef CHIP_T41
	if (c->align.enable && ioctl(c->fd, FS_YUV_ALIGN, &c->align.width) == -1) {
		ERR("%s: TISP_VIDIOC_SET_YUVALIGN failed, chan = %d\n", "IMP_FrameSource_EnableChn", chn);
		r = FAIL(NOT_READY);
		goto err_pool;
	}
#endif
	r = FAIL(START_FAILED);
	if (ioctl(c->fd, FS_REQBUFS, &req) == -1) {
		ERR("[chn%d] does not support user memory\n", chn);
		goto err_pool;
	}
	/* frames in the delay are not the driver's */
	if (s->max_delay && ioctl(c->fd, FS_SET_BANKS, &(int){ c->attr.a.nrVBs }) == -1) {
		ERR("[chn%d] does not support set banks\n", chn);
		goto err;
	}
	if ((int)req.count < nr) {
		ERR("Insufficient buffer memory on chn%d\n", chn);
		goto err;
	}
	if (VBMFillPool(chn) < 0) {
		ERR("IMP_FrameSource_EnableChn(): Failed to VBMFillPool!\n");
		goto err;
	}
	if (STREAM_BEFORE_THREAD && stream_on(c) < 0) goto err_flush;
	int e = pthread_create(&c->thread, NULL, tick_thread, c);
	if (e) {
#if defined CHIP_T30 || defined T10_T20
		ERR("thread create error\n");
#else
		ERR("thread create error,ret=%d:%s\n", e, strerror(e));
#endif
		if (STREAM_BEFORE_THREAD) ioctl(c->fd, FS_STREAMOFF, &(int){ 1 });
		goto err_flush;
	}
	if (!STREAM_BEFORE_THREAD && stream_on(c) < 0) {
		pthread_cancel(c->thread);
		pthread_join(c->thread, NULL);
		goto err_flush;
	}
	return 0;
err_flush:
	VBMFlushFrame(chn);
err:
	req = (struct fs_reqbufs){ 0, req.type, req.memory };
	ioctl(c->fd, FS_REQBUFS, &req);
err_pool:
#ifdef T4X
	stop_i2d(c, s);
#endif
	fs_close_pool(chn);
	return r;
}

/* the pool of a channel that is not the ISP's */
int fs_open_pool(struct fs_chn *c)
{
	struct vbm_ops ops = { ext_get_frame, ext_release_frame };
	struct fs_format *f = &c->fmt;
	int w = c->attr.a.picWidth, h = c->attr.a.picHeight, fmt = c->attr.a.pixFmt;
	uint32_t size;

	memset(f, 0, sizeof *f);
	f->type = FS_CAPTURE;
	f->width = w;
	f->height = h;
	if (fmt == PIX_FMT_RAW || fmt == PIX_FMT_HSV || fmt == FMT_32BIT) {
		f->fourcc = fmt;
		c->frame_size = w * h * (fmt == PIX_FMT_RAW ? 2 : 4);
	} else {
		f->fourcc = fourcc(fmt);
		c->frame_size = picture_size(fmt, w * h);
	}
#ifndef T10_T20
	c->fmt_set = c->fmt;
#endif
	/* The conversions write whole macroblock lines, into every format at least an NV12 picture;
	 * the original's pool ends before that. */
	size = w * ALIGN16(h) * 3 / 2;
	if (picture_size(fmt, w * ALIGN16(h)) > size) size = picture_size(fmt, w * ALIGN16(h));
	return create_pool(c, &ops, size);
}

static int start_extension(struct fs_chn *c, struct fs_state *s)
{
	int nr = c->attr.a.nrVBs, r;
	struct ext *e;

	if (nr <= 0) return FAIL(NO_MEM);
	if ((r = fs_open_pool(c)) < 0) return r;
	e = ext_alloc(nr);
#ifndef T4X
	int w = c->attr.a.picWidth, h = c->attr.a.picHeight;
	uint32_t n = 4 * (w + ALIGN16(h)) * sizeof *e->tmp;

	if (n < 0xd4e0) n = 0xd4e0;		/* of the original on T31 */
	if (e && (!(e->tmp = malloc(n)) || !(e->steps = malloc((w + 3 * h) * sizeof *e->steps)))) {
		free(e->tmp);
		free(e);
		e = NULL;
	}
#endif
	if (!e) {
		ERR("IMP_FrameSource_EnableChn(): malloc ext_buffer failed\n");
		fs_close_pool(c->index);
		return FAIL(START_FAILED);
	}
	ext_set(s, e);
	return 0;
}

int IMP_FrameSource_EnableChn(int chn)
{
	struct fs_chn *c = CHANNEL_N(chn);
	struct fs_state *s = &fs_state[chn];
	int r;

	CALLED("chn%d\n", __func__, __LINE__, chn);
	if (!c) return no_channel(chn);
	pthread_mutex_lock(&fs_api_lock[chn]);
	if (c->state == FS_ENABLED) {
		LOGW(TAG, "%s(%d):chn=%d, channel->state is run\n", __func__, __LINE__, chn);
#ifdef CHIP_T41
		r = FAIL(NOT_NOW);
#else
		r = 0;
#endif
		goto out;
	}
	if (c->state != FS_CREATED) {		/* the original starts a thread without a group */
		ERR("%s(): Please use IMP_FrameSource_CreateChn first\n", __func__);
		r = FAIL(NOT_NOW);
		goto out;
	}
#if HAVE_INJECT
	if (s->inject) {
		ERR("%s(): chan%d gets its pictures from the application\n", __func__, chn);
		r = FAIL(NOT_NOW);
		goto out;
	}
#endif
	if (!type_ok(chn, &c->attr.a)) { r = FAIL(NO_PERM); goto out; }
	s->physical = c->attr.a.type == FS_PHY_CHANNEL;
#ifdef T4X
	s->i2d_fd = -1;
#endif
#if HAVE_DIRECT
	if (chn == 0 && c->direct && (r = alloc_ivdc(c)) < 0) { free_ivdc(c); goto out; }
#endif
	if (s->physical && (c->fd = open_device(chn)) < 0) {
		c->fd = 0;
#if HAVE_DIRECT
		free_ivdc(c);
#endif
		r = FAIL(NO_DEVICE);
		goto out;
	}
#ifdef T4X
	s->i2d = c->attr.i2d;
	/* without its unit the original gives no picture; one that has no memory cannot be turned */
	if (s->physical && s->i2d.i2d_enable == 1 && has_memory(c) && i2d_open(s) < 0) { r = FAIL(NO_DEVICE); goto err; }
#endif
	if (s->max_delay) {
		struct vbm_frame **ring = calloc(s->max_delay + 1, sizeof *ring);

		if (!ring) { ERR("Failed to fifo_alloc chn:%d\n", chn); r = FAIL(NO_MEM); goto err; }
		pthread_mutex_lock(&s->lock);
		s->ring = ring;
		s->head = s->count = 0;
		pthread_mutex_unlock(&s->lock);
	}
	if ((r = s->physical ? start_physical(c, s) : start_extension(c, s)) < 0) goto err;
	c->state = FS_ENABLED;
	fs_count_state(2, s->physical);
	goto out;
err:
	pthread_mutex_lock(&s->lock);
	free(s->ring);
	s->ring = NULL;
	pthread_mutex_unlock(&s->lock);
	if (s->physical) close(c->fd);
	c->fd = 0;
#ifdef T4X
	if (s->i2d_fd >= 0) close(s->i2d_fd);
	s->i2d_fd = -1;
#endif
#if HAVE_DIRECT
	free_ivdc(c);
#endif
out:
	pthread_mutex_unlock(&fs_api_lock[chn]);
	return r;
}

/* Give back the frames we hold ourselves, else VBMFlushFrame() waits ten seconds for each. */
static void drop_frames(struct fs_state *s)
{
	pthread_mutex_lock(&s->lock);
	while (s->ring && s->count) {
		struct vbm_frame *f = ring_get(s);

		if (s->fifo_type == FIFO_DATA_PRIORITY) VBMUnLockFrame(f);
	}
	free(s->ring);
	s->ring = NULL;
	pthread_cond_broadcast(&s->timed);
	depth_drop_frames(s->depth);
#ifdef T4X
	ex_give_up(s);
#endif
	s->undistort_prev = NULL;
	pthread_mutex_unlock(&s->lock);
}

/* Wait until the frames that are on their way are through, and nobody uses one any more. */
void fs_flush(struct fs_chn *c, const char *func, int line)
{
	struct fs_state *s = &fs_state[c->index];
	int i;

	for (i = 0; i < 11 && flush_module_tree_sync(c->group->module) < 0; i++) ;
	if (i == 11) ERR("flush_group_tree err:%s(%d),chnNum=%d, channel->attr.type=%d\n", func, line, c->index, c->attr.a.type);
	drop_frames(s);
	VBMFlushFrame(c->index);
#ifdef T4X
	if (s->i2d_pool) i2d_flush(c, s);
#endif
	pthread_mutex_lock(&s->lock);
	depth_forget_frames(s->depth);
	pthread_mutex_unlock(&s->lock);
}

int IMP_FrameSource_DisableChn(int chn)
{
	struct fs_chn *c = CHANNEL_N(chn);
	struct fs_state *s = &fs_state[chn];
	int r = 0;

	CALLED("chn:%d\n", __func__, __LINE__, chn);
	if (!c) return no_channel(chn);
	pthread_mutex_lock(&fs_api_lock[chn]);
#if HAVE_INJECT
	if (c->state != FS_ENABLED || s->inject) {
#else
	if (c->state != FS_ENABLED) {
#endif
		ERR("%s(): chan%d isn't running\n", __func__, chn);
		pthread_mutex_unlock(&fs_api_lock[chn]);
		return FAIL(NOT_NOW);
	}
	/* no new frames, wait until the old ones are through */
	if (s->physical) {
		pthread_cancel(c->thread);
		pthread_join(c->thread, NULL);
		c->state = FS_CREATED;
	} else {
		pthread_mutex_lock(&s->feed);
		c->state = FS_CREATED;
		pthread_mutex_unlock(&s->feed);
	}
	fs_flush(c, __func__, __LINE__);

	/* An error does not end this: the original leaves the file and the pool behind. */
	if (s->physical) {
		struct fs_reqbufs req = { 0, FS_CAPTURE, FS_USERPTR };

		if (ioctl(c->fd, FS_STREAMOFF, &(int){ 1 }) == -1) {
			ERR("[chn%d] " STREAM_NAME "OFF failed\n", chn);
			r = FAIL(NOT_READY);
		} else if (ioctl(c->fd, FS_REQBUFS, &req) == -1) {
			ERR("[chn%d] clean buffer error\n", chn);
			r = FAIL(NOT_READY);
		}
		close(c->fd);			/* stops the ISP in any case, so before the pool */
		c->fd = 0;
	}
#ifdef CHIP_T41
	c->align.enable = 0;			/* counts for one IMP_FrameSource_EnableChn() */
#endif
	fs_close_pool(chn);
	ext_set(s, NULL);
#ifdef T4X
	if (s->i2d_fd >= 0) close(s->i2d_fd);
	s->i2d_fd = -1;
	stop_i2d(c, s);
#endif
#if HAVE_DIRECT
	free_ivdc(c);
#endif
	fs_count_state(-2, -s->physical);
	pthread_mutex_unlock(&fs_api_lock[chn]);
	return r;
}

/* ---------------------------------------------------------------- settings */
#if defined CHIP_T31 || defined CHIP_T30 || defined T10_T20
int IMP_FrameSource_SetChnAttr(int chn, const IMPFSChnAttr *attr)
{
	struct fs_chn *c;

	if (!attr) { ERR("%s(): chnAttr is NULL\n", __func__); return -1; }
	if (!(c = CHANNEL(chn))) return -1;
	if (attr->pixFmt != PIX_FMT_RAW && attr->picWidth & 15) {
		ERR("chnNum=%d, chnAttr->picWidth=%d, should be align to 16\n", chn, attr->picWidth);
		return -1;
	}
	if (!type_ok(chn, attr)) return -1;
	pthread_mutex_lock(&fs_state[chn].lock);
	memcpy(&c->attr, attr, sizeof c->attr);
	pthread_mutex_unlock(&fs_state[chn].lock);
	return 0;
}
#elif defined T4X
int IMP_FrameSource_SetChnAttr(int chn, const IMPFSChnAttr *attr)
{
	const fs_attr *new = (const fs_attr *)attr;
	struct fs_state *s = &fs_state[chn];
	struct fs_chn *c;

	if (!attr) { ERR("%s(): chnAttr is NULL\n", __func__); return FAIL(IS_NULL); }
	if (chn < 0 || chn >= NR_CHANNELS) { ERR("%s(): Invalid chnNum %d\n", __func__, chn); return FAIL(BAD_CHN); }
	if (new->a.pixFmt != PIX_FMT_RAW && new->a.picWidth & 7) {
		ERR("chnNum=%d, chnAttr->picWidth=%d, should be align to 8\n", chn, new->a.picWidth);
		return FAIL(NOT_NOW);
	}
	if (!type_ok(chn, &new->a)) return FAIL(NOT_NOW);
	if (!(c = CHANNEL_N(chn))) return no_channel(chn);
	pthread_mutex_lock(&s->lock);
	c->attr = *new;
	i2d_change(s, &new->i2d);
	pthread_mutex_unlock(&s->lock);
	CALLED("chn%d\n", __func__, __LINE__, chn);
	return 0;
}

/* turn or mirror the pictures; while the channel is enabled only what does not change their size */
int IMP_FrameSource_SetI2dAttr(int chn, IMPFSI2DAttr *a)
{
	struct fs_state *s = &fs_state[chn];
	struct fs_chn *c;

	if (!a) { ERR("%s(): pI2dAttr is NULL\n", __func__); return FAIL(IS_NULL); }
	if (!(c = CHANNEL_N(chn))) return no_channel(chn);
	if (a->flip_enable & a->mirr_enable || (a->flip_enable | a->mirr_enable) & a->rotate_enable) {
		ERR("%s():one times only  support flip_enable or rotate_enable or mirr_enable ,now chn%d flip_enable:%d rotate_enable:%d mirr_enable:%d\n",
		    __func__, chn, a->flip_enable, a->rotate_enable, a->mirr_enable);
		return FAIL(NOT_NOW);
	}
	pthread_mutex_lock(&s->lock);
	c->attr.i2d = *a;
	i2d_change(s, a);
	pthread_mutex_unlock(&s->lock);
	return 0;
}

int IMP_FrameSource_GetI2dAttr(int chn, IMPFSI2DAttr *a)
{
	struct fs_chn *c;

	if (!a) { ERR("%s(): pI2dAttr is NULL\n", __func__); return FAIL(IS_NULL); }
	if (!(c = CHANNEL_N(chn))) return no_channel(chn);
	pthread_mutex_lock(&fs_state[chn].lock);
	*a = c->attr.i2d;
	pthread_mutex_unlock(&fs_state[chn].lock);
	return 0;
}

#ifdef CHIP_T41
/* before IMP_FrameSource_EnableChn() */
int IMP_FrameSource_SetYuvAlign(int chn, IMPFrameAlign *a)
{
	if (chn < 0 || chn >= NR_CHANNELS) { ERR("%s(): Invalid chnNum %d\n", __func__, chn); return FAIL(BAD_CHN); }
	if (!fs || !a) {
		ERR("%s():[chn%d] FrameSource or param is invalid,maybe system was not inited yet.\n", __func__, chn);
		return FAIL(NOT_INITED);
	}
	fs->chn[chn].align = *a;
	LOGI(TAG, "[%s][%d]chn%d,en:%d,align(%d,%d)\n", __func__, __LINE__, chn, a->enable, a->width, a->height);
	return 0;
}
#endif
#else
/* Another crop or scaling while the channel runs: the size of the picture stays.  T23's
 * driver refuses it; then the channel keeps its settings, other than in the original. */
static int change_running(struct fs_chn *c, const IMPFSChnAttr *a)
{
	const IMPFSChnAttr *old = &c->attr.a;
	fs_attr new = c->attr;
	struct fs_format f;

	if (a->picWidth != old->picWidth || a->picHeight != old->picHeight) {
		ERR("chnNum=%d, picWidth=%d, picHeight=%d must equal to old picwidth=%d and picHeight=%d\n",
		    c->index, a->picWidth, a->picHeight, old->picWidth, old->picHeight);
		return -1;
	}
	if (!memcmp(&a->crop, &old->crop, sizeof a->crop) && !memcmp(&a->scaler, &old->scaler, sizeof a->scaler)) {
		LOGW(TAG, "chnNum=%d, no need to scale and crop\n", c->index);
		return -1;
	}
	if (a->pixFmt != old->pixFmt) {		/* the buffers are made for the old one */
		ERR("chnNum=%d, pixFmt=%d must equal to old pixFmt=%d\n", c->index, a->pixFmt, old->pixFmt);
		return -1;
	}
	new.a = *a;
	new.a.type = old->type;
	new.a.nrVBs = old->nrVBs;		/* so many buffers there are */
	if (fill_format(c, &new, &f) < 0) return -1;
	if (ioctl(c->fd, FS_CHANGE_FMT, &f)) { ERR("[chn%d]: VIDIOC_S_FMT error\n", c->index); return -1; }
	c->attr = new;
	LOGI(TAG, "[chn%d]: width = %d height = %d\n", c->index, f.width, f.height);
	return 0;
}

int IMP_FrameSource_SetChnAttr(int chn, const IMPFSChnAttr *attr)
{
	struct fs_chn *c;
	int r = 0;

	if (!(c = CHANNEL(chn))) return -1;
	if (!attr) ERR("check_framesource_chn_attr(): chnNum=%d, chnAttr is NULL\n", chn);
	if (!attr || !attr_ok(chn, attr)) { ERR("%s:chnNum=%d, check_framesource_chn_attr failed\n", __func__, chn); return -1; }
	if (!type_ok(chn, attr)) return -1;	/* the original finds out in EnableChn() */
	pthread_mutex_lock(&fs_api_lock[chn]);
	pthread_mutex_lock(&fs_state[chn].lock);
	if (c->state != FS_ENABLED || attr->type != FS_PHY_CHANNEL) memcpy(&c->attr, attr, sizeof c->attr);
	else r = change_running(c, attr);
	pthread_mutex_unlock(&fs_state[chn].lock);
	pthread_mutex_unlock(&fs_api_lock[chn]);
	return r;
}
#endif

int IMP_FrameSource_GetChnAttr(int chn, IMPFSChnAttr *attr)
{
	struct fs_chn *c;

	if (!attr) { ERR("%s(): chnAttr is NULL\n", __func__); return FAIL(IS_NULL); }
	if (!(c = CHANNEL(chn))) return no_channel(chn);
	if (!c->attr.a.picWidth) { ERR("%s(): chnAttr was not set yet\n", __func__); return FAIL(BAD_PARAM); }
	pthread_mutex_lock(&fs_state[chn].lock);
	memcpy(attr, &c->attr, sizeof c->attr);
	pthread_mutex_unlock(&fs_state[chn].lock);
	return 0;
}

#if HAVE_SOURCE
int IMP_FrameSource_SetSource(int extchn, int source)
{
	if (extchn < 0 || extchn >= NR_CHANNELS) { ERR("%s(): Invalid extchnNum %d\n", __func__, extchn); return -1; }
	if (source < 0 || source >= FIRST_EXT) { ERR("%s(): Invalid sourcechnNum %d\n", __func__, source); return -1; }
	if (!fs) { ERR("%s(%d): FrameSource is invalid,maybe system was not inited yet.\n", __func__, __LINE__); return -1; }
	if (!ONE_SOURCE) fs_state[extchn].source = source;
	return 0;
}
#endif

int IMP_FrameSource_SetFrameOffset(int chn, int x, int y)
{
	if (!CHANNEL(chn)) return no_channel(chn);
	pthread_mutex_lock(&fs_state[chn].lock);
	fs_state[chn].offx = x;
	fs_state[chn].offy = y;
	pthread_mutex_unlock(&fs_state[chn].lock);
	return 0;
}

#if HAVE_T31_API
/* 0 off, 1 left, 2 right; the size of the picture before it is turned */
int IMP_FrameSource_SetChnRotate(int chn, uint8_t dir, int width, int height)
{
	if (!CHANNEL(chn)) return no_channel(chn);
	pthread_mutex_lock(&fs_state[chn].lock);
	fs_state[chn].rotate = dir;
	fs_state[chn].rot_width = width;
	fs_state[chn].rot_height = height;
	pthread_mutex_unlock(&fs_state[chn].lock);
	return 0;
}
#endif

int IMP_FrameSource_EnableChnUndistort(int chn, struct undistort *u)
{
	struct fs_chn *c = CHANNEL(chn);
	struct fs_state *s = &fs_state[chn];
	int r = 0;

	if (!c) return no_channel(chn);
	if (!u) return FAIL(IS_NULL);
	pthread_mutex_lock(&s->lock);
	if (c->attr.a.picWidth == 960 && c->attr.a.picHeight == 960) {
		s->undistort = u;
		s->undistort_arg = u->arg;
	} else {
		LOGW(TAG, "%s(): undistort now only support 960x960 resolution\n", __func__);
		s->undistort = NULL;
		r = -1;
	}
	pthread_mutex_unlock(&s->lock);
	return r;
}

int IMP_FrameSource_DisableChnUndistort(int chn)
{
	if (!CHANNEL(chn)) return no_channel(chn);
	pthread_mutex_lock(&fs_state[chn].lock);
	fs_state[chn].undistort = NULL;
	pthread_mutex_unlock(&fs_state[chn].lock);
	return 0;
}

#if HAVE_RATE_WAIT
/* T31, T40 and T41 have nothing to close; their originals write a 1 behind the table of frame pools. */
int IMP_FrameSource_CloseNCUInfo(void)
{
#ifdef NR_VBM_POOLS
	int *pools = (int *)VBMGetInstance();

	if (!pools) { ERR("%s(): VBMGetInstance failed\n", __func__); return -1; }
	pools[NR_VBM_POOLS] = 1;	/* no noise statistics with the frames any more, see vbm.c */
#endif
	return 0;
}
#endif

#if HAVE_T31_API
int IMP_FrameSource_ChnStatQuery(int chn, IMPFSChannelState *state)
{
	struct fs_chn *c = CHANNEL(chn);

	if (!c) return no_channel(chn);
	if (!state) { ERR("%s(): FSChannelState param is null\n", __func__); return -1; }
	*state = c->state;
	return 0;
}
#endif

#ifdef CHIP_T23
/* how full the encoder's stream buffer may be before a picture is dropped */
int IMP_FrameSource_SetDirectModeAttr(int chn, int data_threshold)
{
	struct fs_chn *c = CHANNEL_N(chn);

	if (!c) return no_channel(chn);
	if (c->direct != 2) { ERR("%s only for double sensor direct\n", __func__); return -1; }
	c->threshold = data_threshold;
	LOGI(TAG, "%s():[chn%d] data_threshold (%d) is successfully setted\n ", __func__, chn, c->threshold);
	return 0;
}

int IMP_FrameSource_GetDirectModeAttr(int chn, int *data_threshold)
{
	struct fs_chn *c = CHANNEL_N(chn);

	if (!c || !data_threshold) return -1;
	if (c->direct != 2) { ERR("%s only for double sensor direct\n", __func__); return -1; }
	*data_threshold = c->threshold;
	return 0;
}
#endif

/* ---------------------------------------------------------------- delay */
int IMP_FrameSource_SetMaxDelay(int chn, int max)
{
	struct fs_chn *c = CHANNEL(chn);
	int r = 0;

	if (!c) return no_channel(chn);
	if (max < 0 || max > MAX_DELAY) { ERR("%s(): Invalid maxcnt %d\n", __func__, max); return FAIL(BAD_PARAM); }
	pthread_mutex_lock(&fs_api_lock[chn]);
	if (c->state == FS_CREATED) {
		pthread_mutex_lock(&fs_state[chn].lock);
		fs_state[chn].max_delay = max;
		if (fs_state[chn].delay > max) fs_state[chn].delay = max;	/* else no frame ever comes out */
		pthread_mutex_unlock(&fs_state[chn].lock);
	} else {
		ERR("%s(): Please use between IMP_FrameSource_CreateChn and IMP_FrameSource_EnableChn\n", __func__);
		r = FAIL(NOT_NOW);
	}
	pthread_mutex_unlock(&fs_api_lock[chn]);
	return r;
}

static int created(struct fs_chn *c, const char *func)
{
	if (c->state != FS_NONE) return 1;
	ERR("%s(): Please use IMP_FrameSource_CreateChn first\n", func);
	return 0;
}

int IMP_FrameSource_GetMaxDelay(int chn, int *max)
{
	struct fs_chn *c = CHANNEL(chn);

	if (!c) return no_channel(chn);
	if (!created(c, __func__)) return FAIL(NOT_NOW);
	if (!max) return FAIL(IS_NULL);
	*max = fs_state[chn].max_delay;
	return 0;
}

int IMP_FrameSource_SetDelay(int chn, int cnt)
{
	struct fs_chn *c = CHANNEL(chn);
	int r = 0;

	if (!c) return no_channel(chn);
	if (cnt < 0 || cnt > MAX_DELAY) { ERR("%s(): Invalid maxcnt %d\n", __func__, cnt); return FAIL(BAD_PARAM); }
	if (!created(c, __func__)) return FAIL(NOT_NOW);
	pthread_mutex_lock(&fs_state[chn].lock);
	if (cnt <= fs_state[chn].max_delay) fs_state[chn].delay = cnt;
	else { ERR("%s(): Invalid cnt %d\n", __func__, cnt); r = FAIL(BAD_PARAM); }
	pthread_mutex_unlock(&fs_state[chn].lock);
	return r;
}

int IMP_FrameSource_GetDelay(int chn, int *cnt)
{
	struct fs_chn *c = CHANNEL(chn);

	if (!c) return no_channel(chn);
	if (!created(c, __func__)) return FAIL(NOT_NOW);
	if (!cnt) return FAIL(IS_NULL);
	*cnt = fs_state[chn].delay;
	return 0;
}

int IMP_FrameSource_SetChnFifoAttr(int chn, IMPFSChnFifoAttr *a)
{
	struct fs_chn *c;
	int r;

	if (!a) { ERR("%s(): Parameter is wrong\n", __func__); return FAIL(BAD_PARAM); }
	if (!(c = CHANNEL(chn))) return no_channel(chn);
	if (c->state != FS_CREATED) {
		ERR("%s(): Please use between IMP_FrameSource_CreateChn and IMP_FrameSource_EnableChn\n", __func__);
		return FAIL(NOT_NOW);
	}
	if (a->type != FIFO_CACHE_PRIORITY && a->type != FIFO_DATA_PRIORITY) {	/* the original crashes at the first frame */
		ERR("%s(): Parameter is wrong\n", __func__);
		return FAIL(BAD_PARAM);
	}
	if ((r = IMP_FrameSource_SetMaxDelay(chn, a->maxdepth)) < 0) return r;
	pthread_mutex_lock(&fs_state[chn].lock);
	fs_state[chn].fifo_type = a->type;
	fs_state[chn].delay = a->maxdepth;
	pthread_mutex_unlock(&fs_state[chn].lock);
	return 0;
}

int IMP_FrameSource_GetChnFifoAttr(int chn, IMPFSChnFifoAttr *a)
{
	struct fs_chn *c;

	if (!a) { ERR("%s(): Parameter is wrong\n", __func__); return FAIL(BAD_PARAM); }
	if (!(c = CHANNEL(chn))) return no_channel(chn);
	if (!created(c, __func__)) return FAIL(NOT_NOW);
	a->type = fs_state[chn].fifo_type;
	a->maxdepth = fs_state[chn].max_delay;
	return 0;
}

/* The frame of the ring closest to a time.  1 found, -1 older than all we have, 0 not here yet. */
static int find_frame(struct fs_state *s, int64_t ts, struct vbm_frame **out)
{
	struct vbm_frame *a, *b;

	if (!s->count) return 0;
	a = ring_at(s, 0);
	if (ts <= own(a)->timestamp) {
		ERR("%d(): ts too small ts: %lld, fts: %lld\n", __LINE__, (long long)ts, (long long)own(a)->timestamp);
		return -1;
	}
	for (int i = 1; i < s->count; i++, a = b) {
		b = ring_at(s, i);
		if (ts > own(b)->timestamp) continue;
		*out = ts - own(a)->timestamp < own(b)->timestamp - ts ? a : b;
		return 1;
	}
	return 0;
}

int IMP_FrameSource_GetTimedFrame(int chn, IMPFrameTimestamp *framets, int block, void *data, IMPFrameInfo *info)
{
	struct fs_chn *c = CHANNEL(chn);
	struct fs_state *s = &fs_state[chn];
	struct vbm_frame *f = NULL;
	struct timespec end = { 0 };
	int r = FAIL(TOO_LATE), e = 0, found;

	if (!c) return no_channel(chn);
	if (!framets) return FAIL(IS_NULL);
	pthread_mutex_lock(&s->lock);
	if (!s->max_delay) { ERR("%d(): should set fifo_frame_maxcnt first\n", __LINE__); goto out; }
	for (;;) {
		if (!s->ring) { ERR("%d(): fifo frame is null\n", __LINE__); goto out; }	/* also: stopped meanwhile */
		if ((found = find_frame(s, framets->ts, &f)) < 0) goto out;
		if (found) break;
		if (!end.tv_sec) {
			ERR("%d(): ts too large %lld\n", __LINE__, (long long)framets->ts);
			if (!block) {
#ifdef CHIP_T41
				r = FAIL(NOT_NOW);
#else
				r = -2;
#endif
				goto out;
			}
			end = fs_deadline(5);
		}
		if (e) {
			if (e == ETIMEDOUT) ERR("%d(): wait timed frame timeout %lld\n", __LINE__, (long long)framets->ts);
			else ERR("%d(): pthread_cond_timedwait err  %lld\n", __LINE__, (long long)framets->ts);
			goto out;
		}
		s->timed_wait++;
		e = pthread_cond_timedwait(&s->timed, &s->lock, &end);
		s->timed_wait--;
	}
	uint32_t wh = f->width * f->height, size = is_nv12(f) ? wh * 3 / 2 : f->size;
	if (data) {
		if (is_nv12(f)) {
			memcpy(data, ptr(f->vaddr), wh);
			memcpy((uint8_t *)data + wh, ptr(chroma(f)), wh / 2);
		} else memcpy(data, ptr(f->vaddr), size);
	}
	if (info) {
		memcpy(info, f, sizeof(fs_info));
		info->size = size;	/* the original changes the frame itself, and the driver refuses it */
	}
	r = 0;
out:
	pthread_mutex_unlock(&s->lock);
	return r;
}

int IMP_FrameSource_SnapFrame(int chn, IMPPixelFormat fmt, int width, int height, void *data, IMPFrameInfo *info)
{
	struct fs_chn *c;
	struct fs_state *s = &fs_state[chn];
	struct timespec end;
	int e = 0, r = FAIL(NOT_NOW);

	if (chn < 0 || chn >= NR_CHANNELS) { ERR("%s(%d): Invalid chnNum %d\n", __func__, __LINE__, chn); return FAIL(BAD_CHN); }
	if (!data) { ERR("%s(%d): param framedata %p\n", __func__, __LINE__, data); return FAIL(IS_NULL); }
	if (!(c = CHANNEL(chn))) return no_channel(chn);
	pthread_mutex_lock(&s->lock);
	if (c->state != FS_ENABLED) {
		ERR("%s(%d): channel %d should run first\n", __func__, __LINE__, chn);
		goto out;
	}
	/* the original lets one wrong dimension pass and writes past the end of data */
	if (c->attr.a.picWidth != width || c->attr.a.picHeight != height) {
		ERR("%s(%d): channel %d resolution %dx%d not equal to %dx%d\n", __func__, __LINE__, chn, c->attr.a.picWidth, c->attr.a.picHeight, width, height);
		goto out;
	}
	if (SNAP_CHECKS_FORMAT && c->attr.a.pixFmt != fmt && !(c->attr.a.pixFmt == PIX_FMT_NV12 && fmt == PIX_FMT_YUYV422)) {
		ERR("%s(%d): channel %d pixFmt:%d not equal to param fmt:%d\n", __func__, __LINE__, chn, c->attr.a.pixFmt, fmt);
		goto out;
	}
	end = fs_deadline(3);
	while (s->snap != SNAP_IDLE && !e)	/* one at a time */
		e = pthread_cond_timedwait(&s->snapped, &s->lock, &end);
	if (e) r = FAIL(TOO_LATE);
	else {
		s->snap = SNAP_WANTED;
		s->snap_data = data;
		s->snap_fmt = fmt;
		s->snap_pixels = width * height;
		s->snap_info = info;
		while (s->snap != SNAP_DONE && !e)
			e = pthread_cond_timedwait(&s->snapped, &s->lock, &end);
		if (s->snap == SNAP_DONE) r = e = 0;
		else r = FAIL(TOO_LATE);
		s->snap = SNAP_IDLE;	/* also after a timeout: data belongs to the caller again */
		s->snap_data = NULL;
		pthread_cond_broadcast(&s->snapped);
	}
	if (e == ETIMEDOUT) ERR("%s(%d): wait timed frame timeout %d\n", __func__, __LINE__, e);
	else if (e) ERR("%s(%d): pthread_cond_timedwait err  %d\n", __func__, __LINE__, e);
out:
	pthread_mutex_unlock(&s->lock);
	return r;
}

/* ---------------------------------------------------------------- memory pools for vbm.c */
#if HAVE_MEMPOOL
enum { NR_POOL_CHN = 33, NR_MEMPOOLS = 32 };
static int pool_of[NR_POOL_CHN];		/* id + 1 */

int IMP_FrameSource_SetPool(int chn, int pool)
{
	if (chn < 0 || chn >= NR_POOL_CHN) { ERR("%s(%d):chnNum(%d) error\n", __func__, __LINE__, chn); return FAIL(BAD_CHN); }
	if (pool < 0 || pool >= NR_MEMPOOLS || !IMP_MemPool_GetById(pool)) { ERR("%s(%d):POOL is not init\n", __func__, __LINE__); return FAIL(NOT_NOW); }
	if (pool_of[chn]) { ERR("%s(%d):pools already set\n", __func__, __LINE__); return FAIL(NOT_SET); }
	pool_of[chn] = pool + 1;
	return 0;
}

int IMP_FrameSource_GetPool(int chn)
{
	if (chn < 0 || chn >= NR_POOL_CHN) { ERR("%s(%d):chnNum(%d) error\n", __func__, __LINE__, chn); return FAIL(BAD_CHN); }
	if (!pool_of[chn]) { ERR("%s(%d):chnNum: %d not bind pool\n", __func__, __LINE__, chn); return FAIL(NOT_SET); }
	return pool_of[chn] - 1;
}

int IMP_FrameSource_ClearPoolId(void)	/* the original has it only on T31 */
{
	memset(pool_of, 0, sizeof pool_of);
	return 0;
}
#endif
