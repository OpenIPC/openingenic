/*
 * The ISP firmware of T10, T20 and T30: the states of the sensor.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

#define CALIBRATION_FRAMES	10

/* only these states let the other machines run */
static int sensor_is_ready(u32 state)
{
	return state <= SENSOR_STATE_UPDATE_BLACK;
}

void sensor_fsm_clear(struct sensor_fsm *sensor)
{
	sensor->pixel_clock = 108000;
	sensor->black_countdown = 0;
	sensor->mode = SENSOR_DEFAULT_MODE;
	sensor->output_height = ISP_DISPLAY_MODE;
	sensor->sw_init_request = 0;
	sensor->calibrated = 0;
}

void sensor_request_interrupt(struct sensor_fsm *sensor, u32 mask)
{
	if (!sensor->isp->fw->irq_nesting)
		system_hw_interrupts_disable();
	sensor->irq_mask |= mask;
	if (!sensor->isp->fw->irq_nesting)
		system_hw_interrupts_enable();
}

void sensor_fsm_switch_state(struct sensor_fsm *sensor, u32 state)
{
	u32 old = sensor->state;

	if (state == old)
		return;
	sensor->state = state;

	if (sensor_is_ready(old) && !sensor_is_ready(state))
		apical_isp_raise_event(sensor->isp, EVENT_SENSOR_NOT_READY);
	if (old == SENSOR_STATE_CALIBRATE)
		sensor_stop_calibrate(sensor);
	if (!sensor_is_ready(old) && sensor_is_ready(state))
		apical_isp_raise_event(sensor->isp, EVENT_SENSOR_READY);

	switch (state) {
	case SENSOR_STATE_UPDATE_BLACK:
		sensor_update_black(sensor);
		if (sensor->black_countdown)
			sensor->black_countdown--;
		else
			apical_isp_raise_event(sensor->isp, EVENT_SENSOR_BLACK_UPDATED);
		if (sensor->sw_init_request == 1) {
			apical_isp_raise_event(sensor->isp, EVENT_SENSOR_SW_INIT);
			sensor->sw_init_request = 0;
		}
		break;
	case SENSOR_STATE_CALIBRATE:
		sensor->calibration_frames = CALIBRATION_FRAMES;
		sensor_start_calibrate(sensor);
		break;
	case SENSOR_STATE_HW_INIT:
		sensor_hw_init(sensor);
		sensor->standby = 0;
		break;
	case SENSOR_STATE_SW_INIT:
		sensor_sw_init(sensor);
		break;
	}
}

/* Go on until a state has to wait for an event. */
void sensor_fsm_process_state(struct sensor_fsm *sensor)
{
	u32 state = sensor->state;

	for (;;) {
		switch (state) {
		case SENSOR_STATE_READY:
			if (!sensor->standby)
				return;
			state = SENSOR_STATE_STANDBY;
			break;
		case SENSOR_STATE_CALIBRATE:
			if (sensor->calibration_frames)
				return;
			state = SENSOR_STATE_READY;
			break;
		case SENSOR_STATE_HW_INIT:
			state = SENSOR_STATE_SW_INIT;
			break;
		case SENSOR_STATE_STANDBY:
			if (sensor->standby)
				return;
			/* fall through */
		case SENSOR_STATE_UPDATE_BLACK:
		case SENSOR_STATE_SW_INIT:
			state = SENSOR_STATE_READY;
			break;
		default:
			return;
		}
		sensor_fsm_switch_state(sensor, state);
	}
}

/* Returns 1 if the event was used. */
u8 sensor_fsm_process_event(struct sensor_fsm *sensor, int event)
{
	if (event == EVENT_FRAME_END && sensor->state == SENSOR_STATE_CALIBRATE) {
		sensor->calibration_frames--;
		sensor_fsm_process_state(sensor);
		return 1;
	}
	if (sensor->state != SENSOR_STATE_READY)
		return 0;

	switch (event) {
	case EVENT_FRAME_END:
		sensor_load_vars(sensor);
		sensor_fsm_switch_state(sensor, SENSOR_STATE_UPDATE_BLACK);
		break;
	case EVENT_SENSOR_REINIT:
		apical_isp_input_port_mode_request_write(0);
		sensor_fsm_switch_state(sensor, SENSOR_STATE_HW_INIT);
		break;
	case EVENT_SENSOR_CALIBRATE:
		sensor_fsm_switch_state(sensor, SENSOR_STATE_CALIBRATE);
		break;
	case EVENT_SENSOR_SW_INIT:
		sensor_fsm_switch_state(sensor, SENSOR_STATE_SW_INIT);
		break;
	default:
		return 0;
	}
	sensor_fsm_process_state(sensor);
	return 1;
}
