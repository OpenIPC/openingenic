/* SPDX-License-Identifier: GPL-2.0 */
/*
 * For the ISP drivers that do V4L2's work themselves, in misc devices (T30; those of the later chips are made the same
 * way). They share two structures of V4L2 with user space. Both have grown in the kernel since, and with them the
 * numbers of the ioctls. Here they get the layout of Linux 3.10 again. Include this after all other headers.
 */
#ifndef __COMPAT_T10_H__
#define __COMPAT_T10_H__

#include <linux/version.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include <linux/videodev2.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-core.h>

/* without flags, ycbcr_enc, quantization and xfer_func at the end */
struct ingenic_v4l2_pix_format {
	__u32 width;
	__u32 height;
	__u32 pixelformat;
	__u32 field;
	__u32 bytesperline;
	__u32 sizeimage;
	__u32 colorspace;
	__u32 priv;
};
static_assert(sizeof(struct ingenic_v4l2_pix_format) == 32);
static_assert(offsetof(struct v4l2_pix_format, priv) == offsetof(struct ingenic_v4l2_pix_format, priv));
#define v4l2_pix_format ingenic_v4l2_pix_format

/* the time has 32 bits; this changes VIDIOC_QBUF, VIDIOC_DQBUF and VIDIOC_QUERYBUF too */
static_assert(sizeof(struct v4l2_buffer_time32) == 68);
#define v4l2_buffer v4l2_buffer_time32

/* in the vendor kernel's videodev2.h */
#ifndef VIDIOC_DEFAULT_CMD_LISTEN_BUF
#define VIDIOC_DEFAULT_CMD_LISTEN_BUF _IOR('V', BASE_VIDIOC_PRIVATE - 1, int)
#endif

#endif
#endif
