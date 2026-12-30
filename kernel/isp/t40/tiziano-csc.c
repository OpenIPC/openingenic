/*
 * The RGB to YUV conversion of the output (csc).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"

#define CSC_BASE(dev)	(0xd000 + (dev) * 0x80)
#define CSC_CTRL	0x00
#define CSC_COEF_Y	0x10	/* 10 bits each for R, G and B */
#define CSC_COEF_U	0x14
#define CSC_COEF_V	0x18
#define CSC_OFFSET	0x20	/* of luma and chroma */
#define CSC_CLIP	0x30	/* min and max of chroma and luma */

static struct tisp_csc_attr csc_attr_inter[2];

int tisp_set_csc_version(int dev, int version)
{
	static const struct {
		u32 coef[3];
		u32 offset;
		u32 clip;
	} csc[] = {
		[TISP_CSC_BT601_FULL] = {
			{ 0x07596532, 0x20054cad, 0x0536b600 }, 0x8000, 0xff00ff00 },
		[TISP_CSC_BT601_CLIP] = {
			{ 0x06481107, 0x1c24a898, 0x0495e5c2 }, 0x8010, 0xeb10f010 },
		[TISP_CSC_BT709_FULL] = {
			{ 0x04ab70da, 0x20062c75, 0x02f74600 }, 0x8000, 0xff00ff00 },
		[TISP_CSC_BT709_CLIP] = {
			{ 0x03f9d4bb, 0x1c256c67, 0x029661c2 }, 0x8010, 0xeb10f010 },
	};
	u32 reg = CSC_BASE(dev);

	if (version < 0 || version >= ARRAY_SIZE(csc)) {
		isp_printf(ISP_ERROR_LEVEL, "%s:%d:Not support this csc version!!!\n",
			   __func__, __LINE__);
		return -1;
	}

	system_reg_write(reg + CSC_COEF_Y, csc[version].coef[0]);
	system_reg_write(reg + CSC_COEF_U, csc[version].coef[1]);
	system_reg_write(reg + CSC_COEF_V, csc[version].coef[2]);
	system_reg_write(reg + CSC_OFFSET, csc[version].offset);
	system_reg_write(reg + CSC_CLIP, csc[version].clip);
	csc_attr_inter[dev].version = version;

	return 0;
}

/* the hardware knows the signs of the coefficients itself */
static u32 csc_coef(const s32 *m)
{
	return abs(m[0]) | abs(m[1]) << 10 | abs(m[2] << 20);
}

int tisp_csc_set_attr(int dev, const struct tisp_csc_attr *attr)
{
	u32 reg = CSC_BASE(dev);

	if (attr->version != TISP_CSC_USER)
		return tisp_set_csc_version(dev, attr->version);

	system_reg_write(reg + CSC_COEF_Y, csc_coef(&attr->coef[0]));
	system_reg_write(reg + CSC_COEF_U, csc_coef(&attr->coef[3]));
	system_reg_write(reg + CSC_COEF_V, csc_coef(&attr->coef[6]));
	system_reg_write(reg + CSC_OFFSET, attr->y_offset | attr->uv_offset << 8);
	system_reg_write(reg + CSC_CLIP, attr->uv_min | attr->uv_max << 8 |
			 attr->y_min << 16 | attr->y_max << 24);
	memcpy(&csc_attr_inter[dev], attr, sizeof(*attr));

	return 0;
}

/* the coefficients are only told if they are the user's */
void tisp_csc_get_attr(int dev, struct tisp_csc_attr *attr)
{
	const struct tisp_csc_attr *now = &csc_attr_inter[dev];

	if (now->version == TISP_CSC_USER) {
		memcpy(attr, now, sizeof(*attr));
	} else {
		memset(attr, 0, sizeof(*attr));
		attr->version = now->version;
	}
}

/* the sensor sends YUV: pass it on */
int tisp_yuv_input_set_csc_version(int dev)
{
	u32 reg = CSC_BASE(dev);

	system_reg_write(reg + CSC_COEF_Y, system_reg_read(reg + CSC_COEF_Y));
	system_reg_write(reg + CSC_COEF_U, system_reg_read(reg + CSC_COEF_U));
	system_reg_write(reg + CSC_COEF_V, system_reg_read(reg + CSC_COEF_V));
	system_reg_write(reg + CSC_OFFSET, 0);
	system_reg_write(reg + CSC_CLIP, system_reg_read(reg + CSC_CLIP));
	system_reg_write(reg + CSC_CTRL, 0xffffffff);

	return 0;
}
