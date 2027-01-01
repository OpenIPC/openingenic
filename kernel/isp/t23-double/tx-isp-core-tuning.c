/*
 * The tuning interface of the T23 ISP core: the controls that applications
 * set and get through the core's device node, for one of the two sensors, "vi".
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
#include <linux/videodev2.h>

#include "include/tx-isp-common.h"
#include "include/tx-isp-debug.h"
#include "include/tx-isp-device.h"
#include "tiziano-api.h"
#include "tiziano-msca.h"
#include "tx-isp-core.h"
#include "tx-isp-core-tuning.h"

/*
 * The controls that V4L2 does not have. The name says what is set or got;
 * with a (*) the value is a pointer to it.
 */
enum isp_core_control {
	ISP_CTRL_RESERVED_00		= 0x08000000,
	ISP_CTRL_RESERVED_01		= 0x08000001,
	ISP_CTRL_RESERVED_02		= 0x08000002,
	ISP_CTRL_RESERVED_03		= 0x08000003,
	/* 0x08000004, the white balance mode, exists with one sensor only */
	ISP_CTRL_WB_STAT		= 0x08000005,	/* gains found: red << 16 | blue */
	ISP_CTRL_RESERVED_06		= 0x08000006,
	ISP_CTRL_RESERVED_07		= 0x08000007,
	ISP_CTRL_RGB_COEFFT		= 0x08000008,	/* (*) u16[3] */
	ISP_CTRL_WB_GOL_STAT		= 0x08000009,	/* the same over the whole picture */
	ISP_CTRL_AWB_START		= 0x0800000a,	/* (*) u32[2] */
	ISP_CTRL_AWB_ZONE		= 0x0800000b,	/* (*) u8[3][225] */
	ISP_CTRL_AWB_ALGO		= 0x0800000c,
	ISP_CTRL_AWB_CT			= 0x0800000d,	/* (*) u32 */
	ISP_CTRL_AWB_CLUSTER		= 0x0800000e,	/* (*) struct tisp_awb_cluster */
	ISP_CTRL_AWB_CT_TREND		= 0x0800000f,	/* (*) struct tisp_awb_ct_trend */
	ISP_CTRL_RESERVED_20		= 0x08000020,
	ISP_CTRL_RESERVED_21		= 0x08000021,
	ISP_CTRL_RESERVED_22		= 0x08000022,
	ISP_CTRL_AE_COMP		= 0x08000023,
	ISP_CTRL_AE_ROI			= 0x08000024,	/* (*) u8[225] */
	ISP_CTRL_EXPR			= 0x08000025,	/* (*) struct tuning_expr */
	ISP_CTRL_EV			= 0x08000026,	/* (*) u32[6], from tisp_ev_attr */
	ISP_CTRL_TOTAL_GAIN		= 0x08000027,
	ISP_CTRL_MAX_AGAIN		= 0x08000028,
	ISP_CTRL_MAX_ISP_DGAIN		= 0x08000029,
	ISP_CTRL_HIGHLIGHT_DEPRESS	= 0x0800002a,
	ISP_CTRL_GAMMA			= 0x0800002b,	/* (*) u16[129] */
	ISP_CTRL_RESERVED_2C		= 0x0800002c,
	ISP_CTRL_AE_ZONE_WEIGHT		= 0x0800002d,	/* (*) u8[225] */
	ISP_CTRL_AE_HIST		= 0x0800002e,	/* (*) struct tuning_ae_hist */
	ISP_CTRL_AE_MIN			= 0x0800002f,	/* (*) struct tisp_ae_min */
	ISP_CTRL_AE_ZONE		= 0x08000030,	/* (*) u32[225] */
	ISP_CTRL_AE_HIST_ORIGIN		= 0x08000031,	/* (*) u32[256] */
	ISP_CTRL_AE_IT_MAX		= 0x08000032,
	ISP_CTRL_AE_LUMA		= 0x08000033,
	ISP_CTRL_AE_FREEZE		= 0x08000034,
	ISP_CTRL_AE_ATTR		= 0x08000035,	/* (*) struct tisp_ae_ctrls */
	ISP_CTRL_AE_STATE		= 0x08000036,	/* (*) u32[3] */
	ISP_CTRL_BACKLIGHT_COMP		= 0x08000037,
	ISP_CTRL_AE_AT_LIST		= 0x08000038,	/* (*) struct tisp_ae_at_list */
	ISP_CTRL_DEFOG_STRENGTH		= 0x08000039,	/* (*) u8 */
	ISP_CTRL_RESERVED_40		= 0x08000040,
	ISP_CTRL_RESERVED_41		= 0x08000041,
	ISP_CTRL_AF_ATTR		= 0x08000042,	/* (*) struct tisp_af_attr */
	ISP_CTRL_AF_METRIC		= 0x08000043,	/* (*) u32 */
	ISP_CTRL_AF_WEIGHT		= 0x08000044,	/* (*) u8[225] */
	ISP_CTRL_SENSOR_ATTR		= 0x08000045,	/* (*) struct tuning_sensor */
	ISP_CTRL_AF_ZONE		= 0x08000046,	/* (*) u32[225] */
	ISP_CTRL_RESERVED_60		= 0x08000060,
	ISP_CTRL_RESERVED_61		= 0x08000061,
	ISP_CTRL_DPC_STRENGTH		= 0x08000062,
	ISP_CTRL_RESERVED_80		= 0x08000080,	/* (*) u8[262], no effect */
	ISP_CTRL_RESERVED_81		= 0x08000081,
	ISP_CTRL_RESERVED_82		= 0x08000082,
	ISP_CTRL_RESERVED_83		= 0x08000083,
	ISP_CTRL_NCU_INFO		= 0x08000084,	/* (*) u32[5], always 0 */
	ISP_CTRL_3DNS_RATIO		= 0x08000085,
	ISP_CTRL_2DNS_RATIO		= 0x08000086,
	ISP_CTRL_RESERVED_A0		= 0x080000a0,
	ISP_CTRL_RESERVED_A1		= 0x080000a1,
	ISP_CTRL_DRC_STRENGTH		= 0x080000a2,
	ISP_CTRL_DRC_ENABLE		= 0x080000a3,
	ISP_CTRL_DEFOG_ENABLE		= 0x080000a4,
	ISP_CTRL_BLC			= 0x080000a5,	/* (*) struct tisp_blc_attr */
	ISP_CTRL_CSC			= 0x080000a6,	/* (*) struct tisp_csc_attr */
	ISP_CTRL_RESERVED_C0		= 0x080000c0,
	ISP_CTRL_RESERVED_C1		= 0x080000c1,
	ISP_CTRL_RESERVED_C2		= 0x080000c2,
	ISP_CTRL_FPS			= 0x080000e0,	/* numerator << 16 | denominator */
	ISP_CTRL_DAY_NIGHT		= 0x080000e1,
	ISP_CTRL_MODULE_CONTROL		= 0x080000e2,	/* (*) u32 */
	ISP_CTRL_FCROP			= 0x080000e3,	/* (*) struct tisp_fcrop */
	ISP_CTRL_HVFLIP			= 0x080000e4,	/* bit 0 horizontal, bit 1 vertical, by the sensor if it can */
	ISP_CTRL_MASK			= 0x080000e5,	/* (*) u32[43], no effect; all 0 */
	ISP_CTRL_EV_START		= 0x080000e6,
	ISP_CTRL_AUTOZOOM		= 0x080000e8,	/* (*) struct tuning_autozoom */
	ISP_CTRL_SCALER_LEVEL		= 0x080000e9,	/* (*) u32[3], no effect */
	ISP_CTRL_CCM			= 0x08000100,	/* (*) struct tisp_matrix_attr */
	ISP_CTRL_BCSH_FIXED_CONTRAST	= 0x08000102,	/* (*) u8[3] */
	ISP_CTRL_RESERVED_120		= 0x08000120,
	ISP_CTRL_RESERVED_140		= 0x08000140,
	ISP_CTRL_RESERVED_160		= 0x08000160,
	ISP_CTRL_RESERVED_161		= 0x08000161,
	ISP_CTRL_WAIT_FRAME		= 0x08000162,	/* (*) struct tuning_wait_frame */
	ISP_CTRL_RESERVED_163		= 0x08000163,
	ISP_CTRL_ISP_PROCESS		= 0x08000164,	/* 1: the core works, else it is bypassed */
	ISP_CTRL_RESERVED_165		= 0x08000165,
	ISP_CTRL_RESERVED_166		= 0x08000166,
	ISP_CTRL_RESERVED_167		= 0x08000167,
	ISP_CTRL_RESERVED_168		= 0x08000168,
	ISP_CTRL_RESERVED_169		= 0x08000169,
	ISP_CTRL_DRAW_BLOCK		= 0x08000180,	/* (*) struct tisp_draw_block */
	ISP_CTRL_OSD			= 0x08000181,	/* (*) struct tisp_osd_attr */
	ISP_CTRL_OSD_BLOCK		= 0x08000182,	/* (*) struct tisp_osd_block */
	ISP_CTRL_MASK_BLOCK		= 0x08000183,	/* (*) struct tisp_mask_block */
};

#define ZONE_WEIGHT_MAX		8
#define GAMMA_NUM		129

struct tuning_expr {
	u32 manual;
	union {
		struct {
			u32 unit;		/* 0 lines, 1 us */
			u16 time;
		} set;
		struct {
			u16 integration_time;
			u16 min_integration_time;
			u16 max_integration_time;
			u16 line_us;
		} get;
	};
};

struct tuning_ae_hist {
	u8 nodes[4];
	u16 bins[5];
	u8 zone_hor;
	u8 zone_ver;
};

struct tuning_sensor {
	u32 total_width;
	u32 total_height;
	u32 fps;
	u32 width;
	u32 height;
};

/* one channel of struct tisp_autozoom */
struct tuning_autozoom {
	u32 channel;
	u32 scaler_enable;
	u32 scaler_width;
	u32 scaler_height;
	u32 crop_enable;
	u32 crop_x;
	u32 crop_y;
	u32 crop_width;
	u32 crop_height;
};

struct tuning_wait_frame {
	u32 timeout;		/* jiffies */
	u64 count;
	u64 reserved;
};

/* what a control's value may point to */
union tuning_arg {
	u32 value;
	u8 byte[4];
	u16 rgb_coefft[3];
	u32 words[6];
	struct tuning_expr expr;
	struct tuning_ae_hist ae_hist;
	struct tuning_sensor sensor;
	struct tuning_autozoom autozoom;
	struct tuning_wait_frame wait_frame;
	struct tisp_awb_cluster awb_cluster;
	struct tisp_awb_ct_trend awb_ct_trend;
	struct tisp_ae_min ae_min;
	struct tisp_ae_ctrls ae_ctrls;
	struct tisp_ae_at_list ae_at_list;
	struct tisp_af_attr af;
	struct tisp_csc_attr csc;
	struct tisp_matrix_attr ccm;
	struct tisp_fcrop fcrop;
	struct tisp_draw_block draw_block;
	struct tisp_osd_attr osd;
	struct tisp_osd_block osd_block;
	struct tisp_mask_block mask_block;
	u16 gamma[GAMMA_NUM];
	u8 weight[TISP_ZONE_NUM];
	u32 mask[43];
	u8 reserved_80[262];
};

/* for isp_frame_done_wait() */
DECLARE_WAIT_QUEUE_HEAD(frame_done_wq);
volatile int frame_done_cond;	/* the interrupt may set it between the clearing and the first look */
u64 frame_done_cnt;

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

/* --------------------------------- set ---------------------------------- */

/* bit 0 horizontal, bit 1 vertical */
static unsigned int isp_hvflip_mode(const struct tx_isp_core_device *core)
{
	return (core->vflip_state ? 2 : 0) | (core->hflip_state ? 1 : 0);
}

/*
 * The scalers mirror and flip the picture.  If the sensor can flip it, the
 * core driver has it do that at the end of a frame; the shading table is ours.
 * Only the first sensor is asked to, whichever is set.
 */
static void isp_hvflip_update(struct tx_isp_core_device *core, int vi, u32 mode)
{
	struct tx_isp_video_in *vin = &core->vin[0];
	u8 scaler_mode = mode;

	if (vin->shvflip == 1) {
		if (mode >= 1 && mode <= 3)
			tisp_lsc_hvflip(vi, vin->vi_max_width, vin->vi_max_height, mode >> 1, mode & 1);
		else
			tisp_lsc_hvflip(vi, vin->vi_max_width, vin->vi_max_height, 0, 0);
		core->i2c_msgs[0][TX_ISP_I2C_SET_VFLIP].value = mode;
		core->i2c_msgs[0][TX_ISP_I2C_SET_VFLIP].flag = 1;
		scaler_mode &= ~2;
	}
	tisp_hv_flip_enable(vi, scaler_mode);
}

static int isp_expr_set(struct isp_core_tuning_driver *tuning, int vi, const struct tuning_expr *expr)
{
	struct tx_isp_core_device *core = tuning_to_core(tuning);
	/* automatic: the time of now, until the exposure control finds another */
	struct tisp_ae_attr attr = { .integration_time = tisp_ae_ctrls[vi].integration_time };
	unsigned int line_us;

	if (expr->manual > 1) {
		ISP_WARNING("Err:%s,%d can not support this mode\n", __func__, __LINE__);
		return -1;
	}
	attr.manual = expr->manual;
	if (expr->manual) {
		switch (expr->set.unit) {
		case 0:
			attr.integration_time = expr->set.time;
			break;
		case 1:
			/* of the first sensor, whichever is set */
			if (!core->vin[0].attr) {	/* no sensor: was not checked */
				ISP_WARNING("err: %s,%d no sensor\n", __func__, __LINE__);
				return -1;
			}
			line_us = core->vin[0].attr->one_line_expr_in_us;
			if (!line_us) {
				ISP_WARNING("err: %s,%d one_line_expr_in_us = 0\n", __func__, __LINE__);
				return -1;
			}
			attr.integration_time = expr->set.time / line_us;
			break;
		default:
			ISP_WARNING("Err:%s,%d can not support this unit\n", __func__, __LINE__);
			return -1;
		}
	}
	return tisp_s_ae_attr(vi, attr);
}

static int isp_zone_weight_set(int vi, const u8 *weight, int (*set)(int vi, const u32 *weight))
{
	u32 *buf;
	int ret = 0;
	int i;

	buf = private_kmalloc(TISP_ZONE_NUM * sizeof(*buf), GFP_KERNEL);
	if (!buf) {
		ISP_WARNING("Failed to allocate the zone weights\n");
		return -1;
	}
	for (i = 0; i < TISP_ZONE_NUM; i++) {
		if (weight[i] > ZONE_WEIGHT_MAX) {
			ISP_WARNING("%s:%d::zone weight overflow!!!\n", __func__, __LINE__);
			ret = -1;
			break;
		}
		buf[i] = weight[i];
	}
	if (!ret)
		ret = set(vi, buf);
	private_kfree(buf);
	return ret;
}

static int isp_af_attr_set(int vi, struct tisp_af_attr *attr)
{
	if (attr->vstart == 0)
		attr->vstart = 1;
	if (attr->hstart < 3)
		attr->hstart = 3;
	if (attr->cols < 5 || attr->cols > 15 || attr->rows < 5 || attr->rows > 15) {
		ISP_WARNING("%s:%d: node must be 5~15!!!\n", __func__, __LINE__);
		return -1;
	}
	tisp_s_af_attr(vi, *attr);
	return 0;
}

/* only the borders between the bins can be set */
static noinline int isp_ae_hist_set(int vi, const struct tuning_ae_hist *arg)
{
	struct tisp_ae_statis *hist;
	int i;

	hist = private_kmalloc(sizeof(*hist), GFP_KERNEL);
	if (!hist) {
		ISP_WARNING("Failed to allocate the AE histogram\n");
		return -1;
	}
	memset(hist, 0, sizeof(*hist));
	for (i = 0; i < ARRAY_SIZE(arg->nodes); i++)
		hist->hist_nodes[i] = arg->nodes[i];
	tisp_s_ae_hist(vi, *hist);
	private_kfree(hist);
	return 0;
}

static int isp_flicker_set(struct isp_core_tuning_driver *tuning, int vi, u32 value)
{
	static const u8 hz[] = { 0, 50, 60 };

	tuning->ctrls.flicker = value;
	return tisp_s_antiflick(vi, value < ARRAY_SIZE(hz) ? hz[value] : -EINVAL);
}

static int isp_fps_set(struct isp_core_tuning_driver *tuning, int vi, int fps)
{
	struct tx_isp_dualcamer_sensorevent event = { .sensor_id = vi, .value = fps };
	struct tx_isp_video_in *vin = tuning_to_core(tuning)->vin;
	int ret;

	if (fps == vin[0].fps)
		return 0;
	if (!vin[vi].attr) {	/* no sensor: was not checked */
		ISP_WARNING("Failed to set sensor fps=%u, no sensor\n", fps);
		return -1;
	}
	ret = tx_isp_call_subdev_notify(tuning->parent, TX_ISP_EVENT_SENSOR_FPS, &event);
	if (ret) {
		ISP_WARNING("Failed to set sensor fps=%u, ret=%d\n", fps, ret);
		return ret;
	}
	tuning->ctrls.fps = fps;
	return tisp_set_fps(vi, fps);
}

static int isp_autozoom_set(int vi, const struct tuning_autozoom *arg)
{
	struct tisp_autozoom zoom;
	u32 ch = arg->channel;

	/*
	 * The other channels are not cropped.  The original leaves out the
	 * scaler's size here, and the channel would have no output.
	 */
	memset(&zoom, 0, sizeof(zoom));
	if (ch < TISP_CHANNEL_NUM) {
		zoom.scaler_enable[ch] = arg->scaler_enable;
		zoom.scaler_width[ch] = arg->scaler_width;
		zoom.scaler_height[ch] = arg->scaler_height;
		zoom.crop_enable[ch] = arg->crop_enable;
		zoom.crop_x[ch] = arg->crop_x;
		zoom.crop_y[ch] = arg->crop_y;
		zoom.crop_width[ch] = arg->crop_width;
		zoom.crop_height[ch] = arg->crop_height;
	}
	return tisp_s_autozoom_control(vi, &zoom);
}

static int isp_ratio_set(int vi, u32 ratio, int (*set)(int vi, u32 ratio))
{
	int ret;

	if (ratio > 255) {
		ISP_WARNING("Ratio value overflow!!!\n");
		return -1;
	}
	ret = set(vi, ratio);
	if (ret < 0)
		ISP_WARNING("Set Ratio failure!!!\n");
	return ret;
}

/* The size of what a control's value points to, 0 if it is not a pointer. */
static unsigned int isp_set_arg_size(u32 id)
{
	static const struct {
		u32 id;
		u32 size;
	} arg[] = {
		{ ISP_CTRL_RGB_COEFFT,		3 * sizeof(u16) },
		{ ISP_CTRL_AWB_START,		2 * sizeof(u32) },
		{ ISP_CTRL_AWB_CT,		sizeof(u32) },
		{ ISP_CTRL_AWB_CLUSTER,		sizeof(struct tisp_awb_cluster) },
		{ ISP_CTRL_AWB_CT_TREND,	sizeof(struct tisp_awb_ct_trend) },
		{ ISP_CTRL_AE_ROI,		TISP_ZONE_NUM },
		{ ISP_CTRL_EXPR,		sizeof(struct tuning_expr) },
		{ ISP_CTRL_GAMMA,		GAMMA_NUM * sizeof(u16) },
		{ ISP_CTRL_AE_ZONE_WEIGHT,	TISP_ZONE_NUM },
		{ ISP_CTRL_AE_HIST,		sizeof(struct tuning_ae_hist) },
		{ ISP_CTRL_AE_MIN,		sizeof(struct tisp_ae_min) },
		{ ISP_CTRL_AE_ATTR,		sizeof(struct tisp_ae_ctrls) },
		{ ISP_CTRL_AE_AT_LIST,		sizeof(struct tisp_ae_at_list) },
		{ ISP_CTRL_DEFOG_STRENGTH,	sizeof(u8) },
		{ ISP_CTRL_AF_ATTR,		sizeof(struct tisp_af_attr) },
		{ ISP_CTRL_AF_WEIGHT,		TISP_ZONE_NUM },
		{ ISP_CTRL_CSC,			sizeof(struct tisp_csc_attr) },
		{ ISP_CTRL_MODULE_CONTROL,	sizeof(u32) },
		{ ISP_CTRL_FCROP,		sizeof(struct tisp_fcrop) },
		{ ISP_CTRL_AUTOZOOM,		sizeof(struct tuning_autozoom) },
		{ ISP_CTRL_CCM,			sizeof(struct tisp_matrix_attr) },
		{ ISP_CTRL_BCSH_FIXED_CONTRAST,	3 * sizeof(u8) },
		{ ISP_CTRL_DRAW_BLOCK,		sizeof(struct tisp_draw_block) },
		{ ISP_CTRL_OSD,			sizeof(struct tisp_osd_attr) },
		{ ISP_CTRL_OSD_BLOCK,		sizeof(struct tisp_osd_block) },
		{ ISP_CTRL_MASK_BLOCK,		sizeof(struct tisp_mask_block) },
		{ ISP_CTRL_MASK,		43 * sizeof(u32) },
		{ ISP_CTRL_SCALER_LEVEL,	3 * sizeof(u32) },
		{ ISP_CTRL_RESERVED_80,		262 },
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(arg); i++)
		if (arg[i].id == id)
			return arg[i].size;
	return 0;
}

static int isp_core_ops_s_ctrl(struct isp_core_tuning_driver *tuning, int vi, const struct v4l2_control *ctrl)
{
	struct tx_isp_core_device *core = tuning_to_core(tuning);
	struct isp_core_tuning_controls *ctrls = &tuning->ctrls;
	unsigned int size = isp_set_arg_size(ctrl->id);
	u32 value = ctrl->value;
	union tuning_arg arg;

	if (size) {
		if (!value)
			return -1;
		/* a failed copy left the stack's contents to be used */
		if (private_copy_from_user(&arg, (void __user *)value, size))
			return -EFAULT;
	}

	switch (ctrl->id) {
	/* The picture's settings need the ISP's own colour processing. */
	case V4L2_CID_BRIGHTNESS:
		if (core->vin[0].mbus.code != V4L2_MBUS_FMT_YUYV8_1X16) {
			ctrls->brightness = value & 0xff;
			tisp_set_brightness(vi, value);
		}
		return 0;
	case V4L2_CID_CONTRAST:
		if (core->vin[0].mbus.code != V4L2_MBUS_FMT_YUYV8_1X16) {
			ctrls->contrast = value & 0xff;
			tisp_set_contrast(vi, value);
		}
		return 0;
	case V4L2_CID_SATURATION:
		if (core->vin[0].mbus.code != V4L2_MBUS_FMT_YUYV8_1X16) {
			ctrls->saturation = value & 0xff;
			tisp_set_saturation(vi, value);
		}
		return 0;
	case V4L2_CID_SHARPNESS:
		if (core->vin[0].mbus.code != V4L2_MBUS_FMT_YUYV8_1X16) {
			ctrls->sharpness = value & 0xff;
			tisp_set_sharpness(vi, value);
		}
		return 0;
	case V4L2_CID_HFLIP:
		ctrls->hflip = value;
		core->hflip_state = value;
		isp_hvflip_update(core, vi, isp_hvflip_mode(core));
		return 0;
	case V4L2_CID_VFLIP:
		ctrls->vflip = value;
		core->vflip_state = value;
		isp_hvflip_update(core, vi, isp_hvflip_mode(core));
		return 0;
	case ISP_CTRL_HVFLIP:
		ctrls->vflip = (value >> 1) & 1;
		ctrls->hflip = value & 1;
		core->vflip_state = ctrls->vflip;
		core->hflip_state = ctrls->hflip;
		isp_hvflip_update(core, vi, value);
		return 0;
	case V4L2_CID_POWER_LINE_FREQUENCY:
		return isp_flicker_set(tuning, vi, value);

	case ISP_CTRL_RGB_COEFFT:
		tisp_s_rgb_coefft(vi, arg.rgb_coefft);
		return 0;
	case ISP_CTRL_AWB_START:
		tisp_s_awb_start(vi, arg.words[0], arg.words[1]);
		return 0;
	case ISP_CTRL_AWB_ALGO:
		return tisp_s_awb_algo(vi, value);
	case ISP_CTRL_AWB_CT:
		return tisp_s_wb_ct(vi, &arg.value);
	case ISP_CTRL_AWB_CLUSTER:
		return tisp_s_awb_cluster(vi, arg.awb_cluster);
	case ISP_CTRL_AWB_CT_TREND:
		return tisp_s_awb_ct_trend(vi, arg.awb_ct_trend);

	case ISP_CTRL_AE_COMP:
		if (value > 255) {
			ISP_ERROR("AE COMP Value set overflow!\n");
			return -1;
		}
		tisp_set_ae_comp(vi, value);
		return 0;
	case ISP_CTRL_AE_ROI:
		return isp_zone_weight_set(vi, arg.weight, tisp_s_aeroi_weight);
	case ISP_CTRL_AE_ZONE_WEIGHT:
		return isp_zone_weight_set(vi, arg.weight, tisp_s_aezone_weight);
	case ISP_CTRL_EXPR:
		return isp_expr_set(tuning, vi, &arg.expr);
	case ISP_CTRL_MAX_AGAIN:
		tisp_s_max_again(vi, value);
		return 0;
	case ISP_CTRL_MAX_ISP_DGAIN:
		tisp_s_max_isp_dgain(vi, value);
		return 0;
	case ISP_CTRL_HIGHLIGHT_DEPRESS:
		return tisp_s_Hilightdepress(vi, value);
	case ISP_CTRL_BACKLIGHT_COMP:
		return tisp_s_BacklightComp(vi, value);
	case ISP_CTRL_AE_HIST:
		return isp_ae_hist_set(vi, &arg.ae_hist);
	case ISP_CTRL_AE_MIN:
		return tisp_s_ae_min(vi, arg.ae_min);
	case ISP_CTRL_AE_IT_MAX:
		return tisp_s_ae_it_max(vi, value);
	case ISP_CTRL_AE_FREEZE:
		tisp_set_ae_freeze(vi, value);
		return 0;
	case ISP_CTRL_AE_ATTR:
		return tisp_set_ae_attr(vi, &arg.ae_ctrls);
	case ISP_CTRL_AE_AT_LIST:
		return tisp_s_ae_at_list(vi, arg.ae_at_list);
	case ISP_CTRL_EV_START:
		tisp_s_ev_start(vi, value);
		return 0;

	case ISP_CTRL_AF_ATTR:
		return isp_af_attr_set(vi, &arg.af);
	case ISP_CTRL_AF_WEIGHT:
		return isp_zone_weight_set(vi, arg.weight, tisp_s_af_weight);

	case ISP_CTRL_GAMMA:
		return tisp_s_Gamma(vi, arg.gamma);
	case ISP_CTRL_CCM:
		return tisp_s_ccm_attr(vi, &arg.ccm);
	case ISP_CTRL_CSC:
		return tisp_set_csc_attr(vi, &arg.csc);
	case ISP_CTRL_BCSH_FIXED_CONTRAST:
		return tisp_set_bcsh_fixed_contrast(vi, arg.byte);

	case ISP_CTRL_DEFOG_STRENGTH:
		return tisp_set_defog_strength(vi, arg.byte);
	case ISP_CTRL_DEFOG_ENABLE:
		tisp_s_defog_enable(vi, value);
		return 0;
	case ISP_CTRL_DPC_STRENGTH:
		return tisp_s_dpc_strength(vi, value);
	case ISP_CTRL_DRC_STRENGTH:
		return tisp_s_drc_strength(vi, value);
	case ISP_CTRL_DRC_ENABLE:
		tisp_s_adr_enable(vi, value);
		return 0;
	case ISP_CTRL_3DNS_RATIO:
		return isp_ratio_set(vi, value, tisp_s_3dns_ratio);
	case ISP_CTRL_2DNS_RATIO:
		return isp_ratio_set(vi, value, tisp_s_2dns_ratio);

	case ISP_CTRL_FPS:
		return isp_fps_set(tuning, vi, value);
	case ISP_CTRL_DAY_NIGHT:
		if (value != ctrls->day_night[vi]) {
			ctrls->day_night[vi] = value;
			core->isp_daynight_switch[vi] = 1;
		}
		return 0;
	case ISP_CTRL_MODULE_CONTROL:
		tisp_s_module_control(vi, arg.value);
		return 0;
	case ISP_CTRL_ISP_PROCESS:
		core->bypass = value != 1;
		ISP_INFO("@@@ isp bypass %s @@@\n", core->bypass ? "enable" : "disable");
		return 0;

	case ISP_CTRL_FCROP:
		if (!tisp_msca_is_ready(vi))	/* was not checked */
			return -1;
		tisp_s_fcrop_control(vi, arg.fcrop);
		return 0;
	case ISP_CTRL_AUTOZOOM:
		if (!tisp_msca_is_ready(vi))	/* was not checked */
			return -1;
		return isp_autozoom_set(vi, &arg.autozoom);
	case ISP_CTRL_DRAW_BLOCK:
		tisp_s_draw_block_attr(vi, &arg.draw_block);
		return 0;
	case ISP_CTRL_OSD:
		tisp_s_osd_attr(vi, &arg.osd);
		return 0;
	case ISP_CTRL_OSD_BLOCK:
		tisp_s_osd_block_attr(vi, &arg.osd_block);
		return 0;
	case ISP_CTRL_MASK_BLOCK:
		tisp_s_mscaler_mask_block_attr(vi, &arg.mask_block);
		return 0;

	/* these copy their argument only, the scaler does not have the functions */
	case ISP_CTRL_MASK:
	case ISP_CTRL_SCALER_LEVEL:
	case ISP_CTRL_RESERVED_80:
		return 0;

	/* accepted, but without an effect */
	case V4L2_CID_COLORFX:
	case V4L2_CID_AUTO_N_PRESET_WHITE_BALANCE:
	case V4L2_CID_SCENE_MODE:
	case ISP_CTRL_RESERVED_01:
	case ISP_CTRL_RESERVED_02:
	case ISP_CTRL_RESERVED_06:
	case ISP_CTRL_RESERVED_07:
	case ISP_CTRL_RESERVED_22:
	case ISP_CTRL_RESERVED_2C:
	case ISP_CTRL_RESERVED_60:
	case ISP_CTRL_RESERVED_61:
	case ISP_CTRL_RESERVED_81:
	case ISP_CTRL_RESERVED_82:
	case ISP_CTRL_RESERVED_83:
	case ISP_CTRL_RESERVED_A0:
	case ISP_CTRL_RESERVED_A1:
	case ISP_CTRL_RESERVED_C0:
	case ISP_CTRL_RESERVED_C1:
	case ISP_CTRL_RESERVED_C2:
	case ISP_CTRL_RESERVED_120:
	case ISP_CTRL_RESERVED_140:
	case ISP_CTRL_RESERVED_161:
	case ISP_CTRL_RESERVED_163:
	case ISP_CTRL_RESERVED_165:
	case ISP_CTRL_RESERVED_166:
	case ISP_CTRL_RESERVED_167:
	case ISP_CTRL_RESERVED_168:
	case ISP_CTRL_RESERVED_169:
		return 0;
	default:
		return -1;
	}
}

/* --------------------------------- get ---------------------------------- */

static int isp_ae_hist_origin_get(int vi, void *hist)
{
	return tisp_g_ae_hist(vi, hist);
}

/*
 * Statistics too large for the stack: "alloc" bytes are filled in, and the
 * first "size" of them are the user's.
 */
static int isp_statis_get(int vi, u32 user, int (*get)(int vi, void *buf), size_t alloc, size_t size)
{
	void *buf = private_kmalloc(alloc, GFP_KERNEL);

	if (!buf) {
		ISP_WARNING("Failed to allocate the statistics\n");
		return -1;
	}
	memset(buf, 0, alloc);
	get(vi, buf);
	private_copy_to_user((void __user *)user, buf, size);
	private_kfree(buf);
	return 0;
}

static int isp_zone_weight_get(int vi, u32 user, int (*get)(int vi, u32 *weight))
{
	u8 weight[TISP_ZONE_NUM];
	u32 *buf;
	int ret, i;

	buf = private_kmalloc(TISP_ZONE_NUM * sizeof(*buf), GFP_KERNEL);
	if (!buf) {
		ISP_WARNING("Failed to allocate the zone weights\n");
		return -1;
	}
	ret = get(vi, buf);
	if (!ret) {
		for (i = 0; i < TISP_ZONE_NUM; i++)
			weight[i] = buf[i];
		private_copy_to_user((void __user *)user, weight, sizeof(weight));
	}
	private_kfree(buf);
	return ret;
}

static int isp_ae_hist_get(int vi, struct tuning_ae_hist *out)
{
	struct tisp_ae_statis *hist = private_kmalloc(sizeof(*hist), GFP_KERNEL);
	int i;

	if (!hist) {
		ISP_WARNING("Failed to allocate the AE histogram\n");
		return -1;
	}
	tisp_g_ae_hist(vi, hist);
	for (i = 0; i < ARRAY_SIZE(out->nodes); i++)
		out->nodes[i] = hist->hist_nodes[i];
	for (i = 0; i < ARRAY_SIZE(out->bins); i++)
		out->bins[i] = hist->hist_5bin[i];
	out->zone_hor = hist->zone_hor;
	out->zone_ver = hist->zone_ver;
	private_kfree(hist);
	return 0;
}

static void isp_expr_get(int vi, struct tuning_expr *expr)
{
	struct tisp_ev_attr ev;

	tisp_g_ev_attr(vi, &ev);
	expr->manual = ev.manual != 0;
	expr->get.integration_time = ev.integration_time;
	expr->get.min_integration_time = ev.min_integration_time;
	expr->get.max_integration_time = ev.max_integration_time;
	expr->get.line_us = ev.line_us;
}

static int isp_sensor_get(struct isp_core_tuning_driver *tuning, struct tuning_sensor *sensor)
{
	struct tx_isp_video_in *vin = &tuning_to_core(tuning)->vin[0];	/* whichever is asked for */

	if (!vin->attr) {		/* no sensor: was not checked */
		ISP_WARNING("%s:%d no sensor\n", __func__, __LINE__);
		return -1;
	}
	sensor->total_width = vin->attr->total_width;
	sensor->total_height = vin->attr->total_height;
	sensor->fps = vin->fps;
	sensor->width = vin->vi_max_width;
	sensor->height = vin->vi_max_height;
	return 0;
}

/* Waits for the end of the next frame. count: how many there were since the node was opened */
int isp_frame_done_wait(int timeout, u64 *count)
{
	long ret;

	frame_done_cond = 0;
	ret = wait_event_interruptible_timeout(frame_done_wq, frame_done_cond == 1, timeout);
	*count = frame_done_cnt;
	if (ret == -ERESTARTSYS)
		return ret;
	return ret ? 0 : -ETIMEDOUT;
}

void isp_frame_done_wakeup(void)
{
	frame_done_cnt++;
	frame_done_cond = 1;
	wake_up(&frame_done_wq);
}

static int isp_core_ops_g_ctrl(struct isp_core_tuning_driver *tuning, int vi, struct v4l2_control *ctrl)
{
	struct tx_isp_core_device *core = tuning_to_core(tuning);
	struct isp_core_tuning_controls *ctrls = &tuning->ctrls;
	struct tisp_wb_attr wb;
	struct tisp_ev_attr ev;
	union tuning_arg arg;
	unsigned int size = 0;	/* of the result behind the pointer, 0: the result is the value */
	int ret = 0;

	/* some of the functions leave a part of the result as it is */
	memset(&arg, 0, sizeof(arg));

	switch (ctrl->id) {
	case V4L2_CID_BRIGHTNESS:
		arg.value = ctrls->brightness;
		break;
	case V4L2_CID_CONTRAST:
		arg.value = ctrls->contrast;
		break;
	case V4L2_CID_SATURATION:
		arg.value = ctrls->saturation;
		break;
	case V4L2_CID_SHARPNESS:
		arg.value = ctrls->sharpness;
		break;
	case V4L2_CID_HFLIP:
		arg.value = ctrls->hflip;
		break;
	case V4L2_CID_VFLIP:
		arg.value = ctrls->vflip;
		break;
	case V4L2_CID_POWER_LINE_FREQUENCY:
		arg.value = ctrls->flicker;
		break;
	case V4L2_CID_COLORFX:
	case V4L2_CID_SCENE_MODE:
	case ISP_CTRL_RESERVED_167:
		arg.value = 0;
		break;
	case ISP_CTRL_HVFLIP:
		arg.value = isp_hvflip_mode(core);
		break;

	case ISP_CTRL_WB_STAT:
		tisp_g_wb_attr(vi, &wb);
		arg.value = (wb.stat[2] << 16) + (u16)wb.stat[3];
		break;
	case ISP_CTRL_WB_GOL_STAT:
		tisp_g_wb_attr(vi, &wb);
		arg.value = (wb.stat[0] << 16) + (u16)wb.stat[1];
		break;
	case ISP_CTRL_RGB_COEFFT:
		tisp_g_rgb_coefft(vi, arg.rgb_coefft);
		size = sizeof(arg.rgb_coefft);
		break;
	case ISP_CTRL_AWB_START:
		tisp_g_awb_start(vi, arg.words);
		size = 2 * sizeof(u32);
		break;
	case ISP_CTRL_AWB_ZONE:
		return isp_statis_get(vi, ctrl->value, tisp_g_wb_zone, 3 * TISP_ZONE_NUM, 3 * TISP_ZONE_NUM);
	case ISP_CTRL_AWB_CT:
		tisp_g_wb_ct(vi, &arg.value);
		size = sizeof(arg.value);
		break;
	case ISP_CTRL_AWB_CLUSTER:
		tisp_g_awb_cluster(vi, &arg.awb_cluster);
		size = sizeof(arg.awb_cluster);
		break;
	case ISP_CTRL_AWB_CT_TREND:
		tisp_g_awb_ct_trend(vi, &arg.awb_ct_trend);
		size = sizeof(arg.awb_ct_trend);
		break;

	case ISP_CTRL_AE_COMP:
		tisp_get_ae_comp(vi, arg.byte);
		break;
	case ISP_CTRL_AE_LUMA:
		tisp_get_ae_luma(vi, arg.byte);
		break;
	case ISP_CTRL_AE_ROI:
		return isp_zone_weight_get(vi, ctrl->value, tisp_g_aeroi_weight);
	case ISP_CTRL_AE_ZONE_WEIGHT:
		return isp_zone_weight_get(vi, ctrl->value, tisp_g_aezone_weight);
	case ISP_CTRL_EXPR:
		isp_expr_get(vi, &arg.expr);
		size = sizeof(arg.expr);
		break;
	case ISP_CTRL_EV:
		tisp_g_ev_attr(vi, &ev);
		memcpy(arg.words, &ev.ev, sizeof(arg.words));
		size = sizeof(arg.words);
		break;
	case ISP_CTRL_TOTAL_GAIN:
		tisp_g_ev_attr(vi, &ev);
		arg.value = ev.total_gain;
		break;
	case ISP_CTRL_MAX_AGAIN:
		tisp_g_ev_attr(vi, &ev);
		arg.value = ev.max_again_log2;
		break;
	case ISP_CTRL_MAX_ISP_DGAIN:
		tisp_g_ev_attr(vi, &ev);
		arg.value = ev.max_isp_dgain_log2;
		break;
	case ISP_CTRL_HIGHLIGHT_DEPRESS:
		ret = tisp_g_Hilightdepress(vi, &arg.value);
		if (ret)
			return ret;
		break;
	case ISP_CTRL_BACKLIGHT_COMP:
		ret = tisp_g_BacklightComp(vi, &arg.value);
		if (ret)
			return ret;
		break;
	case ISP_CTRL_AE_HIST:
		ret = isp_ae_hist_get(vi, &arg.ae_hist);
		if (ret)
			return ret;
		size = sizeof(arg.ae_hist);
		break;
	case ISP_CTRL_AE_HIST_ORIGIN:
		return isp_statis_get(vi, ctrl->value, isp_ae_hist_origin_get, sizeof(struct tisp_ae_statis),
				      sizeof(((struct tisp_ae_statis *)0)->hist));
	case ISP_CTRL_AE_MIN:
		ret = tisp_g_ae_min(vi, arg.words);
		if (ret)
			return ret;
		size = sizeof(arg.ae_min);
		break;
	case ISP_CTRL_AE_ZONE:
		return isp_statis_get(vi, ctrl->value, tisp_g_ae_zone,
				      TISP_ZONE_NUM * sizeof(u32), TISP_ZONE_NUM * sizeof(u32));
	case ISP_CTRL_AE_IT_MAX:
		tisp_g_ae_it_max(vi, &arg.value);
		break;
	case ISP_CTRL_AE_ATTR:
		tisp_get_ae_attr(vi, &arg.ae_ctrls);
		size = sizeof(arg.ae_ctrls);
		break;
	case ISP_CTRL_AE_STATE:
		tisp_get_ae_state(vi, arg.words);
		size = 3 * sizeof(u32);
		break;
	case ISP_CTRL_AE_AT_LIST:
		tisp_g_ae_at_list(vi, &arg.ae_at_list);
		size = sizeof(arg.ae_at_list);
		break;

	case ISP_CTRL_AF_ATTR:
		tisp_g_af_attr(vi, &arg.af);
		size = sizeof(arg.af);
		break;
	case ISP_CTRL_AF_METRIC:
		tisp_g_af_metric(vi, &arg.value);
		size = sizeof(arg.value);
		break;
	case ISP_CTRL_AF_WEIGHT:
		return isp_zone_weight_get(vi, ctrl->value, tisp_g_af_weight);
	case ISP_CTRL_AF_ZONE:
		return isp_statis_get(vi, ctrl->value, tisp_g_af_zone,
				      TISP_ZONE_NUM * sizeof(u32), TISP_ZONE_NUM * sizeof(u32));

	case ISP_CTRL_GAMMA:
		ret = tisp_g_Gamma(vi, arg.gamma);
		if (ret)
			return ret;
		size = sizeof(arg.gamma);
		break;
	case ISP_CTRL_CCM:
		tisp_g_ccm_attr(vi, &arg.ccm);
		size = sizeof(arg.ccm);
		break;
	case ISP_CTRL_CSC:
		tisp_get_csc_attr(vi, &arg.csc);
		size = sizeof(arg.csc);
		break;

	case ISP_CTRL_DEFOG_STRENGTH:
		tisp_get_defog_strength(vi, arg.byte);
		size = sizeof(u8);
		break;
	case ISP_CTRL_DPC_STRENGTH:
		tisp_g_dpc_strength(vi, &arg.value);
		break;
	case ISP_CTRL_DRC_STRENGTH:
		tisp_g_drc_strength(vi, &arg.value);
		break;
	case ISP_CTRL_NCU_INFO:
		size = 5 * sizeof(u32);
		break;
	case ISP_CTRL_BLC:
		tisp_get_blc_attr(vi, &arg);
		size = 3 * sizeof(u32);
		break;
	case ISP_CTRL_MASK:
		size = sizeof(arg.mask);
		break;

	case ISP_CTRL_SENSOR_ATTR:
		ret = isp_sensor_get(tuning, &arg.sensor);
		if (ret)
			return ret;
		size = sizeof(arg.sensor);
		break;
	case ISP_CTRL_FPS:
		arg.value = core->vin[vi].fps;
		break;
	case ISP_CTRL_DAY_NIGHT:
		arg.value = ctrls->day_night[vi] & 1;
		break;
	case ISP_CTRL_MODULE_CONTROL:
		tisp_g_module_control(vi, &arg.value);
		size = sizeof(arg.value);
		break;
	case ISP_CTRL_FCROP:
		tisp_g_fcrop_control(vi, &arg.fcrop);
		size = sizeof(arg.fcrop);
		break;
	/* of the blocks always the first; these return the size of what could not be copied */
	case ISP_CTRL_DRAW_BLOCK:
		tisp_g_draw_block_attr(vi, &arg.draw_block);
		return private_copy_to_user((void __user *)ctrl->value, &arg, sizeof(arg.draw_block));
	case ISP_CTRL_OSD:
		tisp_g_osd_attr(vi, &arg.osd);
		return private_copy_to_user((void __user *)ctrl->value, &arg, sizeof(arg.osd));
	case ISP_CTRL_OSD_BLOCK:
		tisp_g_osd_block_attr(vi, &arg.osd_block);
		return private_copy_to_user((void __user *)ctrl->value, &arg, sizeof(arg.osd_block));
	case ISP_CTRL_MASK_BLOCK:
		tisp_g_mscaler_mask_block_attr(vi, &arg.mask_block);
		return private_copy_to_user((void __user *)ctrl->value, &arg, sizeof(arg.mask_block));
	case ISP_CTRL_WAIT_FRAME:
		size = sizeof(arg.wait_frame);
		if (private_copy_from_user(&arg, (void __user *)ctrl->value, size))
			return -EFAULT;
		ret = isp_frame_done_wait(arg.wait_frame.timeout, &arg.wait_frame.count);
		break;

	/* the value stays as it is */
	case ISP_CTRL_RESERVED_00:
	case ISP_CTRL_RESERVED_01:
	case ISP_CTRL_RESERVED_03:
	case ISP_CTRL_RESERVED_06:
	case ISP_CTRL_RESERVED_07:
	case ISP_CTRL_RESERVED_20:
	case ISP_CTRL_RESERVED_21:
	case ISP_CTRL_RESERVED_22:
	case ISP_CTRL_RESERVED_2C:
	case ISP_CTRL_RESERVED_40:
	case ISP_CTRL_RESERVED_41:
	case ISP_CTRL_RESERVED_82:
	case ISP_CTRL_RESERVED_83:
	case ISP_CTRL_RESERVED_A0:
	case ISP_CTRL_RESERVED_A1:
	case ISP_CTRL_RESERVED_C0:
	case ISP_CTRL_RESERVED_C1:
	case ISP_CTRL_RESERVED_C2:
	case ISP_CTRL_RESERVED_120:
	case ISP_CTRL_RESERVED_160:
	case ISP_CTRL_RESERVED_161:
	case ISP_CTRL_RESERVED_169:
		return 0;
	default:
		return -1;
	}

	if (size)
		private_copy_to_user((void __user *)ctrl->value, &arg, size);
	else
		ctrl->value = arg.value;
	return ret;
}

/* ---------------------------------- node --------------------------------- */

/* V4L2's controls for the second sensor; the numbers are those of two other standard commands */
#define TX_ISP_G_CTRL_SEC	_IOWR('V', 29, struct v4l2_control)
#define TX_ISP_S_CTRL_SEC	_IOWR('V', 30, struct v4l2_control)

static long isp_core_tuning_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct isp_core_tuning_driver *tuning = file_to_tuning(file);
	struct isp_image_tuning_default_ctrl ctrl;
	void __user *user = (void __user *)arg;
	void *data = &ctrl;
	unsigned int size = sizeof(ctrl);
	bool waits;
	int ret;

	if (tuning->state != TUNING_OPENED)
		return -1;

	/* the standard commands have the control only, all others direction and sensor too */
	switch (cmd) {
	case VIDIOC_G_CTRL:
	case VIDIOC_S_CTRL:
	case TX_ISP_G_CTRL_SEC:
	case TX_ISP_S_CTRL_SEC:
		ctrl.dir = cmd == VIDIOC_G_CTRL || cmd == TX_ISP_G_CTRL_SEC ?
			   TX_ISP_PRIVATE_IOCTL_GET : TX_ISP_PRIVATE_IOCTL_SET;
		ctrl.vinum = cmd == TX_ISP_G_CTRL_SEC || cmd == TX_ISP_S_CTRL_SEC;
		data = &ctrl.control;
		size = sizeof(ctrl.control);
		break;
	}
	if (private_copy_from_user(data, user, size))
		return -EFAULT;
	if (!tisp_vi_valid(ctrl.vinum))		/* was not checked */
		return -EINVAL;

	/* it waits for a frame, and uses nothing that a stop frees */
	waits = ctrl.dir != TX_ISP_PRIVATE_IOCTL_SET && ctrl.control.id == ISP_CTRL_WAIT_FRAME;
	if (waits)
		tx_isp_entry_unlock();
	if (ctrl.dir == TX_ISP_PRIVATE_IOCTL_SET) {
		ret = isp_core_ops_s_ctrl(tuning, ctrl.vinum, &ctrl.control);
	} else {
		ret = isp_core_ops_g_ctrl(tuning, ctrl.vinum, &ctrl.control);
		if (waits)
			tx_isp_entry_lock();
		if (ret && ret != -ENOIOCTLCMD)
			return ret;
		if (private_copy_to_user(user, data, size))
			return -EFAULT;
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static long isp_core_tunning_unlocked_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	long ret;

	tx_isp_entry_lock();
	ret = isp_core_tuning_ioctl(file, cmd, arg);
	tx_isp_entry_unlock();
	return ret;
}

static int isp_core_tunning_open(struct inode *inode, struct file *file)
{
	struct isp_core_tuning_driver *tuning = file_to_tuning(file);

	tx_isp_entry_lock();
	if (tuning->state != TUNING_ACTIVE) {
		tx_isp_entry_unlock();
		return -1;
	}
	tisp_enable_tuning();
	frame_done_cnt = 0;
	tuning->state = TUNING_OPENED;
	tx_isp_entry_unlock();
	return 0;
}

static int isp_core_tunning_release(struct inode *inode, struct file *file)
{
	struct isp_core_tuning_driver *tuning = file_to_tuning(file);

	ISP_INFO("##### %s %d #####\n", __func__, __LINE__);
	tx_isp_entry_lock();
	tuning->state = TUNING_ACTIVE;
	tx_isp_entry_unlock();
	return 0;
}

static const struct file_operations isp_core_tunning_fops = {
	.owner		= THIS_MODULE,
	.open		= isp_core_tunning_open,
	.release	= isp_core_tunning_release,
	.unlocked_ioctl	= isp_core_tunning_unlocked_ioctl,
};

static int isp_core_tuning_event(struct isp_core_tuning_driver *tuning, unsigned int event, void *data)
{
	int vi;

	switch (event) {
	case TX_ISP_EVENT_ACTIVATE_MODULE:
		tuning->state = TUNING_ACTIVE;
		break;
	case TX_ISP_EVENT_SLAVE_MODULE:
		tuning->state = TUNING_SLAKED;
		break;
	case TX_ISP_EVENT_CORE_FRAME_DONE:
		/* with one sensor this calls isp_frame_done_wakeup(); here nobody does, and the wait always runs out */
		break;
	case TX_ISP_EVENT_CORE_DAY_NIGHT:
		vi = *(unsigned char *)data;
		tisp_day_or_night_s_ctrl(vi, tuning->ctrls.day_night[vi]);
		break;
	}
	return 0;
}

struct isp_core_tuning_driver *isp_core_tuning_init(struct tx_isp_subdev *parent)
{
	struct isp_core_tuning_driver *tuning = private_kmalloc(sizeof(*tuning), GFP_KERNEL);

	if (!tuning) {
		ISP_ERROR("Failed to allocate isp image tuning device\n");
		return NULL;
	}
	memset(tuning, 0, sizeof(*tuning));
	tuning->parent = parent;
	tuning->state = TUNING_SLAKED;
	tuning->fops = &isp_core_tunning_fops;
	tuning->event = isp_core_tuning_event;
	return tuning;
}

void isp_core_tuning_deinit(struct isp_core_tuning_driver *tuning)
{
	tisp_disable_tuning();
	private_kfree(tuning);
}
