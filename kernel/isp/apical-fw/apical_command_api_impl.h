/*
 * The ISP firmware of T10, T20 and T30: the commands of the API.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __APICAL_COMMAND_API_IMPL_H__
#define __APICAL_COMMAND_API_IMPL_H__

#include "apical_fw.h"
#include "apical_command_api.h"

/*
 * A command sets (COMMAND_SET) or gets (COMMAND_GET) one thing.  It returns
 * SUCCESS or why not; *ret_value is what was read or, with FAIL, the error
 * reason.  Some commands leave *ret_value alone.
 */
typedef uint8_t apical_command_fn(struct apical_isp *isp, uint32_t value,
				  uint8_t direction, uint32_t *ret_value);

apical_command_fn selftest_sensor_id;
apical_command_fn selftest_sensor_interface;
apical_command_fn selftest_isp_interface;
apical_command_fn selftest_lens_interface;
apical_command_fn selftest_isp_revision;
apical_command_fn selftest_fw_revision;
apical_command_fn selftest_api_revision;
apical_command_fn selftest_calibration_revision;
apical_command_fn buffer_data_type;
apical_command_fn isp_system_state;
apical_command_fn test_pattern_enable;
apical_command_fn test_pattern;
apical_command_fn system_freeze_firmware;
apical_command_fn system_manual_exposure;
apical_command_fn system_manual_exposure_ratio;
apical_command_fn system_manual_integration_time;
apical_command_fn system_manual_sensor_analog_gain;
apical_command_fn system_manual_sensor_digital_gain;
apical_command_fn system_manual_isp_digital_gain;
apical_command_fn system_manual_directional_sharpening;
apical_command_fn system_manual_un_directional_sharpening;
apical_command_fn system_manual_iridix;
apical_command_fn system_dis_x;
apical_command_fn system_dis_y;
apical_command_fn system_manual_sinter;
apical_command_fn system_manual_temper;
apical_command_fn system_manual_awb;
apical_command_fn system_slow_frame_rate_enable;
apical_command_fn system_manual_saturation;
apical_command_fn system_manual_exposure_time;
apical_command_fn system_exposure_dark_target;
apical_command_fn system_exposure_bright_target;
apical_command_fn system_exposure_ratio;
apical_command_fn system_max_exposure_ratio;
apical_command_fn system_integration_time;
apical_command_fn system_max_integration_time;
apical_command_fn system_sensor_analog_gain;
apical_command_fn system_max_sensor_analog_gain;
apical_command_fn system_sensor_digital_gain;
apical_command_fn system_max_sensor_digital_gain;
apical_command_fn system_isp_digital_gain;
apical_command_fn system_max_isp_digital_gain;
apical_command_fn system_directional_sharpening_target;
apical_command_fn system_maximum_directional_sharpening;
apical_command_fn system_minimum_directional_sharpening;
apical_command_fn system_un_directional_sharpening_target;
apical_command_fn system_maximum_un_directional_sharpening;
apical_command_fn system_minimum_un_directional_sharpening;
apical_command_fn system_iridix_strength_target;
apical_command_fn system_maximum_iridix_strength;
apical_command_fn system_minimum_iridix_strength;
apical_command_fn system_sinter_threshold_target;
apical_command_fn system_maximum_sinter_strength;
apical_command_fn system_minimum_sinter_strength;
apical_command_fn system_temper_threshold_target;
apical_command_fn system_maximum_temper_strength;
apical_command_fn system_minimum_temper_strength;
apical_command_fn system_awb_red_gain;
apical_command_fn system_awb_blue_gain;
apical_command_fn system_saturation_target;
apical_command_fn system_anti_flicker_frequency;
apical_command_fn system_ae_compensation;
apical_command_fn system_calibrate_bad_pixels;
apical_command_fn resolution_active_image;
apical_command_fn set_sensor_fps;
apical_command_fn fr_pipe_status;
apical_command_fn ds1_pipe_status;
apical_command_fn ds2_pipe_status;
apical_command_fn fps_mode;
apical_command_fn wdr_mode;
apical_command_fn dvi_output;
apical_command_fn orientation_hflip;
apical_command_fn orientation_vflip;
apical_command_fn image_resize_enable;
apical_command_fn image_resize_width;
apical_command_fn image_resize_height;
apical_command_fn image_crop_xoffset;
apical_command_fn image_crop_yoffset;
apical_command_fn histogram_lum;
apical_command_fn sd_capture_frames;
apical_command_fn sd_capture_run;
apical_command_fn af_mode;
apical_command_fn af_range_low;
apical_command_fn af_range_high;
apical_command_fn af_roi;
apical_command_fn af_status;
apical_command_fn ae_mode;
apical_command_fn ae_split_preset;
apical_command_fn ae_gain;
apical_command_fn ae_exposure;
apical_command_fn ae_roi;
apical_command_fn ae_compensation;
apical_command_fn ae_freeze;
apical_command_fn ae_integrator_set;
apical_command_fn antifog_mode;
apical_command_fn antifog_set_preset;
apical_command_fn awb_mode;
apical_command_fn awb_range_low;
apical_command_fn awb_range_high;
apical_command_fn awb_red_gain;
apical_command_fn awb_blue_gain;
apical_command_fn awb_temperature;
apical_command_fn awb_roi;
apical_command_fn awb_freeze;
apical_command_fn antiflicker_mode;
apical_command_fn iridix;
apical_command_fn iridix_strength;
apical_command_fn dis_mode;
apical_command_fn sinter;
apical_command_fn sinter_strength;
apical_command_fn temper;
apical_command_fn temper_strength;
apical_command_fn defect_pixel;
apical_command_fn scene_mode;
apical_command_fn color_mode;
apical_command_fn fr_output_mode;
apical_command_fn ds1_output_mode;
apical_command_fn ds2_output_mode;
apical_command_fn sharpening_strength;
apical_command_fn brightness_strength;
apical_command_fn contrast_strength;
apical_command_fn saturation_strength;
apical_command_fn flash_mode;
apical_command_fn flash_time;
apical_command_fn register_address;
apical_command_fn register_size;
apical_command_fn register_source;
apical_command_fn register_value;
apical_command_fn exposure_log2;
apical_command_fn gain_log2;
apical_command_fn system_sensor_select;
apical_command_fn system_frame_buffer;
apical_command_fn sharpening_mode;

uint8_t get_awb_idx(uint32_t mode);
uint8_t apical_sensor_calibration_update(uint32_t idx, uint8_t direction, void *data,
					 uint32_t data_size, uint32_t *ret_value);
uint32_t get_calibration_description(uint32_t idx);

#endif /* __APICAL_COMMAND_API_IMPL_H__ */
