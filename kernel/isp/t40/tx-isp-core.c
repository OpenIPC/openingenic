/*
 * The T40 ISP core as a subdevice: its state, its output channels, its
 * interrupt and the "isp-m0" entry in /proc.  The picture processing itself
 * is in the tiziano-*.c files.
 *
 * The core serves up to two sensors at a time, each with a pipeline and three
 * output channels of its own; "vinum" is the sensor's number.  In a joint
 * mode the scalers of both pipelines work on one picture.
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
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#include <txx-funcs.h>
#include "include/tx-isp-common.h"
#include "tx-isp-core.h"
#include "tx-isp-core-tuning.h"
#include "tiziano-api.h"
#include "tiziano-modules.h"
#include "tiziano-msca.h"

#define TX_ISP_VERSION		"H20220606a"

#define ISP_MAX_WIDTH		4096
#define ISP_MAX_HEIGHT		4096

/* the interrupts of a pipeline, ISP_IRQ_* bits below */
#define ISP_IRQ_ENABLE(dev)	(0x40020 + (dev) * 0x10)
#define ISP_IRQ_CLEAR(dev)	(0x40024 + (dev) * 0x10)
#define ISP_IRQ_STATUS(dev)	(0x40028 + (dev) * 0x10)
/* the errors, for both in the first one's status */
#define ISP_ERR_ENABLE(dev)	(0x40060 + (dev) * 0x10)
#define ISP_ERR_CLEAR		0x40064
#define ISP_ERR_STATUS		0x40068
/* more of them */
#define ISP_IRQ2_ENABLE(dev)	(0x400a0 + (dev) * 0x10)
#define ISP_IRQ2_CLEAR		0x400a4
#define ISP_IRQ2_STATUS		0x400a8
#define ISP_ERR_INFO		0x40100

#define ISP_IRQ_CH_DONE(ch)	(1 << (ch))
#define ISP_IRQ_AWB		(1 << 3)
#define ISP_IRQ_AE		(1 << 4)
#define ISP_IRQ_AE_HIST		(1 << 5)
#define ISP_IRQ_LCE		(1 << 8)
#define ISP_IRQ_ADR		(1 << 9)
#define ISP_IRQ_DEFOG		(1 << 10)
#define ISP_IRQ_FRAME_START	(1 << 13)
#define ISP_ERR_BREAK_FRAME	(1 << 4)
#define ISP_ERR_OVERFLOW	(1 << 5)
#define ISP_IRQ2_WDR		(1 << 29)
#define ISP_IRQ2_USED		0x28000000

/* places in irq_func_cb[]: the bits of device 0, one of ISP_IRQ2, the bits of device 1 */
#define ISP_IRQ_NUM		32
#define ISP_IRQ2_CB		33
#define ISP_IRQ_CB_NUM		(TISP_SEC_IRQ + 42)

/* the scalers of the pipelines */
#define MSCA_Y_FIFO		0x16170		/* bits 8..11: buffers done */
#define MSCA_UV_FIFO		0x16188
#define MSCA_DONE_STAT(dev)	(0x1617c + (dev) * 0x1000)	/* channel 0; bit 0: no buffer done */
#define MSCA_ERR_INFO		0x16750
#define MSCA_LINES_DONE		0x1675c		/* channel 0, << 16 */
#define MSCA_LINES		0x167f4		/* of the frame at work, << 16 */
#define MSCA_SEC_CTL		0x1700c

/* the memory's arbiter, set for big pictures */
#define MEM_PORT_CTL		0x1301206c
#define MEM_PRIORITY		0x13012020

/* the day/night switch in steps, core->isp_daynight_switch */
enum {
	DAYNIGHT_SWITCH = 1,
	DAYNIGHT_CHROMA_FULL,
	DAYNIGHT_CHROMA_GREY,
	DAYNIGHT_BOOT_NIGHT = 10,	/* the sensor starts with the night's parameters */
};

/* "get_vb" of the /proc entry: the next frame's start, its end, the start after that */
enum {
	VB_WAIT_START = 1,
	VB_WAIT_END,
	VB_WAIT_NEXT,
	VB_DONE,
};

/*
 * "savenv12 N" of the /proc entry: channel 0 writes N frames one after the
 * other to memory that the kernel does not use, and then they become files.
 */
#define SAVE_ADDR		0xc0000000
#define SAVE_SIZE		940000000

#define ANTIFLICKER_NODES	120

struct tx_isp_subdev *ispcore_sd;

unsigned int isp_err3;
int isp_ch0_pre_dequeue_time;
unsigned char isp_core_debug_type;	/* 1: the next read shows the "get_vb" result */
int (*irq_func_cb[ISP_IRQ_CB_NUM])(void);

static int csc_switch[ISP_CORE_PIPE_NUM];
static unsigned char frame_vb_measure[ISP_CORE_PIPE_NUM];
static struct timeval tv_frame_start[ISP_CORE_PIPE_NUM];
static struct timeval tv_frame_end[ISP_CORE_PIPE_NUM];
static struct timeval tv_frame_start_next[ISP_CORE_PIPE_NUM];
static unsigned int isp_err, isp_overflow, isp_breakfrm;
static unsigned int isp_ch0_frm_done[ISP_CORE_PIPE_NUM];

static unsigned int savenum;		/* frames to save */
static unsigned int saveflag;		/* 1: at work */
static unsigned int irq_count;		/* frames saved */
static unsigned int tmp_addr, tmp_addr_uv;	/* the buffer that was in use before */
static char isp_save_cmd_buf[32];

/* the statistics' interrupts, for the /proc entry and in its order */
static const unsigned int isp_statis_irq[] = {
	ISP_IRQ_ADR, ISP_IRQ_DEFOG, ISP_IRQ_LCE, ISP_IRQ_AE, ISP_IRQ_AE_HIST, ISP_IRQ_AWB,
};
static unsigned int isp_statis_cnt[ISP_CORE_PIPE_NUM][ARRAY_SIZE(isp_statis_irq)];

static bool raw_stream[ISP_CORE_VIN_NUM];	/* the raw pipe of a sensor is at work */

static struct frame_channel_format isp_output_fmt[] = {
	{ "YUV 4:2:0 semi planar, Y/CbCr", TISP_VO_FMT_YUV_SEMIPLANAR_420, 12 },
	{ "YUV 4:2:0 semi planar, Y/CrCb", TISP_VO_FMT_YVU_SEMIPLANAR_420, 12 },
	{ "YUV 4:2:2 semi planar, Y/CrCb", TISP_VO_FMT_YUV_SEMIPLANAR_422, 16 },
	{ "YUV 4:2:2 semi planar, Y/CbCr", TISP_VO_FMT_YVU_SEMIPLANAR_422, 16 },
	{ "YUV 4:2:2 semi planar, CrCb/Y", TISP_VO_FMT_UVY_SEMIPLANAR_422, 16 },
	{ "YUV 4:2:2 semi planar, CbCr/Y", TISP_VO_FMT_VUY_SEMIPLANAR_422, 16 },
	{ "RAW8, BGGR", TISP_VO_FMT_RAW8_1X8, 8 },
	{ "RAW16, BGGR", TISP_VO_FMT_RAW16_1X16, 16 },
	{ "undetermine", 0, 0 },
};

/* the sensors' media bus formats */

static bool mbus_is_yuv(unsigned int code)
{
	return (code >= TISP_VI_FMT_UYVY8_1X16 && code <= TISP_VI_FMT_YVYU8_1X16) ||
	       (code >= TISP_VI_FMT_UYVY8_2X8 && code <= TISP_VI_FMT_YVYU8_2X8);
}

static bool mbus_is_bayer(unsigned int code)
{
	return code >= TISP_VI_FMT_SBGGR8_1X8 && code <= TISP_VI_FMT_SRGGB12_1X12;
}

/* with infrared pixels */
static bool mbus_is_rgbir(unsigned int code)
{
	return code >= TISP_VI_FMT_SRGIB8_1X8 && code <= TISP_VI_FMT_SIGGB12_1X12;
}

/* struct tisp_sensor_info.bayer: the pattern, and 0 to 2 for 8 to 12 bits or 3 for YUV */
static int isp_mbus_to_bayer(unsigned int code)
{
	static const unsigned char pattern[] = { 1, 3, 2, 0 };	/* BGGR GBRG GRBG RGGB */

	if (mbus_is_yuv(code))
		return TISP_INPUT_YUV << 16;
	if (mbus_is_bayer(code)) {
		code -= TISP_VI_FMT_SBGGR8_1X8;
		return (code / 4) << 16 | pattern[code % 4];
	}
	if (mbus_is_rgbir(code)) {
		code -= TISP_VI_FMT_SRGIB8_1X8;
		return (code / 16) << 16 | (TISP_BAYER_RGBIR + code % 16);
	}
	ISP_ERROR("[ %s:%d ] the format(0x%08x) of input couldn't be handled!\n",
		  __func__, __LINE__, code);
	return -1;
}

static const char *isp_mbus_name(unsigned int code)
{
	static const char * const yuv[2][4] = {
		{ "UYVY8_1X16", "VYUY8_1X16", "YUYV8_1X16", "YVYU8_1X16" },
		{ "UYVY8_2X8", "VYUY8_2X8", "YUYV8_2X8", "YVYU8_2X8" },
	};
	static const char * const bayer[] = { "BGGR", "GBRG", "GRBG", "RGGB" };
	static const char * const rgbir[] = {
		"RGGB", "RGGB", "RGGB", "BIGR", "GRBI", "GBRI", "IRBG", "IBRG",
		"RGGI", "BGGI", "GRIG", "GBIG", "GIRG", "SGIBG", "IGGR", "IGGB",
	};

	if (mbus_is_yuv(code))
		return yuv[code >> 8 & 1][code & 3];
	if (mbus_is_bayer(code))
		return bayer[code & 3];
	if (mbus_is_rgbir(code))
		return rgbir[code & 15];
	return "The format of isp input is RGB or others!";
}

/* both sensors' pictures go to the scalers together, see struct tisp_dual_info */
static unsigned int isp_joint_mode(struct tx_isp_core_device *core)
{
	return core->dual.reserved[3];
}

static struct tx_isp_core_device *sd_to_core(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	return IS_ERR_OR_NULL(core) ? NULL : core;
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

/* tx_isp_i2c_msg to sensor event, 0: none */
static const unsigned int i2c_msg_event[TX_ISP_I2C_SET_BUTTON] = {
	[TX_ISP_I2C_SET_AGAIN] = TX_ISP_EVENT_SENSOR_AGAIN,
	[TX_ISP_I2C_SET_AGAIN_SHORT] = TX_ISP_EVENT_SENSOR_AGAIN_SHORT,
	[TX_ISP_I2C_SET_DGAIN] = TX_ISP_EVENT_SENSOR_DGAIN,
	[TX_ISP_I2C_SET_INTEGRATION] = TX_ISP_EVENT_SENSOR_INT_TIME,
	[TX_ISP_I2C_SET_INTEGRATION_SHORT] = TX_ISP_EVENT_SENSOR_INT_TIME_SHORT,
	[TX_ISP_I2C_SET_VFLIP] = TX_ISP_EVENT_SENSOR_VFLIP,
	[TX_ISP_I2C_SET_EXPO] = TX_ISP_EVENT_SENSOR_EXPO,
};

/*
 * Pass the new exposure on to a sensor.  Those with "expo_fs" get it at the
 * frame's start, the others after its end; the flip does not wait for either.
 */
static void ispcore_send_i2c_msgs(int vinum, unsigned int expo_fs)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(ispcore_sd);
	struct tx_isp_sensor_attribute *attr;
	int i;

	if (!core)
		return;
	attr = core->vin[vinum].attr;
	for (i = 0; i < TX_ISP_I2C_SET_BUTTON; i++) {
		struct tx_isp_i2c_msg *msg = &core->i2c_msgs[vinum][i];
		struct tx_isp_sensor_value value = { .vinum = vinum };

		if (!msg->flag || !i2c_msg_event[i])
			continue;
		/* the sensor may be gone when the work runs */
		if (i != TX_ISP_I2C_SET_VFLIP && (!attr || attr->expo_fs != expo_fs))
			continue;
		/* cleared first: a value set while this one is being sent was lost */
		msg->flag = 0;
		smp_mb();
		value.value = msg->value;
		ispcore_sensor_ops_ioctl(ispcore_sd, i2c_msg_event[i], &value);
	}
}

void ispcore_irq_main_fs_work(struct work_struct *work)
{
	ispcore_send_i2c_msgs(TISP_MAIN, 1);
}

void ispcore_irq_sec_fs_work(struct work_struct *work)
{
	ispcore_send_i2c_msgs(TISP_SEC, 1);
}

void ispcore_irq_main_fd_work(struct work_struct *work)
{
	struct tx_isp_sensor_value tgain = { .vinum = TISP_MAIN };

	tisp_get_ae_tgain(TISP_MAIN, (u32 *)&tgain.value);
	tx_isp_subdev_call(ispcore_sd, sensor, ioctl, TX_ISP_EVENT_SENSOR_LOGIC, &tgain);
	ispcore_send_i2c_msgs(TISP_MAIN, 0);
}

/* the next one whose settings may be written */
static void ispcore_next_shd_kind(struct tx_isp_core_device *core, int dev)
{
	if (++core->shd_kind[dev] >= ISP_SHD_KIND_NUM)
		core->shd_kind[dev] = 0;
}

void ispcore_irq_sec_fd_work(struct work_struct *work)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(ispcore_sd);
	struct tx_isp_sensor_value tgain = { .vinum = TISP_MAIN };	/* yes, and without a value */

	/* unlike the main one's, the count stays, and the turn waits for one that has any */
	if (!tisp_msca_state() && core->shd_update[core->shd_kind[TISP_SEC]][TISP_SEC]) {
		tisp_msca_Shd_ctrl(TISP_SEC, core->shd_kind[TISP_SEC]);
		ispcore_next_shd_kind(core, TISP_SEC);
	}
	tx_isp_subdev_call(ispcore_sd, sensor, ioctl, TX_ISP_EVENT_SENSOR_LOGIC, &tgain);
	ispcore_send_i2c_msgs(TISP_SEC, 0);
}

/* what lies over the pictures of device 0, one kind a frame */
void update_isp_osd(void)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(ispcore_sd);
	unsigned int kind = core->shd_kind[TISP_MAIN];

	if (tisp_msca_state())
		return;
	if (core->shd_update[kind][TISP_MAIN]) {
		tisp_msca_Shd_ctrl(TISP_MAIN, kind);
		core->shd_update[kind][TISP_MAIN]--;
	}
	ispcore_next_shd_kind(core, TISP_MAIN);
}

/*
 * isp_ch0_pre_dequeue_time after the frame's start: tell channel 0 that there
 * is a frame, and how many of its lines are written.
 */
void isp_main_pre_frame_dequeue(struct work_struct *work)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(ispcore_sd);
	struct isp_core_output_channel *chan = &core->chans[ISP_FR_VIDEO_CHANNEL];
	struct frame_channel_buffer buf = { .pre_dequeue = 1 };
	ktime_t timeout = private_ktime_set(isp_ch0_pre_dequeue_time / 1000,
					    isp_ch0_pre_dequeue_time % 1000 * 1000000);

	private_set_current_state(TASK_UNINTERRUPTIBLE);
	private_schedule_hrtimeout(&timeout, HRTIMER_MODE_REL);
	buf.lines = core->vin[chan->vinum].vi_max_height << 16 | system_reg_read(MSCA_LINES) >> 16;
	tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, &buf);
}

DECLARE_WORK(main_fs_work, ispcore_irq_main_fs_work);
DECLARE_WORK(sec_fs_work, ispcore_irq_sec_fs_work);
DECLARE_WORK(main_fd_work, ispcore_irq_main_fd_work);
DECLARE_WORK(sec_fd_work, ispcore_irq_sec_fd_work);
DECLARE_WORK(pre_frame_dequeue, isp_main_pre_frame_dequeue);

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

/* called by the frame channels' debug node */
void dump_msca_regs(void)
{
}

/* the core has one interrupt, whichever sensor is at work */

void tx_isp_enable_irq(struct tx_isp_subdev *sd, int vinum)
{
	struct tx_isp_irq_device *irqdev = &sd->irqdev;
	unsigned long flags = 0;

	private_spin_lock_irqsave(&irqdev->slock[0], flags);
	if (irqdev->enable_irq && !irqdev->irq_enabled[0]) {
		irqdev->enable_irq(irqdev, 0);
		irqdev->irq_enabled[0] = 1;
	}
	private_spin_unlock_irqrestore(&irqdev->slock[0], flags);
}

void tx_isp_disable_irq(struct tx_isp_subdev *sd, int vinum)
{
	struct tx_isp_irq_device *irqdev = &sd->irqdev;
	unsigned long flags = 0;

	private_spin_lock_irqsave(&irqdev->slock[0], flags);
	if (irqdev->disable_irq && irqdev->irq_enabled[0]) {
		irqdev->disable_irq(irqdev, 0);
		irqdev->irq_enabled[0] = 0;
	}
	private_spin_unlock_irqrestore(&irqdev->slock[0], flags);
}

/* the interrupt */

static irqreturn_t ispcore_irq_thread_handle(struct tx_isp_subdev *sd, void *data)
{
	return 0;
}

static void ispcore_give_buffer(struct isp_core_output_channel *chan, struct frame_channel_buffer *buf)
{
	tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, buf);
}

/* a buffer that "savenv12" queued stands for the application's own */
static void ispcore_unsave_addr(struct frame_channel_buffer *buf)
{
	if (buf->addr >= SAVE_ADDR) {
		buf->addr = tmp_addr;
		buf->priv = tmp_addr_uv;
	}
}

static void ispcore_main_drain(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	struct isp_core_output_channel *chan = &core->chans[ISP_FR_VIDEO_CHANNEL];

	while (!(tx_isp_sd_readl(sd, MSCA_DONE_STAT(TISP_MAIN)) & 1)) {
		struct frame_channel_buffer buf = { .pre_dequeue = 0 };

		Tzn_Msca_addr_fifo_read(TISP_MAIN, ISP_FR_VIDEO_CHANNEL, &buf.addr, &buf.priv);
		ispcore_unsave_addr(&buf);
		buf.lines = core->vin[chan->vinum].vi_max_height << 16 |
			    system_reg_read(MSCA_LINES_DONE) >> 16;
		ispcore_give_buffer(chan, &buf);
	}
}

/*
 * In a joint mode each half of a picture has its address in its pipeline's
 * queue.  The picture's own is that of the half without an offset, which is
 * read last.
 */
static void ispcore_joint_drain(struct tx_isp_subdev *sd, unsigned int joint_mode)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	int second = joint_mode == 2 || joint_mode == 4 ? TISP_SEC : TISP_MAIN;

	while (!(tx_isp_sd_readl(sd, MSCA_DONE_STAT(TISP_MAIN)) & 1) &&
	       !(tx_isp_sd_readl(sd, MSCA_DONE_STAT(TISP_SEC)) & 1)) {
		struct frame_channel_buffer buf = { .pre_dequeue = 0 };

		if (joint_mode > 4) {
			/* it went on for ever: nothing was read */
			ISP_ERROR("[ %s:%d ] error: unsupported joint_mode = %d\n",
				  __func__, __LINE__, joint_mode);
			return;
		}
		Tzn_Msca_addr_fifo_read(!second, ISP_FR_VIDEO_CHANNEL, &buf.addr, &buf.priv);
		Tzn_Msca_addr_fifo_read(second, ISP_FR_VIDEO_CHANNEL, &buf.addr, &buf.priv);
		ispcore_give_buffer(&core->chans[ISP_FR_VIDEO_CHANNEL], &buf);
	}
}

/* "savenv12": the next frame goes to the next place, at the end back to the buffer */
static void ispcore_save_next(struct tx_isp_core_device *core)
{
	struct tisp_pix_format *pix = &core->chans[ISP_FR_VIDEO_CHANNEL].fmt.pix;
	unsigned int size = pix->width * pix->height;
	unsigned int y, uv;

	if (irq_count == 0)
		Tzn_Msca_addr_fifo_read(TISP_MAIN, ISP_FR_VIDEO_CHANNEL, &tmp_addr, &tmp_addr_uv);
	if (irq_count == savenum) {
		savenum = 0;
		saveflag = 0;
		irq_count = 0;		/* 1 was left, and the next "savenv12 0" had no end */
		y = tmp_addr;
		uv = tmp_addr_uv;
	} else {
		y = SAVE_ADDR + (size * 3 >> 1) * irq_count++;
		uv = y + size;
	}
	Tzn_Msca_addr_fifo_write(TISP_MAIN, ISP_FR_VIDEO_CHANNEL, y, uv);
}

/*
 * Settings that change between two frames.  With a switch to night the chroma
 * goes off at once, with one to day it comes back a frame later, when the new
 * settings are in use.
 */
static void ispcore_frame_settings(struct tx_isp_core_device *core, int dev)
{
	struct isp_core_tuning_driver *tuning = core->tuning;
	struct tx_isp_initarg arg = { .vinum = dev };

	if (tuning)
		tuning->event(tuning, TX_ISP_EVENT_CORE_FRAME_DONE, &arg);

	if (csc_switch[dev]) {
		if (tuning && tuning->ctrls[dev].day_night == 0)
			system_reg_write(ISP_CSC_UV_RANGE(dev), CSC_UV_COLOUR);
		system_reg_write(ISP_CSC_TRIG(dev), 0xffffffff);
		csc_switch[dev] = 0;
	}

	switch (core->isp_daynight_switch[dev]) {
	case DAYNIGHT_SWITCH:
		if (tuning && tuning->ctrls[dev].day_night == 1)
			system_reg_write(ISP_CSC_UV_RANGE(dev), CSC_UV_GREY);
		system_reg_write(ISP_CSC_TRIG(dev), 0xffffffff);
		if (tuning)
			tuning->event(tuning, TX_ISP_EVENT_CORE_DAY_NIGHT, &arg);
		core->isp_daynight_switch[dev] = 0;
		csc_switch[dev] = 1;
		break;
	case DAYNIGHT_CHROMA_FULL:
		system_reg_write(ISP_CSC_UV_RANGE(dev), CSC_UV_COLOUR);
		core->isp_daynight_switch[dev] = 0;
		break;
	case DAYNIGHT_CHROMA_GREY:
		system_reg_write(ISP_CSC_UV_RANGE(dev), CSC_UV_GREY);
		core->isp_daynight_switch[dev] = 0;
		break;
	}
}

static void ispcore_flip(struct tx_isp_core_device *core)
{
	bool change = false;
	int mode = 0;

	if (core->hflip_change == 1) {
		core->hflip_change = 0;
		mode = core->hflip_state != 0;
		change = true;
	}
	if (core->vflip_change == 1) {
		core->vflip_change = 0;
		mode |= (core->vflip_state != 0) << 1;
		change = true;
	}
	if (change)
		tisp_hv_flip_enable(TISP_MAIN, mode);
}

static void ispcore_vb_start(int dev)
{
	if (frame_vb_measure[dev] == VB_WAIT_START) {
		private_do_gettimeofday(&tv_frame_start[dev]);
		frame_vb_measure[dev] = VB_WAIT_END;
	}
	if (frame_vb_measure[dev] == VB_WAIT_NEXT) {
		private_do_gettimeofday(&tv_frame_start_next[dev]);
		frame_vb_measure[dev] = VB_DONE;
	}
}

static void ispcore_vb_end(int dev)
{
	if (frame_vb_measure[dev] == VB_WAIT_END) {
		private_do_gettimeofday(&tv_frame_end[dev]);
		frame_vb_measure[dev] = VB_WAIT_NEXT;
	}
}

/* channel 0 of device 0 is done; in a joint mode called when both devices' are */
static void ispcore_main_done(struct tx_isp_subdev *sd, unsigned int joint_mode)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);

	isp_ch0_frm_done[TISP_MAIN]++;
	if (!joint_mode)
		ispcore_vb_end(TISP_MAIN);
	if (saveflag)
		ispcore_save_next(core);
	else if (joint_mode)
		ispcore_joint_drain(sd, joint_mode);
	else
		ispcore_main_drain(sd);
	ispcore_frame_settings(core, TISP_MAIN);
	ispcore_flip(core);
	schedule_work(&main_fd_work);
}

static void ispcore_sec_done(struct tx_isp_core_device *core, unsigned int joint_mode)
{
	if (!joint_mode) {
		struct isp_core_output_channel *chan =
			&core->chans[ISP_CHANNEL(TISP_SEC, ISP_FR_VIDEO_CHANNEL)];
		struct frame_channel_buffer buf = { .pre_dequeue = 0 };

		Tzn_Msca_addr_fifo_read(TISP_SEC, ISP_FR_VIDEO_CHANNEL, &buf.addr, &buf.priv);
		ispcore_unsave_addr(&buf);
		ispcore_give_buffer(chan, &buf);
	}
	isp_ch0_frm_done[TISP_SEC]++;
	ispcore_vb_end(TISP_SEC);
	ispcore_frame_settings(core, TISP_SEC);
	schedule_work(&sec_fd_work);
}

/* the scaled channels */
static void ispcore_ds_done(struct tx_isp_core_device *core, int dev, u32 status)
{
	int ch;

	for (ch = ISP_DS1_VIDEO_CHANNEL; ch < ISP_MAX_OUTPUT_VIDEOS; ch++) {
		struct frame_channel_buffer buf = { .pre_dequeue = 0 };

		if (!(status & ISP_IRQ_CH_DONE(ch)) || saveflag)
			continue;
		Tzn_Msca_addr_fifo_read(dev, ch, &buf.addr, &buf.priv);
		ispcore_give_buffer(&core->chans[ISP_CHANNEL(dev, ch)], &buf);
	}
}

static void ispcore_count_statis(int dev, u32 status)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(isp_statis_irq); i++)
		if (status & isp_statis_irq[i])
			isp_statis_cnt[dev][i]++;
}

static void ispcore_handle_errors(struct tx_isp_subdev *sd, u32 status)
{
	ISP_INFO("[ %s:%d ] ispcore: irq-status unusual 0x%08x, 0x%x, 0x%x\n ", __func__, __LINE__,
		 status, tx_isp_sd_readl(sd, ISP_ERR_INFO), tx_isp_sd_readl(sd, MSCA_ERR_INFO));
	tx_isp_sd_writel(sd, ISP_ERR_CLEAR, status);
	isp_err++;
	if (status & ISP_ERR_OVERFLOW) {
		isp_overflow++;
		ISP_WARNING("ispcore: isp overflow!!! isp_overflow_count = %d\n", isp_overflow);
	}
	if (status & ISP_ERR_BREAK_FRAME)
		isp_breakfrm++;
}

/* the last frame's buffer should have been taken before this one starts */
static void ispcore_check_pre_dequeue(void)
{
	unsigned int done = system_reg_read(MSCA_Y_FIFO) >> 8 & 0xf;
	unsigned int uv_done = system_reg_read(MSCA_UV_FIFO) >> 8 & 0xf;
	unsigned int lines = system_reg_read(MSCA_LINES);

	if (done)
		ISP_WARNING("dl = %d y = %d uv = %d\n", done, lines >> 16, uv_done);
}

static irqreturn_t ispcore_irq_callback(int irq, irqreturn_t ret)
{
	int r = irq_func_cb[irq] ? irq_func_cb[irq]() : IRQ_HANDLED;

	return r != IRQ_HANDLED ? r : ret;
}

static irqreturn_t ispcore_interrupt_service_routine(struct tx_isp_subdev *sd, u32 status, bool *handled)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	unsigned int joint_mode = isp_joint_mode(core);
	u32 status_main, status_sec, err, status2;
	irqreturn_t ret = IRQ_HANDLED;
	int i;

	status_main = tx_isp_sd_readl(sd, ISP_IRQ_STATUS(TISP_MAIN));
	tx_isp_sd_writel(sd, ISP_IRQ_CLEAR(TISP_MAIN), status_main);
	status_sec = tx_isp_sd_readl(sd, ISP_IRQ_STATUS(TISP_SEC));
	tx_isp_sd_writel(sd, ISP_IRQ_CLEAR(TISP_SEC), status_sec);
	err = tx_isp_sd_readl(sd, ISP_ERR_STATUS);

	if (status_main & ISP_IRQ_FRAME_START && isp_ch0_pre_dequeue_time > 0)
		ispcore_check_pre_dequeue();
	if (status_main & ISP_IRQ_CH_DONE(ISP_FR_VIDEO_CHANNEL))
		update_isp_osd();
	if (err)
		ispcore_handle_errors(sd, err);
	status2 = tx_isp_sd_readl(sd, ISP_IRQ2_STATUS);
	tx_isp_sd_writel(sd, ISP_IRQ2_CLEAR, status2);

	if (status_main & ISP_IRQ_FRAME_START) {
		ispcore_vb_start(TISP_MAIN);
		tisp_hardware_reg_refresh(TISP_MAIN);
		if (isp_ch0_pre_dequeue_time)
			private_schedule_work(&pre_frame_dequeue);
	}
	if (status_sec & ISP_IRQ_FRAME_START) {
		ispcore_vb_start(TISP_SEC);
		tisp_hardware_reg_refresh(TISP_SEC);
	}
	ispcore_count_statis(TISP_MAIN, status_main);

	if (!joint_mode) {
		if (status_main & ISP_IRQ_CH_DONE(ISP_FR_VIDEO_CHANNEL))
			ispcore_main_done(sd, 0);
	} else {
		if (status_sec & ISP_IRQ_CH_DONE(ISP_FR_VIDEO_CHANNEL))
			ispcore_main_done(sd, joint_mode);
		if (status_main & ISP_IRQ_CH_DONE(ISP_FR_VIDEO_CHANNEL))
			ispcore_joint_drain(sd, joint_mode);
	}
	ispcore_ds_done(core, TISP_MAIN, status_main);
	if (status_sec & ISP_IRQ_CH_DONE(ISP_FR_VIDEO_CHANNEL))
		ispcore_sec_done(core, joint_mode);
	ispcore_ds_done(core, TISP_SEC, status_sec);
	ispcore_count_statis(TISP_SEC, status_sec);

	/* the statistics; one of them may ask for the thread */
	for (i = 0; i < ISP_IRQ_NUM; i++) {
		if (status_main & (1u << i))
			ret = ispcore_irq_callback(i, ret);
		if (status_sec & (1u << i))
			ret = ispcore_irq_callback(TISP_SEC_IRQ + i, ret);
	}
	if (status2 & ISP_IRQ2_WDR)
		ret = ispcore_irq_callback(ISP_IRQ2_CB, ret);
	return ret;
}

/*
 * The output channels, as the frame channels see them.  With "bypass" the
 * sensor's picture goes to memory as it is, and the VIC does the work.
 */

static int ispcore_frame_channel_get_fmt(struct tx_isp_subdev_pad *pad, struct frame_image_format *fmt)
{
	struct tx_isp_core_device *core = sd_to_core(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	struct tisp_mbus_framefmt *mbus;
	unsigned int size;

	if (!core || IS_ERR_OR_NULL(chan) || IS_ERR_OR_NULL(fmt))
		return -EINVAL;

	if (!core->bypass[chan->vinum]) {
		memcpy(fmt, &chan->fmt, sizeof(*fmt));
		fmt->pix.sizeimage = 0;
		return 0;
	}

	mbus = &core->vin[chan->vinum].mbus;
	fmt->pix.width = mbus->width;
	fmt->pix.height = mbus->height;
	if (mbus_is_yuv(mbus->code)) {
		if (fmt->pix.pixelformat > TISP_VO_FMT_YVU_SEMIPLANAR_420)
			goto err_output;
		size = ALIGN(mbus->height, 16) * mbus->width * 3 >> 1;
	} else if (mbus_is_bayer(mbus->code) ||
		   /* all but the last infrared pattern */
		   (mbus_is_rgbir(mbus->code) && (mbus->code & 15) != 15)) {
		switch (fmt->pix.pixelformat) {
		case TISP_VO_FMT_YUV_SEMIPLANAR_420:
		case TISP_VO_FMT_YVU_SEMIPLANAR_420:
			size = 0;
			break;
		case TISP_VO_FMT_RAW8_1X8:
			size = mbus->width * mbus->height;
			break;
		case TISP_VO_FMT_RAW16_1X16:
			size = mbus->width * mbus->height * 2;
			break;
		default:
			goto err_output;
		}
	} else {
		ISP_ERROR("[error] [ %s:%d ] not support this format\n", __func__, __LINE__);
		return -1;
	}
	fmt->pix.sizeimage = size;
	fmt->crop_enable = false;
	fmt->scaler_enable = false;
	return 0;

err_output:
	ISP_ERROR("[ %s:%d ] Can not support this output format!!!\n", __func__, __LINE__);
	return -1;
}

/* the VIC has filled a buffer */
int ispcore_frame_channel_dqbuf(void *handle, int vinum, void *buffer)
{
	struct tx_isp_core_device *core = sd_to_core(handle);

	if (!core || IS_ERR_OR_NULL(buffer))
		return -EINVAL;
	ispcore_give_buffer(&core->chans[ISP_CHANNEL(vinum, ISP_FR_VIDEO_CHANNEL)], buffer);
	return 0;
}

/* let the submodules fill in the functions that do channel 0's work */
static void ispcore_create_raw_pipe(struct tx_isp_subdev *sd, int vinum, unsigned int pixelformat)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	struct priv_pipe *pipe = &core->raw_pipe[vinum];
	int i, ret;

	memset(pipe, 0, sizeof(*pipe));
	pipe->priv_dqbuf = ispcore_frame_channel_dqbuf;
	pipe->priv_core = sd;
	pipe->sensor_index = vinum;
	pipe->sensor_pixelformat = pixelformat;
	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		if (!sd->module.submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(sd->module.submods[i]), core, ioctl,
					 TX_ISP_EVENT_FRAME_CHAN_CREATE_PRIVATE_PIPO, pipe);
		if (ret && ret != -ENOIOCTLCMD)
			break;
	}
}

static void ispcore_frame_channel_s_fmt(struct isp_core_output_channel *chan, struct frame_image_format *fmt)
{
	struct frame_channel_format *format;
	unsigned int height = fmt->pix.height;
	int i;

	/* all but the last, which is no format */
	for (i = 0; i < ARRAY_SIZE(isp_output_fmt) - 1; i++)
		if (isp_output_fmt[i].fourcc == fmt->pix.pixelformat)
			break;
	if (i == ARRAY_SIZE(isp_output_fmt) - 1) {
		ISP_ERROR("[ %s:%d ] unfound the pixelformat = %d\n", __func__, __LINE__,
			  fmt->pix.pixelformat);
		return;
	}
	format = &isp_output_fmt[i];
	if (format->fourcc <= TISP_VO_FMT_YVU_SEMIPLANAR_420)
		height = ALIGN(height, 16);
	fmt->pix.bytesperline = fmt->pix.width * format->depth >> 3;
	fmt->pix.sizeimage = fmt->pix.bytesperline * height;
	fmt->pix.priv = (unsigned int)format;
	chan->lineoffset = (format->depth >> 3) * fmt->pix.width;
}

static int ispcore_frame_channel_set_fmt(struct tx_isp_subdev_pad *pad, struct frame_image_format *fmt)
{
	struct tx_isp_core_device *core = sd_to_core(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	struct tisp_channel_attr attr;
	struct tx_isp_video_in *vin;
	int ret;

	if (!core || IS_ERR_OR_NULL(chan) || IS_ERR_OR_NULL(fmt))
		return -EINVAL;
	if (core->bypass[chan->vinum] == 1) {
		/*
		 * The original made the pipe anew also while it streamed: the
		 * interrupt called a cleared priv_dqbuf, and the DMA had buffers
		 * at address 0.  libimp sets the format only of a channel that it
		 * has just opened, before REQBUFS and STREAMON.
		 */
		if (raw_stream[chan->vinum])
			return -EBUSY;
		ispcore_create_raw_pipe(pad->sd, chan->vinum, fmt->pix.pixelformat);
		return 0;
	}

	vin = &core->vin[chan->vinum];
	ISP_INFO("[ %s:%d ] chax=%d, width=%d height=%d ##\n", __func__, __LINE__,
		 chan->index, chan->fmt.pix.width, chan->fmt.pix.height);
	ISP_INFO("##  scaler_enable = %d, scaler_out_width = %d, scaler_out_height = %d\n",
		 fmt->scaler_enable, fmt->scaler_out_width, fmt->scaler_out_height);
	ISP_INFO("##  crop_enable = %d, crop_top = %d, crop_left = %d, crop_width = %d, crop_height = %d\n",
		 fmt->crop_enable, fmt->crop_top, fmt->crop_left, fmt->crop_width, fmt->crop_height);
	ISP_INFO("##  fcrop_enable = %d, fcrop_top = %d, fcrop_left = %d, fcrop_width = %d, crop_height = %d\n",
		 fmt->fcrop_enable, fmt->fcrop_top, fmt->fcrop_left, fmt->fcrop_width, fmt->fcrop_height);
	/* an unknown format is only reported */
	ispcore_frame_channel_s_fmt(chan, fmt);

	/* each step that is off passes on the size it gets */
	memset(&attr, 0, sizeof(attr));
	attr.fcrop_enable = fmt->fcrop_enable;
	attr.fcrop_x = fmt->fcrop_enable ? fmt->fcrop_left : 0;
	attr.fcrop_y = fmt->fcrop_enable ? fmt->fcrop_top : 0;
	attr.fcrop_width = fmt->fcrop_enable ? fmt->fcrop_width : vin->vi_max_width;
	attr.fcrop_height = fmt->fcrop_enable ? fmt->fcrop_height : vin->vi_max_height;
	attr.scaler_enable = fmt->scaler_enable;
	attr.scaler_width = fmt->scaler_enable ? fmt->scaler_out_width : attr.fcrop_width;
	attr.scaler_height = fmt->scaler_enable ? fmt->scaler_out_height : attr.fcrop_height;
	attr.crop_enable = fmt->crop_enable;
	attr.crop_x = fmt->crop_left;
	attr.crop_y = fmt->crop_top;
	attr.crop_width = fmt->crop_enable ? fmt->crop_width : attr.scaler_width;
	attr.crop_height = fmt->crop_enable ? fmt->crop_height : attr.scaler_height;

	if (chan->index < ISP_CHANNEL(TISP_SEC, 0))
		ret = tisp_channel_main_attr_set(chan->channel, &attr);
	else if (chan->index < ISP_CHANNEL(ISP_CORE_PIPE_NUM, 0))
		ret = tisp_channel_sec_attr_set(chan->channel, &attr);
	else
		return 0;
	if (ret) {
		ISP_ERROR("[ %s:%d ] tiziano set channel(%d) attr is error!!!\n", __func__, __LINE__,
			  chan->index);
		return 0;
	}
	memcpy(&chan->fmt, fmt, sizeof(*fmt));
	return 0;
}

static int ispcore_raw_pipe_s_stream(struct tx_isp_core_device *core, int vinum, int enable)
{
	struct priv_pipe *pipe = &core->raw_pipe[vinum];
	int ret;

	if (!pipe->priv_s_stream)
		return 0;
	if (enable)
		raw_stream[vinum] = true;
	ret = pipe->priv_s_stream(pipe->priv_vic, vinum, enable);
	if (ret || !enable)
		raw_stream[vinum] = false;
	return ret;
}

static int ispcore_frame_channel_streamon(struct tx_isp_subdev_pad *pad)
{
	struct tx_isp_core_device *core = sd_to_core(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	unsigned long flags = 0;
	int ret = 0;
	int i;

	if (!core || IS_ERR_OR_NULL(chan))
		return -EINVAL;
	if (core->bypass[chan->vinum] == 1)
		return ispcore_raw_pipe_s_stream(core, chan->vinum, 1);
	if (pad->state != TX_ISP_PADSTATE_LINKED)
		return 0;

	if (chan->state == TX_ISP_MODULE_RUNNING)
		return 0;

	/*
	 * This writes to the sensors, which sleeps; it was done with the lock
	 * held.  It comes before the start: the first frame may be done right
	 * after that, and is lost unless the frame channel is streaming by then.
	 */
	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		int vinum = chan->vinum;

		if (!pad->sd->module.submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(pad->sd->module.submods[i]), sensor, ioctl,
					 TX_ISP_EVENT_FRAME_SYNC_MODE, &vinum);
		if (ret && ret != -ENOIOCTLCMD)
			ISP_ERROR("[ %s:%d ] CODE:%d Failed to set frame sync.\n",
				  __func__, __LINE__, ret);
	}

	private_spin_lock_irqsave(&chan->slock, flags);
	if (chan->state == TX_ISP_MODULE_RUNNING) {
		private_spin_unlock_irqrestore(&chan->slock, flags);
		return 0;
	}
	if (chan->index < ISP_CHANNEL(TISP_SEC, 0))
		tisp_channel_main_start(chan->channel);
	else if (chan->index < ISP_CHANNEL(ISP_CORE_PIPE_NUM, 0))
		tisp_channel_sec_start(chan->channel);
	chan->state = TX_ISP_MODULE_RUNNING;
	pad->state = TX_ISP_PADSTATE_STREAM;
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return ret;
}

static int ispcore_frame_channel_streamoff(struct tx_isp_subdev_pad *pad)
{
	struct tx_isp_core_device *core = sd_to_core(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	struct tx_isp_sensor_attribute *attr;
	unsigned long flags = 0;
	bool running;

	if (!core || IS_ERR_OR_NULL(chan))
		return -EINVAL;
	if (core->bypass[chan->vinum] == 1)
		return ispcore_raw_pipe_s_stream(core, chan->vinum, 0);
	if (pad->state != TX_ISP_PADSTATE_STREAM)
		return 0;

	private_spin_lock_irqsave(&chan->slock, flags);
	running = chan->state == TX_ISP_MODULE_RUNNING;
	private_spin_unlock_irqrestore(&chan->slock, flags);
	if (!running)
		return 0;

	if (chan->index < ISP_CHANNEL(TISP_SEC, 0))
		tisp_channel_main_stop(chan->channel);
	else if (chan->index < ISP_CHANNEL(ISP_CORE_PIPE_NUM, 0))
		tisp_channel_sec_stop(chan->channel);

	chan->state = TX_ISP_MODULE_INIT;
	pad->state = TX_ISP_PADSTATE_LINKED;
	memset(&chan->fmt, 0, sizeof(chan->fmt));
	attr = core->vin[chan->vinum].attr;
	if (attr) {		/* the sensor may be gone */
		attr->again = 0;
		attr->integration_time = 0;
	}
	/* of all sensors */
	memset(core->wdr_en, 0, sizeof(core->wdr_en));
	return 0;
}

/*
 * A buffer of channel 0 in a joint mode: 1 and 2 have the halves side by side,
 * 3 and 4 one above the other.  With 1 and 3 the second sensor's is the right
 * or lower half, with 2 and 4 the first one's.
 */
static void ispcore_queue_joint(struct tx_isp_core_device *core, struct isp_core_output_channel *chan,
				struct frame_channel_buffer *buf)
{
	struct tisp_pix_format *pix = &chan->fmt.pix;
	struct tisp_pix_format *sec = &core->chans[ISP_CHANNEL(TISP_SEC, ISP_FR_VIDEO_CHANNEL)].fmt.pix;
	unsigned int y = 0, uv = 0;
	int i, dev, moved;

	switch (isp_joint_mode(core)) {
	case 1:
		y = pix->width - sec->width;
		uv = y;
		break;
	case 2:
		y = sec->width;
		uv = y;
		break;
	case 3:
		y = (pix->height - sec->height) * pix->width;
		uv = y >> 1;
		break;
	case 4:
		y = sec->height * pix->width;
		uv = y >> 1;
		break;
	}
	moved = isp_joint_mode(core) & 1 ? TISP_SEC : TISP_MAIN;
	for (i = 0; i < ISP_CORE_PIPE_NUM; i++) {
		/* mode 1 begins with the second one */
		dev = isp_joint_mode(core) == 1 ? !i : i;
		if (dev == moved)
			Tzn_Msca_addr_fifo_write(dev, chan->channel, buf->addr + y, buf->priv + uv);
		else
			Tzn_Msca_addr_fifo_write(dev, chan->channel, buf->addr, buf->priv);
	}
}

static int ispcore_frame_channel_qbuf(struct tx_isp_subdev_pad *pad, struct frame_channel_buffer *buf)
{
	struct tx_isp_core_device *core = sd_to_core(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	struct frame_channel_video_buffer *video;
	struct priv_pipe *pipe;
	unsigned long flags = 0;
	unsigned int joint_mode;

	if (!core || IS_ERR_OR_NULL(chan) || IS_ERR_OR_NULL(buf))
		return -EINVAL;
	joint_mode = isp_joint_mode(core);
	if (core->bypass[chan->vinum] == 1) {
		pipe = &core->raw_pipe[chan->vinum];
		return pipe->priv_qbuf ? pipe->priv_qbuf(pipe->priv_vic, chan->vinum, buf) : 0;
	}
	if (pad->link.flag & TX_ISP_PADLINK_LFB)
		return 0;

	video = container_of(buf, struct frame_channel_video_buffer, buf);
	video->vb.buf_state = 4;
	private_spin_lock_irqsave(&chan->slock, flags);
	if (chan->fmt.pix.pixelformat > TISP_VO_FMT_YVU_SEMIPLANAR_420) {
		/* the lock was kept here, and the next call hung */
		private_spin_unlock_irqrestore(&chan->slock, flags);
		ISP_ERROR("[error] [ %s:%d ] not support this format\n", __func__, __LINE__);
		return -1;
	}
	video->vb.buf_state = 5;
	video->vb.qcnt++;

	if (joint_mode > 4) {
		ISP_ERROR("[ %s:%d ] error: unsupported joint_mode = %d\n", __func__, __LINE__,
			  joint_mode);
	} else {
		buf->priv = buf->addr + ALIGN(chan->fmt.pix.height, 16) * chan->fmt.pix.width;
		/* the second channel 0 has no picture of its own in a joint mode */
		if (joint_mode && chan->index == ISP_FR_VIDEO_CHANNEL)
			ispcore_queue_joint(core, chan, buf);
		else if (!joint_mode || chan->index != ISP_CHANNEL(TISP_SEC, ISP_FR_VIDEO_CHANNEL))
			Tzn_Msca_addr_fifo_write(chan->index / ISP_MAX_OUTPUT_VIDEOS, chan->channel,
						 buf->addr, buf->priv);
	}
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return 0;
}

static int ispcore_frame_channel_freebufs(struct tx_isp_subdev_pad *pad, void *data)
{
	struct tx_isp_core_device *core = sd_to_core(pad->sd);
	struct isp_core_output_channel *chan = pad->priv;
	struct priv_pipe *pipe;
	unsigned long flags = 0;
	bool joint;
	int ret;

	if (!core || IS_ERR_OR_NULL(chan))
		return -EINVAL;
	joint = isp_joint_mode(core) != 0;
	if (core->bypass[chan->vinum] == 1) {
		pipe = &core->raw_pipe[chan->vinum];
		ret = pipe->priv_clearbuf ? pipe->priv_clearbuf(pipe->priv_vic, chan->vinum, data) : 0;
		raw_stream[chan->vinum] = false;	/* that stops it, too */
		return ret;
	}
	if (pad->link.flag & TX_ISP_PADLINK_LFB)
		return 0;

	/* device 1's queue only; in a joint mode device 0's channels stand for it */
	private_spin_lock_irqsave(&chan->slock, flags);
	if (chan->index < ISP_CHANNEL(TISP_SEC, 0) ? joint :
	    chan->index < ISP_CHANNEL(ISP_CORE_PIPE_NUM, 0) && !joint)
		tisp_channel_sec_fifo_clear(chan->channel);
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
	case TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER:
		return ispcore_frame_channel_freebufs(pad, data);
	default:
		return 0;
	}
}

/* the core itself */

static void ispcore_fill_sensor_info(struct tx_isp_video_in *vin, struct tisp_sensor_info *info)
{
	struct tx_isp_sensor_attribute *attr = vin->attr;

	memset(info, 0, sizeof(*info));
	info->width = vin->vi_max_width;
	info->height = vin->vi_max_height;
	/* a longer name ran over the rest of the structure */
	strlcpy(info->name, attr->name, sizeof(info->name));
	info->fps = vin->fps;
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
	info->dev = vin->info->sensor_id;
}

static int ispcore_sync_sensor_attr(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_core_device *core = sd_to_core(sd);
	struct tx_isp_video_in *vin = arg;
	struct tisp_sensor_info info;
	int i;

	if (!core) {
		ISP_ERROR("[ %s:%d ] The parameter is invalid!\n", __func__, __LINE__);
		return -EINVAL;
	}
	if (!vin) {
		/*
		 * The sensor that sends this is gone.  The original forgets them
		 * all, also one that still runs: its AE then goes through a null
		 * pointer.
		 */
		tisp_life_lock();
		for (i = 0; i < ISP_CORE_VIN_NUM; i++)
			if (core->state[i] < TX_ISP_MODULE_INIT)
				memset(&core->vin[i], 0, sizeof(core->vin[i]));
		tisp_life_unlock();
		return 0;
	}
	/* the number comes from the application */
	if (vin->info->sensor_id >= ISP_CORE_VIN_NUM) {
		ISP_ERROR("[ %s:%d ] The parameter is invalid!\n", __func__, __LINE__);
		return -EINVAL;
	}
	tisp_life_lock();	/* others use the pointers in it */
	memcpy(&core->vin[vin->info->sensor_id], vin, sizeof(*vin));
	ispcore_fill_sensor_info(vin, &info);
	tiziano_sync_sensor_attr(&info);
	tisp_life_unlock();
	return 0;
}

static int isp_fw_process(void *data)
{
	while (!private_kthread_should_stop())
		tisp_fw_process(TISP_MAIN);
	return 0;
}

static int isp_fw_process1(void *data)
{
	while (!private_kthread_should_stop())
		tisp_fw_process(TISP_SEC);
	return 0;
}

/*
 * The interrupts are the core's, not a sensor's.  When the sensors work
 * together, they are on from the moment that both stream until neither does.
 */
static bool ispcore_sensors_apart(struct tx_isp_core_device *core)
{
	return core->dual.sensor_num == 1 || core->dual.mode == 0;
}

static void ispcore_irq_enable(struct tx_isp_subdev *sd, int vinum, bool enable)
{
	struct tx_isp_irq_device *irqdev = &sd->irqdev;
	unsigned long flags = 0;

	private_spin_lock_irqsave(&irqdev->slock[0], flags);
	if (vinum < ISP_CORE_PIPE_NUM) {
		tx_isp_sd_writel(sd, ISP_IRQ_ENABLE(vinum), enable ? 0xffffffff : 0);
		if (enable) {
			tx_isp_sd_writel(sd, ISP_ERR_ENABLE(vinum), 0xffffffff);
			tx_isp_sd_writel(sd, ISP_IRQ2_ENABLE(vinum), ISP_IRQ2_USED);
		}
	}
	private_spin_unlock_irqrestore(&irqdev->slock[0], flags);
}

static int ispcore_video_s_stream(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	int vinum = init->vinum;
	unsigned long flags = 0;
	int ret = 0;
	int i;

	if ((unsigned int)vinum >= ISP_CORE_VIN_NUM)
		return -EINVAL;

	private_spin_lock_irqsave(&core->slock, flags);
	if (core->state[vinum] < TX_ISP_MODULE_INIT) {
		private_spin_unlock_irqrestore(&core->slock, flags);
		ISP_ERROR("[ %s:%d ] the device hasn't been inited!\n", __func__, __LINE__);
		return -1;
	}
	private_spin_unlock_irqrestore(&core->slock, flags);

	core->frame_state = 0;
	core->vflip_state = 0;
	core->hflip_state = 0;
	core->frame_sequeue = 0;

	if (init->enable && core->state[vinum] == TX_ISP_MODULE_INIT) {
		core->state[vinum] = TX_ISP_MODULE_RUNNING;
	} else if (!init->enable && core->state[vinum] == TX_ISP_MODULE_RUNNING) {
		/* the channels of both sensors */
		for (i = 0; i < ISP_CHANNEL(ISP_CORE_PIPE_NUM, 0) && i < core->num_chans; i++)
			if (core->chans[i].state == TX_ISP_MODULE_RUNNING)
				ispcore_frame_channel_streamoff(core->chans[i].pad);
		core->state[vinum] = TX_ISP_MODULE_INIT;
	}

	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		if (!sd->module.submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(sd->module.submods[i]), video, s_stream, init);
		if (ret && ret != -ENOIOCTLCMD)
			break;
	}

	ispcore_irq_enable(sd, vinum, init->enable);
	if (init->enable) {
		if (ispcore_sensors_apart(core) || (core->state[TISP_MAIN] == TX_ISP_MODULE_RUNNING &&
						    core->state[TISP_SEC] == TX_ISP_MODULE_RUNNING)) {
			tx_isp_enable_irq(sd, vinum);
			tisp_ipc_triger();
		}
	} else if (ispcore_sensors_apart(core) || (core->state[TISP_MAIN] < TX_ISP_MODULE_RUNNING &&
						   core->state[TISP_SEC] < TX_ISP_MODULE_RUNNING)) {
		tx_isp_disable_irq(sd, vinum);
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static int ispcore_stop_thread(struct tx_isp_core_device *core, int dev)
{
	int ret;

	if (!core->process_thread[dev])
		return 0;
	ret = private_kthread_stop(core->process_thread[dev]);
	if (ret)
		ISP_ERROR("[ %s:%d ] kthread_stop was failed!\n", __func__, __LINE__);
	else
		core->process_thread[dev] = NULL;
	return ret;
}

static int ispcore_stop(struct tx_isp_core_device *core, struct tx_isp_initarg *init)
{
	int vinum = init->vinum;
	int ret = 0;

	if (isp_ch0_pre_dequeue_time > 0) {
		cancel_work_sync(&pre_frame_dequeue);
		flush_workqueue(system_wq);
	}
	if (core->state[vinum] == TX_ISP_MODULE_RUNNING)
		ispcore_video_s_stream(&core->sd, init);
	if (core->state[vinum] == TX_ISP_MODULE_INIT) {
		core->state[vinum] = TX_ISP_MODULE_DEINIT;
		core->stop_count++;
		core->active_count--;
	}
	if (vinum >= ISP_CORE_PIPE_NUM)
		return 0;

	ret = ispcore_stop_thread(core, vinum);
	tisp_process_deinit(vinum);
	if (core->state[0] < TX_ISP_MODULE_INIT && core->state[1] < TX_ISP_MODULE_INIT &&
	    core->state[2] < TX_ISP_MODULE_INIT)
		tisp_disable_tuning();
	tisp_deinit(vinum);
	core->wdr_changed = false;
	core->bypass[vinum] = 0;
	memset(&core->bin_path[vinum], 0, sizeof(core->bin_path[vinum]));
	isp_core_tuning_clear(vinum, core->tuning);
	system_reg_write(MSCA_SEC_CTL, 1);
	return ret;
}

/* the input's size and, until they are set, the output formats */
static void ispcore_set_input(struct tx_isp_core_device *core, int vinum)
{
	struct isp_core_input_control *contrl = &core->contrl;
	struct frame_channel_format *format = &isp_output_fmt[contrl->fmt_end];
	struct tisp_mbus_framefmt *mbus = &core->vin[vinum].mbus;
	int i;

	if (mbus->width > ISP_MAX_WIDTH || mbus->height > ISP_MAX_HEIGHT) {
		ISP_ERROR("Sensor outputs bigger resolution than that ISP device can't deal with!\n");
		return;
	}
	contrl->inwidth = mbus->width;
	contrl->inheight = mbus->height;

	for (i = 0; i < core->num_chans; i++) {
		struct tisp_pix_format *pix = &core->chans[i].fmt.pix;

		if (!core->chans[i].state)
			continue;
		pix->width = contrl->inwidth;
		pix->height = contrl->inheight;
		pix->pixelformat = format->fourcc;
		pix->bytesperline = pix->width * format->depth >> 3;
		pix->sizeimage = pix->bytesperline * pix->height;
	}
	if (mbus->width >= 3000) {
		ISP_WARNING("cpu0_status = %d\n", read_c0_status());
		outl(0, MEM_PORT_CTL);
		outl(0x8840400f, MEM_PRIORITY);
	}
}

static int ispcore_start_thread(struct tx_isp_core_device *core, int dev)
{
	struct task_struct **thread = &core->process_thread[dev];

	if (!IS_ERR_OR_NULL(*thread) || core->bypass[dev])
		return 0;
	*thread = dev == TISP_MAIN ? private_kthread_run(isp_fw_process, NULL, "isp_fw_process") :
				     private_kthread_run(isp_fw_process1, NULL, "isp_fw_process1");
	if (IS_ERR_OR_NULL(*thread)) {
		*thread = NULL;		/* an error was kept, and then stopped as a thread */
		ISP_ERROR("[ %s:%d ] kthread_run was failed!\n", __func__, __LINE__);
		return -EINVAL;
	}
	return 0;
}

static int ispcore_core_ops_init(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_core_device *core = sd_to_core(sd);
	int vinum = init->vinum;
	struct tisp_sensor_info info;
	struct tx_isp_video_in *vin;
	unsigned long flags = 0;
	int bayer, ret;
	char *path;

	if (!core || (unsigned int)vinum >= ISP_CORE_VIN_NUM)
		return -EINVAL;
	if (core->state[vinum] == TX_ISP_MODULE_SLAKE)
		return 0;
	if (!init->enable)
		return ispcore_stop(core, init);

	private_spin_lock_irqsave(&core->slock, flags);
	if (core->state[vinum] != TX_ISP_MODULE_DEINIT) {
		private_spin_unlock_irqrestore(&core->slock, flags);
		ISP_ERROR("[ %s:%d ] Can't init ispcore when its state is %d,%d,%d\n!", __func__, __LINE__,
			  core->state[vinum], TX_ISP_MODULE_DEINIT, TX_ISP_MODULE_INIT);
		return -1;
	}
	private_spin_unlock_irqrestore(&core->slock, flags);

	vin = &core->vin[vinum];
	if (!vin->attr || !vin->info) {
		ISP_ERROR("[ %s:%d ] there is no sensor %d\n", __func__, __LINE__, vinum);
		return -EINVAL;
	}
	ispcore_set_input(core, vinum);
	core->active_count++;

	bayer = isp_mbus_to_bayer(vin->mbus.code);
	if (bayer == -1)
		ISP_ERROR("[ %s:%d ] ISP mbus code set error!!!\n", __func__, __LINE__);
	ispcore_fill_sensor_info(vin, &info);
	info.bayer = bayer;
	info.wdr_en = core->wdr_en[vinum];
	info.day_night = core->isp_daynight_switch[vinum] == DAYNIGHT_BOOT_NIGHT;
	BUILD_BUG_ON(sizeof(info.dual) != sizeof(core->dual));
	memcpy(&info.dual, &core->dual, sizeof(info.dual));

	path = core->bin_path[vinum].path;
	switch (info.dev) {
	case TISP_MAIN:
		ret = tisp_main_init(&info, path);
		break;
	case TISP_SEC:
		ret = tisp_sec_init(&info, path);
		break;
	case 2:
		ISP_INFO("[ %s:%d ] The third sensor init\n", __func__, __LINE__);
		ret = 0;
		break;
	default:
		ISP_ERROR("[ %s:%d ] Can not support this sensor id:%d\n", __func__, __LINE__, info.dev);
		return -1;
	}
	if (ret) {
		memset(&core->bin_path[vinum], 0, sizeof(core->bin_path[vinum]));
		ISP_ERROR("TIZIANO ISP INIT Failed!!!!\n");
		return -1;
	}

	if (core->state[TISP_MAIN] == TX_ISP_MODULE_DEINIT) {
		ISP_INFO("[ %s:%d ] tisp init\n", __func__, __LINE__);
		tisp_process_init();
	}
	if (vinum < ISP_CORE_PIPE_NUM) {
		tisp_stream_on(&info);
		ret = ispcore_start_thread(core, vinum);
		if (ret)
			return ret;
	}
	core->state[vinum] = TX_ISP_MODULE_INIT;
	system_reg_write(MSCA_SEC_CTL, 1);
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
			ret = tx_isp_subdev_call(sub, core, init, arg);
			break;
		case TX_ISP_EVENT_SYNC_SENSOR_ATTR:
			ret = tx_isp_subdev_call(sub, sensor, sync_sensor_attr, arg);
			break;
		default:
			return 0;
		}
		if (ret && ret != -ENOIOCTLCMD) {
			if (i < 0)
				ISP_ERROR("[ %s:%d ] Failed to ioctl!\n", __func__, __LINE__);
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
			ISP_ERROR("[ %s:%d ] Failed to " what " %s\n", __func__, __LINE__, _m->name); \
			break;									\
		}										\
	}											\
} while (0)

/* let the core's clock come from the PLL that the module's parameter names */
static void ispcore_set_clk_parent(struct device *dev)
{
	const char *parent = get_clk_name();
	struct clk *mux;
	int i;

	for (i = 0; i < ARRAY_SIZE(sclk_name); i++)
		if (!strcmp(parent, sclk_name[i]))
			break;
	mux = private_devm_clk_get(dev, "mux_isp");
	if (IS_ERR(mux)) {
		ISP_WARNING("get mux_isp failed!\n");
		return;
	}
	if (i == ARRAY_SIZE(sclk_name)) {
		ISP_WARNING("The %s was not found!\n", parent);
		return;
	}
	if (clk_set_parent(mux, clk_get(NULL, sclk_name[i])))
		ISP_WARNING("Failed to modify the parent clock.\n");
}

static int ispcore_activate_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core = sd_to_core(sd);
	int isp_clk;
	int i;

	if (!core)
		return -EINVAL;
	if (core->state[0] != TX_ISP_MODULE_SLAKE)
		return 0;

	isp_clk = get_isp_clk();
	ispcore_set_clk_parent(sd->module.dev);
	for (i = 0; i < sd->clk_num; i++) {
		unsigned long rate = private_clk_get_rate(sd->clks[i]);

		if (rate != DUMMY_CLOCK_RATE && rate != isp_clk)
			private_clk_set_rate(sd->clks[i], isp_clk);
		private_clk_prepare_enable(sd->clks[i]);
	}
	for (i = 0; i < core->num_chans; i++) {
		if (core->chans[i].state != TX_ISP_MODULE_SLAKE) {
			ISP_ERROR("[ %s:%d ] The state of channel%d is invalid when be activated!\n",
				  __func__, __LINE__, i);
			return -1;
		}
		core->chans[i].state = TX_ISP_MODULE_ACTIVATE;
	}
	core->tuning->event(core->tuning, TX_ISP_EVENT_ACTIVATE_MODULE, NULL);
	ispcore_for_submods(core, activate_module, "activate");
	for (i = 0; i < ISP_CORE_VIN_NUM; i++)
		core->state[i] = TX_ISP_MODULE_ACTIVATE;
	tisp_activate_all();
	return 0;
}

static int ispcore_slake_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core = sd_to_core(sd);
	unsigned int reset;
	int vinum, i;

	if (!core)
		return -EINVAL;

	for (vinum = 0; vinum < ISP_CORE_VIN_NUM; vinum++) {
		struct tx_isp_initarg init = { .enable = 0, .vinum = vinum };

		if (core->state[vinum] == TX_ISP_MODULE_SLAKE)
			continue;
		if (core->state[vinum] > TX_ISP_MODULE_DEINIT)
			ispcore_core_ops_init(sd, &init);
		for (i = 0; i < core->num_chans; i++)
			core->chans[i].state = TX_ISP_MODULE_SLAKE;
		core->tuning->event(core->tuning, TX_ISP_EVENT_SLAVE_MODULE, NULL);
		core->state[vinum] = TX_ISP_MODULE_SLAKE;
	}
	/* the ones that did not stop above */
	for (i = 0; i < ISP_CORE_PIPE_NUM; i++)
		ispcore_stop_thread(core, i);
	tisp_disable_tuning();
	tisp_slake_all();
	ispcore_for_submods(core, slake_module, "slake");

	system_reg_write(ISP_STOP, system_reg_read(ISP_STOP) | 1);
	while (!(system_reg_read(ISP_STOP_STATE) & 1))
		;
	reset = system_reg_read(ISP_RESET);
	system_reg_write(ISP_RESET, reset | 1);
	system_reg_write(ISP_RESET, reset & ~1);

	for (i = sd->clk_num - 1; i >= 0; i--)
		private_clk_disable_unprepare(sd->clks[i]);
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

/* struct tisp_expr_attr, word by word */
static const char * const isp_expr_names[] = {
	"Mode",
	"IntegrationTimeMode", "AGainManualMode", "DGainManualMode", "IspDGainManualMode",
	"IntegrationTime", "AGain", "DGain", "IspDGain",
	"MinIntegrationTimeMode", "MinAGainMode", "MinDgainMode", "MinIspDGainMode",
	"MaxIntegrationTimeMode", "MaxAGainMode", "MaxDgainMode", "MaxIspDGainMode",
	"MinIntegrationTime", "MinAGain", "MinDgain", "MinIspDGain",
	"MaxIntegrationTime", "MaxAGain", "MaxDgain", "MaxIspDGain",
};

static void isp_expr_show(struct seq_file *m, const char *prefix, const struct tisp_expr_attr *expr)
{
	const u32 *value = (const u32 *)expr;
	int i;

	BUILD_BUG_ON(sizeof(*expr) != sizeof(u32) * ARRAY_SIZE(isp_expr_names));
	for (i = 0; i < ARRAY_SIZE(isp_expr_names); i++)
		private_seq_printf(m, "%s%s : %d\n", prefix, isp_expr_names[i], value[i]);
}

/* a gain from its reciprocal; there is none before the first statistics */
static u32 isp_awb_gain(u32 value)
{
	return value ? 0x10000 / value : 0;
}

static void isp_antiflicker_show(struct seq_file *m, int dev)
{
	struct tisp_antiflick_attr attr = { .mode = 0 };
	u16 node_num = 0;
	u16 *nodes;
	int i;

	tisp_g_antiflick(dev, &attr);
	private_seq_printf(m, "Antiflicker : %s freq: %d\n",
			   attr.mode == 0 ? "disable" : attr.mode == 2 ? "auto" : "normal",
			   attr.mode == 0 ? 0 : attr.hz);

	nodes = private_kmalloc(ANTIFLICKER_NODES * sizeof(*nodes), GFP_KERNEL);
	if (!nodes)
		return;
	memset(nodes, 0, ANTIFLICKER_NODES * sizeof(*nodes));
	if (!tisp_get_antiflicker_step(dev, nodes, &node_num)) {
		private_seq_printf(m, "Antiflicker nodes: %d: step : ", node_num + 1);
		for (i = 0; i <= node_num && i < ANTIFLICKER_NODES; i++)
			private_seq_printf(m, "%d. ", nodes[i]);
		private_seq_printf(m, "\n");
	}
	private_kfree(nodes);
}

/* with the firmware held */
static void isp_dev_info_show(struct seq_file *m, struct tx_isp_core_device *core, int dev)
{
	struct tx_isp_video_in *vin = &core->vin[dev];
	struct tisp_tuning_attr *tattr = tisp_tattr;
	struct tisp_wb_global_statis statis;
	struct tisp_ae_exprinfo expr;
	struct tisp_wb_attr wb;
	struct tisp_bin_info *bin;
	u32 lce[ISP_CORE_PIPE_NUM];
	int day_night;

	if (!vin->attr || !vin->info)
		return;
	bin = &tattr->bin[dev];
	tisp_lce_get_debug(lce);

	private_seq_printf(m, "Software Version : %s\n", TX_ISP_VERSION);
	private_seq_printf(m, "SENSOR NAME : %s\n", vin->attr->name);
	private_seq_printf(m, "SENSOR OUTPUT WIDTH : %d\n", vin->mbus.width);
	private_seq_printf(m, "SENSOR OUTPUT HEIGHT : %d\n", vin->mbus.height);
	private_seq_printf(m, "ISP OUTPUT FPS : %d / %d\n", vin->fps >> 16, vin->fps & 0xffff);
	private_seq_printf(m, "SENSOR OUTPUT  : %s\n", isp_mbus_name(vin->mbus.code));
	private_seq_printf(m, "SENSOR DFBOOT  : %d\n", vin->info->default_boot);
	day_night = tisp_day_or_night_g_ctrl(dev);
	private_seq_printf(m, "ISP Runing Mode : %s\n",
			   day_night == 0 ? "day" : day_night == 1 ? "night" : "custom");
	private_seq_printf(m, "Saturation : %d\n", tattr->saturation[dev]);
	private_seq_printf(m, "Sharpness : %d\n", tattr->sharpness[dev]);
	private_seq_printf(m, "Contrast : %d\n", tattr->contrast[dev]);
	private_seq_printf(m, "Brightness : %d\n", tattr->brightness[dev]);
	private_seq_printf(m, "Hue : %d\n", tattr->hue[dev]);
	private_seq_printf(m, "expo fs : %d\n", vin->attr->expo_fs);
	private_seq_printf(m, "Wdr En : %d\n", core->wdr_en[dev]);
	private_seq_printf(m, "Bypass : %d\n", core->bypass[dev]);
	private_seq_printf(m, "Dual mode : %d, Sensor Num : %d, Joint_mode : %d\n",
			   core->dual.mode, core->dual.sensor_num, isp_joint_mode(core));
	isp_antiflicker_show(m, dev);
	private_seq_printf(m, "FlipMode: %d\n", core->tuning->ctrls[dev].hvflip);
	private_seq_printf(m, "FD Soft Interrupt Time : %d\n", isp_ch0_pre_dequeue_time);

	tisp_g_awb_attr(dev, &wb);
	tisp_g_awb_global_statis_attr(dev, &statis);
	private_seq_printf(m, "*********** Bin Attr ***********\n");
	private_seq_printf(m, "Version : V%s\n", bin->version);
	private_seq_printf(m, "DayStatus : 0x%x\n", bin->status.day);
	private_seq_printf(m, "NightStatus : 0x%x\n", bin->status.night);
	private_seq_printf(m, "DefaultPath : %s\n", core->bin_path[dev].path);
	private_seq_printf(m, "RunningPath : %s\n", bin->path);

	private_seq_printf(m, "********* Ae Expr Info *********\n");
	tisp_g_ae_exprinfo_attr(dev, &expr);
	private_seq_printf(m, "AeIntegrationTimeUnit : %d\n", expr.unit);
	isp_expr_show(m, "Ae", &expr.expr);
	isp_expr_show(m, "AeShort", &expr.expr_short);
	private_seq_printf(m, "AWBGlobalRgain: %d\n", isp_awb_gain(statis.global.rgain));
	private_seq_printf(m, "AWBGlobalBgain: %d\n", isp_awb_gain(statis.global.bgain));
	private_seq_printf(m, "AWBWeightedRgain: %d\n", isp_awb_gain(statis.weighted.rgain));
	private_seq_printf(m, "AWBWeightedBgain: %d\n", isp_awb_gain(statis.weighted.bgain));
	private_seq_printf(m, "AWBStartRgain: %d\n", wb.start.rgain);
	private_seq_printf(m, "AWBStartBgain: %d\n", wb.start.bgain);
	private_seq_printf(m, "AWBColorTemperature: %d\n", wb.ct);
	private_seq_printf(m, "TotalGainDb : %d\n", expr.tgain_db);
	private_seq_printf(m, "TotalGainDbShort : %d\n", expr.tgain_db_short);
	private_seq_printf(m, "ExposureValue : %d\n", expr.ev);
	private_seq_printf(m, "EVLog2 : %d\n", expr.ev_log2);
	private_seq_printf(m, "debug%d : %d, %d,%d,%d, %d,%d,%d, %d,%d\n", dev,
			   isp_ch0_frm_done[dev], event_busy[dev],
			   isp_statis_cnt[dev][0], isp_statis_cnt[dev][1], isp_statis_cnt[dev][2],
			   isp_statis_cnt[dev][3], isp_statis_cnt[dev][4], isp_statis_cnt[dev][5],
			   lce[dev]);
}

static int isp_info_show(struct seq_file *m, struct tx_isp_core_device *core)
{
	int dev;

	for (dev = 0; dev < ISP_CORE_PIPE_NUM; dev++) {
		private_seq_printf(m, "****************** ISP( %d ) INFO **********************\n", dev);
		if (core->state[dev] < TX_ISP_MODULE_RUNNING)
			private_seq_printf(m, "This ISP( %d ) Don't Wrok\n", dev);
		else if (!tisp_hold(dev, TISP_NEED_AE | TOP_BYPASS_AWB | TISP_NEED_TUNING)) {
			/* nothing if the tuning device is closed: was not checked */
			isp_dev_info_show(m, core, dev);
			tisp_life_unlock();
		}
	}
	private_seq_printf(m, "debug : %d, %d, %d, %d, %d ,%d\n", isp_err, 0, 0, isp_err3,
			   isp_overflow, isp_breakfrm);
	return 0;
}

static long to_usecs(const struct timeval *tv)
{
	return tv->tv_sec * 1000000 + tv->tv_usec;
}

/* the time from frame to frame, and the part of it between them */
static int isp_vb_show(struct seq_file *m, struct tx_isp_core_device *core)
{
	int dev;

	for (dev = 0; dev < ISP_CORE_PIPE_NUM; dev++) {
		long next = to_usecs(&tv_frame_start_next[dev]);

		if (frame_vb_measure[dev] == VB_DONE)
			private_seq_printf(m, "ISP[%d]==>>frame_interival:%ld, vb:%ld\n", dev,
					   next - to_usecs(&tv_frame_start[dev]),
					   next - to_usecs(&tv_frame_end[dev]));
		else if (core->state[dev] < TX_ISP_MODULE_RUNNING)
			private_seq_printf(m, "This ISP( %d ) Don't Wrok\n", dev);
		else
			private_seq_printf(m, "ISP[%d]==>>vb measure error\n", dev);
	}
	return 0;
}

static int isp_core_debug_show(struct seq_file *m, void *v)
{
	struct tx_isp_core_device *core = sd_to_core(m->private);

	if (!core)
		return 0;
	if (isp_core_debug_type != 1)
		return isp_info_show(m, core);
	isp_core_debug_type = 0;
	return isp_vb_show(m, core);
}

static int dump_isp_info_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, isp_core_debug_show, PDE_DATA(inode), 0x2000);
}

static int isp_save_frames(struct tx_isp_core_device *core)
{
	unsigned int size = core->vin[0].mbus.width * core->vin[0].mbus.height * 3 >> 1;
	unsigned int num, i;
	void __iomem *frames;
	mm_segment_t old_fs;
	struct file *file;
	char name[64];
	int ret = 0;

	/* the product was compared, and could overflow */
	if (size && savenum > SAVE_SIZE / size) {
		savenum = SAVE_SIZE / size - 1;
		ISP_INFO("WARNING : savenum value exceed the limit, max savenum is %d\n", savenum);
	}
	num = savenum;
	saveflag = 1;
	/* the interrupt does it; without a stream this printed for ever */
	while (ACCESS_ONCE(saveflag)) {
		if (signal_pending(current)) {
			saveflag = 0;
			irq_count = 0;
			return -EINTR;
		}
		private_msleep(10);
	}

	frames = ioremap(SAVE_ADDR, SAVE_SIZE);
	ISP_INFO("[ %s:%d ] save vaddr is 0x%x\n", __func__, __LINE__, (unsigned int)frames);
	if (!frames)
		return -ENOMEM;
	for (i = 0; i < num; i++) {
		snprintf(name, sizeof(name), "/tmp/savenv12-%d.%s", i, "nv12");
		file = private_filp_open(name, O_CREAT | O_TRUNC | O_WRONLY, 0766);
		if (IS_ERR(file)) {
			ret = PTR_ERR(file);
			break;
		}
		old_fs = private_get_fs();
		private_set_fs(KERNEL_DS);
		private_vfs_write(file, (const char __force __user *)frames + i * size, size, &file->f_pos);
		private_filp_close(file, NULL);
		private_set_fs(old_fs);
		ISP_INFO("[ %s:%d ] The number of frames currently being saved is %d\n",
			 __func__, __LINE__, i);
	}
	iounmap(frames);
	return ret;
}

static ssize_t isp_save_cmd_set(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct tx_isp_core_device *core =
		sd_to_core(((struct seq_file *)file->private_data)->private);
	size_t len = min(count, sizeof(isp_save_cmd_buf) - 1);
	int ret;

	/* the length was not limited, nor the text terminated */
	if (private_copy_from_user(isp_save_cmd_buf, buffer, len))
		return -EFAULT;
	isp_save_cmd_buf[len] = '\0';

	if (!strncmp(isp_save_cmd_buf, "get_vb", 6)) {
		isp_core_debug_type = 1;
		memset(frame_vb_measure, VB_WAIT_START, sizeof(frame_vb_measure));
		private_msleep(200);
		return count;
	}
	if (!strncmp(isp_save_cmd_buf, "savenv12", 8)) {
		/* without a number the terminator may be the last byte */
		savenum = len > 9 ? simple_strtoull(isp_save_cmd_buf + 9, NULL, 0) : 0;
		ISP_INFO("[ %s:%d ] The number of the frames that need to be is %d\n",
			 __func__, __LINE__, savenum);
	}
	if (!core)
		return -EINVAL;
	ret = isp_save_frames(core);
	return ret ? ret : count;
}

static struct file_operations isp_info_proc_fops = {
	.read = private_seq_read,
	.open = dump_isp_info_open,
	.llseek = private_seq_lseek,
	.release = private_single_release,
	.write = isp_save_cmd_set,
};

/* the driver */

static int isp_core_output_channel_init(struct tx_isp_core_device *core)
{
	struct isp_core_output_channel *chans;
	int i;

	core->num_chans = core->sd.num_outpads;
	chans = private_kmalloc(core->num_chans * sizeof(*chans), GFP_KERNEL);
	if (!chans) {
		ISP_ERROR("[ %s:%d ] Failed to allocate sensor device\n", __func__, __LINE__);
		return -ENOMEM;
	}
	memset(chans, 0, core->num_chans * sizeof(*chans));

	for (i = 0; i < core->num_chans; i++) {
		struct isp_core_output_channel *chan = &chans[i];
		struct tx_isp_subdev_pad *pad = &core->sd.outpads[i];

		chan->index = i;
		chan->channel = i % ISP_MAX_OUTPUT_VIDEOS;
		chan->vinum = i / ISP_MAX_OUTPUT_VIDEOS;
		chan->pad = pad;
		if (pad->type == TX_ISP_PADTYPE_UNDEFINE) {
			chan->state = TX_ISP_MODULE_UNDEFINE;
			continue;
		}
		switch (i) {
		case ISP_CHANNEL(TISP_MAIN, ISP_FR_VIDEO_CHANNEL):
		case ISP_CHANNEL(TISP_SEC, ISP_FR_VIDEO_CHANNEL):
			chan->max_width = 2624;
			chan->max_height = 2048;
			chan->has_crop = true;
			break;
		case ISP_CHANNEL(TISP_MAIN, ISP_DS1_VIDEO_CHANNEL):
		case ISP_CHANNEL(TISP_SEC, ISP_DS1_VIDEO_CHANNEL):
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
	int i;

	BUILD_BUG_ON_LAYOUT(sizeof(*core) != 0x4e4);
	core = private_kmalloc(sizeof(*core), GFP_KERNEL);
	if (!core) {
		ISP_ERROR("[ %s:%d ] Failed to allocate sensor device\n", __func__, __LINE__);
		return -ENOMEM;
	}
	memset(core, 0, sizeof(*core));
	if (tx_isp_subdev_init(pdev, &core->sd, &core_subdev_ops)) {
		ISP_ERROR("[ %s:%d ] Failed to init isp module %s\n", __func__, __LINE__, pdev->name);
		private_kfree(core);
		return -ENOMEM;
	}
	private_spin_lock_init(&core->slock);
	private_mutex_init(&core->mlock);
	core->pdata = pdev->dev.platform_data;

	if (isp_core_output_channel_init(core)) {
		ISP_ERROR("[ %s:%d ] Failed to init output channels!\n", __func__, __LINE__);
		goto err_channels;
	}
	core->tuning = isp_core_tuning_init(&core->sd);
	if (!core->tuning) {
		ISP_ERROR("[ %s:%d ] Failed to init tuning module!\n", __func__, __LINE__);
		goto err_tuning;
	}

	for (i = 0; i < ISP_CORE_VIN_NUM; i++)
		core->state[i] = TX_ISP_MODULE_SLAKE;
	core->dual.sensor_num = 1;
	private_platform_set_drvdata(pdev, &core->sd);
	tx_isp_set_subdevdata(&core->sd, core);
	tx_isp_set_subdev_nodeops(&core->sd, core->tuning->fops);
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

	/*
	 * Stop everything first, as long as all of it is there: stopping needs
	 * the tuning device, the firmware's buffers and the registers.
	 */
	if (core->state[0] > TX_ISP_MODULE_SLAKE)
		ispcore_slake_module(&core->sd);
	tisp_deinit(TISP_MAIN);
	if (core->dual.sensor_num != 1)
		tisp_deinit(TISP_SEC);
	private_platform_set_drvdata(pdev, NULL);
	tx_isp_subdev_deinit(&core->sd);	/* the node and the interrupt */
	cancel_work_sync(&main_fs_work);
	cancel_work_sync(&sec_fs_work);
	cancel_work_sync(&main_fd_work);
	cancel_work_sync(&sec_fd_work);
	cancel_work_sync(&pre_frame_dequeue);
	isp_core_tuning_deinit(core->tuning);
	tisp_free_tuning();
	sensor_early_exit();
	ispcore_sd = NULL;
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
