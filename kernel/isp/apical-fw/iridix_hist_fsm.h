/*
 * The ISP firmware of T10, T20 and T30: the tone mapping (iridix) machine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __IRIDIX_HIST_FSM_H__
#define __IRIDIX_HIST_FSM_H__

#include <linux/types.h>

struct apical_isp;

enum iridix_state {
	IRIDIX_STATE_INIT		= 0,
	IRIDIX_STATE_STOPPED		= 1,
	IRIDIX_STATE_READY		= 2,
	IRIDIX_STATE_UPDATE		= 3,
};

struct iridix_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	u16 strength;				/* 16: the target, Q8 */
	u32 strength_sum;			/* 20: its running average * n */
	u32 mode;				/* 24: for the API */
};						/* 28 */

void iridix_init_pre_post_gamma(struct iridix_fsm *iridix);
void iridix_initialize(struct iridix_fsm *iridix);
u16 iridix_control_strength_calculate(struct iridix_fsm *iridix);
void iridix_update(struct iridix_fsm *iridix);

#endif /* __IRIDIX_HIST_FSM_H__ */
