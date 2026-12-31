// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Bitstream writer, CABAC, RBSP writers and skipped pictures: the lib_bitstream headers of vcu-ctrl-sw in one,
 * changed to the interface of libimp 1.1.6. */
#ifndef ENC_BITS_H
#define ENC_BITS_H
#include "enc_ps.h"

typedef struct AL_t_BitStreamLite
{
  uint8_t* pData;
  int iBitCount; /* also counts what did not fit */
  int iMaxBits;
  bool isOverflow;
}AL_TBitStreamLite;

void AL_BitStreamLite_Init(AL_TBitStreamLite* pBS, uint8_t* pBuf, int iMaxSize);
void AL_BitStreamLite_Deinit(AL_TBitStreamLite* pBS);
void AL_BitStreamLite_Reset(AL_TBitStreamLite* pBS);
void AL_BitStreamLite_PutBit(AL_TBitStreamLite* pBS, uint8_t iBit);
void AL_BitStreamLite_PutBits(AL_TBitStreamLite* pBS, uint8_t iNumBits, uint32_t uValue);
void AL_BitStreamLite_AlignWithBits(AL_TBitStreamLite* pBS, uint8_t iBit);
void AL_BitStreamLite_SkipBits(AL_TBitStreamLite* pBS, int numBits);
void AL_BitStreamLite_EndOfSEIPayload(AL_TBitStreamLite* pBS);
void AL_BitStreamLite_PutU(AL_TBitStreamLite* pBS, int iNumBits, uint32_t uValue);
void AL_BitStreamLite_PutUE(AL_TBitStreamLite* pBS, uint32_t uValue);
void AL_BitStreamLite_PutSE(AL_TBitStreamLite* pBS, int32_t iValue);
uint8_t* AL_BitStreamLite_GetData(AL_TBitStreamLite* pBS);
uint8_t* AL_BitStreamLite_GetCurData(AL_TBitStreamLite* pBS);
int AL_BitStreamLite_GetBitsCount(AL_TBitStreamLite* pBS);
#if ENC_T41
void AL_BitStreamLite_PutI(AL_TBitStreamLite* pBS, int iNumBits, int32_t iValue);
#else
uint32_t bit_scan_reverse_soft(uint32_t NN);
#endif

typedef struct AL_t_CabacCtx
{
  unsigned int uLow;
  unsigned int uRange;
  unsigned int uOut;
  unsigned int uFirst;
}AL_TCabacCtx;

void AL_Cabac_Init(AL_TCabacCtx* pCtx);
void AL_Cabac_WriteBin(AL_TBitStreamLite* pBS, AL_TCabacCtx* pCtx, uint8_t* pState, uint8_t* pValMPS, uint8_t iBinVal);
void AL_Cabac_Terminate(AL_TBitStreamLite* pBS, AL_TCabacCtx* pCtx, int iBinVal);
void AL_Cabac_Finish(AL_TBitStreamLite* pBS, AL_TCabacCtx* pCtx);

typedef struct
{
  struct { uint16_t x, y; }display_primaries[3];
  struct { uint16_t x, y; }white_point;
  uint32_t max_display_mastering_luminance;
  uint32_t min_display_mastering_luminance;
}AL_TMasteringDisplayColourVolume;

typedef struct
{
  uint16_t max_content_light_level;
  uint16_t max_pic_average_light_level;
}AL_TContentLightLevel;

#if ENC_T41
typedef struct
{
  AL_ESliceType eType;
}AL_TAud;
#define AL_AUD_DATA AL_TAud const* pAud
#else
#define AL_AUD_DATA int iSliceType
#endif
void AL_RbspEncoding_WriteAUD(AL_TBitStreamLite* pBS, AL_AUD_DATA);
int AL_RbspEncoding_BeginSEI(AL_TBitStreamLite* pBS, uint8_t payloadType);
void AL_RbspEncoding_BeginSEI2(AL_TBitStreamLite* pBS, int iPayloadType, int iPayloadSize);
void AL_RbspEncoding_EndSEI(AL_TBitStreamLite* pBS, int bookmarkSEI);
void AL_RbspEncoding_CloseSEI(AL_TBitStreamLite* pBS);
#if ENC_T40
/* any payload behind the UUID; the other chips write one byte, the number of slices */
#define AL_USER_DATA uint8_t uuid[16], uint8_t const* pData, int iSize
#else
#define AL_USER_DATA uint8_t uuid[16], int8_t numSlices
#endif
void AL_RbspEncoding_WriteUserDataUnregistered(AL_TBitStreamLite* pBS, AL_USER_DATA);
#if !ENC_T41
void AL_RbspEncoding_WriteMasteringDisplayColourVolume(AL_TBitStreamLite* pBS, AL_TMasteringDisplayColourVolume* pMDCV);
#if !ENC_T31
#define writeContentLightLevel AL_RbspEncoding_WriteContentLightLevel
#endif
void writeContentLightLevel(AL_TBitStreamLite* pBS, AL_TContentLightLevel const* pCLL);
#endif

/* AVC has no VPS and active parameter sets, on T31 also no content light level: NULL. T41 has neither of the
 * two light SEI. Start codes are the NAL writer's business, on T41 this one's. */
typedef struct
{
  int (* GetCodec)(void);
  void (* WriteAUD)(AL_TBitStreamLite* pBS, AL_AUD_DATA);
#if ENC_T41
  void (* WriteStartCode)(AL_TBitStreamLite* pBS, int nut, int eStartCodeBytesAligned); /* 1: 3 bytes, 2: 4, else by type */
#endif
  void (* WriteVPS)(AL_TBitStreamLite* pBS, AL_TVps const* pVps);
  void (* WriteSPS)(AL_TBitStreamLite* pBS, AL_TSps const* pSps, int iLayerId);
  void (* WritePPS)(AL_TBitStreamLite* pBS, AL_TPps const* pPps);
  void (* WriteSEI_ActiveParameterSets)(AL_TBitStreamLite* pBS, AL_THevcVps const* pVps, AL_TSps const* pISps);
  void (* WriteSEI_BufferingPeriod)(AL_TBitStreamLite* pBS, AL_TSps const* pISps, int iInitialCpbRemovalDelay, int iInitialCpbRemovalOffset);
  void (* WriteSEI_RecoveryPoint)(AL_TBitStreamLite* pBS, int iRecoveryFrameCount);
  void (* WriteSEI_PictureTiming)(AL_TBitStreamLite* pBS, AL_TSps const* pISps, int iAuCpbRemovalDelay, int iPicDpbOutputDelay, int iPicStruct);
#if !ENC_T41
  void (* WriteSEI_MasteringDisplayColourVolume)(AL_TBitStreamLite* pBS, AL_TMasteringDisplayColourVolume* pMDCV);
  void (* WriteSEI_ContentLightLevel)(AL_TBitStreamLite* pBS, AL_TContentLightLevel const* pCLL);
#endif
  void (* WriteSEI_UserDataUnregistered)(AL_TBitStreamLite* pBS, AL_USER_DATA);
}AL_TRbspWriter;

const AL_TRbspWriter* AL_GetAvcRbspWriter(void);
const AL_TRbspWriter* AL_GetHevcRbspWriter(void);

#if ENC_T41
#define AL_MAX_TILE_ROWS 22

typedef struct
{
  uint32_t uOffset;
  uint32_t uSize; /* without emulation prevention */
  uint16_t uNumTiles;
}AL_TSkippedSlice;

typedef struct AL_t_SkippedPicture
{
  void* hBuf;
  uint8_t* pData;
  int iBufSize;
  int iNumSlices;
  AL_TSkippedSlice tSkippedSlice[AL_MAX_TILE_ROWS];
  uint32_t uTileSizes[AL_MAX_TILE_ROWS]; /* with emulation prevention; one core */
  int iNumBins;
}AL_TSkippedPicture;
ENC_OFF(AL_TSkippedPicture, uTileSizes, 0x118);
ENC_OFF(AL_TSkippedPicture, iNumBins, 0x170);
#else
typedef struct AL_t_SkippedPicture
{
  void* hBuf;
  uint8_t* pData;
  int iBufSize;
  int iNumBits;
  int iNumBins;
  int iNumTiles;
  uint32_t uTileSizes[]; /* bytes, without emulation prevention; the length is not known here */
}AL_TSkippedPicture;
#endif

#if ENC_T41
#define AL_SLICE_PER_ROW , bool bOneSlicePerTileRow
int AddAntiEmulSizeInBytes(AL_TBitStreamLite* pBS);
#else
#define AL_SLICE_PER_ROW
#endif
void AL_AVC_GenerateSkippedPictureCavlc(AL_TBitStreamLite* pBS, int iNumMBs);
unsigned int AL_AVC_GenerateSkippedPictureCabac(AL_TBitStreamLite* pBS, int iCabacInitIdc, int iNumMBs);
bool AL_AVC_GenerateSkippedPicture(AL_TSkippedPicture* pSkipPict, int iNumMBs, bool bCabac, int iCabacInitIdc);
bool AL_HEVC_GenerateSkippedPicture(AL_TSkippedPicture* pSkipPict, int iWidth, int iHeight, uint8_t uLog2MaxCuSize, uint8_t uLog2MinCuSize, int iTileColumns, int iTileRows, uint16_t const* pTileWidths, uint16_t const* pTileHeights AL_SLICE_PER_ROW);
#endif
