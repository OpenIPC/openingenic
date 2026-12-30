/*
 * The ISP firmware of T10, T20 and T30: the search for defect pixels and their table.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_defect_pixel_mem_config.h>
#include <apical-isp/apical_isp_config.h>

#include "apical_fw.h"

#define DEFECT_PIXEL_TABLE_SIZE		4096
#define DEFECT_PIXEL_SETTLE_FRAMES	16	/* after a new threshold */
#define DEFECT_PIXEL_START_FRAMES	8	/* so many before their end */

int defect_pixel_table_read(u32 *table, u32 count)
{
	u32 i;

	if (!table)
		return -1;
	count = min_t(u32, count, DEFECT_PIXEL_TABLE_SIZE);
	for (i = 0; i < count; i++)
		table[i] = apical_defect_pixel_mem_array_data_read(i);
	return 0;
}

int defect_pixel_table_write(const u32 *table, u32 count)
{
	u32 i;

	if (!table)
		return -1;
	count = min_t(u32, count, DEFECT_PIXEL_TABLE_SIZE);
	for (i = 0; i < count; i++)
		apical_defect_pixel_mem_array_data_write(i, table[i]);

	/* the register has 12 bits: a full table counts as an empty one */
	apical_isp_defect_pixel_defect_pixel_count_in_write(count);
	apical_isp_defect_pixel_pointer_reset_write(1);
	apical_isp_defect_pixel_pointer_reset_write(0);
	return 0;
}

void defect_pixel_initialize(struct defect_pixel_fsm *dp)
{
	apical_isp_raw_frontend_ge_enable_write(1);
	apical_isp_raw_frontend_dp_enable_write(1);
	dp->threshold = 64;
	apical_isp_defect_pixel_enable_write(1);
	apical_isp_raw_frontend_dp_threshold_write(dp->threshold);
	dp->calibration = DEFECT_PIXEL_CALIBRATION_OFF;
}

/*
 * Once the API asks for a calibration: make the picture dark, start the
 * detection and lower the threshold every 16 frames.  Nothing ends it.
 */
void defect_pixel_update(struct defect_pixel_fsm *dp)
{
	if (stab.global_calibrate_bad_pixels != 1)
		return;

	if (dp->calibration == DEFECT_PIXEL_CALIBRATION_OFF) {
		cmos_set_exposure_target(&dp->isp->cmos, 0, 0);
		dp->calibration = DEFECT_PIXEL_CALIBRATION_WAIT;
		dp->frames = DEFECT_PIXEL_SETTLE_FRAMES;
		dp->saved_temper = stab.global_temper_threshold_target;
		stab.global_temper_threshold_target = 255;
		dp->threshold = 256;
		apical_isp_raw_frontend_dp_threshold_write(dp->threshold);
		return;
	}

	if (dp->frames <= DEFECT_PIXEL_START_FRAMES) {
		if (dp->calibration == DEFECT_PIXEL_CALIBRATION_WAIT) {
			dp->calibration = DEFECT_PIXEL_CALIBRATION_RUNS;
			apical_isp_defect_pixel_enable_write(1);
			apical_isp_defect_pixel_pointer_reset_write(1);
			apical_isp_defect_pixel_pointer_reset_write(0);
			apical_isp_defect_pixel_detection_trigger_write(1);
		} else if (dp->frames == 0) {
			/* how many were found; not used */
			apical_isp_defect_pixel_defect_pixel_count_read();
			dp->threshold = dp->threshold * 15 >> 4;
			apical_isp_raw_frontend_dp_threshold_write(dp->threshold);
			dp->frames = DEFECT_PIXEL_SETTLE_FRAMES;
		}
	}
	dp->frames--;
}
