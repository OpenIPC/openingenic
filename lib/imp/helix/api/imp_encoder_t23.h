/*
 * IMP_Encoder_* of T23 (SDK 1.1.0), T21, T30 (1.0.5), T20 and T10: numbers and structures of the interface.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef IMP_ENCODER_T23_H
#define IMP_ENCODER_T23_H
#include <stdbool.h>
#include <stdint.h>

#if defined CHIP_T10 || defined CHIP_T20
#define T10_T20 1	/* one library */
#endif

typedef enum { PT_JPEG = 0, PT_H264 = 1, PT_H265 = 2 } IMPPayloadType;
typedef struct { int x, y; } IMPPoint;
typedef struct { IMPPoint p0, p1; } IMPRect;

typedef enum { ENC_RC_MODE_FIXQP, ENC_RC_MODE_CBR, ENC_RC_MODE_VBR, ENC_RC_MODE_SMART } IMPEncoderRcMode;
typedef struct { uint32_t frmRateNum, frmRateDen; } IMPEncoderFrmRate;
typedef struct { uint32_t qp; } IMPEncoderAttrH264FixQP;
typedef struct {
	uint32_t maxQp, minQp, outBitRate;
	int iBiasLvl;
	uint32_t frmQPStep, gopQPStep;
	bool adaptiveMode, gopRelation;
} IMPEncoderAttrH264CBR;
typedef struct {
	uint32_t maxQp, minQp, staticTime, maxBitRate;
	int32_t iBiasLvl;
	uint32_t changePos, qualityLvl, frmQPStep, gopQPStep;
	bool gopRelation;
} IMPEncoderAttrH264VBR;		/* smart mode: the same */
/* T30 */
typedef struct { uint32_t maxQp, minQp, staticTime, outBitRate; int iBiasLvl; uint32_t frmQPStep, gopQPStep, flucLvl; } IMPEncoderAttrH265CBR;
typedef struct {
	uint32_t maxQp, minQp, staticTime, maxBitRate;
	int32_t iBiasLvl;
	uint32_t changePos, qualityLvl, frmQPStep, gopQPStep, flucLvl;
} IMPEncoderAttrH265VBR;		/* smart mode: the same */
typedef struct {
	IMPEncoderRcMode rcMode;
	union {
		IMPEncoderAttrH264FixQP attrH264FixQp;
		IMPEncoderAttrH264CBR attrH264Cbr;
		IMPEncoderAttrH264VBR attrH264Vbr;
		IMPEncoderAttrH264FixQP attrH265FixQp;
		IMPEncoderAttrH265CBR attrH265Cbr;
		IMPEncoderAttrH265VBR attrH265Vbr;
	};
} IMPEncoderAttrRcMode;

typedef enum { ENC_FRM_BYPASS, ENC_FRM_REUSED, ENC_FRM_SKIP } EncFrmUsedMode;
typedef struct { bool enable; EncFrmUsedMode frmUsedMode; uint32_t frmUsedTimes; } IMPEncoderAttrFrmUsed;
typedef struct { bool enable, isAutoMode; int demaskCnt, demaskThresd; } IMPEncoderAttrDemask;	/* T10, T20 */
typedef struct { bool enable; int dnType, dnIQp, dnPQp; } IMPEncoderAttrDenoise;
typedef enum {
	IMP_Encoder_STYPE_N1X, IMP_Encoder_STYPE_N2X, IMP_Encoder_STYPE_N4X, IMP_Encoder_STYPE_HN1_FALSE,
	IMP_Encoder_STYPE_HN1_TRUE, IMP_Encoder_STYPE_H1M_FALSE, IMP_Encoder_STYPE_H1M_TRUE,
} IMPSkipType;
typedef struct { IMPSkipType skipType; int m, n, maxSameSceneCnt, bEnableScenecut, bBlackEnhance; } IMPEncoderAttrHSkip;
typedef struct { IMPEncoderAttrHSkip hSkipAttr; IMPSkipType maxHSkipType; } IMPEncoderAttrInitHSkip;
typedef struct {
	IMPEncoderFrmRate outFrmRate;
	uint32_t maxGop;
	IMPEncoderAttrRcMode attrRcMode;
	IMPEncoderAttrFrmUsed attrFrmUsed;
#ifdef T10_T20
	IMPEncoderAttrDemask attrDemask;
#endif
	IMPEncoderAttrDenoise attrDenoise;
	IMPEncoderAttrInitHSkip attrHSkip;
} IMPEncoderRcAttr;

typedef struct { bool enable; uint32_t x, y, w, h; } IMPEncoderCropCfg;
typedef struct { uint32_t maxUserDataCnt, maxUserDataSize; } IMPEncoderUserDataCfg;
typedef struct {
	IMPPayloadType enType;
	uint32_t bufSize, profile, picWidth, picHeight;
	IMPEncoderCropCfg crop;
	IMPEncoderUserDataCfg userData;
} IMPEncoderAttr;
typedef struct {
	IMPEncoderAttr encAttr;
	IMPEncoderRcAttr rcAttr;
#ifdef CHIP_T23
	bool bEnableIvdc;
#endif
} IMPEncoderCHNAttr;
typedef struct { bool registered; uint32_t leftPics, leftStreamBytes, leftStreamFrames, curPacks, work_done; } IMPEncoderCHNStat;

typedef struct {
	uint32_t phyAddr, virAddr, length;
	int64_t timestamp;
	bool frameEnd;
	int dataType;			/* nal_unit_type */
} IMPEncoderPack;
typedef enum { IMP_Encoder_FSTYPE_IDR, IMP_Encoder_FSTYPE_LBASE, IMP_Encoder_FSTYPE_SBASE, IMP_Encoder_FSTYPE_ENHANCE } IMPRefType;
typedef struct { IMPEncoderPack *pack; uint32_t packCount, seq; IMPRefType refType; } IMPEncoderStream;

typedef struct { bool enable; } IMPEncoderColor2GreyCfg;
typedef struct { int gopsize; } IMPEncoderGOPSizeCfg;
typedef struct { uint32_t u32Index; bool bEnable, bRelatedQp; int s32Qp; IMPRect rect; } IMPEncoderROICfg;
typedef struct { uint32_t superFrmMode, superIFrmBitsThr, superPFrmBitsThr, superBFrmBitsThr, rcPriority; } IMPEncoderSuperFrmCfg;
#ifdef T10_T20
typedef struct { uint8_t r00[0x8c]; int chroma_qp_index_offset; } IMPEncoderH264TransCfg;	/* only the last one is looked at */
typedef struct { bool user_ql_en; uint8_t qmem_table[256]; } IMPEncoderJpegeQl;
#else
typedef struct { int chroma_qp_index_offset; } IMPEncoderH264TransCfg;
typedef struct { bool user_ql_en; uint8_t qmem_table[128]; } IMPEncoderJpegeQl;
#endif
typedef struct { int chroma_cr_qp_offset, chroma_cb_qp_offset; } IMPEncoderH265TransCfg;
typedef uint32_t IMPEncoderQpgMode;

#ifdef T10_T20
_Static_assert(sizeof(IMPEncoderCHNAttr) == 0xac, "layout");
#else
_Static_assert(sizeof(IMPEncoderAttr) + sizeof(IMPEncoderRcAttr) == 0xa0, "layout");
#endif
_Static_assert( sizeof(IMPEncoderPack) == 0x20 && sizeof(IMPEncoderAttrRcMode) == 0x2c, "layout");

int IMP_Encoder_CreateGroup(int);
int IMP_Encoder_DestroyGroup(int);
int IMP_Encoder_CreateChn(int, const IMPEncoderCHNAttr *);
int IMP_Encoder_DestroyChn(int);
int IMP_Encoder_GetChnAttr(int, IMPEncoderCHNAttr *);
int IMP_Encoder_RegisterChn(int grp, int chn);
int IMP_Encoder_UnRegisterChn(int);
int IMP_Encoder_StartRecvPic(int);
int IMP_Encoder_StopRecvPic(int);
int IMP_Encoder_Query(int, IMPEncoderCHNStat *);
int IMP_Encoder_GetStream(int, IMPEncoderStream *, bool block);
int IMP_Encoder_ReleaseStream(int, IMPEncoderStream *);
int IMP_Encoder_PollingStream(int, uint32_t ms);
int IMP_Encoder_GetFd(int);
int IMP_Encoder_SetMaxStreamCnt(int, int);
int IMP_Encoder_GetMaxStreamCnt(int, int *);
int IMP_Encoder_RequestIDR(int);
int IMP_Encoder_FlushStream(int);
int IMP_Encoder_SetChnColor2Grey(int, const IMPEncoderColor2GreyCfg *);
int IMP_Encoder_GetChnColor2Grey(int, IMPEncoderColor2GreyCfg *);
int IMP_Encoder_SetChnAttrRcMode(int, const IMPEncoderAttrRcMode *);
int IMP_Encoder_GetChnAttrRcMode(int, IMPEncoderAttrRcMode *);
int IMP_Encoder_SetChnFrmRate(int, const IMPEncoderFrmRate *);
int IMP_Encoder_GetChnFrmRate(int, IMPEncoderFrmRate *);
int IMP_Encoder_SetChnROI(int, const IMPEncoderROICfg *);
int IMP_Encoder_GetChnROI(int, IMPEncoderROICfg *);
int IMP_Encoder_SetGOPSize(int, const IMPEncoderGOPSizeCfg *);
int IMP_Encoder_GetGOPSize(int, IMPEncoderGOPSizeCfg *);
int IMP_Encoder_SetChnFrmUsedMode(int, const IMPEncoderAttrFrmUsed *);
int IMP_Encoder_GetChnFrmUsedMode(int, IMPEncoderAttrFrmUsed *);
int IMP_Encoder_SetChnDenoise(int, const IMPEncoderAttrDenoise *);
int IMP_Encoder_GetChnDenoise(int, IMPEncoderAttrDenoise *);
int IMP_Encoder_SetChnHSkip(int, const IMPEncoderAttrHSkip *);
int IMP_Encoder_GetChnHSkip(int, IMPEncoderAttrHSkip *);
int IMP_Encoder_SetChnHSkipBlackEnhance(int, int);
int IMP_Encoder_InsertUserData(int, void *, uint32_t size);
int IMP_Encoder_SetFisheyeEnableStatus(int, int);
int IMP_Encoder_GetFisheyeEnableStatus(int, int *);
int IMP_Encoder_SetChangeRef(int, int);
int IMP_Encoder_GetChangeRef(int, int *);
int IMP_Encoder_SetMbRC(int, int);
int IMP_Encoder_GetMbRC(int, int *);
int IMP_Encoder_SetSuperFrameCfg(int, const IMPEncoderSuperFrmCfg *);
int IMP_Encoder_GetSuperFrameCfg(int, IMPEncoderSuperFrmCfg *);
int IMP_Encoder_SetH264TransCfg(int, const IMPEncoderH264TransCfg *);
int IMP_Encoder_GetH264TransCfg(int, IMPEncoderH264TransCfg *);
int IMP_Encoder_SetH265TransCfg(int, const IMPEncoderH265TransCfg *);
int IMP_Encoder_GetH265TransCfg(int, IMPEncoderH265TransCfg *);
int IMP_Encoder_SetQpgMode(int, const IMPEncoderQpgMode *);
int IMP_Encoder_GetQpgMode(int, IMPEncoderQpgMode *);
int IMP_Encoder_GetChnEncType(int, IMPPayloadType *);
int IMP_Encoder_SetJpegeQl(int, const IMPEncoderJpegeQl *);
int IMP_Encoder_GetJpegeQl(int, IMPEncoderJpegeQl *);
/* T30 */
int IMP_Encoder_SetRencFirstFrameMult(int, int);
int IMP_Encoder_GetRencFirstFrameMult(int, int *);
/* T10, T20 */
int IMP_Encoder_SetChnDemask(int, const IMPEncoderAttrDemask *);
int IMP_Encoder_GetChnDemask(int, IMPEncoderAttrDemask *);
/* exported, but in no SDK header */
int IMP_Encoder_SetChnCrop(int, const IMPEncoderCropCfg *);
int IMP_Encoder_GetChnCrop(int, IMPEncoderCropCfg *);
int IMP_Encoder_SetChnResizeMode(int, int);
int IMP_Encoder_SetPoolSize(int);
int IMP_Encoder_SetRdBufShare(int, int);
int IMP_Encoder_SetChnRcTrigLevel(int, int, int);
int IMP_Encoder_SetPadFrameAttr(int, int, const void *);
int IMP_Encoder_PadFrame(int, void *frame, void *priv, int (*release)(void *frame, void *priv));
int IMP_Encoder_EnableAllNCUDenoise(void);
int IMP_Encoder_DisableAllNCUDenoise(void);
#endif
