/* SPDX-License-Identifier: MIT */
/*
 * Encoder core, T31, T40 and T41: record conversion, core control, slice headers, skipped pictures.
 * The structures are in avpu/front/enc_pic.h, the record in avpu_cmd.h.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_CORE_H
#define ENC_CORE_H
#include "enc_pic.h"
#if !ENC_T31
#include "enc_request.h"
#endif
#include "enc_bits.h"

#if !ENC_T41
void Rtos_FlushCacheMemory(void *p, size_t size);
#endif

#define AVPU_CODEC_3	3	/* a third codec the converter knows, no channel uses it */

/* ---- records: 0x80 words, T41 0x400; bits that belong to no field keep their value */
#if ENC_T40
#define AVPU_KIND_WORD19	2	/* a kind of core that has word 19 */
#define CORE_KIND_ARG	, int kind
#else
#define CORE_KIND_ARG
#endif
void SliceParamToCmdRegsEnc1(const AL_TSliceParam *, uint32_t *rec, const AL_TPicBufAddrs * CORE_KIND_ARG);
void SliceParamToCmdRegsEnc2(const AL_TSliceParam *, uint32_t *rec);
void CmdRegsEnc1ToSliceParam(const uint32_t *rec, AL_TSliceParam * CORE_KIND_ARG);
void CmdRegsEnc2ToSliceParam(const uint32_t *rec, AL_TSliceParam *);
AL_TDimension GetPicDimFromCmdRegsEnc1(const uint32_t *rec);
#if ENC_T41
void ChanParamToCmdRegs(const AL_TEncChanParam *, uint32_t *rec);
void GetSliceParameters(const uint32_t *rec, AL_TSliceParam *);
void FlushCmdListMemory(uint32_t *rec);
void InvalidateStatusMemory(uint32_t *rec);
#endif
void JpegParamToCtrlRegs(const AL_TJpegParam *, uint32_t *regs);
void CtrlRegsToJpegParam(const uint32_t *regs, AL_TJpegParam *);

void InitSliceStatus(AL_TEncSliceStatus *);
void EncodingStatusRegsToSliceStatus(const uint32_t *rec, AL_TEncSliceStatus *);
void EntropyStatusRegsToSliceStatus(const uint32_t *rec, AL_TEncSliceStatus *, uint32_t max_size);
void MergeEncodingStatus(AL_TEncSliceStatus *sum, const AL_TEncSliceStatus *);
void MergeEntropyStatus(AL_TEncSliceStatus *sum, const AL_TEncSliceStatus *);
void JpegStatusToStatusRegs(const AL_TEncSliceStatus *, uint32_t *regs);

/* ---- what slice headers and sizes need of a channel; the rest belongs to the scheduler */
#if ENC_T40
#define CH_SKIP	0x3d80
#define CH_BS	0x13174
#elif ENC_T41
#define CH_SKIP	0x8078
#define CH_BS	0x17aa4
#else
#define CH_SKIP	0x3d70
#define CH_BS	0x12f94
#endif
typedef struct {
	AL_TEncChanParam tParam;		/* 00000 */
	uint8_t uSched0[CH_SKIP - sizeof(AL_TEncChanParam)];
	union {					/* CH_SKIP */
		AL_TSkippedPicture tSkip;
		uint8_t uSkip[CH_BS - CH_SKIP];
	};
	AL_TBitStreamLite *pBS;			/* CH_BS: scratch for headers */
#if ENC_T41
	bool bPpsIdZero;			/* 17aa8: one PPS for all, not the request's number */
	uint8_t uSched1[0x2b];
	int8_t iPpsBetaOffset;			/* 17ad4 */
	int8_t iPpsTcOffset;
#else
	uint8_t uPpsId;
#endif
} AL_TEncChanSliceView;
ENC_OFF(AL_TEncChanSliceView, tSkip, CH_SKIP);
ENC_OFF(AL_TEncChanSliceView, pBS, CH_BS);
#if ENC_T41
ENC_OFF(AL_TEncChanSliceView, iPpsBetaOffset, 0x17ad4);
#else
ENC_OFF(AL_TEncChanSliceView, uPpsId, CH_BS + 4);
#endif

/* Both write backwards from pStream->pVirt + offset, set sp->uNut and return the size with start code.
 * AVC, CAVLC: the last 16 to 23 bits (or all, if fewer) go to the core in sp->uUnk100 and uUnkF8; count_rest
 * tells whether the bytes these bits touch are written behind the offset, too. */
uint32_t GenerateHevcSliceHeader(const AL_TEncChanSliceView *ch, const AL_TEncRequest *req, AL_TSliceParam *sp,
				 const AL_TPicBufAddrs *addrs, const AL_TEncSliceStatus *tiles, int offset,
				 uint16_t slice);
uint32_t GenerateAvcSliceHeader(const AL_TEncChanSliceView *ch, const AL_TEncRequest *req, AL_TSliceParam *sp,
				const AL_TPicBufAddrs *addrs, int offset, bool count_rest);

/* ---- table of slice sizes (uSliceSize) or WPP row sizes: one part per slice and core, 128 byte aligned */
int GetSliceSizeOffset(const AL_TEncChanSliceView *ch, const AL_TSliceParam *sp, uint8_t core, uint16_t slice);
int GetWPPSize(const AL_TEncChanSliceView *ch, const AL_TSliceParam *sp);
int GetWPPOffset(const AL_TEncChanSliceView *ch, const AL_TSliceParam *sp, uint8_t core, uint16_t slice);
int GetWPPOrSliceSizeOffset(const AL_TEncChanSliceView *ch, const AL_TSliceParam *sp, uint8_t core, uint16_t slice);

/* ---- second pass (AVC on several cores): which record of the first pass it hangs on */
int GetSliceEnc2CmdOffset(uint8_t cores, uint16_t slices, uint16_t slice);
int GetCoreFirstEnc2CmdOffset(uint8_t cores, uint16_t slices, uint8_t core);

#if !ENC_T41	/* T41: encfront */
/* ---- what a core can do */
typedef struct {
	int32_t minWidth;
	int32_t maxWidth;
	int32_t resources;	/* blocks of 32x32 per second */
	bool enableMultiCore;
} AL_CoreConstraint;
void AL_CoreConstraintEnc_Init(AL_CoreConstraint *, int frequency, uint32_t codec);
int AL_CoreConstraintEnc_GetExpectedNumberOfCores(const AL_CoreConstraint *, const AL_TEncChanParam *);
int AL_CoreConstraintEnc_GetResources(const AL_CoreConstraint *, uint32_t codec, int width, int height,
				      uint16_t frame_rate, uint16_t clk_ratio);

/* exported by others */
void AL_CoreConstraint_Init(AL_CoreConstraint *, int frequency, int margin, int cycles, int min_width, int max_width);
int AL_CoreConstraint_GetExpectedNumberOfCores(const AL_CoreConstraint *, int width, int height, int rate, int clk_ratio);
int AL_GetResources(int width, int height, int rate, int clk_ratio);
#endif
int AL_GetAllocSize_WPP(int lcu_height, int slices, uint8_t cores);
int ceil_log2(uint16_t n);
#endif
