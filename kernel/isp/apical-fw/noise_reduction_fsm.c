/*
 * The ISP firmware of T10, T20 and T30: the noise reduction machine's states.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void noise_reduction_fsm_clear(struct noise_reduction_fsm *nr)
{
}

void noise_reduction_request_interrupt(struct noise_reduction_fsm *nr, u32 mask)
{
	struct apical_fw *fw = nr->isp->fw;

	if (!fw->irq_nesting)
		system_hw_interrupts_disable();
	nr->irq_mask |= mask;
	if (!fw->irq_nesting)
		system_hw_interrupts_enable();
}

void noise_reduction_fsm_switch_state(struct noise_reduction_fsm *nr, u32 state)
{
	if (state == nr->state)
		return;
	nr->state = state;
	if (state == NOISE_REDUCTION_STATE_READY)
		noise_reduction_initialize(nr);
	else if (state == NOISE_REDUCTION_STATE_HW_INIT)
		noise_reduction_hw_init(nr);
}

void noise_reduction_fsm_process_state(struct noise_reduction_fsm *nr)
{
	if (nr->state == NOISE_REDUCTION_STATE_HW_INIT)
		noise_reduction_fsm_switch_state(nr, NOISE_REDUCTION_STATE_STOPPED);
}

u8 noise_reduction_fsm_process_event(struct noise_reduction_fsm *nr, int event)
{
	switch (event) {
	case EVENT_FRAME_END:
		if (nr->state != NOISE_REDUCTION_STATE_READY)
			return 0;
		noise_reduction_update(nr);
		break;
	case EVENT_SENSOR_NOT_READY:
		if (nr->state != NOISE_REDUCTION_STATE_READY)
			return 0;
		nr->state = NOISE_REDUCTION_STATE_STOPPED;
		break;
	case EVENT_SENSOR_READY:
		if (nr->state != NOISE_REDUCTION_STATE_STOPPED)
			return 0;
		noise_reduction_fsm_switch_state(nr, NOISE_REDUCTION_STATE_READY);
		break;
	default:
		return 0;
	}
	noise_reduction_fsm_process_state(nr);
	return 1;
}
