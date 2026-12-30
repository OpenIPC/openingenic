/*
 * The ISP firmware of T10, T20 and T30: the machine for the WDR mode and the API.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __GENERAL_FSM_H__
#define __GENERAL_FSM_H__

#include <linux/types.h>

#include "apical_sbus.h"

struct apical_isp;

enum general_state {
	GENERAL_STATE_INIT		= 0,
	GENERAL_STATE_READY		= 1,
};

struct general_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	u16 color_mode;				/* 16: API value, NORMAL... */
	u16 scene_mode;				/* 18: API value, AUTO... */
	u32 reserved;
	u32 reg_addr;				/* 24: the API's register access */
	u16 reg_size;				/* 28: bits */
	u16 reg_source;				/* 30: SENSOR, ISP... */
	u16 reg_value;
	u16 reserved2;
	apical_sbus_t isp_sbus;			/* 36 */
	u8 wdr_mode;				/* 60: WDR_MODE_* in use */
	u8 antifog_preset;			/* 61 */
	u8 antifog_mode;			/* 62 */
	u8 wdr_mode_req;			/* 63: from the next frame on */
	u8 wdr_auto;				/* 64: switch by the histogram */
	u8 wdr_switch_frames;			/* 65: how long it would switch */
};						/* 68 */

void apical_switch_wdr_mode(u32 wdr_mode);
void general_initialize(struct general_fsm *general);
void general_frame_start(struct general_fsm *general);
void general_frame_end(struct general_fsm *general);
u16 calc_fe_lut_output(struct general_fsm *general, u16 val);
u16 calc_fe_lut_input(struct general_fsm *general, u16 val);

#endif /* __GENERAL_FSM_H__ */
