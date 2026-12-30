/*
 * The colour matrix state machine: a new matrix at every frame end.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void color_matrix_fsm_clear(struct color_matrix_fsm *fsm)
{
	fsm->light_source = AWB_LIGHT_SOURCE_D50;
	fsm->light_source_prev = AWB_LIGHT_SOURCE_D50;
	fsm->ccm_source = AWB_LIGHT_SOURCE_D50;
	fsm->ccm_source_prev = AWB_LIGHT_SOURCE_D50;
	fsm->transition_frames = 20;
	fsm->transition_left = 0;
	fsm->manual_ccm = 0;
}

void color_matrix_request_interrupt(struct color_matrix_fsm *fsm, u32 mask)
{
	struct apical_fw *fw = fsm->isp->fw;

	if (!fw->irq_nesting)
		system_hw_interrupts_disable();
	fsm->irq_mask |= mask;
	if (!fw->irq_nesting)
		system_hw_interrupts_enable();
}

void color_matrix_fsm_switch_state(struct color_matrix_fsm *fsm, u32 state)
{
	if (state == fsm->state)
		return;
	fsm->state = state;

	switch (state) {
	case COLOR_MATRIX_STATE_INIT:
		color_matrix_initialize(fsm);
		break;
	case COLOR_MATRIX_STATE_READY:
		color_matrix_request_interrupt(fsm, APICAL_IRQ_MASK(APICAL_IRQ_FRAME_END));
		break;
	case COLOR_MATRIX_STATE_UPDATE:
		color_matrix_update(fsm);
		break;
	}
}

void color_matrix_fsm_process_state(struct color_matrix_fsm *fsm)
{
	u32 state = fsm->state;

	for (;;) {
		if (state == COLOR_MATRIX_STATE_INIT)
			state = COLOR_MATRIX_STATE_STOPPED;
		else if (state == COLOR_MATRIX_STATE_UPDATE)
			state = COLOR_MATRIX_STATE_READY;
		else
			return;
		color_matrix_fsm_switch_state(fsm, state);
	}
}

/* returns 1 if the event was used */
u8 color_matrix_fsm_process_event(struct color_matrix_fsm *fsm, int event)
{
	switch (event) {
	case EVENT_FRAME_END:
		if (fsm->state != COLOR_MATRIX_STATE_READY)
			return 0;
		color_matrix_fsm_switch_state(fsm, COLOR_MATRIX_STATE_UPDATE);
		break;
	case EVENT_SENSOR_NOT_READY:
		if (fsm->state != COLOR_MATRIX_STATE_READY)
			return 0;
		fsm->state = COLOR_MATRIX_STATE_STOPPED;
		break;
	case EVENT_SENSOR_READY:
		if (fsm->state != COLOR_MATRIX_STATE_STOPPED)
			return 0;
		color_matrix_fsm_switch_state(fsm, COLOR_MATRIX_STATE_READY);
		break;
	default:
		return 0;
	}
	color_matrix_fsm_process_state(fsm);
	return 1;
}
