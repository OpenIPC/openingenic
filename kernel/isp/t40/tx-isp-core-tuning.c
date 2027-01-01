/*
 * The tuning interface of the T40 ISP core: the controls that applications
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
 * pointer to it, but for the frame rate and, to get it, day or night.
 */
enum isp_core_control {
	ISP_CTRL_STATIS_CONFIG		= 0x08000000,	/* struct tisp_statis_config */
	ISP_CTRL_AWB			= 0x08000010,	/* struct tisp_wb_attr */
	ISP_CTRL_AWB_STATIS		= 0x08000011,	/* the zones; only get */
	ISP_CTRL_AWB_WEIGHT		= 0x08000012,	/* u8[225] */
	ISP_CTRL_AWB_GLOBAL_STATIS	= 0x08000013,	/* struct tisp_wb_global_statis; only get */
	ISP_CTRL_AWB_FACE		= 0x08000014,	/* struct tisp_face_attr */
	ISP_CTRL_AE_WEIGHT		= 0x08000021,	/* struct tisp_ae_weight_attr */
	ISP_CTRL_AE_STATIS		= 0x08000022,	/* the zones and histograms; only get */
	ISP_CTRL_AE_EXPOSURE		= 0x08000023,	/* struct tisp_ae_exprinfo */
	ISP_CTRL_AE_SCENCE		= 0x08000024,	/* struct tisp_ae_scence_attr */
	ISP_CTRL_GAMMA			= 0x08000025,	/* struct tisp_gamma_attr */
	ISP_CTRL_ANTIFLICKER		= 0x08000026,	/* struct tisp_antiflick_attr */
	ISP_CTRL_AF_STATIS		= 0x08000031,	/* the zones; only get */
	ISP_CTRL_AF_WEIGHT		= 0x08000032,	/* u8[225] */
	ISP_CTRL_SENSOR			= 0x08000033,	/* struct tuning_sensor; only get */
	ISP_CTRL_AF_METRIC		= 0x08000034,	/* struct tisp_af_metric; only get */
	ISP_CTRL_AE_FACE		= 0x08000035,	/* struct tisp_face_attr */
	ISP_CTRL_WDR_OUTPUT		= 0x08000054,	/* u32 */
	ISP_CTRL_FPS			= 0x08000070,	/* numerator << 16 | denominator */
	ISP_CTRL_DAY_NIGHT		= 0x08000071,	/* u32 */
	ISP_CTRL_MODULE_CONTROL		= 0x08000072,	/* u32: the modules that are bypassed */
	ISP_CTRL_HVFLIP			= 0x08000073,	/* u32; only set */
	ISP_CTRL_MASK			= 0x08000074,	/* struct tisp_mask_attr */
	ISP_CTRL_AUTOZOOM		= 0x08000077,	/* struct tisp_autozoom */
	ISP_CTRL_CCM			= 0x08000080,	/* struct tisp_matrix_attr */
	ISP_CTRL_HUE			= 0x08000081,	/* u8, as the next four; only set */
	ISP_CTRL_WAIT_FRAME		= 0x08000091,	/* struct tuning_wait_frame; only get */
	ISP_CTRL_BRIGHTNESS		= 0x08000092,
	ISP_CTRL_SHARPNESS		= 0x08000093,
	ISP_CTRL_SATURATION		= 0x08000094,
	ISP_CTRL_CONTRAST		= 0x08000095,
	ISP_CTRL_CSC			= 0x08000096,	/* struct tuning_csc */
	ISP_CTRL_HLDC			= 0x08000097,	/* struct tisp_hldc_attr */
	ISP_CTRL_FIXED_CONTRAST		= 0x08000098,	/* struct tisp_fixed_contrast; only set */
	ISP_CTRL_DRAW			= 0x080000a0,	/* struct tisp_draw_attr */
	ISP_CTRL_OSD			= 0x080000a1,	/* struct tisp_osd_attr */
	ISP_CTRL_OSD_SINGLE		= 0x080000a2,	/* struct tisp_osd_single_attr */
	ISP_CTRL_MODULE_RATIO		= 0x080000a4,	/* struct tisp_module_ratio */
	ISP_CTRL_SWITCH_BIN		= 0x080000a5,	/* struct tisp_bin_switch; only set */
	ISP_CTRL_SCALER_LEVEL		= 0x080000a6,	/* struct tisp_scaler_level; only set */
};

#define AE_STATIS_SIZE		1934
#define AWB_STATIS_SIZE		(TISP_ZONE_NUM * 12)
#define AF_STATIS_SIZE		(TISP_ZONE_NUM * 24)

#define MODULE_BYPASS_HLDC	(1 << 20)	/* of ISP_CTRL_MODULE_CONTROL */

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

struct tuning_csc {
	struct tisp_csc_attr attr;
};

/* what a control's value points to */
union tuning_arg {
	u32 value;
	u8 byte;
	u8 weight[TISP_ZONE_NUM];
	struct tuning_sensor sensor;
	struct tuning_wait_frame wait_frame;
	struct tuning_csc csc;
	struct tisp_statis_config statis_config;
	struct tisp_wb_attr awb;
	struct tisp_wb_global_statis awb_global;
	struct tisp_face_attr face;
	struct tisp_ae_weight_attr ae_weight;
	struct tisp_ae_exprinfo exposure;
	struct tisp_ae_scence_attr scence;
	struct tisp_gamma_attr gamma;
	struct tisp_antiflick_attr antiflicker;
	struct tisp_af_metric af_metric;
	struct tisp_mask_attr mask;
	struct tisp_autozoom autozoom;
	struct tisp_matrix_attr ccm;
	struct tisp_hldc_attr hldc;
	struct tisp_fixed_contrast fixed_contrast;
	struct tisp_draw_attr draw;
	struct tisp_osd_attr osd;
	struct tisp_osd_single_attr osd_single;
	struct tisp_module_ratio ratio;
	struct tisp_bin_switch bin;
	struct tisp_scaler_level scaler_level;
};

/* for isp_frame_done_wait(): of the first sensor, and of the others */
DECLARE_WAIT_QUEUE_HEAD(frame_done_wq);
DECLARE_WAIT_QUEUE_HEAD(frame_done_wq_sec);
volatile int frame_done_cond;
volatile int frame_done_cond_sec;
u64 frame_done_cnt[TUNING_VIN_NUM];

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
#define SET_GET(id, type)	{ id, sizeof(type), sizeof(type) }
#define SET(id, type)		{ id, sizeof(type), 0 }
#define GET(id, type)		{ id, 0, sizeof(type) }
		SET_GET(ISP_CTRL_STATIS_CONFIG,		struct tisp_statis_config),
		SET_GET(ISP_CTRL_AWB,			struct tisp_wb_attr),
		GET(ISP_CTRL_AWB_STATIS,		u8[AWB_STATIS_SIZE]),
		SET_GET(ISP_CTRL_AWB_WEIGHT,		u8[TISP_ZONE_NUM]),
		GET(ISP_CTRL_AWB_GLOBAL_STATIS,		struct tisp_wb_global_statis),
		SET_GET(ISP_CTRL_AWB_FACE,		struct tisp_face_attr),
		SET_GET(ISP_CTRL_AE_WEIGHT,		struct tisp_ae_weight_attr),
		GET(ISP_CTRL_AE_STATIS,			u8[AE_STATIS_SIZE]),
		SET_GET(ISP_CTRL_AE_EXPOSURE,		struct tisp_ae_exprinfo),
		SET_GET(ISP_CTRL_AE_SCENCE,		struct tisp_ae_scence_attr),
		SET_GET(ISP_CTRL_GAMMA,			struct tisp_gamma_attr),
		SET_GET(ISP_CTRL_ANTIFLICKER,		struct tisp_antiflick_attr),
		GET(ISP_CTRL_AF_STATIS,			u8[AF_STATIS_SIZE]),
		SET_GET(ISP_CTRL_AF_WEIGHT,		u8[TISP_ZONE_NUM]),
		GET(ISP_CTRL_SENSOR,			struct tuning_sensor),
		GET(ISP_CTRL_AF_METRIC,			struct tisp_af_metric),
		SET_GET(ISP_CTRL_AE_FACE,		struct tisp_face_attr),
		SET_GET(ISP_CTRL_WDR_OUTPUT,		u32),
		SET(ISP_CTRL_DAY_NIGHT,			u32),
		SET_GET(ISP_CTRL_MODULE_CONTROL,	u32),
		SET(ISP_CTRL_HVFLIP,			u32),
		SET_GET(ISP_CTRL_MASK,			struct tisp_mask_attr),
		SET_GET(ISP_CTRL_AUTOZOOM,		struct tisp_autozoom),
		SET_GET(ISP_CTRL_CCM,			struct tisp_matrix_attr),
		SET(ISP_CTRL_HUE,			u8),
		GET(ISP_CTRL_WAIT_FRAME,		struct tuning_wait_frame),
		SET(ISP_CTRL_BRIGHTNESS,		u8),
		SET(ISP_CTRL_SHARPNESS,			u8),
		SET(ISP_CTRL_SATURATION,		u8),
		SET(ISP_CTRL_CONTRAST,			u8),
		SET_GET(ISP_CTRL_CSC,			struct tuning_csc),
		SET_GET(ISP_CTRL_HLDC,			struct tisp_hldc_attr),
		SET(ISP_CTRL_FIXED_CONTRAST,		struct tisp_fixed_contrast),
		SET_GET(ISP_CTRL_DRAW,			struct tisp_draw_attr),
		SET_GET(ISP_CTRL_OSD,			struct tisp_osd_attr),
		SET_GET(ISP_CTRL_OSD_SINGLE,		struct tisp_osd_single_attr),
		SET_GET(ISP_CTRL_MODULE_RATIO,		struct tisp_module_ratio),
		SET(ISP_CTRL_SWITCH_BIN,		struct tisp_bin_switch),
		SET(ISP_CTRL_SCALER_LEVEL,		struct tisp_scaler_level),
#undef SET_GET
#undef SET
#undef GET
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(arg); i++)
		if (arg[i].id == id)
			return get ? arg[i].get : arg[i].set;
	return 0;
}

/*
 * What the firmware must have for a control, see tisp_hold().  Without it the
 * control returns -EPERM; the original goes through a null pointer, or reads
 * and writes memory that was freed when the sensor stopped.  The tuning
 * attributes are missing when all sensors have stopped since the device was
 * opened, also if one runs again.  A control that is not here needs nothing.
 */
static u32 tuning_need(u32 id, bool get)
{
	static const struct {
		u32 id;
		u32 set;
		u32 get;
	} need[] = {
#define NEED(block)	(TOP_BYPASS_##block)
#define T		TISP_NEED_TUNING
		{ ISP_CTRL_STATIS_CONFIG,	T,			T },
		{ ISP_CTRL_AWB,			NEED(AWB) | T,		NEED(AWB) | T },
		{ ISP_CTRL_AWB_STATIS,		0,			NEED(AWB) },
		{ ISP_CTRL_AWB_WEIGHT,		NEED(AWB),		NEED(AWB) },
		{ ISP_CTRL_AWB_GLOBAL_STATIS,	0,			NEED(AWB) },
		{ ISP_CTRL_AE_WEIGHT,		TISP_NEED_AE | T,	TISP_NEED_AE | T },
		{ ISP_CTRL_AE_STATIS,		0,			TISP_NEED_AE | T },
		{ ISP_CTRL_AE_EXPOSURE,		TISP_NEED_AE | T,	T },
		{ ISP_CTRL_AE_SCENCE,		TISP_NEED_AE,		TISP_NEED_AE },
		{ ISP_CTRL_AE_FACE,		TISP_NEED_AE,		0 },
		{ ISP_CTRL_AF_WEIGHT,		TISP_NEED_AF,		TISP_NEED_FW },
		{ ISP_CTRL_AF_METRIC,		0,			TISP_NEED_AF },
		{ ISP_CTRL_GAMMA,		NEED(GAMMA),		NEED(GAMMA) },
		{ ISP_CTRL_WDR_OUTPUT,		NEED(WDR),		NEED(WDR) },
		{ ISP_CTRL_MODULE_CONTROL,	TISP_NEED_FW,		0 },
		{ ISP_CTRL_CCM,			NEED(CCM),		0 },
		{ ISP_CTRL_HUE,			NEED(BCSH) | T,		0 },
		{ ISP_CTRL_BRIGHTNESS,		NEED(BCSH) | T,		0 },
		{ ISP_CTRL_SATURATION,		NEED(BCSH) | T,		0 },
		{ ISP_CTRL_CONTRAST,		NEED(BCSH) | T,		0 },
		{ ISP_CTRL_CSC,			NEED(BCSH),		0 },
		{ ISP_CTRL_FIXED_CONTRAST,	NEED(BCSH),		0 },
		{ ISP_CTRL_SHARPNESS,		NEED(DMSC) | T,		0 },
		{ ISP_CTRL_HLDC,		NEED(HLDC),		0 },
		{ ISP_CTRL_MODULE_RATIO,	TISP_NEED_FW | T,	T },
#undef T
#undef NEED
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(need); i++)
		if (need[i].id == id)
			return get ? need[i].get : need[i].set;
	return 0;
}

/* --------------------------------- set ---------------------------------- */

static int isp_fps_hold(int vinum, struct isp_core_tuning_driver *tuning)
{
	if (tisp_hold(vinum, TISP_NEED_FW | TISP_NEED_TUNING))
		return -EPERM;
	if (tuning_to_core(tuning)->vin[vinum].attr)
		return 0;
	tisp_life_unlock();
	return -EPERM;
}

static int isp_fps_set(int vinum, struct isp_core_tuning_driver *tuning, unsigned int fps)
{
	struct tx_isp_sensor_value value = { .vinum = vinum, .value = fps };
	int ret;

	if (fps == tuning_to_core(tuning)->vin[vinum].fps)
		return 0;
	/* what tisp_set_fps() needs, and the sensor; was not checked */
	if (isp_fps_hold(vinum, tuning))
		return -EPERM;
	tisp_life_unlock();		/* the sensor's driver calls the core's */
	ret = tx_isp_call_subdev_notify(tuning->parent, TX_ISP_EVENT_SENSOR_FPS, &value);
	if (ret) {
		ISP_WARNING("Failed to set sensor fps=%u, ret=%d\n", fps, ret);
		return ret;
	}
	if (isp_fps_hold(vinum, tuning))
		return -EPERM;
	tisp_set_fps(vinum, fps);
	tuning->ctrls[vinum].fps = fps;
	tisp_life_unlock();
	return 0;
}

/* The core driver has the sensor flip after a frame.  Bit 0 is horizontal, bit 1 vertical. */
static void isp_sensor_hvflip_set(struct tx_isp_core_device *core, int vinum, u32 mode)
{
	struct tx_isp_i2c_msg *msg = &core->i2c_msgs[vinum][TX_ISP_I2C_SET_VFLIP];

	msg->value = mode;
	smp_wmb();
	msg->flag = 1;
}

/*
 * 1..3: the ISP flips, 4..6: the sensor does, 7 and 8: each in one direction,
 * the ISP horizontally or vertically.
 */
static int isp_hvflip_set(int vinum, struct isp_core_tuning_driver *tuning, u32 mode)
{
	struct tx_isp_core_device *core = tuning_to_core(tuning);
	unsigned int shvflip = core->vin[vinum].shvflip;

	if (mode >= 4 && mode <= 8 && shvflip != 1) {
		tuning->ctrls[vinum].hvflip = 0;
		ISP_WARNING("[%s:%d] The Sensor does not support the mirror and flip mode, shvflip:%d!!\n",
			    __func__, __LINE__, shvflip);
		return -1;
	}

	switch (mode) {
	case 0:
		tisp_hv_flip_enable(vinum, 0);
		isp_sensor_hvflip_set(core, vinum, 0);
		break;
	case 1:
	case 2:
	case 3:
		tisp_hv_flip_enable(vinum, mode);
		if (shvflip == 1)
			isp_sensor_hvflip_set(core, vinum, 0);
		break;
	case 4:
	case 5:
	case 6:
		tisp_hv_flip_enable(vinum, 0);
		isp_sensor_hvflip_set(core, vinum, mode - 3);
		break;
	case 7:
	case 8:
		tisp_hv_flip_enable(vinum, mode - 6);
		isp_sensor_hvflip_set(core, vinum, mode == 7 ? 2 : 1);
		break;
	default:
		ISP_WARNING("[%s:%d] This mode is not supported!\n", __func__, __LINE__);
		break;
	}
	tuning->ctrls[vinum].hvflip = mode;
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
	if (!tisp_has(vinum, TISP_NEED_FW | TISP_NEED_TUNING))		/* was not checked */
		return -EPERM;
	ret = tisp_switch_bin(vinum, bin);
	core->isp_daynight_switch[vinum] = 1;
	if (ret)
		ISP_WARNING("[ %s:%d ] switch bin failed!!!\n", __func__, __LINE__);
	return ret;
}

static int isp_hldc_set(int vinum, struct tx_isp_core_device *core, struct tisp_hldc_attr *hldc)
{
	u32 bypass;

	hldc->width = core->vin[vinum].vi_max_width;
	hldc->height = core->vin[vinum].vi_max_height;
	tisp_s_hldc_attr(vinum, hldc);
	tisp_g_module_control(vinum, &bypass);
	return tisp_s_module_control(vinum, bypass & ~MODULE_BYPASS_HLDC);
}

static int tx_isp_core_ops_s_ctrl(int vinum, struct isp_core_tuning_driver *tuning,
				  const struct tisp_control *ctrl)
{
	struct tx_isp_core_device *core = tuning_to_core(tuning);
	struct isp_core_tuning_controls *ctrls = &tuning->ctrls[vinum];
	unsigned int size = tuning_arg_size(ctrl->id, false);
	union tuning_arg *arg;
	int ret = 0;

	if (ctrl->id == ISP_CTRL_FPS)
		return isp_fps_set(vinum, tuning, ctrl->value);
	if (!size)
		return -1;

	arg = private_kmalloc(sizeof(*arg), GFP_KERNEL);
	if (!arg)
		return -ENOMEM;
	memset(arg, 0, sizeof(*arg));
	/* what a failed copy leaves is the result, but for a few controls */
	ret = private_copy_from_user(arg, (void __user *)ctrl->value, size);
	if (ret) {
		ISP_ERROR("[ %s:%d ] copy error!!!\n", __func__, __LINE__);
		if (ctrl->id == ISP_CTRL_MASK)
			ret = 0;
		if (ctrl->id != ISP_CTRL_WDR_OUTPUT && ctrl->id != ISP_CTRL_SCALER_LEVEL) {
			private_kfree(arg);
			return ret;
		}
		ret = 0;	/* these two go on with what they got */
	}

	/* also against a stop on another CPU meanwhile */
	ret = tisp_hold(vinum, tuning_need(ctrl->id, false));
	if (ret)
		goto exit;
	switch (ctrl->id) {
	case ISP_CTRL_CONTRAST:
		tisp_set_contrast(vinum, arg->byte);
		ctrls->contrast = arg->byte;
		break;
	case ISP_CTRL_SATURATION:
		tisp_set_saturation(vinum, arg->byte);
		ctrls->saturation = arg->byte;
		break;
	case ISP_CTRL_BRIGHTNESS:
		tisp_set_brightness(vinum, arg->byte);
		ctrls->brightness = arg->byte;
		break;
	case ISP_CTRL_SHARPNESS:
		tisp_set_sharpness(vinum, arg->byte);
		ctrls->sharpness = arg->byte;
		break;
	case ISP_CTRL_HUE:
		tisp_set_bcsh_hue(vinum, arg->byte);
		ctrls->hue = arg->byte;
		break;
	case ISP_CTRL_FIXED_CONTRAST:
		ret = tisp_s_fixed_contrast_attr(vinum, &arg->fixed_contrast);
		break;
	case ISP_CTRL_CSC:
		ret = tisp_set_csc_attr(vinum, &arg->csc.attr);
		break;
	case ISP_CTRL_CCM:
		ret = tisp_s_ccm_attr(vinum, &arg->ccm);
		break;
	case ISP_CTRL_GAMMA:
		ret = tisp_s_Gamma(vinum, &arg->gamma);
		break;

	case ISP_CTRL_STATIS_CONFIG:
		tisp_s_statis_config_attr(vinum, &arg->statis_config);
		break;
	case ISP_CTRL_AE_EXPOSURE:
		tisp_s_ae_exprinfo_attr(vinum, &arg->exposure);
		break;
	case ISP_CTRL_AE_WEIGHT:
		tisp_s_ae_weight_attr(vinum, &arg->ae_weight);
		break;
	case ISP_CTRL_AE_SCENCE:
		tisp_s_ae_scence_attr(vinum, &arg->scence);
		break;
	case ISP_CTRL_AE_FACE:
		ret = tisp_ae_face_set(vinum, &arg->face);
		break;
	case ISP_CTRL_ANTIFLICKER:
		ret = tisp_s_antiflick(vinum, &arg->antiflicker, ctrls->day_night);
		break;
	case ISP_CTRL_AWB:
		tisp_s_awb_attr(vinum, &arg->awb);
		break;
	case ISP_CTRL_AWB_WEIGHT:
		tisp_s_awb_weight_attr(vinum, arg->weight);
		break;
	case ISP_CTRL_AWB_FACE:
		ret = tisp_awb_face_set(vinum, &arg->face);
		break;
	case ISP_CTRL_AF_WEIGHT:
		tisp_s_af_weight_attr(vinum, arg->weight);
		break;

	case ISP_CTRL_WDR_OUTPUT:
		tisp_set_wdr_output_mode(vinum, &arg->value);
		break;
	case ISP_CTRL_DAY_NIGHT:
		isp_day_night_set(vinum, tuning, arg->value);
		break;
	case ISP_CTRL_MODULE_CONTROL:
		ret = tisp_s_module_control(vinum, arg->value);
		break;
	case ISP_CTRL_MODULE_RATIO:
		ret = tisp_s_module_ratio_attr(vinum, &arg->ratio);
		break;
	case ISP_CTRL_SWITCH_BIN:
		ret = isp_switch_bin(vinum, core, &arg->bin);
		break;
	case ISP_CTRL_HLDC:
		ret = isp_hldc_set(vinum, core, &arg->hldc);
		break;

	/* The scalers take the new settings after a frame, see the counters' use. */
	case ISP_CTRL_HVFLIP:
		ret = isp_hvflip_set(vinum, tuning, arg->value);
		break;
	case ISP_CTRL_AUTOZOOM:
		tisp_s_autozoom_control(vinum, &arg->autozoom);
		break;
	case ISP_CTRL_SCALER_LEVEL:
		tisp_set_scaler_level_control(vinum, &arg->scaler_level);
		break;
	case ISP_CTRL_MASK:
		tisp_s_mscaler_mask_attr(vinum, &arg->mask);
		core->mask_update[vinum]++;
		break;
	case ISP_CTRL_OSD:
		tisp_s_osd_attr(vinum, &arg->osd);
		core->osd_update[vinum]++;
		break;
	case ISP_CTRL_OSD_SINGLE:
		ret = tisp_s_osd_single_attr(vinum, &arg->osd_single);
		if (!ret)
			core->osd_update[vinum] = 1;
		break;
	case ISP_CTRL_DRAW:
		tisp_s_draw_attr(vinum, &arg->draw);
		core->draw_update[vinum] += 2;
		break;
	}
	tisp_life_unlock();
exit:
	if (ret)
		ISP_WARNING("[ %s:%d ] set control 0x%x failed!!!\n", __func__, __LINE__, ctrl->id);
	private_kfree(arg);
	return ret;
}

/* --------------------------------- get ---------------------------------- */

static int isp_sensor_get(struct tx_isp_video_in *vin, struct tuning_sensor *sensor)
{
	if (!vin->attr)		/* was not checked */
		return -EPERM;
	sensor->total_width = vin->attr->total_width;
	sensor->total_height = vin->attr->total_height;
	sensor->fps = vin->fps;
	sensor->width = vin->vi_max_width;
	sensor->height = vin->vi_max_height;
	return 0;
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
	union tuning_arg *arg;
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

	/* the statistics are larger than the union */
	arg = private_kmalloc(max_t(size_t, size, sizeof(*arg)), GFP_KERNEL);
	if (!arg)
		return -ENOMEM;
	memset(arg, 0, max_t(size_t, size, sizeof(*arg)));

	if (ctrl->id == ISP_CTRL_WAIT_FRAME) {		/* without the lock */
		ret = private_copy_from_user(&arg->wait_frame, (void __user *)ctrl->value, size);
		if (!ret) {
			isp_frame_done_wait(vinum, arg->wait_frame.timeout, &arg->wait_frame.count);
			arg->wait_frame.reserved[0] = 0;
		}
		goto exit;
	}
	ret = tisp_hold(vinum, tuning_need(ctrl->id, true));
	if (ret)
		goto exit;
	switch (ctrl->id) {
	case ISP_CTRL_STATIS_CONFIG:
		ret = tisp_g_statis_config_attr(vinum, &arg->statis_config);
		break;
	case ISP_CTRL_AE_STATIS:
		ret = tisp_g_ae_statis_attr(vinum, (u8 *)arg);
		break;
	case ISP_CTRL_AE_EXPOSURE:
		ret = tisp_g_ae_exprinfo_attr(vinum, &arg->exposure);
		break;
	case ISP_CTRL_AE_WEIGHT:
		ret = tisp_g_ae_weight_attr(vinum, &arg->ae_weight);
		break;
	case ISP_CTRL_AE_SCENCE:
		ret = tisp_g_ae_scence_attr(vinum, &arg->scence);
		break;
	case ISP_CTRL_AE_FACE:
		ret = tisp_ae_face_get(vinum, &arg->face);
		break;
	case ISP_CTRL_ANTIFLICKER:
		ret = tisp_g_antiflick(vinum, &arg->antiflicker);
		break;
	case ISP_CTRL_AWB:
		ret = tisp_g_awb_attr(vinum, &arg->awb);
		break;
	case ISP_CTRL_AWB_STATIS:
		ret = tisp_g_awb_statis_attr(vinum, arg);
		break;
	case ISP_CTRL_AWB_GLOBAL_STATIS:
		ret = tisp_g_awb_global_statis_attr(vinum, &arg->awb_global);
		break;
	case ISP_CTRL_AWB_WEIGHT:
		ret = tisp_g_awb_weight_attr(vinum, arg->weight);
		break;
	case ISP_CTRL_AWB_FACE:
		ret = tisp_awb_face_get(vinum, &arg->face);
		break;
	case ISP_CTRL_AF_STATIS:
		ret = tisp_g_af_statis_attr(vinum, arg);
		break;
	case ISP_CTRL_AF_METRIC:
		ret = tisp_g_af_metric_attr(vinum, &arg->af_metric);
		break;
	case ISP_CTRL_AF_WEIGHT:
		ret = tisp_g_af_weight_attr(vinum, arg->weight);
		break;

	case ISP_CTRL_CSC:
		tisp_get_csc_attr(vinum, &arg->csc.attr);
		break;
	case ISP_CTRL_CCM:
		tisp_g_ccm_attr(vinum, &arg->ccm);
		break;
	case ISP_CTRL_GAMMA:
		ret = tisp_g_Gamma(vinum, &arg->gamma);
		break;
	case ISP_CTRL_MODULE_RATIO:
		tisp_g_module_ratio_attr(vinum, &arg->ratio);
		break;
	case ISP_CTRL_HLDC:
		tisp_g_hldc_attr(vinum, &arg->hldc);
		break;
	case ISP_CTRL_WDR_OUTPUT:
		tisp_get_wdr_output_mode(vinum, &arg->value);
		break;
	case ISP_CTRL_MODULE_CONTROL:
		tisp_g_module_control(vinum, &arg->value);
		break;
	case ISP_CTRL_SENSOR:
		ret = isp_sensor_get(&core->vin[vinum], &arg->sensor);
		break;

	case ISP_CTRL_AUTOZOOM:
		ret = tisp_g_autozoom_control(vinum, &arg->autozoom);
		break;
	case ISP_CTRL_MASK:
		tisp_g_mscaler_mask_attr(vinum, &arg->mask);
		break;
	case ISP_CTRL_OSD:
		ret = tisp_g_osd_attr(vinum, &arg->osd);
		break;
	case ISP_CTRL_OSD_SINGLE:
		ret = tisp_g_osd_single_attr(vinum, &arg->osd_single);
		break;
	case ISP_CTRL_DRAW:
		ret = tisp_g_draw_attr(vinum, &arg->draw);
		break;
	}
	tisp_life_unlock();
exit:
	if (ret) {
		ISP_WARNING("[ %s:%d ] get control 0x%x failed!!!\n", __func__, __LINE__, ctrl->id);
	} else {
		/* the same, and these don't tell */
		ret = private_copy_to_user((void __user *)ctrl->value, arg, size);
		if (ret)
			ISP_ERROR("[ %s:%d ] copy error!!!\n", __func__, __LINE__);
		if (ctrl->id == ISP_CTRL_WDR_OUTPUT || ctrl->id == ISP_CTRL_CCM || ctrl->id == ISP_CTRL_CSC)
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
	struct tx_isp_core_device *core = tuning_to_core(tuning);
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

	/* the night mode that was asked for before the stream, see tx_isp_start_night_mode() */
	for (i = 0; i < TUNING_VIN_NUM; i++) {
		if (core->isp_daynight_switch[i] == 10) {
			tuning->ctrls[i].day_night = 1;
			core->isp_daynight_switch[i] = 0;
		}
	}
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
	.owner = THIS_MODULE,		/* was missing: rmmod with an open file */
	.open = isp_core_tunning_open,
	.release = isp_core_tunning_release,
	.unlocked_ioctl = isp_core_tunning_unlocked_ioctl,
};

/* from the core driver */
static int isp_core_tuning_event(struct isp_core_tuning_driver *tuning, unsigned int event, void *data)
{
	int vinum;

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
		vinum = ((struct tx_isp_initarg *)data)->vinum;
		tisp_day_or_night_s_ctrl(vinum, tuning->ctrls[vinum].day_night);
		break;
	default:
		break;
	}
	return 0;
}

struct isp_core_tuning_driver *isp_core_tuning_init(struct tx_isp_subdev *parent)
{
	struct isp_core_tuning_driver *tuning;

	BUILD_BUG_ON_LAYOUT(sizeof(*tuning) != 0x84);
	/* the application library has these structures too */
	BUILD_BUG_ON(sizeof(struct tuning_csc) != 0x5c);
	BUILD_BUG_ON(sizeof(struct tuning_wait_frame) != 0x18);
	BUILD_BUG_ON(sizeof(struct tisp_statis_config) != 0x7c);
	BUILD_BUG_ON(sizeof(struct tisp_wb_attr) != 0x4c);
	BUILD_BUG_ON(sizeof(struct tisp_ae_exprinfo) != 0xdc);
	BUILD_BUG_ON(sizeof(struct tisp_ae_weight_attr) != 0x1cc);
	BUILD_BUG_ON(sizeof(struct tisp_ae_scence_attr) != 0x34);
	BUILD_BUG_ON(sizeof(struct tisp_gamma_attr) != 0x108);
	BUILD_BUG_ON(sizeof(struct tisp_mask_attr) != 0x120);
	BUILD_BUG_ON(sizeof(struct tisp_osd_attr) != 0x198);
	BUILD_BUG_ON(sizeof(struct tisp_osd_single_attr) != 0x2c);
	BUILD_BUG_ON(sizeof(struct tisp_draw_attr) != 0x380);
	BUILD_BUG_ON(sizeof(struct tisp_module_ratio) != 0x80);
	BUILD_BUG_ON(sizeof(struct tisp_bin_switch) != 0x44);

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
