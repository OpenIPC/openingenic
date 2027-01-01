/*
 * The ISP firmware of T10, T20 and T30: the states of the automatic exposure.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

static int ae_updates(u32 state)
{
	return state >= AE_STATE_UPDATE && state <= AE_STATE_EXPOSURE;
}

void AE_fsm_clear(struct AE_fsm *ae)
{
	ae->integrator = 0;
	ae->new_integrator = 0;
	ae->exposure_ratio = EXPOSURE_RATIO_ONE;
	ae->exposure_ratio_sum = EXPOSURE_RATIO_ONE;
	ae->error_log2 = 0;
	ae->exposure_log2 = 0;
	ae->center_zones = AE_CENTER_ZONES;
	ae->copy_hist = 0;
}

void AE_request_interrupt(struct AE_fsm *ae, u32 mask)
{
	if (!ae->isp->fw->irq_nesting)
		system_hw_interrupts_disable();
	ae->irq_mask |= mask;
	if (!ae->isp->fw->irq_nesting)
		system_hw_interrupts_enable();
}

void AE_fsm_switch_state(struct AE_fsm *ae, u32 state)
{
	u32 old = ae->state;

	if (state == old)
		return;
	ae->state = state;

	if (ae_updates(old) && !ae_updates(state))
		apical_isp_raise_event(ae->isp, EVENT_EXPOSURE_CHANGED);

	switch (state) {
	case AE_STATE_INIT:
		ae_initialize(ae);
		break;
	case AE_STATE_WAIT_STATS:
		AE_request_interrupt(ae, APICAL_IRQ_MASK(APICAL_IRQ_AE_STATS));
		break;
	case AE_STATE_TARGET:
		ae_calculate_target(ae);
		break;
	case AE_STATE_EXPOSURE:
		ae_calculate_exposure(ae);
		break;
	}
}

/* Go on until a state has to wait for an event. */
void AE_fsm_process_state(struct AE_fsm *ae)
{
	u32 state = ae->state;

	for (;;) {
		switch (state) {
		case AE_STATE_INIT:
			state = AE_STATE_STOPPED;
			break;
		case AE_STATE_TARGET:
			state = AE_STATE_EXPOSURE;
			break;
		case AE_STATE_EXPOSURE:
			state = AE_STATE_WAIT_STATS;
			break;
		default:
			return;
		}
		AE_fsm_switch_state(ae, state);
	}
}

/* Returns 1 if the event was used. */
u8 AE_fsm_process_event(struct AE_fsm *ae, int event)
{
	if (event == EVENT_SENSOR_NOT_READY && ae->state == AE_STATE_WAIT_STATS)
		AE_fsm_switch_state(ae, AE_STATE_STOPPED);
	else if (event == EVENT_SENSOR_READY && ae->state == AE_STATE_STOPPED)
		AE_fsm_switch_state(ae, AE_STATE_WAIT_STATS);
	else if (event == EVENT_AE_STATS_READY && ae->state == AE_STATE_WAIT_STATS)
		AE_fsm_switch_state(ae, AE_STATE_TARGET);
	else
		return 0;
	AE_fsm_process_state(ae);
	return 1;
}
