/*
 * The RGB to YUV conversion of the output (csc), and the conversion of the range
 * of its values (csccr).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"

#define CSC_TRIG	0xd000
#define CSC_CTRL	0xd004
#define CSC_COEF_Y	0xd010	/* 10 bits each for R, G and B */
#define CSC_COEF_U	0xd014
#define CSC_COEF_V	0xd018
#define CSC_OFFSET	0xd020	/* of luma and chroma */
#define CSC_CLIP	0xd030	/* min and max of chroma and luma */
#define CSC_REG_FIRST	0xd010
#define CSC_REG_LAST	0xd034

#define CSCCR_GAIN	0xf08e0	/* of luma and chroma, 10 fraction bits */
#define CSCCR_Y_RANGE	0xf08e4	/* input minimum, output range and minimum */
#define CSCCR_UV_RANGE	0xf08e8	/* the output's, off 128 */
#define CSCCR_ENABLE	0xf08ec
#define CSCCR_TRIG	0xf0010
#define CSCCR_GAIN_MAX	0x7ff

static struct csc_info CSC_BT601_FULL = {
	.version = CSC_VERSION_BT601_FULL,
	.rgb2yuv = {
		{ 19595, 38470, 7471, -11058, -21710, 32768, 32768, -27439, -5329 },
		{ 0, 128 }, 0, 255, 0, 255
	},
	.yuv2rgb = {
		{ 65536, 0, 91881, 65536, -22553, -46802, 65536, 116130, 0 },
		{ 0, 128 }, 0, 255, 0, 255
	},
};

static struct csc_info CSC_BT601_LIMITED = {
	.version = CSC_VERSION_BT601_LIMITED,
	.rgb2yuv = {
		{ 16829, 33039, 6416, -9714, -19071, 28784, 28784, -24103, -4681 },
		{ 16, 128 }, 16, 235, 16, 240
	},
	.yuv2rgb = {
		{ 76309, 0, 104597, 76309, -25675, -53279, 76309, 132201, 0 },
		{ 16, 128 }, 16, 235, 16, 240
	},
};

static struct csc_info CSC_BT709_FULL = {
	.version = CSC_VERSION_BT709_FULL,
	.rgb2yuv = {
		{ 13933, 46871, 4732, -7509, -25259, 32768, 32768, -29763, -3005 },
		{ 0, 128 }, 0, 255, 0, 255
	},
	.yuv2rgb = {
		{ 65536, 0, 103206, 65536, -12276, -30679, 65536, 121609, 0 },
		{ 0, 128 }, 0, 255, 0, 255
	},
};

static struct csc_info CSC_BT709_LIMITED = {
	.version = CSC_VERSION_BT709_LIMITED,
	.rgb2yuv = {
		{ 11966, 40254, 4064, -6596, -22189, 28784, 28784, -26145, -2639 },
		{ 16, 128 }, 16, 235, 16, 240
	},
	.yuv2rgb = {
		{ 76309, 0, 117489, 76309, -13975, -34925, 76309, 138438, 0 },
		{ 16, 128 }, 16, 235, 16, 240
	},
};

static struct csc_info CSC_BT2020_FULL = {
	.version = CSC_VERSION_BT2020_FULL,
	.rgb2yuv = {
		{ 17216, 44433, 3886, -9151, -23617, 32768, 32768, -30133, -2635 },
		{ 0, 128 }, 0, 255, 0, 255
	},
	.yuv2rgb = {
		{ 65536, 0, 96639, 65536, -10784, -37444, 65536, 123299, 0 },
		{ 0, 128 }, 0, 255, 0, 255
	},
};

static struct csc_info CSC_BT2020_LIMITED = {
	.version = CSC_VERSION_BT2020_LIMITED,
	.rgb2yuv = {
		{ 14786, 38160, 3338, -8038, -20746, 28784, 28784, -26469, -2315 },
		{ 16, 128 }, 16, 235, 16, 240
	},
	.yuv2rgb = {
		{ 76309, 0, 110014, 76309, -12277, -42626, 76309, 140363, 0 },
		{ 16, 128 }, 16, 235, 16, 240
	},
};

/* the user's; BT709 until then */
static struct csc_info CSC_USER = {
	.version = CSC_VERSION_USER,
	.rgb2yuv = {
		{ 13933, 46871, 4732, -7509, -25259, 32768, 32768, -29763, -3005 },
		{ 0, 128 }, 0, 255, 0, 255
	},
	.yuv2rgb = {
		{ 65536, 0, 103206, 65536, -12276, -30679, 65536, 121609, 0 },
		{ 0, 128 }, 0, 255, 0, 255
	},
};

static struct csccr_info CSCCR_API_INFO = { 0, 0, 255, 0, 255, 0, 255, 0, 255 };
static u32 csc_version_now;

int tisp_csc_pm_get_regsize(int dev, u32 *num)
{
	*num += (CSC_REG_LAST - CSC_REG_FIRST) / 4 + 1;

	return 0;
}

int tisp_csc_pm_resume(int dev)
{
	system_reg_write(CSC_CTRL, 0);
	system_reg_write(CSC_TRIG, 0xffffffff);

	return 0;
}

int tisp_csc_pm_suspend(int dev, u32 **buf)
{
	colour_pm_save(buf, CSC_REG_FIRST, CSC_REG_LAST);

	return 0;
}

/* 10 fraction bits */
static void csc_write_row(u32 reg, const s32 *coef)
{
	u32 r = csc_coef(coef[0], 6), g = csc_coef(coef[1], 6), b = csc_coef(coef[2], 6);

	system_reg_write(reg, (r & 0x3ff) | (g & 0x3ff) << 10 | (b & 0x3ff) << 20);
}

int tisp_set_csc_version(int version)
{
	const struct csc_info *info;
	const struct csc_matrix *m;

	csc_version_now = version;
	switch (version) {
	case CSC_VERSION_BT601_FULL:
		info = &CSC_BT601_FULL;
		break;
	case CSC_VERSION_BT601_LIMITED:
		info = &CSC_BT601_LIMITED;
		break;
	case CSC_VERSION_BT709_FULL:
		info = &CSC_BT709_FULL;
		break;
	case CSC_VERSION_BT709_LIMITED:
		info = &CSC_BT709_LIMITED;
		break;
	case CSC_VERSION_BT2020_FULL:
		info = &CSC_BT2020_FULL;
		break;
	case CSC_VERSION_BT2020_LIMITED:
		info = &CSC_BT2020_LIMITED;
		break;
	case CSC_VERSION_USER:
		info = &CSC_USER;
		break;
	default:
		isp_printf(ISP_WARNING_LEVEL, "%s:%d ~~~~~~~~\n", __func__, __LINE__);
		info = &CSC_BT601_FULL;
		break;
	}

	m = &info->rgb2yuv;
	system_reg_write(CSC_TRIG, 0x1f);
	system_reg_write(CSC_CTRL, 0);
	csc_write_row(CSC_COEF_Y, &m->coef[0]);
	csc_write_row(CSC_COEF_U, &m->coef[3]);
	csc_write_row(CSC_COEF_V, &m->coef[6]);
	system_reg_write(CSC_OFFSET, m->offset[0] | m->offset[1] << 8);
	system_reg_write(CSC_CLIP, m->uv_max << 8 | m->y_min << 16 | m->uv_min | m->y_max << 24);
	system_reg_write(CSC_CTRL, 0);
	system_reg_write(CSC_TRIG, 0xffffffff);

	tpm_cb[TISP_PM_CSC].get_regsize = tisp_csc_pm_get_regsize;
	tpm_cb[TISP_PM_CSC].suspend = tisp_csc_pm_suspend;
	tpm_cb[TISP_PM_CSC].resume = tisp_csc_pm_resume;

	return 0;
}

/* the input is YUV already: pass it on */
void tisp_csc_yuv_dmo(void)
{
	system_reg_write(CSC_CTRL, 0);
	system_reg_write(CSC_COEF_Y, 0x3ff);
	system_reg_write(CSC_COEF_U, 0x3ff << 10);
	system_reg_write(CSC_COEF_V, 0x3ff << 20);
	system_reg_write(CSC_OFFSET, 0);
	system_reg_write(CSC_CLIP, 0xff00ff00);
	system_reg_write(CSC_TRIG, 0xffffffff);
}

static void csccr_write(u32 gain, u32 y_range, u32 uv_range)
{
	system_reg_write(CSCCR_GAIN, gain);
	system_reg_write(CSCCR_Y_RANGE, y_range);
	system_reg_write(CSCCR_UV_RANGE, uv_range);
	system_reg_write(CSCCR_ENABLE, 1);
	system_reg_write(CSCCR_TRIG, 1);
}

void tisp_csccr_default_mode(void)
{
	csccr_write(0x4000400, 0xff00, 0x7f0180);
}

/* limited to full range */
void tisp_csccr_range_stretch_mode(void)
{
	csccr_write(0x48e04a8, 0xff10, 0x7f0180);
}

/* full to limited range */
void tisp_csccr_range_compress_mode(void)
{
	csccr_write(0x384036f, 0x10db00, 0x700190);
}

int tisp_csc_api_set(int dev, const struct csc_info *info)
{
	csc_version_now = info->version;
	if (info->version == CSC_VERSION_KEEP)
		return -1;
	if (info->version == CSC_VERSION_USER)
		memcpy(&CSC_USER, info, sizeof(CSC_USER));
	tisp_set_csc_version(csc_version_now);

	return 0;
}

int tisp_csc_api_get(int dev, struct csc_info *info)
{
	const struct csc_info *now;

	info->version = csc_version_now;
	switch (csc_version_now) {
	case CSC_VERSION_BT601_FULL:
		now = &CSC_BT601_FULL;
		break;
	case CSC_VERSION_BT601_LIMITED:
		now = &CSC_BT601_LIMITED;
		break;
	case CSC_VERSION_BT709_FULL:
		now = &CSC_BT709_FULL;
		break;
	case CSC_VERSION_BT709_LIMITED:
		now = &CSC_BT709_LIMITED;
		break;
	case CSC_VERSION_BT2020_FULL:
		now = &CSC_BT2020_FULL;
		break;
	case CSC_VERSION_BT2020_LIMITED:
		now = &CSC_BT2020_LIMITED;
		break;
	case CSC_VERSION_USER:
		now = &CSC_USER;
		break;
	default:
		isp_printf(ISP_WARNING_LEVEL, "%s:%d: have no this csc version!!!\n",
			   __func__, __LINE__);
		now = &CSC_BT601_FULL;
		break;
	}
	memcpy(info, now, sizeof(*info));

	return 0;
}

/* the gain from one range to another, rounded */
static int csccr_gain(int in, int out)
{
	int gain = ((out << 10) + in / 2) / in;

	return gain > CSCCR_GAIN_MAX ? CSCCR_GAIN_MAX : gain;
}

int tisp_csccr_api_set(int dev, const struct csccr_info *info)
{
	int y_gain, uv_gain;

	switch (info->mode) {
	case 0:
		tisp_csccr_default_mode();
		break;
	case 1:
		tisp_csccr_range_stretch_mode();
		break;
	case 2:
		tisp_csccr_range_compress_mode();
		break;
	case 3:
		if (info->y_in_max < info->y_in_min || info->y_out_max < info->y_out_min ||
		    info->uv_in_max < info->uv_in_min || info->uv_out_max < info->uv_out_min) {
			isp_printf(ISP_WARNING_LEVEL,
				   "\n CSCCR API SET DATA ERROR ! MIN-VALUE > MAX-VALUE \n");
			return -1;
		}
		memcpy(&CSCCR_API_INFO, info, sizeof(CSCCR_API_INFO));
		y_gain = csccr_gain(info->y_in_max - info->y_in_min,
				    info->y_out_max - info->y_out_min);
		uv_gain = csccr_gain(info->uv_in_max - info->uv_in_min,
				     info->uv_out_max - info->uv_out_min);
		csccr_write((uv_gain & 0x7ff) << 16 | (y_gain & 0x7ff),
			    ((info->y_out_max - info->y_out_min) << 8 & 0xffff) |
			    info->y_out_min << 16 | info->y_in_min,
			    ((info->uv_out_max - 128) & 0x1ff) << 16 |
			    ((info->uv_out_min - 128) & 0x1ff));
		break;
	}

	return 0;
}

int tisp_csccr_api_get(int dev, struct csccr_info *info)
{
	memcpy(info, &CSCCR_API_INFO, sizeof(*info));

	return 0;
}
