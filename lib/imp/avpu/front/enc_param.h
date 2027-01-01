// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Encoder library, T31, T40 and T41: channel parameters and settings.
 * Offsets are the ones the library uses itself in its settings dump. */
#ifndef ENC_PARAM_H
#define ENC_PARAM_H

#include "enc_base.h"

/* ---- codec, profile, picture format ---- */
#define AL_CODEC_AVC		0
#define AL_CODEC_HEVC		1
#define AL_CODEC_JPEG		4
#define AL_GET_CODEC(profile)		((uint32_t)(profile) >> 24)
#define AL_GET_PROFILE_IDC(profile)	((profile) & 0xff)
#define AL_IS_AVC(profile)		(AL_GET_CODEC(profile) == AL_CODEC_AVC)
#define AL_IS_HEVC(profile)		(AL_GET_CODEC(profile) == AL_CODEC_HEVC)
#define AL_IS_JPEG(profile)		(AL_GET_CODEC(profile) == AL_CODEC_JPEG)
/* of an AVC profile: constraint_set3 of the high profiles, or CAVLC 4:4:4 */
#define AL_AVC_IS_INTRA(profile)	(((profile) & 0xff) == 0x2c || ((profile) & 0x800))
#define AL_PROFILE_JPEG_LOSSLESS	0x4000003

/* ePicFormat: 3:0 luma depth, 7:4 chroma depth, 11:8 chroma mode */
#define AL_GET_BITDEPTH_LUMA(f)		((f) & 0xf)
#define AL_GET_BITDEPTH_CHROMA(f)	(((f) >> 4) & 0xf)
#define AL_GET_CHROMA_MODE(f)		(((f) >> 8) & 0xf)
#define AL_CHROMA_4_0_0		0
#define AL_CHROMA_4_2_0		1
#define AL_CHROMA_4_2_2		2
#define AL_CHROMA_4_4_4		3

/* eSrcMode: 0 compressed, 3:1 storage */
#define AL_GET_SRC_COMP(m)		((m) & 1)
#define AL_GET_SRC_FMT(m)		(((m) >> 1) & 7)

#define AL_VM_PROGRESSIVE	0	/* eVideoMode */
#define AL_MAX_ENC_SLICE	200

typedef enum {
	AL_SLICE_B = 0,
	AL_SLICE_P = 1,
	AL_SLICE_I = 2,
	AL_SLICE_SKIP = 7,
	AL_SLICE_REPEAT = 8,
	AL_SLICE_MAX_ENUM = ENC_T41 ? 10 : 9,
} AL_ESliceType;

/* eEncOptions */
#define AL_OPT_QP_TAB_RELATIVE		0x00000001
#define AL_OPT_FIX_PREDICTOR		0x00000002
#define AL_OPT_CUSTOM_LDA		0x00000004
#define AL_OPT_ENABLE_AUTO_QP		0x00000008
#define AL_OPT_ADAPT_AUTO_QP		0x00000010
#define AL_OPT_COMPRESS			0x00000020	/* reference frames */
#define AL_OPT_FORCE_REC		0x00000040
#define AL_OPT_FORCE_MV_OUT		0x00000080
#define AL_OPT_LOWLAT_SYNC		0x00000100
#define AL_OPT_LOWLAT_INT		0x00000200
#define AL_OPT_L2_CACHE			0x00000800	/* T40 */
#define AL_OPT_HIGH_FREQ		0x00002000
#define AL_OPT_SRD			0x00008000	/* with uSRDThreshold; not on T40 */
#define AL_OPT_FORCE_MV_CLIP		0x00020000	/* with uClipHrzRange, uClipVrtRange */
#define AL_OPT_RDO_COST_MODE		0x00040000
#define AL_OPT_MMA			0x01000000	/* T41: reference frames in rings */

/* eEncTools */
#define AL_OPT_WPP			0x00000001
#define AL_OPT_TILE			0x00000002
#define AL_OPT_LF			0x00000004
#define AL_OPT_LF_X_SLICE		0x00000008
#define AL_OPT_LF_X_TILE		0x00000010
#define AL_OPT_SCL_LST			0x00000020
#define AL_OPT_CONST_INTRA_PRED		0x00000040
#define AL_OPT_TRANSFO_SKIP		0x00000080
#define AL_OPT_SAO			(ENC_T41 ? 0x00000200 : 0)
#define AL_OPT_PCM			0x00000800
#define AL_OPT_SPATIAL_DIRECT		0x00004000	/* T41 */

/* uSpsParam, uPpsParam */
#define AL_SPS_LOG2_MAX_POC_MASK	0x0000000f
#define AL_SPS_LOG2_MAX_FRAME_NUM_MASK	0x000000f0
#define AL_SPS_NUM_LT_REF		0x000fc000	/* all set: long term references */
#define AL_SPS_TEMPORAL_MVP_EN_FLAG	0x00100000
#define AL_PPS_ENABLE_REORDERING	0x00000001
#define AL_PPS_CABAC_INIT_PRES_FLAG	0x00000002
#define AL_PPS_DBF_OVR_EN_FLAG		0x00000004
#define AL_PPS_SLICE_SEG_EN_FLAG	0x00000008
#define AL_PPS_NUM_ACT_REF_L0		0x000000f0	/* filled in by AL_EncChannel_Init */
#define AL_PPS_NUM_ACT_REF_L1		0x00000f00
#define AL_PPS_OVERRIDE_LF		0x00001000
#define AL_PPS_DISABLE_LF		0x00002000
#define AL_PPS_SLICE_CHROMA_QP_OFFSET	0x00004000	/* T40, T41 */

#define AL_MODE_CAVLC	0
#define AL_MODE_CABAC	1

/* eLdaCtrlMode */
#define AL_DEFAULT_LDA	0
#define AL_CUSTOM_LDA	1
#define AL_DYNAMIC_LDA	2
#define AL_AUTO_LDA	3
#define AL_LOAD_LDA	0x80

/* ---- rate control ---- */
typedef enum {
	AL_RC_CONST_QP = 0,
	AL_RC_CBR = 1,
	AL_RC_VBR = 2,
	AL_RC_LOW_LATENCY = 3,
	AL_RC_CAPPED_VBR = 4,
	AL_RC_CAPPED_QUALITY = 8,	/* T31 only */
	AL_RC_BYPASS = 0x3f,
} AL_ERateCtrlMode;

/* eOptions of AL_TRCParam */
#define AL_RC_OPT_SCN_CHG_RES		0x01
#define AL_RC_OPT_DELAYED		0x02
#define AL_RC_OPT_STATIC_SCENE		0x04
#define AL_RC_OPT_ENABLE_SKIP		0x08
#define AL_RC_OPT_SC_PREVENTION		0x10

#if ENC_T41
typedef struct {
	AL_ERateCtrlMode eRCMode;	/* 00 */
	uint32_t uInitialRemDelay;	/* 04: 90 kHz */
	uint32_t uCPBSize;		/* 08: 90 kHz */
	uint16_t uFrameRate;		/* 0c */
	uint16_t uClkRatio;		/* 0e: 1000 or 1001 */
	uint32_t uTargetBitRate;	/* 10 */
	uint32_t uMaxBitRate;		/* 14 */
	uint32_t uMaxConsecSkip;	/* 18 */
	int16_t iInitialQP;		/* 1c */
	int16_t iMinQP[3];		/* 1e: by AL_ESliceType, as iMaxQP */
	int16_t iMaxQP[3];		/* 24 */
	int16_t uIPDelta;		/* 2a */
	int16_t uPBDelta;		/* 2c */
	bool bUseGoldenRef;		/* 2e */
	int16_t uPGoldenDelta;		/* 30 */
	int16_t uGoldenRefFrequency;	/* 32 */
	uint32_t eOptions;		/* 34 */
	uint32_t uNumPel;		/* 38 */
	uint16_t uMinPSNR;		/* 3c: 1/100 dB */
	uint16_t uMaxPSNR;		/* 3e */
	uint16_t uMaxPelVal;		/* 40 */
	uint32_t pMaxPictureSize[3];	/* 44: by AL_ESliceType; not 0: hardware rate control */
} AL_TRCParam;
ENC_OFF(AL_TRCParam, iInitialQP, 0x1c);
ENC_OFF(AL_TRCParam, uPGoldenDelta, 0x30);
ENC_OFF(AL_TRCParam, pMaxPictureSize, 0x44);
ENC_SIZE(AL_TRCParam, 0x50);
#else
typedef struct {
	AL_ERateCtrlMode eRCMode;	/* 00 */
	uint32_t uInitialRemDelay;	/* 04: 90 kHz */
	uint32_t uCPBSize;		/* 08: 90 kHz */
	uint16_t uFrameRate;		/* 0c */
	uint16_t uClkRatio;		/* 0e: 1000 or 1001 */
	uint32_t uTargetBitRate;	/* 10 */
	uint32_t uMaxBitRate;		/* 14 */
	int16_t iInitialQP;		/* 18 */
	int16_t iMinQP;			/* 1a */
	int16_t iMaxQP;			/* 1c */
	int16_t uIPDelta;		/* 1e */
	int16_t uPBDelta;		/* 20 */
	bool bUseGoldenRef;		/* 22 */
	int16_t uPGoldenDelta;		/* 24 */
	int16_t uGoldenRefFrequency;	/* 26 */
	uint32_t eOptions;		/* 28 */
	uint32_t uNumPel;		/* 2c */
	uint16_t uMaxPSNR;		/* 30: 1/100 dB */
	uint16_t uMaxPelVal;		/* 32 */
	uint32_t pMaxPictureSize[3];	/* 34: by AL_ESliceType; not 0: hardware rate control */
} AL_TRCParam;
ENC_OFF(AL_TRCParam, iInitialQP, 0x18);
ENC_OFF(AL_TRCParam, uPGoldenDelta, 0x24);
ENC_OFF(AL_TRCParam, pMaxPictureSize, 0x34);
ENC_SIZE(AL_TRCParam, 0x40);
#endif

typedef enum {
	AL_GOP_FLAG_B_ONLY = 1,
	AL_GOP_MODE_DEFAULT = 2,
	AL_GOP_MODE_PYRAMIDAL = 4,
	AL_GOP_FLAG_LOW_DELAY = 8,
	AL_GOP_MODE_LOW_DELAY_P = 8,
	AL_GOP_MODE_LOW_DELAY_B = 9,
	AL_GOP_MODE_ADAPTIVE = 0x10,
	AL_GOP_MODE_BYPASS = 0x20,
} AL_EGopCtrlMode;

#define AL_GDR_OFF		0
#define AL_GDR_VERTICAL		2
#define AL_GDR_HORIZONTAL	3

typedef struct {
	AL_EGopCtrlMode eMode;		/* 00 */
	uint16_t uGopLength;		/* 04 */
	uint8_t uNumB;			/* 06 */
	uint8_t uFreqGoldenRef;		/* 07 */
	uint32_t uFreqIDR;		/* 08: 0x7fffffff: first picture only */
	bool bEnableLT;			/* 0c */
#if ENC_T41
	bool bWriteAvcHdrSvcExt;	/* 0d */
	bool bLTRC;			/* 0e */
	uint32_t uFreqLT;		/* 10 */
	uint32_t eGdrMode;		/* 14 */
	uint32_t uFreqRP;		/* 18: pictures between two refreshes (GDR) */
#else
	bool bLTRC;			/* 0d */
	uint32_t uFreqLT;		/* 10 */
	uint32_t eGdrMode;		/* 14 */
#endif
	int8_t tempDQP[4];		/* 18; T41 1c */
} AL_TGopParam;
ENC_OFF(AL_TGopParam, uFreqLT, 0x10);
ENC_SIZE(AL_TGopParam, ENC_T41 ? 0x20 : 0x1c);

/* ---- channel ---- */
#if ENC_T41
typedef struct {
	int32_t iLayerID;		/* 000 */
	uint16_t uEncWidth;		/* 004 */
	uint16_t uEncHeight;		/* 006 */
	uint16_t uSrcWidth;		/* 008 */
	uint16_t uSrcHeight;		/* 00a */
	uint32_t eVideoMode;		/* 00c */
	uint32_t ePicFormat;		/* 010 */
	bool bVideoFullRange;		/* 014 */
	uint32_t eSrcMode;		/* 018 */
	uint8_t uSrcBitDepth;		/* 01c */
	uint32_t eProfile;		/* 020 */
	uint8_t uLevel;			/* 024 */
	uint8_t uTier;			/* 025 */
	uint32_t uSpsParam;		/* 028 */
	uint32_t uPpsParam;		/* 02c */
	bool bForcePpsIdToZero;		/* 030 */
	uint32_t eEncOptions;		/* 034 */
	uint32_t eEncTools;		/* 038 */
	int8_t iBetaOffset;		/* 03c */
	int8_t iTcOffset;		/* 03d */
	int8_t iCbSliceQpOffset;	/* 03e */
	int8_t iCrSliceQpOffset;	/* 03f */
	int8_t iCbPicQpOffset;		/* 040 */
	int8_t iCrPicQpOffset;		/* 041 */
	uint8_t WeightedPred;		/* 042 */
	bool Direct8x8Infer;		/* 043 */
	uint8_t uCuQPDeltaDepth;	/* 044 */
	uint8_t uCabacInitIdc;		/* 045 */
	uint8_t uNumCore;		/* 046: 0: chosen at creation */
	uint16_t uSliceSize;		/* 048 */
	uint16_t uNumSlices;		/* 04a */
	uint16_t uClipHrzRange;		/* 04c */
	uint16_t uClipVrtRange;		/* 04e */
	uint32_t iQPTableDepth;		/* 050 */
	int16_t pMeRange[2][2];		/* 054: [B, P][horizontal, vertical], -1: largest */
	uint8_t uMaxCuSize;		/* 05c: log2, as the next three */
	uint8_t uMinCuSize;		/* 05d */
	uint8_t uMaxTuSize;		/* 05e */
	uint8_t uMinTuSize;		/* 05f */
	uint8_t uMaxTransfoDepthIntra;	/* 060 */
	uint8_t uMaxTransfoDepthInter;	/* 061 */
	bool StrongIntraSmooth;		/* 062 */
	uint32_t eEntropyMode;		/* 064 */
	uint8_t LossLess;		/* 068: JPEG, as the next five */
	uint16_t RestartInterval;	/* 06a */
	uint8_t AspectRatioUnit;	/* 06c */
	uint16_t X_Density;		/* 06e */
	uint16_t Y_Density;		/* 070 */
	uint8_t uQuantTable[2][64];	/* 072: luma, chroma; for quality 50, scaled by the scheduler */
	uint8_t uSRDThreshold;		/* 0f2 */
	AL_TRCParam tRCParam;		/* 0f4 */
	AL_TGopParam tGopParam;		/* 144 */
	bool bNonRealtime;		/* 164 */
	bool bSubframeLatency;		/* 165 */
	uint32_t eLdaCtrlMode;		/* 168 */
	int32_t LdaFactors[6];		/* 16c */
	uint16_t uMVVRange;		/* 184 */
	int8_t MaxNumMergeCand;		/* 186 */
	bool bUseUniformSliceType;	/* 187 */
	uint32_t eStartCodeBytesAligned; /* 188 */
} AL_TEncChanParam;
ENC_OFF(AL_TEncChanParam, eProfile, 0x20);
ENC_OFF(AL_TEncChanParam, uPpsParam, 0x2c);
ENC_OFF(AL_TEncChanParam, eEncTools, 0x38);
ENC_OFF(AL_TEncChanParam, uCuQPDeltaDepth, 0x44);
ENC_OFF(AL_TEncChanParam, uSliceSize, 0x48);
ENC_OFF(AL_TEncChanParam, pMeRange, 0x54);
ENC_OFF(AL_TEncChanParam, uMaxCuSize, 0x5c);
ENC_OFF(AL_TEncChanParam, eEntropyMode, 0x64);
ENC_OFF(AL_TEncChanParam, X_Density, 0x6e);
ENC_OFF(AL_TEncChanParam, uSRDThreshold, 0xf2);
ENC_OFF(AL_TEncChanParam, tRCParam, 0xf4);
ENC_OFF(AL_TEncChanParam, tGopParam, 0x144);
ENC_OFF(AL_TEncChanParam, bSubframeLatency, 0x165);
ENC_OFF(AL_TEncChanParam, uMVVRange, 0x184);
ENC_SIZE(AL_TEncChanParam, 0x18c);
#else
/* offsets of T31; T40 has 2 more bytes at 46, so pMeRange and everything behind it move */
typedef struct {
	int32_t iLayerID;		/* 00 */
	uint16_t uEncWidth;		/* 04 */
	uint16_t uEncHeight;		/* 06 */
	uint16_t uSrcWidth;		/* 08 */
	uint16_t uSrcHeight;		/* 0a */
	uint32_t eVideoMode;		/* 0c */
	uint32_t ePicFormat;		/* 10 */
	uint32_t eSrcMode;		/* 14 */
	uint8_t uSrcBitDepth;		/* 18 */
	uint32_t eProfile;		/* 1c */
	uint8_t uLevel;			/* 20 */
	uint8_t uTier;			/* 21 */
	uint32_t uSpsParam;		/* 24 */
	uint32_t uPpsParam;		/* 28 */
	uint32_t eEncOptions;		/* 2c */
	uint32_t eEncTools;		/* 30 */
	int8_t iBetaOffset;		/* 34 */
	int8_t iTcOffset;		/* 35 */
	int8_t iCbSliceQpOffset;	/* 36 */
	int8_t iCrSliceQpOffset;	/* 37 */
	int8_t iCbPicQpOffset;		/* 38 */
	int8_t iCrPicQpOffset;		/* 39 */
	uint8_t uCuQPDeltaDepth;	/* 3a */
	uint8_t uCabacInitIdc;		/* 3b */
	uint8_t uNumCore;		/* 3c: 0: chosen at creation */
	uint16_t uSliceSize;		/* 3e */
	uint16_t uNumSlices;		/* 40 */
	uint16_t uClipHrzRange;		/* 42 */
	uint16_t uClipVrtRange;		/* 44 */
#if ENC_T40
	uint8_t uL2CacheTolerance;	/* percent */
#endif
	int16_t pMeRange[2][2];		/* 46: [B, P][horizontal, vertical], -1: largest */
	uint8_t uMaxCuSize;		/* 4e: log2, as the next three */
	uint8_t uMinCuSize;		/* 4f */
	uint8_t uMaxTuSize;		/* 50 */
	uint8_t uMinTuSize;		/* 51 */
	uint8_t uMaxTransfoDepthIntra;	/* 52 */
	uint8_t uMaxTransfoDepthInter;	/* 53 */
	uint32_t eEntropyMode;		/* 54 */
	uint32_t eWPMode;		/* 58 */
	bool bUseGMV;			/* 5c */
	uint8_t LossLess;		/* 5d: JPEG, as the next four */
	uint16_t RestartInterval;	/* 5e */
	uint8_t AspectRatioUnit;	/* 60 */
	uint16_t X_Density;		/* 62 */
	uint16_t Y_Density;		/* 64 */
	uint8_t uSRDThreshold;		/* 66 */
	AL_TRCParam tRCParam;		/* 68 */
	AL_TGopParam tGopParam;		/* a8 */
	bool bSubframeLatency;		/* c4 */
	uint32_t eLdaCtrlMode;		/* c8 */
	int32_t LdaFactors[6];		/* cc */
	int8_t MaxNumMergeCand;		/* e4 */
	uint32_t uWatermark[2];		/* e8: hidden watermark, left out: always 0 */
} AL_TEncChanParam;
ENC_OFF(AL_TEncChanParam, eProfile, 0x1c);
ENC_OFF(AL_TEncChanParam, uPpsParam, 0x28);
ENC_OFF(AL_TEncChanParam, uSliceSize, 0x3e);
ENC_OFF(AL_TEncChanParam, pMeRange, ENC_T40 ? 0x48 : 0x46);
ENC_OFF(AL_TEncChanParam, uMaxCuSize, ENC_T40 ? 0x50 : 0x4e);
ENC_OFF(AL_TEncChanParam, eEntropyMode, ENC_T40 ? 0x58 : 0x54);
ENC_OFF(AL_TEncChanParam, X_Density, ENC_T40 ? 0x66 : 0x62);
ENC_OFF(AL_TEncChanParam, tRCParam, ENC_T40 ? 0x6c : 0x68);
ENC_OFF(AL_TEncChanParam, tGopParam, ENC_T40 ? 0xac : 0xa8);
ENC_OFF(AL_TEncChanParam, bSubframeLatency, ENC_T40 ? 0xc8 : 0xc4);
ENC_OFF(AL_TEncChanParam, MaxNumMergeCand, ENC_T40 ? 0xe8 : 0xe4);
ENC_SIZE(AL_TEncChanParam, ENC_T40 ? 0xf4 : 0xf0);
#endif

/* ---- settings of an encoder ---- */
#define MAX_NUM_LAYER		1
#define AL_FILLER_DISABLE	0
#define AL_FILLER_ENC		1
#define AL_FILLER_APP		2
/* uEnableSEI */
#define AL_SEI_BP		0x01	/* buffering period */
#define AL_SEI_PT		0x02	/* picture timing */
#define AL_SEI_RP		0x04	/* recovery point */
#define AL_SEI_MDCV		0x08	/* mastering display colour volume */
#define AL_SEI_CLL		0x10	/* content light level */
#define AL_SEI_UDU		0x20	/* T40: user data of the settings */
/* eAspectRatio */
#define AL_ASPECT_RATIO_4_3	2
#define AL_ASPECT_RATIO_16_9	3
#define AL_ASPECT_RATIO_NONE	4
#define AL_SCL_FLAT		0
#define AL_SCL_DEFAULT		1
#define AL_SCL_CUSTOM		2
#define AL_SCL_BY_CODEC		3	/* AVC flat, HEVC default */
#define AL_QP_CTRL_NONE		0
#define AL_QP_CTRL_AUTO		1
#define AL_QP_CTRL_ADAPTIVE_AUTO 2
#define AL_QP_TABLE_NONE	0
#define AL_QP_TABLE_RELATIVE	1
#define AL_QP_TABLE_ABSOLUTE	2

#if ENC_T41
/* number of codes by length, then the symbols: luma, chroma */
typedef struct {
	uint8_t uDcBits[2][16];
	uint8_t uAcBits[2][16];
	uint8_t uDcVal[2][12];
	uint8_t uAcVal[2][162];
} AL_TJpegHuffman;
ENC_SIZE(AL_TJpegHuffman, 0x19c);
#endif

/* offsets of T31; from bEnableAUD on T40 adds 4, T41 9c */
typedef struct {
	AL_TEncChanParam tChParam[MAX_NUM_LAYER];	/* 000 */
	bool bEnableAUD;				/* 0f0 */
	uint32_t eEnableFillerData;			/* 0f4 */
	uint32_t uEnableSEI;				/* 0f8 */
#if ENC_T41
	uint32_t eColourDescription;			/* 198 */
	uint32_t eTransferCharacteristics;		/* 19c */
	uint32_t eColourMatrixCoeffs;			/* 1a0 */
	uint32_t eAspectRatio;				/* 1a4 */
#else
	uint32_t eAspectRatio;				/* 0fc */
	uint32_t eColourDescription;			/* 100 */
	uint32_t eTransferCharacteristics;		/* 104 */
	uint32_t eColourMatrixCoeffs;			/* 108 */
#endif
	uint32_t eScalingList;				/* 10c */
	bool bDependentSlice;				/* 110 */
	bool bDisIntra;					/* 111 */
	bool bForceLoad;				/* 112 */
	uint16_t uClipHrzRange;				/* 114 */
	uint16_t uClipVrtRange;				/* 116 */
	uint32_t eQpCtrlMode;				/* 118 */
	uint32_t eQpTableMode;				/* 11c */
	int32_t NumView;				/* 120 */
	int32_t NumLayer;				/* 124 */
	uint8_t ScalingList[4][6][64];			/* 128 */
	uint8_t SclFlag[4][6];				/* 728 */
	uint8_t DcCoeff[8];				/* 740 */
#if ENC_T41
	bool DcCoeffFlag;				/* 7e4: for all of DcCoeff */
	bool bEnableWatchdog;				/* 7e5 */
	uint32_t eHuffmanMode;				/* 7e8: 0: the standard tables */
	AL_TJpegHuffman tHuffman;			/* 7ec */
	bool bHuffmanSingleTable;			/* 988 */
	uint32_t eJpegQuantTableMode;			/* 98c: 0: the standard tables */
	bool bDiagnostic;				/* 990: check the QP tables */
#else
	uint8_t DcCoeffFlag[8];				/* 748 */
	bool bEnableWatchdog;				/* 750 */
#if ENC_T40
	/* user data for the stream with AL_SEI_UDU, see AL_Encode_SetSei() */
	uint8_t *pUserDataUuid;				/* 758: 16 bytes */
	uint8_t *pUserData;				/* 75c */
	int32_t iUserDataSize;				/* 760 */
	bool bUserDataAlways;				/* 764: not only behind parameter sets */
#endif
#endif
} AL_TEncSettings;
ENC_OFF(AL_TEncSettings, bEnableAUD, ENC_T41 ? 0x18c : ENC_T40 ? 0xf4 : 0xf0);
ENC_OFF(AL_TEncSettings, bDependentSlice, ENC_T41 ? 0x1ac : ENC_T40 ? 0x114 : 0x110);
ENC_OFF(AL_TEncSettings, uClipHrzRange, ENC_T41 ? 0x1b0 : ENC_T40 ? 0x118 : 0x114);
ENC_OFF(AL_TEncSettings, ScalingList, ENC_T41 ? 0x1c4 : ENC_T40 ? 0x12c : 0x128);
ENC_OFF(AL_TEncSettings, SclFlag, ENC_T41 ? 0x7c4 : ENC_T40 ? 0x72c : 0x728);
ENC_OFF(AL_TEncSettings, DcCoeff, ENC_T41 ? 0x7dc : ENC_T40 ? 0x744 : 0x740);
ENC_OFF(AL_TEncSettings, bEnableWatchdog, ENC_T41 ? 0x7e5 : ENC_T40 ? 0x754 : 0x750);
ENC_SIZE(AL_TEncSettings, ENC_T41 ? 0x994 : ENC_T40 ? 0x768 : 0x754);

typedef struct {
	bool bHasMDCV;				/* 00 */
	uint32_t tMDCV[6];			/* 04: 3 primaries and white point as u16 x, y; max, min */
	bool bHasCLL;				/* 1c */
	uint16_t uMaxContentLightLevel;		/* 1e, order as in the message */
	uint16_t uMaxFrameAverageLightLevel;	/* 20 */
} AL_THDRSEIs;
ENC_OFF(AL_THDRSEIs, bHasCLL, 0x1c);
ENC_SIZE(AL_THDRSEIs, 0x24);

void AL_Settings_SetDefaults(AL_TEncSettings *s);
void AL_Settings_SetDefaultParam(AL_TEncSettings *s);
void AL_Settings_SetDefaultRCParam(AL_TRCParam *rc);
int AL_Settings_CheckValidity(AL_TEncSettings *s, AL_TEncChanParam *ch, void *out_FILE);
int AL_Settings_CheckCoherency(AL_TEncSettings *s, AL_TEncChanParam *ch, TFourCC fourcc, void *out_FILE);

#endif
