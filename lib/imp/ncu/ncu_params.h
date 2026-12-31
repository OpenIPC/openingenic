/* SPDX-License-Identifier: MIT */
/*
 * What /etc/sensor/<sensor>_nd.bin says about the noise reduction of the T20's
 * encoder. The file is a message of 248 numbers in the wire format of
 * Protocol Buffers; the names are those of its fields.
 */
#ifndef NCU_PARAMS_H
#define NCU_PARAMS_H

#include <stdint.h>

#define NCU_LEVELS	8

/* the values that depend on the gain */
struct ncu_level {
	int32_t ncu_tdns_min_thres;
	int32_t ncu_tdns_strength;
	int32_t ncu_tdns_peak_adjust;
	int32_t ncu_psn_incr_stre_max;
	int32_t ncu_sdns_hv_thres;
	int32_t ncu_sdns_mv_thres;
	int32_t ncu_sdns_smo_mo_min_thres;
	int32_t ncu_sdns_tex_mo_min_thres;
	int32_t ncu_sdns_hv_thres_ds;
	int32_t ncu_sdns_mv_thres_ds;
	int32_t ncu_sdns_smo_mo_min_thres_ds;
	int32_t ncu_sdns_tex_mo_min_thres_ds;
	int32_t blur_diff_thres;
	int32_t diff_num_thres;
	int32_t pixel_blur_diff_thres;
};

struct ncu_params {
	uint32_t reserved[3];
	int32_t dump_params;
	int32_t ori_width;
	int32_t ori_height;
	int32_t ncu_tdns_en;
	int32_t ncu_sdns_en;
	int32_t ncu_sdns_en_ds;
	int32_t ncu_shrp_en;
	int32_t ncu_sdns_mv_use_en;
	int32_t ncu_tdns_abs_mode;
	int32_t ncu_tdns_strength;
	int32_t ncu_tdns_min_thres;
	int32_t ncu_tdns_peak_adjust;
	int32_t ncu_tdns_slope;
	int32_t ncu_psn_number;
	int32_t ncu_psn_incr_stre;
	int32_t ncu_psn_incr_stre_max;
	int32_t ncu_psn_stre_max;
	int32_t ncu_sdns_mv_thres;
	int32_t ncu_sdns_mv_thres_ds;
	int32_t ncu_sdns_smo_mo_min_thres;
	int32_t ncu_sdns_tex_mo_min_thres;
	int32_t ncu_sdns_smo_mo_min_thres_ds;
	int32_t ncu_sdns_tex_mo_min_thres_ds;
	int32_t ncu_sdns_hv_thres;
	int32_t ncu_sdns_hv_thres_ds;
	int32_t ncu_sdns_hv_ratio;
	int32_t ncu_sdns_aa_thres;
	int32_t ncu_sdns_edge_calc_abs_mode;
	int32_t ncu_sdns_edge_calc_window;
	int32_t ncu_sdns_edge_cmp_mode;
	int32_t ncu_sdns_smo_central_en;
	int32_t ncu_sdns_smo_window;
	int32_t ncu_sdns_smo_strength;
	int32_t ncu_sdns_smo_min_thres;
	int32_t ncu_sdns_smo_peak_adjust;
	int32_t ncu_sdns_smo_slope;
	int32_t ncu_sdns_tex_central_en;
	int32_t ncu_sdns_tex_window;
	int32_t ncu_sdns_tex_use_edge;
	int32_t ncu_sdns_tex_strength;
	int32_t ncu_sdns_tex_min_thres;
	int32_t ncu_sdns_tex_peak_adjust;
	int32_t ncu_sdns_tex_slope;
	int32_t ncu_sdns_smo_mo_central_en;
	int32_t ncu_sdns_smo_mo_window;
	int32_t ncu_sdns_smo_mo_strength;
	int32_t ncu_sdns_smo_mo_peak_adjust;
	int32_t ncu_sdns_smo_mo_slope;
	int32_t ncu_sdns_tex_mo_central_en;
	int32_t ncu_sdns_tex_mo_window;
	int32_t ncu_sdns_tex_mo_use_edge;
	int32_t ncu_sdns_tex_mo_strength;
	int32_t ncu_sdns_tex_mo_peak_adjust;
	int32_t ncu_sdns_tex_mo_slope;
	int32_t lum_calc_window;
	int32_t ncu_dk_y_thres;
	int32_t ncu_br_y_thres;
	int32_t ncu_dk_tdns_strength;
	int32_t ncu_dk_tdns_min_thres;
	int32_t ncu_dk_tdns_peak_adjust;
	int32_t ncu_dk_tdns_slope;
	int32_t ncu_br_tdns_strength;
	int32_t ncu_br_tdns_min_thres;
	int32_t ncu_br_tdns_peak_adjust;
	int32_t ncu_br_tdns_slope;
	int32_t ncu_sdns_dk_hv_thres;
	int32_t ncu_sdns_dk_hv_thres_step;
	int32_t ncu_sdns_dk_hv_thres_dir;
	int32_t ncu_sdns_dk_aa_thres;
	int32_t ncu_sdns_dk_aa_thres_step;
	int32_t ncu_sdns_dk_aa_thres_dir;
	int32_t ncu_sdns_dk_window;
	int32_t ncu_sdns_dk_strength;
	int32_t ncu_sdns_dk_min_thres;
	int32_t ncu_sdns_dk_thres_step;
	int32_t ncu_sdns_dk_thres_dir;
	int32_t ncu_sdns_dk_peak_adjust;
	int32_t ncu_sdns_dk_slope;
	int32_t ncu_sdns_br_hv_thres;
	int32_t ncu_sdns_br_hv_thres_step;
	int32_t ncu_sdns_br_hv_thres_dir;
	int32_t ncu_sdns_br_aa_thres;
	int32_t ncu_sdns_br_aa_thres_step;
	int32_t ncu_sdns_br_aa_thres_dir;
	int32_t ncu_sdns_br_window;
	int32_t ncu_sdns_br_strength;
	int32_t ncu_sdns_br_min_thres;
	int32_t ncu_sdns_br_thres_step;
	int32_t ncu_sdns_br_thres_dir;
	int32_t ncu_sdns_br_peak_adjust;
	int32_t ncu_sdns_br_slope;
	int32_t ncu_shrp_mode;
	int32_t ncu_shrp_mask_mode;
	int32_t ncu_shrp_window;
	int32_t ncu_shrp_high_stre;
	int32_t ncu_shrp_low_stre;
	int32_t ncu_shrp_alias_high_stre;
	int32_t ncu_shrp_alias_low_stre;
	int32_t ncu_shrp_high_roof;
	int32_t ncu_shrp_low_roof;
	int32_t ncu_dk_shrp_stre;
	int32_t ncu_br_shrp_stre;
	int32_t ncu_low_cut;
	int32_t ncu_high_cut;
	int32_t block_h_size;
	int32_t block_w_size;
	int32_t block_h_size_ds;
	int32_t block_w_size_ds;
	int32_t skip_h_size;
	int32_t skip_w_size;
	int32_t skip_h_size_ds;
	int32_t skip_w_size_ds;
	int32_t blur_radius_size;
	int32_t blur_radius_size_ds;
	int32_t blur_diff_thres;
	int32_t blur_diff_thres_change_ds;
	int32_t diff_num_thres;
	int32_t pixel_blur_diff_thres;
	int32_t mv_block_limit;
	int32_t mv_block_limit_ds;
	int32_t gain_threshold[NCU_LEVELS];
	struct ncu_level level[NCU_LEVELS];
};
_Static_assert(sizeof(struct ncu_params) == 1004, "the encoder reads it by offset");
_Static_assert(__builtin_offsetof(struct ncu_params, gain_threshold) == 0x1ec, "the same");

/* the present values; NULL until a file was read, the same address after that */
const struct ncu_params *get_ncu_params(void);

/* reads the file of a sensor; only the first one counts */
int init_ncu_params(const char *sensor);

/* once a second: the values for this gain */
int refresh_ncu_params(uint32_t gain);

#endif
