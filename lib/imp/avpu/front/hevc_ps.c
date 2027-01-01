// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Parameter sets of HEVC, one layer */
#include "enc_ctx.h"

static const uint8_t default_8x8[2][64] = {
	{
		16, 16, 16, 16, 17, 18, 21, 24, 16, 16, 16, 16, 17, 19, 22, 25,
		16, 16, 17, 18, 20, 22, 25, 29, 16, 16, 18, 21, 24, 27, 31, 36,
		17, 17, 20, 24, 30, 35, 41, 47, 18, 19, 22, 27, 35, 44, 54, 65,
		21, 22, 25, 31, 41, 54, 70, 88, 24, 25, 29, 36, 47, 65, 88, 115,
	}, {
		16, 16, 16, 16, 17, 18, 20, 24, 16, 16, 16, 17, 18, 20, 24, 25,
		16, 16, 17, 18, 20, 24, 25, 28, 16, 17, 18, 20, 24, 25, 28, 33,
		17, 18, 20, 24, 25, 28, 33, 41, 18, 20, 24, 25, 28, 33, 41, 54,
		20, 24, 25, 28, 33, 41, 54, 71, 24, 25, 28, 33, 41, 54, 71, 91,
	},
};

static int sub_layers(const AL_TGopParam *gop)
{
	int num = 1;

	if (gop->eMode & AL_GOP_MODE_PYRAMIDAL)
		num = (gop->uNumB == 15 ? 5 : gop->uNumB == 7 ? 4 : 3) - (gop->eMode & AL_GOP_FLAG_B_ONLY);
	return num;
}

static void set_profile_level(AL_THevcProfilevel *p, const AL_TEncChanParam *ch)
{
	uint32_t idc = AL_GET_PROFILE_IDC(ch->eProfile), ext = ch->eProfile >> 8 & 0xffff;

	Rtos_Memset(p, 0, sizeof(*p));
	p->general_profile_idc = idc;
	p->general_tier_flag = ch->uTier;
	if (!ch->eVideoMode) {
		p->general_progressive_source_flag = 1;
		p->general_frame_only_constraint_flag = 1;
	}
	if (idc == 4) {			/* format range extensions */
		p->general_max_12bit_constraint_flag = ext >> 15 & 1;
		p->general_max_10bit_constraint_flag = ext >> 14 & 1;
		p->general_max_8bit_constraint_flag = ext >> 13 & 1;
		p->general_max_422chroma_constraint_flag = ext >> 12 & 1;
		p->general_max_420chroma_constraint_flag = ext >> 11 & 1;
		p->general_max_monochrome_constraint_flag = ext >> 10 & 1;
		p->general_intra_constraint_flag = ext >> 9 & 1;
		p->general_one_picture_only_constraint_flag = ext >> 8 & 1;
		p->general_lower_bit_rate_constraint_flag = ext >> 7 & 1;
	}
	p->general_level_idc = ch->uLevel == 0xff ? 0 : ch->uLevel * 3;
	p->general_profile_compatibility_flag[idc] = 1;
	p->general_rext_profile_flags = ext;
}

void AL_HEVC_PreprocessScalingList(const AL_TSCLParam *scl, TBufferEP *ep1)
{
	AL_THwScalingList hw;

	AL_HEVC_GenerateHwScalingList(scl, &hw);
	AL_HEVC_WriteEncHwScalingList(scl, (const AL_THwScalingList *)&hw,
				      ep1->tMD.pVirtualAddr + EP1_SCALING_OFFSET);
	ep1->uFlags |= EP1_HAS_SCALING;
}

void AL_HEVC_GenerateVPS(AL_THevcVps *vps, const AL_TEncSettings *s, int max_ref)
{
	const AL_TGopParam *gop = &s->tChParam[0].tGopParam;
	int i, num = sub_layers(gop);

	vps->vps_video_parameter_set_id = 0;
	vps->vps_base_layer_internal_flag = 1;
	vps->vps_base_layer_available_flag = 1;
	vps->vps_max_layers_minus1 = 0;
	vps->vps_max_sub_layers_minus1 = num - 1;
	vps->vps_temporal_id_nesting_flag = 1;
	set_profile_level(vps->profile_and_level, &s->tChParam[0]);
	vps->vps_sub_layer_ordering_info_present_flag =
		ENC_T41 ? num > 1 : !!(gop->eMode & AL_GOP_MODE_PYRAMIDAL);
	for (i = 0; i < num; i++) {
		vps->vps_max_dec_pic_buffering_minus1[i] = max_ref - (num - 1) + i;
		vps->vps_max_num_reorder_pics[i] = ENC_T41 && gop->eMode == AL_GOP_MODE_LOW_DELAY_P ?
			0 : vps->vps_max_dec_pic_buffering_minus1[i];
		vps->vps_max_latency_increase_plus1[i] = 0;
	}
	vps->vps_max_layer_id = 0;
	vps->vps_num_layer_sets_minus1 = 0;
	vps->vps_timing_info_present_flag = 0;
	vps->vps_extension_flag = 0;
}

static void set_format(AL_THevcSps *sps, const AL_TEncChanParam *ch, int width, int height)
{
	int chroma = AL_GET_CHROMA_MODE(ch->ePicFormat);
	uint16_t w = round_up(width, 8), h = round_up(height, 8);

	sps->chroma_format_idc = chroma;
	sps->separate_colour_plane_flag = 0;
	sps->pic_width_in_luma_samples = w;
	sps->pic_height_in_luma_samples = h;
	sps->conformance_window_flag = w != width || h != height;
	if (sps->conformance_window_flag) {
		sps->conf_win_left_offset = 0;
		sps->conf_win_top_offset = 0;
		sps->conf_win_right_offset = (w - width) /
			(chroma == AL_CHROMA_4_2_0 || chroma == AL_CHROMA_4_2_2 ? 2 : 1);
		sps->conf_win_bottom_offset = (h - height) /
			(chroma == AL_CHROMA_4_2_0 ? 2 : 1);
	}
	sps->bit_depth_luma_minus8 = AL_GET_BITDEPTH_LUMA(ch->ePicFormat) - 8;
	sps->bit_depth_chroma_minus8 = AL_GET_BITDEPTH_CHROMA(ch->ePicFormat) - 8;
}

/* s NULL: the default lists. 32x32 has a list for luma only: matrices 0 and 3 */
static void set_lists(AL_TSCLParam *p, const AL_TEncSettings *s)
{
	int size, m;
	bool custom_dc;

	for (size = 0; size < 4; size++) {
		for (m = 0; m < 6; m += size == 3 ? 3 : 1) {
			int dc = size == 3 ? 6 + m / 3 : (size - 2) * 6 + m;
			bool custom = s && s->SclFlag[size][m];

			if (s) {
				p->scaling_list_pred_mode_flag[size][m] = custom;
				p->scaling_list_pred_matrix_id_delta[size][m] = 0;
			}
			if (custom)
				Rtos_Memcpy(p->ScalingList[size][m], s->ScalingList[size][m], size ? 64 : 16);
			else if (size)
				Rtos_Memcpy(p->ScalingList[size][m], default_8x8[m / 3], 64);
			else
				Rtos_Memset(p->ScalingList[0][m], 16, 16);
			if (size < 2)
				continue;
#if ENC_T41
			custom_dc = custom && s->DcCoeffFlag;
#else
			custom_dc = custom && s->DcCoeffFlag[dc];
#endif
			p->scaling_list_dc_coeff[size - 2][m] = custom_dc ? s->DcCoeff[dc] : 16;
		}
	}
}

#if ENC_T41
/* the flags that say it is there stay 0 */
static void set_hrd(AL_THrdParam *hrd, const AL_TEncSettings *s, int cpb_size, int num_layers)
{
	const AL_TRCParam *rc = &s->tChParam[0].tRCParam;
	AL_TSubHrdParam *sub = &hrd->vcl_sub_hrd_param;
	int i;

	sub->bit_rate_du_value_minus1[0] = rc->uMaxBitRate / s->NumView >> 6;
	AL_Decomposition(&sub->bit_rate_du_value_minus1[0], &hrd->bit_rate_scale);
	assert(sub->bit_rate_du_value_minus1[0] <= UINT32_MAX - 1);
	sub->bit_rate_value_minus1[0] = rc->uMaxBitRate / s->NumView >> 6;
	AL_Decomposition(&sub->bit_rate_value_minus1[0], &hrd->bit_rate_scale);
	sub->cpb_size_du_value_minus1[0] = cpb_size >> 4;
	AL_Decomposition(&sub->cpb_size_du_value_minus1[0], &hrd->cpb_size_scale);
	assert(sub->cpb_size_du_value_minus1[0] <= UINT32_MAX - 1);
	sub->cpb_size_value_minus1[0] = cpb_size >> 4;
	AL_Decomposition(&sub->cpb_size_value_minus1[0], &hrd->cpb_size_scale);
	sub->cbr_flag[0] = rc->eRCMode == AL_RC_CBR;

	hrd->initial_cpb_removal_delay_length_minus1 = 31;
	hrd->au_cpb_removal_delay_length_minus1 = 30;
	hrd->dpb_output_delay_length_minus1 = 30;
	for (i = 0; i < num_layers; i++) {
		hrd->fixed_pic_rate_general_flag[i] = 0;
		hrd->fixed_pic_rate_within_cvs_flag[i] = 0;
		hrd->elemental_duration_in_tc_minus1[i] = 0;
		hrd->low_delay_hrd_flag[i] = 0;
		hrd->cpb_cnt_minus1[i] = 0;
	}
}
#endif

void AL_HEVC_GenerateSPS(AL_TSps *isps, const AL_TEncSettings *s, const AL_TEncChanParam *ch,
			 int max_ref, int cpb_size, int layer)
{
	AL_THevcSps *sps = &isps->HevcSPS;
	AL_TVuiParam *vui = &sps->vui_param;
	int i, num = sub_layers(&ch->tGopParam);

	assert(layer == 0);
	sps->sps_video_parameter_set_id = 0;
	sps->sps_max_sub_layers_minus1 = num - 1;
	sps->sps_temporal_id_nesting_flag = 1;
	set_profile_level(&sps->profile_and_level, ch);
	sps->sps_seq_parameter_set_id = 0;
	set_format(sps, ch, ch->uEncWidth, ch->uEncHeight);
	sps->log2_max_slice_pic_order_cnt_lsb_minus4 = (ch->uSpsParam & AL_SPS_LOG2_MAX_POC_MASK) - 3;
	sps->sps_sub_layer_ordering_info_present_flag = 1;
	for (i = 0; i < num; i++) {
		sps->sps_max_dec_pic_buffering_minus1[i] = max_ref - (num - 1) + i;
		sps->sps_max_num_reorder_pics[i] = 0;
		sps->sps_max_latency_increase_plus1[i] = 0;
	}

	sps->log2_min_luma_coding_block_size_minus3 = ch->uMinCuSize - 3;
	sps->log2_diff_max_min_luma_coding_block_size = ch->uMaxCuSize - ch->uMinCuSize;
	sps->log2_min_transform_block_size_minus2 = ch->uMinTuSize - 2;
	sps->log2_diff_max_min_transform_block_size = ch->uMaxTuSize - ch->uMinTuSize;
	sps->max_transform_hierarchy_depth_intra = ch->uMaxTransfoDepthIntra;
	sps->max_transform_hierarchy_depth_inter = ch->uMaxTransfoDepthInter;

	sps->scaling_list_enabled_flag = s->eScalingList != AL_SCL_FLAT;
	sps->sps_scaling_list_data_present_flag = s->eScalingList == AL_SCL_CUSTOM;
	if (s->eScalingList == AL_SCL_CUSTOM)
		set_lists(&sps->scaling_list_param, s);
	else if (s->eScalingList == AL_SCL_DEFAULT)
		set_lists(&sps->scaling_list_param, NULL);

	sps->amp_enabled_flag = 0;
	sps->sample_adaptive_offset_enabled_flag = !!(ch->eEncTools & AL_OPT_SAO);
	sps->pcm_enabled_flag = !!(ch->eEncTools & AL_OPT_PCM);
	if (sps->pcm_enabled_flag) {
		sps->pcm_sample_bit_depth_luma_minus1 = AL_GET_BITDEPTH_LUMA(ch->ePicFormat) - 1;
		sps->pcm_sample_bit_depth_chroma_minus1 = AL_GET_BITDEPTH_CHROMA(ch->ePicFormat) - 1;
		sps->log2_min_pcm_luma_coding_block_size_minus3 =
			ENC_T41 ? MIN(ch->uMaxCuSize - 3, 2) : ch->uMaxCuSize - 3;
		sps->log2_diff_max_min_pcm_luma_coding_block_size = 0;
		sps->pcm_loop_filter_disabled_flag = !(ch->eEncTools & (AL_OPT_LF | AL_OPT_SAO));
	}
	sps->num_short_term_ref_pic_sets = 0;
	sps->long_term_ref_pics_present_flag = !!(ch->uSpsParam & AL_SPS_NUM_LT_REF);
	sps->num_long_term_ref_pics_sps = 0;
	sps->sps_temporal_mvp_enabled_flag = 1;
	sps->strong_intra_smoothing_enabled_flag = ch->uMaxCuSize > 4;

	sps->vui_parameters_present_flag = 1;
	vui->chroma_loc_info_present_flag = 0;
	vui->chroma_sample_loc_type_top_field = 0;
	vui->chroma_sample_loc_type_bottom_field = 0;
	vui->neutral_chroma_indication_flag = 0;
	if (!ch->eVideoMode) {
		vui->field_seq_flag = 0;
		vui->frame_field_info_present_flag = 0;
	}
	vui->default_display_window_flag = 0;
	AL_UpdateAspectRatio(vui, ch->uEncWidth, ch->uEncHeight, s->eAspectRatio);
	vui->overscan_info_present_flag = 0;
	enc_set_signal_type(vui, s);
	if (ENC_T40)
		vui->video_full_range_flag = 1;
	enc_set_timing(vui, ch->tRCParam.uFrameRate, ch->tRCParam.uClkRatio, 1);
	vui->vui_poc_proportional_to_timing_flag = 0;
	vui->vui_hrd_parameters_present_flag = 0;
	vui->hrd_param.nal_hrd_parameters_present_flag = 0;
	vui->hrd_param.vcl_hrd_parameters_present_flag = 0;
	vui->hrd_param.sub_pic_hrd_params_present_flag = 0;
#if ENC_T41
	{	/* GBR and YCgCo */
		int more = sps->bit_depth_chroma_minus8 - sps->bit_depth_luma_minus8;
		bool is444 = sps->chroma_format_idc == AL_CHROMA_4_4_4;

		assert(vui->matrix_coefficients != 0 || !more || is444);
		assert(vui->matrix_coefficients != 8 || !more || (more == 1 && is444));
	}
	set_hrd(&vui->hrd_param, s, cpb_size, num);
#else
	(void)cpb_size;
#endif
	vui->bitstream_restriction_flag = 0;
	vui->tiles_fixed_structure_flag = 0;
	vui->motion_vectors_over_pic_boundaries_flag = 1;
	vui->restricted_ref_pic_lists_flag = 1;
	vui->min_spatial_segmentation_idc = 0;
	vui->max_bytes_per_pic_denom = 0;
	vui->max_bits_per_min_cu_denom = 0;
	vui->log2_max_mv_length_horizontal = 15;
	vui->log2_max_mv_length_vertical = 15;
	sps->sps_extension_present_flag = 0;
}

static void set_loop_filter(AL_THevcPps *pps, const AL_TEncSettings *s, const AL_TEncChanParam *ch)
{
	bool offsets = ch->iBetaOffset || ch->iTcOffset;
	bool standard = (ch->eEncTools & AL_OPT_LF) && !(ch->uPpsParam & AL_PPS_OVERRIDE_LF);

	pps->deblocking_filter_control_present_flag =
		!standard || offsets || AL_IsGdrEnabled(&s->tChParam[0]);
	if (!pps->deblocking_filter_control_present_flag)
		return;
	pps->deblocking_filter_override_enabled_flag = !!(ch->uPpsParam & AL_PPS_OVERRIDE_LF);
	pps->pps_deblocking_filter_disabled_flag = !!(ch->uPpsParam & AL_PPS_DISABLE_LF);
	if (!pps->pps_deblocking_filter_disabled_flag) {
		pps->pps_beta_offset_div2 = ch->iBetaOffset;
		pps->pps_tc_offset_div2 = ch->iTcOffset;
	}
}

static bool qp_varies(const AL_TEncSettings *s, const AL_TEncChanParam *ch)
{
	const uint32_t *max_size = ch->tRCParam.pMaxPictureSize;

	return s->eQpCtrlMode || s->eQpTableMode || ch->tRCParam.eRCMode == AL_RC_LOW_LATENCY ||
	       max_size[0] || max_size[1] || max_size[2] || ch->uSliceSize;
}

void AL_HEVC_GeneratePPS(AL_TPps *ipps, const AL_TEncSettings *s, const AL_TEncChanParam *ch,
			 int max_ref, int layer)
{
	AL_THevcPps *pps = &ipps->HevcPPS;
#if ENC_T41
	int depth = MAX(AL_GET_BITDEPTH_LUMA(ch->ePicFormat), AL_GET_BITDEPTH_CHROMA(ch->ePicFormat));
#endif

	assert(layer == 0);
	pps->pps_pic_parameter_set_id = 0;
	pps->pps_seq_parameter_set_id = 0;
	pps->dependent_slice_segments_enabled_flag = s->bDependentSlice;
	pps->sign_data_hiding_flag = 0;
	pps->cabac_init_present_flag = !!(ch->uPpsParam & AL_PPS_CABAC_INIT_PRES_FLAG);
	pps->num_ref_idx_l0_default_active_minus1 = max_ref - 1;
	pps->num_ref_idx_l1_default_active_minus1 = max_ref - 1;
	pps->init_qp_minus26 = 0;
	pps->constrained_intra_pred_flag = !!(ch->eEncTools & AL_OPT_CONST_INTRA_PRED);
	pps->transform_skip_enabled_flag = !!(ch->eEncTools & AL_OPT_TRANSFO_SKIP);
	pps->cu_qp_delta_enabled_flag = qp_varies(s, ch);
	pps->diff_cu_qp_delta_depth = ch->uCuQPDeltaDepth;
	pps->pps_cb_qp_offset = ch->iCbPicQpOffset;
	pps->pps_cr_qp_offset = ch->iCrPicQpOffset;
#if !ENC_T31
	pps->pps_slice_chroma_qp_offsets_present_flag = !!(ch->uPpsParam & AL_PPS_SLICE_CHROMA_QP_OFFSET);
#else
	pps->pps_slice_chroma_qp_offsets_present_flag = ch->iCbSliceQpOffset || ch->iCrSliceQpOffset;
#endif
	pps->weighted_pred_flag = 0;
	pps->weighted_bipred_flag = 0;
	pps->output_flag_present_flag = 0;
	pps->transquant_bypass_enabled_flag = 0;
	pps->tiles_enabled_flag = !!(ch->eEncTools & AL_OPT_TILE);
	pps->entropy_coding_sync_enabled_flag = !!(ch->eEncTools & AL_OPT_WPP);
	pps->uniform_spacing_flag = 1;
	pps->loop_filter_across_tiles_enabled_flag = !!(ch->eEncTools & AL_OPT_LF_X_TILE);
	pps->loop_filter_across_slices_enabled_flag = !!(ch->eEncTools & AL_OPT_LF_X_SLICE);
	set_loop_filter(pps, s, ch);
	pps->pps_scaling_list_data_present_flag = 0;
	pps->lists_modification_present_flag = !!(ch->uPpsParam & AL_PPS_ENABLE_REORDERING);
	pps->log2_parallel_merge_level_minus2 = 0;
	pps->num_extra_slice_header_bits = 0;
	pps->slice_segment_header_extension_present_flag = 0;
	pps->pps_extension_present_flag = 0;
#if ENC_T41
	if ((ch->eEncTools & AL_OPT_SAO) && depth > 10) {
		pps->pps_extension_present_flag = 1;
		pps->pps_range_extension_flag = 1;
		pps->pps_multilayer_extension_flag = 0;
		pps->pps_3d_extension_flag = 0;
		pps->pps_scc_extension_flag = 0;
		pps->pps_extension_4bits = 0;
	}
	if (pps->pps_range_extension_flag) {
		pps->log2_sao_offset_scale_luma = MAX(depth - 10, 0);
		pps->log2_sao_offset_scale_chroma = pps->log2_sao_offset_scale_luma;
	}
#endif
}

#if !ENC_T41
/* the tiles are those of the cores: one here, so one column */
void AL_HEVC_UpdatePPS(AL_TPps *ipps, const AL_TEncPicStatus *st)
{
	AL_THevcPps *pps = &ipps->HevcPPS;

	pps->init_qp_minus26 = st->iPpsQP - 26;
	pps->num_tile_columns_minus1 = st->uNumClmn - 1;
	pps->num_tile_rows_minus1 = st->uNumRow - 1;
	pps->tiles_enabled_flag = 0;
#if ENC_T40
	int i;

	pps->tiles_enabled_flag = st->uNumClmn != 1;
	if (pps->tiles_enabled_flag) {
		for (i = 0; i < st->uNumClmn - 1; i++)
			pps->tile_column_width[i] = st->iTileWidth[i];
		for (i = 0; i < st->uNumRow - 1; i++)
			pps->tile_row_height[i] = st->iTileHeight[i];
	}
#endif
	pps->diff_cu_qp_delta_depth = st->uCuQpDeltaDepth;
}
#else
/* a new frame rate is written with the next IDR picture */
void AL_HEVC_UpdateSPS(AL_TSps *isps, const AL_TEncSettings *s, const AL_TEncPicStatus *st,
		       const AL_HLSInfo *hls, AL_THeadersCtx *hdrs, int layer)
{
	AL_THevcSps *sps = &isps->HevcSPS;
	AL_TDimension dim;

	if (!st->bIsFirstSlice)
		return;
	if (AL_IsWriteSps(hdrs, hls->uSpsId) || hls->uFrameRate) {
		dim = AL_GetPpsDim(hdrs, hls->uSpsId);
		set_format(sps, &s->tChParam[layer], dim.iWidth, dim.iHeight);
		if (hls->uFrameRate)
			enc_set_timing(&sps->vui_param, hls->uFrameRate, hls->uClkRatio, 1);
		sps->sps_seq_parameter_set_id = hls->uSpsId;
	}
	AL_ReleaseSps(hdrs, hls->uSpsId);
}

/* true: it must be written */
bool AL_HEVC_UpdatePPS(AL_TPps *ipps, const AL_TEncSettings *s, const AL_TEncPicStatus *st,
		       const AL_HLSInfo *hls, AL_THeadersCtx *hdrs, int layer)
{
	const AL_TEncChanParam *ch = &s->tChParam[layer];
	AL_THevcPps *pps = &ipps->HevcPPS;
	bool write = false;
	int i;

	pps->init_qp_minus26 = st->iPpsQP - 26;
	pps->num_tile_columns_minus1 = st->uNumClmn - 1;
	pps->num_tile_rows_minus1 = st->uNumRow - 1;
	pps->tiles_enabled_flag = st->uNumClmn != 1;
	if (pps->tiles_enabled_flag) {		/* those of the cores */
		for (i = 0; i < st->uNumClmn - 1; i++)
			pps->tile_column_width[i] = st->iTileWidth[i];
		for (i = 0; i < st->uNumRow - 1; i++)
			pps->tile_row_height[i] = st->iTileHeight[i];
	}
	pps->diff_cu_qp_delta_depth = st->uCuQpDeltaDepth;
	pps->pps_seq_parameter_set_id = hls->uSpsId;
	pps->pps_pic_parameter_set_id = ch->bForcePpsIdToZero ? 0 : hls->uPpsId;
	if (st->bIsFirstSlice) {
		write = AL_IsWritePps(hdrs, hls->uPpsId);
		AL_ReleasePps(hdrs, hls->uPpsId);
	}
	pps->pps_cb_qp_offset = hls->iCbPicQpOffset;
	pps->pps_cr_qp_offset = hls->iCrPicQpOffset;
	return write;
}
#endif
