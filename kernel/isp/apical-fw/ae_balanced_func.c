/*
 * The ISP firmware of T10, T20 and T30: the automatic exposure.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_calibrations.h>
#include <apical-isp/apical_histogram_mem_config.h>
#include "apical_command_api.h"

#include "apical_fw.h"

#define AE_ZONE_WEIGHT		15
#define AE_MANUAL_SHIFT		6		/* the API's exposure is Q6 */
/* compensation and correction of 1/32 stop each, 128 is none */
#define AE_CORRECTION_NONE	128
#define AE_CORRECTION_SHIFT	(LOG2_GAIN_SHIFT - LIN_EQUATION_FRACTION_SIZE)

static const u32 *ae_params(struct AE_fsm *ae)
{
	return _GET_UINT_PTR(_GET_HDR_TABLE_INDEX(_CALIBRATION_AE_BALANCED_START,
						  ae->isp->general.wdr_mode));
}

/* In these modes the histogram is that of square roots. */
static int ae_hist_is_sqrt(struct AE_fsm *ae)
{
	u8 wdr_mode = ae->isp->general.wdr_mode;

	return wdr_mode == WDR_MODE_FS_HDR || wdr_mode == WDR_MODE_NATIVE;
}

void ae_initialize(struct AE_fsm *ae)
{
	u32 row, col;

	for (row = 0; row < ISP_VERT_ZONES_MAX; row++)
		for (col = 0; col < ISP_HOR_ZONES_MAX; col++)
			apical_isp_zones_aexp_weight_write(row, col, AE_ZONE_WEIGHT);

	ae->repeat_irq_mask = APICAL_IRQ_MASK(APICAL_IRQ_AE_STATS);
	AE_request_interrupt(ae, ae->repeat_irq_mask);
}

/* A bin is a floating point number: 4 bits exponent, 12 bits mantissa. */
void ae_read_full_histogram_data(struct AE_fsm *ae)
{
	u32 *copy = (u32 *)get_apical_api_buffer();
	u32 sum = 0, val, shift;
	int i;

	for (i = 0; i < ISP_FULL_HISTOGRAM_SIZE; i++) {
		val = apical_histogram_mem_array_data_read(i);
		shift = (val >> 12) & 0xf;
		val &= 0xfff;
		if (shift)
			val = (val | 0x1000) << (shift - 1);
		ae->hist[i] = val;
		sum += val;
	}
	ae->hist_sum = sum;

	if (ae->copy_hist) {
		ae->copy_hist = 0;
		for (i = 0; i < ISP_FULL_HISTOGRAM_SIZE; i++)
			copy[i] = ae->hist[i];
		apical_api_buffer_data_size = sizeof(ae->hist);
	}
}

void AE_fsm_process_interrupt(struct AE_fsm *ae, u8 irq)
{
	if (irq != APICAL_IRQ_AE_STATS)
		return;
	ae_read_full_histogram_data(ae);
	apical_isp_raise_event(ae->isp, EVENT_AE_STATS_READY);
}

/*
 * The ratio, Q6, that brings the bin down to which the long exposure may clip
 * to the end of the histogram.
 */
static u32 ae_exposure_ratio_by_hist(struct AE_fsm *ae, u32 clip)
{
	u32 limit = ((u64)clip * ae->hist_sum) >> 8;
	u32 pixels = 0;
	u32 ratio;
	int i;

	for (i = ISP_FULL_HISTOGRAM_SIZE - 1; i >= 0; i--) {
		pixels += ae->hist[i];
		if (pixels > limit)
			break;
	}
	/*
	 * With an empty histogram the search went on below hist[0] and ended
	 * there with a ratio of 0.
	 */
	if (i < 0)
		return 0;

	ratio = 255 * 128 / (2 * i + 1);
	if (ae_hist_is_sqrt(ae))
		ratio = ratio * ratio / EXPOSURE_RATIO_ONE;
	return ratio;
}

u32 ae_calculate_exposure_ratio(struct AE_fsm *ae)
{
	const u32 *param = ae_params(ae);
	u32 max_ratio = stab.global_max_exposure_ratio * EXPOSURE_RATIO_ONE;
	u32 frames = param[AE_PARAM_ER_AVG_COEFF];
	u32 ratio;

	if (stab.global_manual_exposure_ratio)
		ratio = stab.global_exposure_ratio << 3;
	else
		ratio = ae_exposure_ratio_by_hist(ae, param[AE_PARAM_LONG_CLIP]);
	ratio = min(max(ratio, (u32)EXPOSURE_RATIO_ONE), max_ratio);

	if (frames) {
		ae->exposure_ratio_sum += ratio - ae->exposure_ratio_sum / frames;
		ratio = ae->exposure_ratio_sum / frames;
	}
	if (!stab.global_manual_exposure_ratio)
		stab.global_exposure_ratio = ratio >> 3;
	return ratio;
}

/*
 * The mean of the histogram in half bins.  The brightest tail bins get a weight
 * that grows to the end, so that clipping lowers the exposure.
 */
static u32 ae_hist_mean(struct AE_fsm *ae, u32 tail)
{
	int is_sqrt = ae_hist_is_sqrt(ae);
	u64 sum = 0, val;
	u32 i;

	/* a wrong calibration must not lead out of the histogram */
	tail = min(tail, (u32)ISP_FULL_HISTOGRAM_SIZE);

	for (i = 0; i < ISP_FULL_HISTOGRAM_SIZE; i++) {
		val = 2 * i + 1;		/* the middle of the bin */
		if (is_sqrt)
			val *= val;
		val *= ae->hist[i];
		if (i >= ISP_FULL_HISTOGRAM_SIZE - tail)
			val *= (tail - ISP_FULL_HISTOGRAM_SIZE + 2 + i) >> 1;
		sum += val;
	}
	if (is_sqrt)
		return sqrt32(div64_u64(sum, ae->hist_sum)) >> 1;
	return div64_u64(sum, ae->hist_sum * 2);
}

/* The wanted brightness depends on the exposure: a table with lines between. */
static u8 ae_correction(struct AE_fsm *ae, u32 exposure)
{
	const u8 *correction = _GET_UCHAR_PTR(_GET_HDR_TABLE_INDEX(_CALIBRATION_AE_CORRECTION_START,
							ae->isp->general.wdr_mode));
	const u32 *exposures = _GET_UINT_PTR(_CALIBRATION_AE_EXPOSURE_CORRECTION);
	u32 len = _GET_LEN(_CALIBRATION_AE_EXPOSURE_CORRECTION);
	u32 i;

	if (exposure <= exposures[0])
		return correction[0];
	if (exposure >= exposures[len - 1])
		return correction[len - 1];

	for (i = 1; i < len; i++) {
		int low = correction[i - 1];
		s32 range = exposures[i] - exposures[i - 1];

		if (exposure >= exposures[i])
			continue;
		if (!range)
			return low;
		return low + (s32)((correction[i] - low) * (exposure - exposures[i - 1])) / range;
	}
	return 0;
}

/* How far, in log2, the picture is from the brightness it should have. */
void ae_calculate_target(struct AE_fsm *ae)
{
	const u32 *param = ae_params(ae);
	s32 error;
	u32 mean;

	if (!ae->hist_sum)
		return;

	mean = ae_hist_mean(ae, param[AE_PARAM_TAIL_WEIGHT]);
	error = log2_fixed_to_fixed(param[AE_PARAM_TARGET_POINT], 0, LOG2_GAIN_SHIFT) -
		log2_fixed_to_fixed(mean, 0, LOG2_GAIN_SHIFT);
	error += (stab.global_ae_compensation - AE_CORRECTION_NONE) * (1 << AE_CORRECTION_SHIFT);
	error += (ae_correction(ae, math_exp2(ae->exposure_log2, LOG2_GAIN_SHIFT,
					      AE_MANUAL_SHIFT)) - AE_CORRECTION_NONE) *
		 (1 << AE_CORRECTION_SHIFT);
	ae->error_log2 = error;
}

void set_integrator_ae(struct AE_fsm *ae, s64 integrator)
{
	ae->new_integrator = integrator;
}

/* A PI controller for the exposure; the integrator is param[0] * exposure. */
static s32 ae_control(struct AE_fsm *ae)
{
	s32 coeff = ae_params(ae)[AE_PARAM_PI_COEFF];
	const sensor_param_t *param = &ae->isp->sensor.ctrl.param;
	u32 max_exposure;
	s64 max_integrator;

	max_exposure = log2_fixed_to_fixed(apical_ext_system_max_integration_time_read(), 0,
					   LOG2_GAIN_SHIFT) +
		       param->again_log2_max + param->dgain_log2_max +
		       ae->isp->cmos.max_isp_dgain_log2;
	max_integrator = (s64)coeff * max_exposure;

	if (ae->new_integrator) {
		ae->integrator = ae->new_integrator;
		ae->new_integrator = 0;
	} else {
		ae->integrator = min(ae->integrator + ae->error_log2, max_integrator);
	}
	if (ae->integrator < 0)
		ae->integrator = 0;
	return div64_s64(ae->integrator + ae->error_log2, coeff);
}

void ae_calculate_exposure(struct AE_fsm *ae)
{
	s32 exposure;

	if (stab.global_manual_exposure) {
		exposure = log2_fixed_to_fixed(stab.global_manual_exposure_time, AE_MANUAL_SHIFT,
					       LOG2_GAIN_SHIFT);
		exposure = max(exposure, 0);
	} else {
		exposure = max(ae_control(ae), 0);
		stab.global_manual_exposure_time = math_exp2(exposure, LOG2_GAIN_SHIFT,
							     AE_MANUAL_SHIFT);
	}
	ae->exposure_log2 = exposure;
	ae->exposure_ratio = ae_calculate_exposure_ratio(ae);
	cmos_set_exposure_target(&ae->isp->cmos, exposure, ae->exposure_ratio);
}

/*
 * The exposure has another meaning from now on.  The product is unsigned: a
 * correction below 0 adds almost 2^32, and only the limit in ae_control()
 * takes that back.
 */
void ae_exposure_correction(struct AE_fsm *ae, s32 correction)
{
	ae->integrator += correction * ae_params(ae)[AE_PARAM_PI_COEFF];
}
