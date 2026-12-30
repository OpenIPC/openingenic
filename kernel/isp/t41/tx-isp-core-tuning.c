/*
 * The tuning interface of the T41 ISP core: the controls that applications
 * set and get through the core's device node.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/string.h>
#include <linux/wait.h>

#include "include/tx-isp-common.h"
#include <txx-funcs.h>
#include "include/tx-isp-device.h"
#include "tiziano-core.h"
#include "tiziano-api.h"
#include "tx-isp-core.h"
#include "tx-isp-core-tuning.h"

/*
 * The controls.  The name says what is set or got; the control's value is a
 * pointer to it, but for the frame rate and, to get it, day or night.  The
 * application library has the structures too.
 */
enum isp_core_control {
	ISP_CTRL_STATIS_CONFIG		= 0x08000000,
	ISP_CTRL_AWB			= 0x08000010,
	ISP_CTRL_AWB_STATIS		= 0x08000011,	/* the zones; only get */
	ISP_CTRL_AWB_WEIGHT		= 0x08000012,	/* by zone */
	ISP_CTRL_AWB_GLOBAL_STATIS	= 0x08000013,	/* only get */
	ISP_CTRL_AE_WEIGHT		= 0x08000021,
	ISP_CTRL_AE_STATIS		= 0x08000022,	/* the zones and histograms; only get */
	ISP_CTRL_AE_EXPOSURE		= 0x08000023,
	ISP_CTRL_AE_SCENCE		= 0x08000024,
	ISP_CTRL_GAMMA			= 0x08000025,
	ISP_CTRL_ANTIFLICKER		= 0x08000026,
	ISP_CTRL_AE_EXPLIST		= 0x08000027,	/* the user's exposure list */
	ISP_CTRL_AF_STATIS		= 0x08000031,	/* the zones; only get */
	ISP_CTRL_AF_WEIGHT		= 0x08000032,	/* by zone */
	ISP_CTRL_SENSOR			= 0x08000033,	/* struct tuning_sensor; only get */
	ISP_CTRL_AF_METRIC		= 0x08000034,	/* only get */
	ISP_CTRL_AE_FACE		= 0x08000035,
	ISP_CTRL_FPS			= 0x08000070,	/* numerator << 16 | denominator */
	ISP_CTRL_DAY_NIGHT		= 0x08000071,	/* u32 */
	ISP_CTRL_MODULE_CONTROL		= 0x08000072,	/* u32: the modules that are bypassed */
	ISP_CTRL_HVFLIP			= 0x08000073,	/* struct tuning_hvflip */
	ISP_CTRL_MASK_BLOCK		= 0x08000074,
	ISP_CTRL_AUTOZOOM		= 0x08000077,
	ISP_CTRL_CCM			= 0x08000080,
	ISP_CTRL_HUE			= 0x08000081,	/* u8, as the next four; only set */
	ISP_CTRL_WAIT_FRAME		= 0x08000091,	/* struct tuning_wait_frame; only get */
	ISP_CTRL_BRIGHTNESS		= 0x08000092,
	ISP_CTRL_SHARPNESS		= 0x08000093,
	ISP_CTRL_SATURATION		= 0x08000094,
	ISP_CTRL_CONTRAST		= 0x08000095,
	ISP_CTRL_CSC			= 0x08000096,
	ISP_CTRL_CSCCR_MODE		= 0x08000097,
	ISP_CTRL_COEFFT_WB		= 0x08000098,
	ISP_CTRL_DRAW_BLOCK		= 0x080000a0,
	ISP_CTRL_OSD			= 0x080000a1,
	ISP_CTRL_OSD_BLOCK		= 0x080000a2,
	ISP_CTRL_MODULE_RATIO		= 0x080000a4,
	ISP_CTRL_SWITCH_BIN		= 0x080000a5,	/* struct tisp_bin_switch; only set */
	ISP_CTRL_RAW_RW			= 0x080000a7,	/* struct tuning_raw_rw; only set */
	ISP_CTRL_RAW_HANDLER		= 0x080000a8,	/* u32 */
	ISP_CTRL_RAW_ROW		= 0x080000a9,	/* struct tuning_raw_row; only set */
};

struct tuning_sensor {
	u32 total_width;
	u32 total_height;
	u32 fps;
	u32 width;
	u32 height;
};

struct tuning_wait_frame {
	u32 timeout;		/* jiffies */
	u64 count;
	u32 reserved[2];
};

/* bit 0: mirror, bit 1: flip */
struct tuning_hvflip {
	u32 sensor;
	u32 channel[TUNING_CHANNEL_NUM];
};

struct tuning_raw_rw {
	u32 enable;
	u32 reserved[6];
};

struct tuning_raw_row {
	u32 enable;
	u32 reserved0[5];
	u32 wait;		/* for the end of a frame */
	u32 reserved1[2];
};

/* for isp_frame_done_wait(): of the first sensor, and of a second one */
DECLARE_WAIT_QUEUE_HEAD(frame_done_wq);
DECLARE_WAIT_QUEUE_HEAD(frame_done_wq_sec);
volatile int frame_done_cond;
volatile int frame_done_cond_sec;
u64 frame_done_cnt[2];

static struct tx_isp_core_device *tuning_to_core(struct isp_core_tuning_driver *tuning)
{
	return tx_isp_get_subdevdata(tuning->parent);
}

static struct isp_core_tuning_driver *file_to_tuning(struct file *file)
{
	struct miscdevice *mdev = file->private_data;
	struct tx_isp_subdev *sd = module_to_subdev(miscdev_to_module(mdev));
	struct tx_isp_core_device *core = tx_isp_get_subdevdata(sd);

	return core->tuning;
}

/* The size of what a control's value points to, 0 if it is not a pointer. */
static unsigned int tuning_arg_size(u32 id, bool get)
{
	static const struct {
		u32 id;
		u16 set;
		u16 get;
	} arg[] = {
		{ ISP_CTRL_STATIS_CONFIG,	0x48, 0x48 },
		{ ISP_CTRL_AWB,			0x4c, 0x4c },
		{ ISP_CTRL_AWB_STATIS,		0, 0xa8c },
		{ ISP_CTRL_AWB_WEIGHT,		225, 225 },
		{ ISP_CTRL_AWB_GLOBAL_STATIS,	0, 0x10 },
		{ ISP_CTRL_AE_WEIGHT,		0x1cc, 0x1cc },
		{ ISP_CTRL_AE_STATIS,		0, 0x78e },
		{ ISP_CTRL_AE_EXPOSURE,		0xe8, 0xe8 },
		{ ISP_CTRL_AE_SCENCE,		0x34, 0x34 },
		{ ISP_CTRL_GAMMA,		0x108, 0x108 },
		{ ISP_CTRL_ANTIFLICKER,		8, 8 },
		{ ISP_CTRL_AE_EXPLIST,		0x144, 0x144 },
		{ ISP_CTRL_AF_STATIS,		0, 0x1518 },
		{ ISP_CTRL_AF_WEIGHT,		225, 225 },
		{ ISP_CTRL_SENSOR,		0, sizeof(struct tuning_sensor) },
		{ ISP_CTRL_AF_METRIC,		0, 0xc },
		{ ISP_CTRL_AE_FACE,		0x18, 0x18 },
		{ ISP_CTRL_DAY_NIGHT,		4, 0 },
		{ ISP_CTRL_MODULE_CONTROL,	4, 4 },
		{ ISP_CTRL_HVFLIP,		sizeof(struct tuning_hvflip), sizeof(struct tuning_hvflip) },
		{ ISP_CTRL_MASK_BLOCK,		0x18, 0x18 },
		{ ISP_CTRL_AUTOZOOM,		0x3c, 0x3c },
		{ ISP_CTRL_CCM,			0x28, 0x28 },
		{ ISP_CTRL_HUE,			1, 0 },
		{ ISP_CTRL_WAIT_FRAME,		0, sizeof(struct tuning_wait_frame) },
		{ ISP_CTRL_BRIGHTNESS,		1, 0 },
		{ ISP_CTRL_SHARPNESS,		1, 0 },
		{ ISP_CTRL_SATURATION,		1, 0 },
		{ ISP_CTRL_CONTRAST,		1, 0 },
		{ ISP_CTRL_CSC,			0x5c, 0x5c },
		{ ISP_CTRL_CSCCR_MODE,		0xc, 0xc },
		{ ISP_CTRL_COEFFT_WB,		6, 6 },
		{ ISP_CTRL_DRAW_BLOCK,		0x20, 0x20 },
		{ ISP_CTRL_OSD,			0xc, 0xc },
		{ ISP_CTRL_OSD_BLOCK,		0x14, 0x14 },
		{ ISP_CTRL_MODULE_RATIO,	0x80, 0x80 },
		{ ISP_CTRL_SWITCH_BIN,		sizeof(struct tisp_bin_switch), 0 },
		{ ISP_CTRL_RAW_RW,		sizeof(struct tuning_raw_rw), 0 },
		{ ISP_CTRL_RAW_HANDLER,		4, 4 },
		{ ISP_CTRL_RAW_ROW,		sizeof(struct tuning_raw_row), 0 },
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(arg); i++)
		if (arg[i].id == id)
			return get ? arg[i].get : arg[i].set;
	return 0;
}

/* --------------------------------- set ---------------------------------- */

static int isp_fps_set(int vinum, struct isp_core_tuning_driver *tuning, unsigned int fps)
{
	struct tx_isp_sensor_value value = { .vinum = vinum, .value = fps };
	int ret;

	if (fps == tuning_to_core(tuning)->vin[vinum].fps)
		return 0;
	tx_isp_stream_lock();
	ret = tx_isp_call_subdev_notify(tuning->parent, TX_ISP_EVENT_SENSOR_FPS, &value);
	tx_isp_stream_unlock();
	if (ret) {
		ISP_WARNING("Failed to set sensor fps=%u, ret=%d\n", fps, ret);
		return ret;
	}
	tisp_set_fps(vinum, fps);
	tuning->ctrls[vinum].fps = fps;
	return 0;
}

/* bits of what tisp_g_hv_flip() and tisp_s_hv_flip() take; both bits of a pair are the same */
#define CH_FLIP_CHANNEL		0x03
#define CH_FLIP_MIRROR		0x0c
#define CH_FLIP_FLIP		0x30

/* The core driver has the sensor flip after a frame. */
static int isp_hvflip_set(int vinum, struct isp_core_tuning_driver *tuning, struct tuning_hvflip *mode)
{
	struct tx_isp_core_device *core = tuning_to_core(tuning);
	struct tx_isp_video_in *vin = &core->vin[vinum];
	struct tx_isp_i2c_msg *msg = &core->i2c_msgs[vinum][TX_ISP_I2C_SET_VFLIP];
	u32 flip = 0;
	int i;

	if ((mode->channel[0] | mode->channel[1] | mode->channel[2]) & mode->sensor) {
		ISP_WARNING("ISP and Sensor are prohibited from using mirr or flip together!!!\n");
		return -1;
	}

	for (i = 0; i < TUNING_CHANNEL_NUM; i++) {
		flip = (flip & ~CH_FLIP_CHANNEL) | i;
		tisp_g_hv_flip(vinum, (void *)&flip);
		flip &= ~(CH_FLIP_MIRROR | CH_FLIP_FLIP);
		if (mode->channel[i] & 1)
			flip |= CH_FLIP_MIRROR;
		if (mode->channel[i] & 2)
			flip |= CH_FLIP_FLIP;
		tisp_s_hv_flip(vinum, (void *)&flip);
	}

	if (!vin->shvflip) {
		ISP_WARNING("The Sensor does not support Flip mode!!!\n");
		return 0;
	}
	if (tuning->ctrls[vinum].hvflip == mode->sensor)
		return 0;
	/* the lens' shading turns with the sensor's picture */
	tisp_lsc_hvflip(vin->vi_max_width, vin->vi_max_height,
			mode->sensor == 2 || mode->sensor == 3,
			mode->sensor == 1 || mode->sensor == 3);
	msg->flag = 1;
	msg->value = mode->sensor;
	tuning->ctrls[vinum].hvflip = mode->sensor;
	return 0;
}

static void isp_day_night_set(int vinum, struct isp_core_tuning_driver *tuning, u32 night)
{
	struct isp_core_tuning_controls *ctrls = &tuning->ctrls[vinum];

	ISP_INFO("%s:%d:@@@@ vinum is %d, dn is %d, ctrl is %d\n", __func__, __LINE__,
		 vinum, night, ctrls->day_night);
	if (ctrls->day_night == night)
		return;
	ctrls->day_night = night;
	tuning_to_core(tuning)->isp_daynight_switch[vinum] = 1;
}

static int isp_switch_bin(int vinum, struct tx_isp_core_device *core, struct tisp_bin_switch *bin)
{
	int ret;

	bin->path[sizeof(bin->path) - 1] = '\0';
	if (!bin->enable)	/* back to the sensor's own file */
		strlcpy(bin->path, core->bin_path[vinum].path, sizeof(bin->path));
	if (core->state[vinum] != TX_ISP_MODULE_RUNNING) {
		ISP_ERROR("[ %s:%d ] The camera is not activated!!!\n", __func__, __LINE__);
		return 0;
	}
	ret = tisp_switch_bin(vinum, bin);
	core->isp_daynight_switch[vinum] = 1;
	if (ret)
		ISP_WARNING("[ %s:%d ] switch bin failed!!!\n", __func__, __LINE__);
	return ret;
}

static int isp_raw_row_set(int vinum, struct tuning_raw_row *row)
{
	tisp_s_raw_row_control(vinum, (void *)row);
	if (row->enable == 1 && row->wait == 1) {
		frame_done_cond = 0;
		return wait_event_interruptible(frame_done_wq, frame_done_cond == 1);
	}
	return 0;
}

static int tx_isp_core_ops_s_ctrl(int vinum, struct isp_core_tuning_driver *tuning,
				  const struct tisp_control *ctrl)
{
	struct tx_isp_core_device *core = tuning_to_core(tuning);
	struct isp_core_tuning_controls *ctrls = &tuning->ctrls[vinum];
	unsigned int size = tuning_arg_size(ctrl->id, false);
	void *arg;
	int ret = 0;

	if (ctrl->id == ISP_CTRL_FPS)
		return isp_fps_set(vinum, tuning, ctrl->value);
	if (!size)
		return -1;

	arg = private_kmalloc(size, GFP_KERNEL);
	if (!arg)
		return -ENOMEM;
	/* the result of a failed copy is what is left of it */
	ret = private_copy_from_user(arg, (void __user *)ctrl->value, size);
	if (ret) {
		ISP_ERROR("[ %s:%d ] copy error!!!\n", __func__, __LINE__);
		private_kfree(arg);
		return ctrl->id == ISP_CTRL_MASK_BLOCK ? 0 : ret;
	}

	switch (ctrl->id) {
	case ISP_CTRL_CONTRAST:
		tisp_set_contrast(vinum, *(u8 *)arg);
		ctrls->contrast = *(u8 *)arg;
		break;
	case ISP_CTRL_SATURATION:
		tisp_set_saturation(vinum, *(u8 *)arg);
		ctrls->saturation = *(u8 *)arg;
		break;
	case ISP_CTRL_BRIGHTNESS:
		tisp_set_brightness(vinum, *(u8 *)arg);
		ctrls->brightness = *(u8 *)arg;
		break;
	case ISP_CTRL_SHARPNESS:
		tisp_set_sharpness(vinum, *(u8 *)arg);
		ctrls->sharpness = *(u8 *)arg;
		break;
	case ISP_CTRL_HUE:
		tisp_set_hue(vinum, *(u8 *)arg);
		ctrls->hue = *(u8 *)arg;
		break;
	case ISP_CTRL_CSC:
		ret = tisp_set_csc_attr(vinum, arg);
		break;
	case ISP_CTRL_CSCCR_MODE:
		tisp_s_csccr_mode(vinum, arg);
		break;
	case ISP_CTRL_CCM:
		ret = tisp_s_ccm_attr(vinum, arg);
		break;
	case ISP_CTRL_GAMMA:
		ret = tisp_s_Gamma(vinum, arg);
		break;
	case ISP_CTRL_COEFFT_WB:
		ret = tisp_s_coefft_wb(vinum, arg);
		break;

	case ISP_CTRL_STATIS_CONFIG:
		tisp_s_statis_config_attr(vinum, arg);
		break;
	case ISP_CTRL_AE_EXPOSURE:
		tisp_s_ae_exprinfo_attr(vinum, arg);
		private_msleep(30);
		break;
	case ISP_CTRL_AE_EXPLIST:
		tisp_s_ae_explist(vinum, arg);
		break;
	case ISP_CTRL_AE_WEIGHT:
		tisp_s_ae_weight_attr(vinum, arg);
		break;
	case ISP_CTRL_AE_SCENCE:
		tisp_s_ae_scence_attr(vinum, arg);
		break;
	case ISP_CTRL_AE_FACE:
		ret = tisp_ae_face_set(vinum, arg);
		break;
	case ISP_CTRL_ANTIFLICKER:
		ret = tisp_s_antiflick(vinum, arg);
		break;
	case ISP_CTRL_AWB:
		tisp_s_awb_attr(vinum, arg);
		break;
	case ISP_CTRL_AWB_WEIGHT:
		tisp_s_awb_weight_attr(vinum, arg);
		break;
	case ISP_CTRL_AF_WEIGHT:
		tisp_s_af_weight_attr(vinum, arg);
		break;

	case ISP_CTRL_DAY_NIGHT:
		isp_day_night_set(vinum, tuning, *(u32 *)arg);
		break;
	case ISP_CTRL_MODULE_CONTROL:
		tisp_s_module_control(vinum, *(u32 *)arg);
		break;
	case ISP_CTRL_MODULE_RATIO:
		ret = tisp_s_module_ratio_attr(vinum, arg);
		break;
	case ISP_CTRL_SWITCH_BIN:
		ret = isp_switch_bin(vinum, core, arg);
		break;

	case ISP_CTRL_HVFLIP:
		ret = isp_hvflip_set(vinum, tuning, arg);
		break;
	case ISP_CTRL_AUTOZOOM:
		tisp_s_autozoom_control(vinum, arg);
		break;
	case ISP_CTRL_MASK_BLOCK:
		tisp_s_mscaler_mask_block_attr(vinum, arg);
		break;
	case ISP_CTRL_OSD:
		tisp_s_osd_attr(vinum, arg);
		break;
	case ISP_CTRL_OSD_BLOCK:
		tisp_s_osd_block_attr(vinum, arg);
		break;
	case ISP_CTRL_DRAW_BLOCK:
		tisp_s_draw_block_attr(vinum, arg);
		break;

	case ISP_CTRL_RAW_RW:
		core->raw_rw = ((struct tuning_raw_rw *)arg)->enable == 1;
		tisp_s_raw_rw_control(vinum, arg);
		break;
	case ISP_CTRL_RAW_HANDLER:
		tisp_s_raw_rw_handler(vinum, arg);
		break;
	case ISP_CTRL_RAW_ROW:
		ret = isp_raw_row_set(vinum, arg);
		break;
	}
	if (ret && ret != -ERESTARTSYS)
		ISP_WARNING("[ %s:%d ] set control 0x%x failed!!!\n", __func__, __LINE__, ctrl->id);
	private_kfree(arg);
	return ret;
}

/* --------------------------------- get ---------------------------------- */

static void isp_sensor_get(struct tx_isp_video_in *vin, struct tuning_sensor *sensor)
{
	tx_isp_stream_lock();
	if (vin->attr) {
		sensor->total_width = vin->attr->total_width;
		sensor->total_height = vin->attr->total_height;
		sensor->fps = vin->fps;
		sensor->width = vin->vi_max_width;
		sensor->height = vin->vi_max_height;
	}
	tx_isp_stream_unlock();
}

static void isp_hvflip_get(int vinum, struct isp_core_tuning_driver *tuning, struct tuning_hvflip *mode)
{
	u32 flip = 0, pair;
	int i;

	for (i = 0; i < TUNING_CHANNEL_NUM; i++) {
		flip = (flip & ~CH_FLIP_CHANNEL) | i;
		tisp_g_hv_flip(vinum, (void *)&flip);
		pair = flip & CH_FLIP_MIRROR;
		if (pair == CH_FLIP_MIRROR)
			mode->channel[i] |= 1;
		else if (pair)
			ISP_WARNING("The mirr status of ch%d is abnormal.", i);
		pair = flip & CH_FLIP_FLIP;
		if (pair == CH_FLIP_FLIP)
			mode->channel[i] |= 2;
		else if (pair)
			ISP_WARNING("The flip status of ch%d is abnormal.", i);
	}
	mode->sensor = tuning->ctrls[vinum].hvflip;
}

/* Waits for the end of the sensor's next frame.  count: how many there were */
int isp_frame_done_wait(int vinum, int timeout, u64 *count)
{
	long ret;

	if (vinum == 0) {
		frame_done_cond = 0;
		ret = wait_event_interruptible_timeout(frame_done_wq, frame_done_cond == 1, timeout);
	} else {
		frame_done_cond_sec = 0;
		ret = wait_event_interruptible_timeout(frame_done_wq_sec, frame_done_cond_sec == 1, timeout);
	}
	*count = frame_done_cnt[vinum];
	if (ret == -ERESTARTSYS)
		return ret;
	return ret ? 0 : -ETIMEDOUT;
}

void isp_frame_done_wakeup(void *arg)
{
	struct tx_isp_initarg *init = arg;

	frame_done_cnt[init->vinum]++;
	if (init->vinum == 0) {
		frame_done_cond = 1;
		wake_up(&frame_done_wq);
	} else {
		frame_done_cond_sec = 1;
		wake_up(&frame_done_wq_sec);
	}
}

static int tx_isp_core_ops_g_ctrl(int vinum, struct isp_core_tuning_driver *tuning, struct tisp_control *ctrl)
{
	struct tx_isp_core_device *core = tuning_to_core(tuning);
	unsigned int size = tuning_arg_size(ctrl->id, true);
	struct tuning_wait_frame *wait;
	void *arg;
	int ret = 0;

	if (ctrl->id == ISP_CTRL_FPS) {
		ctrl->value = core->vin[vinum].fps;
		return 0;
	}
	if (ctrl->id == ISP_CTRL_DAY_NIGHT) {
		ctrl->value = tuning->ctrls[vinum].day_night;
		return 0;
	}
	if (!size)
		return -1;

	arg = private_kmalloc(size, GFP_KERNEL);
	if (!arg)
		return -ENOMEM;
	/* "get" of a mask, OSD or draw block takes no number: it is block 0 */
	memset(arg, 0, size);

	switch (ctrl->id) {
	case ISP_CTRL_STATIS_CONFIG:
		ret = tisp_g_statis_config_attr(vinum, arg);
		break;
	case ISP_CTRL_AE_STATIS:
		ret = tisp_g_ae_statis_attr(vinum, arg);
		break;
	case ISP_CTRL_AE_EXPOSURE:
		ret = tisp_g_ae_exprinfo_attr(vinum, arg);
		break;
	case ISP_CTRL_AE_EXPLIST:
		tisp_g_ae_explist(vinum, arg);
		break;
	case ISP_CTRL_AE_WEIGHT:
		ret = tisp_g_ae_weight_attr(vinum, arg);
		break;
	case ISP_CTRL_AE_SCENCE:
		ret = tisp_g_ae_scence_attr(vinum, arg);
		break;
	case ISP_CTRL_AE_FACE:
		ret = tisp_ae_face_get(vinum, arg);
		break;
	case ISP_CTRL_ANTIFLICKER:
		ret = tisp_g_antiflick(vinum, arg);
		break;
	case ISP_CTRL_AWB:
		ret = tisp_g_awb_attr(vinum, arg);
		break;
	case ISP_CTRL_AWB_STATIS:
		ret = tisp_g_awb_statis_attr(vinum, arg);
		break;
	case ISP_CTRL_AWB_GLOBAL_STATIS:
		ret = tisp_g_awb_global_statis_attr(vinum, arg);
		break;
	case ISP_CTRL_AWB_WEIGHT:
		ret = tisp_g_awb_weight_attr(vinum, arg);
		break;
	case ISP_CTRL_AF_STATIS:
		ret = tisp_g_af_statis_attr(vinum, arg);
		break;
	case ISP_CTRL_AF_METRIC:
		ret = tisp_g_af_metric_attr(vinum, arg);
		break;
	case ISP_CTRL_AF_WEIGHT:
		ret = tisp_g_af_weight_attr(vinum, arg);
		break;

	case ISP_CTRL_CSC:
		tisp_get_csc_attr(vinum, arg);
		break;
	case ISP_CTRL_CSCCR_MODE:
		ret = tisp_g_csccr_mode(vinum, arg);
		break;
	case ISP_CTRL_CCM:
		tisp_g_ccm_attr(vinum, arg);
		break;
	case ISP_CTRL_GAMMA:
		ret = tisp_g_Gamma(vinum, arg);
		break;
	case ISP_CTRL_COEFFT_WB:
		tisp_g_coefft_wb(vinum, arg);
		break;
	case ISP_CTRL_MODULE_RATIO:
		tisp_g_module_ratio_attr(vinum, arg);
		break;
	case ISP_CTRL_MODULE_CONTROL:
		tisp_g_module_control(vinum, arg);
		break;
	case ISP_CTRL_SENSOR:
		isp_sensor_get(&core->vin[vinum], arg);
		break;
	case ISP_CTRL_WAIT_FRAME:
		ret = private_copy_from_user(arg, (void __user *)ctrl->value, size);
		if (ret)
			break;
		wait = arg;
		/* no error after a timeout: libimp would pass it on, the count tells */
		isp_frame_done_wait(vinum, wait->timeout, &wait->count);
		wait->reserved[0] = 0;
		break;

	case ISP_CTRL_HVFLIP:
		isp_hvflip_get(vinum, tuning, arg);
		break;
	case ISP_CTRL_AUTOZOOM:
		ret = tisp_g_autozoom_control(vinum, arg);
		break;
	case ISP_CTRL_MASK_BLOCK:
		tisp_g_mscaler_mask_block_attr(vinum, arg);
		break;
	case ISP_CTRL_OSD:
		ret = tisp_g_osd_attr(vinum, arg);
		break;
	case ISP_CTRL_OSD_BLOCK:
		ret = tisp_g_osd_block_attr(vinum, arg);
		break;
	case ISP_CTRL_DRAW_BLOCK:
		ret = tisp_g_draw_block_attr(vinum, arg);
		break;
	case ISP_CTRL_RAW_HANDLER:
		tisp_g_raw_rw_handler(vinum, arg);
		break;
	}

	if (ret) {
		ISP_WARNING("[ %s:%d ] get control 0x%x failed!!!\n", __func__, __LINE__, ctrl->id);
	} else {
		ret = private_copy_to_user((void __user *)ctrl->value, arg, size);
		if (ret)
			ISP_ERROR("[ %s:%d ] copy error!!!\n", __func__, __LINE__);
		/* these three succeed all the same */
		if (ctrl->id == ISP_CTRL_HVFLIP || ctrl->id == ISP_CTRL_CCM || ctrl->id == ISP_CTRL_CSC)
			ret = 0;
	}
	private_kfree(arg);
	return ret;
}

/* -------------------------------- device -------------------------------- */

static long isp_core_tunning_unlocked_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct isp_core_tuning_driver *tuning = file_to_tuning(file);
	struct isp_image_tuning_default_ctrl ctrl;
	struct tisp_control old;
	int ret;

	if (tuning->state != TUNING_OPENED)
		return -1;

	switch (cmd) {
	/* accepted, but without an effect */
	case TISP_VIDIOC_S_CTRL:
		if (private_copy_from_user(&old, (void __user *)arg, sizeof(old)))
			return -EFAULT;
		return 0;
	case TISP_VIDIOC_G_CTRL:
		if (private_copy_from_user(&old, (void __user *)arg, sizeof(old)) ||
		    private_copy_to_user((void __user *)arg, &old, sizeof(old)))
			return -EFAULT;
		return 0;
	default:
		break;
	}

	if (private_copy_from_user(&ctrl, (void __user *)arg, sizeof(ctrl)))
		return -EFAULT;
	if ((unsigned int)ctrl.vinum >= TUNING_VIN_NUM)
		return -EINVAL;
	if (ctrl.dir == TX_ISP_PRIVATE_IOCTL_SET) {
		ret = tx_isp_core_ops_s_ctrl(ctrl.vinum, tuning, &ctrl.control);
	} else {
		ret = tx_isp_core_ops_g_ctrl(ctrl.vinum, tuning, &ctrl.control);
		if (ret && ret != -ENOIOCTLCMD)
			return ret;
		if (private_copy_to_user((void __user *)arg, &ctrl, sizeof(ctrl)))
			return -EFAULT;
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static int isp_core_tunning_open(struct inode *inode, struct file *file)
{
	struct isp_core_tuning_driver *tuning = file_to_tuning(file);
	int i;

	if (tuning->state != TUNING_ACTIVE)
		return -1;

	for (i = 0; i < TUNING_VIN_NUM; i++) {
		tuning->ctrls[i].contrast = 128;
		tuning->ctrls[i].saturation = 128;
		tuning->ctrls[i].brightness = 128;
		tuning->ctrls[i].sharpness = 128;
		tuning->ctrls[i].fps = 25 << 16 | 1;
		tuning->ctrls[i].hvflip = 0;
	}
	tisp_enable_tuning();
	tuning->state = TUNING_OPENED;
	return 0;
}

static int isp_core_tunning_release(struct inode *inode, struct file *file)
{
	struct isp_core_tuning_driver *tuning = file_to_tuning(file);

	ISP_INFO("##### %s %d #####\n", __func__, __LINE__);
	if (tuning->state != TUNING_ACTIVE) {
		tisp_disable_tuning();
		tuning->state = TUNING_ACTIVE;
	}
	return 0;
}

static struct file_operations isp_core_tunning_fops = {
	.owner = THIS_MODULE,	/* see tx_isp_fops */
	.open = isp_core_tunning_open,
	.release = isp_core_tunning_release,
	.unlocked_ioctl = isp_core_tunning_unlocked_ioctl,
};

/* from the core driver */
static int isp_core_tuning_event(struct isp_core_tuning_driver *tuning, unsigned int event, void *data)
{
	switch (event) {
	case TX_ISP_EVENT_ACTIVATE_MODULE:
		tuning->state = TUNING_ACTIVE;
		break;
	case TX_ISP_EVENT_SLAVE_MODULE:
		tuning->state = TUNING_SLAKED;
		break;
	case TX_ISP_EVENT_CORE_FRAME_DONE:
		isp_frame_done_wakeup(data);
		break;
	case TX_ISP_EVENT_CORE_DAY_NIGHT:
		tisp_day_or_night_s_ctrl(((struct tx_isp_initarg *)data)->vinum, tuning->ctrls[0].day_night);
		break;
	default:
		break;
	}
	return 0;
}

struct isp_core_tuning_driver *isp_core_tuning_init(struct tx_isp_subdev *parent)
{
	struct isp_core_tuning_driver *tuning;

	BUILD_BUG_ON(sizeof(struct tuning_wait_frame) != 0x18);	/* the library has it too */

	tuning = private_kmalloc(sizeof(*tuning), GFP_KERNEL);
	if (!tuning) {
		ISP_ERROR("Failed to allocate isp image tuning device\n");
		return NULL;
	}
	memset(tuning, 0, sizeof(*tuning));
	tuning->parent = parent;
	private_spin_lock_init(&tuning->slock);
	private_mutex_init(&tuning->mlock);
	tuning->state = TUNING_SLAKED;
	tuning->fops = &isp_core_tunning_fops;
	tuning->event = isp_core_tuning_event;
	return tuning;
}

void isp_core_tuning_deinit(struct isp_core_tuning_driver *tuning)
{
	private_kfree(tuning);
}

/* the sensor's next stream begins with the day's parameters */
void isp_core_tuning_clear(int vinum, struct isp_core_tuning_driver *tuning)
{
	tuning->ctrls[vinum].day_night = 0;
}
