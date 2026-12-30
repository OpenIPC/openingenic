/*
 * Demosaicing (dmsc).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define DMSC_BASE	0x4800
#define DMSC_UPDATE	(DMSC_BASE + 0x19c)

/* tuning parameters */
u32 dmsc_uu_np_array[16], dmsc_r_deir_array[8], dmsc_g_deir_array[8],
	dmsc_b_deir_array[8], dmsc_sp_d_sigma_3_np_array[16],
	dmsc_sp_d_w_wei_np_array[22], dmsc_sp_d_b_wei_np_array[22],
	dmsc_sp_ud_w_wei_np_array[22], dmsc_sp_ud_b_wei_np_array[22], dmsc_out_opt,
	dmsc_hv_thres_1_array[9], dmsc_hv_stren_array[9], dmsc_aa_thres_1_array[9],
	dmsc_aa_stren_array[9], dmsc_hvaa_thres_1_array[9], dmsc_hvaa_stren_array[9],
	dmsc_dir_par_array[9], dmsc_uu_thres_array[9], dmsc_uu_stren_array[9],
	dmsc_uu_par_array[4], dmsc_alias_stren_array[9], dmsc_alias_thres_1_array[9],
	dmsc_alias_thres_2_array[9], dmsc_alias_dir_thres_array[9],
	dmsc_alias_par_array[4], dmsc_nor_alias_thres_array[9], dmsc_nor_par_array[4],
	dmsc_sp_d_w_stren_array[9], dmsc_sp_d_b_stren_array[9],
	dmsc_sp_d_brig_thres_array[9], dmsc_sp_d_dark_thres_array[9],
	dmsc_sp_d_v2_win5_thres_array[9], dmsc_sp_d_flat_stren_array[9],
	dmsc_sp_d_flat_thres_array[9], dmsc_sp_d_oe_stren_array[9],
	dmsc_sp_d_par_array[11], dmsc_sp_ud_w_stren_array[9],
	dmsc_sp_ud_b_stren_array[9], dmsc_sp_ud_brig_thres_array[9],
	dmsc_sp_ud_dark_thres_array[9], dmsc_sp_ud_std_stren_array[9],
	dmsc_sp_ud_std_thres_array[9], dmsc_sp_ud_flat_thres_array[9],
	dmsc_sp_ud_flat_stren_array[9], dmsc_sp_ud_oe_stren_array[9],
	dmsc_sp_ud_par_array[13], dmsc_sp_ud_v1_v2_par_array[10],
	dmsc_sp_alias_thres_array[9], dmsc_sp_alias_par_array[2],
	dmsc_rgb_dir_thres_array[9], dmsc_rgb_alias_stren_array[9],
	dmsc_rgb_alias_par_array[2], dmsc_fc_alias_stren_array[9],
	dmsc_fc_t1_thres_array[9], dmsc_fc_t1_stren_array[9], dmsc_fc_t2_stren_array[9],
	dmsc_fc_t3_stren_array[9], dmsc_fc_lum_stren_array[9],
	dmsc_fc_lum_thres_array[9], dmsc_fc_par_array[10], dmsc_deir_oe_en[2],
	dmsc_deir_rgb_ir_oe_slope[5], dmsc_deir_fusion_thres_array[9],
	dmsc_deir_fusion_stren_array[9], dmsc_sp_d_ns_thres_array[9],
	dmsc_sp_ud_ns_thres_array[9], dmsc_sp_d_ud_ns_opt[2],
	dmsc_uu_thres_wdr_array[9], dmsc_uu_stren_wdr_array[9],
	dmsc_sp_d_w_stren_wdr_array[9], dmsc_sp_d_b_stren_wdr_array[9],
	dmsc_sp_ud_w_stren_wdr_array[9], dmsc_sp_ud_b_stren_wdr_array[9],
	dmsc_awb_gain[3];

/* the interpolated ones at the current gain */
u32 dmsc_hv_thres_1_intp, dmsc_hv_stren_intp, dmsc_aa_thres_1_intp, dmsc_aa_stren_intp,
	dmsc_hvaa_thres_1_intp, dmsc_hvaa_stren_intp, dmsc_uu_thres_intp,
	dmsc_uu_stren_intp, dmsc_alias_stren_intp, dmsc_alias_thres_1_intp,
	dmsc_alias_thres_2_intp, dmsc_alias_dir_thres_intp, dmsc_nor_alias_thres_intp,
	dmsc_sp_d_w_stren_intp, dmsc_sp_d_b_stren_intp, dmsc_sp_d_brig_thres_intp,
	dmsc_sp_d_dark_thres_intp, dmsc_sp_ud_w_stren_intp, dmsc_sp_ud_b_stren_intp,
	dmsc_sp_ud_brig_thres_intp, dmsc_sp_ud_dark_thres_intp,
	dmsc_sp_alias_thres_intp, dmsc_rgb_dir_thres_intp, dmsc_rgb_alias_stren_intp,
	dmsc_fc_alias_stren_intp, dmsc_fc_t1_thres_intp, dmsc_fc_t1_stren_intp,
	dmsc_fc_t2_stren_intp, dmsc_fc_t3_stren_intp, dmsc_deir_fusion_thres_intp,
	dmsc_deir_fusion_stren_intp, dmsc_sp_d_v2_win5_thres_intp,
	dmsc_sp_d_flat_stren_intp, dmsc_sp_d_flat_thres_intp, dmsc_sp_d_oe_stren_intp,
	dmsc_sp_ud_std_stren_intp, dmsc_sp_ud_std_thres_intp,
	dmsc_sp_ud_flat_thres_intp, dmsc_sp_ud_flat_stren_intp,
	dmsc_sp_ud_oe_stren_intp, dmsc_fc_lum_stren_intp, dmsc_fc_lum_thres_intp,
	dmsc_sp_d_ns_thres_intp, dmsc_sp_ud_ns_thres_intp;

/* the tables in use: normal or WDR */
u32 *dmsc_uu_thres_array_now = dmsc_uu_thres_array;
u32 *dmsc_uu_stren_array_now = dmsc_uu_stren_array;
u32 *dmsc_sp_d_w_stren_array_now = dmsc_sp_d_w_stren_array;
u32 *dmsc_sp_d_b_stren_array_now = dmsc_sp_d_b_stren_array;
u32 *dmsc_sp_ud_w_stren_array_now = dmsc_sp_ud_w_stren_array;
u32 *dmsc_sp_ud_b_stren_array_now = dmsc_sp_ud_b_stren_array;

static u32 gain_old = TIZ_GAIN_NONE;
static u8 dmsc_ratio = TIZ_RATIO_UNITY;
static int dmsc_wdr_en;

static const struct tiz_param dmsc_param[] = {
	TIZ_PARAM(dmsc_uu_np_array),
	TIZ_PARAM(dmsc_r_deir_array),
	TIZ_PARAM(dmsc_g_deir_array),
	TIZ_PARAM(dmsc_b_deir_array),
	TIZ_PARAM(dmsc_sp_d_sigma_3_np_array),
	TIZ_PARAM(dmsc_sp_d_w_wei_np_array),
	TIZ_PARAM(dmsc_sp_d_b_wei_np_array),
	TIZ_PARAM(dmsc_sp_ud_w_wei_np_array),
	TIZ_PARAM(dmsc_sp_ud_b_wei_np_array),
	TIZ_PARAM(dmsc_out_opt),
	TIZ_PARAM(dmsc_hv_thres_1_array),
	TIZ_PARAM(dmsc_hv_stren_array),
	TIZ_PARAM(dmsc_aa_thres_1_array),
	TIZ_PARAM(dmsc_aa_stren_array),
	TIZ_PARAM(dmsc_hvaa_thres_1_array),
	TIZ_PARAM(dmsc_hvaa_stren_array),
	TIZ_PARAM(dmsc_dir_par_array),
	TIZ_PARAM(dmsc_uu_thres_array),
	TIZ_PARAM(dmsc_uu_stren_array),
	TIZ_PARAM(dmsc_uu_par_array),
	TIZ_PARAM(dmsc_alias_stren_array),
	TIZ_PARAM(dmsc_alias_thres_1_array),
	TIZ_PARAM(dmsc_alias_thres_2_array),
	TIZ_PARAM(dmsc_alias_dir_thres_array),
	TIZ_PARAM(dmsc_alias_par_array),
	TIZ_PARAM(dmsc_nor_alias_thres_array),
	TIZ_PARAM(dmsc_nor_par_array),
	TIZ_PARAM(dmsc_sp_d_w_stren_array),
	TIZ_PARAM(dmsc_sp_d_b_stren_array),
	TIZ_PARAM(dmsc_sp_d_brig_thres_array),
	TIZ_PARAM(dmsc_sp_d_dark_thres_array),
	TIZ_PARAM(dmsc_sp_d_v2_win5_thres_array),
	TIZ_PARAM(dmsc_sp_d_flat_stren_array),
	TIZ_PARAM(dmsc_sp_d_flat_thres_array),
	TIZ_PARAM(dmsc_sp_d_oe_stren_array),
	TIZ_PARAM(dmsc_sp_d_par_array),
	TIZ_PARAM(dmsc_sp_ud_w_stren_array),
	TIZ_PARAM(dmsc_sp_ud_b_stren_array),
	TIZ_PARAM(dmsc_sp_ud_brig_thres_array),
	TIZ_PARAM(dmsc_sp_ud_dark_thres_array),
	TIZ_PARAM(dmsc_sp_ud_std_stren_array),
	TIZ_PARAM(dmsc_sp_ud_std_thres_array),
	TIZ_PARAM(dmsc_sp_ud_flat_thres_array),
	TIZ_PARAM(dmsc_sp_ud_flat_stren_array),
	TIZ_PARAM(dmsc_sp_ud_oe_stren_array),
	TIZ_PARAM(dmsc_sp_ud_par_array),
	TIZ_PARAM(dmsc_sp_ud_v1_v2_par_array),
	TIZ_PARAM(dmsc_sp_alias_thres_array),
	TIZ_PARAM(dmsc_sp_alias_par_array),
	TIZ_PARAM(dmsc_rgb_dir_thres_array),
	TIZ_PARAM(dmsc_rgb_alias_stren_array),
	TIZ_PARAM(dmsc_rgb_alias_par_array),
	TIZ_PARAM(dmsc_fc_alias_stren_array),
	TIZ_PARAM(dmsc_fc_t1_thres_array),
	TIZ_PARAM(dmsc_fc_t1_stren_array),
	TIZ_PARAM(dmsc_fc_t2_stren_array),
	TIZ_PARAM(dmsc_fc_t3_stren_array),
	TIZ_PARAM(dmsc_fc_lum_stren_array),
	TIZ_PARAM(dmsc_fc_lum_thres_array),
	TIZ_PARAM(dmsc_fc_par_array),
	TIZ_PARAM(dmsc_deir_oe_en),
	TIZ_PARAM(dmsc_deir_rgb_ir_oe_slope),
	TIZ_PARAM(dmsc_deir_fusion_thres_array),
	TIZ_PARAM(dmsc_deir_fusion_stren_array),
	TIZ_PARAM(dmsc_sp_d_ns_thres_array),
	TIZ_PARAM(dmsc_sp_ud_ns_thres_array),
	TIZ_PARAM(dmsc_sp_d_ud_ns_opt),
	TIZ_PARAM(dmsc_uu_thres_wdr_array),
	TIZ_PARAM(dmsc_uu_stren_wdr_array),
	TIZ_PARAM(dmsc_sp_d_w_stren_wdr_array),
	TIZ_PARAM(dmsc_sp_d_b_stren_wdr_array),
	TIZ_PARAM(dmsc_sp_ud_w_stren_wdr_array),
	TIZ_PARAM(dmsc_sp_ud_b_stren_wdr_array),
	TIZ_PARAM(dmsc_awb_gain),
};

static const struct tiz_intp dmsc_intp[] = {
	TIZ_INTP(dmsc_hv_thres_1),
	TIZ_INTP(dmsc_hv_stren),
	TIZ_INTP(dmsc_aa_thres_1),
	TIZ_INTP(dmsc_aa_stren),
	TIZ_INTP(dmsc_hvaa_thres_1),
	TIZ_INTP(dmsc_hvaa_stren),
	TIZ_INTP_WDR(dmsc_uu_thres),
	TIZ_INTP_WDR(dmsc_uu_stren),
	TIZ_INTP(dmsc_alias_stren),
	TIZ_INTP(dmsc_alias_thres_1),
	TIZ_INTP(dmsc_alias_thres_2),
	TIZ_INTP(dmsc_alias_dir_thres),
	TIZ_INTP(dmsc_nor_alias_thres),
	TIZ_INTP_WDR(dmsc_sp_d_w_stren),
	TIZ_INTP_WDR(dmsc_sp_d_b_stren),
	TIZ_INTP(dmsc_sp_d_brig_thres),
	TIZ_INTP(dmsc_sp_d_dark_thres),
	TIZ_INTP_WDR(dmsc_sp_ud_w_stren),
	TIZ_INTP_WDR(dmsc_sp_ud_b_stren),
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
	TIZ_INTP(dmsc_deir_fusion_thres),
	TIZ_INTP(dmsc_deir_fusion_stren),
	TIZ_INTP(dmsc_sp_d_v2_win5_thres),
	TIZ_INTP(dmsc_sp_d_flat_stren),
	TIZ_INTP(dmsc_sp_d_flat_thres),
	TIZ_INTP(dmsc_sp_d_oe_stren),
	TIZ_INTP(dmsc_sp_ud_std_stren),
	TIZ_INTP(dmsc_sp_ud_std_thres),
	TIZ_INTP(dmsc_sp_ud_flat_thres),
	TIZ_INTP(dmsc_sp_ud_flat_stren),
	TIZ_INTP(dmsc_sp_ud_oe_stren),
	TIZ_INTP(dmsc_fc_lum_stren),
	TIZ_INTP(dmsc_fc_lum_thres),
	TIZ_INTP(dmsc_sp_d_ns_thres),
	TIZ_INTP(dmsc_sp_ud_ns_thres),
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
	system_reg_write(DMSC_BASE, dmsc_out_opt);

	return 0;
}

int tisp_dmsc_uu_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x8, dmsc_uu_stren_intp |
			dmsc_uu_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0x4, dmsc_uu_par_array[3] |
			dmsc_uu_par_array[2] << 8 | dmsc_uu_par_array[1] << 10 |
			dmsc_uu_par_array[0] << 31);

	return 0;
}

int tisp_dmsc_alias_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0xc, dmsc_alias_dir_thres_intp |
			(dmsc_alias_dir_thres_intp - dmsc_alias_par_array[3]) << 16);
	system_reg_write(DMSC_BASE + 0x34, dmsc_alias_par_array[0] |
			dmsc_alias_par_array[1] << 6 | dmsc_alias_par_array[2] << 10 |
			dmsc_alias_stren_intp << 18);
	system_reg_write(DMSC_BASE + 0x38, dmsc_alias_thres_1_intp |
			dmsc_alias_thres_2_intp << 16);

	return 0;
}

int tisp_dmsc_uu_np_cfg(void)
{
	int i;

	for (i = 0; i < 8; i++)
		system_reg_write(DMSC_BASE + 0xc8 + i * 4, dmsc_uu_np_array[2 * i] |
				dmsc_uu_np_array[2 * i + 1] << 16);

	return 0;
}

int tisp_dmsc_sp_d_sigma_3_np_cfg(void)
{
	system_reg_write(DMSC_BASE + 0xe8, dmsc_sp_d_sigma_3_np_array[0] |
			dmsc_sp_d_sigma_3_np_array[1] << 5 |
			dmsc_sp_d_sigma_3_np_array[2] << 10 |
			dmsc_sp_d_sigma_3_np_array[3] << 15 |
			dmsc_sp_d_sigma_3_np_array[4] << 20 |
			dmsc_sp_d_sigma_3_np_array[5] << 25);
	system_reg_write(DMSC_BASE + 0xec, dmsc_sp_d_sigma_3_np_array[6] |
			dmsc_sp_d_sigma_3_np_array[7] << 5 |
			dmsc_sp_d_sigma_3_np_array[8] << 10 |
			dmsc_sp_d_sigma_3_np_array[9] << 15 |
			dmsc_sp_d_sigma_3_np_array[10] << 20 |
			dmsc_sp_d_sigma_3_np_array[11] << 25);
	system_reg_write(DMSC_BASE + 0xf0, dmsc_sp_d_sigma_3_np_array[12] |
			dmsc_sp_d_sigma_3_np_array[13] << 5 |
			dmsc_sp_d_sigma_3_np_array[14] << 10 |
			dmsc_sp_d_sigma_3_np_array[15] << 15);

	return 0;
}

int tisp_dmsc_sp_d_w_wei_np_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0xf4 + i * 4,
				dmsc_sp_d_w_wei_np_array[5 * i] |
				dmsc_sp_d_w_wei_np_array[5 * i + 1] << 6 |
				dmsc_sp_d_w_wei_np_array[5 * i + 2] << 12 |
				dmsc_sp_d_w_wei_np_array[5 * i + 3] << 18 |
				dmsc_sp_d_w_wei_np_array[5 * i + 4] << 24);
	system_reg_write(DMSC_BASE + 0x104, dmsc_sp_d_w_wei_np_array[20] |
			dmsc_sp_d_w_wei_np_array[21] << 6);

	return 0;
}

int tisp_dmsc_sp_d_b_wei_np_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x108 + i * 4,
				dmsc_sp_d_b_wei_np_array[5 * i] |
				dmsc_sp_d_b_wei_np_array[5 * i + 1] << 6 |
				dmsc_sp_d_b_wei_np_array[5 * i + 2] << 12 |
				dmsc_sp_d_b_wei_np_array[5 * i + 3] << 18 |
				dmsc_sp_d_b_wei_np_array[5 * i + 4] << 24);
	system_reg_write(DMSC_BASE + 0x118, dmsc_sp_d_b_wei_np_array[20] |
			dmsc_sp_d_b_wei_np_array[21] << 6);

	return 0;
}

int tisp_dmsc_sp_ud_w_wei_np_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x11c + i * 4,
				dmsc_sp_ud_w_wei_np_array[5 * i] |
				dmsc_sp_ud_w_wei_np_array[5 * i + 1] << 6 |
				dmsc_sp_ud_w_wei_np_array[5 * i + 2] << 12 |
				dmsc_sp_ud_w_wei_np_array[5 * i + 3] << 18 |
				dmsc_sp_ud_w_wei_np_array[5 * i + 4] << 24);
	system_reg_write(DMSC_BASE + 0x12c, dmsc_sp_ud_w_wei_np_array[20] |
			dmsc_sp_ud_w_wei_np_array[21] << 6);

	return 0;
}

int tisp_dmsc_sp_ud_b_wei_np_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x130 + i * 4,
				dmsc_sp_ud_b_wei_np_array[5 * i] |
				dmsc_sp_ud_b_wei_np_array[5 * i + 1] << 6 |
				dmsc_sp_ud_b_wei_np_array[5 * i + 2] << 12 |
				dmsc_sp_ud_b_wei_np_array[5 * i + 3] << 18 |
				dmsc_sp_ud_b_wei_np_array[5 * i + 4] << 24);
	system_reg_write(DMSC_BASE + 0x140, dmsc_sp_ud_b_wei_np_array[20] |
			dmsc_sp_ud_b_wei_np_array[21] << 6);

	return 0;
}

int tisp_dmsc_dir_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x10,
			(dmsc_hv_thres_1_intp - (dmsc_hv_thres_1_intp >> 3)) |
			(dmsc_dir_par_array[0] - ((int)dmsc_dir_par_array[0] >> 3)) << 16);
	system_reg_write(DMSC_BASE + 0x14, dmsc_hv_thres_1_intp |
			dmsc_dir_par_array[0] << 16);
	system_reg_write(DMSC_BASE + 0x20, dmsc_hv_stren_intp |
			dmsc_dir_par_array[2] << 16 | dmsc_dir_par_array[1] << 24);
	system_reg_write(DMSC_BASE + 0x24, dmsc_aa_thres_1_intp |
			dmsc_dir_par_array[3] << 16);
	system_reg_write(DMSC_BASE + 0x28, dmsc_aa_stren_intp |
			dmsc_dir_par_array[5] << 16 | dmsc_dir_par_array[4] << 24);
	system_reg_write(DMSC_BASE + 0x2c, dmsc_hvaa_thres_1_intp |
			dmsc_dir_par_array[6] << 16);
	system_reg_write(DMSC_BASE + 0x30, dmsc_hvaa_stren_intp |
			dmsc_dir_par_array[8] << 16 | dmsc_dir_par_array[7] << 24);

	return 0;
}

int tisp_dmsc_nor_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x3c, dmsc_nor_alias_thres_intp |
			dmsc_nor_par_array[0] << 16);
	system_reg_write(DMSC_BASE + 0x40, dmsc_nor_par_array[3] |
			dmsc_nor_par_array[2] << 6 | dmsc_nor_par_array[1] << 16);

	return 0;
}

int tisp_dmsc_sp_d_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x44, dmsc_sp_d_par_array[3] |
			dmsc_sp_d_par_array[3] << 2 | dmsc_sp_d_par_array[3] << 4 |
			dmsc_sp_d_par_array[2] << 6 | dmsc_sp_d_par_array[1] << 7 |
			dmsc_sp_d_par_array[0] << 17);
	system_reg_write(DMSC_BASE + 0x48, dmsc_sp_d_b_stren_intp |
			dmsc_sp_d_w_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x4c, dmsc_sp_d_par_array[5] |
			dmsc_sp_d_par_array[4] << 16);
	system_reg_write(DMSC_BASE + 0x50, dmsc_sp_d_dark_thres_intp |
			dmsc_sp_d_brig_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0x54, dmsc_sp_d_par_array[6]);
	system_reg_write(DMSC_BASE + 0x58, dmsc_sp_d_par_array[7]);
	system_reg_write(DMSC_BASE + 0xa4, dmsc_sp_d_par_array[8] |
			dmsc_sp_d_v2_win5_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0xa8, dmsc_sp_d_flat_stren_intp |
			dmsc_sp_d_par_array[9] << 11 | dmsc_sp_d_flat_thres_intp << 20);
	system_reg_write(DMSC_BASE + 0xac, dmsc_sp_d_oe_stren_intp |
			dmsc_sp_d_par_array[8] << 16);

	return 0;
}

int tisp_dmsc_sp_ud_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x5c, dmsc_sp_ud_par_array[4] |
			dmsc_sp_ud_par_array[4] << 2 | dmsc_sp_ud_par_array[3] << 4 |
			dmsc_sp_ud_par_array[2] << 8 | dmsc_sp_ud_par_array[1] << 12 |
			dmsc_sp_ud_par_array[0] << 16);
	system_reg_write(DMSC_BASE + 0x60, dmsc_sp_ud_b_stren_intp |
			dmsc_sp_ud_w_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0x64, dmsc_sp_ud_par_array[6] |
			dmsc_sp_ud_par_array[5] << 16);
	system_reg_write(DMSC_BASE + 0x68, dmsc_sp_ud_dark_thres_intp |
			dmsc_sp_ud_brig_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0x6c, dmsc_sp_ud_par_array[7]);
	system_reg_write(DMSC_BASE + 0x70, dmsc_sp_ud_par_array[8]);
	system_reg_write(DMSC_BASE + 0xb0, dmsc_sp_ud_v1_v2_par_array[3] |
			dmsc_sp_ud_v1_v2_par_array[2] << 8 |
			dmsc_sp_ud_v1_v2_par_array[1] << 15 |
			dmsc_sp_ud_v1_v2_par_array[0] << 27);
	system_reg_write(DMSC_BASE + 0xb4, dmsc_sp_ud_v1_v2_par_array[9] |
			dmsc_sp_ud_v1_v2_par_array[8] << 4 |
			dmsc_sp_ud_v1_v2_par_array[7] << 8 |
			dmsc_sp_ud_v1_v2_par_array[6] << 16 |
			dmsc_sp_ud_v1_v2_par_array[5] << 24 |
			dmsc_sp_ud_v1_v2_par_array[4] << 27);
	system_reg_write(DMSC_BASE + 0xb8, dmsc_sp_ud_std_stren_intp |
			dmsc_sp_ud_par_array[9] << 8 | dmsc_sp_ud_std_thres_intp << 16);
	system_reg_write(DMSC_BASE + 0xbc, dmsc_sp_ud_par_array[10] |
			dmsc_sp_ud_flat_stren_intp << 16);
	system_reg_write(DMSC_BASE + 0xc0, dmsc_sp_ud_flat_stren_intp);
	system_reg_write(DMSC_BASE + 0xc4, dmsc_sp_ud_par_array[11] |
			dmsc_sp_ud_oe_stren_intp << 8 | dmsc_sp_ud_par_array[12] << 27);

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
	system_reg_write(DMSC_BASE + 0x80, dmsc_fc_par_array[8] |
			dmsc_fc_t2_stren_intp << 7 | dmsc_fc_t1_stren_intp << 14 |
			dmsc_fc_alias_stren_intp << 21);
	system_reg_write(DMSC_BASE + 0x84, dmsc_fc_t1_thres_intp |
			dmsc_fc_par_array[1] << 16);
	system_reg_write(DMSC_BASE + 0x88, dmsc_fc_par_array[3] |
			dmsc_fc_par_array[2] << 16);
	system_reg_write(DMSC_BASE + 0x8c, dmsc_fc_par_array[9] |
			dmsc_fc_par_array[7] << 12 |
			(dmsc_fc_par_array[4] + dmsc_fc_t1_thres_intp) << 17);
	system_reg_write(DMSC_BASE + 0x90, dmsc_fc_par_array[0] |
			dmsc_fc_par_array[0] << 6 | dmsc_fc_par_array[0] << 16);
	system_reg_write(DMSC_BASE + 0x94, dmsc_fc_t3_stren_intp);
	system_reg_write(DMSC_BASE + 0x98,
			(dmsc_fc_par_array[4] + dmsc_fc_par_array[5] + dmsc_fc_t1_thres_intp) |
			dmsc_fc_par_array[0] << 16);
	system_reg_write(DMSC_BASE + 0x9c,
			(dmsc_fc_par_array[4] + dmsc_fc_t1_thres_intp) |
			(dmsc_fc_par_array[4] + dmsc_fc_t1_thres_intp + dmsc_fc_par_array[5]) << 16);
	system_reg_write(DMSC_BASE + 0xa0,
			min_t(int, dmsc_fc_par_array[4] + dmsc_fc_par_array[5] +
			      dmsc_fc_t1_thres_intp + dmsc_fc_par_array[6], 4095));
	system_reg_write(DMSC_BASE + 0x180, dmsc_fc_lum_stren_intp |
			dmsc_fc_lum_thres_intp << 16);

	return 0;
}

int tisp_dmsc_deir_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x144, dmsc_deir_oe_en[1] |
			dmsc_deir_oe_en[0] << 8);
	system_reg_write(DMSC_BASE + 0x148, dmsc_deir_rgb_ir_oe_slope[1] |
			dmsc_deir_rgb_ir_oe_slope[0] << 16);
	system_reg_write(DMSC_BASE + 0x14c, dmsc_deir_rgb_ir_oe_slope[3] |
			dmsc_deir_rgb_ir_oe_slope[2] << 16);
	system_reg_write(DMSC_BASE + 0x188, dmsc_deir_rgb_ir_oe_slope[4] |
			dmsc_deir_fusion_stren_intp << 8 |
			dmsc_deir_fusion_thres_intp << 16);

	return 0;
}

int tisp_dmsc_awb_gain_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x184, dmsc_awb_gain[0] | dmsc_awb_gain[1] << 16 |
			dmsc_awb_gain[2] << 28);

	return 0;
}

int tisp_dmsc_deir_rgb_par_cfg(void)
{
	int i;

	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x150 + i * 4,
				dmsc_r_deir_array[2 * i + 1] |
				dmsc_r_deir_array[2 * i] << 16);
	for (i = 0; i < 3; i++)
		system_reg_write(DMSC_BASE + 0x160 + i * 4,
				dmsc_g_deir_array[2 * i + 1] |
				dmsc_g_deir_array[2 * i] << 16);
	system_reg_write(DMSC_BASE + 0x16c, dmsc_b_deir_array[7] |
			dmsc_b_deir_array[6] << 16);
	for (i = 0; i < 4; i++)
		system_reg_write(DMSC_BASE + 0x170 + i * 4,
				dmsc_b_deir_array[2 * i + 1] |
				dmsc_b_deir_array[2 * i] << 16);

	return 0;
}

int tisp_dmsc_d_ud_ns_par_cfg(void)
{
	system_reg_write(DMSC_BASE + 0x1a0, dmsc_sp_d_ns_thres_intp |
			dmsc_sp_d_ud_ns_opt[0] << 16);
	system_reg_write(DMSC_BASE + 0x1a4, dmsc_sp_ud_ns_thres_intp |
			dmsc_sp_d_ud_ns_opt[1] << 16);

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
	tisp_dmsc_uu_par_cfg();
	tisp_dmsc_alias_par_cfg();
	tisp_dmsc_uu_np_cfg();
	tisp_dmsc_sp_d_sigma_3_np_cfg();
	tisp_dmsc_sp_d_w_wei_np_cfg();
	tisp_dmsc_sp_d_b_wei_np_cfg();
	tisp_dmsc_sp_ud_w_wei_np_cfg();
	tisp_dmsc_sp_ud_b_wei_np_cfg();
	tisp_dmsc_dir_par_cfg();
	tisp_dmsc_nor_par_cfg();
	tisp_dmsc_sp_d_par_cfg();
	tisp_dmsc_sp_ud_par_cfg();
	tisp_dmsc_sp_alias_par_cfg();
	tisp_dmsc_rgb_alias_par_cfg();
	tisp_dmsc_fc_par_cfg();
	tisp_dmsc_deir_par_cfg();
	tisp_dmsc_awb_gain_par_cfg();
	tisp_dmsc_deir_rgb_par_cfg();
	tisp_dmsc_d_ud_ns_par_cfg();
	system_reg_write(DMSC_UPDATE, 1);

	return 0;
}

int tisp_dmsc_intp_reg_refresh(u32 gain)
{
	tisp_dmsc_intp(gain);
	tisp_dmsc_uu_par_cfg();
	tisp_dmsc_alias_par_cfg();
	tisp_dmsc_dir_par_cfg();
	tisp_dmsc_nor_par_cfg();
	tisp_dmsc_sp_d_par_cfg();
	tisp_dmsc_sp_ud_par_cfg();
	tisp_dmsc_sp_alias_par_cfg();
	tisp_dmsc_rgb_alias_par_cfg();
	tisp_dmsc_fc_par_cfg();
	tisp_dmsc_deir_par_cfg();
	tisp_dmsc_d_ud_ns_par_cfg();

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
	tisp_dmsc_par_refresh(gain, 256, 1);

	return 0;
}

int tisp_dmsc_param_array_get(int id, void *buf, int *size)
{
	return tiz_param_get(&dmsc_module, id, buf, size);
}

int tisp_dmsc_param_array_set(int id, void *buf, int *size)
{
	if (tiz_param_set(&dmsc_module, id, buf, size))
		return -1;

	tisp_dmsc_all_reg_refresh(gain_old);

	return 0;
}

int tisp_dmsc_wdr_en(int en)
{
	dmsc_wdr_en = en;
	tiz_select_wdr(&dmsc_module, en);

	return 0;
}

/* the tables that the sharpness knob scales, and where they end up at 256 */
static const struct {
	u32 *table;
	u32 max;
} dmsc_sharpness[] = {
	{ dmsc_sp_d_w_stren_array, 600 },
	{ dmsc_sp_d_b_stren_array, 600 },
	{ dmsc_sp_ud_w_stren_array, 600 },
	{ dmsc_sp_ud_b_stren_array, 600 },
	{ dmsc_uu_stren_array, 800 },
};

int tisp_dmsc_sharpness_set(u8 ratio)
{
	const u32 *src;
	u32 *dst, max;
	int i, j;

	dmsc_ratio = ratio;
	for (i = 0; i < ARRAY_SIZE(dmsc_sharpness); i++) {
		dst = dmsc_sharpness[i].table;
		max = dmsc_sharpness[i].max;
		src = tiz_param_tuned(&dmsc_module, dst);
		for (j = 0; j < TIZ_GAIN_POINTS; j++) {
			if (ratio <= TIZ_RATIO_UNITY)
				dst[j] = src[j] * ratio >> 7;
			else
				dst[j] = src[j] + ((max - src[j]) * (ratio - 128) >> 7);
		}
	}

	return tisp_dmsc_all_reg_refresh(gain_old);
}

int tisp_dmsc_sharpness_get(void)
{
	return dmsc_ratio;
}

int tiziano_dmsc_params_refresh(void)
{
	tiz_param_load(&dmsc_module, TIZ_LOAD_ALL);
	if (dmsc_ratio != TIZ_RATIO_UNITY)
		tisp_dmsc_sharpness_set(dmsc_ratio);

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
	tiz_select_wdr(&dmsc_module, dmsc_wdr_en);
	gain_old = TIZ_GAIN_NONE;
	tiziano_dmsc_params_refresh();
	tisp_dmsc_par_refresh(TIZ_GAIN_1X, TIZ_GAIN_1X, 1);

	return 0;
}
