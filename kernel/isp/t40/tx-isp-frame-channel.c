/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Video Class definitions of Tomahawk series SoC.
 *
 * Copyright 2017, <xianghui.shen@ingenic.com>
 *
 * This program is licensed "as is" without any
 * warranty of any kind, whether express or implied.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/version.h>
#include <linux/types.h>
#include <linux/errno.h>
#include <linux/err.h>
#include <linux/bug.h>
#include <linux/io.h>
#include <linux/interrupt.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/syscalls.h>
#include <linux/fs.h>
#include <linux/sched.h>
#include <linux/wait.h>
#include <asm/addrspace.h>

#include <txx-funcs.h>
#include "tx-isp-frame-channel.h"
#include "tx-isp-core.h"

extern unsigned int isp_err3;
void dump_msca_regs(void);

#define TISP_BUFFER_MASK_FLAGS	(TISP_BUF_FLAG_MAPPED | TISP_BUF_FLAG_QUEUED | \
				 TISP_BUF_FLAG_DONE | TISP_BUF_FLAG_ERROR | \
				 TISP_BUF_FLAG_PREPARED | \
				 TISP_BUF_FLAG_TIMESTAMP_MASK)

/*
 * Pre-dequeue, for low latency: with the module parameter
 * isp_ch0_pre_dequeue_time set, the ISP core announces channel 0's buffer that
 * long after the frame start, and it goes to userspace while the ISP is still
 * writing it.  tisp_buffer.reserved then holds the lines done so far << 16 | 1.
 * The frame's own interrupt, later, only checks that the two came in turn.
 */
struct frame_channel_pre_queue pre_queue_attr;

/* the time in use: isp_ch0_pre_dequeue_time as it was at first, or a later ioctl's */
static int *fs_isp_ch0_pdtime;

/* a frame's first word until the ISP writes it */
#define PRE_DEQUEUE_MAGIC	0x12345678

static bool frame_channel_pre_dequeue(struct tx_isp_frame_channel *chan)
{
	return isp_ch0_pre_dequeue_time && chan->index == 0;
}

/* returns true when the queue's first buffer is to be dequeued now */
static bool frame_channel_pre_dequeue_event(struct tx_isp_frame_channel *chan, struct frame_channel_buffer *buf)
{
	struct frame_channel_pre_queue *pre = &pre_queue_attr;
	struct fs_vb2_queue *q = &chan->vbq;
	struct fs_vb2_buffer *vb;
	unsigned int lines;

	if (!buf->pre_dequeue) {
		if (pre->vb.buf.m.userptr != buf->addr)
			ISP_WARNING("WARN: ch0 frame interrupt time ahead of pre dequeue time, userptr = 0x%lx, bufaddr = 0x%x\n",
				    pre->vb.buf.m.userptr, buf->addr);
		if (pre->intc_ahead)
			ISP_ERROR("ERROR: Do not have prequeue event between two interrupts!!!\n");
		if (pre->pending) {
			pre->pending = false;
		} else {
			ISP_WARNING("WARN: ch0 frame interrupt time ahead of pre dequeue time\n");
			pre->intc_ahead = true;
			pre->ahead_cnt++;
			pre->intc_cnt++;
		}
		return false;
	}

	if (list_empty(&q->queued_list)) {
		pre->drop++;
		return false;
	}

	/* the counters start again with each frame, too */
	memset(pre, 0, sizeof(*pre));
	lines = buf->lines & 0xffff;
	if (lines == chan->fmt.pix.height || lines == 0)
		ISP_WARNING("WARNING: predequeue event hanppened after that max/0 lines, but before dmadone interrupt, lines = %d\n", lines);
	vb = list_first_entry(&q->queued_list, struct fs_vb2_buffer, queued_entry);
	vb->buf.reserved = lines << 16 | 1;
	pre->vb = *vb;
	pre->pending = true;
	pre->cnt++;
	isp_ch0_pre_dequeue_time = *fs_isp_ch0_pdtime;
	return true;
}

/* the queue's first buffer is done; @sequence is its frame's number */
static void frame_channel_first_done(struct tx_isp_frame_channel *chan, unsigned int sequence)
{
	struct fs_vb2_queue *q = &chan->vbq;
	struct fs_vb2_buffer *vb = NULL;
	struct timespec ts;

	if (!list_empty(&q->queued_list))
		vb = list_first_entry(&q->queued_list, struct fs_vb2_buffer, queued_entry);
	if (!vb || vb->state != FS_VB2_BUF_STATE_ACTIVE) {
		ISP_WARNING("warnning: %s, %d vb = %p, buf = 0x%lx, state = %d\n",
			    __func__, __LINE__, vb, vb ? vb->buf.m.userptr : 0, vb ? vb->state : -1);
		dump_msca_regs();
		chan->losed_frames++;
		return;
	}

	vb->buf_state = 102;
	vb->dqcnt++;
	private_getrawmonotonic(&ts);
	vb->buf.timestamp.tv_sec = ts.tv_sec;
	vb->buf.timestamp.tv_usec = ts.tv_nsec / 1000;
	vb->buf.sequence = sequence;
	if (!frame_channel_pre_dequeue(chan))
		vb->buf.reserved &= 0xffff0000;
	vb->state = FS_VB2_BUF_STATE_DONE;
	list_add_tail(&vb->done_entry, &q->done_list);
	q->done_count++;
	list_del(&vb->queued_entry);
	q->queued_count--;

	/* Inform any processes that may be waiting for buffers */
	private_wake_up(&q->done_wq);
	private_complete(&chan->comp);
	chan->out_frames = sequence;
}

/*
 * The ISP core is done with @arg.  The buffers queued before it are done too:
 * their interrupts were lost.
 */
static int frame_channel_buffer_done(struct tx_isp_frame_channel *chan, void *arg)
{
	struct frame_channel_buffer *buf = arg;
	struct fs_vb2_queue *q = &chan->vbq;
	struct fs_vb2_buffer *pos;
	unsigned int idx = 0, i;
	unsigned long flags = 0;
	bool found = false;

	if (buf == NULL) {
		ISP_WARNING("error: %s, %d buf == NULL\n", __func__, __LINE__);
		dump_msca_regs();
		return 0;
	}

	private_spin_lock_irqsave(&chan->slock, flags);
	if (frame_channel_pre_dequeue(chan)) {
		if (!frame_channel_pre_dequeue_event(chan, buf))
			goto unlock;
		found = true;
	} else {
		list_for_each_entry(pos, &q->queued_list, queued_entry) {
			if (pos->buf.m.userptr == buf->addr) {
				pos->buf_state = 101;
				found = true;
				break;
			}
			idx++;
		}
		if (idx) {
			ISP_WARNING("mscaler: index = %d, buffer idx = %d\n", chan->index, idx);
			list_for_each_entry(pos, &q->queued_list, queued_entry)
				ISP_WARNING("buflist:0x%08lx\n", pos->buf.m.userptr);
			ISP_WARNING("buf get:0x%08x isp_index = %d\n", buf->addr, buf->lines);
			dump_msca_regs();
		}
	}

	if (found) {
		for (i = 0; i <= idx; i++)
			frame_channel_first_done(chan, buf->lines - idx + i);
	} else {
		ISP_WARNING("vb is null, buf get:0x%08x lastaddr = 0x%08x idx=%d isp_index = %d\n",
			    buf->addr, chan->last_addr, idx, buf->lines);
		isp_err3++;
	}
	chan->last_addr = buf->addr;
unlock:
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return 0;
}

static int frame_chan_event(struct tx_isp_subdev_pad *pad, unsigned int event, void *arg)
{
	int ret = 0;
	struct tx_isp_subdev *sd = NULL;
	struct tx_isp_frame_sources *fs = NULL;
	struct tx_isp_frame_channel *chan = NULL;

	if(IS_ERR_OR_NULL(pad))
		return -EINVAL;

	sd = pad->sd;
	fs = sd_to_frame_sources(sd);
	chan = &(fs->chans[pad->index]);

	switch(event){
		case TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER:
			ret = frame_channel_buffer_done(chan, arg);
				break;
		default:
			break;
	}
	return ret;
}


static inline void frame_imagefmt_to_tisp_format(struct frame_image_format *fmt, struct tisp_format *vfmt)
{
	if(IS_ERR_OR_NULL(fmt) || IS_ERR_OR_NULL(vfmt))
		return;
	vfmt->type = fmt->type;
	memcpy(&vfmt->fmt, &fmt->pix, sizeof(fmt->pix));
}


static long frame_channel_vidioc_set_fmt(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	struct frame_image_format fmt;
	long ret = 0;
	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	ret = private_copy_from_user(&fmt, (void __user *)arg, sizeof(fmt));
	if(ret){
		ISP_ERROR("Failed to copy from user\n");
		return -ENOMEM;
	}

	if(fmt.type != TISP_BUF_TYPE_VIDEO_CAPTURE){
		ISP_ERROR("The frame type is invalid!\n");
		return -EINVAL;
	}

	if (fmt.pix.field == TISP_FIELD_ANY)
		fmt.pix.field = TISP_FIELD_INTERLACED;
	else if (TISP_FIELD_INTERLACED != fmt.pix.field){
		ISP_ERROR("The field is invalid!\n");
		return -EINVAL;
	}

	if(fmt.pix.colorspace != TISP_COLORSPACE_SRGB){
		ISP_ERROR("The colorspace is invalid!\n");
		return -EINVAL;
	}

	ret = tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_SET_FMT, &fmt);
	if(ret && ret != -ENOIOCTLCMD){
		ISP_ERROR("Failed to set fmt to frame chan%d!\n", chan->index);
		return ret;
	};

	ret = private_copy_to_user((void __user *)arg, &fmt, sizeof(fmt));
	if(ret){
		ISP_ERROR("Failed to copy to user\n");
		return -ENOMEM;
	}

	chan->fmt = fmt;

	return 0;
}


static long frame_channel_vidioc_get_fmt(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	struct frame_image_format fmt;
	long ret = 0;

	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	ret = private_copy_from_user(&fmt, (void __user *)arg, sizeof(fmt));
	if(ret){
		ISP_ERROR("Failed to copy from user\n");
		return -ENOMEM;
	}

	ret = tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_GET_FMT, &fmt);
	if(ret && ret != -ENOIOCTLCMD){
		ISP_ERROR("Failed to set fmt to frame chan%d!\n", chan->index);
		return ret;
	};

	fmt.pix.colorspace = TISP_COLORSPACE_SRGB;
	fmt.pix.field = TISP_FIELD_INTERLACED;
	fmt.type = TISP_BUF_TYPE_VIDEO_CAPTURE;

	ret = private_copy_to_user((void __user *)arg, &fmt, sizeof(fmt));
	if(ret){
		ISP_ERROR("Failed to copy to user\n");
		return -ENOMEM;
	}
	chan->fmt = fmt;

	return 0;
}


/**
 * __fill_tisp_buffer() - fill in a struct tisp_buffer with information to be
 * returned to userspace
 */
static void __fill_tisp_buffer(struct fs_vb2_buffer *vb, struct tisp_buffer *b)
{
	struct fs_vb2_queue *q = vb->vb2_queue;

	/* Copy back data such as timestamp, flags, etc. */
	memcpy(b, &vb->buf, offsetof(struct tisp_buffer, m));
	b->reserved2 = vb->buf.reserved2;
	b->reserved = vb->buf.reserved;

	/*
	 * Clear any buffer state related flags.
	 */
	b->flags &= ~TISP_BUFFER_MASK_FLAGS;
	b->flags |= q->timestamp_type;

	switch (vb->state) {
	case FS_VB2_BUF_STATE_QUEUED:
	case FS_VB2_BUF_STATE_ACTIVE:
		b->flags |= TISP_BUF_FLAG_QUEUED;
		break;
	case FS_VB2_BUF_STATE_ERROR:
		b->flags |= TISP_BUF_FLAG_ERROR;
		/* fall through */
	case FS_VB2_BUF_STATE_DONE:
		b->flags |= TISP_BUF_FLAG_DONE;
		break;
	case FS_VB2_BUF_STATE_DEQUEUED:
	default:
		/* nothing */
		break;
	}
}

/**
 * __fill_vb2_buffer() - fill a vb2_buffer with information provided in a
 * tisp_buffer by the userspace. The caller has already verified that struct
 * tisp_buffer has a valid number of planes.
 */
static inline void __fill_vb2_buffer(struct fs_vb2_buffer *vb, const struct tisp_buffer *b)
{
	vb->buf.m.userptr = b->m.userptr;
	vb->buf.length	= b->length;
	vb->buf.field = b->field;
	vb->buf.timestamp = b->timestamp;
	vb->buf.flags = b->flags & ~TISP_BUFFER_MASK_FLAGS;
}


/**
 * __vb2_queue_alloc() - allocate videobuf buffer structures
 * video buffer memory for all buffers on the queue and initializes the
 * queue
 *
 * Returns the number of buffers successfully allocated.
 */
static int __vb2_queue_alloc(struct fs_vb2_queue *q, unsigned int num_buffers)
{
	unsigned int buffer;
	struct fs_vb2_buffer *vb;

	for (buffer = 0; buffer < num_buffers; ++buffer) {
		/* Allocate videobuf buffer structures */
		vb = private_kmalloc(q->buf_struct_size, GFP_KERNEL);
		if (!vb) {
			ISP_ERROR("Memory alloc for buffer struct failed\n");
			break;
		}
		memset(vb, 0, q->buf_struct_size);

		vb->state = FS_VB2_BUF_STATE_DEQUEUED;
		vb->vb2_queue = q;
		vb->buf.index = q->num_buffers + buffer;
		vb->buf.type = q->type;
		vb->buf.memory = q->memory;

		q->bufs[q->num_buffers + buffer] = vb;
	}

	ISP_INFO("Allocated %d buffers!\n",buffer);

	return buffer;
}


/**
 * __vb2_queue_free() - free buffers at the end of the queue - video memory and
 * related information, if no buffers are left return the queue to an
 * uninitialized state. Might be called even if the queue has already been freed.
 */
static void __vb2_queue_free(struct fs_vb2_queue *q, unsigned int buffers)
{
	struct tx_isp_frame_channel *chan = vbq_to_frame_chan(q);
	unsigned long flags = 0;
	unsigned int buffer;

	/* nothing may find a buffer in the lists once it is freed */
	private_spin_lock_irqsave(&chan->slock, flags);
	INIT_LIST_HEAD(&q->queued_list);
	INIT_LIST_HEAD(&q->done_list);
	private_spin_unlock_irqrestore(&chan->slock, flags);
	tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER, NULL);

	/* Free videobuf buffers */
	for (buffer = q->num_buffers - buffers; buffer < q->num_buffers;
	     ++buffer) {
		private_kfree(q->bufs[buffer]);
		q->bufs[buffer] = NULL;
	}

	q->num_buffers -= buffers;
}


/**
 * __reqbufs() - Initiate streaming
 * @q:		videobuf2 queue
 * @req:	struct passed from userspace to vidioc_reqbufs handler in driver
 *
 * Should be called from vidioc_reqbufs ioctl handler of a driver.
 * This function:
 * 1) verifies streaming parameters passed from the userspace,
 * 2) sets up the queue,
 * 3) negotiates number of buffers and planes per buffer with the driver
 *    to be used during streaming,
 * 4) allocates internal buffer structures (struct vb2_buffer), according to
 *    the agreed parameters,
 * 5) for MMAP memory type, allocates actual video memory, using the
 *    memory handling/allocation routines provided during queue initialization
 *
 * If req->count is 0, all the memory will be freed instead.
 * If the queue has been allocated previously (by a previous vb2_reqbufs) call
 * and the queue is not busy, memory will be reallocated.
 *
 * The return values from this function are intended to be directly returned
 * from vidioc_reqbufs handler in driver.
 */
static int frame_channel_reqbufs(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	struct fs_vb2_queue *q = NULL;
	struct tisp_requestbuffers req;
	unsigned int num_buffers, allocated_buffers;
	int ret;

	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	if(IS_ERR_OR_NULL((void*)arg)){
		ISP_ERROR("The parameter from user is invalid!\n");
		return -EINVAL;
	}

	ret = private_copy_from_user(&req, (void __user *)arg, sizeof(req));
	if(ret){
		ISP_ERROR("Failed to copy from user\n");
		return -ENOMEM;
	}

	q = &chan->vbq;

	if (q->streaming) {
		ISP_ERROR("reqbufs: streaming active\n");
		return -EBUSY;
	}

	if (req.count == 0 || q->num_buffers != 0 || q->memory != req.memory) {

		__vb2_queue_free(q, q->num_buffers);

		/*
		 * In case of REQBUFS(0) return immediately without calling
		 * driver's queue_setup() callback and allocating resources.
		 */
		if (req.count == 0)
			return 0;
	}

	if(q->memory != req.memory){
		ISP_ERROR("reqbufs: the memory type isn't userptr!\n");
		return -EINVAL;
	}

	/*
	 * Make sure the requested values and current defaults are sane.
	 */
	num_buffers = min_t(unsigned int, req.count, ISP_VIDEO_MAX_FRAME);
	/* Finally, allocate buffers and video memory */
	ret = __vb2_queue_alloc(q, num_buffers);
	if (ret == 0) {
		ISP_ERROR("Memory allocation failed\n");
		return -ENOMEM;
	}

	allocated_buffers = ret;

	/*
	 * Check if driver can handle the allocated number of buffers.
	 */
	if (allocated_buffers < num_buffers) {
		q->num_buffers += allocated_buffers;
		__vb2_queue_free(q, allocated_buffers);
		ISP_ERROR("Can't allocation %d buffers!\n", num_buffers);
		return -ENOMEM;
	}

	q->num_buffers = allocated_buffers;
	req.count = allocated_buffers;

	ret = tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_SET_BANKS, &allocated_buffers);
	if (ret && ret != -ENOIOCTLCMD) {
		ISP_ERROR("streamon: driver refused to start streaming\n");
		return ret;
	}
	ret = private_copy_to_user((void __user *)arg, &req, sizeof(req));
	if(ret){
		ISP_ERROR("Failed to copy to user\n");
		return -ENOMEM;
	}

	frame_imagefmt_to_tisp_format(&chan->fmt, &q->format);
	return 0;
}


static int __buf_prepare(struct fs_vb2_buffer *vb, const struct tisp_buffer *b)
{
	struct frame_channel_video_buffer *buf = vb_to_video_buffer(vb);
	dma_addr_t addr = 0;

	__fill_vb2_buffer(vb, b);

	addr = (dma_addr_t)vb->buf.m.userptr;

	dma_sync_single_for_device(NULL, addr, vb->buf.length, DMA_FROM_DEVICE);
	if (frame_channel_pre_dequeue(vbq_to_frame_chan(vb->vb2_queue)))
		__raw_writel(PRE_DEQUEUE_MAGIC, (void __iomem *)CKSEG1ADDR(addr));

	buf->buf.addr = (unsigned int)addr;
	INIT_LIST_HEAD(&buf->buf.entry);

	vb->state = FS_VB2_BUF_STATE_PREPARED;
	vb->buf_state = 2;

	return 0;
}

/*
 * The first buffer that the driver does not have yet.  A frame's interrupt takes
 * those it has off the list, on the other CPU, too: the list can't be walked
 * without the lock.
 */
static struct fs_vb2_buffer *__next_queued_buffer(struct tx_isp_frame_channel *chan)
{
	struct fs_vb2_buffer *pos, *vb = NULL;
	unsigned long flags = 0;

	private_spin_lock_irqsave(&chan->slock, flags);
	list_for_each_entry(pos, &chan->vbq.queued_list, queued_entry) {
		if (pos->state == FS_VB2_BUF_STATE_QUEUED) {
			vb = pos;
			break;
		}
	}
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return vb;
}

/**
 * __enqueue_in_driver() - enqueue a vb2_buffer in driver for processing
 */
static int __enqueue_in_driver(struct fs_vb2_buffer *vb)
{
	struct fs_vb2_queue *q = vb->vb2_queue;
	struct frame_channel_video_buffer *buffer = vb_to_video_buffer(vb);
	struct tx_isp_frame_channel *chan = vbq_to_frame_chan(q);
	int ret = 0;

	vb->state = FS_VB2_BUF_STATE_ACTIVE;
	vb->buf_state = 3;

	ret = tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_QUEUE_BUFFER, &buffer->buf);
	if(ret && ret != -ENOIOCTLCMD){
		ISP_ERROR("Failed to qbuf to driver; chan%d!\n", chan->index);
		return ret;
	};
	return 0;
}

/*
 * The driver did not take the buffer: it is the user's again.  This error was
 * ignored, and the buffer stayed queued for ever.  False if a later frame's
 * interrupt has finished it all the same.
 */
static bool __unqueue_buffer(struct tx_isp_frame_channel *chan, struct fs_vb2_buffer *vb)
{
	struct fs_vb2_queue *q = &chan->vbq;
	unsigned long flags = 0;
	bool queued;

	private_spin_lock_irqsave(&chan->slock, flags);
	queued = vb->state == FS_VB2_BUF_STATE_ACTIVE;
	if (queued) {
		list_del(&vb->queued_entry);
		q->queued_count--;
		vb->state = FS_VB2_BUF_STATE_DEQUEUED;
	}
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return queued;
}

/**
 * frame_channel_vb2_qbuf() - Queue a buffer from userspace
 * @q:		videobuf2 queue
 * @buf:		buffer structure passed from userspace to vidioc_qbuf handler
 *		in driver
 *
 * Should be called from vidioc_qbuf ioctl handler of a driver.
 * This function:
 * 1) verifies the passed buffer,
 * 2) if necessary, calls buf_prepare callback in the driver (if provided), in
 *    which driver-specific buffer initialization can be performed,
 * 3) if streaming is on, queues the buffer in driver by the means of buf_queue
 *    callback for processing.
 *
 * The return values from this function are intended to be directly returned
 * from vidioc_qbuf handler in driver.
 */
static int frame_channel_vb2_qbuf(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	struct fs_vb2_queue *q = NULL;
	struct fs_vb2_buffer *vb;
	struct tisp_buffer buf;
	unsigned long flags = 0;
	int ret = 0;

	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	if(IS_ERR_OR_NULL((void*)arg)){
		ISP_ERROR("The parameter from user is invalid!\n");
		return -EINVAL;
	}

	ret = private_copy_from_user(&buf, (void __user *)arg, sizeof(buf));
	if(ret){
		ISP_ERROR("Failed to copy from user\n");
		return -ENOMEM;
	}
	chan->qbuf_calls++;

	q = &chan->vbq;
	if (buf.type != q->type) {
		ISP_ERROR("qbuf: invalid buffer type\n");
		ret = -EINVAL;
		goto unlock;
	}

	if (buf.index >= q->num_buffers) {
		ISP_ERROR("qbuf: buffer index(%d) out of range(%d) \n", buf.index, q->num_buffers);
		ret = -EINVAL;
		goto unlock;
	}

	vb = q->bufs[buf.index];
	if (NULL == vb) {
		/* Should never happen */
		ISP_ERROR("qbuf: buffer is NULL\n");
		ret = -EINVAL;
		goto unlock;
	}

	vb->buf_state = 1;
	if (buf.memory != q->memory) {
		ISP_ERROR("qbuf: invalid memory type\n");
		ret = -EINVAL;
		goto unlock;
	}

	if(buf.length != q->format.fmt.pix.sizeimage)
	{
		ISP_ERROR("qbuf: invalid memory size, length = %d sizeimage = %d\n", buf.length, q->format.fmt.pix.sizeimage);
		ret = -EINVAL;
		goto unlock;
	}

	if(vb->state != FS_VB2_BUF_STATE_DEQUEUED)
	{
		ISP_ERROR("qbuf: buffer already in use\n");
		ret = -EINVAL;
		goto unlock;
	}

	__buf_prepare(vb, &buf);

	/*
	 * Add to the queued buffers list, a buffer will stay on it until
	 * dequeued in dqbuf.
	 */
	private_spin_lock_irqsave(&chan->slock, flags);
	list_add_tail(&vb->queued_entry, &q->queued_list);
	vb->state = FS_VB2_BUF_STATE_QUEUED;
	q->queued_count++;
	private_spin_unlock_irqrestore(&chan->slock, flags);

	/*
	 * If already streaming, give the buffer to driver for processing.
	 * If not, the buffer will be given to driver on next streamon.
	 */
	if (q->streaming) {
		ret = __enqueue_in_driver(vb);
		if (ret && __unqueue_buffer(chan, vb))
			goto unlock;
	}
	vb->buf_state = 30;

	/* Fill buffer information for the userspace */
	__fill_tisp_buffer(vb, &buf);

	ret = private_copy_to_user((void __user *)arg, &buf, sizeof(buf));
	if(ret){
		ISP_ERROR("Failed to copy to user\n");
		return -ENOMEM;
	}
unlock:
	return ret;
}


/**
 * __vb2_get_done_vb() - wait for a buffer ready for dequeuing, and take it
 *
 * A signal does not end the wait, unless it kills the process: libimp does not
 * expect that.  DQBUF does not have the queue's mutex, so another client may
 * free the buffer once the lock is gone: what the user gets is copied before.
 */
static int __vb2_get_done_vb(struct fs_vb2_queue *q, struct tisp_buffer *b)
{
	struct tx_isp_frame_channel *chan = vbq_to_frame_chan(q);
	struct fs_vb2_buffer *vb;
	unsigned long flags = 0;

	for (;;) {
		if (!q->streaming) {
			ISP_ERROR("Streaming off, will not wait for buffers\n");
			return -EINVAL;
		}

		private_spin_lock_irqsave(&chan->slock, flags);
		if (!list_empty(&q->done_list)) {
			vb = list_first_entry(&q->done_list, struct fs_vb2_buffer, done_entry);
			list_del(&vb->done_entry);
			q->done_count--;
			__fill_tisp_buffer(vb, b);
			vb->state = FS_VB2_BUF_STATE_DEQUEUED;
			private_spin_unlock_irqrestore(&chan->slock, flags);
			return 0;
		}
		private_spin_unlock_irqrestore(&chan->slock, flags);

		if (wait_event_killable(q->done_wq, !list_empty(&q->done_list) || !q->streaming))
			return -EINTR;
	}
}

/**
 * vb2_dqbuf() - Dequeue a buffer to the userspace
 * @q:		videobuf2 queue
 * @b:		buffer structure passed from userspace to vidioc_dqbuf handler
 *		in driver
 * @nonblocking: if true, this call will not sleep waiting for a buffer if no
 *		 buffers ready for dequeuing are present. Normally the driver
 *		 would be passing (file->f_flags & O_NONBLOCK) here
 *
 * Should be called from vidioc_dqbuf ioctl handler of a driver.
 * This function:
 * 1) verifies the passed buffer,
 * 2) calls buf_finish callback in the driver (if provided), in which
 *    driver can perform any additional operations that may be required before
 *    returning the buffer to userspace, such as cache sync,
 * 3) the buffer struct members are filled with relevant information for
 *    the userspace.
 *
 * The return values from this function are intended to be directly returned
 * from vidioc_dqbuf handler in driver.
 */
static int frame_channel_vb2_dqbuf(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	struct fs_vb2_queue *q = NULL;
	struct tisp_buffer buf;
	int ret = 0;

	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	if(IS_ERR_OR_NULL((void*)arg)){
		ISP_ERROR("The parameter from user is invalid!\n");
		return -EINVAL;
	}

	chan->dqbuf_calls++;
	ret = private_copy_from_user(&buf, (void __user *)arg, sizeof(buf));
	if(ret){
		ISP_ERROR("Failed to copy from user\n");
		return -ENOMEM;
	}

	q = &chan->vbq;
	if (buf.type != q->type) {
		ISP_ERROR("dqbuf: invalid buffer type\n");
		return -EINVAL;
	}

	/* Fill buffer information for the userspace */
	ret = __vb2_get_done_vb(q, &buf);
	if (ret < 0)
		return ret;

	ret = private_copy_to_user((void __user *)arg, &buf, sizeof(buf));
	if(ret){
		ISP_ERROR("Failed to copy to user\n");
		return -ENOMEM;
	}

	return 0;
}

/**
 * vb2_querybuf() - query video buffer information
 * @q:		videobuf queue
 * @b:		buffer struct passed from userspace to vidioc_querybuf handler
 *		in driver
 *
 * Should be called from vidioc_querybuf ioctl handler in driver.
 * This function will verify the passed tisp_buffer structure and fill the
 * relevant information for the userspace.
 *
 * The return values from this function are intended to be directly returned
 * from vidioc_querybuf handler in driver.
 */
static long frame_channel_vb2_querybuf(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	struct fs_vb2_queue *q = NULL;
	struct fs_vb2_buffer *vb;
	struct tisp_buffer buf;
	long ret = 0;

	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	if(IS_ERR_OR_NULL((void*)arg)){
		ISP_ERROR("The parameter from user is invalid!\n");
		return -EINVAL;
	}

	ret = private_copy_from_user(&buf, (void __user *)arg, sizeof(buf));
	if(ret){
		ISP_ERROR("Failed to copy from user\n");
		return -ENOMEM;
	}

	q = &chan->vbq;
	if (buf.type != q->type) {
		ISP_ERROR("dqbuf: invalid buffer type\n");
		return -EINVAL;
	}

	if (buf.index >= q->num_buffers) {
		ISP_ERROR("querybuf: buffer index out of range\n");
		return -EINVAL;
	}
	vb = q->bufs[buf.index];
	__fill_tisp_buffer(vb, &buf);

	ret = private_copy_to_user((void __user *)arg, &buf, sizeof(buf));
	if(ret){
		ISP_ERROR("Failed to copy to user\n");
		return -ENOMEM;
	}
	return ret;
}

/**
 * __vb2_queue_cancel() - cancel and stop (pause) streaming
 *
 * Removes all queued buffers from driver's queue and all buffers queued by
 * userspace from videobuf's queue. Returns to state after reqbufs.
 */
static void __vb2_queue_cancel(struct fs_vb2_queue *q)
{
	struct tx_isp_frame_channel *chan = vbq_to_frame_chan(q);
	unsigned long flags = 0;
	unsigned int i;

	if(IS_ERR_OR_NULL(q)){
		return;
	}

	/*
	 * Tell driver to stop all transactions and release all queued
	 * buffers.
	 */
	if (q->streaming)
		tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_STREAM_OFF, NULL);

	q->streaming = 0;

	/*
	 * Remove all buffers from videobuf's list and the done list; userspace
	 * will not receive any buffers it has not already dequeued before
	 * initiating cancel.
	 */
	private_spin_lock_irqsave(&chan->slock, flags);
	INIT_LIST_HEAD(&q->queued_list);
	INIT_LIST_HEAD(&q->done_list);
	q->queued_count = 0;
	q->done_count = 0;
	private_spin_unlock_irqrestore(&chan->slock, flags);
	tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER, NULL);
	private_wake_up_all(&q->done_wq);

	/*
	 * Reinitialize all buffers for next use.
	 */
	for (i = 0; i < q->num_buffers; ++i)
		q->bufs[i]->state = FS_VB2_BUF_STATE_DEQUEUED;
}


/*
 * vb2_streamon - start streaming
 * @q:		videobuf2 queue
 * @type:	type argument passed from userspace to vidioc_streamon handler
 *
 * Should be called from vidioc_streamon handler of a driver.
 * This function:
 * 1) verifies current state
 * 2) passes any previously queued buffers to the driver and starts streaming
 *
 * The return values from this function are intended to be directly returned
 * from vidioc_streamon handler in the driver.
 */
static int frame_channel_vb2_streamon(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	struct fs_vb2_queue *q = NULL;
	struct fs_vb2_buffer *vb;
	enum tisp_buf_type type;
	int ret = 0;

	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	if(chan->state != TX_ISP_MODULE_INIT){
		ISP_ERROR("The state of frame channel%d is invalid(%d)!\n", chan->index, chan->state);
		return -EPERM;
	}

	if(IS_ERR_OR_NULL((void*)arg)){
		ISP_ERROR("The parameter from user is invalid!\n");
		return -EINVAL;
	}

	ret = private_copy_from_user(&type, (void __user *)arg, sizeof(type));
	if(ret){
		ISP_ERROR("Failed to copy from user\n");
		return -ENOMEM;
	}

	q = &chan->vbq;
	if (type != q->type) {
		ISP_ERROR("streamon: invalid stream type\n");
		return -EINVAL;
	}

	if (q->streaming) {
		ISP_ERROR("streamon: already streaming\n");
		return -EBUSY;
	}

	/*
	 * If any buffers were queued before streamon,
	 * we can now pass them to driver for processing.
	 */
	while ((vb = __next_queued_buffer(chan))) {
		ret = __enqueue_in_driver(vb);
		if (ret) {
			/* was ignored; as if the driver refused to start, below */
			__vb2_queue_cancel(q);
			return ret;
		}
	}

	/*
	 * Let driver notice that streaming state has been enabled.
	 */
	q->streaming = 1;
	ret = tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_STREAM_ON, NULL);
	if (ret && ret != -ENOIOCTLCMD) {
		ISP_ERROR("streamon: driver refused to start streaming\n");
		q->streaming = 0;
		__vb2_queue_cancel(q);
		return ret;
	}

	chan->state = TX_ISP_MODULE_RUNNING;
	ISP_INFO("Streamon successful\n");
	return 0;
}

/**
 * vb2_streamoff - stop streaming
 * @q:		videobuf2 queue
 * @type:	type argument passed from userspace to vidioc_streamoff handler
 *
 * Should be called from vidioc_streamoff handler of a driver.
 * This function:
 * 1) verifies current state,
 * 2) stop streaming and dequeues any queued buffers, including those previously
 *    passed to the driver (after waiting for the driver to finish).
 *
 * This call can be used for pausing playback.
 * The return values from this function are intended to be directly returned
 * from vidioc_streamoff handler in the driver
 */
static int __frame_channel_vb2_streamoff(struct tx_isp_frame_channel *chan, enum tisp_buf_type type)
{
	struct fs_vb2_queue *q = &chan->vbq;
	int i;

	if (type != q->type) {
		ISP_ERROR("streamon: invalid stream type\n");
		return -EINVAL;
	}

	if (!q->streaming) {
		ISP_WARNING("streamoff: not streaming\n");
		return -EINVAL;
	}

	/* let the ISP finish the queued buffers, for 2.1 s at most */
	for (i = 0; i < 21 && ACCESS_ONCE(q->done_count) < q->num_buffers; i++) {
		private_msleep(100);
		if (i == 0)
			printk("wait stop  q->num_buffers=%d q->done_count=%d\n", q->num_buffers, q->done_count);
	}

	/*
	 * Cancel will pause streaming and remove all buffers from the driver
	 * and videobuf, effectively returning control over them to userspace.
	 */
	__vb2_queue_cancel(q);

	chan->state = TX_ISP_MODULE_INIT;
	/*ISP_INFO("Streamoff successful\n");*/
	return 0;
}

static int frame_channel_vb2_streamoff(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	/*struct fs_vb2_queue *q = NULL;*/
	enum tisp_buf_type type;
	int ret = 0;

	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	if(IS_ERR_OR_NULL((void*)arg)){
		ISP_ERROR("The parameter from user is invalid!\n");
		return -EINVAL;
	}

	ret = private_copy_from_user(&type, (void __user *)arg, sizeof(type));
	if(ret){
		ISP_ERROR("Failed to copy from user\n");
		return -ENOMEM;
	}

	return __frame_channel_vb2_streamoff(chan, type);
}

/**
 * isp_vb2_queue_init() - initialize a videobuf2 queue
 * @q:		videobuf2 queue; this structure should be allocated in driver
 *
 * The vb2_queue structure should be allocated by the driver. The driver is
 * responsible of clearing it's content and setting initial values for some
 * required entries before calling this function.
 * q->ops, q->mem_ops, q->type and q->io_modes are mandatory. Please refer
 * to the struct fs_vb2_queue description in include/media/videobuf2-core.h
 * for more information.
 */
static int isp_vb2_queue_init(struct fs_vb2_queue *q)
{
	if(IS_ERR_OR_NULL(q))
		return -EINVAL;

	memset(q, 0, sizeof(*q));
	q->type = TISP_BUF_TYPE_VIDEO_CAPTURE;
	q->memory = TISP_MEMORY_USERPTR;
	q->buf_struct_size = sizeof(struct frame_channel_video_buffer);
	q->timestamp_type = TISP_BUF_FLAG_TIMESTAMP_MONOTONIC;
	INIT_LIST_HEAD(&q->queued_list);
	INIT_LIST_HEAD(&q->done_list);
	private_mutex_init(&q->mlock);
	q->queued_count = 0;
	q->done_count = 0;
	private_spin_lock_init(&q->done_lock);
	private_init_waitqueue_head(&q->done_wq);

	return 0;
}

static int frame_channel_set_channel_banks(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	int count = 0;
	int ret = 0;
	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	if(IS_ERR_OR_NULL((void*)arg)){
		ISP_ERROR("The parameter from user is invalid!\n");
		return -EINVAL;
	}

	ret = private_copy_from_user(&count, (void __user *)arg, sizeof(count));
	if(ret){
		ISP_ERROR("Failed to copy from user\n");
		return -ENOMEM;
	}

	ret = tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_SET_BANKS, &count);
	if (ret && ret != -ENOIOCTLCMD) {
		ISP_ERROR("streamon: driver refused to start streaming\n");
		return ret;
	}
	return ISP_SUCCESS;
}

static int frame_channel_listen_buffer(struct tx_isp_frame_channel *chan, unsigned long arg)
{
	int ret = ISP_SUCCESS;
	int err = ISP_SUCCESS;
	int buffers = 0;

	if(IS_ERR_OR_NULL(chan))
		return -EINVAL;
	ret = private_wait_for_completion_interruptible(&chan->comp);
	chan->listen_calls++;
	if (ret < 0)
		buffers = ret;
	else
		buffers = chan->comp.done + 1;

	err = private_copy_to_user((void __user *)arg, &buffers, sizeof(buffers));
	if(err){
		ISP_ERROR("Failed to copy to user\n");
		return -ENOMEM;
	}
	return ret;
}

static long frame_channel_unlocked_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct miscdevice *mdev = file->private_data;
	struct tx_isp_frame_channel *chan = IS_ERR_OR_NULL(mdev) ? NULL : miscdev_to_frame_chan(mdev);
	long ret = ISP_SUCCESS;
	/* no channel: nothing to lock, each command refuses it by itself */
	bool waits = cmd == TISP_VIDIOC_DQBUF || cmd == TISP_VIDIOC_DEFAULT_CMD_LISTEN_BUF || !chan;

	/* one at a time, but for those that wait for a frame */
	if(!waits)
		private_mutex_lock(&chan->vbq.mlock);
	switch(cmd){
		case TISP_VIDIOC_SET_FRAME_FORMAT:
			ret = frame_channel_vidioc_set_fmt(chan, arg);
			break;
		case TISP_VIDIOC_GET_FRAME_FORMAT:
			ret = frame_channel_vidioc_get_fmt(chan, arg);
			break;
		case TISP_VIDIOC_REQBUFS:
			ret = frame_channel_reqbufs(chan, arg);
			break;
		case TISP_VIDIOC_QUERYBUF:
			ret = frame_channel_vb2_querybuf(chan, arg);
			break;
		case TISP_VIDIOC_QBUF:
			ret = frame_channel_vb2_qbuf(chan, arg);
			break;
		case TISP_VIDIOC_DQBUF:
			ret = frame_channel_vb2_dqbuf(chan, arg);
			break;
		case TISP_VIDIOC_FRAME_STREAMON:
			ret = frame_channel_vb2_streamon(chan, arg);
			break;
		case TISP_VIDIOC_FRAME_STREAMOFF:
			ret = frame_channel_vb2_streamoff(chan, arg);
			break;
		case TISP_VIDIOC_DEFAULT_CMD_SET_BANKS:
			ret = frame_channel_set_channel_banks(chan, arg);
			break;
		case TISP_VIDIOC_DEFAULT_CMD_LISTEN_BUF:
			ret = frame_channel_listen_buffer(chan, arg);
			break;
		default:
			ISP_ERROR("[ %s:%d ] the frame ioctl cmd(%d) couldn't be handled!\n",
				  __func__, __LINE__, cmd);
			ret = -ENOIOCTLCMD;
			break;
	}
	if(!waits)
		private_mutex_unlock(&chan->vbq.mlock);
	return (long)ret;
}


static int frame_channel_open(struct inode *inode, struct file *file)
{
	struct miscdevice *mdev = file->private_data;
	struct tx_isp_frame_channel *chan = IS_ERR_OR_NULL(mdev) ? NULL : miscdev_to_frame_chan(mdev);

	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	/* another client's ioctl may be using the queue: was not locked */
	private_mutex_lock(&chan->vbq.mlock);
	private_mutex_lock(&chan->mlock);
	if(chan->state < TX_ISP_MODULE_ACTIVATE){
		private_mutex_unlock(&chan->mlock);
		private_mutex_unlock(&chan->vbq.mlock);
		ISP_ERROR("Frame channel%d is slake now, Please activate it firstly!\n", chan->index);
		return -EPERM;
	}
	if(chan->state == TX_ISP_MODULE_RUNNING){
		/* its buffers are the ISP's now */
		private_mutex_unlock(&chan->mlock);
		private_mutex_unlock(&chan->vbq.mlock);
		ISP_ERROR("Frame channel%d is streaming!\n", chan->index);
		return -EBUSY;
	}
	private_mutex_unlock(&chan->mlock);

	memset(&chan->fmt, 0, sizeof(chan->fmt));
	chan->out_frames = 0;
	chan->losed_frames = 0;
	private_init_completion(&chan->comp);
	__vb2_queue_free(&chan->vbq, chan->vbq.num_buffers);
	chan->state = TX_ISP_MODULE_INIT;
	private_mutex_unlock(&chan->vbq.mlock);

	return ISP_SUCCESS;
}

static int frame_channel_release(struct inode *inode, struct file *file)
{
	struct miscdevice *mdev = file->private_data;
	struct tx_isp_frame_channel *chan = IS_ERR_OR_NULL(mdev) ? NULL : miscdev_to_frame_chan(mdev);

	if(IS_ERR_OR_NULL(chan)){
		return -EINVAL;
	}

	private_mutex_lock(&chan->vbq.mlock);	/* as in frame_channel_open() */
	if(chan->state == TX_ISP_MODULE_RUNNING){
		__frame_channel_vb2_streamoff(chan, chan->vbq.type);
		__vb2_queue_free(&chan->vbq, chan->vbq.num_buffers);
		chan->state = TX_ISP_MODULE_ACTIVATE;
	}
	private_mutex_unlock(&chan->vbq.mlock);

	return ISP_SUCCESS;
}

static struct file_operations fs_channel_ops ={
	.owner		= THIS_MODULE,	/* was missing: rmmod with an open file */
	.open 		= frame_channel_open,
	.release 	= frame_channel_release,
	.unlocked_ioctl	= frame_channel_unlocked_ioctl,
};

/*
 * For the nodes.  misc_open() has the misc devices' mutex and takes the ISP
 * device's and the channels' in tx_isp_open() and frame_channel_open(), so nodes
 * must not come or go with one of those held.  No open function takes this one.
 */
static DEFINE_MUTEX(fs_node_mlock);

/* the channel's node; there is one only while a sensor is active */
static int tx_isp_frame_chan_misc_register(struct tx_isp_frame_channel *chan)
{
	/* it is there already for the same input's next sensor: that failed, and broke the node */
	if (chan->misc_registered)
		return 0;
	sprintf(chan->name, "framechan%d", chan->index);
	chan->misc.minor = MISC_DYNAMIC_MINOR;
	chan->misc.name = chan->name;
	chan->misc.fops = &fs_channel_ops;
	if (private_misc_register(&chan->misc) < 0) {
		ISP_ERROR("Failed to register framechan%d!\n", chan->index);
		return -ENOENT;
	}
	ISP_WARNING(" Create %s OK! \n", chan->name);
	chan->misc_registered = 1;
	return 0;
}

static void tx_isp_frame_chan_misc_deregister(struct tx_isp_frame_channel *chan)
{
	if (chan->misc_registered)
		private_misc_deregister(&chan->misc);
	chan->misc_registered = 0;
}

/* the channels of each sensor, see TX_ISP_EVENT_CREATE_FRAME_CHAN_INODE */
static const struct {
	unsigned char first, num;
} fs_sensor_chans[] = {
	{ 0, 3 }, { 3, 3 }, { 6, 1 },
};

static int fs_create_nodes(struct tx_isp_frame_sources *fs, unsigned int sensor)
{
	int i, ret, first, end;

	/* the event's argument counts from 1 */
	if (sensor - 1 >= ARRAY_SIZE(fs_sensor_chans))
		return 0;
	first = fs_sensor_chans[sensor - 1].first;
	end = min(first + fs_sensor_chans[sensor - 1].num, fs->num_chans);
	for (i = first; i < end; i++) {
		ret = tx_isp_frame_chan_misc_register(&fs->chans[i]);
		if (ret) {
			/*
			 * Channel 0's node stays until the module is slaked,
			 * but those of an earlier sensor go too.  The third
			 * sensor has one channel only: nothing to undo.
			 */
			while (first < 6 && --i > 0)
				tx_isp_frame_chan_misc_deregister(&fs->chans[i]);
			return ret;
		}
	}
	return 0;
}

static int fs_core_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	int ret;

	if (IS_ERR_OR_NULL(sd) || cmd != TX_ISP_EVENT_CREATE_FRAME_CHAN_INODE)
		return 0;
	private_mutex_lock(&fs_node_mlock);
	ret = fs_create_nodes(sd_to_frame_sources(sd), *(int *)arg);
	private_mutex_unlock(&fs_node_mlock);
	return ret;
}

/*
 * After fs_slake_module(), which did this itself: a deadlock with an open on
 * another CPU, see fs_node_mlock.  If the module is in use again, they stay.
 */
void fs_remove_nodes(struct tx_isp_frame_sources *fs)
{
	int i;

	private_mutex_lock(&fs_node_mlock);
	for (i = 0; i < fs->num_chans && fs->state == TX_ISP_MODULE_SLAKE; i++)
		tx_isp_frame_chan_misc_deregister(&fs->chans[i]);
	private_mutex_unlock(&fs_node_mlock);
}

static int fs_activate_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_frame_sources *fs = IS_ERR_OR_NULL(sd) ? NULL : sd_to_frame_sources(sd);
	int index = 0;

	if(IS_ERR_OR_NULL(fs))
		return -EINVAL;
	if(fs->state != TX_ISP_MODULE_SLAKE)
		return 0;

	for(index = 0; index < fs->num_chans; index++){
		if(fs->chans[index].state != TX_ISP_MODULE_SLAKE){
			ISP_ERROR("The state of channel%d is invalid when be activated!\n", index);
			return -1;
		}
		fs->chans[index].state = TX_ISP_MODULE_ACTIVATE;
	}
	fs->state = TX_ISP_MODULE_ACTIVATE;
	return 0;
}

static int fs_slake_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_frame_sources *fs = IS_ERR_OR_NULL(sd) ? NULL : sd_to_frame_sources(sd);
	struct tx_isp_frame_channel *chan = NULL;
	int index = 0;

	if(IS_ERR_OR_NULL(fs))
		return -EINVAL;
	if(fs->state == TX_ISP_MODULE_SLAKE)
		return 0;

	for(index = 0; index < fs->num_chans; index++){
		chan = &(fs->chans[index]);
		private_mutex_lock(&chan->vbq.mlock);	/* a client may still have it open */
		if(chan->state == TX_ISP_MODULE_RUNNING){
			__frame_channel_vb2_streamoff(chan, chan->vbq.type);
			__vb2_queue_free(&chan->vbq, chan->vbq.num_buffers);
		}
		chan->state = TX_ISP_MODULE_SLAKE;
		private_mutex_unlock(&chan->vbq.mlock);
	}
	fs->state = TX_ISP_MODULE_SLAKE;
	return 0;
}

static struct tx_isp_subdev_core_ops fs_core_ops = {
	.ioctl = fs_core_ops_ioctl,
};

static struct tx_isp_subdev_internal_ops fs_internal_ops = {
	.activate_module = &fs_activate_module,
	.slake_module = &fs_slake_module,
};

static struct tx_isp_subdev_ops fs_subdev_ops = {
	.core = &fs_core_ops,
	.internal = &fs_internal_ops,
};


static int tx_isp_frame_chan_init(struct tx_isp_frame_channel *chan, struct tx_isp_subdev_pad *pad)
{
	/*struct fs_vb2_queue *q = NULL;*/
	int ret = 0;

	if(IS_ERR_OR_NULL(chan) || IS_ERR_OR_NULL(pad)){
		return -EINVAL;
	}

	chan->index = pad->index;
	chan->pad = pad;
	ret = isp_vb2_queue_init(&chan->vbq);
	if(ret)
		return ret;

	private_spin_lock_init(&chan->slock);
	private_mutex_init(&chan->mlock);
	private_init_completion(&chan->comp);
	/* its locks are taken, too: was before them */
	if(pad->type == TX_ISP_PADTYPE_UNDEFINE){
		chan->state = TX_ISP_MODULE_UNDEFINE;
		return 0;
	}
	pad->event = frame_chan_event;
	chan->state = TX_ISP_MODULE_SLAKE;
	return 0;
}

static void tx_isp_frame_chan_deinit(struct tx_isp_frame_channel *chan)
{
	if(IS_ERR_OR_NULL(chan)){
		return;
	}

	tx_isp_frame_chan_misc_deregister(chan);
	__vb2_queue_cancel(&chan->vbq);
	__vb2_queue_free(&chan->vbq, chan->vbq.num_buffers);
	chan->state = TX_ISP_MODULE_SLAKE;
}

/* debug framesource info */
static int isp_framesource_show(struct seq_file *m, void *v)
{
	struct tx_isp_module *module = (void *)(m->private);
	struct tx_isp_subdev *sd = IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
	struct tx_isp_frame_sources *fs = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	struct tx_isp_frame_channel *chan = NULL;
	struct fs_vb2_queue *vbq = NULL;
	struct fs_vb2_buffer *pos = NULL;
	unsigned long flags = 0;
	char *fmt = NULL;
	int index = 0;
	int i;

	if(IS_ERR_OR_NULL(fs)){
		ISP_ERROR("The parameter is invalid!\n");
		return 0;
	}
	for(index = 0; index < fs->num_chans; index++){
		private_seq_printf(m ,"############## framesource %d ###############\n", index);
		chan = &(fs->chans[index]);
		vbq = &(chan->vbq);
		private_seq_printf(m ,"chan status: %s\n", chan->state == TX_ISP_MODULE_RUNNING?"running":"stop");
		if(chan->state != TX_ISP_MODULE_RUNNING)
			continue;
		fmt = (char *)(&chan->fmt.pix.pixelformat);
		private_seq_printf(m ,"output pixformat: %c%c%c%c\n", fmt[0],fmt[1],fmt[2],fmt[3]);
		private_seq_printf(m ,"output resolution: %d * %d\n", chan->fmt.pix.width, chan->fmt.pix.height);
		private_seq_printf(m ,"scaler : %s\n", chan->fmt.scaler_enable?"enable":"disable");
		if(chan->fmt.scaler_enable){
			private_seq_printf(m ,"scaler width: %d\n", chan->fmt.scaler_out_width);
			private_seq_printf(m ,"scaler height: %d\n", chan->fmt.scaler_out_height);
		}
		private_seq_printf(m ,"crop : %s\n", chan->fmt.crop_enable?"enable":"disable");
		if(chan->fmt.crop_enable){
			private_seq_printf(m ,"crop top: %d\n", chan->fmt.crop_top);
			private_seq_printf(m ,"crop left: %d\n", chan->fmt.crop_left);
			private_seq_printf(m ,"crop width: %d\n", chan->fmt.crop_width);
			private_seq_printf(m ,"crop height: %d\n", chan->fmt.crop_height);
		}
		private_seq_printf(m ,"the state of buffers:\n");
		private_spin_lock_irqsave(&chan->slock, flags);
		private_seq_printf(m ,"queue count: %d\n", vbq->queued_count);
		list_for_each_entry(pos, &vbq->queued_list, queued_entry){
			private_seq_printf(m ,"queue addr: 0x%08lx\n", pos->buf.m.userptr);
		}
		pos = NULL;
		private_seq_printf(m ,"done count: %d\n", vbq->done_count);
		list_for_each_entry(pos, &vbq->done_list, done_entry){
			private_seq_printf(m ,"done addr: 0x%08lx\n", pos->buf.m.userptr);
		}
		private_spin_unlock_irqrestore(&chan->slock, flags);
		private_seq_printf(m ,"the output buffers is: %d\n", chan->out_frames);
		private_seq_printf(m ,"the losted buffers is: %d\n", chan->losed_frames);
		if (index == 0) {
			private_seq_printf(m ,"ch0_pre_dequeue_drop is: %d\n", pre_queue_attr.drop);
			private_seq_printf(m ,"ch0_pre_dequeue_intc_ahead_cnt is: %d\n", pre_queue_attr.ahead_cnt);
			private_seq_printf(m ,"pdq cnt: %d, pdq intc cnt:%d\n",
				   pre_queue_attr.cnt, pre_queue_attr.intc_cnt);
		}
		private_seq_printf(m ,"---------------------------\n");
		for (i = 0; i < ISP_VIDEO_MAX_FRAME; i++) {
			struct fs_vb2_buffer *vb = vbq->bufs[i];

			if (!vb)
				continue;
			private_seq_printf(m ,"buf:%d, state:%d, buf_state:%d, buf_qcnt:%d, buf_dqcnt:%d\n", i,
					  vb->state, vb->buf_state, vb->qcnt, vb->dqcnt);
		}
	}
	for(index = 0; index < fs->num_chans; index++){
		chan = &(fs->chans[index]);
		private_seq_printf(m ,"chinx:%d, qbuf:%d, listen:%d, dqbuf:%d\n", index,
				   chan->qbuf_calls, chan->listen_calls, chan->dqbuf_calls);
	}
	return 0;
}
static int dump_isp_framesource_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, isp_framesource_show, PDE_DATA(inode), 2048);
}
static struct file_operations isp_framesource_fops ={
	.read = private_seq_read,
	.open = dump_isp_framesource_open,
	.llseek = private_seq_lseek,
	.release = private_single_release,
};


static int tx_isp_fs_probe(struct platform_device *pdev)
{
	struct tx_isp_frame_sources *fs = NULL;
	struct tx_isp_subdev *sd = NULL;
	struct tx_isp_device_descriptor *desc = NULL;
	int ret = ISP_SUCCESS;
	int i = 0;

	/* shared with libimp and the ISP core */
	BUILD_BUG_ON(sizeof(struct frame_image_format) != 112);
	BUILD_BUG_ON(sizeof(struct tisp_buffer) != 68);
	BUILD_BUG_ON(sizeof(struct frame_channel_buffer) != 28);
	BUILD_BUG_ON(sizeof(struct frame_channel_pre_queue) != 128);
	BUILD_BUG_ON(offsetof(struct frame_channel_video_buffer, buf) -
		     offsetof(struct frame_channel_video_buffer, vb.buf_state) != 28);

	fs = (struct tx_isp_frame_sources *)private_kmalloc(sizeof(*fs), GFP_KERNEL);
	if(!fs){
		ISP_ERROR("Failed to allocate csi device\n");
		ret = -ENOMEM;
		goto exit;
	}
	memset(fs, 0, sizeof(*fs));
	fs->pre_dequeue_time = isp_ch0_pre_dequeue_time;
	fs_isp_ch0_pdtime = &fs->pre_dequeue_time;
	desc = pdev->dev.platform_data;
	sd = &fs->sd;
	ret = tx_isp_subdev_init(pdev, sd, &fs_subdev_ops);
	if(ret){
		ISP_ERROR("Failed to init isp module(%d.%d)\n", desc->parentid, desc->unitid);
		ret = -ENOMEM;
		goto failed_to_ispmodule;
	}

	/*printk("## %s %d chans = %d ##\n",__func__,__LINE__, sd->num_outpads);*/
	fs->num_chans = sd->num_outpads;
	if(fs->num_chans){
		fs->chans = private_kmalloc(sizeof(struct tx_isp_frame_channel)*fs->num_chans, GFP_KERNEL);
		if(!fs->chans){
			ret = -ENOMEM;
			goto failed_to_alloc_chans;
		}
		memset(fs->chans, 0, sizeof(struct tx_isp_frame_channel)*fs->num_chans);
		for(i = 0; i < fs->num_chans; i++){
			ret = tx_isp_frame_chan_init(&(fs->chans[i]), &(sd->outpads[i]));
			if(ret)
				goto failed_to_init_chan;
		}
	}
	fs->state = TX_ISP_MODULE_SLAKE;
	private_platform_set_drvdata(pdev, &sd->module);
	tx_isp_set_subdev_debugops(sd, &isp_framesource_fops);
	tx_isp_set_subdevdata(sd, fs);
	return 0;
failed_to_init_chan:
	while(--i >= 0)
		tx_isp_frame_chan_deinit(&(fs->chans[i]));
	private_kfree(fs->chans);
failed_to_alloc_chans:
	tx_isp_subdev_deinit(sd);
failed_to_ispmodule:
	private_kfree(fs);
exit:
	return ret;
}

static int __exit tx_isp_fs_remove(struct platform_device *pdev)
{
	struct tx_isp_module *module = private_platform_get_drvdata(pdev);
	struct tx_isp_subdev *sd = module_to_subdev(module);
	struct tx_isp_frame_sources *fs = tx_isp_get_subdevdata(sd);
	int index = 0;

	for(index = 0; index < fs->num_chans; index++)
		tx_isp_frame_chan_deinit(&(fs->chans[index]));
	if(fs->chans)
		private_kfree(fs->chans);
	tx_isp_subdev_deinit(sd);
	private_kfree(fs);
	return 0;
}

struct platform_driver tx_isp_fs_driver = {
	.probe = tx_isp_fs_probe,
	.remove = __exit_p(tx_isp_fs_remove),
	.driver = {
		.name = TX_ISP_FS_NAME,
		.owner = THIS_MODULE,
	},
};
