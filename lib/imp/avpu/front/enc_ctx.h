// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Encoder library, front end: context of an encoder */
#ifndef ENC_CTX_H
#define ENC_CTX_H

#include "enc_front.h"
#include "enc_ps.h"

#define ENC_MAX_STREAM		320	/* stream buffers with the scheduler */
#define ENC_MAX_FRAME		18	/* frame infos */
#define ENC_MAX_PENDING		17	/* pictures in work, one less */
#define ENC_MAX_SOURCE		(ENC_T41 ? 71 : 38)
#define ENC_HEADER_SIZE		0x200	/* parameter sets and SEI, start of each stream buffer */

typedef struct AL_TEncCtx AL_TEncCtx;

/* what changes from picture to picture in the parameter sets */
typedef struct {
	uint8_t uSpsId;
	uint8_t uPpsId;
	bool bLFOffsetChanged;		/* nothing sets it, nor the next two */
	int8_t iLFBetaOffset;
	int8_t iLFTcOffset;
	int8_t iCbPicQpOffset;
	int8_t iCrPicQpOffset;
	uint16_t uFrameRate;		/* 08: 0: as before */
	uint16_t uClkRatio;
} AL_HLSInfo;
ENC_SIZE(AL_HLSInfo, 0xc);

/* parts of an encoder that depend on the codec */
typedef struct {
	void *pUnk00;
	void (*preprocessEp1)(AL_TEncCtx *ctx, TBufferEP *ep1);
	void (*configureChannel)(AL_TEncCtx *ctx, AL_TEncChanParam *ch, const AL_TEncSettings *s);
	void (*generateNals)(AL_TEncCtx *ctx, int layer, bool vps);
	void (*updateHlsAndWriteSections)(AL_TEncCtx *ctx, AL_TEncPicStatus *st, const AL_HLSInfo *hls,
					  AL_TBuffer *stream, int layer);
} AL_TEncoderFuncs;

typedef struct {
	AL_TEncInfo tEncInfo;		/* 00 */
	AL_TBuffer *pQpTable;		/* 20 */
	AL_HLSInfo tHLSInfo;		/* 24: T41 */
} AL_TFrameInfo;
ENC_SIZE(AL_TFrameInfo, 0x30);

typedef struct {
	AL_TFrameInfo *pFI;
	AL_TBuffer *pSrc;
} AL_TFrameCtx;

typedef struct {
	AL_TDimension tDim;		/* 00 */
	AL_TDimension tMaxDim;		/* 08 */
	AL_TPicFormat tPicFormat;	/* 10 */
	uint32_t eSrcMode;		/* 24 */
	TFourCC tFourCC;		/* 28 */
} AL_TSrcBufferChecker;
ENC_SIZE(AL_TSrcBufferChecker, 0x2c);

#if ENC_T41
/* ---- parameter sets in use ---- */
#define MAX_SPS_IDS	32
#define MAX_PPS_IDS	19

typedef struct {
	bool bHasBeenSent;
	int32_t iRefCnt;
	AL_TDimension size;
} AL_TSpsCtx;

typedef struct {
	bool bHasBeenSent;
	int32_t iRefCnt;
	uint8_t uSpsId;
	int8_t iQpCrOffset;
	int8_t iQpCbOffset;
} AL_TPpsCtx;

typedef struct {
	int32_t iPrevSps;		/* 000 */
	AL_TSpsCtx spsCtx[MAX_SPS_IDS];	/* 004 */
	int32_t iPrevPps;		/* 204 */
	AL_TPpsCtx ppsCtx[MAX_PPS_IDS];	/* 208 */
} AL_THeadersCtx;
ENC_SIZE(AL_THeadersCtx, 0x2ec);

/* AL_Codec reaches into it: 18, f6f8, f728 */
struct AL_TEncCtx {
	AL_TEncoderFuncs encoder;			/* 0000 */
	AL_TEncSettings *pSettings;			/* 0014: in tMDSettings */
	/* the one layer */
	AL_HANDLE hChannel;				/* 0018 */
	AL_TSps sps;					/* 001c */
	AL_TPps pps;					/* 5a3c */
	AL_ESliceType eAudType;				/* dc0c */
	AL_TSrcBufferChecker tSrcBufferChecker;		/* dc10 */
	AL_TEncRequestInfo tReqInfo;			/* dc3c: for the next picture */
	TBufferEP tBufEP1;				/* dcc8 */
	int32_t iCurStreamSent;				/* dcf0 */
	int32_t iCurStreamRecv;				/* dcf4 */
	AL_TBuffer *StreamSent[ENC_MAX_STREAM];		/* dcf8 */
	TMemDesc tMDChParam;				/* e1f8: tChParam[0] of the settings */
	struct { AL_TEncCtx *pCtx; int iLayer; } callback_user_param; /* e218 */
	AL_CB_EndEncoding callback;			/* e220 */
	AL_THeadersCtx tHeadersCtx;			/* e228 */
	AL_TVps vps;					/* e514 */
	bool bEndOfStreamReceived;			/* f120 */
	uint32_t uInitialCpbRemovalDelay;		/* f124 */
	uint32_t uCpbRemovalDelay;			/* f128 */
	int32_t iNumRef;				/* f12c */
	int32_t iFrameCountDone;			/* f130 */
	AL_ERR eError;					/* f134 */
	AL_TFifo iPoolIds;				/* f138: free infos, index + 1 */
	int32_t iLastIdInPool;				/* f154 */
	AL_TFrameInfo tFrameInfoPool[ENC_MAX_FRAME];	/* f158 */
	AL_TFrameCtx SourceSent[ENC_MAX_SOURCE];	/* f4b8 */
	AL_MUTEX hMutex;				/* f6f0 */
	AL_SEMAPHORE hPendingEncodings;			/* f6f4 */
	TScheduler *pScheduler;				/* f6f8 */
	int32_t iInitialNumB;				/* f6fc */
	uint16_t uInitialFrameRate;			/* f700 */
	TMemDesc tMDSettings;				/* f708 */
	AL_TEncCtx *pStreamCtx;				/* f728: JPEG: the encoder whose buffers it uses */
};
ENC_OFF(AL_TEncCtx, hChannel, 0x18);
ENC_OFF(AL_TEncCtx, pps, 0x5a3c);
ENC_OFF(AL_TEncCtx, tReqInfo, 0xdc3c);
ENC_OFF(AL_TEncCtx, tBufEP1, 0xdcc8);
ENC_OFF(AL_TEncCtx, StreamSent, 0xdcf8);
ENC_OFF(AL_TEncCtx, tMDChParam, 0xe1f8);
ENC_OFF(AL_TEncCtx, callback, 0xe220);
ENC_OFF(AL_TEncCtx, vps, 0xe514);
ENC_OFF(AL_TEncCtx, bEndOfStreamReceived, 0xf120);
ENC_OFF(AL_TEncCtx, tFrameInfoPool, 0xf158);
ENC_OFF(AL_TEncCtx, SourceSent, 0xf4b8);
ENC_OFF(AL_TEncCtx, pScheduler, 0xf6f8);
ENC_OFF(AL_TEncCtx, tMDSettings, 0xf708);
ENC_OFF(AL_TEncCtx, pStreamCtx, 0xf728);
#else
/* AL_Codec reaches into it: 18, f25c, f27c; T40 18, f368, f388.  T40 adds 104 from tSrcBufferChecker on,
 * 108 from tFrameInfoPool on, 10c from hMutex on */
struct AL_TEncCtx {
	AL_TEncoderFuncs encoder;			/* 0000 */
	AL_TEncSettings *pSettings;			/* 0014: in tMDSettings */
	/* the one layer */
	AL_HANDLE hChannel;				/* 0018 */
	AL_TSps sps;					/* 001c */
	AL_TPps pps;					/* 5a28 */
	AL_TSrcBufferChecker tSrcBufferChecker;		/* daf0 */
	AL_TEncRequestInfo tReqInfo;			/* db1c: for the next picture */
	TBufferEP tBufEP1;				/* db98 */
	int32_t iCurStreamSent;				/* dbb0 */
	int32_t iCurStreamRecv;				/* dbb4 */
	AL_TBuffer *StreamSent[ENC_MAX_STREAM];		/* dbb8 */
	TMemDesc tMDChParam;				/* e0b8: tChParam[0] of the settings */
	struct { AL_TEncCtx *pCtx; int iLayer; } callback_user_param; /* e0cc */
	AL_CB_EndEncoding callback;			/* e0d4 */
	uint8_t uUnkE0dc[0x78];				/* e0dc: resolutions used so far */
	AL_TVps vps;					/* e154 */
	bool bEndOfStreamReceived;			/* ed4c */
	uint32_t uUnkEd50;
	uint32_t uInitialCpbRemovalDelay;		/* ed54 */
	uint32_t uCpbRemovalDelay;			/* ed58 */
	AL_THDRSEIs tHDRSEIs;				/* ed5c: stays empty */
	int32_t iNumRef;				/* ed80 */
	bool bEncodingStarted;				/* ed84 */
	int32_t iFrameCountDone;			/* ed88 */
	AL_ERR eError;					/* ed8c */
	AL_TFrameInfo tFrameInfoPool[ENC_MAX_FRAME];	/* ed90 */
	AL_TFifo iPoolIds;				/* f0f0: free infos, index + 1 */
	int32_t iLastIdInPool;				/* f10c */
	AL_TFrameCtx SourceSent[ENC_MAX_SOURCE];	/* f110 */
	uint32_t uUnkF240[ENC_T40 ? 6 : 5];				/* f240: traces */
	AL_MUTEX hMutex;				/* f254 */
	AL_SEMAPHORE hPendingEncodings;			/* f258 */
	TScheduler *pScheduler;				/* f25c */
	int32_t iInitialNumB;				/* f260 */
	uint16_t uInitialFrameRate;			/* f264 */
	TMemDesc tMDSettings;				/* f268 */
	AL_TEncCtx *pStreamCtx;				/* f27c: JPEG: the encoder whose buffers it uses */
};
ENC_OFF(AL_TEncCtx, hChannel, 0x18);
ENC_OFF(AL_TEncCtx, pps, 0x5a28);
ENC_OFF(AL_TEncCtx, tReqInfo, ENC_T40 ? 0xdc20 : 0xdb1c);
ENC_OFF(AL_TEncCtx, StreamSent, ENC_T40 ? 0xdcbc : 0xdbb8);
ENC_OFF(AL_TEncCtx, callback, ENC_T40 ? 0xe1d8 : 0xe0d4);
ENC_OFF(AL_TEncCtx, vps, ENC_T40 ? 0xe258 : 0xe154);
ENC_OFF(AL_TEncCtx, bEndOfStreamReceived, ENC_T40 ? 0xee50 : 0xed4c);
ENC_OFF(AL_TEncCtx, iNumRef, ENC_T40 ? 0xee84 : 0xed80);
ENC_OFF(AL_TEncCtx, tFrameInfoPool, ENC_T40 ? 0xee98 : 0xed90);
ENC_OFF(AL_TEncCtx, SourceSent, ENC_T40 ? 0xf218 : 0xf110);
ENC_OFF(AL_TEncCtx, hMutex, ENC_T40 ? 0xf360 : 0xf254);
ENC_OFF(AL_TEncCtx, pScheduler, ENC_T40 ? 0xf368 : 0xf25c);
ENC_OFF(AL_TEncCtx, pStreamCtx, ENC_T40 ? 0xf388 : 0xf27c);
ENC_SIZE(AL_TEncCtx, ENC_T40 ? 0xf390 : 0xf280);
#endif

void AL_CreateAvcEncoder(AL_TEncoderFuncs *e);
void AL_CreateHevcEncoder(AL_TEncoderFuncs *e);
void AL_CreateJpegEncoder(AL_TEncoderFuncs *e);

/* ---- for the codecs ---- */
void AL_Common_Encoder_SetHlsParam(AL_TEncChanParam *ch);
void AL_Common_Encoder_SetME(int16_t hrz_p, int16_t vrt_p, int16_t hrz_b, int16_t vrt_b,
			     AL_TEncChanParam *ch);
void AL_Common_Encoder_ComputeRCParam(int cb, int cr, int hevc, int8_t intra_only,
				      AL_TEncChanParam *ch);
int enc_cpb_size(const AL_TEncChanParam *ch);
void enc_advance_cpb(AL_TEncCtx *ctx, const AL_TEncPicStatus *st);

void AL_SrcBuffersChecker_Init(AL_TSrcBufferChecker *c, const AL_TEncChanParam *ch);
bool AL_SrcBuffersChecker_CanBeUsed(const AL_TSrcBufferChecker *c, const AL_TBuffer *b);
bool LoadLambdaFromFile(const char *path, TBufferEP *ep1);
void LoadCustomLda(TBufferEP *ep1);

/* ---- parameter sets ---- */
#define EP1_SCALING_OFFSET	0x100
#define EP1_HAS_LAMBDAS		0x01
#define EP1_HAS_SCALING		0x10

uint8_t AL_H273_ColourDescToColourPrimaries(uint32_t desc);
void AL_Decomposition(uint32_t *y, uint8_t *x);
void AL_Reduction(uint32_t *n, uint32_t *d);
void enc_set_timing(AL_TVuiParam *vui, uint16_t framerate, uint16_t clkratio, int ticks);
void enc_set_signal_type(AL_TVuiParam *vui, const AL_TEncSettings *s);
void AL_UpdateAspectRatio(AL_TVuiParam *vui, uint32_t width, uint32_t height, uint32_t ratio);
bool AL_IsGdrEnabled(const AL_TEncChanParam *ch);

void AL_AVC_SelectScalingList(AL_TSps *sps, const AL_TEncSettings *s);
void AL_AVC_PreprocessScalingList(const AL_TSCLParam *scl, ENC_SCL_IDC TBufferEP *ep1);
void AL_AVC_GenerateSPS(AL_TSps *sps, const AL_TEncSettings *s, int max_ref, int cpb_size);
#if ENC_T41
uint8_t AL_GetSps(AL_THeadersCtx *h, uint16_t width, uint16_t height);
uint8_t AL_GetPps(AL_THeadersCtx *h, uint8_t sps, int8_t cb, int8_t cr);
void AL_ReleaseSps(AL_THeadersCtx *h, uint8_t id);
void AL_ReleasePps(AL_THeadersCtx *h, uint8_t id);
bool AL_IsWriteSps(AL_THeadersCtx *h, uint8_t id);
bool AL_IsWritePps(AL_THeadersCtx *h, uint8_t id);
AL_TDimension AL_GetPpsDim(AL_THeadersCtx *h, uint8_t sps);

void AL_AVC_GeneratePPS(AL_TPps *pps, const AL_TEncSettings *s, const AL_TSps *sps);
void AL_AVC_UpdateSPS(AL_TSps *sps, const AL_TEncSettings *s, const AL_TEncPicStatus *st,
		      const AL_HLSInfo *hls, AL_THeadersCtx *hdrs);
bool AL_AVC_UpdatePPS(AL_TPps *pps, const AL_TEncPicStatus *st, const AL_HLSInfo *hls,
		      AL_THeadersCtx *hdrs, bool id_0);
void AL_HEVC_UpdateSPS(AL_TSps *sps, const AL_TEncSettings *s, const AL_TEncPicStatus *st,
		       const AL_HLSInfo *hls, AL_THeadersCtx *hdrs, int layer);
bool AL_HEVC_UpdatePPS(AL_TPps *pps, const AL_TEncSettings *s, const AL_TEncPicStatus *st,
		       const AL_HLSInfo *hls, AL_THeadersCtx *hdrs, int layer);
#else
void AL_AVC_GeneratePPS(AL_TPps *pps, const AL_TEncSettings *s, int max_ref, const AL_TSps *sps);
void AL_HEVC_UpdatePPS(AL_TPps *pps, const AL_TEncPicStatus *st);
#endif
void AL_HEVC_PreprocessScalingList(const AL_TSCLParam *scl, TBufferEP *ep1);
void AL_HEVC_GenerateVPS(AL_THevcVps *vps, const AL_TEncSettings *s, int max_ref);
void AL_HEVC_GenerateSPS(AL_TSps *sps, const AL_TEncSettings *s, const AL_TEncChanParam *ch,
			 int max_ref, int cpb_size, int layer);
void AL_HEVC_GeneratePPS(AL_TPps *pps, const AL_TEncSettings *s, const AL_TEncChanParam *ch,
			 int max_ref, int layer);

/* write_pps: T41, before pictures that need no SPS */
void AVC_GenerateSections(AL_TEncCtx *ctx, AL_TBuffer *stream, const AL_TEncPicStatus *st, bool write_pps);
void HEVC_GenerateSections(AL_TEncCtx *ctx, AL_TBuffer *stream, const AL_TEncPicStatus *st, bool write_pps);

#if ENC_T41
void JpegTables_InitQuant(AL_TEncChanParam *ch, const AL_TEncSettings *s);
void JpegTables_InitHuffman(const AL_TEncSettings *s, TBufferEP *ep1);
#else
void JpegTables_InitQuant(int quality, bool chroma, TBufferEP *ep1);
void JpegTables_InitHuffman(bool chroma, bool lossless, TBufferEP *ep1);
#endif

#endif
