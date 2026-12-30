/*
 * The tuning interface of the T21 ISP core: the controls that applications
 * set and get through the core's device node.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/videodev2.h>

#include "include/tx-isp-common.h"
#include "include/tx-isp-debug.h"
#include "include/tx-isp-device.h"
#include "tiziano-api.h"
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
	ISP_CTRL_WB			= 0x08000004,	/* (*) struct tuning_wb */
	ISP_CTRL_WB_STAT		= 0x08000005,	/* gains found: red << 16 | blue */
	ISP_CTRL_RESERVED_06		= 0x08000006,
	ISP_CTRL_RESERVED_07		= 0x08000007,
	ISP_CTRL_RESERVED_08		= 0x08000008,
	ISP_CTRL_WB_GOL_STAT		= 0x08000009,	/* the same over the whole picture */
	ISP_CTRL_RESERVED_20		= 0x08000020,
	ISP_CTRL_RESERVED_21		= 0x08000021,
	ISP_CTRL_RESERVED_22		= 0x08000022,
	ISP_CTRL_RESERVED_23		= 0x08000023,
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
	ISP_CTRL_AE_LUMA		= 0x08000031,
	ISP_CTRL_RESERVED_40		= 0x08000040,
	ISP_CTRL_RESERVED_41		= 0x08000041,
	ISP_CTRL_AF_ATTR		= 0x08000042,	/* (*) struct tisp_af_attr */
	ISP_CTRL_AF_METRIC		= 0x08000043,	
	ISP_CTRL_AF_WEIGHT		= 0x08000044,	/* (*) u8[225] */
	ISP_CTRL_RESERVED_60		= 0x08000060,
	ISP_CTRL_RESERVED_61		= 0x08000061,
	ISP_CTRL_RESERVED_80		= 0x08000080,
	ISP_CTRL_RESERVED_81		= 0x08000081,
	ISP_CTRL_RESERVED_82		= 0x08000082,
	ISP_CTRL_RESERVED_83		= 0x08000083,
	ISP_CTRL_NCU_INFO		= 0x08000084,	/* (*) struct tisp_ncu_info */
	ISP_CTRL_3DNS_RATIO		= 0x08000085,
	ISP_CTRL_RESERVED_A0		= 0x080000a0,
	ISP_CTRL_RESERVED_A1		= 0x080000a1,
	ISP_CTRL_DRC_STRENGTH		= 0x080000a2,
	ISP_CTRL_RESERVED_C0		= 0x080000c0,
	ISP_CTRL_RESERVED_C1		= 0x080000c1,
	ISP_CTRL_RESERVED_C2		= 0x080000c2,
	ISP_CTRL_FPS			= 0x080000e0,	/* numerator << 16 | denominator */
	ISP_CTRL_DAY_NIGHT		= 0x080000e1,
	ISP_CTRL_MODULE_CONTROL		= 0x080000e2,	/* (*) u32 */
	ISP_CTRL_EV_START		= 0x080000e3,
	ISP_CTRL_RESERVED_120		= 0x08000120,
	ISP_CTRL_RESERVED_140		= 0x08000140,
	ISP_CTRL_RESERVED_160		= 0x08000160,
	ISP_CTRL_RESERVED_161		= 0x08000161,
	ISP_CTRL_RESERVED_162		= 0x08000162,
	ISP_CTRL_RESERVED_163		= 0x08000163,
	ISP_CTRL_RESERVED_164		= 0x08000164,
	ISP_CTRL_RESERVED_165		= 0x08000165,
	ISP_CTRL_RESERVED_166		= 0x08000166,
	ISP_CTRL_RESERVED_167		= 0x08000167,
	ISP_CTRL_RESERVED_168		= 0x08000168,
	ISP_CTRL_RESERVED_169		= 0x08000169,
};

#define WB_MODE_MAX		9
#define ZONE_WEIGHT_MAX		8
#define GAMMA_NUM		129

struct tuning_wb {
	u32 mode;
	u16 rgain;
	u16 bgain;
};

struct tuning_expr {
	u32 manual;
	u32 unit;		/* 0 lines, 1 us */
	u16 time;
};

struct tuning_ae_hist {
	u8 nodes[4];
	u16 bins[5];
	u8 zone_hor;
	u8 zone_ver;
};

/* what a control's value may point to */
union tuning_arg {
	u32 value;
	u32 words[6];
	struct tuning_wb wb;
	struct tuning_expr expr;
	struct tuning_ae_hist ae_hist;
	struct tisp_ae_min ae_min;
	struct tisp_af_attr af;
	struct tisp_ncu_info ncu;
	u16 gamma[GAMMA_NUM];
	u8 weight[TISP_ZONE_NUM];
};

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

static int isp_expr_set(struct isp_core_tuning_driver *tuning, const struct tuning_expr *expr)
{
	struct tx_isp_core_device *core = tuning_to_core(tuning);
	/* automatic: the time of now, until the exposure control finds another */
	struct tisp_ae_attr attr = { .integration_time = tisp_ae_ctrls.integration_time };
	unsigned int line_us;

	if (expr->manual > 1) {
		ISP_WARNING("Err:%s,%d can not support this mode\n", __func__, __LINE__);
		return -1;
	}
	attr.manual = expr->manual;
	if (expr->manual) {
		switch (expr->unit) {
		case 0:
			attr.integration_time = expr->time;
			break;
		case 1:
			if (!core->vin.attr) {	/* no sensor: was not checked */
				ISP_WARNING("err: %s,%d no sensor\n", __func__, __LINE__);
				return -1;
			}
			line_us = core->vin.attr->one_line_expr_in_us;
			if (!line_us) {
				ISP_WARNING("err: %s,%d one_line_expr_in_us = 0\n", __func__, __LINE__);
				return -1;
			}
			attr.integration_time = expr->time / line_us;
			break;
		default:
			ISP_WARNING("Err:%s,%d can not support this unit\n", __func__, __LINE__);
			return -1;
		}
	}
	return tisp_s_ae_attr(attr);
}

static int isp_zone_weight_set(const u8 *weight, int (*set)(const u32 *weight))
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
		ret = set(buf);
	private_kfree(buf);
	return ret;
}

static int isp_af_attr_set(struct tisp_af_attr *attr)
{
	if (attr->vstart == 0)
		attr->vstart = 1;
	if (attr->hstart < 3)
		attr->hstart = 3;
	if (attr->cols < 5 || attr->cols > 15 || attr->rows < 5 || attr->rows > 15) {
		ISP_WARNING("%s:%d: node must be 5~15!!!\n", __func__, __LINE__);
		return -1;
	}
	tisp_s_af_attr(*attr);
	return 0;
}

/* only the borders between the bins can be set */
static noinline int isp_ae_hist_set(const struct tuning_ae_hist *arg)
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
	tisp_s_ae_hist(*hist);
	private_kfree(hist);
	return 0;
}

static int isp_wb_set(const struct tuning_wb *wb)
{
	struct tisp_wb_attr attr = {
		.mode = wb->mode,
		.rgain = wb->rgain,
		.bgain = wb->bgain,
	};

	if (wb->mode > WB_MODE_MAX) {
		ISP_WARNING("%s:%d::Can not support this mode!!!\n", __func__, __LINE__);
		return -1;
	}
	tisp_s_wb_attr(attr);
	return 0;
}

/* a function that tells its failure; the settings before it are kept */
static int isp_checked_set(u32 value, int (*set)(u32 value))
{
	int ret = set(value);

	if (ret)
		ISP_WARNING("%s:%d set control failed!!!\n", __func__, __LINE__);
	return ret;
}

static int isp_antiflick_set(u32 hz)
{
	return tisp_s_antiflick(hz);
}

static int isp_flicker_set(struct isp_core_tuning_driver *tuning, u32 value)
{
	static const u8 hz[] = { 0, 50, 60 };

	tuning->ctrls.flicker = value;
	return isp_checked_set(value < ARRAY_SIZE(hz) ? hz[value] : -EINVAL, isp_antiflick_set);
}

static int isp_fps_set(struct isp_core_tuning_driver *tuning, int fps)
{
	int ret;

	if (fps == tuning_to_core(tuning)->vin.fps)
		return 0;
	if (!tuning_to_core(tuning)->vin.attr) {	/* no sensor: was not checked */
		ISP_WARNING("Failed to set sensor fps=%u, no sensor\n", fps);
		return -1;
	}
	ret = tx_isp_call_subdev_notify(tuning->parent, TX_ISP_EVENT_SENSOR_FPS, &fps);
	if (ret) {
		ISP_WARNING("Failed to set sensor fps=%u, ret=%d\n", fps, ret);
		return ret;
	}
	tuning->ctrls.fps = fps;
	return tisp_set_fps(fps);
}

/* The firmware has the curve in words. */
static int isp_gamma_set(const u16 *gamma)
{
	u32 *lut = private_kmalloc(GAMMA_NUM * sizeof(*lut), GFP_KERNEL);
	int ret, i;

	if (!lut) {
		ISP_WARNING("Failed to allocate the gamma curve\n");
		return -1;
	}
	for (i = 0; i < GAMMA_NUM; i++)
		lut[i] = gamma[i];
	ret = tisp_s_Gamma(lut);
	if (ret)
		ISP_WARNING("%s:%d set control failed!!!\n", __func__, __LINE__);
	private_kfree(lut);
	return ret;
}

static int isp_ratio_set(u32 ratio, int (*set)(u32 ratio))
{
	int ret;

	if (ratio > 255) {
		ISP_WARNING("Ratio value overflow!!!\n");
		return -1;
	}
	ret = set(ratio);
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
		{ ISP_CTRL_WB,			sizeof(struct tuning_wb) },
		{ ISP_CTRL_AE_ROI,		TISP_ZONE_NUM },
		{ ISP_CTRL_EXPR,		sizeof(struct tuning_expr) },
		{ ISP_CTRL_GAMMA,		GAMMA_NUM * sizeof(u16) },
		{ ISP_CTRL_AE_ZONE_WEIGHT,	TISP_ZONE_NUM },
		{ ISP_CTRL_AE_HIST,		sizeof(struct tuning_ae_hist) },
		{ ISP_CTRL_AE_MIN,		sizeof(struct tisp_ae_min) },
		{ ISP_CTRL_AF_ATTR,		sizeof(struct tisp_af_attr) },
		{ ISP_CTRL_AF_WEIGHT,		TISP_ZONE_NUM },
		{ ISP_CTRL_MODULE_CONTROL,	sizeof(u32) },
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(arg); i++)
		if (arg[i].id == id)
			return arg[i].size;
	return 0;
}

static int isp_core_ops_s_ctrl(struct isp_core_tuning_driver *tuning, const struct v4l2_control *ctrl)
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
		if (core->vin.mbus.code != V4L2_MBUS_FMT_YUYV8_1X16) {
			ctrls->brightness = value & 0xff;
			tisp_set_brightness(value);
		}
		return 0;
	case V4L2_CID_CONTRAST:
		if (core->vin.mbus.code != V4L2_MBUS_FMT_YUYV8_1X16) {
			ctrls->contrast = value & 0xff;
			tisp_set_contrast(value);
		}
		return 0;
	case V4L2_CID_SATURATION:
		if (core->vin.mbus.code != V4L2_MBUS_FMT_YUYV8_1X16) {
			ctrls->saturation = value & 0xff;
			tisp_set_saturation(value);
		}
		return 0;
	case V4L2_CID_SHARPNESS:
		if (core->vin.mbus.code != V4L2_MBUS_FMT_YUYV8_1X16) {
			ctrls->sharpness = value & 0xff;
			tisp_set_sharpness(value);
		}
		return 0;
	case V4L2_CID_HFLIP:
		ctrls->hflip = value;
		if (core->hflip_state != value) {
			core->hflip_state = value;
			core->hflip_change = 1;
		}
		return 0;
	case V4L2_CID_VFLIP:
		ctrls->vflip = value;
		if (core->vflip_state != value) {
			core->vflip_state = value;
			core->vflip_change = 1;
		}
		return 0;
	case V4L2_CID_POWER_LINE_FREQUENCY:
		return isp_flicker_set(tuning, value);

	case ISP_CTRL_WB:
		return isp_wb_set(&arg.wb);

	case ISP_CTRL_AE_ROI:
		return isp_zone_weight_set(arg.weight, tisp_s_aeroi_weight);
	case ISP_CTRL_AE_ZONE_WEIGHT:
		return isp_zone_weight_set(arg.weight, tisp_s_aezone_weight);
	case ISP_CTRL_EXPR:
		return isp_expr_set(tuning, &arg.expr);
	case ISP_CTRL_MAX_AGAIN:
		tisp_s_max_again(value);
		return 0;
	case ISP_CTRL_MAX_ISP_DGAIN:
		tisp_s_max_isp_dgain(value);
		return 0;
	case ISP_CTRL_HIGHLIGHT_DEPRESS:
		return isp_checked_set(value, tisp_s_Hilightdepress);
	case ISP_CTRL_AE_HIST:
		return isp_ae_hist_set(&arg.ae_hist);
	case ISP_CTRL_AE_MIN:
		return tisp_s_ae_min(arg.ae_min);
	case ISP_CTRL_EV_START:
		tisp_s_ev_start(value);
		return 0;

	case ISP_CTRL_AF_ATTR:
		return isp_af_attr_set(&arg.af);
	case ISP_CTRL_AF_WEIGHT:
		return isp_zone_weight_set(arg.weight, tisp_s_af_weight);

	case ISP_CTRL_GAMMA:
		return isp_gamma_set(arg.gamma);

	case ISP_CTRL_DRC_STRENGTH:
		return isp_checked_set(value, tisp_s_drc_strength);
	case ISP_CTRL_3DNS_RATIO:
		return isp_ratio_set(value, tisp_s_3dns_ratio);

	case ISP_CTRL_FPS:
		return isp_fps_set(tuning, value);
	case ISP_CTRL_DAY_NIGHT:
		if (value != ctrls->day_night) {
			ctrls->day_night = value;
			core->isp_daynight_switch = 1;
		}
		return 0;
	case ISP_CTRL_MODULE_CONTROL:
		tisp_s_module_control(arg.value);
		return 0;

	/* accepted, but without an effect */
	case V4L2_CID_COLORFX:
	case V4L2_CID_AUTO_N_PRESET_WHITE_BALANCE:
	case V4L2_CID_SCENE_MODE:
	case ISP_CTRL_RESERVED_01:
	case ISP_CTRL_RESERVED_02:
	case ISP_CTRL_RESERVED_06:
	case ISP_CTRL_RESERVED_07:
	case ISP_CTRL_RESERVED_08:
	case ISP_CTRL_RESERVED_22:
	case ISP_CTRL_RESERVED_23:
	case ISP_CTRL_RESERVED_2C:
	case ISP_CTRL_RESERVED_60:
	case ISP_CTRL_RESERVED_61:
	case ISP_CTRL_RESERVED_80:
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
	case ISP_CTRL_RESERVED_164:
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

/* the zones' luma, too large for the stack */
static int isp_ae_zone_get(u32 user)
{
	u32 *zone = private_kmalloc(TISP_ZONE_NUM * sizeof(*zone), GFP_KERNEL);

	if (!zone) {
		ISP_WARNING("Failed to allocate the AE zones\n");
		return -1;
	}
	memset(zone, 0, TISP_ZONE_NUM * sizeof(*zone));
	tisp_g_ae_zone(zone);
	private_copy_to_user((void __user *)user, zone, TISP_ZONE_NUM * sizeof(*zone));
	private_kfree(zone);
	return 0;
}

static int isp_gamma_get(u16 *gamma)
{
	u32 *lut = private_kmalloc(GAMMA_NUM * sizeof(*lut), GFP_KERNEL);
	int ret, i;

	if (!lut) {
		ISP_WARNING("Failed to allocate the gamma curve\n");
		return -1;
	}
	ret = tisp_g_Gamma(lut);
	for (i = 0; i < GAMMA_NUM; i++)
		gamma[i] = lut[i];
	private_kfree(lut);
	return ret;
}

static int isp_zone_weight_get(u32 user, int (*get)(u32 *weight))
{
	u8 weight[TISP_ZONE_NUM];
	u32 *buf;
	int ret, i;

	buf = private_kmalloc(TISP_ZONE_NUM * sizeof(*buf), GFP_KERNEL);
	if (!buf) {
		ISP_WARNING("Failed to allocate the zone weights\n");
		return -1;
	}
	ret = get(buf);
	if (!ret) {
		for (i = 0; i < TISP_ZONE_NUM; i++)
			weight[i] = buf[i];
		private_copy_to_user((void __user *)user, weight, sizeof(weight));
	}
	private_kfree(buf);
	return ret;
}

static int isp_ae_hist_get(struct tuning_ae_hist *out)
{
	struct tisp_ae_statis *hist = private_kmalloc(sizeof(*hist), GFP_KERNEL);
	int i;

	if (!hist) {
		ISP_WARNING("Failed to allocate the AE histogram\n");
		return -1;
	}
	tisp_g_ae_hist(hist);
	for (i = 0; i < ARRAY_SIZE(out->nodes); i++)
		out->nodes[i] = hist->hist_nodes[i];
	for (i = 0; i < ARRAY_SIZE(out->bins); i++)
		out->bins[i] = hist->hist_5bin[i];
	out->zone_hor = hist->zone_hor;
	out->zone_ver = hist->zone_ver;
	private_kfree(hist);
	return 0;
}

static int isp_wb_get(struct tuning_wb *wb)
{
	struct tisp_wb_attr attr;

	tisp_g_wb_attr(&attr);
	if (attr.mode > WB_MODE_MAX) {
		ISP_WARNING("%s:%d: Can not support this mode!!!\n", __func__, __LINE__);
		return -1;
	}
	wb->mode = attr.mode;
	wb->rgain = attr.rgain;
	wb->bgain = attr.bgain;
	return 0;
}

static int isp_core_ops_g_ctrl(struct isp_core_tuning_driver *tuning, struct v4l2_control *ctrl)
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

	case ISP_CTRL_WB:
		ret = isp_wb_get(&arg.wb);
		if (ret)
			return ret;
		size = sizeof(arg.wb);
		break;
	case ISP_CTRL_WB_STAT:
		tisp_g_wb_attr(&wb);
		arg.value = (wb.stat[2] << 16) + (u16)wb.stat[3];
		break;
	case ISP_CTRL_WB_GOL_STAT:
		tisp_g_wb_attr(&wb);
		arg.value = (wb.stat[0] << 16) + (u16)wb.stat[1];
		break;

	case ISP_CTRL_AE_LUMA:
		tisp_g_ae_luma((u8 *)&arg.value);
		break;
	case ISP_CTRL_AE_ROI:
		return isp_zone_weight_get(ctrl->value, tisp_g_aeroi_weight);
	case ISP_CTRL_AE_ZONE_WEIGHT:
		return isp_zone_weight_get(ctrl->value, tisp_g_aezone_weight);
	case ISP_CTRL_EV:
		tisp_g_ev_attr(&ev);
		memcpy(arg.words, &ev.ev, sizeof(arg.words));
		size = sizeof(arg.words);
		break;
	case ISP_CTRL_TOTAL_GAIN:
		tisp_g_ev_attr(&ev);
		arg.value = ev.total_gain;
		break;
	case ISP_CTRL_MAX_AGAIN:
		tisp_g_ev_attr(&ev);
		arg.value = ev.max_again_log2;
		break;
	case ISP_CTRL_MAX_ISP_DGAIN:
		tisp_g_ev_attr(&ev);
		arg.value = ev.max_isp_dgain_log2;
		break;
	case ISP_CTRL_HIGHLIGHT_DEPRESS:
		ret = tisp_g_Hilightdepress(&arg.value);
		if (ret)
			return ret;
		break;
	case ISP_CTRL_AE_HIST:
		ret = isp_ae_hist_get(&arg.ae_hist);
		if (ret)
			return ret;
		size = sizeof(arg.ae_hist);
		break;
	case ISP_CTRL_AE_MIN:
		ret = tisp_g_ae_min(arg.words);
		if (ret)
			return ret;
		size = sizeof(arg.ae_min);
		break;
	case ISP_CTRL_AE_ZONE:
		return isp_ae_zone_get(ctrl->value);

	case ISP_CTRL_AF_ATTR:
		tisp_g_af_attr(&arg.af);
		size = sizeof(arg.af);
		break;
	case ISP_CTRL_AF_METRIC:
		if (tisp_g_af_metric(&arg.value)) {
			ISP_WARNING("%s:%d set control failed!!!\n", __func__, __LINE__);
			return 0;
		}
		break;
	case ISP_CTRL_AF_WEIGHT:
		return isp_zone_weight_get(ctrl->value, tisp_g_af_weight);

	case ISP_CTRL_GAMMA:
		ret = isp_gamma_get(arg.gamma);
		if (ret)
			return ret;
		size = sizeof(arg.gamma);
		break;

	case ISP_CTRL_DRC_STRENGTH:
		ret = tisp_g_drc_strength(&arg.value);
		if (ret)
			return ret;
		break;
	case ISP_CTRL_NCU_INFO:
		tisp_g_ncuinfo(&arg.ncu);
		size = sizeof(arg.ncu);
		break;

	case ISP_CTRL_FPS:
		arg.value = core->vin.fps;
		break;
	case ISP_CTRL_DAY_NIGHT:
		arg.value = ctrls->day_night;
		break;
	case ISP_CTRL_MODULE_CONTROL:
		tisp_g_module_control(&arg.value);
		size = sizeof(arg.value);
		break;

	/* the value stays as it is */
	case ISP_CTRL_RESERVED_00:
	case ISP_CTRL_RESERVED_01:
	case ISP_CTRL_RESERVED_03:
	case ISP_CTRL_RESERVED_06:
	case ISP_CTRL_RESERVED_07:
	case ISP_CTRL_RESERVED_08:
	case ISP_CTRL_RESERVED_20:
	case ISP_CTRL_RESERVED_21:
	case ISP_CTRL_RESERVED_22:
	case ISP_CTRL_RESERVED_23:
	case ISP_CTRL_EXPR:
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
	case ISP_CTRL_RESERVED_162:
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

static long isp_core_tuning_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct isp_core_tuning_driver *tuning = file_to_tuning(file);
	struct isp_image_tuning_default_ctrl ctrl;
	void __user *user = (void __user *)arg;
	void *data = &ctrl;
	unsigned int size = sizeof(ctrl);
	int ret;

	if (tuning->state != TUNING_OPENED)
		return -1;

	/* the standard commands have the control only, all others start with the direction */
	if (cmd == VIDIOC_G_CTRL || cmd == VIDIOC_S_CTRL) {
		ctrl.dir = cmd == VIDIOC_G_CTRL ? TX_ISP_PRIVATE_IOCTL_GET : TX_ISP_PRIVATE_IOCTL_SET;
		data = &ctrl.control;
		size = sizeof(ctrl.control);
	}
	if (private_copy_from_user(data, user, size))
		return -EFAULT;

	if (ctrl.dir == TX_ISP_PRIVATE_IOCTL_SET) {
		ret = isp_core_ops_s_ctrl(tuning, &ctrl.control);
	} else {
		ret = isp_core_ops_g_ctrl(tuning, &ctrl.control);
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
	switch (event) {
	case TX_ISP_EVENT_ACTIVATE_MODULE:
		tuning->state = TUNING_ACTIVE;
		break;
	case TX_ISP_EVENT_SLAVE_MODULE:
		tuning->state = TUNING_SLAKED;
		break;
	case TX_ISP_EVENT_CORE_DAY_NIGHT:
		tisp_day_or_night_s_ctrl(tuning->ctrls.day_night);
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
	private_kfree(tuning);
}
