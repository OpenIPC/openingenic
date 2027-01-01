/*
 * HLDC: horizontal lens distortion correction.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-tone.h"

#define HLDC_REG_CTRL		0x9044

u32 hldc_con_par_array[TISP_SENSORS][18] = {
	{ 0, 0, 0, 1, 122, 0, 2246, 887, 0, 0, 0, 122, 0, 2246, 0, 3557, 0, 0 },
	{ 0, 0, 0, 1, 0, 320, 1555, 887, 0, 0, 0, 0, 320, 1555, 0, 3557, 0, 0 },
};

int tisp_hldc_con_par_cfg(u8 vi)
{
	const u32 *p = hldc_con_par_array[vi];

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

/* to the registers, when the hardware turns to this sensor */
void tisp_hldc_all_par_cfg(u8 vi)
{
	tisp_hldc_con_par_cfg(vi);
	system_reg_write(HLDC_REG_CTRL, 3);
}

int tisp_hldc_par_refresh(u8 vi, int enable)
{
	tisp_hldc_con_par_cfg(vi);
	if (enable == 1)
		system_reg_write(HLDC_REG_CTRL, 3);
	return 0;
}

int tiziano_hldc_params_refresh(u8 vi)
{
	memcpy(hldc_con_par_array[vi], tparamsP[vi]->hldc_con_par_array,
	       sizeof(hldc_con_par_array[vi]));
	return 0;
}

int tisp_hldc_init(u8 vi)
{
	tiziano_hldc_params_refresh(vi);
	tisp_hldc_all_par_cfg(vi);
	return 0;
}

int tisp_hldc_param_array_get(u8 vi, void *buf, int *size)
{
	memcpy(buf, hldc_con_par_array[vi], sizeof(hldc_con_par_array[vi]));
	*size = sizeof(hldc_con_par_array[vi]);
	return 0;
}

/* in use from tisp_hldc_all_par_cfg() on */
int tisp_hldc_param_array_set(u8 vi, void *buf)
{
	memcpy(hldc_con_par_array[vi], buf, sizeof(hldc_con_par_array[vi]));
	return 0;
}
