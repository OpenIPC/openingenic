/*
 * The scalers (MSCA) of the three output channels, and the masks, lines and
 * pictures that lie over the scaled pictures.
 *
 * A picture is cropped, scaled by a filter of 8 taps and cropped again.  The
 * filters' coefficients and everything of the overlay is not written to the
 * registers, but queued for a DMA engine that writes it between two frames.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/io.h>
#include <linux/slab.h>
#include "tiziano-colour.h"
#include "tiziano-msca.h"

#define ISP_INPUT_MODE		((void __iomem *)0xb3300100)
#define ISP_INPUT_DIRECT	5	/* channel 0's picture goes on by a line buffer */
#define DIRECT_STRIDE		4096

#define ISP_MSCA_VERSION	0x0033c
#define IRSCA_TRIG		0x1f008
#define IRSCA_SIZE		0x1f00c
#define IRSCA_RATIO_W		0x1f010
#define IRSCA_RATIO_H		0x1f014
#define IRSCA_COLOUR		0x1f018
#define IRSCA_CTRL		0x20014
#define IRSCA_ADDR		0x20018
#define IRSCA_STRIDE		0x2001c
#define IRSCA_ADDR_DONE		0x20020

#define MSCA_CH_EN		0xf0008
#define MSCA_TRIG		0xf0010
#define MSCA_MASK_EN		0xf0014
#define MSCA_OSD_EN		0xf0018
#define MSCA_MANUAL_CURVE	0xf0028
#define MSCA_CTRL		0xf002c
#define CTRL_FLIP_MASK		0x3ffffe00
#define CTRL_ON			7
#define MSCA_OSD_CTRL		0xf0060
#define MSCA_OSD_ORDER		0xf0064
#define MSCA_IN_POS		0xf0080
#define MSCA_IN_SIZE		0xf0084
#define MSCA_FCROP(ch)		(0xf00a0 + (ch) * 8)
#define MSCA_CH(ch, reg)	(0xf0100 + (ch) * 0x100 + (reg))
#define CH_SIZE			0x00
#define CH_CROP_POS		0x28
#define CH_CROP_SIZE		0x2c
#define CH_MASK(i)		(0x38 + (i) * 12)	/* position, size, colour */
#define CH_TAPS			0x68
#define CH_Y_ADDR		0x6c
#define CH_Y_ADDR_DONE		0x74
#define CH_Y_STRIDE		0x80
#define CH_UV_ADDR		0x84
#define CH_UV_ADDR_DONE		0x8c
#define CH_UV_STRIDE		0x98
#define MSCA_DRAW(i)		(0xf0400 + (i) * 16)
#define MSCA_OSD(i)		(0xf0600 + (i) * 16)
#define MSCA_SLOPE(ch)		(0xf0704 + (ch) * 8)
#define MSCA_RATIO_H(ch)	(0xf071c + (ch) * 4)
#define MSCA_RATIO_W(ch)	(0xf0728 + (ch) * 4)
#define MSCA_CURVE0_V		0xf0740
#define MSCA_CURVE0_H		0xf0790
#define MSCA_CURVE2_V		0xf0840
#define MSCA_CURVE2_H		0xf0890
#define MSCA_CURVE1_V		0xf1100		/* the next one takes the data */
#define MSCA_CURVE1_H		0xf1108
#define MSCA_DMA_CTRL		0xf8000
#define DMA_FILL		0x00000101
#define DMA_FILLED		0x01010102
#define MSCA_DMA_DATA		0xf8004		/* a value, then its register */
#define MSCA_DMA_START		0xf8100
#define DMA_BUSY		(1 << 1)

#define MSCA_REG_NUM		1149

#define MSCA_VERSION		0x20220702

#define TAPS			8
#define COEF_ONE		0x800		/* the sum of the taps */
#define COEF_MASK		0x1fff
#define CURVE_SHORT		33		/* 4 taps of 8 phases, channels 0 and 2 */
#define CURVE_LONG		257		/* 4 taps of 64 phases, channel 1 */
#define RATIO_MAX		0x6aaa		/* 1.67, of 14 fraction bits */
#define MANUAL_COEF		8		/* that the user can set, of phase 0 */

/* of the tuning parameters */
struct msca_param {
	struct {
		u32 x0;		/* a line through (x0, y0) and (x1, y1) */
		u32 x1;
		u32 y0;
		u32 y1;
		u32 slope;	/* the driver sets the rest */
		u32 shift;
		u32 ratio_w;
		u32 ratio_h;
	} ch[MSCA_CHANNEL_NUM];
	s32 ir_width;
	s32 ir_height;
	s32 ir_ratio_w;
	s32 ir_ratio_h;
	u16 coef[MSCA_CHANNEL_NUM][2][MANUAL_COEF];	/* vertical, horizontal */
	u16 ir_colour[3];
	u8 enable[MSCA_CHANNEL_NUM];
	u8 taps[MSCA_CHANNEL_NUM][2];
	u8 manual[MSCA_CHANNEL_NUM][2];	/* use coef[] */
	u8 algorithm[MSCA_CHANNEL_NUM];
};

/* a user's scaling ratios, for the filters only */
struct msca_attr {
	u32 enable[MSCA_CHANNEL_NUM];
	struct {
		s32 width;
		s32 height;
	} size[MSCA_CHANNEL_NUM];
	u8 reserved[0x1a0];
};

struct msca_curves {
	s16 v0[CURVE_SHORT];
	s16 h0[CURVE_SHORT];
	s16 v1[CURVE_LONG];
	s16 h1[CURVE_LONG];
	s16 v2[CURVE_SHORT];
	s16 h2[CURVE_SHORT];
};

static struct msca_info {
	struct msca_param *param;
	struct msca_attr *attr;
	struct msca_curves curves;
} *msca_info[COLOUR_DEV_NUM];

static struct tisp_msca_par *mscaHardPar[MSCA_CHANNEL_NUM];	/* in use */
static struct tisp_msca_par *mscaHardParTmp[MSCA_CHANNEL_NUM];	/* until there is another */
static u8 api_offset_flag;		/* the curves changed */
static u32 osd_en;
static u32 mask_en;

static u16 s_irsca_width = 1920;
static u16 s_irsca_height = 1080;
static u16 s_msca_width = 1920;
static u16 s_msca_height = 1080;

int tisp_msca_pm_get_regsize(int dev, u32 *num)
{
	*num += MSCA_REG_NUM;

	return 0;
}

int tisp_msca_pm_resume(int dev)
{
	system_reg_write(MSCA_TRIG, 1);

	return 0;
}

int tisp_msca_pm_suspend(int dev, u32 **buf)
{
	int ch;

	/* all but the channels' buffer addresses */
	colour_pm_save(buf, MSCA_CH_EN, MSCA_CH(0, CH_TAPS));
	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++) {
		colour_pm_save(buf, MSCA_CH(ch, CH_Y_ADDR + 4), MSCA_CH(ch, CH_Y_STRIDE));
		if (ch < MSCA_CHANNEL_NUM - 1)
			colour_pm_save(buf, MSCA_CH(ch, CH_UV_ADDR + 4), MSCA_CH(ch + 1, CH_TAPS));
		else
			colour_pm_save(buf, MSCA_CH(ch, CH_UV_ADDR + 4), MSCA_CURVE1_H + 4);
	}
	colour_pm_save(buf, MSCA_DMA_CTRL, MSCA_DMA_START);

	return 0;
}

/* where tap "tap" of a phase lies on one half of the symmetric curve */
static int msca_tap_pos(u32 phases, u32 phase, int tap)
{
	return abs((tap - 3) * (int)phases - (int)phase);
}

/* scales the curve so that the taps of each phase have the sum COEF_ONE */
void tisp_msca_normalized(u32 phases, u32 num, s16 *curve)
{
	/* which taps the rounding errors go to, one each */
	static const u8 add[TAPS] = { 3, 4, 2, 5, 1, 6, 0, 7 };
	static const u8 sub[TAPS] = { 7, 0, 6, 1, 5, 2, 4, 3 };
	s32 coef[TAPS];
	s32 *result;
	s32 sum, half;
	u32 phase;
	int i;

	result = private_vmalloc((num + 1) * sizeof(*result));
	if (!result) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d: out of memory\n", __func__, __LINE__);
		return;
	}
	memset(result, 0, (num + 1) * sizeof(*result));

	for (phase = 0; phase < phases; phase++) {
		sum = 0;
		for (i = 0; i < TAPS; i++)
			sum += curve[msca_tap_pos(phases, phase, i)];

		half = sum / 2;
		for (i = 0; i < TAPS; i++) {
			s32 value = curve[msca_tap_pos(phases, phase, i)];

			coef[i] = (value * COEF_ONE + (value < 0 ? -half : half)) / sum;
		}

		sum = 0;
		for (i = 0; i < TAPS; i++)
			sum += coef[i];
		for (i = 0; i < COEF_ONE - sum; i++)
			coef[add[i]]++;
		for (i = 0; i < sum - COEF_ONE; i++)
			coef[sub[i]]--;

		for (i = 0; i < TAPS; i++)
			result[msca_tap_pos(phases, phase, i)] = coef[i];
	}

	for (phase = 0; phase < phases; phase++) {
		sum = 0;
		for (i = 0; i < TAPS; i++)
			sum += result[msca_tap_pos(phases, phase, i)];
		/* phase 0 has the curve's last value only once */
		if (sum != COEF_ONE && (phase || (sum != COEF_ONE - 1 && sum != COEF_ONE + 1)))
			isp_printf(ISP_WARNING_LEVEL, "=== error : data_sum = %d; === \n", sum);
	}

	for (i = 0; i <= phases * 4; i++)
		curve[i] = result[i];

	private_vfree(result);
}

/* num + 1 values of the filter's curve, the more stretched the lower the ratio is */
void tisp_sin(u32 ratio, u32 num, s16 *out)
{
	/* one half of a windowed sin(x) / x */
	static const s16 curve[257] = {
	1535, 1532, 1523, 1507, 1486, 1459, 1427, 1389, 1347, 1300,
	1248, 1194, 1135, 1074, 1011, 946, 880, 813, 745, 678,
	612, 546, 483, 421, 361, 304, 251, 200, 152, 109,
	69, 32, 0, -29, -53, -75, -92, -106, -117, -125,
	-130, -132, -132, -130, -126, -121, -114, -106, -98, -89,
	-79, -70, -60, -51, -43, -35, -27, -21, -15, -10,
	-7, -4, -2, 0, 0, 0, -1, -3, -5, -8,
	-10, -14, -17, -20, -23, -26, -28, -31, -33, -34,
	-35, -36, -36, -36, -35, -33, -32, -29, -27, -24,
	-21, -18, -14, -11, -7, -3, 0, 3, 6, 9,
	12, 14, 16, 18, 19, 20, 21, 21, 21, 21,
	20, 19, 18, 17, 15, 14, 12, 11, 9, 7,
	6, 5, 3, 2, 2, 1, 0, 0, 0, 0,
	0, 1, 1, 2, 3, 4, 5, 6, 7, 7,
	8, 9, 10, 10, 11, 11, 11, 11, 11, 11,
	10, 10, 9, 8, 7, 6, 5, 4, 2, 1,
	0, -1, -2, -3, -4, -5, -6, -7, -7, -8,
	-8, -8, -8, -8, -8, -8, -7, -7, -6, -6,
	-5, -4, -4, -3, -3, -2, -1, -1, -1, 0,
	0, 0, 0, 0, 0, 0, -1, -1, -1, -2,
	-2, -3, -3, -4, -4, -4, -5, -5, -5, -5,
	-5, -5, -5, -5, -5, -5, -4, -4, -4, -3,
	-2, -2, -1, -1, 0, 1, 1, 2, 2, 3,
	3, 4, 4, 4, 4, 4, 4, 4, 4, 4,
	4, 4, 3, 3, 3, 2, 2, 2, 1, 1,
	1, 1, 0, 0, 0, 0, 0,
	};
	u32 step = (ratio << 3) / num;
	u32 i, pos, frac;
	s32 value;

	for (i = 0; i < num + 1; i++) {
		pos = i * step;
		frac = pos % 1024;
		pos /= 1024;
		value = curve[pos + 1] * (s32)frac + curve[pos] * (s32)(1024 - frac);
		out[i] = (value >> 10) + (value >> 9 & 1);
	}
}

/* the ratios of the scaler, and the slope of the line of the tuning parameters */
int tisp_msca_para_calc(int dev, u8 channel, const struct tisp_msca_par *par)
{
	struct msca_info *info = msca_info[dev];
	struct msca_param *param;
	u32 ratio_w, ratio_h, slope, shift, width, rise;

	if (!info || !par)
		return -1;

	ratio_w = ((par->fcrop_width << 14) + par->width / 2) / par->width;
	ratio_h = ((par->fcrop_height << 14) + par->height / 2) / par->height;
	if (channel >= MSCA_CHANNEL_NUM)
		return 0;

	param = info->param;
	width = (u16)(param->ch[channel].x1 - param->ch[channel].x0);
	rise = param->ch[channel].y1 - param->ch[channel].y0;

	/* the most fraction bits that let the slope fit into -128..128 */
	for (shift = 8; shift; shift--) {
		slope = 0;
		if (width) {
			slope = rise << shift;
			/* a falling line's quotient is that of the unsigned number */
			if (param->ch[channel].y1 < param->ch[channel].y0)
				slope -= width / 2;
			else
				slope += width / 2;
			slope /= width;
		}
		if (slope + 128 <= 256)
			break;
	}
	if (!shift) {
		shift = 8;
		slope = 0;
	}

	param->ch[channel].slope = slope;
	param->ch[channel].shift = shift;
	param->ch[channel].ratio_w = ratio_w;
	param->ch[channel].ratio_h = ratio_h;

	return 0;
}

static void msca_write_slope(int channel, const struct msca_param *param)
{
	system_reg_write(MSCA_SLOPE(channel), (param->ch[channel].x1 & 0x3ff) << 16 |
			 (param->ch[channel].x0 & 0x3ff));
	system_reg_write(MSCA_SLOPE(channel) + 4, param->ch[channel].shift << 28 |
			 (param->ch[channel].slope & 0x1ff) << 16 |
			 (param->ch[channel].y1 & 0xff) << 8 | (param->ch[channel].y0 & 0xff));
}

/* the registers of a channel; the second cropping is cut to the scaler's output */
void tisp_msca_init_chx_cfg(int dev, u8 channel, struct tisp_msca_par *par)
{
	const struct msca_param *param = msca_info[dev]->param;

	system_reg_write(MSCA_FCROP(channel), par->fcrop_x << 16 | par->fcrop_y);
	system_reg_write(MSCA_CH(channel, CH_SIZE), par->width << 16 | par->height);
	if (par->crop_x + par->crop_width > par->width)
		par->crop_width = par->width - par->crop_x;
	if (par->crop_y + par->crop_height > par->height)
		par->crop_height = par->height - par->crop_y;
	system_reg_write(MSCA_CH(channel, CH_CROP_POS),
			 (par->crop_x & 0x1fff) << 16 | (par->crop_y & 0xfff));
	system_reg_write(MSCA_CH(channel, CH_CROP_SIZE),
			 (par->crop_width & 0x1fff) << 16 | (par->crop_height & 0xfff));

	if (channel < MSCA_CHANNEL_NUM) {
		msca_write_slope(channel, param);
		system_reg_write(MSCA_RATIO_W(channel), param->ch[channel].ratio_w & 0x7ffff);
		system_reg_write(MSCA_RATIO_H(channel), param->ch[channel].ratio_h & 0x7ffff);
		system_reg_write(MSCA_CH(channel, CH_TAPS), (param->taps[channel][1] & 1) << 6 |
				 (param->taps[channel][0] & 3));
	}
	system_reg_write(MSCA_CH(channel, CH_TAPS), 0);
}

/* queues a register write for the DMA engine */
void tisp_msca_ram_write(u32 reg, u32 value)
{
	system_reg_write(MSCA_DMA_DATA, value);
	system_reg_write(MSCA_DMA_DATA, reg);
}

static u32 msca_coef_pair(const u16 *coef)
{
	return (coef[1] & COEF_MASK) << 16 | (coef[0] & COEF_MASK);
}

/* a curve of channel 0 or 2, two values in each register */
static void msca_write_short(u32 reg, const s16 *curve, const u16 *manual)
{
	const u16 *coef = (const u16 *)curve;
	int i;

	for (i = 0; i < CURVE_SHORT - 1; i += 2)
		tisp_msca_ram_write(reg + i * 2, msca_coef_pair(
				    manual && i < MANUAL_COEF ? &manual[i] : &coef[i]));
	tisp_msca_ram_write(reg + i * 2, coef[i] & COEF_MASK);
}

/* a curve of channel 1: all taps of a phase, for 33 of the 64 phases */
static void msca_write_long(u32 reg, const s16 *curve, const u16 *manual)
{
	u16 taps[TAPS];
	int phase, i;

	tisp_msca_ram_write(reg, 1);
	for (phase = 0; phase < 33; phase++) {
		for (i = 0; i < TAPS / 2; i++) {
			taps[TAPS / 2 - 1 - i] = curve[(i + 1) * 64 - phase];
			taps[TAPS / 2 + i] = curve[i * 64 + phase];
		}
		if (!phase && manual)
			memcpy(taps, manual, sizeof(taps));
		for (i = 0; i < TAPS; i += 2)
			tisp_msca_ram_write(reg + 4, msca_coef_pair(&taps[i]));
	}
}

static const u16 *msca_manual(const struct msca_param *param, int channel, int dir)
{
	return param->manual[channel][dir] == 1 ? param->coef[channel][dir] : NULL;
}

/* queues the filters of the channels in use */
void tisp_msca_ch_curve_write(int dev, u16 *num)
{
	const struct msca_info *info = msca_info[dev];
	const struct msca_curves *c = &info->curves;
	const struct msca_param *param = info->param;

	if (mscaHardPar[0]->enable == 1) {
		msca_write_short(MSCA_CURVE0_V, c->v0, msca_manual(param, 0, 0));
		msca_write_short(MSCA_CURVE0_H, c->h0, msca_manual(param, 0, 1));
		*num += 34;
	}
	if (mscaHardPar[1]->enable == 1) {
		msca_write_long(MSCA_CURVE1_V, c->v1, msca_manual(param, 1, 0));
		msca_write_long(MSCA_CURVE1_H, c->h1, msca_manual(param, 1, 1));
		*num += 266;
	}
	if (mscaHardPar[2]->enable == 1) {
		msca_write_short(MSCA_CURVE2_V, c->v2, msca_manual(param, 2, 0));
		msca_write_short(MSCA_CURVE2_H, c->h2, msca_manual(param, 2, 1));
		*num += 34;
	}
	api_offset_flag = 0;
}

static bool msca_dma_busy(void)
{
	if (!(system_reg_read(MSCA_DMA_START) & DMA_BUSY))
		return false;
	isp_printf(ISP_WARNING_LEVEL,
		   "[Tzn Msca Err] : SHD dma is busy, write reg value is err\n");

	return true;
}

void tisp_msca_ch_curve_write_ctrl(int dev)
{
	u16 num = 0;

	if (msca_dma_busy())
		return;

	system_reg_write(MSCA_DMA_CTRL, DMA_FILL);
	tisp_msca_ch_curve_write(dev, &num);
	system_reg_write(MSCA_DMA_CTRL, DMA_FILLED);
	if (num)
		system_reg_write(MSCA_DMA_START, (num - 1) << 4 | 1);
}

int tisp_msca_set_mirr_flip(int dev, const struct tisp_mscaler *m)
{
	/* channel 0's bit of each of flip[], and how far the next channel's is */
	static const struct {
		u8 shift;
		u8 step;
	} bit[MSCA_FLIP_NUM] = {
		{ 16, 1 }, { 24, 1 }, { 19, 1 }, { 27, 1 }, { 10, 2 }, { 11, 2 },
	};
	u32 value = 0;
	int ch, i;

	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++)
		for (i = 0; i < MSCA_FLIP_NUM; i++)
			value |= m->ch[ch].flip[i] << (bit[i].shift + ch * bit[i].step);
	system_reg_write(MSCA_CTRL, (system_reg_read(MSCA_CTRL) & ~CTRL_FLIP_MASK) | value);
	system_reg_write(MSCA_TRIG, 1);

	return 0;
}

void tisp_msca_scaling_algorithm(int dev)
{
	const struct msca_param *param = msca_info[dev]->param;
	u32 value = CTRL_ON;
	int ch;

	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++)
		value |= (param->algorithm[ch] & 1) << (12 + ch);
	system_reg_write(MSCA_CTRL, system_reg_read(MSCA_CTRL) | value);

	value = 0;
	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++)
		value |= (param->manual[ch][0] & 1) << ch | (param->manual[ch][1] & 1) << (ch + 4);
	system_reg_write(MSCA_MANUAL_CURVE, value);

	value = 0;
	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++)
		value |= (mscaHardPar[ch]->enable & 1) << ch;
	system_reg_write(MSCA_CH_EN, value);
}

/* the part of the picture that the scalers read */
int tisp_msca_write_reg(int dev)
{
	u32 left = 0xffff, top = 0xffff;
	u32 right = 0, bottom = 0;
	const struct tisp_msca_par *par;
	bool any = false;
	int ch;

	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++) {
		par = mscaHardPar[ch];
		if (!par->enable)
			continue;
		any = true;
		left = min_t(u32, left, par->fcrop_x);
		top = min_t(u32, top, par->fcrop_y);
	}
	/* all from the leftmost and topmost position, not from the channel's own */
	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++) {
		par = mscaHardPar[ch];
		if (!par->enable)
			continue;
		if (right < left + par->fcrop_width)
			right = (u16)(left + par->fcrop_width);
		if (bottom < top + par->fcrop_height)
			bottom = (u16)(top + par->fcrop_height);
	}
	if (!any) {
		left = 0;
		top = 0;
		right = s_msca_width;
		bottom = s_msca_height;
	}

	system_reg_write(MSCA_IN_POS, (left & 0x1fff) << 16 | (top & 0xfff));
	system_reg_write(MSCA_IN_SIZE, ((right - left) & 0x1fff) << 16 | ((bottom - top) & 0xfff));
	tisp_msca_scaling_algorithm(dev);
	system_reg_write(MSCA_TRIG, 1);

	return 0;
}

/* the filters of a channel for the scaling ratio in use or the user's */
void tisp_msca_curve_calc(int dev, int channel)
{
	struct msca_info *info = msca_info[dev];
	struct msca_curves *c = &info->curves;
	const struct msca_attr *attr = info->attr;
	const struct tisp_msca_par *par;
	u32 ratio_w, ratio_h;
	s32 width, height;
	int phases = 8, num = CURVE_SHORT - 1;
	s16 *h, *v;

	api_offset_flag = 1;
	if (channel < 0 || channel >= MSCA_CHANNEL_NUM)
		return;

	par = mscaHardPar[channel];
	if (attr->enable[channel]) {
		width = attr->size[channel].width;
		height = attr->size[channel].height;
	} else {
		width = par->width;
		height = par->height;
	}
	ratio_w = (s32)((width << 14) + par->fcrop_width / 2) / par->fcrop_width;
	ratio_h = (s32)((height << 14) + par->fcrop_height / 2) / par->fcrop_height;
	ratio_w = min_t(u32, ratio_w, RATIO_MAX);
	ratio_h = min_t(u32, ratio_h, RATIO_MAX);

	if (channel == 0) {
		h = c->h0;
		v = c->v0;
	} else if (channel == 1) {
		h = c->h1;
		v = c->v1;
		phases = 64;
		num = CURVE_LONG - 1;
	} else {
		h = c->h2;
		v = c->v2;
	}
	tisp_sin(ratio_w, num, h);
	tisp_msca_normalized(phases, num, h);
	tisp_sin(ratio_h, num, v);
	tisp_msca_normalized(phases, num, v);
}

void tisp_msca_chx_cfg_load(int dev, u8 channel, struct tisp_msca_par *par)
{
	u32 stride;

	tisp_msca_para_calc(dev, channel, par);
	mscaHardPar[channel] = par;
	tisp_msca_curve_calc(dev, channel);
	tisp_msca_ch_curve_write_ctrl(dev);
	tisp_msca_init_chx_cfg(dev, channel, par);
	tisp_msca_write_reg(dev);

	if (readl(ISP_INPUT_MODE) == ISP_INPUT_DIRECT && channel == 0)
		stride = DIRECT_STRIDE;
	else
		stride = (par->crop_width + isp_nv12_wbit - 1) & -isp_nv12_wbit;
	system_reg_write(MSCA_CH(channel, CH_Y_STRIDE), stride);
	system_reg_write(MSCA_CH(channel, CH_UV_STRIDE), stride);
	system_reg_write(MSCA_CH_EN, system_reg_read(MSCA_CH_EN) | par->enable << channel);
}

int tisp_msca_param_array_get(int dev, void *buf, u32 *size)
{
	struct msca_info *info = msca_info[dev];
	u8 *p = buf;
	int ch;

	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++)
		info->param->enable[ch] = mscaHardPar[ch]->enable;
	memcpy(p, info->param, sizeof(*info->param));
	p += sizeof(*info->param);
	memcpy(p, info->attr, sizeof(*info->attr));
	p += sizeof(*info->attr);
	memcpy(p, &info->curves, sizeof(info->curves));
	*size = sizeof(*info->param) + sizeof(*info->attr) + sizeof(info->curves);

	return 0;
}

int tisp_msca_set_osd(u16 *num, struct tisp_msca_overlay *o)
{
	const struct tisp_msca_osd *osd;
	int i;

	tisp_msca_ram_write(MSCA_OSD_ORDER, o->osd_order);
	*num += 1;

	for (i = 0; i < MSCA_OSD_NUM; i++) {
		if (!(o->osd_changed & 1 << i))
			continue;
		o->osd_changed &= ~(1 << i);
		osd = &o->osd[i];
		tisp_msca_ram_write(MSCA_OSD(i), osd->left << 16 | osd->top);
		tisp_msca_ram_write(MSCA_OSD(i) + 4, osd->width << 16 | osd->height);
		tisp_msca_ram_write(MSCA_OSD(i) + 8, osd->addr);
		tisp_msca_ram_write(MSCA_OSD(i) + 12, osd->stride);
		osd_en |= osd->enable << i;
		*num += 4;
	}
	tisp_msca_ram_write(MSCA_OSD_EN, osd_en);
	*num += 1;
	tisp_msca_ram_write(MSCA_OSD_CTRL,
			    o->osd_type | 0x70 | o->osd_pixel_alpha_disable << 8);
	*num += 1;

	return 0;
}

static void msca_draw_write(int i, u32 pos, u32 size, const struct tisp_msca_draw *d, u32 ctrl)
{
	tisp_msca_ram_write(MSCA_DRAW(i), pos);
	tisp_msca_ram_write(MSCA_DRAW(i) + 4, size);
	tisp_msca_ram_write(MSCA_DRAW(i) + 8, (d->colour & 0xffffff) | d->width << 24);
	tisp_msca_ram_write(MSCA_DRAW(i) + 12, ctrl | d->alpha << 8 | d->enable);
}

#define DRAW_CTRL_LINE		(1 << 5)
#define DRAW_SLANTED_NUM	8	/* only the first ones can be neither level nor upright */

/* A line, drawn as the rectangle around it and a slope; false if it can't be. */
static bool msca_draw_line(int i, const struct tisp_msca_draw *d)
{
	u16 dx = d->x1 - d->x0;
	u16 dy = d->y1 - d->y0;
	u32 pos = d->x0 << 16 | min(d->y0, d->y1);
	u32 mode = 0, slope = 0;
	s16 width, height;
	int w, h;

	if (d->x1 < d->x0) {
		dx = -dx;
		dy = -dy;
		pos = d->x1 << 16 | min(d->y0, d->y1);
	}
	width = dx;
	height = dy;

	if (!width || !height) {
		width = width < 0 ? -width : width;
		height = height < 0 ? -height : height;
		w = width ? width : d->width;
		h = height ? height : d->width;
		msca_draw_write(i, pos, w << 16 | h, d, 0);
		return true;
	}

	w = width;
	h = height;
	if (d->enable && i >= DRAW_SLANTED_NUM) {
		isp_printf(ISP_WARNING_LEVEL, "[Tzn Msca Warn] : line %d not use line\n", i);
		return false;
	}
	if (d->enable) {
		if (h < 0) {
			h = (s16)-height;
			mode = 1;	/* it rises */
		}
		if (w < h) {
			mode += 2;	/* more upright than level */
			slope = (u16)((w << 8) / h);
		} else {
			slope = (u16)((h << 8) / w);
		}
	}
	msca_draw_write(i, pos, (w + 2) << 16 | (h + 2), d,
			DRAW_CTRL_LINE | (mode << 9 | slope) << 16);

	return true;
}

int tisp_msca_set_line(u16 *num, struct tisp_msca_overlay *o)
{
	const struct tisp_msca_draw *d;
	u32 pos, size;
	int i;

	for (i = 0; i < MSCA_DRAW_NUM; i++) {
		if (!(o->draw_changed & 1 << i))
			continue;
		o->draw_changed &= ~(1 << i);
		d = &o->draw[i];
		pos = d->x0 << 16 | d->y0;
		size = d->x1 << 16 | d->y1;
		switch (d->type) {
		case TISP_DRAW_FRAME:
			msca_draw_write(i, pos, size, d, 0);
			break;
		case TISP_DRAW_CORNERS:
			msca_draw_write(i, pos, size, d, d->corner << 16 | d->type << 4);
			break;
		case TISP_DRAW_LINE:
			if (!msca_draw_line(i, d))
				continue;
			break;
		default:
			continue;
		}
		*num += 4;
	}

	return 0;
}

int tisp_msca_set_mask(u16 *num, struct tisp_msca_overlay *o)
{
	const struct tisp_msca_mask *mask;
	u32 bit, reg;
	u8 enable;
	int ch, i;

	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++) {
		enable = 0;
		for (i = 0; i < MSCA_MASK_NUM; i++) {
			mask = &o->mask[ch][i];
			enable |= mask->enable;
			bit = 1 << (ch * MSCA_MASK_NUM + i);
			if (!(o->mask_changed & bit))
				continue;
			o->mask_changed &= ~bit;
			reg = MSCA_CH(ch, CH_MASK(i));
			tisp_msca_ram_write(reg, mask->left << 16 | mask->top);
			tisp_msca_ram_write(reg + 8, mask->colour);
			tisp_msca_ram_write(reg + 4, mask->enable ?
					    mask->width << 16 | mask->height : 0);
			*num += 3;
		}
		mask_en |= enable << ch;
		tisp_msca_ram_write(MSCA_MASK_EN, mask_en);
		*num += 1;
	}

	return 0;
}

int tisp_msca_set_omi_api(int dev, struct tisp_mscaler *m)
{
	struct tisp_msca_overlay *o = &m->overlay;
	u16 num = 0;

	if (msca_dma_busy())
		return 0;

	system_reg_write(MSCA_DMA_CTRL, DMA_FILL);
	if (o->osd_changed)
		tisp_msca_set_osd(&num, o);
	if (o->mask_changed)
		tisp_msca_set_mask(&num, o);
	if (o->draw_changed)
		tisp_msca_set_line(&num, o);
	if (api_offset_flag)
		tisp_msca_ch_curve_write(dev, &num);
	system_reg_write(MSCA_DMA_CTRL, DMA_FILLED);
	system_reg_write(MSCA_DMA_START, (num - 1) << 4 | 1);

	return 0;
}

void tisp_msca_addr_fifo_write(int channel, u32 y, u32 uv)
{
	system_reg_write(MSCA_CH(channel, CH_Y_ADDR), y);
	system_reg_write(MSCA_CH(channel, CH_UV_ADDR), uv);
}

/* the buffers of the last picture; the low bits aren't part of the address */
void tisp_msca_addr_fifo_read(int channel, u32 *y, u32 *uv)
{
	*y = system_reg_read(MSCA_CH(channel, CH_Y_ADDR_DONE)) & ~7;
	*uv = system_reg_read(MSCA_CH(channel, CH_UV_ADDR_DONE)) & ~7;
}

void tisp_msca_ir_init(u32 mode, int num, u32 stride)
{
	system_reg_write(IRSCA_CTRL, num << 16 | mode);
	system_reg_write(IRSCA_STRIDE, stride);
}

void tisp_msca_addr_ir_fifo_read(u32 *addr)
{
	*addr = system_reg_read(IRSCA_ADDR_DONE);
}

void tisp_msca_addr_ir_fifo_write(u32 addr)
{
	system_reg_write(IRSCA_ADDR, addr);
}

int tisp_irsca_write_reg(int dev)
{
	const struct msca_param *param = msca_info[dev]->param;

	system_reg_write(IRSCA_SIZE, (param->ir_height & 0xfff) << 12 | (param->ir_width & 0xfff));
	system_reg_write(IRSCA_RATIO_W, param->ir_ratio_w & 0x7ffff);
	system_reg_write(IRSCA_RATIO_H, param->ir_ratio_h & 0x7ffff);
	system_reg_write(IRSCA_COLOUR, (param->ir_colour[2] & 0x1ff) << 20 |
			 (param->ir_colour[1] & 0x1ff) << 10 | (param->ir_colour[0] & 0x1ff));
	system_reg_write(IRSCA_TRIG, 1);

	return 0;
}

int tisp_irsca_para_calc(int dev)
{
	struct msca_info *info = msca_info[dev];
	struct msca_param *param;
	s32 width, height;

	if (!info)
		return -1;

	param = info->param;
	width = param->ir_width;
	height = param->ir_height;
	param->ir_ratio_w = 0;
	param->ir_ratio_h = 0;
	if (width || height) {
		param->ir_ratio_w = ((s_irsca_width << 14) + width / 2) / width;
		param->ir_ratio_h = ((s_irsca_height << 14) + height / 2) / height;
	}

	return 0;
}

int tisp_msca_init(int dev, u16 width, u16 height)
{
	struct msca_info *info;
	int ch;

	s_irsca_width = width;
	s_irsca_height = height;
	s_msca_width = width;
	s_msca_height = height;

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	msca_info[dev] = info;
	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++)
		mscaHardParTmp[ch] = private_kmalloc(sizeof(*mscaHardParTmp[ch]), GFP_KERNEL);
	if (!info || !mscaHardParTmp[0] || !mscaHardParTmp[1] || !mscaHardParTmp[2]) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d: out of memory\n", __func__, __LINE__);
		tisp_msca_deinit(dev);
		return -ENOMEM;
	}
	memset(info, 0, sizeof(*info));
	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++) {
		memset(mscaHardParTmp[ch], 0, sizeof(*mscaHardParTmp[ch]));
		mscaHardPar[ch] = mscaHardParTmp[ch];
	}
	BUILD_BUG_ON(sizeof(*info->param) != sizeof(tparamsP[dev]->msca));
	BUILD_BUG_ON(sizeof(*info->attr) != sizeof(tparamsP[dev]->msca_attr));
	info->param = (struct msca_param *)tparamsP[dev]->msca;
	info->attr = (struct msca_attr *)tparamsP[dev]->msca_attr;

	tisp_irsca_para_calc(dev);
	tisp_irsca_write_reg(dev);
	system_reg_write(ISP_MSCA_VERSION, MSCA_VERSION);

	tpm_cb[TISP_PM_MSCA].get_regsize = tisp_msca_pm_get_regsize;
	tpm_cb[TISP_PM_MSCA].suspend = tisp_msca_pm_suspend;
	tpm_cb[TISP_PM_MSCA].resume = tisp_msca_pm_resume;

	return 0;
}

int tisp_msca_deinit(int dev)
{
	int ch;

	if (msca_info[dev]) {
		private_kfree(msca_info[dev]);
		msca_info[dev] = NULL;
	}
	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++) {
		if (mscaHardParTmp[ch]) {
			private_kfree(mscaHardParTmp[ch]);
			mscaHardParTmp[ch] = NULL;
		}
	}
	colour_pm_clear(TISP_PM_MSCA);

	return 0;
}

/* the tuning parameters to the hardware */
void tisp_msca_params_update(int dev)
{
	const struct msca_param *param = msca_info[dev]->param;
	int ch;

	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++) {
		if (mscaHardPar[ch]->enable != 1)
			continue;
		tisp_msca_para_calc(dev, ch, mscaHardPar[ch]);
		msca_write_slope(ch, param);
		tisp_msca_curve_calc(dev, ch);
	}
	tisp_msca_ch_curve_write_ctrl(dev);
	tisp_msca_scaling_algorithm(dev);
	system_reg_write(MSCA_TRIG, 1);
	tisp_irsca_para_calc(dev);
	tisp_irsca_write_reg(dev);
}

/*
 * "buf" is as tisp_msca_param_array_get() fills it, but the curves at its end
 * have no place in the tuning parameters: they are calculated.
 */
int tisp_msca_param_array_set(int dev, const void *buf)
{
	struct msca_info *info = msca_info[dev];

	memcpy(info->param, buf, sizeof(*info->param));
	memcpy(info->attr, (const u8 *)buf + sizeof(*info->param), sizeof(*info->attr));
	tisp_msca_params_update(dev);

	return 0;
}

void tisp_irsca_remove(void)
{
	s_irsca_width = 1920;
	s_irsca_height = 1080;
}

void tisp_msca_crop_api(int dev, struct tisp_msca_par *par)
{
	int ch;

	for (ch = 0; ch < MSCA_CHANNEL_NUM; ch++) {
		tisp_msca_para_calc(dev, ch, &par[ch]);
		tisp_msca_curve_calc(dev, ch);
		tisp_msca_init_chx_cfg(dev, ch, &par[ch]);
	}
	system_reg_write(MSCA_TRIG, 1);
	tisp_msca_ch_curve_write_ctrl(dev);
}
