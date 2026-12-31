/* SPDX-License-Identifier: MIT
 * ioctls of /dev/framechan%d (T10, T20: /dev/video%d), as the ISP driver takes them. */
#ifndef V4L2_FS_H
#define V4L2_FS_H
#include <stdint.h>

/* The kernel is built with 32-bit time; the C library's <linux/videodev2.h> need not be. */
struct fs_buffer {			/* struct v4l2_buffer */
	uint32_t index, type, bytesused, flags, field;
	int32_t sec, usec;
	uint32_t timecode[4];
	uint32_t sequence;		/* 2c */
	uint32_t memory;
	uint32_t userptr;		/* 34 physical address */
	uint32_t length;		/* 38 must be the format's sizeimage */
	uint32_t reserved2;
	uint32_t reserved;		/* 40 low byte: type, high half: lines done (pre-dequeue) */
};
_Static_assert(sizeof(struct fs_buffer) == 0x44, "struct fs_buffer");

struct fs_reqbufs { uint32_t count, type, memory, reserved[2]; };

#if defined CHIP_T10 || defined CHIP_T20
struct fs_rect { int32_t left, top, width, height; };	/* struct v4l2_rect */
struct fs_format {			/* struct v4l2_format */
	uint32_t type;
	uint32_t width, height, fourcc, field, bytesperline, sizeimage, colorspace, priv;
	uint32_t raw[42];
};
struct fs_crop { uint32_t type; struct fs_rect c; };
struct fs_cropcap { uint32_t type; struct fs_rect bounds, defrect; uint32_t aspect[2]; };
struct fs_scaler { uint16_t out_width, out_height; };	/* 0, 0: off */
#else
struct fs_rect { uint32_t top, left, width, height; };
struct fs_format {			/* struct frame_image_format */
	uint32_t type;
	uint32_t width, height, fourcc, field, bytesperline, sizeimage, colorspace, priv;
#if !defined CHIP_T21 && !defined CHIP_T30
	uint32_t space[4];
#endif
	uint8_t crop_enable;		/* 34 */
	struct fs_rect crop;
	uint8_t scaler_enable;		/* 48 */
	uint32_t out_width, out_height;
	uint32_t rate_bits, rate_mask;
#if !defined CHIP_T21 && !defined CHIP_T30
	uint8_t fcrop_enable;		/* 5c, only T31, T40, T41 */
	struct fs_rect fcrop;
#endif
#ifdef CHIP_T41
	uint8_t mirr_enable;		/* 70 */
#endif
};
#endif
enum { FS_FORMAT_HEAD = 36 };		/* up to priv the same on all chips */

enum { FS_CAPTURE = 1, FS_USERPTR = 2, FS_SRGB = 8 };

#if defined CHIP_T10 || defined CHIP_T20
_Static_assert(sizeof(struct fs_format) == 0xcc && sizeof(struct fs_cropcap) == 0x2c, "struct v4l2_format");
#define FS_G_FMT	0xc0cc5604
#define FS_S_FMT	0xc0cc5605
#define FS_TRY_FMT	0xc0cc5640
#define FS_CROPCAP	0xc02c563a
#define FS_S_CROP	0x8014563c
#define FS_SCALERCAP	0xc00856c3
#define FS_S_SCALER	0x800456c4
#elif defined CHIP_T21 || defined CHIP_T30
_Static_assert(sizeof(struct fs_format) == 0x4c, "struct fs_format");
#define FS_S_FMT	0xc04c56c3
#define FS_G_FMT	0x404c56c4
#define FS_CHANGE_FMT	0xc04c56d6
#elif defined CHIP_T41
_Static_assert(sizeof(struct fs_format) == 0x74, "struct fs_format");
#define FS_S_FMT	0xc0745451
#define FS_G_FMT	0xc0745452
#elif defined CHIP_T40
_Static_assert(sizeof(struct fs_format) == 0x70, "struct fs_format");
#define FS_S_FMT	0xc0705451
#define FS_G_FMT	0xc0705452
#else
_Static_assert(sizeof(struct fs_format) == 0x70, "struct fs_format");
#define FS_S_FMT	0xc07056c3
#define FS_G_FMT	0x407056c4
#define FS_CHANGE_FMT	0xc07056d6	/* while the channel streams; T23's driver does not know it */
#endif
#if defined CHIP_T40 || defined CHIP_T41
#define FS_REQBUFS	0xc0145453
#define FS_QBUF		0xc0445455
#define FS_DQBUF	0xc0445456
#define FS_STREAMON	0xc0045457
#define FS_STREAMOFF	0xc0045458
#define FS_SET_BANKS	0xc0045459
#define FS_LISTEN	0xc004545a
#define FS_YUV_ALIGN	0xc004545b	/* T41: int width, height; 0, 1, 2: 8, 16, 32 */
#else
#define FS_REQBUFS	0xc0145608
#define FS_QBUF		0xc044560f
#define FS_DQBUF	0xc0445611	/* waits, without end while the channel streams */
#define FS_STREAMON	0x80045612
#define FS_STREAMOFF	0x80045613
#define FS_SET_BANKS	0x800456c5
#define FS_LISTEN	0x400456bf	/* waits for a frame, takes none */
#endif

/* T23, T41: /dev/misc-ivdc */
#define IVDC_GET_DIRECT	0xc004543f
#define IVDC_SET_PADDR	0xc0045441
#define IVDC_MEM_LINE	0xc0045442

/* T40, T41: /dev/mpsys_data gives frames to other processes, each of which maps the reserved memory. */
struct mpc_msg { uint32_t id, data, size, producer; };
#define MPC_SET_PRODUCER	0xc0044401	/* size of a frame's description */
#define MPC_SET_CONSUMER	0xc0044402
#define MPC_GET			0xc0044403
#define MPC_PUSH		0xc0044404	/* returns the number of processes that got it */
#define MPC_RELEASE		0xc0044405
#define MPC_WAIT_RELEASE	0xc0044406	/* waits until one of them is done */

/* T40, T41: /dev/i2d turns and mirrors a picture. */
struct i2d_arg {
	uint32_t width, height, pixfmt;
	uint32_t rotate, angle, flip, mirror;
	uint32_t src, r20, dst, r28;	/* physical addresses */
#ifdef CHIP_T41
	uint32_t src_stride[2], dst_stride[2], height_align;
#else
	uint32_t r2c[3];
#endif
};
#define I2D_RUN		0x2000446a
#endif
