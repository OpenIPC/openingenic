/*
 * T40 auto exposure. The hardware gives sums of luma and pixel counts for up
 * to 15 x 15 zones and a histogram. From these comes the mean luma, from it
 * the exposure value that leads to the target luma, and from that the
 * exposure time and the analog and digital gains. With WDR a second, short
 * exposure is a function of the first one. Each device has its own AE.
 *
 * Unless told otherwise, gains and exposure values are fixed point numbers
 * with pointpos[0] = 10 fraction bits. The arithmetic is modulo 2^32.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/completion.h>
#include <linux/spinlock.h>
#include "tiziano-3a.h"
#include "tiziano-ae.h"

/* registers; those of device 1 are AE_REGS further */
#define AE_REGS			0x200
#define AE_UPDATE		0x19000	/* 1: take the new values */
#define AE_ZONE_CONFIG		0x19004
#define AE_ZONE_H_SIZE		0x19008	/* 4 registers */
#define AE_ZONE_V_SIZE		0x19018	/* 4 registers */
#define AE_THRESHOLDS		0x19028
#define AE_DMA_INDEX		0x19050	/* the buffers written last: bits 0-1 histogram, 4-5 zones */
#define DGAIN_UPDATE(dev)	(0x8040 + (dev) * 0x80)

/* ISP_WDR_CTL: the short exposure has statistics of its own */
#define WDR_SHORT_STATIS(dev)	((dev) == TISP_MAIN ? 1 << 29 : 1 << 14)

#define AE_MAIN_STATIC_IRQ	4
#define AE_MAIN_HIST_IRQ	5
#define AE_MAIN_AI_IRQ		33
#define AE_SEC_STATIC_IRQ	46
#define AE_SEC_HIST_IRQ		47

/* interrupt results: both are "handled" to the caller */
#define AE_STATIC_DONE		1
#define AE_HIST_DONE		2

#define AE_STATIC_DMA_SIZE	0x1000
#define AE_HIST_DMA_SIZE	0x800

/* events that the core has no names for */
#define TISP_EVENT_MAIN_AE	1	/* a histogram is there */
#define TISP_EVENT_SEC_AE	24
#define TISP_EVENT_MAIN_AGAIN_SHORT	11
#define TISP_EVENT_SEC_AGAIN_SHORT	31

#define AE_SHOW_NUM		256	/* means in aeShowPar */
#define AE_MAX_DELAY		8	/* frames between setting a gain and its effect */
#define GAIN_ONE		0x400

/* the source of the statistics */
enum { AE_STATIS_LONG = 0, AE_STATIS_SHORT = 2 };

/* sums of luma and pixel counts per zone */
struct ae_zone_statis {
	u32 dark[AE_ZONES];
	u32 medium[AE_ZONES];
	u32 bright[AE_ZONES];
	u32 dark_cnt[AE_ZONES];
	u32 bright_cnt[AE_ZONES];
};

/* the settings of the last frames, the newest first */
struct ae_cache {
	u32 ev[AE_MAX_DELAY + 2];
	u32 tgain[AE_MAX_DELAY + 2];
	struct ae_set set[AE_MAX_DELAY + 2];
};

struct ae_flags {
	bool first;		/* the first frame with these settings: no smoothing, write all */
	bool short_first;
	bool restart;		/* leave the stable state */
	bool retarget;		/* not to be stable for a frame */
	bool force;		/* do the split again although the exposure value is the same */
	bool split_done;	/* false: also do it again */
	bool fill_cache;	/* fill all of the cache with the new settings */
	bool short_fill_cache;
};

/* a part of the picture (a face) that gets more weight */
struct ae_area {
	u32 enable;
	u32 cnt;		/* against switching too often */
	u32 left, right, top, bottom;
};
#define AE_AREA_CNT_ON		1010
#define AE_AREA_CNT_OFF		960

struct ae_state {
	struct ae_set set[AE_EXPOSURES];	/* the new settings */
	u16 deflick_lut[AE_FLICKER_NODES];	/* times without flicker, in lines */
	u16 nodes_num;				/* the last one of them */
	u32 scene_luma[AE_HISTORY];
	u16 width, height;			/* of the picture */
	u8 statis_type;				/* of the last interrupt */
	struct ae_area area;
	u32 scene_mode;				/* the tuning's, while there is an area */
	struct ae_flags flags;
	struct ae_cache cache[AE_EXPOSURES];
	u32 comp;				/* the user's exposure compensation */
	/* with infrared light the target is lower */
	u32 ir_en;
	u32 ir_luma;

	struct ae_zone_statis zones[AE_EXPOSURES];
	u32 ir[AE_ZONES];
	u32 hist[AE_HIST_BINS];
	u32 ir_hist[AE_HIST_BINS];
	/* the zones' mean luma, and a copy that is always complete */
	u32 zone_luma[AE_ZONES];
	u32 zone_luma_last[AE_ZONES];
	u32 short_zone_luma[AE_ZONES];
};

/* the settings that an algorithm in user space has made */
struct ae_custom {
	u32 enable;
	u32 ev;
	u32 tgain;
	u32 again;
	u32 ev_short;
	u32 tgain_short;
};

/* a device's AE */
struct ae_pipe {
	int dev;
	struct tisp_ae_ctrls *ctrls;
	struct tisp_ae_param *param;	/* a copy of the tuning parameters, and the results */
	struct ae_zone_config *zone;	/* the ones in use */
	struct ae_mode *mode;
	struct ae_state *state;
	u32 wdr_en;
	u32 ev_init_en;			/* only the lowest byte is used */
	u32 ev_init;			/* the first exposure value, integer */
	struct ae_custom custom;
	struct tisp_ae_param_now now;
	spinlock_t zone_lock;		/* for state->zone_luma_last */
	spinlock_t hist_lock;
	struct tisp_ae_statis hist;	/* for the user */
};

struct tisp_ae_ctrls tisp_ae_main_ctrls;
struct tisp_ae_ctrls tisp_ae_sec_ctrls;
u16 *aeShowPar[TISP_PIPE_NUM];

#define AE_PIPE(n, _dev, _ctrls)						\
	[_dev] = {								\
		.dev = _dev,							\
		.ctrls = _ctrls,						\
		.zone_lock = __SPIN_LOCK_UNLOCKED(ae_pipes[n].zone_lock),	\
		.hist_lock = __SPIN_LOCK_UNLOCKED(ae_pipes[n].hist_lock),	\
		.hist = {							\
			.hist_nodes = { 13, 64, 144, 192 },			\
			.zone_hor = TISP_MAX_NODES,				\
			.zone_ver = TISP_MAX_NODES,				\
		},								\
	}

static struct ae_pipe ae_pipes[TISP_PIPE_NUM] = {
	AE_PIPE(0, TISP_MAIN, &tisp_ae_main_ctrls),
	AE_PIPE(1, TISP_SEC, &tisp_ae_sec_ctrls),
};

static struct ae_pipe *ae_get_pipe(int dev)
{
	return &ae_pipes[dev != TISP_MAIN];
}

static const struct tisp_sensor_limits *ae_sensor(const struct ae_pipe *ae)
{
	return &sensor_ctrl_main.dev[ae->dev];
}

static int ae_point(const struct ae_pipe *ae)
{
	return ae->param->pointpos[0];
}

/* the caches are no longer than AE_MAX_DELAY */
static u32 ae_delay(const struct ae_pipe *ae)
{
	return min_t(u32, ae->mode->exp.delay, AE_MAX_DELAY);
}

/* pixels per color of a zone, all zones are as large as the first one here */
static u32 ae_pixels(const struct ae_zone_config *z)
{
	return z->rows * z->cols * z->h_size[0] * z->v_size[0];
}

/* a gain, .10 linear, to the .16 logarithm that the sensor drivers and the other modules use, and back */
static u32 gain_to_log2(u32 gain)
{
	return tisp_log2_fixed_to_fixed(gain << 6, 16, 16);
}

static u32 log2_to_gain(u32 log2)
{
	return tisp_math_exp2(log2, 16, 16) >> 6;
}

/* ---- the sensor ---- */

/* the gain that keeps the exposure when the time is not the one wanted */
static u32 ae_adjust_gain(int q, u32 gain, u32 lines, u32 real_lines)
{
	return fix_point_div_32(q, fix_point_mult2_32(q, gain, lines << q), real_lines << q);
}

/* these set a time or a gain and return the one that the sensor really has */
static u32 tisp_set_sensor_integration_time(int dev, u32 lines)
{
	struct tisp_sensor_limits limits = { .dev = dev };
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = sensor_ctrl_main.alloc_integration_time(lines, &regs);

	sensor_ctrl_main.set_integration_time(regs.integration_time, &limits);
	return real;
}

static u32 tisp_set_sensor_integration_time_short(int dev, u32 lines)
{
	struct tisp_sensor_limits limits = { .dev = dev };
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = sensor_ctrl_main.alloc_integration_time_short(lines, &regs);

	sensor_ctrl_main.set_integration_time_short(regs.integration_time_short, &limits);
	return real;
}

u32 tisp_set_sensor_analog_gain(int dev, u32 gain)
{
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = log2_to_gain(sensor_ctrl_main.alloc_again(gain_to_log2(gain), &regs));

	sensor_ctrl_main.set_again(regs.again, &regs);
	return real;
}

u32 tisp_set_sensor_analog_gain_short(int dev, u32 gain)
{
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = log2_to_gain(sensor_ctrl_main.alloc_again_short(gain_to_log2(gain), &regs));

	sensor_ctrl_main.set_again_short(regs.again_short, &regs);
	return real;
}

u32 tisp_set_sensor_digital_gain(int dev, u32 gain)
{
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = log2_to_gain(sensor_ctrl_main.alloc_dgain(gain_to_log2(gain), &regs));

	sensor_ctrl_main.set_dgain(regs.dgain, &regs);
	return real;
}

u32 tisp_set_sensor_digital_gain_short(int dev, u32 gain)
{
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = log2_to_gain(sensor_ctrl_main.alloc_dgain_short(gain_to_log2(gain), &regs));

	sensor_ctrl_main.set_dgain_short(regs.dgain_short, &regs);
	return real;
}

/* the gain's limit is lowered to what the sensor can do */
static void ae_limit_again(u32 *limit, u32 max_log2)
{
	*limit = min(*limit, tisp_math_exp2(max_log2, 16, 10));
}

/* the limits, for AE and for the user, from the sensor and the tuning parameters */
static void tisp_ae_sensor_inform(struct ae_pipe *ae)
{
	const struct tisp_sensor_info *info = &tisp_par_info.sensor[ae->dev];
	const struct tisp_sensor_limits *s = ae_sensor(ae);
	struct ae_limits *l = &ae->param->limits[AE_LONG], *ls = &ae->param->limits[AE_SHORT];
	struct ae_flicker_t *f = &ae->mode->flicker_t;
	struct tisp_ae_ctrls *c = ae->ctrls;

	l->max.integration_time = s->max_integration_time;
	ae_limit_again(&l->max.again, s->max_again);
	l->max.dgain = GAIN_ONE;
	l->min.integration_time = s->min_integration_time;
	l->min.again = GAIN_ONE;
	l->min.dgain = GAIN_ONE;
	c->max_integration_time = l->max.integration_time;
	c->max_again = l->max.again;
	c->max_dgain = l->max.dgain;
	c->max_isp_dgain = l->max.isp_dgain;
	c->min_integration_time = l->min.integration_time;
	c->min_again = l->min.again;
	c->min_dgain = l->min.dgain;
	c->min_isp_dgain = l->min.isp_dgain;

	f->fps = info->fps;
	f->total_height = info->total_height;
	f->total_width = info->total_width;

	if (ae->wdr_en == 1) {
		ls->max.integration_time = s->max_integration_time_short;
		ae_limit_again(&ls->max.again, s->max_again_short);
		ls->max.dgain = GAIN_ONE;
		ls->min.integration_time = s->min_integration_time_short;
		ls->min.again = GAIN_ONE;
		ls->min.dgain = GAIN_ONE;
	}
	c->max_integration_time_short = ls->max.integration_time;
	c->max_again_short = ls->max.again;
	c->max_dgain_short = ls->max.dgain;
	c->max_isp_dgain_short = ls->max.isp_dgain;
	c->min_integration_time_short = ls->min.integration_time;
	c->min_again_short = ls->min.again;
	c->min_dgain_short = ls->min.dgain;
	c->min_isp_dgain_short = ls->min.isp_dgain;
	isp_printf(ISP_INFO_LEVEL, "Long max isp dg     %d\n", l->max.isp_dgain);
}

/* takes over a limit of the user's, or puts it back if it cannot be */
static void ae_sync_limit(u32 *user, u32 *limit, bool ok)
{
	if (ok)
		*limit = *user;
	else
		*user = *limit;
}

static void tisp_ae_long_ctrls_update(struct ae_pipe *ae)
{
	const struct tisp_sensor_limits *s = ae_sensor(ae);
	struct ae_limits *l = &ae->param->limits[AE_LONG];
	struct tisp_ae_ctrls *c = ae->ctrls;

	ae_sync_limit(&c->max_integration_time, &l->max.integration_time,
		      c->max_integration_time <= s->max_integration_time);
	ae_sync_limit(&c->max_again, &l->max.again, c->max_again <= tisp_math_exp2(s->max_again, 16, 10));
	ae_sync_limit(&c->max_dgain, &l->max.dgain, c->max_dgain <= tisp_math_exp2(s->max_dgain, 16, 10));
	ae_sync_limit(&c->max_isp_dgain, &l->max.isp_dgain, true);
	ae_sync_limit(&c->min_integration_time, &l->min.integration_time,
		      c->min_integration_time >= s->min_integration_time);
	ae_sync_limit(&c->min_again, &l->min.again, c->min_again >= GAIN_ONE);
	ae_sync_limit(&c->min_dgain, &l->min.dgain, c->min_dgain >= GAIN_ONE);
	ae_sync_limit(&c->min_isp_dgain, &l->min.isp_dgain, true);
}

static void tisp_ae_short_ctrls_update(struct ae_pipe *ae)
{
	const struct tisp_sensor_limits *s = ae_sensor(ae);
	struct ae_limits *l = &ae->param->limits[AE_SHORT];
	struct tisp_ae_ctrls *c = ae->ctrls;

	if (ae->wdr_en != 1)
		return;
	ae_sync_limit(&c->max_integration_time_short, &l->max.integration_time,
		      c->max_integration_time_short <= s->max_integration_time_short);
	ae_sync_limit(&c->max_again_short, &l->max.again,
		      c->max_again_short <= tisp_math_exp2(s->max_again_short, 16, 10));
	ae_sync_limit(&c->max_dgain_short, &l->max.dgain, c->max_dgain_short <= GAIN_ONE);
	ae_sync_limit(&c->max_isp_dgain_short, &l->max.isp_dgain, true);
	ae_sync_limit(&c->min_integration_time_short, &l->min.integration_time,
		      c->min_integration_time_short >= s->min_integration_time_short);
	ae_sync_limit(&c->min_again_short, &l->min.again, c->min_again_short >= GAIN_ONE);
	ae_sync_limit(&c->min_dgain_short, &l->min.dgain, c->min_dgain_short >= GAIN_ONE);
	ae_sync_limit(&c->min_isp_dgain_short, &l->min.isp_dgain, true);
}

/* ---- registers ---- */

/* block 1: the statistics, 3: the digital gains */
void system_reg_set_ae_trig(int block, int dev)
{
	if (block == 1)
		system_reg_write(AE_UPDATE + (dev ? AE_REGS : 0), 1);
	else if (block == 3)
		system_reg_write(DGAIN_UPDATE(dev), 1);
}

static void tisp_ae_set_hardware_param(struct ae_pipe *ae)
{
	const struct ae_zone_config *z = ae->zone;
	const struct ae_state *st = ae->state;
	u32 base = ae->dev * AE_REGS, high = z->high_th;
	int i;

	if ((st->flags.first && st->statis_type == AE_STATIS_LONG) ||
	    (st->flags.short_first && st->statis_type == AE_STATIS_SHORT)) {
		system_reg_write(AE_ZONE_CONFIG + base,
				 z->cols << 28 | z->start_h << 16 | z->rows << 12 | z->start_v);
		for (i = 0; i < 3; i++)
			system_reg_write(AE_ZONE_H_SIZE + base + i * 4, tisp_pack4(&z->h_size[i * 4]));
		system_reg_write(AE_ZONE_H_SIZE + base + 12, tisp_pack3(&z->h_size[12]));
		for (i = 0; i < 3; i++)
			system_reg_write(AE_ZONE_V_SIZE + base + i * 4, tisp_pack4(&z->v_size[i * 4]));
		system_reg_write(AE_ZONE_V_SIZE + base + 12, tisp_pack3(&z->v_size[12]));
	}
	if (high < 255)
		high = high * 2 / 3;
	system_reg_write(AE_THRESHOLDS + base, z->ctrl3 << 20 | z->ctrl2 << 16 | high << 8 | z->low_th);
	system_reg_set_ae_trig(1, ae->dev);
}

/* the digital gain's two registers; mul are extra gains for two of the colours */
void tisp_ae_IspDg(int q, u32 *regs, u32 gain, const u32 *mul)
{
	u32 a = fix_point_mult2_32(q, mul[0], gain), b = fix_point_mult2_32(q, mul[1], gain);

	regs[0] = gain << 16 | a;
	regs[1] = b << 16 | gain;
}

/* the gain for the four colours; "exposure" matters only with WDR */
static void ae_write_dgain(struct ae_pipe *ae, int exposure, u32 gain)
{
	int q = ae_point(ae);
	u32 mul[2] = { 1 << q, 1 << q }, regs[2], g[4];

	tisp_ae_IspDg(q, regs, gain, mul);
	g[0] = regs[0] & 0x7fff;
	g[1] = regs[0] >> 16 & 0x7fff;
	g[2] = regs[1] & 0x7fff;
	g[3] = regs[1] >> 16 & 0x7fff;
	if (exposure == AE_SHORT || ae->wdr_en == 1)
		tisp_blc_ae_write_dgain(ae->dev, exposure, g[0], g[1], g[2]);
	else if (ae->wdr_en == 0)
		tisp_gib_ae_write_dgain(ae->dev, g[0], g[1], g[2], g[3]);
	system_reg_set_ae_trig(3, ae->dev);
}

/* ---- the parameters ---- */

/* finds the parameters that are for the mode in use */
static void tisp_ae_params_transmit(struct ae_pipe *ae)
{
	int wdr = ae->wdr_en != 0;

	ae->zone = &ae->param->zone[wdr];
	ae->mode = &ae->param->mode[wdr];
	ae->now.ev_init_en = &ae->ev_init_en;
	ae->now.ev_init = &ae->ev_init;
	ae->now.deflicker = &ae->mode->deflicker;
	ae->now.flicker_t = &ae->mode->flicker_t;
	ae->now.scene = &ae->mode->scene;
	ae->now.scene_th = &ae->mode->scene_th;
}

/* equal zones for all of the picture */
static void ae_set_zone_sizes(struct ae_pipe *ae)
{
	struct ae_zone_config *z = ae->zone;
	int i;

	z->rows = tisp_node_num(z->rows);
	z->cols = tisp_node_num(z->cols);
	for (i = 0; i < z->cols; i++)
		z->h_size[i] = (ae->state->width - z->start_h + 1) / 2 / z->cols;
	for (i = 0; i < z->rows; i++)
		z->v_size[i] = (ae->state->height - z->start_v + 1) / 2 / z->rows;
}

/* takes the parameters from the tuning set in use or from a message; the results only at the start */
static void tisp_ae_params_refresh(struct ae_pipe *ae, const void *from, bool results)
{
	const struct tisp_ae_param *p = from;
	struct tisp_ae_param *to = ae->param;

	memcpy(to->zone, p->zone, sizeof(to->zone));
	memcpy(to->limits, p->limits, sizeof(to->limits));
	memcpy(to->reserved0, p->reserved0, sizeof(to->reserved0));
	memcpy(to->pointpos, p->pointpos, sizeof(to->pointpos));
	if (results) {
		memcpy(to->result, p->result, sizeof(to->result));
		to->stat = p->stat;
		memcpy(to->mean_history, p->mean_history, sizeof(to->mean_history));
	}
	memcpy(to->log2_lut, p->log2_lut, sizeof(to->log2_lut));
	memcpy(to->weight_lut, p->weight_lut, sizeof(to->weight_lut));
	memcpy(to->comp_ev_list, p->comp_ev_list, sizeof(to->comp_ev_list));
	memcpy(to->comp_at_list, p->comp_at_list, sizeof(to->comp_at_list));
	memcpy(to->short_ev_list, p->short_ev_list, sizeof(to->short_ev_list));
	memcpy(to->short_comp_ev_list, p->short_comp_ev_list, sizeof(to->short_comp_ev_list));
	memcpy(to->mode, p->mode, sizeof(to->mode));

	ae_set_zone_sizes(ae);
	ae->state->scene_mode = ae->mode->scene.mode;
}

/* the exposure times that are multiples of the light's period, in lines */
static void tisp_deflicker_expt(struct ae_pipe *ae)
{
	const struct ae_flicker_t *f = &ae->mode->flicker_t;
	struct ae_state *st = ae->state;
	u32 fps, lines, i;

	fps = fix_point_div_32(16, f->fps & 0xffff0000, f->fps << 16);
	st->nodes_num = clamp_t(u32, fix_point_div_32(16, f->freq << 17, fps) >> 16, 1, AE_FLICKER_NODES);
	for (i = 1; i <= st->nodes_num; i++) {
		lines = fix_point_div_32(16, f->total_height << 16, f->freq << 17);
		lines = fix_point_mult3_32(16, i << 16, fps, lines);
		st->deflick_lut[i - 1] = (lines + 0x8000) >> 16;
	}
	for (i = st->nodes_num; i < AE_FLICKER_NODES; i++)
		st->deflick_lut[i] = st->deflick_lut[st->nodes_num - 1];
	st->nodes_num--;
	st->flags.force = true;
}

/* after other parameters have come */
static void ae_apply_params(struct ae_pipe *ae)
{
	tisp_ae_sensor_inform(ae);
	tisp_deflicker_expt(ae);
	tisp_ae_set_hardware_param(ae);
}

static void ae_restart(struct ae_pipe *ae)
{
	ae->state->flags.restart = true;
	ae->state->flags.retarget = true;
}

/* the user's exposure compensation, 128 is the tuning file's */
int tisp_ae_s_comp(int dev, u32 comp)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	const struct tisp_ae_param *tuning = (const void *)tparamsN[dev]->ae;
	int luma = tuning->mode[0].comp.luma;	/* with WDR, too */

	ae->state->comp = comp;
	if (comp <= 128)
		luma = luma * (int)comp >> 7;
	else
		luma += (int)(comp * 300) / 127 - 302;
	ae->mode->comp.luma = luma;
	ae_restart(ae);
	tisp_ae_set_hardware_param(ae);
	return 0;
}

void tisp_ae_g_comp(int dev, u8 *comp)
{
	*comp = ae_get_pipe(dev)->state->comp;
}

/* the first frame of another mode comes next */
static void ae_start_again(struct ae_pipe *ae)
{
	struct ae_flags *f = &ae->state->flags;

	f->first = true;
	f->short_first = true;
	f->force = true;
	f->split_done = false;
	f->fill_cache = true;
	f->short_fill_cache = true;
	ae_restart(ae);
}

int tisp_ae_wdr_en(int dev, int enable)
{
	struct ae_pipe *ae = ae_get_pipe(dev);

	ae->wdr_en = enable;
	ae_start_again(ae);
	tisp_ae_params_transmit(ae);
	ae->state->scene_mode = ae->mode->scene.mode;
	ae_apply_params(ae);
	tisp_ae_s_comp(dev, (u16)ae->state->comp);
	return 0;
}

/* another set of tuning parameters is in use */
int tisp_ae_dn_params_refresh(int dev)
{
	struct ae_pipe *ae = ae_get_pipe(dev);

	ae_start_again(ae);
	tisp_ae_params_transmit(ae);
	tisp_ae_params_refresh(ae, tparamsN[dev]->ae, false);
	ae_apply_params(ae);
	tisp_ae_s_comp(dev, (u16)ae->state->comp);
	return 0;
}

int tisp_ae_param_array_get(int dev, int part, void *buf, u32 *size)
{
	if (part == 1) {
		*size = AE_SHOW_NUM * sizeof(u16);
		memcpy(buf, aeShowPar[dev], *size);
	} else {
		*size = sizeof(struct tisp_ae_param);
		memcpy(buf, ae_get_pipe(dev)->param, *size);
	}
	return 0;
}

int tisp_ae_param_array_set(int dev, const void *buf)
{
	struct ae_pipe *ae = ae_get_pipe(dev);

	ae_restart(ae);
	ae->state->flags.split_done = false;
	tisp_ae_params_refresh(ae, buf, false);
	ae_apply_params(ae);
	return 0;
}

void **tisp_ae_param_now_get(int dev)
{
	return (void **)&ae_get_pipe(dev)->now;
}

/* the frequency of the lights in Hz, and the sensor's timing */
void tisp_ae_long_deflicker_tune(int dev, u32 hz, u32 fps, u32 total_height, u32 total_width)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	struct ae_flicker_t *f = &ae->mode->flicker_t;

	f->freq = hz;
	f->fps = fps;
	f->total_height = total_height;
	f->total_width = total_width;
	tisp_deflicker_expt(ae);
}

static int ae_get_antiflicker_step(const struct ae_pipe *ae, void *steps, u16 *num)
{
	if (ae->mode->deflicker.enable != 1)
		return -1;
	*num = ae->state->nodes_num;
	memcpy(steps, ae->state->deflick_lut, sizeof(ae->state->deflick_lut));
	return 0;
}

int tisp_ae_main_get_antiflicker_step(void *steps, u16 *num)
{
	return ae_get_antiflicker_step(&ae_pipes[TISP_MAIN], steps, num);
}

int tisp_ae_sec_get_antiflicker_step(void *steps, u16 *num)
{
	return ae_get_antiflicker_step(&ae_pipes[TISP_SEC], steps, num);
}

/* ---- statistics ---- */

/* unpacks the hardware's 16 bytes per zone */
static void tisp_ae_get_statistics(const u32 *p, struct ae_pipe *ae)
{
	int rows = ae->zone->rows, cols = ae->zone->cols, x, y;
	struct ae_state *st = ae->state;
	struct ae_zone_statis *s;

	st->statis_type = p[3] >> 28 & 3;
	if (st->statis_type == AE_STATIS_LONG) {
		s = &st->zones[AE_LONG];
		if (st->flags.restart) {
			ae->param->stat.stable = 0;
			st->flags.restart = false;
		}
	} else {
		s = &st->zones[AE_SHORT];
	}

	for (y = 0; y < rows; y++) {
		for (x = 0; x < cols; x++, p += 4) {
			int i = y * TISP_MAX_NODES + x;

			s->dark[i] = p[0] & 0x3fffff;
			s->medium[i] = (p[1] & 0xfff) << 10 | p[0] >> 22;
			s->bright[i] = (p[2] & 3) << 20 | p[1] >> 12;
			s->dark_cnt[i] = p[2] >> 2 & 0x3fff;
			s->bright_cnt[i] = p[2] >> 16 & 0x3fff;
			if (st->statis_type == AE_STATIS_LONG)
				st->ir[i] = (p[3] & 0xfffff) << 2 | p[2] >> 30;
		}
	}
}

/* only of the long exposure; without WDR there also is one of the infrared pixels */
static void tisp_ae_get_hist(const u32 *p, struct ae_pipe *ae)
{
	struct ae_state *st = ae->state;
	int i;

	if (st->statis_type != AE_STATIS_LONG)
		return;
	for (i = 0; i < AE_HIST_BINS; i++) {
		st->hist[i] = p[i] & 0x1fffff;
		if (!ae->wdr_en)
			st->ir_hist[i] = p[AE_HIST_BINS + i] & 0x1fffff;
	}
}

static int ae_interrupt_static(struct ae_pipe *ae, const struct tisp_info *info)
{
	u32 index = system_reg_read(AE_DMA_INDEX + ae->dev * AE_REGS) >> 4 & 3;
	void *buf = info->ae.vaddr + index * AE_STATIC_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AE_STATIC_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae_get_statistics(buf, ae);
	return AE_STATIC_DONE;
}

static int ae_interrupt_hist(struct ae_pipe *ae, const struct tisp_info *info, u32 event)
{
	u32 index = system_reg_read(AE_DMA_INDEX + ae->dev * AE_REGS) & 3;
	void *buf = info->ae_hist.vaddr + index * AE_HIST_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AE_HIST_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae_get_hist(buf, ae);
	tisp_push_event1(ae->dev, event, 0);
	return AE_HIST_DONE;
}

int tisp_ae_main_interrupt_static(void)
{
	return ae_interrupt_static(&ae_pipes[TISP_MAIN], &tispinfo);
}

int tisp_ae_sec_interrupt_static(void)
{
	return ae_interrupt_static(&ae_pipes[TISP_SEC], &tispSecdInfo);
}

int tisp_ae_main_interrupt_hist(void)
{
	return ae_interrupt_hist(&ae_pipes[TISP_MAIN], &tispinfo, TISP_EVENT_MAIN_AE);
}

int tisp_ae_sec_interrupt_hist(void)
{
	return ae_interrupt_hist(&ae_pipes[TISP_SEC], &tispSecdInfo, TISP_EVENT_SEC_AE);
}

int tisp_ae_ai_interrupt_static(void)
{
	return AE_STATIC_DONE;
}

/* the number of pixels in the histogram's bins from "first" to before "end"; none if first >= end */
static u32 ae_hist_sum(const u32 *hist, u32 first, u32 end)
{
	u32 sum = 0;

	for (; first < end; first++)
		sum += hist[first];
	return sum;
}

static u32 ae_hist_luma(const u32 *hist)
{
	u32 sum = 0;
	int i;

	for (i = 0; i < AE_HIST_BINS; i++)
		sum += i * hist[i];
	return sum;
}

/* the results for the user, from the long exposure */
static void ae_update_user_statis(struct ae_pipe *ae)
{
	struct ae_state *st = ae->state;
	struct tisp_ae_statis *h = &ae->hist;
	u32 bin[5], total = 0, sum = 0;
	unsigned long flags;
	u8 nodes[4];
	int i, n;

	__private_spin_lock_irqsave(&ae->zone_lock, &flags);
	memcpy(st->zone_luma_last, st->zone_luma, sizeof(st->zone_luma_last));
	private_spin_unlock_irqrestore(&ae->zone_lock, flags);

	/* only the nodes: 16 bytes for device 1 went over the first device's histogram */
	__private_spin_lock_irqsave(&ae->hist_lock, &flags);
	memcpy(nodes, h->hist_nodes, sizeof(nodes));
	private_spin_unlock_irqrestore(&ae->hist_lock, flags);

	for (n = 0; n < 5; n++) {
		bin[n] = ae_hist_sum(st->hist, n ? nodes[n - 1] : 0, n < 4 ? nodes[n] : AE_HIST_BINS);
		total += bin[n];
	}
	if (total == 0) {
		bin[0] = 0xffff;
	} else {
		for (n = 1; n < 5; n++)
			bin[n] = fix_point_div(0, fix_point_mult2(0, bin[n], 0xffff), total);
		bin[0] = 0xffff - bin[4] - (bin[1] + bin[2] + bin[3]);
	}

	/* a bin counts one pixel of four; the first one gets what is missing */
	__private_spin_lock_irqsave(&ae->hist_lock, &flags);
	for (i = 1; i < AE_HIST_BINS; i++) {
		h->hist[i] = st->hist[i] * 4;
		sum += h->hist[i];
	}
	h->hist[0] = st->width * st->height - sum;
	memcpy(h->hist_5bin, bin, sizeof(h->hist_5bin));
	private_spin_unlock_irqrestore(&ae->hist_lock, flags);
}

int tisp_ae_get_hist_bin(int dev, struct tisp_hist_bins *hist)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	unsigned long flags;

	BUILD_BUG_ON(sizeof(*hist) != sizeof(ae->hist));
	__private_spin_lock_irqsave(&ae->hist_lock, &flags);
	memcpy(hist, &ae->hist, sizeof(ae->hist));
	private_spin_unlock_irqrestore(&ae->hist_lock, flags);
	return 0;
}

int tisp_ae_set_hist_bin(int dev, const u8 *thresholds)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	unsigned long flags;

	__private_spin_lock_irqsave(&ae->hist_lock, &flags);
	memcpy(ae->hist.hist_nodes, thresholds, sizeof(ae->hist.hist_nodes));
	private_spin_unlock_irqrestore(&ae->hist_lock, flags);
	return 0;
}

int tisp_ae_get_y_zone(int dev, void *zone)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	unsigned long flags;

	__private_spin_lock_irqsave(&ae->zone_lock, &flags);
	memcpy(zone, ae->state->zone_luma_last, sizeof(ae->state->zone_luma_last));
	private_spin_unlock_irqrestore(&ae->zone_lock, flags);
	return 0;
}

void tisp_ae_g_luma(int dev, u8 *luma)
{
	const struct ae_pipe *ae = ae_get_pipe(dev);

	*luma = ae_hist_luma(ae->state->hist) / ae_pixels(ae->zone);
}

/*
 * The scene's real brightness: exposure value / luma, without the clipped
 * pixels. The result is the mean of the older half of the history.
 */
void tisp_ae_g_scene_luma(int dev, u32 *result)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	struct ae_state *st = ae->state;
	int q = ae_point(ae), i;
	u32 pixels = ae_pixels(ae->zone);
	u32 clipped = (st->hist[0] * 2 >> 2) + (st->hist[AE_HIST_BINS - 1] * 4 >> 2);
	u32 rest = pixels > clipped ? pixels - clipped : 1;
	u32 ev, sum = 0;
	u8 luma;

	ev = fix_point_mult2_32(q, st->cache[AE_LONG].ev[ae_delay(ae) + 1],
				fix_point_div_32(q, rest << q, pixels << q));
	if (ev == 0)
		ev = 1;
	tisp_ae_g_luma(dev, &luma);
	if (luma == 0)
		luma = 1;

	for (i = 0; i < AE_HISTORY - 1; i++)
		st->scene_luma[i] = st->scene_luma[i + 1];
	st->scene_luma[AE_HISTORY - 1] = fix_point_div_32(q, ev, luma << q) >> 2;

	for (i = 0; i < 8; i++)
		sum += (i + 1) * st->scene_luma[i];
	*result = sum / 36;		/* 1 + 2 + ... + 8 */
}

/* the zones' mean without the ISP's digital gain */
static void ae_mean_update(const struct ae_pipe *ae, u32 *mean, u32 *dgain)
{
	const struct ae_zone_config *z = ae->zone;
	const struct ae_state *st = ae->state;
	u32 sum = 0;
	int x, y;

	for (y = 0; y < z->rows; y++)
		for (x = 0; x < z->cols; x++)
			sum += st->zone_luma[y * TISP_MAX_NODES + x];
	*dgain = st->set[AE_LONG].dgain;
	*mean = tisp_mean(sum / (z->cols * z->rows) << 10, *dgain);	/* it can be 0, too */
}

void tisp_ae_main_mean_update(u32 *mean, u32 *dgain)
{
	ae_mean_update(&ae_pipes[TISP_MAIN], mean, dgain);
}

void tisp_ae_sec_mean_update(u32 *mean, u32 *dgain)
{
	ae_mean_update(&ae_pipes[TISP_SEC], mean, dgain);
}

void tisp_ae_get_state(int dev, void *stable, u32 *target, u32 *mean)
{
	const struct ae_stat *stat = &ae_get_pipe(dev)->param->stat;

	*(u8 *)stable = stat->stable != 0;
	*target = stat->target;
	*mean = stat->mean;
}

/* ---- debugging ---- */

struct ae_print_array {
	const char *name;
	const u32 *data;
	int cols;		/* square arrays */
};

/* the arrays number first to last, from 1 */
static void ae_print_arrays(const struct ae_print_array *a, u32 num, u32 first, u32 last)
{
	u32 n;
	int x, y;

	for (n = max_t(u32, first, 1); n <= min(last, num); n++) {
		const struct ae_print_array *cur = &a[n - 1];

		isp_printf(ISP_INFO_LEVEL, "%s\n", cur->name);
		for (y = 0; y < cur->cols; y++) {
			for (x = 0; x < cur->cols; x++)
				isp_printf(ISP_INFO_LEVEL, "%d ", cur->data ? cur->data[y * cur->cols + x] : 0);
			isp_printf(ISP_INFO_LEVEL, "\n");
		}
		isp_printf(ISP_INFO_LEVEL, "\n");
	}
}

/* the 200th call prints the statistics number first to last */
void printf_func_long(u32 first, u32 last, int dev)
{
	const struct ae_state *st = ae_get_pipe(dev)->state;
	const struct ae_zone_statis *s = &st->zones[AE_LONG];
	const struct ae_print_array arrays[] = {
		{ "d", s->dark, 15 }, { "m", s->medium, 15 }, { "s", s->bright, 15 },
		{ "ir", st->ir, 15 }, { "dc", s->dark_cnt, 15 }, { "sc", s->bright_cnt, 15 },
		{ "hist", st->hist, 16 }, { "ir_hist", st->ir_hist, 16 },
	};
	static int IntNum;

	if (++IntNum == 200) {
		isp_printf(ISP_INFO_LEVEL, "AE Long Current IntNum %d\n", IntNum);
		ae_print_arrays(arrays, ARRAY_SIZE(arrays), first, last);
	}
}

void printf_func_short(u32 first, u32 last, int dev)
{
	const struct ae_zone_statis *s = &ae_get_pipe(dev)->state->zones[AE_SHORT];
	const struct ae_print_array arrays[] = {
		{ "d", s->dark, 15 }, { "m", s->medium, 15 }, { "s", s->bright, 15 },
		{ "dc", s->dark_cnt, 15 }, { "sc", s->bright_cnt, 15 },
		/* the hardware counts the long exposure only */
		{ "hist", NULL, 16 },
	};
	static int IntNum;

	if (++IntNum == 200) {
		isp_printf(ISP_INFO_LEVEL, "AE Short Current IntNum %d\n", IntNum);
		ae_print_arrays(arrays, ARRAY_SIZE(arrays), first, last);
	}
}

/* ---- the mean luma ---- */

/* n * log2(k * total / n) / total: a part's share of the entropy, k its number of luma levels */
static u32 tisp_ae_long_Pweight_Calculate(int q, u32 n, u32 total, u32 k)
{
	u32 v;

	if (n == 0)
		return 0;
	n <<= q;
	v = fix_point_div_32(q, k * total << q, n);
	v = tisp_log2_fixed_to_fixed(v, q, q);
	return fix_point_div_32(q, fix_point_mult2_32(q, n, v), total << q);
}

/* the results of tisp_ae_long_weight_mean2() */
struct ae_mean {
	u32 mean;
	u32 ratio[2];		/* bright and dark pixels' share */
	u32 roi_mean;
	u32 roui_mean;		/* of the rest */
};

/* when the area is gone for long enough, the scene mode is the tuning file's again */
static void ae_area_timeout(struct ae_pipe *ae)
{
	struct ae_area *a = &ae->state->area;

	if (a->enable)
		return;
	if (a->cnt - 1 <= AE_AREA_CNT_OFF) {
		a->cnt = AE_AREA_CNT_OFF;
		ae->mode->scene.mode = ae->state->scene_mode;
	} else {
		a->cnt--;
	}
}

/*
 * The means of the zones, and the weighted mean of the frame. w are extra
 * weights of the dark and the bright pixels: 1 + (w - 1) / divisor.
 */
static void tisp_ae_long_weight_mean2(struct ae_pipe *ae, const struct ae_dark_bright *w, u32 divisor,
				      struct ae_mean *m)
{
	const struct ae_zone_config *z = ae->zone;
	const struct ae_mode *mode = ae->mode;
	const struct ae_zone_statis *s = &ae->state->zones[AE_LONG];
	int q = ae_point(ae);
	u32 low = z->low_th, high = z->high_th;
	u32 roi_sum = 0, roi_cnt = 0, roui_sum = 0, roui_cnt = 0;
	u32 sum = 0, bright_cnt = 0, dark_cnt = 0, cnt = 0;
	int x, y, i;

	ae_area_timeout(ae);
	for (y = 0; y < z->rows; y++) {
		for (x = 0; x < z->cols; x++) {
			u32 pixels = z->v_size[y] * z->h_size[x];
			u32 luma, medium, bright, dark, weight, e;

			i = y * TISP_MAX_NODES + x;
			weight = mode->zone_weight[i];
			luma = s->dark[i] + s->medium[i] + s->bright[i];
			medium = pixels - (s->dark_cnt[i] + s->bright_cnt[i]);
			ae->state->zone_luma[i] = luma / pixels;
			roi_sum += luma * mode->roi_weight[i];
			roi_cnt += pixels * mode->roi_weight[i];
			roui_sum += luma * mode->roui_weight[i];
			roui_cnt += pixels * mode->roui_weight[i];

			if (mode->exp.roi_trend) {
				e = tisp_ae_long_Pweight_Calculate(q, s->dark_cnt[i], pixels, low + 1) +
				    tisp_ae_long_Pweight_Calculate(q, medium, pixels, high - low - 1) +
				    tisp_ae_long_Pweight_Calculate(q, s->bright_cnt[i], pixels, 256 - high);
				weight += fix_point_mult2_32(q, e, e) >> q >> 3;
			}
			bright = (w->bright - 1) * s->bright_cnt[i] / divisor + s->bright_cnt[i] * weight;
			dark = (w->dark - 1) * s->dark_cnt[i] / divisor + s->dark_cnt[i] * weight;
			bright_cnt += bright;
			dark_cnt += dark;
			cnt += medium * weight + bright + dark;
			sum += luma * weight + (w->dark - 1) * s->dark[i] / divisor +
			       (w->bright - 1) * s->bright[i] / divisor;
		}
	}

	m->roi_mean = tisp_mean(roi_sum, roi_cnt);
	m->roui_mean = tisp_mean(roui_sum, roui_cnt);
	m->mean = tisp_mean(sum, cnt);
	if (m->mean == 0)
		m->mean = 1;
	m->ratio[0] = fix_point_div_32(q, bright_cnt << q, cnt << q);
	m->ratio[1] = fix_point_div_32(q, dark_cnt << q, cnt << q);
}

/* the short exposure only needs the zones' means */
static void tisp_ae_short_weight_mean2(struct ae_pipe *ae)
{
	const struct ae_zone_config *z = ae->zone;
	const struct ae_zone_statis *s = &ae->state->zones[AE_SHORT];
	int x, y, i;

	for (y = 0; y < z->rows; y++) {
		for (x = 0; x < z->cols; x++) {
			i = y * TISP_MAX_NODES + x;
			ae->state->short_zone_luma[i] = (s->dark[i] + s->medium[i] + s->bright[i]) /
							(z->v_size[y] * z->h_size[x]);
		}
	}
}

/* ---- the exposure value ---- */

/*
 * Adapts the steps to the shares of bright and dark pixels: grows each by
 * k * share^2 / 128.
 */
static void tisp_ae_long_tune(const u32 *ratio, u16 *up, u16 *down, u32 k, int q, u32 one)
{
	u32 r;

	k <<= q;
	r = ratio[0] + *up > one ? one - *up : ratio[0];
	*up += fix_point_div_32(q, fix_point_mult3_32(q, k, r, r), 128 << q);
	r = ratio[1] + *down > one ? one - *down : ratio[1];
	*down += fix_point_div_32(q, fix_point_mult3_32(q, k, r, r), 128 << q);
}

/* the value for exposure value ev on a curve: ys at the exposure values xs, integers */
static u32 tisp_ae_long_target(u32 ev, const u32 *xs, const u32 *ys, int q)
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
	if (xs[i] == xs[i + 1])
		return ys[i];

	ev >>= q;
	x = ev > xs[i] ? ev - xs[i] : xs[i] - ev;
	dx = xs[i + 1] < xs[i] ? xs[i] - xs[i + 1] : xs[i + 1] - xs[i];
	if (ys[i + 1] < ys[i])
		return ys[i] - (ys[i] - ys[i + 1]) * x / dx;
	return ys[i] + (ys[i + 1] - ys[i]) * x / dx;
}

/* a lower target in infrared light, down to half of it */
static void ae_apply_ir(struct ae_pipe *ae, int q, u32 *evs, u32 *lumas)
{
	struct ae_state *st = ae->state;
	u32 luma, k;
	int i;

	if (st->ir_en != 1)
		return;
	luma = min_t(u32, ae_hist_luma(st->ir_hist) / ae_pixels(ae->zone), 255);
	k = fix_point_div_32(q, (256 - (luma >> 1)) << q, 256 << q);
	for (i = 0; i < AE_NODES; i++) {
		evs[i] = fix_point_mult2_32(q, evs[i] << q, k) >> q;
		lumas[i] = fix_point_mult2_32(q, lumas[i] << q, k) >> q;
	}
	st->ir_luma = luma;
}

/* the user's exposure compensation */
static void ae_apply_comp(struct ae_pipe *ae, u32 *evs, u32 *lumas)
{
	const struct ae_comp *c = &ae->mode->comp;
	int i;

	for (i = 0; i < AE_NODES; i++) {
		if (c->enable == 1) {
			evs[i] = c->ev * evs[i] >> 7;
			lumas[i] = (c->ev * lumas[i] >> 7) * ae->mode->extra_at_list[i] * c->luma >> 14;
			if (evs[i] == 0)
				evs[i] = 1;
			if (lumas[i] == 0)
				lumas[i] = 1;
		}
		ae->param->comp_ev_list[i] = evs[i];
		ae->param->comp_at_list[i] = lumas[i];
	}
}

/* puts the frame's mean in the histories */
static void ae_store_mean(struct ae_pipe *ae, u32 mean)
{
	u32 *history = ae->param->mean_history;
	u16 *show = aeShowPar[TISP_MAIN];	/* of both devices */
	int i;

	for (i = 0; i < AE_HISTORY - 1; i++)
		history[i] = history[i + 1];
	history[AE_HISTORY - 1] = mean;

	if (show) {	/* not if only the second device runs */
		for (i = 0; i < AE_SHOW_NUM - 1; i++)
			show[i] = show[i + 1];
		show[AE_SHOW_NUM - 1] = mean;
	}
}

/* the mean of the last frames, or just this one's */
static u32 ae_smooth_mean(const struct ae_pipe *ae, u32 mean)
{
	static bool ftune_wmeans;	/* both devices use it */
	const u32 *history = ae->param->mean_history;
	u32 frames = clamp_t(u32, ae->mode->exp.mean_frames, 1, AE_HISTORY);
	u32 sum = 0, weights = 0;
	int i;

	/* after a new start no smoothing until AE is stable */
	if (ae->state->flags.first)
		ftune_wmeans = true;
	if (ae->param->stat.stable == 1)
		ftune_wmeans = false;
	if (!ftune_wmeans) {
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
static u32 ae_step_ev(int q, u32 ev, u32 mean, u32 target, const struct ae_step *step)
{
	u32 one = 1 << q, diff = target > mean ? target - mean : mean - target;
	u32 err = fix_point_div_32(q, diff << q, mean << q);
	u64 one64 = (u64)one << q, err64 = (u64)err << q, min_step = (u64)step->min << q;
	u64 f, s;
	u32 v;

	if (mean < target) {
		s = (u64)step->down << q;
		if (err > step->up_th)
			f = one64 + fix_point_mult2_64(q * 2, s, err64);
		else
			f = one64 + fix_point_mult3_64(q * 2, s, err64, err64);
	} else {
		s = (u64)step->up << q;
		/* err < threshold, except that a threshold of 0 is always passed */
		if (-(u32)step->down_th < -err)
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
static u32 ae_judge_scene(int q, const struct ae_mode *mode, const struct ae_mean *m,
			  u32 high_cnt, u32 low_cnt, bool too_dark, u32 scene)
{
	const u16 *th = mode->scene_th.ratio;
	u32 roi = m->roi_mean << q, roui = m->roui_mean << q;

	if (too_dark) {
		if (low_cnt <= mode->scene.low_cnt)
			return scene;
		if (roi > fix_point_mult2_32(q, roui, th[2]) && m->roi_mean >= 41)
			return 2;
		return fix_point_mult2_32(q, roi, th[0]) < roui && m->roui_mean >= 41;
	}
	if (high_cnt <= mode->scene.high_cnt)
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
 * gain. Returns true if the limits don't let it reach ev.
 */
static bool ae_split_ev(const struct ae_pipe *ae, int q, u32 ev, u32 target, struct ae_set *set)
{
	const struct ae_limits *l = &ae->param->limits[AE_LONG];
	const struct ae_deflicker *flicker = &ae->mode->deflicker;
	const u16 *lut = ae->state->deflick_lut;
	u32 one = 1 << q, nodes = ae->state->nodes_num;
	u32 gain = fix_point_mult2_32(q, l->min.again, l->min.isp_dgain);
	u32 min_it = l->min.integration_time << q, max_it = l->max.integration_time << q;
	u32 max_ag, max_dg, first = lut[0] << q;	/* from here on relative to the least gains */
	u32 e, it, ag = one, dg = one, r;
	bool limited = false;
	int i;

	set->integration_time = l->min.integration_time;
	set->again = l->min.again;
	set->dgain = l->min.isp_dgain;
	if (ev <= fix_point_mult2_32(q, gain, min_it))
		return false;

	e = fix_point_div_32(q, ev, gain);
	max_ag = fix_point_div_32(q, l->max.again, l->min.again);
	max_dg = fix_point_div_32(q, l->max.isp_dgain, l->min.isp_dgain);

	if (flicker->enable == 0 || max_it < first) {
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
					limited = true;
			}
		} else {
			it = e >> q << q;
			if (e > fix_point_div_32(q, ae->mode->exp.min_integration_time << q, gain))
				ae_split_gain(q, fix_point_div_32(q, e, it), max_ag, max_dg, &ag, &dg);
		}
	} else if (flicker->enable == 1) {
		if (e < first) {
			/* less than one period: flicker, or too bright, or something between them */
			if (flicker->below == 0) {
				it = e >> q << q;
				ae_split_gain(q, fix_point_div_32(q, e, it), max_ag, max_dg, &ag, &dg);
			} else if (flicker->below == 1) {
				it = first;
			} else {
				r = fix_point_div_32(q, flicker->below_luma << q, target << q);
				it = min(fix_point_mult2_32(q, first, r) >> q << q, first);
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
			it = min_t(u32, lut[i - 1] << q, max_it);

			ag = fix_point_div_32(q, e, it);
			if (ag > max_ag) {
				dg = min(fix_point_div_32(q, ag, max_ag), max_dg);
				ag = max_ag;
				limited = true;
			}
		}
	} else {
		it = ag = dg = 0;
	}

	set->integration_time = it >> q;
	set->again = fix_point_mult2_32(q, ag, l->min.again);
	set->dgain = fix_point_mult2_32(q, dg, l->min.isp_dgain);
	return limited;
}

/*
 * The same with the time fixed by the user, who gets to see it within the
 * limits. max_ag is l->max.again, or the only one there is.
 */
static bool ae_split_ev_manual(int q, u32 ev, const struct ae_limits *l, u32 min_ag, u32 max_ag,
			       u32 *user_it, struct ae_set *set)
{
	u32 it = *user_it, min_dg = l->min.isp_dgain;

	/* the longest can be below the shortest */
	if (it > l->min.integration_time)
		it = min(it, l->max.integration_time);
	else
		it = l->min.integration_time;
	*user_it = it;
	set->integration_time = it;
	set->again = min_ag;
	set->dgain = min_dg;

	it <<= q;
	if (ev <= fix_point_mult3_32(q, it, min_ag, min_dg))
		return false;
	if (fix_point_div_32(q, ev, it) <= fix_point_mult2_32(q, max_ag, min_dg)) {
		set->again = fix_point_div_32(q, ev, fix_point_mult2_32(q, it, min_dg));
		return false;
	}
	set->again = max_ag;
	set->dgain = min(fix_point_div_32(q, ev, fix_point_mult2_32(q, it, max_ag)), l->max.isp_dgain);
	return true;
}

/* does the exposure value have to be split, or are the settings the last ones? */
static bool ae_need_split(struct ae_flags *f, bool same_ev)
{
	if (same_ev && !f->force && f->split_done)
		return false;
	f->split_done = true;
	f->force = false;
	return true;
}

/* The control loop: from the mean luma to the new settings of the long exposure. */
static void tisp_ae_long_tune2(struct ae_pipe *ae, const struct ae_mean *m, u32 high_cnt, u32 low_cnt)
{
	const struct ae_mode *mode = ae->mode;
	const struct ae_exp_param *exp = &mode->exp;
	const struct ae_stable_tol *tol = &mode->tol;
	const struct ae_set *last = &ae->param->result[AE_LONG];
	struct ae_set *set = &ae->state->set[AE_LONG];
	struct ae_stat *stat = &ae->param->stat;
	struct ae_flags *flags = &ae->state->flags;
	struct tisp_ae_ctrls *c = ae->ctrls;
	u32 evs[AE_NODES], lumas[AE_NODES];
	int q = ae_point(ae), i;
	u32 was_stable = stat->stable, stable = was_stable;
	u32 target = stat->target, limit_cnt = stat->limit_cnt;
	u32 mean, ev, new_ev, ratio, want;
	bool limited = false;

	ev = fix_point_mult3_32(q, last->again, last->dgain, last->integration_time << q);
	for (i = 0; i < AE_NODES; i++) {
		evs[i] = mode->ev_list[i];
		lumas[i] = mode->at_list[i];
	}
	ae_apply_ir(ae, q, evs, lumas);
	ae_apply_comp(ae, evs, lumas);

	ae_store_mean(ae, m->mean);
	mean = ae_smooth_mean(ae, m->mean);

	if ((u8)ae->ev_init_en == 1) {
		ev = ae->ev_init << q;
		flags->split_done = false;
		ae->ev_init_en = 0;
		target = (u16)tisp_ae_long_target(ev, evs, lumas, q);
	} else if (flags->first) {
		target = (u16)tisp_ae_long_target(ev, evs, lumas, q);
	}
	ratio = fix_point_div_32(q, target << q, mean << q);
	want = fix_point_mult2_32(q, ev, ratio);
	stat->mean = m->mean;

	new_ev = ev;
	if (was_stable > 1) {
		new_ev = 0;
	} else if (was_stable == 0 || ratio >= tol->ratio_high || ratio <= tol->ratio_low) {
		stable = mean >= target - tol->below && mean <= target + tol->above;
		if (stable) {
			stat->target = target;
			target = 0;	/* only ae_split_ev() would need it */
		}
		if (!stable || flags->retarget) {
			struct ae_step step = mode->step;
			u32 k = 0;

			flags->retarget = false;
			target = tisp_ae_long_target(want, evs, lumas, q);
			stat->target = target;
			if (mode->deflicker.enable == 0)
				k = exp->tune;
			else if (mode->deflicker.enable == 1)
				k = exp->tune_deflicker;
			if (k)
				tisp_ae_long_tune(m->ratio, &step.up, &step.down, k, q, 1 << q);
			new_ev = ae_step_ev(q, ev, mean, target, &step);
		}
	}

	if (!ae_need_split(flags, new_ev == ev)) {
		*set = *last;
	} else if (c->integration_time_manual == 0) {
		limited = ae_split_ev(ae, q, new_ev, target, set);
	} else if (c->integration_time_manual == 1) {
		const struct ae_limits *l = &ae->param->limits[AE_LONG];

		limited = ae_split_ev_manual(q, new_ev, l, l->min.again, l->max.again,
					     &c->integration_time, set);
	} else {
		memset(set, 0, sizeof(*set));
	}

	if (!stable && was_stable != 1)
		stat->scene = ae_judge_scene(q, mode, m, high_cnt, low_cnt, mean < target, stat->scene);

	/* at the limit there is nothing more to do */
	if (!limited)
		limit_cnt = 0;
	else if (limit_cnt < 255)
		limit_cnt++;
	if (limit_cnt == exp->limit_frames)
		stable = 1;
	stat->stable = stable;
	stat->limit_cnt = limit_cnt;
}

/* the mean, raised by the pixels in the highlights: up to (w - 1) / divisor times their number */
static u32 ae_raise_mean(const struct ae_pipe *ae, u32 mean, u32 w, u32 divisor)
{
	const u32 *hist = ae->state->hist;
	u32 th = ae->zone->high_th, all = ae_pixels(ae->zone), add = 0, k, r, i;

	th = th < 255 ? th * 2 / 3 : 255;
	k = fix_point_div_32(16, (w - 1) << 16, divisor << 16) & 0xffff;	/* loses the integer part */
	for (i = th; i < AE_HIST_BINS; i++) {
		r = fix_point_div_32(16, (i - th) << 16, (AE_HIST_BINS - th) << 16);
		r = fix_point_mult2_32(16, r, r);
		r = fix_point_mult2_32(16, k, r);
		add += fix_point_mult2_32(5, hist[i] << 5, r >> 11) >> 5;
	}
	return (add + all) * mean / all;
}

static void tisp_ae_long_alogrithm(struct ae_pipe *ae)
{
	const struct ae_scene s = ae->mode->scene;	/* the mode can change below */
	const struct ae_scene_th *th = &ae->mode->scene_th;
	const u32 *hist = ae->state->hist;
	u32 divisor = max_t(u32, th->divisor, 1), scene = ae->param->stat.scene, high_cnt, low_cnt;
	struct ae_dark_bright w = { 1, 1 };
	struct ae_mean m;

	if (s.mode == 1) {
		w.dark = th->dark;
		w.bright = th->bright;
	} else if (s.mode && scene <= 2) {
		w.dark = (u16)s.weights[2 - scene].dark;
		w.bright = (u16)s.weights[2 - scene].bright;
	}
	w.dark = max_t(u32, w.dark, 1);
	w.bright = max_t(u32, w.bright, 1);
	tisp_ae_long_weight_mean2(ae, &w, divisor, &m);

	high_cnt = ae_hist_sum(hist, s.high_bin + 1, AE_HIST_BINS);
	low_cnt = ae_hist_sum(hist, 0, min_t(u32, s.low_bin, AE_HIST_BINS));
	if (s.mode == 1)
		m.mean = ae_raise_mean(ae, m.mean, w.bright, divisor);
	tisp_ae_long_tune2(ae, &m, high_cnt, low_cnt);
}

/* The short exposure's settings: a function of the long exposure only. */
static void tisp_ae_short_expt(struct ae_pipe *ae)
{
	struct tisp_ae_param *p = ae->param;
	const struct ae_comp *comp = &ae->mode->comp;
	const struct ae_limits *l = &p->limits[AE_SHORT];
	const struct ae_set *lng = &ae->state->set[AE_LONG], *last = &p->result[AE_SHORT];
	struct ae_set *set = &ae->state->set[AE_SHORT];
	struct ae_flags *flags = &ae->state->flags;
	struct tisp_ae_ctrls *c = ae->ctrls;
	int q = ae_point(ae), i;
	u32 min_it = l->min.integration_time << q, max_it = l->max.integration_time << q;
	u32 min_ag = l->min.again, max_ag = l->max.again, max_dg;
	u32 min_dg = l->min.isp_dgain, one = 1 << q;
	u32 ev, last_ev, e, r, it, ag = one, dg = one;

	ev = fix_point_mult3_32(q, lng->integration_time << q, lng->again, lng->dgain);
	if (comp->wdr_ratio == 0) {
		for (i = 0; i < AE_NODES; i++) {
			u32 v = p->short_ev_list[i];

			if (comp->enable == 1)
				v = comp->ev_short * v >> 7;
			p->short_comp_ev_list[i] = v ? v : 1;
		}
		ev = tisp_ae_long_target(ev, p->comp_ev_list, p->short_comp_ev_list, q) << q;
	} else {
		ev = fix_point_div_32(q, ev, comp->wdr_ratio << q);
	}
	ev = max_t(u32, ev, GAIN_ONE);
	last_ev = fix_point_mult3_32(q, last->again, last->dgain, last->integration_time << q);

	if (comp->same_again == 1) {
		min_ag = max_ag = lng->again;
		if (set->again != lng->again)
			flags->split_done = false;
	}
	if (!ae_need_split(flags, ev == last_ev)) {
		*set = *last;
		return;
	}
	if (c->integration_time_short_manual == 1) {
		ae_split_ev_manual(q, ev, l, min_ag, max_ag, &c->integration_time_short, set);
		return;
	}
	if (c->integration_time_short_manual) {
		set->integration_time = 1;
		set->again = GAIN_ONE;
		set->dgain = GAIN_ONE;
		return;
	}

	set->integration_time = l->min.integration_time;
	set->again = min_ag;
	set->dgain = min_dg;
	r = fix_point_mult3_32(q, min_it, min_ag, min_dg);
	if (ev <= r)
		return;

	/* relative to the least settings */
	e = fix_point_div_32(q, ev, r);
	max_it = fix_point_div_32(q, max_it, min_it);
	max_ag = fix_point_div_32(q, max_ag, min_ag);
	max_dg = fix_point_div_32(q, l->max.isp_dgain, min_dg);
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
		}
	} else {
		it = e >> q << q;
		ae_split_gain(q, fix_point_div_32(q, e, it), max_ag, max_dg, &ag, &dg);
	}
	set->integration_time = fix_point_mult2_32(q, it, min_it) >> q;
	set->again = fix_point_mult2_32(q, ag, min_ag);
	set->dgain = fix_point_mult2_32(q, dg, min_dg);
}

/* ---- setting the results ---- */

static void tisp_ae_long_set_sensor_integration_time(struct ae_pipe *ae)
{
	const struct tisp_ae_ctrls *c = ae->ctrls;
	struct ae_set *set = &ae->state->set[AE_LONG];
	u32 lines = set->integration_time;

	if (c->integration_time_manual || c->manual) {
		set->integration_time = tisp_set_sensor_integration_time(ae->dev, c->integration_time);
		return;
	}
	set->integration_time = tisp_set_sensor_integration_time(ae->dev, lines);
	if (set->integration_time != lines)
		set->again = ae_adjust_gain(ae_point(ae), set->again, lines, set->integration_time);
}

static void tisp_ae_short_set_sensor_integration_time(struct ae_pipe *ae)
{
	struct tisp_ae_ctrls *c = ae->ctrls;
	struct ae_set *set = &ae->state->set[AE_SHORT];
	u32 lines = set->integration_time;

	if (c->freeze) {
		set->integration_time = tisp_set_sensor_integration_time_short(ae->dev, c->integration_time_short);
	} else {
		set->integration_time = tisp_set_sensor_integration_time_short(ae->dev, lines);
		if (set->integration_time != lines) {
			u32 *gain = ae->mode->comp.same_again ? &set->dgain : &set->again;

			*gain = ae_adjust_gain(ae_point(ae), *gain, lines, set->integration_time);
		}
	}
	c->integration_time_short = set->integration_time;
}

/* The digital gain also makes up for what the sensor's steps of analog gain lose. */
static void tisp_set_ae_long_ag(struct ae_pipe *ae)
{
	const struct ae_set *last = &ae->param->result[AE_LONG];
	struct tisp_ae_ctrls *c = ae->ctrls;
	struct ae_set *set = &ae->state->set[AE_LONG];
	u32 ag = set->again, dg = set->dgain;
	int q = ae_point(ae);

	if (!ae->state->flags.first && last->again == ag && last->dgain == dg && !c->manual)
		return;
	if (c->manual) {
		ag = c->again;
		dg = fix_point_mult2_32(q, c->dgain, c->isp_dgain);
	}
	set->again = tisp_set_sensor_analog_gain(ae->dev, ag);
	c->dgain = tisp_set_sensor_digital_gain(ae->dev, dg);
	dg = fix_point_div_32(q, fix_point_mult2_32(q, ag, dg), fix_point_mult2_32(q, set->again, c->dgain));
	set->dgain = min(dg, ae->param->limits[AE_LONG].max.isp_dgain);
}

static void tisp_set_ae_short_ag(struct ae_pipe *ae)
{
	const struct ae_set *last = &ae->param->result[AE_SHORT];
	struct tisp_ae_ctrls *c = ae->ctrls;
	struct ae_set *set = &ae->state->set[AE_SHORT];
	u32 ag = set->again, dg = set->dgain;
	int q = ae_point(ae);

	if (!ae->state->flags.short_first && last->again == ag && last->dgain == dg && !c->freeze)
		return;
	if (c->freeze) {
		ag = c->again_short;
		dg = fix_point_mult2_32(q, c->dgain_short, c->isp_dgain_short);
	}
	set->again = ag;
	if (!ae->mode->comp.same_again)
		set->again = tisp_set_sensor_analog_gain_short(ae->dev, ag);
	c->dgain_short = GAIN_ONE;
	dg = fix_point_div_32(q, fix_point_mult2_32(q, ag, dg), fix_point_mult2_32(q, set->again, GAIN_ONE));
	set->dgain = min(dg, ae->param->limits[AE_SHORT].max.isp_dgain);
}

/* puts the new settings in front, or also in the place of all those before */
static void ae_cache_add(struct ae_cache *cache, u32 delay, int q, const struct ae_set *set, bool fill)
{
	int i;

	for (i = delay; i >= 0; i--) {
		cache->ev[i + 1] = cache->ev[i];
		cache->tgain[i + 1] = cache->tgain[i];
		cache->set[i + 1] = cache->set[i];
	}
	cache->ev[0] = fix_point_mult3_32(q, set->integration_time << q, set->again, set->dgain);
	cache->tgain[0] = fix_point_mult2_32(q, set->again, set->dgain);
	cache->set[0] = *set;
	if (fill) {
		for (i = 1; i <= delay + 1; i++) {
			cache->ev[i] = cache->ev[0];
			cache->tgain[i] = cache->tgain[0];
			cache->set[i] = cache->set[0];
		}
	}
}

/*
 * Sets the long exposure, and tells the other modules and the user about the
 * settings that take effect now: these are "delay" frames old.
 */
static void ae_long_ev_alloc(struct ae_pipe *ae)
{
	static const struct {
		u8 ev, tgain, again, ir;
	} ids[TISP_PIPE_NUM] = {
		{ TISP_EVENT_MAIN_EV, TISP_EVENT_MAIN_TGAIN, TISP_EVENT_MAIN_AGAIN, TISP_EVENT_MAIN_AE_IR },
		{ TISP_EVENT_SEC_EV, TISP_EVENT_SEC_TGAIN, TISP_EVENT_SEC_AGAIN, TISP_EVENT_SEC_AE_IR },
	};
	struct ae_flags *flags = &ae->state->flags;
	struct ae_cache *cache = &ae->state->cache[AE_LONG];
	const struct ae_set *set = &ae->state->set[AE_LONG];
	struct tisp_ae_ctrls *c = ae->ctrls;
	u32 delay = ae_delay(ae), now = delay + 1, log2;
	bool all = flags->first || c->manual;
	int dev = ae->dev;

	tisp_ae_long_set_sensor_integration_time(ae);
	tisp_set_ae_long_ag(ae);
	ae_cache_add(cache, delay, ae_point(ae), set, flags->fill_cache || c->manual);
	flags->fill_cache = false;
	ae_write_dgain(ae, AE_LONG, cache->set[delay].dgain);
	ae->param->result[AE_LONG] = *set;

	if (all || cache->ev[delay] != cache->ev[now] || c->ev != cache->ev[now]) {
		tisp_push_event1(dev, ids[dev].ev, cache->ev[now]);
		c->ev = cache->ev[now];
	}
	if (!c->integration_time_manual)
		c->integration_time = cache->set[now].integration_time;
	if (!c->manual)
		c->isp_dgain = cache->set[now].dgain;

	log2 = gain_to_log2(cache->tgain[now]);
	if (all || cache->tgain[delay] != cache->tgain[now] || c->tgain_db != log2) {
		tisp_push_event1(dev, ids[dev].tgain, log2);
		c->tgain_db = log2;
	}
	log2 = gain_to_log2(cache->set[now].again);
	if (all || cache->set[delay].again != cache->set[now].again || c->again != cache->set[now].again) {
		tisp_push_event1(dev, ids[dev].again, log2);
		c->again = cache->set[now].again;
		c->again_db = log2;
	}
	tisp_push_event1(dev, ids[dev].ir, ae->state->ir_luma);
	flags->first = false;
}

static void ae_short_ev_alloc(struct ae_pipe *ae)
{
	static const struct {
		u8 ev, tgain, again;
	} ids[TISP_PIPE_NUM] = {
		{ TISP_EVENT_MAIN_EV_SHORT, TISP_EVENT_MAIN_TGAIN_SHORT, TISP_EVENT_MAIN_AGAIN_SHORT },
		{ TISP_EVENT_SEC_EV_SHORT, TISP_EVENT_SEC_TGAIN_SHORT, TISP_EVENT_SEC_AGAIN_SHORT },
	};
	struct ae_flags *flags = &ae->state->flags;
	struct ae_cache *cache = &ae->state->cache[AE_SHORT];
	const struct ae_set *set = &ae->state->set[AE_SHORT];
	struct tisp_ae_ctrls *c = ae->ctrls;
	u32 delay = ae_delay(ae), now = delay + 1, log2;
	bool all = flags->short_first || c->freeze;
	int dev = ae->dev;
	bool check = dev == TISP_MAIN;	/* the second device doesn't look at what the user was told */

	tisp_ae_short_expt(ae);
	tisp_ae_short_set_sensor_integration_time(ae);
	tisp_set_ae_short_ag(ae);
	ae_cache_add(cache, delay, ae_point(ae), set, flags->short_fill_cache || c->freeze);
	flags->short_fill_cache = false;
	ae_write_dgain(ae, AE_SHORT, cache->set[delay].dgain);
	ae->param->result[AE_SHORT] = *set;

	if (all || cache->ev[delay] != cache->ev[now] || (check && c->ev_short != cache->ev[now])) {
		tisp_push_event1(dev, ids[dev].ev, cache->ev[now]);
		c->ev_short = cache->ev[now];
	}
	c->integration_time_short = cache->set[now].integration_time;
	c->isp_dgain_short = cache->set[now].dgain;

	log2 = gain_to_log2(cache->tgain[now]);
	if (all || cache->tgain[delay] != cache->tgain[now] || (check && c->tgain_db_short != log2)) {
		tisp_push_event1(dev, ids[dev].tgain, log2);
		c->tgain_db_short = log2;
	}
	log2 = gain_to_log2(cache->set[now].again);
	if (all || cache->set[delay].again != cache->set[now].again ||
	    (check && c->again_short != cache->set[now].again)) {
		tisp_push_event1(dev, ids[dev].again, log2);
		c->again_short = cache->set[now].again;
		c->again_db_short = log2;
	}
	flags->short_first = false;
}

/* a program does the exposure control; it may start or stop that while a frame is processed */
static bool ae_is_custom(const struct ae_pipe *ae)
{
	return ACCESS_ONCE(ae->custom.enable);
}

/* the hardware has written a histogram, the last part of a frame's statistics */
static void ae_process(struct ae_pipe *ae)
{
	if (ae->state->statis_type == AE_STATIS_LONG) {
		if (!ae_is_custom(ae))
			tisp_ae_long_ctrls_update(ae);
		tisp_ae_long_alogrithm(ae);
		if (!ae_is_custom(ae)) {
			ae_long_ev_alloc(ae);
			if (ae->wdr_en == 1 && !(system_reg_read(ISP_WDR_CTL) & WDR_SHORT_STATIS(ae->dev))) {
				tisp_ae_short_ctrls_update(ae);
				ae_short_ev_alloc(ae);
			}
		}
		ae_update_user_statis(ae);
	} else {
		if (!ae_is_custom(ae))
			tisp_ae_short_ctrls_update(ae);
		tisp_ae_short_weight_mean2(ae);
		if (!ae_is_custom(ae))
			ae_short_ev_alloc(ae);
	}
	/* it may have begun to wait for this frame since the start */
	if (ae_is_custom(ae))
		private_complete(&ae_algo_comp[ae->dev]);
}

int tisp_ae_main_process(void)
{
	ae_process(&ae_pipes[TISP_MAIN]);
	return 0;
}

int tisp_ae_sec_process(void)
{
	ae_process(&ae_pipes[TISP_SEC]);
	return 0;
}

/* ---- the start and the end ---- */

static void ae_deinit(struct ae_pipe *ae)
{
	if (ae->state)
		private_vfree(ae->state);
	if (ae->param)
		private_vfree(ae->param);
	if (aeShowPar[ae->dev])
		private_vfree(aeShowPar[ae->dev]);
	/* others read through these: still pointed into ae->param */
	memset(&ae->now, 0, sizeof(ae->now));
	ae->state = NULL;
	ae->param = NULL;
	aeShowPar[ae->dev] = NULL;
}

int tisp_ae_main_deinit(void)
{
	ae_deinit(&ae_pipes[TISP_MAIN]);
	return 0;
}

int tisp_ae_sec_deinit(void)
{
	ae_deinit(&ae_pipes[TISP_SEC]);
	return 0;
}

static void ae_init_cache(struct ae_cache *cache)
{
	int i;

	for (i = 0; i <= AE_MAX_DELAY; i++) {
		cache->ev[i] = 1024;
		cache->tgain[i] = 1024;
		cache->set[i].integration_time = 1024;
		cache->set[i].again = 1024;
		cache->set[i].dgain = 1024;
	}
}

static void ae_init_state(struct ae_state *st, u16 width, u16 height)
{
	memset(st, 0, sizeof(*st));
	st->nodes_num = AE_FLICKER_NODES - 1;
	st->width = width;
	st->height = height;
	st->area.cnt = 1000;
	st->flags.first = true;
	st->flags.short_first = true;
	st->flags.split_done = true;
	st->flags.fill_cache = true;
	st->flags.short_fill_cache = true;
	ae_init_cache(&st->cache[AE_LONG]);
	ae_init_cache(&st->cache[AE_SHORT]);
	st->comp = 128;
	st->ir_luma = 50;
}

static int ae_init(struct ae_pipe *ae, u16 width, u16 height)
{
	ae->state = private_vmalloc(sizeof(*ae->state));
	ae->param = private_vmalloc(sizeof(*ae->param));
	aeShowPar[ae->dev] = private_vmalloc(AE_SHOW_NUM * sizeof(u16));
	if (!ae->state || !ae->param || !aeShowPar[ae->dev]) {
		ae_deinit(ae);
		return -ENOMEM;
	}
	memset(ae->param, 0, sizeof(*ae->param));
	memset(aeShowPar[ae->dev], 0, AE_SHOW_NUM * sizeof(u16));
	ae_init_state(ae->state, width, height);
	ae->wdr_en = 0;
	ae->ev_init_en = 0;
	ae->ev_init = 500;
	/* the modules start anew: the user algorithm's first gain is a change for them */
	ae->custom = (struct ae_custom){ .enable = ae->custom.enable };
	tisp_ae_params_transmit(ae);
	tisp_ae_params_refresh(ae, tparamsN[ae->dev]->ae, true);
	ae_apply_params(ae);
	return 0;
}

int tisp_ae_main_init(u16 width, u16 height)
{
	int ret = ae_init(&ae_pipes[TISP_MAIN], width, height);

	if (ret)
		return ret;
	system_irq_func_set(AE_MAIN_HIST_IRQ, tisp_ae_main_interrupt_hist);
	system_irq_func_set(AE_MAIN_STATIC_IRQ, tisp_ae_main_interrupt_static);
	system_irq_func_set(AE_MAIN_AI_IRQ, tisp_ae_ai_interrupt_static);
	tisp_event_set_cb(TISP_MAIN, TISP_EVENT_MAIN_AE, tisp_ae_main_process);
	return 0;
}

int tisp_ae_sec_init(u16 width, u16 height)
{
	int ret = ae_init(&ae_pipes[TISP_SEC], width, height);

	if (ret)
		return ret;
	system_irq_func_set(AE_SEC_HIST_IRQ, tisp_ae_sec_interrupt_hist);
	system_irq_func_set(AE_SEC_STATIC_IRQ, tisp_ae_sec_interrupt_static);
	tisp_event_set_cb(TISP_SEC, TISP_EVENT_SEC_AE, tisp_ae_sec_process);
	return 0;
}

/* ---- the user's settings ---- */

static void ae_split_again(struct ae_pipe *ae)
{
	ae->state->flags.split_done = false;
}

/* the second device takes any number but 0 for "on", where the first one wants a 1 */
static bool ae_is_on(u32 manual, bool any)
{
	return any ? manual != 0 : manual == 1;
}

/* one setting that the user fixes, if "manual" is on, or leaves to AE */
static void ae_set_manual(u32 *manual, u32 *value, u32 new_manual, u32 new_value, bool any, const char *name)
{
	*manual = new_manual;
	if (ae_is_on(new_manual, any)) {
		*value = new_value;
		isp_printf(ISP_INFO_LEVEL, "%s is manual: %d\n", name, new_value);
	}
}

static void ae_set_long_manual(struct tisp_ae_ctrls *c, const struct tisp_ae_ctrls *n, bool any)
{
	c->manual = n->manual;
	if (ae_is_on(n->manual, any)) {
		c->integration_time = n->integration_time;
		c->again = n->again;
		c->dgain = n->dgain;
		c->isp_dgain = n->isp_dgain;
		isp_printf(ISP_INFO_LEVEL, "ae is manual: it %d, ag %d, sensor dgain %d, isp dgain %d\n",
			   n->integration_time, n->again, n->dgain, n->isp_dgain);
		return;
	}
	ae_set_manual(&c->integration_time_manual, &c->integration_time,
		      n->integration_time_manual, n->integration_time, any, "it");
	ae_set_manual(&c->again_manual, &c->again, n->again_manual, n->again, any, "ag");
	ae_set_manual(&c->isp_dgain_manual, &c->isp_dgain, n->isp_dgain_manual, n->isp_dgain, any, "isp dgain");
	ae_set_manual(&c->dgain_manual, &c->dgain, n->dgain_manual, n->dgain, any, "sensor dgain");
}

static void ae_set_short_manual(struct tisp_ae_ctrls *c, const struct tisp_ae_ctrls *n, bool any)
{
	c->freeze = n->freeze;
	if (ae_is_on(n->freeze, any)) {
		c->integration_time_short = n->integration_time_short;
		c->again_short = n->again_short;
		c->dgain_short = n->dgain_short;
		c->isp_dgain_short = n->isp_dgain_short;
		isp_printf(ISP_INFO_LEVEL, "short ae is manual: it %d, ag %d, sensor dgain %d, isp dgain %d\n",
			   n->integration_time_short, n->again_short, n->dgain_short, n->isp_dgain_short);
		return;
	}
	ae_set_manual(&c->integration_time_short_manual, &c->integration_time_short,
		      n->integration_time_short_manual, n->integration_time_short, any, "short it");
	ae_set_manual(&c->again_short_manual, &c->again_short,
		      n->again_short_manual, n->again_short, any, "short ag");
	ae_set_manual(&c->isp_dgain_short_manual, &c->isp_dgain_short,
		      n->isp_dgain_short_manual, n->isp_dgain_short, any, "short isp dgain");
	ae_set_manual(&c->dgain_short_manual, &c->dgain_short,
		      n->dgain_short_manual, n->dgain_short, any, "short sensor dgain");
}

void tisp_ae_main_manual_set(struct tisp_ae_ctrls ctrls)
{
	ae_set_long_manual(&tisp_ae_main_ctrls, &ctrls, false);
	ae_set_short_manual(&tisp_ae_main_ctrls, &ctrls, false);
	ae_split_again(&ae_pipes[TISP_MAIN]);
}

void tisp_ae_sec_manual_set(struct tisp_ae_ctrls ctrls)
{
	ae_set_long_manual(&tisp_ae_sec_ctrls, &ctrls, true);
	ae_set_short_manual(&tisp_ae_sec_ctrls, &ctrls, true);
	ae_split_again(&ae_pipes[TISP_SEC]);
}

int tisp_ae_main_manual_get(struct tisp_ae_ctrls *ctrls)
{
	*ctrls = tisp_ae_main_ctrls;
	return 0;
}

int tisp_ae_sec_manual_get(struct tisp_ae_ctrls *ctrls)
{
	*ctrls = tisp_ae_sec_ctrls;
	return 0;
}

/* all the limits; the next frame checks them */
static int ae_min_max_set(struct ae_pipe *ae, const struct tisp_ae_ctrls *n)
{
	struct tisp_ae_ctrls *c = ae->ctrls;

	c->max_again = n->max_again;
	c->max_dgain = n->max_dgain;
	c->max_integration_time = n->max_integration_time;
	c->max_isp_dgain = n->max_isp_dgain;
	c->max_again_short = n->max_again_short;
	c->max_integration_time_short = n->max_integration_time_short;
	c->max_dgain_short = n->max_dgain_short;
	c->max_isp_dgain_short = n->max_isp_dgain_short;
	c->min_again = n->min_again;
	c->min_dgain = n->min_dgain;
	c->min_integration_time = n->min_integration_time;
	c->min_isp_dgain = n->min_isp_dgain;
	c->min_again_short = n->min_again_short;
	c->min_integration_time_short = n->min_integration_time_short;
	c->min_dgain_short = n->min_dgain_short;
	c->min_isp_dgain_short = n->min_isp_dgain_short;
	ae_split_again(ae);
	return 0;
}

int tisp_ae_main_min_max_set(struct tisp_ae_ctrls ctrls)
{
	return ae_min_max_set(&ae_pipes[TISP_MAIN], &ctrls);
}

int tisp_ae_sec_min_max_set(struct tisp_ae_ctrls ctrls)
{
	return ae_min_max_set(&ae_pipes[TISP_SEC], &ctrls);
}

/* gains here are log2 with 5 fraction bits */
static int ae_s_max_again(struct ae_pipe *ae, u32 gain)
{
	u32 max = ae_sensor(ae)->max_again << 11;

	if (gain > max) {
		isp_printf(ISP_ERROR_LEVEL, "%d not in range, max_again must between 0~%d\n", gain, max);
		return -1;
	}
	ae->ctrls->max_again = tisp_math_exp2(gain, 5, 10);
	ae_split_again(ae);
	return 0;
}

static int ae_s_max_isp_dgain(struct ae_pipe *ae, u32 gain)
{
	ae->ctrls->max_isp_dgain = tisp_math_exp2(gain, 5, 10);
	ae_split_again(ae);
	return 0;
}

int tisp_ae_main_s_max_again(u32 gain)
{
	return ae_s_max_again(&ae_pipes[TISP_MAIN], gain);
}

int tisp_ae_sec_s_max_again(u32 gain)
{
	return ae_s_max_again(&ae_pipes[TISP_SEC], gain);
}

int tisp_ae_main_s_max_isp_dgain(u32 gain)
{
	return ae_s_max_isp_dgain(&ae_pipes[TISP_MAIN], gain);
}

int tisp_ae_sec_s_max_isp_dgain(u32 gain)
{
	return ae_s_max_isp_dgain(&ae_pipes[TISP_SEC], gain);
}

/* the least time and analog gain of the long exposure */
static int ae_g_min(const struct ae_pipe *ae, u32 *min)
{
	min[0] = ae->param->limits[AE_LONG].min.integration_time;
	min[1] = ae->param->limits[AE_LONG].min.again;
	return 0;
}

int tisp_ae_main_g_min(u32 *min)
{
	return ae_g_min(&ae_pipes[TISP_MAIN], min);
}

int tisp_ae_sec_g_min(u32 *min)
{
	return ae_g_min(&ae_pipes[TISP_SEC], min);
}

static void ae_set_min(u32 *min, u32 value, u32 least, u32 max, const char *name)
{
	if (value >= least && value <= max)
		*min = value;
	else
		isp_printf(ISP_INFO_LEVEL, "invalid min %s %d, the max is %d\n", name, value, max);
}

static int ae_s_min(struct ae_pipe *ae, u32 it, u32 again, u32 it_short, u32 again_short)
{
	const struct ae_gains *max = &ae->param->limits[AE_LONG].max;
	const struct ae_gains *max_short = &ae->param->limits[AE_SHORT].max;
	struct tisp_ae_ctrls *c = ae->ctrls;

	ae_set_min(&c->min_integration_time, it, 1, max->integration_time, "it");
	ae_set_min(&c->min_again, again, GAIN_ONE, max->again, "again");
	if (ae->wdr_en == 1) {
		ae_set_min(&c->min_integration_time_short, it_short, 1, max_short->integration_time, "short it");
		ae_set_min(&c->min_again_short, again_short, GAIN_ONE, max_short->again, "short again");
	}
	ae_split_again(ae);
	return 0;
}

int tisp_ae_main_s_min(u32 it, u32 again, u32 it_short, u32 again_short)
{
	return ae_s_min(&ae_pipes[TISP_MAIN], it, again, it_short, again_short);
}

int tisp_ae_sec_s_min(u32 it, u32 again, u32 it_short, u32 again_short)
{
	return ae_s_min(&ae_pipes[TISP_SEC], it, again, it_short, again_short);
}

/* the exposure value to start with, if enable is 1 at once */
void tisp_ae_ev_start_set(int dev, int enable, u32 ev)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	struct ae_flags *f = &ae->state->flags;

	ae->ev_init = ev;
	ae->ev_init_en = (u8)enable;
	if (enable == 1) {
		f->first = true;
		f->fill_cache = true;
		f->short_fill_cache = true;
	}
}

void tisp_ae_ir_en_update(int dev, u32 enable)
{
	ae_get_pipe(dev)->state->ir_en = enable;
}

void tisp_ae_get_tgain(int dev, u32 *tgain)
{
	*tgain = ae_get_pipe(dev)->ctrls->tgain_db;
}

/* an edge of the area follows only if it moves by more than a quarter of a zone */
static u32 ae_move_edge(u32 *edge, u32 pos, u32 picture, u32 half_zone)
{
	u32 diff;

	pos = min(pos, picture);
	diff = *edge > pos ? *edge - pos : pos - *edge;
	if (diff > half_zone / 2)
		*edge = pos;
	return *edge;
}

/* the zones between two edges */
static void ae_area_zones(u32 low, u32 high, u32 half_zone, u32 num, u32 *first, u32 *last)
{
	*first = (low * 2 + half_zone * 2) / (half_zone * 4);
	*last = (high * 2 + half_zone * 2) / (half_zone * 4);
	if (*first < *last)
		(*last)--;
	*first = min(*first, num - 1);
	*last = min(*last, num - 1);
}

/* gives an area of the picture more weight and the rest less, a bit more with each call */
void tisp_ae_sepc_area(int dev, const struct tisp_face_attr *face)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	struct ae_state *st = ae->state;
	const struct ae_zone_config *z = ae->zone;
	struct ae_area *a = &st->area;
	u32 h = z->h_size[0] & 0x7fff, v = z->v_size[0] & 0x7fff;
	u32 col0, col1, row0, row1, x, y;

	a->enable = face->enable;
	ae_restart(ae);
	ae_split_again(ae);

	ae_move_edge(&a->left, face->left, st->width, h);
	ae_move_edge(&a->right, face->right, st->width, h);
	ae_area_zones(a->left, a->right, h, z->cols, &col0, &col1);
	ae_move_edge(&a->top, face->top, st->height, v);
	ae_move_edge(&a->bottom, face->bottom, st->height, v);
	ae_area_zones(a->top, a->bottom, v, z->rows, &row0, &row1);

	if (a->enable != 1)
		return;
	if (a->cnt + 6 < AE_AREA_CNT_ON) {
		a->cnt += 6;
		return;
	}
	a->cnt = AE_AREA_CNT_ON;
	for (y = 0; y < TISP_MAX_NODES; y++) {
		for (x = 0; x < TISP_MAX_NODES; x++) {
			u8 *w = &ae->mode->zone_weight[y * TISP_MAX_NODES + x];

			if (y >= row0 && y <= row1 && x >= col0 && x <= col1)
				*w = (u8)(*w + 1) <= 8 ? *w + 1 : 8;
			else if (*w)
				(*w)--;
		}
	}
	ae->mode->scene.mode = 0;
}

void tisp_ae_set_weight(int dev, const struct tisp_ae_weight_attr *attr)
{
	struct ae_mode *mode = ae_get_pipe(dev)->mode;
	struct tisp_ae_param *main = ae_pipes[TISP_MAIN].param;
	int i;

	if (attr->roi_enable == 1) {
		memcpy(mode->roi_weight, attr->roi, sizeof(mode->roi_weight));
		for (i = 0; i < AE_ZONES; i++)
			mode->roui_weight[i] = 8 - attr->roi[i];
	}
	if (attr->weight_enable == 1) {
		memcpy(mode->zone_weight, attr->weight, sizeof(mode->zone_weight));
		/* the first device's weights for both modes, whatever dev is */
		if (main)
			for (i = 0; i < 2; i++)
				memcpy(main->mode[i].zone_weight, attr->weight, sizeof(mode->zone_weight));
	}
}

void tisp_ae_get_weight(int dev, struct tisp_ae_weight_attr *attr)
{
	const struct ae_mode *mode = ae_get_pipe(dev)->mode;

	memcpy(attr->roi, mode->roi_weight, sizeof(attr->roi));
	memcpy(attr->weight, mode->zone_weight, sizeof(attr->weight));
}

/* a time in the attribute's unit to lines */
static u32 ae_time_to_lines(const struct tisp_ae_exprinfo *info, u32 time, u32 line_us)
{
	return info->unit ? time / line_us : time;
}

/* all of the user's settings and limits; what the user doesn't limit gets the sensor's limits */
void tisp_ae_set_exprinfo_attr(int dev, const struct tisp_ae_exprinfo *info)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	const struct tisp_sensor_info *s = &tisp_par_info.sensor[dev];
	const struct tisp_ae_param *tuning = (const void *)tparamsN[dev]->ae;
	const struct tisp_expr_attr *e = &info->expr, *es = &info->expr_short;
	u32 line_us = (s->fps & 0xffff) * 1000000 / (s->total_height * s->fps >> 16);
	struct tisp_ae_ctrls *c = ae->ctrls, n;

#define LINES(time)	ae_time_to_lines(info, time, line_us)
	n.manual = e->manual;
	n.integration_time_manual = e->mode.integration_time;
	n.again_manual = e->mode.again;
	n.dgain_manual = e->mode.dgain;
	n.isp_dgain_manual = e->mode.isp_dgain;
	n.integration_time = LINES(e->now.integration_time);
	n.again = e->now.again;
	n.dgain = e->now.dgain;
	n.isp_dgain = e->now.isp_dgain;
	ae_set_long_manual(c, &n, false);

	n.freeze = es->manual;
	n.integration_time_short_manual = es->mode.integration_time;
	n.again_short_manual = es->mode.again;
	n.dgain_short_manual = es->mode.dgain;
	n.isp_dgain_short_manual = es->mode.isp_dgain;
	n.integration_time_short = LINES(es->now.integration_time);
	n.again_short = es->now.again;
	n.dgain_short = es->now.dgain;
	n.isp_dgain_short = es->now.isp_dgain;
	ae_set_short_manual(c, &n, false);

	c->max_again = e->max_mode.again == 1 ? e->max.again : s->max_again;
	c->max_dgain = e->max_mode.dgain == 1 ? e->max.dgain : s->max_dgain;
	c->max_integration_time = e->max_mode.integration_time == 1 ?
				  LINES(e->max.integration_time) : s->max_integration_time;
	c->max_isp_dgain = e->max_mode.isp_dgain == 1 ? e->max.isp_dgain :
			   tuning->limits[AE_LONG].max.isp_dgain;
	c->max_again_short = es->max_mode.again == 1 ? es->max.again : s->max_again_short;
	c->max_integration_time_short = es->max_mode.integration_time == 1 ?
					LINES(es->max.integration_time) : s->max_integration_time_short;
	c->max_dgain_short = es->max_mode.dgain == 1 ? es->max.dgain : s->max_dgain;
	c->max_isp_dgain_short = es->max_mode.isp_dgain == 1 ? es->max.isp_dgain : s->max_dgain;

	c->min_again = e->min_mode.again == 1 ? e->min.again : GAIN_ONE;
	c->min_dgain = e->min_mode.dgain == 1 ? e->min.dgain : GAIN_ONE;
	c->min_integration_time = e->min_mode.integration_time == 1 ?
				  LINES(e->min.integration_time) : s->min_integration_time;
	c->min_isp_dgain = e->min_mode.isp_dgain == 1 ? e->min.isp_dgain : GAIN_ONE;
	c->min_again_short = es->min_mode.again == 1 ? es->min.again : GAIN_ONE;
	c->min_integration_time_short = es->min_mode.integration_time == 1 ?
					LINES(es->min.integration_time) : s->min_integration_time_short;
	c->min_dgain_short = es->min_mode.dgain == 1 ? es->min.dgain : GAIN_ONE;
	c->min_isp_dgain_short = es->min_mode.isp_dgain == 1 ? es->min.isp_dgain : GAIN_ONE;
#undef LINES
	ae_split_again(ae);
}

/* ---- an algorithm in user space ---- */

/* enable 1: from now on it does the AE; gets the settings of now and their limits */
void tisp_ae_algo_init(int dev, int enable, struct tisp_ae_algo_init *init)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	const struct tisp_ae_ctrls *c = ae->ctrls;
	const struct tisp_ae_statis *h = &ae->hist;

	ae->custom.enable = enable;
	if (enable != 1)
		return;

	init->ver = 0;
	init->now.integration_time = c->integration_time;
	init->now.again = c->again;
	init->now.dgain = c->dgain;
	init->now.isp_dgain = c->isp_dgain;
	init->min.integration_time = c->min_integration_time;
	init->min.again = c->min_again;
	init->min.dgain = c->min_dgain;
	init->min.isp_dgain = c->min_isp_dgain;
	init->max.integration_time = c->max_integration_time;
	init->max.again = c->max_again;
	init->max.dgain = c->max_dgain;
	init->max.isp_dgain = c->max_isp_dgain;
	init->now_short.integration_time = c->integration_time_short;
	init->now_short.again = c->again_short;
	init->now_short.dgain = c->dgain_short;
	init->now_short.isp_dgain = c->isp_dgain_short;
	init->min_short.integration_time = c->min_integration_time_short;
	init->min_short.again = c->min_again_short;
	init->min_short.dgain = c->min_dgain_short;
	init->min_short.isp_dgain = c->min_isp_dgain_short;
	init->max_short.integration_time = c->max_integration_time_short;
	init->max_short.again = c->max_again_short;
	init->max_short.dgain = c->max_dgain_short;
	init->max_short.isp_dgain = c->max_isp_dgain_short;

	memset(&init->statis, 0, sizeof(init->statis));
	init->statis.enable = 1;
	init->statis.location.start_h = 1;
	init->statis.location.start_v = 1;
	init->statis.location.node_h = h->zone_hor;
	init->statis.location.node_v = h->zone_ver;
	memcpy(init->statis.hist_thresholds, h->hist_nodes, sizeof(init->statis.hist_thresholds));
}

void tisp_ae_algo_deinit_internal(int dev)
{
	struct ae_pipe *ae = ae_get_pipe(dev);

	if (ae->custom.enable == 1)
		ae->custom.enable = 0;
}

/* the ISP's gain makes up for what the sensor's steps lose; .10 numbers here */
static u32 ae_algo_isp_dgain(const struct ae_gains *want, u32 again, u32 dgain)
{
	return fix_point_mult2_32(10, want->isp_dgain,
				  fix_point_div_32(10, fix_point_mult2_32(10, want->again, want->dgain),
						   fix_point_mult2_32(10, again, dgain)));
}

/* sets what it wants, and tells the other modules; these have the first device's events on both queues */
void tisp_ae_algo_handle(int dev, const struct tisp_ae_algo_attr *attr)
{
	struct ae_pipe *ae = ae_get_pipe(dev);
	struct tisp_ae_ctrls *c = ae->ctrls;
	struct ae_custom *last = &ae->custom;
	const struct ae_gains *set = &attr->set, *ss = &attr->set_short;
	u32 it, again, dgain, isp_dgain, ev, tgain, log2;
	u32 ev_short = 0, tgain_short = 0, again_short = ss->again;

	it = tisp_set_sensor_integration_time(dev, set->integration_time);
	again = set->again;
	if (it != set->integration_time)
		again = ae_adjust_gain(10, again, set->integration_time, it);
	c->integration_time = it;
	again = tisp_set_sensor_analog_gain(dev, again);
	dgain = tisp_set_sensor_digital_gain(dev, set->dgain);
	c->dgain = dgain;
	isp_dgain = ae_algo_isp_dgain(set, again, dgain);
	if (ae->wdr_en == 0)
		tisp_gib_ae_write_dgain(dev, isp_dgain, isp_dgain, isp_dgain, isp_dgain);
	else
		tisp_blc_ae_write_dgain(dev, AE_LONG, isp_dgain, isp_dgain, isp_dgain);
	system_reg_set_ae_trig(3, dev);
	c->isp_dgain = isp_dgain;
	ev = fix_point_mult2_32(10, fix_point_mult3_32(10, it << 10, again, dgain), isp_dgain);
	tgain = fix_point_mult3_32(10, again, dgain, isp_dgain);

	if (ae->wdr_en == 1) {
		it = tisp_set_sensor_integration_time_short(dev, ss->integration_time);
		if (it != ss->integration_time)
			again_short = ae_adjust_gain(10, again_short, ss->integration_time, it);
		c->integration_time_short = it;
		again_short = tisp_set_sensor_analog_gain_short(dev, again_short);
		dgain = tisp_set_sensor_digital_gain_short(dev, ss->dgain);
		c->dgain_short = dgain;
		isp_dgain = ae_algo_isp_dgain(ss, again_short, dgain);
		tisp_blc_ae_write_dgain(dev, AE_SHORT, isp_dgain, isp_dgain, isp_dgain);
		system_reg_set_ae_trig(3, dev);
		c->isp_dgain_short = isp_dgain;
		ev_short = fix_point_mult2_32(10, fix_point_mult3_32(10, it << 10, again_short, dgain), isp_dgain);
		tgain_short = fix_point_mult3_32(10, again_short, dgain, isp_dgain);
	}

	if (last->ev != ev) {
		tisp_push_event1(dev, TISP_EVENT_MAIN_EV, ev);
		c->ev = ev;
		last->ev = ev;
	}
	if (last->tgain != tgain) {
		log2 = gain_to_log2(tgain);
		tisp_push_event1(dev, TISP_EVENT_MAIN_TGAIN, log2);
		c->tgain_db = log2;
		last->tgain = tgain;
	}
	if (last->again != again) {
		log2 = gain_to_log2(again);
		tisp_push_event1(dev, TISP_EVENT_MAIN_AGAIN, log2);
		c->again = again;
		c->again_db = log2;
		last->again = again;
	}
	if (last->ev_short != ev_short) {
		tisp_push_event1(dev, TISP_EVENT_MAIN_EV_SHORT, ev_short);
		last->ev_short = ev_short;
		c->ev_short = ev;	/* the long exposure's */
	}
	if (last->tgain_short != tgain_short) {
		log2 = gain_to_log2(tgain_short);
		tisp_push_event1(TISP_MAIN, TISP_EVENT_MAIN_TGAIN_SHORT, log2);	/* whatever dev is */
		c->tgain_db_short = log2;
		last->tgain_short = tgain_short;
	}
	if (again_short) {	/* always, and then the long gain's event comes again */
		log2 = gain_to_log2(again_short);
		tisp_push_event1(dev, TISP_EVENT_MAIN_AGAIN_SHORT, log2);
		c->again_short = again_short;
		c->again_db_short = log2;
		last->again = again_short;
	}
}
