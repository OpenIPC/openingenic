/*
 * The T23 ISP core as a subdevice: its state, its output channels, its
 * interrupt and the "isp-m0" entry in /proc.  The picture processing itself
 * is in the tiziano-*.c files.
 *
 * The core processes the pictures of two sensors in turn.  After each one an
 * interrupt of its own, ISP_TURN_IRQ, asks for the other sensor's settings and
 * buffers: see ispcore_next_sensor().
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
#include <linux/workqueue.h>

#include <txx-funcs.h>
#include "include/tx-isp-common.h"
#include "include/tx-isp-debug.h"
#include "tx-isp-core.h"
#include "tx-isp-core-tuning.h"
#include "tx-isp-ivdc.h"
#include "tiziano-api.h"
#include "tiziano-msca.h"

#define TX_ISP_VERSION		"H20230726b-double"

#define ISP_MAX_WIDTH		4096
#define ISP_MAX_HEIGHT		4096

/* registers of the interrupt block, ISP_IRQ_* bits below */
#define ISP_IRQ_ENABLE		0x00b0
#define ISP_IRQ_STATUS		0x00b4
#define ISP_IRQ_CLEAR		0x00b8
#define ISP_TURN_ENABLE		0x00c0	/* the same three for the change between the sensors */
#define ISP_TURN_CLEAR		0x00c4
#define ISP_TURN_STATUS		0x00c8
#define ISP_TURN_IRQ		(1 << 15)
#define ISP_TURN_DONE		0xe0000	/* the next picture may begin */
#define ISP_RESET		0x0020
#define ISP_STOP_REQ		0x0024
#define ISP_STOP_ACK		0x0028
#define ISP_RESET_CORE		(1 << 2)

/* the output channels' buffer queues */
#define ISP_CH(ch, reg)		(0xd100 + (ch) * 0x100 + (reg))
#define ISP_CH_Y_DONE		0x38		/* the oldest buffer done */
#define ISP_CH_DONE_STAT	0x3c		/* bit 0: none left */
#define ISP_CH_UV_DONE		0x58
#define ISP_CH_DONE_BANK	0x7		/* bits of UV_DONE */

#define ISP_IRQ_CH_DONE(ch)	(1 << (ch))
#define ISP_IRQ_BREAK_FRAME	(1 << 8)
#define ISP_IRQ_OVERFLOW	(1 << 9)
#define ISP_IRQ_FRAME_START	(1 << 12)
#define ISP_IRQ_IP_DONE		(1 << 13)
#define ISP_IRQ_ERRORS		0x3f8
#define ISP_IRQ_NUM		32

/* core->isp_daynight_switch */
enum {
	DAYNIGHT_SWITCH = 1,
	DAYNIGHT_CHROMA_FULL,	/* these two are only cleared */
	DAYNIGHT_CHROMA_GREY,
};

/*
 * "get_vb" of the /proc entry: the next frame's start, its end, the start
 * after that.  Nothing waits for the end any more, so it never succeeds.
 */
enum {
	VB_WAIT_START = 1,
	VB_WAIT_END,
	VB_WAIT_NEXT,
	VB_DONE,
};

#define ANTIFLICKER_NODES	120

struct tx_isp_subdev *ispcore_sd;

unsigned int isp_err3;			/* counted by the frame channels */
int isp_ch0_pre_dequeue_time;		/* ms, 0: off */
int isp_ch1_dequeue_delay_time;		/* ms */
int isp_day_night_switch_drop_frame_num;	/* a module parameter; with two sensors it and the counters have no effect */
unsigned char isp_day_night_switch_drop_frame_cnt[ISP_MAX_OUTPUT_VIDEOS];
unsigned char isp_day_night_switch_drop_frame_cnt_pdq_interrupt;
unsigned char isp_core_debug_type;	/* 1: the next read shows the "get_vb" result */
unsigned char vi_num;			/* the sensor whose picture is processed */
struct frame_channel_buffer ch1_buf;
int (*irq_func_cb[ISP_IRQ_NUM])(int dev);

extern int isp_ch0_pre_dequeue_interrupt_process;	/* the frame channels' */
extern int isp_ch0_pre_dequeue_valid_lines;

static int first_into = 1;
static unsigned int frame_num;		/* of both sensors */
static unsigned char frame_vb_measure;
static struct timeval tv_frame_start, tv_frame_start_next;
static unsigned int isp_err, isp_overflow, isp_breakfrm;
static unsigned int isp_ip_frm_done;
static unsigned int isp_chx_down[TISP_SENSORS][ISP_MAX_OUTPUT_VIDEOS];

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
 * The pattern of a sensor's media bus format: 0 to 3 RGGB, BGGR, GRBG, GBRG,
 * 4 to 19 the ones with infrared, 20 YUV.
 */
#define BAYER_YUV	20
#define MBUS_BAYER	0x3001
#define MBUS_RGBIR	0x3100		/* and 0x3200, 0x3300: 8, 10 and 12 bits */
#define RGBIR_NUM	16

static const signed char mbus_bayer[] = {
	1, 2, 1, 1, 1, 1, 1, 1, 2, 2, 1, 3, 0, 3, 0, 3, 2, 0, 3, 0,
};

static int mbus_to_pattern(unsigned int code)
{
	if (code == V4L2_MBUS_FMT_YUYV8_1X16 || code == V4L2_MBUS_FMT_UYVY8_1X16)
		return BAYER_YUV;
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
static const unsigned int i2c_msg_event[TX_ISP_I2C_SET_BUTTON] = {
	[TX_ISP_I2C_SET_AGAIN] = TX_ISP_EVENT_SENSOR_AGAIN,
	[TX_ISP_I2C_SET_AGAIN_SHORT] = TX_ISP_EVENT_SENSOR_AGAIN_SHORT,
	[TX_ISP_I2C_SET_DGAIN] = TX_ISP_EVENT_SENSOR_DGAIN,
	[TX_ISP_I2C_SET_INTEGRATION] = TX_ISP_EVENT_SENSOR_INT_TIME,
	[TX_ISP_I2C_SET_INTEGRATION_SHORT] = TX_ISP_EVENT_SENSOR_INT_TIME_SHORT,
	[TX_ISP_I2C_SET_VFLIP] = TX_ISP_EVENT_SENSOR_VFLIP,
	[TX_ISP_I2C_SET_EXPO] = TX_ISP_EVENT_SENSOR_EXPO,
};

/* pass a sensor's setting on to it */
static void ispcore_send_i2c_msg(struct tx_isp_core_device *core, int vi, int i)
{
	struct tx_isp_i2c_msg *msg = &core->i2c_msgs[vi][i];
	struct tx_isp_dualcamer_sensorevent event = { .sensor_id = vi, .value = msg->value };

	ispcore_sensor_ops_ioctl(&core->sd, i2c_msg_event[i], &event);
	msg->flag = 0;
}

/*
 * Sensors with "expo_fs" get it at the frame's start, others in the interrupt
 * thread; the first sensor decides for both.  The original gave the sensors a
 * zero and a word of the stack here.
 */
void ispcore_irq_fs_work(struct work_struct *work)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(ispcore_sd);
	int i, vi;

	for (i = 0; i < TX_ISP_I2C_SET_BUTTON; i++)
		for (vi = 0; vi < TISP_SENSORS; vi++)
			if (core->i2c_msgs[vi][i].flag && i != TX_ISP_I2C_SET_VFLIP &&
			    core->vin[0].attr->expo_fs == 1)
				ispcore_send_i2c_msg(core, vi, i);
}

static irqreturn_t ispcore_irq_thread_handle(struct tx_isp_subdev *sd, void *data)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	struct tx_isp_dualcamer_sensorevent arg = { 0, 0 };
	int i, vi;

	if (!tisp_msca_state())
		tisp_msca_Shd_ctrl(TISP_DEV);
	tx_isp_subdev_call(sd, sensor, ioctl, TX_ISP_EVENT_SENSOR_LOGIC, &arg);

	/*
	 * The original gave the flip's value as the sensor's number, which took
	 * a sensor from behind the table.
	 */
	for (i = 0; i < TX_ISP_I2C_SET_BUTTON; i++)
		for (vi = 0; vi < TISP_SENSORS; vi++)
			if (core->i2c_msgs[vi][i].flag &&
			    (i == TX_ISP_I2C_SET_VFLIP || !core->vin[0].attr->expo_fs))
				ispcore_send_i2c_msg(core, vi, i);
	return 0;
}

/* early and late buffers */

static void isp_sleep_ms(long secs, unsigned long nsecs)
{
	ktime_t timeout = private_ktime_set(secs, nsecs);

	private_set_current_state(TASK_UNINTERRUPTIBLE);
	private_schedule_hrtimeout(&timeout, HRTIMER_MODE_REL);
}

/*
 * isp_ch0_pre_dequeue_time after the frame's start: tell channel 0 that there
 * is a frame (the lines written so far are not known here).
 */
void isp_pre_frame_dequeue(struct work_struct *work)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(ispcore_sd);
	struct frame_channel_buffer buf = { .pre_dequeue = 1 };

	isp_sleep_ms(isp_ch0_pre_dequeue_time / 1000,
		     isp_ch0_pre_dequeue_time % 1000 * 1000000);
	buf.lines = core->vin[0].vi_max_height << 16;
	tx_isp_send_event_to_remote(core->chans[ISP_FR_VIDEO_CHANNEL].pad,
				    TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, &buf);
}

/* channel 1's buffer is given back isp_ch1_dequeue_delay_time after it is done */
void isp_ch1_frame_dequeue_delay(struct work_struct *work)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(ispcore_sd);

	isp_sleep_ms(isp_ch1_dequeue_delay_time / 1000, isp_ch1_dequeue_delay_time * 1000000);
	tx_isp_send_event_to_remote(core->chans[ISP_DS1_VIDEO_CHANNEL].pad,
				    TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, &ch1_buf);
}

DECLARE_WORK(fs_work, ispcore_irq_fs_work);
DECLARE_WORK(ch1_frame_dequeue_delay, isp_ch1_frame_dequeue_delay);
DECLARE_WORK(pre_frame_dequeue, isp_pre_frame_dequeue);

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

int system_irq_func_set(int dev, int irq, void *func)
{
	irq_func_cb[irq] = func;
	return 0;
}

int mbus_to_bayer_write(unsigned int code)
{
	int pattern = mbus_to_pattern(code);

	if (pattern < 0 || pattern > 3) {
		ISP_ERROR("%s[%d] the format(0x%08x) of input couldn't be handled!\n",
			  __func__, __LINE__, code);
		return 0;
	}
	system_reg_write(ISP_BAYER, pattern);
	return 0;
}

/* called by the frame channels' debug node */
void dump_msca_regs(void)
{
}

/* reset the processing after an overflow or a short frame */
static void exception_handle(void)
{
	unsigned int reset;

	system_reg_write(ISP_STOP_REQ, system_reg_read(ISP_STOP_REQ) | 1);
	while (!(system_reg_read(ISP_STOP_ACK) & 1))
		;
	reset = system_reg_read(ISP_RESET);
	system_reg_write(ISP_RESET, reset | ISP_RESET_CORE);
	system_reg_write(ISP_RESET, reset & ~ISP_RESET_CORE);
	system_reg_write(ISP_START, 1);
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

/*
 * In direct mode the picture goes to the encoder, and the addresses only stand
 * for it: the first sensor's with direct_mode 1, both's with 2.  The IVDC
 * reports it, not the core.
 */
static bool ispcore_is_direct(const struct isp_core_output_channel *chan)
{
	if (chan->index == ISP_CHAN(0, ISP_FR_VIDEO_CHANNEL))
		return direct_mode == 1 || direct_mode == 2;
	return chan->index == ISP_CHAN(1, ISP_FR_VIDEO_CHANNEL) && direct_mode == 2;
}

/* the hardware has written to the first buffer it got; in direct mode that waits for the next turn */
static void ispcore_buffer_done(struct isp_core_output_channel *chan, unsigned int addr)
{
	struct frame_channel_buffer *node;

	if (list_empty(&chan->busy)) {
		ISP_WARNING("[%s, %d]: The linked list is empty !!!\n", __func__, __LINE__);
		return;
	}
	node = list_first_entry(&chan->busy, struct frame_channel_buffer, entry);
	if (node->addr == addr)
		list_move_tail(&node->entry, ispcore_is_direct(chan) ? &chan->queue : &chan->free);
}

/* give the frame channel all buffers that are done */
static void ispcore_channel_done(struct tx_isp_subdev *sd, int index)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	struct isp_core_output_channel *chan = &core->chans[ISP_CHAN(vi_num, index)];

	isp_chx_down[vi_num][index]++;
	while (!(tx_isp_sd_readl(sd, ISP_CH(index, ISP_CH_DONE_STAT)) & 1)) {
		struct frame_channel_buffer buf = { .lines = 0 };
		unsigned int uv;

		/* in this order: the read of the luma address takes both from the FIFO */
		buf.addr = tx_isp_sd_readl(sd, ISP_CH(index, ISP_CH_Y_DONE)) & ~ISP_CH_DONE_BANK;
		uv = tx_isp_sd_readl(sd, ISP_CH(index, ISP_CH_UV_DONE));
		buf.bank_id = uv & ISP_CH_DONE_BANK;
		buf.priv = uv & ~ISP_CH_DONE_BANK;
		ispcore_buffer_done(chan, buf.addr);

		if (index == ISP_FR_VIDEO_CHANNEL && direct_mode) {
			tisp_msca_addr_fifo_write(chan->index, buf.addr, buf.priv);
		} else if (index == ISP_DS1_VIDEO_CHANNEL && isp_ch1_dequeue_delay_time) {
			ch1_buf = buf;
			private_schedule_work(&ch1_frame_dequeue_delay);
		} else {
			tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, &buf);
		}
	}
}

/* settings that change between two frames */
static void ispcore_frame_settings(struct tx_isp_core_device *core)
{
	struct isp_core_tuning_driver *tuning = core->tuning;
	unsigned char vi;

	if (tuning)
		tuning->event(tuning, TX_ISP_EVENT_CORE_FRAME_DONE, NULL);

	for (vi = 0; vi < TISP_SENSORS; vi++) {
		switch (core->isp_daynight_switch[vi]) {
		case DAYNIGHT_SWITCH:
			if (tuning && tuning->ctrls.day_night[vi] == 1)
				tuning->event(tuning, TX_ISP_EVENT_CORE_DAY_NIGHT, &vi);
			/* fall through */
		case DAYNIGHT_CHROMA_FULL:
		case DAYNIGHT_CHROMA_GREY:
			core->isp_daynight_switch[vi] = 0;
			break;
		}
	}

	/* the sensor flipped its picture, and with it the pattern */
	if (core->vin[0].shvflip == 1 && core->vin[0].mbus_change == 1) {
		mbus_to_bayer_write(core->vin[0].mbus.code);
		core->vin[0].mbus_change = 0;
	}
	if (first_into) {
		tisp_top_sel(TISP_DEV);
		first_into = 0;
	}
}

/*
 * The core stands between two pictures, and the next one is the other
 * sensor's: give it that one's settings and a buffer for each channel.
 * A channel without a buffer is off for this picture.
 */
static void ispcore_next_sensor(struct tx_isp_subdev *sd, struct tx_isp_core_device *core)
{
	int ch;

	frame_num++;
	vi_num = frame_num % TISP_SENSORS;
	tisp_rcfg_cfg_trig(vi_num);

	for (ch = 0; ch < ISP_MAX_OUTPUT_VIDEOS; ch++) {
		struct isp_core_output_channel *chan = &core->chans[ISP_CHAN(vi_num, ch)];
		struct frame_channel_buffer *node;

		if (list_empty(&chan->queue)) {
			tisp_msca_chx_en(ch, 0);
			continue;
		}
		node = list_first_entry(&chan->queue, struct frame_channel_buffer, entry);
		tisp_msca_addr_fifo_write(ch, node->addr, node->priv);
		list_move_tail(&node->entry, &chan->busy);
		tisp_msca_chx_en(ch, 1);
	}
	tx_isp_sd_writel(sd, ISP_TURN_DONE, 1);
}

static irqreturn_t ispcore_interrupt_service_routine(struct tx_isp_subdev *sd, u32 status, bool *handled)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	irqreturn_t ret = IRQ_HANDLED;
	u32 turn;
	int i;

	turn = tx_isp_sd_readl(sd, ISP_TURN_STATUS);
	tx_isp_sd_writel(sd, ISP_TURN_CLEAR, turn);
	status = tx_isp_sd_readl(sd, ISP_IRQ_STATUS);
	tx_isp_sd_writel(sd, ISP_IRQ_CLEAR, status);
	if (status & ISP_IRQ_ERRORS)
		isp_err++;
	if (core->bypass == 1)
		return IRQ_HANDLED;

	if (status & ISP_IRQ_FRAME_START)
		private_schedule_work(&fs_work);

	if (status & ISP_IRQ_OVERFLOW) {
		if (core->wdr_en)
			exception_handle();
		isp_overflow++;
	}
	if (status & ISP_IRQ_BREAK_FRAME) {
		if (core->wdr_en)
			exception_handle();
		isp_breakfrm++;
	}

	if (status & ISP_IRQ_FRAME_START) {
		if (frame_vb_measure == VB_WAIT_START) {
			private_do_gettimeofday(&tv_frame_start);
			frame_vb_measure = VB_WAIT_END;
		}
		if (frame_vb_measure == VB_WAIT_NEXT) {
			private_do_gettimeofday(&tv_frame_start_next);
			frame_vb_measure = VB_DONE;
		}
		if (isp_ch0_pre_dequeue_time)
			private_schedule_work(&pre_frame_dequeue);
	}
	if (status & ISP_IRQ_IP_DONE)
		isp_ip_frm_done++;

	if (status & ISP_IRQ_CH_DONE(ISP_FR_VIDEO_CHANNEL)) {
		ispcore_channel_done(sd, ISP_FR_VIDEO_CHANNEL);
		ispcore_frame_settings(core);
	}
	if (status & ISP_IRQ_CH_DONE(ISP_DS1_VIDEO_CHANNEL))
		ispcore_channel_done(sd, ISP_DS1_VIDEO_CHANNEL);
	if (status & ISP_IRQ_CH_DONE(ISP_DS2_VIDEO_CHANNEL))
		ispcore_channel_done(sd, ISP_DS2_VIDEO_CHANNEL);

	/* the statistics; one of them may ask for the thread */
	for (i = 0; i < ISP_IRQ_NUM; i++) {
		if (status & (1 << i) && irq_func_cb[i]) {
			int r = irq_func_cb[i](vi_num);

			if (r != IRQ_HANDLED)
				ret = r;
		}
	}

	if (turn & ISP_TURN_IRQ)
		ispcore_next_sensor(sd, core);
	return ret;
}

/* the output channels, as the frame channels see them */

static int ispcore_frame_channel_get_fmt(struct tx_isp_subdev_pad *pad, struct frame_image_format *fmt)
{
	struct isp_core_output_channel *chan = pad->priv;
	struct tx_isp_core_device *core;

	if (!fmt || !chan)
		return 0;

	core = chan->priv;
	if (core->bypass != 1) {
		memcpy(fmt, &chan->fmt, sizeof(*fmt));
		return 0;
	}
	/* the sensor's picture */
	fmt->pix.width = chan->fmt.pix.width;
	fmt->pix.height = chan->fmt.pix.height;
	fmt->pix.pixelformat = V4L2_PIX_FMT_SRGGB12;
	fmt->pix.sizeimage = fmt->pix.width * fmt->pix.height * 2;
	fmt->crop_enable = false;
	fmt->scaler_enable = false;
	return 0;
}

/* give the submodules the raw pipe, or take it away; "false" if one failed */
static bool ispcore_set_raw_pipe(struct tx_isp_subdev *sd, struct vic_raw_pipe *pipe)
{
	int i, ret;

	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		if (!sd->module.submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(sd->module.submods[i]), core, ioctl,
					 TX_ISP_EVENT_FRAME_CHAN_CREATE_PRIVATE_PIPO, pipe);
		if (ret && ret != -ENOIOCTLCMD)
			return false;
	}
	return true;
}

static bool raw_stream;		/* the raw pipe is at work */

/* the VIC has filled a buffer */
int ispcore_frame_channel_dqbuf(void *pad, struct vic_pipo_buffer *buf)
{
	if (pad)
		tx_isp_send_event_to_remote(pad, TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, buf);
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
		ISP_ERROR("%s[%d] unfound the pixelformat = %d\n", __func__, __LINE__,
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

static int ispcore_frame_channel_set_fmt(struct tx_isp_subdev_pad *pad, struct frame_image_format *fmt)
{
	struct isp_core_output_channel *chan;
	struct tx_isp_core_device *core;
	struct tisp_channel_attr attr;
	int vi, ret;

	if (IS_ERR_OR_NULL(pad) || IS_ERR_OR_NULL(pad->sd))
		return -EINVAL;
	core = tx_isp_get_subdevdata(pad->sd);
	if (IS_ERR_OR_NULL(core))
		return -EINVAL;

	if (core->bypass == 1) {
		/*
		 * The original made the pipe anew also while it streamed: the
		 * interrupt could call the cleared dqbuf, and the DMA had buffers
		 * at address 0.  The channel's buffers were lost.
		 */
		if (raw_stream)
			return -EBUSY;
		memset(&core->raw_pipe, 0, sizeof(core->raw_pipe));
		core->raw_pipe.priv = pad;
		core->raw_pipe.dqbuf = ispcore_frame_channel_dqbuf;
		ispcore_set_raw_pipe(pad->sd, &core->raw_pipe);
		return 0;
	}

	ispcore_set_raw_pipe(pad->sd, NULL);
	chan = pad->priv;
	ISP_INFO("## %s %d; width=%d height=%d ##\n", __func__, __LINE__,
		 chan->fmt.pix.width, chan->fmt.pix.height);
	ISP_INFO("##  scaler_enable = %d, scaler_out_width = %d, scaler_out_height = %d\n",
		 fmt->scaler_enable, fmt->scaler_out_width, fmt->scaler_out_height);
	ISP_INFO("##  crop_enable = %d, crop_top = %d, crop_left = %d, crop_width = %d, crop_height = %d\n",
		 fmt->crop_enable, fmt->crop_top, fmt->crop_left, fmt->crop_width, fmt->crop_height);
	ISP_INFO("##  fcrop_enable = %d, fcrop_top = %d, fcrop_left = %d, fcrop_width = %d, crop_height = %d\n",
		 fmt->fcrop_enable, fmt->fcrop_top, fmt->fcrop_left, fmt->fcrop_width, fmt->fcrop_height);
	/* an unknown format is only reported: the picture is NV12 then */
	ispcore_frame_channel_s_fmt(chan, fmt);

	memset(&attr, 0, sizeof(attr));
	attr.scaler_enable = fmt->scaler_enable;
	attr.scaler_width = fmt->scaler_out_width;
	attr.scaler_height = fmt->scaler_out_height;
	attr.crop_enable = fmt->crop_enable;
	attr.crop_x = fmt->crop_left;
	attr.crop_y = fmt->crop_top;
	attr.crop_width = fmt->crop_width;
	attr.crop_height = fmt->crop_height;
	attr.fcrop_enable = fmt->fcrop_enable;
	attr.fcrop_x = fmt->fcrop_left;
	attr.fcrop_y = fmt->fcrop_top;
	attr.fcrop_width = fmt->fcrop_width;
	attr.fcrop_height = fmt->fcrop_height;
	/* was not checked; before the ISP's first start the size of the picture is not known */
	vi = pad->index / ISP_MAX_OUTPUT_VIDEOS;
	if (attr.fcrop_enable == 1 && tisp_msca_is_ready(vi) &&
	    !tisp_fcrop_is_inside(vi, attr.fcrop_x, attr.fcrop_y, attr.fcrop_width, attr.fcrop_height))
		return -EINVAL;
	if (attr.fcrop_enable == 1 &&
	    !tisp_fcrop_fits(pad->index, attr.fcrop_width, attr.fcrop_height,
			     attr.scaler_enable ? attr.scaler_width : attr.fcrop_width,
			     attr.scaler_enable ? attr.scaler_height : attr.fcrop_height))
		return -EINVAL;
	private_mutex_lock(&tisp_fcrop_mlock);
	ret = tisp_msca_channel_attr_set(pad->index, &attr);
	private_mutex_unlock(&tisp_fcrop_mlock);
	if (ret) {
		ISP_ERROR("%s:%d:tiziano set channel attr is error!!!\n", __func__, __LINE__);
		return 0;
	}
	memcpy(&chan->fmt, fmt, sizeof(*fmt));
	return 0;
}

static int ispcore_frame_channel_streamon(struct tx_isp_subdev_pad *pad)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	unsigned long flags = 0;

	if (core->bypass == 1) {
		if (core->raw_pipe.s_stream) {
			raw_stream = true;
			core->raw_pipe.s_stream(core->raw_pipe.sd, 1);
		}
		return 0;
	}
	if (pad->state != TX_ISP_PADSTATE_LINKED)
		return 0;
	if (!tisp_msca_is_ready(pad->index / ISP_MAX_OUTPUT_VIDEOS))	/* the ISP was never started: was not checked */
		return -EPERM;

	private_mutex_lock(&tisp_fcrop_mlock);
	if (chan->state != TX_ISP_MODULE_RUNNING && !tisp_channel_may_start(pad->index)) {
		private_mutex_unlock(&tisp_fcrop_mlock);
		return -EINVAL;
	}
	private_spin_lock_irqsave(&chan->slock, flags);
	if (chan->state != TX_ISP_MODULE_RUNNING) {
		tisp_msca_channel_start(pad->index);
		chan->state = TX_ISP_MODULE_RUNNING;
		pad->state = TX_ISP_PADSTATE_STREAM;
	}
	private_spin_unlock_irqrestore(&chan->slock, flags);
	private_mutex_unlock(&tisp_fcrop_mlock);
	return 0;
}

static int ispcore_frame_channel_streamoff(struct tx_isp_subdev_pad *pad)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	struct tx_isp_sensor_attribute *attr;
	unsigned long flags = 0;
	bool running;

	if (core->bypass == 1) {
		if (core->raw_pipe.s_stream)
			core->raw_pipe.s_stream(core->raw_pipe.sd, 0);
		raw_stream = false;
		return 0;
	}
	if (pad->state != TX_ISP_PADSTATE_STREAM)
		return 0;

	private_spin_lock_irqsave(&chan->slock, flags);
	running = chan->state == TX_ISP_MODULE_RUNNING;
	/* under the lock another process cannot turn the sensor off meanwhile; it may be off: was not checked */
	attr = core->vin[0].attr;
	if (running && attr) {
		attr->again = 0;
		attr->integration_time = 0;
	}
	private_spin_unlock_irqrestore(&chan->slock, flags);
	if (!running)
		return 0;

	chan->state = TX_ISP_MODULE_INIT;
	pad->state = TX_ISP_PADSTATE_LINKED;
	memset(&chan->fmt, 0, sizeof(chan->fmt));
	core->wdr_en = 0;
	return 0;
}

/* the buffer waits for its sensor's turn, see ispcore_next_sensor() */
static int ispcore_frame_channel_qbuf(struct tx_isp_subdev_pad *pad, struct frame_channel_buffer *buf)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	struct frame_channel_video_buffer *video;
	struct frame_channel_buffer *node;
	unsigned long flags = 0;
	int ret = 0;

	if (core->bypass == 1) {
		if (core->raw_pipe.qbuf)
			core->raw_pipe.qbuf(core->raw_pipe.sd, (struct vic_pipo_buffer *)buf);
		return 0;
	}
	if (pad->link.flag & TX_ISP_PADLINK_LFB)
		return 0;
	if (!buf || !chan) {
		ISP_ERROR("error: %s,%d, buf = %p, chan = %p\n", __func__, __LINE__, buf, chan);
		return 0;
	}

	video = container_of(buf, struct frame_channel_video_buffer, buf);
	video->vb.buf_state = 4;
	private_spin_lock_irqsave(&chan->slock, flags);
	if (chan->fmt.pix.pixelformat != V4L2_PIX_FMT_NV12) {
		/* the lock was kept here, and the next call hung */
		private_spin_unlock_irqrestore(&chan->slock, flags);
		ISP_ERROR("error: %s, %d, not support this format\n", __func__, __LINE__);
		return -1;
	}
	video->vb.buf_state = 5;
	video->vb.qcnt++;
	buf->priv = buf->addr + ALIGN(chan->fmt.pix.height, 16) * chan->fmt.pix.width;
	if (list_empty(&chan->free)) {
		printk("[%s, %d]: qbuf error !!! chan index is %d \n", __func__, __LINE__, chan->index);
		ret = -EBUSY;	/* was 0, and the buffer never came back */
	} else {
		if (ispcore_is_direct(chan)) {
			buf->addr = ISP_DIRECT_Y_ADDR;
			buf->priv = ISP_DIRECT_UV_ADDR;
		}
		node = list_first_entry(&chan->free, struct frame_channel_buffer, entry);
		node->addr = buf->addr;
		node->priv = buf->priv;
		list_move_tail(&node->entry, &chan->queue);
	}
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return ret;
}

/* nothing is queued any more; what the hardware still has comes to nobody */
static void ispcore_channel_empty(struct isp_core_output_channel *chan)
{
	int i;

	INIT_LIST_HEAD(&chan->queue);
	INIT_LIST_HEAD(&chan->busy);
	INIT_LIST_HEAD(&chan->free);
	for (i = 0; chan->bufs && i < chan->num_buffers; i++)
		list_add_tail(&chan->bufs[i].entry, &chan->free);
}

static int ispcore_frame_channel_reqbufs(struct tx_isp_subdev_pad *pad, unsigned int *count)
{
	struct isp_core_output_channel *chan = pad->priv;
	struct frame_channel_buffer *bufs, *old;
	unsigned long flags = 0;

	if (pad->link.flag & TX_ISP_PADLINK_LFB || !chan)
		return 0;

	/* the interrupt uses the lists; the original had no lock, never freed the nodes and did not check this */
	bufs = private_kmalloc((unsigned char)*count * sizeof(*bufs), GFP_KERNEL);
	if (!bufs) {
		ISP_ERROR("%s[%d] Failed to allocate the buffers' list!\n", __func__, __LINE__);
		return -ENOMEM;
	}
	private_spin_lock_irqsave(&chan->slock, flags);
	old = chan->bufs;
	chan->bufs = bufs;
	chan->num_buffers = *count;
	ispcore_channel_empty(chan);
	private_spin_unlock_irqrestore(&chan->slock, flags);
	private_kfree(old);
	return 0;
}

static int ispcore_frame_channel_freebufs(struct tx_isp_subdev_pad *pad)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	unsigned long flags = 0;

	if ((core->bypass == 1 || raw_stream) && core->raw_pipe.clearbuf) {
		/* "bypass" was switched off since: STREAMOFF did not stop it */
		if (raw_stream)
			core->raw_pipe.s_stream(core->raw_pipe.sd, 0);
		raw_stream = false;
		core->raw_pipe.clearbuf(core->raw_pipe.sd);
	}
	if (pad->link.flag & TX_ISP_PADLINK_LFB || !chan)
		return 0;

	/* the application may free the memory now: the original still gave it to the hardware */
	private_spin_lock_irqsave(&chan->slock, flags);
	ispcore_channel_empty(chan);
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
		return ispcore_frame_channel_set_fmt(pad, data);
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_ON:
		return ispcore_frame_channel_streamon(pad);
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_OFF:
		return ispcore_frame_channel_streamoff(pad);
	case TX_ISP_EVENT_FRAME_CHAN_QUEUE_BUFFER:
		return ispcore_frame_channel_qbuf(pad, data);
	case TX_ISP_EVENT_FRAME_CHAN_REQUEST_BUFFER:
		return ispcore_frame_channel_reqbufs(pad, data);
	case TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER:
		return ispcore_frame_channel_freebufs(pad);
	default:
		return 0;
	}
}

/* the core itself */

static void ispcore_fill_sensor_info(const struct tx_isp_video_in *vin, struct tisp_sensor_info *info)
{
	struct tx_isp_sensor_attribute *attr = vin->attr;
	unsigned int fps = vin->fps;

	memset(info, 0, sizeof(*info));
	attr->one_line_expr_in_us = (fps & 0xffff) * 1000000 / (fps >> 16) / attr->total_height;

	info->width = vin->vi_max_width;
	info->height = vin->vi_max_height;
	/* a longer name ran over the rest of the structure */
	strlcpy(info->name, attr->name, sizeof(info->name));
	info->fps = fps;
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
	info->min_integration_time_short = attr->min_integration_time_short;
	info->max_integration_time_short = attr->max_integration_time_short;
	info->integration_time_short = attr->integration_time_short;
	info->max_again_short = attr->max_again_short;
	info->again_short = attr->again_short;
}

static int ispcore_sync_sensor_attr(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	struct tx_isp_video_in *vin = arg;
	struct tisp_sensor_info info;
	unsigned int vi;

	if (IS_ERR_OR_NULL(core)) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	if (!arg) {
		memset(core->vin, 0, sizeof(core->vin));
		return 0;
	}
	vi = vin->info->sensor_id;
	if (vi >= TISP_SENSORS) {	/* was not checked */
		ISP_ERROR("%s[%d] sensor %d is not supported!\n", __func__, __LINE__, vi);
		return -EINVAL;
	}
	memcpy(&core->vin[vi], vin, sizeof(*vin));
	if (!vin->attr) {	/* this sensor goes, see vin_forget_sensor() */
		core->vin[vi].info = NULL;
		return 0;
	}
	ispcore_fill_sensor_info(&core->vin[vi], &info);
	tisp_sync_sensor_attr(vi, &info);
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

	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		if (!sd->module.submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(sd->module.submods[i]), video, s_stream, enable);
		if (ret && ret != -ENOIOCTLCMD)
			break;
	}

	if (core->bypass == 1 || !enable) {
		tx_isp_sd_writel(sd, ISP_IRQ_ENABLE, 0);
		tx_isp_sd_writel(sd, ISP_TURN_ENABLE, 0);
		tx_isp_disable_irq(sd);
	} else {
		tx_isp_sd_writel(sd, ISP_IRQ_ENABLE, 0xffffffff);
		tx_isp_sd_writel(sd, ISP_TURN_ENABLE, ISP_TURN_IRQ);
		tx_isp_enable_irq(sd);
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static void ispcore_deinit_firmware(void)
{
	int vi;

	for (vi = 0; vi < TISP_SENSORS; vi++)
		tisp_deinit(vi);
}

static void ispcore_stop(struct tx_isp_core_device *core)
{
	if (core->state == TX_ISP_MODULE_RUNNING)
		ispcore_video_s_stream(&core->sd, 0);
	if (core->state == TX_ISP_MODULE_INIT) {
		cancel_work_sync(&fs_work);	/* it uses the sensor, which may go away now */
		private_kthread_stop(core->process_thread);
		core->state = TX_ISP_MODULE_DEINIT;
	}
	ispcore_deinit_firmware();
	memset(&core->tuning->ctrls, 0, sizeof(core->tuning->ctrls));
	memset(core->bin_path, 0, sizeof(core->bin_path));
}

/* the input's size and, until they are set, the output formats */
static void ispcore_set_input(struct tx_isp_core_device *core)
{
	struct isp_core_input_control *contrl = &core->contrl;
	struct frame_channel_format *format = &isp_output_fmt[contrl->fmt_end];
	int i;

	if (core->vin[0].mbus.width > ISP_MAX_WIDTH || core->vin[0].mbus.height > ISP_MAX_HEIGHT) {
		ISP_ERROR("Sensor outputs bigger resolution than that ISP device can't deal with!\n");
		return;
	}
	contrl->inwidth = core->vin[0].mbus.width;
	contrl->inheight = core->vin[0].mbus.height;

	for (i = 0; i < core->num_chans; i++) {
		struct v4l2_pix_format *pix = &core->chans[i].fmt.pix;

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
	int pattern, ret;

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
	pattern = mbus_to_pattern(core->vin[0].mbus.code);
	if (pattern < 0) {
		ISP_ERROR("%s[%d] the format(0x%08x) of input couldn't be handled!\n",
			  __func__, __LINE__, core->vin[0].mbus.code);
		pattern = 0;
	}
	/*
	 * The second sensor is of the same type, its driver's name is the first
	 * one's with "s1" behind it, and so is that of its tuning file.  What is
	 * different is synchronised when that sensor is turned on.
	 */
	ispcore_fill_sensor_info(&core->vin[0], &info);
	info.bayer = pattern;
	info.sensor_num = TISP_SENSORS;
	ret = tisp_init(0, &info);
	if (!ret) {
		strlcat(info.name, "s1", sizeof(info.name));
		ret = tisp_init(1, &info);
	}
	if (ret) {
		/* the original went on, and its process used an event queue that was never set up */
		ISP_ERROR("%s[%d] Failed to start the firmware!\n", __func__, __LINE__);
		ispcore_deinit_firmware();
		return -EINVAL;
	}

	core->process_thread = private_kthread_run(isp_fw_process, NULL, "isp_fw_process");
	if (IS_ERR_OR_NULL(core->process_thread)) {
		ISP_ERROR("%s[%d] kthread_run was failed!\n", __func__, __LINE__);
		ispcore_deinit_firmware();	/* the next start would lose all its buffers */
		return -EINVAL;
	}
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
			ret = tx_isp_subdev_call(sub, core, init, ((struct tx_isp_initarg *)arg)->enable);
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

/* lets a clock come from "parent", one of sclk_name[] */
static void ispcore_set_clk_parent(const char *parent, const char *name)
{
	struct clk *clk;
	int i;

	for (i = 0; i < 2; i++)
		if (!strcmp(parent, sclk_name[i]))
			break;
	clk = clk_get(NULL, name);
	if (IS_ERR(clk)) {
		ISP_WARNING("get %s failed!\n", name);
		return;
	}
	if (i == 2) {
		ISP_WARNING("The %s was not found!\n", parent);
		return;
	}
	if (clk_set_parent(clk, clk_get(NULL, sclk_name[i])))
		ISP_WARNING("Failed to modify the parent clock.\n");
}

/* the rate of cgu_isp, the first of the ISP's clocks */
u32 ispcore_clk_rate(void)
{
	return ispcore_sd && ispcore_sd->clk_num ? private_clk_get_rate(ispcore_sd->clks[0]) : 0;
}

static int ispcore_activate_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	int i;

	if (IS_ERR_OR_NULL(core))
		return -EINVAL;
	if (core->state != TX_ISP_MODULE_SLAKE)
		return 0;

	ispcore_set_clk_parent(get_clk_name(), "cgu_isp");
	ispcore_set_clk_parent(get_clka_name(), "cgu_vpu");
	for (i = 0; i < sd->clk_num; i++) {
		unsigned long rate = private_clk_get_rate(sd->clks[i]);

		if (i == 0)
			private_clk_set_rate(sd->clks[i], get_isp_clk());
		else if (i == 1)
			private_clk_set_rate(sd->clks[i], get_isp_clka());
		if (rate != DUMMY_CLOCK_RATE)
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
		ISP_INFO("%s,%d: \n", __func__, __LINE__);
		ispcore_core_ops_init(sd, 0);
	}
	for (i = 0; i < core->num_chans; i++)
		core->chans[i].state = TX_ISP_MODULE_SLAKE;
	core->tuning->event(core->tuning, TX_ISP_EVENT_SLAVE_MODULE, NULL);
	core->state = TX_ISP_MODULE_SLAKE;
	ispcore_for_submods(core, slake_module, "slake");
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
	static const char * const bayer[] = { "RGGB", "BGGR", "GRBG", "GBRG" };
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
	if (pattern < 0 || pattern == BAYER_YUV)
		return "The format of isp input is RGB or YUV422";
	return pattern < 4 ? bayer[pattern] : rgbir[pattern - 4];
}

static const char *enable_name(bool enable)
{
	return enable ? "Enable" : "Disable";
}

/* one sensor; the values of the firmware are the first one's */
static int isp_info_show_sensor(struct seq_file *m, int vi)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata((struct tx_isp_subdev *)m->private);
	struct isp_core_tuning_driver *tuning = core->tuning;
	struct tx_isp_video_in *vin = &core->vin[vi];
	struct tisp_wb_attr wb;
	struct tisp_ae_min ae_min;
	struct tisp_ev_attr ev;
	u32 awb_start[2];
	u32 ct = 5000;
	u32 node_num = 0;
	u32 *nodes;
	int no_nodes = -1;
	int len = 0;
	int i;

	tisp_g_awb_start(vi, awb_start);
	len += private_seq_printf(m, "****************** ISP INFO %d**********************\n", vi);
	if (core->state < TX_ISP_MODULE_RUNNING || !vin->attr)	/* there may be one only: was not checked */
		return len + private_seq_printf(m, "sensor doesn't work, please enable sensor\n");

	nodes = private_kmalloc(ANTIFLICKER_NODES * sizeof(*nodes), GFP_KERNEL);
	if (nodes) {
		memset(nodes, 0, ANTIFLICKER_NODES * sizeof(*nodes));
		no_nodes = tisp_get_antiflicker_step(TISP_DEV, nodes, &node_num);
	}
	tisp_g_ev_attr(TISP_DEV, &ev);
	tisp_g_ae_min(TISP_DEV, (u32 *)&ae_min);
	tisp_g_wb_attr(TISP_DEV, &wb);
	tisp_g_wb_ct(TISP_DEV, &ct);

	len += private_seq_printf(m, "Software Version : %s\n", TX_ISP_VERSION);
	len += private_seq_printf(m, "SENSOR NAME : %s\n", vin->attr->name);
	len += private_seq_printf(m, "SENSOR OUTPUT WIDTH : %d\n", vin->mbus.width);
	len += private_seq_printf(m, "SENSOR OUTPUT HEIGHT : %d\n", vin->mbus.height);
	len += private_seq_printf(m, "ISP OUTPUT FPS : %d / %d\n", vin->fps >> 16, vin->fps & 0xffff);
	len += private_seq_printf(m, "SENSOR OUTPUT RAW PATTERN : %s\n", isp_pattern_name(core->vin[0].mbus.code));
	len += private_seq_printf(m, "ISP Top Value : 0x%x\n", tisp_top_read(TISP_DEV));
	len += private_seq_printf(m, "ISP Runing Mode : %s\n", tisp_day_or_night_g_ctrl(TISP_DEV) == 1 ? "Night" : "Day");
	len += private_seq_printf(m, "ISP WDR Mode : %s\n", enable_name(core->wdr_en == 1));
	len += private_seq_printf(m, "SENSOR Integration Time : %d lines\n", ev.integration_time);
	len += private_seq_printf(m, "SENSOR Max Integration Time : %d lines\n", ev.max_integration_time);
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
	len += private_seq_printf(m, "ISP WB color temperature: %d\n", ct);
	len += private_seq_printf(m, "ISP AWB Start rgain %d: bgain %d\n", awb_start[0], awb_start[1]);
	len += private_seq_printf(m, "Saturation : %d\n", tuning->ctrls.saturation);
	len += private_seq_printf(m, "Saturation : %d\n", tisp_get_saturation(TISP_DEV));
	len += private_seq_printf(m, "Sharpness : %d\n", tisp_get_sharpness(TISP_DEV));
	len += private_seq_printf(m, "Contrast : %d\n", tisp_get_contrast(TISP_DEV));
	len += private_seq_printf(m, "Brightness : %d\n", tisp_get_brightness(TISP_DEV));
	len += private_seq_printf(m, "Antiflicker : %d\n", tuning->ctrls.flicker);
	len += private_seq_printf(m, "Mirror: %s, Flip: %s\n", enable_name(core->hflip_state == 1),
				  enable_name(core->vflip_state == 1));
	if (!no_nodes) {
		len += private_seq_printf(m, "Antiflicker nodes: %d: step : ", node_num + 1);
		for (i = 0; i <= node_num; i++)
			len += private_seq_printf(m, "%d. ", nodes[i]);
		len += private_seq_printf(m, "\n");
	}
	private_kfree(nodes);
	return len;
}

static int isp_info_show_locked(struct seq_file *m)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata((struct tx_isp_subdev *)m->private);
	int len = 0;
	int vi;

	for (vi = 0; vi < TISP_SENSORS; vi++) {
		len += isp_info_show_sensor(m, vi);
		if (core->state < TX_ISP_MODULE_RUNNING)
			return len;
	}
	len += private_seq_printf(m, "chx done %d %d %d %d %d %d \n",
				  isp_chx_down[0][0], isp_chx_down[0][1], isp_chx_down[0][2],
				  isp_chx_down[1][0], isp_chx_down[1][1], isp_chx_down[1][2]);
	len += private_seq_printf(m, "debug : chx done %d %d %d, ip done %d,%d,%d,%d,%d,%d,%d\n",
				  isp_chx_down[0][0] + isp_chx_down[1][0],
				  isp_chx_down[0][1] + isp_chx_down[1][1], 0, isp_ip_frm_done,
				  isp_err, 0, 0, isp_err3, isp_overflow, isp_breakfrm);
	len += private_seq_printf(m, "debug1 : %d,%d,%d\n", isp_ch0_pre_dequeue_time,
				  isp_ch0_pre_dequeue_interrupt_process, isp_ch0_pre_dequeue_valid_lines);
	len += private_seq_printf(m, "frame num : %d\n", frame_num);
	return len;
}

static int isp_info_show(struct seq_file *m)
{
	int len;

	tx_isp_entry_lock();
	len = isp_info_show_locked(m);
	tx_isp_entry_unlock();
	return len;
}

static long to_usecs(const struct timeval *tv)
{
	return tv->tv_sec * 1000000 + tv->tv_usec;
}

static int isp_core_debug_show(struct seq_file *m, void *v)
{
	if (isp_core_debug_type != 1)
		return isp_info_show(m);

	isp_core_debug_type = 0;
	if (frame_vb_measure != VB_DONE)
		return private_seq_printf(m, "vb measure error\n");
	/* the blanking would need the frame's end */
	vb_time = to_usecs(&tv_frame_start_next);
	return private_seq_printf(m, "frame_interival:%ld, vb:%ld, vb_time:%ld\n",
				  vb_time - to_usecs(&tv_frame_start), vb_time, vb_time);
}

static int dump_isp_info_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, isp_core_debug_show, PDE_DATA(inode), 0x2000);
}

/* "name value": the value, if the command is this one */
static bool isp_core_cmd_value(const char *cmd, const char *name, int *value)
{
	size_t len = strlen(name);

	if (strncmp(cmd, name, len))
		return false;
	/* without a value the terminator is the end of the buffer */
	*value = cmd[len] ? simple_strtoull(cmd + len + 1, NULL, 0) : 0;
	return true;
}

static ssize_t isp_core_cmd_set(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	char *cmd = private_kmalloc(count + 1, GFP_KERNEL);

	if (!cmd)
		return -ENOMEM;
	if (private_copy_from_user(cmd, buffer, count)) {
		private_kfree(cmd);
		return -EFAULT;
	}
	cmd[count] = '\0';	/* was missing */

	if (!strncmp(cmd, "get_vb", 6)) {
		isp_core_debug_type = 1;
		frame_vb_measure = VB_WAIT_START;
		private_msleep(200);
	} else if (!isp_core_cmd_value(cmd, "set_ch0_pdq_time", &isp_ch0_pre_dequeue_time) &&
		   !isp_core_cmd_value(cmd, "set_ch0_pdq_inter", &isp_ch0_pre_dequeue_interrupt_process)) {
		isp_core_cmd_value(cmd, "set_ch0_pdq_vlines", &isp_ch0_pre_dequeue_valid_lines);
	}
	private_kfree(cmd);
	return count;
}

static struct file_operations isp_info_proc_fops = {
	.read = private_seq_read,
	.open = dump_isp_info_open,
	.llseek = private_seq_lseek,
	.release = private_single_release,
	.write = isp_core_cmd_set,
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
			chan->max_width = 2624;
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
		ispcore_channel_empty(chan);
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

static int __exit tx_isp_core_remove(struct platform_device *pdev)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(private_platform_get_drvdata(pdev));
	int i;

	/*
	 * Stop everything first, as long as all of it is there: stopping needs
	 * the tuning device, the firmware's buffers and the registers.
	 */
	if (core->state > TX_ISP_MODULE_SLAKE)
		ispcore_slake_module(&core->sd);
	ispcore_deinit_firmware();
	private_platform_set_drvdata(pdev, NULL);
	tx_isp_subdev_deinit(&core->sd);	/* the node and the interrupt */
	cancel_work_sync(&fs_work);
	cancel_work_sync(&pre_frame_dequeue);
	cancel_work_sync(&ch1_frame_dequeue_delay);
	isp_core_tuning_deinit(core->tuning);
	sensor_early_exit();
	ispcore_sd = NULL;
	for (i = 0; i < core->num_chans; i++)
		private_kfree(core->chans[i].bufs);
	private_kfree(core->chans);
	private_kfree(core);
	return 0;
}

struct platform_driver tx_isp_core_driver = {
	.probe = tx_isp_core_probe,
	.remove = __exit_p(tx_isp_core_remove),
	.driver = {
		.name = TX_ISP_CORE_NAME,
		.owner = THIS_MODULE,
	},
};
