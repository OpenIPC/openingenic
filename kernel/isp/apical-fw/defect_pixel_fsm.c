/*
 * The ISP firmware of T10, T20 and T30: the defect pixel machine's states.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void defect_pixel_fsm_clear(struct defect_pixel_fsm *dp)
{
}

void defect_pixel_request_interrupt(struct defect_pixel_fsm *dp, u32 mask)
{
	struct apical_fw *fw = dp->isp->fw;

	if (!fw->irq_nesting)
		system_hw_interrupts_disable();
	dp->irq_mask |= mask;
	if (!fw->irq_nesting)
		system_hw_interrupts_enable();
}

void defect_pixel_fsm_switch_state(struct defect_pixel_fsm *dp, u32 state)
{
	if (state == dp->state)
		return;
	dp->state = state;
	if (state == DEFECT_PIXEL_STATE_INIT)
		defect_pixel_initialize(dp);
	else if (state == DEFECT_PIXEL_STATE_UPDATE)
		defect_pixel_update(dp);
}

void defect_pixel_fsm_process_state(struct defect_pixel_fsm *dp)
{
	if (dp->state == DEFECT_PIXEL_STATE_INIT)
		defect_pixel_fsm_switch_state(dp, DEFECT_PIXEL_STATE_STOPPED);
	else if (dp->state == DEFECT_PIXEL_STATE_UPDATE)
		defect_pixel_fsm_switch_state(dp, DEFECT_PIXEL_STATE_READY);
}

u8 defect_pixel_fsm_process_event(struct defect_pixel_fsm *dp, int event)
{
	switch (event) {
	case EVENT_FRAME_END:
		if (dp->state != DEFECT_PIXEL_STATE_READY)
			return 0;
		defect_pixel_fsm_switch_state(dp, DEFECT_PIXEL_STATE_UPDATE);
		break;
	case EVENT_SENSOR_NOT_READY:
		if (dp->state != DEFECT_PIXEL_STATE_READY)
			return 0;
		dp->state = DEFECT_PIXEL_STATE_STOPPED;
		break;
	case EVENT_SENSOR_READY:
		if (dp->state != DEFECT_PIXEL_STATE_STOPPED)
			return 0;
		dp->state = DEFECT_PIXEL_STATE_READY;
		break;
	default:
		return 0;
	}
	defect_pixel_fsm_process_state(dp);
	return 1;
}
