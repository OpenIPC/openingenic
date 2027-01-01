/*
 * T40 black level (BLC) and RGB-IR input correction (GIB): what is not in
 * tiziano-modules.h.
 *
 * "dev" is the pipeline: 0 the main one, 1 the second one.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_LENS_H__
#define __TIZIANO_LENS_H__

#include <linux/types.h>

/* entries of a table over the gain; a gain is log2, .16 */
#define LENS_GAIN_POINTS	11

/* AE's digital gains, 1024 is 1.0; frame: 0 long, 1 short */
int tisp_blc_ae_write_dgain(int dev, int frame, u32 r, u32 g, u32 b);
int tisp_gib_ae_write_dgain(int dev, u32 r, u32 g, u32 b, u32 ir);
/* the infrared level changed */
int tisp_gib_ir_update(int dev, u64 ir);

/* ---- steps of the above and of the functions in tiziano-modules.h ---- */

int tisp_blc_ag_interp(int dev, int frame, u32 again, int force);
int tisp_blc_calc_digital_gain(int dev, int frame);
int tisp_blc_write_reg(int dev, int frame, u32 what);
void tisp_blc_print_tool_para(int dev);
void tisp_blc_print_hard_para(int dev);

int tisp_gib_tool_2_real(int dev);
int tisp_gib_interp_by_gain(int dev, u32 gain, int force);
int tisp_gib_blc_value_to_self_gain(int dev);
int tisp_gib_calc_digital_gain(int dev);
int tisp_gib_interp_by_ir(int dev, u64 ir, u8 force);
int tisp_gib_write_reg(int dev, u32 what);
void tisp_gib_print_tool_para(int dev);
void tisp_gib_print_real_para(int dev);

#endif /* __TIZIANO_LENS_H__ */
