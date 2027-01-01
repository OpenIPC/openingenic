/*
 * The ISP firmware of T10, T20 and T30: the crop and scaler machine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __CROP_FSM_H__
#define __CROP_FSM_H__

#include <linux/types.h>

struct apical_isp;

enum crop_state {
	CROP_STATE_NEW_SIZE		= 0,	/* never entered */
	CROP_STATE_READY		= 1,
	CROP_STATE_UPDATE		= 2,	/* set the sizes after this frame */
	CROP_STATE_STOPPED		= 3,
	CROP_STATE_INIT			= 4,
};

struct crop_window {
	u8 enable;
	u16 xsize;
	u16 ysize;
	u16 xoffset;
	u16 yoffset;
};						/* 10 */

struct crop_scaler {
	u8 enable;
	u16 width;				/* of the output */
	u16 height;
};						/* 6 */

/* The full resolution output and the two that can be scaled down. */
struct crop_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	struct crop_window fr;			/* 16 */
	u16 fr_width;				/* 26: what comes out */
	u16 fr_height;
	struct crop_window ds1;			/* 30 */
	struct crop_scaler ds1_scaler;		/* 40 */
	u16 ds1_width;				/* 46 */
	u16 ds1_height;
	struct crop_window ds2;			/* 50 */
	struct crop_scaler ds2_scaler;		/* 60 */
	u16 ds2_width;				/* 66 */
	u16 ds2_height;
};						/* 72 */

void _update_fr(struct crop_fsm *crop);
void _update_ds(struct crop_fsm *crop);
void _update_ds2(struct crop_fsm *crop);
void crop_resolution_changed(struct crop_fsm *crop);
void crop_initialize(struct crop_fsm *crop);

#endif /* __CROP_FSM_H__ */
