/*
 * The ISP firmware of T10, T20 and T30: the machine that sets the exposure.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __CMOS_FSM_H__
#define __CMOS_FSM_H__

#include <linux/types.h>

struct apical_isp;

enum cmos_state {
	CMOS_STATE_STOPPED		= 0,
	CMOS_STATE_READY		= 1,
	CMOS_STATE_INIT			= 2,
	/* 3 to 5: the gains, 6 to 8: the integration time */
	CMOS_STATE_UPDATE_GAINS		= 3,	/* never entered */
	CMOS_STATE_ANALOG_GAIN		= 4,
	CMOS_STATE_DIGITAL_GAIN		= 5,
	CMOS_STATE_UPDATE_TIME		= 6,	/* never entered */
	CMOS_STATE_INTEGRATION_TIME	= 7,
	CMOS_STATE_ANTIFLICKER		= 8,
};

#define CMOS_HISTORY_LEN	8		/* frames */
#define EXPOSURE_RATIO_ONE	64		/* long / short, Q6 */

/* How one frame is exposed.  log2 values are Q16. */
struct frame_exposure {
	s32 exposure_log2;			/* of time * gains */
	s32 again_log2;				/* sensor, analog */
	s32 dgain_log2;				/* sensor, digital */
	s32 isp_dgain_log2;
	u32 integration_time;			/* the short one, lines */
	u32 again_reg;				/* the gains as the sensor wants them */
	u32 dgain_reg;
	s32 isp_dgain;				/* log2 too */
	u32 exposure_ratio;			/* Q6 */
	u32 integration_time_long;
};						/* 40 */

/* What the frame that starts now uses. */
struct cmos_applied_exposure {
	u32 integration_time;
	u32 again_reg;
	u32 dgain_reg;
	s32 isp_dgain_log2;
	u32 exposure_ratio;			/* Q6 */
	u32 integration_time_long;
};						/* 24 */

struct cmos_fps_counter {
	u32 last;				/* time stamp */
	u32 period;				/* average * 16, timer ticks */
	u8 skip;				/* leave out the next frame */
};						/* 12 */

struct cmos_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	u8 manual_gain;				/*  16: the time follows manual_gain_value */
	u32 manual_gain_value;			/*  20: all gains together, Q8 */
	u32 manual_exposure_value;		/*  24: only set */
	s32 exposure_log2;			/*  28: the target */
	struct frame_exposure current_exposure;	/*  32 */
	u32 split_preset;	/* 72: AE_SPLIT_BALANCED or _INTEGRATION_PRIORITY */
	struct cmos_applied_exposure applied;	/*  76 */
	struct frame_exposure history[CMOS_HISTORY_LEN]; /* 100: a ring */
	s32 history_pos;			/* 420: the newest; -1: none yet */
	struct cmos_fps_counter fps;		/* 424 */
	u16 flicker_freq;			/* 436: Hz, Q8; 0: do not care */
	u32 reserved;
	u32 exposure_ratio;			/* 444: the target, Q6 */
	u32 prev_integration_time;		/* 448 */
	u16 integration_time;			/* 452: lines */
	u16 integration_time_medium;		/* 454: only cleared */
	u16 integration_time_long;		/* 456 */
	u16 exposure_ratio_real;		/* 458: long / short, Q6 */
	s32 again_log2;				/* 460: sensor, analog */
	s32 dgain_log2;				/* 464: sensor, digital */
	s32 isp_dgain_log2;			/* 468 */
	s32 gain_target_log2;			/* 472: all gains */
	s32 gain_change_log2;			/* 476: the last change, absolute */
	u32 reserved2;
	s32 max_isp_dgain_log2;			/* 484 */
};						/* 488 */

extern const u8 exposure_partitions_balanced[10][2];
extern const u8 exposure_partition_int_priority[10][2];

void _process_fps_cnt(struct cmos_fps_counter *fps, int measure);
void _init_fps_cnt(struct cmos_fps_counter *fps);
u16 cmos_get_fps(struct cmos_fsm *cmos);
int cmos_get_lines_per_second(struct cmos_fsm *cmos);
void cmos_alloc_integration_time(struct cmos_fsm *cmos, s32 time_log2);
s32 cmos_alloc_sensor_analog_gain(struct cmos_fsm *cmos, s32 gain_log2);
s32 cmos_alloc_sensor_digital_gain(struct cmos_fsm *cmos, s32 gain_log2);
s32 cmos_alloc_isp_digital_gain(struct cmos_fsm *cmos, s32 gain_log2);
s32 cmos_get_manual_again_log2(struct cmos_fsm *cmos);
s32 cmos_get_manual_dgain_log2(struct cmos_fsm *cmos);
s32 cmos_get_manual_isp_dgain_log2(struct cmos_fsm *cmos);
u32 cmos_convert_integration_time_ms2lines(struct cmos_fsm *cmos, u32 ms);
void cmos_update_exposure_partitioning_lut(struct cmos_fsm *cmos);
void cmos_init(struct cmos_fsm *cmos);
struct frame_exposure *cmos_get_frame_exposure_set(struct cmos_fsm *cmos, int frame);
void cmos_update_exposure_history(struct cmos_fsm *cmos);
void cmos_move_exposure_history(struct cmos_fsm *cmos);
void cmos_inttime_update(struct cmos_fsm *cmos);
void cmos_analog_gain_update(struct cmos_fsm *cmos);
void cmos_digital_gain_update(struct cmos_fsm *cmos);
u32 get_quantised_integration_time(struct cmos_fsm *cmos, u32 lines);
u32 get_quantised_long_integration_time(struct cmos_fsm *cmos, u32 lines, u32 max_lines);
void cmos_antiflicker_update(struct cmos_fsm *cmos);
void cmos_long_exposure_update(struct cmos_fsm *cmos);
void cmos_calc_target_gain(struct cmos_fsm *cmos);
void cmos_update_wdr_mode(struct cmos_fsm *cmos);

#endif /* __CMOS_FSM_H__ */
