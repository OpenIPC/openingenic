/*
 * What the T21 ISP firmware's exposure control uses of the sensor: its
 * limits, and the gain and time functions of its driver.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "include/tx-isp-debug.h"
#include "tiziano-core.h"
#include "tx-isp-core.h"

#define LOG2_GAIN_SHIFT	16

static struct tx_isp_core_device *g_ispcore;

/* The new value is written after the next frame's start, by the core driver. */
static void sensor_queue_value(int index, unsigned int value)
{
	g_ispcore->i2c_msgs[index].flag = 1;
	g_ispcore->i2c_msgs[index].value = value;
}

/* These have nothing to do on this SoC. */
static void sensor_hw_reset_enable(void)
{
}

static void sensor_hw_reset_disable(void)
{
}

static void sensor_start_changes(void *arg)
{
}

static void sensor_end_changes(void *arg)
{
}

static void sensor_set_wdr_mode(int mode)
{
}

static void sensor_disable_isp(void)
{
}

static int sensor_read_black_pedestal(void)
{
	return 0;
}

static int sensor_get_lines_per_second(void)
{
	return 0;
}

static u32 sensor_alloc_analog_gain(u32 gain, struct tisp_sensor_regs *regs)
{
	unsigned int again = 0;

	gain = g_ispcore->vin.attr->sensor_ctrl.alloc_again(gain, LOG2_GAIN_SHIFT, &again);
	regs->again = again;
	return gain;
}

static u32 sensor_alloc_digital_gain(u32 gain, struct tisp_sensor_regs *regs)
{
	unsigned int dgain = 0;

	gain = g_ispcore->vin.attr->sensor_ctrl.alloc_dgain(gain, LOG2_GAIN_SHIFT, &dgain);
	regs->dgain = dgain;
	return gain;
}

static void sensor_alloc_integration_time(u16 *lines)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin.attr;
	int max = attr->max_integration_time_native - 1;

	if (*lines < attr->min_integration_time_native)
		*lines = attr->min_integration_time_native;
	if (*lines > max)
		*lines = max;
}

static void sensor_set_integration_time(u16 value, void *arg)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin.attr;

	if (value == attr->integration_time)
		return;
	attr->expo = (attr->expo & 0xffff0000) + value;
	attr->integration_time = value;
	sensor_queue_value(TX_ISP_I2C_SET_INTEGRATION, value);
	sensor_queue_value(TX_ISP_I2C_SET_EXPO, attr->expo);
}

static void sensor_set_analog_gain(u16 value, void *arg)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin.attr;

	if (value == attr->again)
		return;
	attr->expo = (attr->expo & 0xffff) | value << 16;
	attr->again = value;
	sensor_queue_value(TX_ISP_I2C_SET_AGAIN, value);
	sensor_queue_value(TX_ISP_I2C_SET_EXPO, attr->expo);
}

static void sensor_set_digital_gain(u16 value, void *arg)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin.attr;

	if (value == attr->dgain)
		return;
	attr->dgain = value;
	sensor_queue_value(TX_ISP_I2C_SET_DGAIN, value);
}

/* frames per second, .8 */
static u16 sensor_get_normal_fps(void)
{
	unsigned int num = g_ispcore->vin.fps >> 16;
	unsigned int den = g_ispcore->vin.fps & 0xffff;

	return ((num % den) << 8) / den + ((num / den) << 8);
}

static u16 sensor_get_id(void)
{
	return g_ispcore->vin.attr->chip_id;
}

static void sensor_get_limits(struct tisp_sensor_ctrl *ctrl)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin.attr;

	ctrl->hts = attr->total_width;
	ctrl->vts = attr->total_height;
	ctrl->min_integration_time = attr->min_integration_time;
	ctrl->max_integration_time = attr->max_integration_time;
	ctrl->max_integration_time_long = attr->max_integration_time;
	ctrl->integration_time_limit = attr->integration_time_limit;
}

static int sensor_fps_control(int fps, struct tisp_sensor_ctrl *ctrl)
{
	if (!g_ispcore->vin.attr)	/* no sensor any more: was not checked */
		return -1;
	sensor_get_limits(ctrl);
	return g_ispcore->vin.fps;
}

static void sensor_set_mode(int mode, struct tisp_sensor_ctrl *ctrl)
{
	unsigned char enable = 1;

	if (tx_isp_call_subdev_notify(&g_ispcore->sd, TX_ISP_EVENT_SENSOR_RESIZE, &enable)) {
		ISP_WARNING("Failed to set sensor mode=%u\n", enable);
		return;
	}
	ctrl->width = g_ispcore->vin.mbus.width;
	ctrl->height = g_ispcore->vin.mbus.height;
	sensor_get_limits(ctrl);
	ctrl->mode = mode;
}

void sensor_init(struct tisp_sensor_ctrl *ctrl)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin.attr;

	ctrl->max_again = attr->max_again;
	ctrl->max_dgain = attr->max_dgain;
	ctrl->integration_time_apply_delay = attr->integration_time_apply_delay;
	ctrl->again_apply_delay = attr->again_apply_delay;
	ctrl->dgain_apply_delay = attr->dgain_apply_delay;
	ctrl->min_integration_time = attr->min_integration_time;
	ctrl->max_integration_time = attr->max_integration_time;

	ctrl->hw_reset_disable = sensor_hw_reset_disable;
	ctrl->hw_reset_enable = sensor_hw_reset_enable;
	ctrl->alloc_again = sensor_alloc_analog_gain;
	ctrl->alloc_dgain = sensor_alloc_digital_gain;
	ctrl->alloc_integration_time = sensor_alloc_integration_time;
	ctrl->set_integration_time = sensor_set_integration_time;
	ctrl->start_changes = sensor_start_changes;
	ctrl->end_changes = sensor_end_changes;
	ctrl->set_again = sensor_set_analog_gain;
	ctrl->set_dgain = sensor_set_digital_gain;
	ctrl->get_normal_fps = sensor_get_normal_fps;
	ctrl->read_black_pedestal = sensor_read_black_pedestal;
	ctrl->set_mode = sensor_set_mode;
	ctrl->set_wdr_mode = sensor_set_wdr_mode;
	ctrl->fps_control = sensor_fps_control;
	ctrl->get_id = sensor_get_id;
	ctrl->disable_isp = sensor_disable_isp;
	ctrl->get_lines_per_second = sensor_get_lines_per_second;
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
