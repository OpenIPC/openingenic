/*
 * Demosaicing, sharpening and false colour removal (dmsc).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>
#include <linux/string.h>
#include "tiziano-core.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define DMSC_BASE(dev)	(((dev) + 0x28) * 0x400)

/* smaller changes of the gain are ignored */
#define DMSC_GAIN_STEP	0x100

/* indices of "enable"; there are three sharpenings: _D, _UD and _3 */
enum {
	DMSC_EN_LIMIT_D,
	DMSC_EN_LIMIT_UD,
	DMSC_EN_LIMIT_3,
	DMSC_EN_FC,		/* removal of false colours */
	DMSC_EN_EDGE,
	DMSC_EN_OUT_1,
	DMSC_EN_OUT_2,
	DMSC_EN_EXT_D,
	DMSC_EN_EXT_UD,
	DMSC_EN_EXT_3,
	DMSC_EN_LUM_D,		/* less sharpening in dark and in bright areas */
	DMSC_EN_LUM_UD,
	DMSC_EN_LUM_3,
	DMSC_EN_ALIAS,
	DMSC_EN_NUM
};

/* as in the tuning file; the wdr_ ones replace the others in WDR mode */
struct dmsc_params {
	u8 enable[DMSC_EN_NUM];
	u8 out_opt;
	u8 reserved_f;
	u16 awb_gain[3];
	u8 dir_par[6];
	u8 hv_thres_2[TIZ_GAIN_POINTS];
	u8 hv_par_2[TIZ_GAIN_POINTS];
	u8 hv_thres_1[TIZ_GAIN_POINTS];
	u8 hv_par_1[TIZ_GAIN_POINTS];
	u8 hv_stren[TIZ_GAIN_POINTS];
	u8 aa_thres[TIZ_GAIN_POINTS];
	u8 aa_par[TIZ_GAIN_POINTS];
	u8 aa_stren[TIZ_GAIN_POINTS];
	u8 hvaa_thres[TIZ_GAIN_POINTS];
	u8 hvaa_par[TIZ_GAIN_POINTS];
	u8 hvaa_stren[TIZ_GAIN_POINTS];
	u8 uu_par_3;
	u8 uu_par_4;
	u8 uu_fixed[2];
	u8 uu_par[TIZ_GAIN_POINTS];
	u8 uu_thres[TIZ_GAIN_POINTS];
	u8 reserved_af;
	u16 uu_stren[TIZ_GAIN_POINTS];
	u8 alias_par[3];
	u8 alias_stren[TIZ_GAIN_POINTS];
	u16 alias_thres_1[TIZ_GAIN_POINTS];
	u16 alias_thres_2[TIZ_GAIN_POINTS];
	u8 nor_par[2];
	u8 nor_alias_thres[TIZ_GAIN_POINTS];
	u8 nor_alias_par[TIZ_GAIN_POINTS];
	u8 nor_stren[TIZ_GAIN_POINTS];
	u8 reserved_123;
	u16 alias_dir_thres_2[TIZ_GAIN_POINTS];
	u16 alias_dir_thres_1[TIZ_GAIN_POINTS];
	u8 sp_alias_stren[TIZ_GAIN_POINTS];
	u8 reserved_15b;
	u16 rgb_dir_thres[TIZ_GAIN_POINTS];
	u8 rgb_dir_par[TIZ_GAIN_POINTS];
	u8 rgb_alias_stren[TIZ_GAIN_POINTS];
	u8 rgb_alias_par;
	u8 sp_alias_thres[TIZ_GAIN_POINTS];
	u8 sp_d_fixed[2];
	u8 sp_d_win5_par;
	u8 sp_alias_par;
	u16 sp_d_limit[2];
	u16 sp_d_ext_stren[TIZ_GAIN_POINTS];
	u8 sp_d_ext_thres_1[TIZ_GAIN_POINTS];
	u8 sp_d_ext_thres_2[TIZ_GAIN_POINTS];
	u16 sp_d_v2_win5_thres[TIZ_GAIN_POINTS];
	u8 sp_d_par_1[TIZ_GAIN_POINTS];
	u8 sp_d_par_2[TIZ_GAIN_POINTS];
	u16 sp_d_ext_par[TIZ_GAIN_POINTS];
	u16 sp_d_w_stren[TIZ_GAIN_POINTS];
	u16 sp_d_b_stren[TIZ_GAIN_POINTS];
	u8 sp_d_dark_thres[TIZ_GAIN_POINTS];
	u8 sp_d_dark_par[TIZ_GAIN_POINTS];
	u8 sp_d_brig_thres[TIZ_GAIN_POINTS];
	u8 sp_d_brig_par[TIZ_GAIN_POINTS];
	u8 sp_d_oe_stren[TIZ_GAIN_POINTS];
	u8 sp_ud_fixed[17];
	u16 sp_ud_limit[2];
	u16 sp_ud_ext_stren[TIZ_GAIN_POINTS];
	u16 sp_ud_ext_thres_1[TIZ_GAIN_POINTS];
	u8 sp_ud_ext_thres_2[TIZ_GAIN_POINTS];
	u8 sp_ud_par_1[TIZ_GAIN_POINTS];
	u16 sp_ud_w_stren[TIZ_GAIN_POINTS];
	u16 sp_ud_b_stren[TIZ_GAIN_POINTS];
	u16 sp_ud_std_thres[TIZ_GAIN_POINTS];
	u8 sp_ud_std_stren[TIZ_GAIN_POINTS];
	u8 sp_ud_dark_thres[TIZ_GAIN_POINTS];
	u8 sp_ud_dark_par[TIZ_GAIN_POINTS];
	u8 sp_ud_brig_thres[TIZ_GAIN_POINTS];
	u8 sp_ud_brig_par[TIZ_GAIN_POINTS];
	u8 sp_ud_oe_stren[TIZ_GAIN_POINTS];
	u8 sp_ud_ns_fixed[2];
	u8 sp_ud_ns_stren_1[TIZ_GAIN_POINTS];
	u8 sp_ud_ns_stren_2[TIZ_GAIN_POINTS];
	u8 fc_fixed_1[2];
	u8 fc_fixed_2[5];
	u8 fc_alias_stren[TIZ_GAIN_POINTS];
	u8 fc_t1_par[TIZ_GAIN_POINTS];
	u8 fc_t1_stren[TIZ_GAIN_POINTS];
	u16 fc_t1_thres[TIZ_GAIN_POINTS];
	u16 fc_t2_thres[TIZ_GAIN_POINTS];
	u16 fc_a_thres_2[TIZ_GAIN_POINTS];
	u16 fc_a_thres_3[TIZ_GAIN_POINTS];
	u16 fc_a_thres_1[TIZ_GAIN_POINTS];
	u16 fc_t1_slope_1[TIZ_GAIN_POINTS];
	u8 fc_t1_slope_2[TIZ_GAIN_POINTS];
	u8 fc_a_max[TIZ_GAIN_POINTS];
	u16 fc_a_slope_1[TIZ_GAIN_POINTS];
	u8 fc_a_slope_2[TIZ_GAIN_POINTS];
	u8 fc_t2_stren[TIZ_GAIN_POINTS];
	u16 fc_t2_slope[TIZ_GAIN_POINTS];
	u16 fc_t3_thres[TIZ_GAIN_POINTS];
	u16 fc_b_thres_3[TIZ_GAIN_POINTS];
	u16 fc_b_thres_4[TIZ_GAIN_POINTS];
	u16 fc_b_thres_1[TIZ_GAIN_POINTS];
	u16 fc_b_thres_2[TIZ_GAIN_POINTS];
	u8 fc_b_min[TIZ_GAIN_POINTS];
	u8 fc_b_max[TIZ_GAIN_POINTS];
	u16 fc_b_slope_1[TIZ_GAIN_POINTS];
	u8 fc_b_slope_2[TIZ_GAIN_POINTS];
	u8 fc_t2_max[TIZ_GAIN_POINTS];
	u8 fc_t2_par[TIZ_GAIN_POINTS];
	u8 fc_t3_stren[TIZ_GAIN_POINTS];
	u8 fc_c_par_1[TIZ_GAIN_POINTS];
	u8 fc_c_par_2[TIZ_GAIN_POINTS];
	u8 fc_c_min[TIZ_GAIN_POINTS];
	u8 fc_c_max[TIZ_GAIN_POINTS];
	u16 fc_lum_thres[TIZ_GAIN_POINTS];
	u8 fc_lum_stren[TIZ_GAIN_POINTS];
	u8 deir_oe_en[2];
	u8 deir_fusion_par;
	u8 deir_r_oe_max[TIZ_GAIN_POINTS];
	u8 deir_r_oe_min[TIZ_GAIN_POINTS];
	u8 deir_b_oe_max[TIZ_GAIN_POINTS];
	u8 deir_b_oe_min[TIZ_GAIN_POINTS];
	u16 deir_fusion_thres[TIZ_GAIN_POINTS];
	u8 deir_fusion_stren[TIZ_GAIN_POINTS];
	u8 reserved_5c7;
	u16 deir_rgb[24];
	u16 edge_levels[7];
	u8 edge_1_thres[TIZ_GAIN_POINTS];
	u8 edge_1_unused[TIZ_GAIN_POINTS];
	u8 edge_1_slope[TIZ_GAIN_POINTS];
	u8 reserved_627;
	u16 edge_2_thres[TIZ_GAIN_POINTS];
	u8 edge_2_unused[TIZ_GAIN_POINTS];
	u8 edge_2_slope[TIZ_GAIN_POINTS];
	u16 edge_3_thres[TIZ_GAIN_POINTS];
	u8 edge_3_unused[TIZ_GAIN_POINTS];
	u8 edge_3_slope[TIZ_GAIN_POINTS];
	u8 sp_3_oe_en[2];
	u8 sp_3_par[TIZ_GAIN_POINTS];
	u8 reserved_68d;
	u16 sp_3_thres[TIZ_GAIN_POINTS];
	u8 sp_3_fixed[16];
	u16 sp_3_limit[2];
	u16 sp_3_ext_stren[TIZ_GAIN_POINTS];
	u8 sp_3_ext_thres_1[TIZ_GAIN_POINTS];
	u8 sp_3_ext_thres_2[TIZ_GAIN_POINTS];
	u16 sp_3_dir_thres[TIZ_GAIN_POINTS];
	u16 sp_3_b_stren[TIZ_GAIN_POINTS];
	u16 sp_3_w_stren[TIZ_GAIN_POINTS];
	u8 sp_3_w_par[TIZ_GAIN_POINTS];
	u8 sp_3_dark_thres[TIZ_GAIN_POINTS];
	u8 sp_3_dark_par[TIZ_GAIN_POINTS];
	u8 sp_3_brig_thres[TIZ_GAIN_POINTS];
	u8 sp_3_brig_par[TIZ_GAIN_POINTS];
	u8 sp_3_oe_stren[TIZ_GAIN_POINTS];
	u8 sp_3_ns_fixed[2];
	u8 sp_3_ns_stren_1[TIZ_GAIN_POINTS];
	u8 sp_3_ns_stren_2[TIZ_GAIN_POINTS];
	u8 wdr_enable[DMSC_EN_NUM];
	u8 wdr_hv_thres_1[TIZ_GAIN_POINTS];
	u8 wdr_hv_par_1[TIZ_GAIN_POINTS];
	u8 wdr_hv_stren[TIZ_GAIN_POINTS];
	u8 wdr_aa_thres[TIZ_GAIN_POINTS];
	u8 wdr_aa_par[TIZ_GAIN_POINTS];
	u8 wdr_aa_stren[TIZ_GAIN_POINTS];
	u8 wdr_hvaa_thres[TIZ_GAIN_POINTS];
	u8 wdr_hvaa_par[TIZ_GAIN_POINTS];
	u8 wdr_hvaa_stren[TIZ_GAIN_POINTS];
	u8 wdr_uu_fixed[2];
	u8 wdr_uu_par[TIZ_GAIN_POINTS];
	u8 wdr_uu_thres[TIZ_GAIN_POINTS];
	u8 reserved_809;
	u16 wdr_uu_stren[TIZ_GAIN_POINTS];
	u8 wdr_alias_stren[TIZ_GAIN_POINTS];
	u8 reserved_82b;
	u16 wdr_alias_thres_1[TIZ_GAIN_POINTS];
	u16 wdr_alias_thres_2[TIZ_GAIN_POINTS];
	u8 wdr_nor_alias_thres[TIZ_GAIN_POINTS];
	u8 wdr_nor_alias_par[TIZ_GAIN_POINTS];
	u8 wdr_nor_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_alias_stren[TIZ_GAIN_POINTS];
	u16 wdr_rgb_dir_thres[TIZ_GAIN_POINTS];
	u8 wdr_rgb_dir_par[TIZ_GAIN_POINTS];
	u8 wdr_rgb_alias_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_alias_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_fixed[2];
	u8 reserved_8bd;
	u16 wdr_sp_d_ext_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_ext_thres_1[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_ext_thres_2[TIZ_GAIN_POINTS];
	u16 wdr_sp_d_v2_win5_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_par_1[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_par_2[TIZ_GAIN_POINTS];
	u16 wdr_sp_d_ext_par[TIZ_GAIN_POINTS];
	u16 wdr_sp_d_w_stren[TIZ_GAIN_POINTS];
	u16 wdr_sp_d_b_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_dark_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_dark_par[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_brig_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_brig_par[TIZ_GAIN_POINTS];
	u8 wdr_sp_d_oe_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_fixed[17];
	u16 wdr_sp_ud_ext_stren[TIZ_GAIN_POINTS];
	u16 wdr_sp_ud_ext_thres_1[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_ext_thres_2[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_par_1[TIZ_GAIN_POINTS];
	u16 wdr_sp_ud_w_stren[TIZ_GAIN_POINTS];
	u16 wdr_sp_ud_b_stren[TIZ_GAIN_POINTS];
	u16 wdr_sp_ud_std_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_std_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_dark_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_dark_par[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_brig_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_brig_par[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_oe_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_ns_fixed[2];
	u8 wdr_sp_ud_ns_stren_1[TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_ns_stren_2[TIZ_GAIN_POINTS];
	u8 wdr_fc_fixed_1[2];
	u8 wdr_fc_fixed_2[5];
	u8 wdr_fc_alias_stren[TIZ_GAIN_POINTS];
	u8 wdr_fc_t1_par[TIZ_GAIN_POINTS];
	u8 wdr_fc_t1_stren[TIZ_GAIN_POINTS];
	u16 wdr_fc_t1_thres[TIZ_GAIN_POINTS];
	u16 wdr_fc_t2_thres[TIZ_GAIN_POINTS];
	u16 wdr_fc_a_thres_2[TIZ_GAIN_POINTS];
	u16 wdr_fc_a_thres_3[TIZ_GAIN_POINTS];
	u16 wdr_fc_a_thres_1[TIZ_GAIN_POINTS];
	u16 wdr_fc_t1_slope_1[TIZ_GAIN_POINTS];
	u8 wdr_fc_t1_slope_2[TIZ_GAIN_POINTS];
	u8 wdr_fc_a_max[TIZ_GAIN_POINTS];
	u16 wdr_fc_a_slope_1[TIZ_GAIN_POINTS];
	u8 wdr_fc_a_slope_2[TIZ_GAIN_POINTS];
	u8 wdr_fc_t2_stren[TIZ_GAIN_POINTS];
	u16 wdr_fc_t2_slope[TIZ_GAIN_POINTS];
	u16 wdr_fc_t3_thres[TIZ_GAIN_POINTS];
	u16 wdr_fc_b_thres_3[TIZ_GAIN_POINTS];
	u16 wdr_fc_b_thres_4[TIZ_GAIN_POINTS];
	u16 wdr_fc_b_thres_1[TIZ_GAIN_POINTS];
	u16 wdr_fc_b_thres_2[TIZ_GAIN_POINTS];
	u8 wdr_fc_b_min[TIZ_GAIN_POINTS];
	u8 wdr_fc_b_max[TIZ_GAIN_POINTS];
	u16 wdr_fc_b_slope_1[TIZ_GAIN_POINTS];
	u8 wdr_fc_b_slope_2[TIZ_GAIN_POINTS];
	u8 wdr_fc_t2_max[TIZ_GAIN_POINTS];
	u8 wdr_fc_t2_par[TIZ_GAIN_POINTS];
	u8 wdr_fc_t3_stren[TIZ_GAIN_POINTS];
	u8 wdr_fc_c_par_1[TIZ_GAIN_POINTS];
	u8 wdr_fc_c_par_2[TIZ_GAIN_POINTS];
	u8 wdr_fc_c_min[TIZ_GAIN_POINTS];
	u8 wdr_fc_c_max[TIZ_GAIN_POINTS];
	u16 wdr_fc_lum_thres[TIZ_GAIN_POINTS];
	u8 wdr_fc_lum_stren[TIZ_GAIN_POINTS];
	u8 reserved_c95;
	u16 wdr_edge_levels[7];
	u8 wdr_edge_1_thres[TIZ_GAIN_POINTS];
	u8 wdr_edge_1_unused[TIZ_GAIN_POINTS];
	u8 wdr_edge_1_slope[TIZ_GAIN_POINTS];
	u8 reserved_cc5;
	u16 wdr_edge_2_thres[TIZ_GAIN_POINTS];
	u8 wdr_edge_2_unused[TIZ_GAIN_POINTS];
	u8 wdr_edge_2_slope[TIZ_GAIN_POINTS];
	u16 wdr_edge_3_thres[TIZ_GAIN_POINTS];
	u8 wdr_edge_3_unused[TIZ_GAIN_POINTS];
	u8 wdr_edge_3_slope[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_oe_en[2];
	u8 wdr_sp_3_par[TIZ_GAIN_POINTS];
	u8 reserved_d2b;
	u16 wdr_sp_3_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_fixed[16];
	u16 wdr_sp_3_ext_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_ext_thres_1[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_ext_thres_2[TIZ_GAIN_POINTS];
	u16 wdr_sp_3_dir_thres[TIZ_GAIN_POINTS];
	u16 wdr_sp_3_b_stren[TIZ_GAIN_POINTS];
	u16 wdr_sp_3_w_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_w_par[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_dark_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_dark_par[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_brig_thres[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_brig_par[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_oe_stren[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_ns_fixed[2];
	u8 wdr_sp_3_ns_stren_1[TIZ_GAIN_POINTS];
	u8 wdr_sp_3_ns_stren_2[TIZ_GAIN_POINTS];
	u8 uu_np[16][TIZ_GAIN_POINTS];
	u8 wdr_uu_np[16][TIZ_GAIN_POINTS];
	u8 sp_d_np[32][TIZ_GAIN_POINTS];
	u8 wdr_sp_d_np[32][TIZ_GAIN_POINTS];
	u8 sp_ud_np[32][TIZ_GAIN_POINTS];
	u8 wdr_sp_ud_np[32][TIZ_GAIN_POINTS];
	u8 sp_3_np[32][TIZ_GAIN_POINTS];
	u8 wdr_sp_3_np[32][TIZ_GAIN_POINTS];
} __packed __aligned(2);

/* the values at the current gain */
struct dmsc_values {
	u8 hv_thres_2;
	u8 hv_par_2;
	u8 hv_thres_1;
	u8 hv_par_1;
	u8 hv_stren;
	u8 aa_thres;
	u8 aa_par;
	u8 aa_stren;
	u8 hvaa_thres;
	u8 hvaa_par;
	u8 hvaa_stren;
	u8 uu_par;
	u8 uu_thres;
	u16 uu_stren;
	u8 alias_stren;
	u16 alias_thres_1;
	u16 alias_thres_2;
	u8 nor_alias_thres;
	u8 nor_alias_par;
	u8 nor_stren;
	u16 alias_dir_thres_2;
	u16 alias_dir_thres_1;
	u8 sp_alias_stren;
	u16 rgb_dir_thres;
	u8 rgb_dir_par;
	u8 rgb_alias_stren;
	u8 sp_alias_thres;
	u16 sp_d_ext_stren;
	u8 sp_d_ext_thres_1;
	u8 sp_d_ext_thres_2;
	u16 sp_d_v2_win5_thres;
	u8 sp_d_par_1;
	u8 sp_d_par_2;
	u16 sp_d_ext_par;
	u16 sp_d_w_stren;
	u16 sp_d_b_stren;
	u8 sp_d_dark_thres;
	u8 sp_d_dark_par;
	u8 sp_d_brig_thres;
	u8 sp_d_brig_par;
	u8 sp_d_oe_stren;
	u16 sp_ud_ext_stren;
	u16 sp_ud_ext_thres_1;
	u8 sp_ud_ext_thres_2;
	u8 sp_ud_par_1;
	u16 sp_ud_w_stren;
	u16 sp_ud_b_stren;
	u16 sp_ud_std_thres;
	u8 sp_ud_std_stren;
	u8 sp_ud_dark_thres;
	u8 sp_ud_dark_par;
	u8 sp_ud_brig_thres;
	u8 sp_ud_brig_par;
	u8 sp_ud_oe_stren;
	u8 sp_ud_ns_stren_1;
	u8 sp_ud_ns_stren_2;
	u8 fc_alias_stren;
	u8 fc_t1_par;
	u8 fc_t1_stren;
	u16 fc_t1_thres;
	u16 fc_t2_thres;
	u16 fc_a_thres_2;
	u16 fc_a_thres_3;
	u16 fc_a_thres_1;
	u16 fc_t1_slope_1;
	u8 fc_t1_slope_2;
	u8 fc_a_max;
	u16 fc_a_slope_1;
	u8 fc_a_slope_2;
	u8 fc_t2_stren;
	u16 fc_t2_slope;
	u16 fc_t3_thres;
	u16 fc_b_thres_3;
	u16 fc_b_thres_4;
	u16 fc_b_thres_1;
	u16 fc_b_thres_2;
	u8 fc_b_min;
	u8 fc_b_max;
	u16 fc_b_slope_1;
	u8 fc_b_slope_2;
	u8 fc_t2_max;
	u8 fc_t2_par;
	u8 fc_t3_stren;
	u8 fc_c_par_1;
	u8 fc_c_par_2;
	u8 fc_c_min;
	u8 fc_c_max;
	u16 fc_lum_thres;
	u8 fc_lum_stren;
	u8 deir_r_oe_max;
	u8 deir_r_oe_min;
	u8 deir_b_oe_max;
	u8 deir_b_oe_min;
	u16 deir_fusion_thres;
	u8 deir_fusion_stren;
	u8 edge_1_thres;
	u8 edge_1_unused;
	u8 edge_1_slope;
	u16 edge_2_thres;
	u8 edge_2_unused;
	u8 edge_2_slope;
	u16 edge_3_thres;
	u8 edge_3_unused;
	u8 edge_3_slope;
	u8 sp_3_par;
	u16 sp_3_thres;
	u16 sp_3_ext_stren;
	u8 sp_3_ext_thres_1;
	u8 sp_3_ext_thres_2;
	u16 sp_3_dir_thres;
	u16 sp_3_b_stren;
	u16 sp_3_w_stren;
	u8 sp_3_w_par;
	u8 sp_3_dark_thres;
	u8 sp_3_dark_par;
	u8 sp_3_brig_thres;
	u8 sp_3_brig_par;
	u8 sp_3_oe_stren;
	u8 sp_3_ns_stren_1;
	u8 sp_3_ns_stren_2;
	u8 uu_np[16];
	u8 sp_d_np[32];
	u8 sp_ud_np[32];
	u8 sp_3_np[32];
};

#define DMSC_INTP(name)	TIZ_INTP_WDR(struct dmsc_params, struct dmsc_values, name)
/* the same in WDR mode */
#define DMSC_INTP_SAME(name)	TIZ_INTP(struct dmsc_params, struct dmsc_values, name)
static const struct tiz_intp dmsc_intp[] = {
	DMSC_INTP_SAME(hv_thres_2),
	DMSC_INTP_SAME(hv_par_2),
	DMSC_INTP(hv_thres_1),
	DMSC_INTP(hv_par_1),
	DMSC_INTP(hv_stren),
	DMSC_INTP(aa_thres),
	DMSC_INTP(aa_par),
	DMSC_INTP(aa_stren),
	DMSC_INTP(hvaa_thres),
	DMSC_INTP(hvaa_par),
	DMSC_INTP(hvaa_stren),
	DMSC_INTP(uu_par),
	DMSC_INTP(uu_thres),
	DMSC_INTP(uu_stren),
	DMSC_INTP(alias_stren),
	DMSC_INTP(alias_thres_1),
	DMSC_INTP(alias_thres_2),
	DMSC_INTP(nor_alias_thres),
	DMSC_INTP(nor_alias_par),
	DMSC_INTP(nor_stren),
	DMSC_INTP_SAME(alias_dir_thres_2),
	DMSC_INTP_SAME(alias_dir_thres_1),
	DMSC_INTP(sp_alias_stren),
	DMSC_INTP(rgb_dir_thres),
	DMSC_INTP(rgb_dir_par),
	DMSC_INTP(rgb_alias_stren),
	DMSC_INTP(sp_alias_thres),
	DMSC_INTP(sp_d_ext_stren),
	DMSC_INTP(sp_d_ext_thres_1),
	DMSC_INTP(sp_d_ext_thres_2),
	DMSC_INTP(sp_d_v2_win5_thres),
	DMSC_INTP(sp_d_par_1),
	DMSC_INTP(sp_d_par_2),
	DMSC_INTP(sp_d_ext_par),
	DMSC_INTP(sp_d_w_stren),
	DMSC_INTP(sp_d_b_stren),
	DMSC_INTP(sp_d_dark_thres),
	DMSC_INTP(sp_d_dark_par),
	DMSC_INTP(sp_d_brig_thres),
	DMSC_INTP(sp_d_brig_par),
	DMSC_INTP(sp_d_oe_stren),
	DMSC_INTP(sp_ud_ext_stren),
	DMSC_INTP(sp_ud_ext_thres_1),
	DMSC_INTP(sp_ud_ext_thres_2),
	DMSC_INTP(sp_ud_par_1),
	DMSC_INTP(sp_ud_w_stren),
	DMSC_INTP(sp_ud_b_stren),
	DMSC_INTP(sp_ud_std_thres),
	DMSC_INTP(sp_ud_std_stren),
	DMSC_INTP(sp_ud_dark_thres),
	DMSC_INTP(sp_ud_dark_par),
	DMSC_INTP(sp_ud_brig_thres),
	DMSC_INTP(sp_ud_brig_par),
	DMSC_INTP(sp_ud_oe_stren),
	DMSC_INTP(sp_ud_ns_stren_1),
	DMSC_INTP(sp_ud_ns_stren_2),
	DMSC_INTP(fc_alias_stren),
	DMSC_INTP(fc_t1_par),
	DMSC_INTP(fc_t1_stren),
	DMSC_INTP(fc_t1_thres),
	DMSC_INTP(fc_t2_thres),
	DMSC_INTP(fc_a_thres_2),
	DMSC_INTP(fc_a_thres_3),
	DMSC_INTP(fc_a_thres_1),
	DMSC_INTP(fc_t1_slope_1),
	DMSC_INTP(fc_t1_slope_2),
	DMSC_INTP(fc_a_max),
	DMSC_INTP(fc_a_slope_1),
	DMSC_INTP(fc_a_slope_2),
	DMSC_INTP(fc_t2_stren),
	DMSC_INTP(fc_t2_slope),
	DMSC_INTP(fc_t3_thres),
	DMSC_INTP(fc_b_thres_3),
	DMSC_INTP(fc_b_thres_4),
	DMSC_INTP(fc_b_thres_1),
	DMSC_INTP(fc_b_thres_2),
	DMSC_INTP(fc_b_min),
	DMSC_INTP(fc_b_max),
	DMSC_INTP(fc_b_slope_1),
	DMSC_INTP(fc_b_slope_2),
	DMSC_INTP(fc_t2_max),
	DMSC_INTP(fc_t2_par),
	DMSC_INTP(fc_t3_stren),
	DMSC_INTP(fc_c_par_1),
	DMSC_INTP(fc_c_par_2),
	DMSC_INTP(fc_c_min),
	DMSC_INTP(fc_c_max),
	DMSC_INTP(fc_lum_thres),
	DMSC_INTP(fc_lum_stren),
	DMSC_INTP_SAME(deir_r_oe_max),
	DMSC_INTP_SAME(deir_r_oe_min),
	DMSC_INTP_SAME(deir_b_oe_max),
	DMSC_INTP_SAME(deir_b_oe_min),
	DMSC_INTP_SAME(deir_fusion_thres),
	DMSC_INTP_SAME(deir_fusion_stren),
	DMSC_INTP(edge_1_thres),
	DMSC_INTP(edge_1_unused),
	DMSC_INTP(edge_1_slope),
	DMSC_INTP(edge_2_thres),
	DMSC_INTP(edge_2_unused),
	DMSC_INTP(edge_2_slope),
	DMSC_INTP(edge_3_thres),
	DMSC_INTP(edge_3_unused),
	DMSC_INTP(edge_3_slope),
	DMSC_INTP(sp_3_par),
	DMSC_INTP(sp_3_thres),
	DMSC_INTP(sp_3_ext_stren),
	DMSC_INTP(sp_3_ext_thres_1),
	DMSC_INTP(sp_3_ext_thres_2),
	DMSC_INTP(sp_3_dir_thres),
	DMSC_INTP(sp_3_b_stren),
	DMSC_INTP(sp_3_w_stren),
	DMSC_INTP(sp_3_w_par),
	DMSC_INTP(sp_3_dark_thres),
	DMSC_INTP(sp_3_dark_par),
	DMSC_INTP(sp_3_brig_thres),
	DMSC_INTP(sp_3_brig_par),
	DMSC_INTP(sp_3_oe_stren),
	DMSC_INTP(sp_3_ns_stren_1),
	DMSC_INTP(sp_3_ns_stren_2),
	DMSC_INTP(uu_np),
	DMSC_INTP(sp_d_np),
	DMSC_INTP(sp_ud_np),
	DMSC_INTP(sp_3_np),
};

static struct tiz_pipe dmsc_pipe[TIZ_PIPE_NUM] = {
	{ .gain = TIZ_GAIN_NONE },
	{ .gain = TIZ_GAIN_NONE },
};

static const struct tiz_module dmsc_module = {
	.offset = offsetof(struct tisp_tuning, dmsc),
	.param_size = sizeof(struct dmsc_params),
	.val_size = sizeof(struct dmsc_values),
	.intp = dmsc_intp,
	.intp_num = ARRAY_SIZE(dmsc_intp),
	.pipe = dmsc_pipe,
};

/* the sharpness, the user's setting; the tables that it scales */
static int dmsc_ratio[TIZ_PIPE_NUM] = { TIZ_RATIO_UNITY, TIZ_RATIO_UNITY };

#define DMSC_SHARP(name, limit)	{ offsetof(struct dmsc_params, name), limit }
static const struct {
	u16 table;
	u16 max;
} dmsc_sharp[] = {
	DMSC_SHARP(sp_d_w_stren, 600),
	DMSC_SHARP(sp_d_b_stren, 600),
	DMSC_SHARP(sp_ud_w_stren, 600),
	DMSC_SHARP(sp_ud_b_stren, 600),
	DMSC_SHARP(uu_stren, 800),
	DMSC_SHARP(wdr_sp_d_w_stren, 800),
	DMSC_SHARP(wdr_sp_d_b_stren, 800),
	DMSC_SHARP(wdr_sp_ud_w_stren, 800),
	DMSC_SHARP(wdr_sp_ud_b_stren, 800),
	DMSC_SHARP(wdr_uu_stren, 800),
};

/* a parameter of the mode in use */
#define DMSC_SEL(dev, p, name)	(dmsc_pipe[dev].wdr ? (p)->wdr_##name : (p)->name)

/* 8-bit values for fields of 12 bits */
#define DMSC_MIN12(v)	((v) << 4)
#define DMSC_MAX12(v)	((v) << 4 | 0xf)

void tisp_dmsc_reg_trig(int dev)
{
	system_reg_write(DMSC_BASE(dev) + 0x19c, 1);
}

/* the registers that don't follow the gain */
void tisp_dmsc_noref_reg_cfg(int dev)
{
	struct dmsc_params *p = dmsc_pipe[dev].param;
	const u8 *enable = DMSC_SEL(dev, p, enable);
	const u8 *uu = DMSC_SEL(dev, p, uu_fixed);
	const u8 *ud = DMSC_SEL(dev, p, sp_ud_fixed);
	const u8 *fc1 = DMSC_SEL(dev, p, fc_fixed_1);
	const u8 *fc2 = DMSC_SEL(dev, p, fc_fixed_2);
	const u8 *sp3 = DMSC_SEL(dev, p, sp_3_fixed);
	const u8 *oe3 = DMSC_SEL(dev, p, sp_3_oe_en);
	const u16 *level = DMSC_SEL(dev, p, edge_levels);
	u32 base = DMSC_BASE(dev);
	int i;

	if (!enable[DMSC_EN_LIMIT_D])
		p->sp_d_limit[0] = p->sp_d_limit[1] = 0;
	if (!enable[DMSC_EN_LIMIT_UD])
		p->sp_ud_limit[0] = p->sp_ud_limit[1] = 0;
	if (!enable[DMSC_EN_LIMIT_3])
		p->sp_3_limit[0] = p->sp_3_limit[1] = 0;

	system_reg_write(base, p->out_opt);
	system_reg_write(base + 0x54, p->sp_d_limit[0]);
	system_reg_write(base + 0x58, p->sp_d_limit[1]);
	system_reg_write(base + 0x6c, p->sp_ud_limit[0]);
	system_reg_write(base + 0x70, p->sp_ud_limit[1]);
	system_reg_write(base + 0x90, fc2[3] | fc2[0] << 6 | fc2[1] << 16);
	system_reg_write(base + 0xb0, ud[12] | ud[11] << 8 | ud[10] << 15 | ud[9] << 27);
	system_reg_write(base + 0xb4, ud[5] | ud[4] << 4 | ud[3] << 8 | ud[2] << 16 |
			 ud[1] << 24 | ud[0] << 27);
	system_reg_write(base + 0x144, p->deir_oe_en[1] | p->deir_oe_en[0] << 8);
	for (i = 0; i < ARRAY_SIZE(p->deir_rgb); i += 2)
		system_reg_write(base + 0x150 + i * 2,
				 tiz_pack16(p->deir_rgb[i], p->deir_rgb[i + 1]));
	system_reg_write(base + 0x184, p->awb_gain[1] | p->awb_gain[0] << 16 |
			 p->awb_gain[2] << 28);
	system_reg_write(base + 0x1a8, uu[1] << 24);

	system_reg_write(base + 0x1c4, tiz_pack16(level[0], level[1]));
	system_reg_write(base + 0x1d0, tiz_pack16(level[2], level[3]));
	system_reg_write(base + 0x1dc, tiz_pack16(level[4], level[5]));
	system_reg_write(base + 0x1e0, level[6]);

	system_reg_write(base + 0x1e4, sp3[1] | sp3[2] << 4 | sp3[3] << 8 | sp3[0] << 12);
	system_reg_write(base + 0x1ec, oe3[1] | oe3[0] << 8);
	system_reg_write(base + 0x1f0, sp3[4] | sp3[5] << 4 | sp3[6] << 8 | sp3[7] << 12);
	system_reg_write(base + 0x1f4, sp3[8]);
	system_reg_write(base + 0x1f8, sp3[9] | sp3[10] << 8 | sp3[11] << 12);
	system_reg_write(base + 0x200, p->sp_3_limit[0]);
	system_reg_write(base + 0x21c, sp3[15] | enable[DMSC_EN_OUT_1] << 4 |
			 enable[DMSC_EN_OUT_2] << 8);
	system_reg_write(base + 0x23c, fc2[2] | fc1[0] << 8 | fc2[4] << 12 | fc1[1] << 20);
}

/* the values of what is switched off */
static void dmsc_apply_enable(const u8 *enable, struct dmsc_values *v)
{
	if (!enable[DMSC_EN_FC]) {
		v->fc_alias_stren = 0;
		v->fc_t1_stren = 0;
		v->fc_t2_stren = 0;
		v->fc_t3_stren = 0;
		v->fc_lum_stren = 0;
	}
	if (!enable[DMSC_EN_EDGE]) {
		v->edge_1_slope = 8;
		v->edge_2_slope = 8;
		v->edge_3_slope = 8;
	}
	if (!enable[DMSC_EN_EXT_D])
		v->sp_d_ext_stren = 0;
	if (!enable[DMSC_EN_EXT_UD])
		v->sp_ud_ext_stren = 0;
	if (!enable[DMSC_EN_EXT_3])
		v->sp_3_ext_stren = 0;
	if (!enable[DMSC_EN_LUM_D]) {
		v->sp_d_dark_thres = 0;
		v->sp_d_brig_thres = 255;
	}
	if (!enable[DMSC_EN_LUM_UD]) {
		v->sp_ud_dark_thres = 0;
		v->sp_ud_brig_thres = 255;
	}
	if (!enable[DMSC_EN_LUM_3]) {
		v->sp_3_dark_thres = 0;
		v->sp_3_brig_thres = 255;
	}
	if (!enable[DMSC_EN_ALIAS]) {
		v->alias_stren = 0;
		v->nor_alias_par = 0;
		v->sp_alias_stren = 0;
		v->fc_alias_stren = 0;
	}
}

/* 32 values with 6 bits, five to a register */
static void dmsc_write_np(u32 reg, const u8 *np)
{
	int i;

	for (i = 0; i < 30; i += 5, reg += 4)
		system_reg_write(reg, np[i] | np[i + 1] << 6 | np[i + 2] << 12 |
				 np[i + 3] << 18 | np[i + 4] << 24);
	system_reg_write(reg, np[30] | np[31] << 6);
}

void tisp_dmsc_ref_reg_cfg(int dev)
{
	const struct dmsc_params *p = dmsc_pipe[dev].param;
	struct dmsc_values *v = dmsc_pipe[dev].val;
	const u8 *d = DMSC_SEL(dev, p, sp_d_fixed);
	const u8 *ud = DMSC_SEL(dev, p, sp_ud_fixed);
	const u8 *ud_ns = DMSC_SEL(dev, p, sp_ud_ns_fixed);
	const u8 *sp3 = DMSC_SEL(dev, p, sp_3_fixed);
	const u8 *sp3_ns = DMSC_SEL(dev, p, sp_3_ns_fixed);
	u32 base = DMSC_BASE(dev);
	int i;

	dmsc_apply_enable(DMSC_SEL(dev, p, enable), v);

	/* directions and interpolation */
	system_reg_write(base + 0x4, p->uu_par_4 << 1 | p->uu_par_3 << 8 | v->uu_par << 10 |
			 DMSC_SEL(dev, p, uu_fixed)[0] << 31);
	system_reg_write(base + 0x8, v->uu_stren | v->uu_thres << 17);
	system_reg_write(base + 0xc, tiz_pack16(v->alias_dir_thres_1, v->alias_dir_thres_2));
	system_reg_write(base + 0x10, v->hv_thres_2 << 1 | v->hv_par_2 << 17);
	system_reg_write(base + 0x14, v->hv_thres_1 << 1 | v->hv_par_1 << 17);
	system_reg_write(base + 0x20, v->hv_stren << 2 | p->dir_par[1] << 16 | p->dir_par[0] << 24);
	system_reg_write(base + 0x24, v->aa_thres << 1 | v->aa_par << 17);
	system_reg_write(base + 0x28, v->aa_stren << 2 | p->dir_par[3] << 16 | p->dir_par[2] << 24);
	system_reg_write(base + 0x2c, v->hvaa_thres << 1 | v->hvaa_par << 17);
	system_reg_write(base + 0x30, v->hvaa_stren << 2 | p->dir_par[5] << 16 |
			 p->dir_par[4] << 24);
	system_reg_write(base + 0x34, p->alias_par[1] | p->alias_par[2] << 6 |
			 p->alias_par[0] << 10 | v->alias_stren << 20);
	system_reg_write(base + 0x38, tiz_pack16(v->alias_thres_1, v->alias_thres_2));
	system_reg_write(base + 0x3c, v->nor_alias_thres << 1 | v->nor_alias_par << 17);
	system_reg_write(base + 0x40, p->nor_par[1] | v->nor_stren << 6 | p->nor_par[0] << 16);

	/* sharpening */
	system_reg_write(base + 0x44, d[0] << 2 | v->sp_d_par_2 << 7 | v->sp_d_par_1 << 17);
	system_reg_write(base + 0x48, tiz_pack16(v->sp_d_b_stren, v->sp_d_w_stren));
	system_reg_write(base + 0x4c, v->sp_d_dark_par << 2 | v->sp_d_brig_par << 18);
	system_reg_write(base + 0x50, DMSC_MIN12(v->sp_d_dark_thres) |
			 DMSC_MAX12(v->sp_d_brig_thres) << 16);
	system_reg_write(base + 0x5c, ud[13] << 2 | ud[6] << 4 | ud[7] << 8 | ud[8] << 12 |
			 v->sp_ud_par_1 << 16);
	system_reg_write(base + 0x60, tiz_pack16(v->sp_ud_b_stren, v->sp_ud_w_stren));
	system_reg_write(base + 0x64, v->sp_ud_dark_par << 4 | v->sp_ud_brig_par << 20);
	system_reg_write(base + 0x68, DMSC_MIN12(v->sp_ud_dark_thres) |
			 DMSC_MAX12(v->sp_ud_brig_thres) << 16);
	system_reg_write(base + 0x74, p->sp_alias_par | v->sp_alias_thres << 17);
	system_reg_write(base + 0x78, v->rgb_dir_thres | v->rgb_dir_par << 17);
	system_reg_write(base + 0x7c, p->rgb_alias_par | v->rgb_alias_stren << 5 |
			 v->sp_alias_stren << 16);

	/* false colours */
	system_reg_write(base + 0x80, v->fc_t3_stren | v->fc_t2_stren << 7 |
			 v->fc_t1_stren << 14 | v->fc_alias_stren << 21);
	system_reg_write(base + 0x84, v->fc_t1_thres | v->fc_t1_par << 17);
	system_reg_write(base + 0x88, v->fc_t1_slope_2 << 4 | v->fc_t1_slope_1 << 16);
	system_reg_write(base + 0x8c, DMSC_MAX12(v->fc_t2_max) | v->fc_t2_par << 12 |
			 v->fc_t2_slope << 19);
	system_reg_write(base + 0x9c, tiz_pack16(v->fc_t2_thres, v->fc_t3_thres));

	system_reg_write(base + 0xa4, p->sp_d_win5_par | v->sp_d_v2_win5_thres << 16);
	system_reg_write(base + 0xac, v->sp_d_oe_stren << 2 | d[1] << 16);
	system_reg_write(base + 0xb8, v->sp_ud_std_stren | ud[14] << 8 | v->sp_ud_std_thres << 16);
	system_reg_write(base + 0xc4, ud[16] | v->sp_ud_oe_stren << 12 | ud[15] << 27);

	/* RGB-IR */
	system_reg_write(base + 0x148, DMSC_MIN12(v->deir_r_oe_min) |
			 DMSC_MAX12(v->deir_r_oe_max) << 16);
	system_reg_write(base + 0x14c, DMSC_MIN12(v->deir_b_oe_min) |
			 DMSC_MAX12(v->deir_b_oe_max) << 16);
	system_reg_write(base + 0x180, v->fc_lum_stren | v->fc_lum_thres << 16);
	system_reg_write(base + 0x188, p->deir_fusion_par | v->deir_fusion_stren << 8 |
			 v->deir_fusion_thres << 16);

	system_reg_write(base + 0x1ac, tiz_pack16(v->sp_d_ext_stren, v->sp_ud_ext_stren));
	system_reg_write(base + 0x1b0, v->sp_d_ext_thres_2 << 1 | v->sp_ud_ext_thres_2 << 18);
	system_reg_write(base + 0x1b4, v->sp_d_ext_thres_1 << 1 | v->sp_ud_ext_thres_1 << 16);
	system_reg_write(base + 0x1b8, v->sp_d_ext_par);

	system_reg_write(base + 0x1bc, v->edge_1_thres);
	system_reg_write(base + 0x1c0, v->edge_1_thres | v->edge_1_slope << 16);
	system_reg_write(base + 0x1c8, v->edge_2_thres);
	system_reg_write(base + 0x1cc, v->edge_2_thres | v->edge_2_slope << 16);
	system_reg_write(base + 0x1d4, v->edge_3_thres);
	system_reg_write(base + 0x1d8, v->edge_3_thres | v->edge_3_slope << 16);

	/* the third sharpening */
	system_reg_write(base + 0x1e8, v->sp_3_par << 1 | v->sp_3_thres << 16);
	system_reg_write(base + 0x1fc, sp3[12] | v->sp_3_dir_thres << 4);
	system_reg_write(base + 0x204, tiz_pack16(v->sp_3_b_stren, p->sp_3_limit[1]));
	system_reg_write(base + 0x208, v->sp_3_w_stren | v->sp_3_w_par << 16 | sp3[13] << 24);
	system_reg_write(base + 0x20c, v->sp_3_dark_thres << 4 | v->sp_3_dark_par << 18);
	system_reg_write(base + 0x210, DMSC_MAX12(v->sp_3_brig_thres) | v->sp_3_brig_par << 18);
	system_reg_write(base + 0x214, v->sp_3_ext_stren | v->sp_3_ext_thres_1 << 17);
	system_reg_write(base + 0x218, sp3[14] | v->sp_3_oe_stren << 6);

	/* false colours: the limits */
	system_reg_write(base + 0x220, v->fc_a_thres_1 | DMSC_MAX12(v->fc_a_max) << 16);
	system_reg_write(base + 0x224, tiz_pack16(v->fc_a_thres_2, v->fc_a_thres_3));
	system_reg_write(base + 0x228, v->fc_a_slope_1 | v->fc_a_slope_2 << 16);
	system_reg_write(base + 0x22c, tiz_pack16(v->fc_b_thres_2, v->fc_b_thres_1));
	system_reg_write(base + 0x230, DMSC_MIN12(v->fc_b_min) | DMSC_MAX12(v->fc_b_max) << 16);
	system_reg_write(base + 0x234, tiz_pack16(v->fc_b_thres_3, v->fc_b_thres_4));
	system_reg_write(base + 0x238, v->fc_b_slope_1 | v->fc_b_slope_2 << 16);
	system_reg_write(base + 0x240, v->sp_3_ext_thres_2 << 1);
	system_reg_write(base + 0x244, DMSC_MIN12(v->fc_c_min) | DMSC_MAX12(v->fc_c_max) << 16);
	system_reg_write(base + 0x248, v->fc_c_par_1 << 1 |
			 (v->fc_c_par_2 + (v->fc_c_par_1 << 1)) << 16);

	/* the noise curves */
	system_reg_write(base + 0x26c, sp3_ns[1] | v->sp_3_ns_stren_1 << 12);
	system_reg_write(base + 0x270, sp3_ns[0] | v->sp_3_ns_stren_2 << 8);
	system_reg_write(base + 0x274, ud_ns[1] | v->sp_ud_ns_stren_1 << 12);
	system_reg_write(base + 0x278, ud_ns[0] | v->sp_ud_ns_stren_2 << 8);
	for (i = 0; i < 16; i += 2)
		system_reg_write(base + 0xc8 + i * 2, v->uu_np[i] << 4 | v->uu_np[i + 1] << 20);
	dmsc_write_np(base + 0xf4, v->sp_d_np);
	dmsc_write_np(base + 0x11c, v->sp_ud_np);
	for (i = 0; i < 32; i += 4)
		system_reg_write(base + 0x24c + i, tiz_pack8(&v->sp_3_np[i]));
}

void tisp_dmsc_intp(int dev, u32 gain)
{
	tiz_interpolate(&dmsc_module, dev, gain);
}

int tisp_dmsc_wdr_en(int dev, int enable)
{
	dmsc_pipe[dev].wdr = enable;

	return 0;
}

int tisp_dmsc_all_reg_refresh(int dev, u32 gain)
{
	tisp_dmsc_intp(dev, gain);
	tisp_dmsc_noref_reg_cfg(dev);
	tisp_dmsc_ref_reg_cfg(dev);
	tisp_dmsc_reg_trig(dev);

	return 0;
}

void tisp_dmsc_intp_reg_refresh(int dev, u32 gain)
{
	tisp_dmsc_intp(dev, gain);
	tisp_dmsc_ref_reg_cfg(dev);
	tisp_dmsc_reg_trig(dev);
}

/* a new gain: ignored while it stays within step of the current one */
void tisp_dmsc_par_refresh(int dev, u32 gain, u32 step)
{
	switch (tiz_update_gain(&dmsc_module, dev, gain, step)) {
	case TIZ_GAIN_FIRST:
		tisp_dmsc_all_reg_refresh(dev, gain);
		break;
	case TIZ_GAIN_MOVED:
		tisp_dmsc_intp_reg_refresh(dev, gain);
		break;
	case TIZ_GAIN_KEEP:
		break;
	}
}

int tisp_dmsc_refresh(int dev, u32 gain)
{
	tisp_dmsc_par_refresh(dev, gain, DMSC_GAIN_STEP);

	return tisp_dmsc_all_reg_refresh(dev, dmsc_pipe[dev].gain);
}

/* below 128 towards no sharpening, above it towards the tables' limits */
int tisp_dmsc_sharpness_set(int dev, u8 ratio)
{
	const void *tuned = tparamsN[dev]->dmsc;
	void *param = dmsc_pipe[dev].param;
	const u16 *src;
	u16 *dst;
	int i, j;

	dmsc_ratio[dev] = ratio;

	for (i = 0; i < ARRAY_SIZE(dmsc_sharp); i++) {
		src = tuned + dmsc_sharp[i].table;
		dst = param + dmsc_sharp[i].table;
		for (j = 0; j < TIZ_GAIN_POINTS; j++) {
			if (ratio <= TIZ_RATIO_UNITY)
				dst[j] = src[j] * ratio >> 7;
			else
				dst[j] = src[j] + (dmsc_sharp[i].max - src[j]) *
						  (ratio - TIZ_RATIO_UNITY) / 128;
		}
	}

	return tisp_dmsc_all_reg_refresh(dev, dmsc_pipe[dev].gain);
}

void tisp_dmsc_params_refresh(int dev)
{
	tiz_param_load(&dmsc_module, dev);
	if (dmsc_ratio[dev] != TIZ_RATIO_UNITY)
		tisp_dmsc_sharpness_set(dev, dmsc_ratio[dev] & 0xff);
}

static int dmsc_init(int dev)
{
	BUILD_BUG_ON(sizeof(struct dmsc_params) != TISP_DMSC_PARAM_SIZE);

	if (tiz_pipe_init(&dmsc_module, dev))
		return -ENOMEM;

	tisp_dmsc_params_refresh(dev);
	dmsc_pipe[dev].gain = TIZ_GAIN_NONE;

	return tisp_dmsc_refresh(dev, TIZ_GAIN_1X);
}

int tisp_dmsc_main_init(void)
{
	return dmsc_init(TIZ_PIPE_MAIN);
}

int tisp_dmsc_sec_init(void)
{
	return dmsc_init(TIZ_PIPE_SEC);
}

int tisp_dmsc_main_deinit(void)
{
	tiz_pipe_deinit(&dmsc_module, TIZ_PIPE_MAIN);

	return 0;
}

int tisp_dmsc_sec_deinit(void)
{
	tiz_pipe_deinit(&dmsc_module, TIZ_PIPE_SEC);

	return 0;
}

/* another set of tuning parameters is in use */
int tisp_dmsc_dn_params_refresh(int dev)
{
	tisp_dmsc_params_refresh(dev);

	return tisp_dmsc_all_reg_refresh(dev, dmsc_pipe[dev].gain);
}

int tisp_dmsc_param_array_get(int dev, void *buf, u32 *size)
{
	return tiz_param_get(&dmsc_module, dev, buf, size);
}

int tisp_dmsc_param_array_set(int dev, const void *buf)
{
	tiz_param_set(&dmsc_module, dev, buf);

	return tisp_dmsc_all_reg_refresh(dev, dmsc_pipe[dev].gain);
}
