// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Source pictures must have the format and the size of the channel */
#include "enc_ctx.h"

void AL_SrcBuffersChecker_Init(AL_TSrcBufferChecker *c, const AL_TEncChanParam *ch)
{
	c->tDim.iWidth = ch->uSrcWidth;
	c->tDim.iHeight = ch->uSrcHeight;
	c->tMaxDim = c->tDim;
	c->tPicFormat = AL_EncGetSrcPicFormat(AL_GET_CHROMA_MODE(ch->ePicFormat), ch->uSrcBitDepth,
					      AL_GetSrcStorageMode(ch->eSrcMode),
					      AL_IsSrcCompressed(ch->eSrcMode));
	c->tFourCC = AL_GetFourCC(c->tPicFormat);
	c->eSrcMode = ch->eSrcMode;
}

bool AL_SrcBuffersChecker_CanBeUsed(const AL_TSrcBufferChecker *c, const AL_TBuffer *b)
{
	size_t need[AL_BUFFER_MAX_CHUNK] = { 0 };
	AL_TDimension dim;
	TFourCC fourcc;
	int pitch, height, chroma, i;
#if ENC_T41
	AL_EPlaneId planes[AL_PLANE_MAX_ENUM];
	AL_TPicFormat fmt;
	int num;
#endif

	if (!b || !AL_Buffer_GetMetaData(b, AL_META_TYPE_PIXMAP))
		return false;
	dim = AL_PixMapBuffer_GetDimension(b);
	fourcc = AL_PixMapBuffer_GetFourCC(b);
	pitch = AL_PixMapBuffer_GetPlanePitch(b, AL_PLANE_Y);
	if (dim.iWidth != c->tDim.iWidth || dim.iHeight != c->tDim.iHeight || fourcc != c->tFourCC)
		return false;
	if (pitch < AL_EncGetMinPitch(dim.iWidth, AL_GetBitDepth(fourcc), AL_GetStorageMode(fourcc)) ||
	    pitch % (ENC_T41 ? 32 : ENC_T40 ? 8 : 16))
		return false;
	height = round_up(dim.iHeight, 8);
#if ENC_T41
	if (!AL_GetPicFormat(fourcc, &fmt))
		return false;
	chroma = fmt.eChromaMode;
	num = AL_Plane_GetBufferPixelPlanes(fmt.eChromaOrder, planes);
	for (i = 0; i < num; i++) {
		int chunk = AL_PixMapBuffer_GetPlaneChunkIdx(b, planes[i]);

		if (chunk < 0 || chunk >= AL_BUFFER_MAX_CHUNK)
			return false;
		if (planes[i] != AL_PLANE_Y &&
		    AL_PixMapBuffer_GetPlanePitch(b, planes[i]) != AL_GetChromaPitch(fourcc, pitch))
			return false;
		need[chunk] += AL_GetAllocSizeSrc_PixPlane(c->eSrcMode, pitch, height, chroma, planes[i]);
	}
#else
	chroma = AL_GetChromaMode(fourcc);
	if (chroma != AL_CHROMA_4_0_0 && AL_PixMapBuffer_GetPlanePitch(b, AL_PLANE_UV) != pitch)
		return false;

	for (i = 0; i < AL_PLANE_MAX_ENUM; i++) {
		int chunk = AL_PixMapBuffer_GetPlaneChunkIdx(b, i);

		if (chunk < 0)
			continue;
		if (chunk >= AL_BUFFER_MAX_CHUNK)
			return false;
		if (i == AL_PLANE_Y)
			need[chunk] += AL_GetAllocSizeSrc_Y(c->eSrcMode, pitch, height);
		else if (i == AL_PLANE_UV)
			need[chunk] += AL_GetAllocSizeSrc_UV(c->eSrcMode, pitch, height, chroma);
		else if (i == AL_PLANE_MAP_Y)
			need[chunk] += AL_GetAllocSizeSrc_MapY(dim, c->eSrcMode);
		else
			need[chunk] += AL_GetAllocSizeSrc_MapUV(dim, c->eSrcMode, chroma);
	}
#endif
	for (i = 0; i < AL_BUFFER_MAX_CHUNK; i++)
		if (need[i] && AL_Buffer_GetSizeChunk(b, i) < need[i])
			return false;
	return true;
}
