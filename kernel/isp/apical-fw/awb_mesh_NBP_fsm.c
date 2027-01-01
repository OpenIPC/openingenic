/*
 * The white balance state machine: the steps of one calculation.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void AWB_fsm_clear(struct AWB_fsm *fsm)
{
	const u16 *static_wb = _GET_USHORT_PTR(_CALIBRATION_STATIC_WB);
	int i;

	fsm->zones_used = AWB_ZONES_MAX;
	fsm->mode = 0;
	fsm->reserved_32[0] = 50;
	fsm->reserved_32[1] = 50;
	fsm->stable_rg = 128;
	fsm->stable_bg = 128;
	fsm->avg_rg = 256;
	fsm->avg_bg = 256;
	for (i = 0; i < 4; i++)
		fsm->static_wb[i] = static_wb[i];
	fsm->temperature = 5000;
	fsm->light_source_prev = AWB_LIGHT_SOURCE_D50;
	fsm->light_source_frames = 0;
	fsm->temperature_max = 10000;
	fsm->temperature_min = 2100;
	fsm->rg_at_max = 256;
	fsm->bg_at_max = 256;
	fsm->rg_at_min = 256;
	fsm->bg_at_min = 256;
	fsm->reserved_1940 = 0xffff;
	fsm->light_source_frames_wait = 15;
	fsm->light_source_frames_switch = 35;
}

void AWB_request_interrupt(struct AWB_fsm *fsm, u32 mask)
{
	struct apical_fw *fw = fsm->isp->fw;

	if (!fw->irq_nesting)
		system_hw_interrupts_disable();
	fsm->irq_mask |= mask;
	if (!fw->irq_nesting)
		system_hw_interrupts_enable();
}

void AWB_fsm_switch_state(struct AWB_fsm *fsm, u32 state)
{
	if (state == fsm->state)
		return;
	fsm->state = state;

	switch (state) {
	case AWB_STATE_INIT:
		awb_init(fsm);
		awb_coeffs_write(fsm);
		break;
	case AWB_STATE_CALC_AVERAGE:
		awb_calc_avg_weighted_gr_gb(fsm);
		break;
	case AWB_STATE_CALC_ZONES:
		awb_zones_calculate(fsm);
		break;
	case AWB_STATE_TEMP_AND_SHIFT:
		awb_process_temp_and_shift(fsm);
		break;
	case AWB_STATE_UPDATE:
		awb_update(fsm);
		break;
	case AWB_STATE_NORMALISE:
		awb_normalise(fsm);
		break;
	case AWB_STATE_READY:
		AWB_request_interrupt(fsm, APICAL_IRQ_MASK(APICAL_IRQ_FRAME_END));
		apical_isp_raise_event(fsm->isp, EVENT_AWB_RESULT_READY);
		break;
	case AWB_STATE_DETECT_LIGHT_SOURCE:
		awb_detect_light_source(fsm);
		break;
	case AWB_STATE_PROCESS_LIGHT_SOURCE:
		awb_process_light_source(fsm);
		break;
	case AWB_STATE_WAIT_STATS:
		AWB_request_interrupt(fsm, APICAL_IRQ_MASK(APICAL_IRQ_AWB_STATS));
		break;
	}
}

/* go on until a state waits for an event */
void AWB_fsm_process_state(struct AWB_fsm *fsm)
{
	u32 state = fsm->state;

	for (;;) {
		switch (state) {
		case AWB_STATE_INIT:
			state = AWB_STATE_STOPPED;
			break;
		case AWB_STATE_CALC_ZONES:
			state = AWB_STATE_CALC_AVERAGE;
			break;
		case AWB_STATE_CALC_AVERAGE:
			state = AWB_STATE_TEMP_AND_SHIFT;
			break;
		case AWB_STATE_TEMP_AND_SHIFT:
			state = AWB_STATE_DETECT_LIGHT_SOURCE;
			break;
		case AWB_STATE_DETECT_LIGHT_SOURCE:
			state = AWB_STATE_PROCESS_LIGHT_SOURCE;
			break;
		case AWB_STATE_PROCESS_LIGHT_SOURCE:
			state = AWB_STATE_UPDATE;
			break;
		case AWB_STATE_UPDATE:
			state = AWB_STATE_NORMALISE;
			break;
		case AWB_STATE_NORMALISE:
			state = AWB_STATE_READY;
			break;
		default:
			return;
		}
		AWB_fsm_switch_state(fsm, state);
	}
}

/* returns 1 if the event was used */
u8 AWB_fsm_process_event(struct AWB_fsm *fsm, int event)
{
	switch (event) {
	case EVENT_FRAME_END:
		if (fsm->state != AWB_STATE_READY)
			return 0;
		AWB_fsm_switch_state(fsm, AWB_STATE_WAIT_STATS);
		break;
	case EVENT_AWB_STATS_READY:
		if (fsm->state != AWB_STATE_WAIT_STATS)
			return 0;
		AWB_fsm_switch_state(fsm, AWB_STATE_CALC_ZONES);
		break;
	case EVENT_SENSOR_NOT_READY:
		if (fsm->state < AWB_STATE_UNUSED || fsm->state > AWB_STATE_WAIT_STATS)
			return 0;
		fsm->state = AWB_STATE_STOPPED;
		break;
	case EVENT_SENSOR_READY:
		if (fsm->state != AWB_STATE_STOPPED)
			return 0;
		AWB_fsm_switch_state(fsm, AWB_STATE_WAIT_STATS);
		break;
	default:
		return 0;
	}
	AWB_fsm_process_state(fsm);
	return 1;
}
