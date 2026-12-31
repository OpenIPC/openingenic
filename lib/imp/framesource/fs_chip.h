/* SPDX-License-Identifier: MIT
 * What differs between the chips.  Build with -DCHIP_T31 (default), _T41, _T40, _T30, _T23, _T21, _T20 or _T10.
 * common/imp_int.h describes T31.  Modules, groups and the beginning of the frames are the same
 * on all of them; for the rest of a frame go through own(). */
#ifndef FS_CHIP_H
#define FS_CHIP_H
#include "fs_api.h"
#include "v4l2_fs.h"

#if defined CHIP_T40 || defined CHIP_T41
#define T4X				/* a 2D unit turns pictures; other processes may take frames */
#define NR_CHANNELS 7
#define HAVE_MEMPOOL 1
#define HAVE_NCU 1
enum { PIX_FMT_YUV422 = 37, PIX_FMT_YVU422, PIX_FMT_UVY422, PIX_FMT_VUY422, PIX_FMT_RAW8, PIX_FMT_RAW16 };
/* where vbm.c looks into struct fs_chn, see base/frame.h; CHN_FRAME_SIZE as in the original */
#ifdef CHIP_T41
#define HAVE_DIRECT 1
#define HAVE_INJECT 1			/* pictures of the application instead of the ISP's */
#define STREAM_BEFORE_THREAD 1
enum { CHN_SIZE = 0x3d8, CHN_STATE = 0x10, CHN_FRAME_SIZE = 0x1cc, CHN_I2D = 0x200, CHN_I2D_COUNT = 0x388 };
#else
#define HAVE_DIRECT 0
#define HAVE_INJECT 0
#define STREAM_BEFORE_THREAD 0
enum { CHN_SIZE = 0x3a0, CHN_STATE = 4, CHN_FRAME_SIZE = 0x1b8, CHN_I2D = 0x1ec, CHN_I2D_COUNT = 0x370 };
#endif
typedef struct {
	IMPFSI2DAttr i2d;
	IMPFSChnAttr a;
	IMPFSChnCrop fcrop;
#ifdef CHIP_T41
	int mirr_enable;
#endif
} fs_attr;
typedef struct {			/* IMPFrameInfo */
	int index, pool_idx;
	uint32_t width, height, pixfmt, size, phyAddr, virAddr;
	uint32_t r20[2];		/* T41: direct_phyAddr, r24; T40: r20, r24 */
	int64_t timeStamp;
} fs_info;
_Static_assert(sizeof(fs_info) == 0x30, "IMPFrameInfo of T40 and T41");
struct fs_frame {
	int index, pool, width, height;
	uint32_t fourcc, size, paddr, vaddr;
#ifdef CHIP_T41
	uint32_t direct_paddr;		/* 20 */
	void *owner;
#else
	void *owner;
	uint32_t r24;
#endif
	int64_t timestamp;		/* 28 */
	uint32_t fps[2];		/* 30 */
	int ncu_valid;			/* 38 */
	uint32_t r3c[7];
	void *priv;			/* 58 vbm.c frees it */
	int releases, gets;		/* 5c */
	uint8_t type, r65;		/* 64 2: the ISP still has it, 3: direct */
	uint16_t lines;
	uint32_t cpu_reg;		/* 68 */
	uint32_t r6c;
	int64_t get_ms, rel_ms;		/* 70 */
	uint32_t r80[10];
#ifdef CHIP_T41
	int own_align, width_align, height_align;	/* a8 IMP_FrameSource_SetYuvAlign() */
	uint32_t rb4;
#endif
};
#ifdef CHIP_T41
_Static_assert(sizeof(fs_attr) == 0x68, "IMPFSChnAttr of T41");
SIZE(struct fs_frame, 0xb8); AT(struct fs_frame, own_align, 0xa8);
#else
_Static_assert(sizeof(fs_attr) == 0x64, "IMPFSChnAttr of T40");
SIZE(struct fs_frame, 0xa8);
#endif
AT(struct fs_frame, timestamp, 0x28); AT(struct fs_frame, ncu_valid, 0x38); AT(struct fs_frame, priv, 0x58);
AT(struct fs_frame, type, 0x64); AT(struct fs_frame, get_ms, 0x70);
/* free frames of the 2D unit's pool; vbm.c fills the list when it makes the pool */
struct frame_list;
struct frame_node { struct frame_list *list; struct frame_node *prev, *next; struct vbm_frame *frame; };
struct frame_list { pthread_mutex_t lock; struct frame_node *first, *last; };
SIZE(struct frame_list, 0x20);

#elif defined CHIP_T23
#define NR_CHANNELS 6
#define FIRST_EXT 1			/* channels before this one are always physical */
#define HAVE_DIRECT 1			/* pictures that go from the ISP to the encoder without memory */
#define HAVE_MEMPOOL 1
#define NR_VBM_POOLS 6
#define STREAM_BEFORE_THREAD 1
enum { CHN_SIZE = 0x2c8, CHN_STATE = 0x14, CHN_FRAME_SIZE = 0x1a4 };
#define ipu_csc_nv12_to_rgb32 ipu_csc_nv12_to_bgra
typedef struct { IMPFSChnAttr a; int mirr_enable; } fs_attr;	/* nobody reads mirr_enable */
_Static_assert(sizeof(fs_attr) == 0x40, "IMPFSChnAttr of T23");
typedef struct {			/* IMPFrameInfo */
	int index, pool_idx;
	uint32_t width, height, pixfmt, size, phyAddr, virAddr, direct_phyAddr;
	int64_t timeStamp;
} fs_info;
_Static_assert(sizeof(fs_info) == 0x30, "IMPFrameInfo of T23");
struct fs_frame {
	int index, pool, width, height;
	uint32_t fourcc, size, paddr, vaddr;
	uint32_t direct_paddr;		/* 20 */
	uint32_t r24;
	/* a pool's frames lie 1012 bytes apart: every other one is not aligned to 8 */
	int64_t timestamp __attribute__((aligned(4), packed));
	uint32_t fps[2];		/* 30 */
	uint32_t r38[0x6a + 0x80];
	int releases, gets;		/* 3e0 */
	uint32_t reserved2;		/* 3e8 */
	int threshold;			/* 3ec IMP_FrameSource_SetDirectModeAttr() */
	uint8_t type, lines, r3f2[2];	/* 3f0 3: direct */
};
SIZE(struct fs_frame, 0x3f4); AT(struct fs_frame, timestamp, 0x28); AT(struct fs_frame, releases, 0x3e0); AT(struct fs_frame, threshold, 0x3ec);

#elif defined CHIP_T21
#define NR_CHANNELS 5
#define FIRST_EXT 1
#define HAVE_DIRECT 0
#define HAVE_MEMPOOL 0
#define NR_VBM_POOLS 5
#define STREAM_BEFORE_THREAD 0
enum { CHN_SIZE = 0x288, CHN_STATE = 4, CHN_FRAME_SIZE = 0x16c };
#define HAVE_NCU 1			/* noise statistics come with the frames of channel 0 */
#define ipu_csc_nv12_to_rgb32 ipu_csc_nv12_to_rgba
typedef struct { IMPFSChnAttr a; } fs_attr;
_Static_assert(sizeof(fs_attr) == 0x3c, "IMPFSChnAttr of T21");
typedef IMPFrameInfo fs_info;
struct fs_frame {
	int index, pool, width, height;
	uint32_t fourcc, size, paddr, vaddr;
	int64_t timestamp;		/* 20 */
	uint32_t fps[2];		/* 28 */
	int ncu_valid;			/* 30 */
	int r34[3];
	uint32_t sequence;		/* 40 the ISP's number of the frame, for vbm.c */
	uint32_t r44[0xe5];
	int releases, gets;		/* 3d8 */
};
SIZE(struct fs_frame, 0x3e0); AT(struct fs_frame, sequence, 0x40); AT(struct fs_frame, releases, 0x3d8);

#elif defined CHIP_T30
#define NR_CHANNELS 5
#define FIRST_EXT 3
#define HAVE_DIRECT 0
#define HAVE_MEMPOOL 0
#define STREAM_BEFORE_THREAD 0
#define HAVE_SOURCE 1
#define ONE_SOURCE 1			/* pictures of extension channels are made from those of channel 0 only */
#define HAVE_RATE_WAIT 0
#define SNAP_CHECKS_FORMAT 0
#define FMT_32BIT PIX_FMT_BGRA
enum { CHN_SIZE = 0x2a0, CHN_STATE = 4, CHN_FRAME_SIZE = 0x16c };
#define ipu_csc_nv12_to_rgb32 ipu_csc_nv12_to_bgra
typedef struct { IMPFSChnAttr a; } fs_attr;
_Static_assert(sizeof(fs_attr) == 0x3c, "IMPFSChnAttr of T30");
typedef IMPFrameInfo fs_info;
struct fs_frame {
	int index, pool, width, height;
	uint32_t fourcc, size, paddr, vaddr;
	int64_t timestamp __attribute__((aligned(4), packed));	/* 20 */
	uint32_t fps[2];		/* 28 */
	uint32_t r30[2];
	uint32_t sequence;		/* 38 the ISP's number of the frame, for vbm.c */
	uint32_t r3c[4];
	int releases, gets;		/* 4c */
};
SIZE(struct fs_frame, 0x54); AT(struct fs_frame, sequence, 0x38); AT(struct fs_frame, releases, 0x4c);

#elif defined CHIP_T20 || defined CHIP_T10
#define T10_T20				/* real V4L2 devices */
#define NR_CHANNELS 4
#define FIRST_EXT 2
#define HAVE_DIRECT 0
#define HAVE_MEMPOOL 0
#define STREAM_BEFORE_THREAD 0
#define HAVE_SOURCE 1
#define HAVE_RATE_WAIT 0
#define SNAP_CHECKS_FORMAT 0
#define FMT_32BIT PIX_FMT_BGRA
enum { CHN_SIZE = 0x250, CHN_STATE = 4, CHN_FRAME_SIZE = 0x120 };
#define ipu_csc_nv12_to_rgb32 ipu_csc_nv12_to_bgra
typedef struct { IMPFSChnAttr a; } fs_attr;
_Static_assert(sizeof(fs_attr) == 0x3c, "IMPFSChnAttr of T10 and T20");
typedef IMPFrameInfo fs_info;
struct fs_frame {
	int index, pool, width, height;
	uint32_t fourcc, size, paddr, vaddr;
	int64_t timestamp;		/* 20 */
	uint32_t fps[2];		/* 28 */
};
SIZE(struct fs_frame, 0x30);

#else
#ifndef CHIP_T31
#define CHIP_T31
#endif
#define NR_CHANNELS NR_FS_CHN
#define FIRST_EXT 3
#define HAVE_DIRECT 0
#define HAVE_MEMPOOL 1
#define STREAM_BEFORE_THREAD 0
enum { CHN_SIZE = 0x2e8, CHN_STATE = 4, CHN_FRAME_SIZE = 0x1a4 };
#define HAVE_T31_API 1			/* rotation, state */
#define HAVE_SOURCE 1			/* an application chooses what an extension channel is made from */
#define ipu_csc_nv12_to_rgb32 ipu_csc_nv12_to_rgba
typedef IMPFSChnAttr116 fs_attr;
typedef IMPFrameInfo116 fs_info;
#define fs_frame vbm_frame
#define FPS(f) (f)->r2c
#define GETS(f) (f)->r3e0
#endif

#if defined CHIP_T31 || defined T4X
#define HAVE_COPY_TYPE 1		/* frame depth without copy */
#else
#define HAVE_COPY_TYPE 0
#endif
#if defined CHIP_T23 || defined CHIP_T21
#define HAVE_ATTR_CHECKS 1		/* sizes of crop and scaler; a running channel takes only some changes */
#endif
#ifndef HAVE_ATTR_CHECKS
#define HAVE_ATTR_CHECKS 0
#endif
#ifndef HAVE_INJECT
#define HAVE_INJECT 0
#endif
#ifndef HAVE_T31_API
#define HAVE_T31_API 0
#endif
#ifndef HAVE_SOURCE
#define HAVE_SOURCE 0
#endif
#ifndef ONE_SOURCE
#define ONE_SOURCE 0
#endif
#ifndef HAVE_RATE_WAIT
#define HAVE_RATE_WAIT 1		/* set_framesource_changewait_cnt(), IMP_FrameSource_CloseNCUInfo() */
#endif
#if !defined CHIP_T31 && !defined T4X
#define NEWEST_FIRST 1			/* IMP_FrameSource_GetFrame() */
#else
#define NEWEST_FIRST 0
#endif
#ifndef HAVE_NCU
#define HAVE_NCU 0
#endif
#ifndef FPS
#define FPS(f) (f)->fps
#define GETS(f) (f)->gets
#endif
#ifdef T4X
#define SNAP_CHECKS_FORMAT 0		/* only the number of the frame for all but NV12 and YUYV422 */
#define FMT_32BIT PIX_FMT_BGRA		/* what the original compares with; vbm.c wants PIX_FMT_RGBA, so neither works */
#elif !defined SNAP_CHECKS_FORMAT
#define SNAP_CHECKS_FORMAT 1
#define FMT_32BIT PIX_FMT_RGBA
#endif

static inline struct fs_frame *own(const struct vbm_frame *f) { return (struct fs_frame *)(uintptr_t)f; }

/* The object the pools of T23 look into, see base/frame.h. */
struct fs_chn {
	int index;			/* 000 */
#if HAVE_DIRECT
	int ivdc;			/* 004 /dev/misc-ivdc */
	int direct;			/* 008 1: channel 0 has no memory, 2: channels 0 and 3, two sensors */
	struct imp_alloc *ivdc_buf;	/* 00c */
#ifdef CHIP_T23
	int threshold;			/* 010 */
#endif
#endif
	int state;			/* T41: 010, T23: 014, else 004 */
	fs_attr attr;
	struct fs_format fmt;		/* as the driver returned it */
#ifdef T10_T20
	uint8_t unused[CHN_FRAME_SIZE - CHN_STATE - 4 - sizeof(fs_attr) - sizeof(struct fs_format)];
#else
	struct fs_format fmt_set;
	uint8_t unused[CHN_FRAME_SIZE - CHN_STATE - 4 - sizeof(fs_attr) - 2 * sizeof(struct fs_format)];
#endif
	int frame_size;
	pthread_t thread;		/* "FS(n)-tick" */
	int fd;
	struct group *group;
	int depth;			/* frames kept for IMP_FrameSource_GetFrame() */
#ifdef T4X
	uint8_t rest[CHN_I2D - CHN_FRAME_SIZE - 20];
	struct frame_list i2d_free;
	uint8_t rest2[CHN_I2D_COUNT - CHN_I2D - sizeof(struct frame_list)];
	uint32_t i2d_count[2];		/* 64 bits: frames put into the list so far */
#ifdef CHIP_T41
	uint8_t rest3[0x3b8 - 0x390];
	IMPFrameAlign align;
	uint8_t rest4[0x3d8 - 0x3c4];
#else
	uint8_t rest3[CHN_SIZE - CHN_I2D_COUNT - 8];
#endif
#else
	uint8_t rest[CHN_SIZE - CHN_FRAME_SIZE - 20];
#endif
};
#ifdef T4X
AT(struct fs_chn, i2d_free, CHN_I2D); AT(struct fs_chn, i2d_count, CHN_I2D_COUNT);
#ifdef CHIP_T41
AT(struct fs_chn, direct, 8); AT(struct fs_chn, align, 0x3b8);
#endif
#endif
SIZE(struct fs_chn, CHN_SIZE); AT(struct fs_chn, state, CHN_STATE); AT(struct fs_chn, frame_size, CHN_FRAME_SIZE);

/* T41 tells what is wrong, the others return -1. */
enum { BAD_CHN = 1, BAD_PARAM = 2, NOT_INITED = 8, IS_NULL = 0x10, NOT_SET = 0x20, NOT_NOW = 0x40, NO_PERM = 0x80,
	NO_MEM = 0x100, NOT_READY = 0x1000, TOO_LATE = 0x2000, NO_DEVICE = 0x4000,
	START_FAILED = NO_MEM | NOT_INITED };
#ifdef CHIP_T41
#define FAIL(why) ((int)(0x80010000 | (why)))
#else
#define FAIL(why) (-1)
#endif
struct fs_dev {				/* device.priv */
	struct device *device;
	uint32_t fps[2];		/* 04 */
#if HAVE_RATE_WAIT
	int wait;			/* 0c frames without noise statistics after a change of the rate */
	int running;			/* 10 */
#endif
	int state;			/* 14, else 0c */
	struct fs_chn chn[NR_CHANNELS];	/* 18, else 10 */
};
AT(struct fs_dev, chn, HAVE_RATE_WAIT ? 0x18 : 0x10);
#endif
