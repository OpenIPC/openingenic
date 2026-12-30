/*
 * The ISP firmware as the driver sees it.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"
#include "apical_command_api.h"
#include "apical_custom_initialization.h"
#include "isp_config_seq.h"

static struct apical_fw __fw;

struct apical_fw *apical_get_fw(void)
{
	return &__fw;
}

static void disable_all_frame_buffers(void)
{
	apical_isp_temper_enable_write(0);
	apical_isp_temper_frame_buffer_frame_write_on_write(0);
}

/* The calibration tables for a resolution: SENSOR_SEQUENCE_* */
void apical_init_calibrations(uint32_t mode)
{
	bool preview = mode == SENSOR_SEQUENCE_PREVIEW_RES_MAX_FPS ||
		       mode == SENSOR_SEQUENCE_PREVIEW_RES_HALF_FPS;

	init_isp_set(preview_set_supported() && preview);
}

/* The settings, all automatic. */
void init_stab(void)
{
	stab.global_freeze_firmware = 0;
	stab.global_manual_exposure = 0;
	stab.global_manual_exposure_ratio = SYSTEM_MANUAL_EXPOSURE_RATIO_DEFAULT;
	stab.global_manual_integration_time = 0;
	stab.global_manual_sensor_analog_gain = 0;
	stab.global_manual_sensor_digital_gain = 0;
	stab.global_manual_isp_digital_gain = 0;
	stab.global_manual_directional_sharpening = 0;
	stab.global_manual_un_directional_sharpening = 0;
	stab.global_manual_iridix = 0;
	stab.global_manual_sinter = 0;
	stab.global_manual_temper = 0;
	stab.global_manual_awb = 0;
	stab.global_manual_saturation = 0;
	stab.global_antiflicker_enable = SYSTEM_ANTIFLICKER_ENABLE_DEFAULT;
	stab.global_anti_flicker_frequency = SYSTEM_ANTI_FLICKER_FREQUENCY_DEFAULT;

	stab.global_exposure_ratio = SYSTEM_EXPOSURE_RATIO_DEFAULT;
	stab.global_max_exposure_ratio = SYSTEM_MAX_EXPOSURE_RATIO_DEFAULT;
	stab.global_sensor_analog_gain = 0;
	stab.global_max_sensor_analog_gain = SYSTEM_MAX_SENSOR_ANALOG_GAIN_DEFAULT;
	stab.global_sensor_digital_gain = 0;
	stab.global_max_sensor_digital_gain = SYSTEM_MAX_SENSOR_DIGITAL_GAIN_DEFAULT;
	stab.global_isp_digital_gain = 0;
	stab.global_max_isp_digital_gain = SYSTEM_MAX_ISP_DIGITAL_GAIN_DEFAULT;

	stab.global_directional_sharpening_target = 0;
	stab.global_un_directional_sharpening_target = 0;
	stab.global_iridix_strength_target = 0;
	stab.global_sinter_threshold_target = 0;
	stab.global_temper_threshold_target = 0;
	stab.global_awb_red_gain = 128;
	stab.global_awb_blue_gain = 128;
	stab.global_saturation_target = 0;
	stab.global_ae_compensation = SYSTEM_AE_COMPENSATION_DEFAULT;
	stab.global_calibrate_bad_pixels = 0;
	stab.global_dis_x = 0;
	stab.global_dis_y = 0;
}

/* One pass of the driver's thread. */
void apical_process(void)
{
	apical_fw_process(&__fw);
}

void apical_init(void)
{
	apical_init_calibrations(SENSOR_DEFAULT_MODE);
	load_isp_sequence(SENSOR_ISP_SEQUENCE_DEFAULT_SETTINGS);
	disable_all_frame_buffers();
	apical_fw_init(&__fw);
	apical_process();
	apical_api_init_idx_array();
	init_stab();
	apical_custom_initialization();
}

/* Memory for the older frame of the noise reduction in time (temper). */
void apical_frame_buffer_configure_temper(uint32_t buf_base_addr)
{
	apical_isp_temper_frame_buffer_bank0_base_write(buf_base_addr);
	apical_isp_temper_frame_buffer_bank1_base_write(buf_base_addr);
	apical_isp_temper_frame_buffer_line_offset_write(line_offset(apical_isp_top_active_width_read(), 4));
	apical_isp_temper_enable_write(1);
	apical_isp_temper_frame_buffer_axi_port_enable_write(1);
	apical_isp_temper_frame_buffer_frame_write_on_write(1);
}

/*
 * That memory, and behind it the same for the long exposure.  The outputs'
 * memory is the driver's business: what is said about them is not used.
 */
void apical_frame_buffer_configure_all(uint32_t start_addr, uint32_t fr_buf_size, uint16_t fr_format, buffer_callback_t fr_callback,
		uint32_t ds_buf_size, uint16_t ds_format, buffer_callback_t ds_callback,
		uint32_t ds2_buf_size, uint16_t ds2_format, buffer_callback_t ds2_callback)
{
	uint16_t line = line_offset(apical_isp_top_active_width_read(), 4);
	uint32_t wdr_addr = start_addr + apical_isp_top_active_height_read() * line;

	apical_frame_buffer_configure_temper(start_addr);

	apical_isp_frame_stitch_frame_buffer_bank0_base_write(wdr_addr);
	apical_isp_frame_stitch_frame_buffer_bank1_base_write(wdr_addr);
	apical_isp_frame_stitch_frame_buffer_line_offset_write(line);
	apical_isp_frame_stitch_frame_buffer_axi_port_enable_write(1);

	matrix_yuv_coefft_write_to_hardware(&__fw.isp.matrix_yuv);
}

/*
 * The sensor changes to its full resolution.  exposure_correction, Q16, is how
 * much more light a pixel gets then.
 */
void apical_change_resolution(uint32_t exposure_correction)
{
	s32 correction_log2 = log2_fixed_to_fixed(exposure_correction, 16, LOG2_GAIN_SHIFT);
	struct apical_isp *isp = &__fw.isp;
	sensor_control_t *ctrl = &isp->sensor.ctrl;
	const image_resolution_t *active = &ctrl->param.active;
	int i;

	/* stop the input */
	apical_isp_input_port_mode_request_write(2);
	system_hw_interrupts_disable();
	__fw.irq_nesting = 1;
	disable_all_frame_buffers();

	ctrl->set_mode(&ctrl->sbus, SENSOR_SEQUENCE_FULL_RES_MAX_FPS, &ctrl->param);
	ctrl->disable_isp(&ctrl->sbus);

	apical_isp_top_active_width_write(active->width);
	apical_isp_top_active_height_write(active->height);
	apical_isp_input_port_hc_size0_write(active->width);
	apical_isp_input_port_hc_size1_write(active->width);
	apical_isp_input_port_vc_size_write(active->height);
	stab.global_max_integration_time = ctrl->param.integration_time_limit;

	/* as if all frames so far had been exposed like that */
	for (i = 0; i < CMOS_HISTORY_LEN; i++) {
		struct frame_exposure *frame = cmos_get_frame_exposure_set(&isp->cmos, i);

		frame->exposure_log2 = max(frame->exposure_log2 + correction_log2, 0);
	}
	isp->ae.exposure_log2 += correction_log2;
	cmos_set_exposure_target(&isp->cmos, isp->ae.exposure_log2, isp->ae.exposure_ratio);
	apical_fw_raise_event(&__fw, EVENT_EXPOSURE_CHANGED);
	crop_resolution_changed(&isp->crop);

	__fw.irq_nesting = 0;
	apical_isp_input_port_mode_request_write(1);
	system_hw_interrupts_enable();
}
