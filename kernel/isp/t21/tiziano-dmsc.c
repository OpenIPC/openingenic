/*
 * Demosaicing (dmsc).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/stddef.h>
#include "tiziano-filters.h"
#include "tiziano-math.h"
#include "tiziano-table.h"
#include "tiziano-tparams.h"

#define DMSC_BASE	0x1000
#define DMSC_UPDATE	DMSC_BASE

/* tuning parameters */
u32 dmsc_uu_np_array[16], dmsc_sp_d_sigma_3_np_array[16],
	dmsc_sp_d_w_wei_np_array[16], dmsc_sp_d_b_wei_np_array[16],
	dmsc_sp_ud_w_wei_np_array[16], dmsc_sp_ud_b_wei_np_array[16],
	dmsc_out_opt, dmsc_hv_thres_1_array[9], dmsc_hv_stren_array[9],
	dmsc_aa_thres_1_array[9], dmsc_aa_stren_array[9],
	dmsc_hvaa_thres_1_array[9], dmsc_hvaa_stren_array[9],
	dmsc_dir_par_array[9], dmsc_uu_thres_array[9], dmsc_uu_stren_array[9],
	dmsc_uu_par_array[3], dmsc_alias_stren_array[9],
	dmsc_alias_thres_1_array[9], dmsc_alias_thres_2_array[9],
	dmsc_alias_dir_thres_array[9], dmsc_alias_par_array[4],
	dmsc_nor_alias_thres_array[9], dmsc_nor_par_array[4],
	dmsc_sp_d_w_stren_array[9], dmsc_sp_d_b_stren_array[9],
	dmsc_sp_d_brig_thres_array[9], dmsc_sp_d_dark_thres_array[9],
	dmsc_sp_d_par_array[8], dmsc_sp_ud_w_stren_array[9],
	dmsc_sp_ud_b_stren_array[9], dmsc_sp_ud_brig_thres_array[9],
	dmsc_sp_ud_dark_thres_array[9], dmsc_sp_ud_par_array[8],
	dmsc_sp_alias_thres_array[9], dmsc_sp_alias_par_array[2],
	dmsc_rgb_dir_thres_array[9], dmsc_rgb_alias_stren_array[9],
	dmsc_rgb_alias_par_array[2], dmsc_fc_alias_stren_array[9],
	dmsc_fc_t1_thres_array[9], dmsc_fc_t1_stren_array[9],
	dmsc_fc_t2_stren_array[9], dmsc_fc_t3_stren_array[9],
	dmsc_fc_par_array[9];

/* the interpolated ones at the current gain */
u32 dmsc_hv_thres_1_intp, dmsc_hv_stren_intp, dmsc_aa_thres_1_intp,
	dmsc_aa_stren_intp, dmsc_hvaa_thres_1_intp, dmsc_hvaa_stren_intp,
	dmsc_uu_thres_intp, dmsc_uu_stren_intp, dmsc_alias_stren_intp,
	dmsc_alias_thres_1_intp, dmsc_alias_thres_2_intp,
	dmsc_alias_dir_thres_intp, dmsc_nor_alias_thres_intp,
	dmsc_sp_d_w_stren_intp, dmsc_sp_d_b_stren_intp,
	dmsc_sp_d_brig_thres_intp, dmsc_sp_d_dark_thres_intp,
	dmsc_sp_ud_w_stren_intp, dmsc_sp_ud_b_stren_intp,
	dmsc_sp_ud_brig_thres_intp, dmsc_sp_ud_dark_thres_intp,
	dmsc_sp_alias_thres_intp, dmsc_rgb_dir_thres_intp,
	dmsc_rgb_alias_stren_intp, dmsc_fc_alias_stren_intp,
	dmsc_fc_t1_thres_intp, dmsc_fc_t1_stren_intp, dmsc_fc_t2_stren_intp,
	dmsc_fc_t3_stren_intp;

/* gain changes below this are ignored */
u32 gain_thres = 256;

static u32 gain_old = TIZ_GAIN_NONE;

static const struct tiz_param dmsc_param[] = {
	TIZ_PARAM_APPLY(dmsc_uu_np_array),
	TIZ_PARAM_APPLY(dmsc_sp_d_sigma_3_np_array),
	TIZ_PARAM_APPLY(dmsc_sp_d_w_wei_np_array),
	TIZ_PARAM_APPLY(dmsc_sp_d_b_wei_np_array),
	TIZ_PARAM_APPLY(dmsc_sp_ud_w_wei_np_array),
	TIZ_PARAM_APPLY(dmsc_sp_ud_b_wei_np_array),
	TIZ_PARAM_APPLY(dmsc_out_opt),
	TIZ_PARAM_APPLY(dmsc_hv_thres_1_array),
	TIZ_PARAM_APPLY(dmsc_hv_stren_array),
	TIZ_PARAM_APPLY(dmsc_aa_thres_1_array),
	TIZ_PARAM_APPLY(dmsc_aa_stren_array),
	TIZ_PARAM_APPLY(dmsc_hvaa_thres_1_array),
	TIZ_PARAM_APPLY(dmsc_hvaa_stren_array),
	TIZ_PARAM_APPLY(dmsc_dir_par_array),
	TIZ_PARAM_APPLY(dmsc_uu_thres_array),
	TIZ_PARAM_APPLY(dmsc_uu_stren_array),
	TIZ_PARAM_APPLY(dmsc_uu_par_array),
	TIZ_PARAM_APPLY(dmsc_alias_stren_array),
	TIZ_PARAM_APPLY(dmsc_alias_thres_1_array),
	TIZ_PARAM_APPLY(dmsc_alias_thres_2_array),
	TIZ_PARAM_APPLY(dmsc_alias_dir_thres_array),
	TIZ_PARAM_APPLY(dmsc_alias_par_array),
	TIZ_PARAM_APPLY(dmsc_nor_alias_thres_array),
	TIZ_PARAM_APPLY(dmsc_nor_par_array),
	TIZ_PARAM_APPLY(dmsc_sp_d_w_stren_array),
	TIZ_PARAM_APPLY(dmsc_sp_d_b_stren_array),
	TIZ_PARAM_APPLY(dmsc_sp_d_brig_thres_array),
	TIZ_PARAM_APPLY(dmsc_sp_d_dark_thres_array),
	TIZ_PARAM_APPLY(dmsc_sp_d_par_array),
	TIZ_PARAM_APPLY(dmsc_sp_ud_w_stren_array),
	TIZ_PARAM_APPLY(dmsc_sp_ud_b_stren_array),
	TIZ_PARAM_APPLY(dmsc_sp_ud_brig_thres_array),
	TIZ_PARAM_APPLY(dmsc_sp_ud_dark_thres_array),
	TIZ_PARAM_APPLY(dmsc_sp_ud_par_array),
	TIZ_PARAM_APPLY(dmsc_sp_alias_thres_array),
	TIZ_PARAM_APPLY(dmsc_sp_alias_par_array),
	TIZ_PARAM_APPLY(dmsc_rgb_dir_thres_array),
	TIZ_PARAM_APPLY(dmsc_rgb_alias_stren_array),
	TIZ_PARAM_APPLY(dmsc_rgb_alias_par_array),
	TIZ_PARAM_APPLY(dmsc_fc_alias_stren_array),
	TIZ_PARAM_APPLY(dmsc_fc_t1_thres_array),
	TIZ_PARAM_APPLY(dmsc_fc_t1_stren_array),
	TIZ_PARAM_APPLY(dmsc_fc_t2_stren_array),
	TIZ_PARAM_APPLY(dmsc_fc_t3_stren_array),
	TIZ_PARAM_APPLY(dmsc_fc_par_array),
};

static const struct tiz_intp dmsc_intp[] = {
	TIZ_INTP(dmsc_hv_thres_1),
	TIZ_INTP(dmsc_hv_stren),
	TIZ_INTP(dmsc_aa_thres_1),
	TIZ_INTP(dmsc_aa_stren),
	TIZ_INTP(dmsc_hvaa_thres_1),
	TIZ_INTP(dmsc_hvaa_stren),
	TIZ_INTP(dmsc_uu_thres),
	TIZ_INTP(dmsc_uu_stren),
	TIZ_INTP(dmsc_alias_stren),
	TIZ_INTP(dmsc_alias_thres_1),
	TIZ_INTP(dmsc_alias_thres_2),
	TIZ_INTP(dmsc_alias_dir_thres),
	TIZ_INTP(dmsc_nor_alias_thres),
	TIZ_INTP(dmsc_sp_d_w_stren),
	TIZ_INTP(dmsc_sp_d_b_stren),
	TIZ_INTP(dmsc_sp_d_brig_thres),
	TIZ_INTP(dmsc_sp_d_dark_thres),
	TIZ_INTP(dmsc_sp_ud_w_stren),
	TIZ_INTP(dmsc_sp_ud_b_stren),
	TIZ_INTP(dmsc_sp_ud_brig_thres),
	TIZ_INTP(dmsc_sp_ud_dark_thres),
	TIZ_INTP(dmsc_sp_alias_thres),
	TIZ_INTP(dmsc_rgb_dir_thres),
	TIZ_INTP(dmsc_rgb_alias_stren),
	TIZ_INTP(dmsc_fc_alias_stren),
	TIZ_INTP(dmsc_fc_t1_thres),
	TIZ_INTP(dmsc_fc_t1_stren),
	TIZ_INTP(dmsc_fc_t2_stren),
	TIZ_INTP(dmsc_fc_t3_stren),
};

static const struct tiz_module dmsc_module = {
	.name = "dmsc",
	.first_id = TISP_ID_dmsc_uu_np_array,
	.offset = offsetof(struct tisp_tparams, cur.dmsc_uu_np_array),
	.param = dmsc_param,
	.param_num = ARRAY_SIZE(dmsc_param),
	.intp = dmsc_intp,
	.intp_num = ARRAY_SIZE(dmsc_intp),
};

int tisp_dmsc_out_opt_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x100, dmsc_out_opt);

	return 0;
}

int tisp_dmsc_uu_np_cfg(void)
{
	tiz_write_curve(DMSC_BASE + 0x94, dmsc_uu_np_array, 16, 16, 1);

	return 0;
}

int tisp_dmsc_sp_d_sigma_3_np_cfg(void)
{
	tiz_write_curve(DMSC_BASE + 0xb4, dmsc_sp_d_sigma_3_np_array, 16, 5, 1);

	return 0;
}

int tisp_dmsc_sp_d_w_wei_np_cfg(void)
{
	tiz_write_curve(DMSC_BASE + 0xc0, dmsc_sp_d_w_wei_np_array, 16, 6, 1);

	return 0;
}

int tisp_dmsc_sp_d_b_wei_np_cfg(void)
{
	tiz_write_curve(DMSC_BASE + 0xd0, dmsc_sp_d_b_wei_np_array, 16, 6, 1);

	return 0;
}

int tisp_dmsc_sp_ud_w_wei_np_cfg(void)
{
	tiz_write_curve(DMSC_BASE + 0xe0, dmsc_sp_ud_w_wei_np_array, 16, 6, 1);

	return 0;
}

int tisp_dmsc_sp_ud_b_wei_np_cfg(void)
{
	tiz_write_curve(DMSC_BASE + 0xf0, dmsc_sp_ud_b_wei_np_array, 16, 6, 1);

	return 0;
}

/* the lower threshold of a pair, 7/8 of the upper one */
static inline u32 dmsc_thres_0(u32 thres_1)
{
	return thres_1 - (thres_1 >> 3);
}

int tisp_dmsc_dir_par_cfg(void)
{
	const u32 *par = dmsc_dir_par_array;

	system_reg_write(DMSC_BASE + 0x10, dmsc_thres_0(dmsc_hv_thres_1_intp) |
			(par[0] - ((int)par[0] >> 3)) << 16);
	system_reg_write(DMSC_BASE + 0x14, dmsc_hv_thres_1_intp | par[0] << 16);
	system_reg_write(DMSC_BASE + 0x20, dmsc_hv_stren_intp | par[2] << 16 |
			par[1] << 24);
	system_reg_write(DMSC_BASE + 0x24, dmsc_aa_thres_1_intp | par[3] << 16);
	system_reg_write(DMSC_BASE + 0x28, dmsc_aa_stren_intp | par[5] << 16 |
			par[4] << 24);
	system_reg_write(DMSC_BASE + 0x2c, dmsc_hvaa_thres_1_intp | par[6] << 16);
	system_reg_write(DMSC_BASE + 0x30, dmsc_hvaa_stren_intp | par[8] << 16 |
			par[7] << 24);

	return 0;
}

int tisp_dmsc_uu_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x8, dmsc_uu_stren_intp |
			dmsc_uu_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0x4, dmsc_uu_par_array[2] |
			dmsc_uu_par_array[1] << 8 | dmsc_uu_par_array[0] << 10);

	return 0;
}

int tisp_dmsc_alias_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0xc, dmsc_alias_dir_thres_intp |
			(dmsc_alias_dir_thres_intp - dmsc_alias_par_array[3]) << 16);
	system_reg_write(DMSC_BASE + 0x34, dmsc_alias_par_array[1] |
			dmsc_alias_par_array[2] << 6 |
			dmsc_alias_par_array[0] << 10 |
			dmsc_alias_stren_intp << 18);
	system_reg_write(DMSC_BASE + 0x38, dmsc_alias_thres_1_intp |
			dmsc_alias_thres_2_intp << 16);

	return 0;
}

int tisp_dmsc_nor_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x3c, dmsc_nor_alias_thres_intp |
			dmsc_nor_par_array[0] << 16);
	system_reg_write(DMSC_BASE + 0x40, dmsc_nor_par_array[3] |
			dmsc_nor_par_array[2] << 6 |
			dmsc_nor_par_array[1] << 16);

	return 0;
}

int tisp_dmsc_sp_d_par_cfg(void)
{
	const u32 *par = dmsc_sp_d_par_array;

	system_reg_write(DMSC_BASE + 0x44, par[3] |
			par[3] << 2 |
			par[3] << 4 |
			par[2] << 6 |
			par[0] << 7 |
			(16 - par[0]) << 12 |
			par[1] << 17 |
			(8 - par[1]) << 21);
	system_reg_write(DMSC_BASE + 0x48, dmsc_sp_d_b_stren_intp |
			dmsc_sp_d_w_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x4c, par[6] |
			par[7] << 16);
	system_reg_write(DMSC_BASE + 0x50, dmsc_sp_d_dark_thres_intp |
			dmsc_sp_d_brig_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0x54, par[4]);
	system_reg_write(DMSC_BASE + 0x58, par[5]);

	return 0;
}

int tisp_dmsc_sp_ud_par_cfg(void)
{
	const u32 *par = dmsc_sp_ud_par_array;

	system_reg_write(DMSC_BASE + 0x5c, par[3] |
			par[3] << 2 |
			par[0] << 4 |
			par[1] << 8 |
			(8 - par[0] - par[1]) << 12 |
			par[2] << 16 |
			(8 - par[2]) << 20);
	system_reg_write(DMSC_BASE + 0x60, dmsc_sp_ud_b_stren_intp |
			dmsc_sp_ud_w_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x64, par[6] |
			par[7] << 16);
	system_reg_write(DMSC_BASE + 0x68, dmsc_sp_ud_dark_thres_intp |
			dmsc_sp_ud_brig_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0x6c, par[4]);
	system_reg_write(DMSC_BASE + 0x70, par[5]);

	return 0;
}

int tisp_dmsc_sp_alias_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x74, dmsc_sp_alias_par_array[0] |
			dmsc_sp_alias_thres_intp << 16);

	return 0;
}

int tisp_dmsc_rgb_alias_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x78, dmsc_rgb_dir_thres_intp |
			dmsc_rgb_alias_par_array[0] << 16);
	system_reg_write(DMSC_BASE + 0x7c, dmsc_rgb_alias_par_array[1] |
			dmsc_rgb_alias_stren_intp << 5 |
			dmsc_sp_alias_par_array[1] << 16);

	return 0;
}

int tisp_dmsc_fc_par_cfg(void)
{
	const u32 *par = dmsc_fc_par_array;
	/* rising thresholds, each a tuned distance above the one before */
	u32 t1 = dmsc_fc_t1_thres_intp;
	u32 t2 = t1 + par[4];
	u32 t3 = t2 + par[5];

	system_reg_write(DMSC_BASE + 0x80, par[8] | dmsc_fc_t2_stren_intp << 7 |
			dmsc_fc_t1_stren_intp << 14 |
			dmsc_fc_alias_stren_intp << 21);
	system_reg_write(DMSC_BASE + 0x84, t1 | par[1] << 16);
	system_reg_write(DMSC_BASE + 0x88, par[3] | par[2] << 16);
	system_reg_write(DMSC_BASE + 0x8c, par[7] | t2 << 16);
	system_reg_write(DMSC_BASE + 0x90, par[0] | par[0] << 6 | par[0] << 16);
	system_reg_write(DMSC_BASE + 0x10c, dmsc_fc_t3_stren_intp);
	system_reg_write(DMSC_BASE + 0x110, t3 | par[0] << 16);
	system_reg_write(DMSC_BASE + 0x114, t2 | t3 << 16);
	system_reg_write(DMSC_BASE + 0x118, min_t(int, t3 + par[6], 0xfff));

	return 0;
}

int tisp_dmsc_intp(u32 gain)
{
	tiz_interpolate(&dmsc_module, gain);

	return 0;
}

int tisp_dmsc_all_reg_refresh(u32 gain)
{
	tisp_dmsc_intp(gain);
	tisp_dmsc_out_opt_cfg();
	tisp_dmsc_uu_np_cfg();
	tisp_dmsc_sp_d_sigma_3_np_cfg();
	tisp_dmsc_sp_d_w_wei_np_cfg();
	tisp_dmsc_sp_d_b_wei_np_cfg();
	tisp_dmsc_sp_ud_w_wei_np_cfg();
	tisp_dmsc_sp_ud_b_wei_np_cfg();
	tisp_dmsc_dir_par_cfg();
	tisp_dmsc_uu_par_cfg();
	tisp_dmsc_alias_par_cfg();
	tisp_dmsc_nor_par_cfg();
	tisp_dmsc_sp_d_par_cfg();
	tisp_dmsc_sp_ud_par_cfg();
	tisp_dmsc_sp_alias_par_cfg();
	tisp_dmsc_rgb_alias_par_cfg();
	tisp_dmsc_fc_par_cfg();

	return 0;
}

int tisp_dmsc_intp_reg_refresh(u32 gain)
{
	tisp_dmsc_intp(gain);
	tisp_dmsc_dir_par_cfg();
	tisp_dmsc_uu_par_cfg();
	tisp_dmsc_alias_par_cfg();
	tisp_dmsc_nor_par_cfg();
	tisp_dmsc_sp_d_par_cfg();
	tisp_dmsc_sp_ud_par_cfg();
	tisp_dmsc_sp_alias_par_cfg();
	tisp_dmsc_rgb_alias_par_cfg();
	tisp_dmsc_fc_par_cfg();

	return 0;
}

/* new gain, 16.16: skipped while it stays within step of the last one */
int tisp_dmsc_par_refresh(u32 gain, u32 step, int update)
{
	if (gain_old == TIZ_GAIN_NONE) {
		gain_old = gain;
		tisp_dmsc_all_reg_refresh(gain);
	} else if (tiz_absdiff(gain, gain_old) >= step) {
		gain_old = gain;
		tisp_dmsc_intp_reg_refresh(gain);
	}
	if (update == 1)
		system_reg_write(DMSC_UPDATE, 1);

	return 0;
}

int tisp_dmsc_refresh(u32 gain)
{
	tisp_dmsc_par_refresh(gain, gain_thres, 0);

	return 0;
}

int tiziano_dmsc_params_refresh(void)
{
	tiz_param_load(&dmsc_module);

	return 0;
}

int tiziano_dmsc_dn_params_refresh(void)
{
	gain_old += TIZ_GAIN_STEP;
	tiziano_dmsc_params_refresh();
	tisp_dmsc_all_reg_refresh(gain_old);

	return 0;
}

int tiziano_dmsc_init(void)
{
	gain_old = TIZ_GAIN_NONE;
	tiziano_dmsc_params_refresh();
	tisp_dmsc_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, 0);

	return 0;
}

int tisp_dmsc_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&dmsc_module, id, buf, size);
}

int tisp_dmsc_param_array_set(int id, void *buf, int *size)
{
	int apply = tiz_param_set(&dmsc_module, id, buf);

	if (apply < 0)
		return -1;
	if (apply)
		tisp_dmsc_all_reg_refresh(gain_old + TIZ_GAIN_STEP);

	return 0;
}
