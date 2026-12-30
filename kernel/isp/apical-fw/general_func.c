/*
 * The ISP firmware of T10, T20 and T30: the WDR mode and its switch.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_calibrations.h>
#include <apical-isp/apical_ds1_gamma_rgb_mem_config.h>
#include <apical-isp/apical_ds2_gamma_rgb_mem_config.h>
#include <apical-isp/apical_fr_gamma_rgb_mem_config.h>
#include <apical-isp/apical_gamma_fe0_mem_config.h>
#include <apical-isp/apical_gamma_fe1_mem_config.h>
#include "apical_command_api.h"
#include "apical_modulation.h"

#include "apical_fw.h"
#include "apical_sbus_isp.h"

/* bins at the ends of the AE histogram that tell a high dynamic range */
#define WDR_BRIGHT_BINS		10
#define WDR_DARK_BINS_LINEAR	10
#define WDR_DARK_BINS_WDR	50

/* The exposure means something else in the other WDR mode. */
static void adjust_exposure(struct apical_fw *fw, s32 correction)
{
	struct apical_isp *isp = &fw->isp;
	struct frame_exposure *frame;
	int i;

	for (i = 0; i < CMOS_HISTORY_LEN; i++) {
		frame = cmos_get_frame_exposure_set(&isp->cmos, i);
		frame->exposure_log2 = max(frame->exposure_log2 + correction, 0);
	}
	ae_exposure_correction(&isp->ae, correction);
	cmos_set_exposure_target(&isp->cmos, isp->ae.exposure_log2, isp->ae.exposure_ratio);
	apical_fw_raise_event(fw, EVENT_EXPOSURE_CHANGED);
}

/* one word of a table that has 16 or 32-bit entries */
static u32 lut_entry(u32 table, u32 i)
{
	if (_GET_WIDTH(table) == sizeof(u32))
		return _GET_UINT_PTR(table)[i];
	return _GET_USHORT_PTR(table)[i];
}

void apical_switch_wdr_mode(u32 mode)
{
	u8 wdr_mode = mode;
	u32 table, table1, len, len1, i;

	table = _GET_HDR_TABLE_INDEX(_CALIBRATION_GAMMA_START, wdr_mode);
	len = _GET_LEN(table);
	for (i = 0; i < len; i++) {
		apical_fr_gamma_rgb_mem_array_data_write(i, _GET_USHORT_PTR(table)[i]);
		apical_ds1_gamma_rgb_mem_array_data_write(i, _GET_USHORT_PTR(table)[i]);
		apical_ds2_gamma_rgb_mem_array_data_write(i, _GET_USHORT_PTR(table)[i]);
	}

	/* the front end's compression, undone after the frame stitching */
	if (wdr_mode != WDR_MODE_LINEAR && wdr_mode != WDR_MODE_FS_LIN) {
		table = _GET_HDR_TABLE_INDEX(_CALIBRATION_GAMMA_FE_0_START, wdr_mode);
		table1 = _GET_HDR_TABLE_INDEX(_CALIBRATION_GAMMA_FE_1_START, wdr_mode);
		len = _GET_LEN(table);
		len1 = _GET_LEN(table1);
		apical_isp_gamma_fe_mcu_priority_write(1);
		for (i = 0; i < len; i++)
			apical_gamma_fe0_mem_array_data_write(i, lut_entry(table, i));
		for (i = 0; i < len1; i++)
			apical_gamma_fe1_mem_array_data_write(i, lut_entry(table1, i));
		apical_isp_gamma_fe_mcu_priority_write(0);
		apical_isp_gamma_fe_enable_0_write(1);
		apical_isp_gamma_fe_enable_1_write(1);
	}

	table = _GET_HDR_TABLE_INDEX(_CALIBRATION_DEMOSAIC_START, wdr_mode);
	len = _GET_LEN(table);
	for (i = 0; i < len; i++)
		apical_isp_demosaic_lut_weight_lut_write(i, _GET_UCHAR_PTR(table)[i]);

	table = _GET_HDR_TABLE_INDEX(_CALIBRATION_NOISE_PROFILE_START, wdr_mode);
	len = _GET_LEN(table);
	for (i = 0; i < len; i++) {
		apical_isp_noise_profile_lut_weight_lut_write(i, _GET_UCHAR_PTR(table)[i]);
		apical_isp_noise_profile_raw_frontend_lut_weight_lut_write(i,
								_GET_UCHAR_PTR(table)[i]);
	}

	if (wdr_mode != WDR_MODE_LINEAR)
		apical_ext_system_antiflicker_enable_write(0);
	shading_mesh_load(wdr_mode);
}

/* The strength table is by gain: from the first entry to the last. */
static void general_set_sinter_limits(u32 table)
{
	stab.global_minimum_sinter_strength = _GET_MOD_ENTRY16_PTR(table)[0].y;
	stab.global_maximum_sinter_strength = _GET_MOD_ENTRY16_PTR(table)[_GET_ROWS(table) - 1].y;
}

static void general_set_wdr_mode(struct general_fsm *general)
{
	const sensor_param_t *param = &general->isp->sensor.ctrl.param;

	apical_switch_wdr_mode(general->wdr_mode);

	switch (general->wdr_mode) {
	case WDR_MODE_LINEAR:
		stab.global_max_integration_time = param->integration_time_limit;
		general_set_sinter_limits(_CALIBRATION_SINTER_STRENGTH_LINEAR);
		load_isp_sequence(1);
		break;
	case WDR_MODE_FS_HDR:
		stab.global_max_integration_time = param->integration_time_max;
		general_set_sinter_limits(_CALIBRATION_SINTER_STRENGTH_FS_HDR);
		load_isp_sequence(0);
		break;
	case WDR_MODE_NATIVE:
		stab.global_max_integration_time = param->integration_time_max;
		general_set_sinter_limits(_CALIBRATION_SINTER_STRENGTH_NATIVE);
		break;
	case WDR_MODE_FS_LIN:
		general_set_sinter_limits(_CALIBRATION_SINTER_STRENGTH_FS_LIN);
		break;
	}

	iridix_initialize(&general->isp->iridix);
	sharpening_initialize(&general->isp->sharpening);
}

void general_initialize(struct general_fsm *general)
{
	apical_sbus_isp_init(&general->isp_sbus);
	general->isp_sbus.mask = V4L2_SBUS_MASK_SAMPLE_8BITS | V4L2_SBUS_MASK_SAMPLE_32BITS |
				 V4L2_SBUS_MASK_ADDR_16BITS;
	general->repeat_irq_mask = APICAL_IRQ_MASK(APICAL_IRQ_FRAME_START) |
				   APICAL_IRQ_MASK(APICAL_IRQ_FRAME_END);
	general->color_mode = NORMAL;
	general->scene_mode = AUTO;
	general->reg_source = SENSOR;
	general_set_wdr_mode(general);
	general_request_interrupt(general, general->repeat_irq_mask);
}

/*
 * The automatic WDR switch: act when for some frames more than 6.4 % of the
 * pixels were very dark or very bright, or in a WDR mode when there were not so
 * many.  Both ways lead to the linear mode in this configuration.
 */
void general_frame_start(struct general_fsm *general)
{
	struct apical_isp *isp = general->isp;
	int linear = general->wdr_mode == WDR_MODE_LINEAR;
	int dark_bins = linear ? WDR_DARK_BINS_LINEAR : WDR_DARK_BINS_WDR;
	u32 pixels = 0;
	int i, many;

	if (!general->wdr_auto)
		return;
	/* the first frames may come before the first histogram: do not divide by 0 */
	if (!isp->ae.hist_sum)
		return;

	for (i = ISP_FULL_HISTOGRAM_SIZE - WDR_BRIGHT_BINS; i < ISP_FULL_HISTOGRAM_SIZE; i++)
		pixels += isp->ae.hist[i];
	for (i = 0; i < dark_bins; i++)
		pixels += isp->ae.hist[i];
	many = pixels * 1000 / isp->ae.hist_sum > WDR_SWITCH_THRESHOLD;
	if (many != linear) {
		general->wdr_switch_frames = 0;
		return;
	}

	if (++general->wdr_switch_frames <= WDR_SWITCH_FRAMES)
		return;
	general->wdr_switch_frames = 0;
	isp->general.wdr_mode_req = WDR_AUTO_SWITCH_TO;
	adjust_exposure(isp->fw, linear ? -(WDR_SWITCH_EXPOSURE_CORRECTION) :
					  WDR_SWITCH_EXPOSURE_CORRECTION);
}

/* A new WDR mode is used from the next frame on. */
void general_frame_end(struct general_fsm *general)
{
	struct apical_isp *isp = general->isp;
	sensor_control_t *ctrl = &isp->sensor.ctrl;

	if (general->wdr_mode == general->wdr_mode_req)
		return;
	general->wdr_mode = general->wdr_mode_req;
	ctrl->set_wdr_mode(&ctrl->sbus, general->wdr_mode_req, &ctrl->param);
	ctrl->param.sensor_ctx.wdr_mode = general->wdr_mode_req;
	general_set_wdr_mode(general);
	color_matrix_change_CCMs(&general->isp->color_matrix);
	general->wdr_switch_frames = 0;
}

void general_fsm_process_interrupt(struct general_fsm *general, u8 irq)
{
	if (irq == APICAL_IRQ_FRAME_START)
		general_frame_start(general);
	else if (irq == APICAL_IRQ_FRAME_END)
		general_frame_end(general);
}

/* What the front end's two tables make of a value. */
u16 calc_fe_lut_output(struct general_fsm *general, u16 val)
{
	u32 wdr_mode = general->isp->general.wdr_mode;
	u32 table;

	if (wdr_mode == WDR_MODE_LINEAR)
		return val;
	table = _GET_HDR_TABLE_INDEX(_CALIBRATION_GAMMA_FE_0_START, wdr_mode);
	val = calc_equidistant_modulation_u16(val, _GET_USHORT_PTR(table), _GET_LEN(table));
	table = _GET_HDR_TABLE_INDEX(_CALIBRATION_GAMMA_FE_1_START, wdr_mode);
	return calc_equidistant_modulation_u16(val, _GET_USHORT_PTR(table), _GET_LEN(table));
}

/*
 * The other direction.  It takes the 32-bit tables for 16-bit ones, so the
 * result is of no use; nobody calls it.
 */
u16 calc_fe_lut_input(struct general_fsm *general, u16 val)
{
	u32 table0, table1;

	switch (general->isp->general.wdr_mode) {
	case WDR_MODE_FS_HDR:
		table1 = _CALIBRATION_GAMMA_FE_1_FS_HDR;
		table0 = _CALIBRATION_GAMMA_FE_0_FS_HDR;
		break;
	case WDR_MODE_NATIVE:
		table1 = _CALIBRATION_GAMMA_FE_1_NATIVE;
		table0 = _CALIBRATION_GAMMA_FE_0_NATIVE;
		break;
	case WDR_MODE_FS_LIN:
		table1 = _CALIBRATION_GAMMA_FE_1_FS_LIN;
		table0 = _CALIBRATION_GAMMA_FE_0_FS_LIN;
		break;
	default:
		return val;
	}
	val = calc_inv_equidistant_modulation_u16(val, (const u16 *)_GET_UINT_PTR(table1),
						  _GET_LEN(table1));
	return calc_inv_equidistant_modulation_u16(val, (const u16 *)_GET_UINT_PTR(table0),
						   _GET_LEN(table0));
}
