// SPDX-License-Identifier: MIT
/* What a picture needs from the core on T41: slice parameters, records, registers for JPEG; before T41: slice.c */
#include "sched.h"
#include "avpu_cmd.h"

#if ENC_T41
int GetPCMSize(uint32_t num_lcu, uint8_t log2_lcu, int chroma, uint8_t depth, bool intermediate);
int AL_GetCompDataSize(uint32_t num_lcu, uint8_t log2_lcu, uint8_t depth, int chroma, bool full);

enum {
	MV_HEADER = 0x100,
	SKIP_QP = 26,
	PICT_SKIPPED = 0x100,
	MIN_ME_RANGE = 8,
	OPT_SRD_BY_QP = 0x02000000,	/* no static regions while the QP falls */
	TOOL_SAO_LUMA = 0x400,		/* bit 9, AL_OPT_SAO, is for chroma */
	PROFILE_JPEG_LOSSLESS = 0x4000003,
};

/* ---------------------------------------------------------------- slice parameters */
static int32_t valid_poc(int32_t poc)
{
	return poc == -1 ? 0 : poc;
}

static int min(int a, int b)
{
	return a < b ? a : b;
}

static int max(int a, int b)
{
	return a > b ? a : b;
}

/* what depends on the picture and its references */
void chan_fill_slice(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TPictureInfo *pic = &req->tPicInfo;
	const AL_TRefInfo *ref = &req->tRefInfo;
	AL_TSliceParam *s = &req->tSlice;
	bool skip = pic->eType == AL_SLICE_SKIP, hevc = AL_IS_HEVC(ch->p.eProfile);
	int num_l0 = ref->uNumRef[0];

	s->eType = skip ? AL_SLICE_P : pic->eType;
	if (skip) {
		s->iSliceQP = SKIP_QP;
		if (hevc)
			s->bTemporalMvp = false;
	} else {
		Rtos_GetMutex(ch->rc.mutex);
		rc_call(&ch->rc)->ChoosePictureQP(rc_self(&ch->rc), pic, &s->iSliceQP);
		Rtos_ReleaseMutex(ch->rc.mutex);
	}
	if (pic->eGdrMode || (skip && hevc)) {
		s->bDisableLF = true;
		s->iTcOffset = s->iBetaOffset = 0;
		s->bSaoLuma = s->bSaoChroma = false;
	}
	if (ch->p.MaxNumMergeCand == -1)
		s->uMaxNumMergeCand = pic->eType == AL_SLICE_B ? 2 : 3;
	else
		s->uMaxNumMergeCand = ch->p.MaxNumMergeCand;
	s->bDisableIntra = pic->eType != AL_SLICE_I && req->tEncInfo.eEncOptions & AL_OPT_DISABLE_INTRA;
	s->uFirstLCU = 0;
	/* AVC: one reference, a second only as a long-term picture */
	if (is_avc(ch))
		num_l0 = min(num_l0, s->eType == AL_SLICE_P && ref->tRef[1].eMode != AL_REF_NONE ? 2 : 1);
	s->uNumRefIdxL0Minus1 = num_l0 ? num_l0 - 1 : 0;
	s->uNumRefIdxL1Minus1 = hevc && ref->uNumRef[1] ? ref->uNumRef[1] - 1 : 0;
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
	if (s->eType == AL_SLICE_I && !ch->p.iLayerID) {
		s->bRefAValid = s->bRefBValid = false;
	} else {
		s->bRefAValid = ref->tRef[0].eMode != AL_REF_NONE;
		s->bRefBValid = ref->tRef[1].eMode != AL_REF_NONE;
	}
}

/* the most an LCU can take in the stream */
static uint32_t max_lcu_bits(const AL_TEncChanParam *p)
{
	static const uint8_t halves[4] = { 0, 1, 2, 4 };	/* chroma samples against luma */
	uint32_t samples = 1 << 2 * p->uMaxCuSize, bits;

	bits = samples * AL_GET_BITDEPTH_LUMA(p->ePicFormat) +
	       samples / 2 * halves[AL_GET_CHROMA_MODE(p->ePicFormat)] * AL_GET_BITDEPTH_CHROMA(p->ePicFormat);
	return AL_IS_AVC(p->eProfile) ? bits + 0x80 : bits * 5 / 3;
}

/* what is the same for all slices and not in the template */
void chan_fill_picture(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TEncChanParam *p = &ch->p;
	const uint32_t opt = p->eEncOptions, tools = p->eEncTools, info = req->tEncInfo.eEncOptions;
	const bool load = info & AL_OPT_FORCE_LOAD || !ch->num_coded, is_ref = req->tPicInfo.uFlags & AL_PICT_INFO_IS_REF;
	const AL_TRCParam *rc = &p->tRCParam;
	AL_TSliceParam *s = &req->tSlice;

	s->eCodec = AL_GET_CODEC(p->eProfile);
	s->bEntropyInCore = true;
	s->uMaxCuSize = p->uMaxCuSize;
	s->uPicWidth = (p->uEncWidth + 7) >> 3;
	s->uPicHeight = (p->uEncHeight + 7) >> 3;
	s->uLcuWidth = lcu_width(p);
	s->uLcuHeight = lcu_height(p);
	if (opt & (AL_OPT_QP_TAB_RELATIVE | AL_OPT_ENABLE_AUTO_QP) || info & AL_OPT_USE_QP_TABLE)
		s->uCuQpDeltaDepth = p->uCuQPDeltaDepth;
	s->eSrcMode = p->eSrcMode;
	s->bCompressRec = opt & AL_OPT_COMPRESS;
	s->bMMA = opt & AL_OPT_MMA;
	s->uBitDepthLuma = AL_GET_BITDEPTH_LUMA(p->ePicFormat);
	s->uBitDepthChroma = AL_GET_BITDEPTH_CHROMA(p->ePicFormat);
	s->eChromaMode = AL_GET_CHROMA_MODE(p->ePicFormat);
	s->bTemporalMvp = !AL_IS_HEVC(p->eProfile) || p->tGopParam.eGdrMode != AL_GDR_VERTICAL;
	s->bRdoCostMode = opt & AL_OPT_RDO_COST_MODE;
	s->bWpp = tools & AL_OPT_WPP;
	s->bTile = tools & AL_OPT_TILE;
	s->iTcOffset = p->iTcOffset;
	s->iBetaOffset = p->iBetaOffset;
	s->bDisableLF = !(tools & AL_OPT_LF);
	assert(!s->bDisableLF || (!s->iTcOffset && !s->iBetaOffset));
	s->bSaoLuma = is_ref && tools & TOOL_SAO_LUMA;
	s->bSaoChroma = is_ref && tools & AL_OPT_SAO;
	s->iCbPicQpOffset = req->tEncInfo.iQp1Offset;
	s->iCrPicQpOffset = req->tEncInfo.iQp2Offset;
	s->bNoRec = !(opt & AL_OPT_FORCE_REC);
	s->bNoMvOut = !(opt & AL_OPT_FORCE_MV_OUT);
	s->bUseQpTable = info & AL_OPT_USE_QP_TABLE;
	s->bQpTabRelative = opt & AL_OPT_QP_TAB_RELATIVE;
	s->bAutoQp = opt & AL_OPT_ENABLE_AUTO_QP;
	s->bAutoQpStat = rc->eRCMode == AL_RC_CAPPED_VBR || opt & AL_OPT_ADAPT_AUTO_QP ||
			 (opt & AL_OPT_ENABLE_AUTO_QP && load);
	s->bScalingList = tools & AL_OPT_SCL_LST;
	s->bCustomLda = opt & AL_OPT_CUSTOM_LDA;
	s->bLoadLda = opt & AL_OPT_CUSTOM_LDA && load;
	s->uMaxLcuBits = max_lcu_bits(p);
	s->bForceMvClip = opt & (AL_OPT_FORCE_MV_CLIP | AL_OPT_MMA);
	s->bSpatialDirect = tools & AL_OPT_SPATIAL_DIRECT;
	if (opt & AL_OPT_SRD) {
		s->bSRD = ch->num_started == 1;
		s->uSRDThreshold = p->uSRDThreshold;
	}
	s->uTileNumCol = s->uTileWidth = s->uLcuWidth;
	s->uNumCore = 1;
	s->bHwRateCtrl = hw_rc_on(ch);

	chan_fill_slice(ch, req);
	s->uMinQP = rc->iMinQP[s->eType];
	s->uMaxQP = rc->iMaxQP[s->eType];
	if (opt & OPT_SRD_BY_QP && s->iSliceQP < ch->last_qp)
		s->uSRDThreshold = 0;
	ch->last_qp = s->iSliceQP;
	if (opt & (AL_OPT_ENABLE_AUTO_QP | AL_OPT_ADAPT_AUTO_QP))
		fill_auto_qp((uint8_t *)(uintptr_t)req->tAddrs.tSrc.pEP2_v, s->uMinQP, s->uMaxQP,
			     !(opt & AL_OPT_ADAPT_AUTO_QP) || !ch->num_coded, ch->last_cplx,
			     s->uLcuWidth * s->uLcuHeight, p->uMaxCuSize, s->iSliceQP);
}

/* slice i of the picture: its rows and what goes by them */
static void fill_rows(struct channel *ch, AL_TEncRequest *req, int i)
{
	const AL_TEncChanParam *p = &ch->p;
	AL_TSliceParam *s = &req->tSlice;
	int start = i * s->uLcuHeight / p->uNumSlices, end = (i + 1) * s->uLcuHeight / p->uNumSlices;
	uint32_t info = req->tEncInfo.eEncOptions;

	s->bLastSlice = i == p->uNumSlices - 1;
	s->bLowLatInt = p->eEncOptions & AL_OPT_LOWLAT_INT;
	s->bLowLatSync = p->eEncOptions & AL_OPT_LOWLAT_SYNC;
	s->uUnkF6 = s->bLowLatSync ? 1 << ch->core0 : 0;
	s->bRefALongTermFlag = req->tRefInfo.bRefALongTermFlag;
	s->bRefBLongTermFlag = req->tRefInfo.bRefBLongTermFlag;
	s->bDependentSlice = info & AL_OPT_DEPENDENT_SLICES;
	s->uFirstLCU = s->uTileFirstLCU = start * s->uLcuWidth;
	s->uLastLCU = end * s->uLcuWidth - 1;
	s->uNumLCU = (end - start) * s->uLcuWidth;
	s->uTileHeight = end - start;
	if (s->eType != AL_SLICE_I) {
		const uint16_t *limit = ch->me_limit[s->eType];

		s->uMeRangeHrz = min((uint16_t)p->pMeRange[s->eType][0], limit[0]);
		s->uMeRangeVrt = min((uint16_t)p->pMeRange[s->eType][1], limit[1]);
		if (s->bCompressRec || s->bForceMvClip || is_avc(ch)) {
			s->uClipHrz = limit[0];
			s->uClipVrt = limit[1];
		}
	}
	s->uMeRangeHrz = max(s->uMeRangeHrz, MIN_ME_RANGE);
	s->uMeRangeVrt = max(s->uMeRangeVrt, MIN_ME_RANGE);
	s->bLoadScalingList = s->bScalingList && (info & AL_OPT_FORCE_LOAD || !ch->num_coded || !start);
	if (req->tPicInfo.uFlags & PICT_SKIPPED) {
		s->bSkip = true;
		s->bUseQpTable = s->bAutoQp = false;
		s->bSaoLuma = s->bSaoChroma = false;
		s->eGdrMode = 0;
	}
}

/* the core starts its rate control anew with the picture (bFirst, bInit), goes on or ends it */
void chan_fill_hw_rc(struct channel *ch, AL_TEncRequest *req, int i)
{
	const AL_TPictureInfo *pic = &req->tPicInfo;
	const AL_TRCParam *rc = &ch->p.tRCParam;
	int gop_length = ch->p.tGopParam.uGopLength;
	AL_TSliceParam *s = &req->tSlice;
	bool intra = pic->eType == AL_SLICE_I, last = i == ch->p.uNumSlices - 1;
	AL_THwRateCtrl *hw = &s->tHwRC;

	_Static_assert(sizeof(*hw) == sizeof(ch->hw_rc_param[0]), "two views of the same parameters");
	memcpy(hw, &ch->hw_rc_param[!intra], sizeof(*hw));
	hw->bUnk05 = true;
	hw->bUnk1c = pic->uFlags & AL_PICT_INFO_SCN_CHG || (gop_length > 5 && (intra || pic->iPOC < 3));
	if (req->tEncInfo.eEncOptions & AL_OPT_FORCE_LOAD) {
		hw->bFirst = hw->bInit = hw->bLast = true;
	} else {
		hw->bInit = !ch->scene_change && !i && (gop_length > 5 ? !hw->bUnk1c : ch->num_coded != 0);
		if (gop_length > 1) {
			hw->bFirst = true;
			hw->bLast = !intra && last;
		} else {
			hw->bFirst = !ch->num_coded && !i;
			hw->bLast = last;
		}
	}
	hw->uMinQP = rc->eRCMode != AL_RC_LOW_LATENCY && rc->pMaxPictureSize[pic->eType] ? s->iSliceQP
											 : rc->iMinQP[pic->eType];
	hw->uMaxQP = rc->iMaxQP[pic->eType];
}

/* ---------------------------------------------------------------- records */
static void put64(uint32_t *rec, int word, uint64_t v)
{
	rec[word] = v;
	rec[word + 1] = v >> 32;
}

static void put_ref(uint32_t *rec, int word, const AL_TFrmBufAddrs *a)
{
	put64(rec, word, a->pY);
	put64(rec, word + 2, a->pUV);
	put64(rec, word + 4, a->pV);
	put64(rec, word + 6, a->pMap_Y);
}

static void put_addresses(const struct channel *ch, const AL_TEncRequest *req, uint32_t *rec, int slice)
{
	const AL_TPicBufAddrs *a = &req->tAddrs;
	const AL_TFrmBufInfo *info = &a->tRecInfo;
	const AL_TSliceParam *s = &req->tSlice;
	const struct ref_mngr *m = &ch->ref;
	uint32_t pitch = info->uPitch & 0x3ffff;

	put64(rec, 0x28, a->tSrc.pSrc_Y);
	put64(rec, 0x2a, a->tSrc.pSrc_U);
	put64(rec, 0x2c, a->tSrc.pSrc_V);
	rec[0x34] = (rec[0x34] & 0xfffc0000) | (a->tSrc.uPitch & 0x3ffff);
	rec[0x35] = (rec[0x35] & 0xfffc0000) | (a->tSrc.uPitch & 0x3ffff);
	rec[0x36] = (rec[0x36] & 0xffffff08) | (a->tSrc.uSrcFmt & 3) << 1 | ((a->tSrc.uBitDepth - 8) & 15) << 4;
	put_ref(rec, 0x42, &a->tRef[0]);
	put_ref(rec, 0x4e, &a->tRef[1]);
	if (!s->bNoRec)
		put_ref(rec, 0x70, &a->tRec);
	rec[0x6c] = m->ref_y;
	rec[0x6d] = m->ref_c;
	rec[0x7c] = m->rec_y;
	rec[0x7d] = m->rec_c;
	rec[0x6e] = rec[0x7e] = m->ring_y;
	rec[0x6f] = rec[0x7f] = m->ring_c;
	rec[0x80] = (rec[0x80] & 0xf00c0000) | pitch | info->uMapPitch << 20;
	rec[0x81] = (rec[0x81] & 0xf00c0000) | pitch | info->uMapPitch << 20;
	rec[0x82] = (rec[0x82] & 0xffff08ff) | (info->uFmt & 7) << 8 | ((info->uBitDepth - 8) & 15) << 12;
	put64(rec, 0x90, a->pCompMap);
	put64(rec, 0x92, a->pCompData);
	put64(rec, 0x9a, a->tSrc.pEP2);
	put64(rec, 0x9c, a->pEP1);
	put64(rec, 0x9e, a->pColocMV ? a->pColocMV + MV_HEADER : 0);
	put64(rec, 0xa0, a->pMV + MV_HEADER);
	put64(rec, 0xa4, s->bWpp ? a->pWPP + GetWPPOrSliceSizeOffset(slice_view(ch), s, 0, slice) : 0);
	put64(rec, 0xb6, a->pEP3);
}

/* The rest of a record belongs to the core or to nobody. */
static void copy_record(uint32_t *out, const uint32_t *in, bool avc)
{
	static const struct {
		uint8_t first, num;
	} parts[] = {
		{ 0x00, 7 }, { 0x08, 6 }, { 0x18, 6 }, { 0x20, 6 }, { 0x28, 0x13 }, { 0x40, 1 }, { 0x42, 0x18 },
		{ 0x6c, 4 }, { 0x70, 12 }, { 0x7c, 4 }, { 0x80, 3 }, { 0x88, 6 }, { 0x90, 5 }, { 0x98, 14 },
		{ 0xb0, 8 }, { 0xc0, 1 }, { 0xec, 2 },
	};
	const int enc2 = AVPU_ENC2_OFFSET / 4;
	int i;

	for (i = 0; i < (int)(sizeof(parts) / sizeof(parts[0])); i++)
		Rtos_Memcpy(out + parts[i].first, in + parts[i].first, parts[i].num * 4);
	if (avc)
		Rtos_Memcpy(out + enc2, in + enc2, 15 * 4);
}

void chan_write_records(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TEncChanParam *p = &ch->p;
	AL_TStreamInfo *stream = &req->tStreams[0];
	AL_TSliceParam *s = &req->tSlice;
	uint32_t inter_offset = 0, rec[AVPU_CMD_WORDS];
	int i;

	for (i = 0; i < p->uNumSlices; i++) {
		int size;

		/* every slice may take the room of its samples */
		if (i)
			stream->iOffset += GetPCMSize(s->uNumLCU, p->uMaxCuSize, s->eChromaMode, s->uBitDepthLuma, false);
		fill_rows(ch, req, i);
		stream->iOffset = (stream->iOffset + 63) & ~31;
		s->uSliceHdrBits = is_avc(ch) ? GenerateAvcSliceHeader(slice_view(ch), req, s, &req->tAddrs,
								       stream->iOffset, true) : 0;
		if (s->bHwRateCtrl)
			chan_fill_hw_rc(ch, req, i);
		size = min(stream->iMaxSize - stream->iOffset,
			   GetPCMSize(s->uNumLCU, p->uMaxCuSize, s->eChromaMode, s->uBitDepthLuma, false)) & ~31;
		assert(size >= 0);

		memcpy(rec, ch->template, sizeof(rec));
		put_addresses(ch, req, rec, i);
		put64(rec, 0x88, stream->pPhys);
		rec[0x8b] = stream->iMaxSize;
		rec[0x8c] = stream->iOffset;
		rec[0x8d] = size;
		rec[0x94] = inter_offset;
		SliceParamToCmdRegsEnc1(s, rec, &req->tAddrs);
		if (is_avc(ch)) {
			SliceParamToCmdRegsEnc2(s, rec);
			inter_offset += AL_GetCompDataSize(s->uNumLCU, p->uMaxCuSize, ch->ref.bitdepth, s->eChromaMode,
							   true);
		}
		copy_record(req->pCmd[0] + i * AVPU_CMD_WORDS, rec, is_avc(ch));
	}
}

/* ---------------------------------------------------------------- JPEG */
static const uint8_t zigzag[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21,
	28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61,
	54, 47, 55, 62, 63,
};

/* T.81: tables of the header in zigzag order; behind them the core wants the reciprocals, in natural order */
static void fill_quant_tables(const AL_TEncChanParam *p, uint8_t *ep1, int quality, int num)
{
	uint16_t *reciprocal = (uint16_t *)(ep1 + num * 64);
	int scale = quality < 50 ? 5000 / max(quality, 1) : 200 - 2 * quality;
	int t, i;

	for (t = 0; t < num; t++) {
		for (i = 0; i < 64; i++) {
			int v = (p->uQuantTable[t][zigzag[i]] * (scale & 0xffff) + 50) / 100;

			v = min(max(v, 1), 255);
			ep1[t * 64 + i] = v;
			reciprocal[t * 64 + zigzag[i]] = (v / 2 + 0x10000) / v - 1;
		}
	}
}

void chan_jpeg_regs(struct channel *ch, AL_TEncRequest *req)
{
	const AL_TEncChanParam *p = &ch->p;
	const AL_TPicBufAddrs *a = &req->tAddrs;
	uint32_t *regs = req->pCmd[0];
	AL_TJpegParam jp = {
		.bUnk00 = true,
		.LossLess = p->eProfile == PROFILE_JPEG_LOSSLESS,
		.RestartInterval = p->RestartInterval,
		.AspectRatioUnit = p->AspectRatioUnit,
		.eChromaMode = AL_GET_CHROMA_MODE(p->ePicFormat),
		.uUnk0c = max(AL_GET_BITDEPTH_LUMA(p->ePicFormat), AL_GET_BITDEPTH_CHROMA(p->ePicFormat)),
		.uWidth = p->uEncWidth,
		.uHeight = p->uEncHeight,
		.X_Density = p->X_Density,
		.Y_Density = p->Y_Density,
		.uPitch = a->tSrc.uPitch,
		.eSrcMode = p->eSrcMode,
	};
	int quality = hook_jpeg_quality(req->tEncInfo.SrcHandle);
	int16_t qp = 0;

	assert(jp.eChromaMode <= AL_CHROMA_4_2_2);
	jp.uNumComp = jp.eChromaMode ? 3 : 1;
	Rtos_GetMutex(ch->rc.mutex);
	rc_call(&ch->rc)->ChoosePictureQP(rc_self(&ch->rc), &req->tPicInfo, &qp);
	Rtos_ReleaseMutex(ch->rc.mutex);
	if (!jp.LossLess)
		fill_quant_tables(p, a->pEP1_v, quality > 0 ? quality : qp, jp.eChromaMode ? 2 : 1);

	Rtos_Memset(regs, 0, AVPU_CMD_SIZE);
	JpegParamToCtrlRegs(&jp, regs);
	put64(regs, 0x06, a->pEP1);
	put64(regs, 0x08, a->pStream->pPhys);
	regs[0x0a] = a->pStream->iMaxSize;
	regs[0x0b] = a->pStream->iOffset;
	regs[0x0c] = a->pStream->iMaxSize - a->pStream->iOffset;
	regs[0x0f] = (regs[0x0f] & ~7u) | (a->tSrc.uSrcFmt & 3) << 1;
	put64(regs, 0x10, a->tSrc.pSrc_Y);
	put64(regs, 0x12, a->tSrc.pSrc_U);
}
#endif
