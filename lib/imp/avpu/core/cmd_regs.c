// SPDX-License-Identifier: MIT
/*
 * Slice parameters <-> command record, status of the core.  Fields: avpu_cmd.h.
 * T41: its converters are in cmd_regs_t41.c, only the sums of status are here.
 *
 * SPDX-License-Identifier: MIT
 */
#include <assert.h>
#include <string.h>
#include "avpu_cmd.h"
#include "enc_core.h"

void InitSliceStatus(AL_TEncSliceStatus *st)
{
	st->bLcuOverflow = st->bBufOverflow = st->bIntermOverflow = false;
	/* the caller sets iSliceQP; the JPEG word is not touched */
	memset(&st->uNumLCUs, 0, offsetof(AL_TEncSliceStatus, iSliceQP) - offsetof(AL_TEncSliceStatus, uNumLCUs));
	memset(&st->iMaxQP, 0, offsetof(AL_TEncSliceStatus, uJpegStatus) - offsetof(AL_TEncSliceStatus, iMaxQP));
	st->iMinQP = 0x7fff;
}

void MergeEncodingStatus(AL_TEncSliceStatus *sum, const AL_TEncSliceStatus *st)
{
	int i;

	sum->uUnk10 += st->uUnk10;
	sum->uUnk14 += st->uUnk14;
	sum->uUnk18 += st->uUnk18;
	sum->uNumIntra += st->uNumIntra;
	sum->uNumSkip += st->uNumSkip;
	sum->uNumCU8x8 += st->uNumCU8x8;
	sum->uNumCU16x16 += st->uNumCU16x16;
	sum->uNumCU32x32 += st->uNumCU32x32;
	sum->uNumCU64x64 += st->uNumCU64x64;
	sum->uSumCplx += st->uSumCplx;
	sum->iSumQP += st->iSumQP;
	if (st->iMinQP < sum->iMinQP)
		sum->iMinQP = st->iMinQP;
	if (st->iMaxQP > sum->iMaxQP)
		sum->iMaxQP = st->iMaxQP;
	sum->iUnk42 += st->iUnk42;
#if ENC_T40
	sum->uUnk44 += st->uUnk44;
	sum->uUnk48[0] += st->uUnk48[0];
	sum->uUnk48[1] = st->uUnk48[1];
	for (i = 0; i < 6; i++)
		sum->uUnk50[i] += st->uUnk50[i];
	sum->uUnk78[0] += st->uUnk78[0];
	sum->uUnk78[1] += st->uUnk78[1];
#else
	for (i = 0; i < 7; i++)
		sum->uUnk44[i] += st->uUnk44[i];
#endif
	sum->uUnk60 += st->uUnk60;
	sum->uUnk68 += st->uUnk68;
	sum->bIntermOverflow |= st->bIntermOverflow;
}

void MergeEntropyStatus(AL_TEncSliceStatus *sum, const AL_TEncSliceStatus *st)
{
	sum->uNumLCUs += st->uNumLCUs;
	sum->uNumBytes += st->uNumBytes;
	sum->uNumBins += st->uNumBins;
	sum->bLcuOverflow |= st->bLcuOverflow;
	sum->bBufOverflow |= st->bBufOverflow;
	sum->bIntermOverflow |= st->bIntermOverflow;
}

#if !ENC_T41
void SliceParamToCmdRegsEnc1(const AL_TSliceParam *sp, uint32_t *r, const AL_TPicBufAddrs *addr CORE_KIND_ARG)
{
	unsigned w;

	assert(sp && r);
	w = sp->uLcuWidth;
	assert(w);

	cmd_set(r, CMD_R0_0, 1);
	cmd_set(r, CMD_R0_4, 1);
	cmd_set(r, CMD_LOG2_MIN_TU, sp->uMinTuSize - 2);
	cmd_set(r, CMD_LOG2_MAX_TU, sp->uMaxTuSize - 2);
	cmd_set(r, CMD_LOG2_MIN_CU, sp->uMinCuSize - 4);
	cmd_set(r, CMD_LOG2_MAX_CU, sp->uMaxCuSize - 4);
	cmd_set(r, CMD_CODEC, sp->eCodec);
	cmd_set(r, CMD_LAST, sp->bLastSlice);

	cmd_set(r, CMD_WIDTH8, sp->uPicWidth - 1);
	cmd_set(r, CMD_HEIGHT8, sp->uPicHeight - 1);
	cmd_set(r, CMD_LUMA_DEPTH4, sp->uBitDepthLuma);
	cmd_set(r, CMD_CHROMA_DEPTH4, sp->uBitDepthChroma);

	cmd_set(r, CMD_QP_DELTA_DEPTH, sp->uCuQpDeltaDepth);
	cmd_set(r, CMD_SRC_COMPRESSED, sp->eSrcMode);
	cmd_set(r, CMD_MAX_MERGE, sp->uMaxNumMergeCand);
	cmd_set(r, CMD_CABAC_INIT, sp->uCabacInitIdc);
	cmd_set(r, CMD_CABAC, sp->eEntropyMode);
	cmd_set(r, CMD_ONE_PASS, sp->bEntropyInCore);
	cmd_set(r, CMD_R2_13, 1);
	cmd_set(r, CMD_GMV, sp->bGMV);
	cmd_set(r, CMD_REC_COMPRESSED, sp->bCompressRec);
	cmd_set(r, CMD_LUMA_DEPTH, sp->uBitDepthLuma);
	cmd_set(r, CMD_CHROMA_DEPTH, sp->uBitDepthChroma);
	cmd_set(r, CMD_CHROMA_MODE, sp->eChromaMode);
	cmd_set(r, CMD_COL_FROM_L0, sp->eCodec == AVPU_CODEC_3 ? sp->bUnk2a : sp->uColocatedFromL0);
	cmd_set(r, CMD_DISABLE_INTRA, sp->bDisableIntra);
	cmd_set(r, CMD_R2_27, sp->bUnk22);
	cmd_set(r, CMD_TEMPORAL_MVP, sp->bUnk23);
	cmd_set(r, CMD_TRANSFO_SKIP, sp->bTransfoSkip);

	cmd_set(r, CMD_CB_SLICE_OFFSET, sp->iCbSliceQpOffset);
	cmd_set(r, CMD_CR_SLICE_OFFSET, sp->iCrSliceQpOffset);
	cmd_set(r, CMD_HIGH_FREQ, sp->bHighFreq);
	cmd_set(r, CMD_QP, sp->iSliceQP);
	cmd_set(r, CMD_RDO_COST_MODE, sp->bRdoCostMode);
	cmd_set(r, CMD_WPP, sp->bWpp);
	cmd_set(r, CMD_TILE, sp->bTile);
	cmd_set(r, CMD_SLICE_TYPE, sp->eType);
	cmd_set(r, CMD_PLAIN, sp->bSkip);
	cmd_set(r, CMD_DEPENDENT, sp->bDependentSlice);

	cmd_set(r, CMD_TC_OFFSET, sp->iTcOffset);
	cmd_set(r, CMD_BETA_OFFSET, sp->iBetaOffset);
	cmd_set(r, CMD_LF_DISABLE, sp->bDisableLF);
	cmd_set(r, CMD_LF_X_SLICE, sp->bLFXSlice);
	cmd_set(r, CMD_CORE, sp->uCoreId);

	cmd_set(r, CMD_FIRST_X, sp->uFirstLCU % w);
	cmd_set(r, CMD_FIRST_Y, sp->uFirstLCU / w);
	cmd_set(r, CMD_REF_A_LT, sp->bRefAIsLT);
	cmd_set(r, CMD_REF_B_LT, sp->bRefBIsLT);
	cmd_set(r, CMD_NUM_REF_L1, sp->uNumRefIdxL1Minus1);
	cmd_set(r, CMD_NUM_REF_L0, sp->uNumRefIdxL0Minus1);
	cmd_set(r, CMD_LAST_X, sp->uLastLCU % w);
	cmd_set(r, CMD_LAST_Y, sp->uLastLCU / w);
	cmd_set(r, CMD_REF_A_USED, sp->bRefAValid);
	cmd_set(r, CMD_REF_B_USED, sp->bRefBValid);
	cmd_set(r, CMD_REF_A_LT2, sp->bRefALongTermFlag);
	cmd_set(r, CMD_REF_B_LT2, sp->bRefBLongTermFlag);
	cmd_set(r, CMD_REF_A_IDX, sp->uRefAIdx);
	cmd_set(r, CMD_REF_B_IDX, sp->uRefBIdx);

	cmd_set(r, CMD_SLICE_COLS, sp->uTileWidth - 1);
	cmd_set(r, CMD_SLICE_ROWS, sp->uTileHeight - 1);
	cmd_set(r, CMD_TILE_LEFT, sp->bTileLeft);
	cmd_set(r, CMD_TILE_TOP_LEFT, sp->bTileTopLeft);
	cmd_set(r, CMD_TILE_TOP_RIGHT, sp->bTileTopRight);
	cmd_set(r, CMD_TILE_TOP, sp->bTileTop);
	cmd_set(r, CMD_TILE_RIGHT, sp->bTileRight);
	cmd_set(r, CMD_LF_X_TILE, sp->bLFXTile);

	cmd_set(r, CMD_ENTRY_X, sp->uTileFirstLCU % w);
	cmd_set(r, CMD_ENTRY_Y, sp->uTileFirstLCU / w);
	cmd_set(r, CMD_ME_RANGE_X, (sp->uMeRangeHrz >> 3) - 1);
	cmd_set(r, CMD_ME_RANGE_Y, (sp->uMeRangeVrt >> 3) - 1);
	cmd_set(r, CMD_FIX_PREDICTOR, sp->bFixPredictor);

	cmd_set(r, CMD_CB_PIC_OFFSET, sp->iCbPicQpOffset);
	cmd_set(r, CMD_CR_PIC_OFFSET, sp->iCrPicQpOffset);
	if (sp->eCodec == AL_CODEC_AVC) {
		cmd_set(r, CMD_COL_MODE, sp->bColocRef0InL0);
		cmd_set(r, CMD_COL_REF_A_LT, sp->bColocRefIsLT[0]);
		cmd_set(r, CMD_COL_REF_B_LT, sp->bColocRefIsLT[1]);
	} else if (sp->eCodec == AL_CODEC_HEVC) {
		cmd_set(r, CMD_COL_MODE, sp->bNoBackwardPred);
		cmd_set(r, CMD_COL_REF_A_LT, sp->bUnk65);
	}
	cmd_set(r, CMD_HWRC, sp->bHwRateCtrl);
	cmd_set(r, CMD_R9_17, sp->bUnk64);
	cmd_set(r, CMD_CONST_INTRA, sp->bConstIntraPred);
	cmd_set(r, CMD_R9_20, sp->bUseQpTable);
	cmd_set(r, CMD_NO_REC, sp->bNoRec);
	cmd_set(r, CMD_NO_MV, sp->bNoMvOut);
	cmd_set(r, CMD_QP_TABLE_REL, sp->bQpTabRelative);
	cmd_set(r, CMD_QP_TABLE, sp->bUnk6c);
	cmd_set(r, CMD_AUTO_QP, sp->bAutoQp);
	cmd_set(r, CMD_AUTO_QP_LOAD, sp->bAutoQpStat);
	cmd_set(r, CMD_CUSTOM_LDA, sp->bCustomLda);
	cmd_set(r, CMD_LDA_LOAD, sp->bLoadLda);
	cmd_set(r, CMD_SCALING_LIST, sp->bScalingList);
	cmd_set(r, CMD_SCL_LOAD, sp->bLoadScalingList);

	cmd_set(r, CMD_MAX_LCU_BITS, sp->uMaxLcuBits);
#if ENC_T40
	cmd_set(r, CMD_R10_16, sp->uUnk7a);
#endif
	cmd_set(r, CMD_TILE_X, sp->uTileFirstCol);
	cmd_set(r, CMD_TILE_COLS, sp->uTileNumCol - 1);
	cmd_set(r, CMD_NUM_CORE, sp->uNumCore - 1);
	cmd_set(r, CMD_CORE_BEFORE, sp->bWppLeft);
	cmd_set(r, CMD_CORE_AFTER, sp->bWppRight);

	cmd_set(r, CMD_POC, sp->iPOC);
	cmd_set(r, CMD_REF_A_POC, sp->iRefAPOC);
	cmd_set(r, CMD_REF_B_POC, sp->iRefBPOC);
	cmd_set(r, CMD_COL_POC, sp->iColocPOC);
	cmd_set(r, CMD_COL_REF_A_POC, sp->iColocRefPOC[0]);
	cmd_set(r, CMD_COL_REF_B_POC, sp->iColocRefPOC[1]);
	cmd_set(r, CMD_CLIP_X, (sp->uClipHrz >> 6) - 1);
	cmd_set(r, CMD_CLIP_Y, (sp->uClipVrt >> 3) - 1);
	cmd_set(r, CMD_CLIP_MV, sp->bForceMvClip);
#if ENC_T40
	cmd_set(r, CMD_R18_24, sp->uUnkAe - 1);
	cmd_set(r, CMD_R18_31, sp->bUnkAc);
	if (kind == AVPU_KIND_WORD19) {
		cmd_set(r, CMD_R19_0, sp->uUnkB0);
		cmd_set(r, CMD_R19_8, 0);
		cmd_set(r, CMD_COL64_FIRST, sp->uFirstCol64);
		cmd_set(r, CMD_COL64_LAST, sp->uLastCol64);
	}
#endif

	if (sp->bHwRateCtrl) {
		const AL_THwRateCtrl *rc = &sp->tHwRC;

		cmd_set(r, CMD_RC_ROWS, rc->uUnitDiv - 1);
		cmd_set(r, CMD_RC_COLS, rc->uUnitRows - 1);
		cmd_set(r, CMD_RC_R5, rc->bUnk05);
		cmd_set(r, CMD_RC_R4, rc->bUnk04);
		cmd_set(r, CMD_RC_R3, rc->bUnk03);
		cmd_set(r, CMD_RC_STORE, rc->bLast);
		cmd_set(r, CMD_RC_LOAD, rc->bInit);
		cmd_set(r, CMD_RC_FIRST, rc->bFirst);
		cmd_set(r, CMD_RC_TARGET, rc->uUnitTarget);
		cmd_set(r, CMD_RC_CORE, rc->uCoreId);
		cmd_set(r, CMD_RC_LEFT_CORE, rc->uUnk34);
		cmd_set(r, CMD_RC_RIGHT_CORE, rc->bUnk35);
		cmd_set(r, CMD_RC_MAX_BITS, rc->uTargetBits);
		cmd_set(r, CMD_RC_LEVEL, (rc->uLevel >> 15) - 1);
		cmd_set(r, CMD_RC_MIN_QP, rc->uMinQP);
		cmd_set(r, CMD_RC_MAX_QP, rc->uMaxQP);
		cmd_set(r, CMD_RC_START_QP, rc->uInitQP);
		cmd_set(r, CMD_RC_MIN_START_QP, rc->uUnk1a);
		cmd_set(r, CMD_RC_STEP, rc->uUnk20 >> 3);
		cmd_set(r, CMD_RC_R24_20, rc->uUnk24);
		cmd_set(r, CMD_RC_R1D, rc->bUnk1d);
		cmd_set(r, CMD_RC_SCENE, rc->bUnk1c);
	}

	cmd_set(r, CMD_SLICE_SIZE, sp->uSliceSize);
	cmd_set(r, CMD_SLICE_MARGIN, sp->uSliceSizeUnk);
	cmd_set(r, CMD_GDR_POS, sp->uGdrPos);
	cmd_set(r, CMD_GDR_MODE, sp->eGdrMode);

	cmd_set(r, CMD_GMV_A_X, sp->iGMV[0][0]);
	cmd_set(r, CMD_GMV_A_Y, sp->iGMV[0][1]);
	cmd_set(r, CMD_GMV_B_X, sp->iGMV[1][0]);
	cmd_set(r, CMD_GMV_B_Y, sp->iGMV[1][1]);

	cmd_set(r, CMD_SRC_MAP_Y, addr->tSrc.pMap_Y);
	cmd_set(r, CMD_SRC_MAP_C, addr->tSrc.pMap_UV);
	cmd_set(r, CMD_REC_MAP_C, addr->pRecMap_UV);
	cmd_set(r, CMD_REF_A_MAP_C, addr->tRef[0].pMap_UV);
	cmd_set(r, CMD_REF_B_MAP_C, addr->tRef[1].pMap_UV);
	cmd_set(r, CMD_SRD_THRESHOLD, sp->uSRDThreshold);
	cmd_set(r, CMD_SRD, sp->bSRD);
	cmd_set(r, CMD_SRD_ADDR, addr->uSkipPict[0]);
}

void SliceParamToCmdRegsEnc2(const AL_TSliceParam *sp, uint32_t *r)
{
	assert(sp && r);
	assert(sp->uLcuWidth);

	cmd_set(r, CMD2_MAX_LCU_BITS, sp->uMaxLcuBits);
	cmd_set(r, CMD2_HEADER_SIZE, sp->uSliceHdrBits);
	cmd_set(r, CMD2_LUMA_DEPTH, sp->uBitDepthLuma);
	cmd_set(r, CMD2_CHROMA_DEPTH, sp->uBitDepthChroma);

	cmd_set(r, CMD2_TRANSFO_8X8, sp->uMaxTuSize >= 3);
	cmd_set(r, CMD2_R28_2, sp->uUnkF6);
	cmd_set(r, CMD2_CONST_INTRA, sp->bConstIntraPred);
	cmd_set(r, CMD2_NUM_CORE, sp->uNumCore - 1);
	cmd_set(r, CMD2_CABAC_INIT, sp->uCabacInitIdc);
	cmd_set(r, CMD2_CABAC, sp->eEntropyMode);
	cmd_set(r, CMD2_ONE_PASS, sp->bEntropyInCore);
	cmd_set(r, CMD2_QP, sp->iSliceQP);
	cmd_set(r, CMD2_CHROMA_MODE, sp->eChromaMode);
	cmd_set(r, CMD2_SLICE_TYPE, sp->eType);

	cmd_set(r, CMD2_FIRST_Y, sp->uFirstLCU / sp->uLcuWidth);
	cmd_set(r, CMD2_WIDTH, ((sp->uPicWidth + 1) >> 1) - 1);
	cmd_set(r, CMD2_NUM_REF_L1, sp->uNumRefIdxL1Minus1);
	cmd_set(r, CMD2_NUM_REF_L0, sp->uNumRefIdxL0Minus1);
	cmd_set(r, CMD2_NUM_LCU, sp->uNumLCU - 1);
	cmd_set(r, CMD2_TAIL_BITS, sp->uUnkF8);
	cmd_set(r, CMD2_TAIL, sp->uUnk100);
}

AL_TDimension GetPicDimFromCmdRegsEnc1(const uint32_t *r)
{
	return (AL_TDimension){ cmd_get(r, CMD_WIDTH8) + 1, cmd_get(r, CMD_HEIGHT8) + 1 };
}

static void get_hwrc(const uint32_t *r, AL_TSliceParam *sp)
{
	AL_THwRateCtrl *rc = &sp->tHwRC;

	rc->bFirst = cmd_get(r, CMD_RC_FIRST);
	rc->bInit = cmd_get(r, CMD_RC_LOAD);
	rc->bLast = cmd_get(r, CMD_RC_STORE);
	rc->bUnk03 = cmd_get(r, CMD_RC_R3);
	rc->bUnk04 = cmd_get(r, CMD_RC_R4);
	rc->bUnk05 = cmd_get(r, CMD_RC_R5);
	rc->uLevel = (cmd_get(r, CMD_RC_LEVEL) + 1) << 15;
	rc->uTargetBits = cmd_get(r, CMD_RC_MAX_BITS);
	rc->uUnitTarget = cmd_get(r, CMD_RC_TARGET);
	rc->uUnitRows = cmd_get(r, CMD_RC_COLS) + 1;
	rc->uUnitDiv = cmd_get(r, CMD_RC_ROWS) + 1;
	rc->uMinQP = cmd_get(r, CMD_RC_MIN_QP);
	rc->uMaxQP = cmd_get(r, CMD_RC_MAX_QP);
	rc->uUnk1a = cmd_get(r, CMD_RC_MIN_START_QP);
	rc->uInitQP = cmd_get(r, CMD_RC_START_QP);
	rc->bUnk1c = cmd_get(r, CMD_RC_SCENE);
	rc->bUnk1d = cmd_get(r, CMD_RC_R1D);
	rc->uUnk20 = cmd_get(r, CMD_RC_STEP) << 3;
	rc->uUnk24 = cmd_get(r, CMD_RC_R24_20);
	rc->uUnk26 = cmd_get(r, CMD_RC_R20_16);
	rc->uUnk28 = rc->uUnitDiv * cmd_get(r, CMD_ENTRY_Y) |		/* first and last unit of this core, 16 bits each */
		(rc->uUnitDiv * (cmd_get(r, CMD_LAST_Y) + 1) - 1) << 16;
	rc->uNumUnits = rc->uUnitDiv * sp->uLcuHeight;	/* as the original has it */
	rc->uUnk30 = (sp->uLastLCU - sp->uFirstLCU) / rc->uUnitRows * rc->uUnitTarget;
	rc->uUnk34 = cmd_get(r, CMD_RC_LEFT_CORE);
	rc->bUnk35 = cmd_get(r, CMD_RC_RIGHT_CORE);
	rc->uCoreId = cmd_get(r, CMD_RC_CORE);
}

void CmdRegsEnc1ToSliceParam(const uint32_t *r, AL_TSliceParam *sp CORE_KIND_ARG)
{
	AL_TDimension dim = GetPicDimFromCmdRegsEnc1(r);
	unsigned lcu, w;

	sp->uMinTuSize = cmd_get(r, CMD_LOG2_MIN_TU) + 2;
	sp->uMaxTuSize = cmd_get(r, CMD_LOG2_MAX_TU) + 2;
	sp->uMinCuSize = cmd_gets(r, CMD_LOG2_MIN_CU) + 4;
	sp->uMaxCuSize = cmd_gets(r, CMD_LOG2_MAX_CU) + 4;
	sp->eCodec = cmd_get(r, CMD_CODEC);
	sp->bLastSlice = cmd_get(r, CMD_LAST);
	if (sp->eCodec == AL_CODEC_AVC)
		sp->uUnkF7 = sp->uMaxTuSize == 3;

	lcu = 1 << sp->uMaxCuSize;
	sp->uPicWidth = dim.iWidth;
	sp->uPicHeight = dim.iHeight;
	sp->uLcuWidth = w = (dim.iWidth * 8 + lcu - 1) >> sp->uMaxCuSize;
	sp->uLcuHeight = (dim.iHeight * 8 + lcu - 1) >> sp->uMaxCuSize;

	sp->uCuQpDeltaDepth = cmd_get(r, CMD_QP_DELTA_DEPTH);
	sp->eSrcMode = (sp->eSrcMode & ~1) | cmd_get(r, CMD_SRC_COMPRESSED);
	sp->uMaxNumMergeCand = cmd_get(r, CMD_MAX_MERGE);
	sp->uCabacInitIdc = cmd_get(r, CMD_CABAC_INIT);
	sp->eEntropyMode = cmd_get(r, CMD_CABAC);
	sp->bEntropyInCore = cmd_get(r, CMD_ONE_PASS);
	sp->bGMV = cmd_get(r, CMD_GMV);
	sp->bCompressRec = cmd_get(r, CMD_REC_COMPRESSED);
	sp->uBitDepthLuma = cmd_get(r, CMD_LUMA_DEPTH) + 8;
	sp->uBitDepthChroma = cmd_get(r, CMD_CHROMA_DEPTH) + 8;
	sp->uUnk10c = sp->uBitDepthLuma > sp->uBitDepthChroma ? sp->uBitDepthLuma : sp->uBitDepthChroma;
	sp->eChromaMode = cmd_get(r, CMD_CHROMA_MODE);
	if (sp->eCodec == AVPU_CODEC_3)
		sp->bUnk2a = cmd_get(r, CMD_COL_FROM_L0);
	else
		sp->uColocatedFromL0 = cmd_get(r, CMD_COL_FROM_L0);
	sp->bDisableIntra = cmd_get(r, CMD_DISABLE_INTRA);
	sp->bUnk22 = cmd_get(r, CMD_R2_27);
	sp->bUnk23 = cmd_get(r, CMD_TEMPORAL_MVP);
	sp->bTransfoSkip = cmd_get(r, CMD_TRANSFO_SKIP);

	sp->iCbSliceQpOffset = cmd_gets(r, CMD_CB_SLICE_OFFSET);
	sp->iCrSliceQpOffset = cmd_gets(r, CMD_CR_SLICE_OFFSET);
	sp->iSliceQP = cmd_get(r, CMD_QP);
	sp->bRdoCostMode = cmd_get(r, CMD_RDO_COST_MODE);
	sp->bWpp = cmd_get(r, CMD_WPP);
	sp->bTile = cmd_get(r, CMD_TILE);
	sp->eType = cmd_get(r, CMD_SLICE_TYPE);
	sp->bSkip = cmd_get(r, CMD_PLAIN);
	sp->bDependentSlice = cmd_get(r, CMD_DEPENDENT);
	sp->iTcOffset = cmd_gets(r, CMD_TC_OFFSET);
	sp->iBetaOffset = cmd_gets(r, CMD_BETA_OFFSET);
	sp->bDisableLF = cmd_get(r, CMD_LF_DISABLE);
	sp->bLFXSlice = cmd_get(r, CMD_LF_X_SLICE);

	sp->uFirstLCU = cmd_get(r, CMD_FIRST_Y) * w + cmd_get(r, CMD_FIRST_X);
	sp->uLastLCU = cmd_get(r, CMD_LAST_Y) * w + cmd_get(r, CMD_LAST_X);
	sp->uTileFirstLCU = cmd_get(r, CMD_ENTRY_Y) * w + cmd_get(r, CMD_ENTRY_X);
	sp->bRefAIsLT = cmd_get(r, CMD_REF_A_LT);
	sp->bRefBIsLT = cmd_get(r, CMD_REF_B_LT);
	sp->uNumRefIdxL1Minus1 = cmd_get(r, CMD_NUM_REF_L1);
	sp->uNumRefIdxL0Minus1 = cmd_get(r, CMD_NUM_REF_L0);
	sp->bRefALongTermFlag = cmd_get(r, CMD_REF_A_LT2);
	sp->bRefBLongTermFlag = cmd_get(r, CMD_REF_B_LT2);
	sp->uRefAIdx = cmd_get(r, CMD_REF_A_IDX);
	sp->uRefBIdx = cmd_get(r, CMD_REF_B_IDX);
	sp->uTileWidth = cmd_get(r, CMD_SLICE_COLS) + 1;
	sp->uTileHeight = cmd_get(r, CMD_SLICE_ROWS) + 1;
	sp->bTileLeft = cmd_get(r, CMD_TILE_LEFT);
	sp->bTileTopLeft = cmd_get(r, CMD_TILE_TOP_LEFT);
	sp->bTileTopRight = cmd_get(r, CMD_TILE_TOP_RIGHT);
	sp->bTileTop = cmd_get(r, CMD_TILE_TOP);
	sp->bTileRight = cmd_get(r, CMD_TILE_RIGHT);
	sp->bLFXTile = cmd_get(r, CMD_LF_X_TILE);
	sp->uMeRangeHrz = (cmd_get(r, CMD_ME_RANGE_X) + 1) * 8;
	sp->uMeRangeVrt = (cmd_get(r, CMD_ME_RANGE_Y) + 1) * 8;
	sp->bFixPredictor = cmd_get(r, CMD_FIX_PREDICTOR);

	sp->iCbPicQpOffset = cmd_gets(r, CMD_CB_PIC_OFFSET);
	sp->iCrPicQpOffset = cmd_gets(r, CMD_CR_PIC_OFFSET);
	if (sp->eCodec == AL_CODEC_AVC) {
		sp->bColocRef0InL0 = cmd_get(r, CMD_COL_MODE);
		sp->bColocRefIsLT[0] = cmd_get(r, CMD_COL_REF_A_LT);
		sp->bColocRefIsLT[1] = cmd_get(r, CMD_COL_REF_B_LT);
	} else if (sp->eCodec == AL_CODEC_HEVC) {
		sp->bNoBackwardPred = cmd_get(r, CMD_COL_MODE);
		sp->bUnk65 = cmd_get(r, CMD_COL_REF_A_LT);
	}
	sp->bHwRateCtrl = cmd_get(r, CMD_HWRC);
	sp->bUnk64 = cmd_get(r, CMD_R9_17);
	sp->bConstIntraPred = cmd_get(r, CMD_CONST_INTRA);
	sp->bUseQpTable = cmd_get(r, CMD_R9_20);
	sp->bNoRec = cmd_get(r, CMD_NO_REC);
	sp->bNoMvOut = cmd_get(r, CMD_NO_MV);
	sp->bQpTabRelative = cmd_get(r, CMD_QP_TABLE_REL);
	sp->bUnk6c = cmd_get(r, CMD_QP_TABLE);
	sp->bAutoQp = cmd_get(r, CMD_AUTO_QP);
	sp->bAutoQpStat = cmd_get(r, CMD_AUTO_QP_LOAD);
	sp->bCustomLda = cmd_get(r, CMD_CUSTOM_LDA);
	sp->bLoadLda = cmd_get(r, CMD_LDA_LOAD);
	sp->bScalingList = cmd_get(r, CMD_SCALING_LIST);
	sp->bLoadScalingList = cmd_get(r, CMD_SCL_LOAD);

	sp->uMaxLcuBits = cmd_get(r, CMD_MAX_LCU_BITS);
	sp->uTileFirstCol = cmd_get(r, CMD_TILE_X);
	sp->uTileNumCol = cmd_get(r, CMD_TILE_COLS) + 1;
	sp->uNumCore = cmd_get(r, CMD_NUM_CORE) + 1;
	sp->bWppLeft = cmd_get(r, CMD_CORE_BEFORE);
	sp->bWppRight = cmd_get(r, CMD_CORE_AFTER);
	sp->iPOC = cmd_get(r, CMD_POC);
	sp->iRefAPOC = cmd_get(r, CMD_REF_A_POC);
	sp->iRefBPOC = cmd_get(r, CMD_REF_B_POC);
	sp->iColocPOC = cmd_get(r, CMD_COL_POC);
	sp->iColocRefPOC[0] = cmd_get(r, CMD_COL_REF_A_POC);
	sp->iColocRefPOC[1] = cmd_get(r, CMD_COL_REF_B_POC);
	sp->uClipHrz = (cmd_get(r, CMD_CLIP_X) + 1) * 64;
	sp->uClipVrt = (cmd_get(r, CMD_CLIP_Y) + 1) * 8;
	sp->bForceMvClip = cmd_get(r, CMD_CLIP_MV);
#if ENC_T40
	sp->bUnkAc = cmd_get(r, CMD_R18_31);
	if (kind == AVPU_KIND_WORD19) {
		sp->uUnkB0 = cmd_get(r, CMD_R19_0);
		sp->uFirstCol64 = cmd_get(r, CMD_COL64_FIRST);
		sp->uLastCol64 = cmd_get(r, CMD_COL64_LAST);
	}
#endif

	if (sp->bHwRateCtrl)
		get_hwrc(r, sp);

	sp->uUnk104 = sp->uLastLCU + sp->uTileFirstCol + sp->uTileNumCol - w;
	sp->uNumLCU = w * sp->uLcuHeight;
	sp->uSliceSize = cmd_get(r, CMD_SLICE_SIZE);
	sp->uSliceSizeUnk = cmd_get(r, CMD_SLICE_MARGIN);
	sp->eGdrMode = cmd_get(r, CMD_GDR_MODE);
	sp->uGdrPos = cmd_get(r, CMD_GDR_POS);
	sp->iGMV[0][0] = cmd_get(r, CMD_GMV_A_X);
	sp->iGMV[0][1] = cmd_get(r, CMD_GMV_A_Y);
	sp->iGMV[1][0] = cmd_get(r, CMD_GMV_B_X);
	sp->iGMV[1][1] = cmd_get(r, CMD_GMV_B_Y);
	sp->bSRD = cmd_get(r, CMD_SRD);
	sp->uSRDThreshold = cmd_get(r, CMD_SRD_THRESHOLD);
}

void CmdRegsEnc2ToSliceParam(const uint32_t *r, AL_TSliceParam *sp)
{
	sp->uMaxLcuBits = cmd_get(r, CMD2_MAX_LCU_BITS);
	sp->uSliceHdrBits = cmd_get(r, CMD2_HEADER_SIZE);
	sp->uBitDepthLuma = cmd_get(r, CMD2_LUMA_DEPTH) + 8;
	sp->uUnkF7 = cmd_get(r, CMD2_TRANSFO_8X8);
	sp->uUnkF6 = cmd_get(r, CMD2_R28_2);
	sp->bConstIntraPred = cmd_get(r, CMD2_CONST_INTRA);
	sp->uNumCore = cmd_get(r, CMD2_NUM_CORE) + 1;
	sp->uCabacInitIdc = cmd_get(r, CMD2_CABAC_INIT);
	sp->eEntropyMode = cmd_get(r, CMD2_CABAC);
	sp->bEntropyInCore = cmd_get(r, CMD2_ONE_PASS);
	sp->iSliceQP = cmd_get(r, CMD2_QP);
	sp->eChromaMode = cmd_get(r, CMD2_CHROMA_MODE);
	sp->eType = cmd_get(r, CMD2_SLICE_TYPE);

	sp->uLcuWidth = cmd_get(r, CMD2_WIDTH) + 1;
	sp->uFirstLCU = cmd_get(r, CMD2_FIRST_Y) * sp->uLcuWidth;
	sp->uNumRefIdxL1Minus1 = cmd_get(r, CMD2_NUM_REF_L1);
	sp->uNumRefIdxL0Minus1 = cmd_get(r, CMD2_NUM_REF_L0);
	sp->uNumLCU = cmd_get(r, CMD2_NUM_LCU) + 1;
	sp->uLastLCU = sp->uFirstLCU + sp->uNumLCU - 1;
	sp->uUnkF8 = cmd_get(r, CMD2_TAIL_BITS);
	sp->uUnk100 = cmd_get(r, CMD2_TAIL);
	if (!sp->bEntropyInCore) {
		sp->uSliceSize = 0;
		sp->uSliceSizeUnk = 0;
	}
}

void JpegParamToCtrlRegs(const AL_TJpegParam *jp, uint32_t *r)
{
	assert(jp && r);

	cmd_set(r, JPG_CHROMA_MODE, jp->eChromaMode);
	cmd_set(r, JPG_COMPONENTS, jp->uNumComp);
	cmd_set(r, JPG_R0_8, jp->bUnk00);
	cmd_set(r, JPG_LOSSLESS, jp->LossLess);
	cmd_set(r, JPG_DENSITY_UNIT, jp->AspectRatioUnit);
	cmd_set(r, JPG_RESTART, jp->RestartInterval);
	cmd_set(r, JPG_HEIGHT, jp->uHeight - 1);
	cmd_set(r, JPG_WIDTH, jp->uWidth - 1);
	cmd_set(r, JPG_DENSITY_Y, jp->Y_Density);
	cmd_set(r, JPG_DENSITY_X, jp->X_Density);
	cmd_set(r, JPG_PITCH, jp->uPitch);
}

void CtrlRegsToJpegParam(const uint32_t *r, AL_TJpegParam *jp)
{
	jp->eChromaMode = cmd_get(r, JPG_CHROMA_MODE);
	jp->uNumComp = cmd_get(r, JPG_COMPONENTS);
	jp->bUnk00 = cmd_get(r, JPG_R0_8);
	jp->LossLess = cmd_get(r, JPG_LOSSLESS);
	jp->AspectRatioUnit = cmd_get(r, JPG_DENSITY_UNIT);
	jp->RestartInterval = cmd_get(r, JPG_RESTART);
	jp->uHeight = cmd_get(r, JPG_HEIGHT) + 1;
	jp->uWidth = cmd_get(r, JPG_WIDTH) + 1;
	jp->Y_Density = cmd_get(r, JPG_DENSITY_Y);
	jp->X_Density = cmd_get(r, JPG_DENSITY_X);
	jp->uPitch = cmd_get(r, JPG_PITCH);
}

/* the core stops up to 32 bytes before the end, so a buffer that is nearly full counts as an overflow */
static bool is_full(uint32_t size, uint32_t bytes)
{
	return ((size >> 5) - 1) * 32 <= ((bytes + 31) & ~31u);
}

void EncodingStatusRegsToSliceStatus(const uint32_t *r, AL_TEncSliceStatus *st)
{
	st->uUnk14 = cmd_get(r, STA_BITS_RES);
	st->uUnk18 = cmd_get(r, STA_4X4_RES);
	st->uNumIntra = cmd_get(r, STA_INTRA);
	st->uNumSkip = cmd_get(r, STA_SKIP);
	st->uNumCU8x8 = cmd_get(r, STA_CU8);
	st->uNumCU16x16 = cmd_get(r, STA_CU16);
	st->uNumCU32x32 = cmd_get(r, STA_CU32);
	st->uNumCU64x64 = cmd_get(r, STA_CU64);
	st->uUnk10 = cmd_get(r, STA_TAG_SIZE);
	st->uSumCplx = cmd_get(r, STA_SUM_CPLX);
	st->iSumQP = cmd_get(r, STA_SUM_QP);
	st->iMinQP = cmd_get(r, STA_MIN_QP);
	st->iMaxQP = cmd_get(r, STA_MAX_QP);
	st->iUnk42 = cmd_get(r, STA_NUM_SLICES);
#if ENC_T40
	st->uUnk44 = cmd_get(r, STA_ESTIM_BYTES);
	st->uUnk48[0] = cmd_get(r, STA_R99);
	st->uUnk48[1] = cmd_get(r, STA_R98);
	memcpy(st->uUnk50, r + 80, sizeof st->uUnk50);
	st->uUnk78[0] = cmd_get(r, STA_R92);
	st->uUnk78[1] = cmd_get(r, STA_R93);
#else
	memcpy(st->uUnk44, r + 79, sizeof st->uUnk44);
#endif
	st->uUnk60 = (uint64_t)cmd_get(r, STA_SUM_A_HI) << 32 | cmd_get(r, STA_SUM_A_LO);
	st->uUnk68 = (uint64_t)cmd_get(r, STA_SUM_B_HI) << 32 | cmd_get(r, STA_SUM_B_LO);
	/* with two passes this is the data between them */
	st->bIntermOverflow = !cmd_get(r, CMD_ONE_PASS) && is_full(cmd_get(r, CMD_STREAM_AVAIL), cmd_get(r, STA_BYTES));
}

void EntropyStatusRegsToSliceStatus(const uint32_t *r, AL_TEncSliceStatus *st, uint32_t max_size)
{
	if (cmd_get(r, CMD_ONE_PASS)) {
		st->uNumBytes = cmd_get(r, STA_BYTES);
		st->uNumBins = cmd_get(r, STA_BINS);
		st->bLcuOverflow = cmd_get(r, STA_LCU_OVERFLOW);
	} else {
		st->uNumBytes = cmd_get(r, STA2_BYTES);
		st->uNumBins = cmd_get(r, STA2_BINS);
		st->bLcuOverflow = cmd_get(r, STA2_LCU_OVERFLOW);
		st->bIntermOverflow |= cmd_get(r, STA2_INTER_OVERFLOW);
	}
	st->bBufOverflow = is_full(max_size, st->uNumBytes);
}

void JpegStatusToStatusRegs(const AL_TEncSliceStatus *st, uint32_t *r)
{
	r[12] = st->uJpegStatus;
	r[13] = st->uNumBytes;
	r[14] = (r[14] & ~2u) | st->bBufOverflow << 1;
}
#endif
