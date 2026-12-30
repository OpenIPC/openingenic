/*
 * The ISP firmware of T10, T20 and T30: the machine of the LED flash.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __FLASH_FSM_H__
#define __FLASH_FSM_H__

#include <linux/types.h>

struct apical_isp;

enum flash_state {
	FLASH_STATE_INIT		= 0,
	FLASH_STATE_READY		= 1,
	FLASH_STATE_UPDATE		= 2,
	FLASH_STATE_IDLE		= 3,
};

struct flash_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	u8 mode;		/* 16: FLASH_DISABLE, _CONTINUOUS or _MODE1 */
	u8 step;				/* 17: of the single flash */
	s32 exposure_without;			/* 20: AE's result before it, log2 */
	s32 exposure_last;			/* 24: ... at the last step */
	u16 steps;				/* 28: how many it took */
	u32 reserved;
};						/* 36 */

void flash_initialize(struct flash_fsm *flash);
void flash_processing(struct flash_fsm *flash);

#endif /* __FLASH_FSM_H__ */
