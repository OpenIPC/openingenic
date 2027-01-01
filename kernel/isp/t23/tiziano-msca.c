/*
 * The T23 ISP's scaler (MSCA).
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
#define SHD_OSD_FORMAT		0x750
#define SHD_OSD_ORDER		0x754
#define SHD_OSD(i)		(0x760 + (i) * 0x10)
#define SHD_COEF_H(ch)		(0x800 + (ch) * 0x60)
#define SHD_COEF_W(ch)		(0x830 + (ch) * 0x60)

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

#define MSCA_SCALE_PARAS { \
	.x0 = 150, .x1 = 450, .y0 = 128, .y1 = 128, .shift = 8, \
	.step_w = 1 << 14, .step_h = 1 << 14, \
}

/* tuning parameters */
struct msca_scale_paras msca_ch0_scale_paras = MSCA_SCALE_PARAS;
struct msca_scale_paras msca_ch1_scale_paras = MSCA_SCALE_PARAS;
struct msca_scale_paras msca_ch2_scale_paras = MSCA_SCALE_PARAS;
/* in place of the first four coefficients, if msca_ch_ctl_mode says so */
u16 msca_ch0_scale_ctl_h[4] = { [0 ... 3] = 512 };
u16 msca_ch0_scale_ctl_w[4] = { [0 ... 3] = 512 };
u16 msca_ch1_scale_ctl_h[4] = { [0 ... 3] = 512 };
u16 msca_ch1_scale_ctl_w[4] = { [0 ... 3] = 512 };
u16 msca_ch2_scale_ctl_h[4] = { [0 ... 3] = 512 };
u16 msca_ch2_scale_ctl_w[4] = { [0 ... 3] = 512 };
u8 msca_ch_work[TISP_CHANNEL_NUM] = { 1, 1, 1 };
u8 msca_ch_out[TISP_CHANNEL_NUM][2] = { { 1, 1 }, { 1, 0 }, { 0, 0 } };
u8 msca_ch_ctl_mode[TISP_CHANNEL_NUM][2];	/* vertical, horizontal */
u8 msca_ch_uv_type[TISP_CHANNEL_NUM];

/* the coefficients by the distance from the pixel */
s16 msca_ch0_lanczos_h[COEF_NUM], msca_ch0_lanczos_w[COEF_NUM];
s16 msca_ch1_lanczos_h[COEF_NUM], msca_ch1_lanczos_w[COEF_NUM];
s16 msca_ch2_lanczos_h[COEF_NUM], msca_ch2_lanczos_w[COEF_NUM];

struct tisp_msca_channel msca[TISP_CHANNEL_NUM];
struct tisp_mscaler mscaler;
u32 fcrop_en;

/* the overlays written up to now: a bit per channel or picture, never cleared */
static u32 mask_en;
static u32 osd_en;
static u8 api_offset_flag;	/* new coefficients are not yet written */

/* the picture's size */
static u16 s_msca_width = 1920;
static u16 s_msca_height = 1080;

/* the channels' sizes in use: struct msca after tisp_msca_chx_cfg_load() */
static struct tisp_msca_channel mscaHardParInit = {
	.enable = 1,
	.width = 1920, .height = 1080,
	.fcrop_width = 1920, .fcrop_height = 1080,
	.crop_width = 1920, .crop_height = 1080,
};
static struct tisp_msca_channel *mscaHardPar[TISP_CHANNEL_NUM] = { &mscaHardParInit };
static struct tisp_msca_channel *mscaHardParTmp[TISP_CHANNEL_NUM];

static const struct {
	struct msca_scale_paras *scale;
	const u16 *ctl_h;
	const u16 *ctl_w;
	s16 *coef_h;
	s16 *coef_w;
} msca_ch[TISP_CHANNEL_NUM] = {
	{ &msca_ch0_scale_paras, msca_ch0_scale_ctl_h, msca_ch0_scale_ctl_w,
	  msca_ch0_lanczos_h, msca_ch0_lanczos_w },
	{ &msca_ch1_scale_paras, msca_ch1_scale_ctl_h, msca_ch1_scale_ctl_w,
	  msca_ch1_lanczos_h, msca_ch1_lanczos_w },
	{ &msca_ch2_scale_paras, msca_ch2_scale_ctl_h, msca_ch2_scale_ctl_w,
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
	.offset = offsetof(struct tisp_tparams, cur.msca_ch0_scale_paras),
	.param = msca_param,
	.param_num = ARRAY_SIZE(msca_param),
};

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

/* the slope with the most fraction bits, up to 8, that fits, and the steps; -1 without par */
int tisp_msca_para_calc(int dev, u8 ch, const struct tisp_msca_channel *par)
{
	struct msca_scale_paras *s;
	u32 slope, shift, dy;
	u16 dx;

	if (!par)
		return -1;
	if (ch >= TISP_CHANNEL_NUM)
		return 0;

	s = msca_ch[ch].scale;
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

static void msca_write_level(u8 ch)
{
	const struct msca_scale_paras *s = msca_ch[ch].scale;

	system_reg_write(MSCA_CH(ch) + MSCA_CH_LEVEL_X, (s->x1 & 0x3ff) << 16 | (s->x0 & 0x3ff));
	system_reg_write(MSCA_CH(ch) + MSCA_CH_LEVEL_Y, s->shift << 28 | (s->slope & 0x1ff) << 16 |
			 (s->y1 & 0xff) << 8 | (s->y0 & 0xff));
}

/* the coefficients for a channel's steps */
void tisp_msca_curve_calc(int dev, u8 ch)
{
	const struct tisp_msca_channel *par;
	int step_h, step_w;

	if (ch < TISP_CHANNEL_NUM) {
		par = mscaHardPar[ch];
		if (!par->fcrop_width || !par->fcrop_height)	/* never used */
			return;
		step_h = (par->height << 14) / par->fcrop_height;
		step_w = (par->width << 14) / par->fcrop_width;
		tisp_sin(min(step_w, MSCA_STEP_MAX), COEF_NUM - 1, msca_ch[ch].coef_w);
		tisp_msca_normalized(COEF_POINTS, COEF_NUM - 1, msca_ch[ch].coef_w);
		tisp_sin(min(step_h, MSCA_STEP_MAX), COEF_NUM - 1, msca_ch[ch].coef_h);
		tisp_msca_normalized(COEF_POINTS, COEF_NUM - 1, msca_ch[ch].coef_h);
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
void tisp_msca_ch_curve_write(int dev, u16 *count)
{
	int ch;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		if (mscaHardPar[ch]->enable != 1)
			continue;
		msca_write_coef(SHD_COEF_H(ch), msca_ch[ch].coef_h,
				msca_ch_ctl_mode[ch][0] == 1 ? msca_ch[ch].ctl_h : NULL);
		msca_write_coef(SHD_COEF_W(ch), msca_ch[ch].coef_w,
				msca_ch_ctl_mode[ch][1] == 1 ? msca_ch[ch].ctl_w : NULL);
		*count += (COEF_NUM + 1) / 2 * 2;
	}
	api_offset_flag = 0;
}

static void shd_start(u16 count)
{
	system_reg_write(MSCA_SHD_CTRL, 0x1010102);
	system_reg_write(MSCA_SHD_DMA, (count - 1) * 16 | 1);
}

void tisp_msca_ch_curve_write_ctrl(int dev)
{
	u32 dma = system_reg_read(MSCA_SHD_DMA);
	u32 state = system_reg_read(MSCA_SHD_STATE);
	u16 count = 0;

	if ((dma & 2) || state >> 1) {
		isp_printf(ISP_WARNING_LEVEL,
			   "[Tzn Msca Err] : SHD dma is busy, write reg value is err\n");
		return;
	}
	system_reg_write(MSCA_SHD_CTRL, 0x101);
	tisp_msca_ch_curve_write(dev, &count);
	isp_printf(ISP_INFO_LEVEL, "shd ram use len is %d\n", count);
	shd_start(count);
}

/* ---- channels ---- */

void tisp_msca_init_chx_cfg(int dev, u8 ch, struct tisp_msca_channel *par)
{
	u32 reg = MSCA_CH(ch);

	system_reg_write(reg, 0);
	system_reg_write(reg + MSCA_CH_OUT_SIZE, par->width << 16 | par->height);

	if (par->crop_x + par->crop_width > par->width)
		par->crop_width = par->width - par->crop_x;
	if (par->crop_y + par->crop_height > par->height)
		par->crop_height = par->height - par->crop_y;
	system_reg_write(reg + MSCA_CH_CROP_POS,
			 (par->crop_x & 0x1fff) << 16 | (par->crop_y & 0xfff));
	system_reg_write(reg + MSCA_CH_CROP_SIZE,
			 (par->crop_width & 0x1fff) << 16 | (par->crop_height & 0xfff));

	if (ch < TISP_CHANNEL_NUM) {
		msca_write_level(ch);
		system_reg_write(reg + MSCA_CH_STEP_W, msca_ch[ch].scale->step_w & 0x7ffff);
		system_reg_write(reg + MSCA_CH_STEP_H, msca_ch[ch].scale->step_h & 0x7ffff);
		system_reg_write(reg + MSCA_CH_OUT,
				 (msca_ch_out[ch][1] & 1) << 6 | (msca_ch_out[ch][0] & 3));
	}
	system_reg_write(reg + MSCA_CH_OUT, 0);
}

/* the settings that the channels share a register for */
void tisp_msca_scaling_algorithm(int dev)
{
	u32 uv = 7, mode = 0, enable = 0;
	int ch;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)
		uv |= (msca_ch_uv_type[ch] & 1) << (12 + ch);
	system_reg_write(MSCA_FORMAT, uv | system_reg_read(MSCA_FORMAT));

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)
		mode |= (msca_ch_ctl_mode[ch][0] & 1) << ch |
			(msca_ch_ctl_mode[ch][1] & 1) << (4 + ch);
	system_reg_write(MSCA_CTL_MODE, mode);

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)
		enable |= (mscaHardPar[ch]->enable & 1) << ch;
	system_reg_write(MSCA_CH_ENABLE, enable);
}

/* Before the first tisp_msca_init() there are not all the pointers. */
bool tisp_msca_is_ready(void)
{
	return mscaHardPar[1] && mscaHardPar[2];
}

/* the part of the picture that the channels are made of: all of them share it */
int tisp_msca_write_reg(int dev)
{
	u16 left = 0xffff, top = 0xffff, right = 0, bottom = 0;
	int ch;

	/* only with all channels on, before: else a front crop was taken from 0,0 */
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		const struct tisp_msca_channel *par = mscaHardPar[ch];

		if (!par->enable)
			continue;
		left = min_t(u16, left, par->fcrop_x);
		top = min_t(u16, top, par->fcrop_y);
		right = max_t(u16, right, par->fcrop_x + par->fcrop_width);
		bottom = max_t(u16, bottom, par->fcrop_y + par->fcrop_height);
	}
	if (!right || !bottom) {
		left = 0;
		top = 0;
		right = s_msca_width;
		bottom = s_msca_height;
	}

	system_reg_write(MSCA_FCROP_POS, (left & 0x1fff) << 16 | (top & 0xfff));
	system_reg_write(MSCA_FCROP_SIZE,
			 ((right - left) & 0x1fff) << 16 | ((bottom - top) & 0xfff));
	tisp_msca_scaling_algorithm(dev);
	system_reg_write(MSCA_UPDATE, 1);

	return 0;
}

void tisp_msca_chx_cfg_load(int dev, u8 ch, struct tisp_msca_channel *par)
{
	u32 stride;

	tisp_msca_para_calc(dev, ch, par);
	mscaHardPar[ch] = par;
	tisp_msca_curve_calc(dev, ch);
	tisp_msca_ch_curve_write_ctrl(dev);
	tisp_msca_init_chx_cfg(dev, ch, par);
	tisp_msca_write_reg(dev);

	/* in direct mode the encoder has its own line buffer */
	stride = ch == 0 && direct_mode > 0 ? 4096 : par->crop_width;
	system_reg_write(MSCA_CH(ch) + MSCA_CH_Y_STRIDE, stride);
	system_reg_write(MSCA_CH(ch) + MSCA_CH_UV_STRIDE, stride);

	system_reg_write(MSCA_CH_ENABLE, par->enable << ch | system_reg_read(MSCA_CH_ENABLE));
}

int tisp_msca_params_refresh(void)
{
	tiz_param_load(&msca_module, TIZ_LOAD_ALL);

	return 0;
}

int tisp_msca_init(int dev, u16 width, u16 height)
{
	int ch;

	s_msca_width = width;
	s_msca_height = height;
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)
		mscaHardParTmp[ch] = private_kmalloc(sizeof(*mscaHardParTmp[ch]), GFP_KERNEL);
	if (!mscaHardParTmp[0] || !mscaHardParTmp[1] || !mscaHardParTmp[2]) {
		tisp_msca_deinit();
		return -ENOMEM;
	}
	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		mscaHardPar[ch] = mscaHardParTmp[ch];
		memset(mscaHardPar[ch], 0, sizeof(*mscaHardPar[ch]));
	}
	tisp_msca_params_refresh();
	system_reg_write(0x33c, 0x20230219);

	return 0;
}

void tisp_msca_deinit(void)
{
	int ch;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		/* no pointer to freed memory stays */
		mscaHardPar[ch] = &mscaHardParInit;
		if (mscaHardParTmp[ch]) {
			private_kfree(mscaHardParTmp[ch]);
			mscaHardParTmp[ch] = NULL;
		}
	}
}

/* after tisp_msca_params_refresh() with the channels running */
void tisp_msca_params_update(int dev)
{
	int ch;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		if (mscaHardPar[ch]->enable != 1)
			continue;
		tisp_msca_para_calc(dev, ch, mscaHardPar[ch]);
		msca_write_level(ch);
	}
	tisp_msca_ch_curve_write_ctrl(dev);
	tisp_msca_scaling_algorithm(dev);
	system_reg_write(MSCA_UPDATE, 1);
}

/* another crop while the channel runs */
void tisp_msca_crop_api(int dev, u8 ch, struct tisp_msca_channel *par)
{
	tisp_msca_write_reg(dev);
	tisp_msca_para_calc(dev, ch, par);
	tisp_msca_curve_calc(dev, ch);
	tisp_msca_init_chx_cfg(dev, ch, par);
	system_reg_write(MSCA_UPDATE, 1);
}

/* the hardware takes the parameters over with tisp_msca_params_update() */
int tisp_msca_param_array_get(int dev, void *buf, int *size)
{
	return tiz_param_get(&msca_module, buf, size);
}

int tisp_msca_param_array_set(int dev, void *buf)
{
	tiz_param_set(&msca_module, buf);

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

/* ---- overlays ---- */

int tisp_msca_api_set_osd(int dev, u16 *count, struct tisp_msca_omi *omi)
{
	const struct tisp_msca_osd *osd;
	int i;

	shd_write(SHD_OSD_ORDER, omi->osd_order);
	*count += 1;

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
int tisp_msca_api_set_mask(int dev, u16 *count, struct tisp_msca_omi *omi)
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

/* line_changed has 8 bits only: the lines from 8 on don't get to the hardware */
int tisp_msca_api_set_line(int dev, u16 *count, struct tisp_msca_omi *omi)
{
	const struct tisp_msca_line *l;
	u32 pos, size, ctrl;
	int i;

	for (i = 0; i < MSCA_LINE_NUM; i++) {
		if (!(omi->line_changed >> i & 1))
			continue;
		omi->line_changed &= ~(1 << i);
		l = &omi->line[i];

		switch (l->type) {
		case TISP_DRAW_FRAME:
		case TISP_DRAW_CORNERS:
			pos = l->x0 << 16 | l->y0;
			size = l->x1 << 16 | l->y1;
			ctrl = l->type << 4 | l->width << 8 | l->enable;
			if (l->type == TISP_DRAW_CORNERS)
				ctrl |= l->corner << 16;
			break;
		case TISP_DRAW_LINE:
			if (!msca_line_regs(l, i, &pos, &size, &ctrl))
				continue;
			break;
		default:
			continue;
		}
		shd_write(SHD_LINE(i), pos);
		shd_write(SHD_LINE(i) + 4, size);
		shd_write(SHD_LINE(i) + 8, l->alpha << 24 | (l->colour & 0xffffff));
		shd_write(SHD_LINE(i) + 12, ctrl);
		*count += 4;
	}

	return 0;
}

/* write the overlays that have changed */
int tisp_msca_set_omi_api(int dev, struct tisp_mscaler *m)
{
	u16 count = 0;

	if (system_reg_read(MSCA_SHD_DMA) & 2) {
		isp_printf(ISP_WARNING_LEVEL,
			   "[Tzn Msca Err] : SHD dma is busy, write reg value is err\n");
		return 0;
	}
	system_reg_write(MSCA_SHD_CTRL, 0x101);
	if (m->omi.osd_changed)
		tisp_msca_api_set_osd(dev, &count, &m->omi);
	if (m->omi.mask_changed)
		tisp_msca_api_set_mask(dev, &count, &m->omi);
	if (m->omi.line_changed)
		tisp_msca_api_set_line(dev, &count, &m->omi);
	isp_printf(ISP_INFO_LEVEL, "----------->> api_offset_flag:%d <<----------\n",
		   api_offset_flag);
	shd_start(count);

	return 0;
}

/* called at the end of a frame */
void tisp_msca_Shd_ctrl(int dev)
{
	if (mscaler.omi.osd_changed || mscaler.omi.mask_changed || mscaler.omi.line_changed)
		tisp_msca_set_omi_api(dev, &mscaler);
}

/* ---- mirror, flip and crop ---- */

int tisp_msca_api_set_mirr_flip(int dev, const struct tisp_mscaler *m)
{
	u32 v = 0, reg;
	int ch;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)
		v |= m->ch[ch].mirror << ch | m->ch[ch].flip << (3 + ch);

	reg = system_reg_read(MSCA_FORMAT);
	system_reg_write(MSCA_FORMAT, (reg & 0xc00001ff) | v << 24 | v << 16);
	system_reg_write(MSCA_UPDATE, 1);

	return 0;
}

void tisp_msca_api_get_fcrop(int dev, struct tisp_fcrop *crop)
{
	crop->enable = fcrop_en != 0;
	crop->left = msca[0].fcrop_x;
	crop->top = msca[0].fcrop_y;
	crop->width = msca[0].fcrop_width;
	crop->height = msca[0].fcrop_height;
}

void tisp_msca_api_set_fcrop(int dev, u8 enable, u16 top, u16 left, u16 width, u16 height)
{
	int ch;

	if (!enable) {
		isp_printf(ISP_ERROR_LEVEL, "FCrop do not enable!!!\n");
	} else {
		for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
			msca[ch].fcrop_x = left;
			msca[ch].fcrop_y = top;
			msca[ch].fcrop_width = width;
			msca[ch].fcrop_height = height;
			tisp_msca_para_calc(dev, ch, &msca[ch]);
			tisp_msca_curve_calc(dev, ch);
			tisp_msca_init_chx_cfg(dev, ch, &msca[ch]);
		}
		tisp_msca_ch_curve_write_ctrl(dev);
		/* last: a new part with the old steps could hang the scaler */
		tisp_msca_write_reg(dev);
	}
	fcrop_en = enable;
}

/* ---- the interface to the frame channels ---- */

int tisp_channel_start(int channel)
{
	mscaler.ch[channel].enable = 1;
	msca[channel].enable = 1;
	tisp_msca_chx_cfg_load(0, channel, &msca[channel]);

	return 0;
}

int tisp_channel_main_stop(int channel)
{
	mscaler.ch[channel].enable = 0;

	return 0;
}

int tisp_channel_main_fifo_clear(int channel)
{
	system_reg_write(MSCA_CH(channel) + MSCA_CH_Y_CLEAR, 1);
	system_reg_write(MSCA_CH(channel) + MSCA_CH_UV_CLEAR, 1);
	system_reg_write(MSCA_CH(channel) + MSCA_CH_Y_CLEAR_DONE, 1);
	system_reg_write(MSCA_CH(channel) + MSCA_CH_UV_CLEAR_DONE, 1);

	return 0;
}

int tisp_channel_main_attr_set(int channel, const struct tisp_channel_attr *attr)
{
	struct tisp_msca_channel *m = &msca[channel];

	if (attr->fcrop_enable == 1) {
		m->fcrop_x = attr->fcrop_x;
		m->fcrop_y = attr->fcrop_y;
		m->fcrop_width = attr->fcrop_width;
		m->fcrop_height = attr->fcrop_height;
	} else {
		m->fcrop_x = 0;
		m->fcrop_y = 0;
		m->fcrop_width = tisp_par_info.sensor[0].width;
		m->fcrop_height = tisp_par_info.sensor[0].height;
	}

	m->enable = attr->scaler_enable;
	m->width = attr->scaler_enable ? attr->scaler_width : m->fcrop_width;
	m->height = attr->scaler_enable ? attr->scaler_height : m->fcrop_height;

	if (attr->crop_enable) {
		m->crop_x = attr->crop_x;
		m->crop_y = attr->crop_y;
		m->crop_width = attr->crop_width;
		m->crop_height = attr->crop_height;
	} else {
		m->crop_x = 0;
		m->crop_y = 0;
		m->crop_width = m->width;
		m->crop_height = m->height;
	}

	m->reserved0[0] = 0;
	m->reserved0[1] = 0;
	mscaler.width[channel] = m->fcrop_width;
	mscaler.height[channel] = m->fcrop_height;

	return 0;
}
