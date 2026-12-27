/* SPDX-License-Identifier: MIT */
#ifndef A1_H265_H
#define A1_H265_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	H265_NAL_RADL_N = 6,
	H265_NAL_RADL_R = 7,
	H265_NAL_RASL_N = 8,
	H265_NAL_RASL_R = 9,
	H265_NAL_BLA_W_LP = 16,
	H265_NAL_BLA_N_LP = 18,
	H265_NAL_IDR_W_RADL = 19,
	H265_NAL_IDR_N_LP = 20,
	H265_NAL_CRA = 21,
	H265_NAL_VPS = 32,
	H265_NAL_SPS = 33,
	H265_NAL_PPS = 34,
	H265_NAL_AUD = 35,
	H265_NAL_EOS = 36,
	H265_NAL_EOB = 37,
};

#define H265_MAX_SPS		16
#define H265_MAX_PPS		64
#define H265_MAX_RPS		64
#define H265_MAX_REFS		16
#define H265_MAX_TILE_COLS	20
#define H265_MAX_TILE_ROWS	22

/* The coefficients in the order they are coded: 4x4, 8x8, 16x16, 32x32 */
struct h265_scaling {
	uint8_t coef[4][6][64];
	uint8_t dc[2][6];
};

struct h265_rps {
	uint8_t num_neg, num_pos;
	uint16_t used;			/* a bit for each of delta_poc */
	int32_t delta_poc[H265_MAX_REFS];	/* negative ones first */
};

struct h265_sps {
	uint32_t width, height;		/* coded */
	uint32_t crop_x, crop_y, crop_width, crop_height;
	uint8_t log2_max_poc_lsb;
	uint8_t dpb_size, num_reorder;
	uint32_t max_latency;		/* pictures, 0 for no limit */
	uint8_t log2_min_cb, log2_ctb;
	uint8_t log2_min_tb, log2_max_tb;
	uint8_t max_depth_inter, max_depth_intra;
	bool scaling_enabled;
	struct h265_scaling scaling;
	bool amp, sao, pcm, temporal_mvp, strong_intra;
	uint8_t pcm_bits_y, pcm_bits_c, log2_min_pcm, log2_max_pcm;
	bool pcm_loop_filter_disabled;
	uint8_t num_rps;
	struct h265_rps rps[H265_MAX_RPS];
	bool long_term_present;
	uint8_t num_long_term;
	uint16_t lt_poc_lsb[32];
	uint32_t lt_used;
	bool bt601, full_range;
};

struct h265_pps {
	uint8_t sps_id;
	bool dependent_slices, output_flag_present, sign_hiding;
	bool cabac_init_present, constrained_intra, transform_skip;
	bool cu_qp_delta, slice_chroma_qp, weighted_pred, weighted_bipred;
	bool transquant_bypass, tiles, entropy_sync;
	bool loop_filter_across_tiles, loop_filter_across_slices;
	bool deblocking_control, deblocking_override, deblocking_disabled;
	bool lists_modification, slice_header_extension, scaling_present;
	uint8_t extra_slice_header_bits;
	uint8_t num_ref_idx[2];
	int8_t init_qp, cb_qp_offset, cr_qp_offset;
	int8_t beta_offset_div2, tc_offset_div2;
	uint8_t cu_qp_delta_depth, log2_parallel_merge;
	uint8_t num_cols, num_rows;
	bool uniform;
	uint16_t col_width[H265_MAX_TILE_COLS];
	uint16_t row_height[H265_MAX_TILE_ROWS];
	struct h265_scaling scaling;
};

struct h265_slice {
	uint8_t nal_type, temporal_id;
	bool first;
	uint8_t pps_id;
	uint8_t type;			/* 0 B, 1 P, 2 I */
	bool output;
	uint32_t poc_lsb;
	struct h265_rps rps;
	uint8_t num_long_term;
	struct {
		uint32_t poc;
		bool has_msb, used;
	} lt[H265_MAX_REFS];
	/* bits from pic_output_flag up to the reference picture sets' end */
	uint16_t skip_bits;
};

struct h265_params {
	struct h265_sps *sps[H265_MAX_SPS];
	struct h265_pps *pps[H265_MAX_PPS];
};

static inline bool h265_is_irap(unsigned int type)
{
	return type >= H265_NAL_BLA_W_LP && type <= 23;
}

static inline bool h265_is_idr(unsigned int type)
{
	return type == H265_NAL_IDR_W_RADL || type == H265_NAL_IDR_N_LP;
}

static inline bool h265_is_rasl(unsigned int type)
{
	return type == H265_NAL_RASL_N || type == H265_NAL_RASL_R;
}

/* 0, -EBADMSG, -EOPNOTSUPP or -ENOMEM; the data starts with the NAL header */
int h265_parse_sps(struct h265_params *params, const uint8_t *nal, size_t len);
int h265_parse_pps(struct h265_params *params, const uint8_t *nal, size_t len);
/* Of a slice segment that is not the first only the start is filled in */
int h265_parse_slice(const struct h265_params *params, const uint8_t *nal,
		     size_t len, struct h265_slice *slice);

/* Column widths and row heights in CTBs, false if they do not fit */
bool h265_tile_sizes(const struct h265_sps *sps, const struct h265_pps *pps,
		     uint16_t cols[H265_MAX_TILE_COLS],
		     uint16_t rows[H265_MAX_TILE_ROWS]);

/* Raster position (y << 3 | x) of the i-th coefficient of the up-right scan */
unsigned int h265_scan_pos(unsigned int size, unsigned int i);

#endif
