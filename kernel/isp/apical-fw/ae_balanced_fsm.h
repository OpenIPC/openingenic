/*
 * The ISP firmware of T10, T20 and T30: the automatic exposure machine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __AE_BALANCED_FSM_H__
#define __AE_BALANCED_FSM_H__

#include <linux/types.h>

#include <apical-isp/apical_firmware_config.h>

struct apical_isp;

enum AE_state {
	AE_STATE_INIT			= 0,
	AE_STATE_STOPPED		= 1,
	AE_STATE_WAIT_STATS		= 2,
	/* 3 to 5: a new exposure is worked out */
	AE_STATE_UPDATE			= 3,	/* never entered */
	AE_STATE_TARGET			= 4,
	AE_STATE_EXPOSURE		= 5,
};

/* _CALIBRATION_AE_BALANCED_*: one table of u32 per WDR mode */
enum ae_param {
	AE_PARAM_PI_COEFF,			/* the errors are summed over so many frames */
	AE_PARAM_TARGET_POINT,			/* the mean to reach, in half bins */
	AE_PARAM_TAIL_WEIGHT,			/* so many bright bins count more */
	AE_PARAM_LONG_CLIP,			/* pixels the long exposure may clip, 1/256 */
	AE_PARAM_ER_AVG_COEFF,			/* smooths the exposure ratio; 0: off */
	AE_PARAM_EXPOSURE_HYSTERESIS,		/* log2, Q16 */
	AE_PARAM_FLICKER_HYSTERESIS,		/* log2, Q16 */
};

struct AE_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	s32 error_log2;				/*   16: target - measured, Q16 */
	s32 exposure_log2;			/*   20: the result, Q16 */
	s64 integrator;				/*   24: sum of the errors */
	s64 new_integrator;			/*   32: not 0: set it to this */
	u32 exposure_ratio;			/*   40: long / short, Q6 */
	u32 exposure_ratio_sum;			/*   44: its running average * n */
	u32 hist[ISP_FULL_HISTOGRAM_SIZE];	/*   48 */
	u32 hist_sum;				/* 1072 */
	u32 center_zones;			/* 1076: only set */
	u8 copy_hist;				/* 1080: the API waits for the histogram */
} __aligned(8);					/* 1088 */

void ae_initialize(struct AE_fsm *ae);
void ae_read_full_histogram_data(struct AE_fsm *ae);
u32 ae_calculate_exposure_ratio(struct AE_fsm *ae);
void ae_calculate_target(struct AE_fsm *ae);
void ae_calculate_exposure(struct AE_fsm *ae);
void ae_exposure_correction(struct AE_fsm *ae, s32 correction);
void set_integrator_ae(struct AE_fsm *ae, s64 integrator);

#endif /* __AE_BALANCED_FSM_H__ */
