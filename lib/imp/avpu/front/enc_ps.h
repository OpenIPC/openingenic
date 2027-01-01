// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Encoder library, T31, T40 and T41: parameter sets, scaling lists, writers of their syntax.
 * Members are named as in ITU-T H.264 and H.265. */
#ifndef ENC_PS_H
#define ENC_PS_H

#include "enc_param.h"

#define MAX_NUM_CPB		32
#define MAX_SUB_LAYER		7
#define MAX_REF			16
#define AL_MAX_COLUMNS_TILE	20
#define AL_MAX_ROWS_TILE	22
#define AL_MAX_NUM_TILE		440
#define AVC_NUM_8x8_LISTS	(ENC_T31 ? 2 : 6)	/* T40 and T41 have room for those of 4:4:4 */

typedef struct {
	uint8_t general_profile_space;
	uint8_t general_tier_flag;
	uint8_t general_profile_idc;
	uint8_t general_profile_compatibility_flag[32];
	uint8_t general_progressive_source_flag;
	uint8_t general_interlaced_source_flag;
	uint8_t general_non_packed_constraint_flag;
	uint8_t general_frame_only_constraint_flag;
	uint16_t general_rext_profile_flags;
	uint8_t general_max_12bit_constraint_flag;
	uint8_t general_max_10bit_constraint_flag;
	uint8_t general_max_8bit_constraint_flag;
	uint8_t general_max_422chroma_constraint_flag;
	uint8_t general_max_420chroma_constraint_flag;
	uint8_t general_max_monochrome_constraint_flag;
	uint8_t general_intra_constraint_flag;
	uint8_t general_one_picture_only_constraint_flag;
	uint8_t general_lower_bit_rate_constraint_flag;
#if ENC_T41
	uint8_t general_max_14bit_constraint_flag;
	uint8_t general_inbld_flag;
#endif
	uint8_t general_level_idc;
	uint8_t sub_layer_profile_present_flag[8];
	uint8_t sub_layer_level_present_flag[8];
	uint8_t sub_layer_profile_space[8];
	uint8_t sub_layer_tier_flag[8];
	uint8_t sub_layer_profile_idc[8];
	uint8_t sub_layer_profile_compatibility_flag[8][32];
	uint8_t sub_layer_progressive_source_flag[8];
	uint8_t sub_layer_interlaced_source_flag[8];
	uint8_t sub_layer_non_packed_constraint_flag[8];
	uint8_t sub_layer_frame_only_constraint_flag[8];
	uint8_t sub_layer_max_12bit_constraint_flag[8];
	uint8_t sub_layer_max_10bit_constraint_flag[8];
	uint8_t sub_layer_max_8bit_constraint_flag[8];
	uint8_t sub_layer_max_422chroma_constraint_flag[8];
	uint8_t sub_layer_max_420chroma_constraint_flag[8];
	uint8_t sub_layer_max_monochrome_constraint_flag[8];
	uint8_t sub_layer_intra_constraint_flag[8];
	uint8_t sub_layer_one_picture_only_constraint_flag[8];
	uint8_t sub_layer_lower_bit_rate_constraint_flag[8];
#if ENC_T41
	uint8_t sub_layer_max_14bit_constraint_flag[8];
	uint8_t sub_layer_inbld_flag[8];
#endif
	uint8_t sub_layer_level_idc[8];
} AL_THevcProfilevel;
ENC_OFF(AL_THevcProfilevel, general_rext_profile_flags, 0x28);
ENC_OFF(AL_THevcProfilevel, general_level_idc, ENC_T41 ? 0x35 : 0x33);
ENC_SIZE(AL_THevcProfilevel, ENC_T41 ? 0x1de : 0x1cc);

typedef struct {
	uint8_t scaling_list_pred_mode_flag[4][6];
	uint8_t scaling_list_pred_matrix_id_delta[4][6];
	uint8_t scaling_list_dc_coeff[2][6];
	uint8_t ScalingList[4][6][64];
	uint8_t UseDefaultScalingMatrixFlag[20];
} AL_TSCLParam;
ENC_OFF(AL_TSCLParam, scaling_list_dc_coeff, 0x30);
ENC_OFF(AL_TSCLParam, ScalingList, 0x3c);
ENC_SIZE(AL_TSCLParam, 0x650);

typedef struct {
	uint8_t inter_ref_pic_set_prediction_flag;
	uint8_t delta_idx_minus1;
	uint8_t delta_rps_sign;
	uint16_t abs_delta_rps_minus1;
	uint8_t used_by_curr_pic_flag[MAX_REF];
	uint8_t use_delta_flag[MAX_REF];
	uint8_t num_negative_pics;
	uint8_t num_positive_pics;
	uint16_t delta_poc_s0_minus1[MAX_REF];
	uint16_t delta_poc_s1_minus1[MAX_REF];
	uint8_t used_by_curr_pic_s0_flag[MAX_REF];
	uint8_t used_by_curr_pic_s1_flag[MAX_REF];
} AL_TRefPicSet;

typedef struct {
	uint32_t bit_rate_value_minus1[MAX_NUM_CPB];
	uint32_t cpb_size_value_minus1[MAX_NUM_CPB];
	uint32_t cpb_size_du_value_minus1[MAX_NUM_CPB];
	uint32_t bit_rate_du_value_minus1[MAX_NUM_CPB];
	uint8_t cbr_flag[MAX_NUM_CPB];
} AL_TSubHrdParam;
ENC_SIZE(AL_TSubHrdParam, 0x220);

typedef struct {
	uint8_t nal_hrd_parameters_present_flag;
	uint8_t vcl_hrd_parameters_present_flag;
	uint8_t sub_pic_hrd_params_present_flag;
	uint8_t tick_divisor_minus2;
	uint8_t du_cpb_removal_delay_increment_length_minus1;
	uint8_t sub_pic_cpb_params_in_pic_timing_sei_flag;
	uint8_t dpb_output_delay_du_length_minus1;
	uint8_t bit_rate_scale;
	uint8_t cpb_size_scale;
	uint8_t cpb_size_du_scale;
	uint8_t initial_cpb_removal_delay_length_minus1;
	uint8_t au_cpb_removal_delay_length_minus1;
	uint8_t dpb_output_delay_length_minus1;
	uint8_t time_offset_length;
	uint8_t fixed_pic_rate_general_flag[8];
	uint8_t fixed_pic_rate_within_cvs_flag[8];
	uint32_t elemental_duration_in_tc_minus1[8];
	uint8_t low_delay_hrd_flag[8];
	uint32_t cpb_cnt_minus1[8];
	AL_TSubHrdParam nal_sub_hrd_param;
	AL_TSubHrdParam vcl_sub_hrd_param;
} AL_THrdParam;
ENC_OFF(AL_THrdParam, bit_rate_scale, 0x07);
ENC_OFF(AL_THrdParam, cpb_cnt_minus1, 0x48);
ENC_OFF(AL_THrdParam, nal_sub_hrd_param, 0x68);
ENC_SIZE(AL_THrdParam, 0x4a8);

typedef struct {
	uint8_t aspect_ratio_info_present_flag;
	uint8_t aspect_ratio_idc;
	uint16_t sar_width;
	uint16_t sar_height;
	uint8_t overscan_info_present_flag;
	uint8_t overscan_appropriate_flag;
	uint8_t video_signal_type_present_flag;
	uint8_t video_format;
	uint8_t video_full_range_flag;
	uint8_t colour_description_present_flag;
	uint8_t colour_primaries;
	uint8_t transfer_characteristics;
	uint8_t matrix_coefficients;
	uint8_t chroma_loc_info_present_flag;
	uint8_t chroma_sample_loc_type_top_field;
	uint8_t chroma_sample_loc_type_bottom_field;
	uint8_t neutral_chroma_indication_flag;
	uint8_t field_seq_flag;
	uint8_t frame_field_info_present_flag;
	uint8_t default_display_window_flag;
	uint32_t def_disp_win_left_offset;
	uint32_t def_disp_win_right_offset;
	uint32_t def_disp_win_top_offset;
	uint32_t def_disp_win_bottom_offset;
	uint8_t vui_timing_info_present_flag;
	uint32_t vui_num_units_in_tick;
	uint32_t vui_time_scale;
	uint8_t vui_poc_proportional_to_timing_flag;
	uint32_t vui_num_ticks_poc_diff_one_minus1;
	uint8_t vui_hrd_parameters_present_flag;
	AL_THrdParam hrd_param;
	uint8_t poc_proportional_to_timing_flag;
	uint8_t fixed_frame_rate_flag;
	uint8_t low_delay_hrd_flag;
	uint8_t pic_struct_present_flag;
	uint32_t num_reorder_frames;
	uint32_t max_dec_frame_buffering;
	uint8_t bitstream_restriction_flag;
	uint8_t tiles_fixed_structure_flag;
	uint8_t motion_vectors_over_pic_boundaries_flag;
	uint8_t restricted_ref_pic_lists_flag;
	uint8_t min_spatial_segmentation_idc;
	uint8_t max_bytes_per_pic_denom;
	uint8_t max_bits_per_min_cu_denom;
	uint8_t log2_max_mv_length_horizontal;
	uint8_t log2_max_mv_length_vertical;
} AL_TVuiParam;
ENC_OFF(AL_TVuiParam, chroma_loc_info_present_flag, 0x0f);
ENC_OFF(AL_TVuiParam, vui_timing_info_present_flag, 0x28);
ENC_OFF(AL_TVuiParam, hrd_param, 0x40);
ENC_OFF(AL_TVuiParam, fixed_frame_rate_flag, 0x4e9);
ENC_OFF(AL_TVuiParam, bitstream_restriction_flag, 0x4f4);

/* ---- AVC ---- */
typedef struct {
	int profile_idc;
	uint8_t constraint_set0_flag;
	uint8_t constraint_set1_flag;
	uint8_t constraint_set2_flag;
	uint8_t constraint_set3_flag;
	uint8_t constraint_set4_flag;
	uint8_t constraint_set5_flag;
	uint8_t reserved_zero_2bits;
	int level_idc;
	uint8_t seq_parameter_set_id;
	uint8_t chroma_format_idc;
	uint8_t separate_colour_plane_flag;
	uint8_t bit_depth_luma_minus8;
	uint8_t bit_depth_chroma_minus8;
	uint8_t qpprime_y_zero_transform_bypass_flag;
	uint8_t seq_scaling_matrix_present_flag;
	uint8_t seq_scaling_list_present_flag[6 + AVC_NUM_8x8_LISTS];
	uint8_t ScalingList4x4[6][16];
	uint8_t ScalingList8x8[AVC_NUM_8x8_LISTS][64];
	AL_TSCLParam scaling_list_param;
	uint8_t log2_max_frame_num_minus4;
	uint8_t pic_order_cnt_type;
	uint8_t log2_max_pic_order_cnt_lsb_minus4;
	uint8_t delta_pic_order_always_zero_flag;
	int offset_for_non_ref_pic;
	int offset_for_top_to_bottom_field;
	uint8_t num_ref_frames_in_pic_order_cnt_cycle;
	int offset_for_ref_frame[256];
	uint32_t max_num_ref_frames;
	uint8_t gaps_in_frame_num_value_allowed_flag;
	uint16_t pic_width_in_mbs_minus1;
	uint16_t pic_height_in_map_units_minus1;
	uint8_t frame_mbs_only_flag;
#if ENC_T41
	uint8_t field_pic_flag, bottom_field_flag;
#endif
	uint8_t mb_adaptive_frame_field_flag;
	uint8_t direct_8x8_inference_flag;
	uint8_t frame_cropping_flag;
	int frame_crop_left_offset;
	int frame_crop_right_offset;
	int frame_crop_top_offset;
	int frame_crop_bottom_offset;
	uint8_t vui_parameters_present_flag;
	AL_TVuiParam vui_param;
	int iCurrInitialCpbRemovalDelay;
	uint8_t UseDefaultScalingMatrix4x4Flag[6];
	uint8_t UseDefaultScalingMatrix8x8Flag[ENC_T41 ? 6 : 2];
	bool bConceal;
} AL_TAvcSps;
ENC_OFF(AL_TAvcSps, level_idc, 0x0c);
ENC_OFF(AL_TAvcSps, scaling_list_param, ENC_T31 ? 0xff : 0x203);
ENC_OFF(AL_TAvcSps, log2_max_frame_num_minus4, ENC_T31 ? 0x74f : 0x853);
ENC_OFF(AL_TAvcSps, max_num_ref_frames, ENC_T31 ? 0xb60 : 0xc64);
ENC_OFF(AL_TAvcSps, frame_cropping_flag, ENC_T31 ? 0xb6d : ENC_T40 ? 0xc71 : 0xc73);
ENC_OFF(AL_TAvcSps, frame_crop_left_offset, ENC_T31 ? 0xb70 : 0xc74);
ENC_OFF(AL_TAvcSps, vui_param, ENC_T31 ? 0xb84 : 0xc88);

typedef struct {
	uint8_t pic_parameter_set_id;
	uint8_t seq_parameter_set_id;
	uint8_t entropy_coding_mode_flag;
	uint8_t bottom_field_pic_order_in_frame_present_flag;
	int num_slice_groups_minus1;
	uint8_t slice_group_map_type;
	uint16_t run_length_minus1[8];
	uint16_t top_left[8];
	uint16_t bottom_right[8];
	uint8_t slice_group_change_direction_flag;
	uint16_t slice_group_change_rate_minus1;
	uint16_t pic_size_in_map_units_minus1;
	int slice_group_id[8160];
	uint8_t num_ref_idx_l0_active_minus1;
	uint8_t num_ref_idx_l1_active_minus1;
	uint8_t weighted_pred_flag;
	uint8_t weighted_bipred_idc;
	int8_t pic_init_qp_minus26;
	int8_t pic_init_qs_minus26;
	int8_t chroma_qp_index_offset;
	int8_t second_chroma_qp_index_offset;
	uint8_t deblocking_filter_control_present_flag;
	uint8_t constrained_intra_pred_flag;
	uint8_t redundant_pic_cnt_present_flag;
	uint8_t transform_8x8_mode_flag;
	uint8_t pic_scaling_matrix_present_flag;
	uint8_t pic_scaling_list_present_flag[6 + AVC_NUM_8x8_LISTS];
	uint8_t ScalingList4x4[6][16];
	uint8_t ScalingList8x8[AVC_NUM_8x8_LISTS][64];
	uint8_t UseDefaultScalingMatrix4x4Flag[6];
	uint8_t UseDefaultScalingMatrix8x8Flag[ENC_T41 ? 6 : 2];
	AL_TAvcSps* pSPS;
	bool bConceal;
} AL_TAvcPps;
ENC_OFF(AL_TAvcPps, num_ref_idx_l0_active_minus1, 0x7fc0);
ENC_OFF(AL_TAvcPps, pic_scaling_matrix_present_flag, 0x7fcc);
ENC_OFF(AL_TAvcPps, pSPS, ENC_T31 ? 0x80c0 : ENC_T40 ? 0x81c4 : 0x81c8);

/* ---- HEVC ---- */
typedef struct {
	uint8_t vps_video_parameter_set_id;
	uint8_t vps_base_layer_internal_flag;
	uint8_t vps_base_layer_available_flag;
	uint8_t vps_max_layers_minus1;
	uint8_t vps_max_sub_layers_minus1;
	uint8_t vps_temporal_id_nesting_flag;
	uint8_t vps_sub_layer_ordering_info_present_flag;
	AL_THevcProfilevel profile_and_level[MAX_NUM_LAYER];
	uint8_t vps_max_dec_pic_buffering_minus1[8];
	uint8_t vps_max_num_reorder_pics[8];
	uint32_t vps_max_latency_increase_plus1[8];
	uint8_t vps_max_layer_id;
	uint16_t vps_num_layer_sets_minus1;
	uint8_t layer_id_included_flag[2][64];
	uint8_t vps_timing_info_present_flag;
	uint32_t vps_num_units_in_tick;
	uint32_t vps_time_scale;
	uint8_t vps_poc_proportional_to_timing_flag;
	uint32_t vps_num_ticks_poc_diff_one_minus1;
	uint16_t vps_num_hrd_parameters;
	uint16_t hrd_layer_set_idx[2];
	uint8_t cprms_present_flag[2];
	AL_THrdParam hrd_parameter[2];
	uint8_t vps_extension_flag;
} AL_THevcVps;
typedef union {
	AL_THevcVps HevcVPS;
} AL_TVps;
ENC_OFF(AL_THevcVps, profile_and_level, 0x08);
ENC_OFF(AL_THevcVps, vps_max_dec_pic_buffering_minus1, ENC_T41 ? 0x1e6 : 0x1d4);
ENC_OFF(AL_THevcVps, vps_timing_info_present_flag, ENC_T41 ? 0x29c : 0x288);
ENC_OFF(AL_THevcVps, vps_extension_flag, ENC_T41 ? 0xc08 : 0xbf4);
ENC_SIZE(AL_THevcVps, ENC_T41 ? 0xc0c : 0xbf8);

typedef struct {
	uint8_t sps_video_parameter_set_id;
	uint8_t sps_max_sub_layers_minus1;
	uint8_t sps_ext_or_max_sub_layers_minus1;
	uint8_t sps_temporal_id_nesting_flag;
	AL_THevcProfilevel profile_and_level;
	uint8_t sps_seq_parameter_set_id;
	uint8_t update_rep_format_flag;
	uint8_t sps_rep_format_idx;
	uint8_t chroma_format_idc;
	uint8_t separate_colour_plane_flag;
	uint16_t pic_width_in_luma_samples;
	uint16_t pic_height_in_luma_samples;
	uint8_t conformance_window_flag;
	uint16_t conf_win_left_offset;
	uint16_t conf_win_right_offset;
	uint16_t conf_win_top_offset;
	uint16_t conf_win_bottom_offset;
	uint8_t bit_depth_luma_minus8;
	uint8_t bit_depth_chroma_minus8;
	uint8_t log2_max_slice_pic_order_cnt_lsb_minus4;
	uint8_t sps_sub_layer_ordering_info_present_flag;
	uint8_t sps_max_dec_pic_buffering_minus1[MAX_SUB_LAYER + 1];
	uint8_t sps_max_num_reorder_pics[MAX_SUB_LAYER + 1];
	uint32_t sps_max_latency_increase_plus1[MAX_SUB_LAYER + 1];
	uint8_t log2_min_luma_coding_block_size_minus3;
	uint8_t log2_diff_max_min_luma_coding_block_size;
	uint8_t log2_min_transform_block_size_minus2;
	uint8_t log2_diff_max_min_transform_block_size;
	uint8_t max_transform_hierarchy_depth_intra;
	uint8_t max_transform_hierarchy_depth_inter;
	uint8_t scaling_list_enabled_flag;
	uint8_t sps_infer_scaling_list_flag;
	uint8_t sps_scaling_list_ref_layer_id;
	uint8_t sps_scaling_list_data_present_flag;
	AL_TSCLParam scaling_list_param;
	uint8_t amp_enabled_flag;
	uint8_t sample_adaptive_offset_enabled_flag;
	uint8_t pcm_enabled_flag;
	uint8_t pcm_sample_bit_depth_luma_minus1;
	uint8_t pcm_sample_bit_depth_chroma_minus1;
	uint8_t log2_min_pcm_luma_coding_block_size_minus3;
	uint8_t log2_diff_max_min_pcm_luma_coding_block_size;
	uint8_t pcm_loop_filter_disabled_flag;
	uint8_t num_short_term_ref_pic_sets;
	AL_TRefPicSet short_term_ref_pic_set[65];
	uint8_t long_term_ref_pics_present_flag;
	uint8_t num_long_term_ref_pics_sps;
	uint16_t lt_ref_pic_poc_lsb_sps[33];
	uint8_t used_by_curr_pic_lt_sps_flag[33];
	uint8_t sps_temporal_mvp_enabled_flag;
	uint8_t strong_intra_smoothing_enabled_flag;
	uint8_t vui_parameters_present_flag;
	AL_TVuiParam vui_param;
	uint8_t sps_extension_present_flag;
	uint8_t sps_range_extension_flag;
	uint8_t sps_multilayer_extension_flag;
	uint8_t sps_3d_extension_flag;
	uint8_t sps_scc_extension_flag;
	uint8_t sps_extension_4bits;
	uint8_t sps_extension_7bits;
	uint8_t inter_view_mv_vert_constraint_flag;
	uint8_t transform_skip_rotation_enabled_flag;
	uint8_t transform_skip_context_enabled_flag;
	uint8_t implicit_rdpcm_enabled_flag;
	uint8_t explicit_rdpcm_enabled_flag;
	uint8_t extended_precision_processing_flag;
	uint8_t intra_smoothing_disabled_flag;
	uint8_t high_precision_offsets_enabled_flag;
	uint8_t persistent_rice_adaptation_enabled_flag;
	uint8_t cabac_bypass_alignment_enabled_flag;
	uint8_t WpOffsetBdShiftY;
	uint8_t WpOffsetBdShiftC;
	uint16_t WpOffsetHalfRangeY;
	uint16_t WpOffsetHalfRangeC;
	AL_THevcVps* pVPS;
	bool bConceal;
	uint8_t Log2MinCbSize;
	uint8_t Log2CtbSize;
	uint16_t PicWidthInCtbs;
	uint16_t PicHeightInCtbs;
	uint16_t PicWidthInMinCbs;
	uint16_t PicHeightInMinCbs;
	uint32_t SpsMaxLatency;
	uint8_t NumNegativePics[65];
	int32_t DeltaPocS0[65][16];
	uint8_t UsedByCurrPicS0[65][16];
	uint8_t NumPositivePics[65];
	int32_t DeltaPocS1[65][16];
	uint8_t UsedByCurrPicS1[65][16];
	uint8_t NumDeltaPocs[65];
	uint32_t MaxPicOrderCntLsb;
	uint8_t ChromaArrayType;
	uint8_t sei_source_scan_type;
} AL_THevcSps;
ENC_OFF(AL_THevcSps, sps_seq_parameter_set_id, ENC_T41 ? 0x1e2 : 0x1d0);
ENC_OFF(AL_THevcSps, sps_max_dec_pic_buffering_minus1, ENC_T41 ? 0x1fa : 0x1e8);
ENC_OFF(AL_THevcSps, scaling_list_param, ENC_T41 ? 0x236 : 0x222);
ENC_OFF(AL_THevcSps, amp_enabled_flag, ENC_T41 ? 0x886 : 0x872);
ENC_OFF(AL_THevcSps, long_term_ref_pics_present_flag, ENC_T41 ? 0x2b18 : 0x2b04);
ENC_OFF(AL_THevcSps, vui_param, ENC_T41 ? 0x2b80 : 0x2b6c);
ENC_OFF(AL_THevcSps, sps_extension_present_flag, ENC_T41 ? 0x3080 : 0x306c);

typedef struct {
	uint8_t pps_pic_parameter_set_id;
	uint8_t pps_seq_parameter_set_id;
	uint8_t dependent_slice_segments_enabled_flag;
	uint8_t sign_data_hiding_flag;
	uint8_t cabac_init_present_flag;
	uint8_t num_ref_idx_l0_default_active_minus1;
	uint8_t num_ref_idx_l1_default_active_minus1;
	int8_t init_qp_minus26;
	uint8_t constrained_intra_pred_flag;
	uint8_t transform_skip_enabled_flag;
	uint8_t cu_qp_delta_enabled_flag;
	uint8_t diff_cu_qp_delta_depth;
	int8_t pps_cb_qp_offset;
	int8_t pps_cr_qp_offset;
	uint8_t pps_slice_chroma_qp_offsets_present_flag;
	uint8_t weighted_pred_flag;
	uint8_t weighted_bipred_flag;
	uint8_t output_flag_present_flag;
	uint8_t transquant_bypass_enabled_flag;
	uint8_t tiles_enabled_flag;
	uint8_t entropy_coding_sync_enabled_flag;
	uint16_t num_tile_columns_minus1;
	uint16_t num_tile_rows_minus1;
	uint8_t uniform_spacing_flag;
	uint16_t tile_column_width[AL_MAX_COLUMNS_TILE];
	uint16_t tile_row_height[AL_MAX_ROWS_TILE];
	uint32_t TileTopology[AL_MAX_NUM_TILE];
	uint8_t loop_filter_across_tiles_enabled_flag;
	uint8_t loop_filter_across_slices_enabled_flag;
	uint8_t deblocking_filter_control_present_flag;
	uint8_t deblocking_filter_override_enabled_flag;
	uint8_t pps_deblocking_filter_disabled_flag;
	int8_t pps_beta_offset_div2;
	int8_t pps_tc_offset_div2;
	uint8_t pps_scaling_list_data_present_flag;
	AL_TSCLParam scaling_list_param;
	uint8_t lists_modification_present_flag;
	uint8_t log2_parallel_merge_level_minus2;
	uint8_t num_extra_slice_header_bits;
	uint8_t slice_segment_header_extension_present_flag;
	uint8_t pps_extension_present_flag;
	uint8_t pps_range_extension_flag;
	uint8_t pps_multilayer_extension_flag;
	uint8_t pps_3d_extension_flag;
	uint8_t pps_scc_extension_flag;
	uint8_t pps_extension_4bits;
	uint8_t pps_extension_7bits;
	uint8_t log2_transform_skip_block_size_minus2;
	uint8_t cross_component_prediction_enabled_flag;
	uint8_t chroma_qp_offset_list_enabled_flag;
	uint8_t diff_cu_chroma_qp_offset_depth;
	uint8_t chroma_qp_offset_list_len_minus1;
	int8_t cb_qp_offset_list[6];
	int8_t cr_qp_offset_list[6];
	uint8_t log2_sao_offset_scale_luma;
	uint8_t log2_sao_offset_scale_chroma;
	uint8_t poc_reset_info_present_flag;
	uint8_t pps_infer_scaling_list_flag;
	uint8_t pps_sclaing_list_ref_layer_id;
	uint32_t num_ref_loc_offsets;
	uint8_t colour_mapping_enabled_flag;
	AL_THevcSps* pSPS;
	bool bConceal;
} AL_THevcPps;
ENC_OFF(AL_THevcPps, num_tile_columns_minus1, 0x16);
ENC_OFF(AL_THevcPps, loop_filter_across_tiles_enabled_flag, 0x750);
ENC_OFF(AL_THevcPps, lists_modification_present_flag, 0xda8);
ENC_OFF(AL_THevcPps, num_ref_loc_offsets, 0xdcc);

typedef union {
	AL_TAvcSps AvcSPS;
	AL_THevcSps HevcSPS;
} AL_TSps;
ENC_SIZE(AL_TSps, ENC_T41 ? 0x5a20 : 0x5a0c);

typedef union {
	AL_TAvcPps AvcPPS;
	AL_THevcPps HevcPPS;
} AL_TPps;
ENC_SIZE(AL_TPps, ENC_T31 ? 0x80c8 : ENC_T40 ? 0x81cc : 0x81d0);

/* ---- scaling lists for the hardware: [intra, inter][QP % 6] ---- */
typedef struct {
	uint32_t t32x32[64];
	uint32_t t16x16[3][64];		/* Y, Cb, Cr */
	uint32_t t8x8[3][64];
	uint32_t t4x4[3][16];
	uint32_t tDC[4];		/* 16x16 Y, Cb, Cr, 32x32 */
} AL_THwScalingLevels;
typedef AL_THwScalingLevels AL_THwScalingList[2][6];
ENC_SIZE(AL_THwScalingList, 0x5dc0);

/* idc: T41 only, chroma_format_idc; 4:4:4 has 8x8 lists for all planes */
#if ENC_T41
#define ENC_SCL_IDC	uint8_t idc,
#else
#define ENC_SCL_IDC
#endif
void AL_AVC_GenerateHwScalingList(const AL_TSCLParam *scl, ENC_SCL_IDC AL_THwScalingList *hw);
void AL_HEVC_GenerateHwScalingList(const AL_TSCLParam *scl, AL_THwScalingList *hw);
void AL_AVC_WriteEncHwScalingList(const AL_TSCLParam *scl, const AL_THwScalingList *hw,
				  ENC_SCL_IDC uint8_t *out);
void AL_HEVC_WriteEncHwScalingList(const AL_TSCLParam *scl, const AL_THwScalingList *hw, uint8_t *out);

#endif
