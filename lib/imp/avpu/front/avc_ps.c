// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Parameter sets of AVC */
#include "enc_ctx.h"

static const uint8_t default_8x8[2][64] = {
	{
		 6, 10, 13, 16, 18, 23, 25, 27, 10, 11, 16, 18, 23, 25, 27, 29,
		13, 16, 18, 23, 25, 27, 29, 31, 16, 18, 23, 25, 27, 29, 31, 33,
		18, 23, 25, 27, 29, 31, 33, 36, 23, 25, 27, 29, 31, 33, 36, 38,
		25, 27, 29, 31, 33, 36, 38, 40, 27, 29, 31, 33, 36, 38, 40, 42,
	}, {
		 9, 13, 15, 17, 19, 21, 22, 24, 13, 13, 17, 19, 21, 22, 24, 25,
		15, 17, 19, 21, 22, 24, 25, 27, 17, 19, 21, 22, 24, 25, 27, 28,
		19, 21, 22, 24, 25, 27, 28, 30, 21, 22, 24, 25, 27, 28, 30, 32,
		22, 24, 25, 27, 28, 30, 32, 33, 24, 25, 27, 28, 30, 32, 33, 35,
	},
};
static const uint8_t default_4x4[2][16] = {
	{  6, 13, 20, 28, 13, 20, 28, 32, 20, 28, 32, 37, 28, 32, 37, 42 },
	{ 10, 14, 20, 24, 14, 20, 24, 27, 20, 24, 27, 30, 24, 27, 30, 34 },
};

#if ENC_T41
/* present flags: 6 of 4x4, then intra and inter 8x8 by plane */
static uint8_t *present_flag(AL_TAvcSps *sps, int size, int m)
{
	return &sps->seq_scaling_list_present_flag[size ? 6 + m % 3 * 2 + m / 3 : m];
}

static void set_list(AL_TAvcSps *sps, const AL_TEncSettings *s, int size, int m)
{
	uint8_t (*list)[64] = sps->scaling_list_param.ScalingList[size];
	size_t len = size ? 64 : 16;

	*present_flag(sps, size, m) = 1;
	if (s->SclFlag[size][m]) {
		Rtos_Memcpy(list[m], s->ScalingList[size][m], len);
	} else if (m % 3 && *present_flag(sps, size, m - 1)) {	/* the list before */
		Rtos_Memcpy(list[m], list[m - 1], len);
	} else {
		*present_flag(sps, size, m) = 0;
		Rtos_Memcpy(list[m], size ? default_8x8[m / 3] : default_4x4[m / 3], len);
	}
}
#else
/* the 8x8 lists of the chroma planes do not exist: 4:4:4 is not supported */
static void set_list(AL_TAvcSps *sps, const AL_TEncSettings *s, int size, int m)
{
	uint8_t *dst = sps->scaling_list_param.ScalingList[size][m];
	uint8_t *present = &sps->seq_scaling_list_present_flag[size ? 6 + m / 3 : m];
	size_t len = size ? 64 : 16;

	*present = 1;
	if (s->SclFlag[size][m]) {
		Rtos_Memcpy(dst, s->ScalingList[size][m], len);
	} else if (!size && m % 3) {		/* the list before, as a decoder would do */
		Rtos_Memcpy(dst, sps->scaling_list_param.ScalingList[0][m - 1], len);
	} else {
		*present = 0;
		Rtos_Memcpy(dst, size ? default_8x8[m / 3] : default_4x4[m / 3], len);
	}
}
#endif

void AL_AVC_SelectScalingList(AL_TSps *isps, const AL_TEncSettings *s)
{
	AL_TAvcSps *sps = &isps->AvcSPS;
	int m, num_8x8 = ENC_T41 && AL_GET_CHROMA_MODE(s->tChParam[0].ePicFormat) == AL_CHROMA_4_4_4 ? 3 : 1;

	assert(s->eScalingList <= AL_SCL_CUSTOM);
	sps->seq_scaling_matrix_present_flag = s->eScalingList != AL_SCL_FLAT;
	if (s->eScalingList == AL_SCL_CUSTOM) {
		for (m = 0; m < 6; m++)
			set_list(sps, s, 0, m);
		for (m = 0; m < 6; m++)
			if (m % 3 < num_8x8)
				set_list(sps, s, 1, m);
		return;
	}
	Rtos_Memset(sps->seq_scaling_list_present_flag, 0, sizeof(sps->seq_scaling_list_present_flag));
	if (s->eScalingList == AL_SCL_DEFAULT) {
		for (m = 0; m < 6; m++)
			Rtos_Memcpy(sps->scaling_list_param.ScalingList[0][m], default_4x4[m / 3], 16);
		for (m = 0; m < 6; m++)
			if (m % 3 < num_8x8)
				Rtos_Memcpy(sps->scaling_list_param.ScalingList[1][m], default_8x8[m / 3], 64);
	}
}

#if ENC_T41
#define IDC	idc,
#else
#define IDC
#endif

void AL_AVC_PreprocessScalingList(const AL_TSCLParam *scl, ENC_SCL_IDC TBufferEP *ep1)
{
	AL_THwScalingList hw;

	AL_AVC_GenerateHwScalingList(scl, IDC &hw);
	AL_AVC_WriteEncHwScalingList(scl, (const AL_THwScalingList *)&hw,
				     IDC ep1->tMD.pVirtualAddr + EP1_SCALING_OFFSET);
	ep1->uFlags |= EP1_HAS_SCALING;
}

static void set_hrd(AL_THrdParam *hrd, AL_TSubHrdParam *sub, const AL_TEncSettings *s, int cpb_size)
{
	const AL_TRCParam *rc = &s->tChParam[0].tRCParam;

	hrd->cpb_cnt_minus1[0] = 0;
	sub->bit_rate_value_minus1[0] = rc->uMaxBitRate / s->NumView >> 6;
	AL_Decomposition(&sub->bit_rate_value_minus1[0], &hrd->bit_rate_scale);
	assert(sub->bit_rate_value_minus1[0] <= UINT32_MAX - 1);
	sub->cpb_size_value_minus1[0] = cpb_size >> 4;
	AL_Decomposition(&sub->cpb_size_value_minus1[0], &hrd->cpb_size_scale);
	assert(sub->cpb_size_value_minus1[0] <= UINT32_MAX - 1);
	sub->cbr_flag[0] = rc->eRCMode == AL_RC_CBR;

	hrd->initial_cpb_removal_delay_length_minus1 = 31;
	hrd->au_cpb_removal_delay_length_minus1 = 31;
	hrd->dpb_output_delay_length_minus1 = 31;
	hrd->time_offset_length = 0;
}

static void set_resolution(AL_TAvcSps *sps, const AL_TEncSettings *s, int width, int height)
{
	const AL_TEncChanParam *ch = &s->tChParam[0];
	int chroma = AL_GET_CHROMA_MODE(ch->ePicFormat), mb = 1 << ch->uMaxCuSize;
	int w = round_up(width, mb), h = round_up(height, mb);

	sps->pic_width_in_mbs_minus1 = w / mb - 1;
	sps->pic_height_in_map_units_minus1 = h / mb - 1;
	sps->frame_crop_left_offset = 0;
	sps->frame_crop_top_offset = 0;
	sps->frame_crop_right_offset = (w - width) /
		(chroma == AL_CHROMA_4_2_0 || chroma == AL_CHROMA_4_2_2 ? 2 : 1);
	sps->frame_crop_bottom_offset = (h - height) / (chroma == AL_CHROMA_4_2_0 ? 2 : 1);
	sps->frame_cropping_flag = sps->frame_crop_right_offset || sps->frame_crop_bottom_offset;
	AL_UpdateAspectRatio(&sps->vui_param, width, height, s->eAspectRatio);
}

void AL_AVC_GenerateSPS(AL_TSps *isps, const AL_TEncSettings *s, int max_ref, int cpb_size)
{
	AL_TAvcSps *sps = &isps->AvcSPS;
	AL_TVuiParam *vui = &sps->vui_param;
	const AL_TEncChanParam *ch = &s->tChParam[0];
	uint32_t flags = ch->eProfile >> 8;

	sps->profile_idc = AL_GET_PROFILE_IDC(ch->eProfile);
	sps->constraint_set0_flag = flags & 1;
	sps->constraint_set1_flag = flags >> 1 & 1;
	sps->constraint_set2_flag = flags >> 2 & 1;
	sps->constraint_set3_flag = flags >> 3 & 1;
	sps->constraint_set4_flag = flags >> 4 & 1;
	sps->constraint_set5_flag = flags >> 5 & 1;
	sps->level_idc = ch->uLevel;
	sps->seq_parameter_set_id = 0;
	sps->chroma_format_idc = AL_GET_CHROMA_MODE(ch->ePicFormat);
	sps->bit_depth_luma_minus8 = AL_GET_BITDEPTH_LUMA(ch->ePicFormat) - 8;
	sps->bit_depth_chroma_minus8 = AL_GET_BITDEPTH_CHROMA(ch->ePicFormat) - 8;
	sps->qpprime_y_zero_transform_bypass_flag = 0;
	AL_AVC_SelectScalingList(isps, s);

	sps->pic_order_cnt_type = 0;
	sps->max_num_ref_frames = max_ref;
	sps->gaps_in_frame_num_value_allowed_flag = 0;
	sps->log2_max_pic_order_cnt_lsb_minus4 = (ch->uSpsParam & AL_SPS_LOG2_MAX_POC_MASK) - 3;
	sps->log2_max_frame_num_minus4 = 0;
	if ((ch->tGopParam.eMode & AL_GOP_MODE_PYRAMIDAL) && ch->tGopParam.uNumB == 15)
		sps->log2_max_frame_num_minus4 = 1;
	else if (AL_IsGdrEnabled(ch))
		sps->log2_max_frame_num_minus4 = 6;
	sps->frame_mbs_only_flag = 1;
	sps->mb_adaptive_frame_field_flag = 0;
	sps->direct_8x8_inference_flag = 1;
	set_resolution(sps, s, ch->uEncWidth, ch->uEncHeight);

	sps->vui_parameters_present_flag = 1;
	vui->chroma_loc_info_present_flag = sps->chroma_format_idc == AL_CHROMA_4_2_0;
	vui->chroma_sample_loc_type_top_field = 0;
	vui->chroma_sample_loc_type_bottom_field = 0;
	vui->overscan_info_present_flag = 0;
	enc_set_signal_type(vui, s);
	enc_set_timing(vui, ch->tRCParam.uFrameRate, ch->tRCParam.uClkRatio, 2);	/* a tick is a field */
	vui->fixed_frame_rate_flag = 0;

	vui->hrd_param.nal_hrd_parameters_present_flag = 0;
	vui->hrd_param.vcl_hrd_parameters_present_flag = 1;
	set_hrd(&vui->hrd_param, &vui->hrd_param.vcl_sub_hrd_param, s, cpb_size);
	vui->hrd_param.low_delay_hrd_flag[0] = 0;
	vui->pic_struct_present_flag = 1;
	vui->bitstream_restriction_flag = 0;
}

#if ENC_T41
void AL_AVC_GeneratePPS(AL_TPps *ipps, const AL_TEncSettings *s, const AL_TSps *sps)
#else
void AL_AVC_GeneratePPS(AL_TPps *ipps, const AL_TEncSettings *s, int max_ref, const AL_TSps *sps)
#endif
{
	AL_TAvcPps *pps = &ipps->AvcPPS;
	const AL_TEncChanParam *ch = &s->tChParam[0];
#if ENC_T41
	int max_ref = ch->tGopParam.bLTRC ? 2 : 1;
#endif

	pps->pic_parameter_set_id = 0;
	pps->seq_parameter_set_id = 0;
	pps->entropy_coding_mode_flag = ch->eEntropyMode == AL_MODE_CABAC;
	pps->bottom_field_pic_order_in_frame_present_flag = 0;
	pps->num_slice_groups_minus1 = 0;
#if ENC_T41
	pps->weighted_pred_flag = 0;
	pps->weighted_bipred_idc = 0;
#else
	pps->weighted_pred_flag = ch->eWPMode == 1;
	pps->weighted_bipred_idc = ch->eWPMode;
#endif
	pps->num_ref_idx_l0_active_minus1 = max_ref - 1;
	pps->num_ref_idx_l1_active_minus1 = max_ref - 1;
	pps->pic_init_qp_minus26 = 0;
	pps->pic_init_qs_minus26 = 0;
	pps->chroma_qp_index_offset = MAX(MIN(ch->iCbPicQpOffset, 12), -12);
	pps->second_chroma_qp_index_offset = MAX(MIN(ch->iCrPicQpOffset, 12), -12);
	pps->deblocking_filter_control_present_flag = 1;
	pps->constrained_intra_pred_flag = !!(ch->eEncTools & AL_OPT_CONST_INTRA_PRED);
	pps->redundant_pic_cnt_present_flag = 0;
	pps->transform_8x8_mode_flag = ch->uMaxTuSize > 2;
	pps->pic_scaling_matrix_present_flag = 0;
	pps->pSPS = (AL_TAvcSps *)&sps->AvcSPS;
}

#if ENC_T41
/* a new frame rate is written with the next IDR picture */
void AL_AVC_UpdateSPS(AL_TSps *isps, const AL_TEncSettings *s, const AL_TEncPicStatus *st,
		      const AL_HLSInfo *hls, AL_THeadersCtx *hdrs)
{
	AL_TAvcSps *sps = &isps->AvcSPS;
	AL_TDimension dim;

	if (!st->bIsFirstSlice)
		return;
	if (AL_IsWriteSps(hdrs, hls->uSpsId) || hls->uFrameRate) {
		dim = AL_GetPpsDim(hdrs, hls->uSpsId);
		set_resolution(sps, s, dim.iWidth, dim.iHeight);
		if (hls->uFrameRate)
			enc_set_timing(&sps->vui_param, hls->uFrameRate, hls->uClkRatio, 2);
		sps->seq_parameter_set_id = hls->uSpsId;
	}
	AL_ReleaseSps(hdrs, hls->uSpsId);
}

/* true: it must be written */
bool AL_AVC_UpdatePPS(AL_TPps *ipps, const AL_TEncPicStatus *st, const AL_HLSInfo *hls,
		      AL_THeadersCtx *hdrs, bool id_0)
{
	AL_TAvcPps *pps = &ipps->AvcPPS;
	bool write = false;

	pps->pic_init_qp_minus26 = st->iPpsQP - 26;
	pps->seq_parameter_set_id = hls->uSpsId;
	pps->pic_parameter_set_id = id_0 ? 0 : hls->uPpsId;
	pps->chroma_qp_index_offset = hls->iCbPicQpOffset;
	pps->second_chroma_qp_index_offset = hls->iCrPicQpOffset;
	if (st->bIsFirstSlice) {
		write = AL_IsWritePps(hdrs, hls->uPpsId);
		AL_ReleasePps(hdrs, hls->uPpsId);
	}
	return write;
}
#endif
