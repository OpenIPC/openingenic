/* SPDX-License-Identifier: MIT */
/* The frames of a pool as each chip has them.  The first 32 bytes are the same everywhere, so other parts may go on
 * with struct vbm_frame for those; imp_int.h describes the rest for T31 only. */
#ifndef BASE_FRAME_H
#define BASE_FRAME_H
#include "base.h"

#define FRAME_GETS(f) (f)->gets
#define FRAME_HEAD int index, pool, width, height; uint32_t fourcc, size, paddr, vaddr

#if defined CHIP_T31
#define chip_frame vbm_frame
#undef FRAME_GETS
#define FRAME_GETS(f) (f)->r3e0
#define FRAME_LOGGED 0x2c		/* "frame->priv" in the log */
#elif defined CHIP_T23
#define FRAME_LOGGED 0x30
struct chip_frame {
	FRAME_HEAD;
	uint32_t direct_paddr;		/* 20 80000000: goes from the ISP to the encoder without memory */
	uint32_t r24;
	int64_t timestamp __attribute__((aligned(4), packed));	/* 28 */
	uint32_t r30[2];
	int ncu_valid;			/* 38 always 0 */
	int ae_zone_valid;		/* 3c */
	uint32_t r40[6];
	void *priv;			/* 58 */
	uint8_t ae_zone[0x384];		/* 5c only pool 0 */
	int releases, gets;		/* 3e0 */
	uint32_t get_ts[2];		/* 3e8 */
	uint8_t type, r3f1, r3f2[2];	/* 3f0 3: direct */
};	/* 1012 bytes: every other one begins between two 8 byte limits */
SIZE(struct chip_frame, 0x3f4); AT(struct chip_frame, timestamp, 0x28); AT(struct chip_frame, priv, 0x58); AT(struct chip_frame, get_ts, 0x3e8);
#elif defined CHIP_T21
#define FRAME_LOGGED 0x28
#define NCU_ALL_POOLS 0
struct chip_frame {
	FRAME_HEAD;
	int64_t timestamp;		/* 20 */
	uint32_t r28[2];
	int ncu_valid;			/* 30 priv holds the noise statistics of this frame */
	int ae_zone_valid;		/* 34 */
	int ncu_width, ncu_height;	/* 38 */
	uint32_t ncu_frame;		/* 40 the ISP's number of the frame */
	uint32_t ncu_block, ncu_stride;	/* 44 */
	uint32_t r4c;
	void *priv;			/* 50 */
	uint8_t ae_zone[0x384];		/* 54 only pool 0 */
	int releases, gets;		/* 3d8 */
};
SIZE(struct chip_frame, 0x3e0); AT(struct chip_frame, ncu_frame, 0x40); AT(struct chip_frame, priv, 0x50); AT(struct chip_frame, releases, 0x3d8);
#elif defined CHIP_T30
#define FRAME_LOGGED 0x28
#define NCU_ALL_POOLS 1
struct ncu_frame_info { int width, height, r08, block, stride, size, r18; };
struct chip_frame {
	FRAME_HEAD;
	int64_t timestamp __attribute__((packed, aligned(4)));	/* 20 */
	uint32_t r28[2];
	struct { int width, height, r08, block, stride, size; } ncu;	/* 30 */
	void *priv;			/* 48 noise statistics */
	int releases, gets;		/* 4c always 0 */
};	/* 84 bytes */
SIZE(struct chip_frame, 0x54);
int ncu_get_frame_info(struct ncu_frame_info *);
int ncu_get_sta_data(uint32_t frame, void *stats);
#elif defined CHIP_T40 || defined CHIP_T41
#define FRAME_LOGGED 0x30
struct chip_frame {
	FRAME_HEAD;
#ifdef CHIP_T41
	uint32_t direct_paddr;		/* 20 80000000: goes from the ISP to the encoder without memory */
	struct vbm_pool *owner;		/* 24 */
#else
	struct vbm_pool *owner;		/* 20 */
	uint32_t r24;
#endif
	int64_t timestamp;		/* 28 */
	uint32_t r30[10];
	void *priv;			/* 58 */
	int releases, gets;		/* 5c */
	uint8_t type, r65;		/* 64 2: the ISP still writes it, 3: direct */
	uint16_t r66;
	uint32_t cpu_reg;		/* 68 register with the line the ISP writes */
	uint32_t r6c;
	uint32_t get_ts[2];		/* 70 */
	uint32_t r78[12];
#ifdef CHIP_T41
	int own_align;			/* a8 the two below count */
	int width_align, height_align;
	uint32_t rb4;
#endif
};
AT(struct chip_frame, timestamp, 0x28); AT(struct chip_frame, priv, 0x58); AT(struct chip_frame, type, 0x64); AT(struct chip_frame, get_ts, 0x70);
#ifdef CHIP_T41
SIZE(struct chip_frame, 0xb8); AT(struct chip_frame, own_align, 0xa8);
#else
SIZE(struct chip_frame, 0xa8);
#endif
#elif defined CHIP_T10 || defined CHIP_T20
#define FRAME_LOGGED 0x28
struct chip_frame {
	FRAME_HEAD;
	int64_t timestamp;		/* 20 */
	uint32_t r28[2];
};
SIZE(struct chip_frame, 0x30);
#endif

/* what the driver tells about its noise statistics */
struct ncu_info { uint32_t width, height, block, stride, size; };
int IMP_ISP_Tuning_GetNCUInfo(struct ncu_info *);
struct imp_alloc *IMP_ISP_Tuning_GetNCUAlloc(void);

/* T23: with direct mode 1 channel 0, with mode 2 (two sensors) channels 0 and 3 have no memory.  The pool finds the mode in
 * the frame source's channel, priv + id * FS_CHN_SIZE + FS_CHN_DIRECT. */
#ifdef CHIP_T41
/* T41: a channel in direct mode has none, unless its frames go to memory, too. */
#define FS_CHN_SIZE 0x3d8
#define FS_CHN_DIRECT 0x20
#define FS_CHN_TO_MEMORY 0x18
#define FS_CHN_ALIGN 0x3d0	/* own alignment: used, of the width and of the height (0, 1, 2: 8, 16, 32) */
#define FS_CHN_I2D 0x218	/* struct frame_list */
#define FS_CHN_I2D_COUNT 0x3a0	/* 64 bits: frames put into the list so far */
#elif defined CHIP_T40
#define FS_CHN_SIZE 0x3a0
#define FS_CHN_I2D 0x204
#define FS_CHN_I2D_COUNT 0x388
#else
#define FS_CHN_SIZE 0x2c8
#define FS_CHN_DIRECT 0x20
#endif

/* T40, T41: frames of the 2D unit's pool that are free, a list in the frame source's channel, which has initialised
 * the lock.  The frame source takes nodes out and frees them. */
struct frame_list;
struct frame_node { struct frame_list *list; struct frame_node *prev, *next; struct chip_frame *frame; };
struct frame_list { pthread_mutex_t lock; struct frame_node *first, *last; };
SIZE(struct frame_list, 0x20);

int fsgetframeparam(int id, void *frame);	/* T23, T40, T41: the first 48 bytes of a pool's first frame */
/* not on T21, T30, T31 */
int VBMLockFrameByPaddr(uint32_t paddr);
int VBMUnlockFrameByPaddr(uint32_t paddr);	/* nor on T23 */
/* T40, T41: a second pool of the channel, for pictures the 2D unit has turned */
int VBMCreateI2dPool(int id, struct vbm_format *, struct vbm_ops *, void *priv);
int VBMDestroyI2dPool(int id);
#ifdef CHIP_T40
int IMP_ISP_GetCameraInputMode(void *mode);	/* six words, the last: frames of several sensors joined in one */
#endif
/* T10, T20: all of the reserved memory; -1 before the first allocation */
struct mem_info { uint32_t vaddr, paddr; int size; };
int IMP_Mem_Get_Info(struct mem_info *);
#endif
