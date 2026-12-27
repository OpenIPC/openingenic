// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Ingenic A1 image scaler and colour converter (AIP)
 *
 * Copyright (c) 2026 OpenIPC
 */

#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-fh.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-dma-contig.h>

#define AIP_RESIZE			0x200
#define AIP_WARP			0x300

#define AIP_CTRL			0x00
#define AIP_CTRL_START			BIT(0)
#define AIP_CTRL_RESET			BIT(1)
#define AIP_STATUS			0x04
#define AIP_STATUS_DONE			BIT(0)
#define AIP_STATUS_TIMEOUT		BIT(2)
#define AIP_CFG				0x08
#define AIP_CFG_SINGLE			0x14
#define AIP_IRQ_EN			0x0c

#define RESIZE_CFG_BPP32		(2 << 7)
#define RESIZE_CFG_NV12			(7 << 7)
#define RESIZE_X_STEP			0x10
#define RESIZE_Y_STEP			0x14
#define RESIZE_X_START			0x18
#define RESIZE_Y_START			0x1c
#define RESIZE_START_BIAS		16
#define RESIZE_SRC_Y			0x20
#define RESIZE_SRC_C			0x24
#define RESIZE_DST_Y			0x28
#define RESIZE_DST_C			0x2c
#define RESIZE_SRC_SIZE			0x30
#define RESIZE_DST_SIZE			0x34
#define RESIZE_STRIDE			0x38

#define WARP_FORMAT			0x10
#define WARP_FORMAT_NV12		2
#define WARP_SRC_Y			0x14
#define WARP_SRC_C			0x18
#define WARP_SRC_STRIDE			0x1c
#define WARP_DST			0x20
#define WARP_DST_STRIDE			0x24
#define WARP_DST_SIZE			0x28
#define WARP_SRC_SIZE			0x2c
#define WARP_FILL			0x30
#define WARP_MATRIX			0x34
#define WARP_MATRIX_ROW			0x14
#define WARP_COEF			0x70
#define WARP_OFFSET			0x94
#define WARP_OFFSET_Y(x)		(x)
#define WARP_OFFSET_C(x)		((x) << 8)
#define WARP_ORDER(x)			((x) << 24)

#define SCALER_MIN			16
#define SCALER_MAX			4096
#define SCALER_STRIDE_ALIGN		16
#define SCALER_TIMEOUT			msecs_to_jiffies(500)

enum { SCALER_SRC, SCALER_DST };

struct scaler_fmt {
	u32 fourcc;
	u8 order;
	bool nv12;
};

static const struct scaler_fmt scaler_fmts[] = {
	{ .fourcc = V4L2_PIX_FMT_NV12, .nv12 = true },
	{ .fourcc = V4L2_PIX_FMT_XBGR32, .order = 0 },
	{ .fourcc = V4L2_PIX_FMT_RGBX32, .order = 5 },
	{ .fourcc = V4L2_PIX_FMT_ABGR32, .order = 0 },
	{ .fourcc = V4L2_PIX_FMT_RGBA32, .order = 5 },
};

/* YCbCr to R, G and B in Q20 */
static const s32 scaler_bt601[2][9] = {
	{ 1220945, 0, 1673555, 1220945, -410793, -852458, 1220945, 2115221, 0 },
	{ 1048576, 0, 1470104, 1048576, -360853, -748826, 1048576, 1858077, 0 },
};

static const s32 scaler_bt709[2][9] = {
	{ 1220945, 0, 1879825, 1220945, -223607, -558796, 1220945, 2215014, 0 },
	{ 1048576, 0, 1651297, 1048576, -196424, -490864, 1048576, 1945738, 0 },
};

struct scaler_frame {
	const struct scaler_fmt *fmt;
	struct v4l2_pix_format pix;
	struct v4l2_rect crop;
};

struct scaler {
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	struct v4l2_device v4l2_dev;
	struct video_device vdev;
	struct v4l2_m2m_dev *m2m_dev;
	struct mutex lock;
	struct delayed_work timeout;
	/* the unit at work, 0 for none */
	unsigned int unit;
	spinlock_t unit_lock;
	u32 status;
};

struct scaler_ctx {
	struct v4l2_fh fh;
	struct scaler *scaler;
	struct scaler_frame frame[2];
	u32 sequence;
};

static struct scaler_ctx *to_ctx(struct file *file)
{
	return container_of(file_to_v4l2_fh(file), struct scaler_ctx, fh);
}

static struct scaler_frame *scaler_frame(struct scaler_ctx *ctx, u32 type)
{
	return &ctx->frame[V4L2_TYPE_IS_OUTPUT(type) ? SCALER_SRC : SCALER_DST];
}

static const struct scaler_fmt *scaler_find_fmt(u32 fourcc)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(scaler_fmts); i++)
		if (scaler_fmts[i].fourcc == fourcc)
			return &scaler_fmts[i];

	return NULL;
}

static u32 scaler_size(u32 w, u32 h)
{
	return h << 16 | w;
}

static void scaler_reset(struct scaler *scaler, unsigned int unit)
{
	void __iomem *base = scaler->base + unit;
	u32 val;

	writel(AIP_CTRL_RESET, base + AIP_CTRL);
	if (readl_poll_timeout_atomic(base + AIP_CTRL, val,
				      !(val & AIP_CTRL_RESET), 1, 1000))
		dev_err(scaler->dev, "unit %#x did not reset\n", unit);
}

static void scaler_start(struct scaler *scaler, unsigned int unit, u32 cfg)
{
	void __iomem *base = scaler->base + unit;

	writel(cfg | AIP_CFG_SINGLE, base + AIP_CFG);
	writel(~0, base + AIP_IRQ_EN);
	writel(AIP_CTRL_START, base + AIP_CTRL);
}

static void scaler_resize(struct scaler_ctx *ctx, dma_addr_t src,
			  dma_addr_t src_c, dma_addr_t dst)
{
	struct scaler_frame *s = &ctx->frame[SCALER_SRC];
	struct scaler_frame *d = &ctx->frame[SCALER_DST];
	void __iomem *base = ctx->scaler->base + AIP_RESIZE;
	u32 dst_c = dst + d->pix.bytesperline * d->pix.height;
	u32 x_step = (s->crop.width << 16) / d->pix.width;
	u32 y_step = (s->crop.height << 16) / d->pix.height;

	writel(x_step, base + RESIZE_X_STEP);
	writel(y_step, base + RESIZE_Y_STEP);
	writel(((s32)x_step - 0x10000) / 2 + RESIZE_START_BIAS,
	       base + RESIZE_X_START);
	writel(((s32)y_step - 0x10000) / 2 + RESIZE_START_BIAS,
	       base + RESIZE_Y_START);
	writel(src, base + RESIZE_SRC_Y);
	writel(src_c, base + RESIZE_SRC_C);
	writel(dst, base + RESIZE_DST_Y);
	writel(dst_c, base + RESIZE_DST_C);
	writel(scaler_size(s->crop.width, s->crop.height),
	       base + RESIZE_SRC_SIZE);
	writel(scaler_size(d->pix.width, d->pix.height),
	       base + RESIZE_DST_SIZE);
	writel(d->pix.bytesperline << 16 | s->pix.bytesperline,
	       base + RESIZE_STRIDE);
	scaler_start(ctx->scaler, AIP_RESIZE,
		     s->fmt->nv12 ? RESIZE_CFG_NV12 : RESIZE_CFG_BPP32);
}

static void scaler_matrix_row(void __iomem *base, unsigned int row, s64 x,
			      s64 y, s64 one)
{
	base += WARP_MATRIX + row * WARP_MATRIX_ROW;

	writel(lower_32_bits(x), base);
	writel((upper_32_bits(x) & 0xffff) | lower_32_bits(y) << 16, base + 4);
	writel(lower_32_bits(y >> 16), base + 8);
	writel(lower_32_bits(one), base + 12);
	writel(upper_32_bits(one) & GENMASK(26, 0), base + 16);
}

/*
 * A pixel outside of the source is filled, so an enlarged picture maps
 * corner to corner instead of centre to centre.
 */
static void scaler_axis(u32 src, u32 dst, s64 *step, s64 *start)
{
	if (dst > src) {
		*step = ((src - 1) << 16) / (dst - 1);
		*start = 0;
	} else {
		*step = (src << 16) / dst;
		*start = (*step - 0x10000) / 2;
	}
}

static void scaler_convert(struct scaler_ctx *ctx, dma_addr_t src,
			   dma_addr_t src_c, dma_addr_t dst)
{
	struct scaler_frame *s = &ctx->frame[SCALER_SRC];
	struct scaler_frame *d = &ctx->frame[SCALER_DST];
	void __iomem *base = ctx->scaler->base + AIP_WARP;
	bool full = s->pix.quantization == V4L2_QUANTIZATION_FULL_RANGE;
	const s32 *coef = s->pix.ycbcr_enc == V4L2_YCBCR_ENC_709 ?
			  scaler_bt709[full] : scaler_bt601[full];
	s64 x_step, x_start, y_step, y_start;
	unsigned int i;

	scaler_axis(s->crop.width, d->pix.width, &x_step, &x_start);
	scaler_axis(s->crop.height, d->pix.height, &y_step, &y_start);

	writel(WARP_FORMAT_NV12, base + WARP_FORMAT);
	writel(src, base + WARP_SRC_Y);
	writel(src_c, base + WARP_SRC_C);
	writel(s->pix.bytesperline, base + WARP_SRC_STRIDE);
	writel(dst, base + WARP_DST);
	writel(d->pix.bytesperline, base + WARP_DST_STRIDE);
	writel(scaler_size(d->pix.width, d->pix.height), base + WARP_DST_SIZE);
	writel(scaler_size(s->crop.width, s->crop.height),
	       base + WARP_SRC_SIZE);
	writel(0, base + WARP_FILL);
	scaler_matrix_row(base, 0, x_step, 0, x_start);
	scaler_matrix_row(base, 1, 0, y_step, y_start);
	scaler_matrix_row(base, 2, 0, 0, 0x10000);
	for (i = 0; i < 9; i++)
		writel(coef[i], base + WARP_COEF + i * 4);
	writel(WARP_ORDER(d->fmt->order) | WARP_OFFSET_C(128) |
	       WARP_OFFSET_Y(full ? 0 : 16), base + WARP_OFFSET);
	scaler_start(ctx->scaler, AIP_WARP, 0);
}

static void scaler_device_run(void *priv)
{
	struct scaler_ctx *ctx = priv;
	struct scaler *scaler = ctx->scaler;
	struct scaler_frame *s = &ctx->frame[SCALER_SRC];
	struct scaler_frame *d = &ctx->frame[SCALER_DST];
	unsigned int cpp = s->fmt->nv12 ? 1 : 4;
	dma_addr_t src, src_c, dst;
	unsigned long flags;

	src = vb2_dma_contig_plane_dma_addr(
			&v4l2_m2m_next_src_buf(ctx->fh.m2m_ctx)->vb2_buf, 0);
	dst = vb2_dma_contig_plane_dma_addr(
			&v4l2_m2m_next_dst_buf(ctx->fh.m2m_ctx)->vb2_buf, 0);
	src_c = src + s->pix.bytesperline * s->pix.height +
		s->pix.bytesperline * s->crop.top / 2 + s->crop.left;
	src += s->pix.bytesperline * s->crop.top + s->crop.left * cpp;

	spin_lock_irqsave(&scaler->unit_lock, flags);
	scaler->unit = s->fmt->nv12 == d->fmt->nv12 ? AIP_RESIZE : AIP_WARP;
	scaler_reset(scaler, scaler->unit);
	if (scaler->unit == AIP_RESIZE)
		scaler_resize(ctx, src, src_c, dst);
	else
		scaler_convert(ctx, src, src_c, dst);
	spin_unlock_irqrestore(&scaler->unit_lock, flags);

	schedule_delayed_work(&scaler->timeout, SCALER_TIMEOUT);
}

static void scaler_finish(struct scaler *scaler, enum vb2_buffer_state state)
{
	struct scaler_ctx *ctx = v4l2_m2m_get_curr_priv(scaler->m2m_dev);
	struct vb2_v4l2_buffer *src, *dst;

	if (!ctx)
		return;

	src = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
	dst = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
	v4l2_m2m_buf_copy_metadata(src, dst);
	src->sequence = ctx->sequence;
	dst->sequence = ctx->sequence++;
	v4l2_m2m_buf_done(src, state);
	v4l2_m2m_buf_done(dst, state);
	v4l2_m2m_job_finish(scaler->m2m_dev, ctx->fh.m2m_ctx);
}

/* Whoever takes the unit ends its job */
static unsigned int scaler_take_unit(struct scaler *scaler, u32 *status)
{
	unsigned long flags;
	unsigned int unit;

	spin_lock_irqsave(&scaler->unit_lock, flags);
	unit = scaler->unit;
	if (unit && status) {
		*status = readl(scaler->base + unit + AIP_STATUS);
		writel(*status, scaler->base + unit + AIP_STATUS);
		if (!(*status & (AIP_STATUS_DONE | AIP_STATUS_TIMEOUT)))
			unit = 0;
	}
	if (unit)
		scaler->unit = 0;
	spin_unlock_irqrestore(&scaler->unit_lock, flags);

	return unit;
}

static irqreturn_t scaler_irq(int irq, void *data)
{
	struct scaler *scaler = data;
	u32 status = 0;

	if (!scaler_take_unit(scaler, &status))
		return status ? IRQ_HANDLED : IRQ_NONE;
	scaler->status = status;

	return IRQ_WAKE_THREAD;
}

static irqreturn_t scaler_irq_thread(int irq, void *data)
{
	struct scaler *scaler = data;

	cancel_delayed_work_sync(&scaler->timeout);
	scaler_finish(scaler, scaler->status & AIP_STATUS_DONE ?
			      VB2_BUF_STATE_DONE : VB2_BUF_STATE_ERROR);

	return IRQ_HANDLED;
}

static void scaler_timeout(struct work_struct *work)
{
	struct scaler *scaler = container_of(to_delayed_work(work),
					     struct scaler, timeout);
	unsigned int unit = scaler_take_unit(scaler, NULL);

	if (!unit)
		return;

	dev_err(scaler->dev, "unit %#x did not finish\n", unit);
	scaler_reset(scaler, unit);
	scaler_finish(scaler, VB2_BUF_STATE_ERROR);
}

static const struct v4l2_m2m_ops scaler_m2m_ops = {
	.device_run = scaler_device_run,
};

static void scaler_fill_pix(struct v4l2_pix_format *pix,
			    const struct scaler_fmt *fmt)
{
	unsigned int cpp = fmt->nv12 ? 1 : 4;
	u32 stride;

	v4l_bound_align_image(&pix->width, SCALER_MIN, SCALER_MAX, fmt->nv12,
			      &pix->height, SCALER_MIN, SCALER_MAX, fmt->nv12,
			      0);
	stride = clamp(pix->bytesperline, pix->width * cpp, SCALER_MAX * cpp);
	pix->bytesperline = ALIGN(stride, SCALER_STRIDE_ALIGN);
	pix->sizeimage = pix->bytesperline * pix->height;
	if (fmt->nv12)
		pix->sizeimage += pix->sizeimage / 2;
	pix->pixelformat = fmt->fourcc;
	pix->field = V4L2_FIELD_NONE;
}

static int scaler_querycap(struct file *file, void *priv,
			   struct v4l2_capability *cap)
{
	strscpy(cap->driver, "scaler-a1", sizeof(cap->driver));
	strscpy(cap->card, "Ingenic A1 scaler", sizeof(cap->card));

	return 0;
}

static int scaler_enum_fmt(struct file *file, void *priv,
			   struct v4l2_fmtdesc *f)
{
	if (f->index >= ARRAY_SIZE(scaler_fmts))
		return -EINVAL;
	f->pixelformat = scaler_fmts[f->index].fourcc;

	return 0;
}

static int scaler_enum_framesizes(struct file *file, void *priv,
				  struct v4l2_frmsizeenum *fsize)
{
	const struct scaler_fmt *fmt = scaler_find_fmt(fsize->pixel_format);

	if (fsize->index || !fmt)
		return -EINVAL;
	fsize->type = V4L2_FRMSIZE_TYPE_STEPWISE;
	fsize->stepwise.min_width = SCALER_MIN;
	fsize->stepwise.max_width = SCALER_MAX;
	fsize->stepwise.step_width = fmt->nv12 ? 2 : 1;
	fsize->stepwise.min_height = SCALER_MIN;
	fsize->stepwise.max_height = SCALER_MAX;
	fsize->stepwise.step_height = fmt->nv12 ? 2 : 1;

	return 0;
}

static int scaler_g_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	f->fmt.pix = scaler_frame(to_ctx(file), f->type)->pix;

	return 0;
}

static int scaler_try_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct scaler_ctx *ctx = to_ctx(file);
	const struct scaler_fmt *fmt = scaler_find_fmt(f->fmt.pix.pixelformat);
	const struct scaler_frame *src = &ctx->frame[SCALER_SRC];
	struct v4l2_pix_format *pix = &f->fmt.pix;

	if (!fmt)
		fmt = &scaler_fmts[0];
	/* there is no conversion from RGB */
	if (!V4L2_TYPE_IS_OUTPUT(f->type) && fmt->nv12 && !src->fmt->nv12)
		fmt = src->fmt;

	if (!V4L2_TYPE_IS_OUTPUT(f->type)) {
		pix->colorspace = src->pix.colorspace;
		pix->xfer_func = src->pix.xfer_func;
		pix->ycbcr_enc = src->pix.ycbcr_enc;
		pix->quantization = fmt->nv12 == src->fmt->nv12 ?
				    src->pix.quantization :
				    V4L2_QUANTIZATION_FULL_RANGE;
	} else if (pix->colorspace == V4L2_COLORSPACE_DEFAULT) {
		pix->colorspace = V4L2_COLORSPACE_REC709;
	}
	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		if (pix->ycbcr_enc == V4L2_YCBCR_ENC_DEFAULT)
			pix->ycbcr_enc = V4L2_MAP_YCBCR_ENC_DEFAULT(pix->colorspace);
		if (pix->quantization == V4L2_QUANTIZATION_DEFAULT)
			pix->quantization = fmt->nv12 ?
					    V4L2_QUANTIZATION_LIM_RANGE :
					    V4L2_QUANTIZATION_FULL_RANGE;
	}
	scaler_fill_pix(pix, fmt);

	return 0;
}

static int scaler_s_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct scaler_ctx *ctx = to_ctx(file);
	struct scaler_frame *frame = scaler_frame(ctx, f->type);
	struct vb2_queue *vq = v4l2_m2m_get_vq(ctx->fh.m2m_ctx, f->type);
	struct v4l2_format dst;

	if (vb2_is_busy(vq))
		return -EBUSY;
	if (V4L2_TYPE_IS_OUTPUT(f->type) &&
	    vb2_is_busy(v4l2_m2m_get_dst_vq(ctx->fh.m2m_ctx)) &&
	    f->fmt.pix.pixelformat != frame->pix.pixelformat)
		return -EBUSY;

	scaler_try_fmt(file, priv, f);
	frame->pix = f->fmt.pix;
	frame->fmt = scaler_find_fmt(frame->pix.pixelformat);
	frame->crop = (struct v4l2_rect) {
		.width = frame->pix.width, .height = frame->pix.height,
	};

	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		frame = &ctx->frame[SCALER_DST];
		dst.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		dst.fmt.pix = frame->pix;
		scaler_try_fmt(file, priv, &dst);
		frame->pix = dst.fmt.pix;
		frame->fmt = scaler_find_fmt(frame->pix.pixelformat);
	}

	return 0;
}

static int scaler_g_selection(struct file *file, void *priv,
			      struct v4l2_selection *sel)
{
	struct scaler_frame *frame = &to_ctx(file)->frame[SCALER_SRC];

	if (sel->type != V4L2_BUF_TYPE_VIDEO_OUTPUT)
		return -EINVAL;

	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
		sel->r = frame->crop;
		return 0;
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
		sel->r = (struct v4l2_rect) {
			.width = frame->pix.width, .height = frame->pix.height,
		};
		return 0;
	default:
		return -EINVAL;
	}
}

static int scaler_s_selection(struct file *file, void *priv,
			      struct v4l2_selection *sel)
{
	struct scaler_ctx *ctx = to_ctx(file);
	struct scaler_frame *frame = &ctx->frame[SCALER_SRC];
	struct v4l2_rect *r = &sel->r;
	u32 mask = frame->fmt->nv12 ? ~1 : ~0;

	if (sel->type != V4L2_BUF_TYPE_VIDEO_OUTPUT ||
	    sel->target != V4L2_SEL_TGT_CROP)
		return -EINVAL;
	if (v4l2_m2m_num_src_bufs_ready(ctx->fh.m2m_ctx))
		return -EBUSY;

	r->width = clamp_t(u32, r->width, SCALER_MIN, frame->pix.width) & mask;
	r->height = clamp_t(u32, r->height, SCALER_MIN, frame->pix.height) &
		    mask;
	r->left = clamp_t(s32, r->left, 0, frame->pix.width - r->width) & mask;
	r->top = clamp_t(s32, r->top, 0, frame->pix.height - r->height) & mask;
	frame->crop = *r;

	return 0;
}

static const struct v4l2_ioctl_ops scaler_ioctl_ops = {
	.vidioc_querycap = scaler_querycap,
	.vidioc_enum_fmt_vid_cap = scaler_enum_fmt,
	.vidioc_enum_fmt_vid_out = scaler_enum_fmt,
	.vidioc_enum_framesizes = scaler_enum_framesizes,
	.vidioc_g_fmt_vid_cap = scaler_g_fmt,
	.vidioc_g_fmt_vid_out = scaler_g_fmt,
	.vidioc_try_fmt_vid_cap = scaler_try_fmt,
	.vidioc_try_fmt_vid_out = scaler_try_fmt,
	.vidioc_s_fmt_vid_cap = scaler_s_fmt,
	.vidioc_s_fmt_vid_out = scaler_s_fmt,
	.vidioc_g_selection = scaler_g_selection,
	.vidioc_s_selection = scaler_s_selection,
	.vidioc_reqbufs = v4l2_m2m_ioctl_reqbufs,
	.vidioc_create_bufs = v4l2_m2m_ioctl_create_bufs,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_qbuf = v4l2_m2m_ioctl_qbuf,
	.vidioc_dqbuf = v4l2_m2m_ioctl_dqbuf,
	.vidioc_prepare_buf = v4l2_m2m_ioctl_prepare_buf,
	.vidioc_expbuf = v4l2_m2m_ioctl_expbuf,
	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,
};

static int scaler_queue_setup(struct vb2_queue *vq, unsigned int *nbuffers,
			      unsigned int *nplanes, unsigned int sizes[],
			      struct device *alloc_devs[])
{
	struct scaler_ctx *ctx = vb2_get_drv_priv(vq);
	u32 size = scaler_frame(ctx, vq->type)->pix.sizeimage;

	if (*nplanes)
		return sizes[0] < size ? -EINVAL : 0;
	*nplanes = 1;
	sizes[0] = size;

	return 0;
}

static int scaler_buf_prepare(struct vb2_buffer *vb)
{
	struct scaler_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	u32 size = scaler_frame(ctx, vb->vb2_queue->type)->pix.sizeimage;

	if (vb2_plane_size(vb, 0) < size)
		return -EINVAL;
	to_vb2_v4l2_buffer(vb)->field = V4L2_FIELD_NONE;
	if (!V4L2_TYPE_IS_OUTPUT(vb->vb2_queue->type))
		vb2_set_plane_payload(vb, 0, size);

	return 0;
}

static void scaler_buf_queue(struct vb2_buffer *vb)
{
	struct scaler_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);

	v4l2_m2m_buf_queue(ctx->fh.m2m_ctx, to_vb2_v4l2_buffer(vb));
}

static void scaler_stop_streaming(struct vb2_queue *vq)
{
	struct scaler_ctx *ctx = vb2_get_drv_priv(vq);
	struct vb2_v4l2_buffer *vbuf;

	for (;;) {
		vbuf = V4L2_TYPE_IS_OUTPUT(vq->type) ?
		       v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx) :
		       v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
		if (!vbuf)
			break;
		v4l2_m2m_buf_done(vbuf, VB2_BUF_STATE_ERROR);
	}
	ctx->sequence = 0;
}

static const struct vb2_ops scaler_qops = {
	.queue_setup = scaler_queue_setup,
	.buf_prepare = scaler_buf_prepare,
	.buf_queue = scaler_buf_queue,
	.stop_streaming = scaler_stop_streaming,
};

static int scaler_queue_init(void *priv, struct vb2_queue *src_vq,
			     struct vb2_queue *dst_vq)
{
	struct scaler_ctx *ctx = priv;
	struct vb2_queue *vqs[2] = { src_vq, dst_vq };
	unsigned int i;
	int ret;

	src_vq->type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	dst_vq->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	for (i = 0; i < 2; i++) {
		vqs[i]->io_modes = VB2_MMAP | VB2_DMABUF;
		vqs[i]->drv_priv = ctx;
		vqs[i]->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
		vqs[i]->ops = &scaler_qops;
		vqs[i]->mem_ops = &vb2_dma_contig_memops;
		vqs[i]->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
		vqs[i]->dev = ctx->scaler->dev;
		vqs[i]->lock = &ctx->scaler->lock;
		ret = vb2_queue_init(vqs[i]);
		if (ret)
			return ret;
	}

	return 0;
}

static int scaler_open(struct file *file)
{
	struct scaler *scaler = video_drvdata(file);
	struct scaler_ctx *ctx;
	unsigned int i;
	int ret;

	ctx = kzalloc_obj(*ctx);
	if (!ctx)
		return -ENOMEM;
	ctx->scaler = scaler;
	for (i = 0; i < 2; i++) {
		struct scaler_frame *frame = &ctx->frame[i];

		frame->fmt = &scaler_fmts[0];
		frame->pix.width = frame->crop.width = 1280;
		frame->pix.height = frame->crop.height = 720;
		frame->pix.colorspace = V4L2_COLORSPACE_REC709;
		frame->pix.ycbcr_enc = V4L2_YCBCR_ENC_709;
		frame->pix.quantization = V4L2_QUANTIZATION_LIM_RANGE;
		scaler_fill_pix(&frame->pix, frame->fmt);
	}

	ret = clk_prepare_enable(scaler->clk);
	if (ret)
		goto err_free;
	v4l2_fh_init(&ctx->fh, video_devdata(file));
	ctx->fh.m2m_ctx = v4l2_m2m_ctx_init(scaler->m2m_dev, ctx,
					    scaler_queue_init);
	if (IS_ERR(ctx->fh.m2m_ctx)) {
		ret = PTR_ERR(ctx->fh.m2m_ctx);
		goto err_clk;
	}
	v4l2_fh_add(&ctx->fh, file);

	return 0;

err_clk:
	v4l2_fh_exit(&ctx->fh);
	clk_disable_unprepare(scaler->clk);
err_free:
	kfree(ctx);
	return ret;
}

static int scaler_release(struct file *file)
{
	struct scaler_ctx *ctx = to_ctx(file);
	struct scaler *scaler = ctx->scaler;

	mutex_lock(&scaler->lock);
	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);
	mutex_unlock(&scaler->lock);
	v4l2_fh_del(&ctx->fh, file);
	v4l2_fh_exit(&ctx->fh);
	clk_disable_unprepare(scaler->clk);
	kfree(ctx);

	return 0;
}

static const struct v4l2_file_operations scaler_fops = {
	.owner = THIS_MODULE,
	.open = scaler_open,
	.release = scaler_release,
	.poll = v4l2_m2m_fop_poll,
	.unlocked_ioctl = video_ioctl2,
	.mmap = v4l2_m2m_fop_mmap,
};

static int scaler_probe(struct platform_device *pdev)
{
	static const char * const irqs[] = { "resize", "warp" };
	struct device *dev = &pdev->dev;
	struct scaler *scaler;
	unsigned int i;
	int ret, irq;

	scaler = devm_kzalloc(dev, sizeof(*scaler), GFP_KERNEL);
	if (!scaler)
		return -ENOMEM;
	scaler->dev = dev;
	mutex_init(&scaler->lock);
	spin_lock_init(&scaler->unit_lock);
	INIT_DELAYED_WORK(&scaler->timeout, scaler_timeout);

	scaler->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(scaler->base))
		return PTR_ERR(scaler->base);
	scaler->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(scaler->clk))
		return dev_err_probe(dev, PTR_ERR(scaler->clk), "no clock\n");
	for (i = 0; i < ARRAY_SIZE(irqs); i++) {
		irq = platform_get_irq_byname(pdev, irqs[i]);
		if (irq < 0)
			return irq;
		ret = devm_request_threaded_irq(dev, irq, scaler_irq,
						scaler_irq_thread, IRQF_ONESHOT,
						dev_name(dev), scaler);
		if (ret)
			return ret;
	}
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	vb2_dma_contig_set_max_seg_size(dev, DMA_BIT_MASK(32));

	ret = v4l2_device_register(dev, &scaler->v4l2_dev);
	if (ret)
		return ret;
	scaler->m2m_dev = v4l2_m2m_init(&scaler_m2m_ops);
	if (IS_ERR(scaler->m2m_dev)) {
		ret = PTR_ERR(scaler->m2m_dev);
		goto err_v4l2;
	}

	strscpy(scaler->vdev.name, "scaler-a1", sizeof(scaler->vdev.name));
	scaler->vdev.fops = &scaler_fops;
	scaler->vdev.ioctl_ops = &scaler_ioctl_ops;
	scaler->vdev.release = video_device_release_empty;
	scaler->vdev.lock = &scaler->lock;
	scaler->vdev.vfl_dir = VFL_DIR_M2M;
	scaler->vdev.v4l2_dev = &scaler->v4l2_dev;
	scaler->vdev.device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
	video_set_drvdata(&scaler->vdev, scaler);
	platform_set_drvdata(pdev, scaler);
	ret = video_register_device(&scaler->vdev, VFL_TYPE_VIDEO, -1);
	if (ret)
		goto err_m2m;

	return 0;

err_m2m:
	v4l2_m2m_release(scaler->m2m_dev);
err_v4l2:
	v4l2_device_unregister(&scaler->v4l2_dev);
	return ret;
}

static void scaler_remove(struct platform_device *pdev)
{
	struct scaler *scaler = platform_get_drvdata(pdev);

	video_unregister_device(&scaler->vdev);
	cancel_delayed_work_sync(&scaler->timeout);
	v4l2_m2m_release(scaler->m2m_dev);
	v4l2_device_unregister(&scaler->v4l2_dev);
}

static const struct of_device_id scaler_of_match[] = {
	{ .compatible = "ingenic,a1-aip" },
	{ }
};
MODULE_DEVICE_TABLE(of, scaler_of_match);

static struct platform_driver scaler_driver = {
	.probe = scaler_probe,
	.remove = scaler_remove,
	.driver = {
		.name = "scaler-a1",
		.of_match_table = scaler_of_match,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(scaler_driver);

MODULE_DESCRIPTION("Ingenic A1 image scaler and colour converter");
MODULE_LICENSE("GPL");
