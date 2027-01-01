/*
 * The ISP's set-up for two exposures of a frame that are stitched (WDR).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

/* black_level: that of both exposures */
void apical_wdr_fs_isp_setup(u16 black_level)
{
	/* stop the input */
	apical_isp_input_port_mode_request_write(0);
	while (apical_isp_input_port_mode_status_read())
		;

	/* the long exposure waits in memory */
	apical_isp_frame_stitch_frame_buffer_base_mode_write(5);
	apical_isp_frame_stitch_frame_buffer_frame_write_on_write(1);
	apical_isp_frame_stitch_frame_buffer_frame_read_on_write(1);
	apical_isp_frame_stitch_frame_buffer_active_width_write(apical_isp_top_active_width_read());
	apical_isp_frame_stitch_frame_buffer_active_height_write(apical_isp_top_active_height_read());

	apical_isp_frame_stitch_black_level_long_write(black_level);
	apical_isp_frame_stitch_black_level_short_write(black_level);
	apical_isp_frame_stitch_black_level_out_write(*(u16 *)_GET_UINT_PTR(_CALIBRATION_BLACK_LEVEL_FS));

	apical_isp_raw_frontend_line_thresh_write(RAW_FE_LINE_THRES);
	apical_isp_raw_frontend_hp_blend_write(RAW_FE_HP_BLEND);
	apical_isp_raw_frontend_hpdev_threshold_write(RAW_FE_HPDEV_THRES);
	apical_isp_top_config_buffer_mode_write(2);
}
