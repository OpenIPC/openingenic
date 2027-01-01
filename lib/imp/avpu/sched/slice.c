// SPDX-License-Identifier: MIT
/* What a picture needs from the core on T31 and T40: slice parameters, records, registers for JPEG; T41: slice41.c */
#include "sched.h"
#include "avpu_cmd.h"

#if !ENC_T41
int AL_GetCompLcuSize(uint8_t lcu, uint8_t depth, int chroma, bool full);

enum {
	MV_HEADER = 0x100,
	SKIP_QP = 26,
	PICT_SKIPPED = 0x100,
};

static int32_t valid_poc(int32_t poc)
{
	return poc == -1 ? 0 : poc;
}

/* what depends on the picture and its references */
void chan_fill_slice(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TPictureInfo *pic = &req->tPicInfo;
	const AL_TRefInfo *ref = &req->tRefInfo;
	AL_TSliceParam *s = &req->tSlice;
	bool skip = pic->eType == AL_SLICE_SKIP;

	s->eType = skip ? AL_SLICE_P : pic->eType;
	if (skip) {
		s->iSliceQP = SKIP_QP;
	} else {
		Rtos_GetMutex(ch->rc.mutex);
		rc_call(&ch->rc)->ChoosePictureQP(rc_self(&ch->rc), pic, &s->iSliceQP);
		Rtos_ReleaseMutex(ch->rc.mutex);
	}
	if (ch->p.MaxNumMergeCand == -1)
		s->uMaxNumMergeCand = pic->eType == AL_SLICE_B ? 2 : 3;
	else
		s->uMaxNumMergeCand = ch->p.MaxNumMergeCand;
	if ((skip && AL_IS_HEVC(ch->p.eProfile)) || pic->eGdrMode)
		s->bDisableLF = true;
	s->bDisableIntra = pic->eType != AL_SLICE_I && req->tEncInfo.eEncOptions & AL_OPT_DISABLE_INTRA;
	s->uFirstLCU = 0;
	s->uNumRefIdxL0Minus1 = ref->uNumRef[0] ? ref->uNumRef[0] - 1 : 0;
	s->uNumRefIdxL1Minus1 = ref->uNumRef[1] ? ref->uNumRef[1] - 1 : 0;
	if (ENC_T40 && pic->eType == AL_SLICE_B)	/* one reference from each list */
		s->uNumRefIdxL0Minus1 = s->uNumRefIdxL1Minus1 = 0;
	s->uColocatedFromL0 = ref->bColocatedFromL0;
	s->bNoBackwardPred = ref->bNoBackwardPred;
	s->bColocRef0InL0 = ref->bColocRef0InL0;
	s->bColocRefIsLT[0] = ref->bColocRefIsLT[0];
	s->bColocRefIsLT[1] = ref->bColocRefIsLT[1];
	if (pic->uFlags & AL_PICT_INFO_IS_REF)
		s->bNoRec = s->bNoMvOut = false;

	s->iPOC = pic->iPOC;
	s->iRefAPOC = valid_poc(ref->tRef[0].iPOC);
	s->iRefBPOC = valid_poc(ref->tRef[1].iPOC);
	s->iColocPOC = valid_poc(ref->iColocPOC);
	s->iColocRefPOC[0] = ref->iColocRefPOC[0];
	s->iColocRefPOC[1] = ref->iColocRefPOC[1];
	s->uRefAIdx = ref->uRefIdx[0];
	s->uRefBIdx = ref->uRefIdx[1];
	s->bRefAIsLT = ref->tRef[0].eMode == AL_REF_LONG_TERM;
	s->bRefBIsLT = ref->tRef[1].eMode == AL_REF_LONG_TERM;
	s->eGdrMode = pic->eGdrMode;
	s->uGdrPos = pic->uGdrPos;
	if (s->eType != AL_SLICE_I || ch->p.iLayerID > 0) {
		s->bRefAValid = ref->tRef[0].eMode != AL_REF_NONE;
		s->bRefBValid = ref->tRef[1].eMode != AL_REF_NONE;
	}
}

/* the most an LCU can take in the stream */
static uint32_t max_lcu_bits(const AL_TEncChanParam *p)
{
	uint32_t samples = 1 << 2 * p->uMaxCuSize, luma, chroma = 0;

	luma = samples * AL_GET_BITDEPTH_LUMA(p->ePicFormat);
	if (AL_GET_CHROMA_MODE(p->ePicFormat) == AL_CHROMA_4_2_0)
		chroma = samples / 2 * AL_GET_BITDEPTH_CHROMA(p->ePicFormat);
	else if (AL_GET_CHROMA_MODE(p->ePicFormat) == AL_CHROMA_4_2_2)
		chroma = samples * AL_GET_BITDEPTH_CHROMA(p->ePicFormat);
	if (AL_IS_AVC(p->eProfile))
		return luma + chroma + 0x80;
	return (luma + chroma) * 5 / 3;
}

static void fill_gmv(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TPictureInfo *pic = &req->tPicInfo;
	AL_TSliceParam *s = &req->tSlice;

	gmv_set_poc(&ch->gmv, pic->uSrcOrder, pic->iPOC);
	gmv_get(&ch->gmv, pic->eType, pic->uSrcOrder, req->tRefInfo.tRef[0].iPOC, req->tRefInfo.tRef[1].iPOC,
		req->tEncInfo.iGMV, ch->p.tGopParam.eMode == AL_GOP_MODE_LOW_DELAY_B);
	s->bGMV = ch->p.bUseGMV && (req->tEncInfo.iGMV[0][0] || req->tEncInfo.iGMV[0][1] ||
				    req->tEncInfo.iGMV[1][0] || req->tEncInfo.iGMV[1][1]);
	if (s->bGMV)
		memcpy(s->iGMV, req->tEncInfo.iGMV, sizeof(s->iGMV));
}

/* what is the same for all slices */
void chan_fill_picture(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TEncChanParam *p = &ch->p;
	const uint32_t opt = p->eEncOptions, tools = p->eEncTools, info = req->tEncInfo.eEncOptions;
	bool load = info & AL_OPT_FORCE_LOAD || !ch->num_coded;
	AL_TSliceParam *s = &req->tSlice;

	s->eCodec = AL_GET_CODEC(p->eProfile);
	s->bEntropyInCore = true;
	s->uMinTuSize = 2;
	s->uMaxTuSize = p->uMaxTuSize;
	s->uMinCuSize = p->uMinCuSize;
	s->uMaxCuSize = p->uMaxCuSize;
	s->uPicWidth = (p->uEncWidth + 7) >> 3;
	s->uPicHeight = (p->uEncHeight + 7) >> 3;
	s->uLcuWidth = lcu_width(p);
	s->uLcuHeight = lcu_height(p);
	if (opt & (AL_OPT_QP_TAB_RELATIVE | AL_OPT_ENABLE_AUTO_QP) || info & AL_OPT_USE_QP_TABLE)
		s->uCuQpDeltaDepth = p->uCuQPDeltaDepth;
	s->uCabacInitIdc = p->uCabacInitIdc;
	s->eEntropyMode = p->eEntropyMode;
	s->eSrcMode = p->eSrcMode;
	s->bCompressRec = opt & AL_OPT_COMPRESS;
	s->uBitDepthLuma = AL_GET_BITDEPTH_LUMA(p->ePicFormat);
	s->uBitDepthChroma = AL_GET_BITDEPTH_CHROMA(p->ePicFormat);
	s->eChromaMode = AL_GET_CHROMA_MODE(p->ePicFormat);
	s->bUnk22 = tools & AL_OPT_PCM;
	s->bUnk23 = true;
	s->bTransfoSkip = tools & AL_OPT_TRANSFO_SKIP;
	s->bHighFreq = opt & AL_OPT_HIGH_FREQ;
	s->iCbSliceQpOffset = p->iCbSliceQpOffset;
	s->iCrSliceQpOffset = p->iCrSliceQpOffset;
	s->iCbPicQpOffset = p->iCbPicQpOffset;
	s->iCrPicQpOffset = p->iCrPicQpOffset;
	if (opt & (AL_OPT_ENABLE_AUTO_QP | AL_OPT_ADAPT_AUTO_QP))
		fill_auto_qp((uint8_t *)(uintptr_t)req->tAddrs.tSrc.pEP2_v, p->tRCParam.iMinQP, p->tRCParam.iMaxQP,
			     !(opt & AL_OPT_ADAPT_AUTO_QP) || !ch->num_coded);
	s->bTile = tools & AL_OPT_TILE;
	s->bWpp = tools & AL_OPT_WPP;
	s->bRdoCostMode = opt & AL_OPT_RDO_COST_MODE;
	s->iTcOffset = ch->tc_offset;
	s->iBetaOffset = ch->beta_offset;
	s->bDisableLF = !(tools & AL_OPT_LF);
	s->bLFXTile = tools & AL_OPT_LF_X_TILE;
	s->bLFXSlice = tools & AL_OPT_LF_X_SLICE;
	s->bFixPredictor = opt & AL_OPT_FIX_PREDICTOR;
	s->bUnk65 = true;
	s->bConstIntraPred = tools & AL_OPT_CONST_INTRA_PRED;
	s->bNoRec = !(opt & AL_OPT_FORCE_REC);
	s->bNoMvOut = !(opt & AL_OPT_FORCE_MV_OUT);
	s->bUnk6c = info & AL_OPT_USE_QP_TABLE;
	s->bQpTabRelative = opt & AL_OPT_QP_TAB_RELATIVE;
	s->bAutoQp = opt & AL_OPT_ENABLE_AUTO_QP;
	s->bAutoQpStat = p->tRCParam.eRCMode == AL_RC_CAPPED_VBR || p->tRCParam.eRCMode == AL_RC_CAPPED_QUALITY ||
			 opt & AL_OPT_ADAPT_AUTO_QP || (opt & AL_OPT_ENABLE_AUTO_QP && load);
	s->bScalingList = tools & AL_OPT_SCL_LST;
	s->bCustomLda = opt & AL_OPT_CUSTOM_LDA;
	s->bLoadLda = opt & AL_OPT_CUSTOM_LDA && load;
	s->uMaxLcuBits = max_lcu_bits(p);
	s->bForceMvClip = opt & AL_OPT_FORCE_MV_CLIP;
#if ENC_T40
	s->bUnkAc = info & AL_OPT_USE_L2_CACHE;
#endif
	s->uUnkF6 = 1;
	if (opt & AL_OPT_SRD) {
		s->bSRD = ch->num_started == 1;
		s->uSRDThreshold = p->uSRDThreshold;
	}
	s->uTileNumCol = s->uTileWidth = s->uLcuWidth;
	s->uNumCore = 1;
	s->bHwRateCtrl = hw_rc_on(ch);
	fill_gmv(ch, req);
	chan_fill_slice(ch, req);
}

static int min(int a, int b)
{
	return a < b ? a : b;
}

#if ENC_T40
/* The core keeps the picture around the vectors in a memory of its own, shared by the columns of 64 samples. */
static void fill_columns(const AL_TEncChanParam *p, AL_TSliceParam *s)
{
	static const uint16_t room[4] = { 768, 512, 384, 256 };	/* by chroma mode, for one reference */
	int rows = room[AL_GET_CHROMA_MODE(p->ePicFormat)] / ((p->uEncWidth + 63) >> 6);

	if (s->eType == AL_SLICE_B)
		rows /= 2;
	assert(rows >= 4);
	s->uUnkAe = min(rows, 128);
	s->uUnkB0 = 0;
	s->uFirstCol64 = 0;
	s->uLastCol64 = ((s->uLcuWidth << s->uMaxCuSize) - 1) >> 6;
	s->uUnk7a = (s->uPicWidth >> 3) * s->uPicHeight * p->uL2CacheTolerance / 100;
}
#endif

/* slice i of the picture: its rows and what goes by them */
static void fill_rows(struct channel *ch, AL_TEncRequest *req, int i)
{
	const AL_TEncChanParam *p = &ch->p;
	AL_TSliceParam *s = &req->tSlice;
	int start = i * s->uLcuHeight / p->uNumSlices, end = (i + 1) * s->uLcuHeight / p->uNumSlices;
	uint32_t info = req->tEncInfo.eEncOptions;

	s->bLastSlice = i == p->uNumSlices - 1;
	s->bRefALongTermFlag = req->tRefInfo.uUnk7c[0];
	s->bRefBLongTermFlag = req->tRefInfo.uUnk7c[1];
	s->bDependentSlice = info & AL_OPT_DEPENDENT_SLICES;
	s->uFirstLCU = s->uTileFirstLCU = start * s->uLcuWidth;
	s->uLastLCU = end * s->uLcuWidth - 1;
	s->uNumLCU = (end - start) * s->uLcuWidth;
	s->uTileHeight = end - start;
	s->uMeRangeHrz = s->uMeRangeVrt = s->uClipHrz = s->uClipVrt = 0;
	if (s->eType != AL_SLICE_I) {
		const uint16_t *limit = ch->me_limit[s->eType];

		s->uMeRangeHrz = min(p->pMeRange[s->eType][0], limit[0]);
		s->uMeRangeVrt = min(p->pMeRange[s->eType][1], limit[1]);
		if (s->bCompressRec || s->bForceMvClip || is_avc(ch)) {
			s->uClipHrz = limit[0];
			s->uClipVrt = limit[1];
		}
	}
	s->bLoadScalingList = s->bScalingList && (info & AL_OPT_FORCE_LOAD || !ch->num_coded || !start);
#if ENC_T40
	fill_columns(p, s);
#endif
	if (req->tPicInfo.uFlags & PICT_SKIPPED) {
		s->bSkip = true;
		s->bUnk6c = s->bAutoQp = false;
		s->eGdrMode = 0;
		memset(s->iGMV, 0, sizeof(s->iGMV));
	}
}

/* the core starts its rate control anew with the picture (bFirst, bInit), goes on or ends it */
void chan_fill_hw_rc(struct channel *ch, AL_TEncRequest *req, int i)
{
	const AL_TPictureInfo *pic = &req->tPicInfo;
	const AL_TRCParam *rc = &ch->p.tRCParam;
	int gop_length = ch->p.tGopParam.uGopLength;
	AL_TSliceParam *s = &req->tSlice;
	bool intra = s->eType == AL_SLICE_I, last = i == ch->p.uNumSlices - 1;
	AL_THwRateCtrl *hw = &s->tHwRC;

	_Static_assert(sizeof(*hw) == sizeof(ch->hw_rc_param[0]), "two views of the same parameters");
	memcpy(hw, &ch->hw_rc_param[!intra], sizeof(*hw));
	hw->bUnk05 = true;
	hw->bUnk1c = pic->uFlags & AL_PICT_INFO_SCN_CHG || (gop_length && (intra || pic->iPOC < 3));
	if (req->tEncInfo.eEncOptions & AL_OPT_FORCE_LOAD) {
		hw->bFirst = hw->bInit = hw->bLast = true;
	} else {
		hw->bInit = !ch->scene_change && !i &&
			    (gop_length ? !intra && pic->iPOC > 2 : ch->num_coded != 0);
		if (gop_length > 1) {
			hw->bFirst = true;
			hw->bLast = !intra && last;
		} else {
			hw->bFirst = !ch->num_coded && !i;
			hw->bLast = last;
		}
	}
	if (rc->eRCMode != AL_RC_LOW_LATENCY && s->eType < 3 && rc->pMaxPictureSize[s->eType])
		hw->uMinQP = s->iSliceQP;
}

/* ---------------------------------------------------------------- records */
static uint32_t is_10bits(const AL_TPicBufAddrs *a, bool rec)
{
#if ENC_T31
	return rec ? a->uRecIs10bits : a->tSrc.uIs10bits;
#else
	uint8_t depth = rec ? a->uRecIs10bits : a->tSrc.uBitDepth;	/* the first is a depth, too */

	return depth == 9 || depth == 10;
#endif
}

static void put_addresses(const struct channel *ch, const AL_TEncRequest *req, uint32_t *rec, int slice)
{
	const AL_TPicBufAddrs *a = &req->tAddrs;
	const AL_TSliceParam *s = &req->tSlice;

	rec[0x80 / 4] = a->tSrc.pSrc_Y;
	rec[0x84 / 4] = a->tSrc.pSrc_UV;
	rec[0x88 / 4] = (a->tSrc.uPitch & 0x3ffff) | a->tSrc.uMapPitch << 19 | (a->tSrc.uSrcFmt & 7) << 28 |
			is_10bits(a, false) << 31;
	rec[0x8c / 4] = a->tSrc.pEP2;
	rec[0x90 / 4] = a->pRec_Y;
	rec[0x94 / 4] = a->pRec_UV;
	rec[0x98 / 4] = (a->uRecPitch & 0x3ffff) | a->uRecMapPitch << 19 | (a->uRecFmt & 7) << 28 |
			is_10bits(a, true) << 31;
	rec[0x9c / 4] = a->pEP1;
	rec[0xa0 / 4] = a->tRef[0].pY;
	rec[0xa4 / 4] = a->tRef[0].pUV;
	rec[0xa8 / 4] = a->tRef[1].pY;
	rec[0xac / 4] = a->tRef[1].pUV;
	rec[0xb0 / 4] = a->pColocMV ? a->pColocMV + MV_HEADER : 0;
	rec[0xb4 / 4] = a->pEP3;
	rec[0xb8 / 4] = a->pMV + MV_HEADER;
	rec[0xbc / 4] = s->bWpp ? a->pWPP + GetWPPOrSliceSizeOffset(slice_view(ch), s, 0, slice) : 0;
	rec[0xdc / 4] = a->pRecMap_Y;
	rec[0xe0 / 4] = a->tRef[0].pMap_Y;
	rec[0xe4 / 4] = a->tRef[1].pMap_Y;
}

/* samples of an LCU, all planes */
static uint32_t lcu_samples(const AL_TEncChanParam *p)
{
	static const uint8_t halves[4] = { 2, 3, 4, 6 };

	return halves[AL_GET_CHROMA_MODE(p->ePicFormat)] << (2 * p->uMaxCuSize - 1);
}

void chan_write_records(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TEncChanParam *p = &ch->p;
	uint32_t lcu_bytes = (lcu_samples(p) * AL_GET_BITDEPTH_LUMA(p->ePicFormat)) >> 3, inter_offset = 0;
	AL_TStreamInfo *stream = &req->tStreams[0];
	AL_TSliceParam *s = &req->tSlice;
	int i;

	Rtos_Memset(req->pCmd[0], 0, p->uNumSlices * AVPU_CMD_SIZE);
	for (i = 0; i < p->uNumSlices; i++) {
		uint32_t *rec = req->pCmd[0] + i * AVPU_CMD_WORDS;
		int size;

		/* every slice may take the room of its samples */
		if (i)
			stream->iOffset += lcu_bytes * s->uNumLCU;
		stream->iOffset = (stream->iOffset + 63) & ~31;
		fill_rows(ch, req, i);
		s->uSliceHdrBits = is_avc(ch) ? GenerateAvcSliceHeader(slice_view(ch), req, s, &req->tAddrs,
								       stream->iOffset, true) : 0;
		if (s->bHwRateCtrl)
			chan_fill_hw_rc(ch, req, i);
		size = min(stream->iMaxSize - stream->iOffset, lcu_bytes * s->uNumLCU) & ~31;
		assert(size >= 0);

		put_addresses(ch, req, rec, i);
		rec[0xc0 / 4] = stream->pPhys;
		rec[0xc4 / 4] = stream->iMaxSize;
		rec[0xc8 / 4] = stream->iOffset;
		rec[0xcc / 4] = size;
		rec[0xd8 / 4] = inter_offset;
		SliceParamToCmdRegsEnc1(s, rec, &req->tAddrs CORE_KIND);
		if (is_avc(ch)) {
			SliceParamToCmdRegsEnc2(s, rec);
			inter_offset += s->uNumLCU * AL_GetCompLcuSize(1 << p->uMaxCuSize, ch->ref.bitdepth,
								       s->eChromaMode, true);
		}
	}
}

/* ---------------------------------------------------------------- JPEG */
void chan_jpeg_regs(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TEncChanParam *p = &ch->p;
	const AL_TPicBufAddrs *a = &req->tAddrs;
	uint32_t *regs = req->pCmd[0];
	AL_TJpegParam jp = {
		.bUnk00 = true,
		.LossLess = p->LossLess,
		.RestartInterval = p->RestartInterval,
		.AspectRatioUnit = p->AspectRatioUnit,
		.eChromaMode = AL_GET_CHROMA_MODE(p->ePicFormat),
		.uWidth = p->uEncWidth,
		.uHeight = p->uEncHeight,
		.X_Density = p->X_Density,
		.Y_Density = p->Y_Density,
		.uPitch = a->tSrc.uPitch,
	};

	assert(jp.eChromaMode <= AL_CHROMA_4_2_2);
	jp.uNumComp = jp.eChromaMode ? 3 : 1;
	Rtos_Memset(regs, 0, AVPU_CMD_SIZE);
	JpegParamToCtrlRegs(&jp, regs);
	regs[4] = a->tSrc.pSrc_Y;
	regs[5] = a->tSrc.pSrc_UV;
	regs[6] = a->pEP1;
	regs[7] = a->pStream->pPhys;
	regs[8] = a->pStream->iMaxSize;
	regs[9] = a->pStream->iOffset;
	regs[10] = a->pStream->iMaxSize - a->pStream->iOffset;
}
#endif
