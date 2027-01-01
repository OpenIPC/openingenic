/*
 * imp_encoder.h of the SDKs for T40 and T41 (1.2.0): what differs from T31.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef IMP_ENC4X_H
#define IMP_ENC4X_H
#define IMP_ENC_OPT_L2_CACHE 0x800		/* T40 */
#define IMP_ENC_OPT_MMA 0x1000000		/* T41 */

typedef struct {
	uint32_t phyAddr;
	uint32_t virAddr;
	uint32_t streamSize;
	IMPEncoderPack *pack;
	uint32_t packCount;
	uint32_t seq;
#ifdef CHIP_T41
	bool isVI;			/* 18 a P picture that refers to the long term reference */
#endif
} IMPEncoderStream;
SIZE(IMPEncoderStream, ENC_T41 ? 0x1c : 0x18);

#ifdef CHIP_T41
typedef enum { IMP_ENC_TPYE_AVPU = 1, IMP_ENC_TPYE_IVPU } IMPEncoderVpuType;
typedef struct {
	IMPEncoderVpuType encVputype;	/* 00 the second core makes JPEG only */
	IMPEncoderProfile eProfile;
	uint8_t uLevel, uTier;
	uint16_t uWidth, uHeight;
	IMPEncoderPicFormat ePicFormat;	/* 10 */
	uint32_t eEncOptions, eEncTools;
	IMPEncoderCropCfg crop;		/* 1c */
	uint32_t bufSize;		/* 30 */
} IMPEncoderEncAttr;
SIZE(IMPEncoderEncAttr, 0x34); AT(IMPEncoderEncAttr, uWidth, 0xa); AT(IMPEncoderEncAttr, crop, 0x1c);
#else
typedef t31_enc IMPEncoderEncAttr;
#endif

typedef struct {
	IMPEncoderGopCtrlMode uGopCtrlMode;
	uint16_t uGopLength;
	uint8_t uNotifyUserLTInter;	/* 06 16 bits on T31 */
	uint32_t uMaxSameSenceCnt;
	bool bEnableLT;
	uint32_t uFreqLT;
	bool bLTRC;
} IMPEncoderGopAttr;
SIZE(IMPEncoderGopAttr, 0x18); AT(IMPEncoderGopAttr, uNotifyUserLTInter, 6);

typedef struct {
	IMPEncoderEncAttr encAttr;
	IMPEncoderRcAttr rcAttr;
	IMPEncoderGopAttr gopAttr;
#ifdef CHIP_T41
	bool bEnableIvdc;		/* 78 pictures straight from the ISP */
#endif
} IMPEncoderChnAttr;
SIZE(IMPEncoderChnAttr, ENC_T41 ? 0x7c : 0x70);

#ifdef CHIP_T41
typedef struct { bool user_ql_en; uint8_t qmem_table[128]; } IMPEncoderJpegeQl;

/* encoding without channel and binding */
typedef struct { void *outAddr; uint32_t outLen; } IMPEncoderYuvOut;
typedef struct {
	IMPEncoderEncType type;
	IMPEncoderRcMode mode;
	uint16_t frameRate, gopLength;
	uint32_t targetBitrate, maxBitrate;
	int16_t initQp;
	uint16_t minQp, maxQp;
	uint32_t maxPictureSize;
} IMPEncoderYuvIn;
SIZE(IMPEncoderYuvIn, 0x20);
#endif

typedef enum {
	IMP_ENC_SEI_MODE_NONE,
	IMP_ENC_SEI_MODE_INTRA,
	IMP_ENC_SEI_MODE_ALL,
} IMPEncoderSEIMode;
typedef struct {
	IMPEncoderSEIMode SeiMode;
	uint8_t *uuid;			/* 16 bytes */
	uint8_t *userData;
	uint8_t userDataSize;		/* up to 128 */
} IMPEncoderSeiAttr;

int IMP_Encoder_SetDefaultParam(IMPEncoderChnAttr *, IMPEncoderProfile, IMPEncoderRcMode, uint16_t w, uint16_t h,
				uint32_t num, uint32_t den, uint32_t gop, int same, int qp, uint32_t rate);
int IMP_Encoder_CreateChn(int, const IMPEncoderChnAttr *);
int IMP_Encoder_GetStream(int, IMPEncoderStream *, bool block);
int IMP_Encoder_ReleaseStream(int, IMPEncoderStream *);
#endif
