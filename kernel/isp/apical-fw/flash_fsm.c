/*
 * The ISP firmware of T10, T20 and T30: the states of the LED flash.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void flash_fsm_clear(struct flash_fsm *flash)
{
	flash->step = 0;
}

void flash_request_interrupt(struct flash_fsm *flash, u32 mask)
{
	if (!flash->isp->fw->irq_nesting)
		system_hw_interrupts_disable();
	flash->irq_mask |= mask;
	if (!flash->isp->fw->irq_nesting)
		system_hw_interrupts_enable();
}

void flash_fsm_switch_state(struct flash_fsm *flash, u32 state)
{
	if (state == flash->state)
		return;
	flash->state = state;
	if (state == FLASH_STATE_INIT)
		flash_initialize(flash);
	else if (state == FLASH_STATE_UPDATE)
		flash_processing(flash);
}

void flash_fsm_process_state(struct flash_fsm *flash)
{
	if (flash->state == FLASH_STATE_INIT)
		flash_fsm_switch_state(flash, FLASH_STATE_IDLE);
	else if (flash->state == FLASH_STATE_UPDATE)
		flash_fsm_switch_state(flash, FLASH_STATE_READY);
}

/* Returns 1 if the event was used. */
u8 flash_fsm_process_event(struct flash_fsm *flash, int event)
{
	if (event == EVENT_FLASH_REQUEST && flash->state == FLASH_STATE_IDLE)
		flash->state = FLASH_STATE_READY;
	else if (event == EVENT_FLASH_DONE && flash->state == FLASH_STATE_READY)
		flash->state = FLASH_STATE_IDLE;
	else if (event == EVENT_EXPOSURE_CHANGED && flash->state == FLASH_STATE_READY)
		flash_fsm_switch_state(flash, FLASH_STATE_UPDATE);
	else
		return 0;
	flash_fsm_process_state(flash);
	return 1;
}
