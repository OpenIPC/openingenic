/*
 * T23 auto exposure for two sensors that share the ISP.
 *
 * The hardware splits the frame into up to 15 x 15 zones and counts in each
 * the dark, medium and bright pixels and their luma, and makes a histogram.
 * When it has a frame's zones, tisp_ae_calc_process() works out the mean
 * luma, the exposure value (integration time * gain) that would bring the
 * mean to its target, and which part of it are lines, analog and digital
 * gain. The ISP's registers are written by tisp_ae_all_reg_cfg(), before
 * each picture of the sensor.
 *
 * There is a second path for the short exposure of a WDR sensor; nothing
 * turns it on.
 *
 * Unless told otherwise, gains and exposure values are fixed point numbers
 * with exp_ctrl[CTRL_POINT] = 10 fraction bits; "q" is this number. Where
 * they are 32 bits wide, the arithmetic is modulo 2^32.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/stddef.h>
#include <asm/div64.h>
#include "tiziano-3a.h"
#include "tiziano-ae.h"

/* registers */
#define AE_ZONE_CONFIG		0xa004
#define AE_ZONE_H_SIZE		0xa008	/* 4 registers */
#define AE_ZONE_V_SIZE		0xa018	/* 4 registers */
#define AE_THRESHOLDS		0xa028
#define AE_STATIC_ADDR		0xa02c	/* 4 registers */
#define AE_HIST_ADDR		0xa03c	/* 4 registers */
#define AE_DMA_CONTROL		0xa04c
#define AE_DMA_INDEX		0xa050	/* the buffers written last: bits 0-1 histogram, 4-5 zones */
/* the ISP's digital gain, 2 registers with the four colours */
#define GB_DGAIN_SHORT		0x1000
#define GIB_DGAIN		0x1030
#define DGAIN_UPDATE		0x1070

#define AE_STATIC_IRQ		26
#define AE_HIST_IRQ		27

/* interrupt results: both are "handled" to the caller */
#define AE_STATIC_DONE		1
#define AE_HIST_DONE		2

#define AE_DMA_BUFS		4
#define AE_STATIC_DMA_SIZE	0x1000
#define AE_HIST_DMA_SIZE	0x800
#define AE_DMA_CONTROL_MODE	0x10010000	/* and the numbers of buffers - 1, for bits as in AE_DMA_INDEX */
#define AE_ZONE_LAYOUT		0xf001f001	/* as in AE_ZONE_CONFIG: 15 x 15 zones */

#define AE_NODES		10	/* points of a curve */
#define AE_SHORT_NODES		15
#define AE_FLICKER_NODES	120
#define AE_MAX_DELAY		8	/* frames between setting a gain and its effect */
#define GAIN_ONE		0x400
#define ISP_DGAIN_MAX		0x7fff

/* ae_parameter: the zones, and the hardware's thresholds */
enum {
	AEP_VSTART, AEP_ROWS, AEP_HSTART, AEP_COLS,
	AEP_TH_FREQ_LOW, AEP_TH_FREQ_HIGH,
	AEP_LOW_TH = 34,	/* below it a pixel is dark */
	AEP_HIGH_TH,		/* above it a pixel is bright */
	AEP_NUM = 42
};

/* exp_parameter */
enum {
	EXP_LIMIT_FRAMES = 1,	/* frames at the limit until AE counts as stable */
	EXP_TUNE_DEFLICKER = 7,	/* adaptive steps: with and without anti-flicker */
	EXP_TUNE,
	EXP_ROI_TREND,		/* weigh the zones by their contrast */
	EXP_DELAY,		/* frames until a setting takes effect */
	EXP_NUM
};

/* ev_step: how far the exposure value goes in a frame */
enum { STEP_DOWN, STEP_UP, STEP_MIN, STEP_UP_TH, STEP_DOWN_TH, STEP_NUM };

/* stable_tol: when to leave (limits of target / mean) and to enter (luma) the stable state */
enum { TOL_RATIO_HIGH, TOL_RATIO_LOW, TOL_LUMA_BELOW, TOL_LUMA_ABOVE, TOL_NUM };

/* scene_para */
enum {
	SCENE_MODE,		/* 0: plain mean, 1: raised by the highlights, other: by the scene */
	SCENE_HIGH_BIN, SCENE_HIGH_CNT,
	SCENE_LOW_BIN, SCENE_LOW_CNT,
	SCENE_WEIGHTS,		/* of dark and bright pixels, for the scenes 2, 1 and 0 */
	SCENE_NUM = SCENE_WEIGHTS + 6
};

/* comp_param: the user's correction of the curves, 128 is 1.0 */
enum { COMP_ENABLE, COMP_EV, COMP_LUMA, COMP_EV_SHORT, COMP_NUM = 6 };

/* deflicker_para */
enum { FLICKER_ENABLE, FLICKER_BELOW, FLICKER_BELOW_LUMA, FLICKER_NUM };

/* exp_ctrl */
enum { CTRL_POINT = 2, CTRL_NUM = 20 };

/* wdr_cfg */
enum {
	WDR_RATIO_MODE,		/* the short exposure is the long one / WDR_RATIO, not taken from a curve */
	WDR_RATIO,
	WDR_SAME_AGAIN,		/* the sensor has one analog gain for both */
	WDR_NUM = 11
};

/* exp_sel: 1: use the limit of the tuning file, or the user's; otherwise the sensor's */
enum {
	SEL_MIN_IT, SEL_MIN_AGAIN, SEL_MIN_ISP_DGAIN = 3,
	SEL_MAX_IT, SEL_MAX_AGAIN, SEL_MAX_ISP_DGAIN = 7,
	SEL_SHORT,		/* the same for the short exposure */
	SEL_NUM = 20
};

/* ae_exp_th: limits for the long exposure */
enum {
	TH_MAX_IT, TH_MAX_AGAIN, TH_MAX_DGAIN, TH_MAX_ISP_DGAIN,
	TH_MIN_IT, TH_MIN_AGAIN, TH_MIN_DGAIN, TH_MIN_ISP_DGAIN,
	TH_NUM = 20
};

/* an exposure's settings: time, analog, sensor's and ISP's digital gain */
struct ae_setting {
	u32 it;
	u32 again;
	u32 dgain;
	u32 isp_dgain;
};

struct ae_limit {
	struct ae_setting min;
	struct ae_setting max;
};

/* which of the settings are the user's */
struct ae_manual {
	u8 it;
	u8 again;
	u8 dgain;
	u8 isp_dgain;
};

/* one sensor's parameters */
struct ae_param {
	/* these three are read and written over their ends, see ae_short_curve() */
	u32 ae1_ev_list[AE_NODES];
	u32 comp_ev_list[AE_NODES];
	u32 ae1_comp_ev_list[AE_SHORT_NODES];
	u32 ev_start;
	u32 reserved0[9];
	struct ae_limit limit;
	struct ae_limit limit_short;
	u32 reserved1[4];
	u32 comp_at_list[AE_NODES];
	u32 reserved2[80];
	u32 cust[64];
	u32 reserved3[16];
	u32 wdr_cfg[WDR_NUM];
	u32 exp_sel[SEL_NUM];
	u32 roi_weight[AE_ZONES];
	u32 ev_list[AE_NODES];
	u32 exp_parameter[EXP_NUM];
	u32 flicker_t[6];
	u32 scene_para[SCENE_NUM];
	u32 exp_ctrl[CTRL_NUM];
	u32 ae_parameter[AEP_NUM];
	u32 ev_step[STEP_NUM];
	u32 stable_tol[TOL_NUM];
	u32 at_list[AE_NODES];
	u32 reserved4[10];
	u32 deflicker_para[FLICKER_NUM];
	u32 scene_mode_th[4];
	u32 comp_param[COMP_NUM];
	u32 extra_at_list[AE_NODES];
	u32 reserved5[30];
	u32 zone_weight[AE_ZONES];
};

/*
 * One sensor's state. The tuning tool shows it, and can set it: it comes
 * and goes with the parameters.
 */
struct ae_state {
	/* the hardware's statistics: sums of luma and pixel counts per zone */
	u32 hist[AE_HIST_BINS];
	u32 ir_hist[AE_HIST_BINS];
	u32 dark[AE_ZONES];
	u32 medium[AE_ZONES];
	u32 bright[AE_ZONES];
	u32 dark_cnt[AE_ZONES];
	u32 bright_cnt[AE_ZONES];
	u32 ir[AE_ZONES];
	u32 reserved0[6];
	/* what the other modules were told; the gains as logarithms */
	u64 ev;
	u64 tgain;
	u64 again;
	u64 reserved1;
	u64 ev_short;
	u64 tgain_short;
	u32 reserved2[4];
	struct ae_limit limit;		/* the sensor's */
	struct ae_limit limit_short;
	u32 reserved3[4];
	struct ae_setting last;
	struct ae_setting last_short;
	u32 zone[AE_ZONES];		/* mean luma */
	u32 width;
	u32 height;
	u32 reserved4;
	u32 vts;
	u32 hts;
	u32 reserved5[4];
	u32 started;
	u32 stable;
	u32 target;
	u32 mean;
	u32 scene;			/* 0 normal, 1 dark, 2 bright */
	u32 reserved6[15];
	u8 frame_num;
	u8 reserved7[7];
	struct ae_setting user;
	struct ae_setting user_short;
	u32 reserved8[15];
	u32 h_size[AE_MAX_NODES];
	u32 v_size[AE_MAX_NODES];
	u32 mean_history[256];
	u32 it_history[256];
	u32 again_history[256];
	u32 isp_dgain_history[256];
	u32 deflick_lut[AE_FLICKER_NODES];	/* times that are multiples of the light's period */
	u8 reserved9[225];
	struct ae_manual manual;
	struct ae_manual manual_short;
	u8 manual_all;
	u8 nodes_num;			/* the last node of deflick_lut */
	u8 reserved10;
};

struct ae_info {
	struct ae_param *param;
	struct ae_state *state;
	u32 short_en;
};

/* what stays when a sensor is stopped; the histories have the newest first */
struct ae_cache {
	u64 ev[10];
	u64 reserved0[10];
	u32 reserved1[12];
	u32 reserved2[10];
	u32 again[10];
	u32 isp_dgain[10];
	u32 tgain[10];			/* analog * digital gain */
	u32 ev_short[10];
	u32 reserved3[10];
	u32 reserved4[10];
	u32 isp_dgain_short[10];
	u32 tgain_short[10];
	u32 reserved5[2];
	struct ae_setting set;		/* the new settings */
	struct ae_setting set_short;
	struct ae_limit limit;		/* as they are used */
	struct ae_limit limit_short;
	u32 reserved6[64];
	u32 cust[64];
	u32 limit_cnt;			/* frames at the limit */
	u32 reserved7[18];
	u32 fps;
	u32 reserved8[2];
	struct ae_manual manual;
	struct ae_manual manual_short;
	u8 manual_all;
	u8 changed;			/* take the parameters and the user's settings over */
	u8 reserved9[6];
};

struct ae_bufs {
	struct tisp_stat_buf zone;
	struct tisp_stat_buf hist;
};

static inline void ae_check_layout(void)
{
	BUILD_BUG_ON(offsetof(struct ae_param, roi_weight) != 0x428);
	BUILD_BUG_ON(sizeof(struct ae_param) != 0xe08);
	BUILD_BUG_ON(offsetof(struct ae_state, user) != 0x21e0);
	BUILD_BUG_ON(offsetof(struct ae_state, manual) != 0x3575);
	BUILD_BUG_ON(sizeof(struct ae_state) != 0x3580);
	BUILD_BUG_ON(offsetof(struct ae_cache, set) != 0x240);
	BUILD_BUG_ON(offsetof(struct ae_cache, manual) != 0x4f8);
	BUILD_BUG_ON(sizeof(struct ae_cache) != 0x508);
}

/* ---- data ---- */

/*
 * Parameters as the tuning file has them. Most of the ones in use are in
 * struct ae_param; those here only come and go with the tuning tool's
 * messages, and both sensors share them.
 */
u32 _ae_parameter[AEP_NUM] = {
	1, 15, 1, 15, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 36, 36, 36, 36, 36, 36,
	36, 36, 36, 36, 36, 36, 36, 36, 36, 30, 230, 1, 1, 1024, 4095, 1024, 0,
};
u32 ae_exp_th[TH_NUM] = {
	1683, 17500, 1024, 4095, 1, 1024, 1024, 1024, 500, 1024, 1024, 1024, 1, 1024, 1024, 1024, 0, 0, 0,
	0,
};	/* limits, of the last parameter set loaded */
u32 _AePointPos[2] = { 10, 1024 };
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
u32 _ae_result[6] = { 983, 1024, 1024, 500, 1024, 1024 };
u32 _ae_stat[5] = { 66, 0, 128, 0, 0 };
u32 _ae_wm_q[15] = {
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
u32 _deflick_lut[AE_FLICKER_NODES] = { 247 };
u32 _nodes_num = AE_FLICKER_NODES - 1;

u32 exp_ctrl[CTRL_NUM] = { [CTRL_POINT] = 10 };
u32 exp_sel[SEL_NUM];
u32 wdr_cfg[WDR_NUM];

struct tisp_ae_ctrls tisp_ae_ctrls[TISP_SENSORS];

/* register values for the sensor's next picture */
u32 dgain_double[TISP_SENSORS];
u32 ae_zone_num_start[TISP_SENSORS];
u32 ae_hor_zone_size_14[TISP_SENSORS];
u32 ae_hor_zone_size_58[TISP_SENSORS];
u32 ae_hor_zone_size_912[TISP_SENSORS];
u32 ae_hor_zone_size_1315[TISP_SENSORS];
u32 ae_ver_zone_size_14[TISP_SENSORS];
u32 ae_ver_zone_size_58[TISP_SENSORS];
u32 ae_ver_zone_size_912[TISP_SENSORS];
u32 ae_ver_zone_size_1315[TISP_SENSORS];
u32 ae_lum_th_freq[TISP_SENSORS];

#define AE_CACHE_ONES { [0 ... 8] = GAIN_ONE }
#define AE_CACHE_LIMIT { .min = { 5, GAIN_ONE, GAIN_ONE, GAIN_ONE }, .max = { 400, 4096, 4096, 4096 } }
static struct ae_cache ae_cache_init[TISP_SENSORS] = {
	/* the other sensor starts with zeros */
	[0] = {
		.ev = AE_CACHE_ONES,
		.reserved0 = AE_CACHE_ONES,
		.reserved2 = AE_CACHE_ONES,
		.again = AE_CACHE_ONES,
		.isp_dgain = AE_CACHE_ONES,
		.tgain = AE_CACHE_ONES,
		.ev_short = AE_CACHE_ONES,
		.reserved3 = AE_CACHE_ONES,
		.reserved4 = AE_CACHE_ONES,
		.isp_dgain_short = AE_CACHE_ONES,
		.tgain_short = AE_CACHE_ONES,
		.set = { 10, GAIN_ONE, GAIN_ONE, GAIN_ONE },
		.set_short = { 10, GAIN_ONE, GAIN_ONE, GAIN_ONE },
		.limit = AE_CACHE_LIMIT,
		.limit_short = AE_CACHE_LIMIT,
		.fps = 25 << 10,
		.reserved8 = { 5120, 25600 },
	},
};
static struct ae_cache *const ae_cache[TISP_SENSORS] = { &ae_cache_init[0], &ae_cache_init[1] };

/* NULL while the sensor is stopped */
static struct ae_info *ae_info[TISP_SENSORS];
static struct ae_bufs *ae_buf_info[TISP_SENSORS];

#define AE_HIST_INIT { .hist_nodes = { 13, 64, 144, 192 }, .zone_hor = AE_MAX_NODES, .zone_ver = AE_MAX_NODES }
/* the other sensor starts without borders: until the user sets some, all is in the last range */
static struct tisp_ae_statis tisp_ae_hist[TISP_SENSORS] = { [0] = AE_HIST_INIT };
static struct tisp_ae_statis tisp_ae_hist_last[TISP_SENSORS] = { [0] = AE_HIST_INIT };	/* for the user */
static DEFINE_SPINLOCK(slock_hist);	/* for tisp_ae_hist_last */
static DEFINE_SPINLOCK(slock_stas);

static u32 ae_comp_x = 128;		/* the user's exposure compensation, the last one for either sensor */

/* an algorithm in user space does the AE, and what it set last */
static u32 ta_custom_en[TISP_SENSORS];
static u32 ta_custom_ev[TISP_SENSORS];
static u32 ta_custom_tgain[TISP_SENSORS];
static u32 ta_custom_again[TISP_SENSORS];

/* ---- helpers ---- */

/* a user's call can come when the sensor is stopped, and with any index: was not checked */
static struct ae_info *ae_get_info(int vi)
{
	return tisp_vi_valid(vi) ? ae_info[vi] : NULL;
}

/* the parameters come from a file or the tuning tool, but the arrays have their size */
static u32 ae_rows(const struct ae_param *p)
{
	return min_t(u32, p->ae_parameter[AEP_ROWS], AE_MAX_NODES);
}

static u32 ae_cols(const struct ae_param *p)
{
	return min_t(u32, p->ae_parameter[AEP_COLS], AE_MAX_NODES);
}

static u32 ae_delay(const struct ae_param *p)
{
	return min_t(u32, p->exp_parameter[EXP_DELAY], AE_MAX_DELAY);
}

static void ae_push_event(int vi, u32 id, u64 arg)
{
	struct tisp_event event = { .id = id, .arg = { arg } };

	tisp_event_push(vi, &event);
}

static void ae_shift(u32 *history, int n, u32 value)
{
	for (; n > 0; n--)
		history[n] = history[n - 1];
	history[0] = value;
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

static u32 pack4(const u32 *v)
{
	return v[3] << 24 | v[2] << 16 | v[1] << 8 | v[0];
}

static u32 pack3(const u32 *v)
{
	return v[2] << 16 | v[1] << 8 | v[0];
}

/* the divisor must fit in 32 bits */
u64 tisp_ae_lib_div_64(u64 a, u64 b)
{
	if (b == 0)
		return 0;
	do_div(a, (u32)b);
	return a;
}

/* y at x on the line through (x0, y0) and (x1, y1) */
u32 tisp_ae_lib_bilinear_intp(u64 x, u64 x0, u64 x1, u32 y0, u32 y1)
{
	u64 dx = x1 < x0 ? x0 - x1 : x1 - x0, d = x < x0 ? x0 - x : x - x0;
	u32 dy = y1 < y0 ? y0 - y1 : y1 - y0;

	dy = tisp_ae_lib_div_64(dy * d, dx);
	return y1 < y0 ? y0 - dy : y0 + dy;
}

/* ---- statistics ---- */

static int ae_alloc_buf(int vi, int count)
{
	struct ae_bufs *b = private_kmalloc(sizeof(*b), GFP_KERNEL);
	void *buf = private_kmalloc(count * (AE_STATIC_DMA_SIZE + AE_HIST_DMA_SIZE), GFP_KERNEL);
	u32 paddr;
	int i;

	if (!b || !buf) {	/* the original only said so */
		isp_printf(ISP_ERROR_LEVEL, "%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		private_kfree(b);
		private_kfree(buf);
		return -ENOMEM;
	}
	paddr = virt_to_phys(buf);
	b->zone.count = count;
	b->zone.vaddr = buf;
	b->zone.paddr = paddr;
	b->hist.count = count;
	b->hist.vaddr = buf + count * AE_STATIC_DMA_SIZE;
	b->hist.paddr = paddr + count * AE_STATIC_DMA_SIZE;
	for (i = 0; i < AE_DMA_BUFS; i++)
		system_reg_write(AE_STATIC_ADDR + i * 4, b->zone.paddr + i % count * AE_STATIC_DMA_SIZE);
	for (i = 0; i < AE_DMA_BUFS; i++)
		system_reg_write(AE_HIST_ADDR + i * 4, b->hist.paddr + i % count * AE_HIST_DMA_SIZE);
	system_reg_write(AE_DMA_CONTROL, AE_DMA_CONTROL_MODE | (count - 1) << 4 | (count - 1));
	ae_buf_info[vi] = b;
	return 0;
}

/* one sensor: the hardware takes the buffers in turn */
int tisp_ae_malloc_cfg(int vi)
{
	return ae_alloc_buf(vi, AE_DMA_BUFS);
}

/* more: each has one buffer, which it gets before its picture */
int tisp_ae_multi_sensor_malloc_cfg(int vi)
{
	return ae_alloc_buf(vi, 1);
}

static void *ae_dma_buf(const struct tisp_stat_buf *b, u32 index, u32 size)
{
	/* the index can be that of a picture from before the buffers were set */
	return b->vaddr + (index < b->count ? index : 0) * size;
}

void tisp_ae_get_hist(int vi, const u32 *p, int get_hist, int get_ir)
{
	struct ae_state *s = ae_info[vi]->state;
	int i;

	for (i = 0; i < AE_HIST_BINS; i++) {
		if (get_hist == 1)
			s->hist[i] = p[i] & 0x1fffff;
		if (get_ir == 1)
			s->ir_hist[i] = p[get_hist == 1 ? i + AE_HIST_BINS : i] & 0x1fffff;
	}
}

/* unpacks the hardware's 16 bytes per zone; layout is as in AE_ZONE_CONFIG */
void tisp_ae_get_statistics(u8 vi, const u32 *p, u32 layout)
{
	struct ae_state *s = ae_info[vi]->state;
	u32 rows = layout >> 12 & 0xf, cols = layout >> 28, x, y;

	s->frame_num = p[3] >> 28 & 3;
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

int tisp_ae_interrupt_hist(int vi)
{
	u32 index = system_reg_read(AE_DMA_INDEX) & 3;
	void *buf;

	if (!ae_get_info(vi) || !ae_buf_info[vi])
		return AE_HIST_DONE;
	buf = ae_dma_buf(&ae_buf_info[vi]->hist, index, AE_HIST_DMA_SIZE);
	private_dma_cache_sync(NULL, buf, AE_HIST_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae_get_hist(vi, buf, 1, 1);
	return AE_HIST_DONE;
}

int tisp_ae_interrupt_static(u8 vi)
{
	u32 index = system_reg_read(AE_DMA_INDEX) >> 4 & 3;
	void *buf;

	if (!ae_get_info(vi) || !ae_buf_info[vi])
		return AE_STATIC_DONE;
	buf = ae_dma_buf(&ae_buf_info[vi]->zone, index, AE_STATIC_DMA_SIZE);
	private_dma_cache_sync(NULL, buf, AE_STATIC_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae_get_statistics(vi, buf, AE_ZONE_LAYOUT);
	ae_push_event(vi, TISP_EVENT_AE, 0);
	return AE_STATIC_DONE;
}

int tisp_ae_ai_interrupt_static(u8 vi)
{
	return AE_STATIC_DONE;
}

/* ---- parameters for the hardware, limits, flicker ---- */

void system_reg_set_ae_trig(void)
{
}

/* works out the register values that tisp_ae_all_reg_cfg() writes */
void tisp_ae_set_hardware_param(u8 vi)
{
	struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	const u32 *par = p->ae_parameter;
	u32 rows = ae_rows(p), cols = ae_cols(p), i;

	ae_zone_num_start[vi] = cols << 28 | par[AEP_HSTART] << 16 | rows << 12 | par[AEP_VSTART];
	for (i = 0; i < cols; i++)
		s->h_size[i] = ((sensor_info[vi].width + 1 - par[AEP_HSTART]) >> 1) / cols;
	for (i = 0; i < rows; i++)
		s->v_size[i] = ((sensor_info[vi].height + 1 - par[AEP_VSTART]) >> 1) / rows;

	ae_hor_zone_size_14[vi] = pack4(&s->h_size[0]);
	ae_hor_zone_size_58[vi] = pack4(&s->h_size[4]);
	ae_hor_zone_size_912[vi] = pack4(&s->h_size[8]);
	ae_hor_zone_size_1315[vi] = pack3(&s->h_size[12]);
	ae_ver_zone_size_14[vi] = pack4(&s->v_size[0]);
	ae_ver_zone_size_58[vi] = pack4(&s->v_size[4]);
	ae_ver_zone_size_912[vi] = pack4(&s->v_size[8]);
	ae_ver_zone_size_1315[vi] = pack3(&s->v_size[12]);
	ae_lum_th_freq[vi] = (max_t(u32, par[AEP_TH_FREQ_HIGH], 255) << 1) / 3 << 8 | par[AEP_TH_FREQ_LOW];
}

int tisp_ae_trig(u8 vi)
{
	if (!ae_get_info(vi))
		return -1;
	tisp_ae_set_hardware_param(vi);
	return 0;
}

static void ae_sensor_limits(struct ae_limit *l, u32 min_it, u32 max_it, u32 max_again, u32 max_dgain)
{
	l->min.it = min_it;
	l->min.again = GAIN_ONE;
	l->min.dgain = GAIN_ONE;
	l->min.isp_dgain = GAIN_ONE;
	l->max.it = max_it;
	l->max.again = tisp_math_exp2(max_again, 16, 10);
	l->max.dgain = tisp_math_exp2(max_dgain, 16, 10);
	l->max.isp_dgain = ISP_DGAIN_MAX;
}

/*
 * The limits in use: the wanted ones, as far as they are within the
 * hardware's (the values *min and *max have before). The result also goes
 * to where the wanted ones came from.
 */
static void ae_limit_range(u32 *min, u32 *max, u32 *want_min, u32 *want_max, int use_min, int use_max)
{
	u32 hw_min = *min, hw_max = *max;

	if (use_min)
		*min = max(hw_min, *want_min);
	if (use_max) {
		if (*want_max > hw_max)
			*max = hw_max;
		else
			*max = *want_max >= hw_min ? *want_max : *want_min;
	}
	if (*max < *min)
		*min = *max;
	*want_min = *min;
	*want_max = *max;
}

int tisp_ae_sensor_par_ctrls_update(int vi)
{
	struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	struct ae_cache *c = ae_cache[vi];
	const struct tisp_sensor_ctrl *ctrl = &sensor_ctrl[vi];
	const struct tisp_sensor_info *sensor = &sensor_info[vi];
	struct ae_setting *min = &c->limit.min, *max = &c->limit.max;
	struct ae_setting *want_min = &p->limit.min, *want_max = &p->limit.max;
	u32 *sel = p->exp_sel, q = p->exp_ctrl[CTRL_POINT];

	ae_sensor_limits(&s->limit, ctrl->min_integration_time, ctrl->max_integration_time,
			 ctrl->max_again, ctrl->max_dgain);
	c->limit = s->limit;
	ae_limit_range(&min->it, &max->it, &want_min->it, &want_max->it,
		       sel[SEL_MIN_IT] == 1, sel[SEL_MAX_IT] == 1);
	ae_limit_range(&min->again, &max->again, &want_min->again, &want_max->again,
		       sel[SEL_MIN_AGAIN] == 1, sel[SEL_MAX_AGAIN] == 1);
	sel[SEL_MIN_ISP_DGAIN] = 1;
	sel[SEL_MAX_ISP_DGAIN] = 1;
	ae_limit_range(&min->isp_dgain, &max->isp_dgain, &want_min->isp_dgain, &want_max->isp_dgain, 1, 1);

	s->vts = sensor->total_height;
	s->hts = sensor->total_width;
	c->fps = fix_point_div_32(q, sensor->fps >> 16 << q, (sensor->fps & 0xffff) << q);
	return 0;
}

int tisp_ae_short_sensor_par_ctrls_update(u8 vi)
{
	struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	struct ae_cache *c = ae_cache[vi];
	const struct tisp_sensor_ctrl *ctrl = &sensor_ctrl[vi];
	struct ae_setting *min = &c->limit_short.min, *max = &c->limit_short.max;
	struct ae_setting *want_min = &p->limit_short.min, *want_max = &p->limit_short.max;
	const u32 *sel = p->exp_sel + SEL_SHORT;
	int same = p->wdr_cfg[WDR_SAME_AGAIN] == 1;

	ae_sensor_limits(&s->limit_short, ctrl->min_integration_time_short, ctrl->max_integration_time_short,
			 ctrl->max_again_short, ctrl->max_again_short);
	c->limit_short = s->limit_short;
	ae_limit_range(&min->it, &max->it, &want_min->it, &want_max->it,
		       sel[SEL_MIN_IT] == 1, sel[SEL_MAX_IT] == 1);
	if (same) {
		min->again = c->limit.min.again;
		max->again = c->limit.max.again;
	}
	ae_limit_range(&min->again, &max->again, &want_min->again, &want_max->again,
		       !same && sel[SEL_MIN_AGAIN] == 1, !same && sel[SEL_MAX_AGAIN] == 1);
	ae_limit_range(&min->isp_dgain, &max->isp_dgain, &want_min->isp_dgain, &want_max->isp_dgain,
		       sel[SEL_MIN_ISP_DGAIN] == 1, sel[SEL_MAX_ISP_DGAIN] == 1);
	return 0;
}

static void ae_update_limits(int vi)
{
	tisp_ae_sensor_par_ctrls_update(vi);
	if (ae_info[vi]->short_en == 1) {
		memcpy(ae_cache[vi]->cust, ae_info[vi]->param->cust, sizeof(ae_cache[vi]->cust));
		tisp_ae_short_sensor_par_ctrls_update(vi);
	}
}

/*
 * The integration times with a whole number of the light's half periods.
 *
 * The number that fit in a frame is frequency * 2 / frame rate, but the
 * division takes the rate, a number with q fraction bits, for an integer and
 * only the result's lowest 8 bits are used. So at full frame rate this finds
 * a single time.
 */
void tisp_ae_clac_deflicker_cfg(int vi)
{
	const struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	u32 hz = p->flicker_t[0], q = p->exp_ctrl[CTRL_POINT], fps = ae_cache[vi]->fps;
	u32 *lut = s->deflick_lut;
	u32 n, i;

	n = fix_point_div_32(16, hz << 17, fps) >> 16 & 0xff;
	n = clamp_t(u32, n, 1, AE_FLICKER_NODES);
	for (i = 0; i < n; i++) {
		u32 half = fix_point_div_32(q, s->vts << q, hz << 1 << q);	/* lines * frames / s */

		lut[i] = (fix_point_mult3_32(q, (i + 1) << q, fps, half) + (1 << q) / 2) >> q;
	}
	for (; i < AE_FLICKER_NODES; i++)
		lut[i] = lut[n - 1];
	s->nodes_num = n - 1;
}

/* fps is as the sensor driver has it, numerator << 16 | denominator, and is used like that */
void tiziano_deflicker_expt_tune(u8 vi, u32 freq, u32 fps, u32 vts, u32 hts)
{
	struct ae_info *a = ae_get_info(vi);

	if (!a)
		return;
	a->param->flicker_t[0] = freq;
	ae_cache[vi]->fps = fps;
	a->state->vts = vts;
	tisp_ae_clac_deflicker_cfg(vi);
}

#define AE_LOAD(to, from) do { \
	BUILD_BUG_ON(sizeof(from) != sizeof(to)); \
	memcpy(to, from, sizeof(to)); \
} while (0)

/* takes the parameters from the tuning set in use */
int tiziano_ae_params_refresh(int vi)
{
	const struct tisp_tuning *t = tparamsP[vi];
	struct ae_param *p = ae_info[vi]->param;
	const u32 *th = ae_exp_th;

	AE_LOAD(p->ae1_ev_list, t->ae1_ev_list);
	AE_LOAD(p->comp_ev_list, t->ae_comp_ev_list);
	memcpy(p->ae1_comp_ev_list, t->ae1_comp_ev_list, sizeof(t->ae1_comp_ev_list));
	p->ev_start = 50;
	AE_LOAD(ae_exp_th, t->ae_switch_night_mode);
	p->limit.min = (struct ae_setting) {
		th[TH_MIN_IT], th[TH_MIN_AGAIN], th[TH_MIN_DGAIN], th[TH_MIN_ISP_DGAIN] };
	p->limit.max = (struct ae_setting) {
		th[TH_MAX_IT], th[TH_MAX_AGAIN], th[TH_MAX_DGAIN], th[TH_MAX_ISP_DGAIN] };
	AE_LOAD(p->comp_at_list, t->ae_comp_at_list);
	AE_LOAD(p->wdr_cfg, wdr_cfg);
	AE_LOAD(p->exp_sel, exp_sel);
	AE_LOAD(p->roi_weight, t->ae_scene_roi_weight);
	AE_LOAD(p->ev_list, t->ae_ev_list);
	AE_LOAD(p->exp_parameter, t->ae_exp_parameter);
	AE_LOAD(p->flicker_t, t->ae_flicker_t);
	AE_LOAD(p->scene_para, t->ae_scene_pare);
	AE_LOAD(p->exp_ctrl, exp_ctrl);
	AE_LOAD(p->ae_parameter, t->ae_parameter);
	AE_LOAD(p->ev_step, t->ae_ev_step);
	AE_LOAD(p->stable_tol, t->ae_stable_tol);
	AE_LOAD(p->at_list, t->ae_at_list);
	AE_LOAD(p->deflicker_para, t->ae_deflicker_para);
	AE_LOAD(p->scene_mode_th, t->ae_scene_mode_th);
	AE_LOAD(p->comp_param, t->ae_comp_param);
	AE_LOAD(p->extra_at_list, t->ae_extra_at_list);
	AE_LOAD(p->zone_weight, t->ae_zone_weight);
	tisp_ae_clac_deflicker_cfg(vi);
	return 0;
}

static void ae_load_params(int vi)
{
	struct ae_state *s = ae_info[vi]->state;

	s->width = sensor_info[vi].width;
	s->height = sensor_info[vi].height;
	tiziano_ae_params_refresh(vi);
	ae_update_limits(vi);
	tisp_ae_set_hardware_param(vi);
	tisp_ae_clac_deflicker_cfg(vi);
	s->started = 0;
	s->stable = 0;
}

int tiziano_ae_dn_params_refresh(u8 vi)
{
	if (!ae_get_info(vi))
		return -1;
	ae_load_params(vi);
	return 0;
}

void tisp_ae_par_sensor_trig(u8 vi)
{
	if (tisp_vi_valid(vi))
		ae_cache[vi]->changed = 1;
}

/* takes the user's settings over */
void tisp_ae_par_update_trig(int vi)
{
	const struct ae_state *s = ae_info[vi]->state;
	struct ae_cache *c = ae_cache[vi];

	c->manual = s->manual;
	c->manual_short = s->manual_short;
	c->manual_all = s->manual_all;
	c->set = s->user;
	c->set_short = s->user_short;
	ae_update_limits(vi);
	tisp_ae_clac_deflicker_cfg(vi);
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

/* the mean, raised by up to (k - 1) times the pixels in the highlights */
static u32 ae_raise_mean(const struct ae_param *p, const struct ae_state *s, u32 mean)
{
	u32 k = clamp_t(u32, p->scene_para[SCENE_WEIGHTS + 1], 1, 32);
	u32 th = p->ae_parameter[AEP_HIGH_TH], add = 0, all, i;

	th = th < 255 ? th * 2 / 3 : 255;
	for (i = th; i < AE_HIST_BINS; i++) {
		u32 r = fix_point_div_32(16, (i - th) << 16, (AE_HIST_BINS - th) << 16);

		r = fix_point_mult2_32(16, r, r);
		/* without the shift to .16 that k - 1 needs, so next to nothing is added */
		r = fix_point_mult2_32(16, k - 1, r);
		add += fix_point_mult2_32(5, s->hist[i] << 5, r >> 11) >> 5;
	}
	all = ae_cols(p) * ae_rows(p) * s->h_size[0] * s->v_size[0];
	return (all + add) * mean / all;
}

/* the results of tisp_ae_weight_mean() */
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
void tisp_ae_weight_mean(u8 vi, u32 wd, u32 ws, struct ae_mean *m)
{
	const struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	u32 rows = ae_rows(p), cols = ae_cols(p), q = p->exp_ctrl[CTRL_POINT];
	u32 low = p->ae_parameter[AEP_LOW_TH], high = p->ae_parameter[AEP_HIGH_TH];
	u32 roi_sum = 0, roi_cnt = 0, roui_sum = 0, roui_cnt = 0;
	u32 sum = 0, cnt = 0, bright_cnt = 0, dark_cnt = 0;
	u32 x, y;

	for (y = 0; y != rows; y++) {
		for (x = 0; x != cols; x++) {
			u32 i = y * AE_MAX_NODES + x, roi = p->roi_weight[i], w = 1;
			u32 pixels = s->v_size[y] * s->h_size[x];
			u32 luma = s->dark[i] + s->medium[i] + s->bright[i];
			u32 medium = pixels - s->bright_cnt[i] - s->dark_cnt[i];
			u32 bright = s->bright_cnt[i] * ws, dark = s->dark_cnt[i] * wd;
			u32 all = bright + dark + medium;

			s->zone[i] = luma / pixels;
			roi_sum += luma * roi;
			roi_cnt += pixels * roi;
			roui_sum += luma * (8 - roi);
			roui_cnt += pixels * (8 - roi);

			if (p->exp_parameter[EXP_ROI_TREND] && s->stable != 1) {
				u32 e = AePweightCalculate(q, dark, all, low + 1) +
					AePweightCalculate(q, medium, all, high - 1 - low) +
					AePweightCalculate(q, bright, all, 256 - high);

				w = (fix_point_mult2_32(q, e, e) >> q >> 2) + 1;
			}
			luma = s->bright[i] * ws + s->dark[i] * wd + s->medium[i];
			bright_cnt += bright;
			dark_cnt += dark;
			sum += luma * p->zone_weight[i] * w;
			cnt += all * p->zone_weight[i] * w;
		}
	}

	m->mean = sum / cnt;
	if (m->mean == 0)
		m->mean = 1;
	m->roi_mean = roi_sum / roi_cnt;
	m->roui_mean = roui_sum / roui_cnt;
	m->ratio[0] = fix_point_div_32(q, bright_cnt << q, cnt << q);
	m->ratio[1] = fix_point_div_32(q, dark_cnt << q, cnt << q);
	if (p->scene_para[SCENE_MODE] == 1)
		m->mean = ae_raise_mean(p, s, m->mean);
}

/* ---- the exposure value ---- */

/* the luma for exposure value ev on a curve: ys at the exposure values xs, integers */
u32 tisp_ae_long_target(u64 ev, const u32 *xs, const u32 *ys, u32 q)
{
	int i;

	if (ev <= (u64)xs[0] << q)
		return ys[0];
	if (ev >= (u64)xs[AE_NODES - 1] << q)
		return ys[AE_NODES - 1];

	for (i = 0; i < AE_NODES - 1; i++)
		if (ev >= (u64)xs[i] << q && ev <= (u64)xs[i + 1] << q)
			break;
	if (i == AE_NODES - 1)		/* xs is not in order */
		i = 0;
	return tisp_ae_lib_bilinear_intp(ev >> q, xs[i], xs[i + 1], ys[i], ys[i + 1]);
}

/*
 * Adapts the steps to the shares of bright and dark pixels: grows each by
 * k * share^2 / 128.
 */
void tisp_ae_calc_convergence_speed(const u32 *ratio, u32 *down, u32 *up, u32 k, u32 q, u32 one)
{
	u32 r;

	k <<= q;
	r = ratio[0] + *down > one ? one - *down : ratio[0];
	*down += fix_point_div_32(q, fix_point_mult3_32(q, k, r, r), 128 << q);
	r = ratio[1] + *up > one ? one - *up : ratio[1];
	*up += fix_point_div_32(q, fix_point_mult3_32(q, k, r, r), 128 << q);
}

/* the curve in use: with the user's exposure compensation */
static void ae_apply_comp(struct ae_param *p)
{
	const u32 *c = p->comp_param;
	int i;

	for (i = 0; i < AE_NODES; i++) {
		u32 ev = p->ev_list[i], luma = p->at_list[i];

		if (c[COMP_ENABLE] == 1) {
			ev = c[COMP_EV] * ev >> 7;
			luma = (c[COMP_EV] * luma >> 7) * p->extra_at_list[i] * c[COMP_LUMA] >> 14;
			if (ev == 0)
				ev = 1;
			if (luma == 0)
				luma = 1;
		}
		p->comp_ev_list[i] = ev;
		p->comp_at_list[i] = luma;
	}
}

/*
 * One step from exposure value ev towards the target luma. The step grows
 * with the relative error, linear for a large error and with its square for
 * a small one, and has a minimum.
 */
static u64 ae_step_ev(u32 q, u64 ev, u32 mean, u32 target, const u32 *step, u32 down, u32 up)
{
	u32 q2 = q * 2, diff = target > mean ? target - mean : mean - target;
	u32 err = fix_point_div_32(q, diff << q, mean << q);
	u64 one = 1ULL << q2, one_10 = (u64)GAIN_ONE << q, err64 = (u64)err << q;
	u64 min_step = (u64)step[STEP_MIN] << q, f;

	if (mean < target) {
		u64 s = (u64)up << q;

		if (err > step[STEP_UP_TH])
			f = one + fix_point_mult2_64(q2, s, err64);
		else
			f = one + fix_point_mult3_64(q2, s, err64, err64);
	} else {
		u64 s = (u64)down << q;

		/* err < threshold, except that a threshold of 0 is always passed */
		if (-step[STEP_DOWN_TH] < -err)
			f = one - fix_point_div_64(q2, fix_point_mult3_64(q2, s, err64, err64),
						   (u64)(GAIN_ONE - err) << q);
		else
			f = one - fix_point_mult2_64(q2, s, err64);
	}
	if (f < one_10 + min_step && f > one)
		f = one_10 + min_step;
	else if (f > one_10 - min_step && f < one)
		f = one_10 - min_step;

	return max_t(u64, fix_point_mult2_64(q2, f, ev << q) >> q, 1 << q);
}

/* Is it a bright (2), a dark (1) or a normal (0) scene? "scene" is the answer so far. */
static u32 ae_judge_scene(const struct ae_param *p, const struct ae_state *s, const struct ae_mean *m,
			  int too_dark, u32 scene)
{
	const u32 *th = p->scene_mode_th, *par = p->scene_para;
	u32 q = p->exp_ctrl[CTRL_POINT];
	u32 roi = m->roi_mean << q, roui = m->roui_mean << q, cnt = 0, i;

	if (too_dark) {
		for (i = 0; i < min_t(u32, par[SCENE_LOW_BIN], AE_HIST_BINS); i++)
			cnt += s->hist[i];
		if (cnt <= par[SCENE_LOW_CNT])
			return scene;
		if (fix_point_mult2_32(q, roui, th[2]) < roi && m->roi_mean > 40)
			return 2;
		return fix_point_mult2_32(q, roi, th[0]) < roui && m->roui_mean > 40;
	}
	for (i = par[SCENE_HIGH_BIN] + 1; i < AE_HIST_BINS; i++)
		cnt += s->hist[i];
	if (cnt <= par[SCENE_HIGH_CNT])
		return scene;
	if (fix_point_mult2_32(q, roui, th[3]) < roi)
		return 2;
	return fix_point_mult2_32(q, roi, th[1]) < roui;
}

/* a setting of the user's within the limits; "set" decides whether the value must be changed */
static u32 ae_user_value(u32 *user, u32 set, u32 min, u32 max)
{
	if (set > max)
		*user = max;
	else if (set < min)
		*user = min;
	return *user;
}

/* what the analog gain cannot give comes from the ISP's; *dg is 1 before */
static void ae_split_gain(u32 q, u32 gain, u32 max_ag, u32 max_dg, u32 *ag, u32 *dg)
{
	*ag = gain;
	if (gain > max_ag) {
		*ag = max_ag;
		*dg = max_dg;
		if (gain <= fix_point_mult2_32(q, max_ag, max_dg))
			*dg = fix_point_div_32(q, gain, max_ag);
	}
}

/* the time for e, and the gain for what the longest time cannot give */
static u32 ae_split_time(u32 q, u64 e, u32 max_it, u32 max_gain, u32 *gain)
{
	if (e <= max_it)
		return (u32)e >> q << q;
	*gain = max_gain;
	if (e <= fix_point_mult2_32(q, max_it, max_gain))
		*gain = fix_point_div_32(q, e, max_it);
	return max_it;
}

enum { FIX_IT = 1, FIX_AGAIN = 2, FIX_ISP_DGAIN = 4, FIX_ALL = 7 };

/*
 * Splits exposure value ev between what the user has not fixed: first
 * comes the time, then the analog, then the digital gain.
 */
static void ae_split_fixed(u32 q, u64 ev, u32 fixed, const struct ae_limit *l, struct ae_setting *user,
			   const struct ae_setting *set, struct ae_setting *out)
{
	u32 one = 1 << q, max_it = l->max.it << q, min_it = l->min.it << q, it = 0, ag = 0, isp = 0, gain;
	u32 least = fix_point_mult2_32(q, fix_point_mult2_32(q, l->min.again, l->min.isp_dgain), min_it);
	u64 e;

	if (fixed & FIX_IT)
		it = ae_user_value(&user->it, fixed == FIX_ALL ? user->it : set->it, l->min.it, l->max.it) << q;
	if (fixed & FIX_AGAIN)
		ag = ae_user_value(&user->again, user->again, l->min.again, l->max.again);
	if (fixed & FIX_ISP_DGAIN)
		isp = ae_user_value(&user->isp_dgain, fixed == FIX_ALL ? user->isp_dgain : set->isp_dgain,
				    l->min.isp_dgain, l->max.isp_dgain);

	/* The firmware multiplies the gains that it finds here by the least gains, which ev contains already. */
	switch (fixed) {
	case FIX_IT:
		e = fix_point_div_64(q, ev, it);
		ag = one;
		isp = one;
		if (e > one) {
			ag = e;
			if (e > l->max.again) {
				ag = l->max.again;
				isp = l->max.isp_dgain;
				if (e <= fix_point_mult2_32(q, ag, isp))
					isp = fix_point_div_32(q, e, ag);
			}
		}
		ag = fix_point_mult2_32(q, ag, l->min.again);
		isp = fix_point_mult2_32(q, isp, l->min.isp_dgain);
		break;
	case FIX_AGAIN:
		e = fix_point_div_64(q, ev, ag);
		it = min_it;
		gain = one;
		if (e > least)
			it = ae_split_time(q, e, max_it, fix_point_div_32(q, l->max.isp_dgain, l->min.isp_dgain),
					   &gain);
		isp = fix_point_mult2_32(q, gain, l->min.isp_dgain);
		break;
	case FIX_ISP_DGAIN:
		e = fix_point_div_64(q, ev, isp);
		it = min_it;
		gain = l->min.again;
		if (e > least)
			it = ae_split_time(q, e, max_it, fix_point_div_32(q, l->max.again, l->min.again), &gain);
		ag = fix_point_mult2_32(q, gain, l->min.again);
		break;
	case FIX_IT | FIX_AGAIN:
		e = fix_point_div_64(q, ev, fix_point_mult2_32(q, it, ag));
		isp = clamp_t(u64, e, l->min.isp_dgain, l->max.isp_dgain);
		isp = fix_point_mult2_32(q, isp, l->min.isp_dgain);
		break;
	case FIX_IT | FIX_ISP_DGAIN:
		e = fix_point_div_64(q, ev, fix_point_mult2_32(q, it, isp));
		ag = clamp_t(u64, e, l->min.again, l->max.again);
		ag = fix_point_mult2_32(q, ag, l->min.again);
		break;
	case FIX_AGAIN | FIX_ISP_DGAIN:
		e = fix_point_div_64(q, ev, fix_point_mult2_32(q, ag, isp));
		it = min_it;
		if (e > least)
			it = e <= max_it ? (u32)e >> q << q : max_it;
		break;
	}
	out->it = it >> q;
	out->again = ag;
	out->isp_dgain = isp;
}

static u32 ae_fixed_settings(const struct ae_manual *m, u8 all)
{
	if (all == 1)
		return FIX_ALL;
	return m->it | m->again << 1 | m->isp_dgain << 2;
}

/* time and gains if nothing is fixed; time in steps of the light's half period. Returns 1 at the limit. */
static int ae_split_deflicker(int vi, u64 e, const struct ae_limit *l, u32 max_ag, u32 max_dg, u32 target,
			      u32 *it, u32 *ag, u32 *dg)
{
	const struct ae_param *p = ae_info[vi]->param;
	const struct ae_state *s = ae_info[vi]->state;
	const u32 *lut = s->deflick_lut, *flicker = p->deflicker_para;
	u32 q = p->exp_ctrl[CTRL_POINT], nodes = min_t(u32, s->nodes_num, AE_FLICKER_NODES - 1);
	u32 first = lut[0] << q, max_it = l->max.it << q, r, i;

	if (e < first) {
		/* less than one period: flicker, or too bright, or something between them */
		if (flicker[FLICKER_BELOW] == 0) {
			*it = (u32)e >> q << q;
			ae_split_gain(q, fix_point_div_32(q, e, *it), max_ag, max_dg, ag, dg);
		} else if (flicker[FLICKER_BELOW] == 1) {
			*it = first;
		} else {
			r = fix_point_div_32(q, flicker[FLICKER_BELOW_LUMA] << q, target << q);
			*it = min(fix_point_mult2_32(q, first, r) >> q << q, first);
			if (*it <= e) {
				*it = (u32)e >> q << q;
				*ag = fix_point_div_32(q, e, *it);
			}
		}
		return 0;
	}

	/* the last step that the longest time allows, then the last one below e */
	r = fix_point_div_32(q, lut[nodes] << q, l->min.it << q);
	while (r > (20 << q) + max_it) {
		if (nodes <= 1) {	/* from 0 it went on below the table */
			nodes = 1;
			break;
		}
		nodes--;
		r = lut[nodes] << q;
	}
	for (i = 1; i <= nodes && lut[i] << q <= e; i++)
		;
	*it = min(lut[i - 1] << q, max_it);
	*ag = fix_point_div_32(q, e, *it);
	if (*ag <= max_ag)
		return 0;
	*dg = min(fix_point_div_32(q, *ag, max_ag), max_dg);
	*ag = max_ag;
	return 1;
}

/* Splits exposure value ev into time and gains. */
void tisp_ae_ev_alloc_calc(int vi, u64 ev, struct ae_setting *out, u32 target)
{
	const struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	struct ae_cache *c = ae_cache[vi];
	const struct ae_limit *l = &c->limit;
	u32 q = p->exp_ctrl[CTRL_POINT], fixed = ae_fixed_settings(&c->manual, c->manual_all);
	u32 one = 1 << q, max_it = l->max.it << q, it, ag = one, dg = one;
	u32 min_gain, max_ag, max_dg;
	int limited = 0;
	u64 e;

	if (fixed) {
		ae_split_fixed(q, ev, fixed, l, &s->user, &c->set, out);
		c->limit_cnt = 0;
		return;
	}

	/* from here on relative to the least gains */
	min_gain = fix_point_mult2_32(q, l->min.again, l->min.isp_dgain);
	max_ag = fix_point_div_32(q, l->max.again, l->min.again);
	max_dg = fix_point_div_32(q, l->max.isp_dgain, l->min.isp_dgain);
	e = fix_point_div_64(q, ev, min_gain);
	if (p->deflicker_para[FLICKER_ENABLE] == 1) {
		limited = ae_split_deflicker(vi, e, l, max_ag, max_dg, target, &it, &ag, &dg);
	} else if (ev <= fix_point_mult2_32(q, min_gain, l->min.it << q)) {
		it = l->min.it << q;
		/* and once more below */
		ag = l->min.again;
		dg = l->min.isp_dgain;
	} else if (e <= max_it) {
		it = (u32)e >> q << q;
		ae_split_gain(q, fix_point_div_32(q, e, it), max_ag, max_dg, &ag, &dg);
	} else {
		it = max_it;
		if (e <= fix_point_mult2_32(q, max_it, max_ag)) {
			ag = fix_point_div_64(q, e, max_it);
		} else {
			ag = max_ag;
			dg = max_dg;
			if (e <= fix_point_mult3_64(q, max_it, max_ag, max_dg))
				dg = fix_point_div_64(q, e, fix_point_mult2_64(q, max_it, max_ag));
			else
				limited = 1;
		}
	}
	out->it = it >> q;
	out->again = fix_point_mult2_32(q, ag, l->min.again);
	out->isp_dgain = fix_point_mult2_32(q, dg, l->min.isp_dgain);

	/* at the limit there is nothing more to do */
	if (!limited)
		c->limit_cnt = 0;
	else if (++c->limit_cnt > p->exp_parameter[EXP_LIMIT_FRAMES])
		s->stable = 1;
}

/* The same for the short exposure. Its time is so short that the light's flicker shows anyway. */
void tisp_ae_short_ev_alloc_calc(int vi, u64 ev, struct ae_setting *out)
{
	const struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	struct ae_cache *c = ae_cache[vi];
	const struct ae_limit *l = &c->limit_short;
	u32 q = p->exp_ctrl[CTRL_POINT], one = 1 << q, fixed;
	u32 max_it = l->max.it << q, it, ag = one, dg = one, min_gain, max_ag, max_dg, r;
	u64 e;

	if (p->wdr_cfg[WDR_SAME_AGAIN] == 1) {
		c->manual_short.again = 1;
		s->user_short.again = c->set.again;
	}
	fixed = ae_fixed_settings(&c->manual_short, c->manual_all);
	if (fixed) {
		ae_split_fixed(q, ev, fixed, l, &s->user_short, &c->set_short, out);
		return;
	}

	min_gain = fix_point_mult2_32(q, l->min.again, l->min.isp_dgain);
	max_ag = fix_point_div_32(q, l->max.again, l->min.again);
	max_dg = fix_point_div_32(q, l->max.isp_dgain, l->min.isp_dgain);
	e = fix_point_div_64(q, ev, min_gain);
	if (ev <= fix_point_mult2_32(q, min_gain, l->min.it << q)) {
		it = l->min.it;		/* not << q, so the result is 0 lines */
		ag = l->min.again;
		dg = l->min.isp_dgain;
	} else if (e <= max_it) {
		it = (u32)e >> q << q;
		ae_split_gain(q, fix_point_div_32(q, e, it), max_ag, max_dg, &ag, &dg);
	} else {
		it = max_it;
		r = fix_point_mult2_32(q, max_it, max_ag);
		if (e <= r) {
			ag = fix_point_div_32(q, e, max_it);
		} else {
			ag = max_ag;
			dg = max_dg;
			if (e <= fix_point_mult3_32(q, max_it, max_ag, max_dg))
				dg = fix_point_div_32(q, e, r);
		}
	}
	out->it = it >> q;
	out->again = fix_point_mult2_32(q, ag, l->min.again);
	out->isp_dgain = fix_point_mult2_32(q, dg, l->min.isp_dgain);
}

/* the control loop: from the frame's means to the new settings */
void tisp_ae_tune(u8 vi, const struct ae_mean *m)
{
	struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	struct ae_cache *c = ae_cache[vi];
	const u32 *tol = p->stable_tol;
	u32 q = p->exp_ctrl[CTRL_POINT], mean = m->mean;
	u32 was_stable = s->stable, scene = s->scene, aim = 0, ratio;
	u32 down = p->ev_step[STEP_DOWN], up = p->ev_step[STEP_UP];
	u64 ev = fix_point_mult3_64(q, s->last.again, s->last.isp_dgain, (u64)s->last.it << q), want;
	struct ae_setting set = { 0 };

	ae_apply_comp(p);
	memmove(s->mean_history, s->mean_history + 1, sizeof(s->mean_history) - sizeof(u32));
	s->mean_history[ARRAY_SIZE(s->mean_history) - 1] = mean;
	if (!s->started) {
		ev = max_t(u64, p->ev_start << 10, 1 << q);
		s->started = 1;
		s->stable = 0;
		s->target = tisp_ae_long_target(ev, p->comp_ev_list, p->comp_at_list, q);
	}

	ratio = fix_point_div_32(q, s->target << q, mean << q);
	want = fix_point_mult2_64(q, ev, ratio);
	if (s->stable == 1) {
		if (ratio < tol[TOL_RATIO_HIGH] && ratio > tol[TOL_RATIO_LOW])
			aim = s->target;
		else
			s->stable = 0;
	}
	s->mean = mean;

	if (s->stable && !c->changed)
		goto out;
	if (mean >= s->target - tol[TOL_LUMA_BELOW] && mean <= s->target + tol[TOL_LUMA_ABOVE] && !c->changed) {
		s->stable = 1;
		goto out;
	}
	aim = tisp_ae_long_target(want, p->comp_ev_list, p->comp_at_list, q);
	s->target = aim;
	tisp_ae_calc_convergence_speed(m->ratio, &down, &up, p->exp_parameter[
				       p->deflicker_para[FLICKER_ENABLE] == 1 ? EXP_TUNE_DEFLICKER : EXP_TUNE],
				       q, q << 10);	/* meant to be 1.0 */
	tisp_ae_ev_alloc_calc(vi, ae_step_ev(q, ev, mean, aim, p->ev_step, down, up), &set, aim);
	c->set.it = set.it;
	c->set.again = set.again;
	c->set.isp_dgain = set.isp_dgain;
out:
	if (s->stable == 0 && was_stable != 1)
		scene = ae_judge_scene(p, s, m, mean < aim, scene);
	s->scene = scene;
}

int tisp_ae_algorithm(u8 vi)
{
	const struct ae_info *a = ae_info[vi];
	const u32 *par = a->param->scene_para;
	u32 mode = par[SCENE_MODE], scene = a->state->scene, wd = 1, ws = 1;
	struct ae_mean m;

	if (mode == 1 || (mode && scene <= 2)) {
		int n = mode == 1 ? 0 : 2 - scene;

		wd = par[SCENE_WEIGHTS + n * 2];
		ws = par[SCENE_WEIGHTS + n * 2 + 1];
	}
	tisp_ae_weight_mean(vi, wd, ws, &m);
	tisp_ae_tune(vi, &m);
	return 0;
}

/* ---- setting the results ---- */

int tisp_ae_long_set_sensor_integration_time(u8 vi)
{
	sensor_ctrl[vi].set_integration_time(vi, ae_cache[vi]->set.it);
	return 0;
}

int tisp_ae_short_set_sensor_integration_time(u8 vi)
{
	return 0;
}

/* these two return the gain that the sensor really gives */
u32 tisp_set_sensor_analog_gain(u8 vi, u32 gain)
{
	struct tisp_sensor_regs regs = { .vi = vi };

	gain = log2_to_gain(sensor_ctrl[vi].alloc_again(gain_to_log2(gain), &regs));
	sensor_ctrl[vi].set_again(vi, regs.again);
	return gain;
}

/* nothing writes the register value */
u32 tisp_set_sensor_short_analog_gain(u8 vi, u32 gain)
{
	struct tisp_sensor_regs regs = { .vi = vi };

	return log2_to_gain(sensor_ctrl[vi].alloc_again_short(gain_to_log2(gain), &regs));
}

/* the ISP's gain makes up for what the sensor's steps of analog gain lose */
static u32 ae_rest_dgain(int vi, const struct ae_setting *set, u32 real, u32 max_dgain)
{
	u32 q = ae_info[vi]->param->exp_ctrl[CTRL_POINT];
	u32 dg = fix_point_div_32(q, fix_point_mult2_32(q, set->again, set->isp_dgain), real);

	return min(dg, max_dgain);
}

int tisp_set_ae_long_ag(u8 vi)
{
	struct ae_cache *c = ae_cache[vi];
	u32 real;

	if (ae_info[vi]->state->last.again == c->set.again)
		return 0;
	real = tisp_set_sensor_analog_gain(vi, c->set.again);
	if (!c->manual.isp_dgain && !c->manual_all)
		c->set.isp_dgain = ae_rest_dgain(vi, &c->set, real, c->limit.max.isp_dgain);
	c->set.again = real;
	return 0;
}

int tisp_set_ae_short_ag(u8 vi)
{
	struct ae_cache *c = ae_cache[vi];
	u32 real;

	if (ae_info[vi]->state->last_short.again == c->set_short.again)
		return 0;
	real = tisp_set_sensor_short_analog_gain(vi, c->set_short.again);
	if (!c->manual_short.isp_dgain && !c->manual_all)
		c->set_short.isp_dgain = ae_rest_dgain(vi, &c->set_short, real, c->limit_short.max.isp_dgain);
	c->set_short.again = real;
	return 0;
}

static void ae_append(u32 *history, u32 value)
{
	memmove(history, history + 1, 255 * sizeof(*history));
	history[255] = value;
}

/* sets time and gains, and tells the other modules what takes effect with the next frame */
int tisp_ae_long_ev_alloc(u8 vi)
{
	const struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	struct ae_cache *c = ae_cache[vi];
	struct tisp_ae_ctrls *ctrls = &tisp_ae_ctrls[vi];
	const struct ae_setting *set = &c->set;
	u32 q = p->exp_ctrl[CTRL_POINT], delay = ae_delay(p), log2;
	int i;

	tisp_ae_long_set_sensor_integration_time(vi);
	tisp_set_ae_long_ag(vi);
	s->last.it = set->it;
	s->last.again = set->again;
	s->last.isp_dgain = set->isp_dgain;
	ae_append(s->it_history, set->it);
	ae_append(s->again_history, set->again);
	ae_append(s->isp_dgain_history, set->isp_dgain);

	for (i = delay + 1; i > 0; i--)
		c->ev[i] = c->ev[i - 1];
	c->ev[0] = fix_point_mult3_64(q, (u64)set->it << q, set->again, set->isp_dgain);
	ae_shift(c->tgain, delay + 1, fix_point_mult2_32(q, set->again, set->isp_dgain));
	ae_shift(c->again, delay + 1, set->again);
	ae_shift(c->isp_dgain, delay + 1, set->isp_dgain);

	ctrls->integration_time = s->last.it;
	ctrls->again = s->last.again;
	ctrls->isp_dgain = s->last.isp_dgain;
	ctrls->max_integration_time = p->limit.max.it;
	ctrls->max_again = p->limit.max.again;
	ctrls->max_isp_dgain = p->limit.max.isp_dgain;
	ctrls->min_integration_time = p->limit.min.it;
	ctrls->min_again = p->limit.min.again;
	ctrls->min_isp_dgain = p->limit.min.isp_dgain;

	dgain_double[vi] = c->isp_dgain[delay];

	s->ev = c->ev[delay + 1];
	ae_push_event(vi, TISP_EVENT_EV, s->ev);
	ctrls->ev = s->ev;

	log2 = gain_to_log2(c->tgain[delay + 1]);
	s->tgain = log2;
	ae_push_event(vi, TISP_EVENT_TGAIN, log2);
	ctrls->tgain_db = log2;

	log2 = gain_to_log2(c->again[delay + 1]);
	s->again = log2;
	ae_push_event(vi, TISP_EVENT_AGAIN, log2);
	ctrls->again_db = log2;
	return 0;
}

void tisp_ae_set_isp_dgain(u8 vi)
{
	u32 g = dgain_double[vi];

	g |= g << 16;
	system_reg_write(GIB_DGAIN, g);
	system_reg_write(GIB_DGAIN + 4, g);
	system_reg_write(DGAIN_UPDATE, 1);
}

/* all registers for the sensor's next picture; from the interrupt */
void tisp_ae_all_reg_cfg(u8 vi)
{
	const struct ae_bufs *b;
	int i;

	if (!tisp_vi_valid(vi))
		return;
	tisp_ae_set_isp_dgain(vi);
	system_reg_write(AE_ZONE_CONFIG, ae_zone_num_start[vi]);
	system_reg_write(AE_ZONE_H_SIZE, ae_hor_zone_size_14[vi]);
	system_reg_write(AE_ZONE_H_SIZE + 4, ae_hor_zone_size_58[vi]);
	system_reg_write(AE_ZONE_H_SIZE + 8, ae_hor_zone_size_912[vi]);
	system_reg_write(AE_ZONE_H_SIZE + 12, ae_hor_zone_size_1315[vi]);
	system_reg_write(AE_ZONE_V_SIZE, ae_ver_zone_size_14[vi]);
	system_reg_write(AE_ZONE_V_SIZE + 4, ae_ver_zone_size_58[vi]);
	system_reg_write(AE_ZONE_V_SIZE + 8, ae_ver_zone_size_912[vi]);
	system_reg_write(AE_ZONE_V_SIZE + 12, ae_ver_zone_size_1315[vi]);
	system_reg_write(AE_THRESHOLDS, ae_lum_th_freq[vi]);
	b = ae_buf_info[vi];
	if (!b)		/* stopped: was not checked */
		return;
	for (i = 0; i < AE_DMA_BUFS; i++)
		system_reg_write(AE_STATIC_ADDR + i * 4, b->zone.paddr);
	for (i = 0; i < AE_DMA_BUFS; i++)
		system_reg_write(AE_HIST_ADDR + i * 4, b->hist.paddr);
}

/*
 * The short exposure's value for the long one's on a curve of 15 points.
 *
 * The firmware has the curves one after the other, and takes their first
 * ten points and then what follows: ae1_ev_list goes on with comp_ev_list,
 * which goes on with the result of this.
 */
static u32 ae_short_curve(struct ae_param *p, u64 ev, u32 q)
{
	const u32 *from = (const u32 *)p + offsetof(struct ae_param, ae1_ev_list) / 4;
	const u32 *xs = (const u32 *)p + offsetof(struct ae_param, comp_ev_list) / 4;
	u32 *ys = p->ae1_comp_ev_list;
	int i;

	for (i = 0; i < AE_SHORT_NODES; i++) {
		u32 v = from[i];

		if (p->comp_param[COMP_ENABLE] == 1)
			v = v * p->comp_param[COMP_EV_SHORT] >> 7;
		ys[i] = v ? v : 1;
	}
	if (ev <= xs[0] << q)
		return ys[0];
	if (ev >= xs[AE_SHORT_NODES - 1] << q)
		return ys[AE_SHORT_NODES - 1];
	for (i = 0; i < AE_SHORT_NODES - 1; i++)
		if (ev >= xs[i] << q && ev <= xs[i + 1] << q)
			break;
	if (i == AE_SHORT_NODES - 1)
		i = 0;
	return tisp_ae_lib_bilinear_intp(ev >> q, xs[i], xs[i + 1], ys[i], ys[i + 1]);
}

int tisp_ae_short_expt(u8 vi)
{
	struct ae_param *p = ae_info[vi]->param;
	struct ae_cache *c = ae_cache[vi];
	struct ae_setting set = { .it = 1, .again = GAIN_ONE, .isp_dgain = GAIN_ONE };
	u32 q = p->exp_ctrl[CTRL_POINT];
	u64 ev = fix_point_mult3_64(q, (u64)c->set.it << q, c->set.again, c->set.isp_dgain);

	if (p->wdr_cfg[WDR_RATIO_MODE])
		ev = fix_point_div_64(q, ev, (u64)p->wdr_cfg[WDR_RATIO] << q);
	else
		ev = (u64)ae_short_curve(p, ev, q) << q;
	tisp_ae_short_ev_alloc_calc(vi, max_t(u64, ev, 1 << q), &set);
	c->set_short.it = set.it;
	c->set_short.again = set.again;
	c->set_short.isp_dgain = set.isp_dgain;
	return 0;
}

int tisp_ae_short_ev_alloc(u8 vi)
{
	const struct ae_param *p = ae_info[vi]->param;
	struct ae_state *s = ae_info[vi]->state;
	struct ae_cache *c = ae_cache[vi];
	const struct ae_setting *set = &c->set_short;
	u32 q = p->exp_ctrl[CTRL_POINT], delay = ae_delay(p), dg;

	if (s->stable && !c->changed)
		return 0;
	tisp_ae_short_expt(vi);
	if (p->wdr_cfg[WDR_SAME_AGAIN] != 1)
		tisp_set_ae_short_ag(vi);
	s->last_short.it = set->it;
	s->last_short.again = set->again;
	s->last_short.isp_dgain = set->isp_dgain;
	ae_shift(c->ev_short, delay + 1, fix_point_mult3_32(q, set->it << q, set->again, set->isp_dgain));
	ae_shift(c->tgain_short, delay + 1, fix_point_mult2_32(q, set->again, set->isp_dgain));
	ae_shift(c->isp_dgain_short, delay + 1, set->isp_dgain);

	dg = c->isp_dgain_short[delay];
	system_reg_write(GB_DGAIN_SHORT, dg << 16 | dg);
	system_reg_write(GB_DGAIN_SHORT + 4, dg << 16 | dg);

	s->ev_short = c->ev_short[delay + 1];
	ae_push_event(vi, TISP_EVENT_EV, s->ev_short);
	s->tgain_short = gain_to_log2(c->tgain_short[delay + 1]);
	ae_push_event(vi, TISP_EVENT_TGAIN, s->tgain_short);
	return 0;
}

/* ---- once per frame ---- */

/* the borders and the numbers of zones; the original copied 8 bytes more, from behind the struct */
static void ae_copy_hist_config(struct tisp_ae_statis *to, const struct tisp_ae_statis *from)
{
	memcpy(to->hist_nodes, from->hist_nodes, sizeof(to->hist_nodes));
	to->zone_hor = from->zone_hor;
	to->zone_ver = from->zone_ver;
}

/*
 * Works out the user's histogram: in pixels (the hardware sees every fourth),
 * and five ranges between four borders, with a sum of 65535.
 */
void api_ae_long_process(u8 vi)
{
	const struct ae_state *s = ae_info[vi]->state;
	struct tisp_ae_statis *h = &tisp_ae_hist[vi], *last = &tisp_ae_hist_last[vi];
	u32 *bin = h->hist_5bin, total, rest = 0;
	unsigned long flags;
	int i, n;

	memcpy(h->hist, s->hist, sizeof(h->hist));
	private_spin_lock_irqsave(&slock_hist, flags);
	ae_copy_hist_config(h, last);
	private_spin_unlock_irqrestore(&slock_hist, flags);

	/* a range that starts after its end is empty */
	for (n = 0; n < 5; n++) {
		int first = n ? h->hist_nodes[n - 1] : 0, end = n < 4 ? h->hist_nodes[n] : AE_HIST_BINS;

		bin[n] = 0;
		for (i = first; i < end; i++)
			bin[n] += s->hist[i];
	}

	total = bin[0] + bin[1] + bin[2] + bin[3] + bin[4];
	if (total == 0) {
		bin[0] = 0xffff;
	} else {
		for (n = 1; n < 5; n++)
			bin[n] = fix_point_div(0, fix_point_mult2(0, bin[n], 0xffff), total);
		bin[0] = 0xffff - bin[4] - (bin[1] + bin[2] + bin[3]);
	}

	private_spin_lock_irqsave(&slock_hist, flags);
	for (i = 1; i < AE_HIST_BINS; i++) {
		last->hist[i] = h->hist[i] * 4;
		rest += last->hist[i];
	}
	last->hist[0] = s->width * s->height - rest;
	memcpy(last->hist_5bin, h->hist_5bin, sizeof(h->hist_5bin));
	private_spin_unlock_irqrestore(&slock_hist, flags);
}

/* the firmware thread calls it when a frame's zones are there */
int tisp_ae_calc_process(u8 vi)
{
	struct ae_cache *c;

	if (!ae_get_info(vi))
		return 0;
	c = ae_cache[vi];
	if (!ta_custom_en[vi] && c->changed)
		tisp_ae_par_update_trig(vi);
	tisp_ae_algorithm(vi);
	if (!ta_custom_en[vi]) {
		tisp_ae_long_ev_alloc(vi);
		if (ae_info[vi]->short_en == 1)
			tisp_ae_short_ev_alloc(vi);
	}
	c->changed = 0;
	api_ae_long_process(vi);
	return 0;
}

/* ---- start and stop ---- */

int tisp_ae_init(int vi, u32 height, u32 width, u16 min_integration_time, u32 unused,
		 u16 min_integration_time_short, u32 unused_short, u8 sensor_num)
{
	struct ae_info *a;
	int ret;

	ae_check_layout();
	if (!tisp_vi_valid(vi))
		return -EINVAL;
	tisp_ae_deinit(vi);	/* the original lost the memory if it was not stopped before */
	ret = sensor_num == 1 ? tisp_ae_malloc_cfg(vi) : tisp_ae_multi_sensor_malloc_cfg(vi);
	if (ret)
		return ret;
	a = private_kmalloc(sizeof(*a), GFP_KERNEL);
	if (a) {
		memset(a, 0, sizeof(*a));
		a->state = private_kmalloc(sizeof(*a->state), GFP_KERNEL);
		a->param = private_vmalloc(sizeof(*a->param));
	}
	if (!a || !a->state || !a->param) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		if (a) {
			private_kfree(a->state);
			private_vfree(a->param);
			private_kfree(a);
		}
		tisp_ae_deinit(vi);
		return -ENOMEM;
	}
	memset(a->state, 0, sizeof(*a->state));
	memset(a->param, 0, sizeof(*a->param));
	ae_info[vi] = a;
	ae_load_params(vi);

	system_irq_func_set(vi, AE_HIST_IRQ, tisp_ae_interrupt_hist);
	system_irq_func_set(vi, AE_STATIC_IRQ, tisp_ae_interrupt_static);
	tisp_event_set_cb(vi, TISP_EVENT_AE, tisp_ae_calc_process);
	return 0;
}

void tisp_ae_deinit(u8 vi)
{
	struct ae_bufs *b;
	struct ae_info *a;

	if (!tisp_vi_valid(vi))
		return;
	b = ae_buf_info[vi];
	ae_buf_info[vi] = NULL;
	if (b) {
		private_kfree(b->zone.vaddr);
		private_kfree(b);
	}
	a = ae_info[vi];
	ae_info[vi] = NULL;
	if (a) {
		void *param = a->param;

		private_kfree(a->state);
		private_kfree(a);
		private_vfree(param);	/* the original forgot it */
	}
}

/* ---- for the tuning tool ---- */

/* the arrays in the tool's messages: in struct ae_param, or a global one */
struct ae_array {
	void *data;
	u16 offset;
	u16 size;
};

#define AE_GLOBAL(a)		{ .data = (a), .size = sizeof(a) }
#define AE_OWN(field)		{ .offset = offsetof(struct ae_param, field), \
				  .size = sizeof(((struct ae_param *)0)->field) }

static const struct ae_array ae_arrays[] = {
	AE_OWN(ae_parameter),
	/* ae_exp_th in the file, with the limits in another order */
	AE_OWN(limit),
	AE_OWN(limit_short),
	AE_OWN(reserved1),
	AE_GLOBAL(_AePointPos),
	AE_OWN(exp_parameter),
	AE_OWN(ev_step),
	AE_OWN(stable_tol),
	AE_OWN(ev_list),
	AE_GLOBAL(_lum_list),
	AE_OWN(at_list),
	AE_OWN(deflicker_para),
	AE_OWN(flicker_t),
	AE_OWN(scene_para),
	AE_OWN(scene_mode_th),
	AE_GLOBAL(_log2_lut),
	AE_GLOBAL(_weight_lut),
	AE_OWN(zone_weight),
	AE_GLOBAL(_scene_roui_weight),
	AE_OWN(roi_weight),
	AE_GLOBAL(_ae_result),
	AE_GLOBAL(_ae_stat),
	AE_GLOBAL(_ae_wm_q),
	AE_OWN(comp_param),
	AE_OWN(comp_ev_list),
	AE_GLOBAL(ae_comp_at_list),
	AE_GLOBAL(ae_extra_at_list),
	AE_GLOBAL(ae1_ev_list),
	AE_GLOBAL(ae0_ev_list_wdr),
	AE_GLOBAL(_lum_list_wdr),
	AE_GLOBAL(_at_list_wdr),
	AE_GLOBAL(_scene_para_wdr),
	AE_GLOBAL(ae_scene_mode_th_wdr),
	AE_GLOBAL(ae_comp_param_wdr),
	AE_GLOBAL(ae_extra_at_list_wdr),
	/* its first ten points */
	{ .offset = offsetof(struct ae_param, ae1_comp_ev_list), .size = AE_NODES * sizeof(u32) },
};

static void *ae_array_data(const struct ae_array *a, struct ae_param *p)
{
	return a->data ? a->data : (void *)p + a->offset;
}

int tisp_ae_param_array_get(u8 vi, void *buf, int *size)
{
	struct ae_info *a = ae_get_info(vi);
	const struct ae_cache *c;
	struct ae_state *s;
	int i;

	*size = 0;
	if (!a)
		return -1;
	c = ae_cache[vi];
	s = a->state;
	s->manual = c->manual;
	s->manual_short = c->manual_short;
	s->manual_all = c->manual_all;
	s->user = c->set;
	s->user_short = c->set_short;

	_ae_result[0] = s->user.it;
	_ae_result[1] = s->user.again;
	_ae_result[2] = s->user.isp_dgain;
	_ae_result[3] = s->user_short.it;
	_ae_result[4] = s->user_short.again;
	_ae_result[5] = s->user_short.isp_dgain;
	_ae_stat[0] = s->target;
	_ae_stat[1] = s->stable;
	_ae_stat[2] = s->mean;
	_ae_stat[3] = s->scene;

	for (i = 0; i < ARRAY_SIZE(ae_arrays); i++) {
		memcpy(buf + *size, ae_array_data(&ae_arrays[i], a->param), ae_arrays[i].size);
		*size += ae_arrays[i].size;
	}
	memcpy(buf + *size, s, sizeof(*s));
	*size += sizeof(*s);
	return 0;
}

int tisp_ae_param_array_set(u8 vi, void *buf)
{
	struct ae_info *a = ae_get_info(vi);
	int i;

	if (!a)
		return -1;
	for (i = 0; i < ARRAY_SIZE(ae_arrays); i++) {
		memcpy(ae_array_data(&ae_arrays[i], a->param), buf, ae_arrays[i].size);
		buf += ae_arrays[i].size;
	}
	memcpy(a->state, buf, sizeof(*a->state));
	ae_cache[vi]->changed = 1;
	tisp_ae_set_hardware_param(vi);
	return 0;
}

static int ae_api_set(int vi, size_t offset, const void *buf, size_t size)
{
	struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	memcpy((void *)a->param + offset, buf, size);
	ae_cache[vi]->changed = 1;
	return 0;
}

static int ae_api_get(int vi, size_t offset, void *buf, int *size, size_t n)
{
	const struct ae_info *a = ae_get_info(vi);

	*size = 0;
	if (!a)
		return -1;
	memcpy(buf, (const void *)a->param + offset, n);
	*size = n;
	return 0;
}

#define AE_API_SET(vi, field, buf) \
	ae_api_set(vi, offsetof(struct ae_param, field), buf, sizeof(((struct ae_param *)0)->field))
#define AE_API_GET(vi, field, buf, size) \
	ae_api_get(vi, offsetof(struct ae_param, field), buf, size, sizeof(((struct ae_param *)0)->field))

int tisp_api_ae_deflick_para_set(int vi, const void *buf)
{
	return AE_API_SET(vi, deflicker_para, buf);
}

/* does not go to flicker_t, but to deflicker_para and the three words after it */
int tisp_api_ae_flick_t_set(int vi, const void *buf)
{
	return ae_api_set(vi, offsetof(struct ae_param, deflicker_para), buf, 6 * sizeof(u32));
}

int tisp_api_ae_scene_pare_set(int vi, const void *buf)
{
	return AE_API_SET(vi, scene_para, buf);
}

int tisp_api_ae_scene_pare_get(int vi, void *buf, int *size)
{
	return AE_API_GET(vi, scene_para, buf, size);
}

/* has no effect: the weights in use are those that "get" shows and "roui" sets */
int tisp_api_ae_roi_weight_set(int vi, const void *buf)
{
	if (!ae_get_info(vi))
		return -1;
	memcpy(_scene_roi_weight, buf, sizeof(_scene_roi_weight));
	ae_cache[vi]->changed = 1;
	return 0;
}

int tisp_api_ae_roi_weight_get(int vi, void *buf, int *size)
{
	return AE_API_GET(vi, roi_weight, buf, size);
}

int tisp_api_ae_roui_weight_set(int vi, const void *buf)
{
	return AE_API_SET(vi, roi_weight, buf);
}

int tisp_api_ae_zone_weight_set(int vi, const void *buf)
{
	return AE_API_SET(vi, zone_weight, buf);
}

int tisp_api_ae_zone_weight_get(int vi, void *buf, int *size)
{
	return AE_API_GET(vi, zone_weight, buf, size);
}

/* ---- for the user ---- */

int tisp_ae_get_hist_custome(u8 vi, struct tisp_ae_statis *hist)
{
	unsigned long flags;

	if (!tisp_vi_valid(vi))
		return -1;
	private_spin_lock_irqsave(&slock_hist, flags);
	memcpy(hist, &tisp_ae_hist_last[vi], sizeof(*hist));
	private_spin_unlock_irqrestore(&slock_hist, flags);
	return 0;
}

/* only the borders of the ranges can be set */
int tisp_ae_set_hist_custome(u8 vi, struct tisp_ae_statis hist)
{
	unsigned long flags;

	if (!tisp_vi_valid(vi))
		return -1;
	private_spin_lock_irqsave(&slock_hist, flags);
	memcpy(tisp_ae_hist_last[vi].hist_nodes, hist.hist_nodes, sizeof(hist.hist_nodes));
	private_spin_unlock_irqrestore(&slock_hist, flags);
	return 0;
}

int tisp_ae_get_y_zone(u8 vi, void *buf)
{
	const struct ae_info *a = ae_get_info(vi);
	unsigned long flags;

	if (!a)
		return -1;
	private_spin_lock_irqsave(&slock_stas, flags);
	memcpy(buf, a->state->zone, sizeof(a->state->zone));
	private_spin_unlock_irqrestore(&slock_stas, flags);
	return 0;
}

int tisp_ae_g_min(u8 vi, u32 *min)
{
	const struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	min[0] = a->param->limit.min.it;
	min[1] = a->param->limit.min.again;
	min[2] = a->param->limit_short.min.it;
	min[3] = a->param->limit_short.min.again;
	return 0;
}

int tisp_ae_s_min(u8 vi, struct tisp_ae_min min)
{
	struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	a->param->limit.min.it = min.integration_time;
	a->param->limit.min.again = min.again;
	a->param->limit_short.min.it = min.integration_time_short;
	a->param->limit_short.min.again = min.again_short;
	return 0;
}

/* all limits; they count as far as exp_sel says so */
int tisp_ae_min_max_set(u8 vi, struct tisp_ae_ctrls s)
{
	struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	a->param->limit = (struct ae_limit) {
		.min = { s.min_integration_time, s.min_again, s.min_dgain, s.min_isp_dgain },
		.max = { s.max_integration_time, s.max_again, s.max_dgain, s.max_isp_dgain },
	};
	a->param->limit_short = (struct ae_limit) {
		.min = { s.min_integration_time_short, s.min_again_short,
			 s.min_dgain_short, s.min_isp_dgain_short },
		.max = { s.max_integration_time_short, s.max_again_short,
			 s.max_dgain_short, s.max_isp_dgain_short },
	};
	ae_cache[vi]->changed = 1;
	return 0;
}

/* these two take a logarithm with 5 fraction bits */
int tiziano_ae_s_max_again(u8 vi, u32 gain)
{
	struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	a->param->limit.max.again = tisp_math_exp2(gain, 5, 10);
	ae_cache[vi]->changed = 1;
	return 0;
}

int tiziano_ae_s_max_isp_dgain(u8 vi, u32 gain)
{
	struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	a->param->limit.max.isp_dgain = tisp_math_exp2(gain, 5, 10);
	ae_cache[vi]->changed = 1;
	return 0;
}

/* exposure compensation, 0-255, 128 is none */
int tisp_ae_s_comp(u8 vi, u32 comp)
{
	struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	comp &= 0xff;
	ae_comp_x = comp;
	a->param->comp_param[COMP_ENABLE] = 1;
	a->param->comp_param[COMP_LUMA] = comp ? comp : 1;
	ae_cache[vi]->changed = 1;
	return 0;
}

void tisp_ae_g_comp(u8 vi, u8 *comp)
{
	*comp = ae_comp_x;
}

/* for the next start */
void tiziano_ae_s_ev_start(u8 vi, u32 ev)
{
	struct ae_info *a = ae_get_info(vi);

	if (a)
		a->param->ev_start = ev;
}

/* for the white balance: the mean as it would be without the ISP's gain */
void tisp_ae_mean_update(u8 vi, u32 *mean, u32 *dgain)
{
	const struct ae_info *a = ae_get_info(vi);
	u32 rows, cols, sum = 0, x, y;	/* the original's sum started with what was in the register */

	*mean = 0;
	*dgain = GAIN_ONE;
	if (!a)
		return;
	rows = ae_rows(a->param);
	cols = ae_cols(a->param);
	for (y = 0; y < rows; y++)
		for (x = 0; x < cols; x++)
			sum += a->state->zone[y * AE_MAX_NODES + x];
	*dgain = ae_cache[vi]->set.isp_dgain;
	*mean = (sum / (cols * rows) << 10) / *dgain;
}

void tisp_ae_g_luma(u8 vi, u8 *luma)
{
	const struct ae_info *a = ae_get_info(vi);
	u32 sum = 0;
	int i;

	*luma = 0;
	if (!a)
		return;
	for (i = 0; i < AE_HIST_BINS; i++)
		sum += i * a->state->hist[i];
	*luma = sum / (ae_rows(a->param) * ae_cols(a->param) * a->state->h_size[0] * a->state->v_size[0]);
}

int tisp_ae_get_antiflicker_step(u8 vi, u32 *step, u32 *num)
{
	const struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	tisp_ae_clac_deflicker_cfg(vi);
	if (a->param->deflicker_para[FLICKER_ENABLE] != 1)
		return -1;
	*num = a->state->nodes_num;
	memcpy(step, a->state->deflick_lut, sizeof(a->state->deflick_lut));
	return 0;
}

int tisp_ae_state_get(u8 vi, struct tisp_ae_state *state)
{
	const struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	state->luma_target = a->state->target;
	state->stable = a->state->stable != 0;
	state->luma = a->state->mean;
	return 0;
}

int tisp_ae_s_at_list(u8 vi, struct tisp_ae_at_list list)
{
	return AE_API_SET(vi, at_list, list.luma);
}

int tisp_ae_g_at_list(u8 vi, struct tisp_ae_at_list *list)
{
	const struct ae_info *a = ae_get_info(vi);

	if (!a)
		return -1;
	memcpy(list->luma, a->param->at_list, sizeof(list->luma));
	return 0;
}

int tisp_ae_manual_get(u8 vi, struct tisp_ae_ctrls *ctrls)
{
	if (!tisp_vi_valid(vi))
		return -1;
	memcpy(ctrls, &tisp_ae_ctrls[vi], sizeof(*ctrls));
	return 0;
}

static u32 ae_gain(u32 gain)
{
	return max_t(u32, gain, GAIN_ONE);
}

/* The settings count from the next time that something sets ae_cache's "changed". */
int tisp_ae_manual_set(u8 vi, struct tisp_ae_ctrls s)
{
	struct ae_info *a = ae_get_info(vi);
	struct ae_manual *m;
	struct ae_setting *user;

	if (!a)
		return -1;
	m = &a->state->manual;
	user = &a->state->user;
	tisp_ae_ctrls[vi].manual = s.manual;
	a->state->manual_all = s.manual != 0;
	if (s.manual) {
		user->it = s.integration_time;
		user->again = ae_gain(s.again);
		user->isp_dgain = ae_gain(s.isp_dgain);
		user->dgain = ae_gain(s.dgain);
		isp_printf(ISP_INFO_LEVEL, "ae_manual is %d:it is %d,ag is %d,sensor dgain is %d,isp dgain is %d\n",
			   s.manual, s.integration_time, s.again, s.dgain, s.isp_dgain);
		return 0;
	}
	m->it = s.integration_time_manual;
	if (s.integration_time_manual) {
		user->it = s.integration_time;
		isp_printf(ISP_INFO_LEVEL, "it_manual is %d:it is %d\n",
			   s.integration_time_manual, s.integration_time);
	}
	m->again = s.again_manual;
	if (s.again_manual) {
		user->again = ae_gain(s.again);
		isp_printf(ISP_INFO_LEVEL, "ag_manual is %d:ag is %d\n", s.again_manual, s.again);
	}
	m->isp_dgain = s.isp_dgain_manual;
	if (s.isp_dgain_manual) {
		user->isp_dgain = ae_gain(s.isp_dgain);
		isp_printf(ISP_INFO_LEVEL, "dg_manual is %d:isp dg is %d\n", s.isp_dgain_manual, s.isp_dgain);
	}
	m->dgain = s.dgain_manual;
	if (s.dgain_manual) {
		user->dgain = ae_gain(s.dgain);
		isp_printf(ISP_INFO_LEVEL, "sdg_manual is %d:sensor dg is %d\n", s.dgain_manual, s.dgain);
	}
	return 0;
}

/* ---- AE in user space ---- */

/* turns it on or off, and tells it the settings of now */
void tisp_ae_algo_init(u8 vi, int en, struct tisp_ae_algo_init *init)
{
	const struct ae_info *a = ae_get_info(vi);
	const struct ae_setting *user, *user_short, *min, *max, *min_short, *max_short;
	int i;

	if (!tisp_vi_valid(vi) || (en == 1 && !a))
		return;
	ta_custom_en[vi] = en;
	if (en != 1)
		return;
	user = &a->state->user;
	user_short = &a->state->user_short;
	min = &a->param->limit.min;
	max = &a->param->limit.max;
	min_short = &a->param->limit_short.min;
	max_short = &a->param->limit_short.max;

	init->ver = 0;
	init->integration_time = user->it;
	init->again = user->again;
	init->dgain = user->dgain;
	init->isp_dgain = user->isp_dgain;
	init->integration_time_short = user_short->it;
	init->again_short = user_short->again;
	init->dgain_short = user_short->dgain;
	init->isp_dgain_short = user_short->isp_dgain;
	init->min_integration_time = min->it;
	init->min_again = min->again;
	init->min_dgain = min->dgain;
	init->min_isp_dgain = min->isp_dgain;
	init->max_integration_time = max->it;
	init->max_again = max->again;
	init->max_dgain = max->dgain;
	init->max_isp_dgain = max->isp_dgain;
	init->min_integration_time_short = min_short->it;
	init->min_again_short = min_short->again;
	init->min_dgain_short = min_short->dgain;
	init->min_isp_dgain_short = min_short->isp_dgain;
	init->max_integration_time_short = max_short->it;
	init->max_again_short = max_short->again;
	init->max_dgain_short = max_short->dgain;
	init->max_isp_dgain_short = max_short->isp_dgain;
	for (i = 0; i < ARRAY_SIZE(init->reserved2); i++)
		init->reserved2[i] = 1;
	/* two words with the histogram's borders followed here, over the end of the caller's buffer */
	init->zone_hor = AE_MAX_NODES;
	init->zone_ver = AE_MAX_NODES;
	init->reserved3[0] = 0;		/* was stack content */
	init->reserved3[1] = 0;
}

/* does what the user's algorithm wants */
void tisp_ae_algo_handle(u8 vi, const struct tisp_ae_algo_attr *attr)
{
	struct ae_info *a = ae_get_info(vi);
	const struct tisp_sensor_ctrl *ctrl;
	struct tisp_sensor_regs regs = { .vi = vi };
	struct ae_setting *user;
	u32 it, again, dgain, isp, ev, tgain, log2;

	if (!a)
		return;
	ctrl = &sensor_ctrl[vi];
	user = &a->state->user;

	again = attr->again;
	it = ctrl->alloc_integration_time(attr->integration_time, &regs);
	if (it != attr->integration_time)
		again = fix_point_div_32(10, fix_point_mult2_32(10, again, attr->integration_time << 10), it << 10);
	ctrl->set_integration_time(vi, regs.integration_time);
	user->it = it;
	again = log2_to_gain(ctrl->alloc_again(gain_to_log2(again), &regs));
	ctrl->set_again(vi, regs.again);
	user->again = again;
	/* counts as wanted, whatever the sensor makes of it; the original never asked for the register value */
	log2 = gain_to_log2(attr->dgain);
	ctrl->alloc_dgain(log2, &regs);
	dgain = log2_to_gain(log2);
	ctrl->set_dgain(regs.dgain, &regs);
	user->dgain = dgain;
	/* the ISP adds what the sensor's gains lack */
	isp = fix_point_div_32(10, fix_point_mult2_32(10, attr->again, attr->dgain),
			       fix_point_mult2_32(10, again, dgain));
	isp = fix_point_mult2_32(10, attr->isp_dgain, isp);
	user->isp_dgain = isp;
	dgain_double[vi] = isp;

	ev = fix_point_mult2_32(10, fix_point_mult3_32(10, it << 10, again, dgain), isp);
	tgain = fix_point_mult3_32(10, again, dgain, isp);
	if (ev != ta_custom_ev[vi]) {
		ae_push_event(vi, TISP_EVENT_EV, ev);
		a->state->ev = ev;
		ta_custom_ev[vi] = ev;
	}
	if (tgain != ta_custom_tgain[vi]) {
		log2 = gain_to_log2(tgain);
		ae_push_event(vi, TISP_EVENT_TGAIN, log2);
		a->state->tgain = log2;
		ta_custom_tgain[vi] = tgain;
	}
	if (again != ta_custom_again[vi]) {
		log2 = gain_to_log2(again);
		ae_push_event(vi, TISP_EVENT_AGAIN, log2);
		a->state->again = log2;
		ta_custom_again[vi] = again;
	}
	a->state->manual_all = 1;
	ae_cache[vi]->changed = 1;
}
