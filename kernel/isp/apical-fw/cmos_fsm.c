/*
 * The ISP firmware of T10, T20 and T30: the states of the exposure control.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_command_api.h"

#include "apical_fw.h"

static int cmos_updates_gains(u32 state)
{
	return state >= CMOS_STATE_UPDATE_GAINS && state <= CMOS_STATE_DIGITAL_GAIN;
}

static int cmos_updates_time(u32 state)
{
	return state >= CMOS_STATE_UPDATE_TIME && state <= CMOS_STATE_ANTIFLICKER;
}

void cmos_fsm_clear(struct cmos_fsm *cmos)
{
	cmos->manual_gain_value = 1;
	cmos->manual_exposure_value = 256;
	cmos->exposure_log2 = 2 << LOG2_GAIN_SHIFT;
	cmos->split_preset = AE_SPLIT_BALANCED;
	cmos->history_pos = -1;
	cmos->flicker_freq = SYSTEM_ANTI_FLICKER_FREQUENCY_DEFAULT << 8;
	cmos->exposure_ratio = EXPOSURE_RATIO_ONE;
	cmos->exposure_ratio_real = EXPOSURE_RATIO_ONE;
	cmos->manual_gain = 0;
	cmos->integration_time = 0;
	cmos->integration_time_medium = 0;
	cmos->integration_time_long = 0;
	cmos->isp_dgain_log2 = 0;
	cmos->gain_target_log2 = 0;
	/* 4 bits above the largest gain of the register, Q8 */
	cmos->max_isp_dgain_log2 = log2_fixed_to_fixed(0xfff, 12, LOG2_GAIN_SHIFT) +
				   (4 << LOG2_GAIN_SHIFT);
}

void cmos_request_interrupt(struct cmos_fsm *cmos, u32 mask)
{
	if (!cmos->isp->fw->irq_nesting)
		system_hw_interrupts_disable();
	cmos->irq_mask |= mask;
	if (!cmos->isp->fw->irq_nesting)
		system_hw_interrupts_enable();
}

void cmos_fsm_switch_state(struct cmos_fsm *cmos, u32 state)
{
	u32 old = cmos->state;

	if (state == old)
		return;
	cmos->state = state;

	if (old == CMOS_STATE_READY)
		cmos_update_wdr_mode(cmos);
	if (cmos_updates_gains(old) && !cmos_updates_gains(state))
		apical_isp_raise_event(cmos->isp, EVENT_CMOS_GAINS_UPDATED);
	if (cmos_updates_time(old) && !cmos_updates_time(state))
		cmos_long_exposure_update(cmos);
	if (!cmos_updates_gains(old) && cmos_updates_gains(state))
		cmos_calc_target_gain(cmos);

	switch (state) {
	case CMOS_STATE_INIT:
		cmos_init(cmos);
		break;
	case CMOS_STATE_ANALOG_GAIN:
		cmos_analog_gain_update(cmos);
		break;
	case CMOS_STATE_DIGITAL_GAIN:
		cmos_digital_gain_update(cmos);
		break;
	case CMOS_STATE_INTEGRATION_TIME:
		cmos_inttime_update(cmos);
		break;
	case CMOS_STATE_ANTIFLICKER:
		cmos_antiflicker_update(cmos);
		break;
	}
}

/* Go on until a state has to wait for an event. */
void cmos_fsm_process_state(struct cmos_fsm *cmos)
{
	u32 state = cmos->state;

	for (;;) {
		switch (state) {
		case CMOS_STATE_INIT:
			state = CMOS_STATE_STOPPED;
			break;
		case CMOS_STATE_INTEGRATION_TIME:
			state = CMOS_STATE_ANTIFLICKER;
			break;
		case CMOS_STATE_ANTIFLICKER:
			state = CMOS_STATE_ANALOG_GAIN;
			break;
		case CMOS_STATE_ANALOG_GAIN:
			state = CMOS_STATE_DIGITAL_GAIN;
			break;
		case CMOS_STATE_DIGITAL_GAIN:
			cmos_update_exposure_history(cmos);
			state = CMOS_STATE_READY;
			break;
		default:
			return;
		}
		cmos_fsm_switch_state(cmos, state);
	}
}

/* Returns 1 if the event was used. */
u8 cmos_fsm_process_event(struct cmos_fsm *cmos, int event)
{
	if (event == EVENT_SENSOR_READY) {
		if (cmos->state != CMOS_STATE_STOPPED)
			return 0;
		cmos_fsm_switch_state(cmos, CMOS_STATE_INTEGRATION_TIME);
		cmos_fsm_process_state(cmos);
		return 1;
	}
	if (cmos->state != CMOS_STATE_READY)
		return 0;

	switch (event) {
	case EVENT_ANTIFLICKER_UPDATE:
		cmos_fsm_switch_state(cmos, CMOS_STATE_ANTIFLICKER);
		break;
	case EVENT_CMOS_FRAME:
		cmos_request_interrupt(cmos, APICAL_IRQ_MASK(APICAL_IRQ_FRAME_START));
		cmos->isp->sensor.black_countdown++;
		break;
	case EVENT_EXPOSURE_CHANGED:
		cmos_fsm_switch_state(cmos, CMOS_STATE_INTEGRATION_TIME);
		break;
	case EVENT_SENSOR_NOT_READY:
		cmos_fsm_switch_state(cmos, CMOS_STATE_STOPPED);
		break;
	default:
		return 0;
	}
	cmos_fsm_process_state(cmos);
	return 1;
}
