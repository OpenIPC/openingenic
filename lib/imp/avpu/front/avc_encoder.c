// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
#include "enc_ctx.h"

static void update_hls_and_write_sections(AL_TEncCtx *ctx, AL_TEncPicStatus *st, const AL_HLSInfo *hls,
					  AL_TBuffer *stream, int layer)
{
	bool write_pps = false;

	(void)layer;
#if ENC_T41
	AL_AVC_UpdateSPS(&ctx->sps, ctx->pSettings, st, hls, &ctx->tHeadersCtx);
	write_pps = AL_AVC_UpdatePPS(&ctx->pps, st, hls, &ctx->tHeadersCtx,
				     ctx->pSettings->tChParam[0].bForcePpsIdToZero);
#else
	(void)hls;
	ctx->pps.AvcPPS.pic_init_qp_minus26 = st->iPpsQP - 26;
#endif
	AVC_GenerateSections(ctx, stream, st, write_pps);
	enc_advance_cpb(ctx, st);
}

static void generate_nals(AL_TEncCtx *ctx, int layer, bool vps)
{
	const AL_TEncSettings *s = ctx->pSettings;

	(void)layer;
	(void)vps;
	AL_AVC_GenerateSPS(&ctx->sps, s, ctx->iNumRef, enc_cpb_size(&s->tChParam[0]));
#if ENC_T41
	AL_AVC_GeneratePPS(&ctx->pps, s, &ctx->sps);
#else
	AL_AVC_GeneratePPS(&ctx->pps, s, ctx->iNumRef, &ctx->sps);
#endif
}

static void configure_channel(AL_TEncCtx *ctx, AL_TEncChanParam *ch, const AL_TEncSettings *s)
{
	int log2_poc = ch->tRCParam.eOptions & AL_RC_OPT_ENABLE_SKIP ? 16 : 10, log2_frame_num = 4;

	(void)ctx;
	if ((ch->tGopParam.eMode & AL_GOP_MODE_PYRAMIDAL) && ch->tGopParam.uNumB == 15)
		log2_frame_num = 5;
	else if (AL_IsGdrEnabled(ch))
		log2_frame_num = 10;
	ch->uSpsParam = AL_SPS_TEMPORAL_MVP_EN_FLAG | log2_frame_num << 4 | (log2_poc - 1);
	ch->uPpsParam = AL_PPS_DBF_OVR_EN_FLAG;
	AL_Common_Encoder_SetHlsParam(ch);
	if (ENC_T41)
		AL_Common_Encoder_SetME(24, 24, 16, 8, ch);
	else
		AL_Common_Encoder_SetME(16, 16, 8, 8, ch);
	AL_Common_Encoder_ComputeRCParam(ch->iCbPicQpOffset, ch->iCrPicQpOffset, 0, 12, ch);
	if (s->eScalingList != AL_SCL_FLAT)
		ch->eEncTools |= AL_OPT_SCL_LST;
}

static void preprocess_ep1(AL_TEncCtx *ctx, TBufferEP *ep1)
{
	if (ctx->pSettings->eScalingList != AL_SCL_FLAT)
		AL_AVC_PreprocessScalingList(&ctx->sps.AvcSPS.scaling_list_param,
#if ENC_T41
					     ctx->sps.AvcSPS.chroma_format_idc,
#endif
					     ep1);
}

void AL_CreateAvcEncoder(AL_TEncoderFuncs *e)
{
	e->preprocessEp1 = preprocess_ep1;
	e->configureChannel = configure_channel;
	e->generateNals = generate_nals;
	e->updateHlsAndWriteSections = update_hls_and_write_sections;
}
