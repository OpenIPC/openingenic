/*
 * The ISP firmware of T10, T20 and T30: the image stabilisation machine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __DIS_FSM_H__
#define __DIS_FSM_H__

#include <linux/types.h>

#include "dis.h"

struct apical_isp;

enum dis_state {
	DIS_STATE_INIT			= 0,
	DIS_STATE_STOPPED		= 1,
	DIS_STATE_READY			= 2,
	DIS_STATE_ANALYZE		= 4,
};

struct dis_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	struct dis_context *context;		/*   16 */
	u32 rows;				/*   20: zones of the motion estimation */
	u32 cols;				/*   24 */
	u32 frame_addr;				/*   28: the last frame of DS1 */
	u32 busy;				/*   32: blocks is being used */
	u32 dropped;				/*   36: frames missed while it was */
	s32 max_blocks;				/*   40 */
	struct dis_block blocks[DIS_MAX_BLOCKS]; /* 44 */
	struct dis_vector correction;		/* 6188 */
	struct dis_vector motion;		/* 6196: as measured */
	u32 result_addr;			/* 6204: the frame they belong to */
	u32 enable;				/* 6208: by the API */
	u32 reset;				/* 6212: ... which has just changed it */
};						/* 6216 */

void dis_initialize(struct dis_fsm *dis);
void dis_update_stats(struct dis_fsm *dis);
int dis_update_settings(struct dis_fsm *dis);
int dis_update_output(struct dis_fsm *dis, struct dis_vector correction, struct dis_vector motion);
void dis_analyze_stats(struct dis_fsm *dis);

#endif /* __DIS_FSM_H__ */
