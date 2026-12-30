/*
 * The ISP firmware of T10, T20 and T30: the crop and scaler machine's states.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void crop_fsm_clear(struct crop_fsm *crop)
{
}

void crop_request_interrupt(struct crop_fsm *crop, u32 mask)
{
	struct apical_fw *fw = crop->isp->fw;

	if (!fw->irq_nesting)
		system_hw_interrupts_disable();
	crop->irq_mask |= mask;
	if (!fw->irq_nesting)
		system_hw_interrupts_enable();
}

void crop_fsm_switch_state(struct crop_fsm *crop, u32 state)
{
	if (state == crop->state)
		return;
	crop->state = state;
	if (state == CROP_STATE_INIT)
		crop_initialize(crop);
}

void crop_fsm_process_state(struct crop_fsm *crop)
{
	if (crop->state == CROP_STATE_INIT)
		crop_fsm_switch_state(crop, CROP_STATE_STOPPED);
}

u8 crop_fsm_process_event(struct crop_fsm *crop, int event)
{
	switch (event) {
	case EVENT_CROP_DONE:
		if (crop->state != CROP_STATE_READY)
			return 0;
		crop->state = CROP_STATE_UPDATE;
		break;
	case EVENT_CROP_CHANGED:
		if (crop->state != CROP_STATE_UPDATE)
			return 0;
		crop->state = CROP_STATE_READY;
		break;
	case EVENT_SENSOR_NOT_READY:
		if (crop->state > CROP_STATE_UPDATE)
			return 0;
		crop->state = CROP_STATE_STOPPED;
		break;
	case EVENT_SENSOR_READY:
		if (crop->state != CROP_STATE_STOPPED)
			return 0;
		crop_initialize(crop);
		crop_resolution_changed(crop);
		crop->state = CROP_STATE_UPDATE;
		break;
	default:
		return 0;
	}
	crop_fsm_process_state(crop);
	return 1;
}
