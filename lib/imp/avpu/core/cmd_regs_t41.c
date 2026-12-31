// SPDX-License-Identifier: MIT
/*
 * Channel and slice parameters <-> command record of the T41, status of its core.  Fields: avpu_cmd_t41.h.
 *
 * SPDX-License-Identifier: MIT
 */
#include "enc_core.h"

#if ENC_T41
#include <assert.h>
#include <string.h>
#include "avpu_cmd.h"

static void set_addr(uint32_t *r, int word, AL_PADDR addr)
{
	r[word] = addr;
	r[word + 1] = addr >> 32;
}

/* what all slices of a channel have in common */
void ChanParamToCmdRegs(const AL_TEncChanParam *cp, uint32_t *r)
{
	cmd_set(r, CMD_LOG2_MIN_TU, cp->uMinTuSize - 2);
	cmd_set(r, CMD_LOG2_MAX_TU, cp->uMaxTuSize - 2);
	cmd_set(r, CMD_LOG2_MIN_CU, cp->uMinCuSize - 4);
	cmd_set(r, CMD_LOG2_MAX_CU, cp->uMaxCuSize - 4);
	cmd_set(r, CMD_CODEC, cp->eProfile >> 24);

	cmd_set(r, CMD_REC_COMPRESSED, !!(cp->eEncOptions & AL_OPT_COMPRESS));
	cmd_set(r, CMD_LUMA_DEPTH, (cp->ePicFormat & 15) - 8);
	cmd_set(r, CMD_CHROMA_DEPTH, (cp->ePicFormat >> 4 & 15) - 8);
	cmd_set(r, CMD_CHROMA_MODE, cp->ePicFormat >> 8);
	cmd_set(r, CMD_CABAC_INIT, cp->uCabacInitIdc);
	cmd_set(r, CMD_CABAC, cp->eEntropyMode);
	cmd_set(r, CMD_PCM, !!(cp->eEncTools & AL_OPT_PCM));
	cmd_set(r, CMD_TRANSFO_SKIP, !!(cp->eEncTools & AL_OPT_TRANSFO_SKIP));

	cmd_set(r, CMD_CB_SLICE_OFFSET, cp->iCbSliceQpOffset);
	cmd_set(r, CMD_CR_SLICE_OFFSET, cp->iCrSliceQpOffset);
	cmd_set(r, CMD_HIGH_FREQ, !!(cp->eEncOptions & AL_OPT_HIGH_FREQ));
	cmd_set(r, CMD_TILE, !!(cp->eEncTools & AL_OPT_TILE));
	cmd_set(r, CMD_LF_X_SLICE, !!(cp->eEncTools & AL_OPT_LF_X_SLICE));
	cmd_set(r, CMD_LF_X_TILE, !!(cp->eEncTools & AL_OPT_LF_X_TILE));
	cmd_set(r, CMD_STRONG_INTRA, cp->StrongIntraSmooth);
	cmd_set(r, CMD_CONST_INTRA, !!(cp->eEncTools & AL_OPT_CONST_INTRA_PRED));
	cmd_set(r, CMD_WEIGHTED_PRED, cp->WeightedPred);
	cmd_set(r, CMD_FIX_PREDICTOR, !!(cp->eEncOptions & AL_OPT_FIX_PREDICTOR));
	cmd_set(r, CMD_SCALING_LIST, !!(cp->eEncTools & AL_OPT_SCL_LST));

	cmd_set(r, CMD2_TRANSFO_8X8, cp->uMaxTuSize >= 3);
	cmd_set(r, CMD2_DIRECT_8X8, cp->Direct8x8Infer);
	cmd_set(r, CMD2_CONST_INTRA, !!(cp->eEncTools & AL_OPT_CONST_INTRA_PRED));
	cmd_set(r, CMD2_CABAC_INIT, cp->uCabacInitIdc);
	cmd_set(r, CMD2_CABAC, cp->eEntropyMode);
}

static void set_hwrc(uint32_t *r, const AL_THwRateCtrl *rc)
{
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

void SliceParamToCmdRegsEnc1(const AL_TSliceParam *sp, uint32_t *r, const AL_TPicBufAddrs *addr)
{
	unsigned w;

	assert(sp && r);
	w = sp->uLcuWidth;
	assert(w);

	cmd_set(r, CMD_LOWLAT_INT, sp->bLowLatInt);
	cmd_set(r, CMD_LAST, sp->bLastSlice);
	cmd_set(r, CMD_WIDTH8, sp->uPicWidth - 1);
	cmd_set(r, CMD_HEIGHT8, sp->uPicHeight - 1);
	cmd_set(r, CMD_MMA, sp->bMMA);

	cmd_set(r, CMD_QP_DELTA_DEPTH, sp->uCuQpDeltaDepth);
	cmd_set(r, CMD_MAX_MERGE, sp->uMaxNumMergeCand);
	cmd_set(r, CMD_ONE_PASS, sp->bEntropyInCore);
	cmd_set(r, CMD_LOWLAT_SYNC, sp->bLowLatSync);
	cmd_set(r, CMD_COL_FROM_L0, sp->uColocatedFromL0);
	cmd_set(r, CMD_DISABLE_INTRA, sp->bDisableIntra);
	cmd_set(r, CMD_TEMPORAL_MVP, sp->bTemporalMvp);

	cmd_set(r, CMD_QP, sp->iSliceQP);
	cmd_set(r, CMD_RDO_COST_MODE, sp->bRdoCostMode);
	cmd_set(r, CMD_SLICE_TYPE, sp->eType);
	cmd_set(r, CMD_PLAIN, sp->bSkip);
	cmd_set(r, CMD_DEPENDENT, sp->bDependentSlice);

	cmd_set(r, CMD_TC_OFFSET, sp->iTcOffset);
	cmd_set(r, CMD_BETA_OFFSET, sp->iBetaOffset);
	if ((sp->eCodec & ~4u) == AL_CODEC_HEVC) {
		cmd_set(r, CMD_SAO_LUMA, sp->bSaoLuma);
		cmd_set(r, CMD_SAO_CHROMA, sp->bSaoChroma);
	}
	cmd_set(r, CMD_LF_DISABLE, sp->bDisableLF);
	cmd_set(r, CMD_CORE, sp->uCoreId);
	cmd_set(r, CMD_R19_22, sp->bUnk5f);
	cmd_set(r, CMD_SPATIAL_DIRECT, sp->bSpatialDirect);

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

	cmd_set(r, CMD_ENTRY_X, sp->uTileFirstLCU % w);
	cmd_set(r, CMD_ENTRY_Y, sp->uTileFirstLCU / w);
	cmd_set(r, CMD_ME_RANGE_X, (sp->uMeRangeHrz >> 3) - 1);
	cmd_set(r, CMD_ME_RANGE_Y, (sp->uMeRangeVrt >> 3) - 1);

	cmd_set(r, CMD_CB_PIC_OFFSET, sp->iCbPicQpOffset);
	cmd_set(r, CMD_CR_PIC_OFFSET, sp->iCrPicQpOffset);
	if (sp->eCodec == AL_CODEC_AVC) {
		cmd_set(r, CMD_COL_MODE, sp->bColocRef0InL0);
		cmd_set(r, CMD_COL_REF_A_LT, sp->bColocRefIsLT[0]);
		cmd_set(r, CMD_COL_REF_B_LT, sp->bColocRefIsLT[1]);
	} else if (sp->eCodec == AL_CODEC_HEVC) {
		cmd_set(r, CMD_COL_MODE, sp->bNoBackwardPred);
	}

	cmd_set(r, CMD_NO_REC, sp->bNoRec);
	cmd_set(r, CMD_NO_MV, sp->bNoMvOut);
	cmd_set(r, CMD_QP_TABLE_REL, sp->bQpTabRelative);
	cmd_set(r, CMD_QP_TABLE, sp->bUseQpTable);
	cmd_set(r, CMD_AUTO_QP, sp->bAutoQp);
	cmd_set(r, CMD_AUTO_QP_LOAD, sp->bAutoQpStat);
	cmd_set(r, CMD_CUSTOM_LDA, sp->bCustomLda);
	cmd_set(r, CMD_LDA_LOAD, sp->bLoadLda);
	cmd_set(r, CMD_SCL_LOAD, sp->bLoadScalingList);

	cmd_set(r, CMD_MAX_LCU_BITS, sp->uMaxLcuBits);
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

	cmd_set(r, CMD_HWRC, sp->bHwRateCtrl);
	if (sp->bHwRateCtrl)
		set_hwrc(r, &sp->tHwRC);

	cmd_set(r, CMD_SLICE_SIZE, sp->uSliceSize);
	cmd_set(r, CMD_SLICE_MARGIN, sp->uSliceSizeUnk);
	cmd_set(r, CMD_GDR_POS, sp->uGdrPos);
	cmd_set(r, CMD_GDR_MODE, sp->eGdrMode);

	set_addr(r, CMD_REC_MAP_U, addr->tRec.pMap_UV);
	set_addr(r, CMD_REC_MAP_V, addr->tRec.pMap_V);
	set_addr(r, CMD_REF_A_MAP_U, addr->tRef[0].pMap_UV);
	set_addr(r, CMD_REF_A_MAP_V, addr->tRef[0].pMap_V);
	set_addr(r, CMD_REF_B_MAP_U, addr->tRef[1].pMap_UV);
	set_addr(r, CMD_REF_B_MAP_V, addr->tRef[1].pMap_V);
	cmd_set(r, CMD_SRD_THRESHOLD, sp->uSRDThreshold);
	cmd_set(r, CMD_SRD, sp->bSRD);
	set_addr(r, CMD_SRD_ADDR, addr->uSkipPict);

	if (sp->bEntropyInCore) {	/* else the second pass gets these */
		cmd_set(r, CMD_NUM_LCU, sp->uNumLCU - 1);
		cmd_set(r, CMD_TAIL_BITS, sp->uUnkF8);
		cmd_set(r, CMD_TAIL, sp->uUnk100);
	}
}

void SliceParamToCmdRegsEnc2(const AL_TSliceParam *sp, uint32_t *r)
{
	assert(sp && r);
	assert(sp->uLcuWidth);

	cmd_set(r, CMD2_LAST, sp->bLastSliceEnc2);
	cmd_set(r, CMD2_LOWLAT_INT, sp->bLowLatInt);
	cmd_set(r, CMD2_MAX_LCU_BITS, sp->uMaxLcuBits);
	cmd_set(r, CMD2_HEADER_SIZE, sp->uSliceHdrBits);

	cmd_set(r, CMD2_NUM_CORE, sp->uNumCore - 1);
	cmd_set(r, CMD2_ONE_PASS, sp->bEntropyInCore);
	cmd_set(r, CMD2_QP, sp->iSliceQP);
	cmd_set(r, CMD2_CHROMA_MODE, sp->eChromaMode);
	cmd_set(r, CMD2_SLICE_TYPE, sp->eType);
	cmd_set(r, CMD2_CORES, sp->uUnkF6);
	cmd_set(r, CMD2_LUMA_DEPTH, sp->uBitDepthLuma - 8);
	cmd_set(r, CMD2_CHROMA_DEPTH, sp->uBitDepthChroma - 8);

	cmd_set(r, CMD2_FIRST_Y, sp->uFirstLCU / sp->uLcuWidth);
	cmd_set(r, CMD2_WIDTH, ((sp->uPicWidth + 1) >> 1) - 1);
	cmd_set(r, CMD2_NUM_REF_L1, sp->uNumRefIdxL1Minus1);
	cmd_set(r, CMD2_NUM_REF_L0, sp->uNumRefIdxL0Minus1);
	cmd_set(r, CMD2_NUM_LCU, sp->uNumLCU - 1);
	cmd_set(r, CMD2_TAIL_BITS, sp->uUnkF8);
	cmd_set(r, CMD2_TAIL, sp->uUnk100);
}

/* only what the scheduler has to know of another slice; uLcuWidth must be valid */
void GetSliceParameters(const uint32_t *r, AL_TSliceParam *sp)
{
	sp->uFirstLCU = cmd_get(r, CMD_FIRST_Y) * sp->uLcuWidth + cmd_get(r, CMD_FIRST_X);
	sp->uTileFirstLCU = cmd_get(r, CMD_ENTRY_Y) * sp->uLcuWidth + cmd_get(r, CMD_ENTRY_X);
	sp->uLastLCU = cmd_get(r, CMD_LAST_Y) * sp->uLcuWidth + cmd_get(r, CMD_LAST_X);
	sp->bLastSlice = cmd_get(r, CMD_LAST);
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
	rc->uUnk26 = cmd_get(r, CMD_RC_R0_16);
	rc->uUnk28 = (uint16_t)(rc->uUnitDiv * cmd_get(r, CMD_ENTRY_Y)) |	/* first and last unit of this core, 16 bits each */
		(rc->uUnitDiv * (cmd_get(r, CMD_LAST_Y) + 1) - 1) << 16;
	rc->uNumUnits = rc->uUnitDiv * sp->uLcuHeight;	/* as the original has it */
	rc->uUnk30 = (sp->uLastLCU - sp->uFirstLCU) / rc->uUnitRows * rc->uUnitTarget;
	rc->uUnk34 = cmd_get(r, CMD_RC_LEFT_CORE);
	rc->bUnk35 = cmd_get(r, CMD_RC_RIGHT_CORE);
	rc->uCoreId = cmd_get(r, CMD_RC_CORE);
}

void CmdRegsEnc1ToSliceParam(const uint32_t *r, AL_TSliceParam *sp)
{
	AL_TDimension dim = GetPicDimFromCmdRegsEnc1(r);
	unsigned lcu, w;

	sp->uMaxCuSize = cmd_gets(r, CMD_LOG2_MAX_CU) + 4;
	sp->eCodec = cmd_get(r, CMD_CODEC);
	sp->bLastSlice = cmd_get(r, CMD_LAST);
	sp->bLowLatInt = cmd_get(r, CMD_LOWLAT_INT);

	lcu = 1 << sp->uMaxCuSize;
	sp->uPicWidth = dim.iWidth;
	sp->uPicHeight = dim.iHeight;
	sp->uLcuWidth = w = (dim.iWidth * 8 + lcu - 1) >> sp->uMaxCuSize;
	sp->uLcuHeight = (dim.iHeight * 8 + lcu - 1) >> sp->uMaxCuSize;

	sp->eSrcMode &= ~1u;
	sp->bCompressRec = cmd_get(r, CMD_REC_COMPRESSED);
	sp->uBitDepthLuma = cmd_get(r, CMD_LUMA_DEPTH) + 8;
	sp->uBitDepthChroma = cmd_get(r, CMD_CHROMA_DEPTH) + 8;
	sp->uUnk10c = sp->uBitDepthLuma > sp->uBitDepthChroma ? sp->uBitDepthLuma : sp->uBitDepthChroma;
	sp->eChromaMode = cmd_get(r, CMD_CHROMA_MODE);

	sp->uCuQpDeltaDepth = cmd_get(r, CMD_QP_DELTA_DEPTH);
	sp->uMaxNumMergeCand = cmd_get(r, CMD_MAX_MERGE);
	sp->bEntropyInCore = cmd_get(r, CMD_ONE_PASS);
	sp->bLowLatSync = cmd_get(r, CMD_LOWLAT_SYNC);
	sp->uColocatedFromL0 = cmd_get(r, CMD_COL_FROM_L0);
	sp->bDisableIntra = cmd_get(r, CMD_DISABLE_INTRA);
	sp->bTemporalMvp = cmd_get(r, CMD_TEMPORAL_MVP);

	sp->iSliceQP = cmd_get(r, CMD_QP);
	sp->bTile = cmd_get(r, CMD_TILE);
	sp->eType = cmd_get(r, CMD_SLICE_TYPE);
	sp->bSkip = cmd_get(r, CMD_PLAIN);
	sp->bDependentSlice = cmd_get(r, CMD_DEPENDENT);
	sp->iTcOffset = cmd_gets(r, CMD_TC_OFFSET);
	sp->iBetaOffset = cmd_gets(r, CMD_BETA_OFFSET);
	if (sp->eCodec == AL_CODEC_HEVC) {
		sp->bSaoLuma = cmd_get(r, CMD_SAO_LUMA);
		sp->bSaoChroma = cmd_get(r, CMD_SAO_CHROMA);
	}
	sp->bDisableLF = cmd_get(r, CMD_LF_DISABLE);
	sp->bUnk5f = cmd_get(r, CMD_R19_22);

	GetSliceParameters(r, sp);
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
	sp->uMeRangeHrz = (cmd_get(r, CMD_ME_RANGE_X) + 1) * 8;
	sp->uMeRangeVrt = (cmd_get(r, CMD_ME_RANGE_Y) + 1) * 8;

	sp->iCbPicQpOffset = cmd_gets(r, CMD_CB_PIC_OFFSET);
	sp->iCrPicQpOffset = cmd_gets(r, CMD_CR_PIC_OFFSET);
	if (sp->eCodec == AL_CODEC_AVC) {
		sp->bColocRef0InL0 = cmd_get(r, CMD_COL_MODE);
		sp->bColocRefIsLT[0] = cmd_get(r, CMD_COL_REF_A_LT);
		sp->bColocRefIsLT[1] = cmd_get(r, CMD_COL_REF_B_LT);
	} else if (sp->eCodec == AL_CODEC_HEVC) {
		sp->bNoBackwardPred = cmd_get(r, CMD_COL_MODE);
	}

	sp->bNoRec = cmd_get(r, CMD_NO_REC);
	sp->bNoMvOut = cmd_get(r, CMD_NO_MV);
	sp->bQpTabRelative = cmd_get(r, CMD_QP_TABLE_REL);
	sp->bUseQpTable = cmd_get(r, CMD_QP_TABLE);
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
	sp->bHwRateCtrl = cmd_get(r, CMD_HWRC);
	if (sp->bHwRateCtrl)
		get_hwrc(r, sp);

	sp->uUnk104 = sp->uLastLCU + sp->uTileFirstCol + sp->uTileNumCol - w;
	sp->uNumLCU = w * sp->uLcuHeight;
	sp->uSliceSize = cmd_get(r, CMD_SLICE_SIZE);
	sp->uSliceSizeUnk = cmd_get(r, CMD_SLICE_MARGIN);
	sp->eGdrMode = cmd_get(r, CMD_GDR_MODE);
	sp->uGdrPos = cmd_get(r, CMD_GDR_POS);
	sp->bSRD = cmd_get(r, CMD_SRD);
	sp->uSRDThreshold = cmd_get(r, CMD_SRD_THRESHOLD);
}

void CmdRegsEnc2ToSliceParam(const uint32_t *r, AL_TSliceParam *sp)
{
	sp->uMaxLcuBits = cmd_get(r, CMD2_MAX_LCU_BITS);
	sp->uSliceHdrBits = cmd_get(r, CMD2_HEADER_SIZE);
	sp->bLowLatInt = cmd_get(r, CMD2_LOWLAT_INT);
	sp->uNumCore = cmd_get(r, CMD2_NUM_CORE) + 1;
	sp->bEntropyInCore = cmd_get(r, CMD2_ONE_PASS);
	sp->iSliceQP = cmd_get(r, CMD2_QP);
	sp->eChromaMode = cmd_get(r, CMD2_CHROMA_MODE);
	sp->eType = cmd_get(r, CMD2_SLICE_TYPE);
	sp->uUnkF6 = cmd_get(r, CMD2_CORES);
	sp->uBitDepthLuma = cmd_get(r, CMD2_LUMA_DEPTH) + 8;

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
	cmd_set(r, JPG_R0_2, jp->eSrcMode);
	cmd_set(r, JPG_R0_8, jp->bUnk00);
	cmd_set(r, JPG_LOSSLESS, jp->LossLess);
	cmd_set(r, JPG_DENSITY_UNIT, jp->AspectRatioUnit);
	cmd_set(r, JPG_RESTART, jp->RestartInterval);
	cmd_set(r, JPG_HEIGHT, jp->uHeight - 1);
	cmd_set(r, JPG_WIDTH, jp->uWidth - 1);
	cmd_set(r, JPG_DENSITY_Y, jp->Y_Density);
	cmd_set(r, JPG_DENSITY_X, jp->X_Density);
	cmd_set(r, JPG_PITCH, jp->uPitch);
	cmd_set(r, JPG_PITCH_C, jp->uPitch);
}

void CtrlRegsToJpegParam(const uint32_t *r, AL_TJpegParam *jp)
{
	jp->eChromaMode = cmd_get(r, JPG_CHROMA_MODE);
	jp->eSrcMode = (jp->eSrcMode & ~1u) | cmd_get(r, JPG_R0_2);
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

/* the core stops up to 32 bytes before the end; unlike T31, exactly full is no overflow */
static bool is_full(uint32_t size, uint32_t bytes)
{
	return ((size >> 5) - 1) * 32 < ((bytes + 31) & ~31u);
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
	memcpy(st->uUnk44, r + STA_R17D, sizeof st->uUnk44);
	memcpy(&st->uUnk60, r + STA_SUM_A, sizeof st->uUnk60);
	memcpy(&st->uUnk68, r + STA_SUM_B, sizeof st->uUnk68);
	/* with two passes this is the data between them */
	st->bIntermOverflow = !cmd_get(r, CMD_ONE_PASS) && is_full(cmd_get(r, CMD_STREAM_AVAIL), cmd_get(r, STA_BYTES));
}

/* st->iUnk42 must be valid */
void EntropyStatusRegsToSliceStatus(const uint32_t *r, AL_TEncSliceStatus *st, uint32_t max_size)
{
	uint32_t margin = 0;

	if (cmd_get(r, CMD_ONE_PASS)) {
		st->uNumBytes = cmd_get(r, STA_BYTES);
		st->uNumBins = cmd_get(r, STA_BINS);
		st->bLcuOverflow = cmd_get(r, STA_LCU_OVERFLOW);
		margin = cmd_get(r, CMD_SLICE_MARGIN) * ((uint16_t)st->iUnk42 + 1);
	} else {
		st->uNumBytes = cmd_get(r, STA2_BYTES);
		st->uNumBins = cmd_get(r, STA2_BINS);
		st->bLcuOverflow = cmd_get(r, STA2_LCU_OVERFLOW);
	}
	st->bBufOverflow = is_full(max_size, st->uNumBytes + margin);
}

void JpegStatusToStatusRegs(const AL_TEncSliceStatus *st, uint32_t *r)
{
	r[JPG_STA] = st->uJpegStatus;
	r[JPG_STA + 1] = st->uNumBytes;
}

/* rec: chain of records, or NULL */
void FlushCmdListMemory(uint32_t *rec)
{
	bool last;

	if (!rec)
		return;
	do {
		last = cmd_get(rec, CMD_LAST);
		Rtos_FlushCacheMemory(rec, AVPU_CMD_SIZE);
		rec += AVPU_CMD_WORDS;
	} while (!last);
}

void InvalidateStatusMemory(uint32_t *rec)
{
	Rtos_InvalidateCacheMemory((char *)rec + AVPU_STATUS_OFFSET, AVPU_STATUS_SIZE);
	Rtos_InvalidateCacheMemory((char *)rec + AVPU_ENC2_OFFSET + AVPU_STATUS_OFFSET, AVPU_STATUS2_SIZE);
}
#endif
