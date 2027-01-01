/*
 * What the T23 ISP firmware's exposure control uses of the sensor: its
 * limits, and the gain and time functions of its driver.
 *
 * The two sensors are of the same type: limits and functions are the first one's.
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
static void sensor_queue_value(int vi, int index, unsigned int value)
{
	g_ispcore->i2c_msgs[vi][index].flag = 1;
	g_ispcore->i2c_msgs[vi][index].value = value;
}

static u32 sensor_alloc_analog_gain(u32 gain, struct tisp_sensor_regs *regs)
{
	unsigned int again = 0;

	gain = g_ispcore->vin[0].attr->sensor_ctrl.alloc_again(gain, LOG2_GAIN_SHIFT, &again);
	regs->again = again;
	return gain;
}

static u32 sensor_alloc_analog_gain_short(u32 gain, struct tisp_sensor_regs *regs)
{
	unsigned int again = 0;

	gain = g_ispcore->vin[0].attr->sensor_ctrl.alloc_again_short(gain, LOG2_GAIN_SHIFT, &again);
	regs->again_short = again;
	return gain;
}

static u32 sensor_alloc_digital_gain(u32 gain, struct tisp_sensor_regs *regs)
{
	unsigned int dgain = 0;

	gain = g_ispcore->vin[0].attr->sensor_ctrl.alloc_dgain(gain, LOG2_GAIN_SHIFT, &dgain);
	regs->dgain = dgain;
	return gain;
}

static u32 sensor_alloc_integration_time(u32 lines, struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[0].attr;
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
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[0].attr;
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

static void sensor_set_integration_time(u8 vi, u16 value)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[vi].attr;

	if (!attr || value == attr->integration_time)	/* there may be one sensor only: was not checked */
		return;
	attr->expo = (attr->expo & 0xffff0000) + value;
	attr->integration_time = value;
	sensor_queue_value(vi, TX_ISP_I2C_SET_INTEGRATION, value);
	sensor_queue_value(vi, TX_ISP_I2C_SET_EXPO, attr->expo);
}

/*
 * The setters of the short exposure and of the digital gain compare with the
 * first sensor's value, whichever sensor they are for.
 */
static void sensor_set_integration_time_short(u16 value, const u8 *arg)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[0].attr;

	if (value == attr->integration_time_short)
		return;
	attr->integration_time_short = value;
	sensor_queue_value(arg[10], TX_ISP_I2C_SET_INTEGRATION_SHORT, value);
}

static void sensor_set_analog_gain(u8 vi, u32 value)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[vi].attr;

	if (!attr || value == attr->again)
		return;
	attr->expo = (attr->expo & 0xffff) | value << 16;
	attr->again = value;
	sensor_queue_value(vi, TX_ISP_I2C_SET_AGAIN, value);
	sensor_queue_value(vi, TX_ISP_I2C_SET_EXPO, attr->expo);
}

static void sensor_set_analog_gain_short(u32 value, const struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[0].attr;

	if (value == attr->again_short)
		return;
	attr->again_short = value;
	sensor_queue_value(regs->vi, TX_ISP_I2C_SET_AGAIN_SHORT, value);
}

static void sensor_set_digital_gain(u32 value, const struct tisp_sensor_regs *regs)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[0].attr;

	if (value == attr->dgain)
		return;
	attr->dgain = value;
	sensor_queue_value(regs->vi, TX_ISP_I2C_SET_DGAIN, value);
}

static void sensor_get_limits(struct tisp_sensor_ctrl *ctrl)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[0].attr;

	ctrl->min_integration_time = attr->min_integration_time;
	ctrl->max_integration_time = attr->max_integration_time;
	ctrl->min_integration_time_short = attr->min_integration_time_short;
	ctrl->max_integration_time_short = attr->max_integration_time_short;
}

static int sensor_fps_control(int fps, struct tisp_sensor_ctrl *ctrl)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[0].attr;

	if (!attr)			/* no sensor any more: was not checked */
		return -1;
	ctrl->hts = attr->total_width;
	ctrl->vts = attr->total_height;
	sensor_get_limits(ctrl);
	ctrl->max_integration_time_long = attr->max_integration_time;
	ctrl->integration_time_limit = attr->integration_time_limit;
	return g_ispcore->vin[0].fps;
}

void sensor_init(struct tisp_sensor_ctrl *ctrl)
{
	struct tx_isp_sensor_attribute *attr = g_ispcore->vin[0].attr;

	ctrl->max_again = attr->max_again;
	ctrl->max_dgain = attr->max_dgain;
	ctrl->integration_time_apply_delay = attr->integration_time_apply_delay;
	ctrl->again_apply_delay = attr->again_apply_delay;
	ctrl->dgain_apply_delay = attr->dgain_apply_delay;
	sensor_get_limits(ctrl);
	ctrl->max_again_short = attr->max_again_short;
	ctrl->alloc_again = sensor_alloc_analog_gain;
	ctrl->alloc_again_short = sensor_alloc_analog_gain_short;
	ctrl->alloc_dgain = sensor_alloc_digital_gain;
	ctrl->alloc_integration_time = sensor_alloc_integration_time;
	ctrl->alloc_integration_time_short = sensor_alloc_integration_time_short;
	ctrl->set_integration_time = sensor_set_integration_time;
	ctrl->set_integration_time_short = sensor_set_integration_time_short;
	ctrl->set_again = sensor_set_analog_gain;
	ctrl->set_again_short = sensor_set_analog_gain_short;
	ctrl->set_dgain = sensor_set_digital_gain;
	ctrl->set_fps = sensor_fps_control;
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
