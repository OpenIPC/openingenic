/*
 * The T21 ISP core as a subdevice: its state, its output channels, its
 * interrupt and the "isp-m0" entry in /proc.  The picture processing itself
 * is in the tiziano-*.c files.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/clk.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include <txx-funcs.h>
#include "include/tx-isp-common.h"
#include "include/tx-isp-debug.h"
#include "tx-isp-core.h"
#include "tx-isp-core-tuning.h"
#include "tiziano-api.h"

#define TX_ISP_VERSION		"H20200509a"
#define TX_ISP_FW_VERSION	"H01-380"

#define ISP_MAX_WIDTH		2688
#define ISP_MAX_HEIGHT		2048

/* registers of the interrupt block, ISP_IRQ_* bits below */
#define ISP_IRQ_ENABLE		0x0080
#define ISP_IRQ_STATUS		0x0084
#define ISP_IRQ_CLEAR		0x0088
#define ISP_TOP_STAT		0x0014		/* 1: stopped */
#define ISP_CHROMA_GREY		0xff008080	/* ISP_CSC_CLIP: no chroma */
#define ISP_CHROMA_FULL		0xff00ff00	/* the whole range */

/* bits of ISP_TOP_CTL */
#define TOP_CTL_STOP		(1 << 1)
#define TOP_CTL_RESET		(1 << 4)
#define ISP_STOP_POLLS		60

/* the output channels' buffer queues, see ISP_CH() */
#define ISP_CH_Y_ADDR		0x16c		/* queue a buffer */
#define ISP_CH_Y_DONE		0x174		/* the oldest one done */
#define ISP_CH_DONE_INDEX	0x178		/* its frame's number */
#define ISP_CH_DONE_STAT	0x17c		/* bit 0: none left */
#define ISP_CH_UV_ADDR		0x184
#define ISP_CH_UV_DONE		0x18c
#define ISP_CH_DONE_BANK	0x190
#define ISP_CH_FIFO_CLEAR	0x19c		/* and the next three */

#define ISP_IRQ_CH_DONE(ch)	(1 << (ch))
#define ISP_IRQ_BREAK_FRAME	(1 << 8)
#define ISP_IRQ_OVERFLOW	(1 << 9)
#define ISP_IRQ_OTHER_ERRORS	0x0f8
#define ISP_IRQ_ERRORS		0x3f8
#define ISP_IRQ_USED		0x283f03ff
#define ISP_IRQ_NUM		32

struct tx_isp_subdev *ispcore_sd;

unsigned int isp_err3;			/* counted by the frame channels */
unsigned int fifostatus[ISP_MAX_OUTPUT_VIDEOS];
int (*irq_func_cb[ISP_IRQ_NUM])(void);

static int isp_clk = 100000000;
static bool first_into = true;
static bool csc_switch;
static unsigned int isp_err, isp_err1;
static unsigned int isp_err2[ISP_MAX_OUTPUT_VIDEOS];	/* a frame without a buffer */
static unsigned int isp_overflow, isp_overflow_fstfId, isp_breakfrm;

static struct frame_channel_format isp_output_fmt[] = {
	{ "YUV 4:2:0 semi planar, Y/CbCr", V4L2_PIX_FMT_NV12, 12 },
	{ "YUV 4:2:0 semi planar, Y/CrCb", V4L2_PIX_FMT_NV21, 12 },
	{ "YUV 4:2:2 packed, YCbYCr", V4L2_PIX_FMT_YUYV, 16 },
	{ "YUV 4:2:2 packed, CbYCrY", V4L2_PIX_FMT_UYVY, 16 },
	{ "YUV 4:4:4 packed, YCbCr", V4L2_PIX_FMT_YUV444, 32 },
	{ "RGB565, RGB-5-6-5", V4L2_PIX_FMT_RGB565, 16 },
	{ "BGR24, RGB-8-8-8-3", V4L2_PIX_FMT_BGR24, 24 },
	{ "BGR32, RGB-8-8-8-4", V4L2_PIX_FMT_BGR32, 32 },
	{ "RGB101010, RGB-10-10-10", V4L2_PIX_FMT_RGB310, 32 },
	{ "undetermine", 0, 0 },
};

/*
 * The pattern of a sensor's media bus format: 0 to 3 RGGB, GRBG, BGGR, GBRG,
 * 4 to 19 the ones with infrared.
 */
#define MBUS_BAYER	0x3001
#define MBUS_RGBIR	0x3100		/* and 0x3200, 0x3300: 8, 10 and 12 bits */
#define RGBIR_NUM	16

static const signed char mbus_bayer[] = {
	2, 1, 2, 2, 2, 2, 2, 2, 1, 1, 2, 3, 0, 3, 0, 3, 1, 0, 3, 0,
};

static int mbus_to_pattern(unsigned int code)
{
	if (code >= MBUS_BAYER && code < MBUS_BAYER + ARRAY_SIZE(mbus_bayer))
		return mbus_bayer[code - MBUS_BAYER];
	if (code >= MBUS_RGBIR && code < MBUS_RGBIR + 0x300 && (code & 0xff) < RGBIR_NUM)
		return 4 + (code & 0xff);
	return -EINVAL;
}

/* sensors: calls to all of the core's submodules */

static int ispcore_sensor_ops_release_all_sensor(struct tx_isp_subdev *sd)
{
	int ret = 0;
	int i;

	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		if (!sd->module.submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(sd->module.submods[i]), sensor,
					 release_all_sensor);
		if (ret && ret != -ENOIOCTLCMD)
			break;
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static int ispcore_sensor_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	int ret = 0;
	int i;

	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		if (!sd->module.submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(sd->module.submods[i]), sensor,
					 ioctl, cmd, arg);
		if (ret && ret != -ENOIOCTLCMD)
			break;
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

/* tx_isp_i2c_msg to sensor event */
static const unsigned int i2c_msg_event[TX_ISP_I2C_SET_NUM] = {
	[TX_ISP_I2C_SET_AGAIN] = TX_ISP_EVENT_SENSOR_AGAIN,
	[TX_ISP_I2C_SET_DGAIN] = TX_ISP_EVENT_SENSOR_DGAIN,
	[TX_ISP_I2C_SET_INTEGRATION] = TX_ISP_EVENT_SENSOR_INT_TIME,
	[TX_ISP_I2C_SET_EXPO] = TX_ISP_EVENT_SENSOR_EXPO,
};

/* the sensor's own work, and the new exposure for it */
static irqreturn_t ispcore_irq_thread_handle(struct tx_isp_subdev *sd, void *data)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	int arg = 0;
	int i;

	ispcore_sensor_ops_ioctl(sd, TX_ISP_EVENT_SENSOR_LOGIC, &arg);

	for (i = 0; i < ARRAY_SIZE(core->i2c_msgs); i++) {
		struct tx_isp_i2c_msg *msg = &core->i2c_msgs[i];

		if (!msg->flag)
			continue;
		msg->flag = 0;
		arg = msg->value;
		ispcore_sensor_ops_ioctl(sd, i2c_msg_event[i], &arg);
	}
	return 0;
}

/* registers */

int system_reg_write(unsigned int reg, unsigned int value)
{
	tx_isp_sd_writel(ispcore_sd, reg, value);
	return 0;
}

unsigned int system_reg_read(unsigned int reg)
{
	return tx_isp_sd_readl(ispcore_sd, reg);
}

int system_irq_func_set(int irq, void *func)
{
	irq_func_cb[irq] = func;
	return 0;
}

void tx_isp_enable_irq(struct tx_isp_subdev *sd)
{
	struct tx_isp_irq_device *irqdev = &sd->irqdev;
	unsigned long flags = 0;

	private_spin_lock_irqsave(&irqdev->slock, flags);
	if (irqdev->enable_irq)
		irqdev->enable_irq(irqdev);
	private_spin_unlock_irqrestore(&irqdev->slock, flags);
}

void tx_isp_disable_irq(struct tx_isp_subdev *sd)
{
	struct tx_isp_irq_device *irqdev = &sd->irqdev;
	unsigned long flags = 0;

	private_spin_lock_irqsave(&irqdev->slock, flags);
	if (irqdev->disable_irq)
		irqdev->disable_irq(irqdev);
	private_spin_unlock_irqrestore(&irqdev->slock, flags);
	synchronize_irq(irqdev->irq);	/* the thread may still run; was waited for under the lock */
}

/* the interrupt */

/* after an overflow or a short frame: stop the processing and start it again */
static void ispcore_restart(struct tx_isp_subdev *sd)
{
	unsigned int ctl = tx_isp_sd_readl(sd, ISP_TOP_CTL);
	int i;

	tx_isp_sd_writel(sd, ISP_TOP_CTL, ctl | TOP_CTL_STOP);
	for (i = 0; i < ISP_STOP_POLLS; i++) {
		if (tx_isp_sd_readl(sd, ISP_TOP_STAT) != 1)
			continue;
		ctl &= ~(TOP_CTL_STOP | TOP_CTL_RESET);
		tx_isp_sd_writel(sd, ISP_TOP_CTL, ctl | TOP_CTL_RESET);
		tx_isp_sd_writel(sd, ISP_TOP_CTL, ctl);
		tx_isp_sd_writel(sd, ISP_IRQ_CLEAR, ISP_IRQ_OVERFLOW | ISP_IRQ_BREAK_FRAME);
		tx_isp_sd_writel(sd, ISP_START, 1);
		return;
	}
	ISP_WARNING("retry failed!!!!\n");
}

/* give the frame channel the buffer that is done; "false" if there is none */
static bool ispcore_channel_done(struct tx_isp_subdev *sd, int index)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	struct frame_channel_buffer buf;

	fifostatus[index] = tx_isp_sd_readl(sd, ISP_CH(index, ISP_CH_DONE_STAT));
	if (fifostatus[index] & 1) {
		isp_err2[index]++;
		return false;
	}
	INIT_LIST_HEAD(&buf.entry);
	buf.addr = tx_isp_sd_readl(sd, ISP_CH(index, ISP_CH_Y_DONE));
	buf.priv = tx_isp_sd_readl(sd, ISP_CH(index, ISP_CH_UV_DONE));
	buf.bank_id = tx_isp_sd_readl(sd, ISP_CH(index, ISP_CH_DONE_BANK));
	buf.isp_index = tx_isp_sd_readl(sd, ISP_CH(index, ISP_CH_DONE_INDEX));
	tx_isp_send_event_to_remote(core->chans[index].pad, TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, &buf);
	return true;
}

/*
 * Settings that change between two frames.  With a switch to night the chroma
 * goes off at once, with one to day it comes back a frame later, when the new
 * settings are in use.
 */
static void ispcore_frame_settings(struct tx_isp_core_device *core)
{
	struct isp_core_tuning_driver *tuning = core->tuning;

	if (csc_switch) {
		if (!tuning->ctrls.day_night)
			system_reg_write(ISP_CSC_CLIP, ISP_CHROMA_FULL);
		csc_switch = false;
	}
	if (core->isp_daynight_switch == 1) {
		if (tuning->ctrls.day_night == 1)
			system_reg_write(ISP_CSC_CLIP, ISP_CHROMA_GREY);
		tuning->event(tuning, TX_ISP_EVENT_CORE_DAY_NIGHT, NULL);
		core->isp_daynight_switch = 0;
		csc_switch = true;
	}
	if (core->hflip_change == 1) {
		core->hflip_change = 0;
		tisp_mirror_enable(core->hflip_state != 0);
	}
	if (core->vflip_change == 1) {
		core->vflip_change = 0;
		tisp_flip_enable(core->vflip_state != 0);
	}
	if (first_into) {
		tisp_top_sel();
		first_into = false;
	}
}

static irqreturn_t ispcore_interrupt_service_routine(struct tx_isp_subdev *sd, u32 status, bool *handled)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	irqreturn_t ret = IRQ_HANDLED;
	unsigned int enabled;
	int i;

	status = tx_isp_sd_readl(sd, ISP_IRQ_STATUS);
	tx_isp_sd_writel(sd, ISP_IRQ_CLEAR, status);
	enabled = tx_isp_sd_readl(sd, ISP_IRQ_ENABLE);
	tx_isp_sd_writel(sd, ISP_IRQ_ENABLE, enabled & ~status);

	if (status & ISP_IRQ_ERRORS) {
		ISP_WARNING("ispcore: irq-status %08x\n", status);
		isp_err++;
	}
	if (status & ISP_IRQ_OVERFLOW) {
		if (!isp_overflow_fstfId)
			isp_overflow_fstfId = vic_frame_id;
		isp_overflow++;
	}
	if (status & ISP_IRQ_BREAK_FRAME)
		isp_breakfrm++;
	if (status & ISP_IRQ_OTHER_ERRORS)
		isp_err1++;
	if (status & (ISP_IRQ_OVERFLOW | ISP_IRQ_BREAK_FRAME))
		ispcore_restart(sd);

	if (status & ISP_IRQ_CH_DONE(ISP_FR_VIDEO_CHANNEL) &&
	    ispcore_channel_done(sd, ISP_FR_VIDEO_CHANNEL))
		ispcore_frame_settings(core);
	if (status & ISP_IRQ_CH_DONE(ISP_DS1_VIDEO_CHANNEL))
		ispcore_channel_done(sd, ISP_DS1_VIDEO_CHANNEL);
	if (status & ISP_IRQ_CH_DONE(ISP_DS2_VIDEO_CHANNEL))
		ispcore_channel_done(sd, ISP_DS2_VIDEO_CHANNEL);

	/* the statistics; one of them may ask for the thread */
	for (i = 0; i < ISP_IRQ_NUM; i++) {
		if (status & (1 << i) && irq_func_cb[i]) {
			int r = irq_func_cb[i]();

			if (r != IRQ_HANDLED)
				ret = r;
		}
	}
	tx_isp_sd_writel(sd, ISP_IRQ_ENABLE, enabled);
	return ret;
}

/* the output channels, as the frame channels see them */

static int ispcore_frame_channel_get_fmt(struct tx_isp_subdev_pad *pad, struct frame_image_format *fmt)
{
	struct isp_core_output_channel *chan = pad->priv;

	if (fmt && chan)
		memcpy(fmt, &chan->fmt, sizeof(*fmt));
	return 0;
}

static int ispcore_frame_channel_s_fmt(struct isp_core_output_channel *chan, struct frame_image_format *fmt)
{
	struct tx_isp_core_device *core = chan->priv;
	struct frame_channel_format *format;
	unsigned int height = fmt->pix.height;
	unsigned int i;

	for (i = core->contrl.fmt_start; i <= core->contrl.fmt_end; i++)
		if (isp_output_fmt[i].fourcc == fmt->pix.pixelformat)
			break;
	if (i > core->contrl.fmt_end) {
		ISP_WARNING("%s[%d] unfound the pixelformat = %d\n", __func__, __LINE__,
			  fmt->pix.pixelformat);
		return -EINVAL;
	}
	format = &isp_output_fmt[i];
	if (format->fourcc == V4L2_PIX_FMT_NV12 || format->fourcc == V4L2_PIX_FMT_NV21)
		height = ALIGN(height, 16);
	fmt->pix.bytesperline = fmt->pix.width * format->depth / 8;
	fmt->pix.sizeimage = fmt->pix.bytesperline * height;
	fmt->pix.priv = (unsigned int)format;
	chan->lineoffset = fmt->pix.width * (format->depth / 8);
	return 0;
}

/* scale the sensor's picture, if there is a size for it, then crop */
static void ispcore_fmt_to_attr(struct tx_isp_core_device *core, const struct frame_image_format *fmt,
				struct tisp_channel_attr *attr)
{
	attr->scaler_enable = 1;
	attr->scaler_width = fmt->scaler_enable ? fmt->scaler_out_width : core->vin.vi_max_width;
	attr->scaler_height = fmt->scaler_enable ? fmt->scaler_out_height : core->vin.vi_max_height;
	attr->crop_enable = 1;
	attr->crop_x = fmt->crop_enable ? fmt->crop_left : 0;
	attr->crop_y = fmt->crop_enable ? fmt->crop_top : 0;
	attr->crop_width = fmt->crop_enable ? fmt->crop_width : attr->scaler_width;
	attr->crop_height = fmt->crop_enable ? fmt->crop_height : attr->scaler_height;
}

/* @running: change the size of a channel that streams, else set all of its format */
static int ispcore_frame_channel_set_fmt(struct tx_isp_subdev_pad *pad, struct frame_image_format *fmt,
					 bool running)
{
	struct isp_core_output_channel *chan;
	struct tx_isp_core_device *core;
	struct tisp_channel_attr attr;

	if (IS_ERR_OR_NULL(pad) || IS_ERR_OR_NULL(pad->sd))
		return -EINVAL;
	core = tx_isp_get_subdevdata(pad->sd);
	if (IS_ERR_OR_NULL(core))
		return -EINVAL;

	chan = pad->priv;
	ispcore_fmt_to_attr(core, fmt, &attr);
	if (running) {
		tisp_channel_stop_save();
		tisp_channel_attr_set_crop_scaler(chan->index, &attr);
		tisp_channel_start_restore();
	} else {
		/* an unknown format is only reported: the picture is NV12 then */
		ispcore_frame_channel_s_fmt(chan, fmt);
		tisp_channel_attr_set(pad->index, &attr);
	}
	memcpy(&chan->fmt, fmt, sizeof(*fmt));
	return 0;
}

static int ispcore_frame_channel_streamon(struct tx_isp_subdev_pad *pad)
{
	struct isp_core_output_channel *chan = pad->priv;
	unsigned long flags = 0;

	if (pad->state != TX_ISP_PADSTATE_LINKED)
		return 0;

	private_spin_lock_irqsave(&chan->slock, flags);
	if (chan->state != TX_ISP_MODULE_RUNNING) {
		tisp_channel_start(pad->index);
		chan->state = TX_ISP_MODULE_RUNNING;
		pad->state = TX_ISP_PADSTATE_STREAM;
	}
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return 0;
}

static int ispcore_frame_channel_streamoff(struct tx_isp_subdev_pad *pad)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	struct tx_isp_sensor_attribute *attr;
	unsigned long flags = 0;
	bool running;
	int i;

	if (pad->state != TX_ISP_PADSTATE_STREAM)
		return 0;

	private_spin_lock_irqsave(&chan->slock, flags);
	running = chan->state == TX_ISP_MODULE_RUNNING;
	/* under the lock another process cannot turn the sensor off meanwhile; it may be off: was not checked */
	attr = core->vin.attr;
	if (running && attr) {
		attr->again = 0;
		attr->integration_time = 0;
	}
	private_spin_unlock_irqrestore(&chan->slock, flags);
	if (!running)
		return 0;

	tisp_channel_stop(pad->index);
	for (i = 0; i < 4; i++)
		tx_isp_sd_writel(pad->sd, ISP_CH(chan->index, ISP_CH_FIFO_CLEAR + i * 4), 1);
	chan->state = TX_ISP_MODULE_INIT;
	pad->state = TX_ISP_PADSTATE_LINKED;
	memset(&chan->fmt, 0, sizeof(chan->fmt));
	return 0;
}

static int ispcore_frame_channel_qbuf(struct tx_isp_subdev_pad *pad, struct frame_channel_buffer *buf)
{
	struct isp_core_output_channel *chan = pad->priv;
	struct frame_channel_video_buffer *video;
	unsigned long flags = 0;

	if (pad->link.flag & TX_ISP_PADLINK_LFB)
		return 0;
	if (!buf || !chan) {
		ISP_WARNING("error: %s,%d, buf = %p, chan = %p\n", __func__, __LINE__, buf, chan);
		return 0;
	}

	video = container_of(buf, struct frame_channel_video_buffer, buf);
	video->vb.buf_state = 4;
	private_spin_lock_irqsave(&chan->slock, flags);
	if (chan->fmt.pix.pixelformat != V4L2_PIX_FMT_NV12) {
		/* the lock was kept here, and the next call hung */
		private_spin_unlock_irqrestore(&chan->slock, flags);
		ISP_WARNING("error: %s, %d, not support this format\n", __func__, __LINE__);
		return -1;
	}
	video->vb.buf_state = 5;
	video->vb.qcnt++;
	buf->priv = buf->addr + ALIGN(chan->fmt.pix.height, 16) * chan->fmt.pix.width;
	tx_isp_sd_writel(pad->sd, ISP_CH(chan->index, ISP_CH_Y_ADDR), buf->addr);
	tx_isp_sd_writel(pad->sd, ISP_CH(chan->index, ISP_CH_UV_ADDR), buf->priv);
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return 0;
}

static int ispcore_pad_event_handle(struct tx_isp_subdev_pad *pad, unsigned int event, void *data)
{
	if (pad->type == TX_ISP_PADTYPE_UNDEFINE)
		return 0;

	switch (event) {
	case TX_ISP_EVENT_FRAME_CHAN_GET_FMT:
		return ispcore_frame_channel_get_fmt(pad, data);
	case TX_ISP_EVENT_FRAME_CHAN_SET_FMT:
		return ispcore_frame_channel_set_fmt(pad, data, false);
	case TX_ISP_EVENT_FRAME_CHAN_RESET_FMT:
		return ispcore_frame_channel_set_fmt(pad, data, true);
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_ON:
		return ispcore_frame_channel_streamon(pad);
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_OFF:
		return ispcore_frame_channel_streamoff(pad);
	case TX_ISP_EVENT_FRAME_CHAN_QUEUE_BUFFER:
		return ispcore_frame_channel_qbuf(pad, data);
	default:
		return 0;
	}
}

/* the core itself */

static void ispcore_fill_sensor_info(struct tx_isp_core_device *core, struct tisp_sensor_info *info)
{
	struct tx_isp_sensor_attribute *attr = core->vin.attr;

	memset(info, 0, sizeof(*info));
	info->width = core->vin.vi_max_width;
	info->height = core->vin.vi_max_height;
	/* a longer name ran over the rest of the structure */
	strlcpy(info->name, attr->name, sizeof(info->name));
	info->fps = core->vin.fps;
	info->max_again = attr->max_again;
	info->max_dgain = attr->max_dgain;
	info->again = attr->again;
	info->dgain = attr->dgain;
	info->min_integration_time = attr->min_integration_time;
	info->min_integration_time_native = attr->min_integration_time_native;
	info->max_integration_time_native = attr->max_integration_time_native;
	info->integration_time_limit = attr->integration_time_limit;
	info->integration_time = attr->integration_time;
	info->total_width = attr->total_width;
	info->total_height = attr->total_height;
	info->max_integration_time = attr->max_integration_time;
	info->integration_time_apply_delay = attr->integration_time_apply_delay;
	info->again_apply_delay = attr->again_apply_delay;
	info->dgain_apply_delay = attr->dgain_apply_delay;
	info->one_line_expr_in_us = attr->one_line_expr_in_us;
}

static int ispcore_sync_sensor_attr(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	if (IS_ERR_OR_NULL(core)) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	if (!arg) {
		memset(&core->vin, 0, sizeof(core->vin));
		return 0;
	}
	memcpy(&core->vin, arg, sizeof(core->vin));
	return 0;
}

static int isp_fw_process(void *data)
{
	while (!private_kthread_should_stop())
		tisp_fw_process();
	return 0;
}

static int ispcore_video_s_stream(struct tx_isp_subdev *sd, int enable)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	unsigned long flags = 0;
	int ret = 0;
	int i;

	private_spin_lock_irqsave(&core->slock, flags);
	if (core->state < TX_ISP_MODULE_INIT) {
		private_spin_unlock_irqrestore(&core->slock, flags);
		ISP_ERROR("%s[%d] the device hasn't been inited!\n", __func__, __LINE__);
		return -1;
	}
	private_spin_unlock_irqrestore(&core->slock, flags);

	core->frame_state = 0;
	core->vflip_state = 0;
	core->hflip_state = 0;
	core->frame_sequeue = 0;

	if (enable && core->state == TX_ISP_MODULE_INIT) {
		core->state = TX_ISP_MODULE_RUNNING;
	} else if (!enable && core->state == TX_ISP_MODULE_RUNNING) {
		for (i = 0; i < core->num_chans; i++)
			if (core->chans[i].state == TX_ISP_MODULE_RUNNING)
				ispcore_frame_channel_streamoff(core->chans[i].pad);
		core->state = TX_ISP_MODULE_INIT;
	}

	/* the last one first: the sensor starts when the VIC is ready */
	for (i = TX_ISP_ENTITY_ENUM_MAX_DEPTH - 1; i >= 0; i--) {
		if (!sd->module.submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(sd->module.submods[i]), video, s_stream, enable);
		if (ret && ret != -ENOIOCTLCMD)
			break;
	}

	if (!enable) {
		tx_isp_sd_writel(sd, ISP_IRQ_ENABLE, 0);
		tx_isp_disable_irq(sd);
	} else {
		tx_isp_sd_writel(sd, ISP_IRQ_ENABLE, ISP_IRQ_USED);
		tx_isp_enable_irq(sd);
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static void ispcore_stop(struct tx_isp_core_device *core)
{
	if (core->state == TX_ISP_MODULE_RUNNING)
		ispcore_video_s_stream(&core->sd, 0);
	if (core->state == TX_ISP_MODULE_INIT) {
		private_kthread_stop(core->process_thread);
		core->state = TX_ISP_MODULE_DEINIT;
	}
	tisp_deinit();
}

/* the input's size and, until they are set, the output formats */
static void ispcore_set_input(struct tx_isp_core_device *core)
{
	struct isp_core_input_control *contrl = &core->contrl;
	struct frame_channel_format *format = &isp_output_fmt[contrl->fmt_end];
	int i;

	if (core->vin.mbus.width > ISP_MAX_WIDTH || core->vin.mbus.height > ISP_MAX_HEIGHT) {
		ISP_WARNING("Sensor outputs bigger resolution than that ISP device can't deal with!\n");
		return;
	}
	contrl->inwidth = core->vin.mbus.width;
	contrl->inheight = core->vin.mbus.height;

	for (i = 0; i < core->num_chans; i++) {
		struct frame_pix_format *pix = &core->chans[i].fmt.pix;

		if (!core->chans[i].state)
			continue;
		pix->width = contrl->inwidth;
		pix->height = contrl->inheight;
		pix->pixelformat = format->fourcc;
		pix->bytesperline = pix->width * format->depth / 8;
		pix->sizeimage = pix->bytesperline * pix->height;
	}
}

static int ispcore_core_ops_init(struct tx_isp_subdev *sd, int on)
{
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	struct tisp_sensor_info info;
	unsigned long flags = 0;
	int pattern;

	if (IS_ERR_OR_NULL(core))
		return -EINVAL;
	if (core->state == TX_ISP_MODULE_SLAKE)
		return 0;
	if (!on) {
		ispcore_stop(core);
		return 0;
	}

	if (private_reset_tx_isp_module(TX_ISP_CORE_SUBDEV_ID)) {
		ISP_ERROR("Failed to reset %s\n", sd->module.name);
		return -EINVAL;
	}
	private_spin_lock_irqsave(&core->slock, flags);
	if (core->state != TX_ISP_MODULE_DEINIT) {
		private_spin_unlock_irqrestore(&core->slock, flags);
		ISP_ERROR("Can't init ispcore when its state is %d \n!", core->state);
		return -1;
	}
	private_spin_unlock_irqrestore(&core->slock, flags);

	ispcore_set_input(core);
	pattern = mbus_to_pattern(core->vin.mbus.code);
	if (pattern < 0) {
		ISP_ERROR("%s[%d] the format(0x%08x) of input couldn't be handled!\n",
			  __func__, __LINE__, core->vin.mbus.code);
		pattern = 0;
	}
	ispcore_fill_sensor_info(core, &info);
	info.bayer = pattern;
	if (tisp_init(&info)) {
		/* the original went on, and its process used an event queue that was never set up */
		ISP_ERROR("%s[%d] Failed to start the firmware!\n", __func__, __LINE__);
		tisp_deinit();
		return -EINVAL;
	}

	core->process_thread = private_kthread_run(isp_fw_process, NULL, "isp_fw_process");
	if (IS_ERR_OR_NULL(core->process_thread)) {
		ISP_ERROR("%s[%d] kthread_run was failed!\n", __func__, __LINE__);
		tisp_deinit();	/* the next start would lose all its buffers */
		return -EINVAL;
	}
	txx_fw_thread_prio(core->process_thread);
	core->state = TX_ISP_MODULE_INIT;
	return 0;
}

static int ispcore_core_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	int ret = 0;
	int i;

	/* the core first, then its submodules */
	for (i = -1; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		struct tx_isp_subdev *sub = sd;

		if (i >= 0) {
			if (!sd->module.submods[i])
				continue;
			sub = module_to_subdev(sd->module.submods[i]);
		}
		switch (cmd) {
		case TX_ISP_EVENT_SUBDEV_INIT:
			ret = tx_isp_subdev_call(sub, core, init, *(int *)arg);
			break;
		case TX_ISP_EVENT_SYNC_SENSOR_ATTR:
			ret = tx_isp_subdev_call(sub, sensor, sync_sensor_attr, arg);
			break;
		default:
			return 0;
		}
		if (ret && ret != -ENOIOCTLCMD) {
			if (i < 0)
				ISP_ERROR("%s %d Failed to ioctl!\n", __func__, __LINE__);
			return ret;
		}
	}
	return 0;
}

static int ispcore_link_setup(const struct tx_isp_subdev_pad *local,
			      const struct tx_isp_subdev_pad *remote, u32 flags)
{
	return 0;
}

/* call a function of each submodule until one fails */
#define ispcore_for_submods(core, func, what) do {						\
	int _i;											\
												\
	for (_i = 0; _i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; _i++) {					\
		struct tx_isp_module *_m = (core)->sd.module.submods[_i];			\
		int _ret;									\
												\
		if (IS_ERR_OR_NULL(_m))								\
			continue;								\
		_ret = tx_isp_subdev_call(module_to_subdev(_m), internal, func);		\
		if (_ret && _ret != -ENOIOCTLCMD) {						\
			ISP_ERROR("Failed to " what " %s\n", _m->name);				\
			break;									\
		}										\
	}											\
} while (0)

static int ispcore_activate_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	int i;

	if (IS_ERR_OR_NULL(core))
		return -EINVAL;
	if (core->state != TX_ISP_MODULE_SLAKE)
		return 0;

	for (i = 0; i < sd->clk_num; i++) {
		if (private_clk_get_rate(sd->clks[i]) != DUMMY_CLOCK_RATE) {
			int clk = get_isp_clk();

			if (clk)
				isp_clk = clk;
			private_clk_set_rate(sd->clks[i], isp_clk);
		}
		private_clk_enable(sd->clks[i]);
	}
	for (i = 0; i < core->num_chans; i++) {
		if (core->chans[i].state != TX_ISP_MODULE_SLAKE) {
			ISP_ERROR("The state of channel%d is invalid when be activated!\n", i);
			return -1;
		}
		core->chans[i].state = TX_ISP_MODULE_ACTIVATE;
	}
	core->tuning->event(core->tuning, TX_ISP_EVENT_ACTIVATE_MODULE, NULL);
	ispcore_for_submods(core, activate_module, "activate");
	core->state = TX_ISP_MODULE_ACTIVATE;
	return 0;
}

static int ispcore_slake_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	int i;

	if (IS_ERR_OR_NULL(core))
		return -EINVAL;
	if (core->state == TX_ISP_MODULE_SLAKE)
		return 0;

	if (core->state > TX_ISP_MODULE_DEINIT) {
		ISP_WARNING("%s,%d: \n", __func__, __LINE__);
		ispcore_core_ops_init(sd, 0);
	}
	for (i = 0; i < core->num_chans; i++)
		core->chans[i].state = TX_ISP_MODULE_SLAKE;
	core->tuning->event(core->tuning, TX_ISP_EVENT_SLAVE_MODULE, NULL);
	core->state = TX_ISP_MODULE_SLAKE;
	ispcore_for_submods(core, slake_module, "slake");
	ISP_INFO("%s,%d: \n", __func__, __LINE__);
	for (i = sd->clk_num - 1; i >= 0; i--)
		private_clk_disable(sd->clks[i]);
	return 0;
}

struct tx_isp_subdev_internal_ops ispcore_internal_ops = {
	.activate_module = ispcore_activate_module,
	.slake_module = ispcore_slake_module,
};

static struct tx_isp_subdev_core_ops ispcore_subdev_core_ops = {
	.init = ispcore_core_ops_init,
	.ioctl = ispcore_core_ops_ioctl,
	.interrupt_service_routine = ispcore_interrupt_service_routine,
	.interrupt_service_thread = ispcore_irq_thread_handle,
};

static struct tx_isp_subdev_video_ops ispcore_subdev_video_ops = {
	.s_stream = ispcore_video_s_stream,
	.link_setup = ispcore_link_setup,
};

static struct tx_isp_subdev_sensor_ops ispcore_sensor_ops = {
	.release_all_sensor = ispcore_sensor_ops_release_all_sensor,
	.sync_sensor_attr = ispcore_sync_sensor_attr,
	.ioctl = ispcore_sensor_ops_ioctl,
};

static struct tx_isp_subdev_ops core_subdev_ops = {
	.core = &ispcore_subdev_core_ops,
	.video = &ispcore_subdev_video_ops,
	.sensor = &ispcore_sensor_ops,
	.internal = &ispcore_internal_ops,
};

/* the /proc entry */

static const char *isp_pattern_name(unsigned int code)
{
	static const char * const bayer[] = { "RGGB", "GRBG", "BGGR", "GBRG" };
	static const char * const rgbir[RGBIR_NUM] = {
		"RGGB", "RGGB", "RGGB", "BIGR", "GRBI", "GBRI", "IRBG", "IBRG",
		"RGGI", "BGGI", "GRIG", "GBIG", "GIRG", "SGIBG", "IGGR", "IGGB",
	};
	int pattern = mbus_to_pattern(code);

	switch (code) {
	case V4L2_MBUS_FMT_SBGGR10_2X8_PADHI_BE ... V4L2_MBUS_FMT_SBGGR10_2X8_PADLO_LE:
	case V4L2_MBUS_FMT_SGRBG10_DPCM8_1X8:
	case V4L2_MBUS_FMT_SBGGR10_DPCM8_1X8 ... V4L2_MBUS_FMT_SRGGB10_DPCM8_1X8:
		pattern = -1;	/* the core takes these, but they are not listed */
	}
	if (pattern < 0)
		return "The format of isp input is RGB or YUV422";
	return pattern < 4 ? bayer[pattern] : rgbir[pattern - 4];
}

static int isp_info_show_locked(struct seq_file *m)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata((struct tx_isp_subdev *)m->private);
	struct isp_core_tuning_driver *tuning = core->tuning;
	struct tisp_wb_attr wb;
	struct tisp_ae_min ae_min;
	struct tisp_ev_attr ev;
	int len = 0;

	len += private_seq_printf(m, "****************** ISP INFO **********************\n");
	if (core->state < TX_ISP_MODULE_RUNNING)
		return len + private_seq_printf(m, "sensor doesn't work, please enable sensor\n");

	tisp_g_ev_attr(&ev);
	tisp_g_ae_min((u32 *)&ae_min);
	tisp_g_wb_attr(&wb);

	len += private_seq_printf(m, "Software Version : %s\n", TX_ISP_VERSION);
	len += private_seq_printf(m, "Firmware Version : %s\n", TX_ISP_FW_VERSION);
	len += private_seq_printf(m, "SENSOR NAME : %s\n", core->vin.attr->name);
	len += private_seq_printf(m, "SENSOR OUTPUT WIDTH : %d\n", core->vin.mbus.width);
	len += private_seq_printf(m, "SENSOR OUTPUT HEIGHT : %d\n", core->vin.mbus.height);
	len += private_seq_printf(m, "ISP OUTPUT FPS : %d / %d\n", core->vin.fps >> 16, core->vin.fps & 0xffff);
	len += private_seq_printf(m, "SENSOR OUTPUT RAW PATTERN : %s\n", isp_pattern_name(core->vin.mbus.code));
	len += private_seq_printf(m, "ISP Top Value : 0x%x\n", tisp_top_read());
	len += private_seq_printf(m, "ISP Runing Mode : %s\n", tisp_day_or_night_g_ctrl() == 1 ? "Night" : "Day");
	len += private_seq_printf(m, "SENSOR Integration Time : %d lines\n", ev.integration_time);
	len += private_seq_printf(m, "SENSOR analog gain : %d\n", ev.again_log2);
	len += private_seq_printf(m, "MAX SENSOR analog gain : %d\n", ev.max_again_log2);
	len += private_seq_printf(m, "SENSOR digital gain : %d\n", ev.dgain_log2);
	len += private_seq_printf(m, "MAX SENSOR digital gain : %d\n", ev.max_dgain_log2);
	len += private_seq_printf(m, "ISP digital gain : %d\n", ev.isp_dgain_log2);
	len += private_seq_printf(m, "MAX ISP digital gain : %d\n", ev.max_isp_dgain_log2);
	len += private_seq_printf(m, "ISP Tgain DB : %d\n", ev.tgain_db);
	len += private_seq_printf(m, "ISP EV value: %d\n", ev.ev);
	len += private_seq_printf(m, "ISP EV value log2: %d\n", ev.ev_log2);
	len += private_seq_printf(m, "ISP EV value us: %d\n", ev.integration_time_us);
	len += private_seq_printf(m, "ISP EV min int: %d\n", ae_min.integration_time);
	len += private_seq_printf(m, "ISP EV min again: %d\n", ae_min.again);
	/* no division by zero before the first statistics */
	len += private_seq_printf(m, "ISP WB weighted rgain: %d\n", wb.stat[2] ? 0x10000 / wb.stat[2] : 0);
	len += private_seq_printf(m, "ISP WB weighted bgain: %d\n", wb.stat[3] ? 0x10000 / wb.stat[3] : 0);
	len += private_seq_printf(m, "Saturation : %d\n", tuning->ctrls.saturation);
	len += private_seq_printf(m, "Saturation : %d\n", tisp_get_saturation());
	len += private_seq_printf(m, "Sharpness : %d\n", tisp_get_sharpness());
	len += private_seq_printf(m, "Contrast : %d\n", tisp_get_contrast());
	len += private_seq_printf(m, "Brightness : %d\n", tisp_get_brightness());
	len += private_seq_printf(m, "Antiflicker : %d\n", tuning->ctrls.flicker);
	len += private_seq_printf(m, "debug : %d,%d,(%d,%d,%d),%d,%d(%u),%d\n", isp_err, isp_err1,
				  isp_err2[0], isp_err2[1], isp_err2[2], isp_err3,
				  isp_overflow, isp_overflow_fstfId, isp_breakfrm);
	return len;
}

static int isp_info_show(struct seq_file *m, void *v)
{
	int len;

	tx_isp_entry_lock();
	len = isp_info_show_locked(m);
	tx_isp_entry_unlock();
	return len;
}

static int dump_isp_info_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, isp_info_show, PDE_DATA(inode), 0x2000);
}

static struct file_operations isp_info_proc_fops = {
	.read = private_seq_read,
	.open = dump_isp_info_open,
	.llseek = private_seq_lseek,
	.release = private_single_release,
};

/* the driver */

static int isp_core_output_channel_init(struct tx_isp_core_device *core)
{
	struct isp_core_output_channel *chans;
	int i;

	core->num_chans = core->sd.num_outpads;
	chans = private_kmalloc(core->num_chans * sizeof(*chans), GFP_KERNEL);
	if (!chans) {
		ISP_ERROR("Failed to allocate output channels\n");
		return -ENOMEM;
	}
	memset(chans, 0, core->num_chans * sizeof(*chans));

	for (i = 0; i < core->num_chans; i++) {
		struct isp_core_output_channel *chan = &chans[i];
		struct tx_isp_subdev_pad *pad = &core->sd.outpads[i];

		chan->index = i;
		chan->pad = pad;
		if (pad->type == TX_ISP_PADTYPE_UNDEFINE) {
			chan->state = TX_ISP_MODULE_UNDEFINE;
			continue;
		}
		switch (i) {
		case ISP_FR_VIDEO_CHANNEL:
			chan->max_width = 2688;
			chan->max_height = 2048;
			chan->has_crop = true;
			break;
		case ISP_DS1_VIDEO_CHANNEL:
			chan->max_width = 1920;
			chan->max_height = 1080;
			chan->has_crop = true;
			chan->has_scaler = true;
			break;
		}
		chan->min_width = 128;
		chan->min_height = 128;
		chan->state = TX_ISP_MODULE_SLAKE;
		private_spin_lock_init(&chan->slock);
		chan->priv = core;
		pad->event = ispcore_pad_event_handle;
		pad->priv = chan;
	}
	core->chans = chans;
	return 0;
}

static int tx_isp_core_probe(struct platform_device *pdev)
{
	struct tx_isp_core_device *core;

	core = private_kmalloc(sizeof(*core), GFP_KERNEL);
	if (!core) {
		ISP_ERROR("Failed to allocate the ISP core device\n");
		return -ENOMEM;
	}
	memset(core, 0, sizeof(*core));
	if (tx_isp_subdev_init(pdev, &core->sd, &core_subdev_ops)) {
		ISP_ERROR("Failed to init isp module %s\n", pdev->name);
		private_kfree(core);
		return -ENOMEM;
	}
	private_spin_lock_init(&core->slock);
	private_mutex_init(&core->mlock);
	core->pdata = pdev->dev.platform_data;

	if (isp_core_output_channel_init(core)) {
		ISP_ERROR("Failed to init output channels!\n");
		goto err_channels;
	}
	core->tuning = isp_core_tuning_init(&core->sd);
	if (!core->tuning) {
		ISP_ERROR("Failed to init tuning module!\n");
		goto err_tuning;
	}

	core->state = TX_ISP_MODULE_SLAKE;
	private_platform_set_drvdata(pdev, &core->sd);
	tx_isp_set_subdevdata(&core->sd, core);
	tx_isp_set_subdev_nodeops(&core->sd, (struct file_operations *)core->tuning->fops);
	tx_isp_set_subdev_debugops(&core->sd, &isp_info_proc_fops);
	ispcore_sd = &core->sd;
	sensor_early_init(core);
	return 0;

err_tuning:
	private_kfree(core->chans);
err_channels:
	tx_isp_subdev_deinit(&core->sd);
	private_kfree(core);
	return -EINVAL;
}

static int __txx_remove tx_isp_core_remove(struct platform_device *pdev)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(private_platform_get_drvdata(pdev));

	/*
	 * Stop everything first, as long as all of it is there: stopping needs
	 * the tuning device, the firmware's buffers and the registers.
	 */
	if (core->state > TX_ISP_MODULE_SLAKE)
		ispcore_slake_module(&core->sd);
	private_platform_set_drvdata(pdev, NULL);
	tx_isp_subdev_deinit(&core->sd);	/* the node and the interrupt */
	isp_core_tuning_deinit(core->tuning);
	sensor_early_exit();
	ispcore_sd = NULL;
	private_kfree(core->chans);
	private_kfree(core);
	return 0;
}

struct platform_driver tx_isp_core_driver = {
	.probe = tx_isp_core_probe,
	.remove = txx_remove_p(tx_isp_core_remove),
	.driver = {
		.name = TX_ISP_CORE_NAME,
		.owner = THIS_MODULE,
	},
};
