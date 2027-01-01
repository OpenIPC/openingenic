/* SPDX-License-Identifier: MIT
 * Frame source: what its files share. */
#ifndef FRAMESOURCE_H
#define FRAMESOURCE_H
#include "fs_chip.h"

#define TAG "Framesource"
#define ERR(...) LOGE(TAG, __VA_ARGS__)

#ifdef T4X
enum { FOURCC_NV12, FOURCC_NV21 };	/* the driver's own numbers */
#else
enum { FOURCC_NV12 = 0x3231564e, FOURCC_NV21 = 0x3132564e };
#endif
#define ALIGN16(x) (((x) + 15) & ~15)

/* the chroma of an NV12 picture lies behind a whole number of macroblock lines */
static inline int is_nv12(const struct vbm_frame *f) { return f->fourcc == FOURCC_NV12 || f->fourcc == FOURCC_NV21; }
static inline uint32_t chroma(const struct vbm_frame *f) { return f->vaddr + ALIGN16(f->height) * f->width; }
static inline void *ptr(uint32_t vaddr) { return (void *)(uintptr_t)vaddr; }

static inline int has_memory(const struct fs_chn *c)
{
#if defined CHIP_T41
	return c->index || !c->direct;
#elif HAVE_DIRECT
	return !(c->index == 0 && (c->direct == 1 || c->direct == 2)) && !(c->index == 3 && c->direct == 2);
#else
	return 1;
#endif
}

#pragma GCC visibility push(hidden)
struct depth;		/* the frames kept for IMP_FrameSource_GetFrame() */
struct ext;
struct ex_waiter;

/* What a channel needs besides struct fs_chn.  Static, so that a thread that still waits in
 * GetFrame() or SnapFrame() never sees its lock go away with the channel. */
struct fs_state {
	pthread_mutex_t lock;		/* all below but ext; never held while waiting for the driver */
	/* depth */
	struct depth *depth;
	int nocopy;
	pthread_cond_t ready;
	/* delay: ring of max_delay + 1 frames, set while the channel is enabled */
	int physical;			/* since the channel was enabled */
	int max_delay, delay, fifo_type;
	struct vbm_frame **ring;
	int head, count;
	int timed_wait;			/* somebody waits for a frame of time timed_ts */
	uint64_t timed_ts;
	pthread_cond_t timed;
	/* snapshot */
	enum { SNAP_IDLE, SNAP_WANTED, SNAP_DONE } snap;
	void *snap_data;
	int snap_fmt;
	uint32_t snap_pixels;
	IMPFrameInfo *snap_info;
	pthread_cond_t snapped;
	/* changes to the picture */
	int offx, offy;
	int got;			/* the last call of get_frame() was successful */
	int rotate, rot_width, rot_height;	/* IMP_FrameSource_SetChnRotate() */
	uint32_t rot_buf, rot_size;
	uint32_t buf_size;		/* what the driver wants back from a turned picture */
	struct undistort *undistort;
	int undistort_arg;
	struct vbm_frame *undistort_prev;	/* in no list, has no reference */
	/* extension channel */
	int source;
	pthread_mutex_t feed;		/* held while the source's thread fills a frame of ours */
	struct ext *ext;
#ifdef T4X
	int i2d_pool;			/* this channel goes through the 2D unit */
	IMPFSI2DAttr i2d;		/* what it is told; the size of its pictures stays while the channel is enabled */
	int i2d_fmt;			/* IMPPixelFormat of its pictures */
	int i2d_fd;
	pthread_cond_t i2d_ready;	/* goes with i2d_free.lock */
	struct frame_node *i2d_spare;	/* nodes of the frames in use */
	struct ex_waiter *ex;		/* in IMP_FrameSource_GetFrameEx() */
	pthread_cond_t ex_done;
	int inject;			/* made by IMP_FrameSource_ExternInject_CreateChn() */
#endif
};
extern struct fs_state fs_state[NR_CHANNELS];
extern struct fs_dev *fs;

#ifdef T4X
/* i2d.c */
int i2d_open(struct fs_state *s);
int i2d_create(struct fs_chn *c, struct fs_state *s, const struct vbm_format *v);
void i2d_flush(struct fs_chn *c, struct fs_state *s);
void i2d_destroy(struct fs_chn *c, struct fs_state *s);
void i2d_change(struct fs_state *s, const IMPFSI2DAttr *a);	/* the caller holds the lock */
int i2d_run(struct fs_chn *c, struct fs_state *s, struct vbm_frame **f);
/* ipc.c */
int mpc_init(void);
void mpc_deinit(void);
void share_frame(struct fs_chn *c, struct fs_state *s, struct vbm_frame *f);
void ex_give_up(struct fs_state *s);	/* the caller holds the lock */
#endif
/* framesource.c, for inject.c */
extern pthread_mutex_t fs_api_lock[NR_CHANNELS];
struct ext *ext_alloc(int nr);
void ext_set(struct fs_state *s, struct ext *e);	/* frees the old one */
int ext_take_free(struct fs_state *s);
int ext_put_ready(struct fs_state *s, int n);
int fs_create(int chn, struct fs_chn *c, const fs_attr *a, int (*update)(struct group *, struct vbm_frame *));
void fs_destroy(int chn, struct fs_chn *c);
int fs_open_pool(struct fs_chn *c);
void fs_close_pool(int chn);
void fs_flush(struct fs_chn *c, const char *func, int line);
void fs_count_state(int state, int running);
int fs_hand_out(struct fs_chn *c, struct fs_state *s, struct group *g, struct vbm_frame *f);
extern struct vbm_frame *fs_tick;
/* depth.c; the caller holds the lock */
void depth_add(struct fs_chn *c, struct fs_state *s, struct vbm_frame *f);
void depth_drop_frames(struct depth *d);
void depth_forget_frames(struct depth *d);
void depth_free(struct fs_state *s);

/* until the end of a wait of that many seconds, by the clock pthread_cond_timedwait() uses */
struct timespec fs_deadline(int seconds);
/* the channel, or NULL and a message */
struct fs_chn *fs_get_channel(int chn, const char *func, int line, bool number);
static inline int no_channel(int chn) { return FAIL(chn < 0 || chn >= NR_CHANNELS ? BAD_CHN : NOT_INITED); }
#ifdef CHIP_T41
#define CALLED(...) IMP_LOG(3, TAG, "[%s][%d]" __VA_ARGS__)	/* one more call in the log of T41 */
#else
#define CALLED(...) ((void)0)
#endif
#define CHANNEL(chn) fs_get_channel(chn, __func__, __LINE__, false)
#define CHANNEL_N(chn) fs_get_channel(chn, __func__, __LINE__, true)	/* the message has the number */
#pragma GCC visibility pop

/* in other parts of libimp.so */
struct vbm_frame *VBMGetFrameInstance(int pool, int index);
int get_mapped_addr(uint32_t phys, int size, int write, uint32_t *addr, uint32_t *map, uint32_t *len);
int is_has_simd128(void);
uint32_t video_vbm_malloc(int size, int align);
void video_vbm_free(uint32_t vaddr);
int IMP_PoolAlloc(int pool, struct imp_alloc *, int size, const char *name);
int IMP_PoolFree(int pool, struct imp_alloc *, uint32_t vaddr);
void *IMP_MemPool_GetById(int pool);
extern uint64_t timestamp_base;
#ifdef T4X
int VBMUnlockFrameByPaddr(uint32_t paddr);
int VBMCreateI2dPool(int id, struct vbm_format *, struct vbm_ops *, void *priv);
int VBMDestroyI2dPool(int id);
extern int g_ismainprocess;	/* 1: IMP_System_Init() ran here */
#endif
/* IPU, physical addresses */
int ipu_csc_nv12_to_hsv(uint32_t src, uint32_t dst, int width, int height);
int ipu_csc_nv12_to_rgb32(uint32_t src, uint32_t dst, int width, int height);

/* image kernels, see image/image.h */
typedef void resize_fn(const uint8_t *src, uint8_t *dst, int w, int h, int dw, int dh,
	uint8_t crop, int off, int cw, int ch, int unused, uint16_t *tmp);
resize_fn c_resize_c, c_resize_simd;
int nv12_scaler_16(const uint8_t *sy, uint8_t *dy, const uint8_t *suv, uint8_t *duv, uint16_t w, uint16_t h,
	uint16_t dw, uint16_t dh, uint8_t xstep, uint8_t ystep, uint8_t pad);
/* T23, T21: tables of dh * 3 and dw numbers */
void nv12_scaler_8_init(uint16_t w, uint16_t h, uint16_t dw, uint16_t dh, int stride, int *rows, int *cols);
int nv12_scaler_8_v3(const uint8_t *sy, uint8_t *dy, const uint8_t *suv, uint8_t *duv, int unused1, int unused2,
	uint16_t dw, uint16_t dh, const int *rows, const int *cols, uint8_t pad);
int nv12_copyto_yuyv422(const uint8_t *src, uint8_t *dst, uint32_t w, int h);
void nv12_rotate_init(int w, int h);
void nv12_left_rotate_90(uint32_t size, const uint8_t *src, uint8_t *dst);
void nv12_right_rotate_90(uint32_t size, const uint8_t *src, uint8_t *dst);
#endif
