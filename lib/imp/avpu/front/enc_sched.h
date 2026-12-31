// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Encoder library, T31, T40 and T41: what front end, scheduler and rate control tell each other about a picture */
#ifndef ENC_SCHED_H
#define ENC_SCHED_H

#include "enc_param.h"

/* ---- frame and request, front end -> scheduler ---- */

/* eEncOptions of AL_TEncInfo */
#define AL_OPT_USE_QP_TABLE		0x0001
#define AL_OPT_FORCE_LOAD		0x0002
#define AL_OPT_USE_L2_CACHE		0x0004	/* T40 */
#define AL_OPT_DISABLE_INTRA		0x0008
#define AL_OPT_DEPENDENT_SLICES		0x0010

typedef struct {
	uint32_t eEncOptions;		/* 00 */
#if ENC_T41
	uint8_t uPpsId;			/* 04: set on T41 only */
	int16_t iPpsQP;			/* 06: always 26 */
	uint64_t UserParam;		/* 08: index of the front end's frame info */
	uint64_t SrcHandle;		/* 10: AL_TBuffer * of the source */
	int8_t iQp1Offset;		/* 18: Cb */
	int8_t iQp2Offset;		/* 19: Cr */
#else
	int16_t iPpsQP;			/* 04: always 26 */
	int16_t iUnk06;
	int16_t iGMV[2][2];		/* 08: [reference A, B][x, y] */
	uint64_t UserParam;		/* 10: index of the front end's frame info */
	uint64_t SrcHandle;		/* 18: AL_TBuffer * of the source */
#endif
} AL_TEncInfo __attribute__((aligned(8)));
ENC_SIZE(AL_TEncInfo, 0x20);

/* eReqOptions */
#define AL_OPT_SCENE_CHANGE		0x0001
#define AL_OPT_IS_LONG_TERM		0x0002
#define AL_OPT_USE_LONG_TERM		0x0004
#define AL_OPT_RESTART_GOP		0x0008
#define AL_OPT_UPDATE_RC_GOP_PARAMS	0x0010
#define AL_OPT_UPDATE_GMV		0x0020	/* not T41 */
#define AL_OPT_SKIP			0x0080
#define AL_OPT_SET_QP			0x0100
#define AL_OPT_SET_INPUT_RESOLUTION	0x0200
#define AL_OPT_SET_LF_OFFSETS		0x0400
/* T41 */
#define AL_OPT_UPDATE_COST_MODE		0x01000
#define AL_OPT_SET_SRD_THRESHOLD	0x02000
#define AL_OPT_SET_AUTO_QP		0x08000
#define AL_OPT_RECOVERY_POINT		0x10000
#define AL_OPT_SET_QP_OFFSET		0x40000

#if ENC_T41
typedef struct {
	uint32_t eReqOptions;		/* 00 */
	uint32_t uSceneChangeDelay;	/* 04 */
	AL_TRCParam tRCParam;		/* 08 */
	AL_TGopParam tGopParam;		/* 58 */
	int16_t iQPSet;			/* 78 */
	int16_t iQPOffset;		/* 7a */
	int8_t iBetaOffset;		/* 7c */
	int8_t iTcOffset;		/* 7d */
	bool bCostMode;			/* 7e */
	bool bUseAutoQP;		/* 7f */
	uint8_t uSRDThreshold;		/* 80 */
	AL_TDimension tInputResolution;	/* 84 */
} AL_TEncRequestInfo;
ENC_OFF(AL_TEncRequestInfo, tGopParam, 0x58);
ENC_OFF(AL_TEncRequestInfo, iQPSet, 0x78);
ENC_OFF(AL_TEncRequestInfo, tInputResolution, 0x84);
ENC_SIZE(AL_TEncRequestInfo, 0x8c);

typedef struct {
	AL_PADDR pSrc_Y;		/* 00: semi-planar: U and V in pSrc_U, pSrc_V 0 */
	AL_PADDR pSrc_U;		/* 08 */
	AL_PADDR pSrc_V;		/* 10 */
	AL_PADDR pMap_Y;		/* 18: compressed source */
	AL_PADDR pMap_U;		/* 20 */
	AL_PADDR pMap_V;		/* 28 */
	uint8_t uBitDepth;		/* 30 */
	uint32_t uPitch;		/* 34 */
	uint8_t uSrcFmt;		/* 38: AL_GET_SRC_FMT */
	AL_PADDR pEP2;			/* 40: QP table */
	uint64_t pEP2_v;		/* 48 */
} AL_TEncPicBufAddrs;
ENC_OFF(AL_TEncPicBufAddrs, uPitch, 0x34);
ENC_OFF(AL_TEncPicBufAddrs, pEP2_v, 0x48);
ENC_SIZE(AL_TEncPicBufAddrs, 0x50);
#else
typedef struct {
	uint32_t eReqOptions;		/* 00 */
	uint32_t uSceneChangeDelay;	/* 04 */
	AL_TRCParam tRCParam;		/* 08 */
	AL_TGopParam tGopParam;		/* 48 */
	int16_t iQPSet;			/* 64 */
	int8_t iBetaOffset;		/* 66 */
	int8_t iTcOffset;		/* 67 */
	AL_TDimension tInputResolution;	/* 68 */
	uint8_t uResolutionId;		/* 70 */
	uint32_t uGMVSrcOrder;		/* 74 */
	int16_t iGMVx, iGMVy;		/* 78 */
} AL_TEncRequestInfo;
ENC_OFF(AL_TEncRequestInfo, tGopParam, 0x48);
ENC_OFF(AL_TEncRequestInfo, iQPSet, 0x64);
ENC_OFF(AL_TEncRequestInfo, tInputResolution, 0x68);
ENC_OFF(AL_TEncRequestInfo, uGMVSrcOrder, 0x74);
ENC_SIZE(AL_TEncRequestInfo, 0x7c);

typedef struct {
	AL_PADDR pSrc_Y;		/* 00 */
	AL_PADDR pSrc_UV;		/* 04 */
#if ENC_T40
	uint8_t uBitDepth;		/* 08 */
#else
	uint8_t uIs10bits;		/* 08: bit depth above 8 */
#endif
	uint32_t uPitch;		/* 0c */
	uint8_t uSrcFmt;		/* 10: AL_GET_SRC_FMT */
	uint8_t uMapPitch;		/* 11 */
	AL_PADDR pMap_Y;		/* 14 */
	AL_PADDR pMap_UV;		/* 18 */
	AL_PADDR pEP2;			/* 1c: QP table */
	uint64_t pEP2_v;		/* 20 */
} AL_TEncPicBufAddrs __attribute__((aligned(8)));
ENC_OFF(AL_TEncPicBufAddrs, pEP2_v, 0x20);
ENC_SIZE(AL_TEncPicBufAddrs, 0x28);
#endif

/* ---- statistics and status, scheduler -> front end ---- */
typedef struct {
	uint32_t uNumLCUs;		/* 00 */
	uint32_t uNumBytes;		/* 04 */
	uint32_t uNumBins;		/* 08 */
	uint32_t uNumIntra;		/* 0c */
	uint32_t uNumSkip;		/* 10 */
	uint32_t uNumCU8x8;		/* 14 */
	uint32_t uNumCU16x16;		/* 18 */
	uint32_t uNumCU32x32;		/* 1c */
	int32_t uSumQP;			/* 20 */
	int16_t uMinQP;			/* 24 */
	int16_t uMaxQP;			/* 26 */
} AL_RateCtrl_Statistics;
ENC_SIZE(AL_RateCtrl_Statistics, 0x28);

typedef struct {
	uint64_t UserParam;		/* 00 */
	uint64_t SrcHandle;		/* 08 */
	bool bSkip;			/* 10 */
	bool bIsRef;			/* 11 */
	uint32_t uInitialRemovalDelay;	/* 14 */
	uint32_t uDpbOutputDelay;	/* 18 */
	uint32_t uSize;			/* 1c */
	uint32_t uFrmTagSize;		/* 20 */
	int32_t iStuffing;		/* 24 */
	int32_t iFiller;		/* 28 */
	uint16_t uNumClmn;		/* 2c */
	uint16_t uNumRow;		/* 2e */
	int16_t iQP;			/* 30 */
	uint8_t uNumRefIdxL0;		/* 32 */
	uint8_t uNumRefIdxL1;		/* 33 */
	uint32_t uStreamPartOffset;	/* 34: where the list of AL_TStreamPart starts */
	int32_t iNumParts;		/* 38 */
	uint32_t uSumCplx;		/* 3c */
	int32_t iTileWidth[1];		/* 40 */
	int32_t iTileHeight[22];	/* 44 */
	AL_ERR eErrorCode;		/* 9c */
	AL_ESliceType eType;		/* a0 */
	uint32_t ePicStruct;		/* a4 */
	bool bIsIDR;			/* a8 */
	bool bIsFirstSlice;		/* a9 */
	bool bIsLastSlice;		/* aa */
	int16_t iPpsQP;			/* ac */
	int32_t iRecoveryCnt;		/* b0 */
	uint8_t uTempId;		/* b4 */
#if ENC_T41
	int32_t iPOC;			/* b8 */
	uint16_t uEncWidth;		/* bc */
	uint16_t uEncHeight;		/* be */
	uint8_t uCuQpDeltaDepth;	/* c0 */
	uint8_t bDisLoopFilter;		/* c1 */
	int8_t iBetaOffset;		/* c2 */
	int8_t iTcOffset;		/* c3 */
	bool bTemporalMVP;		/* c4 */
	AL_RateCtrl_Statistics tRateCtrlStats; /* c8 */
	uint16_t uGdrPos;		/* f0 */
	uint32_t eGdrMode;		/* f4 */
#else
	uint8_t uCuQpDeltaDepth;	/* b5 */
	AL_RateCtrl_Statistics tRateCtrlStats; /* b8 */
#endif
} AL_TEncPicStatus __attribute__((aligned(8)));
ENC_OFF(AL_TEncPicStatus, uSize, 0x1c);
ENC_OFF(AL_TEncPicStatus, uStreamPartOffset, 0x34);
ENC_OFF(AL_TEncPicStatus, iTileHeight, 0x44);
ENC_OFF(AL_TEncPicStatus, eErrorCode, 0x9c);
ENC_OFF(AL_TEncPicStatus, iPpsQP, 0xac);
ENC_OFF(AL_TEncPicStatus, tRateCtrlStats, ENC_T41 ? 0xc8 : 0xb8);
ENC_SIZE(AL_TEncPicStatus, ENC_T41 ? 0xf8 : 0xe0);

typedef struct {
	AL_TMetaData tMeta;
	bool bFilled;			/* 0c */
	AL_RateCtrl_Statistics tRateCtrlStats; /* 10 */
	AL_TBuffer *pMVBuf;		/* 38: motion vectors go here, header of 0x100 bytes cut off */
} AL_TRateCtrlMetaData;
ENC_OFF(AL_TRateCtrlMetaData, tRateCtrlStats, 0x10);
ENC_SIZE(AL_TRateCtrlMetaData, 0x3c);


/* ---- scheduler interface ---- */
typedef struct {
	uint32_t uID;
	uint32_t ePicStruct;
	uint32_t iPOC;
	AL_TDimension tPicDim;
} AL_TReconstructedInfo;

typedef struct {
	AL_TBuffer *pBuf;
	AL_TReconstructedInfo tInfo;
} AL_TRecPic;
ENC_SIZE(AL_TRecPic, 0x18);

typedef struct {
	/* status NULL: end of stream. uStreamUserPtr: as given to PutStreamBuffer */
	void (*pfnEndEncodingCallBack)(void *user, AL_TEncPicStatus *status, uint64_t uStreamUserPtr);
	void *pEndEncodingCBParam;
} AL_TISchedulerCallBacks;

typedef struct AL_t_EncTrace AL_TEncTrace;	/* traces are left out */
typedef void (*AL_TraceCallBack)(AL_TEncTrace *trace, void *user);

typedef struct TScheduler TScheduler;
typedef struct {
	void (*destroy)(TScheduler *s);
	AL_ERR (*createChannel)(AL_HANDLE *hChannel, TScheduler *s, TMemDesc *pMDChParam,
				TMemDesc *pEP1,
#if ENC_T41
				AL_HANDLE hRcPluginDmaContext,	/* always NULL */
#endif
				AL_TISchedulerCallBacks *cb);
	bool (*destroyChannel)(TScheduler *s, AL_HANDLE hChannel);
	/* all pointers NULL: end of stream */
	bool (*encodeOneFrame)(TScheduler *s, AL_HANDLE hChannel, AL_TEncInfo *info,
			       AL_TEncRequestInfo *req, AL_TEncPicBufAddrs *addrs);
	void (*putStreamBuffer)(TScheduler *s, AL_HANDLE hChannel, AL_TBuffer *b,
				uint64_t uStreamUserPtr, uint32_t uOffset);
	bool (*getRecPicture)(TScheduler *s, AL_HANDLE hChannel, AL_TRecPic *rec);
	bool (*releaseRecPicture)(TScheduler *s, AL_HANDLE hChannel, AL_TRecPic *rec);
#if !ENC_T41
	bool (*setTraceCallBack)(TScheduler *s, AL_HANDLE hChannel, AL_TraceCallBack cb, void *user);
#endif
} TSchedulerVtable;
struct TScheduler {
	const TSchedulerVtable *vtable;
};
ENC_OFF(TSchedulerVtable, putStreamBuffer, 0x10);
ENC_SIZE(TSchedulerVtable, ENC_T41 ? 0x1c : 0x20);

/* channel handle of AL_SchedulerCpu starts with the channel number (0..31) */
TScheduler *AL_SchedulerCpu_Create(void *pIpCtrl, AL_TAllocator *dma);

/* ---- registers of the encoder ---- */
typedef struct AL_TIpCtrl AL_TIpCtrl;
typedef void (*AL_PFN_IpCtrl_CallBack)(void *user);
typedef struct {
	void (*pfnDestroy)(AL_TIpCtrl *ip);
	uint32_t (*pfnReadRegister)(AL_TIpCtrl *ip, uint32_t reg);
	void (*pfnWriteRegister)(AL_TIpCtrl *ip, uint32_t reg, uint32_t val);
	void (*pfnRegisterCallBack)(AL_TIpCtrl *ip, AL_PFN_IpCtrl_CallBack cb, void *user, uint8_t irq);
} AL_TIpCtrlVtable;
struct AL_TIpCtrl {
	const AL_TIpCtrlVtable *vtable;
};
AL_TIpCtrl *AL_Board_Create(const char *device);
void AL_Board_Destroy(AL_TIpCtrl *ip);

typedef struct AL_THwTimer AL_THwTimer;
typedef struct {
	uint32_t (*pfnGetTime)(AL_THwTimer *t);	/* never 0 */
} AL_THwTimerVtable;
struct AL_THwTimer {
	const AL_THwTimerVtable *vtable;
	AL_TIpCtrl *pIpCtrl;
#if ENC_T41
	int32_t iType;			/* 1: encoder */
#endif
};
#if ENC_T41
extern AL_THwTimer g_HwTimer;
AL_THwTimer *AL_HwTimerInit(AL_THwTimer *t, AL_TIpCtrl *ip, int type);
#else
AL_THwTimer *AL_HwTimerInit(AL_THwTimer *t, AL_TIpCtrl *ip);
#endif

/* ---- encoder API, front end -> AL_Codec glue ---- */
typedef struct AL_TEncCtx AL_TEncCtx;
#if ENC_T41
/* 0: the encoder runs on this processor; any other type is refused */
AL_ERR AL_Lib_Encoder_Init(int arch);
void AL_Lib_Encoder_DeInit(void);
#endif
typedef struct {
	AL_TEncCtx *pCtx;
} AL_TEncoder, *AL_HEncoder;

typedef struct {
	/* stream NULL: end of stream */
	void (*func)(void *user, AL_TBuffer *stream, const AL_TBuffer *src, int layer);
	void *userParam;
} AL_CB_EndEncoding;

AL_ERR AL_Encoder_Create(AL_HEncoder *h, TScheduler *s, AL_TAllocator *a,
			 const AL_TEncSettings *settings, AL_CB_EndEncoding cb);
void AL_Encoder_Destroy(AL_HEncoder h);
bool AL_Encoder_PutStreamBuffer(AL_HEncoder h, AL_TBuffer *stream);
bool AL_Encoder_Process(AL_HEncoder h, AL_TBuffer *frame, AL_TBuffer *qp_table);
AL_ERR AL_Encoder_GetLastError(AL_HEncoder h);
void AL_Encoder_NotifyUseLongTerm(AL_HEncoder h);
bool AL_Encoder_RestartGop(AL_HEncoder h);
bool AL_Encoder_SetGopLength(AL_HEncoder h, int length);
bool AL_Encoder_SetFrameRate(AL_HEncoder h, uint16_t rate, uint16_t clk_ratio);
bool AL_Encoder_SetQPBounds(AL_HEncoder h, int16_t min, int16_t max);
#if ENC_T41
bool AL_Encoder_SetQPBoundsPerFrameType(AL_HEncoder h, int16_t min, int16_t max, AL_ESliceType type);
bool AL_Encoder_SetMaxBitRate(AL_HEncoder h, int target, int max);
bool AL_Encoder_SetFreqIDR(AL_HEncoder h, int freq);
bool AL_Encoder_SetMaxPictureSizePerFrameType(AL_HEncoder h, uint32_t size, AL_ESliceType type);
#else
bool AL_Encoder_SetQP(AL_HEncoder h, int16_t qp);
bool AL_Encoder_SetQPIPDelta(AL_HEncoder h, int16_t delta);
bool AL_Encoder_SetBitRate(AL_HEncoder h, int target, int max);
#endif
const char *AL_Encoder_ErrorToString(AL_ERR err);
#if !ENC_T41
bool AL_Encoder_GetFrameRate(AL_HEncoder h, uint16_t *rate, uint16_t *clk_ratio);
bool AL_Encoder_GetRcParam(AL_HEncoder h, AL_TRCParam *rc);
bool AL_Encoder_SetRcParam(AL_HEncoder h, const AL_TRCParam *rc);
bool AL_Encoder_GetGopParam(AL_HEncoder h, AL_TGopParam *gop);
bool AL_Encoder_SetGopParam(AL_HEncoder h, const AL_TGopParam *gop);
#if ENC_T40
/* user data of the stream; the memory stays the caller's and has to live as long as the encoder uses it */
typedef struct {
	uint8_t *pUuid;		/* 00: 16 bytes */
	uint8_t *pData;		/* 04 */
	int32_t iSize;		/* 08 */
	bool bAlways;		/* 0c: not only behind parameter sets */
} AL_TUserDataSei;

/* flags: AL_SEI_*; the others count with AL_SEI_UDU only */
bool AL_Encode_SetSei(AL_HEncoder h, uint32_t flags, uint8_t *uuid, uint8_t *data, int size, bool always);
bool AL_Encode_GetSei(AL_HEncoder h, uint32_t *flags, AL_TUserDataSei *sei);
#endif
#endif

#endif
