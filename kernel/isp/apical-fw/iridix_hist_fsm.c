/*
 * The ISP firmware of T10, T20 and T30: the states of the tone mapping.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_calibrations.h>

#include "apical_fw.h"

void iridix_fsm_clear(struct iridix_fsm *iridix)
{
	iridix->strength = IRIDIX_STRENGTH_TARGET;
	iridix->strength_sum = _GET_UCHAR_PTR(_CALIBRATION_IRIDIX_AVG_COEF)[0] *
			       IRIDIX_STRENGTH_TARGET;
	iridix->mode = 0;
}

void iridix_request_interrupt(struct iridix_fsm *iridix, u32 mask)
{
	if (!iridix->isp->fw->irq_nesting)
		system_hw_interrupts_disable();
	iridix->irq_mask |= mask;
	if (!iridix->isp->fw->irq_nesting)
		system_hw_interrupts_enable();
}

void iridix_fsm_switch_state(struct iridix_fsm *iridix, u32 state)
{
	if (state == iridix->state)
		return;
	iridix->state = state;
	if (state == IRIDIX_STATE_INIT)
		iridix_initialize(iridix);
	else if (state == IRIDIX_STATE_UPDATE)
		iridix_update(iridix);
}

void iridix_fsm_process_state(struct iridix_fsm *iridix)
{
	if (iridix->state == IRIDIX_STATE_INIT)
		iridix_fsm_switch_state(iridix, IRIDIX_STATE_STOPPED);
	else if (iridix->state == IRIDIX_STATE_UPDATE)
		iridix_fsm_switch_state(iridix, IRIDIX_STATE_READY);
}

/* Returns 1 if the event was used. */
u8 iridix_fsm_process_event(struct iridix_fsm *iridix, int event)
{
	if (event == EVENT_SENSOR_READY && iridix->state == IRIDIX_STATE_STOPPED)
		iridix->state = IRIDIX_STATE_READY;
	else if (event == EVENT_CMOS_GAINS_UPDATED && iridix->state == IRIDIX_STATE_READY)
		iridix_fsm_switch_state(iridix, IRIDIX_STATE_UPDATE);
	else if (event == EVENT_SENSOR_NOT_READY && iridix->state == IRIDIX_STATE_READY)
		iridix->state = IRIDIX_STATE_STOPPED;
	else
		return 0;
	iridix_fsm_process_state(iridix);
	return 1;
}
