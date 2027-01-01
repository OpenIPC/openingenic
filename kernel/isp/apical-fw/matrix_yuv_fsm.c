/*
 * The YUV matrix state machine.  The matrices change only on request, not here.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void matrix_yuv_fsm_clear(struct matrix_yuv_fsm *fsm)
{
	fsm->hue_correction = 0;
	fsm->saturation_strength = 128;
	fsm->contrast_strength = 128;
	fsm->brightness_strength = 128;
	fsm->fr_pipe_output_format = FW_FR_OUTPUT_FORMAT_PIPE;
	fsm->ds1_pipe_output_format = FW_DS1_OUTPUT_FORMAT_PIPE;
	fsm->ds2_pipe_output_format = FW_DS2_OUTPUT_FORMAT_PIPE;
}

void matrix_yuv_request_interrupt(struct matrix_yuv_fsm *fsm, u32 mask)
{
	struct apical_fw *fw = fsm->isp->fw;

	if (!fw->irq_nesting)
		system_hw_interrupts_disable();
	fsm->irq_mask |= mask;
	if (!fw->irq_nesting)
		system_hw_interrupts_enable();
}

void matrix_yuv_fsm_switch_state(struct matrix_yuv_fsm *fsm, u32 state)
{
	if (state == fsm->state)
		return;
	fsm->state = state;

	switch (state) {
	case MATRIX_YUV_STATE_INIT:
		matrix_yuv_initialize(fsm);
		matrix_yuv_update(fsm);
		break;
	case MATRIX_YUV_STATE_READY:
		matrix_yuv_request_interrupt(fsm, APICAL_IRQ_MASK(APICAL_IRQ_FRAME_END));
		break;
	}
}

void matrix_yuv_fsm_process_state(struct matrix_yuv_fsm *fsm)
{
	u32 state = fsm->state;

	for (;;) {
		if (state == MATRIX_YUV_STATE_INIT)
			state = MATRIX_YUV_STATE_STOPPED;
		else if (state == MATRIX_YUV_STATE_NEW_FRAME)
			state = MATRIX_YUV_STATE_READY;
		else
			return;
		matrix_yuv_fsm_switch_state(fsm, state);
	}
}

/* returns 1 if the event was used */
u8 matrix_yuv_fsm_process_event(struct matrix_yuv_fsm *fsm, int event)
{
	switch (event) {
	case EVENT_FRAME_END:
		if (fsm->state != MATRIX_YUV_STATE_READY)
			return 0;
		fsm->state = MATRIX_YUV_STATE_NEW_FRAME;
		break;
	case EVENT_SENSOR_NOT_READY:
		if (fsm->state != MATRIX_YUV_STATE_READY)
			return 0;
		fsm->state = MATRIX_YUV_STATE_STOPPED;
		break;
	case EVENT_SENSOR_READY:
		if (fsm->state != MATRIX_YUV_STATE_STOPPED)
			return 0;
		matrix_yuv_fsm_switch_state(fsm, MATRIX_YUV_STATE_READY);
		break;
	default:
		return 0;
	}
	matrix_yuv_fsm_process_state(fsm);
	return 1;
}
