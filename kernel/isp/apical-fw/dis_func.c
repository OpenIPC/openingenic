/*
 * The ISP firmware of T10, T20 and T30: image stabilisation with the zones' motion of DS1.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_fpga_config.h>
#include <apical-isp/apical_isp_config.h>
#include <apical-isp/apical_metering_mem_config.h>

#include "apical_fw.h"

#define DIS_METERING_OFFSET	1392	/* the motion's words in the metering memory */
#define DIS_TYPE		1

void dis_initialize(struct dis_fsm *dis)
{
	struct dis_settings settings;

	dis_get_default_settings(&settings);
	if (dis_open(&dis->context, settings, DIS_TYPE))
		return;

	apical_fpga_horizontal_shift_enable_write(1);
	dis->repeat_irq_mask = 1 << APICAL_IRQ_FRAME_WRITER_FR | 1 << APICAL_IRQ_FRAME_WRITER_DS;
	dis_request_interrupt(dis, dis->repeat_irq_mask);
	dis->enable = 0;
}

/* Read what the hardware found, two words for each zone. */
void dis_update_stats(struct dis_fsm *dis)
{
	int cols = apical_isp_mve_zone_cols_read();
	int rows = apical_isp_mve_zone_rows_read();
	int i, blocks = cols * rows;

	if (dis->busy) {
		dis->dropped++;
		return;
	}

	dis->busy = 1;
	if (blocks <= dis->max_blocks) {
		for (i = 0; i < blocks; i++) {
			struct dis_block *block = &dis->blocks[i];
			u32 motion, diff;

			motion = apical_metering_mem_array_data_read(DIS_METERING_OFFSET + 2 * i);
			diff = apical_metering_mem_array_data_read(DIS_METERING_OFFSET + 2 * i + 1);
			block->motion.x = (s8)motion;
			block->motion.y = (s8)(motion >> 16);
			block->min_diff = diff & 0xffff;
			/* signed, unlike min_diff */
			block->max_diff = (s32)diff >> 16;
			block->reserved = block->max_diff;
			block->valid = 1;
		}
	}
	dis->busy = 0;
	apical_isp_raise_event(dis->isp, EVENT_DIS_STATS_READY);
}

/* Follow the number of zones. */
int dis_update_settings(struct dis_fsm *dis)
{
	struct dis_settings settings;
	u32 cols, rows;

	if (!dis || dis->enable != 1 || !dis->context)
		return 0;

	cols = apical_isp_mve_zone_cols_read();
	rows = apical_isp_mve_zone_rows_read();
	if (cols == dis->cols && rows == dis->rows)
		return 0;

	dis->rows = rows;
	dis->cols = cols;
	dis_get_settings(dis->context, &settings);
	settings.cols = apical_isp_mve_zone_cols_read();
	settings.rows = apical_isp_mve_zone_rows_read();
	dis_set_settings(dis->context, &settings);
	return 0;
}

int dis_update_output(struct dis_fsm *dis, struct dis_vector correction, struct dis_vector motion)
{
	dis->correction = correction;
	dis->motion = motion;
	dis->result_addr = dis->frame_addr;
	stab.global_dis_x = correction.x;
	stab.global_dis_y = correction.y;
	return 0;
}

void dis_analyze_stats(struct dis_fsm *dis)
{
	struct dis_vector correction = { 0, 0 }, motion = { 0, 0 };

	if (!dis)
		return;

	if (dis->enable != 1) {
		if (dis->reset) {
			dis_reset(dis->context);
			dis->reset = 0;
		}
		return;
	}
	if (!dis->context)
		return;
	if (dis->busy) {
		dis->dropped++;
		return;
	}

	dis->busy = 1;
	dis_update_settings(dis);
	if (!dis_analyze(dis->context, dis->blocks, &correction, &motion))
		dis_update_output(dis, correction, motion);
	dis->busy = 0;
}

void dis_fsm_process_interrupt(struct dis_fsm *dis, u8 irq)
{
	if (irq != APICAL_IRQ_FRAME_WRITER_DS)
		return;
	dis->frame_addr = apical_isp_ds1_dma_writer_wbase_curr_read();
	dis_update_stats(dis);
}
