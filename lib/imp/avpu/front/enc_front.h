// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Encoder library, front end: declarations only the front end needs */
#ifndef ENC_FRONT_H
#define ENC_FRONT_H

#include <assert.h>
#include <stdio.h>
#include "enc_sched.h"

#define MIN(a, b) ({ __typeof__(a) a_ = (a); __typeof__(b) b_ = (b); a_ < b_ ? a_ : b_; })
#define MAX(a, b) ({ __typeof__(a) a_ = (a); __typeof__(b) b_ = (b); a_ > b_ ? a_ : b_; })
#define ARRAY_LEN(a) ((int)(sizeof(a) / sizeof(*(a))))

/* rounds up to a multiple of any n; negative values towards zero */
static inline int round_up(int v, int n)
{
	return (v >= 0 ? v + n - 1 : v) / n * n;
}

/* ---- utilities, FIFO ---- */
int ceil_log2(uint16_t n);
#if ENC_T41
int GetBlkNumber(int width, int height, int block_width, int block_height);

typedef struct {
	int32_t *pElems;
	int32_t iTail;			/* the oldest */
	int32_t iHead;			/* the newest, -1: empty */
	int32_t iMaxElem;
} IntFifo;
ENC_SIZE(IntFifo, 0x10);
void IntFifo_Init(IntFifo *f, int32_t *elems, int max);
bool IntFifo_Empty(const IntFifo *f);
int IntFifo_Size(const IntFifo *f);
bool IntFifo_Queue(IntFifo *f, int32_t v);
int32_t IntFifo_Dequeue(IntFifo *f);
#endif
AL_HANDLE AlignedAlloc(AL_TAllocator *a, const char *name, uint32_t size, uint32_t align,
		       uint32_t *allocated, uint32_t *offset);
extern int AL_CLEAN_BUFFERS;
void AL_CleanupMemory(void *p, size_t n);

typedef struct {
	size_t zMaxElem;		/* one more than it holds */
	size_t zTail;
	size_t zHead;
	void **ElemBuffer;
	AL_MUTEX hMutex;
	AL_SEMAPHORE hCountSem;
	AL_SEMAPHORE hSpaceSem;
} AL_TFifo;
ENC_SIZE(AL_TFifo, 0x1c);

bool AL_Fifo_Init(AL_TFifo *f, size_t max);
void AL_Fifo_Deinit(AL_TFifo *f);
bool AL_Fifo_Queue(AL_TFifo *f, void *elem, uint32_t wait);
void *AL_Fifo_Dequeue(AL_TFifo *f, uint32_t wait);

/* ---- picture formats ---- */
#define AL_FB_RASTER	0
#define AL_FB_TILE_32x4	2
#define AL_FB_TILE_64x4	3

#define AL_C_ORDER_NONE		0
#define AL_C_ORDER_U_V		1
#define AL_C_ORDER_V_U		2
#define AL_C_ORDER_SEMIPLANAR	3
#define AL_C_ORDER_PACKED	4	/* T41 */

typedef struct {
	int32_t eChromaMode;
	uint8_t uBitDepth;
	uint32_t eStorageMode;
	uint32_t eChromaOrder;
	bool bCompressed;
	bool b10bPacked;
} AL_TPicFormat;
ENC_SIZE(AL_TPicFormat, 0x14);

bool AL_GetPicFormat(TFourCC fourcc, AL_TPicFormat *fmt);
TFourCC AL_GetFourCC(AL_TPicFormat fmt);
int32_t AL_GetChromaMode(TFourCC fourcc);
uint8_t AL_GetBitDepth(TFourCC fourcc);
bool AL_IsSemiPlanar(TFourCC fourcc);
bool AL_IsCompressed(TFourCC fourcc);
uint32_t AL_GetStorageMode(TFourCC fourcc);
AL_TPicFormat AL_EncGetSrcPicFormat(int32_t chroma, uint8_t depth, uint32_t storage, bool comp);
AL_TPicFormat AL_EncGetRecPicFormat(int32_t chroma, uint8_t depth, bool comp);
int AL_GetNumLinesInPitch(uint32_t storage);
int ComputeRndPitch(int width, uint8_t depth, uint32_t storage, int burst);
int AL_GetChromaPitch(TFourCC fourcc, int pitch);

/* ---- metadata ---- */
AL_TPixMapMetaData *AL_PixMapMetaData_CreateEmpty(TFourCC fourcc);
bool AL_PixMapMetaData_AddPlane(AL_TPixMapMetaData *m, AL_TPlane plane, AL_EPlaneId id);
AL_TPixMapMetaData *AL_PixMapMetaData_Clone(const AL_TPixMapMetaData *m);
AL_TStreamMetaData *AL_StreamMetaData_Clone(const AL_TStreamMetaData *m);
AL_TPictureMetaData *AL_PictureMetaData_Clone(const AL_TPictureMetaData *m);
int AL_StreamMetaData_GetLastSectionOfFlag(const AL_TStreamMetaData *m, uint32_t flag);
int AL_StreamMetaData_AddSeiSection(AL_TStreamMetaData *m, bool prefix, uint32_t offset,
				    uint32_t length, int32_t unk0c);
uint32_t AL_StreamMetaData_GetUnusedStreamPart(const AL_TStreamMetaData *m);

typedef struct {
	AL_EPlaneId ePlaneId;
	int32_t iOffset;
	int32_t iPitch;
#if !ENC_T41
	int32_t iUnk0c;
#endif
} AL_TPlaneDescription;
#if ENC_T41
bool AL_Plane_IsPixelPlane(AL_EPlaneId id);
bool AL_Plane_IsMapPlane(AL_EPlaneId id);
int AL_Plane_GetBufferPixelPlanes(uint32_t order, AL_EPlaneId *planes);
int AL_Plane_GetBufferPlanes(uint32_t order, bool compressed, AL_EPlaneId *planes);
bool AL_Plane_Exists(uint32_t order, bool compressed, AL_EPlaneId id);
#endif
bool AL_PixMapBuffer_Allocate_And_AddPlanes(AL_TBuffer *b, size_t size, uint8_t flag, void *user,
					    const AL_TPlaneDescription *planes, int num, const char *name);
bool AL_PixMapBuffer_AddPlanes(AL_TBuffer *b, AL_HANDLE h, size_t size, uint8_t flag, void *user,
			       const AL_TPlaneDescription *planes, int num);

/* ---- levels, constraints ---- */
typedef struct {
	uint32_t uLimit;
	uint8_t uLevel;
} AL_TLevelLimit;
uint8_t AL_GetRequiredLevel(uint32_t val, const AL_TLevelLimit *limits, int num);
bool AL_AVC_CheckLevel(int level);
uint32_t AL_AVC_GetMaxCPBSize(int level);
uint8_t AL_AVC_GetLevelFromFrameSize(uint32_t mbs);
uint8_t AL_AVC_GetLevelFromMBRate(uint32_t mbs);
uint8_t AL_AVC_GetLevelFromBitrate(uint32_t rate);
uint8_t AL_AVC_GetLevelFromDPBSize(uint32_t mbs);
bool AL_HEVC_CheckLevel(int level);
uint32_t AL_HEVC_GetMaxCPBSize(int level, int tier);
uint8_t AL_HEVC_GetLevelFromFrameSize(uint32_t pixels);
uint8_t AL_HEVC_GetLevelFromPixRate(uint32_t pixels);
uint8_t AL_HEVC_GetLevelFromBitrate(uint32_t rate, int tier);
uint8_t AL_HEVC_GetLevelFromTileCols(uint32_t cols);
uint8_t AL_HEVC_GetLevelFromDPBSize(int dpb, int pixels);
uint8_t AL_HEVC_GetMaxTileRows(int level);

typedef struct {
	int32_t iMinWidth;
	int32_t iMaxWidth;
#if ENC_T41
	int32_t iLcuSize;
	int32_t iResources;
	int32_t iCycles32x32[4];	/* by chroma format */
#else
	int32_t iResources;
#endif
	bool bEnabled;
} AL_CoreConstraint;
ENC_SIZE(AL_CoreConstraint, ENC_T41 ? 0x24 : 0x10);
typedef struct {
	int32_t requiredWidthInCtbPerCore;
	int32_t actualWidthInCtbPerCore;
} AL_NumCoreDiagnostic;
#if ENC_T41
void AL_CoreConstraint_Init(AL_CoreConstraint *c, int freq, int margin, const int *cycles32x32,
			    int min_width, int max_width, int lcu_size);
uint64_t AL_GetResources(int width, int height, int framerate, int clkratio, int cycles32x32);
int AL_CoreConstraint_GetExpectedNumberOfCores(const AL_CoreConstraint *c, int width, int height, int chroma,
					       int framerate, int clkratio);
void AL_CoreConstraintEnc_Init(AL_CoreConstraint *c, int freq, uint32_t codec);
int AL_CoreConstraintEnc_GetExpectedNumberOfCores(const AL_CoreConstraint *c, const AL_TEncChanParam *ch);
bool AL_CoreConstraintEnc_IsTimeSharing(uint32_t enc_options);
int AL_CoreConstraintEnc_GetResources(const AL_CoreConstraint *c, uint32_t enc_options, int width, int height,
				      int chroma, uint16_t framerate, uint16_t clkratio, uint8_t cores);
bool AL_Constraint_NumCoreIsSane(uint32_t codec, int width, int cores, int log2_ctb, AL_NumCoreDiagnostic *diag);

uint8_t AL_DPBConstraint_GetMaxRef_DefaultGopMngr(const AL_TGopParam *gop, uint32_t codec, uint32_t video_mode);
uint8_t AL_DPBConstraint_GetMaxRef_GopMngrCustom(const AL_TGopParam *gop, uint32_t codec, uint32_t video_mode);
uint32_t AL_GetGopMngrType(uint32_t mode, uint32_t codec, bool look_ahead);
#define AL_GOP_MNGR_MAX_ENUM	3
int AL_ParamConstraints_CheckResolution(uint32_t profile, uint32_t chroma, uint8_t lcu_size,
					uint16_t w, uint16_t h);
bool AL_ParamConstraints_CheckLFBetaOffset(uint32_t profile, int8_t offset);
bool AL_ParamConstraints_CheckLFTcOffset(uint32_t profile, int8_t offset);
bool AL_ParamConstraints_CheckChromaOffsets(uint32_t profile, int8_t cb_pic, int8_t cr_pic,
					    int8_t cb_slice, int8_t cr_slice);
void AL_ParamConstraints_GetQPBounds(uint32_t codec, int *min, int *max);
#else
void AL_CoreConstraint_Init(AL_CoreConstraint *c, int freq, int margin, int cycles32x32,
			    int min_width, int max_width);
int AL_GetResources(int width, int height, int framerate, int clkratio);
int AL_CoreConstraint_GetExpectedNumberOfCores(const AL_CoreConstraint *c, int width, int height,
					       int framerate, int clkratio);
bool AL_Constraint_NumCoreIsSane(int width, int cores, int log2_ctb, AL_NumCoreDiagnostic *diag);

uint8_t AL_DPBConstraint_GetMaxRef_DefaultGopMngr(const AL_TGopParam *gop, uint32_t codec);
uint8_t AL_DPBConstraint_GetMaxRef_GopMngrCustom(const AL_TGopParam *gop, uint32_t codec);
uint32_t AL_GetGopMngrType(uint32_t mode, uint32_t codec);
int AL_ParamConstraints_CheckResolution(uint32_t profile, uint32_t chroma, uint16_t w, uint16_t h);
#endif
uint8_t AL_DPBConstraint_GetMaxDPBSize(const AL_TEncChanParam *ch);
#define AL_GOP_MNGR_DEFAULT	0
#define AL_GOP_MNGR_CUSTOM	1
#define AL_GOP_MNGR_COMMON	2

/* ---- buffer sizes ---- */
int GetBlk64x64(AL_TDimension dim);
int GetBlk32x32(AL_TDimension dim);
int GetBlk16x16(AL_TDimension dim);
int GetPcmVclNalSize(AL_TDimension dim, int chroma, int depth);
int AL_GetMitigatedMaxNalSize(AL_TDimension dim, int chroma, int depth);
#if ENC_T41
int AL_GetFbcMapPitch(int width, uint32_t storage);
int AL_GetFbcMapPlaneSize(int width, int height, uint32_t storage);
int AL_GetFbcMapUVSize(int chroma, int width, int height, uint32_t storage);
int AL_GetFbcMapSize(int chroma, int width, int height, uint32_t storage);
int GetPCMSize(uint32_t lcus, uint8_t log2_ctb, int chroma, uint8_t depth, bool intermediate);
int AL_GetCompDataSize(uint32_t lcus, uint8_t log2_ctb, uint8_t depth, int chroma, bool full);
#define AL_EP2_CTRL_SIZE	0x30	/* in front of the QP table */
uint32_t AL_GetAllocSizeEP1(uint8_t codec);
uint32_t AL_GetAllocSizeEP2(AL_TDimension dim, uint8_t codec, uint8_t log2_ctb);
uint32_t AL_GetAllocSizeFlexibleEP2(AL_TDimension dim, uint8_t codec, uint8_t log2_ctb, uint8_t granularity);
uint32_t AL_QPTable_GetFlexibleSize(AL_TDimension dim, uint32_t codec, uint8_t log2_ctb, uint8_t granularity);
AL_ERR AL_QPTable_CheckValidity(const uint8_t *table, AL_TDimension dim, uint32_t codec, int depth,
				uint8_t log2_ctb, bool dis_intra, bool relative);
uint32_t AL_GetAllocSizeSrc_PixPlane(uint32_t src_mode, int pitch, int height, int chroma, AL_EPlaneId id);
uint32_t AL_GetAllocSize_EncReference(AL_TDimension dim, uint8_t depth, uint8_t lcu_size, int chroma,
				      uint32_t options, uint16_t mv_vrange);
void AL_FillPlaneDesc_EncReference(AL_TPlaneDescription *p, AL_TDimension dim, int chroma, uint8_t depth,
				   bool avc, uint8_t lcu_size, uint16_t mv_vrange, uint32_t options);
uint32_t GetAllocSize_StreamPart(uint32_t profile, int cores, int slices, bool by_size);
#else
#if ENC_T40	/* T31 has the names without AL_ */
#define GetFbcMapPitch AL_GetFbcMapPitch
#define GetFbcMapSize AL_GetFbcMapSize
#else
#define AL_GetFbcMapPitch GetFbcMapPitch
#define AL_GetFbcMapSize GetFbcMapSize
#endif
int GetFbcMapPitch(int width, uint32_t storage);
int GetFbcMapSize(int chroma, int width, int height, uint32_t storage);
uint32_t AL_GetAllocSizeEP1(void);
uint32_t AL_GetAllocSizeEP2(AL_TDimension dim, uint8_t codec);
uint32_t AL_GetAllocSizeSrc_MapY(AL_TDimension dim, uint32_t src_mode);
uint32_t AL_GetAllocSizeSrc_MapUV(AL_TDimension dim, uint32_t src_mode, int chroma);
uint32_t AL_GetAllocSizeSrc(AL_TDimension dim, int chroma, uint32_t src_mode, int pitch, int height);
uint32_t AL_GetAllocSize_Src(AL_TDimension dim, uint8_t depth, int chroma, uint32_t src_mode);
uint32_t AL_GetAllocSize_EncReference(AL_TDimension dim, uint8_t depth, int chroma, bool comp);
int AL_GetCompLcuSize(uint8_t ctb, uint8_t depth, int chroma, bool full);
int AL_GetRecPitch(uint32_t depth, uint32_t width);
void AL_EncRecBuffer_FillPlaneDesc(AL_TPlaneDescription *p, AL_TDimension dim, int chroma,
				   uint8_t depth, bool align16);
#endif
uint32_t AL_GetAllocSizeEP3PerCore(void);
uint32_t AL_GetAllocSizeEP3(void);
uint32_t AL_GetAllocSizeSRD(AL_TDimension dim, uint8_t log2_ctb);
int AL_EncGetMinPitch(int width, uint8_t depth, uint32_t storage);
uint32_t AL_GetSrcStorageMode(uint32_t src_mode);
bool AL_IsSrcCompressed(uint32_t src_mode);
uint32_t AL_GetAllocSizeSrc_Y(uint32_t src_mode, int pitch, int height);
uint32_t AL_GetAllocSizeSrc_UV(uint32_t src_mode, int pitch, int height, int chroma);
int AL_GetEncoderFbcMapPitch(int width);
int AL_GetEncoderFbcMapSize(int chroma, int width, int height, int align);
uint32_t AL_GetAllocSize_CompData(AL_TDimension dim, uint8_t ctb, uint8_t depth, int chroma, bool full);
uint32_t AL_GetAllocSize_EncCompMap(AL_TDimension dim, uint8_t ctb, uint8_t cores, bool full);
uint32_t AL_GetAllocSize_MV(AL_TDimension dim, uint8_t log2_ctb, uint32_t codec);
uint32_t AL_GetAllocSize_WPP(int lcu_rows, int slices, uint8_t cores);
uint32_t AL_GetAllocSize_SliceSize(uint32_t width, uint32_t height, uint32_t slices, uint32_t log2_ctb);

/* ---- settings ---- */
void AL_sSettings_SetDefaultJPEGParam(AL_TEncSettings *s);
uint32_t AL_sSettings_GetMaxCPBSize(const AL_TEncChanParam *ch);
uint32_t AL_sSettings_GetCpbVclFactor(uint32_t profile);

#endif
