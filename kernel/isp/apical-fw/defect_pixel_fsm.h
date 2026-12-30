/*
 * The ISP firmware of T10, T20 and T30: the defect pixel machine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __DEFECT_PIXEL_FSM_H__
#define __DEFECT_PIXEL_FSM_H__

#include <linux/types.h>

struct apical_isp;

enum defect_pixel_state {
	DEFECT_PIXEL_STATE_INIT		= 0,
	DEFECT_PIXEL_STATE_STOPPED	= 1,
	DEFECT_PIXEL_STATE_READY	= 2,
	DEFECT_PIXEL_STATE_UPDATE	= 3,
};

/* the search for defect pixels that the API can ask for */
enum defect_pixel_calibration {
	DEFECT_PIXEL_CALIBRATION_OFF	= 0,
	DEFECT_PIXEL_CALIBRATION_WAIT	= 1,	/* for a dark picture */
	DEFECT_PIXEL_CALIBRATION_RUNS	= 2,
};

struct defect_pixel_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	u8 frames;				/* 16: to the next step */
	u16 threshold;				/* 18 */
	u8 calibration;				/* 20: cmos keeps the exposure while set */
	u32 saved_temper;			/* 24: the target before, never put back */
	u32 reserved;
};						/* 32 */

int defect_pixel_table_read(u32 *table, u32 count);
int defect_pixel_table_write(const u32 *table, u32 count);
void defect_pixel_initialize(struct defect_pixel_fsm *dp);
void defect_pixel_update(struct defect_pixel_fsm *dp);

#endif /* __DEFECT_PIXEL_FSM_H__ */
