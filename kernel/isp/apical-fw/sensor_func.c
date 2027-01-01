/*
 * The ISP firmware of T10, T20 and T30: starting the sensor and its black level.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/delay.h>

#include <apical-isp/apical_calibrations.h>
#include <apical-isp/apical_fpga_config.h>
#include "apical_modulation.h"

#include "apical_fw.h"

void init_sensor_interface(sensor_ApicalDefault_iface_ptr_t iface);

void sensor_sync_get_output_resolution(struct sensor_fsm *sensor, image_resolution_t *res)
{
	if (sensor->output_height == 720) {
		res->width = 1280;
		res->height = 720;
	} else {
		res->width = 1920;
		res->height = 1080;
	}
}

void apply_dvi_sync_param(const struct dvi_sync_param *sync)
{
	apical_ext_sync_total_width_write(sync->total_width);
	apical_ext_sync_total_height_write(sync->total_height);
	apical_ext_sync_active_width_write(sync->active_width);
	apical_ext_sync_active_height_write(sync->active_height);
	apical_ext_sync_h_front_porch_write(sync->h_front_porch);
	apical_ext_sync_v_front_porch_write(sync->v_front_porch);
	apical_ext_sync_h_sync_width_write(sync->h_sync_width);
	apical_ext_sync_v_sync_width_write(sync->v_sync_width);
	apical_ext_sync_offset_x_write(sync->offset_x);
	apical_ext_sync_offset_y_write(sync->offset_y);
}

void apply_dvi_fpga_sync_param(const struct dvi_sync_param *sync)
{
	apical_fpga_fpga_sync_total_width_write(sync->total_width);
	apical_fpga_fpga_sync_total_height_write(sync->total_height);
	apical_fpga_fpga_top_active_width_write(sync->active_width);
	apical_fpga_fpga_top_active_height_write(sync->active_height);
	apical_fpga_fpga_sync_h_front_porch_write(sync->h_front_porch);
	apical_fpga_fpga_sync_v_front_porch_write(sync->v_front_porch);
	apical_fpga_fpga_sync_h_sync_width_write(sync->h_sync_width);
	apical_fpga_fpga_sync_v_sync_width_write(sync->v_sync_width);
	apical_fpga_fpga_sync_offset_x_write(sync->offset_x);
	apical_fpga_fpga_sync_offset_y_write(sync->offset_y);
}

/* The output is 720 or 1080 lines high, and never higher than the picture. */
void sensor_init_output(struct sensor_fsm *sensor, int height)
{
	int active = sensor->ctrl.param.active.height;

	if (height != 720 && height != 1080)
		height = active < 1080 ? 720 : 1080;
	if (active < height)
		height = 720;
	sensor->output_height = height;
}

void sensor_hw_init(struct sensor_fsm *sensor)
{
	sensor_control_t *ctrl = &sensor->ctrl;

	apical_isp_input_port_mode_request_write(2);
	sensor->is_streaming = 0;
	sensor_init(ctrl);
	ctrl->sbus.p_control = sensor->isp->fw;
	init_sensor_interface(&sensor->iface);
	sensor->iface.mipi_i2c_bus.p_control = sensor->isp->fw;
	reset_sensor_interface(&sensor->iface);
	ctrl->hw_reset_enable();
	load_sensor_interface(&sensor->iface, sensor->mode);
	usleep_range(1000, 1100);
	ctrl->hw_reset_disable();
	usleep_range(1000, 1100);

	ctrl->set_mode(&ctrl->sbus, sensor->mode, &ctrl->param);
	ctrl->set_wdr_mode(&ctrl->sbus, WDR_MODE_LINEAR, &ctrl->param);
	ctrl->disable_isp(&ctrl->sbus);

	/* the limits of the API are Q5 */
	stab.global_max_sensor_analog_gain =
		round_shift(ctrl->param.again_log2_max, LOG2_GAIN_SHIFT - LIN_EQUATION_FRACTION_SIZE);
	stab.global_max_sensor_digital_gain =
		round_shift(ctrl->param.dgain_log2_max, LOG2_GAIN_SHIFT - LIN_EQUATION_FRACTION_SIZE);
}

/* A black level for the sensor's analog gain, log2 and Q5. */
static u16 sensor_black_level(u32 table, u16 again)
{
	const modulation_entry_t *entries = _GET_MOD_ENTRY16_PTR(table);

	return calc_modulation_u16(again, entries, _GET_ROWS(table));
}

void sensor_update_black(struct sensor_fsm *sensor)
{
	u32 wdr_mode = sensor->isp->general.wdr_mode;
	u16 again = sensor->isp->cmos.again_log2 >> (LOG2_GAIN_SHIFT - LIN_EQUATION_FRACTION_SIZE);
	u32 r = _GET_HDR_TABLE_INDEX(_CALIBRATION_BLACK_LEVEL_R_START, wdr_mode);
	u32 b = _GET_HDR_TABLE_INDEX(_CALIBRATION_BLACK_LEVEL_B_START, wdr_mode);
	u32 gr = _GET_HDR_TABLE_INDEX(_CALIBRATION_BLACK_LEVEL_GR_START, wdr_mode);
	u32 gb = _GET_HDR_TABLE_INDEX(_CALIBRATION_BLACK_LEVEL_GB_START, wdr_mode);

	apical_isp_offset_black_00_write(sensor_black_level(r, again));
	apical_isp_offset_black_01_write(sensor_black_level(gr, again));
	apical_isp_offset_black_10_write(sensor_black_level(gb, again));
	apical_isp_offset_black_11_write(sensor_black_level(b, again));
	apical_isp_digital_gain_offset_write(sensor_black_level(gr, again) << BLACK_LEVEL_SHIFT_DG);
}

void sensor_sw_init(struct sensor_fsm *sensor)
{
	sensor_control_t *ctrl = &sensor->ctrl;

	apical_isp_top_active_width_write(ctrl->param.active.width);
	apical_isp_top_active_height_write(ctrl->param.active.height);
	apical_isp_input_port_hc_size0_write(ctrl->param.active.width);
	apical_isp_input_port_hc_size1_write(ctrl->param.active.width);
	apical_isp_input_port_vc_size_write(ctrl->param.active.height);
	sensor_init_output(sensor, sensor->output_height);

	apical_wdr_fs_isp_setup(ctrl->read_black_pedestal(&ctrl->sbus, 0, 0));
	apical_isp_input_port_mode_request_write(1);
	sensor_update_black(sensor);
}

void sensor_load_vars(struct sensor_fsm *sensor)
{
}

void sensor_start_calibrate(struct sensor_fsm *sensor)
{
}

void sensor_stop_calibrate(struct sensor_fsm *sensor)
{
}

void sensor_fps_change(struct sensor_fsm *sensor)
{
}

u32 sensor_get_lines_second(struct sensor_fsm *sensor)
{
	return sensor->ctrl.get_lines_per_second(&sensor->ctrl.sbus, &sensor->ctrl.param);
}
