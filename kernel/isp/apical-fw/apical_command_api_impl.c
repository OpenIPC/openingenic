/*
 * The ISP firmware of T10, T20 and T30: the commands of the API, which set or
 * read the software registers (stab), the hardware and the machines' state.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/math64.h>
#include <linux/string.h>

#include <apical-isp/apical_isp_config.h>
#include "apical_sbus.h"
#include "apical_command_api_impl.h"
#include "param.h"

#ifdef CONFIG_SOC_T30
#define FW_REVISION_ID			0x0379a1bd
#else
#define FW_REVISION_ID			0x0e34dc7f
#endif

#define USEC_PER_SECOND			1000000
#define MIRED_PER_KELVIN		1000000	/* mired = this / kelvin */
#define ZONE_WEIGHT_MAX			15	/* of a metering zone */

#define PIPE_OUT_YUV444			1	/* the others are in matrix_yuv_fsm.h */

/* data for the tuning tool, now only an empty histogram */
uint32_t apical_api_buffer_data_size;
static uint8_t apical_api_buffer[APICAL_API_BUFFER_MAX_SIZE];

uint8_t *get_apical_api_buffer(void)
{
	return apical_api_buffer;
}

/* returns the number of bytes there are, also without a buf */
uint32_t apical_api_read_buffer(uint8_t *buf)
{
	uint32_t i;

	if (buf)
		for (i = 0; i < apical_api_buffer_data_size; i++)
			buf[i] = apical_api_buffer[i];
	return apical_api_buffer_data_size;
}

static uint8_t bad_argument(uint32_t *ret_value)
{
	*ret_value = ERR_BAD_ARGUMENT;
	return FAIL;
}

/* ---- self test ---- */

uint8_t selftest_sensor_id(struct apical_isp *isp, uint32_t value,
			   uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (direction != COMMAND_GET)
		return NOT_SUPPORTED;
	*ret_value = isp->sensor.ctrl.get_id(&isp->sensor.ctrl.sbus);
	return SUCCESS;
}

uint8_t selftest_sensor_interface(struct apical_isp *isp, uint32_t value,
				  uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	return direction == COMMAND_GET ? SUCCESS : NOT_SUPPORTED;
}

/* Can a register be written? */
uint8_t selftest_isp_interface(struct apical_isp *isp, uint32_t value,
			       uint8_t direction, uint32_t *ret_value)
{
	const uint16_t test = 0x1234;
	uint16_t width, readback;

	*ret_value = 0;
	if (direction != COMMAND_GET)
		return NOT_SUPPORTED;

	width = apical_isp_top_active_width_read();
	apical_isp_top_active_width_write(test);
	readback = apical_isp_top_active_width_read();
	apical_isp_top_active_width_write(width);
	return readback == test ? SUCCESS : FAIL;
}

uint8_t selftest_lens_interface(struct apical_isp *isp, uint32_t value,
				uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	return NOT_SUPPORTED;
}

uint8_t selftest_isp_revision(struct apical_isp *isp, uint32_t value,
			      uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (direction != COMMAND_GET)
		return NOT_SUPPORTED;
	*ret_value = apical_isp_id_version_read();
	return SUCCESS;
}

uint8_t selftest_fw_revision(struct apical_isp *isp, uint32_t value,
			     uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (direction != COMMAND_GET)
		return NOT_SUPPORTED;
	*ret_value = FW_REVISION_ID;
	return SUCCESS;
}

uint8_t selftest_api_revision(struct apical_isp *isp, uint32_t value,
			      uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (direction != COMMAND_GET)
		return NOT_SUPPORTED;
	*ret_value = API_VERSION;
	return SUCCESS;
}

uint8_t selftest_calibration_revision(struct apical_isp *isp, uint32_t value,
				      uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (direction != COMMAND_GET)
		return NOT_SUPPORTED;
	*ret_value = (uint32_t)sensor_no << 24 | (uint32_t)sensor_calibration_date << 8;
	return SUCCESS;
}

/* ---- system ---- */

/*
 * What is behind a CALIBRATION_ value: bytes per element - 1 (31:30), rows
 * (from bit 15 on), columns.
 */
uint32_t get_calibration_description(uint32_t idx)
{
	if (idx >= _CALIBRATION_TOTAL_SIZE)
		return 0;
	return (_GET_WIDTH(idx) - 1) << 30 | _GET_ROWS(idx) << 15 | _GET_COLS(idx);
}

uint8_t buffer_data_type(struct apical_isp *isp, uint32_t value,
			 uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (direction != COMMAND_GET)
		return NOT_IMPLEMENTED;
	if (value >= API2FRM_SIZE)
		return bad_argument(ret_value);
	*ret_value = get_calibration_description(GET_API2FRM_IDX()[value]);
	return SUCCESS;
}

/*
 * Input port modes: 0 to 2 are reached at once, 3 to 5 at the frame's end;
 * even ones stop the input, odd ones start it.
 */
uint8_t isp_system_state(struct apical_isp *isp, uint32_t value,
			 uint8_t direction, uint32_t *ret_value)
{
	uint8_t mode;

	*ret_value = 0;
	if (direction == COMMAND_GET) {
		if (isp->fw->initialized == RUN)
			*ret_value = RUN;
		return SUCCESS;
	}
	if (direction != COMMAND_SET || (value != PAUSE && value != RUN))
		return NOT_SUPPORTED;

	if (isp->fw->initialized == value)
		return SUCCESS;
	if (isp->fw->initialized != PAUSE && isp->fw->initialized != RUN)
		return FAIL;

	mode = apical_isp_input_port_mode_request_read();
	if (value == RUN) {
		if (mode == 0 || mode == 2) {
			apical_isp_input_port_mode_request_write(1);
			isp->fw->initialized = RUN;
		}
	} else {
		if (mode == 1 || mode == 3 || mode == 5) {
			apical_isp_input_port_mode_request_write(0);
			isp->fw->initialized = PAUSE;
		}
	}
	return SUCCESS;
}

uint8_t system_sensor_select(struct apical_isp *isp, uint32_t value,
			     uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	return NOT_IMPLEMENTED;
}

uint8_t test_pattern_enable(struct apical_isp *isp, uint32_t value,
			    uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		apical_isp_video_test_gen_test_pattern_off_on_write(value == ON);
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = apical_isp_video_test_gen_test_pattern_off_on_read() ? ON : OFF;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t test_pattern(struct apical_isp *isp, uint32_t value,
		     uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value > 3)
			return bad_argument(ret_value);
		apical_isp_video_test_gen_pattern_type_write(value);
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = apical_isp_video_test_gen_pattern_type_read();
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

/* The commands that only set or get a software register; it cuts the value. */
#define STAB_COMMAND(name, reg)						\
uint8_t name(struct apical_isp *isp, uint32_t value, uint8_t direction,	\
	     uint32_t *ret_value)					\
{									\
	*ret_value = 0;							\
	switch (direction) {						\
	case COMMAND_SET:						\
		stab.reg = value;					\
		return SUCCESS;						\
	case COMMAND_GET:						\
		*ret_value = stab.reg;					\
		return SUCCESS;						\
	}								\
	return NOT_SUPPORTED;						\
}

STAB_COMMAND(system_freeze_firmware, global_freeze_firmware)
STAB_COMMAND(system_manual_exposure, global_manual_exposure)
STAB_COMMAND(system_manual_exposure_ratio, global_manual_exposure_ratio)
STAB_COMMAND(system_manual_integration_time, global_manual_integration_time)
STAB_COMMAND(system_manual_sensor_analog_gain, global_manual_sensor_analog_gain)
STAB_COMMAND(system_manual_sensor_digital_gain, global_manual_sensor_digital_gain)
STAB_COMMAND(system_manual_isp_digital_gain, global_manual_isp_digital_gain)
STAB_COMMAND(system_manual_directional_sharpening, global_manual_directional_sharpening)
STAB_COMMAND(system_manual_un_directional_sharpening, global_manual_un_directional_sharpening)
STAB_COMMAND(system_manual_iridix, global_manual_iridix)
STAB_COMMAND(system_dis_x, global_dis_x)
STAB_COMMAND(system_dis_y, global_dis_y)
STAB_COMMAND(system_manual_sinter, global_manual_sinter)
STAB_COMMAND(system_manual_temper, global_manual_temper)
STAB_COMMAND(system_manual_awb, global_manual_awb)
STAB_COMMAND(system_slow_frame_rate_enable, global_slow_frame_rate_enable)
STAB_COMMAND(system_manual_saturation, global_manual_saturation)
STAB_COMMAND(system_manual_exposure_time, global_manual_exposure_time)
STAB_COMMAND(system_exposure_dark_target, global_exposure_dark_target)
STAB_COMMAND(system_exposure_bright_target, global_exposure_bright_target)
STAB_COMMAND(system_exposure_ratio, global_exposure_ratio)
STAB_COMMAND(system_max_exposure_ratio, global_max_exposure_ratio)
STAB_COMMAND(system_integration_time, global_integration_time)
STAB_COMMAND(system_max_integration_time, global_max_integration_time)
STAB_COMMAND(system_sensor_analog_gain, global_sensor_analog_gain)
STAB_COMMAND(system_max_sensor_analog_gain, global_max_sensor_analog_gain)
STAB_COMMAND(system_sensor_digital_gain, global_sensor_digital_gain)
STAB_COMMAND(system_max_sensor_digital_gain, global_max_sensor_digital_gain)
STAB_COMMAND(system_isp_digital_gain, global_isp_digital_gain)
STAB_COMMAND(system_max_isp_digital_gain, global_max_isp_digital_gain)
STAB_COMMAND(system_directional_sharpening_target, global_directional_sharpening_target)
STAB_COMMAND(system_maximum_directional_sharpening, global_maximum_directional_sharpening)
STAB_COMMAND(system_minimum_directional_sharpening, global_minimum_directional_sharpening)
STAB_COMMAND(system_un_directional_sharpening_target, global_un_directional_sharpening_target)
STAB_COMMAND(system_maximum_un_directional_sharpening, global_maximum_un_directional_sharpening)
STAB_COMMAND(system_minimum_un_directional_sharpening, global_minimum_un_directional_sharpening)
STAB_COMMAND(system_iridix_strength_target, global_iridix_strength_target)
STAB_COMMAND(system_maximum_iridix_strength, global_maximum_iridix_strength)
STAB_COMMAND(system_minimum_iridix_strength, global_minimum_iridix_strength)
STAB_COMMAND(system_sinter_threshold_target, global_sinter_threshold_target)
STAB_COMMAND(system_maximum_sinter_strength, global_maximum_sinter_strength)
STAB_COMMAND(system_minimum_sinter_strength, global_minimum_sinter_strength)
STAB_COMMAND(system_temper_threshold_target, global_temper_threshold_target)
STAB_COMMAND(system_maximum_temper_strength, global_maximum_temper_strength)
STAB_COMMAND(system_minimum_temper_strength, global_minimum_temper_strength)
STAB_COMMAND(system_awb_red_gain, global_awb_red_gain)
STAB_COMMAND(system_awb_blue_gain, global_awb_blue_gain)
STAB_COMMAND(system_saturation_target, global_saturation_target)
STAB_COMMAND(system_anti_flicker_frequency, global_anti_flicker_frequency)
STAB_COMMAND(system_ae_compensation, global_ae_compensation)
STAB_COMMAND(system_calibrate_bad_pixels, global_calibrate_bad_pixels)

uint8_t system_frame_buffer(struct apical_isp *isp, uint32_t value,
			    uint8_t direction, uint32_t *ret_value)
{
	return NOT_IMPLEMENTED;
}

/* ---- image ---- */

uint8_t resolution_active_image(struct apical_isp *isp, uint32_t value,
				uint8_t direction, uint32_t *ret_value)
{
	uint8_t mode;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value == PREVIEW_RES_FPS_MAX)
			mode = CALIBRATION_PREVIEW_SET;
		else if (value == FULL_RES_FPS_MAX)
			mode = CALIBRATION_BASE_SET;
		else
			return bad_argument(ret_value);

		isp->sensor.mode = mode;
		/* stop the input */
		apical_isp_input_port_mode_request_write(0);
		while (apical_isp_input_port_mode_request_read())
			;
		apical_isp_raise_event(isp, EVENT_SENSOR_REINIT);
		apical_init_calibrations(mode);
		return SUCCESS;
	case COMMAND_GET:
		if (isp->sensor.mode == CALIBRATION_BASE_SET)
			*ret_value = FULL_RES_FPS_MAX;
		else if (isp->sensor.mode == CALIBRATION_PREVIEW_SET)
			*ret_value = PREVIEW_RES_FPS_MAX;
		else
			return FAIL;
		return SUCCESS;
	}
	return NOT_IMPLEMENTED;
}

uint8_t fps_mode(struct apical_isp *isp, uint32_t value,
		 uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		return NOT_SUPPORTED;
	case COMMAND_GET:
		*ret_value = cmos_get_fps(&isp->cmos);
		return SUCCESS;
	}
	return NOT_IMPLEMENTED;
}

uint8_t set_sensor_fps(struct apical_isp *isp, uint32_t value,
		       uint8_t direction, uint32_t *ret_value)
{
	static const uint8_t rates[] = { 5, 15, 25, 30, 50, 60 };	/* FPS5... */
	sensor_control_t *ctrl = &isp->sensor.ctrl;
	uint8_t fps;
	int i;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value < FPS5 || value > FPS60)
			return bad_argument(ret_value);
		fps = ctrl->fps_control(&ctrl->sbus, rates[value - FPS5], &ctrl->param);
		cmos_update_exposure_partitioning_lut(&isp->cmos);
		return fps ? SUCCESS : NOT_SUPPORTED;
	case COMMAND_GET:
		/* 0: only tell the rate */
		fps = ctrl->fps_control(&ctrl->sbus, 0, &ctrl->param);
		for (i = 0; i < ARRAY_SIZE(rates); i++) {
			if (fps == rates[i]) {
				*ret_value = FPS5 + i;
				return SUCCESS;
			}
		}
		return NOT_SUPPORTED;
	}
	return NOT_SUPPORTED;
}

/* an output's DMA writer */
#define PIPE_STATUS_COMMAND(pipe)					\
uint8_t pipe##_pipe_status(struct apical_isp *isp, uint32_t value,	\
			   uint8_t direction, uint32_t *ret_value)	\
{									\
	*ret_value = 0;							\
	switch (direction) {						\
	case COMMAND_SET:						\
		if (value == ENABLE)					\
			apical_isp_##pipe##_dma_writer_frame_write_on_write(1); \
		else if (value == DISABLE)				\
			apical_isp_##pipe##_dma_writer_frame_write_on_write(0); \
		return SUCCESS;						\
	case COMMAND_GET:						\
		*ret_value = apical_isp_##pipe##_dma_writer_frame_write_on_read() ? \
			     ENABLE : DISABLE;				\
		return SUCCESS;						\
	}								\
	return NOT_SUPPORTED;						\
}

PIPE_STATUS_COMMAND(fr)
PIPE_STATUS_COMMAND(ds1)
PIPE_STATUS_COMMAND(ds2)

uint8_t wdr_mode(struct apical_isp *isp, uint32_t value,
		 uint8_t direction, uint32_t *ret_value)
{
	struct general_fsm *general = &isp->general;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value == IMAGE_WDR_MODE_LINEAR)
			general->wdr_mode_req = WDR_MODE_LINEAR;
		else if (value == IMAGE_WDR_MODE_FS_HDR)
			general->wdr_mode_req = WDR_MODE_FS_HDR;
		else
			break;
		general->wdr_auto = 0;
		return SUCCESS;
	case COMMAND_GET:
		if (general->wdr_mode == WDR_MODE_LINEAR)
			*ret_value = IMAGE_WDR_MODE_LINEAR;
		else if (general->wdr_mode == WDR_MODE_FS_HDR)
			*ret_value = IMAGE_WDR_MODE_FS_HDR;
		else
			return FAIL;
		return SUCCESS;
	}
	return bad_argument(ret_value);
}

uint8_t dvi_output(struct apical_isp *isp, uint32_t value,
		   uint8_t direction, uint32_t *ret_value)
{
	return NOT_SUPPORTED;
}

uint8_t sd_capture_frames(struct apical_isp *isp, uint32_t value,
			  uint8_t direction, uint32_t *ret_value)
{
	return NOT_SUPPORTED;
}

uint8_t sd_capture_run(struct apical_isp *isp, uint32_t value,
		       uint8_t direction, uint32_t *ret_value)
{
	return NOT_SUPPORTED;
}

static uint32_t enable_value(int enabled)
{
	return enabled ? ENABLE : DISABLE;
}

/*
 * The size commands have two arguments in value: which window or scaler
 * (31:16) and, to set it, the number (15:0).
 */
static uint8_t *resize_enable_of(struct crop_fsm *crop, uint32_t value)
{
	switch (value >> 16) {
	case CROP_FR:
		return &crop->fr.enable;
	case CROP_DS:
		return &crop->ds1.enable;
	case SCALER:
		return &crop->ds1_scaler.enable;
	case CROP_DS2:
		return &crop->ds2.enable;
	case SCALER2:
		return &crop->ds2_scaler.enable;
	}
	return NULL;
}

static uint16_t *resize_width_of(struct crop_fsm *crop, uint32_t value)
{
	switch (value >> 16) {
	case CROP_FR:
		return &crop->fr.xsize;
	case CROP_DS:
		return &crop->ds1.xsize;
	case SCALER:
		return &crop->ds1_scaler.width;
	case CROP_DS2:
		return &crop->ds2.xsize;
	case SCALER2:
		return &crop->ds2_scaler.width;
	}
	return NULL;
}

static uint16_t *resize_height_of(struct crop_fsm *crop, uint32_t value)
{
	switch (value >> 16) {
	case CROP_FR:
		return &crop->fr.ysize;
	case CROP_DS:
		return &crop->ds1.ysize;
	case SCALER:
		return &crop->ds1_scaler.height;
	case CROP_DS2:
		return &crop->ds2.ysize;
	case SCALER2:
		return &crop->ds2_scaler.height;
	}
	return NULL;
}

static struct crop_window *crop_window_of(struct crop_fsm *crop, uint32_t value)
{
	switch (value >> 16) {
	case CROP_FR:
		return &crop->fr;
	case CROP_DS:
		return &crop->ds1;
	case CROP_DS2:
		return &crop->ds2;
	}
	return NULL;
}

uint8_t image_resize_enable(struct apical_isp *isp, uint32_t value,
			    uint8_t direction, uint32_t *ret_value)
{
	uint8_t *enable = resize_enable_of(&isp->crop, value);

	*ret_value = 0;
	if (direction != COMMAND_SET && direction != COMMAND_GET)
		return NOT_IMPLEMENTED;
	if (!enable)
		return bad_argument(ret_value);

	if (direction == COMMAND_GET) {
		*ret_value = (value & 0xffff0000) | enable_value(*enable);
		return SUCCESS;
	}
	value &= 0xffff;
	if (value != ENABLE && value != DISABLE)
		return bad_argument(ret_value);
	*enable = value == ENABLE;
	crop_resolution_changed(&isp->crop);
	return SUCCESS;
}

/* It gets used when image_resize_enable() is called. */
static uint8_t image_size_value(uint16_t *size, uint32_t value,
				uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (direction != COMMAND_SET && direction != COMMAND_GET)
		return NOT_IMPLEMENTED;
	if (!size)
		return bad_argument(ret_value);

	if (direction == COMMAND_SET)
		*size = value;
	else
		*ret_value = (value & 0xffff0000) | *size;
	return SUCCESS;
}

uint8_t image_resize_width(struct apical_isp *isp, uint32_t value,
			   uint8_t direction, uint32_t *ret_value)
{
	return image_size_value(resize_width_of(&isp->crop, value), value,
				direction, ret_value);
}

uint8_t image_resize_height(struct apical_isp *isp, uint32_t value,
			    uint8_t direction, uint32_t *ret_value)
{
	return image_size_value(resize_height_of(&isp->crop, value), value,
				direction, ret_value);
}

uint8_t image_crop_xoffset(struct apical_isp *isp, uint32_t value,
			   uint8_t direction, uint32_t *ret_value)
{
	struct crop_window *window = crop_window_of(&isp->crop, value);

	return image_size_value(window ? &window->xoffset : NULL, value,
				direction, ret_value);
}

uint8_t image_crop_yoffset(struct apical_isp *isp, uint32_t value,
			   uint8_t direction, uint32_t *ret_value)
{
	struct crop_window *window = crop_window_of(&isp->crop, value);

	return image_size_value(window ? &window->yoffset : NULL, value,
				direction, ret_value);
}

/* Ask AE for the next histogram; it goes to the API's buffer. */
uint8_t histogram_lum(struct apical_isp *isp, uint32_t value,
		      uint8_t direction, uint32_t *ret_value)
{
	if (direction != COMMAND_GET)
		return NOT_IMPLEMENTED;

	if (!isp->fw->irq_nesting)
		system_hw_interrupts_disable();
	apical_api_buffer_data_size = 0;
	isp->ae.copy_hist = 1;
	if (!isp->fw->irq_nesting)
		system_hw_interrupts_enable();
	*ret_value = 0;
	return SUCCESS;
}

/* ---- regions of interest ---- */

/* A region: 31:24 left, 23:16 top, 15:8 right, 7:0 bottom; 255 is all. */
struct roi {
	uint8_t x1, y1, x2, y2;
};

static struct roi roi_unpack(uint32_t value)
{
	struct roi roi = {
		.x1 = value >> 24,
		.y1 = value >> 16,
		.x2 = value >> 8,
		.y2 = value,
	};

	return roi;
}

static int roi_is_valid(uint32_t value)
{
	struct roi roi = roi_unpack(value);

	return roi.x1 < roi.x2 && roi.y1 < roi.y2;
}

/*
 * Zones inside the region get the full weight, the others none.  One zone more
 * than there are is written in each row; with 15, all of a row in the table,
 * the next row puts it right.
 */
static void roi_write_weights(struct apical_isp *isp, uint32_t value,
			      uint8_t zones_horiz, uint8_t zones_vert,
			      void (*write)(uint32_t row, uint32_t col, uint8_t weight))
{
	struct roi roi = roi_unpack(value);
	uint16_t x, y, x1, x2, y1, y2;
	uint8_t tmp;

	if (isp->fw->mirror) {
		tmp = ~roi.x1;
		roi.x1 = ~roi.x2;
		roi.x2 = tmp;
	}
	if (isp->fw->flip) {
		tmp = ~roi.y1;
		roi.y1 = ~roi.y2;
		roi.y2 = tmp;
	}

	x1 = roi.x1 * zones_horiz / 255;
	y1 = roi.y1 * zones_vert / 255;
	x2 = roi.x2 * zones_horiz / 255;
	y2 = roi.y2 * zones_vert / 255;

	for (y = 0; y < zones_vert; y++)
		for (x = 0; x <= zones_horiz; x++)
			write(y, x, y >= y1 && y <= y2 && x >= x1 && x <= x2 ?
				    ZONE_WEIGHT_MAX : 0);
}

static uint8_t ae_set_roi(struct apical_isp *isp, uint32_t value, uint32_t *ret_value)
{
	uint8_t horiz, vert;

	if (!roi_is_valid(value))
		return bad_argument(ret_value);
	isp->ae.center_zones = value;
	horiz = apical_isp_metering_aexp_nodes_used_horiz_read();
	vert = apical_isp_metering_aexp_nodes_used_vert_read();
	roi_write_weights(isp, value, horiz, vert, apical_isp_zones_aexp_weight_write);
	return SUCCESS;
}

static uint8_t awb_set_roi(struct apical_isp *isp, uint32_t value, uint32_t *ret_value)
{
	uint8_t horiz, vert;

	if (!roi_is_valid(value))
		return bad_argument(ret_value);
	isp->awb.reserved_1940 = value;
	horiz = apical_isp_metering_awb_nodes_used_horiz_read();
	vert = apical_isp_metering_awb_nodes_used_vert_read();
	roi_write_weights(isp, value, horiz, vert, apical_isp_zones_awb_weight_write);
	return SUCCESS;
}

uint8_t ae_roi(struct apical_isp *isp, uint32_t value,
	       uint8_t direction, uint32_t *ret_value)
{
	switch (direction) {
	case COMMAND_SET:
		return ae_set_roi(isp, value, ret_value);
	case COMMAND_GET:
		*ret_value = isp->ae.center_zones;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t awb_roi(struct apical_isp *isp, uint32_t value,
		uint8_t direction, uint32_t *ret_value)
{
	switch (direction) {
	case COMMAND_SET:
		return awb_set_roi(isp, value, ret_value);
	case COMMAND_GET:
		*ret_value = isp->awb.reserved_1940;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

/* There is no autofocus; the region is only checked. */
uint8_t af_roi(struct apical_isp *isp, uint32_t value,
	       uint8_t direction, uint32_t *ret_value)
{
	switch (direction) {
	case COMMAND_SET:
		return roi_is_valid(value) ? SUCCESS : bad_argument(ret_value);
	case COMMAND_GET:
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

/* The bypass bit of the mirror is written at the frame's end. */
uint8_t orientation_hflip(struct apical_isp *isp, uint32_t value,
			  uint8_t direction, uint32_t *ret_value)
{
	struct apical_fw *fw = isp->fw;
	uint32_t reason;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value != ENABLE && value != DISABLE)
			return bad_argument(ret_value);
		fw->mirror = value == ENABLE;
		fw->mirror_pending = 1;
#ifdef CONFIG_SOC_T30
		/* until then temper shall forget the pictures of the other way */
		fw->temper_recursion_limit = apical_isp_temper_recursion_limit_read();
		apical_isp_temper_recursion_limit_write(0xf);
#endif
		ae_set_roi(isp, isp->ae.center_zones, &reason);
		awb_set_roi(isp, isp->awb.reserved_1940, &reason);
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = enable_value(fw->mirror);
		return SUCCESS;
	}
	return NOT_IMPLEMENTED;
}

static void fr_dma_writer_bank_base_write(int bank, uint32_t addr)
{
	switch (bank) {
	case 0:
		apical_isp_fr_dma_writer_bank0_base_write(addr);
		break;
	case 1:
		apical_isp_fr_dma_writer_bank1_base_write(addr);
		break;
	case 2:
		apical_isp_fr_dma_writer_bank2_base_write(addr);
		break;
	case 3:
		apical_isp_fr_dma_writer_bank3_base_write(addr);
		break;
	case 4:
		apical_isp_fr_dma_writer_bank4_base_write(addr);
		break;
	}
}

/*
 * The FR writer stores the picture from the last line up.  The banks follow
 * one another from address 0; the regions of interest are not turned.
 */
uint8_t orientation_vflip(struct apical_isp *isp, uint32_t value,
			  uint8_t direction, uint32_t *ret_value)
{
	struct apical_fw *fw = isp->fw;
	uint32_t height, line_offset;
	int bank;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value != ENABLE && value != DISABLE)
			return bad_argument(ret_value);
		fw->flip = value == ENABLE;

		height = apical_isp_fr_dma_writer_active_height_read();
		bank = apical_isp_fr_dma_writer_max_bank_read();
		line_offset = apical_isp_fr_dma_writer_line_offset_read();
		if ((int32_t)line_offset < 0)
			line_offset = -line_offset;

		for (bank = min(bank, 4); bank >= 0; bank--)
			fr_dma_writer_bank_base_write(bank, fw->flip ?
				line_offset * ((bank + 1) * height - 1) :
				line_offset * (bank * height));
		apical_isp_fr_dma_writer_line_offset_write(fw->flip ?
							   -line_offset : line_offset);
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = enable_value(fw->flip);
		return SUCCESS;
	}
	return NOT_IMPLEMENTED;
}

/* ---- algorithms ---- */

#define AF_COMMAND(name)						\
uint8_t name(struct apical_isp *isp, uint32_t value, uint8_t direction,	\
	     uint32_t *ret_value)					\
{									\
	*ret_value = 0;							\
	return NOT_SUPPORTED;						\
}

AF_COMMAND(af_mode)
AF_COMMAND(af_range_low)
AF_COMMAND(af_range_high)
AF_COMMAND(af_status)

uint8_t ae_mode(struct apical_isp *isp, uint32_t value,
		uint8_t direction, uint32_t *ret_value)
{
	struct cmos_fsm *cmos = &isp->cmos;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value < AE_AUTO || value > AE_MANUAL_EXPOSURE_TIME)
			return NOT_SUPPORTED;
		cmos->manual_gain = value == AE_FULL_MANUAL || value == AE_MANUAL_GAIN;
		stab.global_manual_integration_time = value == AE_FULL_MANUAL ||
						      value == AE_MANUAL_EXPOSURE_TIME;
		AE_fsm_process_state(&isp->ae);
		cmos_fsm_process_state(cmos);
		return SUCCESS;
	case COMMAND_GET:
		if (stab.global_manual_integration_time)
			*ret_value = cmos->manual_gain ? AE_FULL_MANUAL :
							 AE_MANUAL_EXPOSURE_TIME;
		else
			*ret_value = cmos->manual_gain ? AE_MANUAL_GAIN : AE_AUTO;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t ae_split_preset(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value != AE_SPLIT_BALANCED && value != AE_SPLIT_INTEGRATION_PRIORITY)
			return NOT_SUPPORTED;
		isp->cmos.split_preset = value;
		cmos_update_exposure_partitioning_lut(&isp->cmos);
		break;
	case COMMAND_GET:
		*ret_value = isp->cmos.split_preset;
		break;
	}
	return SUCCESS;
}

/* All gains together, Q8, at least 1.0.  To get it is also to keep it for the manual mode. */
uint8_t ae_gain(struct apical_isp *isp, uint32_t value,
		uint8_t direction, uint32_t *ret_value)
{
	struct cmos_fsm *cmos = &isp->cmos;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (!cmos->manual_gain)
			return NOT_PERMITTED;
		if (value < 256)
			return bad_argument(ret_value);
		cmos->manual_gain_value = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = math_exp2(cmos->again_log2 + cmos->dgain_log2 +
				       cmos->isp_dgain_log2, 16, 8);
		cmos->manual_gain_value = *ret_value;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

/* The integration time in microseconds. */
uint8_t ae_exposure(struct apical_isp *isp, uint32_t value,
		    uint8_t direction, uint32_t *ret_value)
{
	uint64_t lines;
	int lines_per_second;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (!stab.global_integration_time || !stab.global_manual_integration_time)
			return NOT_PERMITTED;
		lines_per_second = cmos_get_lines_per_second(&isp->cmos);
		lines = (int64_t)lines_per_second * value;
		if (lines > 0xffffffffULL * USEC_PER_SECOND)
			return NOT_SUPPORTED;
		stab.global_integration_time = div64_u64(lines, USEC_PER_SECOND);
		return SUCCESS;
	case COMMAND_GET:
		lines_per_second = cmos_get_lines_per_second(&isp->cmos);
		if (lines_per_second)
			*ret_value = div64_u64((uint64_t)stab.global_integration_time *
					       USEC_PER_SECOND, (uint32_t)lines_per_second);
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

/* for the commands whose software register shall not be cut */
static uint8_t byte_command(uint8_t *reg, uint32_t value,
			    uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value > 255)
			break;
		*reg = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = *reg;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t ae_compensation(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	return byte_command(&stab.global_ae_compensation, value, direction, ret_value);
}

uint8_t antiflicker_mode(struct apical_isp *isp, uint32_t value,
			 uint8_t direction, uint32_t *ret_value)
{
	return byte_command(&stab.global_anti_flicker_frequency, value, direction, ret_value);
}

/*
 * Freezing is the manual mode of another command.  bad_value is returned for
 * a value, or a mode, that is neither.
 */
static uint8_t freeze_command(uint8_t mode_command, uint32_t auto_mode, uint32_t manual_mode,
			      uint8_t bad_value, uint32_t value, uint8_t direction,
			      uint32_t *ret_value)
{
	uint8_t result;

	switch (direction) {
	case COMMAND_SET:
		if (value != FREEZE && value != UNFREEZE)
			return bad_value;
		return apical_command(TALGORITHMS, mode_command,
				      value == FREEZE ? manual_mode : auto_mode,
				      COMMAND_SET, ret_value);
	case COMMAND_GET:
		result = apical_command(TALGORITHMS, mode_command, auto_mode,
					COMMAND_GET, ret_value);
		if (result != SUCCESS)
			return result;
		if (*ret_value == auto_mode)
			*ret_value = UNFREEZE;
		else if (*ret_value == manual_mode)
			*ret_value = FREEZE;
		else
			return bad_value;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t ae_freeze(struct apical_isp *isp, uint32_t value,
		  uint8_t direction, uint32_t *ret_value)
{
	return freeze_command(AE_MODE_ID, AE_AUTO, AE_FULL_MANUAL, NOT_SUPPORTED,
			      value, direction, ret_value);
}

uint8_t awb_freeze(struct apical_isp *isp, uint32_t value,
		   uint8_t direction, uint32_t *ret_value)
{
	return freeze_command(AWB_MODE_ID, AWB_AUTO, AWB_MANUAL, NOT_IMPLEMENTED,
			      value, direction, ret_value);
}

uint8_t ae_integrator_set(struct apical_isp *isp, uint32_t value,
			  uint8_t direction, uint32_t *ret_value)
{
	if (direction == COMMAND_SET)
		isp->ae.new_integrator = value;
	else if (direction == COMMAND_GET)
		*ret_value = isp->ae.integrator;
	return SUCCESS;
}

/* the entry of _CALIBRATION_AWB_SCENE_PRESETS for a mode; daylight is the first */
uint8_t get_awb_idx(uint32_t mode)
{
	if (mode < AWB_CLOUDY || mode > AWB_WARM_FLOURESCENT)
		return 0;
	return mode - AWB_DAY_LIGHT;
}

uint8_t awb_mode(struct apical_isp *isp, uint32_t value,
		 uint8_t direction, uint32_t *ret_value)
{
	const modulation_entry_t *preset;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value < AWB_AUTO || value > AWB_WARM_FLOURESCENT)
			return NOT_SUPPORTED;
		isp->awb.mode = value == AWB_AUTO;
		stab.global_manual_awb = value != AWB_AUTO;
		if (value == AWB_MANUAL) {
			AWB_fsm_process_state(&isp->awb);
		} else if (value != AWB_AUTO) {
			preset = _GET_MOD_ENTRY16_PTR(_CALIBRATION_AWB_SCENE_PRESETS) +
				 get_awb_idx(value);
			stab.global_awb_red_gain = preset->x >> 1;
			stab.global_awb_blue_gain = preset->y >> 1;
		}
		isp->awb.reserved_1920 = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = stab.global_manual_awb ? isp->awb.reserved_1920 : AWB_AUTO;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

/* A gain, Q7; it can only be set in the manual mode. */
static uint8_t awb_gain_command(uint8_t *reg, uint16_t auto_gain, uint32_t value,
				uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value > 255 || !stab.global_manual_awb)
			break;
		*reg = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = stab.global_manual_awb ? *reg : auto_gain >> 1;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t awb_red_gain(struct apical_isp *isp, uint32_t value,
		     uint8_t direction, uint32_t *ret_value)
{
	return awb_gain_command(&stab.global_awb_red_gain, isp->awb.rg_coef,
				value, direction, ret_value);
}

uint8_t awb_blue_gain(struct apical_isp *isp, uint32_t value,
		      uint8_t direction, uint32_t *ret_value)
{
	return awb_gain_command(&stab.global_awb_blue_gain, isp->awb.bg_coef,
				value, direction, ret_value);
}

/* in 100 kelvin */
uint8_t awb_temperature(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (direction != COMMAND_GET)
		return NOT_SUPPORTED;
	*ret_value = isp->awb.temperature / 100;
	return SUCCESS;
}

/* 1 / val, Q16 */
static uint16_t reciprocal(uint16_t val)
{
	return val ? 0xffff / val : 1;
}

/*
 * A limit of the colour temperature, in 100 kelvin, and the gains that belong
 * to it, from the calibrated curve.  0 is the lowest temperature there is.
 */
static void awb_set_range(uint32_t value, int32_t *temperature, uint16_t *rg, uint16_t *bg)
{
	const uint16_t *mired_lut = _GET_USHORT_PTR(_CALIBRATION_COLOR_TEMP);
	const uint16_t *rg_lut = _GET_USHORT_PTR(_CALIBRATION_CT_RG_POS_CALC);
	const uint16_t *bg_lut = _GET_USHORT_PTR(_CALIBRATION_CT_BG_POS_CALC);
	uint32_t last = _GET_LEN(_CALIBRATION_COLOR_TEMP) - 1;
	uint32_t kelvin = value * 100;
	uint32_t mired, step;
	uint8_t i;

	if (!value)
		mired = mired_lut[last];
	else	/* kelvin has overflowed when it is 0; the original divided by it */
		mired = kelvin ? MIRED_PER_KELVIN / kelvin : 0;

	if (mired <= mired_lut[0]) {
		*temperature = mired_lut[0] ? MIRED_PER_KELVIN / mired_lut[0] : 1;
		*rg = reciprocal(rg_lut[0]);
		*bg = reciprocal(bg_lut[0]);
		return;
	}
	if (mired >= mired_lut[last]) {
		*temperature = mired_lut[last] ? MIRED_PER_KELVIN / mired_lut[last] : 1;
		*rg = reciprocal(rg_lut[_GET_LEN(_CALIBRATION_CT_RG_POS_CALC) - 1]);
		*bg = reciprocal(bg_lut[_GET_LEN(_CALIBRATION_CT_BG_POS_CALC) - 1]);
		return;
	}

	for (i = 0; mired_lut[i] < mired; i++)
		;
	i--;
	step = mired_lut[i + 1] - mired_lut[i];
	if (!step)
		step = 1;
	/* rg rises with the mired value, bg falls */
	*temperature = kelvin;
	*rg = reciprocal(rg_lut[i] + (rg_lut[i + 1] - rg_lut[i]) *
				     (mired - mired_lut[i]) / step);
	*bg = reciprocal(bg_lut[i] - (bg_lut[i] - bg_lut[i + 1]) *
				     (mired - mired_lut[i]) / step);
}

uint8_t awb_range_low(struct apical_isp *isp, uint32_t value,
		      uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		awb_set_range(value, &isp->awb.temperature_min,
			      &isp->awb.rg_at_min, &isp->awb.bg_at_min);
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = isp->awb.temperature_min / 100;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t awb_range_high(struct apical_isp *isp, uint32_t value,
		       uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		awb_set_range(value, &isp->awb.temperature_max,
			      &isp->awb.rg_at_max, &isp->awb.bg_at_max);
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = isp->awb.temperature_max / 100;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

static void iridix_set_limits(uint32_t ev_lim_no_str, uint8_t strength_maximum)
{
	*_GET_UINT_PTR(_CALIBRATION_IRIDIX_EV_LIM_NO_STR_LINEAR) = ev_lim_no_str;
	*_GET_UCHAR_PTR(_CALIBRATION_IRIDIX_STRENGTH_MAXIMUM_LINEAR) = strength_maximum;
	stab.global_maximum_iridix_strength = strength_maximum;
}

uint8_t iridix(struct apical_isp *isp, uint32_t value,
	       uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		switch (value) {
		case OFF:
			apical_isp_iridix_enable_write(0);
			isp->iridix.mode = value;
			return SUCCESS;
		case MANUAL:
			apical_isp_iridix_enable_write(1);
			apical_isp_iridix_enable_write(1);
			stab.global_manual_iridix = 1;
			isp->iridix.mode = value;
			return SUCCESS;
		case UNLIMIT:
			iridix_set_limits(iridix_unlimit_ev_lim_no_str_linear,
					  iridix_unlimit_strength_maximum_linear);
			break;
		case HIGH:
			iridix_set_limits(iridix_high_ev_lim_no_str_linear,
					  iridix_high_strength_maximum_linear);
			break;
		case MEDIUM:
			iridix_set_limits(iridix_medium_ev_lim_no_str_linear,
					  iridix_medium_strength_maximum_linear);
			break;
		case LOW:
			iridix_set_limits(iridix_low_ev_lim_no_str_linear,
					  iridix_low_strength_maximum_linear);
			break;
		case AUTO:
			iridix_set_limits(iridix_high_ev_lim_no_str_linear,
					  iridix_medium_strength_maximum_linear);
			break;
		default:
			return NOT_SUPPORTED;
		}
		stab.global_manual_iridix = 0;
		apical_isp_iridix_enable_write(1);
		isp->iridix.mode = value;
		return SUCCESS;
	case COMMAND_GET:
		if (!apical_isp_iridix_enable_read())
			*ret_value = OFF;
		else
			*ret_value = stab.global_manual_iridix ? MANUAL : isp->iridix.mode;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t iridix_strength(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (direction == COMMAND_SET &&
	    (!apical_isp_iridix_enable_read() || stab.global_manual_iridix != 1))
		return NOT_PERMITTED;
	return byte_command(&stab.global_iridix_strength_target, value, direction, ret_value);
}

uint8_t dis_mode(struct apical_isp *isp, uint32_t value,
		 uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value != ENABLE && value != DISABLE)
			break;
		isp->dis.enable = value == ENABLE;
		isp->dis.reset = 1;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = enable_value((int32_t)isp->dis.enable > 0);
		return SUCCESS;
	}
	return bad_argument(ret_value);
}

/* the noise filters; there is nothing to say about a bypassed one */
uint8_t sinter(struct apical_isp *isp, uint32_t value,
	       uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (apical_isp_top_bypass_sinter_read())
		return NOT_SUPPORTED;

	switch (direction) {
	case COMMAND_SET:
		if (value != MANUAL && value != AUTO && value != OFF)
			break;
		apical_isp_sinter_enable_write(value != OFF);
		stab.global_manual_sinter = value == MANUAL;
		return SUCCESS;
	case COMMAND_GET:
		if (!apical_isp_sinter_enable_read())
			*ret_value = OFF;
		else
			*ret_value = stab.global_manual_sinter ? MANUAL : AUTO;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t sinter_strength(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (apical_isp_top_bypass_sinter_read())
		return NOT_SUPPORTED;

	switch (direction) {
	case COMMAND_SET:
		if (!apical_isp_sinter_enable_read() || stab.global_manual_sinter != 1)
			return NOT_PERMITTED;
		if (value > 255)
			return bad_argument(ret_value);
		stab.global_sinter_threshold_target = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = stab.global_sinter_threshold_target;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t temper(struct apical_isp *isp, uint32_t value,
	       uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (apical_isp_top_bypass_temper_read())
		return NOT_SUPPORTED;

	switch (direction) {
	case COMMAND_SET:
		if (value != MANUAL && value != AUTO && value != OFF)
			return bad_argument(ret_value);
		apical_isp_temper_enable_write(value != OFF);
		stab.global_manual_temper = value == MANUAL;
		return SUCCESS;
	case COMMAND_GET:
		if (!apical_isp_temper_enable_read())
			*ret_value = OFF;
		else
			*ret_value = stab.global_manual_temper ? MANUAL : AUTO;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t temper_strength(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	if (apical_isp_top_bypass_temper_read())
		return NOT_SUPPORTED;

	switch (direction) {
	case COMMAND_SET:
		if (!apical_isp_temper_enable_read() || stab.global_manual_temper != 1)
			return NOT_PERMITTED;
		if (value > 255)
			return bad_argument(ret_value);
		stab.global_temper_threshold_target = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = stab.global_temper_threshold_target;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t defect_pixel(struct apical_isp *isp, uint32_t value,
		     uint8_t direction, uint32_t *ret_value)
{
	if (direction != COMMAND_SET || value != BRIGHT_PIXELS)
		return NOT_SUPPORTED;
	stab.global_calibrate_bad_pixels = 1;
	return SUCCESS;
}

/* The black and the bright end of the histogram get cut; see sharpening. */
uint8_t antifog_mode(struct apical_isp *isp, uint32_t value,
		     uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value == ANTIFOG_ENABLE) {
			stab.global_manual_iridix = 1;
			stab.global_maximum_iridix_strength = 255;
			isp->general.antifog_mode = 1;
		} else if (value == ANTIFOG_DISABLE) {
			stab.global_maximum_iridix_strength =
				*_GET_UCHAR_PTR(_CALIBRATION_IRIDIX_STRENGTH_MAXIMUM_LINEAR);
			stab.global_manual_iridix = 0;
			isp->general.antifog_mode = 0;
		} else {
			return bad_argument(ret_value);
		}
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = isp->general.antifog_mode == 1 ? ANTIFOG_ENABLE : ANTIFOG_DISABLE;
		return SUCCESS;
	}
	return NOT_IMPLEMENTED;
}

uint8_t antifog_set_preset(struct apical_isp *isp, uint32_t value,
			   uint8_t direction, uint32_t *ret_value)
{
	uint8_t variance, strength;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		switch (value) {
		case ANTIFOG_STRONG:
			variance = 0;
			strength = 255;
			break;
		case ANTIFOG_MEDIUM:
			variance = 4;
			strength = 192;
			break;
		case ANTIFOG_WEAK:
			variance = 7;
			strength = 128;
			break;
		default:
			return bad_argument(ret_value);
		}
		if (!isp->general.antifog_mode)
			return SUCCESS;
		stab.global_manual_iridix = 1;
		apical_isp_iridix_variance_space_write(variance);
		apical_isp_iridix_variance_intensity_write(variance);
		stab.global_iridix_strength_target = strength;
		isp->general.antifog_preset = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = isp->general.antifog_preset;
		return SUCCESS;
	}
	return NOT_IMPLEMENTED;
}

/* ---- scene modes ---- */

static int algorithm_is_set(uint8_t command, uint32_t value, uint32_t *ret_value)
{
	return apical_command(TALGORITHMS, command, value, COMMAND_SET, ret_value) == SUCCESS;
}

static int saturation_is_set(uint32_t value, uint32_t *ret_value)
{
	return apical_command(TSCENE_MODES, SATURATION_STRENGTH_ID, value,
			      COMMAND_SET, ret_value) == SUCCESS;
}

/* both limits, in 100 kelvin */
static int awb_range_is_set(uint32_t low, uint32_t high, uint32_t *ret_value)
{
	int ok = algorithm_is_set(AWB_RANGE_LOW_ID, low, ret_value);

	return algorithm_is_set(AWB_RANGE_HIGH_ID, high, ret_value) && ok;
}

/* the lowest sensor and ISP gains; the exposure follows with the time */
static void force_low_gains(void)
{
	stab.global_manual_sensor_analog_gain = 1;
	stab.global_sensor_analog_gain = 1;
	stab.global_manual_sensor_digital_gain = 1;
	stab.global_sensor_digital_gain = 1;
	stab.global_manual_isp_digital_gain = 1;
	stab.global_isp_digital_gain = 1;
}

/*
 * A mode is a set of other commands, on top of the defaults.  All of them are
 * given, and then it is a FAIL if one did not succeed.
 */
uint8_t scene_mode(struct apical_isp *isp, uint32_t value,
		   uint8_t direction, uint32_t *ret_value)
{
	const uint16_t *frame_lines = &isp->sensor.ctrl.param.total.height;
	const uint8_t *skin_ccm;
	int ok, i;

	*ret_value = 0;
	if (direction == COMMAND_GET) {
		*ret_value = isp->general.scene_mode;
		return SUCCESS;
	}
	if (direction != COMMAND_SET)
		return NOT_SUPPORTED;

	/* the defaults; without a look at the results of the AWB range */
	isp->general.scene_mode = value;
	ok = algorithm_is_set(AE_MODE_ID, AE_AUTO, ret_value);
	stab.global_manual_sensor_analog_gain = 0;
	stab.global_manual_sensor_digital_gain = 0;
	stab.global_manual_isp_digital_gain = 0;
	stab.global_max_integration_time = 0xffff;
	ok &= algorithm_is_set(AWB_MODE_ID, AWB_AUTO, ret_value);
	awb_range_is_set(21, 100, ret_value);
	isp->color_matrix.manual_ccm = 0;
	ok &= saturation_is_set(128, ret_value);
	isp->sharpening.strength_scale = 128;

	switch (value) {
	case AUTO:
		break;
	case NIGHT:
		stab.global_max_integration_time = *frame_lines * 2;
		break;
	case MOTION:
		stab.global_max_integration_time = *frame_lines / 100;
		break;
	case INDOOR:
		ok &= awb_range_is_set(21, 45, ret_value);
		break;
	case BEACH_SNOW:
		force_low_gains();
		ok &= algorithm_is_set(AE_COMPENSATION_ID, 140, ret_value);
		break;
	case SUNSET:
	case DAWN:
		ok &= awb_range_is_set(35, 35, ret_value);
		ok &= saturation_is_set(154, ret_value);
		break;
	case FIREWORKS:
		force_low_gains();
		stab.global_max_integration_time = *frame_lines * 2;
		break;
	case TEXT:
		isp->sharpening.strength_scale = 154;
		break;
	case CANDLE:
		stab.global_max_integration_time = *frame_lines;
		ok &= awb_range_is_set(20, 20, ret_value);
		break;
	case NIGHT_PORTRAIT:
		stab.global_max_integration_time = *frame_lines;
		/* fall through */
	case PORTRAIT:
		skin_ccm = _GET_UCHAR_PTR(_CALIBRATION_SKIN_TONE_CCM);
		isp->color_matrix.manual_ccm = 1;
		for (i = 0; i < ARRAY_SIZE(isp->color_matrix.manual_matrix); i++)
			isp->color_matrix.manual_matrix[i] = skin_ccm[i];
		break;
	default:	/* LANDSCAPE too */
		return NOT_SUPPORTED;
	}
	return ok ? SUCCESS : FAIL;
}

uint8_t color_mode(struct apical_isp *isp, uint32_t value,
		   uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		saturation_is_set(128, ret_value);
		if (value < NORMAL || value > VIVID)
			return NOT_SUPPORTED;
		if (value == VIVID)
			saturation_is_set(154, ret_value);
		isp->matrix_yuv.color_mode = value;
		matrix_yuv_update(&isp->matrix_yuv);
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = isp->matrix_yuv.color_mode;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

static uint8_t output_mode_command(struct matrix_yuv_fsm *yuv, uint8_t *format, uint32_t value,
				   uint8_t direction, uint32_t *ret_value)
{
	/* value of the API, format of the machine */
	static const uint8_t formats[][2] = {
		{ RGB,		PIPE_OUT_RGB },
		{ YUV444,	PIPE_OUT_YUV444 },
		{ YUV422,	PIPE_OUT_YUV422 },
		{ YUV420,	PIPE_OUT_YUV420 },
	};
	int i;

	*ret_value = 0;
	if (direction != COMMAND_SET && direction != COMMAND_GET)
		return NOT_IMPLEMENTED;
	for (i = 0; i < ARRAY_SIZE(formats); i++) {
		if (direction == COMMAND_SET && value == formats[i][0]) {
			*format = formats[i][1];
			matrix_yuv_update(yuv);
			return SUCCESS;
		}
		if (direction == COMMAND_GET && *format == formats[i][1]) {
			*ret_value = formats[i][0];
			return SUCCESS;
		}
	}
	return NOT_SUPPORTED;
}

uint8_t fr_output_mode(struct apical_isp *isp, uint32_t value,
		       uint8_t direction, uint32_t *ret_value)
{
	return output_mode_command(&isp->matrix_yuv, &isp->matrix_yuv.fr_pipe_output_format,
				   value, direction, ret_value);
}

uint8_t ds1_output_mode(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	return output_mode_command(&isp->matrix_yuv, &isp->matrix_yuv.ds1_pipe_output_format,
				   value, direction, ret_value);
}

uint8_t ds2_output_mode(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	return output_mode_command(&isp->matrix_yuv, &isp->matrix_yuv.ds2_pipe_output_format,
				   value, direction, ret_value);
}

uint8_t sharpening_mode(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	return NOT_SUPPORTED;
}

/* 128 is neutral.  To set it always returns NOT_SUPPORTED, also when done. */
uint8_t sharpening_strength(struct apical_isp *isp, uint32_t value,
			    uint8_t direction, uint32_t *ret_value)
{
	struct sharpening_fsm *sharpening = &isp->sharpening;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value > 255)
			break;
		sharpening->strength = value;
		if (value <= 128)
			sharpening->strength_scale = value;
		else
			sharpening->strength_scale = value * value * value * value >> 21;
		break;
	case COMMAND_GET:
		*ret_value = sharpening->strength;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

/* 128 is neutral.  The low byte of a value that is too large is kept. */
static uint8_t yuv_strength_command(struct matrix_yuv_fsm *yuv, uint8_t *strength, uint32_t value,
				    uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		*strength = value;
		if (value > 255)
			break;
		matrix_yuv_update(yuv);
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = *strength;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t brightness_strength(struct apical_isp *isp, uint32_t value,
			    uint8_t direction, uint32_t *ret_value)
{
	return yuv_strength_command(&isp->matrix_yuv, &isp->matrix_yuv.brightness_strength,
				    value, direction, ret_value);
}

uint8_t contrast_strength(struct apical_isp *isp, uint32_t value,
			  uint8_t direction, uint32_t *ret_value)
{
	return yuv_strength_command(&isp->matrix_yuv, &isp->matrix_yuv.contrast_strength,
				    value, direction, ret_value);
}

uint8_t saturation_strength(struct apical_isp *isp, uint32_t value,
			    uint8_t direction, uint32_t *ret_value)
{
	return yuv_strength_command(&isp->matrix_yuv, &isp->matrix_yuv.saturation_strength,
				    value, direction, ret_value);
}

uint8_t flash_mode(struct apical_isp *isp, uint32_t value,
		   uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		isp->flash.mode = value;
		apical_isp_raise_event(isp, EVENT_FLASH_REQUEST);
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = isp->flash.mode;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

/* It starts the flash like flash_mode(); the time is not used. */
uint8_t flash_time(struct apical_isp *isp, uint32_t value,
		   uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		apical_isp_raise_event(isp, EVENT_FLASH_REQUEST);
		return SUCCESS;
	case COMMAND_GET:
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

/* ---- register access: set address, size and source, then the value ---- */

uint8_t register_address(struct apical_isp *isp, uint32_t value,
			 uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		isp->general.reg_addr = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = isp->general.reg_addr;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t register_size(struct apical_isp *isp, uint32_t value,
		      uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		if (value != 8 && value != 16 && value != 32)
			return bad_argument(ret_value);
		isp->general.reg_size = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = isp->general.reg_size;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t register_source(struct apical_isp *isp, uint32_t value,
			uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		isp->general.reg_source = value;
		return SUCCESS;
	case COMMAND_GET:
		*ret_value = isp->general.reg_source;
		return SUCCESS;
	}
	return NOT_SUPPORTED;
}

uint8_t register_value(struct apical_isp *isp, uint32_t value,
		       uint8_t direction, uint32_t *ret_value)
{
	struct general_fsm *general = &isp->general;
	apical_sbus_ptr_t sbus;
	uint32_t addr;

	*ret_value = 0;
	switch (general->reg_source) {
	case SENSOR:
		sbus = &isp->sensor.ctrl.sbus;
		break;
	case ISP:
		sbus = &general->isp_sbus;
		break;
	case MIPI:
		sbus = &isp->sensor.iface.mipi_i2c_bus;
		general->reg_size = 16;
		break;
	default:
		return bad_argument(ret_value);
	}

	addr = general->reg_addr;
	if (sbus->mask & V4L2_SBUS_MASK_SPI_HALF_ADDR)
		addr *= 2;

	switch (direction) {
	case COMMAND_SET:
		switch (general->reg_size) {
		case 8:
			apical_sbus_write_u8(sbus, addr, value);
			return SUCCESS;
		case 16:
			apical_sbus_write_u16(sbus, addr, value);
			return SUCCESS;
		case 32:
			apical_sbus_write_u32(sbus, addr, value);
			return SUCCESS;
		}
		return bad_argument(ret_value);
	case COMMAND_GET:
		switch (general->reg_size) {
		case 8:
			*ret_value = apical_sbus_read_u8(sbus, addr);
			return SUCCESS;
		case 16:
			*ret_value = apical_sbus_read_u16(sbus, addr);
			return SUCCESS;
		case 32:
			*ret_value = apical_sbus_read_u32(sbus, addr);
			return SUCCESS;
		}
		return bad_argument(ret_value);
	}
	return NOT_SUPPORTED;
}

/* ---- calibration ---- */

/* log2 in Q16 */
uint8_t exposure_log2(struct apical_isp *isp, uint32_t value,
		      uint8_t direction, uint32_t *ret_value)
{
	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		return NOT_PERMITTED;
	case COMMAND_GET:
		*ret_value = isp->cmos.exposure_log2;
		return SUCCESS;
	}
	return NOT_IMPLEMENTED;
}

/* log2 of all gains together, rounded up */
uint8_t gain_log2(struct apical_isp *isp, uint32_t value,
		  uint8_t direction, uint32_t *ret_value)
{
	struct cmos_fsm *cmos = &isp->cmos;

	*ret_value = 0;
	switch (direction) {
	case COMMAND_SET:
		return NOT_PERMITTED;
	case COMMAND_GET:
		*ret_value = (cmos->again_log2 + cmos->dgain_log2 + cmos->isp_dgain_log2 +
			      0x7fff) >> 16;
		return SUCCESS;
	}
	return NOT_IMPLEMENTED;
}

/* Reads or replaces one calibration table. */
uint8_t apical_sensor_calibration_update(uint32_t idx, uint8_t direction, void *data,
					 uint32_t data_size, uint32_t *ret_value)
{
	void *lut;

	*ret_value = 0;
	if (idx >= _CALIBRATION_TOTAL_SIZE || !data)
		return bad_argument(ret_value);
	/* size 0: no table, as before the first start; _GET_LUT_PTR() would wait forever */
	if (!data_size || data_size != _GET_SIZE(idx)) {
		*ret_value = ERR_WRONG_SIZE;
		return FAIL;
	}

	lut = (void *)_GET_LUT_PTR(idx);
	if (direction == COMMAND_GET)
		memcpy(data, lut, data_size);
	else
		memcpy(lut, data, data_size);
	return SUCCESS;
}

/*
 * The same for a CALIBRATION_ value; a new table gets used at once where the
 * machines do not look at it all the time.
 */
uint8_t apical_api_calibration(uint8_t type, uint8_t direction, void *data,
			       uint32_t data_size, uint32_t *ret_value)
{
	const uint16_t *api2frm = GET_API2FRM_IDX();
	struct apical_fw *fw = apical_get_fw();
	struct apical_isp *isp = &fw->isp + fw->current_isp;
	uint8_t result;
	uint32_t idx;

	*ret_value = 0;
	if (direction != COMMAND_SET && direction != COMMAND_GET)
		return bad_argument(ret_value);
	if (type >= API2FRM_SIZE || api2frm[type] == 0xffff)
		return FAIL;

	idx = api2frm[type];
	result = apical_sensor_calibration_update(idx, direction, data, data_size, ret_value);
	if (direction == COMMAND_GET)
		return result;

	switch (idx) {
	case _CALIBRATION_NOISE_PROFILE_LINEAR ... _CALIBRATION_NOISE_PROFILE_FS_LIN:
	case _CALIBRATION_DEMOSAIC_LINEAR ... _CALIBRATION_DEMOSAIC_FS_LIN:
	case _CALIBRATION_GAMMA_LINEAR ... _CALIBRATION_GAMMA_FS_LIN:
	case _CALIBRATION_GAMMA_BE_0_FS_HDR ... _CALIBRATION_GAMMA_BE_0_FS_LIN:
	case _CALIBRATION_GAMMA_BE_1_FS_HDR ... _CALIBRATION_GAMMA_BE_1_FS_LIN:
	case _CALIBRATION_GAMMA_FE_0_LINEAR ... _CALIBRATION_GAMMA_FE_0_FS_LIN:
	case _CALIBRATION_GAMMA_FE_1_LINEAR ... _CALIBRATION_GAMMA_FE_1_FS_LIN:
		apical_switch_wdr_mode(isp->general.wdr_mode);
		return result;
	case _CALIBRATION_IRIDIX_ASYMMETRY:
		iridix_initialize(&isp->iridix);
		return result;
	case _CALIBRATION_MT_ABSOLUTE_LS_A_CCM_LINEAR:
	case _CALIBRATION_MT_ABSOLUTE_LS_D40_CCM_LINEAR:
	case _CALIBRATION_MT_ABSOLUTE_LS_D50_CCM_LINEAR:
	case _CALIBRATION_MT_ABSOLUTE_LS_A_CCM_HDR:
	case _CALIBRATION_MT_ABSOLUTE_LS_D40_CCM_HDR:
		color_matrix_change_CCMs(&isp->color_matrix);
		return result;
	case _CALIBRATION_DEFECT_PIXELS:
		/* the original wrote it also when data was missing or too short */
		if (result != SUCCESS)
			return result;
		return defect_pixel_table_write(data, _GET_LEN(idx)) ? FAIL : SUCCESS;
	}
	/* nothing to do; a failure is only seen in *ret_value */
	return SUCCESS;
}
