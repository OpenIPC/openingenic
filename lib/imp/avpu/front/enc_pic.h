// SPDX-License-Identifier: MIT
/* Encoder library, T31, T40 and T41: structures shared by scheduler, core, slice code and rate control.
 * No newer source has these; names of unclear members say only where they go. */
#ifndef ENC_PIC_H
#define ENC_PIC_H

#include "enc_sched.h"

/* ---- picture, chosen by the GOP manager ---- */
#define AL_PICT_INFO_IS_IDR		0x001
#define AL_PICT_INFO_IS_REF		0x002
#define AL_PICT_INFO_SCN_CHG		0x004
#define AL_PICT_INFO_NOT_SHOWABLE	0x100	/* also: slice is skipped, see UpdateCommand */

typedef struct {
	int32_t uSrcOrder;		/* 00 */
	uint32_t uFlags;		/* 04 */
	int32_t iPOC;			/* 08 */
	int32_t iFrameNum;		/* 0c */
	AL_ESliceType eType;		/* 10 */
	uint32_t ePicStruct;		/* 14 */
	uint32_t eMarking;		/* 18: 1 long term */
	uint8_t uTempId;		/* 1c */
	uint8_t uUnk1d[3];
	uint32_t uDpbOutputDelay;	/* 20 */
	uint8_t uGopPos;		/* 24: from the tables of the GOP manager */
	uint8_t uGopPosLowDelay;	/* 25 */
	int32_t iRecoveryCnt;		/* 28 */
	bool bQPSet;			/* 2c */
	int8_t iQPSet;			/* 2d */
#if ENC_T41
	bool bQPOffsetSet;		/* 2e: constant QP only */
	int8_t iQPOffsetSet;		/* 2f: stays for the following pictures */
#endif
	uint16_t uGdrPos;		/* 2e; T41 30 */
	uint32_t eGdrMode;		/* 30; T41 34 */
} AL_TPictureInfo;
ENC_OFF(AL_TPictureInfo, uTempId, 0x1c);
ENC_OFF(AL_TPictureInfo, uGopPos, 0x24);
ENC_OFF(AL_TPictureInfo, uGdrPos, ENC_T41 ? 0x30 : 0x2e);
ENC_SIZE(AL_TPictureInfo, ENC_T41 ? 0x38 : 0x34);

/* ---- references, filled by GOP manager (modes, POCs of A and B), then AL_RefMngr_GetRefInfo ---- */
#define AL_REF_SHORT_TERM	0
#define AL_REF_LONG_TERM	1
#define AL_REF_NONE		2

typedef struct {
	int32_t iUnk00;
	uint32_t eMode;			/* 04: AL_REF_* */
	int32_t iPOC;			/* 08: -1 none */
	int32_t iUnk0c[2];
} AL_TRefPic;

typedef struct {
	bool bReorder;			/* 00: list commands follow */
	uint16_t uCmd[32];		/* 02: AVC: idc and value in turn, 3 ends; HEVC: list_entry */
} AL_TRefReorder;

#if !ENC_T41
typedef struct {
	AL_TRefPic tRef[2];		/* 00: A, B */
	int32_t iUnk28[2];
	int32_t iColocPOC;		/* 30 */
	int32_t iColocRefPOC[2];	/* 34 */
	uint32_t uUnk3c[15];		/* 3c: three AL_TRefPic: pictures behind A and B that stay in the reference picture set */
	uint8_t uNumRef[2];		/* 78 */
	uint8_t uRefIdx[2];		/* 7a: place of A and B in their lists */
	uint8_t uUnk7c[2];		/* 7c: 1 if place 0 of the list has the flag at 0x05 of its picture */
	uint32_t uMMCO;			/* 80: AVC: result of AL_DPB_AVC_CheckMMCORequired: frame number to remove, -1 none */
	uint8_t uUnk84;			/* 84: AVC: remove the long-term picture (operation 2) */
	bool bColocatedFromL0;		/* 85 */
	bool bNoBackwardPred;		/* 86 */
	bool bColocRef0InL0;		/* 87 */
	bool bColocRefIsLT[2];		/* 88 */
	AL_TRefReorder tReorder[2];	/* 8a, cc */
	uint8_t uUnk10e[2];
	uint8_t uNumRefTotal;		/* 110 */
	uint32_t uIdrPicId;		/* 114 */
} AL_TRefInfo;
ENC_OFF(AL_TRefInfo, iColocPOC, 0x30);
ENC_OFF(AL_TRefInfo, uNumRef, 0x78);
ENC_OFF(AL_TRefInfo, bColocRefIsLT, 0x88);
ENC_OFF(AL_TRefInfo, tReorder, 0x8a);
ENC_OFF(AL_TRefInfo, uNumRefTotal, 0x110);
ENC_SIZE(AL_TRefInfo, 0x118);
#else
typedef struct {
	AL_TRefPic tRef[2];		/* 00: A, B */
	int32_t iUnk28[2];
	int32_t iColocPOC;		/* 30 */
	int32_t iColocRefPOC[2];	/* 34 */
	uint32_t uUnk3c[15];		/* 3c */
	uint8_t uNumRef[2];		/* 78 */
	uint8_t uRefIdx[2];		/* 7a: place of A and B in their lists */
	uint32_t uUnk7c[2];
	bool bRefALongTermFlag;		/* 84: goes to AL_TSliceParam as it is; T31: uUnk7c */
	bool bRefBLongTermFlag;		/* 85 */
	uint32_t uMMCO;			/* 88: as on T31 */
	uint8_t uUnk8c;			/* 8c: T31: uUnk84 */
	bool bColocatedFromL0;		/* 8d */
	bool bNoBackwardPred;		/* 8e */
	bool bColocRef0InL0;		/* 8f */
	bool bColocRefIsLT[2];		/* 90 */
	AL_TRefReorder tReorder[2];	/* 92, d4 */
} AL_TRefInfo;	/* behind it in the request: the references of the GOP manager, their number (23c), uIdrPicId (240) */
ENC_OFF(AL_TRefInfo, iColocPOC, 0x30);
ENC_OFF(AL_TRefInfo, uNumRef, 0x78);
ENC_OFF(AL_TRefInfo, bRefALongTermFlag, 0x84);
ENC_OFF(AL_TRefInfo, uMMCO, 0x88);
ENC_OFF(AL_TRefInfo, bColocRefIsLT, 0x90);
ENC_OFF(AL_TRefInfo, tReorder, 0x92);
ENC_SIZE(AL_TRefInfo, 0x118);
#endif

/* ---- hardware rate control: two per core in the channel (intra, inter) ---- */
typedef struct {
	bool bFirst;			/* 00: cmd 14 bit 31 */
	bool bInit;			/* 01: bit 30 */
	bool bLast;			/* 02: bit 29 */
	bool bUnk03;			/* bit 28 */
	bool bUnk04;			/* bit 27 */
	bool bUnk05;			/* bit 26 */
	uint32_t uLevel;		/* 08: cmd 16 31:24, in units of 1 << 15, minus 1 */
	uint32_t uTargetBits;		/* 0c: cmd 16 23:0 */
	uint32_t uUnitTarget;		/* 10: cmd 15 23:0 */
	uint16_t uUnitRows;		/* 14: cmd 14 15:6, minus 1 */
	uint16_t uUnitDiv;		/* 16: cmd 14 5:0, minus 1 */
	uint8_t uMinQP;			/* 18: cmd 17 5:0 */
	uint8_t uMaxQP;			/* 19: 13:8 */
	uint8_t uUnk1a;			/* 1a: 29:24 */
	uint8_t uInitQP;		/* 1b: 21:16 */
	bool bUnk1c;			/* 1c: cmd 18 bit 31 */
	bool bUnk1d;			/* 1d: bit 30 */
	uint32_t uUnk20;		/* 20: cmd 18 15:0, in units of 8 */
	uint16_t uUnk24;		/* 24: cmd 18 from bit 20, one byte used */
	uint16_t uUnk26;
	uint32_t uUnk28;
	uint32_t uNumUnits;		/* 2c */
	uint32_t uUnk30;
	uint8_t uUnk34;			/* 34: cmd 15 bit 30; core on the left */
	bool bUnk35;			/* 35: bit 31; core on the right */
	uint8_t uCoreId;		/* 36: 29:28 */
	uint16_t uWidthInLcu;		/* 38 */
	uint16_t uHeightInLcu;		/* 3a */
} AL_THwRateCtrl;
ENC_OFF(AL_THwRateCtrl, uLevel, 0x08);
ENC_OFF(AL_THwRateCtrl, uMinQP, 0x18);
ENC_OFF(AL_THwRateCtrl, uUnk20, 0x20);
ENC_OFF(AL_THwRateCtrl, uUnk34, 0x34);
ENC_SIZE(AL_THwRateCtrl, 0x3c);

/* ---- slice: "cmd n m:l" is where it goes in the command list, in hex ---- */
/* The comments give the offsets of T31. T40: 7a to 80 are 2 bytes further on, everything from tHwRC on 8 bytes. */
#if !ENC_T41
typedef struct {
	uint8_t uMinTuSize;		/* 000: log2 */
	uint8_t uMaxTuSize;		/* 001 */
	uint8_t uMinCuSize;		/* 002 */
	uint8_t uMaxCuSize;		/* 003 */
	uint32_t eCodec;		/* 004: 3 is known to the converter too */
	bool bLastSlice;		/* 008 */
	uint16_t uPicWidth;		/* 00a: in units of 8 */
	uint16_t uPicHeight;		/* 00c */
	uint8_t uCuQpDeltaDepth;	/* 00e */
	uint8_t uMaxNumMergeCand;	/* 00f */
	uint8_t uCabacInitIdc;		/* 010 */
	uint8_t eEntropyMode;		/* 011 */
	bool bEntropyInCore;		/* 012: false: AVC on several cores, second pass (Enc2) */
	uint32_t eSrcMode;		/* 014 */
	bool bCompressRec;		/* 018 */
	uint8_t uBitDepthLuma;		/* 019 */
	uint8_t uBitDepthChroma;	/* 01a */
	uint32_t eChromaMode;		/* 01c */
	uint8_t uColocatedFromL0;	/* 020 */
	bool bDisableIntra;		/* 021 */
	bool bUnk22;			/* 022: eEncTools bit 11 */
	bool bUnk23;			/* 023: 1 */
	bool bTransfoSkip;		/* 024 */
	bool bHighFreq;			/* 025 */
	int8_t iCbSliceQpOffset;	/* 026 */
	int8_t iCrSliceQpOffset;	/* 027 */
	int16_t iSliceQP;		/* 028: AL_TRateCtrl.pfnChooseQP writes it */
	bool bUnk2a;			/* 02a */
	bool bRdoCostMode;		/* 02b */
	bool bWpp;			/* 02c */
	bool bTile;			/* 02d */
	AL_ESliceType eType;		/* 030 */
	bool bSkip;			/* 034 */
	bool bDependentSlice;		/* 035 */
	int8_t iTcOffset;		/* 036 */
	int8_t iBetaOffset;		/* 037 */
	bool bDisableLF;		/* 038 */
	bool bLFXSlice;			/* 039 */
	uint8_t uCoreId;		/* 03a */
	uint32_t uFirstLCU;		/* 03c */
	uint8_t uNumRefIdxL1Minus1;	/* 040 */
	uint8_t uNumRefIdxL0Minus1;	/* 041 */
	uint32_t uLastLCU;		/* 044 */
	bool bRefALongTermFlag;		/* 048: AL_TRefInfo.uUnk7c */
	bool bRefBLongTermFlag;		/* 049 */
	uint16_t uTileWidth;		/* 04a: in LCU */
	uint16_t uTileHeight;		/* 04c */
	bool bTileLeft;			/* 04e: neighbour cores: cmd 7 24 ... 28 */
	bool bTileTopLeft;		/* 04f */
	bool bTileTopRight;		/* 050 */
	bool bTileTop;			/* 051 */
	bool bTileRight;		/* 052 */
	bool bLFXTile;			/* 053 */
	uint32_t uTileFirstLCU;		/* 054 */
	uint16_t uMeRangeHrz;		/* 058 */
	uint16_t uMeRangeVrt;		/* 05a */
	bool bFixPredictor;		/* 05c */
	int8_t iCbPicQpOffset;		/* 05d */
	int8_t iCrPicQpOffset;		/* 05e */
	bool bNoBackwardPred;		/* 05f: HEVC */
	bool bColocRef0InL0;		/* 060: AVC, as the next two */
	bool bColocRefIsLT[2];		/* 061 */
	bool bHwRateCtrl;		/* 063 */
	bool bUnk64;			/* 064: 0 */
	bool bUnk65;			/* 065: 1; HEVC */
	bool bConstIntraPred;		/* 066 */
	bool bUseQpTable;		/* 067: always 0; the QP table is switched on by 06c */
	uint8_t uUnk68;
	bool bNoRec;			/* 069: reconstruction not written */
	bool bNoMvOut;			/* 06a */
	bool bQpTabRelative;		/* 06b */
	bool bUnk6c;			/* 06c: use the QP table */
	bool bAutoQp;			/* 06d */
	bool bAutoQpStat;		/* 06e: load the automatic QP limits; uSumCplx is valid */
	bool bCustomLda;		/* 06f */
	bool bLoadLda;			/* 070 */
	bool bScalingList;		/* 071 */
	bool bLoadScalingList;		/* 072 */
	uint32_t uMaxLcuBits;		/* 074 */
	uint16_t uSliceHdrBits;		/* 078: AVC header written ahead by the CPU, 0 for HEVC */
#if ENC_T40
	uint16_t uUnk7a;		/* 07a: width * height * AL_TEncChanParam 46 / 100, in 64x8; cmd a 31:16 */
#endif
	uint16_t uTileFirstCol;		/* 07a: in LCU */
	uint16_t uTileNumCol;		/* 07c */
	uint8_t uNumCore;		/* 07e */
	bool bWppLeft;			/* 07f: WPP: not the first, not the last core */
	bool bWppRight;			/* 080 */
	int32_t iPOC;			/* 084 */
	int32_t iRefAPOC;		/* 088 */
	uint8_t uRefAIdx;		/* 08c */
	uint8_t uUnk8d;
	bool bRefAIsLT;			/* 08e */
	bool bRefAValid;		/* 08f */
	int32_t iRefBPOC;		/* 090 */
	uint8_t uRefBIdx;		/* 094 */
	uint8_t uUnk95;
	bool bRefBIsLT;			/* 096 */
	bool bRefBValid;		/* 097 */
	int32_t iColocPOC;		/* 098 */
	uint32_t uUnk9c;		/* 09c: collocated_ref_idx, low byte */
	int32_t iColocRefPOC[2];	/* 0a0 */
	uint16_t uClipHrz;		/* 0a8 */
	uint16_t uClipVrt;		/* 0aa */
#if ENC_T40
	bool bUnkAc;			/* 0ac: cmd 12 bit 31 */
	bool bForceMvClip;		/* 0ad: bit 30 */
	uint8_t uUnkAe;			/* 0ae: 27:24, minus 1; 4 ... 128 */
	uint32_t uUnkB0;		/* 0b0: cmd 13 7:0; this and the next two only with a certain core */
	uint8_t uFirstCol64;		/* 0b4: cmd 13 23:16: columns of the tile in units of 64 samples */
	uint8_t uLastCol64;		/* 0b5: 31:24 */
#else
	bool bForceMvClip;		/* 0ac */
#endif
	AL_THwRateCtrl tHwRC;		/* 0b0 */
	uint16_t uSliceSize;		/* 0ec */
	uint8_t uSliceSizeUnk;		/* 0ee: 0x20 with uSliceSize */
	uint32_t eGdrMode;		/* 0f0 */
	uint16_t uGdrPos;		/* 0f4 */
	uint8_t uUnkF6;			/* 0f6: 1 */
	uint8_t uUnkF7;			/* 0f7 */
	uint8_t uUnkF8;			/* 0f8: number of left-over bits of a CAVLC header */
	uint32_t uNumLCU;		/* 0fc */
	uint32_t uUnk100;		/* 100: these bits; Enc2 cmd 1f */
	uint32_t uUnk104;
	uint16_t uLcuWidth;		/* 108: picture, in LCU */
	uint16_t uLcuHeight;		/* 10a */
	uint8_t uUnk10c;
	uint8_t uUnk10d;		/* 10d: 0 */
	bool bGMV;			/* 10e */
	int16_t iGMV[2][2];		/* 110 */
	bool bSRD;			/* 118 */
	uint16_t uSRDThreshold;		/* 11a */
	uint8_t uNut;			/* 11c: type of the NAL */
} AL_TSliceParam;
ENC_OFF(AL_TSliceParam, eSrcMode, 0x14);
ENC_OFF(AL_TSliceParam, iSliceQP, 0x28);
ENC_OFF(AL_TSliceParam, eType, 0x30);
ENC_OFF(AL_TSliceParam, uFirstLCU, 0x3c);
ENC_OFF(AL_TSliceParam, uTileWidth, 0x4a);
ENC_OFF(AL_TSliceParam, bLFXTile, 0x53);
ENC_OFF(AL_TSliceParam, uMeRangeHrz, 0x58);
ENC_OFF(AL_TSliceParam, bHwRateCtrl, 0x63);
ENC_OFF(AL_TSliceParam, bNoRec, 0x69);
ENC_OFF(AL_TSliceParam, bLoadScalingList, 0x72);
ENC_OFF(AL_TSliceParam, uSliceHdrBits, 0x78);
ENC_OFF(AL_TSliceParam, uTileFirstCol, ENC_T40 ? 0x7c : 0x7a);
ENC_OFF(AL_TSliceParam, uNumCore, ENC_T40 ? 0x80 : 0x7e);
ENC_OFF(AL_TSliceParam, iPOC, 0x84);
ENC_OFF(AL_TSliceParam, bRefAIsLT, 0x8e);
ENC_OFF(AL_TSliceParam, bRefBIsLT, 0x96);
ENC_OFF(AL_TSliceParam, iColocRefPOC, 0xa0);
ENC_OFF(AL_TSliceParam, bForceMvClip, ENC_T40 ? 0xad : 0xac);
ENC_OFF(AL_TSliceParam, tHwRC, ENC_T40 ? 0xb8 : 0xb0);
ENC_OFF(AL_TSliceParam, uSliceSize, ENC_T40 ? 0xf4 : 0xec);
ENC_OFF(AL_TSliceParam, uGdrPos, ENC_T40 ? 0xfc : 0xf4);
ENC_OFF(AL_TSliceParam, uNumLCU, ENC_T40 ? 0x104 : 0xfc);
ENC_OFF(AL_TSliceParam, uLcuWidth, ENC_T40 ? 0x110 : 0x108);
ENC_OFF(AL_TSliceParam, iGMV, ENC_T40 ? 0x118 : 0x110);
ENC_OFF(AL_TSliceParam, uSRDThreshold, ENC_T40 ? 0x122 : 0x11a);
ENC_SIZE(AL_TSliceParam, ENC_T40 ? 0x128 : 0x120);
#else
/* "cmd n m:l": word of the T41 record. What the whole channel has in common (sizes of TU and CU, entropy mode,
 * tools) goes from the channel parameters into the template: ChanParamToCmdRegs. */
typedef struct {
	uint8_t uMaxCuSize;		/* 000: log2 */
	uint32_t eCodec;		/* 004 */
	bool bLastSlice;		/* 008: cmd 0 bit 31 */
	bool bLastSliceEnc2;		/* 009: cmd 200 bit 31 */
	bool bLowLatInt;		/* 00a: AL_OPT_LOWLAT_INT; cmd 0 and 200 bit 30 */
	uint16_t uPicWidth;		/* 00c: in units of 8 */
	uint16_t uPicHeight;		/* 00e */
	uint8_t uCuQpDeltaDepth;	/* 010: cmd 3 2:0 */
	uint8_t uMaxNumMergeCand;	/* 011: 6:4 */
	bool bEntropyInCore;		/* 012: bit 11 */
	bool bLowLatSync;		/* 013: AL_OPT_LOWLAT_SYNC; bit 12 */
	uint32_t eSrcMode;		/* 014 */
	bool bCompressRec;		/* 018 */
	bool bMMA;			/* 019: AL_OPT_MMA; cmd 2 bit 2 */
	uint8_t uBitDepthLuma;		/* 01a */
	uint8_t uBitDepthChroma;	/* 01b */
	uint32_t eChromaMode;		/* 01c */
	uint8_t uColocatedFromL0;	/* 020: cmd 3 bit 23 */
	bool bDisableIntra;		/* 021: bit 26 */
	bool bTemporalMvp;		/* 022: bit 30; T31: bUnk23 */
	int16_t iSliceQP;		/* 024: ChoosePictureQP writes it; cmd 18 23:16 */
	uint8_t uUnk26;
	bool bWpp;			/* 027 */
	bool bTile;			/* 028 */
	AL_ESliceType eType;		/* 02c: cmd 18 29:28 */
	bool bSkip;			/* 030: bit 30 */
	bool bDependentSlice;		/* 031: bit 31 */
	int8_t iTcOffset;		/* 032: cmd 19 */
	int8_t iBetaOffset;		/* 033 */
	bool bSaoLuma;			/* 034: cmd 19 bit 16, HEVC; AL_TEncChanParam.eEncTools bit 10, reference pictures only */
	bool bSaoChroma;		/* 035: bit 17; AL_OPT_SAO, the same */
	bool bDisableLF;		/* 036: bit 18 */
	uint8_t uCoreId;		/* 037: 21:20 */
	uint32_t uFirstLCU;		/* 038 */
	uint8_t uNumRefIdxL1Minus1;	/* 03c */
	uint8_t uNumRefIdxL0Minus1;	/* 03d */
	uint32_t uLastLCU;		/* 040 */
	bool bRefALongTermFlag;		/* 044 */
	bool bRefBLongTermFlag;		/* 045 */
	uint16_t uTileWidth;		/* 046: in LCU */
	uint16_t uTileHeight;		/* 048 */
	bool bTileLeft;			/* 04a: neighbour cores: cmd 20 24 ... 28 */
	bool bTileTopLeft;		/* 04b */
	bool bTileTopRight;		/* 04c */
	bool bTileTop;			/* 04d */
	bool bTileRight;		/* 04e */
	uint32_t uTileFirstLCU;		/* 050 */
	uint16_t uMeRangeHrz;		/* 054 */
	uint16_t uMeRangeVrt;		/* 056 */
	int8_t iCbPicQpOffset;		/* 058: AL_TEncInfo 18, 19 */
	int8_t iCrPicQpOffset;		/* 059 */
	bool bNoBackwardPred;		/* 05a: HEVC */
	bool bColocRef0InL0;		/* 05b: AVC, as the next two */
	bool bColocRefIsLT[2];		/* 05c */
	bool bHwRateCtrl;		/* 05e: cmd b5 bit 0 */
	bool bUnk5f;			/* 05f: 0; cmd 19 bit 22 */
	bool bNoRec;			/* 060: cmd 82 bit 0 */
	bool bNoMvOut;			/* 061: bit 1 */
	bool bQpTabRelative;		/* 062: cmd 98 bit 3 */
	bool bUseQpTable;		/* 063: bit 0 */
	bool bAutoQp;			/* 064: bit 1 */
	bool bAutoQpStat;		/* 065: bit 2 */
	bool bCustomLda;		/* 066: bit 4 */
	bool bLoadLda;			/* 067: bit 5 */
	bool bScalingList;		/* 068: bit 6 */
	bool bLoadScalingList;		/* 069: bit 7 */
	uint32_t uMaxLcuBits;		/* 06c: cmd 1d */
	uint16_t uSliceHdrBits;		/* 070: cmd 200 25:16 */
	uint16_t uTileFirstCol;		/* 072: in LCU */
	uint16_t uTileNumCol;		/* 074 */
	uint8_t uNumCore;		/* 076 */
	bool bWppLeft;			/* 077 */
	bool bWppRight;			/* 078 */
	int32_t iPOC;			/* 07c: cmd 8 */
	int32_t iRefAPOC;		/* 080 */
	uint8_t uRefAIdx;		/* 084 */
	uint8_t uUnk85;
	bool bRefAIsLT;			/* 086 */
	bool bRefAValid;		/* 087 */
	int32_t iRefBPOC;		/* 088 */
	uint8_t uRefBIdx;		/* 08c */
	uint8_t uUnk8d;
	bool bRefBIsLT;			/* 08e */
	bool bRefBValid;		/* 08f */
	int32_t iColocPOC;		/* 090 */
	uint32_t uUnk94;		/* 094: T31: uUnk9c */
	int32_t iColocRefPOC[2];	/* 098 */
	uint16_t uClipHrz;		/* 0a0: cmd 99 */
	uint16_t uClipVrt;		/* 0a2 */
	bool bForceMvClip;		/* 0a4 */
	AL_THwRateCtrl tHwRC;		/* 0a8: cmd b0 ... b4 */
	uint8_t uMinQP;			/* 0e4: AL_TRCParam, by slice type */
	uint8_t uMaxQP;			/* 0e5 */
	uint16_t uSliceSize;		/* 0e6: cmd 4 */
	uint8_t uSliceSizeUnk;		/* 0e8 */
	uint32_t eGdrMode;		/* 0ec: cmd c0 */
	uint16_t uGdrPos;		/* 0f0 */
	uint8_t uUnkF6;			/* 0f2: cores of the picture, one bit each; names from here to 10a as on T31 */
	uint8_t uUnkF8;			/* 0f3: number of left-over bits of a CAVLC header */
	uint32_t uNumLCU;		/* 0f4 */
	uint32_t uUnk100;		/* 0f8: these bits */
	uint32_t uUnk104;		/* 0fc */
	uint16_t uLcuWidth;		/* 100: picture, in LCU */
	uint16_t uLcuHeight;		/* 102 */
	uint8_t uUnk10c;		/* 104 */
	uint8_t uUnk10d;		/* 105: 0 */
	bool bRdoCostMode;		/* 106: cmd 18 bit 24 */
	bool bSpatialDirect;		/* 107: AL_OPT_SPATIAL_DIRECT; cmd 19 bit 30 */
	bool bSRD;			/* 108: cmd 3a bit 28 */
	uint16_t uSRDThreshold;		/* 10a */
	uint32_t uNut;			/* 10c */
} AL_TSliceParam;
ENC_OFF(AL_TSliceParam, uPicWidth, 0x0c);
ENC_OFF(AL_TSliceParam, eSrcMode, 0x14);
ENC_OFF(AL_TSliceParam, iSliceQP, 0x24);
ENC_OFF(AL_TSliceParam, bWpp, 0x27);
ENC_OFF(AL_TSliceParam, eType, 0x2c);
ENC_OFF(AL_TSliceParam, uCoreId, 0x37);
ENC_OFF(AL_TSliceParam, uLastLCU, 0x40);
ENC_OFF(AL_TSliceParam, uTileWidth, 0x46);
ENC_OFF(AL_TSliceParam, bTileRight, 0x4e);
ENC_OFF(AL_TSliceParam, uTileFirstLCU, 0x50);
ENC_OFF(AL_TSliceParam, bHwRateCtrl, 0x5e);
ENC_OFF(AL_TSliceParam, bLoadScalingList, 0x69);
ENC_OFF(AL_TSliceParam, uSliceHdrBits, 0x70);
ENC_OFF(AL_TSliceParam, bWppRight, 0x78);
ENC_OFF(AL_TSliceParam, bRefAValid, 0x87);
ENC_OFF(AL_TSliceParam, bRefBValid, 0x8f);
ENC_OFF(AL_TSliceParam, uClipHrz, 0xa0);
ENC_OFF(AL_TSliceParam, tHwRC, 0xa8);
ENC_OFF(AL_TSliceParam, uMinQP, 0xe4);
ENC_OFF(AL_TSliceParam, uGdrPos, 0xf0);
ENC_OFF(AL_TSliceParam, uNumLCU, 0xf4);
ENC_OFF(AL_TSliceParam, uLcuWidth, 0x100);
ENC_OFF(AL_TSliceParam, uSRDThreshold, 0x10a);
ENC_SIZE(AL_TSliceParam, 0x110);
#endif

/* ---- JPEG, for JpegParamToCtrlRegs ---- */
typedef struct {
	bool bUnk00;			/* 00: 1 */
	uint8_t LossLess;		/* 01 */
	uint16_t RestartInterval;	/* 02 */
	uint8_t AspectRatioUnit;	/* 04 */
	uint8_t uNumComp;		/* 05 */
	uint32_t eChromaMode;		/* 08 */
#if ENC_T41
	uint16_t uUnk0c;
#endif
	uint16_t uWidth;		/* 0c; T41 0e */
	uint16_t uHeight;		/* 0e */
	uint16_t X_Density;		/* 10 */
	uint16_t Y_Density;		/* 12 */
#if ENC_T41
	uint32_t uPitch;		/* 18 */
	uint32_t eSrcMode;		/* 1c: bit 0 goes into the registers */
#else
	uint16_t uPitch;		/* 14 */
#endif
} AL_TJpegParam;
ENC_SIZE(AL_TJpegParam, ENC_T41 ? 0x20 : 0x18);

#if !ENC_T41
/* ---- stream buffer of a request; one per slice with subframe latency ---- */
typedef struct {
	uint64_t uUserPtr;		/* 00 */
	AL_VADDR pVirt;			/* 08: NULL: no buffer yet */
	AL_PADDR pPhys;			/* 0c */
	int32_t iMaxSize;		/* 10: without the part list */
	int32_t iOffset;		/* 14: moves on with every slice */
	int32_t iStreamPartOffset;	/* 18 */
	int32_t iFirstOffset;		/* 1c */
	AL_VADDR pMVOut;		/* 20: data of AL_TRateCtrlMetaData.pMVBuf or NULL */
} AL_TStreamInfo __attribute__((aligned(8)));
ENC_SIZE(AL_TStreamInfo, 0x28);

/* ---- addresses of a request ---- */
typedef struct {
	AL_TEncPicBufAddrs tSrc;	/* 00 */
	struct {
		AL_PADDR pY, pUV, pMap_Y, pMap_UV;
	} tRef[2];			/* 28 */
	AL_PADDR pRec_Y;		/* 48 */
	AL_PADDR pRec_UV;		/* 4c */
	AL_PADDR pRecMap_Y;		/* 50 */
	AL_PADDR pRecMap_UV;		/* 54 */
	AL_PADDR pColocMV;		/* 58: the hardware gets this + 0x100, as the next */
	AL_PADDR pMV;			/* 5c */
	AL_PADDR pWPP;			/* 60: or slice sizes */
	AL_PADDR pEP1;			/* 64 */
	AL_PADDR pEP3;			/* 68: 0x1420 bytes per core */
	AL_PADDR pCompMap;		/* 6c: AVC on several cores */
	AL_PADDR pCompData;		/* 70 */
	uint8_t uRecIs10bits;		/* 74 */
	uint32_t uRecPitch;		/* 78 */
#if ENC_T40
	uint32_t uRecPitchUV;		/* 7c: from here to uSkipPict 4 bytes more than on T31 */
#endif
	uint8_t uRecFmt;		/* 7c */
	uint8_t uRecMapPitch;		/* 7d */
	AL_TStreamInfo *pStream;	/* 80 */
	AL_VADDR pMV_v;			/* 84 */
	AL_VADDR pWPP_v;		/* 88 */
	AL_VADDR pEP3_v;		/* 8c */
	AL_VADDR pEP1_v;		/* 90 */
	uint32_t uSkipPict[2];		/* 94: from the skipped picture of the channel: physical (cmd 6f), virtual */
#if !ENC_T40
	uint32_t uUnk9c;
#endif
} AL_TPicBufAddrs __attribute__((aligned(8)));
ENC_OFF(AL_TPicBufAddrs, tRef, 0x28);
ENC_OFF(AL_TPicBufAddrs, pRec_Y, 0x48);
ENC_OFF(AL_TPicBufAddrs, uRecIs10bits, 0x74);
ENC_OFF(AL_TPicBufAddrs, pStream, ENC_T40 ? 0x84 : 0x80);
ENC_OFF(AL_TPicBufAddrs, uSkipPict, ENC_T40 ? 0x98 : 0x94);
ENC_SIZE(AL_TPicBufAddrs, 0xa0);
#else
typedef struct {
	uint64_t uUserPtr;		/* 00 */
	AL_VADDR pVirt;			/* 08: NULL: no buffer yet */
	AL_PADDR pPhys;			/* 10 */
	int32_t iMaxSize;		/* 18: without the part list */
	int32_t iOffset;		/* 1c: moves on with every slice */
	int32_t iStreamPartOffset;	/* 20 */
	AL_VADDR pMVOut;		/* 24: last argument of AL_EncChannel_PushStreamBuffer */
} AL_TStreamInfo;
ENC_OFF(AL_TStreamInfo, pPhys, 0x10);
ENC_SIZE(AL_TStreamInfo, 0x28);

typedef struct {
	AL_PADDR pY, pMap_Y;		/* 00 */
	AL_PADDR pUV, pMap_UV;		/* 10: planar: U */
	AL_PADDR pV, pMap_V;		/* 20 */
} AL_TFrmBufAddrs;
typedef struct {
	uint8_t uBitDepth;		/* 00 */
	uint32_t uPitch;		/* 04 */
	uint32_t uPitchUV;		/* 08 */
	uint8_t uFmt;			/* 0c: 2 */
	uint8_t uMapPitch;		/* 0d */
} AL_TFrmBufInfo;
typedef struct {
	AL_TEncPicBufAddrs tSrc;	/* 000 */
	AL_TFrmBufAddrs tRef[2];	/* 050, 080 */
	AL_TFrmBufAddrs tRec;		/* 0b0 */
	AL_PADDR pColocMV;		/* 0e0: the hardware gets this + 0x100, as the next */
	AL_PADDR pMV;			/* 0e8 */
	AL_PADDR pWPP;			/* 0f0: or slice sizes */
	AL_PADDR pEP1;			/* 0f8 */
	AL_PADDR pEP3;			/* 100: 0x1420 bytes per core */
	AL_PADDR pCompMap;		/* 108: AVC on several cores */
	AL_PADDR pCompData;		/* 110 */
	AL_TFrmBufInfo tRecInfo;	/* 118 */
	AL_TStreamInfo *pStream;	/* 128 */
	AL_VADDR pMV_v;			/* 12c */
	AL_VADDR pWPP_v;		/* 130 */
	AL_VADDR pEP3_v;		/* 134 */
	AL_VADDR pEP1_v;		/* 138 */
	AL_PADDR uSkipPict;		/* 140: cmd 38 */
	uint64_t uUnk148;
} AL_TPicBufAddrs;
ENC_OFF(AL_TPicBufAddrs, tRef, 0x50);
ENC_OFF(AL_TPicBufAddrs, tRec, 0xb0);
ENC_OFF(AL_TPicBufAddrs, pColocMV, 0xe0);
ENC_OFF(AL_TPicBufAddrs, pCompData, 0x110);
ENC_OFF(AL_TPicBufAddrs, tRecInfo, 0x118);
ENC_OFF(AL_TPicBufAddrs, pStream, 0x128);
ENC_OFF(AL_TPicBufAddrs, uSkipPict, 0x140);
ENC_SIZE(AL_TPicBufAddrs, 0x150);
#endif

/* ---- status of a slice, read from the registers and added up ---- */
typedef struct {
	bool bLcuOverflow;		/* 00 */
	bool bBufOverflow;		/* 01 */
	bool bIntermOverflow;		/* 02 */
	uint32_t uNumLCUs;		/* 04 */
	uint32_t uNumBytes;		/* 08 */
	uint32_t uNumBins;		/* 0c */
	uint32_t uUnk10;		/* 10: status 12e, 16 bits */
	uint32_t uUnk14;		/* 14: status 10c */
	uint32_t uUnk18;		/* 18: status 110 */
	uint32_t uNumIntra;		/* 1c */
	uint32_t uNumSkip;		/* 20 */
	uint32_t uNumCU8x8;		/* 24 */
	uint32_t uNumCU16x16;		/* 28 */
	uint32_t uNumCU32x32;		/* 2c */
	uint32_t uNumCU64x64;		/* 30 */
	uint32_t uSumCplx;		/* 34 */
	int32_t iSumQP;			/* 38 */
	int16_t iSliceQP;		/* 3c */
	int16_t iMinQP;			/* 3e: starts with 0x7fff */
	int16_t iMaxQP;			/* 40 */
	int16_t iUnk42;			/* 42: status 13a */
#if ENC_T40
	uint32_t uUnk44;		/* 44: status 13c */
	uint32_t uUnk48[2];		/* 48: status 18c, 188 */
	uint32_t uUnk50[6];		/* 50: status 140 ... 154 */
	uint64_t uUnk60;		/* 68: status 158 high, 15c low; the name is T31's */
	uint64_t uUnk68;		/* 70: status 160 high, 164 low */
	uint32_t uUnk78[2];		/* 78: status 170, 174 */
	uint32_t uJpegStatus;		/* 80 */
#else
	uint32_t uUnk44[7];		/* 44: status 13c ... 154 */
	uint64_t uUnk60;		/* 60: status 158 high, 15c low */
	uint64_t uUnk68;		/* 68: status 160 high, 164 low */
	uint32_t uJpegStatus;		/* 70 */
#endif
} AL_TEncSliceStatus __attribute__((aligned(8)));
ENC_OFF(AL_TEncSliceStatus, uNumIntra, 0x1c);
ENC_OFF(AL_TEncSliceStatus, iSliceQP, 0x3c);
ENC_OFF(AL_TEncSliceStatus, uUnk44, 0x44);
ENC_OFF(AL_TEncSliceStatus, uUnk60, ENC_T40 ? 0x68 : 0x60);
ENC_OFF(AL_TEncSliceStatus, uJpegStatus, ENC_T40 ? 0x80 : 0x70);
ENC_SIZE(AL_TEncSliceStatus, ENC_T40 ? 0x88 : 0x78);

/* ---- request of a channel; 19 per channel; belongs to the scheduler ---- */
typedef struct {
	int32_t iCore, iModule;		/* module 0 Enc1, 1 Enc2 */
} AL_TModule;
typedef struct {
	AL_TModule tModules[16];
	int32_t iCount;			/* 80 */
} AL_TModuleArray;
typedef struct {
	AL_TModuleArray tRun;		/* 00: to start */
	int32_t iPending[2];		/* 84: interrupts to come, by module */
	AL_TModuleArray tWait;		/* 8c */
} AL_TEncStep;
ENC_SIZE(AL_TEncStep, 0x110);
ENC_OFF(AL_TEncStep, tWait, 0x8c);

#if ENC_T31
typedef struct {
	AL_TEncInfo tEncInfo;		/* 000 */
	AL_TPictureInfo tPicInfo;	/* 020 */
	AL_TRefInfo tRefInfo;		/* 054 */
	uint32_t uUnk16c;
	AL_TSliceParam tSlice;		/* 170 */
	uint8_t uRecIdx;		/* 290: frame buffers: 0xff none */
	uint8_t uRefIdx[2];		/* 291 */
	uint8_t uColocIdx;		/* 293 */
	AL_TPicBufAddrs tAddrs;		/* 298 */
	AL_TStreamInfo tStreams[32];	/* 338 */
	void *hInterm;			/* 838 */
	uint64_t uSlicesDone;		/* 840 */
	uint16_t uNextSlice;		/* 848 */
	uint8_t uUnk84a[2];
	AL_TEncStep tSteps[2];		/* 84c */
	int32_t iNumSteps;		/* a6c */
	int32_t iStep;			/* a70 */
	uint8_t uUnkA74[4];
	uint32_t *pCmd[16];		/* a78: command lists, by core */
	AL_PADDR pCmdPhys[16];		/* ab8 */
	AL_TEncPicStatus tStatus;	/* af8 */
	AL_TEncSliceStatus tSliceStatus; /* bd8 */
	uint32_t uTraceNum;		/* c50 */
} AL_TEncRequest;
ENC_OFF(AL_TEncRequest, tPicInfo, 0x20);
ENC_OFF(AL_TEncRequest, tRefInfo, 0x54);
ENC_OFF(AL_TEncRequest, tSlice, 0x170);
ENC_OFF(AL_TEncRequest, uRecIdx, 0x290);
ENC_OFF(AL_TEncRequest, tAddrs, 0x298);
ENC_OFF(AL_TEncRequest, tStreams, 0x338);
ENC_OFF(AL_TEncRequest, hInterm, 0x838);
ENC_OFF(AL_TEncRequest, tSteps, 0x84c);
ENC_OFF(AL_TEncRequest, iNumSteps, 0xa6c);
ENC_OFF(AL_TEncRequest, pCmd, 0xa78);
ENC_OFF(AL_TEncRequest, tStatus, 0xaf8);
ENC_OFF(AL_TEncRequest, tSliceStatus, 0xbd8);
ENC_OFF(AL_TEncRequest, uTraceNum, 0xc50);
ENC_SIZE(AL_TEncRequest, 0xc58);
#endif

/* ---- rate control and GOP manager, members of the channel ----
 * contents, slots and AL_RateCtrl_Init, AL_GopMngr_Init: avpu/rc/enc_rc_types.h */
void AL_RateCtrl_ExtractStatistics(const AL_TEncSliceStatus *st, AL_RateCtrl_Statistics *out);
typedef struct AL_TRateCtrl AL_TRateCtrl;
typedef struct AL_TGopMngr AL_TGopMngr;


#endif
