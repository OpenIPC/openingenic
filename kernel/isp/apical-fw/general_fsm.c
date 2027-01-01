/*
 * The ISP firmware of T10, T20 and T30: the states of the WDR mode machine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void general_fsm_clear(struct general_fsm *general)
{
	general->reg_addr = 0;
	general->reg_size = 8;
	general->reg_source = 0;
	general->reg_value = 0;
	general->reserved2 = 0;
	general->wdr_mode = ISP_WDR_DEFAULT_MODE;
	general->antifog_preset = 0;
	general->antifog_mode = 0;
	general->wdr_mode_req = ISP_WDR_DEFAULT_MODE;
	general->wdr_auto = 0;
	general->wdr_switch_frames = 0;
}

void general_request_interrupt(struct general_fsm *general, u32 mask)
{
	if (!general->isp->fw->irq_nesting)
		system_hw_interrupts_disable();
	general->irq_mask |= mask;
	if (!general->isp->fw->irq_nesting)
		system_hw_interrupts_enable();
}

void general_fsm_switch_state(struct general_fsm *general, u32 state)
{
	if (state == general->state)
		return;
	general->state = state;
	if (state == GENERAL_STATE_INIT)
		general_initialize(general);
}

void general_fsm_process_state(struct general_fsm *general)
{
	if (general->state == GENERAL_STATE_INIT)
		general_fsm_switch_state(general, GENERAL_STATE_READY);
}

/* It works from the interrupts only. */
u8 general_fsm_process_event(struct general_fsm *general, int event)
{
	return 0;
}
