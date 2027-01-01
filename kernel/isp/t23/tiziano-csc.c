/*
 * The RGB to YUV conversion of the output (csc).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include "include/tx-isp-debug.h"
#include "tiziano-modules.h"

#define CSC_BASE	0x6000

static struct tisp_csc csc_manual = {
	.coef = { 306, 601, 117, -173, -339, 512, 512, -429, -83 },
	.y_offset = 0, .uv_offset = 128,
	.y_min = 0, .y_max = 255, .uv_min = 0, .uv_max = 255,
};

static struct tisp_csc csc_bt709_clip = {
	.coef = { 186, 627, 63, -103, -346, 448, 448, -407, -41 },
	.y_offset = 16, .uv_offset = 128,
	.y_min = 16, .y_max = 235, .uv_min = 16, .uv_max = 240,
};

static struct tisp_csc csc_bt709_full = {
	.coef = { 218, 732, 74, -117, -395, 512, 512, -465, -47 },
	.y_offset = 0, .uv_offset = 128,
	.y_min = 0, .y_max = 255, .uv_min = 0, .uv_max = 255,
};

static struct tisp_csc csc_bt601_clip = {
	.coef = { 262, 515, 100, -151, -297, 448, 448, -376, -73 },
	.y_offset = 16, .uv_offset = 128,
	.y_min = 16, .y_max = 235, .uv_min = 16, .uv_max = 240,
};

static struct tisp_csc csc_bt601_full = {
	.coef = { 306, 601, 117, -173, -339, 512, 512, -429, -83 },
	.y_offset = 0, .uv_offset = 128,
	.y_min = 0, .y_max = 255, .uv_min = 0, .uv_max = 255,
};

static const struct tisp_csc *const csc_versions[] = {
	[TISP_CSC_BT601_FULL] = &csc_bt601_full,
	[TISP_CSC_BT601_CLIP] = &csc_bt601_clip,
	[TISP_CSC_BT709_FULL] = &csc_bt709_full,
	[TISP_CSC_BT709_CLIP] = &csc_bt709_clip,
	[TISP_CSC_MANUAL] = &csc_manual,
};

static struct tisp_csc csc_param_current;
static u32 csc_version_now;

/* 1 on success, -1 if there is no such version */
int tisp_set_csc_version(int dev, u8 version)
{
	struct tisp_csc *csc = &csc_param_current;
	const s32 *m = csc->coef;
	int i;

	if (version >= ARRAY_SIZE(csc_versions)) {
		isp_printf(2, " [CSC] Input csc-version is error !!!");
		return -1;
	}

	memcpy(csc, csc_versions[version], sizeof(*csc));
	csc_version_now = version;

	system_reg_write(CSC_BASE, 0x1f);
	/* the hardware knows the signs of the coefficients itself */
	system_reg_write(CSC_BASE + 0x4, 0);
	for (i = 0; i < 3; i++, m += 3)
		system_reg_write(CSC_BASE + 0x10 + i * 4, (abs(m[0]) & 0x3ff) |
				(abs(m[1]) & 0x3ff) << 10 | (abs(m[2]) & 0x3ff) << 20);
	system_reg_write(CSC_BASE + 0x20, (csc->y_offset & 0xff) | (csc->uv_offset & 0xff) << 8);
	system_reg_write(CSC_BASE + 0x30, (csc->uv_min & 0xff) | (csc->uv_max & 0xff) << 8 |
			(csc->y_min & 0xff) << 16 | csc->y_max << 24);

	return 1;
}

int tisp_set_user_csc(int dev, const struct tisp_csc *csc)
{
	memcpy(&csc_manual, csc, sizeof(csc_manual));

	return tisp_set_csc_version(dev, TISP_CSC_MANUAL);
}

void tisp_get_current_csc(int dev, u32 *version, struct tisp_csc *csc)
{
	*version = csc_version_now;
	memcpy(csc, &csc_param_current, sizeof(*csc));
}
