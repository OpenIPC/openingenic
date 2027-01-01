/*
 * HLDC: horizontal lens distortion correction.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bitops.h>
#include <linux/string.h>
#include "tiziano-filters.h"
#include "tiziano-tparams.h"

#define HLDC_BASE		0x2200
#define HLDC_CTRL		HLDC_BASE
#define HLDC_CTRL_EN		0x3
#define HLDC_CTRL_UPDATE	0x11	/* the registers take effect */

/* the ISP's top registers and the scaler's state, for a change on the fly */
#define HLDC_ISP_START		0x100
#define HLDC_ISP_RUN_MODE	0x104
#define HLDC_ISP_HOLD		0x11
#define HLDC_ISP_RUN		0x10
#define HLDC_MSCA_STATE		0x2390
#define HLDC_MSCA_IDLE		BIT(12)

u32 hldc_con_par_array[18];

static void hldc_update(void)
{
	system_reg_write(HLDC_CTRL,
			(system_reg_read(HLDC_CTRL) & ~0xff) | HLDC_CTRL_UPDATE);
}

int tisp_hldc_con_par_cfg(void)
{
	const u32 *p = hldc_con_par_array;

	system_reg_write(HLDC_CTRL, (system_reg_read(HLDC_CTRL) & HLDC_CTRL_EN) |
			p[0] << 8 | p[1] << 12 | p[2] << 16 | p[3] << 20);
	system_reg_write(HLDC_BASE + 0x4, p[4] | p[5] << 16);
	system_reg_write(HLDC_BASE + 0x8, p[11] | p[12] << 16);
	system_reg_write(HLDC_BASE + 0xc, p[6]);
	system_reg_write(HLDC_BASE + 0x10, p[13]);
	system_reg_write(HLDC_BASE + 0x14, p[7]);
	system_reg_write(HLDC_BASE + 0x18, p[14]);
	system_reg_write(HLDC_BASE + 0x1c, p[8] | p[9] << 16);
	system_reg_write(HLDC_BASE + 0x20, p[15] | p[16] << 16);
	system_reg_write(HLDC_BASE + 0x24, p[10]);
	system_reg_write(HLDC_BASE + 0x28, p[17]);

	return 0;
}

int tisp_hldc_par_refresh(int update)
{
	tisp_hldc_con_par_cfg();
	if (update == 1)
		hldc_update();

	return 0;
}

int tiziano_hldc_params_refresh(void)
{
	memcpy(hldc_con_par_array, tparams.cur.hldc_con_par_array,
	       sizeof(hldc_con_par_array));

	return 0;
}

int tiziano_hldc_init(void)
{
	tiziano_hldc_params_refresh();

	return tisp_hldc_par_refresh(1);
}

int tisp_hldc_param_array_get(int id, void *buf, int *size)
{
	if (id != TISP_ID_hldc_con_par_array) {
		isp_printf(2, "hldc not support param id %d\n", id);
		return -1;
	}

	memcpy(buf, hldc_con_par_array, sizeof(hldc_con_par_array));
	*size = sizeof(hldc_con_par_array);

	return 0;
}

int tisp_hldc_param_array_set(int id, void *buf, int *size)
{
	int retry;

	if (id != TISP_ID_hldc_con_par_array) {
		isp_printf(2, "hldc not support param id %d\n", id);
		return -1;
	}

	memcpy(hldc_con_par_array, buf, sizeof(hldc_con_par_array));

	/* the pipeline has to be idle for a change, but do not wait forever */
	system_reg_write(HLDC_ISP_RUN_MODE, HLDC_ISP_HOLD);
	for (retry = 60; retry; retry--)
		if (system_reg_read(HLDC_MSCA_STATE) & HLDC_MSCA_IDLE)
			break;
	tisp_hldc_par_refresh(1);
	system_reg_write(HLDC_ISP_RUN_MODE, HLDC_ISP_RUN);
	system_reg_write(HLDC_ISP_START, 1);

	return 0;
}
