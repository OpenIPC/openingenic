/*
 * The ISP firmware of T10, T20 and T30: the image stabilisation machine's states.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

void dis_fsm_clear(struct dis_fsm *dis)
{
	dis->context = NULL;
	dis->rows = 0;
	dis->cols = 0;
	dis->frame_addr = 0;
	dis->busy = 0;
	dis->dropped = 0;
	dis->max_blocks = DIS_MAX_BLOCKS;
}

void dis_request_interrupt(struct dis_fsm *dis, u32 mask)
{
	struct apical_fw *fw = dis->isp->fw;

	if (!fw->irq_nesting)
		system_hw_interrupts_disable();
	dis->irq_mask |= mask;
	if (!fw->irq_nesting)
		system_hw_interrupts_enable();
}

void dis_fsm_switch_state(struct dis_fsm *dis, u32 state)
{
	if (state == dis->state)
		return;
	dis->state = state;
	if (state == DIS_STATE_INIT)
		dis_initialize(dis);
	else if (state == DIS_STATE_ANALYZE)
		dis_analyze_stats(dis);
}

void dis_fsm_process_state(struct dis_fsm *dis)
{
	if (dis->state == DIS_STATE_INIT)
		dis_fsm_switch_state(dis, DIS_STATE_STOPPED);
	else if (dis->state == DIS_STATE_ANALYZE)
		dis_fsm_switch_state(dis, DIS_STATE_READY);
}

u8 dis_fsm_process_event(struct dis_fsm *dis, int event)
{
	switch (event) {
	case EVENT_DIS_STATS_READY:
		if (dis->state != DIS_STATE_READY)
			return 0;
		dis_fsm_switch_state(dis, DIS_STATE_ANALYZE);
		break;
	case EVENT_SENSOR_NOT_READY:
		if (dis->state != DIS_STATE_READY)
			return 0;
		dis->state = DIS_STATE_STOPPED;
		break;
	case EVENT_SENSOR_READY:
		if (dis->state != DIS_STATE_STOPPED)
			return 0;
		dis->state = DIS_STATE_READY;
		break;
	default:
		return 0;
	}
	dis_fsm_process_state(dis);
	return 1;
}
