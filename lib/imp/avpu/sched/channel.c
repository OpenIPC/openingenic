// SPDX-License-Identifier: MIT
/* Channel: creation, buffers, what goes in and what comes out */
#include "sched.h"
#include "avpu_cmd.h"

uint8_t AL_DPBConstraint_GetMaxDPBSize(const AL_TEncChanParam *ch);
uint32_t AL_GetAllocSizeEP3(void);
#if ENC_T41
uint32_t AL_GetAllocSizeSRD(AL_TDimension dim, uint8_t log2_lcu);
#else
uint32_t AL_GetAllocSizeSRD(uint16_t width, uint16_t height, uint8_t log2_lcu);
#endif
static size_t srd_size(const AL_TEncChanParam *p)
{
#if ENC_T41
	return AL_GetAllocSizeSRD((AL_TDimension){ p->uEncWidth, p->uEncHeight }, p->uMaxCuSize);
#else
	return AL_GetAllocSizeSRD(p->uEncWidth, p->uEncHeight, p->uMaxCuSize);
#endif
}

enum {
	CMD_LIST_SIZE = NUM_CMD_LISTS * AVPU_CMD_SIZE,
	MAX_SUBFRAME_SLICES = 32,
	HWRC_CYCLES_AVC = 0x352, HWRC_CYCLES = 0xd48,	/* of the core for an LCU */
	HWRC_CYCLES_T41 = 0x77f,			/* 4:0:0 and 4:2:0, 64x64; AVC a quarter */
};

/* AL_SUCCESS, a warning if the number of slices was changed, or an error */
AL_ERR chan_check_param(AL_TEncChanParam *p)
{
	uint32_t luma = AL_GET_BITDEPTH_LUMA(p->ePicFormat), chroma = AL_GET_BITDEPTH_CHROMA(p->ePicFormat);
	int lcu_rows, slices = p->uNumSlices;

#if ENC_T41
	if (((luma & 0xd) != 8 && luma != 12) || ((chroma & 0xd) != 8 && chroma != 12) ||
	    AL_GET_CHROMA_MODE(p->ePicFormat) > AL_CHROMA_4_4_4)
		return AL_ERR_REQUEST_MALFORMED;
	if (p->eEncOptions & AL_OPT_LOWLAT_SYNC && AL_GET_CODEC(p->eProfile) != AL_CODEC_AVC)
		return AL_ERR_REQUEST_MALFORMED;
	if (!(p->eEncOptions & AL_OPT_LOWLAT_INT))
		p->eEncOptions &= ~AL_OPT_LOWLAT_SYNC;	/* no use with one core */
#else
	if ((luma != 8 && luma != 10) || (chroma != 8 && chroma != 10) ||
	    AL_GET_CHROMA_MODE(p->ePicFormat) > AL_CHROMA_4_4_4)
		return AL_ERR_REQUEST_MALFORMED;
#endif
	if (p->uMaxCuSize > 6 || p->uMaxCuSize < p->uMinCuSize || p->uMinCuSize < 3)
		return AL_ERR_REQUEST_MALFORMED;
	if (AL_IS_JPEG(p->eProfile) && p->uEncWidth > 0x4000)
		return AL_ERR_REQUEST_MALFORMED;
	if (p->eLdaCtrlMode > AL_AUTO_LDA && p->eLdaCtrlMode != AL_LOAD_LDA)
		return AL_ERR_REQUEST_MALFORMED;
	if (p->bSubframeLatency && (p->eEncTools & AL_OPT_WPP || AL_IS_JPEG(p->eProfile)))
		return AL_ERR_REQUEST_MALFORMED;
	/* IMP_Encoder never asks for these */
	if (p->uNumCore != 1 || p->uSliceSize || !slices)
		return AL_ERR_REQUEST_MALFORMED;

	p->eEncTools &= ~AL_OPT_TILE;
	if (p->bSubframeLatency && slices > MAX_SUBFRAME_SLICES) {
		/* taken, but the slices still come together: only AL_Codec users can set it */
		p->uNumSlices = MAX_SUBFRAME_SLICES;
		return AL_WARN_NUM_SLICES_ADJUSTED;
	}
	if (!(p->eEncTools & AL_OPT_WPP))
		return AL_SUCCESS;
	lcu_rows = p->uEncHeight >> p->uMaxCuSize;
	if (lcu_rows < slices)
		return AL_SUCCESS;
	p->uNumSlices = lcu_rows;
	return p->uNumSlices != slices ? AL_WARN_NUM_SLICES_ADJUSTED : AL_SUCCESS;
}

#if ENC_T41
static int min(int a, int b)
{
	return a < b ? a : b;
}

static void init_me_limit(struct channel *ch, AL_TEncChanParam *p)
{
	const int largest = 1920;
	int type;

	for (type = AL_SLICE_B; type <= AL_SLICE_P; type++) {
		uint16_t *limit = ch->me_limit[type];

		limit[0] = limit[1] = largest;
		if (is_avc(ch)) {
			limit[1] = p->uLevel <= 10 ? 64 : p->uLevel <= 20 ? 128 : p->uLevel <= 30 ? 256 : 512;
			limit[1] -= type == AL_SLICE_B ? 9 : 25;
		} else if (AL_IS_HEVC(p->eProfile)) {
			limit[0] = min(p->uEncWidth, largest);
			limit[1] = min(p->uEncHeight, largest);
		}
		if (p->eEncOptions & AL_OPT_FORCE_MV_CLIP) {
			limit[0] = min(limit[0], p->uClipHrzRange);
			limit[1] = min(limit[1], p->uClipVrtRange);
		}
	}
	/* the ring leaves only so much of the reference */
	if (p->eEncOptions & AL_OPT_MMA)
		p->uMVVRange = ch->me_limit[AL_SLICE_P][1] = min(ch->me_limit[AL_SLICE_P][1], p->uMVVRange);
}
#else
static void init_me_limit(struct channel *ch, const AL_TEncChanParam *p)
{
	int type, vrt;

	for (type = AL_SLICE_B; type <= AL_SLICE_P; type++) {
		if (is_avc(ch)) {
			vrt = p->uLevel <= 10 ? 64 : p->uLevel <= 20 ? 128 : p->uLevel <= 30 ? 256 : 512;
			vrt -= type == AL_SLICE_B ? 9 : 17;
			ch->me_limit[type][0] = 1920;
		} else {
			vrt = p->uEncHeight;
			ch->me_limit[type][0] = p->uEncWidth;
		}
		if (p->eEncOptions & AL_OPT_COMPRESS && vrt > 224)
			vrt = 224;
		if (p->eEncOptions & AL_OPT_FORCE_MV_CLIP) {
			if (vrt > p->uClipVrtRange)
				vrt = p->uClipVrtRange;
			if (ch->me_limit[type][0] > p->uClipHrzRange)
				ch->me_limit[type][0] = p->uClipHrzRange;
		}
		ch->me_limit[type][1] = vrt;
	}
}
#endif

static bool init_rate_ctrl(struct channel *ch, const AL_TEncChanParam *p, AL_TAllocator *a)
{
	const AL_TRCParam *rc = &p->tRCParam;
	uint32_t algo;

	if (!rc->uClkRatio || !rc->uFrameRate || !rc->uTargetBitRate || !rc->uMaxBitRate)
		return false;
	switch (rc->eRCMode) {
	case AL_RC_CONST_QP:
		algo = RC_ALGO_CONST_QP;
		break;
	case AL_RC_CBR:
		algo = RC_ALGO_CBR;
		break;
	case AL_RC_VBR:
		algo = RC_ALGO_VBR;
		break;
	case AL_RC_LOW_LATENCY:
		algo = RC_ALGO_LOW_LATENCY;
		break;
	case AL_RC_CAPPED_VBR:
		algo = RC_ALGO_CAPPED_VBR;
		break;
	case AL_RC_CAPPED_QUALITY:
		algo = RC_ALGO_CAPPED_QUALITY;
		break;
	case AL_RC_BYPASS:
		algo = RC_ALGO_BYPASS;
		break;
	default:
		return false;
	}
#if ENC_T31
	if (!AL_RateCtrl_Init((AL_TRateCtrl *)&ch->rc, a, algo, 0))
#elif ENC_T41
	if (!AL_RateCtrl_Init((AL_TRateCtrl *)&ch->rc, a, algo, &(struct rc_config){ .codec = AL_GET_CODEC(p->eProfile) }))
#else
	if (!AL_RateCtrl_Init((AL_TRateCtrl *)&ch->rc, a, algo, &(struct rc_config){ 0 }))
#endif
		return false;
	rc_call(&ch->rc)->SetStreamInfo(rc_self(&ch->rc), p->uEncWidth, p->uEncHeight);
	Rtos_GetMutex(ch->rc.mutex);
	rc_call(&ch->rc)->SetParam(rc_self(&ch->rc), rc, &p->tGopParam);
	Rtos_ReleaseMutex(ch->rc.mutex);
	return true;
}

void chan_hw_rc_tables(struct channel *ch, const AL_TRCParam *rc, const AL_TGopParam *gop, int type)
{
	struct hwrc_tables *t = (struct hwrc_tables *)ch->ep3[type].virt;

#if ENC_T41
	PreprocessHwRateCtrl(rc, gop, ch->p.uNumCore, AL_GET_CODEC(ch->p.eProfile), type, t);
#else
	PreprocessHwRateCtrl(rc, gop, ch->p.uNumCore, type, t);
#endif
}

static int hwrc_cycles(const struct channel *ch)
{
#if ENC_T41
	int cycles = AL_GET_CHROMA_MODE(ch->p.ePicFormat) <= AL_CHROMA_4_2_0 ? HWRC_CYCLES_T41 : -1;

	return is_avc(ch) ? cycles >> 2 : cycles;
#else
	return is_avc(ch) ? HWRC_CYCLES_AVC : HWRC_CYCLES;
#endif
}

/* The core corrects the QP inside the picture by these tables. */
static bool init_hw_rate_ctrl(struct channel *ch, const AL_TEncChanParam *p)
{
	const AL_TRCParam *rc = &p->tRCParam;
	int i;

	if (rc->eRCMode != AL_RC_LOW_LATENCY && !rc->pMaxPictureSize[0] && !rc->pMaxPictureSize[1] &&
	    !rc->pMaxPictureSize[2])
		return true;
	for (i = 0; i < 3; i++)
		if (!dma_buf_alloc(&ch->ep3[i], ch->dma, "ep3", AL_GetAllocSizeEP3()))
			return false;
	for (i = 0; i < 3; i++)
		chan_hw_rc_tables(ch, rc, &p->tGopParam, i);
	InitHwRateCtrl(ch->hw_rc_param, rc, &p->tGopParam, p->uEncWidth, p->uEncHeight, p->uMaxCuSize,
		       hwrc_cycles(ch), lcu_width(p));
	for (i = 0; i < 2; i++) {
		ch->hw_rc_param[i].join_left = 0;
		ch->hw_rc_param[i].join_right = 0;
		ch->hw_rc_param[i].core = 0;
	}
	ch->scene_change = true;
	return true;
}

/* A picture the rate control skips is the same every time; write it once. */
static bool init_skipped_picture(struct channel *ch, const AL_TEncChanParam *p)
{
	uint16_t width = lcu_width(p), height = lcu_height(p);
	AL_TSkippedPicture *s = &ch->skip;

	if (!(p->tRCParam.eOptions & AL_RC_OPT_ENABLE_SKIP) || (!ENC_T41 && p->bSubframeLatency))
		return true;
	s->iBufSize = width * height / 2;
	s->hBuf = AL_Allocator_AllocNamed(ch->dma, s->iBufSize, "SkipPict");
	if (!s->hBuf)
		return false;
	s->pData = AL_Allocator_GetVirtualAddr(ch->dma, s->hBuf);
	if (is_avc(ch))
		AL_AVC_GenerateSkippedPicture(s, width * height, p->eEntropyMode == AL_MODE_CABAC, p->uCabacInitIdc);
	else if (AL_IS_HEVC(p->eProfile))
		AL_HEVC_GenerateSkippedPicture(s, p->uEncWidth, p->uEncHeight, p->uMaxCuSize, p->uMinCuSize, 1, 1,
					       &width, &height
#if ENC_T41
					       , false
#endif
					       );
	return true;
}

static void free_buffers(struct channel *ch)
{
	int i;

	dma_buf_free(&ch->cmds, ch->dma);
	if (ch->skip.hBuf)
		AL_Allocator_Free(ch->dma, ch->skip.hBuf);
	ch->skip.hBuf = NULL;
	for (i = 0; i < 3; i++)
		dma_buf_free(&ch->ep3[i], ch->dma);
	dma_buf_free(&ch->srd, ch->dma);
}

static int dpb_size(const AL_TEncChanParam *p)
{
	int n = AL_DPBConstraint_GetMaxDPBSize(p);

	return AL_IS_HEVC(p->eProfile) ? n : n + 1;	/* one more for the picture being written */
}

/* ch is all 0 but for ch->bs. The original forgot some parts when a later one failed. */
bool chan_init(struct channel *ch, AL_TEncChanParam *p, AL_TEncCore *core, uint8_t core0, uint8_t id,
	       uint32_t resources, AL_TAllocator *a, AL_TAllocator *dma, const struct channel_cb *cb,
	       const void *ep1)
{
	uint32_t codec = AL_GET_CODEC(p->eProfile);
	int max_ref, num_active;

	ch->p = *p;
	ch->dma = dma;
	ch->ep1 = ep1;
	ch->core = core;
	ch->core0 = core0;
	ch->id = id;
	ch->resources = resources;
	ch->cb = *cb;
#if ENC_T41
	ch->pps_id_zero = p->bForcePpsIdToZero;
#else
	ch->pps_id = p->iLayerID;
#endif

	if (!src_init(&ch->src))
		return false;
#if ENC_T31
	if (!AL_GopMngr_Init((AL_TGopMngr *)&ch->gop, a, p->tGopParam.eMode, 0))
#elif ENC_T41
	if (!AL_GopMngr_Init((AL_TGopMngr *)&ch->gop, a, &(struct gop_config){ p->tGopParam.eMode, codec }))
#else
	if (!AL_GopMngr_Init((AL_TGopMngr *)&ch->gop, a, p->tGopParam.eMode))
#endif
		goto no_gop;
	ch->gop.SetStreamInfo(&ch->gop, codec, p->eVideoMode, lcu_width(p), lcu_height(p));
	ch->gop.SetParam(&ch->gop, &p->tGopParam GOP_CODEC(codec));
	ch->streams = stream_mngr_create();
	if (!ch->streams)
		goto no_streams;
	Rtos_GetMutex(ch->gop.mutex);
	max_ref = ch->gop.GetMaxRef(&ch->gop GOP_CODEC(codec));
	Rtos_ReleaseMutex(ch->gop.mutex);
	if (codec == AL_CODEC_JPEG)
		max_ref = 0;
	num_active = max_ref;
#if ENC_T41
	init_me_limit(ch, p);		/* the ring goes by it */
#endif
	if (!ref_mngr_init(&ch->ref, p, max_ref, dpb_size(p)))
		goto no_ref;
#if ENC_T41
	num_active = is_avc(ch) ? (p->tGopParam.bLTRC ? 2 : 1) : max_ref;
#else
	gmv_init(&ch->gmv);
#endif
	/* the caller writes the PPS with these */
	p->uPpsParam = (p->uPpsParam & ~(AL_PPS_NUM_ACT_REF_L0 | AL_PPS_NUM_ACT_REF_L1)) | num_active << 4 |
		       num_active << 8;
	ch->p = *p;
	if (!interm_init(&ch->interm, p))
		goto no_interm;
	if (!init_rate_ctrl(ch, p, a))
		goto no_rc;
#if !ENC_T41
	init_me_limit(ch, p);
#endif
	ch->first_pic = true;
	ch->beta_offset = p->iBetaOffset;
	ch->tc_offset = p->iTcOffset;
	if (!init_hw_rate_ctrl(ch, p))
		goto no_buffers;
	if (p->eEncOptions & AL_OPT_SRD &&
	    !dma_buf_alloc(&ch->srd, dma, "srd", srd_size(p)))
		goto no_buffers;
	ch->mutex = Rtos_CreateMutex();
	if (!ch->mutex)
		goto no_buffers;
	if (is_jpeg(ch))
		AL_EncCore_SetJpegInterrupt(core);
	if (!dma_buf_alloc(&ch->cmds, dma, "cmdlist", p->uNumSlices * CMD_LIST_SIZE) || !init_skipped_picture(ch, p))
		goto no_cmds;
#if ENC_T41
	ChanParamToCmdRegs(&ch->p, ch->template);
#endif
	return true;

no_cmds:
	Rtos_DeleteMutex(ch->mutex);
no_buffers:
	free_buffers(ch);
	AL_RateCtrl_Deinit((AL_TRateCtrl *)&ch->rc);
no_rc:
	interm_deinit(&ch->interm);
no_interm:
	ref_mngr_deinit(&ch->ref);
no_ref:
	stream_mngr_destroy(ch->streams);
no_streams:
	AL_GopMngr_Deinit((AL_TGopMngr *)&ch->gop);
no_gop:
	src_deinit(&ch->src);
	return false;
}

/* The channel is idle; whoever waits for the end is told by the scheduler after the memory is gone. */
void chan_deinit(struct channel *ch)
{
	AL_RateCtrl_Deinit((AL_TRateCtrl *)&ch->rc);
	AL_GopMngr_Deinit((AL_TGopMngr *)&ch->gop);
	interm_deinit(&ch->interm);
	ref_mngr_deinit(&ch->ref);
	stream_mngr_destroy(ch->streams);
	src_deinit(&ch->src);
	free_buffers(ch);
	Rtos_DeleteMutex(ch->mutex);
}

void chan_buffers(const struct channel *ch, struct channel_buffers *out)
{
	out->num_rec = is_jpeg(ch) ? 0 : dpb_size(&ch->p);
#if ENC_T41
	if (ch->ref.ring)
		out->num_rec = 1;
	else if (!is_jpeg(ch) && ch->p.eEncOptions & AL_OPT_FORCE_REC)
		out->num_rec++;
#endif
	out->rec_size = ch->ref.rec_size + ch->ref.mv_size;
	out->num_interm = 1;
	out->interm_size = interm_size(&ch->interm);
}

bool chan_put_stream(struct channel *ch, AL_PADDR phys, AL_VADDR virt, int size, int offset, uint64_t user,
		     AL_VADDR mv_out)
{
	const struct stream_buf b = {
		.phys = phys, .virt = virt, .size = size, .offset = offset, .user = user, .mv_out = mv_out,
	};

	if (size & 3)
		return false;
	return stream_put(is_jpeg(ch) && ch->shared_streams ? ch->shared_streams : ch->streams, &b);
}

/* a NULL pointer: end of the stream */
bool chan_put_frame(struct channel *ch, const AL_TEncInfo *info, const AL_TEncRequestInfo *cmd,
		    const AL_TEncPicBufAddrs *addrs)
{
	bool ok = false;

	Rtos_GetMutex(ch->mutex);
	if (!ch->eos) {
		if (!info || !cmd || !addrs)
			addrs = NULL;
		ok = src_add(&ch->src, addrs, info, cmd);
		if (ok)
			ch->num_pending++;
	}
	Rtos_ReleaseMutex(ch->mutex);
	return ok;
}

void chan_schedule_destroy(struct channel *ch, void (*done)(void *), void *user)
{
	Rtos_GetMutex(ch->mutex);
	ch->dying = true;
	ch->destroyed = done;
	ch->destroyed_user = user;
	Rtos_ReleaseMutex(ch->mutex);
}

/* the next finished picture, at the very end the end of the stream */
bool chan_next_output(struct channel *ch, struct finished *f)
{
	bool ret = true;

	Rtos_GetMutex(ch->mutex);
	if (ch->num_finished) {
		*f = ch->finished[ch->finished_first];
		ch->finished_first = (ch->finished_first + 1) % MAX_FINISHED;
		ch->num_finished--;
	} else if (ch->eos && ch->num_started == ch->num_ended && !ch->eos_sent) {
		ch->eos_sent = true;
		dpb_flush(&ch->ref.dpb);
		memset(f, 0, sizeof(*f));
		f->eos = true;
	} else {
		ret = false;
	}
	Rtos_ReleaseMutex(ch->mutex);
	return ret;
}
