/*
 * T41 black level (BLC), green balance and RGB-IR input correction (GIB), and
 * lens shading correction (LSC).
 *
 * "dev" is the pipeline: 0 the main one, 1 the second one. Gains over a table
 * are log2, .16.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_LENS_H__
#define __TIZIANO_LENS_H__

#include <linux/kernel.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include "tiziano-core.h"
#include "tiziano-modules.h"

/* entries of a table over the gain */
#define LENS_GAIN_POINTS	11

/* ---- black level ---- */

enum tisp_blc_frame { BLC_LONG, BLC_SHORT, BLC_FRAMES };
enum { BLC_R, BLC_GR, BLC_GB, BLC_B, BLC_COLOURS };

/* a user's black levels, for both frames */
struct tisp_blc_attr {
	u16 manual;
	u16 blc[BLC_COLOURS];
};

int tisp_blc_init(int dev, const struct tisp_sensor_info *sensor);
int tisp_blc_deinit(int dev);
int tisp_blc_dn_params_refresh(int dev);
int tisp_blc_param_array_get(int dev, void *buf, u32 *size);
int tisp_blc_param_array_set(int dev, const void *buf);
int tisp_blc_again_update(int dev, int frame, u64 again);
/* AE's digital gains, 1024 is 1.0 */
int tisp_blc_ae_write_dgain(int dev, int frame, u32 r, u32 g, u32 b);
int tisp_blc_api_set(int dev, const struct tisp_blc_attr *attr);
int tisp_blc_api_get(int dev, struct tisp_blc_attr *attr);

/* steps of the above */
int tisp_blc_calc_self_gain(int r, int gr, int gb, int b);
void tisp_blc_rgb2channel(int dev, int frame);
int tisp_blc_write_reg(int dev, int frame);
int tisp_blc_ag_interp(int dev, int frame);
int tisp_blc_pm_get_regsize(int dev, u32 *num);
int tisp_blc_pm_suspend(int dev, u32 **buf);
int tisp_blc_pm_resume(int dev);

/* ---- green balance, RGB-IR ---- */

enum { GIB_R, GIB_GR, GIB_GB, GIB_B, GIB_IR, GIB_COLOURS };

struct tisp_gib_attr {
	u16 manual;
	u16 blc[GIB_COLOURS];
};

int tisp_gib_init(int dev, const struct tisp_sensor_info *sensor);
int tisp_gib_deinit(int dev);
int tisp_gib_dn_params_refresh(int dev, int night);
int tisp_gib_param_array_get(int dev, void *buf, u32 *size);
int tisp_gib_param_array_set(int dev, const void *buf);
int tisp_gib_a_gain_update(int dev, u64 again);
int tisp_gib_ir_hist_update(void);
int tisp_gib_ae_write_dgain(int dev, u32 r, u32 g, u32 b, u32 ir);
int tisp_gib_api_set_blc(int dev, const struct tisp_gib_attr *attr);
int tisp_gib_api_get_blc(int dev, struct tisp_gib_attr *attr);

/* what tisp_gib_write_reg() is to write */
enum tisp_gib_write { GIB_WRITE_ALL, GIB_WRITE_CONFIG, GIB_WRITE_BLC, GIB_WRITE_DEIR };

int tisp_gib_calc_self_gain(int dev, int r, int gr, int gb, u16 b, u16 ir);
void tisp_gib_rgb2channel(int dev);
int tisp_gib_write_reg(int dev, u32 what);
int tisp_gib_interp_by_again(int dev, u32 again, int force);
int tisp_gib_interp_by_ir(int dev);
int tisp_gib_pm_get_regsize(int dev, u32 *num);
int tisp_gib_pm_suspend(int dev, u32 **buf);
int tisp_gib_pm_resume(int dev);

/* ---- lens shading ---- */

/* the parts of the parameters, as the tuning tool sends them */
enum tisp_lsc_part { LSC_PART_HEAD, LSC_PART_RING, LSC_PART_MESH0, LSC_PART_MESH1, LSC_PART_MESH2 };

int tisp_lsc_init(int dev, const struct tisp_sensor_info *sensor);
int tisp_lsc_deinit(int dev);
int tisp_lsc_dn_params_refresh(int dev);
int tisp_lsc_wdr_en(int dev, int enable);
int tisp_lsc_param_array_get(int dev, void *buf, u32 *size);
int tisp_lsc_param_array_set(int dev, int part, const void *buf);
int tisp_lsc_gain_update(int dev, u64 gain);
int tisp_lsc_ct_update(int dev, u64 ct);
int tisp_lsc_mirror_flip(int width, int height, u32 flip, u32 mirror);

/* what tisp_lsc_write_reg() is to write */
enum tisp_lsc_write { LSC_WRITE_ALL, LSC_WRITE_STRENGTH, LSC_WRITE_SCALE };

int tisp_lsc_lut_valid_judge(int height, int width, u32 mesh_h, u32 mesh_w, u16 half_stride);
void tisp_lsc_prepare_write_lut(int dev);
int tisp_lsc_real_write_lut(int dev);
int tisp_lsc_write_reg(int dev, u32 what);
int tisp_lsc_fra_down_interrupt(void);
u16 tisp_lsc_itp(int a, int b, int weight);
int tisp_lsc_ct_interp(int dev, u32 ct, int force);
int tisp_lsc_gain_interp(int dev, u32 gain, int force);
void lsc_exchange_data(u16 *lut, int a, int b);
int tisp_lsc_pm_get_regsize(int dev, u32 *num);
int tisp_lsc_pm_suspend(int dev, u32 **buf);
int tisp_lsc_pm_resume(int dev);

extern spinlock_t lsc_slock[TISP_PIPE_NUM];	/* the packed table */
extern u32 lsc_color;				/* not used, as the next one */
extern u32 lsc_reg_para_type;

/* ---- for BLC and GIB ---- */

#define LENS_GAIN_ONE	0x400	/* a digital gain of 1.0 */
#define LENS_GAIN_BITS	15	/* of the register fields */

/* the gain that gives the full range again after a black level, 4096 is 1.0, not over 2.0 */
static inline int lens_self_gain(int blc)
{
	u32 gain;

	if (blc >> 11)
		return 0x2000;
	gain = (0x1000 << 13) / (0x1000 - blc);

	return (gain >> 1) + (gain & 1);
}

/* the product of a self gain and AE's gain, .10; 32 bits are used of it */
static inline u32 lens_mult_gain(u32 self_gain, u32 gain)
{
	return tisp_round_int64(self_gain * gain, 12);
}

/* large gains go to the hardware shifted down; it shifts them up again by 0..3 */
static inline int lens_gain_shift(u32 max)
{
	if (max >> (LENS_GAIN_BITS + 2))
		return 3;

	return max >> (LENS_GAIN_BITS + 1) ? 2 : max >> LENS_GAIN_BITS;
}

/* the value of a register field; the least one is 1.0 before the shift of the hardware */
static inline u32 lens_gain_field(u32 gain, int shift)
{
	if (shift == 3)
		return 0x4000;
	if (shift)
		gain = tisp_round_int64(gain, shift);

	return max_t(u32, gain, LENS_GAIN_ONE << shift) & 0x7fff;
}

static inline void lens_write_pair(u32 reg, u16 low, u16 high, u32 mask)
{
	system_reg_write(reg, (high & mask) << 16 | (low & mask));
}

#endif /* __TIZIANO_LENS_H__ */
