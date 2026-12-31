// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
#include "enc_ctx.h"

static void update_hls_and_write_sections(AL_TEncCtx *ctx, AL_TEncPicStatus *st, const AL_HLSInfo *hls,
					  AL_TBuffer *stream, int layer)
{
	bool write_pps = false;

#if ENC_T41
	AL_HEVC_UpdateSPS(&ctx->sps, ctx->pSettings, st, hls, &ctx->tHeadersCtx, layer);
	write_pps = AL_HEVC_UpdatePPS(&ctx->pps, ctx->pSettings, st, hls, &ctx->tHeadersCtx, layer);
#else
	(void)hls;
	(void)layer;
	AL_HEVC_UpdatePPS(&ctx->pps, st);
#endif
	HEVC_GenerateSections(ctx, stream, st, write_pps);
	enc_advance_cpb(ctx, st);
}

static void generate_nals(AL_TEncCtx *ctx, int layer, bool vps)
{
	const AL_TEncSettings *s = ctx->pSettings;
	const AL_TEncChanParam *ch = &s->tChParam[layer];

	AL_HEVC_GenerateSPS(&ctx->sps, s, ch, ctx->iNumRef, enc_cpb_size(ch), layer);
	AL_HEVC_GeneratePPS(&ctx->pps, s, ch, ctx->iNumRef, layer);
	if (vps)
		AL_HEVC_GenerateVPS(&ctx->vps.HevcVPS, s, ctx->iNumRef);
}

static void configure_channel(AL_TEncCtx *ctx, AL_TEncChanParam *ch, const AL_TEncSettings *s)
{
	int log2_poc = ch->tRCParam.eOptions & AL_RC_OPT_ENABLE_SKIP ? 16 : 10;

	ch->uSpsParam = AL_SPS_TEMPORAL_MVP_EN_FLAG | (log2_poc - 1);
	ch->uPpsParam |= AL_PPS_ENABLE_REORDERING;
	AL_Common_Encoder_SetHlsParam(ch);
	if (ctx->pSettings->bDependentSlice)
		ch->uPpsParam |= AL_PPS_SLICE_SEG_EN_FLAG;
	if (ch->tGopParam.bEnableLT)
		ch->uSpsParam |= AL_SPS_NUM_LT_REF;
	ch->uPpsParam |= ch->eEncTools & AL_OPT_LF ? AL_PPS_OVERRIDE_LF : AL_PPS_DISABLE_LF;
#if !ENC_T31
	if (AL_GET_CHROMA_MODE(ch->ePicFormat) != AL_CHROMA_4_0_0 &&
	    (ch->iCbSliceQpOffset || ch->iCrSliceQpOffset))
		ch->uPpsParam |= AL_PPS_SLICE_CHROMA_QP_OFFSET;
#endif
	AL_Common_Encoder_SetME(32, 32, 16, 16, ch);
	AL_Common_Encoder_ComputeRCParam(ch->iCbPicQpOffset + ch->iCbSliceQpOffset,
					 ch->iCrPicQpOffset + ch->iCrSliceQpOffset, 1, 10, ch);
	if (s->eScalingList != AL_SCL_FLAT)
		ch->eEncTools |= AL_OPT_SCL_LST;
}

static void preprocess_ep1(AL_TEncCtx *ctx, TBufferEP *ep1)
{
	if (ctx->pSettings->eScalingList != AL_SCL_FLAT)
		AL_HEVC_PreprocessScalingList(&ctx->sps.HevcSPS.scaling_list_param, ep1);
}

void AL_CreateHevcEncoder(AL_TEncoderFuncs *e)
{
	e->preprocessEp1 = preprocess_ep1;
	e->configureChannel = configure_channel;
	e->generateNals = generate_nals;
	e->updateHlsAndWriteSections = update_hls_and_write_sections;
}
