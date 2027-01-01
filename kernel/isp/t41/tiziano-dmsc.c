/*
 * Demosaicing, sharpening and false colour removal (dmsc).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-core.h"
#include "tiziano-modules.h"
#include "tiziano-table.h"

#define DMSC_BASE		0xa000
#define DMSC_UPDATE		(DMSC_BASE + 0x19c)
#define DMSC_END		(DMSC_BASE + 0x2f4)
#define DMSC_VERSION		0x344

/* smaller changes of the gain are ignored */
#define DMSC_GAIN_STEP		0x100

/* the strongest sharpening that the user can choose */
#define DMSC_STREN_MAX		600

/* out_opt from 1 to this shows something of the inside instead of the picture */
#define DMSC_DEBUG_MAX		6
#define DMSC_DEBUG_CTL		(1 << 6)	/* in ISP_WDR_CTL */

/* indices of "enable"; there are three sharpenings: _D, _UD and _3 */
enum {
	DMSC_EN_D,		/* the sharpenings themselves */
	DMSC_EN_UD,
	DMSC_EN_3,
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

/* as in the tuning file */
struct dmsc_params {
	u16 awb_gain[3];
	u16 alias_dir_thres_2[TIZ_GAIN_POINTS];
	u16 alias_dir_thres_1[TIZ_GAIN_POINTS];
	u16 sp_d_limit[2];
	u16 sp_ud_limit[2];
	u16 deir_fusion_thres[TIZ_GAIN_POINTS];
	u16 deir_rgb[24];
	u16 sp_3_limit[2];
	u8 out_opt;
	u8 dir_par[6];
	u8 hv_thres_2[TIZ_GAIN_POINTS];
	u8 hv_par_2[TIZ_GAIN_POINTS];
	u8 uu_par_3;
	u8 uu_par_4;
	u8 alias_par[3];
	u8 nor_par;
	u8 rgb_alias_par;
	u8 sp_d_win5_par;
	u8 sp_alias_par;
	u8 deir_oe_en[2];
	u8 deir_fusion_par;
	u8 deir_r_oe_max[TIZ_GAIN_POINTS];
	u8 deir_r_oe_min[TIZ_GAIN_POINTS];
	u8 deir_b_oe_max[TIZ_GAIN_POINTS];
	u8 deir_b_oe_min[TIZ_GAIN_POINTS];
	u8 deir_fusion_stren[TIZ_GAIN_POINTS];
	u8 ext_con_1[3];
	u8 ext_en[4];
	u8 ext_con_2[5];
	u16 uu_stren[TIZ_GAIN_POINTS];
	u16 alias_thres_1[TIZ_GAIN_POINTS];
	u16 alias_thres_2[TIZ_GAIN_POINTS];
	u16 rgb_dir_thres[TIZ_GAIN_POINTS];
	u16 sp_d_ext_stren[TIZ_GAIN_POINTS];
	u16 sp_d_v2_win5_thres[TIZ_GAIN_POINTS];
	u16 sp_d_ext_par[TIZ_GAIN_POINTS];
	u16 sp_d_w_stren[TIZ_GAIN_POINTS];
	u16 sp_d_b_stren[TIZ_GAIN_POINTS];
	u16 sp_ud_ext_stren[TIZ_GAIN_POINTS];
	u16 sp_ud_ext_thres_1[TIZ_GAIN_POINTS];
	u16 sp_ud_w_stren[TIZ_GAIN_POINTS];
	u16 sp_ud_b_stren[TIZ_GAIN_POINTS];
	u16 sp_ud_std_thres[TIZ_GAIN_POINTS];
	u16 fc_t1_thres[TIZ_GAIN_POINTS];
	u16 fc_t2_thres[TIZ_GAIN_POINTS];
	u16 fc_a_thres_2[TIZ_GAIN_POINTS];
	u16 fc_a_thres_3[TIZ_GAIN_POINTS];
	u16 fc_a_thres_1[TIZ_GAIN_POINTS];
	u16 fc_t1_slope_1[TIZ_GAIN_POINTS];
	u16 fc_a_slope_1[TIZ_GAIN_POINTS];
	u16 fc_t2_slope[TIZ_GAIN_POINTS];
	u16 fc_t3_thres[TIZ_GAIN_POINTS];
	u16 fc_b_thres_3[TIZ_GAIN_POINTS];
	u16 fc_b_thres_4[TIZ_GAIN_POINTS];
	u16 fc_b_thres_1[TIZ_GAIN_POINTS];
	u16 fc_b_thres_2[TIZ_GAIN_POINTS];
	u16 fc_b_slope_1[TIZ_GAIN_POINTS];
	u16 fc_lum_thres[TIZ_GAIN_POINTS];
	u16 edge_levels[7];
	u16 edge_2_thres[TIZ_GAIN_POINTS];
	u16 edge_3_thres[TIZ_GAIN_POINTS];
	u16 sp_3_thres[TIZ_GAIN_POINTS];
	u16 sp_3_ext_stren[TIZ_GAIN_POINTS];
	u16 sp_3_dir_thres[TIZ_GAIN_POINTS];
	u16 sp_3_b_stren[TIZ_GAIN_POINTS];
	u16 sp_3_w_stren[TIZ_GAIN_POINTS];
	u16 ext_thres_1[2][TIZ_GAIN_POINTS];
	u16 ext_thres_2[2][TIZ_GAIN_POINTS];
	u16 sp_d_level_stren[6][TIZ_GAIN_POINTS];
	u16 sp_ud_level_stren[6][TIZ_GAIN_POINTS];
	u16 sp_3_level_stren[6][TIZ_GAIN_POINTS];
	u8 enable[DMSC_EN_NUM];
	u8 hv_thres_1[TIZ_GAIN_POINTS];
	u8 hv_par_1[TIZ_GAIN_POINTS];
	u8 hv_stren[TIZ_GAIN_POINTS];
	u8 aa_thres[TIZ_GAIN_POINTS];
	u8 aa_par[TIZ_GAIN_POINTS];
	u8 aa_stren[TIZ_GAIN_POINTS];
	u8 hvaa_thres[TIZ_GAIN_POINTS];
	u8 hvaa_par[TIZ_GAIN_POINTS];
	u8 hvaa_stren[TIZ_GAIN_POINTS];
	u8 uu_fixed[2];
	u8 uu_par[TIZ_GAIN_POINTS];
	u8 uu_thres[TIZ_GAIN_POINTS];
	u8 alias_stren[TIZ_GAIN_POINTS];
	u8 nor_alias_thres[TIZ_GAIN_POINTS];
	u8 nor_alias_par[TIZ_GAIN_POINTS];
	u8 nor_stren[TIZ_GAIN_POINTS];
	u8 sp_alias_stren[TIZ_GAIN_POINTS];
	u8 rgb_dir_par[TIZ_GAIN_POINTS];
	u8 rgb_alias_stren[TIZ_GAIN_POINTS];
	u8 sp_alias_thres[TIZ_GAIN_POINTS];
	u8 sp_d_fixed[2];
	u8 sp_d_ext_thres_1[TIZ_GAIN_POINTS];
	u8 sp_d_ext_thres_2[TIZ_GAIN_POINTS];
	u8 sp_d_par_1[TIZ_GAIN_POINTS];
	u8 sp_d_par_2[TIZ_GAIN_POINTS];
	u8 sp_d_dark_thres[TIZ_GAIN_POINTS];
	u8 sp_d_dark_par[TIZ_GAIN_POINTS];
	u8 sp_d_brig_thres[TIZ_GAIN_POINTS];
	u8 sp_d_brig_par[TIZ_GAIN_POINTS];
	u8 sp_d_oe_stren[TIZ_GAIN_POINTS];
	u8 sp_ud_fixed[17];
	u8 sp_ud_ext_thres_2[TIZ_GAIN_POINTS];
	u8 sp_ud_par_1[TIZ_GAIN_POINTS];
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
	u8 ext_fixed[2];
	u8 fc_alias_stren[TIZ_GAIN_POINTS];
	u8 fc_t1_par[TIZ_GAIN_POINTS];
	u8 fc_t1_stren[TIZ_GAIN_POINTS];
	u8 fc_t1_slope_2[TIZ_GAIN_POINTS];
	u8 fc_a_max[TIZ_GAIN_POINTS];
	u8 fc_a_slope_2[TIZ_GAIN_POINTS];
	u8 fc_t2_stren[TIZ_GAIN_POINTS];
	u8 fc_b_min[TIZ_GAIN_POINTS];
	u8 fc_b_max[TIZ_GAIN_POINTS];
	u8 fc_b_slope_2[TIZ_GAIN_POINTS];
	u8 fc_t2_max[TIZ_GAIN_POINTS];
	u8 fc_t2_par[TIZ_GAIN_POINTS];
	u8 fc_t3_stren[TIZ_GAIN_POINTS];
	u8 fc_c_par_1[TIZ_GAIN_POINTS];
	u8 fc_c_par_2[TIZ_GAIN_POINTS];
	u8 fc_c_min[TIZ_GAIN_POINTS];
	u8 fc_c_max[TIZ_GAIN_POINTS];
	u8 fc_lum_stren[TIZ_GAIN_POINTS];
	u8 edge_1_thres[TIZ_GAIN_POINTS];
	u8 edge_1_base[TIZ_GAIN_POINTS];
	u8 edge_1_slope[TIZ_GAIN_POINTS];
	u8 edge_2_base[TIZ_GAIN_POINTS];
	u8 edge_2_slope[TIZ_GAIN_POINTS];
	u8 edge_3_base[TIZ_GAIN_POINTS];
	u8 edge_3_slope[TIZ_GAIN_POINTS];
	u8 sp_3_oe_en[2];
	u8 sp_3_par[TIZ_GAIN_POINTS];
	u8 sp_3_fixed[16];
	u8 sp_3_ext_thres_1[TIZ_GAIN_POINTS];
	u8 sp_3_ext_thres_2[TIZ_GAIN_POINTS];
	u8 sp_3_w_par[TIZ_GAIN_POINTS];
	u8 sp_3_dark_thres[TIZ_GAIN_POINTS];
	u8 sp_3_dark_par[TIZ_GAIN_POINTS];
	u8 sp_3_brig_thres[TIZ_GAIN_POINTS];
	u8 sp_3_brig_par[TIZ_GAIN_POINTS];
	u8 sp_3_oe_stren[TIZ_GAIN_POINTS];
	u8 sp_3_ns_fixed[2];
	u8 sp_3_ns_stren_1[TIZ_GAIN_POINTS];
	u8 sp_3_ns_stren_2[TIZ_GAIN_POINTS];
	u8 ext_np[32][TIZ_GAIN_POINTS];
	u8 ext_par_1[TIZ_GAIN_POINTS];
	u8 ext_par_2[TIZ_GAIN_POINTS];
	u8 ext_par_3[14][TIZ_GAIN_POINTS];
	u8 nor_base[TIZ_GAIN_POINTS];
	u8 ext_par_4[3][TIZ_GAIN_POINTS];
	u8 uu_np[16][TIZ_GAIN_POINTS];
	u8 sp_d_np[32][TIZ_GAIN_POINTS];
	u8 sp_ud_np[32][TIZ_GAIN_POINTS];
	u8 sp_3_np[32][TIZ_GAIN_POINTS];
};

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
	u8 edge_1_base;
	u8 edge_1_slope;
	u16 edge_2_thres;
	u8 edge_2_base;
	u8 edge_2_slope;
	u16 edge_3_thres;
	u8 edge_3_base;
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
	u8 ext_np[32];
	u8 ext_par_1;
	u16 ext_thres_1[2];
	u8 ext_par_2;
	u16 ext_thres_2[2];
	u8 ext_par_3[14];
	u8 nor_base;
	u8 ext_par_4[3];
	u16 sp_d_level_stren[6];
	u16 sp_ud_level_stren[6];
	u16 sp_3_level_stren[6];
};

#define DMSC_INTP(name)	TIZ_INTP(struct dmsc_params, struct dmsc_values, name)
static const struct tiz_intp dmsc_intp[] = {
	DMSC_INTP(hv_thres_2),
	DMSC_INTP(hv_par_2),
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
	DMSC_INTP(alias_dir_thres_2),
	DMSC_INTP(alias_dir_thres_1),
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
	DMSC_INTP(deir_r_oe_max),
	DMSC_INTP(deir_r_oe_min),
	DMSC_INTP(deir_b_oe_max),
	DMSC_INTP(deir_b_oe_min),
	DMSC_INTP(deir_fusion_thres),
	DMSC_INTP(deir_fusion_stren),
	DMSC_INTP(edge_1_thres),
	DMSC_INTP(edge_1_base),
	DMSC_INTP(edge_1_slope),
	DMSC_INTP(edge_2_thres),
	DMSC_INTP(edge_2_base),
	DMSC_INTP(edge_2_slope),
	DMSC_INTP(edge_3_thres),
	DMSC_INTP(edge_3_base),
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
	DMSC_INTP(ext_np),
	DMSC_INTP(ext_par_1),
	DMSC_INTP(ext_thres_1),
	DMSC_INTP(ext_par_2),
	DMSC_INTP(ext_thres_2),
	DMSC_INTP(ext_par_3),
	DMSC_INTP(nor_base),
	DMSC_INTP(ext_par_4),
	DMSC_INTP(sp_d_level_stren),
	DMSC_INTP(sp_ud_level_stren),
	DMSC_INTP(sp_3_level_stren),
};

/* .param points to the parameters in use */
static struct tiz_pipe dmsc_pipe[TIZ_PIPE_NUM];

static const struct tiz_module dmsc_module = {
	.intp = dmsc_intp,
	.intp_num = ARRAY_SIZE(dmsc_intp),
	.pipe = dmsc_pipe,
};

/* the sharpness, the user's setting */
static u8 dmsc_ratio[TIZ_PIPE_NUM];
/* a debug picture is on */
static bool dmsc_debug;

/* 8-bit values for fields of 12 bits */
#define DMSC_MIN12(v)	((v) << 4)
#define DMSC_MAX12(v)	((v) << 4 | 0xf)

/* registers to be saved for a suspend, up to but not with the last one */
static const struct {
	u32 first;
	u32 end;
} dmsc_pm_regs[] = {
	{ DMSC_BASE, DMSC_UPDATE },
	{ DMSC_UPDATE + 4, DMSC_END },
};

int tisp_dmsc_pm_get_regsize(int dev, u32 *num)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(dmsc_pm_regs); i++)
		*num += (dmsc_pm_regs[i].end - dmsc_pm_regs[i].first) / 4;

	return 0;
}

int tisp_dmsc_pm_resume(int dev)
{
	system_reg_write(DMSC_UPDATE, 1);

	return 0;
}

int tisp_dmsc_pm_suspend(int dev, u32 **buf)
{
	u32 reg;
	int i;

	for (i = 0; i < ARRAY_SIZE(dmsc_pm_regs); i++) {
		for (reg = dmsc_pm_regs[i].first; reg < dmsc_pm_regs[i].end; reg += 4) {
			*(*buf)++ = reg;
			*(*buf)++ = system_reg_read(reg);
		}
	}

	return 0;
}

void tisp_dmsc_reg_trig(int dev)
{
	system_reg_write(DMSC_UPDATE, 1);
}

/* the registers that don't follow the gain */
void tisp_dmsc_noref_reg_cfg(int dev)
{
	struct dmsc_params *p = dmsc_pipe[dev].param;
	const u8 *enable = p->enable;
	const u8 *uu = p->uu_fixed;
	const u8 *ud = p->sp_ud_fixed;
	const u8 *fc1 = p->fc_fixed_1;
	const u8 *fc2 = p->fc_fixed_2;
	const u8 *sp3 = p->sp_3_fixed;
	const u8 *oe3 = p->sp_3_oe_en;
	const u16 *level = p->edge_levels;
	u32 base = DMSC_BASE;
	int i;

	if (!enable[DMSC_EN_D])
		p->sp_d_limit[0] = p->sp_d_limit[1] = 0;
	if (!enable[DMSC_EN_UD])
		p->sp_ud_limit[0] = p->sp_ud_limit[1] = 0;
	if (!enable[DMSC_EN_3])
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
	system_reg_write(base + 0x2b0, (p->ext_en[0] & 1) | (p->ext_en[1] & 3) << 4 |
			 (p->ext_en[2] & 1) << 8 | (p->ext_en[3] & 7) << 12);
}

/* the values of what is switched off */
static void dmsc_apply_enable(const u8 *enable, struct dmsc_values *v)
{
	if (!enable[DMSC_EN_D]) {
		v->sp_d_w_stren = 0;
		v->sp_d_b_stren = 0;
		memset(v->sp_d_level_stren, 0, sizeof(v->sp_d_level_stren));
	}
	if (!enable[DMSC_EN_UD]) {
		v->sp_ud_w_stren = 0;
		v->sp_ud_b_stren = 0;
		memset(v->sp_ud_level_stren, 0, sizeof(v->sp_ud_level_stren));
	}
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

/* three values with 10 bits, or two with 12 */
static u32 dmsc_pack10(const u16 *v)
{
	return (v[0] & 0x3ff) | (v[1] & 0x3ff) << 10 | (v[2] & 0x3ff) << 20;
}

static u32 dmsc_pack12(const u16 *v)
{
	return (v[0] & 0xfff) | (v[1] & 0xfff) << 12;
}

/* the registers behind the noise curves */
static void dmsc_write_ext(const struct dmsc_params *p, const struct dmsc_values *v)
{
	u32 base = DMSC_BASE;
	int i;

	for (i = 0; i < ARRAY_SIZE(v->ext_np); i += 4)
		system_reg_write(base + 0x28c + i, tiz_pack8(&v->ext_np[i]) & 0x7f7f7f7f);

	system_reg_write(base + 0x2ac, v->ext_par_1 | (p->ext_con_1[0] & 3) << 8 |
			 (p->ext_con_1[1] & 1) << 16 | (p->ext_con_1[2] & 1) << 24);
	system_reg_write(base + 0x2b4, dmsc_pack12(v->ext_thres_1) | (v->ext_par_2 & 0x7f) << 24);
	system_reg_write(base + 0x2b8, (p->ext_fixed[0] & 0x3f) | (v->ext_thres_2[1] & 0xfff) << 8 |
			 v->ext_thres_2[0] << 20);
	system_reg_write(base + 0x2bc, (v->ext_par_3[0] & 0x7f) | (p->ext_fixed[1] & 0x3f) << 8 |
			 (p->ext_con_2[0] & 1) << 16 | (p->ext_con_2[1] & 1) << 24);
	system_reg_write(base + 0x2c0, (p->ext_con_2[2] & 3) | (v->ext_par_3[1] & 0x7f) << 12 |
			 (v->ext_par_3[2] & 0x7f) << 24);
	system_reg_write(base + 0x2c4, (v->ext_par_3[3] & 0x7f) | (v->ext_par_3[4] & 0x7f) << 12 |
			 (v->ext_par_3[5] & 0x7f) << 24);
	system_reg_write(base + 0x2c8, (v->ext_par_3[6] & 0x7f) | (v->ext_par_3[7] & 0xf) << 8 |
			 (v->ext_par_3[8] & 0xf) << 16 | (v->ext_par_3[9] & 0xf) << 24);
	system_reg_write(base + 0x2cc, v->ext_par_3[10] << 4 | (p->ext_con_2[3] & 3) << 24);
	system_reg_write(base + 0x2d0, (p->ext_con_2[4] & 0xf) | v->ext_par_3[11] << 8 |
			 v->ext_par_3[12] << 16 | v->ext_par_3[13] << 24);
	system_reg_write(base + 0x2d4, v->ext_par_4[0] | v->ext_par_4[1] << 8 |
			 v->ext_par_4[2] << 16);

	system_reg_write(base + 0x2d8, dmsc_pack10(&v->sp_d_level_stren[0]));
	system_reg_write(base + 0x2dc, dmsc_pack10(&v->sp_d_level_stren[3]));
	system_reg_write(base + 0x2e0, dmsc_pack12(&v->sp_ud_level_stren[0]));
	system_reg_write(base + 0x2e4, dmsc_pack12(&v->sp_ud_level_stren[2]));
	system_reg_write(base + 0x2e8, dmsc_pack12(&v->sp_ud_level_stren[4]));
	system_reg_write(base + 0x2ec, dmsc_pack10(&v->sp_3_level_stren[0]));
	system_reg_write(base + 0x2f0, dmsc_pack10(&v->sp_3_level_stren[3]));
}

void tisp_dmsc_ref_reg_cfg(int dev)
{
	const struct dmsc_params *p = dmsc_pipe[dev].param;
	struct dmsc_values *v = dmsc_pipe[dev].val;
	const u8 *d = p->sp_d_fixed;
	const u8 *ud = p->sp_ud_fixed;
	const u8 *ud_ns = p->sp_ud_ns_fixed;
	const u8 *sp3 = p->sp_3_fixed;
	const u8 *sp3_ns = p->sp_3_ns_fixed;
	u32 base = DMSC_BASE;
	int i;

	dmsc_apply_enable(p->enable, v);

	/* directions and interpolation */
	system_reg_write(base + 0x4, p->uu_par_4 | p->uu_par_3 << 8 | v->uu_par << 10 |
			 p->uu_fixed[0] << 31);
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
	system_reg_write(base + 0x40, v->nor_base | v->nor_stren << 8 | p->nor_par << 16);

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
	system_reg_write(base + 0x1c0, v->edge_1_base | v->edge_1_slope << 16);
	system_reg_write(base + 0x1c8, v->edge_2_thres);
	system_reg_write(base + 0x1cc, v->edge_2_base | v->edge_2_slope << 16);
	system_reg_write(base + 0x1d4, v->edge_3_thres);
	system_reg_write(base + 0x1d8, v->edge_3_base | v->edge_3_slope << 16);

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
			 min(v->fc_c_par_2 + (v->fc_c_par_1 << 1), 360) << 16);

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

	dmsc_write_ext(p, v);
}

void tisp_dmsc_intp(int dev, u32 gain)
{
	struct dmsc_values *v = dmsc_pipe[dev].val;
	u8 ratio = dmsc_ratio[dev];

	tiz_interpolate(&dmsc_module, dev, gain);

	v->sp_d_w_stren = tisp_ratio(ratio, v->sp_d_w_stren, DMSC_STREN_MAX);
	v->sp_d_b_stren = tisp_ratio(ratio, v->sp_d_b_stren, DMSC_STREN_MAX);
	v->sp_ud_w_stren = tisp_ratio(ratio, v->sp_ud_w_stren, DMSC_STREN_MAX);
	v->sp_ud_b_stren = tisp_ratio(ratio, v->sp_ud_b_stren, DMSC_STREN_MAX);
	v->uu_stren = tisp_ratio(ratio, v->uu_stren, DMSC_STREN_MAX);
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

	return 0;
}

int tisp_dmsc_init(int dev)
{
	struct tiz_pipe *pipe = &dmsc_pipe[dev];

	BUILD_BUG_ON(sizeof(struct dmsc_params) != TISP_DMSC_PARAM_SIZE);

	pipe->val = private_vmalloc(sizeof(struct dmsc_values));
	if (!pipe->val) {
		ISP_ERROR("vmalloc error!!!\n");
		return -ENOMEM;
	}
	memset(pipe->val, 0, sizeof(struct dmsc_values));

	pipe->param = tparamsP[dev]->dmsc;
	pipe->gain = TIZ_GAIN_NONE;
	dmsc_ratio[dev] = TIZ_RATIO_UNITY;
	tisp_dmsc_refresh(dev, TIZ_GAIN_1X);
	system_reg_write(DMSC_VERSION, 0x20220702);

	tpm_cb[TISP_PM_DMSC].get_regsize = tisp_dmsc_pm_get_regsize;
	tpm_cb[TISP_PM_DMSC].suspend = tisp_dmsc_pm_suspend;
	tpm_cb[TISP_PM_DMSC].resume = tisp_dmsc_pm_resume;

	return 0;
}

int tisp_dmsc_deinit(int dev)
{
	if (dmsc_pipe[dev].val)
		private_vfree(dmsc_pipe[dev].val);
	dmsc_pipe[dev].val = NULL;
	dmsc_pipe[dev].param = NULL;
	memset(&tpm_cb[TISP_PM_DMSC], 0, sizeof(tpm_cb[TISP_PM_DMSC]));

	return 0;
}

/* another set of tuning parameters is in use */
int tisp_dmsc_dn_params_refresh(int dev, int day_night)
{
	tisp_dmsc_all_reg_refresh(dev, dmsc_pipe[dev].gain);

	return 0;
}

int tisp_dmsc_param_array_get(int dev, void *buf, u32 *size)
{
	memcpy(buf, dmsc_pipe[dev].param, sizeof(struct dmsc_params));
	*size = sizeof(struct dmsc_params);

	return 0;
}

/* back from a debug picture: the ISP is stopped at a frame's end and restarted */
static void dmsc_debug_off(void)
{
	u32 reset;

	system_reg_write(ISP_STOP, system_reg_read(ISP_STOP) | 1);
	while (!(system_reg_read(ISP_STOP_STATE) & 1))
		;
	system_reg_write(ISP_WDR_CTL, system_reg_read(ISP_WDR_CTL) & ~DMSC_DEBUG_CTL);
	reset = system_reg_read(ISP_RESET);
	system_reg_write(ISP_RESET, reset | ISP_RESET_WDR);
	system_reg_write(ISP_RESET, reset & ~ISP_RESET_WDR);
	tisp_ipc_triger();
	dmsc_debug = false;
}

int tisp_dmsc_param_array_set(int dev, const void *buf)
{
	struct dmsc_params *p = dmsc_pipe[dev].param;

	memcpy(p, buf, sizeof(*p));
	if (p->out_opt >= 1 && p->out_opt <= DMSC_DEBUG_MAX) {
		system_reg_write(ISP_WDR_CTL, system_reg_read(ISP_WDR_CTL) | DMSC_DEBUG_CTL);
		tisp_dmsc_all_reg_refresh(dev, dmsc_pipe[dev].gain);
		dmsc_debug = true;
	} else {
		tisp_dmsc_all_reg_refresh(dev, dmsc_pipe[dev].gain);
		if (dmsc_debug)
			dmsc_debug_off();
	}

	return 0;
}

/* 128 is as tuned */
int tisp_dmsc_sharpness_set(int dev, u8 ratio)
{
	dmsc_ratio[dev] = ratio;

	return tisp_dmsc_all_reg_refresh(dev, dmsc_pipe[dev].gain);
}
