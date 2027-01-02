/* SPDX-License-Identifier: GPL-2.0 */
/*
 * What differs in V4L2, the media controller and videobuf2 between Linux 3.10 and the new kernels, for the ISP driver of
 * T10 and T20.
 */
#ifndef __TX_ISP_V4L2_H__
#define __TX_ISP_V4L2_H__

#include <linux/version.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-core.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#define TX_ISP_NEW_V4L2	1

#include <media/v4l2-fh.h>
#include <media/videobuf2-v4l2.h>

/* in the vendor kernel's videodev2.h */
#ifndef VIDIOC_DEFAULT_CMD_LISTEN_BUF
#define VIDIOC_DEFAULT_CMD_LISTEN_BUF	_IOR('V', BASE_VIDIOC_PRIVATE - 1, int)
#endif

#define VFL_TYPE_GRABBER	VFL_TYPE_VIDEO

typedef struct vb2_v4l2_buffer tx_isp_vb_t;
typedef __poll_t tx_isp_poll_t;
typedef refcount_t tx_isp_ref_t;
#define tx_isp_ref_init(r)	refcount_set(r, 1)
#define tx_isp_ref_put(r)	refcount_dec_and_test(r)
#define tx_isp_ref_read(r)	refcount_read(r)

static inline struct vb2_buffer *tx_isp_vb2(tx_isp_vb_t *vb)
{
	return &vb->vb2_buf;
}

static inline tx_isp_vb_t *tx_isp_from_vb2(struct vb2_buffer *vb)
{
	return to_vb2_v4l2_buffer(vb);
}

static inline unsigned int tx_isp_vb_memory(struct vb2_buffer *vb)
{
	return vb->memory;
}

static inline void tx_isp_vb_stamp(tx_isp_vb_t *vb, unsigned int *frames)
{
	vb->vb2_buf.timestamp = ktime_get_raw_ns();
	vb->sequence = (*frames)++;
}

static inline int tx_isp_entity_init(struct media_entity *me, u16 num, struct media_pad *pads, u32 function)
{
	me->function = function;
	return media_entity_pads_init(me, num, pads);
}

#define media_entity_create_link	media_create_pad_link

/* the controls of the core, which are no operation of a subdevice any more */
#define tx_isp_core_ctrl(sd, op, ctrl)	isp_core_ops_##op(sd, ctrl)

/* now the core takes the lock of the graph itself when a subdevice is registered */
#define tx_isp_graph_lock(mdev)
#define tx_isp_graph_unlock(mdev)
#define tx_isp_media_init(mdev)		media_device_init(mdev)
#define tx_isp_media_cleanup(mdev)	media_device_cleanup(mdev)

/* a subdevice's s_stream without the checks of the core: the driver also turns off a part that did not turn on */
static inline int tx_isp_s_stream(struct v4l2_subdev *sd, int enable)
{
	if (!sd)
		return -ENODEV;
	if (!sd->ops->video || !sd->ops->video->s_stream)
		return -ENOIOCTLCMD;
	return sd->ops->video->s_stream(sd, enable);
}

#else
#define TX_ISP_NEW_V4L2	0

typedef struct vb2_buffer tx_isp_vb_t;
typedef unsigned int tx_isp_poll_t;
typedef atomic_t tx_isp_ref_t;
#define tx_isp_ref_init(r)	atomic_inc(r)
#define tx_isp_ref_put(r)	atomic_dec_and_test(r)
#define tx_isp_ref_read(r)	atomic_read(r)

static inline void vm_flags_set(struct vm_area_struct *vma, unsigned long flags)
{
	vma->vm_flags |= flags;
}

static inline struct vb2_buffer *tx_isp_vb2(tx_isp_vb_t *vb)
{
	return vb;
}

static inline tx_isp_vb_t *tx_isp_from_vb2(struct vb2_buffer *vb)
{
	return vb;
}

static inline unsigned int tx_isp_vb_memory(struct vb2_buffer *vb)
{
	return vb->v4l2_buf.memory;
}

static inline void tx_isp_vb_stamp(tx_isp_vb_t *vb, unsigned int *frames)
{
	struct timespec ts;
	getrawmonotonic(&ts);

	vb->v4l2_buf.timestamp.tv_sec = ts.tv_sec;
	vb->v4l2_buf.timestamp.tv_usec = ts.tv_nsec / 1000;
	vb->v4l2_buf.sequence = (*frames)++;
}

#define tx_isp_graph_lock(mdev)			mutex_lock(&(mdev)->graph_mutex)
#define tx_isp_graph_unlock(mdev)		mutex_unlock(&(mdev)->graph_mutex)
#define tx_isp_media_init(mdev)
#define tx_isp_media_cleanup(mdev)
#define tx_isp_entity_init(me, num, pads, function)	media_entity_init(me, num, pads, 0)
#define tx_isp_core_ctrl(sd, op, ctrl)		v4l2_subdev_call(sd, core, op, ctrl)
#define tx_isp_s_stream(sd, enable)		v4l2_subdev_call(sd, video, s_stream, enable)
#endif

#endif /* __TX_ISP_V4L2_H__ */
