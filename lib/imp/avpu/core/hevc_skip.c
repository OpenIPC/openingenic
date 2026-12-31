// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT

#include <assert.h>
#include "enc_bits.h"

#define Min(a, b) ((a) < (b) ? (a) : (b))

static unsigned int AL_sHEVC_WriteSkippedCU(AL_TBitStreamLite* pBS, AL_TCabacCtx* pCtx, uint8_t* pState, uint8_t* pValMPS, int iAvailA, int iAvailB, int iSplit)
{
  unsigned int uBins = 0;

  // split_cu_flag
  if(!iSplit)
  {
    AL_Cabac_WriteBin(pBS, pCtx, &pState[0], &pValMPS[0], 0);
    uBins++;
  }

  // cu_skip_flag
  int iCtx = 1;

  if(iAvailA)
    iCtx++;

  if(iAvailB)
    iCtx++;

  AL_Cabac_WriteBin(pBS, pCtx, &pState[iCtx], &pValMPS[iCtx], 1);
  uBins++;

  // Merge Idx
  AL_Cabac_WriteBin(pBS, pCtx, &pState[4], &pValMPS[4], 0);
  uBins++;

  return uBins;
}

static unsigned int AL_sHEVC_WriteSkippedCuRight(AL_TBitStreamLite* pBS, AL_TCabacCtx* pCtx, uint8_t* pState, uint8_t* pValMPS, int iAvailB, int iMod, int iMsk)
{
  unsigned int uBins = 0;

  if(iMsk == 1)
  {
    uBins += AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, 1, iAvailB, 1);
    uBins += AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, 1, 1, 1);
    return uBins;
  }

  if(iMod & iMsk)
    uBins += AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, 1, iAvailB, 0);

  if(iMod & (iMsk - 1))
    uBins += AL_sHEVC_WriteSkippedCuRight(pBS, pCtx, pState, pValMPS, iAvailB, iMod, iMsk >> 1);

  if(iMod & iMsk)
    uBins += AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, 1, 1, 0);

  if(iMod & (iMsk - 1))
    uBins += AL_sHEVC_WriteSkippedCuRight(pBS, pCtx, pState, pValMPS, 1, iMod, iMsk >> 1);

  return uBins;
}

static unsigned int AL_sHEVC_WriteSkippedCuBottom(AL_TBitStreamLite* pBS, AL_TCabacCtx* pCtx, uint8_t* pState, uint8_t* pValMPS, int iAvailA, int iMod, int iMsk)
{
  unsigned int uBins = 0;

  if(iMsk == 1)
  {
    uBins += AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, iAvailA, 1, 1);
    uBins += AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, 1, 1, 1);
    return uBins;
  }

  if(iMod & iMsk)
  {
    uBins += AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, iAvailA, 1, 0);
    uBins += AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, 1, 1, 0);
  }

  if(iMod & (iMsk - 1))
  {
    uBins += AL_sHEVC_WriteSkippedCuBottom(pBS, pCtx, pState, pValMPS, iAvailA, iMod, iMsk >> 1);
    uBins += AL_sHEVC_WriteSkippedCuBottom(pBS, pCtx, pState, pValMPS, 1, iMod, iMsk >> 1);
  }
  return uBins;
}

static unsigned int AL_sHEVC_WriteSkippedCuBotRight(AL_TBitStreamLite* pBS, AL_TCabacCtx* pCtx, uint8_t* pState, uint8_t* pValMPS, int iModW, int iModH, int iMsk)
{
  if(iMsk == 1)
    return AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, 1, 1, 1);

  unsigned int uBins = 0;

  if(iModH & iMsk)
  {
    if(iModW & iMsk)
      uBins += AL_sHEVC_WriteSkippedCU(pBS, pCtx, pState, pValMPS, 1, 1, 0);

    if(iModW & (iMsk - 1))
      uBins += AL_sHEVC_WriteSkippedCuRight(pBS, pCtx, pState, pValMPS, 1, iModW, iMsk >> 1);
  }

  if(iModH & (iMsk - 1))
  {
    if(iModW & iMsk)
      uBins += AL_sHEVC_WriteSkippedCuBottom(pBS, pCtx, pState, pValMPS, 1, iModH, iMsk >> 1);

    if(iModW & (iMsk - 1))
      uBins += AL_sHEVC_WriteSkippedCuBotRight(pBS, pCtx, pState, pValMPS, iModW, iModH, iMsk >> 1);
  }
  return uBins;
}

static unsigned int AL_sHEVC_GenerateSkippedTileCabac(AL_TBitStreamLite* pBS, bool bLastTile, int iWidth, int iHeight, uint8_t uLog2MaxCuSize, uint8_t uMinCuSize, uint32_t uNumLCU)
{
  AL_TCabacCtx Ctx;

  AL_Cabac_Init(&Ctx);

  uint8_t pState[5] =
  {
    16, 15, 8, 16, 16
  }; // cabac initialization with QP 26
  uint8_t pValMPS[5] =
  {
    0, 0, 1, 1, 0
  };

  uint32_t uWidthLCU = (iWidth + (1 << uLog2MaxCuSize) - 1) >> uLog2MaxCuSize;
  uint32_t uHeightLCU = iHeight >> uLog2MaxCuSize;

  int iW = (iWidth % (1 << uLog2MaxCuSize)) >> uMinCuSize;
  int iH = (iHeight % (1 << uLog2MaxCuSize)) >> uMinCuSize;
  int iT = 1 << (uLog2MaxCuSize - uMinCuSize);

  unsigned int uBins = 0;

  for(uint32_t uLCU = 0; uLCU < uNumLCU; uLCU++)
  {
    int iRightColumn = ((uLCU % uWidthLCU) == (uWidthLCU - 1));
    int iBottomRow = ((uLCU / uWidthLCU) == uHeightLCU);

    if(iRightColumn && iW && iBottomRow && iH)
      uBins += AL_sHEVC_WriteSkippedCuBotRight(pBS, &Ctx, pState, pValMPS, iW, iH, iT >> 1);
    else if(iRightColumn && iW)
      uBins += AL_sHEVC_WriteSkippedCuRight(pBS, &Ctx, pState, pValMPS, (uLCU >= uWidthLCU), iW, iT >> 1);
    else if(iBottomRow && iH)
      uBins += AL_sHEVC_WriteSkippedCuBottom(pBS, &Ctx, pState, pValMPS, (uLCU % uWidthLCU), iH, iT >> 1);
    else
      uBins += AL_sHEVC_WriteSkippedCU(pBS, &Ctx, pState, pValMPS, (uLCU >= uWidthLCU), (uLCU % uWidthLCU), 0);

    bool bLastLCU = (uLCU == (uNumLCU - 1));
    int end_of_slice_segment_flag = (bLastTile && bLastLCU) ? 1 : 0;
    AL_Cabac_Terminate(pBS, &Ctx, end_of_slice_segment_flag);
    uBins++;

    if(!bLastTile && bLastLCU)
    {
      int end_of_subset_one_bit = 1;
      AL_Cabac_Terminate(pBS, &Ctx, end_of_subset_one_bit);
      uBins++;
    }
  }

  AL_Cabac_Finish(pBS, &Ctx);

  return uBins;
}

#if ENC_T41
int AddAntiEmulSizeInBytes(AL_TBitStreamLite* pBS)
{
  int const numBytes = (AL_BitStreamLite_GetBitsCount(pBS) + 7) / 8;
  uint8_t const* bitstream = AL_BitStreamLite_GetData(pBS);
  int insertedBytes = 0;
  int numConsecutiveZero = 0;

  for(int i = 0; i < numBytes; i++)
  {
    if(numConsecutiveZero == 2 && bitstream[i] <= 0x03)
    {
      insertedBytes++;
      numConsecutiveZero = 0;
    }

    if(bitstream[i] == 0x00)
      numConsecutiveZero++;
    else
      numConsecutiveZero = 0;
  }

  return insertedBytes;
}

bool AL_HEVC_GenerateSkippedPicture(AL_TSkippedPicture* pSkipPict, int iWidth, int iHeight, uint8_t uLog2MaxCuSize, uint8_t uMinCuSize, int iTileColumns, int iTileRows, uint16_t const* pTileWidths, uint16_t const* pTileHeights, bool bOneSlicePerTileRow)
{
  if(!pSkipPict || !pSkipPict->pData)
    return false;

  AL_TBitStreamLite BS;
  AL_BitStreamLite_Init(&BS, pSkipPict->pData, pSkipPict->iBufSize);

  AL_TSkippedSlice* pSlice = NULL;
  int iPrevBitsCount = 0;
  int iBinsCount = 0;
  int iTile = 0;
  int H = iHeight;

  pSkipPict->iNumSlices = 0;

  for(int iTileRow = 0; iTileRow < iTileRows; ++iTileRow)
  {
    bool bLastRow = bOneSlicePerTileRow || iTileRow == (iTileRows - 1);
    int W = iWidth;

    if(bOneSlicePerTileRow || iTileRow == 0)
    {
      pSlice = &pSkipPict->tSkippedSlice[pSkipPict->iNumSlices];
      pSlice->uOffset = (AL_BitStreamLite_GetBitsCount(&BS) + 7) / 8;
      pSlice->uSize = 0;
      pSlice->uNumTiles = 0;
    }

    for(int iTileColumn = 0; iTileColumn < iTileColumns; ++iTileColumn)
    {
      bool bLastTile = bLastRow && iTileColumn == (iTileColumns - 1);
      uint32_t uTileNumLCU = pTileWidths[iTileColumn] * pTileHeights[iTileRow];
      int iTileWidth = Min(pTileWidths[iTileColumn] << uLog2MaxCuSize, W);
      int iTileHeight = Min(pTileHeights[iTileRow] << uLog2MaxCuSize, H);
      iBinsCount = AL_sHEVC_GenerateSkippedTileCabac(&BS, bLastTile, iTileWidth, iTileHeight, uLog2MaxCuSize, uMinCuSize, uTileNumLCU);

      int iBitsCount = AL_BitStreamLite_GetBitsCount(&BS) + AddAntiEmulSizeInBytes(&BS) * 8;
      assert(((iBitsCount - iPrevBitsCount) % 8) == 0);
      pSkipPict->uTileSizes[iTile++] = (iBitsCount - iPrevBitsCount) / 8;
      iPrevBitsCount = iBitsCount;
      pSlice->uNumTiles++;

      W -= (pTileWidths[iTileColumn] << uLog2MaxCuSize);
    }

    if(bLastRow)
    {
      pSlice->uSize = (AL_BitStreamLite_GetBitsCount(&BS) + 7) / 8 - pSlice->uOffset;
      pSkipPict->iNumSlices++;
    }

    H -= (pTileHeights[iTileRow] << uLog2MaxCuSize);
  }

  pSkipPict->iNumBins = iBinsCount; // of the last tile only

  AL_BitStreamLite_Deinit(&BS);

  return true;
}
#else
bool AL_HEVC_GenerateSkippedPicture(AL_TSkippedPicture* pSkipPict, int iWidth, int iHeight, uint8_t uLog2MaxCuSize, uint8_t uMinCuSize, int iTileColumns, int iTileRows, uint16_t const* pTileWidths, uint16_t const* pTileHeights)
{
  if(!pSkipPict || !pSkipPict->pData)
    return false;

  AL_TBitStreamLite BS;
  AL_BitStreamLite_Init(&BS, pSkipPict->pData, pSkipPict->iBufSize);

  int iPrevBitsCount = 0;
  int iBinsCount = 0;
  int iTile = 0;
  int H = iHeight;

  for(int iTileRow = 0; iTileRow < iTileRows; ++iTileRow)
  {
    int W = iWidth;

    for(int iTileColumn = 0; iTileColumn < iTileColumns; ++iTileColumn)
    {
      bool bLastTile = iTileColumn == (iTileColumns - 1) && iTileRow == (iTileRows - 1);
      uint32_t uTileNumLCU = pTileWidths[iTileColumn] * pTileHeights[iTileRow];
      int iTileWidth = Min(pTileWidths[iTileColumn] << uLog2MaxCuSize, W);
      int iTileHeight = Min(pTileHeights[iTileRow] << uLog2MaxCuSize, H);
      iBinsCount = AL_sHEVC_GenerateSkippedTileCabac(&BS, bLastTile, iTileWidth, iTileHeight, uLog2MaxCuSize, uMinCuSize, uTileNumLCU);

      int iBitsCount = AL_BitStreamLite_GetBitsCount(&BS);
      assert(((iBitsCount - iPrevBitsCount) % 8) == 0);
      pSkipPict->uTileSizes[iTile++] = (iBitsCount - iPrevBitsCount) / 8;
      iPrevBitsCount = iBitsCount;

      W -= (pTileWidths[iTileColumn] << uLog2MaxCuSize);
    }

    H -= (pTileHeights[iTileRow] << uLog2MaxCuSize);
  }

  pSkipPict->iNumBits = iPrevBitsCount;
  pSkipPict->iNumBins = iBinsCount; // of the last tile only
  pSkipPict->iNumTiles = iTileRows * iTileColumns;

  AL_BitStreamLite_Deinit(&BS);

  return true;
}
#endif
