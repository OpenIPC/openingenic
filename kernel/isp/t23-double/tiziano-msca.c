/*
 * The T23 ISP's scaler (MSCA), with the channels of two sensors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include "include/tx-isp-debug.h"
#include "include/txx-funcs.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define MSCA_UPDATE		0xd010
#define MSCA_CH_ENABLE		0xd040
#define MSCA_CTL_MODE		0xd04c
#define MSCA_FORMAT		0xd050	/* chroma type, mirror and flip per channel */
#define MSCA_FCROP_POS		0xd090
#define MSCA_FCROP_SIZE		0xd094

/* per channel */
#define MSCA_CH(ch)		(0xd100 + (ch) * 0x100)
#define MSCA_CH_FCROP_POS	0x00
#define MSCA_CH_OUT_SIZE	0x04
#define MSCA_CH_CROP_POS	0x08
#define MSCA_CH_CROP_SIZE	0x0c
#define MSCA_CH_STEP_H		0x10
#define MSCA_CH_STEP_W		0x14
#define MSCA_CH_OUT		0x28
#define MSCA_CH_Y_ADDR		0x30
#define MSCA_CH_Y_ADDR_DONE	0x38
#define MSCA_CH_Y_STRIDE	0x40
#define MSCA_CH_Y_CLEAR		0x44
#define MSCA_CH_Y_CLEAR_DONE	0x48
#define MSCA_CH_UV_ADDR		0x50
#define MSCA_CH_UV_ADDR_DONE	0x58
#define MSCA_CH_UV_STRIDE	0x60
#define MSCA_CH_UV_CLEAR	0x64
#define MSCA_CH_UV_CLEAR_DONE	0x68
#define MSCA_CH_LEVEL_X		0x70
#define MSCA_CH_LEVEL_Y		0x74

/*
 * The coefficients and overlays are in a memory that is written through a queue:
 * pairs of a value and its address, then the DMA is started with their count.
 */
#define MSCA_SHD_CTRL		0xe000
#define MSCA_SHD_DATA		0xe004
#define MSCA_SHD_STATE		0xe00c
#define MSCA_SHD_DMA		0xe100
/* addresses in it */
#define SHD_MASK_ENABLE		0x44
#define SHD_OSD_ENABLE		0x48
#define SHD_MASK(ch, i)		(0x400 + (ch) * 0x40 + (i) * 0x10)
#define SHD_LINE(i)		(0x4c0 + (i) * 0x10)
#define SHD_OSD_FORMAT		0xd750	/* the other addresses have no 0xd000 */
#define SHD_OSD_ORDER		0xd754
#define SHD_OSD(i)		(0x760 + (i) * 0x10)
#define SHD_COEF_H(ch)		(0x800 + (ch) * 0x60)
#define SHD_COEF_W(ch)		(0x830 + (ch) * 0x60)

/* the same without the queue */
#define MSCA_REG(addr)		(0xd000 | (addr))

#define COEF_POINTS		8	/* positions between two pixels */
#define COEF_NUM		(COEF_POINTS * 2 + 1)
#define COEF_UNITY		2048
#define MSCA_STEP_MAX		27306	/* 14 fraction bits: 1.67 */

/* a function of the luma, on the line from (x0, y0) to (x1, y1), and the scaler's steps */
struct msca_scale_paras {
	u32 x0;
	u32 x1;
	u32 y0;
	u32 y1;
	u32 slope;
	u32 shift;
	u32 step_w;		/* 14 fraction bits */
	u32 step_h;
};

#define BOTH_SENSORS(...)	{ [0 ... TISP_SENSORS - 1] = __VA_ARGS__ }
#define MSCA_SCALE_PARAS BOTH_SENSORS({ \
	.x0 = 150, .x1 = 450, .y0 = 128, .y1 = 128, .shift = 8, \
	.step_w = 1 << 14, .step_h = 1 << 14, \
})

/* tuning parameters */
struct msca_scale_paras msca_ch0_scale_paras[TISP_SENSORS] = MSCA_SCALE_PARAS;
struct msca_scale_paras msca_ch1_scale_paras[TISP_SENSORS] = MSCA_SCALE_PARAS;
struct msca_scale_paras msca_ch2_scale_paras[TISP_SENSORS] = MSCA_SCALE_PARAS;
/* in place of the first four coefficients, if msca_ch_ctl_mode says so */
u16 msca_ch0_scale_ctl_h[TISP_SENSORS][4] = BOTH_SENSORS({ [0 ... 3] = 512 });
u16 msca_ch0_scale_ctl_w[TISP_SENSORS][4] = BOTH_SENSORS({ [0 ... 3] = 512 });
u16 msca_ch1_scale_ctl_h[TISP_SENSORS][4] = BOTH_SENSORS({ [0 ... 3] = 512 });
u16 msca_ch1_scale_ctl_w[TISP_SENSORS][4] = BOTH_SENSORS({ [0 ... 3] = 512 });
u16 msca_ch2_scale_ctl_h[TISP_SENSORS][4] = BOTH_SENSORS({ [0 ... 3] = 512 });
u16 msca_ch2_scale_ctl_w[TISP_SENSORS][4] = BOTH_SENSORS({ [0 ... 3] = 512 });
u8 msca_ch_work[TISP_SENSORS][TISP_CHANNEL_NUM] = BOTH_SENSORS({ 1, 1, 1 });
u8 msca_ch_out[TISP_SENSORS][TISP_CHANNEL_NUM][2] = BOTH_SENSORS({ { 1, 1 }, { 1, 0 }, { 0, 0 } });
u8 msca_ch_ctl_mode[TISP_SENSORS][TISP_CHANNEL_NUM][2];	/* vertical, horizontal */
u8 msca_ch_uv_type[TISP_SENSORS][TISP_CHANNEL_NUM];

/* the coefficients by the distance from the pixel: here for a step of 1 */
#define MSCA_COEF BOTH_SENSORS({ 2048, 1977, 1779, 1489, 1152, 803, 477, 202, \
				 0, -92, -130, -126, -98, -60, -27, -7, 0 })
s16 msca_ch0_lanczos_h[TISP_SENSORS][COEF_NUM] = MSCA_COEF, msca_ch0_lanczos_w[TISP_SENSORS][COEF_NUM] = MSCA_COEF;
s16 msca_ch1_lanczos_h[TISP_SENSORS][COEF_NUM] = MSCA_COEF, msca_ch1_lanczos_w[TISP_SENSORS][COEF_NUM] = MSCA_COEF;
s16 msca_ch2_lanczos_h[TISP_SENSORS][COEF_NUM] = MSCA_COEF, msca_ch2_lanczos_w[TISP_SENSORS][COEF_NUM] = MSCA_COEF;

struct tisp_msca_channel msca[TISP_SENSORS][TISP_CHANNEL_NUM];
struct tisp_mscaler mscaler[TISP_SENSORS];

/* the sensors' settings */
static struct tisp_msca_cfg *st_msca_chx_cfg[TISP_SENSORS];

/* the overlays written up to now: a bit per channel or picture, never cleared */
static u32 mask_en;
static u32 osd_en;
static u8 api_offset_flag;	/* new coefficients are not yet written */

/* the picture's size, of the sensor that was started last */
static u16 s_msca_width = 1920;
static u16 s_msca_height = 1080;

static const struct {
	struct msca_scale_paras *scale;
	const u16 (*ctl_h)[4];
	const u16 (*ctl_w)[4];
	s16 (*coef_h)[COEF_NUM];
	s16 (*coef_w)[COEF_NUM];
} msca_ch[TISP_CHANNEL_NUM] = {
	{ msca_ch0_scale_paras, msca_ch0_scale_ctl_h, msca_ch0_scale_ctl_w,
	  msca_ch0_lanczos_h, msca_ch0_lanczos_w },
	{ msca_ch1_scale_paras, msca_ch1_scale_ctl_h, msca_ch1_scale_ctl_w,
	  msca_ch1_lanczos_h, msca_ch1_lanczos_w },
	{ msca_ch2_scale_paras, msca_ch2_scale_ctl_h, msca_ch2_scale_ctl_w,
	  msca_ch2_lanczos_h, msca_ch2_lanczos_w },
};

static const struct tiz_param msca_param[] = {
	TIZ_PARAM(msca_ch0_scale_paras),
	TIZ_PARAM(msca_ch1_scale_paras),
	TIZ_PARAM(msca_ch2_scale_paras),
	TIZ_PARAM(msca_ch0_scale_ctl_h),
	TIZ_PARAM(msca_ch0_scale_ctl_w),
	TIZ_PARAM(msca_ch1_scale_ctl_h),
	TIZ_PARAM(msca_ch1_scale_ctl_w),
	TIZ_PARAM(msca_ch2_scale_ctl_h),
	TIZ_PARAM(msca_ch2_scale_ctl_w),
	TIZ_PARAM(msca_ch_work),
	TIZ_PARAM(msca_ch_out),
	TIZ_PARAM(msca_ch_ctl_mode),
	TIZ_PARAM(msca_ch_uv_type),
};

static const struct tiz_module msca_module = {
	.offset = offsetof(struct tisp_tuning, msca_ch0_scale_paras),
	.param = msca_param,
	.param_num = ARRAY_SIZE(msca_param),
};

/* Nothing is there before the sensor's tisp_msca_init(). */
struct tisp_msca_cfg *tisp_msca_get_cfg(int vi)
{
	return tisp_vi_valid(vi) ? st_msca_chx_cfg[vi] : NULL;
}

bool tisp_msca_is_ready(int vi)
{
	return tisp_msca_get_cfg(vi);
}

/* a channel's settings, NULL if they are not there */
static struct tisp_msca_ch_cfg *msca_ch_cfg(int vi, u8 ch)
{
	struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);

	return cfg && ch < TISP_CHANNEL_NUM ? &cfg->ch[ch] : NULL;
}

/* ---- coefficients ---- */

/*
 * Each output pixel is made of four pixels, at -1, 0, 1 and 2, for "n" positions
 * between 0 and 1.  Scale the coefficients of each position so that their sum
 * is 1.0 (11 fraction bits).
 */
void tisp_msca_normalized(int n, int unused, s16 *coef)
{
	/* what gets the rounding errors, if the sum is too small and if it is too large */
	static const int order[2][4] = { { 1, 2, 0, 3 }, { 3, 0, 2, 1 } };
	const int pos[4] = { -n, 0, n, 2 * n };
	int norm[COEF_NUM] = { 0 };
	int v[4];
	int i, k, c, sum, err;

	for (i = 0; i < n; i++) {
		sum = 0;
		for (k = 0; k < 4; k++)
			sum += coef[abs(pos[k] - i)];

		err = -COEF_UNITY;
		for (k = 0; k < 4; k++) {
			c = coef[abs(pos[k] - i)];
			v[k] = (c * COEF_UNITY + (c < 0 ? -(sum / 2) : sum / 2)) / sum;
			err += v[k];
		}
		for (k = 0; k < abs(err); k++)
			v[order[err > 0][k]] += err < 0 ? 1 : -1;

		for (k = 0; k < 4; k++)
			norm[abs(pos[k] - i)] = v[k];
	}

	for (i = 0; i < n; i++) {
		sum = 0;
		for (k = 0; k < 4; k++)
			sum += norm[abs(pos[k] - i)];
		/* position 0 has the coefficient at distance 1 twice */
		if (sum != COEF_UNITY && (i || abs(sum - COEF_UNITY) != 1))
			isp_printf(ISP_INFO_LEVEL, "=== error : data_sum = %d; === \n", sum);
	}

	for (i = 0; i <= 2 * n; i++)
		coef[i] = norm[i];
}

/*
 * The scaler's kernel, a windowed sin(x) / x, at n + 1 distances: the farther apart
 * the larger the step.
 */
void tisp_sin(u32 step, u32 n, s16 *out)
{
	/* spaced by 1024 */
	static const s16 kernel[257] = {
		1535, 1534, 1532, 1528, 1523, 1516, 1507, 1497, 1486, 1473, 1459, 1444, 1427, 1409, 1389, 1369,
		1347, 1324, 1300, 1274, 1248, 1221, 1194, 1165, 1135, 1105, 1074, 1043, 1011, 979, 946, 913,
		880, 847, 813, 779, 745, 711, 678, 645, 612, 579, 546, 514, 483, 452, 421, 391,
		361, 332, 304, 277, 251, 225, 200, 175, 152, 130, 109, 89, 69, 50, 32, 16,
		0, -15, -29, -41, -53, -64, -75, -84, -92, -99, -106, -112, -117, -121, -125, -128,
		-130, -131, -132, -132, -132, -131, -130, -128, -126, -124, -121, -118, -114, -110, -106, -102,
		-98, -94, -89, -84, -79, -75, -70, -65, -60, -55, -51, -47, -43, -39, -35, -31,
		-27, -24, -21, -18, -15, -12, -10, -8, -7, -5, -4, -3, -2, -1, 0, 0,
		0, 0, 0, 0, -1, -2, -3, -4, -5, -7, -8, -9, -10, -12, -14, -16,
		-17, -19, -20, -22, -23, -25, -26, -27, -28, -30, -31, -32, -33, -34, -34, -35,
		-35, -36, -36, -36, -36, -36, -36, -36, -35, -34, -33, -33, -32, -31, -29, -28,
		-27, -26, -24, -23, -21, -20, -18, -16, -14, -13, -11, -9, -7, -5, -3, -1,
		0, 2, 3, 5, 6, 8, 9, 11, 12, 13, 14, 15, 16, 17, 18, 19,
		19, 20, 20, 21, 21, 21, 21, 21, 21, 21, 21, 21, 20, 20, 19, 19,
		18, 18, 17, 16, 15, 15, 14, 13, 12, 12, 11, 10, 9, 8, 7, 6,
		6, 6, 5, 4, 3, 2, 2, 2, 2, 2, 1, 0, 0, 0, 0, 0,
		0,
	};
	u32 i;
	s32 x, frac, v;

	for (i = 0; i <= n; i++) {
		x = i * (step * 8 / n);
		frac = x % 1024;
		v = kernel[x / 1024 + 1] * frac + kernel[x / 1024] * (1024 - frac);
		out[i] = (v >> 10) + ((v >> 9) & 1);
	}
}

/* the slope with the most fraction bits, up to 8, that fits, and the steps */
int tisp_msca_para_calc(int vi, u8 ch)
{
	const struct tisp_msca_ch_cfg *par = msca_ch_cfg(vi, ch);
	struct msca_scale_paras *s;
	u32 slope, shift, dy;
	u16 dx;

	if (!par)
		return 0;

	s = &msca_ch[ch].scale[vi];
	dx = s->x1 - s->x0;
	for (shift = 8; shift; shift--) {
		slope = 0;
		if (dx) {
			dy = (s->y1 - s->y0) << shift;
			slope = (s->y1 < s->y0 ? dy - (dx >> 1) : dy + (dx >> 1)) / dx;
		}
		if (slope + 128 <= 256)
			break;
	}
	if (!shift) {
		shift = 8;
		slope = 0;
	}

	s->slope = slope;
	s->shift = shift;
	/* a channel that was never used has no size */
	if (par->width && par->height) {
		s->step_w = (par->fcrop_width << 14) / par->width;
		s->step_h = (par->fcrop_height << 14) / par->height;
	}

	return 0;
}

static void msca_write_level(int vi, u8 ch)
{
	const struct msca_scale_paras *s = &msca_ch[ch].scale[vi];

	system_reg_write(MSCA_CH(ch) + MSCA_CH_LEVEL_X, (s->x1 & 0x3ff) << 16 | (s->x0 & 0x3ff));
	system_reg_write(MSCA_CH(ch) + MSCA_CH_LEVEL_Y, s->shift << 28 | (s->slope & 0x1ff) << 16 |
			 (s->y1 & 0xff) << 8 | (s->y0 & 0xff));
}

/* the coefficients for a channel's steps */
void tisp_msca_curve_calc(int vi, u8 ch)
{
	const struct tisp_msca_ch_cfg *par = msca_ch_cfg(vi, ch);
	u32 step_h, step_w;

	if (par) {
		if (!par->fcrop_width || !par->fcrop_height)	/* never used */
			return;
		step_w = (par->width << 14) / par->fcrop_width;
		step_h = (par->height << 14) / par->fcrop_height;
		if (step_h > MSCA_STEP_MAX) {
			isp_printf(ISP_WARNING_LEVEL, "[ISP Err]: the output height of is out of range! \n");
			step_h = MSCA_STEP_MAX;
		}
		if (step_w > MSCA_STEP_MAX) {
			isp_printf(ISP_WARNING_LEVEL, "[ISP Err]: the output width of is out of range! \n");
			step_w = MSCA_STEP_MAX;
		}
		tisp_sin(step_w, COEF_NUM - 1, msca_ch[ch].coef_w[vi]);
		tisp_msca_normalized(COEF_POINTS, COEF_NUM - 1, msca_ch[ch].coef_w[vi]);
		tisp_sin(step_h, COEF_NUM - 1, msca_ch[ch].coef_h[vi]);
		tisp_msca_normalized(COEF_POINTS, COEF_NUM - 1, msca_ch[ch].coef_h[vi]);
	}
	api_offset_flag = 1;
}

static void shd_write(u32 addr, u32 value)
{
	system_reg_write(MSCA_SHD_DATA, value);
	system_reg_write(MSCA_SHD_DATA, addr);
}

static void msca_write_coef(u32 addr, const s16 *coef, const u16 *ctl)
{
	const u16 *c;
	int i;

	for (i = 0; i < COEF_NUM - 1; i += 2) {
		c = ctl && i < 4 ? &ctl[i] : (const u16 *)&coef[i];
		shd_write(addr + i * 2, (c[1] & 0x1fff) << 16 | (c[0] & 0x1fff));
	}
	shd_write(addr + i * 2, coef[i] & 0x1fff);
}

/* adds the number of writes to *count */
void tisp_msca_ch_curve_write(int vi, u16 *count)
{
	const struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	int ch;

	for (ch = 0; cfg && ch < TISP_CHANNEL_NUM; ch++) {
		if (cfg->enable[ch] != 1)
			continue;
		msca_write_coef(SHD_COEF_H(ch), msca_ch[ch].coef_h[vi],
				msca_ch_ctl_mode[vi][ch][0] == 1 ? msca_ch[ch].ctl_h[vi] : NULL);
		msca_write_coef(SHD_COEF_W(ch), msca_ch[ch].coef_w[vi],
				msca_ch_ctl_mode[vi][ch][1] == 1 ? msca_ch[ch].ctl_w[vi] : NULL);
		*count += (COEF_NUM + 1) / 2 * 2;
	}
	api_offset_flag = 0;
}

static void shd_start(u16 count)
{
	system_reg_write(MSCA_SHD_CTRL, 0x1010102);
	system_reg_write(MSCA_SHD_DMA, (count - 1) * 16 | 1);
}

void tisp_msca_ch_curve_write_ctrl(int vi)
{
	u32 dma = system_reg_read(MSCA_SHD_DMA);
	u32 state = system_reg_read(MSCA_SHD_STATE);
	u16 count = 0;

	if ((dma & 2) || state >> 1) {
		isp_printf(ISP_WARNING_LEVEL,
			   "[Tzn Msca Err] : SHD dma is busy, write reg value is err\n");
		return;
	}
	tisp_msca_ch_curve_write(vi, &count);
	if (count) {
		system_reg_write(MSCA_SHD_CTRL, 0x101);
		shd_start(count);
	}
}

/* ---- channels ---- */

void tisp_msca_init_chx_cfg(int vi, u8 ch)
{
	struct tisp_msca_ch_cfg *par = msca_ch_cfg(vi, ch);
	u32 reg = MSCA_CH(ch);

	if (!par)
		return;
	system_reg_write(reg + MSCA_CH_FCROP_POS, par->fcrop_x << 16 | par->fcrop_y);
	system_reg_write(reg + MSCA_CH_OUT_SIZE, par->width << 16 | par->height);

	if (par->crop_x + par->crop_width > par->width)
		par->crop_width = par->width - par->crop_x;
	if (par->crop_y + par->crop_height > par->height)
		par->crop_height = par->height - par->crop_y;
	system_reg_write(reg + MSCA_CH_CROP_POS,
			 (par->crop_x & 0x1fff) << 16 | (par->crop_y & 0xfff));
	system_reg_write(reg + MSCA_CH_CROP_SIZE,
			 (par->crop_width & 0x1fff) << 16 | (par->crop_height & 0xfff));

	msca_write_level(vi, ch);
	system_reg_write(reg + MSCA_CH_STEP_W, msca_ch[ch].scale[vi].step_w & 0x7ffff);
	system_reg_write(reg + MSCA_CH_STEP_H, msca_ch[ch].scale[vi].step_h & 0x7ffff);
	system_reg_write(reg + MSCA_CH_OUT,
			 (msca_ch_out[vi][ch][1] & 1) << 6 | (msca_ch_out[vi][ch][0] & 3));
	system_reg_write(reg + MSCA_CH_OUT, 0);
}

/* the settings that the channels share a register for */
void tisp_msca_scaling_algorithm(int vi)
{
	u32 uv = 7, mode = 0;
	int ch;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)
		uv |= (msca_ch_uv_type[vi][ch] & 1) << (12 + ch);
	system_reg_write(MSCA_FORMAT, uv | system_reg_read(MSCA_FORMAT));

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)
		mode |= (msca_ch_ctl_mode[vi][ch][0] & 1) << ch |
			(msca_ch_ctl_mode[vi][ch][1] & 1) << (4 + ch);
	system_reg_write(MSCA_CTL_MODE, mode);
}

/* the part of the picture that the sensor's channels are made of: all of them share it */
int tisp_msca_write_reg(int vi)
{
	const struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	u16 left = 0xffff, top = 0xffff, right = 0, bottom = 0;
	int ch;

	if (!cfg)
		return 0;
	/*
	 * Up to the end of each channel's part.  The original added the sizes to the
	 * smallest start: too little if the starts are not the same.
	 */
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		const struct tisp_msca_ch_cfg *par = &cfg->ch[ch];

		if (!cfg->enable[ch])
			continue;
		left = min_t(u16, left, par->fcrop_x);
		top = min_t(u16, top, par->fcrop_y);
		right = max_t(u16, right, par->fcrop_x + par->fcrop_width);
		bottom = max_t(u16, bottom, par->fcrop_y + par->fcrop_height);
	}
	if (!cfg->enable[0] && !cfg->enable[1] && !cfg->enable[2]) {
		left = 0;
		top = 0;
		right = s_msca_width;
		bottom = s_msca_height;
	}

	system_reg_write(MSCA_FCROP_POS, (left & 0x1fff) << 16 | (top & 0xfff));
	system_reg_write(MSCA_FCROP_SIZE,
			 ((right - left) & 0x1fff) << 16 | ((bottom - top) & 0xfff));
	tisp_msca_scaling_algorithm(vi);
	system_reg_write(MSCA_UPDATE, 1);

	return 0;
}

void tisp_msca_chx_cfg_load(int vi, u8 ch)
{
	const struct tisp_msca_ch_cfg *par = msca_ch_cfg(vi, ch);
	u32 stride;

	if (!par)
		return;
	tisp_msca_para_calc(vi, ch);
	tisp_msca_curve_calc(vi, ch);
	tisp_msca_ch_curve_write_ctrl(vi);
	tisp_msca_init_chx_cfg(vi, ch);
	tisp_msca_write_reg(vi);

	/* in direct mode the encoder has its own line buffer */
	stride = ch == 0 && direct_mode > 0 ? 4096 : par->crop_width;
	system_reg_write(MSCA_CH(ch) + MSCA_CH_Y_STRIDE, stride);
	system_reg_write(MSCA_CH(ch) + MSCA_CH_UV_STRIDE, stride);
}

int tisp_msca_params_refresh(u8 vi)
{
	tiz_param_load(&msca_module, vi, TIZ_LOAD_ALL);

	return 0;
}

int tisp_msca_init(int vi, u16 width, u16 height)
{
	struct tisp_msca_cfg *cfg = private_kmalloc(sizeof(*cfg), GFP_KERNEL);

	/* the tuning tool knows these */
	BUILD_BUG_ON(sizeof(struct tisp_msca_channel) != 0x18);
	BUILD_BUG_ON(sizeof(struct tisp_msca_ch_cfg) != 0x17c);
	BUILD_BUG_ON(sizeof(struct tisp_msca_cfg) != TISP_API_BUF_SIZE);

	if (!cfg) {
		isp_printf(ISP_ERROR_LEVEL, "[%s:%d]: Kmalloc error!!!\n", __func__, __LINE__);
		return -ENOMEM;		/* the original went on */
	}
	memset(cfg, 0, sizeof(*cfg));
	s_msca_width = width;
	s_msca_height = height;
	tisp_msca_params_refresh(vi);
	st_msca_chx_cfg[vi] = cfg;
	system_reg_write(MSCA_FCROP_POS, 0);
	/* the other way round than in tisp_msca_write_reg(), which follows before any picture */
	system_reg_write(MSCA_FCROP_SIZE, (height & 0x1fff) << 16 | (width & 0xfff));
	/* the first sensor's, whatever vi */
	tisp_msca_chx_en(0, 0);
	tisp_msca_chx_en(1, 0);
	tisp_msca_chx_en(2, 0);
	system_reg_write(0x33c, 0x20230219);

	return 0;
}

void tisp_msca_deinit(u8 vi)
{
	struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);

	if (cfg) {
		st_msca_chx_cfg[vi] = NULL;
		private_kfree(cfg);
	}
}

/* the tuning parameters, for the channels that run */
void tisp_msca_params_update(int vi)
{
	const struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	int ch;

	if (!cfg)
		return;
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		if (cfg->enable[ch] != 1)
			continue;
		tisp_msca_para_calc(vi, ch);
		msca_write_level(vi, ch);
	}
	tisp_msca_ch_curve_write_ctrl(vi);
	tisp_msca_scaling_algorithm(vi);
	system_reg_write(MSCA_UPDATE, 1);
}

/* before each picture of the sensor */
void tisp_msca_set_all_reg_cfg(u8 vi)
{
	tisp_msca_params_update(vi);
	tisp_msca_init_chx_cfg(vi, 0);
	tisp_msca_init_chx_cfg(vi, 1);
	tisp_msca_init_chx_cfg(vi, 2);
	system_reg_write(MSCA_UPDATE, 1);
}

void tisp_msca_api_get_crop_info(u8 vi, struct tisp_autozoom *zoom)
{
	const struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	int ch;

	for (ch = 0; cfg && ch < TISP_CHANNEL_NUM; ch++) {
		const struct tisp_msca_ch_cfg *par = &cfg->ch[ch];

		/* not crop_enable, where it is set */
		zoom->scaler_enable[ch] = par->crop_enable;
		zoom->crop_x[ch] = par->crop_x;
		zoom->crop_y[ch] = par->crop_y;
		zoom->crop_width[ch] = par->crop_width;
		zoom->crop_height[ch] = par->crop_height;
		zoom->scaler_width[ch] = par->width;
		zoom->scaler_height[ch] = par->height;
	}
}

/* another crop while the channel runs; not enabled: back to the channel's own size */
void tisp_msca_crop_api(u8 vi, u8 ch, const struct tisp_msca_channel *crop)
{
	struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	struct tisp_msca_ch_cfg *par = msca_ch_cfg(vi, ch);

	if (!par)
		return;
	if (crop->enable == 1) {
		par->crop_x = crop->crop_x;
		par->crop_y = crop->crop_y;
		par->crop_width = crop->crop_width;
		par->crop_height = crop->crop_height;
		par->width = crop->width;
		par->height = crop->height;
	} else {
		par->crop_x = 0;
		par->crop_y = 0;
		par->crop_width = cfg->width[ch];
		par->crop_height = cfg->height[ch];
		par->width = cfg->width[ch];
		par->height = cfg->height[ch];
	}
	par->crop_enable = crop->enable;
	tisp_msca_para_calc(vi, ch);
	tisp_msca_curve_calc(vi, ch);
	system_reg_write(MSCA_UPDATE, 1);
}

/* the hardware takes the parameters over before the sensor's next picture */
int tisp_msca_param_array_get(u8 vi, void *buf, int *size)
{
	return tiz_param_get(&msca_module, vi, buf, size);
}

int tisp_msca_param_array_set(u8 vi, void *buf)
{
	tiz_param_set(&msca_module, vi, buf);

	return 0;
}

void tisp_msca_addr_fifo_write(u8 ch, u32 y, u32 uv)
{
	system_reg_write(MSCA_CH(ch) + MSCA_CH_Y_ADDR, y);
	system_reg_write(MSCA_CH(ch) + MSCA_CH_UV_ADDR, uv);
}

/* the picture that is ready */
void tisp_msca_addr_fifo_read(u8 ch, u32 *y, u32 *uv)
{
	*y = system_reg_read(MSCA_CH(ch) + MSCA_CH_Y_ADDR_DONE) & ~7;
	*uv = system_reg_read(MSCA_CH(ch) + MSCA_CH_UV_ADDR_DONE) & ~7;
}

/* the hardware has no infrared channel */
void tisp_msca_ir_init(void)
{
}

void tisp_msca_addr_ir_fifo_read(void)
{
}

void tisp_msca_addr_ir_fifo_write(void)
{
}

/* ---- the interface to the frame channels ---- */

void tisp_msca_chx_en(u8 channel, u8 enable)
{
	struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(channel / TISP_CHANNEL_NUM);
	u32 value = system_reg_read(MSCA_CH_ENABLE);

	/*
	 * XXX the second sensor's channels have no registers of their own: these are
	 * channel 1's masks, which are written again before each picture
	 */
	system_reg_write(MSCA_CH(channel) + MSCA_CH_Y_CLEAR, enable != 1);
	system_reg_write(MSCA_CH(channel) + MSCA_CH_UV_CLEAR, enable != 1);
	if (enable == 1)
		value |= 1 << channel;
	else
		value &= ~(1 << channel);
	system_reg_write(MSCA_CH_ENABLE, value);
	if (cfg)		/* was not checked */
		cfg->enable[channel % TISP_CHANNEL_NUM] = enable;
	system_reg_write(MSCA_UPDATE, 1);
}

void tisp_msca_channel_start(int channel)
{
	tisp_msca_chx_cfg_load(channel / TISP_CHANNEL_NUM, channel % TISP_CHANNEL_NUM);
}

int tisp_msca_channel_attr_set(int channel, const struct tisp_channel_attr *attr)
{
	int vi = channel / TISP_CHANNEL_NUM, ch = channel % TISP_CHANNEL_NUM;
	struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	struct tisp_msca_ch_cfg *par = msca_ch_cfg(vi, ch);

	if (!par)			/* was not checked */
		return -EINVAL;
	if (attr->fcrop_enable == 1) {
		par->fcrop_x = attr->fcrop_x;
		par->fcrop_y = attr->fcrop_y;
		par->fcrop_width = attr->fcrop_width;
		par->fcrop_height = attr->fcrop_height;
	} else {
		par->fcrop_x = 0;
		par->fcrop_y = 0;
		par->fcrop_width = tisp_par_info.sensor[vi].width;
		par->fcrop_height = tisp_par_info.sensor[vi].height;
	}

	par->width = attr->scaler_enable ? attr->scaler_width : par->fcrop_width;
	par->height = attr->scaler_enable ? attr->scaler_height : par->fcrop_height;

	if (attr->crop_enable) {
		par->crop_x = attr->crop_x;
		par->crop_y = attr->crop_y;
		/* not the crop's size; tisp_msca_init_chx_cfg() cuts it at the picture's end */
		par->crop_width = attr->scaler_width;
		par->crop_height = attr->scaler_height;
	} else {
		par->crop_x = 0;
		par->crop_y = 0;
		par->crop_width = par->width;
		par->crop_height = par->height;
	}

	par->reserved0[0] = 0;
	par->reserved0[1] = 0;
	cfg->width[ch] = par->crop_width;
	cfg->height[ch] = par->crop_height;

	return 0;
}

int tisp_channel_main_stop(u8 vi, int channel)
{
	if (tisp_vi_valid(vi) && channel >= 0 && channel < TISP_CHANNEL_NUM)	/* was not checked */
		mscaler[vi].ch[channel].enable = 0;

	return 0;
}

/* ---- overlays through the queue ---- */

int tisp_msca_api_set_osd(int vi, u16 *count, struct tisp_msca_omi *omi)
{
	const struct tisp_msca_osd *osd;
	int i;

	shd_write(SHD_OSD_ORDER, omi->osd_order);	/* not counted */

	for (i = 0; i < MSCA_OSD_NUM; i++) {
		if (!(omi->osd_changed >> i & 1))
			continue;
		omi->osd_changed &= ~(1 << i);
		osd = &omi->osd[i];
		shd_write(SHD_OSD(i), osd->left << 16 | osd->top);
		shd_write(SHD_OSD(i) + 4, osd->width << 16 | osd->height);
		shd_write(SHD_OSD(i) + 8, osd->paddr);
		shd_write(SHD_OSD(i) + 12, osd->stride);
		osd_en |= osd->enable << i;
		*count += 4;
	}

	shd_write(SHD_OSD_ENABLE, osd_en);
	*count += 1;
	shd_write(SHD_OSD_FORMAT, omi->osd_pixel_alpha_disable << 8 | 0x70 | omi->osd_format);
	*count += 1;

	return 0;
}

/* mask_changed has 8 bits only: channel 2's masks don't get to the hardware */
int tisp_msca_api_set_mask(int vi, u16 *count, struct tisp_msca_omi *omi)
{
	const struct tisp_msca_mask *mask;
	int ch, i, bit;
	u8 enable;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		enable = 0;
		for (i = 0; i < MSCA_MASK_NUM; i++) {
			mask = &omi->mask[ch][i];
			enable |= mask->enable;
			bit = ch * MSCA_MASK_NUM + i;
			if (!(omi->mask_changed >> bit & 1))
				continue;
			omi->mask_changed &= ~(1 << bit);
			shd_write(SHD_MASK(ch, i), mask->left << 16 | mask->top);
			shd_write(SHD_MASK(ch, i) + 8, mask->colour);
			shd_write(SHD_MASK(ch, i) + 4,
				  mask->enable ? mask->width << 16 | mask->height : 0);
			*count += 3;
		}
		mask_en |= enable << ch;
		shd_write(SHD_MASK_ENABLE, mask_en);
		*count += 1;
	}

	return 0;
}

/*
 * A line from (x0, y0) to (x1, y1): horizontal and vertical ones are frames of no
 * width or height; the others are given by the box around, the direction and the
 * slope, below 1.  Returns false if there is no such line.
 */
static bool msca_line_regs(const struct tisp_msca_line *l, int i, u32 *pos, u32 *size, u32 *ctrl)
{
	enum { DOWN = 0, UP = 1, FLAT_DOWN = 2, FLAT_UP = 3 };
	bool swapped = l->x1 < l->x0;
	u16 x = swapped ? l->x1 : l->x0;
	u16 y = swapped ? l->y1 : l->y0;
	s16 dx = swapped ? l->x0 - l->x1 : l->x1 - l->x0;
	s16 dy = swapped ? l->y0 - l->y1 : l->y1 - l->y0;
	u32 dir = DOWN;
	u16 slope = 0;

	*pos = x << 16 | y;
	*ctrl = l->width << 8 | l->enable;

	if (!dx || !dy) {
		dy = abs(dy);
		*size = (dx ? : l->alpha) << 16 | (dy ? : l->alpha);
		return true;
	}

	if (l->enable) {
		/* only the first ones can be inclined */
		if (i >= 8) {
			isp_printf(ISP_WARNING_LEVEL, "[Tzn Msca Warn] : line %d not use line\n", i);
			return false;
		}
		if (dy < 0) {
			dy = -dy;
			dir = UP;
		}
		if (dx < dy) {
			dir |= FLAT_DOWN;
			slope = (dx << 8) / dy;
		} else {
			slope = (dy << 8) / dx;
		}
	}
	*size = dx << 16 | dy;
	*ctrl |= TISP_DRAW_LINE << 4 | (dir << 9 | slope) << 16;

	return true;
}

/* what to write for line i; returns false for nothing */
static bool msca_draw_regs(const struct tisp_msca_line *l, int i, u32 *reg)
{
	reg[2] = l->alpha << 24 | (l->colour & 0xffffff);

	switch (l->type) {
	case TISP_DRAW_FRAME:
	case TISP_DRAW_CORNERS:
		reg[0] = l->x0 << 16 | l->y0;
		reg[1] = l->x1 << 16 | l->y1;
		reg[3] = l->type << 4 | l->width << 8 | l->enable;
		if (l->type == TISP_DRAW_CORNERS)
			reg[3] |= l->corner << 16;
		return true;
	case TISP_DRAW_LINE:
		return msca_line_regs(l, i, &reg[0], &reg[1], &reg[3]);
	default:
		return false;
	}
}

/* line_changed has 8 bits only: the lines from 8 on don't get to the hardware */
int tisp_msca_api_set_line(int vi, u16 *count, struct tisp_msca_omi *omi)
{
	u32 reg[4];
	int i, k;

	for (i = 0; i < MSCA_LINE_NUM; i++) {
		if (!(omi->line_changed >> i & 1))
			continue;
		omi->line_changed &= ~(1 << i);
		if (!msca_draw_regs(&omi->line[i], i, reg))
			continue;
		for (k = 0; k < 4; k++)
			shd_write(SHD_LINE(i) + k * 4, reg[k]);
		*count += 4;
	}

	return 0;
}

/* write the overlays that have changed */
int tisp_msca_set_omi_api(int vi, struct tisp_mscaler *m)
{
	u16 count = 0;

	if (system_reg_read(MSCA_SHD_DMA) & 2) {
		isp_printf(ISP_WARNING_LEVEL,
			   "[Tzn Msca Err] : SHD dma is busy, write reg value is err\n");
		return 0;
	}
	system_reg_write(MSCA_SHD_CTRL, 0x101);
	if (m->omi.osd_changed)
		tisp_msca_api_set_osd(vi, &count, &m->omi);
	if (m->omi.mask_changed)
		tisp_msca_api_set_mask(vi, &count, &m->omi);
	if (m->omi.line_changed)
		tisp_msca_api_set_line(vi, &count, &m->omi);
	isp_printf(ISP_INFO_LEVEL, "----------->> api_offset_flag:%d <<----------\n",
		   api_offset_flag);
	shd_start(count);

	return 0;
}

/* called at the end of a frame; nothing changes anything here */
void tisp_msca_Shd_ctrl(int vi)
{
	struct tisp_mscaler *m = &mscaler[0];	/* whatever vi */

	if (m->omi.osd_changed || m->omi.mask_changed || m->omi.line_changed)
		tisp_msca_set_omi_api(vi, m);
}

/* ---- mirror, flip and overlays, written before each picture of the sensor ---- */

int tisp_msca_api_set_mirr_flip(int vi, const struct tisp_mscaler *m)
{
	struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	int ch;

	for (ch = 0; cfg && ch < TISP_CHANNEL_NUM; ch++) {
		cfg->ch[ch].mirror = m->ch[ch].mirror;
		cfg->ch[ch].flip = m->ch[ch].flip;
	}

	return 0;
}

void tisp_msca_api_set_func_mirr_flip(u8 vi)
{
	const struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	u32 v = 0;
	int ch;

	if (!cfg)
		return;
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)
		v |= cfg->ch[ch].mirror << ch | cfg->ch[ch].flip << (3 + ch);

	system_reg_write(MSCA_FORMAT,
			 (system_reg_read(MSCA_FORMAT) & 0xc00001ff) | v << 24 | v << 16);
	system_reg_write(MSCA_UPDATE, 1);
}

void tisp_msca_api_set_func_mask(u8 vi)
{
	const struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	const struct tisp_msca_mask *mask;
	u32 enabled = 0;		/* was not initialised */
	int ch, i;
	u8 enable;

	for (ch = 0; cfg && ch < TISP_CHANNEL_NUM; ch++) {
		enable = 0;
		for (i = 0; i < MSCA_MASK_NUM; i++) {
			mask = &cfg->ch[ch].mask[i];
			enable |= mask->enable;
			system_reg_write(MSCA_REG(SHD_MASK(ch, i)), mask->left << 16 | mask->top);
			system_reg_write(MSCA_REG(SHD_MASK(ch, i) + 8), mask->colour);
			system_reg_write(MSCA_REG(SHD_MASK(ch, i) + 4),
					 mask->enable ? mask->width << 16 | mask->height : 0);
		}
		enabled |= enable << ch;
		system_reg_write(MSCA_REG(SHD_MASK_ENABLE), enabled);
	}
}

void tisp_msca_api_set_func_line(u8 vi)
{
	const struct tisp_msca_cfg *cfg = tisp_msca_get_cfg(vi);
	u32 reg[4];
	int i, k;

	for (i = 0; cfg && i < MSCA_LINE_CFG_NUM; i++) {
		if (!msca_draw_regs(&cfg->ch[0].line[i], i, reg))
			continue;
		for (k = 0; k < 4; k++)
			system_reg_write(MSCA_REG(SHD_LINE(i) + k * 4), reg[k]);
	}
}

/* osd_en: a picture that one sensor has is on for the other too, with that one's size */
void tisp_msca_api_set_func_osd(u8 vi)
{
	const struct tisp_msca_ch_cfg *cfg = msca_ch_cfg(vi, 0);
	const struct tisp_msca_osd *osd;
	u32 reg = MSCA_REG(SHD_OSD(0));
	int i;

	if (!cfg)
		return;
	system_reg_write(SHD_OSD_ORDER, cfg->osd_order);
	for (i = 0; i < MSCA_OSD_NUM; i++, reg += 16) {
		osd = &cfg->osd[i];
		system_reg_write(reg, osd->left << 16 | osd->top);
		system_reg_write(reg + 4, osd->width << 16 | osd->height);
		system_reg_write(reg + 8, osd->paddr);
		system_reg_write(reg + 12, osd->stride);
		osd_en |= osd->enable << i;
	}
	system_reg_write(MSCA_REG(SHD_OSD_ENABLE), osd_en);
	system_reg_write(SHD_OSD_FORMAT, cfg->osd_pixel_alpha_disable << 8 | 0x70 | cfg->osd_format);
}

void tisp_msca_api_set_all_reg_cfg(u8 vi)
{
	tisp_msca_api_set_func_mirr_flip(vi);
	tisp_msca_api_set_func_mask(vi);
	tisp_msca_api_set_func_line(vi);
	tisp_msca_api_set_func_osd(vi);
}

/* ---- the overlays' settings in the user's form ---- */

/* the mask with the user's numbers, which were not checked */
static struct tisp_msca_mask *msca_get_mask(u8 vi, const struct tisp_mask_block *mask)
{
	struct tisp_msca_ch_cfg *cfg = msca_ch_cfg(vi, mask->channel);

	return cfg && mask->index < MSCA_MASK_NUM ? &cfg->mask[mask->index] : NULL;
}

/* the mask of mask->channel and mask->index; doesn't tell that it is enabled */
int tisp_msca_api_get_mask_out_cfg(u8 vi, struct tisp_mask_block *mask)
{
	const struct tisp_msca_mask *m = msca_get_mask(vi, mask);

	if (!m)
		return -EINVAL;

	mask->enable = 0;
	if (m->enable == 1) {
		mask->top = m->top;
		mask->left = m->left;
		mask->width = m->width;
		mask->height = m->height;
		mask->colour[0] = m->colour >> 16;
		mask->colour[1] = m->colour >> 8;
		mask->colour[2] = m->colour;
	} else {
		mask->top = 0;
		mask->left = 0;
		mask->width = 0;
		mask->height = 0;
		memset(mask->colour, 0, sizeof(mask->colour));
	}

	return 0;
}

int tisp_msca_api_set_mask_out_cfg(u8 vi, const struct tisp_mask_block *mask)
{
	struct tisp_msca_mask *m = msca_get_mask(vi, mask);

	if (!m)
		return -EINVAL;

	if (mask->enable == 1) {
		m->enable = 1;
		m->top = mask->top;
		m->left = mask->left;
		m->width = mask->width;
		m->height = mask->height;
		m->colour = mask->colour[0] << 16 | mask->colour[1] << 8 | mask->colour[2];
	} else {
		m->enable = 0;
	}

	return 0;
}

/* the line with the user's number, which was not checked */
static struct tisp_msca_line *msca_get_line(u8 vi, const struct tisp_draw_block *draw)
{
	struct tisp_msca_ch_cfg *cfg = msca_ch_cfg(vi, 0);

	return cfg && draw->index < MSCA_LINE_CFG_NUM ? &cfg->line[draw->index] : NULL;
}

/* colour[1] gets the last byte of the colour, colour[2] none */
int tisp_msca_api_get_line_out_cfg(u8 vi, struct tisp_draw_block *draw)
{
	const struct tisp_msca_line *l = msca_get_line(vi, draw);

	if (!l)
		return -EINVAL;

	draw->type = l->type;
	if (draw->type > TISP_DRAW_LINE)
		return 0;

	draw->enable = l->enable;
	draw->left = l->x0;
	draw->top = l->y0;
	draw->width = l->x1;
	draw->height = l->y1;
	draw->alpha = l->alpha;
	draw->line_width = l->width;
	if (draw->type == TISP_DRAW_CORNERS)
		draw->corner = l->corner;
	draw->colour[0] = l->colour >> 16;
	draw->colour[1] = l->colour;

	return 0;
}

int tisp_msca_api_set_line_out_cfg(u8 vi, const struct tisp_draw_block *draw)
{
	struct tisp_msca_line *l = msca_get_line(vi, draw);

	if (!l)
		return -EINVAL;

	l->type = draw->type;
	if (draw->type <= TISP_DRAW_LINE) {
		l->enable = draw->enable;
		l->x0 = draw->left;
		l->y0 = draw->top;
		l->x1 = draw->width;
		l->y1 = draw->height;
		l->colour = draw->colour[0] << 16 | draw->colour[1] << 8 | draw->colour[2];
		l->alpha = draw->alpha;
		l->width = draw->line_width;
		if (draw->type == TISP_DRAW_CORNERS)
			l->corner = draw->corner;
	}

	return 0;
}

void tisp_msca_api_get_osd_out_cfg(void)
{
}

int tisp_msca_api_set_osd_out_cfg(u8 vi, const struct tisp_osd_block *block)
{
	struct tisp_msca_ch_cfg *cfg = msca_ch_cfg(vi, 0);
	struct tisp_msca_osd *osd;

	if (!cfg || block->index >= MSCA_OSD_NUM)
		return -EINVAL;		/* was not checked */
	if (block->enable == 1 && block->width < 2)
		return -EINVAL;		/* nothing is left of it, see below */

	osd = &cfg->osd[block->index];
	if (block->enable == 1) {
		/* the last picture's size, not the new one's */
		if (osd->width > cfg->crop_width || osd->height > cfg->crop_height) {
			isp_printf(ISP_WARNING_LEVEL,
				   "ISP: The width or height of the image (block:%d) exceeds the original image!\n",
				   block->index);
			return 0;
		}
		if (block->left + block->width > cfg->crop_width ||
		    block->top + block->height > cfg->crop_height) {
			isp_printf(ISP_WARNING_LEVEL,
				   "----->> left:%d, top:%d, width:%d, height:%d, crop_w:%d. crop_h:%d <<-----\n",
				   block->left, block->top, block->width, block->height,
				   cfg->crop_width, cfg->crop_height);
			isp_printf(ISP_ERROR_LEVEL, "The image overflows the OSD boundary !!!");
			return -1;
		}
		osd->enable = 1;
		osd->left = block->left;
		osd->top = block->top;
		/*
		 * An odd width stops the ISP: the last column is left out. The
		 * stride stays, so the picture is read as before.
		 */
		osd->width = block->width & ~1;
		osd->height = block->height;
		osd->paddr = block->paddr;
		osd->stride = block->stride;
	} else {
		osd->enable = 0;
		osd->left = 0;
		osd->top = 0;
		osd->width = 0;
		osd->height = 0;
		osd->paddr = 0;
		osd->stride = 0;
	}

	return 0;
}

void tisp_msca_api_set_osd_out_attribute_cfg(u8 vi, const struct tisp_osd_attr *attr)
{
	struct tisp_msca_ch_cfg *cfg = msca_ch_cfg(vi, 0);

	if (cfg) {
		cfg->osd_format = attr->format;
		cfg->osd_order = attr->order;
		cfg->osd_pixel_alpha_disable = attr->pixel_alpha_disable;
	}
}
