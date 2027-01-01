/*
 * T41 auto exposure. The hardware gives sums of luma and pixel counts for up
 * to 15 x 15 zones and a histogram. From these comes the mean luma, from it
 * the exposure value that leads to the target luma, and from that the
 * exposure time and the analog and digital gains: by a fixed order, or by a
 * list. With WDR a second, short exposure is a function of the first one.
 *
 * Unless told otherwise, gains and exposure values are fixed point numbers
 * with "pointpos" = 10 fraction bits ("q" here). The arithmetic is modulo
 * 2^32 where there is no u64.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <asm/div64.h>
#include <linux/completion.h>
#include <linux/spinlock.h>
#include "tiziano-3a.h"
#include "tiziano-ae.h"

/* registers */
#define ISP_HIST_CTL		0x0060	/* which histograms the buffer has */
#define HIST_CTL_RGB		(1 << 1)
#define HIST_CTL_IR		(1 << 2)
#define AE_VERSION_REG		0x0300
#define AE_VERSION		0x20220924
#define AE_UPDATE		0x19000	/* 1: take the new values */
#define AE_ZONE_CONFIG		0x19004
#define AE_ZONE_H_SIZE		0x19008	/* 4 registers */
#define AE_ZONE_V_SIZE		0x19018	/* 4 registers */
#define AE_THRESHOLDS		0x19028
#define AE_STATIC_DMA		0x1902c	/* 4 registers */
#define AE_HIST_DMA		0x1903c	/* 4 registers */
#define AE_DMA_CTL		0x1904c
#define AE_DMA_ENABLE		0x10010033
#define AE_DMA_INDEX		0x19050	/* the buffers written last: bits 0-1 histogram, 4-5 zones */
#define AE_ROI_H		0x19054
#define AE_ROI_V		0x19058
#define AE_ROI_STATIS		0x19060	/* 6 registers */
#define AE_LAST_REG		0x19078
#define AE_PM_REG_NUM		30

/* interrupts, for device 1 plus TISP_SEC_IRQ */
#define AE_STATIC_IRQ		4
#define AE_HIST_IRQ		5
#define AE_ROI_IRQ		61

/* interrupt results: both are "handled" to the caller */
#define AE_STATIC_DONE		1
#define AE_HIST_DONE		2

#define AE_DMA_NUM		4
#define AE_STATIC_DMA_SIZE	0x1000
#define AE_HIST_DMA_SIZE	0x800
#define AE_COUNT_MASK		0x1fffff	/* a histogram's bin */

#define AE_MAX_DELAY		8	/* frames between setting a gain and its effect */
#define GAIN_ONE		0x400

#define AE_FACE_HISTORY		30
#define AE_FACE_TARGET_MIN	10
#define AE_FACE_TARGET_MAX	200
#define AE_ROI_MAX_PIXELS	0x100000

/* the buffers that the hardware writes statistics to */
struct ae_buf_info {
	struct tisp_stat_buf zones;
	struct tisp_stat_buf hist;
};

struct ae_info {
	struct tisp_ae_param *param;	/* in the tuning parameters in use */
	struct tisp_ae_state *state;
	u32 wdr_en;
};

/* what a frame needs, taken from the parameters and the state when these change */
struct ae_cache {
	/* the settings of the last frames, the newest first */
	u64 ev[AE_MAX_DELAY + 2];
	u64 list_ev[AE_LIST_NUM];		/* the exposure values of "list" */
	u32 time[AE_MAX_DELAY + 2];		/* not used */
	u32 again[AE_MAX_DELAY + 2];
	u32 dgain[AE_MAX_DELAY + 2];
	u32 tgain[AE_MAX_DELAY + 2];
	u32 ev_short[AE_MAX_DELAY + 2];
	u32 time_short[AE_MAX_DELAY + 2];	/* not used */
	u32 again_short[AE_MAX_DELAY + 2];	/* not used */
	u32 dgain_short[AE_MAX_DELAY + 2];
	u32 tgain_short[AE_MAX_DELAY + 2];
	u32 reserved0[2];

	struct ae_gains set[AE_EXPOSURES];	/* the new settings */
	struct ae_limits limits[AE_EXPOSURES];
	struct ae_list_entry list[AE_LIST_NUM];
	struct ae_list_entry list_short[AE_LIST_NUM];
	u32 limit_cnt;				/* frames at the limit */
	u32 reserved1[3];
	u32 scene_luma[AE_NODES];
	u32 fps;
	u32 min_fps;
	u32 max_fps;
	struct ae_manual manual;
	u8 refresh;				/* there are other parameters */
	u32 roi_pixels;
	u32 reserved2;
	/* a rectangle (a face) that is measured instead of the picture */
	u8 face_target;
	u8 face_on;
	u32 ev_hist[AE_NODES];
	u32 reserved3[5];
	u32 face_hist[AE_FACE_HISTORY];
	struct {
		u32 left, top, right, bottom;
		u32 target;
		u32 enable;
	} face;
};

static struct ae_info *ae_info[TISP_PIPE_NUM];
static struct ae_buf_info *ae_buf_info[TISP_PIPE_NUM];

#define AE_START_GAINS	{ GAIN_ONE, GAIN_ONE, GAIN_ONE, GAIN_ONE, GAIN_ONE,	\
			  GAIN_ONE, GAIN_ONE, GAIN_ONE, GAIN_ONE }
#define AE_START_SET	{ 10, GAIN_ONE, GAIN_ONE, GAIN_ONE }
#define AE_START_LIMITS	{ { 5, GAIN_ONE, GAIN_ONE, GAIN_ONE },			\
			  { 400, 4 * GAIN_ONE, 4 * GAIN_ONE, 4 * GAIN_ONE } }

static struct ae_cache ae_cache_init[TISP_PIPE_NUM] = {
	{
		.ev = AE_START_GAINS,
		.list_ev = AE_START_GAINS,
		.time = AE_START_GAINS,
		.again = AE_START_GAINS,
		.dgain = AE_START_GAINS,
		.tgain = AE_START_GAINS,
		.ev_short = AE_START_GAINS,
		.time_short = AE_START_GAINS,
		.again_short = AE_START_GAINS,
		.dgain_short = AE_START_GAINS,
		.tgain_short = AE_START_GAINS,
		.set = { AE_START_SET, AE_START_SET },
		.limits = { AE_START_LIMITS, AE_START_LIMITS },
		.fps = 25 * GAIN_ONE,
		.min_fps = 5 * GAIN_ONE,
		.max_fps = 25 * GAIN_ONE,
		.face_target = 60,
	},
};
static struct ae_cache *const ae_cache[TISP_PIPE_NUM] = { &ae_cache_init[0], &ae_cache_init[1] };

/* the histogram, and a copy for the user that is always complete */
static struct tisp_ae_statis tisp_ae_hist[TISP_PIPE_NUM] = {
	{ .hist_nodes = { 13, 64, 144, 192 }, .zone_hor = TISP_MAX_NODES, .zone_ver = TISP_MAX_NODES },
};
static struct tisp_ae_statis tisp_ae_hist_last[TISP_PIPE_NUM] = {
	{ .hist_nodes = { 13, 64, 144, 192 }, .zone_hor = TISP_MAX_NODES, .zone_ver = TISP_MAX_NODES },
};
static spinlock_t slock_hist[TISP_PIPE_NUM] = {
	__SPIN_LOCK_UNLOCKED(slock_hist[0]), __SPIN_LOCK_UNLOCKED(slock_hist[1]),
};
static spinlock_t slock_stas[TISP_PIPE_NUM] = {
	__SPIN_LOCK_UNLOCKED(slock_stas[0]), __SPIN_LOCK_UNLOCKED(slock_stas[1]),
};

/* the first 900 bytes: of the last histogram; then the user's exposure compensation */
u8 ae_api_tmp[1028];
#define AE_API_TMP_COMP		0x400

/* the user's switches of the weights */
static struct {
	u8 roi_enable;
	u8 weight_enable;
} tisp_ae_api_cache[TISP_PIPE_NUM];

/* the settings that an algorithm in user space has made */
static u32 ta_custom_en[TISP_PIPE_NUM];
static u32 ta_custom_ev[TISP_PIPE_NUM];
static u32 ta_custom_tgain[TISP_PIPE_NUM];
static u32 ta_custom_again[TISP_PIPE_NUM];
static u32 ta_custom_ev_short[TISP_PIPE_NUM];
static u32 ta_custom_tgain_short[TISP_PIPE_NUM];

static int ae_point(int dev)
{
	return (u16)ae_info[dev]->param->pointpos;
}

/* the caches are no longer than AE_MAX_DELAY */
static u32 ae_delay(const struct tisp_ae_param *p)
{
	return min_t(u32, p->delay, AE_MAX_DELAY);
}

/* pixels per color of all zones, if they are as large as the first one */
static u32 ae_pixels(const struct tisp_ae_param *p, const struct tisp_ae_state *s)
{
	return p->zone.rows * p->zone.cols * s->h_size[0] * s->v_size[0];
}

/* the .10 linear gains to the .16 logarithm of the sensor drivers and the other modules, and back */
static u32 gain_to_log2(u32 gain)
{
	return tisp_log2_fixed_to_fixed(gain << 6, 16, 16);
}

static u32 log2_to_gain(u32 log2)
{
	return tisp_math_exp2(log2, 16, 16) >> 6;
}

/* numerator << 16 | denominator */
static u32 ae_fps(int q, u32 fps)
{
	return fix_point_div_32(q, (fps >> 16) << q, (fps & 0xffff) << q);
}

/* ---- suspend and resume ---- */

int tisp_ae_pm_get_regsize(int dev, u32 *num)
{
	*num += AE_PM_REG_NUM;
	return 0;
}

int tisp_ae_pm_suspend(int dev, u32 **buf)
{
	tisp_pm_save(buf, AE_ZONE_CONFIG, AE_LAST_REG);
	return 0;
}

int tisp_ae_pm_resume(int dev)
{
	system_reg_write(AE_UPDATE, 1);
	return 0;
}

/* ---- arithmetic ---- */

/* only the low half of b counts, 0 / 0 is 0 */
u64 tisp_ae_lib_div_64(u64 a, u64 b)
{
	if (b == 0)
		return 0;
	do_div(a, (u32)b);
	return a;
}

/* the line through (x0, y0) and (x1, y1) */
u32 tisp_ae_lib_bilinear_intp(u64 x, u64 x0, u64 x1, u32 y0, u32 y1)
{
	u64 dx = x > x0 ? x - x0 : x0 - x;
	u64 width = x1 > x0 ? x1 - x0 : x0 - x1;

	if (y1 < y0)
		return y0 - (u32)tisp_ae_lib_div_64(dx * (y0 - y1), width);
	return y0 + (u32)tisp_ae_lib_div_64(dx * (y1 - y0), width);
}

/*
 * The place of ev on a curve: -1 is before the first point, AE_NODES - 1
 * behind the last one; else it is between the point and the next one.
 */
static int ae_find_segment(u64 ev, const u64 *xs, int q)
{
	int i;

	if (ev <= xs[0] << q)
		return -1;
	if (ev >= xs[AE_NODES - 1] << q)
		return AE_NODES - 1;
	for (i = 0; i < AE_NODES - 1; i++)
		if (ev >= xs[i] << q && ev <= xs[i + 1] << q)
			return i;
	return 0;
}

/* ---- registers and interrupts ---- */

static int tisp_ae_malloc_cfg(int dev)
{
	struct ae_buf_info *info;
	void *buf;
	int i;

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	ae_buf_info[dev] = info;
	if (!info) {
		ISP_ERROR("%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		return -ENOMEM;
	}
	memset(info, 0, sizeof(*info));
	buf = private_kmalloc(AE_DMA_NUM * (AE_STATIC_DMA_SIZE + AE_HIST_DMA_SIZE), GFP_KERNEL);
	if (!buf) {
		ISP_ERROR("%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		return -ENOMEM;
	}
	info->zones.count = AE_DMA_NUM;
	info->zones.vaddr = buf;
	info->zones.paddr = TISP_DMA_ADDR(buf);
	info->hist.count = AE_DMA_NUM;
	info->hist.vaddr = buf + AE_DMA_NUM * AE_STATIC_DMA_SIZE;
	info->hist.paddr = TISP_DMA_ADDR(info->hist.vaddr);
	for (i = 0; i < AE_DMA_NUM; i++)
		system_reg_write(AE_STATIC_DMA + i * 4, info->zones.paddr + i * AE_STATIC_DMA_SIZE);
	for (i = 0; i < AE_DMA_NUM; i++)
		system_reg_write(AE_HIST_DMA + i * 4, info->hist.paddr + i * AE_HIST_DMA_SIZE);
	system_reg_write(AE_DMA_CTL, AE_DMA_ENABLE);
	return 0;
}

void system_reg_set_ae_trig(int dev)
{
	system_reg_write(AE_UPDATE, 1);
}

/* equal zones for all of the picture, and the thresholds */
void tisp_ae_set_hardware_param(int dev)
{
	const struct ae_zone_config *z = &ae_info[dev]->param->zone;
	struct tisp_ae_state *s = ae_info[dev]->state;
	int rows = tisp_node_num(z->rows), cols = tisp_node_num(z->cols), i;
	u32 high = max_t(u32, z->high_th, 255);		/* sic: the highest value at least */

	for (i = 0; i < cols; i++)
		s->h_size[i] = (s->width - z->start_h + 1) / 2 / cols;
	for (i = 0; i < rows; i++)
		s->v_size[i] = (s->height - z->start_v + 1) / 2 / rows;

	system_reg_write(AE_ZONE_CONFIG, cols << 28 | z->start_h << 16 | rows << 12 | z->start_v);
	for (i = 0; i < 3; i++)
		system_reg_write(AE_ZONE_H_SIZE + i * 4, tisp_pack4(&s->h_size[i * 4]));
	system_reg_write(AE_ZONE_H_SIZE + 12, tisp_pack3(&s->h_size[12]));
	for (i = 0; i < 3; i++)
		system_reg_write(AE_ZONE_V_SIZE + i * 4, tisp_pack4(&s->v_size[i * 4]));
	system_reg_write(AE_ZONE_V_SIZE + 12, tisp_pack3(&s->v_size[12]));
	system_reg_write(AE_THRESHOLDS, z->ctrl3 << 20 | z->ctrl2 << 16 | high * 2 / 3 << 8 | z->low_th);
}

static void ae_copy_hist(u32 *to, const u32 *from)
{
	int i;

	for (i = 0; i < AE_HIST_BINS; i++)
		to[i] = from[i] & AE_COUNT_MASK;
}

/* with both histograms the infrared one comes second */
static void tisp_ae_get_hist(int dev, const u32 *buf)
{
	struct tisp_ae_state *s = ae_info[dev]->state;
	bool rgb = system_reg_read(ISP_HIST_CTL) & HIST_CTL_RGB;
	bool ir = system_reg_read(ISP_HIST_CTL) & HIST_CTL_IR;
	unsigned long flags;

	__private_spin_lock_irqsave(&slock_hist[dev], &flags);
	if (rgb)
		ae_copy_hist(s->hist, buf);
	if (ir)
		ae_copy_hist(s->ir_hist, rgb ? buf + AE_HIST_BINS : buf);
	private_spin_unlock_irqrestore(&slock_hist[dev], flags);
}

int tisp_ae_interrupt_hist(int dev)
{
	u32 index = system_reg_read(AE_DMA_INDEX) & 3;
	void *buf = ae_buf_info[dev]->hist.vaddr + index * AE_HIST_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AE_HIST_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae_get_hist(dev, buf);
	tisp_push_event1(dev, TISP_EVENT_AE, 0);
	return AE_HIST_DONE;
}

/* unpacks the hardware's four words per zone */
static void tisp_ae_get_statistics(int dev, const u32 *p)
{
	const struct ae_zone_config *z = &ae_info[dev]->param->zone;
	struct tisp_ae_state *s = ae_info[dev]->state;
	struct ae_zone_statis *to = &s->zones;
	int rows = min_t(u16, z->rows, TISP_MAX_NODES), cols = min_t(u16, z->cols, TISP_MAX_NODES);
	int x, y;

	s->frame_num = p[3] >> 28 & 3;
	for (y = 0; y < rows; y++) {
		for (x = 0; x < cols; x++, p += 4) {
			int i = y * TISP_MAX_NODES + x;

			to->dark[i] = p[0] & 0x3fffff;
			to->medium[i] = (p[1] & 0xfff) << 10 | p[0] >> 22;
			to->bright[i] = (p[2] & 3) << 20 | p[1] >> 12;
			to->dark_cnt[i] = p[2] >> 2 & 0x3fff;
			to->bright_cnt[i] = p[2] >> 16 & 0x3fff;
			to->ir[i] = (p[3] & 0xfffff) << 2 | p[2] >> 30;
		}
	}
}

int tisp_ae_interrupt_static(int dev)
{
	u32 index = system_reg_read(AE_DMA_INDEX) >> 4 & 3;
	void *buf = ae_buf_info[dev]->zones.vaddr + index * AE_STATIC_DMA_SIZE;

	private_dma_cache_sync(NULL, buf, AE_STATIC_DMA_SIZE, DMA_BIDIRECTIONAL);
	tisp_ae_get_statistics(dev, buf);
	return AE_STATIC_DONE;
}

int tisp_ae_ai_interrupt_static(int dev)
{
	struct tisp_ae_state *s = ae_info[dev]->state;
	int i;

	for (i = 0; i < ARRAY_SIZE(s->roi); i++)
		s->roi[i] = system_reg_read(AE_ROI_STATIS + i * 4);
	return AE_STATIC_DONE;
}

/* ---- the sensor ---- */

/* sets the frame rate; the list can have changed it, within the sensor's range */
void tisp_set_ae_sensor_fps(int dev)
{
	struct tisp_ae_param *p = ae_info[dev]->param;
	const struct ae_cache *c = ae_cache[dev];
	struct tisp_sensor_limits limits = { .dev = dev };
	u32 fps;

	if (p->list_mode != 1)
		return;
	if (p->fps > c->max_fps)
		p->fps = c->max_fps;
	else if (p->fps < c->min_fps)
		p->fps = c->min_fps;
	fps = ((p->fps << 1 >> ae_point(dev)) << 16) + 2;	/* in halves */
	if (tisp_par_info.sensor[dev].fps != fps)
		sensor_ctrl_main.set_fps(fps, &limits);
}

/*
 * The limits of one setting: the sensor's, unless the user has set narrower
 * ones; the result is told to the user.
 */
static void ae_update_limit(u32 *min, u32 *max, u32 sensor_min, u32 sensor_max, u8 manual_min,
			    u8 manual_max, u32 *user_min, u32 *user_max, u32 wanted_max)
{
	*min = sensor_min;
	*max = sensor_max;
	if (manual_min == 1)
		*min = max(sensor_min, *user_min);
	if (manual_max == 1) {
		if (wanted_max > sensor_max)
			*max = sensor_max;
		else
			*max = wanted_max >= sensor_min ? wanted_max : *user_min;
	}
	if (*max < *min)
		*min = *max;
	*user_min = *min;
	*user_max = *max;
}

/* the limits of an exposure from the sensor's in "s" */
static void ae_update_limits(int dev, int exposure, struct ae_limits *s, u32 max_again, u32 max_dgain)
{
	struct tisp_ae_param *p = ae_info[dev]->param;
	struct ae_limits *l = &ae_cache[dev]->limits[exposure], *user = &p->limits[exposure];
	const struct ae_flags *mmin = &p->manual_limits[exposure].min;
	const struct ae_flags *mmax = &p->manual_limits[exposure].max;
	bool same_again = exposure == AE_SHORT && p->same_again == 1;
	u32 max_time = user->max.integration_time;

	if (exposure == AE_LONG && p->list_mode == 1)
		max_time = s->max.integration_time;
	s->min.again = GAIN_ONE;
	s->min.dgain = GAIN_ONE;
	s->min.isp_dgain = GAIN_ONE;
	s->max.again = tisp_math_exp2(max_again, 16, 10);
	s->max.dgain = tisp_math_exp2(max_dgain, 16, 10);
	s->max.isp_dgain = 0x7fff;
	l->min.dgain = s->min.dgain;
	l->max.dgain = s->max.dgain;

	ae_update_limit(&l->min.integration_time, &l->max.integration_time,
			s->min.integration_time, s->max.integration_time,
			mmin->integration_time, mmax->integration_time,
			&user->min.integration_time, &user->max.integration_time, max_time);
	if (same_again) {
		const struct ae_limits *first = &ae_cache[dev]->limits[AE_LONG];

		ae_update_limit(&l->min.again, &l->max.again, first->min.again, first->max.again,
				0, 0, &user->min.again, &user->max.again, 0);
	} else {
		ae_update_limit(&l->min.again, &l->max.again, s->min.again, s->max.again,
				mmin->again, mmax->again,
				&user->min.again, &user->max.again, user->max.again);
	}
	ae_update_limit(&l->min.isp_dgain, &l->max.isp_dgain, s->min.isp_dgain, s->max.isp_dgain,
			mmin->isp_dgain, mmax->isp_dgain,
			&user->min.isp_dgain, &user->max.isp_dgain, user->max.isp_dgain);
}

/* the limits and the frame rates of the long exposure */
static void tisp_ae_sensor_par_ctrls_update(int dev)
{
	const struct tisp_sensor_info *info = &tisp_par_info.sensor[dev];
	const struct tisp_sensor_limits *sensor = &sensor_ctrl_main.dev[dev];
	struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *s = ae_info[dev]->state;
	struct ae_limits *l = &s->sensor[AE_LONG];
	struct ae_cache *c = ae_cache[dev];
	int q = ae_point(dev);

	l->min.integration_time = sensor->min_integration_time;
	l->max.integration_time = sensor->max_integration_time;
	ae_update_limits(dev, AE_LONG, l, sensor->max_again, sensor->max_dgain);

	s->total_height = info->total_height;
	s->total_width = info->total_width;
	if (info->max_fps >> 16 == 0)
		ISP_ERROR("max fps error !!! \n");
	if (info->min_fps >> 16 == 0)
		ISP_ERROR("min fps error !!! \n");
	c->fps = ae_fps(q, info->fps);
	c->min_fps = ae_fps(q, info->min_fps);
	c->max_fps = ae_fps(q, info->max_fps);
	/* in halves; sic: the denominator counts as 1, its highest bit comes along */
	p->max_fps = (info->max_fps & 0x7fff8000) * 2 + 2;
	p->min_fps = (info->min_fps & 0x7fff8000) * 2 + 2;
}

static void tisp_ae_short_sensor_par_ctrls_update(int dev)
{
	const struct tisp_sensor_limits *sensor = &sensor_ctrl_main.dev[dev];
	struct ae_limits *l = &ae_info[dev]->state->sensor[AE_SHORT];

	l->min.integration_time = sensor->min_integration_time_short;
	l->max.integration_time = sensor->max_integration_time_short;
	ae_update_limits(dev, AE_SHORT, l, sensor->max_again_short, sensor->max_dgain_short);
}

/* these set a gain and return the one that the sensor really has */
u32 tisp_set_sensor_analog_gain(int dev, u32 gain)
{
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = log2_to_gain(sensor_ctrl_main.alloc_again(gain_to_log2(gain), &regs));

	sensor_ctrl_main.set_again(regs.again, &regs);
	return real;
}

u32 tisp_set_sensor_short_analog_gain(int dev, u32 gain)
{
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = log2_to_gain(sensor_ctrl_main.alloc_again_short(gain_to_log2(gain), &regs));

	sensor_ctrl_main.set_again_short(regs.again_short, &regs);
	return real;
}

static u32 ae_set_sensor_digital_gain(int dev, u32 gain)
{
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = log2_to_gain(sensor_ctrl_main.alloc_dgain(gain_to_log2(gain), &regs));

	sensor_ctrl_main.set_dgain(regs.dgain, &regs);
	return real;
}

static u32 ae_set_sensor_short_digital_gain(int dev, u32 gain)
{
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real = log2_to_gain(sensor_ctrl_main.alloc_dgain_short(gain_to_log2(gain), &regs));

	sensor_ctrl_main.set_dgain_short(regs.dgain_short, &regs);
	return real;
}

int tisp_ae_long_set_sensor_integration_time(int dev)
{
	struct tisp_sensor_limits limits = { .dev = dev };

	sensor_ctrl_main.set_integration_time(ae_cache[dev]->set[AE_LONG].integration_time, &limits);
	return 0;
}

int tisp_ae_short_set_sensor_integration_time(int dev)
{
	struct tisp_sensor_limits limits = { .dev = dev };

	sensor_ctrl_main.set_integration_time_short(ae_cache[dev]->set[AE_SHORT].integration_time, &limits);
	return 0;
}

/* the digital gain makes up for what the sensor doesn't have */
static void ae_set_again(int dev, int exposure)
{
	struct ae_cache *c = ae_cache[dev];
	struct ae_gains *set = &c->set[exposure];
	u32 again = set->again, dgain = set->isp_dgain;
	int q = ae_point(dev);

	if (ae_info[dev]->state->result[exposure].again == again)
		return;
	if (exposure == AE_LONG)
		set->again = tisp_set_sensor_analog_gain(dev, again);
	else
		set->again = tisp_set_sensor_short_analog_gain(dev, again);
	if (c->manual.one[exposure].isp_dgain == 0 && c->manual.all == 0) {
		dgain = fix_point_div_32(q, fix_point_mult2_32(q, again, dgain), set->again);
		set->isp_dgain = min(dgain, c->limits[exposure].max.isp_dgain);
	}
}

void tisp_set_ae_long_ag(int dev)
{
	ae_set_again(dev, AE_LONG);
}

void tisp_set_ae_short_ag(int dev)
{
	ae_set_again(dev, AE_SHORT);
}

/* the gain for the four colours */
static void ae_write_dgain(int dev, u32 gain)
{
	if (ae_info[dev]->wdr_en == 1)
		tisp_blc_ae_write_dgain(dev, AE_LONG, gain, gain, gain);
	else
		tisp_gib_ae_write_dgain(dev, gain, gain, gain, gain);
}

/* the frame rate that a time in lines needs */
u32 tisp_ae_max_exp_calc_fps(int dev, u32 time)
{
	u32 height = ae_info[dev]->state->total_height;
	int q = ae_point(dev);
	u32 rate = fix_point_mult2_32(q, height << q, ae_cache[dev]->fps);

	return fix_point_div_32(q, rate, (height + (time - ae_cache[dev]->limits[AE_LONG].max.integration_time)) << q);
}

/* the longest time, in lines, at a frame rate */
u32 tisp_ae_fps_calc_max_exp(int dev, u32 fps)
{
	u32 height = ae_info[dev]->state->total_height;
	u32 margin = height - sensor_ctrl_main.dev[dev].max_integration_time;
	int q = ae_point(dev);
	u32 lines = fix_point_div_32(q, fix_point_mult2_32(q, height << q, ae_cache[dev]->fps), fps) >> q;

	return lines < margin ? 0 : lines - margin;
}

/* ---- the control loop ---- */

/* means of the luma: of the picture, of the region of interest and of the rest */
struct ae_mean {
	u32 mean;
	u32 ratio[2];		/* the shares of the dark and of the bright pixels */
	u32 roi_mean;
	u32 roui_mean;
};

/*
 * Raises the mean by the bright part of the histogram, the brighter a bin the
 * more (by the square). "weight" is the bright pixels' additional one.
 */
static u32 ae_raise_mean(int dev, u32 mean, u32 weight)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	const struct tisp_ae_state *s = ae_info[dev]->state;
	u32 th = p->zone.high_th < 255 ? p->zone.high_th * 2 / 3 : 255;
	u32 k = fix_point_div_32(16, weight << 16, p->scene_th.divisor << 16);
	u32 pixels = ae_pixels(p, s), more = 0, d, i;

	for (i = th; i < AE_HIST_BINS; i++) {
		d = fix_point_div_32(16, (i - th) << 16, (AE_HIST_BINS - th) << 16);
		d = fix_point_mult2_32(16, k, fix_point_mult2_32(16, d, d));
		more += fix_point_mult2_32(5, s->hist[i] << 5, d >> 11) >> 5;
	}
	return tisp_mean((pixels + more) * mean, pixels);
}

static void tisp_ae_weight_mean(int dev, struct ae_mean *m, u32 dark, u32 bright)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *s = ae_info[dev]->state;
	const struct ae_zone_statis *z = &s->zones;
	const struct ae_cache *c = ae_cache[dev];
	int rows = min_t(u16, p->zone.rows, TISP_MAX_NODES);
	int cols = min_t(u16, p->zone.cols, TISP_MAX_NODES);
	int q = ae_point(dev), x, y;
	u32 divisor = p->scene_th.divisor;
	u32 sum = 0, cnt = 0, dark_cnt = 0, bright_cnt = 0;
	u32 roi_sum = 0, roi_cnt = 0, roui_sum = 0, roui_cnt = 0;

	for (y = 0; y < rows; y++) {
		for (x = 0; x < cols; x++) {
			int i = y * TISP_MAX_NODES + x;
			u32 pixels = s->h_size[y] * s->v_size[x];	/* sic; the zones are equal */
			u32 luma = z->dark[i] + z->medium[i] + z->bright[i];
			u32 w = p->zone_weight[i], roi = p->roi_weight[i];
			u32 nd = z->dark_cnt[i], nb = z->bright_cnt[i], d, b;

			s->zone_luma[i] = tisp_mean(luma, pixels);
			roi_sum += luma * roi;
			roi_cnt += pixels * roi;
			roui_sum += luma * (8 - roi);
			roui_cnt += pixels * (8 - roi);

			d = tisp_mean((dark - 1) * nd, divisor) + w * nd;
			b = w * nb;
			sum += tisp_mean((dark - 1) * z->dark[i], divisor) + luma * w;
			cnt += (pixels - nd - nb) * w + d + b;
			dark_cnt += d;
			bright_cnt += b;
		}
	}

	m->mean = max_t(u32, tisp_mean(sum, cnt), 1);
	m->roi_mean = tisp_mean(roi_sum, roi_cnt);
	m->roui_mean = tisp_mean(roui_sum, roui_cnt);
	if (c->face_on)
		m->mean = tisp_mean(s->roi[0] + s->roi[1] + s->roi[2], c->roi_pixels);
	m->ratio[0] = fix_point_div_32(q, bright_cnt << q, cnt << q);
	m->ratio[1] = fix_point_div_32(q, dark_cnt << q, cnt << q);
	if (p->scene_mode == 1)
		m->mean = ae_raise_mean(dev, m->mean, bright - 1);
	m->mean = min_t(u32, m->mean, 255);
}

/* the target luma for an exposure value */
u32 tisp_ae_long_target(u64 ev, const u64 *evs, const u16 *lumas, u16 q)
{
	int i = ae_find_segment(ev, evs, q);

	if (i < 0)
		return lumas[0];
	if (i == AE_NODES - 1)
		return lumas[i];
	return tisp_ae_lib_bilinear_intp(ev >> q, evs[i], evs[i + 1], lumas[i], lumas[i + 1]);
}

/* the more dark or bright pixels, the larger the steps */
static u16 ae_faster_step(int q, u16 step, u32 ratio, u32 k, u32 one)
{
	if (ratio + step > one)
		ratio = one - step;
	return step + fix_point_div_32(q, fix_point_mult3_32(q, k << q, ratio, ratio), 128 << q);
}

void tisp_ae_calc_convergence_speed(const u32 *ratio, u16 *up, u16 *down, u32 k, u16 q, u32 one)
{
	*up = ae_faster_step(q, *up, ratio[0], k, one);
	*down = ae_faster_step(q, *down, ratio[1], k, one);
}

/* the curve of the target luma, with the user's correction */
static void ae_apply_comp(struct tisp_ae_param *p, u64 *evs, u16 *lumas)
{
	const struct ae_comp *comp = &p->comp;
	int i;

	memcpy(evs, p->ev_list, sizeof(p->ev_list));
	memcpy(lumas, p->at_list, sizeof(p->at_list));
	for (i = 0; i < AE_NODES; i++) {
		if (comp->enable == 1) {
			u32 luma = ((u32)lumas[i] * comp->ev >> 7) * p->extra_at_list[i] * comp->luma;

			evs[i] = evs[i] * comp->ev >> 7;
			if (evs[i] == 0)
				evs[i] = 1;
			lumas[i] = (int)luma / 0x4000;
			if (lumas[i] == 0)
				lumas[i] = 1;
		}
		p->comp_ev_list[i] = evs[i];
		p->comp_at_list[i] = lumas[i];
	}
}

/*
 * One step from ev towards the target: ev times a factor, which depends on
 * how far the luma is off. The factors have 2 q fraction bits.
 */
static u64 ae_step_ev(int q, u64 ev, u32 mean, u32 target, const struct ae_step *step)
{
	int qq = q * 2;
	u64 one = 1ULL << qq, unit = (u64)GAIN_ONE << q, most = 1ULL << (q + 8);
	u64 least = (u64)step->min << q, f, err64;
	u32 err;

	if (mean < target) {
		err = fix_point_div_32(q, (target - mean) << q, mean << q);
		err64 = (u64)err << q;
		if (err > step->up_th)
			f = fix_point_mult2_64(qq, (u64)step->down << q, err64);
		else
			f = fix_point_mult3_64(qq, (u64)step->down << q, err64, err64);
		f = min(one + f, unit + most);
		if (f < unit + least && f > one)
			f = unit + least;
	} else {
		err = fix_point_div_32(q, (mean - target) << q, mean << q);
		err64 = (u64)err << q;
		if (-(u32)step->down_th < -err)
			f = fix_point_div_64(qq, fix_point_mult3_64(qq, (u64)step->up << q, err64, err64),
					     (u64)(GAIN_ONE - err) << q);
		else
			f = fix_point_mult2_64(qq, (u64)step->up << q, err64);
		f = f > one ? unit - most : max(one - f, unit - most);
		if (f > unit - least && f < one)
			f = unit - least;
	}
	return fix_point_mult2_64(qq, f, ev << q) >> q;
}

/*
 * What the exposure value is to be: the new one, or while the rectangle is
 * measured (in more than half of the last frames) the mean of the last ones.
 */
static u64 ae_smooth_ev(struct ae_cache *c, u64 ev)
{
	u32 frames = 0, mean = 0;
	int i;

	/* sic: the newest place is that of the rectangle's left border */
	for (i = 0; i < AE_FACE_HISTORY - 1; i++)
		c->face_hist[i] = c->face_hist[i + 1];
	c->face_hist[AE_FACE_HISTORY - 1] = c->face.left;
	c->face.left = c->face_on;
	for (i = 0; i < AE_FACE_HISTORY; i++)
		frames += c->face_hist[i];

	for (i = 0; i < AE_NODES - 1; i++)
		c->ev_hist[i] = c->ev_hist[i + 1];
	c->ev_hist[AE_NODES - 1] = ev;
	for (i = 0; i < AE_NODES; i++)
		mean += c->ev_hist[i] / AE_NODES;

	return frames > AE_FACE_HISTORY / 2 ? mean : ev;
}

/*
 * Is it a dark or a bright scene: tells it by the pixels beyond the histogram's
 * limits, and by the difference of the region of interest and the rest.
 */
static u32 ae_judge_scene(int dev, const struct ae_mean *m, u32 target, u32 scene)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	const u32 *hist = ae_info[dev]->state->hist;
	const u16 *th = p->scene_th.ratio;
	int q = ae_point(dev);
	u32 roi = m->roi_mean << q, roui = m->roui_mean << q, cnt = 0, i;

	if (m->mean < target) {
		for (i = 0; i < min_t(u32, p->low_bin, AE_HIST_BINS); i++)
			cnt += hist[i];
		if (cnt <= p->low_cnt)
			return scene;
		if (roi > fix_point_mult2_32(q, roui, th[2]) && m->roi_mean >= 41)
			return 2;
		return fix_point_mult2_32(q, roi, th[0]) < roui && m->roui_mean >= 41;
	}
	for (i = p->high_bin + 1; i < AE_HIST_BINS; i++)
		cnt += hist[i];
	if (cnt <= p->high_cnt)
		return scene;
	if (roi > fix_point_mult2_32(q, roui, th[3]))
		return 2;
	return fix_point_mult2_32(q, roi, th[1]) < roui;
}

/* ---- the split of an exposure value into time and gains ---- */

/* limits of an exposure: times with fraction bits, and the gains relative to the least ones */
struct ae_range {
	int q;
	u32 one;
	u32 min_time, max_time;
	const struct ae_limits *l;
	u32 base;		/* both least gains */
	u32 again, dgain;	/* the largest ones */
};

static void ae_get_range(struct ae_range *r, int q, const struct ae_limits *l)
{
	r->q = q;
	r->one = 1 << q;
	r->min_time = l->min.integration_time << q;
	r->max_time = l->max.integration_time << q;
	r->l = l;
	r->base = fix_point_mult2_32(q, l->min.again, l->min.isp_dgain);
	r->again = fix_point_div_32(q, l->max.again, l->min.again);
	r->dgain = fix_point_div_32(q, l->max.isp_dgain, l->min.isp_dgain);
}

/* which settings are the user's */
enum {
	AE_MANUAL_TIME	= 1 << 0,
	AE_MANUAL_AGAIN	= 1 << 1,
	AE_MANUAL_DGAIN	= 1 << 2,
	AE_MANUAL_ALL	= 7,
};

static u32 ae_manual_mode(const struct ae_manual *manual, int exposure)
{
	const struct ae_flags *f = &manual->one[exposure];

	if (manual->all == 1)
		return AE_MANUAL_ALL;
	return f->again << 1 | f->isp_dgain << 2 | f->integration_time;
}

/* brings the user's value into the limits; "seen" is the one that is judged */
static u32 ae_limit_manual(u32 *set, u32 seen, u32 min, u32 max)
{
	if (seen > max)
		*set = max;
	else if (seen < min)
		*set = min;
	return *set;
}

/* takes the user's values that "mode" tells; "used" are the ones of the last refresh */
static void ae_get_manual(u32 mode, struct ae_gains *set, const struct ae_gains *used,
			  const struct ae_limits *l, u32 max_time, struct ae_gains *to)
{
	if (mode == AE_MANUAL_ALL)
		used = set;
	if (mode & AE_MANUAL_TIME)
		to->integration_time = ae_limit_manual(&set->integration_time, used->integration_time,
						       l->min.integration_time, max_time);
	if (mode & AE_MANUAL_AGAIN)
		to->again = ae_limit_manual(&set->again, set->again, l->min.again, l->max.again);
	if (mode & AE_MANUAL_DGAIN)
		to->isp_dgain = ae_limit_manual(&set->isp_dgain, used->isp_dgain,
						l->min.isp_dgain, l->max.isp_dgain);
}

enum ae_time_place { AE_TIME_LEAST, AE_TIME_WITHIN, AE_TIME_MOST };

/* the time, in whole lines, for "want", what the exposure value is without the manual gains */
static u32 ae_split_time(const struct ae_range *r, u64 want, enum ae_time_place *place)
{
	if (want <= fix_point_mult2_32(r->q, r->base, r->min_time)) {
		*place = AE_TIME_LEAST;
		return r->min_time;
	}
	if (want > r->max_time) {
		*place = AE_TIME_MOST;
		return r->max_time;
	}
	*place = AE_TIME_WITHIN;
	return (u32)want >> r->q << r->q;
}

/* the gain that "want" needs in addition to "have" */
static u32 ae_rest_gain(int q, u64 want, u32 have, u32 most)
{
	if (want > fix_point_mult2_32(q, have, most))
		return most;
	return fix_point_div_64(q, want, have);
}

static u32 ae_clamp_gain(u64 want, u32 least, u32 most)
{
	if (want < least)
		return least;
	return want < most ? want : most;
}

/*
 * The split if at least one setting is the user's. The automatic gains are
 * relative to the least ones in some cases, but they are always multiplied by
 * them; as these are 1.0 but for limits of the user's it doesn't matter much.
 */
static void ae_split_manual(const struct ae_range *r, u32 mode, u64 ev, const struct ae_gains *man,
			    struct ae_gains *out)
{
	const struct ae_limits *l = r->l;
	u32 time = man->integration_time << r->q, again = r->one, dgain = r->one;
	enum ae_time_place place;
	int q = r->q;
	u64 want;

	*out = *man;
	switch (mode) {
	case AE_MANUAL_TIME:
		want = fix_point_div_64(q, ev, time);
		if (want <= r->one)
			break;
		again = want;
		if (want > l->max.again) {
			again = l->max.again;
			dgain = ae_rest_gain(q, want, again, l->max.isp_dgain);
		}
		break;
	case AE_MANUAL_AGAIN:
		want = fix_point_div_64(q, ev, man->again);
		time = ae_split_time(r, want, &place);
		if (place == AE_TIME_MOST)
			dgain = ae_rest_gain(q, want, r->max_time, r->dgain);
		break;
	case AE_MANUAL_TIME | AE_MANUAL_AGAIN:
		want = fix_point_div_64(q, ev, fix_point_mult2_32(q, time, man->again));
		dgain = ae_clamp_gain(want, l->min.isp_dgain, l->max.isp_dgain);
		break;
	case AE_MANUAL_DGAIN:
		want = fix_point_div_64(q, ev, man->isp_dgain);
		time = ae_split_time(r, want, &place);
		again = l->min.again;
		if (place == AE_TIME_MOST)
			again = ae_rest_gain(q, want, r->max_time, r->again);
		break;
	case AE_MANUAL_TIME | AE_MANUAL_DGAIN:
		want = fix_point_div_64(q, ev, fix_point_mult2_32(q, time, man->isp_dgain));
		again = ae_clamp_gain(want, l->min.again, l->max.again);
		break;
	case AE_MANUAL_AGAIN | AE_MANUAL_DGAIN:
		want = fix_point_div_64(q, ev, fix_point_mult2_32(q, man->again, man->isp_dgain));
		time = ae_split_time(r, want, &place);
		break;
	}
	out->integration_time = time >> q;
	if (!(mode & AE_MANUAL_AGAIN))
		out->again = fix_point_mult2_32(q, again, l->min.again);
	if (!(mode & AE_MANUAL_DGAIN))
		out->isp_dgain = fix_point_mult2_32(q, dgain, l->min.isp_dgain);
}

/* the time, and the gains relative to the least ones */
struct ae_split {
	u32 time;
	u32 again;
	u32 dgain;
	bool limited;		/* the exposure value is out of reach */
};

/* what the analog gain cannot give comes from the ISP's */
static void ae_split_gain(const struct ae_range *r, u32 gain, struct ae_split *s)
{
	s->again = gain;
	s->dgain = r->one;
	if (gain > r->again) {
		s->again = r->again;
		s->dgain = r->dgain;
		if (gain <= fix_point_mult2_32(r->q, r->again, r->dgain))
			s->dgain = fix_point_div_32(r->q, gain, r->again);
	}
}

/*
 * First comes the time, then the analog, then the digital gain. "want" is ev
 * without the least gains. The short exposure's products have 32 bits only.
 */
static void ae_split_plain(const struct ae_range *r, u64 ev, u64 want, bool is_short, struct ae_split *s)
{
	int q = r->q;
	u64 most;

	s->limited = false;
	if (ev <= fix_point_mult2_32(q, r->base, r->min_time)) {
		s->time = r->min_time;
		s->again = r->l->min.again;
		s->dgain = r->l->min.isp_dgain;
		return;
	}
	if (want <= r->max_time) {
		s->time = (u32)want >> q << q;
		ae_split_gain(r, fix_point_div_64(q, want, s->time), s);
		return;
	}
	s->time = r->max_time;
	if (want <= fix_point_mult2_32(q, r->max_time, r->again)) {
		s->again = fix_point_div_64(q, want, r->max_time);
		s->dgain = r->one;
		return;
	}
	s->again = r->again;
	s->dgain = r->dgain;
	if (is_short)
		most = fix_point_mult3_32(q, r->max_time, r->again, r->dgain);
	else
		most = fix_point_mult3_64(q, r->max_time, r->again, r->dgain);
	if (want > most) {
		s->limited = true;
		return;
	}
	if (is_short)
		most = fix_point_mult2_32(q, r->max_time, r->again);
	else
		most = fix_point_mult2_64(q, r->max_time, r->again);
	s->dgain = fix_point_div_64(q, want, most);
}

/* as ae_split_plain(), but the time is a multiple of the light's period, if it can be */
static void ae_split_deflicker(const struct ae_range *r, const struct ae_deflicker *flicker,
			       const struct tisp_ae_state *st, u64 want, u32 target, struct ae_split *s)
{
	const u16 *lut = st->deflick_lut;
	u32 first = lut[0] << r->q, max_time = r->max_time, gain, lines, n;
	u32 nodes = min_t(u32, st->nodes_num, AE_FLICKER_NODES - 1);
	int q = r->q;

	s->limited = false;
	if (want >= first) {
		/* sic: divided by the least time */
		lines = fix_point_div_32(q, lut[nodes] << q, r->min_time);
		while (lines > (20 << q) + max_time) {
			if (nodes <= 1) {
				nodes = 1;
				break;
			}
			lines = lut[--nodes] << q;
		}
		for (n = 1; n <= nodes && lut[n] << q <= want; n++)
			;
		s->time = min_t(u32, lut[n - 1] << q, max_time);
		gain = fix_point_div_64(q, want, s->time);
		s->again = gain;
		s->dgain = r->one;
		if (gain > r->again) {
			s->again = r->again;
			s->dgain = min(fix_point_div_32(q, gain, r->again), r->dgain);
			s->limited = true;
		}
		return;
	}

	/* less than a period */
	if (flicker->below == 0) {
		s->time = min((u32)want >> q << q, max_time);
		ae_split_gain(r, fix_point_div_32(q, want, s->time), s);
		return;
	}
	s->time = min(first, max_time);
	s->again = r->one;
	s->dgain = r->one;
	if (flicker->below != 1) {
		/* rather brighter than wanted, up to below_luma */
		lines = fix_point_div_32(q, flicker->below_luma << q, target << q);
		lines = fix_point_mult2_32(q, first, lines) >> q << q;
		s->time = min(lines, s->time);
		if (s->time <= want) {
			s->time = (u32)want >> q << q;
			s->again = fix_point_div_32(q, want, s->time);
		}
	}
}

/* splits ev by the fixed order */
void tisp_ae_ev_alloc_calc(int dev, u64 ev, struct ae_gains *out, u32 target)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *st = ae_info[dev]->state;
	struct ae_cache *c = ae_cache[dev];
	const struct ae_limits *l = &c->limits[AE_LONG];
	u32 mode = ae_manual_mode(&c->manual, AE_LONG);
	int q = ae_point(dev);
	struct ae_gains man = { 0 };
	struct ae_range r;
	struct ae_split s;
	u64 want;

	ae_get_range(&r, q, l);
	if (mode >= 1 && mode <= AE_MANUAL_ALL) {
		ae_get_manual(mode, &st->set[AE_LONG], &c->set[AE_LONG], l, l->max.integration_time, &man);
		ae_split_manual(&r, mode, ev, &man, out);
		c->limit_cnt = 0;
		return;
	}

	want = max_t(u64, fix_point_div_64(q, ev, r.base), r.min_time);
	if (p->deflicker.enable == 1)
		ae_split_deflicker(&r, &p->deflicker, st, want, target, &s);
	else
		ae_split_plain(&r, ev, want, false, &s);
	out->integration_time = s.time >> q;
	out->again = fix_point_mult2_32(q, s.again, l->min.again);
	out->isp_dgain = fix_point_mult2_32(q, s.dgain, l->min.isp_dgain);
	if (!s.limited)
		c->limit_cnt = 0;
	else if (++c->limit_cnt > p->limit_frames)
		st->stable = 1;
}

/* splits the short exposure's ev */
void tisp_ae_short_ev_alloc_calc(int dev, u64 ev, struct ae_gains *out)
{
	struct tisp_ae_state *st = ae_info[dev]->state;
	struct ae_cache *c = ae_cache[dev];
	const struct ae_limits *l = &c->limits[AE_SHORT];
	int q = ae_point(dev);
	struct ae_gains man = { 0 };
	struct ae_range r;
	struct ae_split s;
	u64 want;
	u32 mode;

	ae_get_range(&r, q, l);
	if (ae_info[dev]->param->same_again == 1) {
		c->manual.one[AE_SHORT].again = 1;
		st->set[AE_SHORT].again = c->set[AE_LONG].again;
	}
	mode = ae_manual_mode(&c->manual, AE_SHORT);
	if (mode >= 1 && mode <= AE_MANUAL_ALL) {
		ae_get_manual(mode, &st->set[AE_SHORT], &c->set[AE_SHORT], l, l->max.integration_time, &man);
		ae_split_manual(&r, mode, ev, &man, out);
		return;
	}

	want = max_t(u64, fix_point_div_64(q, ev, r.base), r.min_time);
	ae_split_plain(&r, ev, want, true, &s);
	out->integration_time = s.time >> q;
	out->again = fix_point_mult2_32(q, s.again, l->min.again);
	out->isp_dgain = fix_point_mult2_32(q, s.dgain, l->min.isp_dgain);
}

/* ---- the split by the list ---- */

/* a time that is longer than the frame lowers the frame rate, a short one raises it again */
static void ae_list_set_fps(int dev, u32 time)
{
	struct tisp_ae_param *p = ae_info[dev]->param;
	const struct tisp_ae_state *st = ae_info[dev]->state;
	const struct ae_cache *c = ae_cache[dev];
	u32 fps;

	if (time > st->max_time) {
		fps = c->min_fps;
		if (fps == c->fps)
			return;
	} else if (time > st->normal_max_time) {
		fps = tisp_ae_max_exp_calc_fps(dev, time);
		if (fps <= c->min_fps || fps == c->fps)
			return;
	} else {
		fps = st->normal_fps;
		if (time == st->normal_max_time || fps == c->fps || c->fps == 0)
			return;
	}
	p->fps = fps;
	tisp_set_ae_sensor_fps(dev);
}

/* sic: the time that decides about the frame rate has fraction bits here */
static u32 ae_list_split_time(int dev, const struct ae_range *r, u64 want, enum ae_time_place *place)
{
	u32 time = ae_split_time(r, want, place);

	if (*place == AE_TIME_WITHIN)
		ae_list_set_fps(dev, want);
	return time;
}

static void ae_list_split_manual(int dev, const struct ae_range *r, u32 mode, u64 ev,
				 const struct ae_gains *man, struct ae_gains *out)
{
	const struct ae_limits *l = r->l;
	u32 time = man->integration_time << r->q;
	enum ae_time_place place;
	int q = r->q;
	u64 want;

	*out = *man;
	switch (mode) {
	case AE_MANUAL_TIME:
		want = fix_point_div_64(q, ev, time);
		out->again = l->min.again;
		out->isp_dgain = l->min.isp_dgain;
		if (want <= r->base)
			break;
		out->again = want;
		if (want > l->max.again) {
			out->again = l->max.again;
			out->isp_dgain = ae_rest_gain(q, want, out->again, l->max.isp_dgain);
		}
		break;
	case AE_MANUAL_AGAIN:
		want = fix_point_div_64(q, ev, man->again);
		time = ae_list_split_time(dev, r, want, &place);
		if (place == AE_TIME_LEAST)
			out->isp_dgain = r->one;
		else if (place == AE_TIME_WITHIN)
			out->isp_dgain = fix_point_div_64(q, want, time);
		else
			out->isp_dgain = ae_rest_gain(q, want, time, r->dgain);
		break;
	case AE_MANUAL_TIME | AE_MANUAL_AGAIN:
		want = fix_point_div_64(q, ev, fix_point_mult2_32(q, time, man->again));
		out->isp_dgain = ae_clamp_gain(want, l->min.isp_dgain, l->max.isp_dgain);
		break;
	case AE_MANUAL_DGAIN:
		want = fix_point_div_64(q, ev, man->isp_dgain);
		time = ae_list_split_time(dev, r, want, &place);
		out->again = man->isp_dgain;		/* sic */
		break;
	case AE_MANUAL_TIME | AE_MANUAL_DGAIN:
		want = fix_point_div_64(q, ev, fix_point_mult2_32(q, time, man->isp_dgain));
		out->again = ae_clamp_gain(want, l->min.again, l->max.again);
		break;
	case AE_MANUAL_AGAIN | AE_MANUAL_DGAIN:
		want = fix_point_div_64(q, ev, fix_point_mult2_32(q, man->again, man->isp_dgain));
		time = ae_list_split_time(dev, r, want, &place);
		break;
	}
	out->integration_time = time >> q;
}

/* the last entry whose exposure value is below ev */
static int ae_list_find(const u64 *list_ev, u64 ev)
{
	int i;

	if (ev <= list_ev[0])
		return 0;
	for (i = 0; i < AE_LIST_NUM - 1; i++)
		if (ev <= list_ev[i + 1] || list_ev[i + 1] == list_ev[i])
			break;
	return i;
}

/* between two entries first the time changes, then the analog, then the digital gain */
static void ae_list_split_auto(int dev, int q, u64 ev, int i, struct ae_split *s)
{
	struct tisp_ae_param *p = ae_info[dev]->param;
	const struct tisp_ae_state *st = ae_info[dev]->state;
	const struct ae_cache *c = ae_cache[dev];
	u32 frame = sensor_ctrl_main.dev[dev].max_integration_time;
	const struct ae_list_entry *from = &c->list[i], *to = from + 1;
	u32 want, fps;
	bool within;

	if (from->time > frame || to->time > frame) {
		p->fps = tisp_ae_max_exp_calc_fps(dev, to->time);
		tisp_set_ae_sensor_fps(dev);
	} else if (from->time < frame && to->time < frame && st->normal_max_time < frame) {
		fps = tisp_ae_max_exp_calc_fps(dev, to->time);
		p->fps = min(fps, st->normal_fps);
		tisp_set_ae_sensor_fps(dev);
	}

	want = fix_point_div_64(q, ev, fix_point_mult2_32(q, from->again, from->isp_dgain));
	within = want >= from->time << q && want <= to->time << q;
	if (within)
		s->time = want >> q << q;
	else
		s->time = (want < from->time << q ? from->time : to->time) << q;

	want = fix_point_div_64(q, ev, fix_point_mult2_32(q, s->time, from->isp_dgain));
	s->again = from->again;
	if (within ? s->again == 0 : want >= s->again) {
		s->again = to->again;
		if (want <= s->again) {
			s->again = want;
			s->dgain = from->isp_dgain;
			return;
		}
	}
	s->dgain = fix_point_div_64(q, ev, fix_point_mult2_32(q, s->time, s->again));
}

/* the gains by "ratio", because the time is a multiple of the light's period now */
static void ae_list_adjust_gains(int q, const struct ae_limits *l, u32 ratio, struct ae_split *s)
{
	s->again = fix_point_mult2_32(q, s->again, ratio);
	if (s->again < l->min.again) {
		s->again = l->min.again;
		s->dgain = fix_point_mult2_32(q, s->dgain, fix_point_div_32(q, ratio, l->min.isp_dgain));
		s->dgain = max(s->dgain, l->min.isp_dgain);
	}
}

static void ae_list_deflicker(int dev, int q, int i, u32 target, struct ae_split *s)
{
	const struct ae_deflicker *flicker = &ae_info[dev]->param->deflicker;
	const u16 *lut = ae_info[dev]->state->deflick_lut;
	const struct ae_cache *c = ae_cache[dev];
	u32 first = lut[0] << q, time, n;

	if (s->time >= first) {
		/* behind the list's end comes, sic, the other list */
		u32 end = (i < AE_LIST_NUM - 1 ? c->list[i + 1].time : c->list_short[0].time) << q;

		n = fix_point_div_32(q, (20 << q) + s->time, first) >> q & 0xff;
		n = clamp_t(u32, n, 1, AE_FLICKER_NODES);	/* the table has no more */
		time = min_t(u32, lut[n - 1] << q, end);
	} else if (flicker->below == 1) {
		time = first;
	} else if (flicker->below == 2) {
		/* rather brighter than wanted, up to below_luma */
		time = fix_point_mult2_32(q, first, fix_point_div_32(q, flicker->below_luma << q, target << q));
		if (time >= first) {
			s->time = first;
			return;
		}
		if (s->time >= time)
			return;
	} else {
		return;
	}
	ae_list_adjust_gains(q, &c->limits[AE_LONG], fix_point_div_32(q, s->time, time), s);
	s->time = time;
}

/* splits ev by the list; the frame rate follows the time */
void tisp_ae_ev_list_alloc_calc(int dev, u64 ev, struct ae_gains *out, u32 target)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *st = ae_info[dev]->state;
	const struct ae_cache *c = ae_cache[dev];
	const struct ae_limits *l = &c->limits[AE_LONG];
	u32 mode = ae_manual_mode(&c->manual, AE_LONG);
	struct ae_gains man = { 0 };
	int q = ae_point(dev), i, last;
	const struct ae_list_entry *e;
	struct ae_split s;

	if (mode >= 1 && mode <= AE_MANUAL_ALL) {
		struct ae_gains *set = &st->set[AE_LONG];
		struct ae_range r;

		ae_get_range(&r, q, l);
		r.max_time = st->max_time << q;
		if (mode & AE_MANUAL_TIME) {
			ae_list_set_fps(dev, set->integration_time);
			set->integration_time = min(set->integration_time, st->max_time);
		}
		ae_get_manual(mode, set, &c->set[AE_LONG], l, st->max_time, &man);
		ae_list_split_manual(dev, &r, mode, ev, &man, out);
		return;
	}

	last = min_t(u32, st->list_last, AE_LIST_NUM - 1);
	i = ae_list_find(c->list_ev, ev);
	if (ev >= c->list_ev[0] && ev <= c->list_ev[last]) {
		ae_list_split_auto(dev, q, ev, i, &s);
	} else {
		e = &c->list[ev < c->list_ev[0] ? 0 : last];
		s.time = e->time << q;
		s.again = e->again;
		s.dgain = e->isp_dgain;
	}
	if (p->deflicker.enable == 1)
		ae_list_deflicker(dev, q, i, target, &s);
	out->integration_time = s.time >> q;
	out->again = s.again;
	out->isp_dgain = s.dgain;
}

/* ---- each frame ---- */

/* takes the mean luma, and makes the long exposure's new settings from it if the luma is off */
static void tisp_ae_tune(int dev, const struct ae_mean *m)
{
	struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *st = ae_info[dev]->state;
	const struct ae_gains *last = &st->result[AE_LONG];
	struct ae_cache *c = ae_cache[dev];
	struct ae_step step = p->step;
	struct ae_gains set = { 0 };
	bool was_stable = st->stable == 1;
	u32 mean = m->mean, target = 0, ratio;
	int q = ae_point(dev), i;
	u16 lumas[AE_NODES];
	u64 evs[AE_NODES], ev;

	ev = fix_point_mult3_64(q, last->again, last->isp_dgain, (u64)last->integration_time << q);
	ae_apply_comp(p, evs, lumas);
	for (i = 0; i < AE_HISTORY - 1; i++)
		st->mean_history[i] = st->mean_history[i + 1];
	st->mean_history[AE_HISTORY - 1] = mean;

	if (st->started == 0) {
		ev = max(p->ev_start << 10, 1ULL << q);
		st->started = 1;
		st->stable = 0;
		st->target = tisp_ae_long_target(ev, evs, lumas, q);
	}

	ratio = fix_point_div_32(q, st->target << q, mean << q);
	if (st->stable == 1) {
		if (ratio < p->tol.ratio_high && ratio > p->tol.ratio_low)
			target = st->target;
		else
			st->stable = 0;
	}
	st->mean = mean;

	if (st->stable != 0 && !c->refresh)
		goto scene;
	if (mean >= (u32)st->target - p->tol.below && mean <= (u32)st->target + p->tol.above && !c->refresh) {
		st->stable = 1;
		goto scene;
	}

	if (c->face_on) {
		c->face_target = clamp_t(u8, c->face_target, AE_FACE_TARGET_MIN, AE_FACE_TARGET_MAX);
		target = c->face_target;
	} else {
		target = tisp_ae_long_target(fix_point_mult2_64(q, ev, ratio), evs, lumas, q);
	}
	st->target = target;
	tisp_ae_calc_convergence_speed(m->ratio, &step.up, &step.down,
				       (u16)(p->deflicker.enable == 1 ? p->tune : p->tune_normal),
				       q, q << 10);	/* sic, not 1.0 */
	ev = max(ae_smooth_ev(c, ae_step_ev(q, ev, mean, target, &step)), 1ULL << q);
	if (p->list_mode == 1)
		tisp_ae_ev_list_alloc_calc(dev, ev, &set, target);
	else
		tisp_ae_ev_alloc_calc(dev, ev, &set, target);
	c->set[AE_LONG].integration_time = set.integration_time;
	c->set[AE_LONG].again = set.again;
	c->set[AE_LONG].isp_dgain = set.isp_dgain;

scene:
	if (st->stable == 0 && !was_stable)
		st->scene = ae_judge_scene(dev, m, target, st->scene);
}

void tisp_ae_algorithm(int dev)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	struct ae_mean m;

	if (p->scene_mode == 1)
		tisp_ae_weight_mean(dev, &m, p->scene_th.dark, p->scene_th.bright);
	else
		tisp_ae_weight_mean(dev, &m, 1, 1);
	tisp_ae_tune(dev, &m);
}

static void ae_shift_u32(u32 *v, u32 delay)
{
	memmove(v + 1, v, (delay + 1) * sizeof(*v));
}

/* the new settings go to the sensor, and to the other modules when they take effect */
void tisp_ae_long_ev_alloc(int dev)
{
	struct tisp_ae_state *st = ae_info[dev]->state;
	struct ae_gains *result = &st->result[AE_LONG];
	struct ae_cache *c = ae_cache[dev];
	const struct ae_gains *set = &c->set[AE_LONG];
	u32 delay = ae_delay(ae_info[dev]->param);
	int q = ae_point(dev);

	tisp_ae_long_set_sensor_integration_time(dev);
	tisp_set_ae_long_ag(dev);
	result->integration_time = set->integration_time;
	result->again = set->again;
	result->isp_dgain = set->isp_dgain;

	memmove(c->ev + 1, c->ev, (delay + 1) * sizeof(c->ev[0]));
	ae_shift_u32(c->tgain, delay);
	ae_shift_u32(c->again, delay);
	ae_shift_u32(c->dgain, delay);
	c->ev[0] = fix_point_mult3_64(q, (u64)set->integration_time << q, set->again, set->isp_dgain);
	c->tgain[0] = fix_point_mult2_32(q, set->again, set->isp_dgain);
	c->again[0] = set->again;
	c->dgain[0] = set->isp_dgain;
	ae_write_dgain(dev, c->dgain[delay]);

	/* sic: the gains go to the first device's queue */
	st->ev = c->ev[delay + 1];
	tisp_push_event1(dev, TISP_EVENT_EV, st->ev);
	st->tgain = gain_to_log2(c->tgain[delay + 1]);
	tisp_push_event1(TISP_MAIN, TISP_EVENT_TGAIN, st->tgain);
	st->again = gain_to_log2(c->again[delay + 1]);
	tisp_push_event1(TISP_MAIN, TISP_EVENT_AGAIN, st->again);
}

/* the short exposure's settings, from the long one's */
void tisp_ae_short_expt(int dev)
{
	struct tisp_ae_param *p = ae_info[dev]->param;
	struct ae_cache *c = ae_cache[dev];
	const struct ae_gains *l = &c->set[AE_LONG];
	const u64 *xs = p->comp_ev_list, *ys = p->short_comp_ev_list;
	struct ae_gains set = { 0 };
	int q = ae_point(dev), i;
	u64 ev;

	ev = fix_point_mult3_64(q, (u64)l->integration_time << q, l->again, l->isp_dgain);
	if (p->wdr_ratio_en) {
		ev = fix_point_div_64(q, ev, (u64)p->wdr_ratio << q);
	} else {
		for (i = 0; i < AE_NODES; i++) {
			u64 v = p->short_ev_list[i];

			if (p->comp.enable == 1)
				v = v * p->comp.ev_short >> 7;
			p->short_comp_ev_list[i] = v ? v : 1;
		}
		i = ae_find_segment(ev, xs, q);
		if (i < 0)
			ev = ys[0];
		else if (i == AE_NODES - 1)
			ev = ys[i];
		else
			ev = tisp_ae_lib_bilinear_intp(ev >> q, xs[i], xs[i + 1], ys[i], ys[i + 1]);
		ev <<= q;
	}
	tisp_ae_short_ev_alloc_calc(dev, max(ev, 1ULL << q), &set);
	c->set[AE_SHORT].integration_time = set.integration_time;
	c->set[AE_SHORT].again = set.again;
	c->set[AE_SHORT].isp_dgain = set.isp_dgain;
}

void tisp_ae_short_ev_alloc(int dev)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *st = ae_info[dev]->state;
	struct ae_gains *result = &st->result[AE_SHORT];
	struct ae_cache *c = ae_cache[dev];
	const struct ae_gains *set = &c->set[AE_SHORT];
	u32 delay = ae_delay(p), gain;
	int q = ae_point(dev);

	if (st->stable != 0 && !c->refresh)
		return;
	tisp_ae_short_expt(dev);
	tisp_ae_short_set_sensor_integration_time(dev);
	if (p->same_again != 1)
		tisp_set_ae_short_ag(dev);
	result->integration_time = set->integration_time;
	result->again = set->again;
	result->isp_dgain = set->isp_dgain;

	ae_shift_u32(c->ev_short, delay);
	ae_shift_u32(c->tgain_short, delay);
	ae_shift_u32(c->dgain_short, delay);
	c->ev_short[0] = fix_point_mult3_32(q, set->integration_time << q, set->again, set->isp_dgain);
	c->tgain_short[0] = fix_point_mult2_32(q, set->again, set->isp_dgain);
	c->dgain_short[0] = set->isp_dgain;
	gain = c->dgain_short[delay];
	tisp_blc_ae_write_dgain(dev, AE_SHORT, gain, gain, gain);

	st->ev_short = c->ev_short[delay + 1];
	tisp_push_event1(dev, TISP_EVENT_EV_SHORT, st->ev_short);
	st->tgain_short = gain_to_log2(c->tgain_short[delay + 1]);
	tisp_push_event1(TISP_MAIN, TISP_EVENT_TGAIN_SHORT, st->tgain_short);
}

/* ---- the parameters ---- */

/* the exposure times that are multiples of the light's period, in lines */
void tisp_ae_clac_deflicker_cfg(int dev)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *st = ae_info[dev]->state;
	const struct ae_cache *c = ae_cache[dev];
	int q = ae_point(dev);
	u32 freq = p->hz << 1 << q, period, num, i;

	num = (u8)(fix_point_div_32(q, freq, c->min_fps) >> q);
	num = clamp_t(u32, num, 1, AE_FLICKER_NODES);
	period = fix_point_div_32(q, st->total_height << q, freq);
	for (i = 1; i <= num; i++)
		st->deflick_lut[i - 1] = (fix_point_mult3_32(q, i << q, c->fps, period) + (1 << q) / 2) >> q;
	for (i = num; i < AE_FLICKER_NODES; i++)
		st->deflick_lut[i] = st->deflick_lut[num - 1];
	st->nodes_num = num - 1;
}

void tisp_ae_par_sensor_trig(int dev)
{
	ae_cache[dev]->refresh = 1;
}

static u32 ae_limit_u32(u32 v, u32 least, u32 most)
{
	return v < least ? least : v > most ? most : v;
}

/* the exposure list, times in lines, with the exposure values */
void tisp_ae_par_calc(int dev)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *st = ae_info[dev]->state;
	struct ae_cache *c = ae_cache[dev];
	const struct ae_limits *l = &c->limits[AE_LONG];
	int q = ae_point(dev), i;
	u32 second = 1000000 << q, max_time, time;

	st->line_us = fix_point_div_32(q, second, fix_point_mult2(q, c->fps, (u32)st->total_height << q));

	c->list[0].time = l->min.integration_time;
	c->list[0].again = l->min.again;
	c->list[0].isp_dgain = l->min.isp_dgain;
	max_time = tisp_ae_fps_calc_max_exp(dev, ae_fps(q, p->min_fps));
	for (i = 1; i < AE_LIST_NUM; i++) {
		time = tisp_ae_fps_calc_max_exp(dev, fix_point_div_32(q, second, p->list[i].time << q));
		c->list[i].time = ae_limit_u32(time, l->min.integration_time, max_time);
		c->list[i].again = p->list[i].again;
		c->list[i].isp_dgain = p->list[i].isp_dgain;
	}

	for (i = 0; i < AE_LIST_NUM; i++)
		c->list_ev[i] = fix_point_mult3_64(q, (u64)c->list[i].time << q,
						   c->list[i].again, c->list[i].isp_dgain);
	for (i = 0; i < AE_LIST_NUM - 1; i++)
		if (c->list_ev[i] == c->list_ev[i + 1])
			break;
	st->list_last = i;

	if (p->list_raw)
		return;
	for (i = 0; i < AE_LIST_NUM; i++) {
		struct ae_list_entry *e = &c->list[i];

		if (p->list_mode == 0)
			e->time = ae_limit_u32(e->time, l->min.integration_time, l->max.integration_time);
		e->again = ae_limit_u32(e->again, l->min.again, l->max.again);
		e->isp_dgain = ae_limit_u32(e->isp_dgain, l->min.isp_dgain, l->max.isp_dgain);
	}
}

/* the limits that both tisp_ae_init() and tisp_ae_par_update_trig() take */
static void ae_update_sensor(int dev)
{
	tisp_ae_sensor_par_ctrls_update(dev);
	if (ae_info[dev]->wdr_en == 1) {
		memcpy(ae_cache[dev]->list_short, ae_info[dev]->param->list_short,
		       sizeof(ae_cache[dev]->list_short));
		tisp_ae_short_sensor_par_ctrls_update(dev);
	}
}

/* takes over the user's settings, the sensor's limits and the parameters */
void tisp_ae_par_update_trig(int dev)
{
	const struct tisp_ae_state *st = ae_info[dev]->state;
	struct ae_cache *c = ae_cache[dev];

	c->manual = st->manual;
	memcpy(c->set, st->set, sizeof(c->set));
	ae_update_sensor(dev);
	tisp_ae_par_calc(dev);
	tisp_ae_clac_deflicker_cfg(dev);
	tisp_set_ae_sensor_fps(dev);
}

/* the rectangle that is measured, in pixels */
void tisp_ae_roi_point(int dev, u16 x0, u16 y0, u16 x1, u16 y1)
{
	struct ae_cache *c = ae_cache[dev];

	if (x1 < x0 || y1 < y0) {
		ISP_WARNING("Abnormal input coordinates !!!, x0 is %d, x1 is %d, y0 is %d, y1 is %d \n",
			    x0, x1, y0, y1);
		return;
	}
	c->roi_pixels = (x1 - x0) * (y1 - y0) >> 2;
	if (c->roi_pixels >= AE_ROI_MAX_PIXELS) {
		ISP_WARNING("The size entered is out of range !!!\n");
		ISP_WARNING("x0 is %d, x1 is %d, y0 is %d, y2 is %d\n", x0, x1, y0, y1);
		return;
	}
	system_reg_write(AE_ROI_H, x1 << 16 | x0);
	system_reg_write(AE_ROI_V, y1 << 16 | y0);
	system_reg_write(AE_UPDATE, 1);
	c->face_on = c->face.enable == 1;
}

void tisp_ae_init_par_calc(int dev)
{
	struct tisp_ae_state *st = ae_info[dev]->state;

	st->max_time = tisp_ae_fps_calc_max_exp(dev, ae_fps(ae_point(dev), ae_info[dev]->param->min_fps));
	st->normal_fps = ae_cache[dev]->fps;
	st->blank = st->total_height - st->normal_max_time;
}

int tisp_ae_calc_process(int dev);

int tisp_ae_init(int dev, const struct tisp_sensor_info *sensor)
{
	struct tisp_ae_state *st;
	u16 w, h, half_w, half_h;
	int shift, ret;

	ret = tisp_ae_malloc_cfg(dev);
	if (ret)
		goto fail;
	ret = -ENOMEM;
	ae_info[dev] = private_kmalloc(sizeof(*ae_info[dev]), GFP_KERNEL);
	if (!ae_info[dev]) {
		ISP_ERROR("%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		goto fail;
	}
	memset(ae_info[dev], 0, sizeof(*ae_info[dev]));
	st = private_kmalloc(sizeof(*st), GFP_KERNEL);
	ae_info[dev]->state = st;
	if (!st) {
		ISP_ERROR("%s:%d Kmalloc error!!!\n", __func__, __LINE__);
		goto fail;
	}
	memset(st, 0, sizeof(*st));

	ae_info[dev]->wdr_en = sensor->wdr_en;
	ae_info[dev]->param = (void *)tparamsP[dev]->ae;
	st->width = sensor->width;
	st->height = sensor->height;
	st->pattern = (u8)sensor->pattern;
	st->normal_max_time = sensor->max_integration_time;
	ae_update_sensor(dev);
	tisp_ae_init_par_calc(dev);
	tisp_ae_par_calc(dev);
	tisp_ae_set_hardware_param(dev);

	/* the middle of the picture, as large as the hardware can */
	shift = (int)(sensor->width * sensor->height) >> 2 < AE_ROI_MAX_PIXELS ? 2 : 3;
	w = sensor->width >> 1;
	h = sensor->height >> 1;
	half_w = sensor->width >> shift;
	half_h = sensor->height >> shift;
	tisp_ae_roi_point(dev, w - half_w, h - half_h, w + half_w, h + half_h);
	system_reg_set_ae_trig(dev);
	tisp_ae_clac_deflicker_cfg(dev);
	st->started = 0;
	st->stable = 0;
	/* the modules start anew: the user algorithm's first gain is a change for them */
	ta_custom_ev[dev] = 0;
	ta_custom_tgain[dev] = 0;
	ta_custom_again[dev] = 0;
	ta_custom_ev_short[dev] = 0;
	ta_custom_tgain_short[dev] = 0;

	system_irq_func_set(dev, dev * TISP_SEC_IRQ + AE_HIST_IRQ, tisp_ae_interrupt_hist);
	system_irq_func_set(dev, dev * TISP_SEC_IRQ + AE_STATIC_IRQ, tisp_ae_interrupt_static);
	system_irq_func_set(dev, dev * TISP_SEC_IRQ + AE_ROI_IRQ, tisp_ae_ai_interrupt_static);
	tisp_event_set_cb(dev, TISP_EVENT_AE, tisp_ae_calc_process);
	private_spin_lock_init(&slock_hist[dev]);
	system_reg_write(AE_VERSION_REG, AE_VERSION);
	tisp_pm_set(TISP_PM_AE, tisp_ae_pm_get_regsize, tisp_ae_pm_suspend, tisp_ae_pm_resume);
	return 0;

fail:
	tisp_ae_deinit(dev);
	return ret;
}

void tisp_ae_deinit(int dev)
{
	if (ae_buf_info[dev]) {
		if (ae_buf_info[dev]->zones.vaddr)
			private_kfree(ae_buf_info[dev]->zones.vaddr);
		private_kfree(ae_buf_info[dev]);
		ae_buf_info[dev] = NULL;
	}
	if (ae_info[dev]) {
		if (ae_info[dev]->state)
			private_kfree(ae_info[dev]->state);
		private_kfree(ae_info[dev]);
		ae_info[dev] = NULL;
	}
	tisp_pm_set(TISP_PM_AE, NULL, NULL, NULL);
}

int tisp_ae_param_array_get(int dev, void *buf, u32 *size)
{
	struct tisp_ae_param_array *to = buf;
	struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *st = ae_info[dev]->state;
	const struct ae_cache *c = ae_cache[dev];
	int i;

	BUILD_BUG_ON(sizeof(to->param) != TISP_AE_PARAM_SIZE);
	BUILD_BUG_ON(sizeof(to->state) != 0x2618);
	st->manual = c->manual;
	memcpy(st->set, c->set, sizeof(st->set));
	for (i = 0; i < AE_LIST_NUM; i++) {
		p->list[i].again = c->list[i].again;
		p->list[i].isp_dgain = c->list[i].isp_dgain;
	}
	p->fps = c->fps;
	memcpy(&to->param, p, sizeof(to->param));
	memcpy(&to->state, st, sizeof(to->state));
	*size = sizeof(*to);
	return 0;
}

int tisp_ae_param_array_set(int dev, const void *buf)
{
	const struct tisp_ae_param_array *from = buf;

	memcpy(ae_info[dev]->param, &from->param, sizeof(from->param));
	memcpy(ae_info[dev]->state, &from->state, sizeof(from->state));
	ae_cache[dev]->refresh = 1;
	return 0;
}

void api_ae_dn_par_refresh(int dev)
{
	tisp_ae_set_hardware_param(dev);
	tisp_ae_clac_deflicker_cfg(dev);
	ae_cache[dev]->refresh = 1;
}

/* ---- statistics for the user ---- */

static u32 ae_hist_sum(const u32 *hist, u32 first, u32 end)
{
	u32 sum = 0;

	for (; first < end; first++)
		sum += hist[first];
	return sum;
}

/* the histogram with its shares, after each frame */
static void api_ae_long_process(int dev)
{
	const struct tisp_ae_state *st = ae_info[dev]->state;
	struct tisp_ae_statis *h = &tisp_ae_hist[dev], *last = &tisp_ae_hist_last[dev];
	u32 *bin = h->hist_5bin, total = 0, sum = 0;
	const u8 *nodes = h->hist_nodes;
	unsigned long flags;
	int i, n;

	__private_spin_lock_irqsave(&slock_stas[dev], &flags);
	memcpy(ae_api_tmp, st, sizeof(st->zone_luma));
	private_spin_unlock_irqrestore(&slock_stas[dev], flags);

	memcpy(h->hist, st->hist, sizeof(h->hist));
	/* only the nodes: 16 bytes for device 1 went over the first device's settings */
	__private_spin_lock_irqsave(&slock_hist[dev], &flags);
	memcpy(h->hist_nodes, last->hist_nodes, sizeof(h->hist_nodes));
	h->zone_hor = last->zone_hor;
	h->zone_ver = last->zone_ver;
	private_spin_unlock_irqrestore(&slock_hist[dev], flags);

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
	__private_spin_lock_irqsave(&slock_hist[dev], &flags);
	for (i = 1; i < AE_HIST_BINS; i++) {
		last->hist[i] = h->hist[i] * 4;
		sum += last->hist[i];
	}
	last->hist[0] = st->width * st->height - sum;
	memcpy(last->hist_5bin, bin, sizeof(last->hist_5bin));
	private_spin_unlock_irqrestore(&slock_hist[dev], flags);
}

/* the event of a new histogram */
int tisp_ae_calc_process(int dev)
{
	struct ae_cache *c = ae_cache[dev];

	ae_info[dev]->wdr_en = tisp_par_info.sensor[0].wdr_en;
	if (!ta_custom_en[dev] && c->refresh)
		tisp_ae_par_update_trig(dev);
	tisp_ae_algorithm(dev);
	if (!ta_custom_en[dev]) {
		tisp_ae_long_ev_alloc(dev);
		if (ae_info[dev]->wdr_en == 1)
			tisp_ae_short_ev_alloc(dev);
	}
	if (c->refresh)
		c->refresh = 0;
	api_ae_long_process(dev);
	if (ta_custom_en[dev] == 1)
		private_complete(&ae_algo_comp[dev]);
	return 0;
}

int api_ae_get_hist_bin(int dev, struct tisp_ae_statis *hist)
{
	unsigned long flags;

	__private_spin_lock_irqsave(&slock_hist[dev], &flags);
	memcpy(hist, &tisp_ae_hist_last[dev], sizeof(*hist));
	private_spin_unlock_irqrestore(&slock_hist[dev], flags);
	return 0;
}

int api_ae_set_hist_bin(int dev, const u8 *nodes)
{
	unsigned long flags;

	__private_spin_lock_irqsave(&slock_hist[dev], &flags);
	memcpy(tisp_ae_hist_last[dev].hist_nodes, nodes, sizeof(tisp_ae_hist_last[dev].hist_nodes));
	private_spin_unlock_irqrestore(&slock_hist[dev], flags);
	return 0;
}

int api_ae_get_y_zone(int dev, u32 *zone)
{
	unsigned long flags;

	__private_spin_lock_irqsave(&slock_stas[dev], &flags);
	memcpy(zone, ae_info[dev]->state->zone_luma, sizeof(ae_info[dev]->state->zone_luma));
	private_spin_unlock_irqrestore(&slock_stas[dev], flags);
	return 0;
}

void tisp_ae_api_get_luma(int dev, u8 *luma)
{
	const struct tisp_ae_state *st = ae_info[dev]->state;
	u32 sum = 0;
	int i;

	for (i = 0; i < AE_HIST_BINS; i++)
		sum += i * st->hist[i];
	*luma = tisp_mean(sum, ae_pixels(ae_info[dev]->param, st));
}

/*
 * The scene's real brightness: exposure value / luma, without the clipped
 * pixels. The result is the mean of the older half of the history.
 */
void tisp_ae_api_get_scene_luma(int dev, u32 *luma)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	const struct tisp_ae_state *st = ae_info[dev]->state;
	struct ae_cache *c = ae_cache[dev];
	int q = ae_point(dev), i;
	u32 pixels = ae_pixels(p, st);
	u32 clipped = (st->hist[0] * 2 >> 2) + (st->hist[AE_HIST_BINS - 1] * 4 >> 2);
	u32 rest = pixels > clipped ? pixels - clipped : 1;
	u32 ev, sum = 0;
	u8 mean;

	ev = fix_point_mult2_32(q, c->ev[ae_delay(p) + 1], fix_point_div_32(q, rest << q, pixels << q));
	if (ev == 0)
		ev = 1;
	tisp_ae_api_get_luma(dev, &mean);
	if (mean == 0)
		mean = 1;

	for (i = 0; i < AE_NODES - 1; i++)
		c->scene_luma[i] = c->scene_luma[i + 1];
	c->scene_luma[AE_NODES - 1] = fix_point_div_32(q, ev, mean << q) >> 2;

	for (i = 0; i < 8; i++)
		sum += (i + 1) * c->scene_luma[i];
	*luma = sum / 37;		/* sic, the sum of the weights is 36 */
}

void api_ae_get_tgain(int dev, u32 *tgain)
{
	*tgain = ae_info[dev]->state->tgain;
}

/* ---- the user's settings ---- */

void api_ae_get_weight(int dev, struct tisp_ae_weight_attr *attr)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;

	attr->roi_enable = tisp_ae_api_cache[dev].roi_enable;
	attr->weight_enable = tisp_ae_api_cache[dev].weight_enable;
	memcpy(attr->roi, p->roi_weight, sizeof(attr->roi));
	memcpy(attr->weight, p->zone_weight, sizeof(attr->weight));
}

void api_ae_set_weight(int dev, const struct tisp_ae_weight_attr *attr)
{
	struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *st = ae_info[dev]->state;
	int i;

	tisp_ae_api_cache[dev].roi_enable = attr->roi_enable;
	tisp_ae_api_cache[dev].weight_enable = attr->weight_enable;
	if (attr->roi_enable == 1) {
		memcpy(p->roi_weight, attr->roi, sizeof(p->roi_weight));
		for (i = 0; i < AE_ZONES; i++)
			st->roui_weight[i] = 8 - attr->roi[i];
	}
	if (attr->weight_enable == 1)
		memcpy(p->zone_weight, attr->weight, sizeof(p->zone_weight));
}

static u32 ae_get_line_us(int dev)
{
	const struct tisp_sensor_info *info = &tisp_par_info.sensor[dev];

	return (info->fps & 0xffff) * 1000000 / (info->total_height * info->fps >> 16);
}

static void ae_get_modes(struct tisp_expr_modes *to, const struct ae_flags *flags)
{
	to->integration_time = flags->integration_time;
	to->again = flags->again;
	to->dgain = flags->dgain;
	to->isp_dgain = flags->isp_dgain;
}

/* line_us is 1 for times in lines */
static void ae_get_values(struct tisp_expr_values *to, const struct ae_gains *from, u32 line_us)
{
	to->integration_time = from->integration_time * line_us;
	to->again = from->again;
	to->dgain = from->dgain;
	to->isp_dgain = from->isp_dgain;
}

static void ae_get_expr(int dev, int exposure, struct tisp_expr_attr *attr, u32 line_us)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	const struct tisp_ae_state *st = ae_info[dev]->state;

	ae_get_modes(&attr->mode, &st->manual.one[exposure]);
	ae_get_values(&attr->now, &st->set[exposure], line_us);
	ae_get_modes(&attr->min_mode, &p->manual_limits[exposure].min);
	ae_get_modes(&attr->max_mode, &p->manual_limits[exposure].max);
	ae_get_values(&attr->min, &p->limits[exposure].min, line_us);
	ae_get_values(&attr->max, &p->limits[exposure].max, line_us);
}

/* the caller tells the times' unit in "info" */
void api_ae_get_exprinfo_attr(int dev, struct tisp_ae_exprinfo *info)
{
	struct tisp_ae_state *st = ae_info[dev]->state;
	const struct ae_flags *f = &st->manual.one[AE_SHORT];
	u32 line_us = ae_get_line_us(dev);

	if (!ta_custom_en[dev]) {
		st->manual = ae_cache[dev]->manual;
		memcpy(st->set, ae_cache[dev]->set, sizeof(st->set));
	}
	if (!info->unit)
		line_us = 1;
	info->expr.manual = st->manual.all == 1;
	ae_get_expr(dev, AE_LONG, &info->expr, line_us);
	info->expr_short.manual = f->integration_time == 1 && f->again == 1 &&
				  f->dgain == 1 && f->isp_dgain == 1;
	ae_get_expr(dev, AE_SHORT, &info->expr_short, line_us);
	info->tgain_db = st->tgain;
	info->tgain_db_short = st->tgain_short;
	info->ev = st->ev >> 10;
	info->ev_log2 = tisp_log2_fixed_to_fixed(st->ev, 10, 16);
}

/* the settings that the user has turned on */
static void ae_set_manual(struct ae_flags *flags, struct ae_gains *set,
			  const struct tisp_expr_attr *attr, u32 line_us)
{
	flags->integration_time = attr->mode.integration_time;
	flags->again = attr->mode.again;
	flags->dgain = attr->mode.dgain;
	flags->isp_dgain = attr->mode.isp_dgain;
	if (attr->mode.integration_time == 1)
		set->integration_time = attr->now.integration_time / line_us;
	if (attr->mode.again == 1)
		set->again = attr->now.again;
	if (attr->mode.dgain == 1)
		set->dgain = attr->now.dgain;
	if (attr->mode.isp_dgain == 1)
		set->isp_dgain = attr->now.isp_dgain;
}

static void ae_set_manual_all(struct ae_gains *set, const struct tisp_expr_attr *attr, u32 line_us)
{
	set->integration_time = attr->now.integration_time / line_us;
	set->again = attr->now.again;
	set->dgain = attr->now.dgain;
	set->isp_dgain = attr->now.isp_dgain;
}

/* the user's limits, or the ones in "sensor" */
static void ae_set_limits(struct ae_flags *flags, struct ae_gains *limits, const struct tisp_expr_modes *mode,
			  const struct tisp_expr_values *value, u32 line_us, const struct ae_gains *sensor)
{
	flags->integration_time = mode->integration_time == 1;
	flags->again = mode->again == 1;
	flags->dgain = mode->dgain == 1;
	flags->isp_dgain = mode->isp_dgain == 1;
	limits->integration_time = flags->integration_time ? value->integration_time / line_us :
							     sensor->integration_time;
	limits->again = flags->again ? value->again : sensor->again;
	limits->dgain = flags->dgain ? value->dgain : sensor->dgain;
	limits->isp_dgain = flags->isp_dgain ? value->isp_dgain : sensor->isp_dgain;
}

void api_ae_set_exprinfo_attr(int dev, const struct tisp_ae_exprinfo *info)
{
	const struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];
	const struct tisp_expr_attr *l = &info->expr, *s = &info->expr_short;
	struct tisp_ae_param *p = ae_info[dev]->param;
	struct tisp_ae_state *st = ae_info[dev]->state;
	u32 line_us = info->unit ? ae_get_line_us(dev) : 1;
	/* sic: the sensor's largest gains are logarithms, but they are taken as linear here */
	struct ae_limits least = {
		.min = { sensor->min_integration_time, GAIN_ONE, GAIN_ONE, GAIN_ONE },
		.max = { sensor->max_integration_time, sensor->max_again, sensor->max_dgain,
			 p->limits[AE_LONG].max.isp_dgain },
	};
	struct ae_limits least_short = {
		.min = { sensor->min_integration_time_short, GAIN_ONE, GAIN_ONE, GAIN_ONE },
		.max = { sensor->max_integration_time_short, sensor->max_again_short, sensor->max_dgain,
			 p->limits[AE_SHORT].max.isp_dgain },
	};

	st->manual.all = l->manual == 1;
	if (st->manual.all) {
		ae_set_manual_all(&st->set[AE_LONG], l, line_us);
		ae_set_manual_all(&st->set[AE_SHORT], s, line_us);
	} else {
		ae_set_manual(&st->manual.one[AE_LONG], &st->set[AE_LONG], l, line_us);
		ae_set_manual(&st->manual.one[AE_SHORT], &st->set[AE_SHORT], s, line_us);
	}

	ae_set_limits(&p->manual_limits[AE_LONG].min, &p->limits[AE_LONG].min,
		      &l->min_mode, &l->min, line_us, &least.min);
	ae_set_limits(&p->manual_limits[AE_LONG].max, &p->limits[AE_LONG].max,
		      &l->max_mode, &l->max, line_us, &least.max);
	ae_set_limits(&p->manual_limits[AE_SHORT].min, &p->limits[AE_SHORT].min,
		      &s->min_mode, &s->min, line_us, &least_short.min);
	ae_set_limits(&p->manual_limits[AE_SHORT].max, &p->limits[AE_SHORT].max,
		      &s->max_mode, &s->max, line_us, &least_short.max);
	/* sic: these two always count as the user's */
	p->manual_limits[AE_SHORT].min.again = 1;
	p->manual_limits[AE_SHORT].min.dgain = 1;
	ae_cache[dev]->refresh = 1;
}

/* the times without flicker, in lines */
int api_ae_get_antiflicker_step(int dev, void *steps, u16 *num)
{
	const struct tisp_ae_state *st = ae_info[dev]->state;

	tisp_ae_clac_deflicker_cfg(dev);
	if (ae_info[dev]->param->deflicker.enable != 1)
		return -1;
	*num = st->nodes_num;
	memcpy(steps, st->deflick_lut, sizeof(st->deflick_lut));
	return 0;
}

void tisp_ae_api_set_ev_start(int dev, int enable, u64 ev)
{
	ae_info[dev]->param->ev_start = ev;
}

/* modes: 0 off, 1 fixed, 2 automatic */
void tisp_ae_api_get_antiflick(int dev, struct tisp_antiflick_attr *attr)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;

	if (p->deflicker.enable == 0) {
		attr->mode = 0;
		attr->hz = 0;
		return;
	}
	attr->mode = p->deflicker.below == 0 ? 2 : 1;
	attr->hz = p->hz;
}

void tisp_ae_api_set_antiflick(int dev, const struct tisp_antiflick_attr *attr)
{
	struct tisp_ae_param *p = ae_info[dev]->param;

	if (attr->mode == 0) {
		p->deflicker.enable = 0;
	} else {
		p->deflicker.enable = 1;
		p->deflicker.below = attr->mode != 2;
		p->hz = attr->hz;
	}
	tisp_ae_clac_deflicker_cfg(dev);
}

/* the user's exposure compensation, 128 is the tuning file's */
void tisp_ae_api_set_comp(int dev, int comp)
{
	ae_api_tmp[AE_API_TMP_COMP] = comp;
	ae_info[dev]->param->comp.luma = comp ? comp : 1;
	ae_cache[dev]->refresh = 1;
}

void tisp_ae_api_set_scene_par(int dev, const struct tisp_ae_scence_attr *attr)
{
	struct tisp_ae_param *p = ae_info[dev]->param;
	struct ae_scene_th *th = &p->scene_th;

	p->scene_mode = 1;
	if (attr->hlc_mode == TISP_AE_SCENCE_DISABLE) {
		th->bright = 1;
	} else if (attr->hlc_mode == TISP_AE_SCENCE_GLOBAL) {
		th->dark = 1;
		th->bright = attr->hlc_strength + 1;
	} else if (attr->hlc_mode == TISP_AE_SCENCE_ROI) {
		p->scene_mode = 2;
	}
	if (attr->blc_mode == TISP_AE_SCENCE_DISABLE) {
		th->dark = 1;
	} else if (attr->blc_mode == TISP_AE_SCENCE_GLOBAL) {
		th->dark = attr->blc_strength + 1;
		th->bright = 1;
	}
	if (attr->comp_mode == TISP_AE_SCENCE_DISABLE) {
		p->comp.enable = 0;
	} else if (attr->comp_mode == TISP_AE_SCENCE_ROI || attr->comp_mode == TISP_AE_SCENCE_GLOBAL) {
		p->comp.enable = 1;
		p->comp.luma = attr->comp;
	}
	p->ev_start = attr->start_ev;
	ae_cache[dev]->refresh = 1;
}

int tisp_ae_api_get_scene_par(int dev, struct tisp_ae_scence_attr *attr)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	const struct tisp_ae_state *st = ae_info[dev]->state;
	u8 luma;

	if (p->scene_mode == 0) {
		attr->hlc_mode = TISP_AE_SCENCE_DISABLE;
		attr->hlc_strength = 0;
		attr->blc_mode = TISP_AE_SCENCE_DISABLE;
		attr->blc_strength = 0;
	} else if (p->scene_mode == 1) {
		attr->hlc_mode = TISP_AE_SCENCE_DISABLE;
		if (p->scene_th.bright != 1) {
			attr->hlc_mode = TISP_AE_SCENCE_GLOBAL;
			attr->hlc_strength = p->scene_th.bright - 1;
		}
		attr->blc_mode = TISP_AE_SCENCE_DISABLE;
		if (p->scene_th.dark != 1) {
			attr->blc_mode = TISP_AE_SCENCE_GLOBAL;
			attr->blc_strength = p->scene_th.dark - 1;
		}
	} else if (p->scene_mode == 2) {
		attr->hlc_mode = TISP_AE_SCENCE_ROI;
		attr->blc_mode = TISP_AE_SCENCE_ROI;
	}
	attr->comp = p->comp.luma;
	attr->comp_mode = p->comp.enable ? TISP_AE_SCENCE_GLOBAL : TISP_AE_SCENCE_DISABLE;
	if (st->started == 1) {
		attr->start_mode = TISP_AE_SCENCE_GLOBAL;
		attr->start_ev = p->ev_start;
	} else {
		attr->start_mode = TISP_AE_SCENCE_DISABLE;
	}
	attr->stable = st->stable != 0;
	attr->target = st->target;
	attr->mean = st->mean;
	tisp_ae_api_get_luma(dev, &luma);
	attr->luma = luma;
	tisp_ae_api_get_scene_luma(dev, &attr->scene_luma);
	return 0;
}

/* AE_LIST_NUM points; "mode" 1 turns the list on */
int tisp_ae_api_set_exp_list(int dev, u32 mode, const struct tisp_ae_exp_point *list)
{
	struct tisp_ae_param *p = ae_info[dev]->param;
	struct ae_gains *min = &ae_info[dev]->state->sensor[AE_LONG].min;
	int i;

	min->integration_time = 1;
	min->again = 0;
	p->list_mode = mode;
	if (mode != 1)
		return 0;
	for (i = 0; i < AE_LIST_NUM; i++) {
		p->list[i].reserved = list[i].reserved0;
		p->list[i].time = list[i].time;
		p->list[i].again = list[i].again;
		p->list[i].isp_dgain = list[i].isp_dgain;
	}
	ae_cache[dev]->refresh = 1;
	return 0;
}

int tisp_ae_api_get_exp_list(int dev, u32 *mode, struct tisp_ae_exp_point *list)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	const struct ae_cache *c = ae_cache[dev];
	int i;

	for (i = 0; i < AE_LIST_NUM; i++) {
		list[i].reserved0 = 0;
		list[i].time = p->list[i].time;
		list[i].again = c->list[i].again;
		list[i].isp_dgain = c->list[i].isp_dgain;
		list[i].reserved1 = 0;
	}
	*mode = p->list_mode;
	return 0;
}

int tisp_ae_api_get_faceae(int dev, struct tisp_face_attr *face)
{
	const struct ae_cache *c = ae_cache[dev];
	bool on = c->face.enable;

	face->left = on ? c->face.left : 0;
	face->top = on ? c->face.top : 0;
	face->right = on ? c->face.right : 0;
	face->bottom = on ? c->face.bottom : 0;
	face->target = on ? c->face.target : 0;
	return 0;
}

/* measures a rectangle (a face) instead of the picture; its luma goes to face->target */
void tisp_ae_sepc_area(int dev, struct tisp_face_attr *face)
{
	const struct tisp_ae_state *st = ae_info[dev]->state;
	struct ae_cache *c = ae_cache[dev];
	u32 margin_x = st->width / 20, margin_y = st->height / 10;

	c->face.enable = face->enable;
	tisp_ae_roi_point(dev, max(face->left, margin_x), max(face->top, margin_y),
			  min(face->right, st->width - margin_x), min(face->bottom, st->height - margin_y));
	face->target = clamp_t(u32, face->target, AE_FACE_TARGET_MIN, AE_FACE_TARGET_MAX);
	c->face_target = face->target;
	c->face.left = face->left;
	c->face.top = face->top;
	c->face.right = face->right;
	c->face.bottom = face->bottom;
	c->face.target = face->target;
}

/* ---- an algorithm in user space ---- */

void tisp_ae_algo_init(int dev, int enable, struct tisp_ae_algo_init *init)
{
	const struct tisp_ae_param *p = ae_info[dev]->param;
	const struct tisp_ae_state *st = ae_info[dev]->state;

	ta_custom_en[dev] = enable;
	if (enable != 1)
		return;
	init->ver = 0;
	init->now = st->set[AE_LONG];
	init->limits = p->limits[AE_LONG];
	init->now_short = st->set[AE_SHORT];
	init->limits_short = p->limits[AE_SHORT];

	memset(&init->statis, 0, sizeof(init->statis));
	init->statis.enable = 1;
	init->statis.location.start_h = 1;
	init->statis.location.start_v = 1;
	init->statis.location.node_h = TISP_MAX_NODES;
	init->statis.location.node_v = TISP_MAX_NODES;
	memcpy(init->statis.hist_thresholds, tisp_ae_hist_last[dev].hist_nodes,
	       sizeof(init->statis.hist_thresholds));
}

void tisp_ae_algo_deinit_internal(int dev)
{
	if (ta_custom_en[dev] == 1)
		ta_custom_en[dev] = 0;
}

/* sets a time in lines; the analog gain wanted makes up for what the sensor doesn't have */
static u32 ae_algo_set_time(int dev, int exposure, u32 time, u32 *again)
{
	struct tisp_sensor_limits limits = { .dev = dev };
	struct tisp_sensor_regs regs = { .dev = dev };
	u32 real;

	if (exposure == AE_LONG)
		real = sensor_ctrl_main.alloc_integration_time(time, &regs);
	else
		real = sensor_ctrl_main.alloc_integration_time_short(time, &regs);
	if (real != time)
		*again = fix_point_div_32(10, fix_point_mult2_32(10, *again, time << 10), real << 10);
	if (exposure == AE_LONG)
		sensor_ctrl_main.set_integration_time(regs.integration_time, &limits);
	else
		sensor_ctrl_main.set_integration_time_short(regs.integration_time_short, &limits);
	return real;
}

/* what the algorithm wants goes to the sensor, and to the other modules if it is new */
void tisp_ae_algo_handle(int dev, const struct tisp_ae_algo_attr *attr)
{
	struct tisp_ae_state *st = ae_info[dev]->state;
	struct ae_gains *l = &st->set[AE_LONG], *s = &st->set[AE_SHORT];
	const struct ae_gains *want = &attr->set_short;
	u32 again = attr->set.again, again_short = want->again;
	u32 ev, tgain, ev_short = 0, tgain_short = 0, gain;

	l->integration_time = ae_algo_set_time(dev, AE_LONG, attr->set.integration_time, &again);
	again = tisp_set_sensor_analog_gain(dev, again);
	l->again = again;
	l->dgain = ae_set_sensor_digital_gain(dev, attr->set.dgain);
	gain = attr->set.isp_dgain;
	if (ae_info[dev]->wdr_en == 0)
		tisp_gib_ae_write_dgain(dev, gain, gain, gain, gain);
	else
		tisp_blc_ae_write_dgain(dev, AE_LONG, gain, gain, gain);
	system_reg_set_ae_trig(dev);
	l->isp_dgain = gain;
	ev = fix_point_mult2_32(10, fix_point_mult3_32(10, l->integration_time << 10, again, l->dgain), gain);
	tgain = fix_point_mult3_32(10, again, l->dgain, gain);

	if (ae_info[dev]->wdr_en == 1) {
		s->integration_time = ae_algo_set_time(dev, AE_SHORT, want->integration_time, &again_short);
		again_short = tisp_set_sensor_short_analog_gain(dev, again_short);
		s->again = again_short;
		s->dgain = ae_set_sensor_short_digital_gain(dev, want->dgain);
		/* the ISP's gain makes up for what the sensor's don't have */
		gain = fix_point_div_32(10, fix_point_mult2_32(10, want->again, want->dgain),
					fix_point_mult2_32(10, again_short, s->dgain));
		gain = fix_point_mult2_32(10, want->isp_dgain, gain);
		tisp_blc_ae_write_dgain(dev, AE_SHORT, gain, gain, gain);
		system_reg_set_ae_trig(dev);
		s->isp_dgain = gain;
		ev_short = fix_point_mult3_32(10, s->integration_time << 10, again_short, s->dgain);
		ev_short = fix_point_mult2_32(10, ev_short, gain);
		tgain_short = fix_point_mult3_32(10, again_short, s->dgain, gain);
	}

	if (ta_custom_ev[dev] != ev) {
		tisp_push_event1(dev, TISP_EVENT_EV, ev);
		st->ev = ev;
		ta_custom_ev[dev] = ev;
	}
	if (ta_custom_tgain[dev] != tgain) {
		st->tgain = gain_to_log2(tgain);
		tisp_push_event1(dev, TISP_EVENT_TGAIN, st->tgain);
		ta_custom_tgain[dev] = tgain;
	}
	if (ta_custom_again[dev] != again) {
		st->again = gain_to_log2(again);
		tisp_push_event1(dev, TISP_EVENT_AGAIN, st->again);
		ta_custom_again[dev] = again;
	}
	if (ta_custom_ev_short[dev] != ev_short) {
		tisp_push_event1(dev, TISP_EVENT_EV_SHORT, ev_short);
		st->ev_short = ev_short;
		ta_custom_ev_short[dev] = ev_short;
	}
	if (ta_custom_tgain_short[dev] != tgain_short) {
		st->tgain_short = gain_to_log2(tgain_short);
		tisp_push_event1(TISP_MAIN, TISP_EVENT_TGAIN_SHORT, st->tgain_short);
		ta_custom_tgain_short[dev] = tgain_short;
	}
	/* sic: each time, and it is stored as the long exposure's */
	if (again_short) {
		st->again_short = gain_to_log2(again_short);
		tisp_push_event1(dev, TISP_EVENT_AGAIN_SHORT, st->again_short);
		ta_custom_again[dev] = again_short;
		s->again = again_short;
	}
}
