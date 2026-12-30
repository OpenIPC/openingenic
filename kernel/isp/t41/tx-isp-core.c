/*
 * The T41 ISP core as a subdevice: its state, its output channels, its
 * interrupt and the "isp-m0" entry in /proc.  The picture processing itself
 * is in the tiziano-*.c files.
 *
 * The core serves one sensor.  Its pictures leave by three scaled channels and,
 * from a sensor that has them, by one with the infrared pixels.  In direct mode
 * channel 0 goes to the encoder's memory without a buffer (tx-isp-ivdc.c).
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
#include <linux/version.h>
#include <linux/workqueue.h>

#include <txx-funcs.h>
#include "include/tx-isp-common.h"
#include "tx-isp-core.h"
#include "tx-isp-core-tuning.h"
#include "tx-isp-ivdc.h"
#include "tiziano-api.h"
#include "tiziano-modules.h"
#include "tiziano-msca.h"

#define TX_ISP_VERSION		"H20230630a"

#define ISP_MAX_WIDTH		4096
#define ISP_MAX_HEIGHT		4096

/* three words of interrupts, for irq_func_cb[]; the first has the ISP_IRQ_* bits */
#define ISP_IRQ_ENABLE		0x40020
#define ISP_IRQ_CLEAR		0x40024
#define ISP_IRQ_STATUS		0x40028
#define ISP_IRQ2_ENABLE		0x400a0
#define ISP_IRQ2_CLEAR		0x400a4
#define ISP_IRQ2_STATUS		0x400a8
#define ISP_IRQ3_ENABLE		0x400b0
#define ISP_IRQ3_CLEAR		0x400b4
#define ISP_IRQ3_STATUS		0x400b8
#define ISP_IRQ3_USED		0x3f
/* the errors */
#define ISP_ERR_ENABLE		0x40060
#define ISP_ERR_CLEAR		0x40064
#define ISP_ERR_STATUS		0x40068
#define ISP_ERR_INFO		0x40100

#define ISP_IRQ_CH_DONE(ch)	(1 << (ch))
#define ISP_IRQ_DIRECT_DONE	(1 << 13)
#define ISP_IRQ_FRAME_START	(1 << 20)
#define ISP_IRQ3_IR_DONE	(1 << 4)
#define ISP_ERR_BREAK_FRAME	(1 << 4)
#define ISP_ERR_OVERFLOW	(1 << 5)

/* places of the statistics in the first word, for the /proc entry */
enum {
	ISP_STATIS_AWB		= 3,
	ISP_STATIS_AE_ZONE	= 4,
	ISP_STATIS_AE_HIST	= 5,
	ISP_STATIS_AF		= 6,
	ISP_STATIS_GSM		= 7,
	ISP_STATIS_LCE		= 8,
	ISP_STATIS_ADR		= 9,
	ISP_STATIS_DEFOG	= 10,
	ISP_STATIS_WDR		= 11,
	ISP_STATIS_TMO		= 17,
};
#define ISP_IRQ_NUM		32

#define MSCA_CH_EN		0xf0008

/* the memory's arbiter */
#define MEM_PORT_CTL		0x1301206c
#define MEM_PRIORITY		0x13012028
/* the VIC's start, which a suspend loses */
#define VIC_RESTART		0xb3380000
#define VIC_RESTART_VALUE		5

/* what direct mode has for channel 0's addresses */
#define DIRECT_Y_ADDR		0x80000000
#define DIRECT_UV_ADDR		0x81000000
#define DIRECT_UV_OFFSET	0x01000000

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
int isp_nv12_wbit = 32;
int isp_nv12_hbit = 16;
int (*irq_func_cb[TISP_IRQ_NUM])(int dev);
static unsigned int staticIntpCont[ISP_IRQ_NUM];	/* calls of the first word's */

static unsigned char isp_core_debug_type;	/* 1: the next read shows the "get_vb" result */
static unsigned char frame_vb_measure;
static struct timeval tv_frame_start;
static struct timeval tv_frame_end;
static struct timeval tv_frame_start_next;
static int csc_switch;
static unsigned int isp_err, isp_overflow, isp_breakfrm;
static unsigned int isp_ch0_frm_done[ISP_MAX_OUTPUT_VIDEOS];
static unsigned int isp_ir_frm_done;
static unsigned int msca_pm_work_en;	/* MSCA_CH_EN while suspended */

static unsigned int savenum;		/* frames to save */
static unsigned int saveflag;		/* 1: at work */
static unsigned int irq_count;		/* frames saved */
static unsigned int tmp_addr, tmp_addr_uv;	/* the buffer that was in use before */
static char isp_save_cmd_buf[32];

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

/* of BGGR GBRG GRBG RGGB */
static const unsigned char mbus_bayer_pattern[] = { 1, 3, 2, 0 };

/* struct tisp_sensor_info.bayer: the pattern, and 0 to 2 for 8 to 12 bits or 3 for YUV */
static int isp_mbus_to_bayer(unsigned int code)
{
	if (mbus_is_yuv(code))
		return TISP_INPUT_YUV << 16;
	if (mbus_is_bayer(code)) {
		code -= TISP_VI_FMT_SBGGR8_1X8;
		return (code / 4) << 16 | mbus_bayer_pattern[code % 4];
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
	[TX_ISP_I2C_SET_EXPO_SHORT] = TX_ISP_EVENT_SENSOR_EXPO_SHORT,
	[TX_ISP_I2C_SET_FPS] = TX_ISP_EVENT_SENSOR_FPS,
};

/*
 * Pass the new exposure on to a sensor.  Those with "expo_fs" get it at the
 * frame's start, the others after its end; the flip does not wait for either.
 */
static void ispcore_send_i2c_msgs(unsigned int expo_fs)
{
	const int vinum = 0;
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
	ispcore_send_i2c_msgs(1);
}

void ispcore_irq_main_fd_work(struct work_struct *work)
{
	struct tx_isp_sensor_value value = { .vinum = 0 };

	if (!tisp_msca_state())
		tisp_msca_Shd_ctrl(TISP_MAIN);
	tx_isp_subdev_call(ispcore_sd, sensor, ioctl, TX_ISP_EVENT_SENSOR_LOGIC, &value);
	ispcore_send_i2c_msgs(0);
}

DECLARE_WORK(main_fs_work, ispcore_irq_main_fs_work);
DECLARE_WORK(main_fd_work, ispcore_irq_main_fd_work);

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
	unsigned int n = dev * TISP_SEC_IRQ + irq;

	/* The callers add the second device's offset too, which leads past the table: was not checked */
	if (n < ARRAY_SIZE(irq_func_cb))
		irq_func_cb[n] = func;
	return 0;
}

/* called by the frame channels' debug node */
void dump_msca_regs(void)
{
}

void tx_isp_enable_irq(struct tx_isp_subdev *sd)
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

void tx_isp_disable_irq(struct tx_isp_subdev *sd)
{
	struct tx_isp_irq_device *irqdev = &sd->irqdev;
	unsigned long flags = 0;

	private_spin_lock_irqsave(&irqdev->slock[0], flags);
	if (irqdev->disable_irq && irqdev->irq_enabled[0] == 1) {
		irqdev->disable_irq(irqdev, 0);
		irqdev->irq_enabled[0] = 0;
	}
	private_spin_unlock_irqrestore(&irqdev->slock[0], flags);
}

void isp_interrupts_enable(struct tx_isp_subdev *sd, int vinum)
{
	if (!tx_isp_get_subdevdata(ispcore_sd))
		return;
	tx_isp_sd_writel(sd, ISP_IRQ_ENABLE, 0xffffffff);
	tx_isp_sd_writel(sd, ISP_ERR_ENABLE, 0xffffffff);
	tx_isp_sd_writel(sd, ISP_IRQ2_ENABLE, 0xffffffff);
	tx_isp_sd_writel(sd, ISP_IRQ3_ENABLE, ISP_IRQ3_USED);
	tx_isp_enable_irq(sd);
}

void isp_interrupts_disable(struct tx_isp_subdev *sd, int vinum)
{
	if (!tx_isp_get_subdevdata(ispcore_sd))
		return;
	if (vinum == TISP_MAIN) {
		tx_isp_sd_writel(sd, ISP_IRQ_ENABLE, 0);
		tx_isp_sd_writel(sd, ISP_ERR_ENABLE, 0);
		tx_isp_sd_writel(sd, ISP_IRQ2_ENABLE, 0);
		tx_isp_sd_writel(sd, ISP_IRQ3_ENABLE, 0);
	} else if (vinum == TISP_SEC) {
		tx_isp_sd_writel(sd, ISP_IRQ_ENABLE + 0x10, 0);
	}
	tx_isp_disable_irq(sd);
}

/* let the pipeline end its frame */
static void ispcore_stop_pipeline(void)
{
	system_reg_write(ISP_STOP, system_reg_read(ISP_STOP) | 1);
	while (!(system_reg_read(ISP_STOP_STATE) & 1))
		;
}

/* the sensor's picture is flipped now, and begins with another colour */
int mbus_to_bayer_write(unsigned int code)
{
	u32 bayer = system_reg_read(ISP_BAYER(TISP_MAIN)) & ~0x1f;

	if (!mbus_is_bayer(code) && (code < 0x520c || code > 0x5213)) {
		ISP_ERROR("%s[%d] the format(0x%08x) of input couldn't be handled!\n",
			  __func__, __LINE__, code);
		return 0;
	}
	system_reg_write(ISP_BAYER(TISP_MAIN), bayer | mbus_bayer_pattern[code & 3]);
	return 0;
}

/* the interrupt */

static irqreturn_t ispcore_irq_thread_handle(struct tx_isp_subdev *sd, void *data)
{
	return 0;
}

static void ispcore_give_buffer(struct isp_core_output_channel *chan, u32 y, u32 uv)
{
	struct frame_channel_buffer buf = { .addr = y, .priv = uv };	/* the rest was not set */

	tx_isp_send_event_to_remote(chan->pad, TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, &buf);
}

/* in direct mode there is only a sign that the encoder may start */
static void ispcore_give_direct(struct tx_isp_core_device *core, unsigned char type)
{
	if (direct_mode && ivdc_vb_type == type)
		ispcore_give_buffer(&core->chans[ISP_FR_VIDEO_CHANNEL], DIRECT_Y_ADDR, DIRECT_UV_ADDR);
}

/* "savenv12": the next frame goes to the next place, at the end back to the buffer */
static void ispcore_save_next(struct tx_isp_core_device *core)
{
	struct tisp_pix_format *pix = &core->chans[ISP_FR_VIDEO_CHANNEL].fmt.pix;
	unsigned int size = pix->width * pix->height;
	unsigned int y, uv;

	if (irq_count == 0)
		tisp_msca_addr_fifo_read(ISP_FR_VIDEO_CHANNEL, &tmp_addr, &tmp_addr_uv);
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
	tisp_msca_addr_fifo_write(ISP_FR_VIDEO_CHANNEL, y, uv);
}

/* channel 0's picture is done */
static void ispcore_main_buffer(struct tx_isp_core_device *core)
{
	struct isp_core_output_channel *chan = &core->chans[ISP_FR_VIDEO_CHANNEL];
	u32 y, uv;

	if (saveflag) {
		ispcore_save_next(core);
	} else if (direct_mode) {
		tisp_msca_addr_fifo_write(chan->channel, DIRECT_Y_ADDR, DIRECT_UV_ADDR);
	} else {
		tisp_msca_addr_fifo_read(ISP_FR_VIDEO_CHANNEL, &y, &uv);
		if (y >= SAVE_ADDR) {
			/* one that "savenv12" queued stands for the application's own */
			y = tmp_addr;
			uv = tmp_addr_uv;
		}
		ispcore_give_buffer(chan, y, uv);
	}
}

/*
 * Settings that change between two frames.  With a switch to night the chroma
 * goes off at once, with one to day it comes back a frame later, when the new
 * settings are in use.
 */
static void ispcore_frame_settings(struct tx_isp_core_device *core)
{
	struct isp_core_tuning_driver *tuning = core->tuning;
	struct tx_isp_initarg arg = { .vinum = TISP_MAIN };

	if (tuning)
		tuning->event(tuning, TX_ISP_EVENT_CORE_FRAME_DONE, &arg);

	if (csc_switch) {
		if (tuning && tuning->ctrls[TISP_MAIN].day_night == 0)
			system_reg_write(ISP_CSC_UV_RANGE(TISP_MAIN), CSC_UV_COLOUR);
		system_reg_write(ISP_CSC_TRIG(TISP_MAIN), 0xffffffff);
		csc_switch = 0;
	}

	switch (core->isp_daynight_switch[TISP_MAIN]) {
	case DAYNIGHT_SWITCH:
		if (tuning && tuning->ctrls[TISP_MAIN].day_night == 1)
			system_reg_write(ISP_CSC_UV_RANGE(TISP_MAIN), CSC_UV_GREY);
		system_reg_write(ISP_CSC_TRIG(TISP_MAIN), 0xffffffff);
		if (tuning)
			tuning->event(tuning, TX_ISP_EVENT_CORE_DAY_NIGHT, &arg);
		core->isp_daynight_switch[TISP_MAIN] = 0;
		csc_switch = 1;
		break;
	case DAYNIGHT_CHROMA_FULL:
		system_reg_write(ISP_CSC_UV_RANGE(TISP_MAIN), CSC_UV_COLOUR);
		core->isp_daynight_switch[TISP_MAIN] = 0;
		break;
	case DAYNIGHT_CHROMA_GREY:
		system_reg_write(ISP_CSC_UV_RANGE(TISP_MAIN), CSC_UV_GREY);
		core->isp_daynight_switch[TISP_MAIN] = 0;
		break;
	}
}

static void ispcore_vb_start(void)
{
	if (frame_vb_measure == VB_WAIT_START) {
		private_do_gettimeofday(&tv_frame_start);
		frame_vb_measure = VB_WAIT_END;
	}
	if (frame_vb_measure == VB_WAIT_NEXT) {
		private_do_gettimeofday(&tv_frame_start_next);
		frame_vb_measure = VB_DONE;
	}
}

static void ispcore_vb_end(void)
{
	if (frame_vb_measure == VB_WAIT_END) {
		private_do_gettimeofday(&tv_frame_end);
		frame_vb_measure = VB_WAIT_NEXT;
	}
}

static void ispcore_handle_errors(struct tx_isp_subdev *sd, u32 status)
{
	u32 info = tx_isp_sd_readl(sd, ISP_ERR_INFO);

	ISP_WARNING("[ %s:%d ] ispcore: irq-status unusual 0x%08x, 0x%x\n ", __func__, __LINE__,
		    status, info);
	tx_isp_sd_writel(sd, ISP_ERR_CLEAR, status);
	isp_err++;
	if (status & ISP_ERR_OVERFLOW) {
		ISP_WARNING("[ %s:%d ] ispcore: irq-status unusual 0x%08x\n isp overflow !!!",
			    __func__, __LINE__, status);
		isp_overflow++;
	}
	if (status & ISP_ERR_BREAK_FRAME)
		isp_breakfrm++;
}

static irqreturn_t ispcore_interrupt_service_routine(struct tx_isp_subdev *sd, u32 mask, bool *handled)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	u32 status[TISP_IRQ_NUM / ISP_IRQ_NUM];
	irqreturn_t ret = IRQ_HANDLED;
	u32 err, y, uv;
	int i, r;

	status[0] = tx_isp_sd_readl(sd, ISP_IRQ_STATUS);
	tx_isp_sd_writel(sd, ISP_IRQ_CLEAR, status[0]);
	err = tx_isp_sd_readl(sd, ISP_ERR_STATUS);
	if (err)
		ispcore_handle_errors(sd, err);
	status[1] = tx_isp_sd_readl(sd, ISP_IRQ2_STATUS);
	tx_isp_sd_writel(sd, ISP_IRQ2_CLEAR, status[1]);

	if (status[0] & ISP_IRQ_DIRECT_DONE)
		ispcore_give_direct(core, IVDC_VB_FRAME_DONE);
	if (status[0] & ISP_IRQ_FRAME_START) {
		ispcore_vb_start();
		ispcore_give_direct(core, IVDC_VB_FRAME_START);
	}
	status[2] = tx_isp_sd_readl(sd, ISP_IRQ3_STATUS);
	tx_isp_sd_writel(sd, ISP_IRQ3_CLEAR, status[2]);

	if (status[0] & ISP_IRQ_CH_DONE(ISP_FR_VIDEO_CHANNEL)) {
		ispcore_vb_end();
		isp_ch0_frm_done[ISP_FR_VIDEO_CHANNEL]++;
		ispcore_main_buffer(core);
		ispcore_frame_settings(core);
		schedule_work(&main_fd_work);
	}
	if (core->vin[TISP_MAIN].shvflip == 1 && core->vin[TISP_MAIN].mbus_change == 1) {
		mbus_to_bayer_write(core->vin[TISP_MAIN].mbus.code);
		core->vin[TISP_MAIN].mbus_change = 0;
	}
	for (i = ISP_DS1_VIDEO_CHANNEL; i < ISP_MAX_OUTPUT_VIDEOS; i++) {
		if (!(status[0] & ISP_IRQ_CH_DONE(i)))
			continue;
		isp_ch0_frm_done[i]++;
		if (saveflag)
			continue;
		tisp_msca_addr_fifo_read(i, &y, &uv);
		ispcore_give_buffer(&core->chans[i], y, uv);
	}
	if (status[2] & ISP_IRQ3_IR_DONE && !core->raw_rw) {
		tisp_msca_addr_ir_fifo_read(&y);
		isp_ir_frm_done++;
		ispcore_give_buffer(&core->chans[core->ir_channel], y, y);
	}

	/* the statistics; one of them may ask for the thread */
	for (i = 0; i < TISP_IRQ_NUM; i++) {
		if (!(status[i / ISP_IRQ_NUM] & 1u << i % ISP_IRQ_NUM) || !irq_func_cb[i])
			continue;
		if (i < ISP_IRQ_NUM)
			staticIntpCont[i]++;
		r = irq_func_cb[i](TISP_MAIN);
		if (r != IRQ_HANDLED)
			ret = r;
	}
	return ret;
}

/* the output channels, as the frame channels see them */

static int ispcore_frame_channel_get_fmt(void *handle, void *data)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct isp_core_output_channel *chan = pad->priv;
	struct tx_isp_core_device *core;
	struct frame_image_format *fmt = data;

	if (!fmt || !chan)
		return 0;
	core = chan->priv;
	if (core->bypass != 1) {
		memcpy(fmt, &chan->fmt, sizeof(*fmt));
		fmt->pix.sizeimage = 0;
		return 0;
	}
	fmt->pix.width = chan->fmt.pix.width;
	fmt->pix.height = chan->fmt.pix.height;
	fmt->pix.sizeimage = chan->fmt.pix.sizeimage;
	fmt->crop_enable = false;
	fmt->scaler_enable = false;
	return 0;
}

static int ispcore_frame_channel_s_fmt(struct isp_core_output_channel *chan, struct frame_image_format *fmt)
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
		return -EINVAL;
	}
	format = &isp_output_fmt[i];
	if (format->fourcc <= TISP_VO_FMT_YVU_SEMIPLANAR_420)
		height = ALIGN(height, 16);
	fmt->pix.bytesperline = ALIGN(fmt->pix.width, 32) * format->depth >> 3;
	fmt->pix.sizeimage = fmt->pix.bytesperline * height;
	fmt->pix.priv = (unsigned int)format;
	chan->lineoffset = (format->depth >> 3) * fmt->pix.width;
	return 0;
}

/*
 * What tisp_s_hv_flip() is to do for a mirrored picture.  Which part has to
 * mirror it, depends on where channel 0's lines go to.
 */
static u8 ispcore_flip_bits(const struct frame_image_format *fmt)
{
	static const u8 bits[] = {
		[IVDC_DIRECT_OFF] = 0x0c,
		[1] = 0xcc,
		[2] = 0x4c,
		[3] = 0x8c,
	};

	if (!fmt->mirr_enable || (unsigned int)direct_mode >= ARRAY_SIZE(bits))
		return 0;
	return bits[direct_mode];
}

static int ispcore_frame_channel_set_fmt(void *handle, void *data)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(pad) ? NULL : sd_to_core(pad->sd);
	struct frame_image_format *fmt = data;
	struct isp_core_output_channel *chan;
	struct tisp_channel_attr attr;
	struct tx_isp_video_in *vin;
	int vinum, ret;
	u8 flip;

	if (!core || IS_ERR_OR_NULL(pad->priv) || IS_ERR_OR_NULL(fmt))
		return -EINVAL;
	chan = pad->priv;
	vinum = chan->index / ISP_MAX_OUTPUT_VIDEOS;
	flip = ispcore_flip_bits(fmt);
	tisp_s_hv_flip(vinum, &flip);
	/* an unknown format is only reported */
	ispcore_frame_channel_s_fmt(chan, fmt);
	if (vinum >= ISPCORENUM)
		return 0;

	/* each step that is off passes on the size it gets */
	vin = &core->vin[vinum];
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
	attr.crop_x = fmt->crop_enable ? fmt->crop_left : 0;
	attr.crop_y = fmt->crop_enable ? fmt->crop_top : 0;
	attr.crop_width = fmt->crop_enable ? fmt->crop_width : attr.scaler_width;
	attr.crop_height = fmt->crop_enable ? fmt->crop_height : attr.scaler_height;
	ret = tisp_channel_main_attr_set(chan->channel, &attr);
	if (ret) {
		/* oddity: the caller isn't told */
		ISP_ERROR("[ %s:%d ] tiziano set channel attr is error!!!\n", __func__, __LINE__);
		return 0;
	}
	memcpy(&chan->fmt, fmt, sizeof(*fmt));
	return 0;
}

static int ispcore_frame_channel_streamon(void *handle)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct isp_core_output_channel *chan = pad->priv;
	unsigned long flags = 0;
	int i, ret;

	if (pad->state != TX_ISP_PADSTATE_LINKED || !chan)
		return 0;

	private_spin_lock_irqsave(&chan->slock, flags);
	if (chan->state == TX_ISP_MODULE_RUNNING) {
		private_spin_unlock_irqrestore(&chan->slock, flags);
		return 0;
	}
	chan->state = TX_ISP_MODULE_RUNNING;
	pad->state = TX_ISP_PADSTATE_STREAM;
	private_spin_unlock_irqrestore(&chan->slock, flags);

	/* this allocates memory, and was done with the lock held */
	if (chan->index < ISP_MAX_OUTPUT_VIDEOS) {
		ret = tisp_channel_main_start(chan->channel);
		if (ret) {		/* the ISP is off */
			chan->state = TX_ISP_MODULE_INIT;
			pad->state = TX_ISP_PADSTATE_LINKED;
			return ret;
		}
	}
	if (direct_mode && chan->index == ISP_FR_VIDEO_CHANNEL)
		for (i = 0; i < chan->num_bufs; i++)
			tisp_msca_addr_fifo_write(chan->channel, DIRECT_Y_ADDR, DIRECT_UV_ADDR);
	return 0;
}

static int ispcore_frame_channel_streamoff(void *handle)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct isp_core_output_channel *chan = pad->priv;
	unsigned long flags = 0;
	bool running;

	if (pad->state != TX_ISP_PADSTATE_STREAM || !chan)
		return 0;

	private_spin_lock_irqsave(&chan->slock, flags);
	running = chan->state == TX_ISP_MODULE_RUNNING;
	private_spin_unlock_irqrestore(&chan->slock, flags);
	if (!running)
		return 0;

	if (chan->index < ISP_MAX_OUTPUT_VIDEOS)	/* there are no others, was not checked */
		tisp_channel_main_stop(chan->channel);
	chan->state = TX_ISP_MODULE_INIT;
	pad->state = TX_ISP_PADSTATE_LINKED;
	return 0;
}

/* how far a buffer got, for the frame channels' debug node */
enum {
	BUF_QBUF = 4,
	BUF_LOCKED,
	BUF_DIRECT,		/* it stays here */
	BUF_FIFO,
	BUF_QUEUED,
};

static int ispcore_frame_channel_qbuf(void *handle, void *data)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct isp_core_output_channel *chan = pad->priv;
	struct frame_channel_buffer *buf = data;
	struct frame_channel_video_buffer *video;
	unsigned long flags = 0;

	if (pad->link.flag & TX_ISP_PADLINK_LFB)
		return 0;
	if (!buf || !chan) {
		ISP_ERROR("[ %s:%d ] error: buf = %p, chan = %p\n", __func__, __LINE__, buf, chan);
		return 0;
	}

	video = container_of(buf, struct frame_channel_video_buffer, buf);
	video->vb.buf_state = BUF_QBUF;
	private_spin_lock_irqsave(&chan->slock, flags);
	if (chan->fmt.pix.pixelformat > TISP_VO_FMT_YVU_SEMIPLANAR_420) {
		/* the lock was kept here, and the next call hung */
		private_spin_unlock_irqrestore(&chan->slock, flags);
		ISP_ERROR("[error] [ %s:%d ] not support this format\n", __func__, __LINE__);
		return -1;
	}
	video->vb.buf_state = BUF_LOCKED;
	video->vb.qcnt++;
	buf->priv = buf->addr + ((chan->fmt.pix.width + isp_nv12_wbit - 1) & -isp_nv12_wbit) *
				((chan->fmt.pix.height + isp_nv12_hbit - 1) & -isp_nv12_hbit);
	if (direct_mode && chan->index == ISP_FR_VIDEO_CHANNEL) {
		video->vb.buf_state = BUF_DIRECT;
		buf->priv = buf->addr | DIRECT_UV_OFFSET;
	} else {
		video->vb.buf_state = BUF_FIFO;
		tisp_msca_addr_fifo_write(chan->channel, buf->addr, buf->priv);
		video->vb.buf_state = BUF_QUEUED;
	}
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return 0;
}

static int ispcore_frame_channel_reqbufs(void *handle, void *data)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct isp_core_output_channel *chan = pad->priv;
	unsigned long flags = 0;

	if (pad->link.flag & TX_ISP_PADLINK_LFB || !chan)
		return 0;
	private_spin_lock_irqsave(&chan->slock, flags);
	chan->num_bufs = *(unsigned int *)data;
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return 0;
}

static int ispcore_frame_channel_freebufs(void *handle, void *data)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct isp_core_output_channel *chan = pad->priv;
	unsigned long flags = 0;

	if (pad->link.flag & TX_ISP_PADLINK_LFB || !chan)
		return 0;
	private_spin_lock_irqsave(&chan->slock, flags);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 0, 0)
	if (chan->index < ISP_MAX_OUTPUT_VIDEOS)
		tisp_channel_main_fifo_clear(chan->channel);
#endif
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return 0;
}

/* a channel that shows the infrared pixels instead: a byte for each of the sensor's */

static int ispcore_frame_channel_ir_get_fmt(void *handle, void *data)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(pad) ? NULL : sd_to_core(pad->sd);
	struct frame_image_format *fmt = data;
	struct tisp_mbus_framefmt *mbus;

	if (!core || IS_ERR_OR_NULL(pad->priv) || IS_ERR_OR_NULL(fmt))
		return -EINVAL;
	mbus = &core->vin[TISP_MAIN].mbus;
	fmt->pix.width = mbus->width;
	fmt->pix.height = mbus->height;
	fmt->pix.sizeimage = mbus->width * mbus->height;
	fmt->crop_enable = false;
	fmt->scaler_enable = false;
	core->ir_channel = pad->index;
	return 0;
}

static int ispcore_frame_channel_ir_set_fmt(void *handle, void *data)
{
	return 0;
}

static int ispcore_frame_channel_ir_streamon(void *handle)
{
	return 0;
}

static int ispcore_frame_channel_ir_streamoff(void *handle)
{
	return 0;
}

static int ispcore_frame_channel_ir_qbuf(void *handle, void *data)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(pad) ? NULL : sd_to_core(pad->sd);
	struct frame_channel_buffer *buf = data;
	struct frame_channel_video_buffer *video;
	struct isp_core_output_channel *chan;
	unsigned long flags = 0;

	if (!core || IS_ERR_OR_NULL(pad->priv) || IS_ERR_OR_NULL(buf))
		return -EINVAL;
	chan = pad->priv;
	video = container_of(buf, struct frame_channel_video_buffer, buf);
	video->vb.buf_state = BUF_QBUF;
	private_spin_lock_irqsave(&chan->slock, flags);
	video->vb.buf_state = BUF_LOCKED;
	video->vb.qcnt++;
	tisp_msca_addr_ir_fifo_write(buf->addr);
	private_spin_unlock_irqrestore(&chan->slock, flags);
	return 0;
}

static int ispcore_frame_channel_ir_reqbufs(void *handle, void *data)
{
	return 0;
}

static int ispcore_frame_channel_ir_freebufs(void *handle, void *data)
{
	return 0;
}

static int ispcore_pad_event_handle(struct tx_isp_subdev_pad *pad, unsigned int event, void *data)
{
	struct isp_core_output_channel *chan = pad->priv;
	const struct tx_isp_internal_input *input;

	if (pad->type == TX_ISP_PADTYPE_UNDEFINE)
		return 0;
	/* set by ispcore_activate_module(), and only for the first three */
	input = chan->input;
	if (!input)
		return event >= TX_ISP_EVENT_FRAME_CHAN_GET_FMT &&
		       event <= TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER &&
		       event != TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER ? -1 : 0;

	switch (event) {
	case TX_ISP_EVENT_FRAME_CHAN_GET_FMT:
		return input->get_fmt ? input->get_fmt(pad, data) : -1;
	case TX_ISP_EVENT_FRAME_CHAN_SET_FMT:
		return input->set_fmt ? input->set_fmt(pad, data) : -1;
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_ON:
		return input->streamon ? input->streamon(pad) : -1;
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_OFF:
		return input->streamoff ? input->streamoff(pad) : -1;
	case TX_ISP_EVENT_FRAME_CHAN_QUEUE_BUFFER:
		return input->qbuf ? input->qbuf(pad, data) : -1;
	case TX_ISP_EVENT_FRAME_CHAN_REQUEST_BUFFER:
		return input->reqbufs ? input->reqbufs(pad, data) : -1;
	case TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER:
		return input->freebufs ? input->freebufs(pad, data) : -1;
	default:
		return 0;
	}
}

/* channels 0 to 2 come from the scalers until TX_ISP_EVENT_SET_INTERNAL_INPUT */
static void ispcore_default_inputs(struct tx_isp_core_device *core)
{
	int i;

	for (i = 0; i < ISP_MAX_OUTPUT_VIDEOS; i++) {
		core->chans[i].input = &core->inputs[i];
		core->chans[i].attr.ch = i;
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
	info->min_fps = vin->min_fps;
	info->max_fps = vin->max_fps;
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

	if (!core) {
		ISP_ERROR("[ %s:%d ] The parameter is invalid!\n", __func__, __LINE__);
		return -EINVAL;
	}
	if (!vin) {
		memset(&core->vin[TISP_MAIN], 0, sizeof(core->vin[TISP_MAIN]));
		return 0;
	}
	/* the number comes from the application */
	if (vin->info->sensor_id >= ISPCORENUM) {
		ISP_ERROR("[ %s:%d ] The parameter is invalid!\n", __func__, __LINE__);
		return -EINVAL;
	}
	memcpy(&core->vin[vin->info->sensor_id], vin, sizeof(*vin));
	ispcore_fill_sensor_info(vin, &info);
	tiziano_sync_sensor_attr(&info);
	return 0;
}

static int isp_fw_process(void *data)
{
	while (!private_kthread_should_stop())
		tisp_fw_process(TISP_MAIN);
	return 0;
}

static int ispcore_video_s_stream(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);
	int vinum = init->vinum;
	unsigned long flags = 0;
	int ret = 0;
	int i;

	if ((unsigned int)vinum >= ISPCORENUM)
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
		for (i = 0; i < core->num_chans; i++)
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

	if (init->enable) {
		isp_interrupts_enable(sd, vinum);
		tisp_ipc_triger();
	} else {
		isp_interrupts_disable(sd, vinum);
		ispcore_stop_pipeline();
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static int ispcore_stop_thread(struct tx_isp_core_device *core)
{
	int ret;

	if (!core->process_thread)
		return 0;
	ret = private_kthread_stop(core->process_thread);
	if (ret)
		ISP_ERROR("[ %s:%d ] kthread_stop was failed!\n", __func__, __LINE__);
	else
		core->process_thread = NULL;
	return ret;
}

static int ispcore_stop(struct tx_isp_core_device *core, struct tx_isp_initarg *init)
{
	int vinum = init->vinum;
	struct tx_isp_sensor_attribute *attr = core->vin[vinum].attr;
	int ret;

	if (core->state[vinum] == TX_ISP_MODULE_RUNNING)
		ispcore_video_s_stream(&core->sd, init);
	/* the last frame's work was not waited for */
	cancel_work_sync(&main_fs_work);
	cancel_work_sync(&main_fd_work);
	if (core->state[vinum] == TX_ISP_MODULE_INIT) {
		core->state[vinum] = TX_ISP_MODULE_DEINIT;
		core->stop_count++;
		core->active_count--;
	}

	ret = ispcore_stop_thread(core);
	tisp_process_deinit(vinum);
	if (core->state[0] < TX_ISP_MODULE_INIT)
		tisp_disable_tuning();
	if (attr) {		/* the sensor may be gone */
		attr->again = 0;
		attr->integration_time = 0;
	}
	core->wdr_en[vinum] = 0;
	tisp_deinit(vinum);
	core->wdr_mode = 0;
	core->raw_rw = false;
	memset(&core->bin_path[vinum], 0, sizeof(core->bin_path[vinum]));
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
	outl(0, MEM_PORT_CTL);
	outl(0x8840400f, MEM_PRIORITY);
}

static int ispcore_start_thread(struct tx_isp_core_device *core)
{
	if (!IS_ERR_OR_NULL(core->process_thread))
		return 0;
	core->process_thread = private_kthread_run(isp_fw_process, NULL, "isp_fw_process");
	if (IS_ERR_OR_NULL(core->process_thread)) {
		core->process_thread = NULL;	/* an error was kept, and then stopped as a thread */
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

	if (!core || (unsigned int)vinum >= ISPCORENUM)
		return -EINVAL;
	if (core->state[vinum] == TX_ISP_MODULE_SLAKE)
		return 0;
	if (!init->enable)
		return ispcore_stop(core, init);

	if (private_reset_tx_isp_module(0)) {
		ISP_ERROR("[ %s:%d ] Failed to reset %s\n", __func__, __LINE__, sd->module.name);
		return -EINVAL;
	}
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
	if (vin->info->sensor_id >= ISPCORENUM) {	/* the application's */
		ISP_ERROR("[ %s:%d ] Can not support this sensor id:%d\n", __func__, __LINE__,
			  vin->info->sensor_id);
		return -EINVAL;
	}
	ispcore_set_input(core, vinum);

	bayer = isp_mbus_to_bayer(vin->mbus.code);
	if (bayer < 0)
		ISP_ERROR("[ %s:%d ] ISP mbus code set error!!!\n", __func__, __LINE__);
	ispcore_fill_sensor_info(vin, &info);
	info.bayer = bayer;
	info.wdr_en = core->wdr_en[vinum] ? 1 : core->wdr_mode ? 2 : 0;
	info.day_night = core->isp_daynight_switch[vinum] == DAYNIGHT_BOOT_NIGHT;
	info.ivdc_mode = direct_mode;

	ret = tisp_init(info.dev, &info, core->bin_path[vinum].path);
	if (ret) {
		memset(&core->bin_path[vinum], 0, sizeof(core->bin_path[vinum]));
		ISP_ERROR("TIZIANO ISP INIT Failed!!!!\n");
		return -1;
	}
	ISP_INFO("[ %s:%d ] tisp init\n", __func__, __LINE__);
	tisp_process_init();
	tisp_stream_on(&info);
	ret = ispcore_start_thread(core);
	if (ret) {
		tisp_deinit(vinum);	/* it stayed, and the next start lost the memory */
		return ret;
	}
	core->active_count++;
	core->state[vinum] = TX_ISP_MODULE_INIT;
	return 0;
}

int ispcore_s_wdr_en(struct tx_isp_subdev *sd, struct tx_isp_initarg *arg)
{
	struct tx_isp_core_device *core = sd_to_core(sd);
	int vinum = arg->vinum;

	if (!core || (unsigned int)vinum >= ISPCORENUM)
		return -EINVAL;
	return tisp_s_wdr_en(vinum, arg->enable, isp_mbus_to_bayer(core->vin[vinum].mbus.code));
}

/* a channel's size: the format that it makes of a buffer */
static int ispcore_sync_frame_format(struct tx_isp_core_device *core, void *arg)
{
	struct {
		int *channel;
		struct frame_image_format *fmt;
	} *sync = arg;
	struct isp_core_output_channel *chan;

	if ((unsigned int)*sync->channel >= core->num_chans)	/* was not checked */
		return -EINVAL;
	chan = &core->chans[*sync->channel];
	sync->fmt->pix.width = chan->fmt.pix.width;
	sync->fmt->pix.height = chan->fmt.pix.height;
	ispcore_frame_channel_s_fmt(chan, sync->fmt);
	chan->fmt.pix.sizeimage = sync->fmt->pix.sizeimage;
	memcpy(sync->fmt, &chan->fmt, sizeof(*sync->fmt));
	return 0;
}

/* where the channels' pictures come from, if it is not their scaler */
static int ispcore_set_inputs(struct tx_isp_core_device *core, const struct tx_isp_internal_input_attr *attr)
{
	int i;

	for (i = 0; i < ISP_MAX_OUTPUT_VIDEOS; i++) {
		if (attr[i].ch < TX_ISP_INTERNAL_CHANNEL_ISP_IR)
			continue;
		if (attr[i].ch >= ARRAY_SIZE(core->inputs))	/* was not checked */
			return -EINVAL;
		core->chans[i].input = &core->inputs[attr[i].ch];
	}
	return 0;
}

/* information that a module has for the others: "type" and a pointer to it */
static int ispcore_sync_core_info(void *arg)
{
	struct {
		unsigned int type;
		void **data;
	} *info = arg;

	if (info->type != TX_ISP_SYNC_CORE_INFO_DM)
		return 0;
	return tisp_sync_ivdc_state(TISP_MAIN, (int)*info->data);
}

static int ispcore_core_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	struct tx_isp_core_device *core = sd_to_core(sd);
	int ret = 0;
	int i;

	if (!core)
		return -ENODEV;

	/* the core first, then its submodules */
	switch (cmd) {
	case TX_ISP_EVENT_SUBDEV_INIT:
		ret = tx_isp_subdev_call(sd, core, init, arg);
		break;
	case TX_ISP_EVENT_SYNC_SENSOR_ATTR:
		ret = tx_isp_subdev_call(sd, sensor, sync_sensor_attr, arg);
		break;
	case TX_ISP_EVENT_SYNC_FRAME_FORMAT:
		ret = ispcore_sync_frame_format(core, arg);
		break;
	case TX_ISP_EVENT_SET_INTERNAL_INPUT:
		ret = ispcore_set_inputs(core, arg);
		break;
	case TX_ISP_EVENT_SYNC_CORE_INFO:
		ret = ispcore_sync_core_info(arg);
		break;
	case TX_ISP_EVENT_S_WDR_MODE:
		ret = ispcore_s_wdr_en(sd, arg);
		break;
	}
	if (ret && ret != -ENOIOCTLCMD) {
		ISP_ERROR("[ %s:%d ] Failed to ioctl!\n", __func__, __LINE__);
		return ret;
	}

	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		struct tx_isp_subdev *sub;

		if (!sd->module.submods[i])
			continue;
		sub = module_to_subdev(sd->module.submods[i]);
		switch (cmd) {
		case TX_ISP_EVENT_SUBDEV_INIT:
			ret = tx_isp_subdev_call(sub, core, init, arg);
			break;
		case TX_ISP_EVENT_SYNC_SENSOR_ATTR:
			ret = tx_isp_subdev_call(sub, sensor, sync_sensor_attr, arg);
			break;
		case TX_ISP_EVENT_ADD_INTERNAL_INPUT:
			ret = tx_isp_subdev_call(sub, core, ioctl, cmd, core->inputs);
			break;
		default:
			ret = tx_isp_subdev_call(sub, core, ioctl, cmd, arg);
			break;
		}
		if (ret && ret != -ENOIOCTLCMD)
			return ret;
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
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

/* let a clock come from the PLL that the module's parameter names */
static void ispcore_set_clk_parent(struct device *dev, const char *parent, const char *name)
{
	struct clk *mux;
	int i;

	for (i = 0; i < ARRAY_SIZE(sclk_name); i++)
		if (!strcmp(parent, sclk_name[i]))
			break;
	mux = private_devm_clk_get(dev, name);
	if (IS_ERR(mux)) {
		ISP_WARNING("get %s failed!\n", name);
		return;
	}
	if (i == ARRAY_SIZE(sclk_name)) {
		ISP_WARNING("The %s was not found!\n", parent);
		return;
	}
	if (clk_set_parent(mux, clk_get(NULL, sclk_name[i])))
		ISP_WARNING("Failed to modify the parent clock.\n");
}

/* where the PLL of a clock is chosen: a clock of its own since 4.x */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 0, 0)
#define ISP_CLK_MUX		"mux_isp"
#else
#define ISP_CLK_MUX		"cgu_isp"
#endif

/* the clocks with a rate of their own: the core's, the scalers' and the bus's */
#define ISP_CLK_FIRST		2

static void ispcore_clks_ops(struct tx_isp_subdev *sd, int on)
{
	const int rate[] = { get_isp_clk(), get_isp_clks(), get_isp_clka() };
	int i;

	if (!on) {
		for (i = sd->clk_num - 1; i >= 0; i--)
			private_clk_disable_unprepare(sd->clks[i]);
		return;
	}

	ispcore_set_clk_parent(sd->module.dev, get_clk_name(), ISP_CLK_MUX "m");
	ispcore_set_clk_parent(sd->module.dev, get_clks_name(), ISP_CLK_MUX "s");
	ispcore_set_clk_parent(sd->module.dev, get_clka_name(), ISP_CLK_MUX "a");
	for (i = 0; i < ARRAY_SIZE(rate); i++) {
		struct clk *clk = sd->clks[ISP_CLK_FIRST + i];

		if (private_clk_get_rate(clk) != rate[i])
			private_clk_set_rate(clk, rate[i]);
	}
	for (i = 0; i < sd->clk_num; i++)
		private_clk_prepare_enable(sd->clks[i]);
}

static int ispcore_activate_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core;
	int i;

	if (IS_ERR_OR_NULL(sd))
		return -EINVAL;
	core = sd_to_core(sd);
	if (!core)
		return -EINVAL;
	if (core->state[0] != TX_ISP_MODULE_SLAKE)
		return 0;

	ispcore_clks_ops(sd, 1);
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
	ispcore_default_inputs(core);
	core->state[0] = TX_ISP_MODULE_ACTIVATE;
	tisp_activate_all();
	return 0;
}

static int ispcore_slake_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_initarg init = { .enable = 0, .vinum = 0 };
	struct tx_isp_core_device *core;
	int i;

	if (IS_ERR_OR_NULL(sd))
		return -EINVAL;
	core = sd_to_core(sd);
	if (!core)
		return -EINVAL;

	if (core->state[0] != TX_ISP_MODULE_SLAKE) {
		ISP_INFO("[ %s:%d ] vi num is %d, vi enable is %d\n", __func__, __LINE__,
			 init.vinum, init.enable);
		if (core->state[0] > TX_ISP_MODULE_DEINIT)
			ispcore_core_ops_init(sd, &init);
		for (i = 0; i < core->num_chans; i++)
			core->chans[i].state = TX_ISP_MODULE_SLAKE;
		core->tuning->event(core->tuning, TX_ISP_EVENT_SLAVE_MODULE, NULL);
		core->state[0] = TX_ISP_MODULE_SLAKE;
	}
	ispcore_stop_thread(core);
	tisp_disable_tuning();
	tisp_slake_all();
	ispcore_for_submods(core, slake_module, "slake");
	ispcore_default_inputs(core);
	ispcore_clks_ops(sd, 0);
	return 0;
}

#ifdef CONFIG_PM
static int ispcore_suspend_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(sd) ? NULL : sd_to_core(sd);

	if (!core)
		return -EINVAL;
	if (core->state[0] <= TX_ISP_MODULE_SLAKE)
		return 0;

	ISP_INFO("[%s %d] Enter the suspend ... \n", __func__, __LINE__);
	ispcore_for_submods(core, suspend_module, "suspend");
	msca_pm_work_en = system_reg_read(MSCA_CH_EN);
	isp_interrupts_disable(sd, TISP_MAIN);
	ispcore_stop_pipeline();
	tisp_suspend_all(TISP_MAIN);
	return 0;
}

static int ispcore_resume_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_core_device *core = IS_ERR_OR_NULL(sd) ? NULL : sd_to_core(sd);

	if (!core)
		return -EINVAL;
	if (core->state[0] <= TX_ISP_MODULE_SLAKE)
		return 0;

	ISP_INFO("[%s %d] Enter the resume ... \n", __func__, __LINE__);
	ispcore_clks_ops(sd, 1);
	tisp_resume_all(TISP_MAIN);
	isp_interrupts_enable(sd, TISP_MAIN);
	tisp_ipc_triger();
	ISP_INFO("[%s %d] Enter the resume ... \n", __func__, __LINE__);
	ispcore_for_submods(core, resume_module, "resume");
	*(volatile u32 *)VIC_RESTART = VIC_RESTART_VALUE;
	system_reg_write(MSCA_CH_EN, msca_pm_work_en);
	return 0;
}
#endif

struct tx_isp_subdev_internal_ops ispcore_internal_ops = {
	.activate_module = ispcore_activate_module,
	.slake_module = ispcore_slake_module,
#ifdef CONFIG_PM
	.suspend_module = ispcore_suspend_module,
	.resume_module = ispcore_resume_module,
#endif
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

static void isp_antiflicker_show(struct seq_file *m)
{
	struct tisp_antiflick_attr attr = { .mode = 0 };
	u16 node_num = 0;
	u16 *nodes;
	int i;

	tisp_g_antiflick(TISP_MAIN, &attr);
	private_seq_printf(m, "Antiflicker : %s freq: %d\n",
			   attr.mode == 0 ? "disable" : attr.mode == 2 ? "auto" : "normal",
			   attr.mode == 0 ? 0 : attr.hz);

	nodes = private_kmalloc(ANTIFLICKER_NODES * sizeof(*nodes), GFP_KERNEL);
	if (!nodes)
		return;
	memset(nodes, 0, ANTIFLICKER_NODES * sizeof(*nodes));
	if (!tisp_get_antiflicker_step(TISP_MAIN, nodes, &node_num)) {
		private_seq_printf(m, "Antiflicker nodes: %d: step : ", node_num + 1);
		for (i = 0; i <= node_num && i < ANTIFLICKER_NODES; i++)
			private_seq_printf(m, "%d. ", nodes[i]);
		private_seq_printf(m, "\n");
	}
	private_kfree(nodes);
}

static void isp_dev_info_show(struct seq_file *m, struct tx_isp_core_device *core)
{
	struct tx_isp_video_in *vin = &core->vin[TISP_MAIN];
	struct tisp_tuning_attr *tattr = tisp_get_tuning();
	struct tisp_bin_info *bin = &tattr->bin[TISP_MAIN];
	struct tisp_wb_global_statis statis;
	struct tisp_ae_exprinfo expr;
	struct tisp_wb_attr wb;
	int day_night;

	if (!vin->attr || !vin->info)
		return;

	private_seq_printf(m, "Software Version : %s\n", TX_ISP_VERSION);
	private_seq_printf(m, "SENSOR NAME : %s\n", vin->attr->name);
	private_seq_printf(m, "SENSOR OUTPUT WIDTH : %d\n", vin->mbus.width);
	private_seq_printf(m, "SENSOR OUTPUT HEIGHT : %d\n", vin->mbus.height);
	private_seq_printf(m, "ISP OUTPUT FPS : %d / %d\n", vin->fps >> 16, vin->fps & 0xffff);
	private_seq_printf(m, "SENSOR OUTPUT  : %s\n", isp_mbus_name(vin->mbus.code));
	private_seq_printf(m, "SENSOR DFBOOT  : %d\n", vin->info->default_boot);
	day_night = tisp_day_or_night_g_ctrl(TISP_MAIN);
	private_seq_printf(m, "ISP Runing Mode : %s\n",
			   day_night == 0 ? "day" : day_night == 1 ? "night" : "custom");
	private_seq_printf(m, "Saturation : %d\n", tattr->saturation[TISP_MAIN]);
	private_seq_printf(m, "Sharpness : %d\n", tattr->sharpness[TISP_MAIN]);
	private_seq_printf(m, "Contrast : %d\n", tattr->contrast[TISP_MAIN]);
	private_seq_printf(m, "Brightness : %d\n", tattr->brightness[TISP_MAIN]);
	private_seq_printf(m, "Hue : %d\n", tattr->hue[TISP_MAIN]);
	private_seq_printf(m, "expo fs : %d\n", vin->attr->expo_fs);
	private_seq_printf(m, "Wdr En : %d\n", core->wdr_en[TISP_MAIN]);
	private_seq_printf(m, "Bypass : %d\n", core->bypass);
	private_seq_printf(m, "FlipMode: %d\n", core->tuning->ctrls[TISP_MAIN].hvflip);
	isp_antiflicker_show(m);

	tisp_g_awb_attr(TISP_MAIN, &wb);
	tisp_g_awb_global_statis_attr(TISP_MAIN, &statis);
	private_seq_printf(m, "*********** Bin Attr ***********\n");
	private_seq_printf(m, "Version : V%s\n", bin->version);
	if (bin->user_version[0])
		private_seq_printf(m, "Custom Version : %s\n", bin->user_version);
	private_seq_printf(m, "DefaultPath : %s\n", core->bin_path[TISP_MAIN].path);
	private_seq_printf(m, "RunningPath : %s\n", bin->path);

	private_seq_printf(m, "********* Ae Expr Info *********\n");
	tisp_g_ae_exprinfo_attr(TISP_MAIN, &expr);
	private_seq_printf(m, "AeIntegrationTimeUnit : %d\n", expr.unit);
	isp_expr_show(m, "Ae", &expr.expr);
	isp_expr_show(m, "AeShort", &expr.expr_short);
	private_seq_printf(m, "AWBGlobal R/G: %d\n", statis.global.rgain);
	private_seq_printf(m, "AWBGlobal B/G: %d\n", statis.global.bgain);
	private_seq_printf(m, "AWBWeighted R/G: %d\n", statis.weighted.rgain);
	private_seq_printf(m, "AWBWeighted B/G: %d\n", statis.weighted.bgain);
	private_seq_printf(m, "AWBWeightedRgain: %d\n", isp_awb_gain(statis.weighted.rgain));
	private_seq_printf(m, "AWBWeightedBgain: %d\n", isp_awb_gain(statis.weighted.bgain));
	private_seq_printf(m, "AWBStartRgain: %d\n", wb.start.rgain);
	private_seq_printf(m, "AWBStartBgain: %d\n", wb.start.bgain);
	private_seq_printf(m, "AWBColorTemperature: %d\n", wb.ct);
	private_seq_printf(m, "TotalGainDb : %d\n", expr.tgain_db);
	private_seq_printf(m, "TotalGainDbShort : %d\n", expr.tgain_db_short);
	private_seq_printf(m, "ExposureValue : %d\n", (u32)expr.ev);
	private_seq_printf(m, "EVLog2 : %d\n", expr.ev_log2);
}

static int isp_info_show(struct seq_file *m, struct tx_isp_core_device *core)
{
	const struct tisp_raw_info *raw = &tisp_raw_info;
	const unsigned int *cnt = staticIntpCont;

	private_seq_printf(m, "****************** ISP( %d ) INFO **********************\n", TISP_MAIN);
	/* the sensor's memory is there until the stop */
	tx_isp_stream_lock();
	if (core->state[TISP_MAIN] < TX_ISP_MODULE_RUNNING)
		private_seq_printf(m, "This ISP( %d ) Don't Wrok\n", TISP_MAIN);
	else
		isp_dev_info_show(m, core);
	tx_isp_stream_unlock();
	private_seq_printf(m, "debug : %d,%d,%d ,%d,%d,%d,%d,%d,%d,%d\n", isp_ch0_frm_done[0],
			   isp_ch0_frm_done[1], isp_ch0_frm_done[2], isp_ir_frm_done, isp_err, 0, 0,
			   isp_err3, isp_overflow, isp_breakfrm);
	private_seq_printf(m, "raw debug : %d, %d,%d, %d,%d,%d,%d, 0x%08x\n", raw->reserved[0],
			   raw->reserved[1], raw->reserved[2], raw->read_frames, raw->written_frames,
			   raw->set_calls, raw->get_calls, raw->read_addr);
	private_seq_printf(m, "event debug : %d,%d, memopt is %d\n", event_busy[TISP_MAIN],
			   event_empty[TISP_MAIN], get_isp_memopt());
	private_seq_printf(m, "static debug :AWB: %d, AE_S: %d, AE_H: %d, AF: %d, GSM: %d\n",
			   cnt[ISP_STATIS_AWB], cnt[ISP_STATIS_AE_ZONE], cnt[ISP_STATIS_AE_HIST],
			   cnt[ISP_STATIS_AF], cnt[ISP_STATIS_GSM]);
	private_seq_printf(m, "static debug :LCE: %d, ADR: %d, DEFOG: %d, WDR: %d, RMO: %d\n",
			   cnt[ISP_STATIS_LCE], cnt[ISP_STATIS_ADR], cnt[ISP_STATIS_DEFOG],
			   cnt[ISP_STATIS_WDR], cnt[ISP_STATIS_TMO]);
	return 0;
}

static long to_usecs(const struct timeval *tv)
{
	return tv->tv_sec * 1000000 + tv->tv_usec;
}

/* the time from frame to frame, and the part of it between them */
static int isp_vb_show(struct seq_file *m, struct tx_isp_core_device *core)
{
	long start = to_usecs(&tv_frame_start);
	long end = to_usecs(&tv_frame_end);
	long next = to_usecs(&tv_frame_start_next);

	if (frame_vb_measure == VB_DONE) {
		vb_time = next - end;
		private_seq_printf(m, "ISP[0]==>>frame_interival:%ld, valid:%ld, vb:%ld\n",
				   next - start, end - start, vb_time);
	} else if (core->state[TISP_MAIN] < TX_ISP_MODULE_RUNNING) {
		private_seq_printf(m, "This ISP[0] Don't Wrok\n");
	} else {
		private_seq_printf(m, "ISP[0]==>>vb measure error\n");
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
	irq_count = 0;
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

	if (!strncmp(isp_save_cmd_buf, "savenv12", 8)) {
		if (!core)
			return -EINVAL;
		/* without a number the terminator may be the last byte */
		savenum = len > 9 ? simple_strtoull(isp_save_cmd_buf + 9, NULL, 0) : 0;
		ISP_INFO("[ %s:%d ] The number of the frames that need to be is %d\n",
			 __func__, __LINE__, savenum);
		ret = isp_save_frames(core);
		return ret ? ret : count;
	}
	if (!strncmp(isp_save_cmd_buf, "get_vb", 6)) {
		isp_core_debug_type = 1;
		frame_vb_measure = VB_WAIT_START;
		private_msleep(200);
		return count;
	}
	ISP_WARNING("The cmd is not support!\n");
	return count;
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
		chan->pad = pad;
		if (pad->type == TX_ISP_PADTYPE_UNDEFINE) {
			chan->state = TX_ISP_MODULE_UNDEFINE;
			continue;
		}
		switch (i) {
		case ISP_CHANNEL(0, ISP_FR_VIDEO_CHANNEL):
		case ISP_CHANNEL(1, ISP_FR_VIDEO_CHANNEL):
			chan->max_width = 2624;
			chan->max_height = 2048;
			chan->has_crop = true;
			break;
		case ISP_CHANNEL(0, ISP_DS1_VIDEO_CHANNEL):
		case ISP_CHANNEL(1, ISP_DS1_VIDEO_CHANNEL):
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

static const struct tx_isp_internal_input ispcore_msca_input = {
	.get_fmt = ispcore_frame_channel_get_fmt,
	.set_fmt = ispcore_frame_channel_set_fmt,
	.streamon = ispcore_frame_channel_streamon,
	.streamoff = ispcore_frame_channel_streamoff,
	.qbuf = ispcore_frame_channel_qbuf,
	.reqbufs = ispcore_frame_channel_reqbufs,
	.freebufs = ispcore_frame_channel_freebufs,
};

static const struct tx_isp_internal_input ispcore_ir_input = {
	.get_fmt = ispcore_frame_channel_ir_get_fmt,
	.set_fmt = ispcore_frame_channel_ir_set_fmt,
	.streamon = ispcore_frame_channel_ir_streamon,
	.streamoff = ispcore_frame_channel_ir_streamoff,
	.qbuf = ispcore_frame_channel_ir_qbuf,
	.reqbufs = ispcore_frame_channel_ir_reqbufs,
	.freebufs = ispcore_frame_channel_ir_freebufs,
};

static int tx_isp_core_probe(struct platform_device *pdev)
{
	struct tx_isp_core_device *core;
	int i;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 0, 0)
	BUILD_BUG_ON(sizeof(*core) != 0x368);
#else
	BUILD_BUG_ON(sizeof(*core) != 0x36c);
#endif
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

	for (i = 0; i < ISP_MAX_OUTPUT_VIDEOS; i++)
		core->inputs[i] = ispcore_msca_input;
	core->inputs[TX_ISP_INTERNAL_CHANNEL_ISP_IR] = ispcore_ir_input;
	core->state[0] = TX_ISP_MODULE_SLAKE;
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
	cancel_work_sync(&main_fs_work);
	cancel_work_sync(&main_fd_work);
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
	.remove = __exit_p(tx_isp_core_remove),
	.driver = {
		.name = TX_ISP_CORE_NAME,
		.owner = THIS_MODULE,
	},
};
