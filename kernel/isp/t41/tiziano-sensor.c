/*
 * What the T41 ISP firmware's exposure control uses of the sensors: their
 * limits, and the gain and time functions of their drivers.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "include/tx-isp-common.h"
#include <txx-funcs.h>
#include "tiziano-core.h"
#include "tx-isp-core.h"

#define LOG2_GAIN_SHIFT	16

static struct tx_isp_core_device *g_ispcore;

static struct tx_isp_sensor_attribute *sensor_attr(int dev)
{
	return g_ispcore->vin[dev].attr;
}

/* The new value is written after the next frame's start, by the core driver. */
static void sensor_queue_value(int dev, int index, unsigned int value)
{
	struct tx_isp_i2c_msg *msg = &g_ispcore->i2c_msgs[dev][index];

	msg->flag = 1;
	msg->value = value;
}

static void sensor_hw_reset_disable(void)
{
}

static void sensor_hw_reset_enable(void)
{
}

/* -------- find the register value next to a gain or time -------- */

static u32 sensor_alloc_analog_gain(u32 gain, struct tisp_sensor_regs *regs)
{
	unsigned int again = 0;

	gain = sensor_attr(regs->dev)->sensor_ctrl.alloc_again(gain, LOG2_GAIN_SHIFT, &again);
	regs->again = again;
	return gain;
}

static u32 sensor_alloc_analog_gain_short(u32 gain, struct tisp_sensor_regs *regs)
{
	unsigned int again = 0;

	gain = sensor_attr(regs->dev)->sensor_ctrl.alloc_again_short(gain, LOG2_GAIN_SHIFT, &again);
	regs->again_short = again;
	return gain;
}

static u32 sensor_alloc_digital_gain(u32 gain, struct tisp_sensor_regs *regs)
{
	unsigned int dgain = 0;

	gain = sensor_attr(regs->dev)->sensor_ctrl.alloc_dgain(gain, LOG2_GAIN_SHIFT, &dgain);
	regs->dgain = dgain;
	return gain;
}

static u32 sensor_alloc_digital_gain_short(u32 gain, struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(regs->dev);
	unsigned int dgain = 0;

	if (attr->sensor_ctrl.alloc_dgain_short)
		gain = attr->sensor_ctrl.alloc_dgain_short(gain, LOG2_GAIN_SHIFT, &dgain);
	else
		gain = 0;
	regs->dgain_short = dgain;
	return gain;
}

static u32 sensor_alloc_integration_time(u32 lines, struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(regs->dev);
	unsigned int value = 0;

	if (!attr->sensor_ctrl.alloc_integration_time) {
		regs->integration_time = lines;
		return lines;
	}
	lines = attr->sensor_ctrl.alloc_integration_time(lines, 0, &value);
	regs->integration_time = value;
	return lines;
}

static u32 sensor_alloc_integration_time_short(u32 lines, struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(regs->dev);
	unsigned int value = 0;

	/* a driver may lack either */
	if (!attr->sensor_ctrl.alloc_integration_time ||
	    !attr->sensor_ctrl.alloc_integration_time_short) {
		regs->integration_time_short = lines;
		return lines;
	}
	lines = attr->sensor_ctrl.alloc_integration_time_short(lines, 0, &value);
	regs->integration_time_short = value;
	return lines;
}

/* -------- set them -------- */

static void sensor_set_integration_time(u16 value, struct tisp_sensor_limits *limits)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(limits->dev);

	attr->expo = (attr->expo & 0xffff0000) + value;
	if (value == attr->integration_time)
		return;
	attr->integration_time = value;
	sensor_queue_value(limits->dev, TX_ISP_I2C_SET_INTEGRATION, value);
	sensor_queue_value(limits->dev, TX_ISP_I2C_SET_EXPO, attr->expo);
}

static void sensor_set_integration_time_short(u16 value, struct tisp_sensor_limits *limits)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(limits->dev);

	attr->expo_short = (attr->expo_short & 0xffff0000) + value;
	if (value == attr->integration_time_short)
		return;
	attr->integration_time_short = value;
	sensor_queue_value(limits->dev, TX_ISP_I2C_SET_INTEGRATION_SHORT, value);
	sensor_queue_value(limits->dev, TX_ISP_I2C_SET_EXPO_SHORT, attr->expo_short);
}

static void sensor_start_changes(void)
{
}

static void sensor_end_changes(void)
{
}

static void sensor_set_analog_gain(u16 value, struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(regs->dev);

	attr->expo = (attr->expo & 0xffff) | value << 16;
	if (value == attr->again)
		return;
	attr->again = value;
	sensor_queue_value(regs->dev, TX_ISP_I2C_SET_AGAIN, value);
	sensor_queue_value(regs->dev, TX_ISP_I2C_SET_EXPO, attr->expo);
}

static void sensor_set_analog_gain_short(u16 value, struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(regs->dev);

	attr->expo_short = (attr->expo_short & 0xffff) | value << 16;
	if (value == attr->again_short)
		return;
	attr->again_short = value;
	sensor_queue_value(regs->dev, TX_ISP_I2C_SET_AGAIN_SHORT, value);
	sensor_queue_value(regs->dev, TX_ISP_I2C_SET_EXPO_SHORT, attr->expo_short);
}

static void sensor_set_digital_gain(u16 value, struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(regs->dev);

	if (value == attr->dgain)
		return;
	attr->dgain = value;
	sensor_queue_value(regs->dev, TX_ISP_I2C_SET_DGAIN, value);
}

static void sensor_set_digital_gain_short(u16 value, struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(regs->dev);

	if (value == attr->dgain_short)
		return;
	attr->dgain_short = value;
	sensor_queue_value(regs->dev, TX_ISP_I2C_SET_DGAIN_SHORT, value);
}

/* -------- limits and modes -------- */

/* the frame rate, .8 */
static u32 sensor_get_normal_fps(struct tisp_sensor_limits *limits)
{
	u32 fps = g_ispcore->vin[limits->dev].fps;
	u32 num = fps >> 16, den = fps & 0xffff;

	return ((num / den << 8) + (num % den << 8) / den) & 0xffff;
}

static u32 sensor_read_black_pedestal(void)
{
	return 0;
}

static u16 sensor_get_id(struct tisp_sensor_regs *regs)
{
	return sensor_attr(regs->dev)->chip_id;
}

static void sensor_get_limits(struct tisp_sensor_limits *limits, struct tx_isp_sensor_attribute *attr)
{
	limits->min_integration_time = attr->min_integration_time;
	limits->max_integration_time = attr->max_integration_time;
	limits->min_integration_time_short = attr->min_integration_time_short;
	limits->max_integration_time_short = attr->max_integration_time_short;
}

/* what depends on the sensor's mode or its frame rate */
static void sensor_get_timing(struct tisp_sensor_limits *limits)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(limits->dev);

	limits->hts = attr->total_width;
	limits->vts = attr->total_height;
	sensor_get_limits(limits, attr);
	limits->max_integration_time_long = attr->max_integration_time;
	limits->integration_time_limit = attr->integration_time_limit;
}

static void sensor_set_mode(u8 mode, struct tisp_sensor_limits *limits)
{
	struct tx_isp_video_in *vin;
	unsigned int resize = 1;

	if (!g_ispcore || !g_ispcore->sd.module.notify ||
	    g_ispcore->sd.module.notify(&g_ispcore->sd.module, TX_ISP_EVENT_SENSOR_RESIZE, &resize)) {
		ISP_WARNING("Failed to set sensor mode=%u\n", resize);
		return;
	}
	vin = &g_ispcore->vin[limits->dev];
	limits->width = vin->mbus.width;
	limits->height = vin->mbus.height;
	sensor_get_timing(limits);
	limits->mode = mode;
}

static void sensor_set_wdr_mode(void)
{
}

static int sensor_fps_control(u8 fps, struct tisp_sensor_limits *limits)
{
	sensor_get_timing(limits);
	return g_ispcore->vin[limits->dev].fps;
}

/* fps is the sensor driver's: numerator << 16 | denominator */
static void sensor_set_fps(u32 fps, struct tisp_sensor_limits *limits)
{
	struct tx_isp_video_in *vin = &g_ispcore->vin[limits->dev];

	if (fps == vin->fps)
		return;
	sensor_queue_value(limits->dev, TX_ISP_I2C_SET_FPS, fps);
	vin->fps = fps;
}

static void sensor_disable_isp(void)
{
}

static u32 sensor_get_lines_per_second(void)
{
	return 0;
}

void sensor_init(struct tisp_sensor_ctrl *ctrl, int dev)
{
	struct tx_isp_sensor_attribute *attr = sensor_attr(dev);
	struct tisp_sensor_limits *limits = &ctrl->dev[dev];

	limits->max_again = attr->max_again;
	limits->max_dgain = attr->max_dgain;
	limits->integration_time_apply_delay = attr->integration_time_apply_delay;
	limits->again_apply_delay = attr->again_apply_delay;
	limits->dgain_apply_delay = attr->dgain_apply_delay;
	limits->integration_time_short_apply_delay = attr->again_short_apply_delay;
	limits->again_short_apply_delay = attr->dgain_short_apply_delay;
	sensor_get_limits(limits, attr);
	limits->max_again_short = attr->max_again_short;
	limits->max_dgain_short = attr->max_dgain_short;

	ctrl->hw_reset_disable = sensor_hw_reset_disable;
	ctrl->hw_reset_enable = sensor_hw_reset_enable;
	ctrl->alloc_again = sensor_alloc_analog_gain;
	ctrl->alloc_again_short = sensor_alloc_analog_gain_short;
	ctrl->alloc_dgain = sensor_alloc_digital_gain;
	ctrl->alloc_dgain_short = sensor_alloc_digital_gain_short;
	ctrl->alloc_integration_time = sensor_alloc_integration_time;
	ctrl->alloc_integration_time_short = sensor_alloc_integration_time_short;
	ctrl->set_integration_time = sensor_set_integration_time;
	ctrl->set_integration_time_short = sensor_set_integration_time_short;
	ctrl->start_changes = sensor_start_changes;
	ctrl->end_changes = sensor_end_changes;
	ctrl->set_again = sensor_set_analog_gain;
	ctrl->set_again_short = sensor_set_analog_gain_short;
	ctrl->set_dgain = sensor_set_digital_gain;
	ctrl->set_dgain_short = sensor_set_digital_gain_short;
	ctrl->get_normal_fps = sensor_get_normal_fps;
	ctrl->read_black_pedestal = sensor_read_black_pedestal;
	ctrl->set_mode = sensor_set_mode;
	ctrl->set_wdr_mode = sensor_set_wdr_mode;
	ctrl->fps_control = sensor_fps_control;
	ctrl->get_id = sensor_get_id;
	ctrl->disable_isp = sensor_disable_isp;
	ctrl->get_lines_per_second = sensor_get_lines_per_second;
	ctrl->set_fps = sensor_set_fps;
}

int sensor_early_init(struct tx_isp_core_device *core)
{
	if (!core)
		return -EINVAL;
	if (!g_ispcore)
		g_ispcore = core;
	return 0;
}

/* The core device is freed: without this, a second probe kept the old one. */
void sensor_early_exit(void)
{
	g_ispcore = NULL;
}
