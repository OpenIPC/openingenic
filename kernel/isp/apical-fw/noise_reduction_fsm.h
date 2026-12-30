/*
 * The ISP firmware of T10, T20 and T30: the noise reduction machine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __NOISE_REDUCTION_FSM_H__
#define __NOISE_REDUCTION_FSM_H__

#include <linux/types.h>

struct apical_isp;

enum noise_reduction_state {
	NOISE_REDUCTION_STATE_STOPPED	= 0,
	NOISE_REDUCTION_STATE_READY	= 1,
	NOISE_REDUCTION_STATE_HW_INIT	= 2,
};

/* sinter reduces noise within a frame, temper from frame to frame */
struct noise_reduction_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	s16 temper_thresh_long;			/* 16: for the long exposure */
	s16 temper_thresh_short;		/* 18: for the short one */
	s16 sinter_thresh_long;			/* 20 */
	s16 sinter_thresh_short;		/* 22 */
	u8 short_ratio;				/* 24: only set, as long_ratio */
	u8 long_ratio;				/* 25 */
	u8 long_ratio_factor;			/* 26: Q6 */
	u8 reserved;				/* 27: only set */
	u8 sinter_strength;			/* 28: only set */
	u16 temper_target;			/* 30 */
	u16 sinter_target;			/* 32 */
	u8 sinter_enable;			/* 34 */
	u8 temper_enable;			/* 35 */
};						/* 36 */

void dynamic_dpc_strength_calculate(struct noise_reduction_fsm *nr);
void stitching_error_calculate(struct noise_reduction_fsm *nr);
void sinter_strength_calculate(struct noise_reduction_fsm *nr);
void temper_strength_calculate(struct noise_reduction_fsm *nr);
void noise_reduction_hw_init(struct noise_reduction_fsm *nr);
void noise_reduction_initialize(struct noise_reduction_fsm *nr);
void noise_reduction_update(struct noise_reduction_fsm *nr);

#endif /* __NOISE_REDUCTION_FSM_H__ */
