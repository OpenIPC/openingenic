/*
 * T23 auto exposure: AE0. The chip has no WDR; what is left of AE1, which
 * was for the short exposure, is not used.
 *
 * The hardware splits the frame into up to 15 x 15 zones and counts in each
 * the dark, medium and bright pixels and their luma, and makes a histogram.
 * When it has a frame's histogram, tisp_ae0_process() works out the mean
 * luma, the exposure value (integration time * gain) that would bring the
 * mean to its target, and which part of it are lines, analog and digital
 * gain.
 *
 * Unless told otherwise, gains and exposure values are fixed point numbers
 * with _AePointPos[0] = 10 fraction bits. The arithmetic is modulo 2^32.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/slab.h>
#include "tiziano-3a.h"
#include "tiziano-ae.h"

/* registers; those of AE1 are AE_REGS further */
#define AE_UPDATE		0xa000	/* 1: take the new values */
#define AE_ZONE_CONFIG		0xa004
#define AE_ZONE_H_SIZE		0xa008	/* 4 registers */
#define AE_ZONE_V_SIZE		0xa018	/* 4 registers */
#define AE_THRESHOLDS		0xa028
#define AE_DMA_INDEX		0xa050	/* the buffers written last: bits 0-1 histogram, 4-5 zones */
#define AE_REGS			0x800
/* the ISP's digital gain, 2 registers with the four colours */
#define GB_DGAIN_LONG		0x1000	/* long exposure */
#define GB_DGAIN_SHORT		0x100c
#define GIB_DGAIN		0x1030	/* without WDR */
#define DGAIN_UPDATE		0x1070

#define AE0_STATIC_IRQ		26
#define AE0_HIST_IRQ		27

/* interrupt results: both are "handled" to the caller */
#define AE_STATIC_DONE		1
#define AE_HIST_DONE		2

#define AE_STATIC_DMA_SIZE	0x1000
#define AE_HIST_DMA_SIZE	0x800
#define AE_ZONE_LAYOUT		0xf001f001	/* as in AE_ZONE_CONFIG: 15 x 15 zones */

#define TISP_EVENT_AE0		1	/* a histogram is there */

#define AE_NODES		10	/* points of a curve */
#define AE_HISTORY		15	/* frames */
#define AE_FLICKER_NODES	120
#define AE_MAX_DELAY		8	/* frames between setting a gain and its effect */
#define GAIN_ONE		0x400
#define ISP_DGAIN_MAX		(16 * GAIN_ONE)

/* _ae_parameter: the zones, and the hardware's thresholds */
enum {
	AEP_HSTART, AEP_ROWS, AEP_VSTART, AEP_COLS,
	AEP_H_SIZE,
	AEP_V_SIZE = AEP_H_SIZE + AE_MAX_NODES,
	AEP_LOW_TH = AEP_V_SIZE + AE_MAX_NODES,	/* below it a pixel is dark */
	AEP_HIGH_TH,				/* above it a pixel is bright */
	AEP_CTRL2, AEP_CTRL3,
	AEP_BLACK_WEIGHT, AEP_WHITE_WEIGHT,	/* of clipped pixels in the scene luma */
	AEP_RESERVED,
	AEP_SCENE_LUMA,				/* a result */
	AEP_NUM
};

/* _exp_parameter */
enum {
	EXP_MIN_IT,		/* lines at least, before the analog gain goes over 1 */
	EXP_LIMIT_FRAMES,	/* frames at the limit until AE counts as stable */
	EXP_MEAN_FRAMES,	/* frames in the mean luma */
	EXP_TUNE = 7,		/* adaptive steps: without and with anti-flicker */
	EXP_TUNE_DEFLICKER,
	EXP_ROI_TREND,		/* weigh the zones by their contrast */
	EXP_DELAY,		/* frames until a setting takes effect */
	EXP_NUM
};

/* ae_ev_step: how far the exposure value goes in a frame */
enum { STEP_UP, STEP_DOWN, STEP_MIN, STEP_UP_TH, STEP_DOWN_TH, STEP_NUM };

/* ae_stable_tol: when to leave (limits of target / mean) and to enter (luma) the stable state */
enum { TOL_RATIO_HIGH, TOL_RATIO_LOW, TOL_LUMA_BELOW, TOL_LUMA_ABOVE, TOL_NUM };

/* _scene_para */
enum {
	SCENE_MODE,		/* 0: plain mean, 1: raised by the highlights, other: by the scene */
	SCENE_HIGH_BIN, SCENE_HIGH_CNT,
	SCENE_LOW_BIN, SCENE_LOW_CNT,
	SCENE_WEIGHTS,		/* of dark and bright pixels, for the scenes 2, 1 and 0 */
	SCENE_NUM = SCENE_WEIGHTS + 6
};

/* _ae_result and _ae_reg: the settings of the two exposures */
enum { REG_IT, REG_AGAIN, REG_DGAIN, REG_IT_SHORT, REG_AGAIN_SHORT, REG_DGAIN_SHORT, REG_NUM };

/* _ae_stat: the control loop's state */
enum { STAT_TARGET, STAT_STABLE, STAT_MEAN, STAT_SCENE, STAT_LIMIT_CNT, STAT_NUM };

/* ae_comp_param: the user's correction of the curves, 128 is 1.0 */
enum { COMP_ENABLE, COMP_EV, COMP_LUMA, COMP_EV_AE1 };

/* _deflicker_para */
enum { FLICKER_ENABLE, FLICKER_BELOW, FLICKER_BELOW_LUMA };

/* IspAeFlag */
enum {
	FLAG_AE0_FIRST,		/* the first frame with these settings: no smoothing, write all */
	FLAG_AE1_FIRST,
	FLAG_REFRESHED,		/* keep the state when the parameters are loaded again */
	FLAG_AE1_STATIC,	/* AE1 zones have come */
	FLAG_RESTART,		/* leave the stable state */
	FLAG_RETARGET,		/* not to be stable for a frame */
	FLAG_FORCE,		/* do the split again although the exposure value is the same */
	FLAG_SPLIT_DONE,	/* 0: also do it again */
	FLAG_WDR,
	FLAG_AE0_CACHE,		/* fill all of the history with the new settings */
	FLAG_AE1_CACHE,
	FLAG_NUM
};

/* IspAeExp and ae_exp_th */
enum ae_limit {
	MAX_IT, MAX_AGAIN, MAX_DGAIN, MAX_ISP_DGAIN,
	MIN_IT, MIN_AGAIN, MIN_DGAIN, MIN_ISP_DGAIN,
	LIMITS_SHORT,		/* the same for the short exposure */
	LIMIT_NUM = 2 * LIMITS_SHORT
};

/*
 * What the tuning tool shows of AE, and can set. It comes and goes with the
 * parameters. The words without a name are never touched here.
 */
struct tisp_ae_info {
	u32 reserved0[0x1d30 / 4];
	u64 ev;				/* what the other modules were told */
	u64 tgain;
	u64 again;
	u32 reserved1[10];
	u32 limit[LIMITS_SHORT];	/* the hardware's, by enum ae_info_limit */
	u32 reserved2[276];
	u32 set[4];			/* the settings: time, analog, sensor's and ISP's digital gain */
	u32 reserved3[1249];
	u8 reserved4;
	u8 integration_time_manual;
	u8 again_manual;
	u8 dgain_manual;
	u8 isp_dgain_manual;
	u8 reserved5[4];
	u8 manual;
	u8 reserved6[2];
};

/* also the use of ae_extra_at_list_wdr: 1 if the user has set this limit in ae_exp_th */
enum ae_info_limit {
	INFO_MIN_IT, INFO_MIN_AGAIN, INFO_MIN_DGAIN, INFO_MIN_ISP_DGAIN,
	INFO_MAX_IT, INFO_MAX_AGAIN, INFO_MAX_DGAIN, INFO_MAX_ISP_DGAIN,
};

enum { INFO_IT, INFO_AGAIN, INFO_DGAIN, INFO_ISP_DGAIN };

/* the ioctl that waits for the statistics */
extern struct completion ae_algo_comp;

/* ---- tuning parameters ---- */

u32 _ae_parameter[AEP_NUM] = {
	1, 15, 1, 15, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 36, 36, 36, 36, 36, 36,
	36, 36, 36, 36, 36, 36, 36, 36, 36, 30, 230, 1, 1, 1024, 4095, 1024, 0,
};
u32 ae_exp_th[20] = {
	1683, 17500, 1024, 4095, 1, 1024, 1024, 1024, 500, 1024, 1024, 1024, 1, 1024, 1024, 1024, 0, 0, 0,
	0,
};	/* limits, by enum ae_limit */
u32 _AePointPos[2] = { 10, 1024 };	/* fraction bits, 1.0 */
u32 _exp_parameter[EXP_NUM] = { 250, 10, 983, 31, 4095, 4, 6, 0, 20, 0, 0 };
u32 ae_ev_step[STEP_NUM] = { 9831, 3277, 262, 65536, 32768 };
u32 ae_stable_tol[TOL_NUM] = { 87163, 49152, 1, 1 };
u32 ae0_ev_list[AE_NODES] = {
	35, 200, 1200, 5500, 16000, 33450, 33450, 33450, 33450, 33450,
};
u32 _lum_list[AE_NODES] = { 10000, 2000, 1500, 800, 500, 100, 100, 100, 100, 100 };
u32 _at_list[AE_NODES] = { 75, 65, 55, 45, 40, 30, 30, 30, 30, 30 };
u32 _deflicker_para[3] = { 0, 1, 20 };
u32 _flicker_t[6] = { 247, 494, 741, 741, 741, 741 };
u32 _scene_para[SCENE_NUM] = { 1, 230, 414720, 30, 414720, 1, 8, 8, 1, 1, 1 };
u32 ae_scene_mode_th[4] = { 163840, 163840, 163840, 163840 };
u32 _log2_lut[20] = {
	1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536, 131072,
	262144, 524288,
};
u32 _weight_lut[20] = {
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
};
u32 _ae_zone_weight[AE_ZONES] = { [0 ... AE_ZONES - 1] = 1 };
u32 _scene_roui_weight[AE_ZONES] = {
	8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
	8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
	8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
	8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
	8, 8, 8, 8, 4, 0, 0, 0, 0, 0, 4, 8, 8, 8, 8,
	8, 8, 8, 4, 0, 0, 0, 0, 0, 0, 0, 4, 8, 8, 8,
	8, 8, 4, 4, 0, 0, 0, 0, 0, 0, 0, 4, 8, 8, 8,
	8, 6, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 6, 8,
	6, 6, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 6, 6,
	6, 6, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 6, 6,
	6, 5, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 5, 6,
	6, 5, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 5, 6,
	6, 5, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 5, 6,
	6, 5, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 5, 6,
	6, 5, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 5, 6,
};
u32 _scene_roi_weight[AE_ZONES] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 4, 8, 8, 8, 8, 8, 4, 0, 0, 0, 0,
	0, 0, 0, 4, 8, 8, 8, 8, 8, 8, 8, 4, 0, 0, 0,
	0, 0, 4, 4, 8, 8, 8, 8, 8, 8, 8, 4, 4, 0, 0,
	0, 2, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 2, 0,
	2, 2, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 2, 2,
	2, 2, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 2, 2,
	2, 3, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 3, 2,
	2, 3, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 3, 2,
	2, 3, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 3, 2,
	2, 3, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 3, 2,
	2, 3, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 4, 3, 2,
};
u32 _ae_result[REG_NUM] = { 983, 1024, 1024, 500, 1024, 1024 };
u32 _ae_stat[STAT_NUM] = { 66, 0, 128, 0, 0 };
u32 _ae_wm_q[AE_HISTORY] = {
	512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512,
};
u32 ae_comp_param[6] = { 0, 128, 128, 128, 0, 0 };
u32 ae_comp_ev_list[AE_NODES] = {
	35, 200, 1200, 5500, 16000, 33450, 33450, 33450, 33450, 33450,
};
u32 ae_comp_at_list[AE_NODES] = { 75, 65, 55, 45, 40, 30, 30, 30, 30, 30 };
u32 ae_extra_at_list[AE_NODES] = { 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 };
u32 ae1_ev_list[AE_NODES] = { 10, 50, 100, 200, 300, 350, 400, 450, 500, 500 };
u32 ae0_ev_list_wdr[AE_NODES] = {
	35, 200, 1200, 5500, 16000, 33450, 33450, 33450, 33450, 33450,
};
u32 _lum_list_wdr[AE_NODES] = { 10000, 2000, 1500, 800, 500, 100, 100, 100, 100, 100 };
u32 _at_list_wdr[AE_NODES] = { 75, 65, 55, 45, 40, 30, 30, 30, 30, 30 };
u32 _scene_para_wdr[SCENE_NUM] = { 1, 230, 414720, 30, 414720, 1, 8, 8, 1, 1, 1 };
u32 ae_scene_mode_th_wdr[4] = { 163840, 163840, 163840, 163840 };
u32 ae_comp_param_wdr[6] = { 0, 128, 128, 128, 0, 0 };
u32 ae_extra_at_list_wdr[AE_NODES] = { 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 };
u32 ae1_comp_ev_list[AE_NODES] = { 10, 50, 100, 200, 300, 350, 400, 450, 500, 500 };

static const struct tisp_param ae_params[] = {
	TISP_PARAM(_ae_parameter),
	TISP_PARAM(ae_exp_th),
	TISP_PARAM(_AePointPos),
	TISP_PARAM(_exp_parameter),
	TISP_PARAM(ae_ev_step),
	TISP_PARAM(ae_stable_tol),
	TISP_PARAM(ae0_ev_list),
	TISP_PARAM(_lum_list),
	TISP_PARAM(_at_list),
	TISP_PARAM(_deflicker_para),
	TISP_PARAM(_flicker_t),
	TISP_PARAM(_scene_para),
	TISP_PARAM(ae_scene_mode_th),
	TISP_PARAM(_log2_lut),
	TISP_PARAM(_weight_lut),
	TISP_PARAM(_ae_zone_weight),
	TISP_PARAM(_scene_roui_weight),
	TISP_PARAM(_scene_roi_weight),
	TISP_PARAM(_ae_result),
	TISP_PARAM(_ae_stat),
	TISP_PARAM(_ae_wm_q),
	TISP_PARAM(ae_comp_param),
	TISP_PARAM(ae_comp_ev_list),
	TISP_PARAM(ae_comp_at_list),
	TISP_PARAM(ae_extra_at_list),
	TISP_PARAM(ae1_ev_list),
	TISP_PARAM(ae0_ev_list_wdr),
	TISP_PARAM(_lum_list_wdr),
	TISP_PARAM(_at_list_wdr),
	TISP_PARAM(_scene_para_wdr),
	TISP_PARAM(ae_scene_mode_th_wdr),
	TISP_PARAM(ae_comp_param_wdr),
	TISP_PARAM(ae_extra_at_list_wdr),
	TISP_PARAM(ae1_comp_ev_list),
};

/* ---- state ---- */

/* integration times that are multiples of the light's period, and the last one's index */
u32 _deflick_lut[AE_FLICKER_NODES] = { 247 };
u32 _nodes_num = AE_FLICKER_NODES - 1;

struct ae_static IspAeStatic;
struct ae_wmean_param IspAe0WmeanParam, IspAe1WmeanParam;
struct ae_tune_param IspAeTuneParam;
u32 *IspAeExp[LIMIT_NUM];
static u32 IspAeFlag[FLAG_NUM] = {
	[FLAG_AE0_FIRST] = 1,
	[FLAG_AE1_FIRST] = 1,
	[FLAG_SPLIT_DONE] = 1,
	[FLAG_AE0_CACHE] = 1,
	[FLAG_AE1_CACHE] = 1,
};

u32 _ae_reg[REG_NUM];		/* the new settings, _ae_result are the last ones */
u32 _ae_ev;
u32 ae_ev_init_en;		/* start from the user's exposure value */
u32 ae_ev_init_strict = 500;
struct tisp_ae_ctrls tisp_ae_ctrls;
u32 ae_ctrls[4];

/* what was set in the last frames, the newest first; [EXP_DELAY] has taken effect */
static u32 ev0_cache[10] = { [0 ... 8] = GAIN_ONE };
static u32 ad0_cache[10] = { [0 ... 8] = GAIN_ONE };	/* analog * digital gain */
static u32 ag0_cache[9] = { [0 ... 8] = GAIN_ONE };
static u32 dg0_cache[9] = { [0 ... 8] = GAIN_ONE };
static u32 ev1_cache[10] = { [0 ... 8] = GAIN_ONE };
static u32 ad1_cache[10] = { [0 ... 8] = GAIN_ONE };
static u32 ag1_cache[9] = { [0 ... 8] = GAIN_ONE };
static u32 dg1_cache[9] = { [0 ... 8] = GAIN_ONE };
static u32 ag_new = GAIN_ONE, dg_new = GAIN_ONE;
static u32 ag1_new = GAIN_ONE, dg1_new = GAIN_ONE;

/* linear gains, .16, as the other modules were told them */
u32 total_gain_new, total_gain_old;
u32 again_new, again_old;

static u32 wmean_new = 1024;
u32 scene_luma_old[AE_HISTORY] = { 128 };
u32 scene_luma_wmean, scene_luma_weight;

static struct tisp_ae_statis tisp_ae_hist;
static struct tisp_ae_statis tisp_ae_hist_last;	/* for the user */
static struct tisp_ae_info *ae_show_info;
u32 frameNum;				/* zone statistics so far */

static u32 ae_wdr_en;
static u32 ae_comp_x = 128;		/* the user's exposure compensation */
static u32 ae_comp_default;

/* an algorithm in user space does the AE */
static u32 ta_custom_en;
static u32 ta_custom_ev, ta_custom_tgain, ta_custom_again;

/* the frames until the last setting takes effect; the histories are no longer than AE_MAX_DELAY */
static u32 EffectFrame;

static u32 ae_update_delay(void)
{
	EffectFrame = min_t(u32, _exp_parameter[EXP_DELAY], AE_MAX_DELAY);
	return EffectFrame;
}

static void ae_push_event(u32 id, u32 arg)
{
	struct tisp_event event = { .id = id, .arg = { arg } };

	tisp_event_push(0, &event);
}

/* ---- the sensor ---- */

/* the gain that keeps the exposure when the time is not the one wanted */
static u32 ae_adjust_gain(int q, u32 gain, u32 lines, u32 real_lines)
{
	return fix_point_div_32(q, fix_point_mult2_32(q, gain, lines << q), real_lines << q);
}

int tisp_set_sensor_integration_time(u32 lines)
{
	struct tisp_sensor_regs regs;

	if (tisp_ae_ctrls.manual == 0) {
		_ae_reg[REG_IT] = sensor_ctrl.alloc_integration_time(lines, &regs);
		if (_ae_reg[REG_IT] != lines)
			_ae_reg[REG_AGAIN] = ae_adjust_gain(_AePointPos[0], _ae_reg[REG_AGAIN],
							    lines, _ae_reg[REG_IT]);
		sensor_ctrl.set_integration_time(regs.integration_time, NULL);
		tisp_ae_ctrls.integration_time = _ae_reg[REG_IT];
	} else {
		_ae_reg[REG_IT] = sensor_ctrl.alloc_integration_time(tisp_ae_ctrls.integration_time, &regs);
		tisp_ae_ctrls.integration_time = _ae_reg[REG_IT];
		sensor_ctrl.set_integration_time(regs.integration_time, NULL);
	}
	return 0;
}

int tisp_set_sensor_integration_time_short(u32 lines)
{
	struct tisp_sensor_regs regs;

	if (tisp_ae_ctrls.freeze == 0) {
		_ae_reg[REG_IT_SHORT] = sensor_ctrl.alloc_integration_time_short(lines, &regs);
		if (_ae_reg[REG_IT_SHORT] != lines)
			_ae_reg[REG_AGAIN_SHORT] = ae_adjust_gain(_AePointPos[0], _ae_reg[REG_AGAIN_SHORT],
								  lines, _ae_reg[REG_IT_SHORT]);
		sensor_ctrl.set_integration_time_short(regs.integration_time_short, NULL);
		tisp_ae_ctrls.integration_time_short = _ae_reg[REG_IT_SHORT];
	} else {
		_ae_reg[REG_IT_SHORT] =
			sensor_ctrl.alloc_integration_time_short(tisp_ae_ctrls.integration_time_short, &regs);
		tisp_ae_ctrls.integration_time_short = _ae_reg[REG_IT_SHORT];
		sensor_ctrl.set_integration_time_short(regs.integration_time_short, NULL);
	}
	return 0;
}

/* gains, .10 linear, to and from the .16 logarithm that the sensor drivers use */
static u32 gain_to_log2(u32 gain)
{
	return tisp_log2_fixed_to_fixed(gain << 6, 16, 16);
}

static u32 log2_to_gain(u32 log2)
{
	return tisp_math_exp2(log2, 16, 16) >> 6;
}

/* these set a gain and return the one that the sensor really has */
u32 tisp_set_sensor_analog_gain(u32 gain)
{
	struct tisp_sensor_regs regs;
	u32 real = log2_to_gain(sensor_ctrl.alloc_again(gain_to_log2(gain), &regs));

	sensor_ctrl.set_again(regs.again, NULL);
	return real;
}

u32 tisp_set_sensor_analog_gain_short(u32 gain)
{
	struct tisp_sensor_regs regs;
	u32 real = log2_to_gain(sensor_ctrl.alloc_again_short(gain_to_log2(gain), &regs));

	sensor_ctrl.set_again_short(regs.again_short, NULL);
	return real;
}

u32 tisp_set_sensor_digital_gain_short(u32 gain)
{
	struct tisp_sensor_regs regs;
	u32 real = log2_to_gain(sensor_ctrl.alloc_dgain(gain_to_log2(gain), &regs));

	sensor_ctrl.set_dgain(regs.dgain, NULL);
	return real;
}

u32 tisp_set_sensor_digital_gain(u32 gain)
{
	return tisp_set_sensor_digital_gain_short(gain);
}

/* ---- registers ---- */

/* block 1: AE0, 2: AE1, 3: the digital gains, other: no update needed */
void system_reg_write_ae(int block, u32 reg, u32 value)
{
	if (block == 1)
		system_reg_write(AE_UPDATE, 1);
	else if (block == 2)
		system_reg_write(AE_UPDATE + AE_REGS, 1);
	else if (block == 3)
		system_reg_write(DGAIN_UPDATE, 1);
	system_reg_write(reg, value);
}

static u32 pack4(const u32 *v)
{
	return v[3] << 24 | v[2] << 16 | v[1] << 8 | v[0];
}

static u32 pack3(const u32 *v)
{
	return v[2] << 16 | v[1] << 8 | v[0];
}

int tiziano_ae_set_hardware_param(int ae, const u32 *p, int keep_zones)
{
	u32 base = ae * AE_REGS, high = p[AEP_HIGH_TH];
	int i;

	if (ae != 0 && ae != 1)
		return 0;
	if (!keep_zones) {
		system_reg_write(AE_ZONE_CONFIG + base, p[AEP_COLS] << 28 | p[AEP_VSTART] << 16 |
				 p[AEP_ROWS] << 12 | p[AEP_HSTART]);
		for (i = 0; i < 3; i++)
			system_reg_write(AE_ZONE_H_SIZE + base + i * 4, pack4(&p[AEP_H_SIZE + i * 4]));
		system_reg_write(AE_ZONE_H_SIZE + base + 12, pack3(&p[AEP_H_SIZE + 12]));
		for (i = 0; i < 3; i++)
			system_reg_write(AE_ZONE_V_SIZE + base + i * 4, pack4(&p[AEP_V_SIZE + i * 4]));
		system_reg_write(AE_ZONE_V_SIZE + base + 12, pack3(&p[AEP_V_SIZE + 12]));
	}
	if (high < 255)
		high = high * 2 / 3;
	system_reg_write_ae(ae + 1, AE_THRESHOLDS + base, p[AEP_CTRL3] << 20 | p[AEP_CTRL2] << 16 |
			    high << 8 | p[AEP_LOW_TH]);
	return 0;
}

/* the reverse: ten register values to _ae_parameter's layout */
void JZ_Isp_Ae_Reg2par(u32 *p, const u32 *regs)
{
	int i;

	p[AEP_HSTART] = regs[0] & 0x7ff;
	p[AEP_ROWS] = regs[0] >> 12 & 0xf;
	p[AEP_VSTART] = regs[0] >> 16 & 0x7ff;
	p[AEP_COLS] = regs[0] >> 28;
	for (i = 0; i < AE_MAX_NODES; i++) {
		p[AEP_H_SIZE + i] = regs[1 + i / 4] >> i % 4 * 8 & 0x7f;
		p[AEP_V_SIZE + i] = regs[5 + i / 4] >> i % 4 * 8 & 0x7f;
	}
	p[AEP_LOW_TH] = regs[9] & 0xff;
	p[AEP_HIGH_TH] = regs[9] >> 8 & 0xff;
	p[AEP_CTRL2] = regs[9] >> 16 & 0xf;
	p[AEP_CTRL3] = regs[9] >> 20 & 0xf;
}

/* the digital gain's two registers; mul are extra gains for two of the colours */
void JZ_Isp_Ae_Dg2reg(u32 q, u32 *regs, u32 gain, const u32 *mul)
{
	u32 a = fix_point_mult2_32(q, mul[0], gain), b = fix_point_mult2_32(q, mul[1], gain);

	regs[0] = gain << 16 | a;
	regs[1] = b << 16 | gain;
}

static void ae_write_dgain(u32 reg, u32 gain)
{
	system_reg_write_ae(3, reg, gain << 16 | gain);
	system_reg_write_ae(3, reg + 4, gain << 16 | gain);
}

/* ---- debugging ---- */

static void ae_print_arrays(const char *const *names, u32 *const *arrays, u32 num, u32 first, u32 last)
{
	const u32 *array = arrays[0], *p;
	int x, y;

	for (; first <= last; first++) {
		/* a number without an array prints the one before it again, without a name */
		if (first >= 1 && first <= num) {
			array = arrays[first - 1];
			isp_printf(ISP_WARNING_LEVEL, "%s\n", names[first - 1]);
		}
		p = array;
		for (y = 0; y < AE_MAX_NODES; y++) {
			for (x = 0; x < AE_MAX_NODES; x++)
				isp_printf(ISP_WARNING_LEVEL, "%d ", *p++);
			isp_printf(ISP_WARNING_LEVEL, "\n");
		}
		isp_printf(ISP_WARNING_LEVEL, "\n");
	}
}

/* print the statistics number first to last */
void printf_func0(u32 first, u32 last)
{
	static const char *const names[] = { "d", "m", "s", "dc", "sc", "ir", "hist", "ir_hist" };
	struct ae_static *s = &IspAeStatic;
	u32 *const arrays[] = {
		s->ae0.dark, s->ae0.medium, s->ae0.bright, s->ae0.dark_cnt, s->ae0.bright_cnt,
		s->ae0.ir, s->ae0.hist, s->ae0.ir_hist,
	};
	static int IntNum;

	if (IntNum++ < 35000) {
		isp_printf(ISP_WARNING_LEVEL, "AE0 Current IntNum %d\n", IntNum);
		ae_print_arrays(names, arrays, ARRAY_SIZE(arrays), first, last);
	}
}

void printf_func1(u32 first, u32 last)
{
	static const char *const names[] = { "d", "m", "s", "dc", "sc", "hist" };
	struct ae_static *s = &IspAeStatic;
	u32 *const arrays[] = {
		s->ae1.dark, s->ae1.medium, s->ae1.bright, s->ae1.dark_cnt, s->ae1.bright_cnt, s->ae1.hist,
	};
	static int IntNum;

	if (IntNum++ < 35000) {
		isp_printf(ISP_WARNING_LEVEL, "AE1 Current IntNum %d\n", IntNum);
		ae_print_arrays(names, arrays, ARRAY_SIZE(arrays), first, last);
	}
}

void tiziano_ae_dump(void)
{
	static int DumpNum;
	u32 ae, base, reg;

	if (DumpNum)
		return;
	DumpNum = 1;
	for (ae = 0; ae < 2; ae++) {
		base = ae * AE_REGS;
		isp_printf(ISP_WARNING_LEVEL, "-----ae%d regs dump-----\n", ae);
		for (reg = AE_ZONE_CONFIG; reg <= AE_DMA_INDEX; reg += 4)
			isp_printf(ISP_WARNING_LEVEL, "0x%x: 0x%xx\n", reg + base, system_reg_read(reg + base));
		for (reg = 0xa074; reg <= 0xa078; reg += 4)
			isp_printf(ISP_WARNING_LEVEL, "0x%x: 0x%xx\n", reg + base, system_reg_read(reg + base));
	}
}

/* ---- statistics ---- */

/* unpacks the hardware's 16 bytes per zone; layout is as in AE_ZONE_CONFIG */
void tisp_ae0_get_statistics(const u32 *p, u32 layout)
{
	struct ae0_static *s = &IspAeStatic.ae0;
	u32 rows = layout >> 12 & 0xf, cols = layout >> 28, x, y;

	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++, p += 4) {
			u32 i = y * AE_MAX_NODES + x;

			s->dark[i] = p[0] & 0x1fffff;
			s->medium[i] = (p[1] & 0x3ff) << 11 | p[0] >> 21;
			s->bright[i] = p[1] >> 10 & 0x1fffff;
			s->dark_cnt[i] = (p[2] & 0xfff) << 1 | p[1] >> 31;
			s->bright_cnt[i] = p[2] >> 12 & 0x1fff;
			s->ir[i] = (p[3] & 0x3fff) << 7 | p[2] >> 25;
		}
	}
}

void tisp_ae1_get_statistics(const u32 *p, u32 layout)
{
	struct ae1_static *s = &IspAeStatic.ae1;
	u32 rows = layout >> 12 & 0xf, cols = layout >> 28, x, y;

	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++, p += 4) {
			u32 i = y * AE_MAX_NODES + x;

			s->dark[i] = p[0] & 0x1fffff;
			s->medium[i] = (p[1] & 0x3ff) << 11 | p[0] >> 21;
			s->bright[i] = p[1] >> 10 & 0x1fffff;
			s->dark_cnt[i] = (p[2] & 0xfff) << 1 | p[1] >> 31;
			s->bright_cnt[i] = p[2] >> 12 & 0x1fff;
		}
	}
}

int ae0_interrupt_static(void)
{
	void *buf = tispinfo.ae0.vaddr +
		    (system_reg_read(AE_DMA_INDEX) >> 4 & 3) * AE_STATIC_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AE_STATIC_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae0_get_statistics(buf, AE_ZONE_LAYOUT);
	if (IspAeFlag[FLAG_RESTART] == 1) {
		IspAeFlag[FLAG_RESTART] = 0;
		IspAeTuneParam.stat[STAT_STABLE] = 0;
	}
	frameNum++;
	return AE_STATIC_DONE;
}

int ae1_interrupt_static(void)
{
	void *buf = tispinfo.ae1.vaddr +
		    (system_reg_read(AE_DMA_INDEX + AE_REGS) >> 4 & 3) * AE_STATIC_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AE_STATIC_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae0_get_statistics(buf, AE_ZONE_LAYOUT);
	IspAeFlag[FLAG_AE1_STATIC] = 1;
	return AE_STATIC_DONE;
}

static void ae_unpack_hist(u32 *hist, const u32 *p)
{
	int i;

	for (i = 0; i < AE_HIST_BINS; i++)
		hist[i] = p[i] & 0x1fffff;
}

void tisp_ae1_get_hist(const u32 *p)
{
	ae_unpack_hist(IspAeStatic.ae1.hist, p);
}

/* the borders and the numbers of zones; the original copied 8 bytes more, from behind the struct */
static void ae_copy_hist_config(struct tisp_ae_statis *to, const struct tisp_ae_statis *from)
{
	memcpy(to->hist_nodes, from->hist_nodes, sizeof(to->hist_nodes));
	to->zone_hor = from->zone_hor;
	to->zone_ver = from->zone_ver;
}

/*
 * Takes the histogram and the one of the infrared pixels, and works out the
 * user's: five ranges between four borders, with a sum of 65535.
 */
void tisp_ae0_get_hist(const u32 *p, int get_hist, int get_ir)
{
	struct tisp_ae_statis *h = &tisp_ae_hist;
	u32 *bin = h->hist_5bin, total;
	int i, n;

	if (get_hist == 1) {
		ae_unpack_hist(IspAeStatic.ae0.hist, p);
		p += AE_HIST_BINS;
	}
	if (get_ir == 1)
		ae_unpack_hist(IspAeStatic.ae0.ir_hist, p);

	memcpy(h->hist, IspAeStatic.ae0.hist, sizeof(h->hist));
	ae_copy_hist_config(h, &tisp_ae_hist_last);

	/* a range that starts after its end is empty */
	for (n = 0; n < 5; n++) {
		u32 first = n ? h->hist_nodes[n - 1] : 0, end = n < 4 ? h->hist_nodes[n] : AE_HIST_BINS;

		bin[n] = 0;
		for (i = first; i < end; i++)
			bin[n] += IspAeStatic.ae0.hist[i];
	}

	total = bin[0] + bin[1] + bin[2] + bin[3] + bin[4];
	if (total == 0) {
		bin[0] = 0xffff;
	} else {
		for (n = 1; n < 5; n++)
			bin[n] = fix_point_div(0, fix_point_mult2(0, bin[n], 0xffff), total);
		bin[0] = 0xffff - bin[4] - (bin[1] + bin[2] + bin[3]);
	}

	memcpy(tisp_ae_hist_last.hist, h->hist, sizeof(h->hist));
	memcpy(tisp_ae_hist_last.hist_5bin, h->hist_5bin, sizeof(h->hist_5bin));
}

int ae0_interrupt_hist(void)
{
	void *buf = tispinfo.ae0_hist.vaddr +
		    (system_reg_read(AE_DMA_INDEX) & 3) * AE_HIST_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AE_HIST_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae0_get_hist(buf, 1, 1);
	ae_push_event(TISP_EVENT_AE0, 0);
	return AE_HIST_DONE;
}

int ae1_interrupt_hist(void)
{
	void *buf = tispinfo.ae1_hist.vaddr +
		    (system_reg_read(AE_DMA_INDEX + AE_REGS) & 3) * AE_HIST_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AE_HIST_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae1_get_hist(buf);
	ae_push_event(TISP_EVENT_AE0, 0);
	return AE_HIST_DONE;
}

int tisp_ae_get_hist_custome(struct tisp_ae_statis *hist)
{
	memcpy(hist, &tisp_ae_hist_last, sizeof(tisp_ae_hist_last));
	return 0;
}

/* only the borders of the ranges and the numbers of zones can be set */
int tisp_ae_set_hist_custome(int dev, struct tisp_ae_statis hist)
{
	ae_copy_hist_config(&tisp_ae_hist_last, &hist);
	return 0;
}

int tisp_ae_get_y_zone(int dev, void *buf)
{
	memcpy(buf, IspAeStatic.ae0_zone_last, sizeof(IspAeStatic.ae0_zone_last));
	return 0;
}

void tisp_ae_g_luma(u8 *luma)
{
	u32 sum = 0;
	int i;

	for (i = 0; i < AE_HIST_BINS; i++)
		sum += i * tisp_ae_hist.hist[i];
	*luma = sum / (sensor_info.height * sensor_info.width / 4);
}

/*
 * The scene's real brightness: exposure value / luma, without the clipped
 * pixels. Its mean is that of the older half of the history.
 */
void tisp_ae_g_scene_luma(u32 *result)
{
	int q = _AePointPos[0], i;
	const u32 *hist = tisp_ae_hist.hist;
	u32 pixels = sensor_info.height * sensor_info.width / 4;
	u32 clipped = (_ae_parameter[AEP_BLACK_WEIGHT] * hist[0] >> 2) +
		      (_ae_parameter[AEP_WHITE_WEIGHT] * hist[AE_HIST_BINS - 1] >> 2);
	u32 rest = pixels > clipped ? pixels - clipped : 1;
	u32 ev = fix_point_mult2_32(q, ev0_cache[EffectFrame + 1],
				    fix_point_div_32(q, rest << q, pixels << q));
	u8 luma;

	if (ev == 0)
		ev = 1;
	tisp_ae_g_luma(&luma);
	if (luma == 0)
		luma = 1;

	for (i = 0; i < AE_HISTORY - 1; i++)
		scene_luma_old[i] = scene_luma_old[i + 1];
	scene_luma_old[AE_HISTORY - 1] = fix_point_div_32(q, ev, luma << q) >> 2;

	scene_luma_wmean = 0;
	for (i = 0; i < 8; i++)
		scene_luma_wmean += (i + 1) * scene_luma_old[i];
	scene_luma_weight = 36;		/* 1 + 2 + ... + 8 */
	*result = scene_luma_wmean / scene_luma_weight;
}

/* ---- the mean luma ---- */

/* n * log2(k * total / n) / total: a part's share of the entropy, k its number of luma levels */
u32 AePweightCalculate(u32 q, u32 n, u32 total, u32 k)
{
	u32 v;

	if (n == 0)
		return 0;
	n <<= q;
	v = fix_point_div_32(q, k * total << q, n);
	v = tisp_log2_fixed_to_fixed(v, q, q);
	return fix_point_div_32(q, fix_point_mult2_32(q, n, v), total << q);
}

/* the results of ae0_weight_mean2() */
struct ae_mean {
	u32 mean;
	u32 ratio[2];		/* bright and dark pixels' share */
	u32 roi_mean;
	u32 roui_mean;		/* of the rest */
};

/*
 * The means of the zones, and the weighted mean of the frame. wd and ws are
 * extra weights of the dark and the bright pixels.
 */
void ae0_weight_mean2(const struct ae_wmean_param *p, u32 wd, u32 ws, struct ae_mean *m)
{
	const u32 *par = p->ae_parameter;
	int rows = par[AEP_ROWS], cols = par[AEP_COLS], q = p->pointpos[0];
	u32 low = par[AEP_LOW_TH], high = par[AEP_HIGH_TH];
	u32 roi_sum = 0, roi_cnt = 0, roui_sum = 0, roui_cnt = 0;
	u32 sum = 0, cnt = 0, bright_cnt = 0, dark_cnt = 0, all_cnt = 0;
	int x, y, i = 0;

	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++, i++) {
			u32 pixels = par[AEP_V_SIZE + y] * par[AEP_H_SIZE + x];
			u32 luma = p->dark[i] + p->medium[i] + p->bright[i];
			u32 medium = pixels - p->bright_cnt[i] - p->dark_cnt[i];
			u32 bright = p->bright_cnt[i] * ws, dark = p->dark_cnt[i] * wd;
			u32 all = bright + dark + medium, w = 1;

			p->zone[i] = luma / pixels;
			roi_sum += luma * p->roi_weight[i];
			roi_cnt += pixels * p->roi_weight[i];
			roui_sum += luma * p->roui_weight[i];
			roui_cnt += pixels * p->roui_weight[i];

			luma = p->bright[i] * ws + p->dark[i] * wd + p->medium[i];
			bright_cnt += bright;
			dark_cnt += dark;
			all_cnt += all;
			if (p->exp_parameter[EXP_ROI_TREND] && p->stat[STAT_STABLE] != 1) {
				u32 e = AePweightCalculate(q, dark, all, low + 1) +
					AePweightCalculate(q, medium, all, high - 1 - low) +
					AePweightCalculate(q, bright, all, 256 - high);

				w = (fix_point_mult2_32(q, e, e) >> q >> 2) + 1;
			}
			sum += luma * p->zone_weight[i] * w;
			cnt += all * p->zone_weight[i] * w;
		}
	}

	memcpy(p->zone_last, p->zone, AE_ZONES * sizeof(u32));

	m->roi_mean = roi_sum / roi_cnt;
	m->roui_mean = roui_sum / roui_cnt;
	m->mean = sum / cnt;
	if (m->mean == 0)
		m->mean = 1;
	m->ratio[0] = fix_point_div_32(q, bright_cnt << q, all_cnt << q);
	m->ratio[1] = fix_point_div_32(q, dark_cnt << q, all_cnt << q);
}

/* AE1 only needs the zones' means */
void ae1_weight_mean2(const struct ae_wmean_param *p)
{
	const u32 *par = p->ae_parameter;
	int rows = par[AEP_ROWS], cols = par[AEP_COLS], x, y, i = 0;

	for (y = 0; y != rows; y++)
		for (x = 0; x != cols; x++, i++)
			p->zone[i] = (p->dark[i] + p->medium[i] + p->bright[i]) /
				     (par[AEP_H_SIZE + x] * par[AEP_V_SIZE + y]);
}

int Tiziano_ae1_fpga(const struct ae_wmean_param *p)
{
	ae1_weight_mean2(p);
	return 0;
}

/* the last sum goes into the next one as well */
void tisp_ae_mean_update(u32 *mean, u32 *dgain)
{
	u32 rows = (u16)_ae_parameter[AEP_ROWS], cols = (u16)_ae_parameter[AEP_COLS], x, y;

	if (!IspAe0WmeanParam.zone)	/* no statistics before the first tiziano_ae_init(): was not checked */
		return;
	for (y = 0; y < rows; y++)
		for (x = 0; x < cols; x++)
			wmean_new += IspAe0WmeanParam.zone[y * AE_MAX_NODES + x];
	wmean_new = (wmean_new / (cols * rows) << 10) / _ae_reg[REG_DGAIN];
	*mean = wmean_new;
	*dgain = _ae_reg[REG_DGAIN];
}

/* ---- the exposure value ---- */

/*
 * Adapts the steps to the shares of bright and dark pixels: grows each by
 * k * share^2 / 128.
 */
void tisp_ae_tune(const u32 *ratio, u32 *up, u32 *down, u32 k, u32 q, u32 one)
{
	u32 r;

	k <<= q;
	r = ratio[0] + *up > one ? one - *up : ratio[0];
	*up += fix_point_div_32(q, fix_point_mult3_32(q, k, r, r), 128 << q);
	r = ratio[1] + *down > one ? one - *down : ratio[1];
	*down += fix_point_div_32(q, fix_point_mult3_32(q, k, r, r), 128 << q);
}

/* the luma for exposure value ev on a curve: ys at the exposure values xs, integers */
u32 tisp_ae_target(u32 ev, const u32 *xs, const u32 *ys, u32 q)
{
	u32 dx, x;
	int i;

	if (ev <= xs[0] << q)
		return ys[0];
	if (ev >= xs[AE_NODES - 1] << q)
		return ys[AE_NODES - 1];

	for (i = 0; i < AE_NODES - 1; i++)
		if (ev >= xs[i] << q && ev <= xs[i + 1] << q)
			break;
	if (i == AE_NODES - 1)		/* xs is not in order */
		i = 0;

	ev >>= q;
	x = ev > xs[i] ? ev - xs[i] : xs[i] - ev;
	dx = xs[i + 1] < xs[i] ? xs[i] - xs[i + 1] : xs[i + 1] - xs[i];
	if (ys[i + 1] < ys[i])
		return ys[i] - (ys[i] - ys[i + 1]) * x / dx;
	return ys[i] + (ys[i + 1] - ys[i]) * x / dx;
}

/* the user's exposure compensation */
static void ae_apply_comp(const struct ae_tune_param *p, u32 *evs, u32 *lumas)
{
	const u32 *c = p->comp_param;
	int i;

	for (i = 0; i < AE_NODES; i++) {
		if (c[COMP_ENABLE] == 1) {
			evs[i] = c[COMP_EV] * evs[i] >> 7;
			lumas[i] = (c[COMP_EV] * lumas[i] >> 7) * p->extra_at_list[i] * c[COMP_LUMA] >> 14;
			if (evs[i] == 0)
				evs[i] = 1;
			if (lumas[i] == 0)
				lumas[i] = 1;
		}
		p->comp_ev_list[i] = evs[i];
		p->comp_at_list[i] = lumas[i];
	}
}

/* puts the frame's mean in the history and returns the mean of the last frames, or just this one's */
static u32 ae_smooth_mean(u32 *history, u32 frames, u32 mean, int stable)
{
	static u32 ftune_wmeans;
	u32 sum = 0, weights = 0;
	int i;

	for (i = 0; i < AE_HISTORY - 1; i++)
		history[i] = history[i + 1];
	history[AE_HISTORY - 1] = mean;

	/* after a new start no smoothing until AE is stable */
	if (IspAeFlag[FLAG_AE0_FIRST] == 1)
		ftune_wmeans = 1;
	if (stable)
		ftune_wmeans = 0;
	if (ftune_wmeans != 1) {
		frames = clamp_t(u32, frames, 1, AE_HISTORY);
		for (i = AE_HISTORY - frames; i < AE_HISTORY; i++) {
			sum += (i + 1) * history[i];
			weights += i + 1;
		}
		mean = sum / weights;
	}
	return mean ? mean : 1;
}

/*
 * One step from exposure value ev towards the target luma. The step grows
 * with the relative error, linear for a large error and with its square for
 * a small one, and has a minimum.
 */
static u32 ae_step_ev(int q, u32 ev, u32 mean, u32 target, const u32 *step)
{
	u32 one = 1 << q, diff = target > mean ? target - mean : mean - target;
	u32 err = fix_point_div_32(q, diff << q, mean << q);
	u64 one64 = (u64)one << q, err64 = (u64)err << q, min_step = (u64)step[STEP_MIN] << q;
	u64 f, v;

	if (mean < target) {
		u64 s = (u64)step[STEP_DOWN] << q;

		if (err > step[STEP_UP_TH])
			f = one64 + fix_point_mult2_64(q * 2, s, err64);
		else
			f = one64 + fix_point_mult3_64(q * 2, s, err64, err64);
	} else {
		u64 s = (u64)step[STEP_UP] << q;

		/* err < threshold, except that a threshold of 0 is always passed */
		if (-step[STEP_DOWN_TH] < -err)
			f = one64 - fix_point_div_64(q * 2, fix_point_mult3_64(q * 2, s, err64, err64),
						     (u64)(one - err) << q);
		else
			f = one64 - fix_point_mult2_64(q * 2, s, err64);
	}
	if (f > one64 && f < one64 + min_step)
		f = one64 + min_step;
	else if (f < one64 && f > one64 - min_step)
		f = one64 - min_step;

	v = fix_point_mult2_64(q * 2, f, (u64)ev << q) >> q;
	if (v >> 32)
		return ~0;
	return max_t(u32, v, one);
}

/* Is it a bright (2), a dark (1) or a normal (0) scene? "scene" is the answer so far. */
static u32 ae_judge_scene(int q, const struct ae_tune_param *p, const struct ae_mean *m,
			  u32 high_cnt, u32 low_cnt, int too_dark, u32 scene)
{
	const u32 *th = p->scene_mode_th, *s = p->scene_para;
	u32 roi = m->roi_mean << q, roui = m->roui_mean << q;

	if (too_dark) {
		if (low_cnt <= s[SCENE_LOW_CNT])
			return scene;
		if (roi > fix_point_mult2_32(q, roui, th[2]) && m->roi_mean >= 41)
			return 2;
		return fix_point_mult2_32(q, roi, th[0]) < roui && m->roui_mean >= 41;
	}
	if (high_cnt <= s[SCENE_HIGH_CNT])
		return scene;
	if (roi > fix_point_mult2_32(q, roui, th[3]))
		return 2;
	return fix_point_mult2_32(q, roi, th[1]) < roui;
}

/* what the analog gain cannot give comes from the ISP's; dg is 1 before */
static void ae_split_gain(int q, u32 gain, u32 max_ag, u32 max_dg, u32 *ag, u32 *dg)
{
	*ag = gain;
	if (gain > max_ag) {
		*ag = max_ag;
		*dg = max_dg;
		if (gain <= fix_point_mult2_32(q, max_ag, max_dg))
			*dg = fix_point_div_32(q, gain, max_ag);
	}
}

/*
 * Splits exposure value ev into time and gains. First comes the time, in
 * steps of the light's period if need be, then the analog, then the digital
 * gain. Returns 1 if the limits don't let it reach ev.
 */
static int ae_split_ev(int q, u32 ev, u32 target, const struct ae_tune_param *p, u32 *const *limit, u32 *set)
{
	const u32 *lut = p->deflick_lut, *flicker = p->deflicker_para;
	u32 one = 1 << q, nodes = *p->nodes_num;
	u32 min_ag = *limit[MIN_AGAIN], min_dg = *limit[MIN_ISP_DGAIN];
	u32 gain = fix_point_mult2_32(q, min_ag, min_dg), min_it = *limit[MIN_IT] << q;
	/* from here on relative to the least gains */
	u32 max_it = *limit[MAX_IT] << q, max_ag, max_dg, first = lut[0] << q;
	u32 e, it, ag = one, dg = one, r;
	int limited = 0, i;

	set[REG_IT] = *limit[MIN_IT];
	set[REG_AGAIN] = min_ag;
	set[REG_DGAIN] = min_dg;
	if (ev <= fix_point_mult2_32(q, gain, min_it))
		return 0;

	e = fix_point_div_32(q, ev, gain);
	max_ag = fix_point_div_32(q, *limit[MAX_AGAIN], min_ag);
	max_dg = fix_point_div_32(q, *limit[MAX_ISP_DGAIN], min_dg);

	if (flicker[FLICKER_ENABLE] == 0 || max_it < first) {
		if (max_it < e) {
			it = max_it;
			r = fix_point_mult2_32(q, max_it, max_ag);
			if (e <= r) {
				ag = fix_point_div_32(q, e, it);
			} else {
				ag = max_ag;
				dg = max_dg;
				if (e <= fix_point_mult3_32(q, max_it, max_ag, max_dg))
					dg = fix_point_div_32(q, e, r);
				else
					limited = 1;
			}
		} else {
			it = e >> q << q;
			if (e > fix_point_div_32(q, p->exp_parameter[EXP_MIN_IT] << q, gain))
				ae_split_gain(q, fix_point_div_32(q, e, it), max_ag, max_dg, &ag, &dg);
		}
	} else if (flicker[FLICKER_ENABLE] == 1) {
		if (e < first) {
			/* less than one period: flicker, or too bright, or something between them */
			if (flicker[FLICKER_BELOW] == 0) {
				it = e >> q << q;
				ae_split_gain(q, fix_point_div_32(q, e, it), max_ag, max_dg, &ag, &dg);
			} else if (flicker[FLICKER_BELOW] == 1) {
				it = first;
			} else {
				r = fix_point_div_32(q, flicker[FLICKER_BELOW_LUMA] << q, target << q);
				it = fix_point_mult2_32(q, first, r) >> q << q;
				if (it >= first)
					it = first;
				if (it <= e) {
					it = e >> q << q;
					ag = fix_point_div_32(q, e, it);
				}
			}
		} else {
			/* the last step that the longest time allows, then the last one below e */
			r = fix_point_div_32(q, lut[nodes] << q, min_it);
			while (r > (20 << q) + max_it) {
				if (--nodes == 0) {
					nodes = 1;
					break;
				}
				r = lut[nodes] << q;
			}
			for (i = 1; i <= nodes && lut[i] << q <= e; i++)
				;
			it = min(lut[i - 1] << q, max_it);

			ag = fix_point_div_32(q, e, it);
			if (ag > max_ag) {
				dg = min(fix_point_div_32(q, ag, max_ag), max_dg);
				ag = max_ag;
				limited = 1;
			}
		}
	} else {
		it = ag = dg = 0;
	}

	set[REG_IT] = it >> q;
	set[REG_AGAIN] = fix_point_mult2_32(q, ag, min_ag);
	set[REG_DGAIN] = fix_point_mult2_32(q, dg, min_dg);
	return limited;
}

/* a setting of the user's within the limits, which the user gets to see */
static u32 ae_manual_value(u32 *user, u32 min, u32 max)
{
	*user = *user > min ? min(*user, max) : min;	/* max can be below min */
	return *user;
}

/*
 * The same with one or more of the settings fixed by the user. The others
 * are raised one after the other, in the order time, analog, digital gain.
 */
static int ae_split_ev_manual(int q, u32 ev, u32 *const *limit, u32 *set)
{
	struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	u32 v[3] = { *limit[MIN_IT], *limit[MIN_AGAIN], *limit[MIN_ISP_DGAIN] };
	u32 most[3] = { *limit[MAX_IT], *limit[MAX_AGAIN], *limit[MAX_ISP_DGAIN] };
	u32 other;
	int a = -1, b = -1, i, limited = 0;	/* the ones that are free */

	if (c->integration_time_manual)
		v[0] = ae_manual_value(&c->integration_time, v[0], most[0]);
	else
		a = 0;
	if (c->again_manual)
		v[1] = ae_manual_value(&c->again, v[1], most[1]);
	else if (a < 0)
		a = 1;
	else
		b = 1;
	if (c->isp_dgain_manual)
		v[2] = ae_manual_value(&c->isp_dgain, v[2], most[2]);
	else if (a < 0)
		a = 2;
	else
		b = 2;
	v[0] <<= q;
	most[0] <<= q;

	if (a >= 0 && ev > fix_point_mult3_32(q, v[0], v[1], v[2])) {
		if (b < 0) {
			other = fix_point_mult2_32(q, v[(a + 1) % 3], v[(a + 2) % 3]);
			v[a] = min(fix_point_div_32(q, ev, other), most[a]);
			limited = 1;
		} else {
			other = v[3 - a - b];
			if (fix_point_div_32(q, ev, other) <= fix_point_mult2_32(q, most[a], v[b])) {
				v[a] = fix_point_div_32(q, ev, fix_point_mult2_32(q, other, v[b]));
			} else {
				v[a] = most[a];
				v[b] = min(fix_point_div_32(q, ev, fix_point_mult2_32(q, other, most[a])),
					   most[b]);
				limited = 1;
			}
		}
	}
	v[0] >>= q;
	for (i = 0; i < 3; i++)
		set[i] = v[i];
	return limited;
}

/* The control loop: from the mean luma to the new settings in p->reg. */
void ae0_tune2(const struct ae_tune_param *p, u32 *const *limit, const struct ae_mean *m,
	       u32 high_cnt, u32 low_cnt)
{
	const u32 *exp = p->exp_parameter, *last = p->result, *tol = p->stable_tol;
	u32 *stat = p->stat, *reg = p->reg;
	u32 evs[AE_NODES], lumas[AE_NODES], step[STEP_NUM], set[3];
	int q = p->pointpos[0], limited = 0, i;
	u32 was_stable = stat[STAT_STABLE], stable;
	u32 target = stat[STAT_TARGET], scene = stat[STAT_SCENE], limit_cnt = stat[STAT_LIMIT_CNT];
	u32 mean, ev, new_ev, ratio, want;

	ev = fix_point_mult3_32(q, last[REG_AGAIN], last[REG_DGAIN], last[REG_IT] << q);
	memcpy(step, p->ev_step, sizeof(step));
	memcpy(evs, p->ev_list, sizeof(evs));
	memcpy(lumas, p->at_list, sizeof(lumas));
	ae_apply_comp(p, evs, lumas);

	mean = ae_smooth_mean(p->wm_q, exp[EXP_MEAN_FRAMES], m->mean, was_stable == 1);

	if (IspAeFlag[FLAG_AE0_FIRST] == 1) {
		if (ae_ev_init_en == 1) {
			IspAeFlag[FLAG_SPLIT_DONE] = 0;
			ev = ae_ev_init_strict << q;
			ae_ev_init_en = 0;
		}
		target = tisp_ae_target(ev, evs, lumas, q);
	}
	ratio = fix_point_div_32(q, target << q, mean << q);
	want = fix_point_mult2_32(q, ev, ratio);

	new_ev = ev;
	stable = 1;
	if (was_stable == 1 && ratio < tol[TOL_RATIO_HIGH] && ratio > tol[TOL_RATIO_LOW]) {
		stat[STAT_MEAN] = m->mean;
	} else if (was_stable > 1) {
		new_ev = 0;
		stable = was_stable;
	} else {
		if (was_stable == 1)
			stat[STAT_STABLE] = 0;
		stable = !(mean < target - tol[TOL_LUMA_BELOW] || mean > target + tol[TOL_LUMA_ABOVE]);
		if (stable) {
			stat[STAT_STABLE] = 1;
			stat[STAT_MEAN] = m->mean;
			stat[STAT_TARGET] = target;
		}
		if (!stable || IspAeFlag[FLAG_RETARGET] == 1) {
			u32 k = 0;

			IspAeFlag[FLAG_RETARGET] = 0;
			target = tisp_ae_target(want, evs, lumas, q);
			stat[STAT_TARGET] = target;
			if (p->deflicker_para[FLICKER_ENABLE] == 0)
				k = exp[EXP_TUNE];
			else if (p->deflicker_para[FLICKER_ENABLE] == 1)
				k = exp[EXP_TUNE_DEFLICKER];
			if ((int)k > 0)
				tisp_ae_tune(m->ratio, &step[STEP_UP], &step[STEP_DOWN], k, q, 1 << q);
			new_ev = ae_step_ev(q, ev, mean, target, step);
		} else {
			target = 0;
		}
	}
	_ae_ev = new_ev;

	if (new_ev == ev && IspAeFlag[FLAG_FORCE] == 0 && IspAeFlag[FLAG_SPLIT_DONE] != 0) {
		for (i = 0; i < 3; i++)
			set[i] = last[i];
	} else {
		IspAeFlag[FLAG_SPLIT_DONE] = 1;
		IspAeFlag[FLAG_FORCE] = 0;
		if (tisp_ae_ctrls.integration_time_manual > 1 || tisp_ae_ctrls.again_manual > 1 ||
		    tisp_ae_ctrls.isp_dgain_manual > 1)
			memset(set, 0, sizeof(set));
		else if (tisp_ae_ctrls.integration_time_manual || tisp_ae_ctrls.again_manual ||
			 tisp_ae_ctrls.isp_dgain_manual)
			limited = ae_split_ev_manual(q, new_ev, limit, set);
		else
			limited = ae_split_ev(q, new_ev, target, p, limit, set);
	}

	if (stable == 0 && was_stable != 1)
		scene = ae_judge_scene(q, p, m, high_cnt, low_cnt, mean < target, scene);
	stat[STAT_SCENE] = scene;

	/* at the limit there is nothing more to do */
	if (!limited)
		limit_cnt = 0;
	else if (limit_cnt < 255)
		limit_cnt++;
	if (limit_cnt == exp[EXP_LIMIT_FRAMES])
		stable = 1;
	stat[STAT_STABLE] = stable;
	stat[STAT_LIMIT_CNT] = limit_cnt;
	for (i = 0; i < 3; i++)
		reg[i] = set[i];
}

/* the mean, raised by up to (k - 1) times the pixels in the highlights */
static u32 ae_raise_mean(const u32 *hist, const u32 *par, u32 mean, u32 k)
{
	u32 th = par[AEP_HIGH_TH], add = 0, all, i;

	if (th < 255)
		th = th * 2 / 3;
	for (i = th; i < AE_HIST_BINS; i++) {
		u32 r = fix_point_div_32(16, (i - th) << 16, (AE_HIST_BINS - th) << 16);

		r = fix_point_mult2_32(16, r, r);
		r = fix_point_mult2_32(16, (k - 1) << 16, r);
		add += fix_point_mult2_32(5, hist[i] << 5, r >> 11) >> 5;
	}
	all = par[AEP_COLS] * par[AEP_ROWS] * par[AEP_H_SIZE] * par[AEP_V_SIZE];
	return (add + all) * mean / all;
}

void Tiziano_ae0_fpga(const struct ae_wmean_param *w, const struct ae_tune_param *t, u32 *const *limit)
{
	const u32 *s = t->scene_para;
	u32 mode = s[SCENE_MODE], scene = t->stat[STAT_SCENE];
	u32 wd = 0, ws = 0, high_cnt = 0, low_cnt = 0, i;
	struct ae_mean m;

	if (mode == 0) {
		wd = 1;
		ws = 1;
	} else if (mode == 1 || scene <= 2) {
		int n = mode == 1 ? 0 : 2 - scene;

		wd = s[SCENE_WEIGHTS + n * 2];
		ws = s[SCENE_WEIGHTS + n * 2 + 1];
	}
	ae0_weight_mean2(w, wd, ws, &m);

	for (i = s[SCENE_HIGH_BIN] + 1; i < AE_HIST_BINS; i++)
		high_cnt += w->hist[i];
	for (i = 0; i != s[SCENE_LOW_BIN]; i++)
		low_cnt += w->hist[i];
	if (mode == 1)
		m.mean = ae_raise_mean(w->hist, w->ae_parameter, m.mean,
				       clamp_t(u32, s[SCENE_WEIGHTS + 1], 1, 32));
	ae0_tune2(t, limit, &m, high_cnt, low_cnt);
}

/* ---- setting the results ---- */

/* The digital gain also makes up for what the sensor's steps of analog gain lose. */
void tisp_set_ae0_ag(const struct ae_tune_param *p, u32 *const *limit)
{
	const u32 *last = p->result;
	u32 *reg = p->reg, ag = reg[REG_AGAIN], dg = reg[REG_DGAIN];
	int q = p->pointpos[0];

	if (IspAeFlag[FLAG_AE0_FIRST] == 1 || last[REG_AGAIN] != ag || last[REG_DGAIN] != dg ||
	    tisp_ae_ctrls.manual) {
		if (tisp_ae_ctrls.manual) {
			ag = tisp_ae_ctrls.again;
			dg = fix_point_mult2_32(q, tisp_ae_ctrls.dgain, tisp_ae_ctrls.isp_dgain);
		}
		ag_new = tisp_set_sensor_analog_gain(ag);
		tisp_ae_ctrls.again = ag_new;
		dg_new = tisp_set_sensor_digital_gain(dg);
		tisp_ae_ctrls.dgain = dg_new;
		dg_new = fix_point_div_32(q, fix_point_mult2_32(q, ag, dg),
					  fix_point_mult2_32(q, ag_new, dg_new));
		if (tisp_ae_ctrls.isp_dgain_manual == 1)
			dg_new = tisp_ae_ctrls.isp_dgain;
		dg_new = min(dg_new, *limit[MAX_ISP_DGAIN]);
		IspAeFlag[FLAG_AE0_FIRST] = 0;
		tisp_ae_ctrls.isp_dgain = dg_new;
	}
	reg[REG_AGAIN] = ag_new;
	reg[REG_DGAIN] = dg_new;
}

void tisp_set_ae1_ag(const struct ae_tune_param *p, u32 *const *limit)
{
	const u32 *last = p->result;
	u32 *reg = p->reg, ag = reg[REG_AGAIN_SHORT], dg = reg[REG_DGAIN_SHORT];
	int q = p->pointpos[0];

	if (IspAeFlag[FLAG_AE1_FIRST] == 1 || last[REG_AGAIN_SHORT] != ag || last[REG_DGAIN_SHORT] != dg ||
	    tisp_ae_ctrls.freeze) {
		if (tisp_ae_ctrls.freeze) {
			ag = tisp_ae_ctrls.again_short;
			dg = fix_point_mult2_32(q, tisp_ae_ctrls.dgain_short, tisp_ae_ctrls.isp_dgain_short);
		}
		ag1_new = tisp_set_sensor_analog_gain_short(ag);
		tisp_ae_ctrls.again_short = ag1_new;
		tisp_ae_ctrls.dgain_short = GAIN_ONE;
		dg1_new = fix_point_div_32(q, fix_point_mult2_32(q, ag, dg),
					   fix_point_mult2_32(q, ag1_new, GAIN_ONE));
		dg1_new = min(dg1_new, *limit[LIMITS_SHORT + MAX_ISP_DGAIN]);
		IspAeFlag[FLAG_AE1_FIRST] = 0;
		tisp_ae_ctrls.isp_dgain_short = dg1_new;
	}
	reg[REG_AGAIN_SHORT] = ag1_new;
	reg[REG_DGAIN_SHORT] = dg1_new;
}

/* the short exposure's settings: a function of the long exposure only */
int tisp_ae1_expt(const struct ae_tune_param *p, u32 *const *limits)
{
	u32 *const *limit = limits + LIMITS_SHORT;
	int q = _AePointPos[0], i;
	u32 *reg = p->reg, one = 1 << q;
	const u32 *last = p->result;
	u32 max_it = *limit[MAX_IT], max_ag = *limit[MAX_AGAIN], max_dg = *limit[MAX_ISP_DGAIN];
	u32 it = *limit[MIN_IT], ag = *limit[MIN_AGAIN], dg = *limit[MIN_ISP_DGAIN];
	u32 ev, r, v;

	ev = fix_point_mult3_32(q, reg[REG_IT] << q, reg[REG_AGAIN], reg[REG_DGAIN]);
	for (i = 0; i < AE_NODES; i++) {
		v = ae1_ev_list[i];
		if (p->comp_param[COMP_ENABLE] == 1)
			v = v * p->comp_param[COMP_EV_AE1] >> 7;
		p->ae1_comp_ev_list[i] = v ? v : 1;
	}
	ev = tisp_ae_target(ev, p->comp_ev_list, p->ae1_comp_ev_list, q) << q;

	v = fix_point_mult3_32(q, last[REG_AGAIN_SHORT], last[REG_DGAIN_SHORT], last[REG_IT_SHORT] << q);
	if (ev == v && IspAeFlag[FLAG_FORCE] == 0 && IspAeFlag[FLAG_SPLIT_DONE] != 0) {
		it = last[REG_IT_SHORT];
		ag = last[REG_AGAIN_SHORT];
		dg = last[REG_DGAIN_SHORT];
		goto done;
	}
	IspAeFlag[FLAG_SPLIT_DONE] = 1;
	IspAeFlag[FLAG_FORCE] = 0;

	if (tisp_ae_ctrls.integration_time_short_manual == 0) {
		u32 min_it = it << q, t, g, d;

		v = fix_point_mult3_32(q, min_it, ag, dg);
		if (ev <= v)
			goto done;
		/* all relative to the least settings */
		r = fix_point_div_32(q, ev, v);
		t = fix_point_div_32(q, max_it << q, min_it);
		g = fix_point_div_32(q, max_ag, ag);
		d = fix_point_div_32(q, max_dg, dg);
		if (t >= r) {
			t = r >> q << q;
			g = fix_point_div_32(q, r, t);
			d = one;
		} else {
			v = fix_point_mult2_32(q, t, g);
			if (r <= v) {
				g = fix_point_div_32(q, r, t);
				d = one;
			} else if (r <= fix_point_mult3_32(q, t, g, d)) {
				d = fix_point_div_32(q, r, v);
			}
		}
		it = fix_point_mult2_32(q, t, min_it) >> q;
		ag = fix_point_mult2_32(q, g, ag);
		dg = fix_point_mult2_32(q, d, dg);
	} else if (tisp_ae_ctrls.integration_time_short_manual == 1) {
		if (it < tisp_ae_ctrls.integration_time_short)
			it = min(tisp_ae_ctrls.integration_time_short, max_it);
		tisp_ae_ctrls.integration_time_short = it;
		v = it << q;
		if (ev > fix_point_mult3_32(q, v, ag, dg)) {
			r = fix_point_div_32(q, ev, v);
			if (r > fix_point_mult2_32(q, max_ag, dg)) {
				dg = min(fix_point_div_32(q, ev, fix_point_mult2_32(q, v, max_ag)), max_dg);
				ag = max_ag;
			} else {
				ag = fix_point_div_32(q, ev, fix_point_mult2_32(q, v, dg));
			}
		}
	} else {
		it = 1;
		ag = GAIN_ONE;
		dg = GAIN_ONE;
	}
done:
	reg[REG_IT_SHORT] = it;
	reg[REG_AGAIN_SHORT] = ag;
	reg[REG_DGAIN_SHORT] = dg;
	return 0;
}

/* ---- limits ---- */

/*
 * The user's limit is taken, unless it is out of range: then he gets the old
 * one back. He may set it at any moment, so what was checked is what is taken.
 */
static void ae_update_limit(u32 *user, u32 *limit, u32 low, u32 high)
{
	u32 v = ACCESS_ONCE(*user);

	if (v < low || v > high)
		*user = *limit;
	else
		*limit = v;
}

/* the limits of now: the hardware's, or stricter ones that the user has set */
static void ae_use_info_limits(void)
{
	struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	const struct {
		u32 *to;
		enum ae_limit user;
		enum ae_info_limit info;
	} limits[] = {
		{ &c->max_integration_time,	MAX_IT,		INFO_MAX_IT },
		{ &c->max_again,		MAX_AGAIN,	INFO_MAX_AGAIN },
		{ &c->max_isp_dgain,		MAX_ISP_DGAIN,	INFO_MAX_ISP_DGAIN },
		{ &c->min_integration_time,	MIN_IT,		INFO_MIN_IT },
		{ &c->min_again,		MIN_AGAIN,	INFO_MIN_AGAIN },
		{ &c->min_isp_dgain,		MIN_ISP_DGAIN,	INFO_MIN_ISP_DGAIN },
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(limits); i++) {
		u32 v = ae_show_info->limit[limits[i].info], user = ae_exp_th[limits[i].user];

		if (ae_extra_at_list_wdr[limits[i].info] == 1)
			v = limits[i].user < MIN_IT ? min(v, user) : max(v, user);
		*limits[i].to = v;
	}
}

int tisp_ae0_ctrls_update(void)
{
	struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	u32 **l = IspAeExp, *info = ae_show_info->limit;

	ae_update_limit(&c->max_again, l[MAX_AGAIN], 0, tisp_math_exp2(sensor_ctrl.max_again, 16, 10));
	ae_update_limit(&c->max_dgain, l[MAX_DGAIN], 0, tisp_math_exp2(sensor_ctrl.max_dgain, 16, 10));
	ae_update_limit(&c->max_isp_dgain, l[MAX_ISP_DGAIN], 0, UINT_MAX);
	ae_update_limit(&c->min_integration_time, l[MIN_IT], sensor_ctrl.min_integration_time, UINT_MAX);
	ae_update_limit(&c->min_again, l[MIN_AGAIN], GAIN_ONE, UINT_MAX);
	ae_update_limit(&c->min_dgain, l[MIN_DGAIN], GAIN_ONE, UINT_MAX);
	ae_update_limit(&c->min_isp_dgain, l[MIN_ISP_DGAIN], 0, UINT_MAX);

	info[INFO_MIN_IT] = sensor_ctrl.min_integration_time;
	info[INFO_MIN_AGAIN] = GAIN_ONE;
	info[INFO_MIN_ISP_DGAIN] = GAIN_ONE;
	info[INFO_MAX_IT] = sensor_ctrl.max_integration_time;
	info[INFO_MAX_AGAIN] = tisp_math_exp2(sensor_ctrl.max_again, 16, 10);
	info[INFO_MAX_ISP_DGAIN] = ISP_DGAIN_MAX;
	ae_use_info_limits();
	return 0;
}

int tisp_ae1_ctrls_update(void)
{
	return 0;
}

static void ae_at_least(u32 *v, u32 min)
{
	if (*v < min)
		*v = min;
}

static void ae_at_most(u32 *v, u32 max)
{
	if (*v > max)
		*v = max;
}

/* the tuning file's limits, within the sensor's */
void tiziano_ae_init_exp_th(void)
{
	struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	u32 *l = ae_exp_th;
	int i;

	for (i = 0; i < LIMIT_NUM; i++)
		IspAeExp[i] = &l[i];

	ae_at_most(&l[MAX_IT], sensor_ctrl.max_integration_time);
	ae_at_most(&l[MAX_AGAIN], tisp_math_exp2(sensor_ctrl.max_again, 16, 10));
	ae_at_most(&l[MAX_DGAIN], tisp_math_exp2(sensor_ctrl.max_dgain, 16, 10));
	ae_at_least(&l[MIN_IT], sensor_ctrl.min_integration_time);
	ae_at_least(&l[MIN_AGAIN], GAIN_ONE);
	ae_at_least(&l[MIN_DGAIN], GAIN_ONE);
	c->max_integration_time = l[MAX_IT];
	c->max_again = l[MAX_AGAIN];
	c->max_dgain = l[MAX_DGAIN];
	c->max_isp_dgain = l[MAX_ISP_DGAIN];
	c->min_integration_time = l[MIN_IT];
	c->min_again = l[MIN_AGAIN];
	c->min_dgain = l[MIN_DGAIN];
	c->min_isp_dgain = l[MIN_ISP_DGAIN];

	l += LIMITS_SHORT;
	c->max_integration_time_short = l[MAX_IT];
	c->max_again_short = l[MAX_AGAIN];
	c->max_dgain_short = l[MAX_DGAIN];
	c->max_isp_dgain_short = l[MAX_ISP_DGAIN];
	c->min_integration_time_short = l[MIN_IT];
	c->min_again_short = l[MIN_AGAIN];
	c->min_dgain_short = l[MIN_DGAIN];
	c->min_isp_dgain_short = l[MIN_ISP_DGAIN];
}

int tisp_ae_g_min(int dev, u32 *min)
{
	if (!IspAeExp[MIN_IT])		/* before the first tiziano_ae_init(): was not checked */
		return -1;
	min[0] = *IspAeExp[MIN_IT];
	min[1] = *IspAeExp[MIN_AGAIN];
	return 0;
}

/* values out of range are ignored */
int tisp_ae_s_min(int dev, struct tisp_ae_min min)
{
	struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	u32 **l = IspAeExp;

	if (!l[MAX_IT])			/* before the first tiziano_ae_init(): was not checked */
		return -1;
	isp_printf(ISP_INFO_LEVEL, "ae it min is %d, min again is %d,min it short is %d, min again short is %d\n",
		   min.integration_time, min.again, min.integration_time_short, min.again_short);
	if (min.integration_time == 0 || min.integration_time > *l[MAX_IT])
		isp_printf(ISP_WARNING_LEVEL, "invaild min integration:min it set value is %d,max it is %d\n",
			   min.integration_time, *l[MAX_IT]);
	else
		c->min_integration_time = min.integration_time;
	if (min.again < GAIN_ONE || min.again > *l[MAX_AGAIN])
		isp_printf(ISP_WARNING_LEVEL, "invaild min Again:min ag set value is %d,max ag is %d\n",
			   min.again, *l[MAX_AGAIN]);
	else
		c->min_again = min.again;

	IspAeFlag[FLAG_SPLIT_DONE] = 0;
	return 0;
}

/* the limits come from the sensor and the tuning file only */
int tisp_ae_min_max_set(int dev, struct tisp_ae_ctrls ctrls)
{
	return 0;
}

/* gains in 1/32 of a doubling */
int tiziano_ae_s_max_again(int dev, u32 gain)
{
	if (gain > sensor_ctrl.max_again << 11) {
		isp_printf(ISP_WARNING_LEVEL, "%d not in range, max_again must between 0~%d\n", gain,
			   sensor_ctrl.max_again << 11);
		return -1;
	}
	tisp_ae_ctrls.max_again = tisp_math_exp2(gain, 5, 10);
	IspAeFlag[FLAG_SPLIT_DONE] = 0;
	return 0;
}

int tiziano_ae_s_max_isp_dgain(int dev, u32 gain)
{
	tisp_ae_ctrls.max_isp_dgain = tisp_math_exp2(gain, 5, 10);
	IspAeFlag[FLAG_SPLIT_DONE] = 0;
	return 0;
}

/* ---- a frame ---- */

/* shifts n values of a history up by one and puts v at its start; "fill": v everywhere */
static void ae_remember(u32 *history, int n, u32 v, int fill)
{
	for (; n > 0; n--)
		history[n] = fill ? v : history[n - 1];
	history[0] = v;
}

int tisp_ae0_process_impl(void)
{
	int q = _AePointPos[0], delay, fill;
	u32 mul[2] = { 1 << q, 1 << q }, regs[2], ev, gain;

	Tiziano_ae0_fpga(&IspAe0WmeanParam, &IspAeTuneParam, IspAeExp);
	if (ta_custom_en)
		return 0;

	if (tisp_set_sensor_integration_time(_ae_reg[REG_IT])) {
		isp_printf(ISP_WARNING_LEVEL, "sorry,set integration time 0 failed!\n");
		return -1;
	}
	tisp_set_ae0_ag(&IspAeTuneParam, IspAeExp);

	delay = ae_update_delay();
	fill = IspAeFlag[FLAG_AE0_CACHE] == 1;
	if (fill)
		IspAeFlag[FLAG_AE0_CACHE] = 0;
	ae_remember(ev0_cache, delay + 1,
		    fix_point_mult3_32(q, _ae_reg[REG_IT] << q, _ae_reg[REG_AGAIN], _ae_reg[REG_DGAIN]), fill);
	ae_remember(ad0_cache, delay + 1, fix_point_mult2_32(q, _ae_reg[REG_AGAIN], _ae_reg[REG_DGAIN]), fill);
	ae_remember(ag0_cache, delay, _ae_reg[REG_AGAIN], fill);
	ae_remember(dg0_cache, delay, _ae_reg[REG_DGAIN], fill);
	memcpy(_ae_result, _ae_reg, sizeof(_ae_result));

	/* the ISP's gain has to wait for the sensor's settings that it belongs to */
	JZ_Isp_Ae_Dg2reg(q, regs, dg0_cache[delay], mul);
	if (IspAeFlag[FLAG_WDR] <= 1) {
		u32 reg = IspAeFlag[FLAG_WDR] ? GB_DGAIN_LONG : GIB_DGAIN;

		system_reg_write_ae(3, reg, regs[0]);
		system_reg_write_ae(3, reg + 4, regs[1]);
	}

	/* tell the other modules */
	tisp_ae_g_scene_luma(&_ae_parameter[AEP_SCENE_LUMA]);
	ev = ev0_cache[delay + 1];
	ae_push_event(TISP_EVENT_EV, ev);
	ae_show_info->ev = ev;
	tisp_ae_ctrls.ev = ev;
	total_gain_new = ad0_cache[delay + 1] << 6;
	if (total_gain_new != total_gain_old || tisp_ae_ctrls.manual) {
		total_gain_old = total_gain_new;
		gain = tisp_log2_fixed_to_fixed(total_gain_new, 16, 16);
		ae_push_event(TISP_EVENT_TGAIN, gain);
		tisp_ae_ctrls.tgain_db = gain;
		ae_show_info->tgain = gain;
	}
	again_new = ag0_cache[delay] << 6;
	if (again_new != again_old || tisp_ae_ctrls.manual) {
		again_old = again_new;
		gain = tisp_log2_fixed_to_fixed(again_new, 16, 16);
		ae_push_event(TISP_EVENT_AGAIN, gain);
		tisp_ae_ctrls.again_db = gain;
		ae_show_info->again = gain;
	}
	return 0;
}

int tisp_ae0_process(void)
{
	if (!ta_custom_en)
		tisp_ae0_ctrls_update();
	tisp_ae0_process_impl();
	if (ta_custom_en == 1)
		private_complete(&ae_algo_comp);
	return 0;
}

int tisp_ae1_process_impl(void)
{
	int q = _AePointPos[0], delay, fill;
	u32 mul[2] = { 1 << q, 1 << q }, regs[2];

	Tiziano_ae1_fpga(&IspAe1WmeanParam);
	tisp_ae1_expt(&IspAeTuneParam, IspAeExp);
	if (tisp_set_sensor_integration_time_short(_ae_reg[REG_IT_SHORT])) {
		isp_printf(ISP_WARNING_LEVEL, "sorry,set integration time 1 failed!\n");
		return -1;
	}
	tisp_set_ae1_ag(&IspAeTuneParam, IspAeExp);

	delay = ae_update_delay();
	fill = IspAeFlag[FLAG_AE1_CACHE] == 1;
	if (fill)
		IspAeFlag[FLAG_AE1_CACHE] = 0;
	ae_remember(ev1_cache, delay + 1,
		    fix_point_mult3_32(q, _ae_reg[REG_IT_SHORT] << q, _ae_reg[REG_AGAIN_SHORT],
				       _ae_reg[REG_DGAIN_SHORT]), fill);
	ae_remember(ad1_cache, delay + 1,
		    fix_point_mult2_32(q, _ae_reg[REG_AGAIN_SHORT], _ae_reg[REG_DGAIN_SHORT]), fill);
	ae_remember(ag1_cache, delay, _ae_reg[REG_AGAIN_SHORT], fill);
	ae_remember(dg1_cache, delay, _ae_reg[REG_DGAIN_SHORT], fill);

	JZ_Isp_Ae_Dg2reg(q, regs, dg1_cache[delay], mul);
	system_reg_write_ae(3, GB_DGAIN_SHORT, regs[0]);
	system_reg_write_ae(3, GB_DGAIN_SHORT + 4, regs[1]);
	return 0;
}

/* nobody calls it; it does the same as for AE0 in the original firmware */
int tisp_ae1_process(void)
{
	tisp_ae0_process_impl();
	return 0;
}

/* ---- set-up ---- */

int tiziano_ae_params_refresh(void)
{
	u32 *p = _ae_parameter, result[REG_NUM], stat[STAT_NUM], wm_q[AE_HISTORY];
	u32 i;

	/* AE goes on from its last state when only the day/night set changes */
	memcpy(result, _ae_result, sizeof(result));
	memcpy(stat, _ae_stat, sizeof(stat));
	memcpy(wm_q, _ae_wm_q, sizeof(wm_q));
	tisp_params_load(ae_params, ARRAY_SIZE(ae_params), tparams.cur.ae_parameter);
	if (IspAeFlag[FLAG_REFRESHED]) {
		memcpy(_ae_result, result, sizeof(result));
		memcpy(_ae_stat, stat, sizeof(stat));
		memcpy(_ae_wm_q, wm_q, sizeof(wm_q));
	}
	IspAeFlag[FLAG_REFRESHED] = 0;

	/* the zones fill the image, which is counted in 2 x 2 pixels */
	for (i = 0; i < min_t(u32, p[AEP_COLS], AE_MAX_NODES); i++)
		p[AEP_H_SIZE + i] = sensor_info.width / 2 / p[AEP_COLS];
	for (i = 0; i < min_t(u32, p[AEP_ROWS], AE_MAX_NODES); i++)
		p[AEP_V_SIZE + i] = sensor_info.height / 2 / p[AEP_ROWS];
	return 0;
}

/* tells the algorithm where its data are */
void tiziano_ae_para_addr(void)
{
	struct ae_wmean_param *w = &IspAe0WmeanParam;
	struct ae_tune_param *t = &IspAeTuneParam;
	int wdr = IspAeFlag[FLAG_WDR] != 0;

	w->dark = IspAeStatic.ae0.dark;
	w->medium = IspAeStatic.ae0.medium;
	w->bright = IspAeStatic.ae0.bright;
	w->ir = IspAeStatic.ae0.ir;
	w->dark_cnt = IspAeStatic.ae0.dark_cnt;
	w->bright_cnt = IspAeStatic.ae0.bright_cnt;
	w->hist = IspAeStatic.ae0.hist;
	w->zone = IspAeStatic.ae0_zone;
	w->zone_last = IspAeStatic.ae0_zone_last;
	w->ae_parameter = _ae_parameter;
	w->zone_weight = _ae_zone_weight;
	w->exp_parameter = _exp_parameter;
	w->stat = _ae_stat;
	w->roui_weight = _scene_roui_weight;
	w->roi_weight = _scene_roi_weight;
	w->log2_lut = _log2_lut;
	w->weight_lut = _weight_lut;
	w->pointpos = _AePointPos;

	IspAe1WmeanParam = IspAe0WmeanParam;
	w = &IspAe1WmeanParam;
	w->dark = IspAeStatic.ae1.dark;
	w->medium = IspAeStatic.ae1.medium;
	w->bright = IspAeStatic.ae1.bright;
	w->ir = NULL;
	w->dark_cnt = IspAeStatic.ae1.dark_cnt;
	w->bright_cnt = IspAeStatic.ae1.bright_cnt;
	w->hist = IspAeStatic.ae1.hist;
	w->zone = IspAeStatic.ae1_zone;
	w->zone_last = IspAeStatic.ae1_zone_last;

	t->exp_parameter = _exp_parameter;
	t->ae_parameter = _ae_parameter;
	t->ev_list = wdr ? ae0_ev_list_wdr : ae0_ev_list;
	t->lum_list = wdr ? _lum_list_wdr : _lum_list;
	t->at_list = wdr ? _at_list_wdr : _at_list;
	t->result = _ae_result;
	t->reg = _ae_reg;
	t->stat = _ae_stat;
	t->wm_q = _ae_wm_q;
	t->deflick_lut = _deflick_lut;
	t->deflicker_para = _deflicker_para;
	t->ev_step = ae_ev_step;
	t->scene_para = wdr ? _scene_para_wdr : _scene_para;
	t->scene_mode_th = wdr ? ae_scene_mode_th_wdr : ae_scene_mode_th;
	t->stable_tol = ae_stable_tol;
	t->pointpos = _AePointPos;
	t->ir_hist = IspAeStatic.ae0.ir_hist;
	t->nodes_num = &_nodes_num;
	t->comp_param = wdr ? ae_comp_param_wdr : ae_comp_param;
	t->comp_ev_list = ae_comp_ev_list;
	t->comp_at_list = ae_comp_at_list;
	t->extra_at_list = wdr ? ae_extra_at_list_wdr : ae_extra_at_list;
	t->ae1_comp_ev_list = ae1_comp_ev_list;
}

/*
 * Fills lut with the integration times of 1, 2, ... half periods of the
 * light, in lines, and *last with the index of the last one in a frame.
 * freq: of the mains, Hz; fps: numerator << 16 | denominator; vts, hts: the
 * sensor's lines and pixels per line.
 */
void tiziano_deflicker_expt(u32 freq, u32 fps, u32 vts, u32 hts, u32 *lut, u32 *last)
{
	u32 rate, n, i;

	_flicker_t[0] = freq;
	_flicker_t[1] = fps;
	_flicker_t[2] = vts;
	_flicker_t[3] = hts;

	rate = fix_point_div_32(16, fps & 0xffff0000, fps << 16);
	n = fix_point_div_32(16, freq << 17, rate) >> 16;
	n = clamp_t(u32, n, 1, AE_FLICKER_NODES);
	for (i = 0; i < n; i++)
		lut[i] = (fix_point_mult3_32(16, (i + 1) << 16, rate,
					     fix_point_div_32(16, vts << 16, freq << 17)) + 0x8000) >> 16;
	for (; i < AE_FLICKER_NODES; i++)
		lut[i] = lut[n - 1];
	*last = n - 1;
	IspAeFlag[FLAG_FORCE] = 1;
}

void tiziano_deflicker_expt_tune(u32 freq, u32 fps, u32 vts, u32 hts)
{
	tiziano_deflicker_expt(freq, fps, vts, hts, _deflick_lut, &_nodes_num);
}

/* for the sensor's timing of now and the same mains */
static void ae_update_deflicker(void)
{
	tiziano_deflicker_expt(_flicker_t[0], sensor_info.fps, sensor_info.total_height,
			       sensor_info.total_width, _deflick_lut, &_nodes_num);
}

/* start anew: with the next frame everything is worked out and written again */
static void ae_restart(void)
{
	IspAeFlag[FLAG_AE0_FIRST] = 1;
	IspAeFlag[FLAG_AE1_FIRST] = 1;
	IspAeFlag[FLAG_RESTART] = 1;
	IspAeFlag[FLAG_RETARGET] = 1;
	IspAeFlag[FLAG_FORCE] = 1;
	IspAeFlag[FLAG_AE0_CACHE] = 1;
	IspAeFlag[FLAG_AE1_CACHE] = 1;
	IspAeFlag[FLAG_SPLIT_DONE] = 0;
}

static void ae_update_thresholds(void)
{
	tiziano_ae_set_hardware_param(0, _ae_parameter, 1);
	tiziano_ae_set_hardware_param(1, _ae_parameter, 1);
}

int tisp_ae_wdr_en(u32 en)
{
	ae_restart();
	IspAeFlag[FLAG_WDR] = en;
	ae_wdr_en = en;
	ae_update_deflicker();
	tiziano_ae_init_exp_th();
	tiziano_ae_para_addr();
	ae_update_thresholds();
	return 0;
}

int tiziano_ae_init(u32 height, u32 width, u32 min_integration_time, u32 unused,
		    u32 min_integration_time_short, u32 unused_short)
{
	static const u8 nodes[4] = { 13, 64, 144, 192 };
	const u32 *r = _ae_result;
	int wdr = IspAeFlag[FLAG_WDR];

	memset(&tisp_ae_hist, 0, sizeof(tisp_ae_hist));
	tisp_ae_hist.zone_hor = AE_MAX_NODES;
	tisp_ae_hist.zone_ver = AE_MAX_NODES;
	memcpy(tisp_ae_hist.hist_nodes, nodes, sizeof(nodes));
	memcpy(&tisp_ae_hist_last, &tisp_ae_hist, sizeof(tisp_ae_hist));
	ae_show_info = private_kmalloc(sizeof(*ae_show_info), GFP_KERNEL);
	if (!ae_show_info) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		return -ENOMEM;		/* the original went on */
	}
	memset(ae_show_info, 0, sizeof(*ae_show_info));
	memset(&tisp_ae_ctrls, 0, sizeof(tisp_ae_ctrls));
	memset(ae_ctrls, 0, sizeof(ae_ctrls));
	/* the modules start anew, for the lowest gain: the first one is a change for them */
	total_gain_old = 0;
	again_old = 0;
	ta_custom_ev = 0;
	ta_custom_tgain = 0;
	ta_custom_again = 0;
	tiziano_ae_params_refresh();
	tiziano_ae_init_exp_th();
	tiziano_ae_para_addr();
	*IspAeExp[MIN_IT] = min_integration_time;
	tiziano_ae_set_hardware_param(0, IspAe0WmeanParam.ae_parameter, 0);
	tiziano_ae_set_hardware_param(1, IspAe1WmeanParam.ae_parameter, 0);

	if (ta_custom_en == 1) {
		/* nobody else sets the tuning file's first exposure */
		if (tisp_set_sensor_integration_time(r[REG_IT]))
			goto failed;
		tisp_set_sensor_analog_gain(r[REG_AGAIN]);
		if (wdr == 0)
			ae_write_dgain(GIB_DGAIN, r[REG_DGAIN]);
		else if (wdr == 1)
			ae_write_dgain(GB_DGAIN_LONG, r[REG_DGAIN]);
		tisp_ae_ctrls.ev = fix_point_mult3_32(_AePointPos[0], r[REG_IT] << _AePointPos[0],
						      r[REG_AGAIN], r[REG_DGAIN]);
		if (wdr == 1) {
			if (tisp_set_sensor_integration_time_short(r[REG_IT_SHORT]))
				goto failed;
			tisp_set_sensor_analog_gain_short(r[REG_AGAIN_SHORT]);
			ae_write_dgain(GB_DGAIN_SHORT, r[REG_DGAIN_SHORT]);
		}
	}

	system_irq_func_set(0, AE0_HIST_IRQ, ae0_interrupt_hist);
	system_irq_func_set(0, AE0_STATIC_IRQ, ae0_interrupt_static);
	ae_update_deflicker();
	tisp_event_set_cb(0, TISP_EVENT_AE0, tisp_ae0_process);
	ae_comp_default = ae_comp_param[COMP_LUMA];
	return 0;

failed:
	isp_printf(ISP_ERROR_LEVEL, "sorry,set integration time 0 failed!\n");
	return -1;
}

int tiziano_ae_dn_params_refresh(void)
{
	ae_restart();
	IspAeFlag[FLAG_REFRESHED] = 1;
	tiziano_ae_params_refresh();
	ae_update_deflicker();
	tiziano_ae_init_exp_th();
	tiziano_ae_para_addr();
	ae_update_thresholds();
	ae_comp_default = ae_comp_param[COMP_LUMA];
	tisp_ae_s_comp(ae_comp_x);
	return 0;
}

int tisp_ae_trig(void)
{
	IspAeFlag[FLAG_RESTART] = 1;
	IspAeFlag[FLAG_RETARGET] = 1;
	IspAeFlag[FLAG_FORCE] = 1;
	IspAeFlag[FLAG_SPLIT_DONE] = 0;
	ae_update_thresholds();
	return 0;
}

/* the parameters, then the information for the tuning tool, with the settings and limits of now */
int tisp_ae_param_array_get(int dev, void *buf, int *size)
{
	const struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	int i;

	*size = 0;
	if (!ae_show_info)		/* the original did not look */
		return -1;
	ae_show_info->set[INFO_IT] = c->integration_time;
	ae_show_info->set[INFO_AGAIN] = c->again;
	ae_show_info->set[INFO_ISP_DGAIN] = c->isp_dgain;
	ae_exp_th[MAX_IT] = c->max_integration_time;
	ae_exp_th[MAX_AGAIN] = c->max_again;
	ae_exp_th[MAX_ISP_DGAIN] = c->max_isp_dgain;
	ae_exp_th[MIN_IT] = c->min_integration_time;
	ae_exp_th[MIN_AGAIN] = c->min_again;
	ae_exp_th[MIN_ISP_DGAIN] = c->min_isp_dgain;
	for (i = 0; i < AE_NODES; i++)
		if (ae_extra_at_list_wdr[i] != 1)
			ae_extra_at_list_wdr[i] = 0;

	tisp_params_store(ae_params, ARRAY_SIZE(ae_params), buf, size);
	memcpy(buf + *size, ae_show_info, sizeof(*ae_show_info));
	*size += sizeof(*ae_show_info);
	return 0;
}

/* leave the stable state and work out the settings again */
static void ae_retune(void)
{
	IspAeFlag[FLAG_RESTART] = 1;
	IspAeFlag[FLAG_RETARGET] = 1;
	IspAeFlag[FLAG_SPLIT_DONE] = 0;
}

int tisp_ae_param_array_set(int dev, void *buf)
{
	struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	const struct tisp_ae_info *info = ae_show_info;
	int i;

	if (!ae_show_info)		/* the original did not look */
		return -1;
	tisp_params_load(ae_params, ARRAY_SIZE(ae_params), buf);
	for (i = 0; i < ARRAY_SIZE(ae_params); i++)
		buf += ae_params[i].size;
	memcpy(ae_show_info, buf, sizeof(*ae_show_info));
	tiziano_deflicker_expt(_flicker_t[0], _flicker_t[1], _flicker_t[2], _flicker_t[3],
			       _deflick_lut, &_nodes_num);

	c->manual = info->manual;
	c->integration_time_manual = info->integration_time_manual;
	c->again_manual = info->again_manual;
	c->isp_dgain_manual = info->isp_dgain_manual;
	c->integration_time = info->set[INFO_IT];
	c->again = info->set[INFO_AGAIN];
	c->isp_dgain = info->set[INFO_ISP_DGAIN];
	ae_use_info_limits();
	ae_retune();
	ae_update_thresholds();
	return 0;
}

/* single parameters */
int tisp_api_ae_deflick_para_set(int dev, const void *para)
{
	memcpy(_deflicker_para, para, sizeof(_deflicker_para));
	ae_retune();
	return 0;
}

int tisp_api_ae_flick_t_set(int dev, const void *para)
{
	memcpy(_flicker_t, para, sizeof(_flicker_t));
	ae_retune();
	return 0;
}

int tisp_api_ae_scene_pare_set(int dev, const void *para)
{
	memcpy(_scene_para, para, sizeof(_scene_para));
	ae_retune();
	return 0;
}

int tisp_api_ae_roi_weight_set(int dev, const void *weight)
{
	memcpy(_scene_roi_weight, weight, sizeof(_scene_roi_weight));
	ae_retune();
	return 0;
}

int tisp_api_ae_roui_weight_set(int dev, const void *weight)
{
	memcpy(_scene_roui_weight, weight, sizeof(_scene_roui_weight));
	ae_retune();
	return 0;
}

int tisp_api_ae_zone_weight_set(int dev, const void *weight)
{
	memcpy(_ae_zone_weight, weight, sizeof(_ae_zone_weight));
	ae_retune();
	return 0;
}

/* AE also starts again when they are only read, as in the original firmware */
int tisp_api_ae_scene_pare_get(int dev, void *para, int *size)
{
	memcpy(para, _scene_para, sizeof(_scene_para));
	*size = sizeof(_scene_para);
	ae_retune();
	return 0;
}

int tisp_api_ae_roi_weight_get(int dev, void *weight, int *size)
{
	memcpy(weight, _scene_roi_weight, sizeof(_scene_roi_weight));
	*size = sizeof(_scene_roi_weight);
	ae_retune();
	return 0;
}

int tisp_api_ae_zone_weight_get(int dev, void *weight, int *size)
{
	memcpy(weight, _ae_zone_weight, sizeof(_ae_zone_weight));
	*size = sizeof(_ae_zone_weight);
	ae_retune();
	return 0;
}

/* ---- the user's settings ---- */

int tisp_ae_s_at_list(int dev, struct tisp_ae_at_list list)
{
	memcpy(_at_list, list.luma, sizeof(_at_list));
	ae_retune();
	return 0;
}

int tisp_ae_g_at_list(int dev, struct tisp_ae_at_list *list)
{
	memcpy(list->luma, _at_list, sizeof(_at_list));
	return 0;
}

void tiziano_ae_s_ev_start(int dev, u32 ev)
{
	ae_ev_init_strict = ev;
	ae_ev_init_en = 1;
}

int tisp_ae_state_get(int dev, struct tisp_ae_state *state)
{
	state->luma_target = _ae_stat[STAT_TARGET];
	state->stable = _ae_stat[STAT_STABLE] != 0;
	state->luma = _ae_stat[STAT_MEAN];
	return 0;
}

int tisp_ae_manual_get(int dev, struct tisp_ae_ctrls *ctrls)
{
	memcpy(ctrls, &tisp_ae_ctrls, sizeof(tisp_ae_ctrls));
	return 0;
}

static u32 ae_gain(u32 gain)
{
	return max_t(u32, gain, GAIN_ONE);
}

int tisp_ae_manual_set(int dev, struct tisp_ae_ctrls s)
{
	struct tisp_ae_ctrls *c = &tisp_ae_ctrls;

	c->manual = s.manual;
	if (s.manual) {
		c->again = ae_gain(s.again);
		c->isp_dgain = ae_gain(s.isp_dgain);
		c->dgain = ae_gain(s.dgain);
		c->integration_time = s.integration_time;
		isp_printf(ISP_INFO_LEVEL, "ae_manual is %d:it is %d,ag is %d,sensor dgain is %d,isp dgain is %d\n",
			   s.manual, s.integration_time, s.again, s.dgain, s.isp_dgain);
	} else {
		c->integration_time_manual = s.integration_time_manual;
		if (s.integration_time_manual) {
			c->integration_time = s.integration_time;
			isp_printf(ISP_INFO_LEVEL, "it_manual is %d:it is %d\n",
				   s.integration_time_manual, s.integration_time);
		}
		c->again_manual = s.again_manual;
		if (s.again_manual) {
			c->again = ae_gain(s.again);
			isp_printf(ISP_INFO_LEVEL, "ag_manual is %d:ag is %d\n", s.again_manual, s.again);
		}
		c->isp_dgain_manual = s.isp_dgain_manual;
		if (s.isp_dgain_manual) {
			c->isp_dgain = ae_gain(s.isp_dgain);
			isp_printf(ISP_INFO_LEVEL, "dg_manual is %d:isp dg is %d\n", s.isp_dgain_manual, s.isp_dgain);
		}
		c->dgain_manual = s.dgain_manual;
		if (s.dgain_manual) {
			c->dgain = ae_gain(s.dgain);
			isp_printf(ISP_INFO_LEVEL, "sdg_manual is %d:sensor dg is %d\n", s.dgain_manual, s.dgain);
		}
	}

	c->freeze = s.freeze;
	if (s.freeze) {
		c->again_short = ae_gain(s.again_short);
		c->isp_dgain_short = ae_gain(s.isp_dgain_short);
		c->dgain_short = ae_gain(s.dgain_short);
		c->integration_time_short = s.integration_time_short;
		isp_printf(ISP_INFO_LEVEL,
			   "short ae_manual is %d:it is %d,ag is %d,sensor dgain is %d,isp dgain is %d\n",
			   s.freeze, s.integration_time_short, s.again_short, s.dgain_short, s.isp_dgain_short);
	} else {
		c->integration_time_short_manual = s.integration_time_short_manual;
		if (s.integration_time_short_manual) {
			/* the firmware takes the time for a gain here: 1024 lines or more */
			c->integration_time_short = ae_gain(s.integration_time_short);
			isp_printf(ISP_INFO_LEVEL, "short it_manual is %d:it is %d\n",
				   s.integration_time_short_manual, s.integration_time_short);
		}
		c->again_short_manual = s.again_short_manual;
		if (s.again_short_manual) {
			c->again_short = ae_gain(s.again_short);
			isp_printf(ISP_INFO_LEVEL, "short ag_manual is %d:ag is %d\n",
				   s.again_short_manual, s.again_short);
		}
		c->isp_dgain_short_manual = s.isp_dgain_short_manual;
		if (s.isp_dgain_short_manual) {
			c->isp_dgain_short = ae_gain(s.isp_dgain_short);
			isp_printf(ISP_INFO_LEVEL, "short dg_manual is %d:isp dg is %d\n",
				   s.isp_dgain_short_manual, s.isp_dgain_short);
		}
		c->dgain_short_manual = s.dgain_short_manual;
		if (s.dgain_short_manual) {
			c->dgain_short = ae_gain(s.dgain_short);
			isp_printf(ISP_INFO_LEVEL, " short sdg_manual is %d:sensor dg is %d\n",
				   s.dgain_short_manual, s.dgain_short);
		}
	}
	IspAeFlag[FLAG_SPLIT_DONE] = 0;
	return 0;
}

/* exposure compensation, 0-255, 128 is none */
int tisp_ae_s_comp(u32 comp)
{
	comp &= 0xff;
	ae_comp_x = comp;
	ae_comp_param[COMP_ENABLE] = 1;
	if (comp <= 128)
		ae_comp_param[COMP_LUMA] = (int)(comp * ae_comp_default) / 128;
	else
		ae_comp_param[COMP_LUMA] = comp * 300 / 127 + ae_comp_default - 302;
	IspAeFlag[FLAG_RESTART] = 1;
	IspAeFlag[FLAG_RETARGET] = 1;
	ae_update_thresholds();
	return 0;
}

void tisp_ae_g_comp(int dev, u8 *comp)
{
	*comp = ae_comp_x;
}

int tisp_ae_get_antiflicker_step(int dev, u32 *step, u32 *num)
{
	if (_deflicker_para[FLICKER_ENABLE] != 1)
		return -1;
	*num = _nodes_num;
	memcpy(step, _deflick_lut, sizeof(_deflick_lut));
	return 0;
}

/* ---- AE in user space ---- */

void tisp_ae_deinit(void)
{
	if (ta_custom_en == 1)
		ta_custom_en = 0;
	if (ae_show_info) {
		private_kfree(ae_show_info);
		ae_show_info = NULL;
	}
}

/* turns it on or off, and tells it the settings of now */
void tisp_ae_algo_init(int en, struct tisp_ae_algo_init *a)
{
	const struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	struct tisp_ae_statis *h = private_kmalloc(sizeof(*h), GFP_KERNEL);
	int i;

	ta_custom_en = en;
	if (en == 1) {
		a->ver = 0;
		a->integration_time = c->integration_time;
		a->again = c->again;
		a->dgain = GAIN_ONE;
		a->isp_dgain = c->isp_dgain;
		a->integration_time_short = c->integration_time_short;
		a->again_short = c->again_short;
		a->dgain_short = GAIN_ONE;
		a->isp_dgain_short = c->isp_dgain_short;
		a->max_integration_time = c->max_integration_time;
		a->max_again = c->max_again;
		a->max_dgain = GAIN_ONE;
		a->max_isp_dgain = c->max_isp_dgain;
		a->max_integration_time_short = c->max_integration_time_short;
		a->max_again_short = c->max_again_short;
		a->max_dgain_short = GAIN_ONE;
		a->max_isp_dgain_short = c->max_isp_dgain_short;
		a->min_integration_time = c->min_integration_time;
		a->min_again = c->min_again;
		a->min_dgain = GAIN_ONE;
		a->min_isp_dgain = c->min_isp_dgain;
		a->min_integration_time_short = c->min_integration_time_short;
		a->min_again_short = c->min_again_short;
		a->min_dgain_short = GAIN_ONE;
		a->min_isp_dgain_short = c->min_isp_dgain_short;
	}
	if (en == 1 && h) {	/* the original did not look */
		tisp_ae_get_hist_custome(h);
		for (i = 0; i < 4; i++)
			a->hist_nodes[i] = h->hist_nodes[i];
		for (i = 0; i < 5; i++)
			a->hist_5bin[i] = h->hist_5bin[i];
		a->zone_hor = h->zone_hor;
		a->zone_ver = h->zone_ver;
	}
	private_kfree(h);
}

/* The sensor's gain and the rest that the ISP has to add for "want", which is in .10 */
static u32 ae_rest_gain(u32 again, u32 dgain, u32 isp_dgain, u32 real)
{
	u32 r = fix_point_div_32(10, fix_point_mult2_32(10, again, dgain), fix_point_mult2_32(10, real, GAIN_ONE));

	return fix_point_mult2_32(10, isp_dgain, r);
}

/* does what the user's algorithm wants */
void tisp_ae_algo_handle(const struct tisp_ae_algo_attr *a)
{
	struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	struct tisp_sensor_regs regs;
	u32 it, gain, real, dg, ev, tgain, log2;

	gain = a->again;
	it = sensor_ctrl.alloc_integration_time(a->integration_time, &regs);
	if (it != a->integration_time)
		gain = ae_adjust_gain(10, gain, a->integration_time, it);
	sensor_ctrl.set_integration_time(regs.integration_time, &regs);
	c->integration_time = it;
	real = log2_to_gain(sensor_ctrl.alloc_again(gain_to_log2(gain), &regs));
	sensor_ctrl.set_again(regs.again, &regs);
	c->dgain = GAIN_ONE;
	dg = ae_rest_gain(a->again, a->dgain, a->isp_dgain, real);
	ae_write_dgain(ae_wdr_en ? GB_DGAIN_LONG : GIB_DGAIN, dg);
	c->isp_dgain = dg;
	ev = fix_point_mult2_32(10, fix_point_mult3_32(10, it << 10, real, GAIN_ONE), dg);
	tgain = fix_point_mult3_32(10, real, GAIN_ONE, dg);

	if (ae_wdr_en == 1) {
		u32 real_short;

		gain = a->again_short;
		it = sensor_ctrl.alloc_integration_time_short(a->integration_time_short, &regs);
		if (it != a->integration_time_short)
			gain = ae_adjust_gain(10, gain, a->integration_time_short, it);
		sensor_ctrl.set_integration_time_short(regs.integration_time_short, &regs);
		c->integration_time_short = it;
		real_short = log2_to_gain(sensor_ctrl.alloc_again_short(gain_to_log2(gain), &regs));
		sensor_ctrl.set_again_short(regs.again_short, &regs);
		c->dgain_short = GAIN_ONE;
		dg = ae_rest_gain(a->again_short, a->dgain_short, a->isp_dgain_short, real_short);
		ae_write_dgain(GB_DGAIN_SHORT, dg);
		c->isp_dgain_short = dg;
	}

	if (ev != ta_custom_ev) {
		ae_push_event(TISP_EVENT_EV, ev);
		c->ev = ev;
		ta_custom_ev = ev;
	}
	if (tgain != ta_custom_tgain) {
		log2 = gain_to_log2(tgain);
		ae_push_event(TISP_EVENT_TGAIN, log2);
		c->tgain_db = log2;
		ta_custom_tgain = tgain;
	}
	if (real != ta_custom_again) {
		log2 = gain_to_log2(real);
		ae_push_event(TISP_EVENT_AGAIN, log2);
		c->again = real;
		c->again_db = log2;
		ta_custom_again = real;
	}
}
