/*
 * The ISP firmware of T10, T20 and T30: how an exposure is split into
 * integration time and gains, and when each of them reaches the sensor.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * Exposures, times and gains are added up as log2 with 16 fractional bits.
 */
#include <linux/string.h>

#include <apical-isp/apical_calibrations.h>
#include "apical_command_api.h"

#include "apical_fw.h"

/* system_timer.h does not find its own headers from here */
u32 system_timer_timestamp(void);
void system_timer_init(void);
u32 system_timer_frequency(void);

#define API_GAIN_SHIFT		(LOG2_GAIN_SHIFT - LIN_EQUATION_FRACTION_SIZE)
#define DEFAULT_FPS		(15 << 8)	/* Q8 */
#define MIN_FPS			(7 << 8)
#define FPS_AVERAGE		16		/* frames */
#define PARTITIONS		10

enum partition_type {
	PARTITION_TIME,				/* limit in ms; 0: as long as possible */
	PARTITION_GAIN,				/* limit as a factor; 0: all there is */
};

/*
 * More exposure goes first to the first entry up to its limit, then to the
 * second and so on.
 */
const u8 exposure_partition_int_priority[PARTITIONS][2] = {
	{ PARTITION_TIME, 0 },
	{ PARTITION_GAIN, 0 },
	{ PARTITION_TIME, 0 },
	{ PARTITION_GAIN, 0 },
	{ PARTITION_TIME, 0 },
	{ PARTITION_GAIN, 0 },
	{ PARTITION_TIME, 0 },
	{ PARTITION_GAIN, 0 },
	{ PARTITION_TIME, 0 },
	{ PARTITION_GAIN, 0 },
};

const u8 exposure_partitions_balanced[PARTITIONS][2] = {
	{ PARTITION_TIME, 10 },
	{ PARTITION_GAIN, 2 },
	{ PARTITION_TIME, 30 },
	{ PARTITION_GAIN, 4 },
	{ PARTITION_TIME, 60 },
	{ PARTITION_GAIN, 6 },
	{ PARTITION_TIME, 100 },
	{ PARTITION_GAIN, 8 },
	{ PARTITION_TIME, 0 },
	{ PARTITION_GAIN, 0 },
};

/* what each entry of the chosen table adds to those before it, log2 */
static u32 exp_lut[PARTITIONS];

static const u8 (*cmos_partitions(struct cmos_fsm *cmos))[2]
{
	return cmos->split_preset == AE_SPLIT_INTEGRATION_PRIORITY ?
	       exposure_partition_int_priority : exposure_partitions_balanced;
}

/* two exposures, stitched together by the ISP */
static int cmos_has_two_exposures(struct cmos_fsm *cmos)
{
	u8 wdr_mode = cmos->isp->general.wdr_mode;

	return wdr_mode == WDR_MODE_FS_HDR || wdr_mode == WDR_MODE_FS_LIN;
}

/* In these modes the data are square roots, so the gains are too. */
static u8 cmos_gain_shift(struct cmos_fsm *cmos)
{
	u8 wdr_mode = cmos->isp->general.wdr_mode;

	return wdr_mode == WDR_MODE_FS_HDR || wdr_mode == WDR_MODE_NATIVE ?
	       LOG2_GAIN_SHIFT + 1 : LOG2_GAIN_SHIFT;
}

static void cmos_store_frame_exposure_set(struct cmos_fsm *cmos, struct frame_exposure *frame)
{
	const sensor_context_t *ctx = &cmos->isp->sensor.ctrl.param.sensor_ctx;

	frame->integration_time = cmos->integration_time;
	frame->again_log2 = cmos->again_log2;
	frame->dgain_log2 = cmos->dgain_log2;
	frame->isp_dgain_log2 = cmos->isp_dgain_log2;
	frame->again_reg = ctx->again;
	frame->dgain_reg = ctx->dgain;
	frame->isp_dgain = cmos->isp_dgain_log2;
	frame->exposure_log2 = log2_fixed_to_fixed(cmos->integration_time, 0, LOG2_GAIN_SHIFT) +
			       cmos->again_log2 + cmos->dgain_log2 + cmos->isp_dgain_log2;
}

void _process_fps_cnt(struct cmos_fps_counter *fps, int measure)
{
	u32 now = system_timer_timestamp();

	if (measure && !fps->skip)
		fps->period += now - fps->last - fps->period / FPS_AVERAGE;
	fps->last = now;
	fps->skip = 0;
}

void _init_fps_cnt(struct cmos_fps_counter *fps)
{
	fps->last = 0;
	fps->period = system_timer_frequency() / 15 * FPS_AVERAGE;
	system_timer_init();
}

/* the measured frame rate, Q8 */
u16 cmos_get_fps(struct cmos_fsm *cmos)
{
	u32 freq = system_timer_frequency();

	if (!cmos->fps.period)
		return DEFAULT_FPS;
	return div64_u64((u64)freq << 12, cmos->fps.period);
}

void cmos_alloc_integration_time(struct cmos_fsm *cmos, s32 time_log2)
{
	const sensor_param_t *param = &cmos->isp->sensor.ctrl.param;
	u32 min_lines = param->integration_time_min;
	u32 max_lines = min(param->integration_time_limit, (u32)stab.global_max_integration_time);
	u32 lines;

	if (stab.global_manual_integration_time)
		lines = stab.global_integration_time;
	else
		lines = math_exp2(time_log2, LOG2_GAIN_SHIFT, 0);

	if (lines < min_lines)
		lines = min_lines;
	else if (lines > max_lines)
		lines = max_lines;

	if (stab.global_manual_integration_time)
		stab.global_integration_time = lines;
	cmos->prev_integration_time = cmos->integration_time;
	cmos->integration_time = lines;
}

/* The next three return the gain they could set, as near as possible to the wanted one. */
s32 cmos_alloc_sensor_analog_gain(struct cmos_fsm *cmos, s32 gain_log2)
{
	sensor_control_t *ctrl = &cmos->isp->sensor.ctrl;
	s32 limit = stab.global_max_sensor_analog_gain << API_GAIN_SHIFT;

	if (gain_log2 < 0)
		return 0;
	return ctrl->alloc_analog_gain(min(gain_log2, limit), &ctrl->param.sensor_ctx);
}

s32 cmos_alloc_sensor_digital_gain(struct cmos_fsm *cmos, s32 gain_log2)
{
	sensor_control_t *ctrl = &cmos->isp->sensor.ctrl;
	s32 limit = stab.global_max_sensor_digital_gain << API_GAIN_SHIFT;

	if (gain_log2 < 0)
		return 0;
	gain_log2 = ctrl->alloc_digital_gain(min(gain_log2, limit), &ctrl->param.sensor_ctx);
	return max(gain_log2, 0);
}

s32 cmos_alloc_isp_digital_gain(struct cmos_fsm *cmos, s32 gain_log2)
{
	s32 limit = stab.global_max_isp_digital_gain << API_GAIN_SHIFT;

	if (gain_log2 < 0)
		return 0;
	return min(gain_log2, min(limit, cmos->max_isp_dgain_log2));
}

/* The gains that the API holds; -1 for one that it does not. */
s32 cmos_get_manual_again_log2(struct cmos_fsm *cmos)
{
	if (!stab.global_manual_sensor_analog_gain)
		return -1;
	return cmos_alloc_sensor_analog_gain(cmos,
					     stab.global_sensor_analog_gain << API_GAIN_SHIFT);
}

s32 cmos_get_manual_dgain_log2(struct cmos_fsm *cmos)
{
	if (!stab.global_manual_sensor_digital_gain)
		return -1;
	return cmos_alloc_sensor_digital_gain(cmos,
					      stab.global_sensor_digital_gain << API_GAIN_SHIFT);
}

s32 cmos_get_manual_isp_dgain_log2(struct cmos_fsm *cmos)
{
	if (!stab.global_manual_isp_digital_gain)
		return -1;
	return cmos_alloc_isp_digital_gain(cmos, stab.global_isp_digital_gain << API_GAIN_SHIFT);
}

u32 cmos_convert_integration_time_ms2lines(struct cmos_fsm *cmos, u32 ms)
{
	sensor_control_t *ctrl = &cmos->isp->sensor.ctrl;
	u32 lines_per_second = ctrl->get_normal_fps(&ctrl->param) *
			       (u32)ctrl->param.total.height >> 8;

	return lines_per_second * ms / 1000;
}

void cmos_update_exposure_partitioning_lut(struct cmos_fsm *cmos)
{
	const sensor_param_t *param = &cmos->isp->sensor.ctrl.param;
	const u8 (*partition)[2] = cmos_partitions(cmos);
	u32 max_gain = param->again_log2_max + param->dgain_log2_max + cmos->max_isp_dgain_log2;
	u32 given[2] = { 0, 0 };		/* by partition_type */
	u32 type, limit, total, lines;
	s32 step;
	int i;

	for (i = 0; i < PARTITIONS; i++) {
		type = partition[i][0];
		limit = partition[i][1];
		if (type == PARTITION_TIME) {
			lines = param->integration_time_limit;
			if (limit)
				lines = max(cmos_convert_integration_time_ms2lines(cmos, limit),
					    param->integration_time_min);
			total = log2_fixed_to_fixed(lines, 0, LOG2_GAIN_SHIFT);
		} else {
			total = limit ? log2_fixed_to_fixed(limit, 0, LOG2_GAIN_SHIFT) : max_gain;
		}
		step = total - given[type];
		step = max(step, 0);
		exp_lut[i] = step;
		given[type] += step;
	}
}

void cmos_init(struct cmos_fsm *cmos)
{
	cmos_update_exposure_partitioning_lut(cmos);
	cmos->repeat_irq_mask = APICAL_IRQ_MASK(APICAL_IRQ_FRAME_START) |
				APICAL_IRQ_MASK(APICAL_IRQ_FRAME_END);
	cmos_request_interrupt(cmos, cmos->repeat_irq_mask);
	_init_fps_cnt(&cmos->fps);
}

int cmos_get_lines_per_second(struct cmos_fsm *cmos)
{
	int fps = max_t(int, cmos_get_fps(cmos), MIN_FPS);

	return fps * cmos->isp->sensor.ctrl.param.total.height >> 8;
}

/* frame 0 is the newest one that was started, -1 the one before it */
struct frame_exposure *cmos_get_frame_exposure_set(struct cmos_fsm *cmos, int frame)
{
	int pos = cmos->history_pos + frame;

	if (pos < 0)
		pos += CMOS_HISTORY_LEN;
	else if (pos >= CMOS_HISTORY_LEN)
		pos -= CMOS_HISTORY_LEN;
	return &cmos->history[pos];
}

/* The new exposure is complete: keep it for the next frame and tell the API. */
void cmos_update_exposure_history(struct cmos_fsm *cmos)
{
	const sensor_param_t *param = &cmos->isp->sensor.ctrl.param;
	u32 gain;
	int i;

	if (cmos->history_pos < 0) {
		cmos->history_pos = 0;
		for (i = 0; i <= param->integration_time_apply_delay; i++)
			cmos_store_frame_exposure_set(cmos, cmos_get_frame_exposure_set(cmos, i));
	}

	if (!cmos->isp->fw->irq_nesting)
		system_hw_interrupts_disable();
	cmos_store_frame_exposure_set(cmos, &cmos->current_exposure);
	if (!cmos->isp->fw->irq_nesting)
		system_hw_interrupts_enable();

	if (!stab.global_manual_integration_time)
		stab.global_integration_time = cmos->integration_time;

	gain = math_exp2(cmos->again_log2, LOG2_GAIN_SHIFT, 0);
	apical_ext_exposure_status_analog_gain_status_write(gain);
	if (!stab.global_manual_sensor_analog_gain)
		stab.global_sensor_analog_gain = cmos->again_log2 >> API_GAIN_SHIFT;

	gain = math_exp2(cmos->dgain_log2 + cmos->isp_dgain_log2, LOG2_GAIN_SHIFT, 16);
	apical_ext_exposure_status_coarse_digital_gain_status_write(gain >> 16);
	apical_ext_exposure_status_fine_digital_gain_status_write((gain & 0xffff) >> 6);
	if (!stab.global_manual_sensor_digital_gain)
		stab.global_sensor_digital_gain = cmos->dgain_log2 >> API_GAIN_SHIFT;
	if (!stab.global_manual_isp_digital_gain)
		stab.global_isp_digital_gain = cmos->isp_dgain_log2 >> API_GAIN_SHIFT;
}

static s32 frame_sensor_gain(const struct frame_exposure *frame)
{
	return frame->again_log2 + frame->dgain_log2;
}

/*
 * A frame starts.  Its exposure takes effect some frames later, when the sensor
 * has it.  With two exposures the long and the short one come in turns, and the
 * gains may change between them: the real ratio has to allow for that.
 */
void cmos_move_exposure_history(struct cmos_fsm *cmos)
{
	u8 delay = cmos->isp->sensor.ctrl.param.integration_time_apply_delay;
	struct frame_exposure *frame, *prev;
	u32 change;

	if ((u32)++cmos->history_pos >= CMOS_HISTORY_LEN)
		cmos->history_pos = 0;

	frame = cmos_get_frame_exposure_set(cmos, delay);
	memcpy(frame, &cmos->current_exposure, sizeof(*frame));

	if (!cmos_has_two_exposures(cmos) || cmos->exposure_ratio_real == EXPOSURE_RATIO_ONE) {
		frame->integration_time_long = frame->integration_time;
		frame->exposure_ratio = EXPOSURE_RATIO_ONE;
		return;
	}

	prev = cmos_get_frame_exposure_set(cmos, delay - 1);
	frame->exposure_ratio = EXPOSURE_RATIO_ONE;
	if (!apical_isp_top_field_status_read()) {
		/* the long one */
		frame->integration_time_long = cmos->exposure_ratio_real *
				frame->integration_time / EXPOSURE_RATIO_ONE;
		change = math_exp2(frame_sensor_gain(frame) - frame_sensor_gain(prev),
				   LOG2_GAIN_SHIFT, 6);
		if (frame->integration_time)
			frame->exposure_ratio = change * frame->integration_time_long /
						frame->integration_time;
		frame->isp_dgain = prev->isp_dgain;
	} else {
		frame->integration_time_long = frame->integration_time;
		change = math_exp2(frame_sensor_gain(prev) - frame_sensor_gain(frame),
				   LOG2_GAIN_SHIFT, 6);
		if (frame->integration_time_long)
			frame->exposure_ratio = change * prev->integration_time_long /
						frame->integration_time_long;
	}
	frame->exposure_ratio = max(frame->exposure_ratio, (u32)EXPOSURE_RATIO_ONE);
}

/* The gains of the ISP itself, at the frame's end. */
static void cmos_write_isp_gains(struct cmos_fsm *cmos)
{
	u16 wb[4], black[4];
	int i;

	apical_isp_digital_gain_gain_write(math_exp2(cmos->applied.isp_dgain_log2,
						     cmos_gain_shift(cmos), 8));

	for (i = 0; i < 4; i++)
		wb[i] = min(math_exp2(cmos->isp->awb.wb_log2[i], cmos_gain_shift(cmos), 8),
			    (u32)0xfff);
	if (cmos->isp->general.wdr_mode >= WDR_MODE_FS_HDR &&
	    cmos->isp->general.wdr_mode <= WDR_MODE_FS_LIN) {
		/* make up for the range that the black level takes */
		black[0] = apical_isp_offset_black_00_read();
		black[1] = apical_isp_offset_black_01_read();
		black[2] = apical_isp_offset_black_10_read();
		black[3] = apical_isp_offset_black_11_read();
		for (i = 0; i < 4; i++)
			wb[i] = (0xfffu << 8) / (0xfff - black[i]) * wb[i] >> 8;
	}
	apical_isp_white_balance_gain_00_write(wb[0]);
	apical_isp_white_balance_gain_01_write(wb[1]);
	apical_isp_white_balance_gain_10_write(wb[2]);
	apical_isp_white_balance_gain_11_write(wb[3]);

	if (cmos_has_two_exposures(cmos)) {
		apical_isp_frame_stitch_exposure_ratio_write(cmos->applied.exposure_ratio);
		apical_ext_exposure_status_exposure_ratio_status_write(cmos->applied.exposure_ratio);
	}
}

static void cmos_write_sensor(struct cmos_fsm *cmos)
{
	struct sensor_fsm *sensor = &cmos->isp->sensor;
	sensor_control_t *ctrl = &sensor->ctrl;
	sensor_context_t *ctx = &ctrl->param.sensor_ctx;

	ctrl->start_changes(&ctrl->sbus, ctx);
	ctrl->set_integration_time(&ctrl->sbus, cmos->applied.integration_time, &ctrl->param);
	ctrl->set_analog_gain(&ctrl->sbus, cmos->applied.again_reg, ctx);
	sensor->again_log2 = cmos->again_log2 >> 12;
	sensor->again_reg = cmos->applied.again_reg;
	sensor_update_black(sensor);
	ctrl->set_digital_gain(&ctrl->sbus, cmos->applied.dgain_reg, ctx);
	ctrl->end_changes(&ctrl->sbus, ctx);
}

static void cmos_frame_start(struct cmos_fsm *cmos)
{
	const sensor_param_t *param = &cmos->isp->sensor.ctrl.param;
	struct cmos_applied_exposure applied;
	struct frame_exposure *frame;
	u16 freq;

	cmos_move_exposure_history(cmos);

	/* each value has its own delay */
	frame = cmos_get_frame_exposure_set(cmos, param->integration_time_apply_delay);
	if (cmos_has_two_exposures(cmos)) {
		applied.integration_time = frame->integration_time_long;
		applied.exposure_ratio = cmos_get_frame_exposure_set(cmos, 1)->exposure_ratio;
		if (apical_isp_top_field_status_read())
			apical_ext_exposure_status_short_integration_time_status_write(
						applied.integration_time);
		else
			apical_ext_exposure_status_long_integration_time_status_write(
						applied.integration_time);
	} else {
		applied.integration_time = frame->integration_time;
		applied.exposure_ratio = EXPOSURE_RATIO_ONE;
		apical_ext_exposure_status_short_integration_time_status_write(
						applied.integration_time);
	}
	applied.integration_time_long = applied.integration_time;
	applied.again_reg = cmos_get_frame_exposure_set(cmos,
					param->analog_gain_apply_delay)->again_reg;
	applied.dgain_reg = cmos_get_frame_exposure_set(cmos,
					param->digital_gain_apply_delay)->dgain_reg;
	applied.isp_dgain_log2 = cmos_get_frame_exposure_set(cmos, 1)->isp_dgain;
	cmos->applied = applied;

	if (stab.global_freeze_firmware != 1 || cmos->isp->general.wdr_mode == WDR_MODE_FS_HDR)
		cmos_write_sensor(cmos);

	freq = stab.global_antiflicker_enable ? stab.global_anti_flicker_frequency << 8 : 0;
	if (cmos->flicker_freq != freq) {
		cmos->flicker_freq = freq;
		apical_isp_raise_event(cmos->isp, EVENT_ANTIFLICKER_UPDATE);
	}
}

static void cmos_frame_end(struct cmos_fsm *cmos)
{
	const sensor_param_t *param = &cmos->isp->sensor.ctrl.param;
	u32 lines;

	cmos_write_isp_gains(cmos);
	/* a longer exposure than the frame makes the frame longer: not the usual rate */
	lines = cmos_get_frame_exposure_set(cmos, 0)->integration_time;
	_process_fps_cnt(&cmos->fps, lines <= param->integration_time_max);
}

void cmos_fsm_process_interrupt(struct cmos_fsm *cmos, u8 irq)
{
	if (irq == APICAL_IRQ_FRAME_START)
		cmos_frame_start(cmos);
	else if (irq == APICAL_IRQ_FRAME_END)
		cmos_frame_end(cmos);
}

/* Lines in half a period of the mains; 0: do not care about flicker. */
static u32 cmos_flicker_period(struct cmos_fsm *cmos)
{
	return cmos_get_fps(cmos) * (u32)cmos->isp->sensor.ctrl.param.total.height /
	       (cmos->flicker_freq * 2u);
}

/* What the partitions give to the integration time of an exposure. */
static s32 cmos_partition_time(struct cmos_fsm *cmos, s32 exposure)
{
	const u8 (*partition)[2] = cmos_partitions(cmos);
	s32 time = 0, sum = 0, step;
	int i;

	for (i = 0; i < PARTITIONS && sum < exposure; i++) {
		step = exp_lut[i];
		if (partition[i][0] == PARTITION_TIME) {
			step = min(step, exposure - sum);
			time += step;
		}
		sum += step;
	}
	return time;
}

/*
 * The time that the antiflicker rounds down later should not jump between two
 * multiples of the period: keep the old multiple while it is within the
 * hysteresis.
 */
static s32 cmos_antiflicker_time(struct cmos_fsm *cmos, s32 time, s32 exposure, u32 period)
{
	u32 hysteresis, old, new, high, low;

	/* at least one period, if the exposure is enough */
	time = max_t(s32, time, min_t(s32, log2_fixed_to_fixed(period, 0, LOG2_GAIN_SHIFT),
				      exposure));
	hysteresis = _GET_UINT_PTR(_GET_HDR_TABLE_INDEX(_CALIBRATION_AE_BALANCED_START,
			cmos->isp->general.wdr_mode))[AE_PARAM_FLICKER_HYSTERESIS];

	old = cmos->integration_time / period;
	new = math_exp2(time, LOG2_GAIN_SHIFT, 0) / period;
	if (new < old) {
		high = math_exp2(time + hysteresis, LOG2_GAIN_SHIFT, 0) / period;
		if ((u32)(exposure - time) > hysteresis && high <= old)
			time += hysteresis;
	} else if (new > old) {
		low = math_exp2(time - hysteresis, LOG2_GAIN_SHIFT, 0) / period;
		if (low >= old)
			time -= hysteresis;
	}
	return time;
}

void cmos_inttime_update(struct cmos_fsm *cmos)
{
	s32 exposure = cmos->exposure_log2;
	s32 time = 0, gain;
	u32 period;

	if (stab.global_manual_integration_time) {
		/* cmos_alloc_integration_time() takes the API's */
	} else if (cmos->manual_gain == 1) {
		time = exposure - log2_fixed_to_fixed(cmos->manual_gain_value, 8, LOG2_GAIN_SHIFT);
	} else {
		/* the gains that are given leave the rest to share */
		gain = cmos_get_manual_again_log2(cmos);
		if (gain >= 0)
			exposure -= gain;
		gain = cmos_get_manual_dgain_log2(cmos);
		if (gain >= 0)
			exposure -= gain;
		gain = cmos_get_manual_isp_dgain_log2(cmos);
		if (gain >= 0)
			exposure -= gain;
		exposure = max(exposure, 0);

		time = cmos_partition_time(cmos, exposure);
		if (cmos->flicker_freq && !cmos->manual_gain && stab.global_antiflicker_enable) {
			period = cmos_flicker_period(cmos);
			if (period)
				time = cmos_antiflicker_time(cmos, time, exposure, period);
		}
	}
	cmos_alloc_integration_time(cmos, time);
}

/* Leave some gain to the digital ones, and stay with the old one if it is near. */
void cmos_analog_gain_update(struct cmos_fsm *cmos)
{
	s32 want = cmos_get_manual_again_log2(cmos);
	s32 gain, old;

	if (want < 0)
		want = max(cmos->gain_target_log2 - ANALOG_GAIN_ACCURACY, 0);
	gain = cmos_alloc_sensor_analog_gain(cmos, want);

	old = cmos->again_log2;
	if (!stab.global_manual_sensor_analog_gain && gain != old &&
	    want > old - ANALOG_GAIN_ACCURACY && want < old + ANALOG_GAIN_ACCURACY)
		gain = cmos_alloc_sensor_analog_gain(cmos, old);
	cmos->again_log2 = gain;
}

/* What is left of the gain goes to the sensor's digital one, then to the ISP's. */
void cmos_digital_gain_update(struct cmos_fsm *cmos)
{
	s32 gain;

	gain = cmos_get_manual_dgain_log2(cmos);
	if (gain < 0)
		gain = cmos_alloc_sensor_digital_gain(cmos,
				cmos->gain_target_log2 - cmos->again_log2);
	cmos->dgain_log2 = gain;

	gain = cmos_get_manual_isp_dgain_log2(cmos);
	if (gain < 0)
		gain = cmos_alloc_isp_digital_gain(cmos,
				cmos->gain_target_log2 - cmos->again_log2 - cmos->dgain_log2);
	cmos->isp_dgain_log2 = gain;
}

/* Whole periods of the mains, at least one. */
u32 get_quantised_integration_time(struct cmos_fsm *cmos, u32 lines)
{
	u32 period;

	if (!cmos->flicker_freq || cmos->manual_gain)
		return lines;
	period = cmos_flicker_period(cmos);
	if (!period)
		return lines;
	return max(lines / period, 1u) * period;
}

u32 get_quantised_long_integration_time(struct cmos_fsm *cmos, u32 lines, u32 max_lines)
{
	u32 min_lines = cmos->isp->sensor.ctrl.param.integration_time_min;

	if (lines < min_lines)
		lines = min_lines;
	else if (lines > max_lines)
		lines = max_lines;
	return get_quantised_integration_time(cmos, lines);
}

void cmos_antiflicker_update(struct cmos_fsm *cmos)
{
	u32 lines = get_quantised_integration_time(cmos, cmos->integration_time);

	if (lines < cmos->integration_time)
		cmos->integration_time = lines;
}

void cmos_long_exposure_update(struct cmos_fsm *cmos)
{
	sensor_control_t *ctrl = &cmos->isp->sensor.ctrl;
	u32 max_lines = ctrl->param.integration_time_long_max;
	u32 lines;

	if (!cmos_has_two_exposures(cmos)) {
		cmos->exposure_ratio_real = EXPOSURE_RATIO_ONE;
		ctrl->alloc_integration_time(&cmos->integration_time, &ctrl->param.sensor_ctx);
		return;
	}

	lines = max(cmos->exposure_ratio, (u32)EXPOSURE_RATIO_ONE) * cmos->integration_time /
		EXPOSURE_RATIO_ONE;
	lines = min(lines, (u32)U16_MAX);
	lines = get_quantised_long_integration_time(cmos, lines, max_lines);
	cmos->integration_time_long = min(lines, max_lines);
	ctrl->alloc_integration_time(&cmos->integration_time, &ctrl->param.sensor_ctx);
	cmos->exposure_ratio_real = cmos->integration_time_long * EXPOSURE_RATIO_ONE /
				    cmos->integration_time;
}

/* The time is settled: the gains have to give the rest. */
void cmos_calc_target_gain(struct cmos_fsm *cmos)
{
	s32 gain;

	if (cmos->manual_gain == 1)
		gain = log2_fixed_to_fixed(cmos->manual_gain_value, 8, LOG2_GAIN_SHIFT);
	else
		gain = cmos->exposure_log2 -
		       log2_fixed_to_fixed(cmos->integration_time, 0, LOG2_GAIN_SHIFT);
	gain = max(gain, 0);
	cmos->gain_change_log2 = abs(gain - cmos->gain_target_log2);
	cmos->gain_target_log2 = gain;
}

void cmos_update_wdr_mode(struct cmos_fsm *cmos)
{
}

/* From AE: small changes are ignored, larger ones stop half the hysteresis short. */
void cmos_set_exposure_target(struct cmos_fsm *cmos, s32 exposure_log2, u32 exposure_ratio)
{
	u32 hysteresis;

	/* the search for defect pixels has its own exposure */
	if (cmos->isp->defect_pixel.calibration)
		return;

	hysteresis = _GET_UINT_PTR(_GET_HDR_TABLE_INDEX(_CALIBRATION_AE_BALANCED_START,
			cmos->isp->general.wdr_mode))[AE_PARAM_EXPOSURE_HYSTERESIS];
	if ((u32)abs(cmos->exposure_log2 - exposure_log2) >= hysteresis) {
		if (exposure_log2 < cmos->exposure_log2)
			exposure_log2 += hysteresis >> 1;
		else
			exposure_log2 -= hysteresis >> 1;
		cmos->exposure_log2 = exposure_log2;
	}
	cmos->exposure_ratio = min(exposure_ratio, (u32)(MAX_EXPOSURE_RATIO));
}
