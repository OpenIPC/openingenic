/*
 * T21 auto exposure
 *
 * The hardware splits the frame into up to 15 x 15 zones and counts in each
 * the dark, medium and bright pixels and their luma, and makes a histogram.
 * When it has a frame's histogram, tisp_ae_process() works out the mean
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
#include <linux/dma-mapping.h>
#include <linux/spinlock.h>
#include "include/txx-funcs.h"
#include "tiziano-3a.h"
#include "tiziano-ae.h"

/* registers */
#define AE_UPDATE		0x700	/* 1: take the new values */
#define AE_ZONE_CONFIG		0x704
#define AE_ZONE_H_SIZE		0x708	/* 4 registers */
#define AE_ZONE_V_SIZE		0x718	/* 4 registers */
#define AE_THRESHOLDS		0x728
#define AE_DMA_INDEX		0x750	/* the buffers written last: bits 0-1 histogram, 4-5 zones */
#define AE_LAST_REG		0x758
#define DGAIN_UPDATE		0x400
#define DGAIN			0x408	/* the ISP's digital gain, 2 registers with the four colours */

#define AE_STATIC_IRQ		16
#define AE_HIST_IRQ		17

/* interrupt results: both are "handled" to the caller */
#define AE_STATIC_DONE		1
#define AE_HIST_DONE		2

#define AE_STATIC_DMA_SIZE	0x1000
#define AE_HIST_DMA_SIZE	0x800
#define AE_ZONE_LAYOUT		0xf001f001	/* as in AE_ZONE_CONFIG: 15 x 15 zones */

#define AE_NODES		10	/* points of a curve */
#define AE_HISTORY		15	/* frames */
#define AE_FLICKER_NODES	120
#define AE_MAX_DELAY		8	/* frames between setting a gain and its effect */
#define GAIN_ONE		0x400

/* _ae_parameter: the zones, and the hardware's thresholds */
enum {
	AEP_HSTART, AEP_ROWS, AEP_VSTART, AEP_COLS,
	AEP_H_SIZE,
	AEP_V_SIZE = AEP_H_SIZE + AE_MAX_NODES,
	AEP_LOW_TH = AEP_V_SIZE + AE_MAX_NODES,	/* below it a pixel is dark */
	AEP_HIGH_TH,				/* above it a pixel is bright */
	AEP_CTRL2, AEP_CTRL3,
	AEP_NUM
};

/* _exp_parameter */
enum {
	EXP_MIN_IT,		/* lines at least, before the analog gain goes over 1 */
	EXP_LIMIT_FRAMES,	/* frames at the limit until AE counts as stable */
	EXP_MAX_IT, EXP_MAX_AGAIN, EXP_MAX_ISP_DGAIN,
	EXP_TUNE = 7,		/* 1: adaptive steps */
	EXP_TUNE_GAIN,		/* and how much */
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

/* _ae_result and _ae_reg: the settings of a frame */
enum { REG_UNUSED, REG_DGAIN, REG_IT, REG_AGAIN, REG_NUM };

/* _ae_stat: the control loop's state */
enum { STAT_TARGET, STAT_STABLE, STAT_MEAN, STAT_SCENE, STAT_LIMIT_CNT, STAT_NUM };

/* _deflicker_para */
enum { FLICKER_ENABLE, FLICKER_BELOW, FLICKER_BELOW_LUMA };

/* _flicker_t */
enum { FLICKER_FREQ, FLICKER_FPS, FLICKER_VTS, FLICKER_HTS, FLICKER_MIN_DGAIN = 5, FLICKER_NUM };

/* the 4th word is on if the infrared part is removed */
extern u32 tiziano_gib_config_line[];
#define GIB_DEIR_ON		3

/* ---- tuning parameters ---- */

u32 _ae_parameter[AEP_NUM] = {
	1, 15, 1, 15, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 36, 36, 36, 36, 36, 36,
	36, 36, 36, 36, 36, 36, 36, 36, 36, 30, 230, 1, 1,
};
u32 ae_switch_night_mode[4] = { 0, 0, 23250, 15000 };	/* only [0] is used: frames in the mean luma */
u32 _AePointPos[2] = { 10, 1024 };	/* fraction bits, 1.0 */
u32 _exp_parameter[EXP_NUM] = { 250, 10, 983, 31, 4095, 4, 6, 0, 20, 0, 0 };
u32 ae_ev_step[STEP_NUM] = { 9831, 3277, 262, 65536, 32768 };
u32 ae_stable_tol[TOL_NUM] = { 87163, 49152, 1, 1 };
u32 _ev_list[AE_NODES] = { 35, 200, 1200, 5500, 16000, 33450, 33450, 33450, 33450, 33450 };
u32 _lum_list[6] = { 10000, 2000, 1500, 800, 500, 100 };
u32 _at_list[AE_NODES] = { 75, 65, 55, 45, 40, 30, 30, 30, 30, 30 };
u32 _deflicker_para[3] = { 0, 1, 20 };
u32 _flicker_t[FLICKER_NUM] = { 247, 494, 741, 741, 741, 741 };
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
u32 _ae_result[REG_NUM] = { 1, 65536, 983, 65536 };
u32 _ae_stat[STAT_NUM] = { 66, 0, 128, 0, 0 };
u32 _ae_wm_q[AE_HISTORY] = {
	512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512, 512,
};

static const struct tisp_param ae_params[] = {
	TISP_PARAM(_ae_parameter),
	TISP_PARAM(ae_switch_night_mode),
	TISP_PARAM(_AePointPos),
	TISP_PARAM(_exp_parameter),
	TISP_PARAM(ae_ev_step),
	TISP_PARAM(ae_stable_tol),
	TISP_PARAM(_ev_list),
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
	/* the control loop's state */
	TISP_PARAM(_ae_result),
	TISP_PARAM(_ae_stat),
	TISP_PARAM(_ae_wm_q),
};
#define AE_STATE_PARAMS		3

/* ---- state ---- */

/* the hardware's statistics: sums of luma and pixel counts per zone */
u32 ae_array_d[AE_ZONES];
u32 ae_array_m[AE_ZONES];
u32 ae_array_s[AE_ZONES];
u32 ae_array_ir[AE_ZONES];
u32 ae_array_dc[AE_ZONES];
u32 ae_array_sc[AE_ZONES];
u32 ae_hist_array[AE_HIST_BINS];
u32 ae_hist_ir_array[AE_HIST_BINS];

/* the zones' mean luma, and a copy that is always complete */
static u32 y_zone[AE_ZONES];
static u32 y_zone_last[AE_ZONES];

/* integration times that are multiples of the light's period, and the last one's index */
u32 _deflick_lut[AE_FLICKER_NODES] = { 247 };
u32 _nodes_num = AE_FLICKER_NODES - 1;

struct ae_wmean_param IspAeWmeanParam;
struct ae_tune_param IspAeTuneParam;

static u32 ftune = 1;		/* the first frame with these settings: no smoothing, write all */
static u32 trig;		/* leave the stable state */
static u32 force_trig;		/* not to be stable for a frame */
static u32 trig_deflick;	/* do the split again although the exposure value is the same */
static u32 trig_cal = 1;	/* 0: also do it again */
static u32 ae_first;		/* the zones are set */
static u32 expt_first_frame = 1;	/* fill all of the history with the new settings */
u32 ae_dn_refresh_flag;		/* keep the state when the parameters are loaded again */

/* the least that a frame gets */
static u32 min_it = 1;
static u32 min_ag = GAIN_ONE;
static u32 min_dg = GAIN_ONE;

u32 _ae_reg[REG_NUM];		/* the new settings, _ae_result are the last ones */
u32 _ae_ev;
u32 ae_ev_init_en;		/* start from the user's exposure value */
u32 ae_ev_init_strict = 500;
u32 ae_compensation = 128;	/* the user's, 128 is 1.0 */
struct tisp_ae_ctrls tisp_ae_ctrls;
u32 ae_ctrls[4];

/* what was set in the last frames, the newest first; [EXP_DELAY] has taken effect */
static u32 ev_cache[10] = { [0 ... 8] = GAIN_ONE };
static u32 ad_cache[10] = { [0 ... 8] = GAIN_ONE };	/* analog * digital gain */
static u32 ag_cache[9] = { [0 ... 8] = GAIN_ONE };
static u32 dg_cache[9] = { [0 ... 8] = GAIN_ONE };
u32 ag_new = GAIN_ONE, dg_new = GAIN_ONE;

/* linear gains, .16, as the other modules were told them */
u32 total_gain_new, total_gain_old;
u32 again_new, again_old;

static struct tisp_ae_statis tisp_ae_hist;
static struct tisp_ae_statis tisp_ae_hist_last;	/* for the user */
static DEFINE_SPINLOCK(ae_hist_lock);
static DEFINE_SPINLOCK(ae_zone_lock);

static void ae_push_event(u32 id, u32 arg)
{
	struct tisp_event event = { .id = id, .arg = { arg } };

	tisp_event_push(&event);
}

/* ---- the sensor ---- */

int tisp_set_sensor_integration_time(u32 lines)
{
	if (tisp_ae_ctrls.manual == 0 && tisp_ae_ctrls.integration_time_manual == 0)
		tisp_ae_ctrls.integration_time = lines;
	sensor_ctrl.set_integration_time(tisp_ae_ctrls.integration_time, NULL);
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

u32 tisp_set_sensor_digital_gain(u32 gain)
{
	struct tisp_sensor_regs regs;
	u32 real = log2_to_gain(sensor_ctrl.alloc_dgain(gain_to_log2(gain), &regs));

	sensor_ctrl.set_dgain(regs.dgain, NULL);
	return real;
}

/* ---- registers ---- */

/* block 1: AE, 2: the digital gains, other: no update needed */
void system_reg_write_ae(int block, u32 reg, u32 value)
{
	if (block == 1)
		system_reg_write(AE_UPDATE, 1);
	else if (block == 2)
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

int tiziano_ae_set_hardware_param(void)
{
	const u32 *p = _ae_parameter;
	u32 high = p[AEP_HIGH_TH];
	int i;

	if (!ae_first) {
		ae_first = 1;
		system_reg_write(AE_ZONE_CONFIG, p[AEP_COLS] << 28 | p[AEP_VSTART] << 16 |
				 p[AEP_ROWS] << 12 | p[AEP_HSTART]);
		for (i = 0; i < 3; i++)
			system_reg_write(AE_ZONE_H_SIZE + i * 4, pack4(&p[AEP_H_SIZE + i * 4]));
		system_reg_write(AE_ZONE_H_SIZE + 12, pack3(&p[AEP_H_SIZE + 12]));
		for (i = 0; i < 3; i++)
			system_reg_write(AE_ZONE_V_SIZE + i * 4, pack4(&p[AEP_V_SIZE + i * 4]));
		system_reg_write(AE_ZONE_V_SIZE + 12, pack3(&p[AEP_V_SIZE + 12]));
	}
	if (high < 255)
		high = high * 2 / 3;
	system_reg_write_ae(1, AE_THRESHOLDS, p[AEP_CTRL3] << 20 | p[AEP_CTRL2] << 16 |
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

/* ---- debugging ---- */

/* print the zones' sums of luma */
void printf_func(void)
{
	static const char *const names[] = { "d", "m", "s" };
	static const u32 *const arrays[] = { ae_array_d, ae_array_m, ae_array_s };
	static u32 mm;
	int i, x, y;

	if (mm++ >= 34999)
		return;
	isp_printf(ISP_ERROR_LEVEL, "mm %d\n", mm);
	for (i = 0; i < ARRAY_SIZE(arrays); i++) {
		const u32 *p = arrays[i];

		isp_printf(ISP_ERROR_LEVEL, "%s\n", names[i]);
		for (y = 0; y < AE_MAX_NODES; y++) {
			for (x = 0; x < AE_MAX_NODES; x++)
				isp_printf(ISP_ERROR_LEVEL, "%d ", *p++);
			isp_printf(ISP_ERROR_LEVEL, "\n");
		}
		isp_printf(ISP_ERROR_LEVEL, "\n");
	}
}

void tiziano_ae_dump(void)
{
	u32 reg;

	isp_printf(ISP_ERROR_LEVEL, "-----ae regs dump-----\n");
	for (reg = AE_ZONE_CONFIG; reg <= AE_LAST_REG; reg += 4)
		isp_printf(ISP_ERROR_LEVEL, "0x%x: 0x%xx\n", reg, system_reg_read(reg));
}

/* ---- statistics ---- */

/* unpacks the zones; four words for each */
void tisp_ae_get_statistics(const u32 *p, u32 layout)
{
	u32 rows = layout >> 12 & 0xf, cols = layout >> 28, x, y;

	for (y = 0; y < rows; y++) {
		for (x = 0; x < cols; x++, p += 4) {
			u32 i = y * AE_MAX_NODES + x;

			ae_array_d[i] = p[0] & 0x1fffff;
			ae_array_m[i] = (p[1] & 0x3ff) << 11 | p[0] >> 21;
			ae_array_s[i] = p[1] >> 10 & 0x1fffff;
			ae_array_dc[i] = (p[2] & 0xfff) << 1 | p[1] >> 31;
			ae_array_sc[i] = p[2] >> 12 & 0x1fff;
			ae_array_ir[i] = p[2] >> 25;
		}
	}
}

int ae_interrupt_static(void)
{
	void *buf = tispinfo.ae.vaddr +
		    (system_reg_read(AE_DMA_INDEX) >> 4 & 3) * AE_STATIC_DMA_SIZE;

	dma_cache_sync(NULL, buf, AE_STATIC_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae_get_statistics(buf, AE_ZONE_LAYOUT);
	if (trig == 1) {
		_ae_stat[STAT_STABLE] = 0;
		trig = 0;
	}
	return AE_STATIC_DONE;
}

static void ae_unpack_hist(u32 *hist, const u32 *p)
{
	int i;

	for (i = 0; i < AE_HIST_BINS; i++)
		hist[i] = p[i] & 0xfffff;
}

/*
 * Takes the histogram and the one of the infrared pixels, and works out the
 * user's: five ranges between four borders, with a sum of 65535.
 */
void tisp_ae_get_hist(const u32 *p, int get_hist, int get_ir)
{
	struct tisp_ae_statis *h = &tisp_ae_hist;
	unsigned long flags;
	u32 *bin = h->hist_5bin, total;
	int i, n;

	if (get_hist == 1) {
		ae_unpack_hist(ae_hist_array, p);
		p += AE_HIST_BINS;
	}
	if (get_ir == 1)
		ae_unpack_hist(ae_hist_ir_array, p);

	memcpy(h->hist, ae_hist_array, sizeof(h->hist));
	private_spin_lock_irqsave(&ae_hist_lock, flags);
	memcpy(h->hist_nodes, tisp_ae_hist_last.hist_nodes, sizeof(h->hist_nodes));
	private_spin_unlock_irqrestore(&ae_hist_lock, flags);

	/* a range that starts after its end is empty; the borders are the user's and were not checked */
	for (n = 0; n < 5; n++) {
		u32 first = n ? h->hist_nodes[n - 1] : 0;
		u32 end = n < 4 ? min_t(u32, h->hist_nodes[n], AE_HIST_BINS) : AE_HIST_BINS;

		bin[n] = 0;
		for (; first < end; first++)
			bin[n] += ae_hist_array[first];
	}

	total = bin[0] + bin[1] + bin[2] + bin[3] + bin[4];
	if (total == 0) {
		bin[0] = 0xffff;
	} else {
		for (i = 1; i < 5; i++)
			bin[i] = fix_point_div(0, fix_point_mult2(0, bin[i], 0xffff), total);
		bin[0] = 0xffff - bin[1] - bin[2] - bin[3] - bin[4];
	}

	private_spin_lock_irqsave(&ae_hist_lock, flags);
	memcpy(tisp_ae_hist_last.hist, h->hist, sizeof(h->hist));
	memcpy(tisp_ae_hist_last.hist_5bin, h->hist_5bin, sizeof(h->hist_5bin));
	private_spin_unlock_irqrestore(&ae_hist_lock, flags);
}

int ae_interrupt_hist(void)
{
	void *buf = tispinfo.ae_hist.vaddr +
		    (system_reg_read(AE_DMA_INDEX) & 3) * AE_HIST_DMA_SIZE;

	dma_cache_sync(NULL, buf, AE_HIST_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae_get_hist(buf, 1, 1);
	ae_push_event(TISP_EVENT_AE, 0);
	return AE_HIST_DONE;
}

int tisp_ae_get_hist_custome(struct tisp_ae_statis *hist)
{
	unsigned long flags;

	private_spin_lock_irqsave(&ae_hist_lock, flags);
	memcpy(hist, &tisp_ae_hist_last, sizeof(tisp_ae_hist_last));
	private_spin_unlock_irqrestore(&ae_hist_lock, flags);
	return 0;
}

/* only the borders of the ranges can be set */
int tisp_ae_set_hist_custome(struct tisp_ae_statis hist)
{
	unsigned long flags;

	private_spin_lock_irqsave(&ae_hist_lock, flags);
	memcpy(tisp_ae_hist_last.hist_nodes, hist.hist_nodes, sizeof(hist.hist_nodes));
	private_spin_unlock_irqrestore(&ae_hist_lock, flags);
	return 0;
}

int tisp_ae_get_y_zone(void *buf)
{
	unsigned long flags;

	private_spin_lock_irqsave(&ae_zone_lock, flags);
	memcpy(buf, y_zone_last, sizeof(y_zone_last));
	private_spin_unlock_irqrestore(&ae_zone_lock, flags);
	return 0;
}

void tisp_ae_get_luma(u8 *luma)
{
	u32 sum = 0;
	int i;

	for (i = 0; i < AE_HIST_BINS; i++)
		sum += i * tisp_ae_hist.hist[i];
	*luma = sum / (sensor_info.height * sensor_info.width / 4);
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

/* the results of ae_weight_mean2() */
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
void ae_weight_mean2(const struct ae_wmean_param *p, u32 wd, u32 ws, struct ae_mean *m)
{
	const u32 *par = p->ae_parameter;
	int rows = par[AEP_ROWS], cols = par[AEP_COLS], q = p->pointpos[0];
	u32 low = par[AEP_LOW_TH], high = par[AEP_HIGH_TH];
	u32 roi_sum = 0, roi_cnt = 0, roui_sum = 0, roui_cnt = 0;
	u32 sum = 0, cnt = 0, bright_cnt = 0, dark_cnt = 0, all_cnt = 0;
	unsigned long flags;
	int x, y, i = 0;

	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++, i++) {
			u32 pixels = par[AEP_V_SIZE + y] * par[AEP_H_SIZE + x];
			u32 luma = p->dark[i] + p->medium[i] + p->bright[i];
			u32 medium = pixels - p->bright_cnt[i] - p->dark_cnt[i];
			u32 bright = p->bright_cnt[i] * ws, dark = p->dark_cnt[i] * wd;
			u32 all = bright + dark + medium, w = 1;

			y_zone[y * AE_MAX_NODES + x] = luma / pixels;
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

	private_spin_lock_irqsave(&ae_zone_lock, flags);
	memcpy(y_zone_last, y_zone, sizeof(y_zone_last));
	private_spin_unlock_irqrestore(&ae_zone_lock, flags);

	m->roi_mean = roi_sum / roi_cnt;
	m->roui_mean = roui_sum / roui_cnt;
	m->mean = sum / cnt;
	if (m->mean == 0)
		m->mean = 1;
	m->ratio[0] = fix_point_div_32(q, bright_cnt << q, all_cnt << q);
	m->ratio[1] = fix_point_div_32(q, dark_cnt << q, all_cnt << q);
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

/* The share of infrared in the light, 0-255, makes the curves lower. */
static void ae_apply_ir(int q, const u32 *ir_hist, u32 *evs, u32 *lumas)
{
	const u32 *par = _ae_parameter;
	u32 ir = 0, r;
	int i;

	for (i = 0; i < AE_HIST_BINS; i++)
		ir += i * ir_hist[i];
	ir /= par[AEP_H_SIZE] * par[AEP_V_SIZE] * par[AEP_ROWS] * par[AEP_COLS];
	ir = min_t(u32, ir, 255);

	r = fix_point_div_32(q, (256 - (ir >> 1)) << q, 256 << q);
	for (i = 0; i < AE_NODES; i++) {
		evs[i] = fix_point_mult2_32(q, evs[i] << q, r) >> q;
		lumas[i] = fix_point_mult2_32(q, lumas[i] << q, r) >> q;
	}
	ae_push_event(TISP_EVENT_AE_IR, ir);
}

/* the user's exposure compensation */
static void ae_apply_comp(u32 comp, u32 *evs, u32 *lumas)
{
	int i;

	for (i = 0; i < AE_NODES; i++) {
		if (comp != 128) {
			evs[i] = comp * 2 * evs[i] >> 8;
			lumas[i] = comp * 2 * lumas[i] >> 8;
		}
		if (evs[i] == 0)
			evs[i] = 1;
		if (lumas[i] == 0)
			lumas[i] = 1;
	}
}

/*
 * Puts the frame's mean in the history. Returns the mean of the last *frames
 * frames, or while "fast" just this one's. *frames is corrected if need be.
 */
static u32 ae_smooth_mean(u32 *history, u32 *frames, u32 mean, int fast)
{
	u32 sum = 0, weights = 0;
	int i;

	for (i = 0; i < AE_HISTORY - 1; i++)
		history[i] = history[i + 1];
	history[AE_HISTORY - 1] = mean;

	if (!fast) {
		*frames = clamp_t(u32, *frames, 1, AE_HISTORY);
		for (i = AE_HISTORY - *frames; i < AE_HISTORY; i++) {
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
	u64 f;
	u32 v;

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
	return max(v, one);
}

/* Is it a bright (2), a dark (1) or a normal (0) scene? "scene" is the answer so far. */
static u32 ae_judge_scene(int q, const u32 *th, const u32 *s, const struct ae_mean *m,
			  u32 high_cnt, u32 low_cnt, int too_dark, u32 scene)
{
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

/*
 * Splits exposure value ev into time and gains. First comes the time, in
 * steps of the light's period if need be, then the analog, then the digital
 * gain. Returns 1 if the limits don't let it reach ev.
 */
static int ae_split_ev(int q, u32 ev, u32 target, const struct ae_tune_param *p, u32 *set)
{
	const u32 *lut = p->deflick_lut, *flicker = p->deflicker_para, *exp = p->exp_parameter;
	u32 one = 1 << q, least = min_it << q, nodes = *p->nodes_num;
	u32 max_it, max_ag, max_dg, first, e, it, ag = one, dg = one, r;
	int limited = 0, i;

	set[REG_IT] = min_it;
	set[REG_AGAIN] = min_ag;
	set[REG_DGAIN] = min_dg;
	r = fix_point_mult3_32(q, least, min_ag, min_dg);
	if (ev <= r)
		return 0;

	/* from here on everything is relative to the least time and gains */
	e = fix_point_div_32(q, ev, r);
	max_it = fix_point_div_32(q, exp[EXP_MAX_IT] << q, least);
	max_ag = fix_point_div_32(q, exp[EXP_MAX_AGAIN], min_ag);
	max_dg = fix_point_div_32(q, exp[EXP_MAX_ISP_DGAIN], min_dg);
	first = fix_point_div_32(q, lut[0] << q, least);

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
			if (e > fix_point_div_32(q, exp[EXP_MIN_IT] << q, least))
				ag = fix_point_div_32(q, e, it);
		}
	} else if (flicker[FLICKER_ENABLE] == 1) {
		if (e < first) {
			/* less than one period: flicker, or too bright, or something between them */
			if (flicker[FLICKER_BELOW] == 0) {
				it = e >> q << q;
				ag = fix_point_div_32(q, e, it);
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
			while (fix_point_div_32(q, lut[nodes] << q, least) > (20 << q) + max_it) {
				if (--nodes == 0) {
					nodes = 1;
					break;
				}
			}
			for (i = 1; i <= nodes; i++)
				if (fix_point_div_32(q, lut[i] << q, least) > e)
					break;
			it = min(fix_point_div_32(q, lut[i - 1] << q, least), max_it);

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

	set[REG_IT] = fix_point_mult2_32(q, it, least) >> q;
	set[REG_AGAIN] = fix_point_mult2_32(q, ag, min_ag);
	set[REG_DGAIN] = fix_point_mult2_32(q, dg, min_dg);
	return limited;
}

/* the same with the user's time */
static int ae_split_ev_manual_it(int q, u32 ev, const u32 *exp, u32 *set)
{
	u32 max_ag = exp[EXP_MAX_AGAIN], it = min_it, r;

	if (it < tisp_ae_ctrls.integration_time)
		it = min(tisp_ae_ctrls.integration_time, exp[EXP_MAX_IT]);
	tisp_ae_ctrls.integration_time = it;
	set[REG_IT] = it;
	set[REG_AGAIN] = min_ag;
	set[REG_DGAIN] = min_dg;

	it <<= q;
	if (ev <= fix_point_mult3_32(q, it, min_ag, min_dg))
		return 0;
	r = fix_point_div_32(q, ev, it);
	if (r <= fix_point_mult2_32(q, max_ag, min_dg)) {
		set[REG_AGAIN] = fix_point_div_32(q, r, min_dg);
		return 0;
	}
	r = fix_point_div_32(q, r, max_ag);
	set[REG_AGAIN] = max_ag;
	set[REG_DGAIN] = min(r, exp[EXP_MAX_ISP_DGAIN]);
	return 1;
}

/* The control loop: from the mean luma to the new settings in p->reg. */
void ae_tune2(const struct ae_tune_param *p, const u32 *scene_para, const struct ae_mean *m,
	      u32 high_cnt, u32 low_cnt)
{
	static u32 ftune_wmeans;
	const u32 *exp = p->exp_parameter, *last = p->result, *tol = p->stable_tol;
	u32 *stat = p->stat, *reg = p->reg;
	u32 evs[AE_NODES], lumas[AE_NODES], step[STEP_NUM], set[REG_NUM];
	int q = p->pointpos[0], limited = 0;
	u32 was_stable = stat[STAT_STABLE], stable;
	u32 target = stat[STAT_TARGET], scene = stat[STAT_SCENE], limit_cnt = stat[STAT_LIMIT_CNT];
	u32 mean, ev, new_ev, ratio, want;

	ev = fix_point_mult3_32(q, last[REG_AGAIN], last[REG_DGAIN], last[REG_IT] << q);
	min_dg = max_t(u32, _flicker_t[FLICKER_MIN_DGAIN], GAIN_ONE);
	memcpy(step, p->ev_step, sizeof(step));
	memcpy(evs, p->ev_list, sizeof(evs));
	memcpy(lumas, p->at_list, sizeof(lumas));
	if (tiziano_gib_config_line[GIB_DEIR_ON] == 1)
		ae_apply_ir(q, p->ir_hist, evs, lumas);
	ae_apply_comp(*p->compensation, evs, lumas);

	/* after a new start no smoothing until AE is stable */
	if (ftune == 1)
		ftune_wmeans = 1;
	if (was_stable == 1)
		ftune_wmeans = 0;
	mean = ae_smooth_mean(p->wm_q, &ae_switch_night_mode[0], m->mean, ftune_wmeans == 1);

	if (ftune == 1) {
		if (ae_ev_init_en == 1) {
			trig_cal = 0;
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
		target = 0;
	} else {
		if (was_stable == 1)
			stat[STAT_STABLE] = 0;
		stable = !(mean < target - tol[TOL_LUMA_BELOW] || mean > target + tol[TOL_LUMA_ABOVE]);
		if (stable) {
			stat[STAT_STABLE] = 1;
			stat[STAT_MEAN] = m->mean;
			stat[STAT_TARGET] = target;
		}
		if (!stable || force_trig == 1) {
			force_trig = 0;
			target = tisp_ae_target(want, evs, lumas, q);
			stat[STAT_TARGET] = target;
			if (exp[EXP_TUNE] == 1)
				tisp_ae_tune(m->ratio, &step[STEP_UP], &step[STEP_DOWN],
					     ftune_wmeans == 1 ? 1 : exp[EXP_TUNE_GAIN], q, 1 << q);
			new_ev = ae_step_ev(q, ev, mean, target, step);
		} else {
			target = 0;
		}
	}
	_ae_ev = new_ev;

	if (new_ev == ev && trig_deflick == 0 && trig_cal != 0 &&
	    tisp_ae_ctrls.integration_time_manual == 0) {
		trig_deflick = 0;
		memcpy(set, last, sizeof(set));
	} else {
		trig_deflick = 0;
		trig_cal = 1;
		if (tisp_ae_ctrls.integration_time_manual == 0)
			limited = ae_split_ev(q, new_ev, target, p, set);
		else if (tisp_ae_ctrls.integration_time_manual == 1)
			limited = ae_split_ev_manual_it(q, new_ev, exp, set);
		else
			memset(set, 0, sizeof(set));
	}

	if (stable == 0 && was_stable != 1)
		scene = ae_judge_scene(q, p->scene_mode_th, scene_para, m, high_cnt, low_cnt, mean < target,
				       scene);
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
	set[REG_UNUSED] = 0;
	memcpy(reg, set, sizeof(set));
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

void Tiziano_ae_fpga(const struct ae_wmean_param *w, const struct ae_tune_param *t,
		     const u32 *hist, const u32 *s)
{
	u32 mode = s[SCENE_MODE], scene = t->stat[STAT_SCENE];
	u32 low_bin = min_t(u32, s[SCENE_LOW_BIN], AE_HIST_BINS);	/* was not checked */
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
	ae_weight_mean2(w, wd, ws, &m);

	for (i = s[SCENE_HIGH_BIN]; i < AE_HIST_BINS; i++)
		high_cnt += hist[i];
	for (i = 0; i < low_bin; i++)
		low_cnt += hist[i];
	if (mode == 1)
		m.mean = ae_raise_mean(hist, w->ae_parameter, m.mean,
				       clamp_t(u32, s[SCENE_WEIGHTS + 1], 1, 32));
	ae_tune2(t, s, &m, high_cnt, low_cnt);
}

/* ---- setting the results ---- */

/* The digital gain also makes up for what the sensor's steps of analog gain lose. */
void tisp_set_ag_func(const struct ae_tune_param *p)
{
	const u32 *last = p->result;
	u32 *reg = p->reg, ag = reg[REG_AGAIN], dg = reg[REG_DGAIN];
	int q = p->pointpos[0];

	if (ftune == 1 || last[REG_AGAIN] != ag || last[REG_DGAIN] != dg || tisp_ae_ctrls.manual) {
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
		dg_new = min(dg_new, p->exp_parameter[EXP_MAX_ISP_DGAIN]);
		ftune = 0;
		tisp_ae_ctrls.isp_dgain = dg_new;
	}
	reg[REG_AGAIN] = ag_new;
	reg[REG_DGAIN] = dg_new;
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

/* the user's limits go into _exp_parameter, unless they are over the sensor's */
int tisp_ae_ctrls_update(void)
{
	struct tisp_ae_ctrls *c = &tisp_ae_ctrls;
	u32 *exp = _exp_parameter;

	ae_update_limit(&c->max_integration_time, &exp[EXP_MAX_IT], 0, sensor_ctrl.max_integration_time);
	ae_update_limit(&c->max_again, &exp[EXP_MAX_AGAIN], 0, tisp_math_exp2(sensor_ctrl.max_again, 16, 10));
	exp[EXP_MAX_ISP_DGAIN] = c->max_isp_dgain;
	return 0;
}

int tisp_ae_g_min(u32 *min)
{
	min[0] = min_it;
	min[1] = min_ag;
	return 0;
}

int tisp_ae_s_min(struct tisp_ae_min min)
{
	if (min.integration_time == 0 || min.again < GAIN_ONE) {
		isp_printf(ISP_ERROR_LEVEL, "invaild min integration or min sensor analog gain\n");
		return -1;
	}
	min_it = min.integration_time;
	min_ag = min.again;
	trig_cal = 0;
	return 0;
}

/* gains in 1/32 of a doubling */
int tiziano_ae_s_max_again(u32 gain)
{
	if (gain > sensor_ctrl.max_again << 11) {
		isp_printf(ISP_ERROR_LEVEL, "%d not in range, max_again must between 0~%d\n", gain,
			   sensor_ctrl.max_again << 11);
		return -1;
	}
	tisp_ae_ctrls.max_again = tisp_math_exp2(gain, 5, 10);
	return 0;
}

int tiziano_ae_s_max_isp_dgain(u32 gain)
{
	tisp_ae_ctrls.max_isp_dgain = tisp_math_exp2(gain, 5, 10);
	return 0;
}

/* ---- the user's settings ---- */

void tiziano_ae_s_ev_start(u32 ev)
{
	ae_ev_init_strict = ev;
	ae_ev_init_en = 1;
}

int tiziano_ae_compensation_set(u32 comp)
{
	ae_compensation = comp;
	trig = 1;
	force_trig = 1;
	return 0;
}

int tisp_ae_manual_set(struct tisp_ae_ctrls ctrls)
{
	tisp_ae_ctrls.integration_time_manual = ctrls.integration_time_manual;
	tisp_ae_ctrls.integration_time = ctrls.integration_time;
	trig_cal = 0;
	return 0;
}

/* ---- a frame ---- */

static void ae_set_param_addr(void)
{
	IspAeWmeanParam = (struct ae_wmean_param) {
		.dark = ae_array_d,
		.medium = ae_array_m,
		.bright = ae_array_s,
		.ir = ae_array_ir,
		.dark_cnt = ae_array_dc,
		.bright_cnt = ae_array_sc,
		.ae_parameter = _ae_parameter,
		.zone_weight = _ae_zone_weight,
		.exp_parameter = _exp_parameter,
		.stat = _ae_stat,
		.roui_weight = _scene_roui_weight,
		.roi_weight = _scene_roi_weight,
		.log2_lut = _log2_lut,
		.weight_lut = _weight_lut,
		.pointpos = _AePointPos,
	};
	IspAeTuneParam = (struct ae_tune_param) {
		.exp_parameter = _exp_parameter,
		.ev_list = _ev_list,
		.lum_list = _lum_list,
		.at_list = _at_list,
		.result = _ae_result,
		.reg = _ae_reg,
		.stat = _ae_stat,
		.wm_q = _ae_wm_q,
		.deflick_lut = _deflick_lut,
		.deflicker_para = _deflicker_para,
		.ev_step = ae_ev_step,
		.scene_mode_th = ae_scene_mode_th,
		.stable_tol = ae_stable_tol,
		.pointpos = _AePointPos,
		.ir_hist = ae_hist_ir_array,
		.nodes_num = &_nodes_num,
		.compensation = &ae_compensation,
	};
}

/* shifts n values of a history up by one and puts v at its start; "fill": v everywhere */
static void ae_remember(u32 *history, int n, u32 v, int fill)
{
	for (; n > 0; n--)
		history[n] = fill ? v : history[n - 1];
	history[0] = v;
}

int tisp_ae_process_impl(void)
{
	int q = _AePointPos[0], delay, fill;
	u32 mul[2] = { 1 << q, 1 << q }, regs[2], ev, gain;

	ae_set_param_addr();
	Tiziano_ae_fpga(&IspAeWmeanParam, &IspAeTuneParam, ae_hist_array, _scene_para);
	tisp_set_ag_func(&IspAeTuneParam);
	tisp_set_sensor_integration_time(_ae_reg[REG_IT]);

	/* the frames until this setting takes effect; the histories are no longer than that */
	delay = min_t(u32, _exp_parameter[EXP_DELAY], AE_MAX_DELAY);
	fill = expt_first_frame == 1;
	if (fill)
		expt_first_frame = 0;
	ae_remember(ev_cache, delay + 1,
		    fix_point_mult3_32(q, _ae_reg[REG_IT] << q, _ae_reg[REG_AGAIN], _ae_reg[REG_DGAIN]), fill);
	ae_remember(ad_cache, delay + 1, fix_point_mult2_32(q, _ae_reg[REG_AGAIN], _ae_reg[REG_DGAIN]), fill);
	ae_remember(ag_cache, delay, _ae_reg[REG_AGAIN], fill);
	ae_remember(dg_cache, delay, _ae_reg[REG_DGAIN], fill);
	memcpy(_ae_result, _ae_reg, sizeof(_ae_result));

	/* the ISP's gain has to wait for the sensor's settings that it belongs to */
	JZ_Isp_Ae_Dg2reg(q, regs, dg_cache[delay], mul);
	system_reg_write_ae(2, DGAIN, regs[0]);
	system_reg_write_ae(2, DGAIN + 4, regs[1]);

	/* tell the other modules */
	ev = ev_cache[delay + 1];
	ae_push_event(TISP_EVENT_EV, ev);
	tisp_ae_ctrls.ev = ev;
	total_gain_new = ad_cache[delay + 1] << 6;
	if (total_gain_new != total_gain_old || tisp_ae_ctrls.manual) {
		total_gain_old = total_gain_new;
		gain = tisp_log2_fixed_to_fixed(total_gain_new, 16, 16);
		ae_push_event(TISP_EVENT_TGAIN, gain);
		tisp_ae_ctrls.tgain_db = gain;
	}
	again_new = ag_cache[delay] << 6;
	if (again_new != again_old || tisp_ae_ctrls.manual) {
		again_old = again_new;
		gain = tisp_log2_fixed_to_fixed(again_new, 16, 16);
		ae_push_event(TISP_EVENT_AGAIN, gain);
		tisp_ae_ctrls.again_db = gain;
	}
	return 0;
}

int tisp_ae_process(void)
{
	tisp_ae_ctrls_update();
	tisp_ae_process_impl();
	return 0;
}

/* ---- set-up ---- */

int tiziano_ae_params_refresh(void)
{
	int n = ARRAY_SIZE(ae_params);

	if (ae_dn_refresh_flag)
		n -= AE_STATE_PARAMS;
	tisp_params_load(ae_params, n, tparams.cur.ae_parameter);
	ae_dn_refresh_flag = 0;
	return 0;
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
	trig_deflick = 1;
}

void tiziano_deflicker_expt_tune(u32 freq, u32 fps, u32 vts, u32 hts)
{
	tiziano_deflicker_expt(freq, fps, vts, hts, _deflick_lut, &_nodes_num);
}

/* the zones' sizes; there are no more than AE_MAX_NODES each way */
static void ae_set_zone_size(u32 *size, u32 pixels, u32 zones)
{
	u32 i;

	for (i = 0; i < zones && i < AE_MAX_NODES; i++)
		size[i] = (pixels >> 1) / zones;
}

int tiziano_ae_init(u32 height, u32 width, u32 min_integration_time)
{
	static const u32 nodes[4] = { 13, 64, 144, 192 };
	const u32 *r = _ae_result;
	u32 *exp = _exp_parameter;
	int q;

	/* the original did this after the interrupts were on */
	private_spin_lock_init(&ae_hist_lock);
	private_spin_lock_init(&ae_zone_lock);

	ftune = 1;
	ae_first = 0;
	min_it = min_integration_time;
	memset(&tisp_ae_hist, 0, sizeof(tisp_ae_hist));
	tisp_ae_hist.zone_hor = AE_MAX_NODES;
	tisp_ae_hist.zone_ver = AE_MAX_NODES;
	memcpy(tisp_ae_hist.hist_nodes, nodes, sizeof(nodes));
	memcpy(&tisp_ae_hist_last, &tisp_ae_hist, sizeof(tisp_ae_hist));

	tiziano_ae_params_refresh();
	ae_set_zone_size(&_ae_parameter[AEP_H_SIZE], width, _ae_parameter[AEP_COLS]);
	ae_set_zone_size(&_ae_parameter[AEP_V_SIZE], height, _ae_parameter[AEP_ROWS]);
	tiziano_ae_set_hardware_param();

	/* the tuning file's first exposure */
	tisp_set_sensor_integration_time(r[REG_IT]);
	tisp_set_sensor_analog_gain(r[REG_AGAIN]);
	system_reg_write_ae(2, DGAIN, r[REG_DGAIN] << 16 | r[REG_DGAIN]);
	system_reg_write_ae(2, DGAIN + 4, r[REG_DGAIN] << 16 | r[REG_DGAIN]);

	system_irq_func_set(AE_HIST_IRQ, ae_interrupt_hist);
	system_irq_func_set(AE_STATIC_IRQ, ae_interrupt_static);

	memset(&tisp_ae_ctrls, 0, sizeof(tisp_ae_ctrls));
	memset(ae_ctrls, 0, sizeof(ae_ctrls));
	/* the modules start anew, for the lowest gain: the first one is a change for them */
	total_gain_old = 0;
	again_old = 0;
	q = _AePointPos[0];
	tisp_ae_ctrls.ev = fix_point_mult3_32(q, r[REG_IT] << q, r[REG_AGAIN], r[REG_DGAIN]);

	/* the tuning file's limits, no more than the sensor's; 0: just those */
	if (exp[EXP_MAX_IT] == 0 || exp[EXP_MAX_IT] > sensor_ctrl.max_integration_time)
		exp[EXP_MAX_IT] = sensor_ctrl.max_integration_time;
	tisp_ae_ctrls.max_integration_time = exp[EXP_MAX_IT];
	tisp_ae_ctrls.max_again = tisp_math_exp2(sensor_ctrl.max_again, 16, 10);
	if (exp[EXP_MAX_AGAIN] == 0 || exp[EXP_MAX_AGAIN] > tisp_ae_ctrls.max_again)
		exp[EXP_MAX_AGAIN] = tisp_ae_ctrls.max_again;
	tisp_ae_ctrls.max_again = exp[EXP_MAX_AGAIN];
	tisp_ae_ctrls.max_dgain = tisp_math_exp2(sensor_ctrl.max_dgain, 16, 10);
	tisp_ae_ctrls.max_isp_dgain = exp[EXP_MAX_ISP_DGAIN];

	tiziano_deflicker_expt_tune(_flicker_t[FLICKER_FREQ], _flicker_t[FLICKER_FPS],
				    _flicker_t[FLICKER_VTS], _flicker_t[FLICKER_HTS]);
	tisp_event_set_cb(TISP_EVENT_AE, tisp_ae_process);
	return 0;
}

int tiziano_ae_dn_params_refresh(void)
{
	ftune = 1;
	ae_dn_refresh_flag = 1;
	tiziano_ae_params_refresh();
	tisp_ae_ctrls.max_isp_dgain = _exp_parameter[EXP_MAX_ISP_DGAIN];
	tiziano_ae_set_hardware_param();
	return 0;
}

int tisp_ae_param_array_get(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(ae_params, ARRAY_SIZE(ae_params), TISP_ID_ae_parameter, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: ae not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	memcpy(buf, p->data, p->size);
	*size = p->size;
	return 0;
}

int tisp_ae_param_array_set(int id, void *buf, int *size)
{
	const struct tisp_param *p = tisp_param_find(ae_params, ARRAY_SIZE(ae_params), TISP_ID_ae_parameter, id);

	if (!p) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: ae not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}
	/* the state can't be set, which is no error */
	if (p < ae_params + ARRAY_SIZE(ae_params) - AE_STATE_PARAMS)
		memcpy(p->data, buf, p->size);
	if (p->data == _flicker_t)
		tiziano_deflicker_expt_tune(_flicker_t[FLICKER_FREQ], _flicker_t[FLICKER_FPS],
					    _flicker_t[FLICKER_VTS], _flicker_t[FLICKER_HTS]);
	if (*size != p->size) {
		isp_printf(ISP_ERROR_LEVEL, "%s,%d: param size error %d, want len = %d, recv len = %d\n",
			   __func__, __LINE__, id, p->size, *size);
		return -1;
	}
	trig = 1;
	force_trig = 1;
	tiziano_ae_set_hardware_param();
	return 0;
}
