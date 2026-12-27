/* SPDX-License-Identifier: MIT */
#ifndef A1_H264_H
#define A1_H264_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	H264_NAL_SLICE = 1,
	H264_NAL_PART_A = 2,
	H264_NAL_PART_C = 4,
	H264_NAL_IDR = 5,
	H264_NAL_SEI = 6,
	H264_NAL_SPS = 7,
	H264_NAL_PPS = 8,
	H264_NAL_AUD = 9,
	H264_NAL_END_SEQ = 10,
	H264_NAL_END_STREAM = 11,
};

#define H264_MAX_SPS		32
#define H264_MAX_PPS		256
#define H264_MAX_MMCO		66

/* As coded: which lists there are, which of them are the default ones */
struct h264_scaling {
	bool present;
	uint8_t coded, use_default;
	uint8_t list4[6][16], list8[2][64];
};

struct h264_sps {
	uint8_t log2_max_frame_num;
	uint8_t poc_type;
	uint8_t log2_max_poc_lsb;
	bool delta_pic_order_always_zero;
	int32_t offset_for_non_ref_pic;
	int32_t offset_for_top_to_bottom;
	uint8_t num_ref_frames_in_cycle;
	int32_t offset_for_ref_frame[255];
	uint8_t max_num_ref_frames;
	bool gaps_allowed;
	bool direct_8x8;
	struct h264_scaling scaling;
	uint16_t width_mbs, height_mbs;
	/* the visible part, in pixels */
	uint16_t x, y, width, height;
	uint8_t dpb_size;
	uint8_t num_reorder;
	bool bt601, full_range;
};

struct h264_pps {
	bool valid;
	uint8_t sps_id;
	bool cabac;
	bool pic_order_present;
	uint8_t num_ref_idx[2];
	bool weighted_pred;
	uint8_t weighted_bipred_idc;
	bool redundant_pic_cnt_present;
	int8_t init_qp, cb_qp_offset, cr_qp_offset;
	bool deblocking_control, constrained_intra, transform_8x8;
	struct h264_scaling scaling;
};

struct h264_mmco {
	uint8_t op;
	uint8_t long_idx;
	uint32_t pic_num;	/* difference_of_pic_nums_minus1 or long_term_pic_num */
};

struct h264_slice {
	uint8_t nal_type;
	uint8_t ref_idc;
	uint32_t first_mb;
	uint8_t type;		/* 0 P, 1 B, 2 I */
	uint8_t pps_id;
	uint16_t frame_num;
	uint16_t idr_pic_id;
	uint16_t poc_lsb;
	int32_t delta_poc_bottom;
	int32_t delta_poc[2];
	uint8_t redundant_pic_cnt;
	/* bits of the picture order count and of dec_ref_pic_marking() */
	uint16_t poc_bits, marking_bits;
	bool long_term_reference;	/* IDR */
	bool adaptive_marking;
	uint8_t num_mmco;
	struct h264_mmco mmco[H264_MAX_MMCO];
};

struct h264_params {
	struct h264_sps *sps[H264_MAX_SPS];
	struct h264_pps pps[H264_MAX_PPS];
};

/* 0, -EBADMSG, -EOPNOTSUPP or -ENOMEM; the data starts with the NAL header */
int h264_parse_sps(struct h264_params *params, const uint8_t *nal, size_t len);
int h264_parse_pps(struct h264_params *params, const uint8_t *nal, size_t len);
int h264_parse_slice(const struct h264_params *params, const uint8_t *nal,
		     size_t len, struct h264_slice *slice);
/*
 * The lists to use, in the order they are coded: 4x4, then 8x8 intra and
 * inter. False if they are all flat.
 */
bool h264_scaling_lists(const struct h264_sps *sps, const struct h264_pps *pps,
			uint8_t list4[6][16], uint8_t list8[2][64]);
/* 7.4.1.2.4 */
bool h264_new_picture(const struct h264_slice *prev,
		      const struct h264_slice *slice);

#endif
