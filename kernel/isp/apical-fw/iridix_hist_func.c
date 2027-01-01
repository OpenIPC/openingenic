/*
 * The ISP firmware of T10, T20 and T30: the tone mapping (iridix).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <apical-isp/apical_calibrations.h>
#include "apical_modulation.h"

#include "apical_fw.h"

#define IRIDIX_GAIN_ONE		256		/* Q8 */
#define PER_CENT		100

/*
 * At the frame's end.  Iridix works with the statistics of the frame before,
 * so correct them by how the exposure changed.  While it does not, let the
 * strength follow slowly.
 */
void iridix_fsm_process_interrupt(struct iridix_fsm *iridix, u8 irq)
{
	struct cmos_fsm *cmos;
	s32 exposure, correction;
	u32 frames;
	u16 strength;
	int frame;

	if (irq != APICAL_IRQ_FRAME_END)
		return;

	frame = apical_isp_temper_temper2_mode_read() ? 1 : 0;
	cmos = &iridix->isp->cmos;
	exposure = cmos_get_frame_exposure_set(cmos, frame)->exposure_log2;
	correction = math_exp2(cmos_get_frame_exposure_set(cmos, frame - 1)->exposure_log2 -
			       exposure, LOG2_GAIN_SHIFT, 8);
	if (correction < 0)
		correction = IRIDIX_GAIN_ONE;
	else if (correction > 4096)	/* one more than the register takes: it becomes 0 */
		correction = 4096;
	apical_isp_iridix_collection_correction_write(correction);
	if (correction != IRIDIX_GAIN_ONE)
		return;

	frames = _GET_UCHAR_PTR(_CALIBRATION_IRIDIX_AVG_COEF)[0];
	strength = iridix->strength;
	if (frames > 1) {
		iridix->strength_sum += strength - iridix->strength_sum / frames;
		strength = iridix->strength_sum / frames;
	}
	apical_isp_iridix_strength_write(strength >> 8);
}

/* The gamma before and after iridix. */
void iridix_init_pre_post_gamma(struct iridix_fsm *iridix)
{
	const u32 rev = _CALIBRATION_IRIDIX_REC709TORGB, fwd = _CALIBRATION_IRIDIX_RGB2REC709;
	u8 wdr_mode;
	u32 i;

	apical_isp_iridix_rev_percept_enable_write(0);
	apical_isp_iridix_fwd_percept_enable_write(0);

	if (_GET_WIDTH(rev) == sizeof(u32)) {
		for (i = 0; i < _GET_LEN(rev); i++)
			apical_isp_iridix_lut_rev_percept_lut_write(i, _GET_UINT_PTR(rev)[i]);
		for (i = 0; i < _GET_LEN(fwd); i++)
			apical_isp_iridix_lut_fwd_percept_lut_write(i, _GET_UINT_PTR(fwd)[i]);
	} else {
		for (i = 0; i < _GET_LEN(fwd); i++) {
			wdr_mode = iridix->isp->general.wdr_mode;
			if (wdr_mode == WDR_MODE_FS_HDR || wdr_mode == WDR_MODE_NATIVE) {
				/* here the data are square roots */
				apical_isp_iridix_lut_rev_percept_lut_write(i,
						sqrt32((u32)_GET_USHORT_PTR(rev)[i] << 16));
				apical_isp_iridix_lut_fwd_percept_lut_write(i,
						sqrt32((u32)_GET_USHORT_PTR(fwd)[i] << 8));
			} else {
				apical_isp_iridix_lut_rev_percept_lut_write(i,
						_GET_USHORT_PTR(rev)[i]);
				apical_isp_iridix_lut_fwd_percept_lut_write(i,
						_GET_USHORT_PTR(fwd)[i] >> 4);
			}
		}
	}

	apical_isp_iridix_rev_percept_enable_write(1);
	apical_isp_iridix_fwd_percept_enable_write(1);
}

void iridix_initialize(struct iridix_fsm *iridix)
{
	const u32 asymmetry = _CALIBRATION_IRIDIX_ASYMMETRY;
	u32 table;
	u8 percept;
	u16 i;

	iridix->repeat_irq_mask = APICAL_IRQ_MASK(APICAL_IRQ_FRAME_END);
	iridix_init_pre_post_gamma(iridix);

	if (_GET_WIDTH(asymmetry) == sizeof(u32)) {
		apical_isp_iridix_rev_percept_enable_write(1);
		for (i = 0; i < _GET_LEN(asymmetry); i++)
			apical_isp_iridix_lut_asymmetry_lut_write(i, _GET_UINT_PTR(asymmetry)[i]);
	} else {
		for (i = 0; i < _GET_LEN(asymmetry); i++)
			apical_isp_iridix_lut_asymmetry_lut_write(i, _GET_USHORT_PTR(asymmetry)[i]);
	}
	stab.global_iridix_strength_target = iridix->strength;

	switch (iridix->isp->general.wdr_mode) {
	case WDR_MODE_FS_HDR:
	case WDR_MODE_NATIVE:
		table = _CALIBRATION_IRIDIX_STRENGTH_MAXIMUM_WDR;
		percept = 0;
		break;
	case WDR_MODE_FS_LIN:
		table = _CALIBRATION_IRIDIX_STRENGTH_MAXIMUM_WDR;
		percept = 1;
		break;
	default:
		table = _CALIBRATION_IRIDIX_STRENGTH_MAXIMUM_LINEAR;
		percept = 1;
		break;
	}
	stab.global_maximum_iridix_strength = _GET_UCHAR_PTR(table)[0];
	apical_isp_iridix_rev_percept_enable_write(percept);
	apical_isp_iridix_fwd_percept_enable_write(percept);

	iridix_request_interrupt(iridix, iridix->repeat_irq_mask);
}

/* How much gain, 256 / mean, the darkest few per cent of the pixels could take. */
static s32 iridix_dark_gain(const struct AE_fsm *ae)
{
	u32 black_percent = _GET_USHORT_PTR(_CALIBRATION_IRIDIX_BLACK_PRC)[0];
	u32 limit = black_percent * ae->hist_sum / PER_CENT;
	u32 pixels = 0, sum = 0, mean;
	int i;

	for (i = 0; i < ISP_FULL_HISTOGRAM_SIZE; i++) {
		pixels += ae->hist[i];
		sum += ae->hist[i] * i;
		if (pixels > limit)
			break;
	}
	if (!sum)
		return _GET_USHORT_PTR(_CALIBRATION_IRIDIX_GAIN_MAX)[0];
	/* a mean below 1 became a division by 0 */
	mean = max(sum / (black_percent << 8), 1u);
	return pixels / mean;
}

/* 100 up to one exposure, 0 above another, and a line between them */
static s32 iridix_exposure_percent(u32 exposure_log2, u32 wdr_mode)
{
	u32 none = _GET_UINT_PTR(_GET_HDR_TABLE_INDEX(_CALIBRATION_IRIDIX_EV_LIM_NO_STR_START,
						      wdr_mode))[0];
	u32 full = _GET_UINT_PTR(_CALIBRATION_IRIDIX_EV_LIM_FULL_STR)[0];
	u32 range = none - full;

	if (exposure_log2 < full)
		return PER_CENT;
	if (exposure_log2 > none)
		return 0;
	return PER_CENT - (exposure_log2 - full) * PER_CENT / (range ? range : 1);
}

/* The strength, Q8, by the histogram and the exposure. */
u16 iridix_control_strength_calculate(struct iridix_fsm *iridix)
{
	struct apical_isp *isp = iridix->isp;
	u8 wdr_mode = isp->general.wdr_mode;
	s32 gain, gain_max, range, percent, min_percent;
	s16 strength;

	/* with two exposures it depends on nothing but their ratio */
	if (wdr_mode == WDR_MODE_FS_HDR)
		return calc_modulation_u16(apical_isp_frame_stitch_exposure_ratio_read(),
				_GET_MOD_ENTRY16_PTR(_CALIBRATION_IRIDIX_STRENGTH_TABLE),
				_GET_ROWS(_CALIBRATION_IRIDIX_STRENGTH_TABLE)) << 8;

	gain = iridix_dark_gain(&isp->ae);
	if (wdr_mode == WDR_MODE_LINEAR)
		gain /= 4;
	gain_max = _GET_USHORT_PTR(_CALIBRATION_IRIDIX_GAIN_MAX)[0];
	gain = min(gain, gain_max);
	range = gain_max - 1;
	/* the gain is not limited below: only 16 bits of this are used */
	strength = (gain - 1) * PER_CENT / (range ? range : 1);
	if (strength < 0)
		strength = 0;

	percent = iridix_exposure_percent(isp->cmos.exposure_log2, wdr_mode);
	min_percent = _GET_USHORT_PTR(_CALIBRATION_IRIDIX_MIN_MAX_STR)[0];
	if (percent < min_percent) {
		if ((u32)isp->cmos.exposure_log2 <
		    _GET_UINT_PTR(_CALIBRATION_IRIDIX_EV_LIM_FULL_STR)[0])
			percent = min_percent;
		else if (percent < 0)
			percent = 0;
	}
	if (percent < strength)
		strength = percent;

	return (u32)((stab.global_maximum_iridix_strength - stab.global_minimum_iridix_strength) *
		     256 * strength) / PER_CENT + (stab.global_minimum_iridix_strength << 8);
}

void iridix_update(struct iridix_fsm *iridix)
{
	u16 strength, limit;

	if (stab.global_manual_iridix) {
		strength = stab.global_iridix_strength_target << 8;
	} else {
		strength = iridix_control_strength_calculate(iridix);
		stab.global_iridix_strength_target = strength >> 8;
	}

	limit = stab.global_minimum_iridix_strength << 8;
	if (strength < limit)
		strength = limit;
	limit = stab.global_maximum_iridix_strength << 8;
	if (strength > limit)
		strength = limit;
	iridix->strength = strength;
}
