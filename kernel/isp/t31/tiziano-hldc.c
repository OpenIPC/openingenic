/*
 * HLDC: horizontal lens distortion correction.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-tone.h"

#define HLDC_REG_CTRL		0x9044

u32 hldc_con_par_array[18];

int tisp_hldc_con_par_cfg(void)
{
	const u32 *p = hldc_con_par_array;

	system_reg_write(0x9000, p[3] << 16 | p[2]);
	system_reg_write(0x9004, p[5] << 16 | p[4]);
	system_reg_write(0x9008, p[12] << 16 | p[11]);
	system_reg_write(0x900c, p[6]);
	system_reg_write(0x9010, p[13]);
	system_reg_write(0x9014, p[7]);
	system_reg_write(0x9018, p[15]);
	system_reg_write(0x901c, p[9] << 16 | p[8]);
	system_reg_write(0x9020, p[16] << 16 | p[14]);
	system_reg_write(0x9024, p[10]);
	system_reg_write(0x9028, p[17]);
	return 0;
}

int tisp_hldc_par_refresh(int enable)
{
	tisp_hldc_con_par_cfg();
	if (enable == 1)
		system_reg_write(HLDC_REG_CTRL, 3);
	return 0;
}

int tiziano_hldc_params_refresh(void)
{
	memcpy(hldc_con_par_array, tparams.cur.hldc_con_par_array, sizeof(hldc_con_par_array));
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
		isp_printf(2, "%s,%d: hldc not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}

	memcpy(buf, hldc_con_par_array, sizeof(hldc_con_par_array));
	*size = sizeof(hldc_con_par_array);
	return 0;
}

int tisp_hldc_param_array_set(int id, void *buf, int *size)
{
	if (id != TISP_ID_hldc_con_par_array) {
		isp_printf(2, "%s,%d: hldc not support param id %d\n", __func__, __LINE__, id);
		return -1;
	}

	memcpy(hldc_con_par_array, buf, sizeof(hldc_con_par_array));
	tisp_hldc_par_refresh(1);
	*size = sizeof(hldc_con_par_array);
	return 0;
}
