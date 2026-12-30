/*
 * The ISP firmware of T10, T20 and T30: noise reduction within and between frames.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_isp_config.h>

#include "apical_fw.h"
#include "apical_modulation.h"

#define LOG16_RATIO_ONE		96	/* log16(EXPOSURE_RATIO_ONE) */

/* All gains together, log2, Q8: the tables' x. */
static u16 noise_reduction_gain(struct noise_reduction_fsm *nr)
{
	const struct cmos_fsm *cmos = &nr->isp->cmos;

	return (cmos->again_log2 + cmos->dgain_log2 + cmos->isp_dgain_log2) >> 8;
}

/* The value for a gain from the table of the WDR mode in use. */
static u16 noise_reduction_lookup(struct noise_reduction_fsm *nr, u32 table, u16 gain)
{
	u32 idx = _GET_HDR_TABLE_INDEX(table, nr->isp->general.wdr_mode);

	return calc_modulation_u16(gain, _GET_MOD_ENTRY16_PTR(idx), _GET_ROWS(idx));
}

/* The defect pixels' slope and threshold. */
void dynamic_dpc_strength_calculate(struct noise_reduction_fsm *nr)
{
	u16 slope = apical_isp_raw_frontend_dp_slope_read();
	u16 threshold = apical_isp_raw_frontend_dp_threshold_read();

	if (nr->isp->general.wdr_mode != WDR_MODE_FS_LIN) {
		u16 gain = noise_reduction_gain(nr);

		slope = noise_reduction_lookup(nr, _CALIBRATION_DP_SLOPE_START, gain);
		threshold = noise_reduction_lookup(nr, _CALIBRATION_DP_THRESHOLD_START, gain);
	}
	apical_isp_raw_frontend_dp_slope_write(slope);
	apical_isp_raw_frontend_dp_threshold_write(threshold);
}

void stitching_error_calculate(struct noise_reduction_fsm *nr)
{
	u8 mode = nr->isp->general.wdr_mode;
	u16 thresh = calc_modulation_u16(noise_reduction_gain(nr),
				_GET_MOD_ENTRY16_PTR(_CALIBRATION_STITCHING_ERROR_THRESH),
				_GET_ROWS(_CALIBRATION_STITCHING_ERROR_THRESH));

	if (mode == WDR_MODE_FS_HDR || mode == WDR_MODE_FS_LIN)
		apical_isp_frame_stitch_stitch_error_thresh_write(thresh);
}

void sinter_strength_calculate(struct noise_reduction_fsm *nr)
{
	u8 mode = nr->isp->general.wdr_mode;
	u8 ratio_log = log16(nr->isp->cmos.exposure_ratio_real);
	u16 target;

	if (stab.global_manual_sinter) {
		target = stab.global_sinter_threshold_target;
	} else {
		u16 gain = noise_reduction_gain(nr);
		u32 idx = _GET_HDR_TABLE_INDEX(_CALIBRATION_SINTER_STRENGTH_START, mode);
		u16 val;

		target = calc_scaled_modulation_u16(gain, stab.global_minimum_sinter_strength,
						    stab.global_maximum_sinter_strength,
						    _GET_MOD_ENTRY16_PTR(idx), _GET_ROWS(idx));
		target = min_t(u16, target, 255);
		stab.global_sinter_threshold_target = target;

		val = noise_reduction_lookup(nr, _CALIBRATION_SINTER_STRENGTH1_START, gain);
		apical_isp_sinter_strength_1_write(val);

		val = noise_reduction_lookup(nr, _CALIBRATION_SINTER_THRESH1_START, gain);
		apical_isp_sinter_thresh_1h_write(val);
		apical_isp_sinter_thresh_1v_write(val);

		val = noise_reduction_lookup(nr, _CALIBRATION_SINTER_THRESH4_START, gain);
		apical_isp_sinter_thresh_4h_write(val);
		apical_isp_sinter_thresh_4v_write(val);
	}

	nr->sinter_target = target;
	nr->sinter_thresh_short = target;
	nr->sinter_thresh_long = target;
	/* the long exposure has less noise */
	if (mode != WDR_MODE_FS_LIN)
		nr->sinter_thresh_long = target - ratio_log + LOG16_RATIO_ONE;
	if (nr->sinter_thresh_long < 0)
		nr->sinter_thresh_long = 0;
}

void temper_strength_calculate(struct noise_reduction_fsm *nr)
{
	u16 ratio = nr->isp->cmos.exposure_ratio_real;
	s16 ratio_log = log16(ratio) - LOG16_RATIO_ONE;
	u16 target;

	if (stab.global_manual_temper) {
		target = stab.global_temper_threshold_target;
	} else {
		target = calc_modulation_u16(noise_reduction_gain(nr),
					     _GET_MOD_ENTRY16_PTR(_CALIBRATION_TEMPER_STRENGTH),
					     _GET_ROWS(_CALIBRATION_TEMPER_STRENGTH));
		/* the API reads the low byte, not the limited value */
		stab.global_temper_threshold_target = target;
		target = min_t(u16, target, 255);
	}

	nr->temper_target = target;
	nr->temper_thresh_short = target;
	/* a ratio below 1 gives 0 too */
	if (ratio_log >= 0 && ratio_log < target)
		nr->temper_thresh_long = target - ratio_log;
	else
		nr->temper_thresh_long = 0;

	nr->long_ratio = nr->long_ratio_factor * ratio >> 6;
	if (ratio)
		nr->short_ratio = (192 * EXPOSURE_RATIO_ONE) / ratio;
}

void noise_reduction_hw_init(struct noise_reduction_fsm *nr)
{
	apical_isp_temper_enable_write(0);
	apical_isp_temper_frame_buffer_frame_write_on_write(0);
}

void noise_reduction_initialize(struct noise_reduction_fsm *nr)
{
	const modulation_entry_t *table;

	nr->sinter_enable = 1;
	nr->temper_enable = 1;
	nr->reserved = 15;
	nr->sinter_strength = 15;
	nr->temper_target = 15;
	nr->sinter_target = 15;

	table = _GET_MOD_ENTRY16_PTR(_CALIBRATION_TEMPER_STRENGTH);
	stab.global_minimum_temper_strength = table[0].y;
	table += _GET_ROWS(_CALIBRATION_TEMPER_STRENGTH) - 1;
	stab.global_maximum_temper_strength = table->y;

	apical_isp_demosaic_np_offset_write(*_GET_USHORT_PTR(_CALIBRATION_NP_LUT_MEAN));
}

/*
 * One exposure's threshold of the stitching, as the noise profile wants it:
 * scaled to the short exposure and through the front end's gamma.
 */
static u16 noise_profile_threshold(struct noise_reduction_fsm *nr, u16 thresh)
{
	u16 val = (thresh << 10) / nr->isp->cmos.exposure_ratio_real;

	val += *_GET_UINT_PTR(_CALIBRATION_BLACK_LEVEL_FS);
	return calc_fe_lut_output(&nr->isp->general, val);
}

/* Two exposures are stitched: each part of the picture has its own noise. */
static void noise_profile_set_hdr(struct noise_reduction_fsm *nr)
{
	int ratio = nr->isp->cmos.exposure_ratio_real;
	u16 long_thresh, short_thresh, mean;
	int mean_long, weight;

	long_thresh = noise_profile_threshold(nr, apical_isp_frame_stitch_long_thresh_read());
	short_thresh = noise_profile_threshold(nr, apical_isp_frame_stitch_short_thresh_read());

	mean = *_GET_USHORT_PTR(_CALIBRATION_NP_LUT_MEAN);
	mean_long = (mean << 6) / ratio;
	weight = mean + 15 + ((ratio + 32) >> 6) - mean_long;

	apical_isp_noise_profile_exp_thresh_write(short_thresh);
	apical_isp_noise_profile_short_ratio_write(3);
	apical_isp_noise_profile_long_ratio_write(16256 / (long_thresh >> 4) + 1);
	apical_isp_noise_profile_lut_weight_lut_write(127, weight);

	nr->sinter_thresh_long = nr->sinter_target + mean_long;
	nr->sinter_thresh_short = nr->sinter_target + mean;
}

static void noise_profile_set_linear(void)
{
	apical_isp_noise_profile_exp_thresh_write(0xffff);
	apical_isp_noise_profile_short_ratio_write(0x20);
	apical_isp_noise_profile_long_ratio_write(4);
}

void noise_reduction_update(struct noise_reduction_fsm *nr)
{
	u8 mode = nr->isp->general.wdr_mode;
	u32 idx = _GET_HDR_TABLE_INDEX(_CALIBRATION_DEMOSAIC_NP_OFFSET_START, mode);

	/* the number of rows is always the linear table's */
	apical_isp_demosaic_np_offset_write(
		calc_modulation_u16(noise_reduction_gain(nr), _GET_MOD_ENTRY16_PTR(idx),
				    _GET_ROWS(_CALIBRATION_DEMOSAIC_NP_OFFSET_START)));

	if (mode == WDR_MODE_FS_LIN || mode == WDR_MODE_FS_HDR)
		stitching_error_calculate(nr);

	if (nr->sinter_enable == 1) {
		nr->sinter_strength = stab.global_sinter_threshold_target;
		sinter_strength_calculate(nr);

		if (nr->isp->cmos.exposure_ratio_real && mode == WDR_MODE_FS_HDR)
			noise_profile_set_hdr(nr);
		else
			noise_profile_set_linear();

		apical_isp_sinter_thresh_long_write(min_t(int, nr->sinter_thresh_long, 255));
		apical_isp_sinter_thresh_short_write(min_t(int, nr->sinter_thresh_short, 255));
	}

	if (nr->temper_enable == 1) {
		temper_strength_calculate(nr);
		dynamic_dpc_strength_calculate(nr);
		apical_isp_temper_thresh_long_write(nr->temper_thresh_long);
		apical_isp_temper_thresh_short_write(nr->temper_thresh_short);
	}
}
