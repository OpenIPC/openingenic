/*
 * The ISP firmware of T10, T20 and T30: the sharpening and antifog machine's states.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void sharpening_fsm_clear(struct sharpening_fsm *sharp)
{
	sharp->strength_scale = 128;
	sharp->strength = 128;
	sharp->antifog_mode = 0;
	sharp->dark_margin = 10;
	sharp->bright_full = 230;
	sharp->dark_share = 5;
	sharp->bright_share = 10;
	sharp->dark_limit_share = 10;
	sharp->bright_limit_share = 10;
	sharp->dark_scale = 1;
	sharp->bright_scale = 1;
	sharp->reserved3 = 0;
	sharp->black = 0;
	sharp->gain = 256;
	sharp->gamma_bits = 12;
}

void sharpening_request_interrupt(struct sharpening_fsm *sharp, u32 mask)
{
	struct apical_fw *fw = sharp->isp->fw;

	if (!fw->irq_nesting)
		system_hw_interrupts_disable();
	sharp->irq_mask |= mask;
	if (!fw->irq_nesting)
		system_hw_interrupts_enable();
}

void sharpening_fsm_switch_state(struct sharpening_fsm *sharp, u32 state)
{
	u32 old = sharp->state;

	if (state == old)
		return;
	sharp->state = state;
	if (old == SHARPENING_STATE_INIT)
		apical_isp_raise_event(sharp->isp, EVENT_SHARPENING_READY);

	if (state == SHARPENING_STATE_INIT)
		sharpening_initialize(sharp);
	else if (state == SHARPENING_STATE_UPDATE)
		sharpening_update(sharp);
}

void sharpening_fsm_process_state(struct sharpening_fsm *sharp)
{
	switch (sharp->state) {
	case SHARPENING_STATE_INIT:
		sharpening_fsm_switch_state(sharp, SHARPENING_STATE_STOPPED);
		break;
	case SHARPENING_STATE_UPDATE:
	case SHARPENING_STATE_REQUEST:
		sharpening_fsm_switch_state(sharp, SHARPENING_STATE_READY);
		break;
	}
}

u8 sharpening_fsm_process_event(struct sharpening_fsm *sharp, int event)
{
	u32 from = SHARPENING_STATE_READY, to;

	switch (event) {
	case EVENT_FRAME_END:
		to = SHARPENING_STATE_UPDATE;
		break;
	case EVENT_SENSOR_NOT_READY:
		to = SHARPENING_STATE_STOPPED;
		break;
	case EVENT_SENSOR_READY:
		from = SHARPENING_STATE_STOPPED;
		to = SHARPENING_STATE_READY;
		break;
	case EVENT_SHARPENING_UPDATE:
		to = SHARPENING_STATE_REQUEST;
		break;
	default:
		return 0;
	}
	if (sharp->state != from)
		return 0;
	sharpening_fsm_switch_state(sharp, to);
	sharpening_fsm_process_state(sharp);
	return 1;
}
