// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Sizes and pitches of the buffers of the encoder hardware */
#include "enc_front.h"

#define EP3_SIZE_PER_CORE 0x1420
#define MV_HEADER	0x100

#if !ENC_T41
#define EP1_SIZE	0x6400
#define PITCH_ALIGN_SRC	(ENC_T40 ? 8 : 16)
#else
#define PITCH_ALIGN_SRC	32
#endif

static int blocks(AL_TDimension d, int log2)
{
	return round_up(d.iWidth, 1 << log2) / (1 << log2) * (round_up(d.iHeight, 1 << log2) / (1 << log2));
}

int GetBlk64x64(AL_TDimension dim)
{
	return blocks(dim, 6);
}

#if !ENC_T41
int GetBlk32x32(AL_TDimension dim)
{
	return blocks(dim, 5);
}
#endif

int GetBlk16x16(AL_TDimension dim)
{
	return blocks(dim, 4);
}

#if ENC_T41
/* As before the size of 4:2:0, which is all the hardware takes */
int GetPcmVclNalSize(AL_TDimension dim, int chroma, int depth)
{
	(void)chroma;
	return (depth * 6144 / 4 * 7 + 47) / 48 * GetBlk64x64(dim);
}

/* room for blocks coded without gain; intermediate: twice that and a header */
int GetPCMSize(uint32_t lcus, uint8_t log2_ctb, int chroma, uint8_t depth, bool intermediate)
{
	static const uint16_t size[4][3] = {
		{ 512, 2048, 8096 }, { 768, 3072, 12288 }, { 1024, 4096, 16384 }, { 1536, 6144, 24576 },
	};
	int n = size[chroma][log2_ctb - 4] * depth / 8;

	return round_up(intermediate ? n + 3 : n, 32) * lcus;
}
#else
/* samples of 64x64 pixels, with chroma */
static int samples64(int chroma)
{
	static const uint16_t n[] = { 4096, 6144, 8192, 12288 };

	return n[chroma];
}

/* Slice data of a picture that is taken for the largest.  By the samples of 32x32 pixels, but only
 * the number of 64x64 blocks: a quarter of the uncompressed size and 1/6 more.  Buffer sizes and
 * the limit of the bit rate depend on it. */
int GetPcmVclNalSize(AL_TDimension dim, int chroma, int depth)
{
	return (samples64(chroma) / 4 * depth * 7 + 47) / 48 * GetBlk64x64(dim);
}
#endif

/* with room for the headers of one slice per row and the parameter sets */
int AL_GetMitigatedMaxNalSize(AL_TDimension dim, int chroma, int depth)
{
	return round_up(GetPcmVclNalSize(dim, chroma, depth) +
			(round_up(dim.iHeight, 16) / 16 + 1) * 512, 32);
}

/* ---- maps of compressed pictures ---- */
#if ENC_T41
int AL_GetFbcMapPitch(int width, uint32_t storage)
{
	assert(storage == AL_FB_TILE_32x4 || storage == AL_FB_TILE_64x4);
	return (width + 4095u) / 4096 * (storage == AL_FB_TILE_64x4 ? 32 : 64) & 0xffe0;
}

int AL_GetFbcMapPlaneSize(int width, int height, uint32_t storage)
{
	return AL_GetFbcMapPitch(width, storage) * round_up(round_up(height, 4) / 4, 16);
}

int AL_GetFbcMapUVSize(int chroma, int width, int height, uint32_t storage)
{
	if (chroma != AL_CHROMA_4_2_0 && chroma != AL_CHROMA_4_2_2)
		return 0;
	return AL_GetFbcMapPlaneSize(width, chroma == AL_CHROMA_4_2_0 ? height / 2 : height, storage);
}

int AL_GetFbcMapSize(int chroma, int width, int height, uint32_t storage)
{
	int luma = AL_GetFbcMapPlaneSize(width, height, storage);

	if (chroma == AL_CHROMA_4_4_4)
		return luma * 3;
	return luma + AL_GetFbcMapUVSize(chroma, width, height, storage);
}
#else
int GetFbcMapPitch(int width, uint32_t storage)
{
	assert(storage == AL_FB_TILE_32x4 || storage == AL_FB_TILE_64x4);
	return (uint16_t)((width + 4095u) / 4096 * (storage == AL_FB_TILE_64x4 ? 32 : 64));
}

int GetFbcMapSize(int chroma, int width, int height, uint32_t storage)
{
	uint32_t luma = GetFbcMapPitch(width, storage) * (height / 4);

	switch (chroma) {
	case AL_CHROMA_4_2_0: return luma + luma / 2;
	case AL_CHROMA_4_2_2: return luma * 2;
	default: return luma;
	}
}
#endif

int AL_GetEncoderFbcMapPitch(int width)
{
	return AL_GetFbcMapPitch(width, AL_FB_TILE_64x4);
}

int AL_GetEncoderFbcMapSize(int chroma, int width, int height, int align)
{
	return AL_GetFbcMapSize(chroma, round_up(width, align), round_up(height, align), AL_FB_TILE_64x4);
}

/* ---- tables ---- */
#if ENC_T41
/* lambdas and scaling lists, or the tables of JPEG */
uint32_t AL_GetAllocSizeEP1(uint8_t codec)
{
	switch (codec) {
	case AL_CODEC_AVC:
	case AL_CODEC_HEVC: return 0x6500;
	case AL_CODEC_JPEG: return 0x7a0;
	default: return 0x100;
	}
}

uint32_t AL_GetAllocSizeFlexibleEP2(AL_TDimension dim, uint8_t codec, uint8_t log2_ctb, uint8_t granularity)
{
	return AL_EP2_CTRL_SIZE + AL_QPTable_GetFlexibleSize(dim, codec, log2_ctb, granularity);
}

uint32_t AL_GetAllocSizeEP2(AL_TDimension dim, uint8_t codec, uint8_t log2_ctb)
{
	return AL_GetAllocSizeFlexibleEP2(dim, codec, log2_ctb, 1);
}
#else
uint32_t AL_GetAllocSizeEP1(void)
{
	return EP1_SIZE;
}

uint32_t AL_GetAllocSizeEP2(AL_TDimension dim, uint8_t codec)
{
	int n = codec == AL_CODEC_HEVC ? GetBlk32x32(dim) * 8 : GetBlk16x16(dim);

	return round_up(n, 128) + 0x40;
}
#endif

uint32_t AL_GetAllocSizeEP3PerCore(void)
{
	return EP3_SIZE_PER_CORE;
}

uint32_t AL_GetAllocSizeEP3(void)
{
	return round_up(EP3_SIZE_PER_CORE, 128);
}

uint32_t AL_GetAllocSizeSRD(AL_TDimension dim, uint8_t log2_ctb)
{
	dim.iWidth = round_up(dim.iWidth, 32);

	return blocks(dim, log2_ctb) << ((log2_ctb - 2) * 2);
}

/* ---- source pictures ---- */
int AL_EncGetMinPitch(int width, uint8_t depth, uint32_t storage)
{
	return ComputeRndPitch(width, depth, storage, PITCH_ALIGN_SRC);
}

uint32_t AL_GetSrcStorageMode(uint32_t src_mode)
{
	switch (src_mode) {
	case 4: case 5: return AL_FB_TILE_64x4;
	case 6: case 7: return AL_FB_TILE_32x4;
	default: return AL_FB_RASTER;
	}
}

bool AL_IsSrcCompressed(uint32_t src_mode)
{
	return src_mode == 5 || src_mode == 7;
}

#if ENC_T41
static uint32_t plane_order(int chroma)
{
	return chroma == AL_CHROMA_4_0_0 ? AL_C_ORDER_NONE :
	       chroma == AL_CHROMA_4_4_4 ? AL_C_ORDER_U_V : AL_C_ORDER_SEMIPLANAR;
}

uint32_t AL_GetAllocSizeSrc_PixPlane(uint32_t src_mode, int pitch, int height, int chroma, AL_EPlaneId id)
{
	uint32_t size;

	if (!AL_Plane_Exists(plane_order(chroma), false, id))
		return 0;
	size = height * pitch / AL_GetNumLinesInPitch(AL_GetSrcStorageMode(src_mode));
	if (id == AL_PLANE_UV && chroma == AL_CHROMA_4_2_0)
		size /= 2;
	return size;
}

uint32_t AL_GetAllocSizeSrc_Y(uint32_t src_mode, int pitch, int height)
{
	return AL_GetAllocSizeSrc_PixPlane(src_mode, pitch, height, AL_CHROMA_4_0_0, AL_PLANE_Y);
}

uint32_t AL_GetAllocSizeSrc_UV(uint32_t src_mode, int pitch, int height, int chroma)
{
	return AL_GetAllocSizeSrc_PixPlane(src_mode, pitch, height, chroma, AL_PLANE_UV);
}

/* ---- reconstructed pictures: tiles of 64x4 ---- */
uint32_t AL_GetAllocSize_EncReference(AL_TDimension dim, uint8_t depth, uint8_t lcu_size, int chroma,
				      uint32_t options, uint16_t mv_vrange)
{
	bool ring = options & AL_OPT_MMA;
	uint32_t size;

	dim.iWidth = round_up(dim.iWidth, 64);
	dim.iHeight = round_up(dim.iHeight, 64);
	size = dim.iWidth * (dim.iHeight + (ring ? lcu_size + (mv_vrange + 3) / 4 * 8 : 0));
	switch (chroma) {
	case AL_CHROMA_4_0_0: break;
	case AL_CHROMA_4_2_0: size = size * 3 / 2; break;
	case AL_CHROMA_4_2_2: size *= 2; break;
	case AL_CHROMA_4_4_4: size *= 3; break;
	default: assert(0);
	}
	assert(depth <= 12);
	if (depth > 8)
		size = size * depth / 8;
	if (options & AL_OPT_COMPRESS)
		size += AL_GetEncoderFbcMapSize(chroma, dim.iWidth, dim.iHeight, 16) << ring;
	return size;
}

/* offset and pitch of the plane whose number the caller has set */
void AL_FillPlaneDesc_EncReference(AL_TPlaneDescription *p, AL_TDimension dim, int chroma, uint8_t depth,
				   bool avc, uint8_t lcu_size, uint16_t mv_vrange, uint32_t options)
{
	AL_EPlaneId id = p->ePlaneId;
	int nth = id == AL_PLANE_Y || id == AL_PLANE_MAP_Y ? 0 : id == AL_PLANE_V || id == AL_PLANE_MAP_V ? 2 : 1;

	assert(id < AL_PLANE_MAX_ENUM);
	options &= ~AL_OPT_COMPRESS;
	if (AL_Plane_IsPixelPlane(id)) {
		p->iPitch = round_up(dim.iWidth, 64) * 4 * depth / 8;
		p->iOffset = nth * AL_GetAllocSize_EncReference(dim, depth, lcu_size, AL_CHROMA_4_0_0,
								options, mv_vrange);
		return;
	}
	p->iPitch = AL_GetEncoderFbcMapPitch(dim.iWidth);
	p->iOffset = AL_GetAllocSize_EncReference(dim, depth, lcu_size, chroma, options, mv_vrange) +
		     nth * AL_GetEncoderFbcMapSize(AL_CHROMA_4_0_0, dim.iWidth, dim.iHeight, avc ? 16 : 8);
}

/* ---- between the two passes of AVC on several cores ---- */
int AL_GetCompDataSize(uint32_t lcus, uint8_t log2_ctb, uint8_t depth, int chroma, bool full)
{
	return full ? GetPCMSize(lcus, log2_ctb, chroma, depth, true) : (int)lcus * 0x520;
}

uint32_t AL_GetAllocSize_CompData(AL_TDimension dim, uint8_t log2_ctb, uint8_t depth, int chroma, bool full)
{
	return AL_GetCompDataSize(GetBlk16x16(dim), log2_ctb, depth, chroma, full);
}

/* list of the parts of a stream; by_size: slices are cut by their size, as many as there can be */
uint32_t GetAllocSize_StreamPart(uint32_t profile, int cores, int slices, bool by_size)
{
	int headers = AL_GET_CODEC(profile) == AL_CODEC_JPEG ? 0 : 16;

	return round_up(((by_size ? AL_MAX_ENC_SLICE : slices) * cores + headers) * sizeof(AL_TStreamPart), 128);
}
#else
static uint32_t chroma_size(uint32_t luma, int chroma)
{
	switch (chroma) {
	case AL_CHROMA_4_0_0: return 0;
	case AL_CHROMA_4_2_0: return luma / 2;
	case AL_CHROMA_4_2_2: return luma;
	default:
		assert(0);
		return 0;
	}
}

uint32_t AL_GetAllocSizeSrc_Y(uint32_t src_mode, int pitch, int height)
{
	return height * pitch / AL_GetNumLinesInPitch(AL_GetSrcStorageMode(src_mode));
}

uint32_t AL_GetAllocSizeSrc_UV(uint32_t src_mode, int pitch, int height, int chroma)
{
	return chroma_size(AL_GetAllocSizeSrc_Y(src_mode, pitch, height), chroma);
}

uint32_t AL_GetAllocSizeSrc_MapY(AL_TDimension dim, uint32_t src_mode)
{
	if (!AL_GET_SRC_COMP(src_mode))
		return 0;
	return GetFbcMapSize(AL_CHROMA_4_0_0, dim.iWidth, dim.iHeight, AL_GetSrcStorageMode(src_mode));
}

uint32_t AL_GetAllocSizeSrc_MapUV(AL_TDimension dim, uint32_t src_mode, int chroma)
{
	return chroma_size(AL_GetAllocSizeSrc_MapY(dim, src_mode), chroma);
}

uint32_t AL_GetAllocSizeSrc(AL_TDimension dim, int chroma, uint32_t src_mode, int pitch, int height)
{
	return AL_GetAllocSizeSrc_Y(src_mode, pitch, height) +
	       AL_GetAllocSizeSrc_UV(src_mode, pitch, height, chroma) +
	       AL_GetAllocSizeSrc_MapY(dim, src_mode) +
	       AL_GetAllocSizeSrc_MapUV(dim, src_mode, chroma);
}

uint32_t AL_GetAllocSize_Src(AL_TDimension dim, uint8_t depth, int chroma, uint32_t src_mode)
{
	int pitch = AL_EncGetMinPitch(dim.iWidth, depth, AL_GetSrcStorageMode(src_mode));

	return AL_GetAllocSizeSrc(dim, chroma, src_mode, pitch, dim.iHeight);
}

/* ---- reconstructed pictures: tiles of 64x4 ---- */
uint32_t AL_GetAllocSize_EncReference(AL_TDimension dim, uint8_t depth, int chroma, bool comp)
{
	uint32_t size = GetBlk64x64(dim) * samples64(chroma);

	if (depth > 8)
		size = size * (ENC_T40 ? depth : 10) / 8;
	if (comp)
		size += AL_GetEncoderFbcMapSize(chroma, round_up(dim.iWidth, 64), round_up(dim.iHeight, 64), 16);
	return size;
}

int AL_GetRecPitch(uint32_t depth, uint32_t width)
{
	return (width + 63) / 64 * (depth > 8 ? 320 : 256);
}

/* offset and pitch of the plane whose number the caller has set */
void AL_EncRecBuffer_FillPlaneDesc(AL_TPlaneDescription *p, AL_TDimension dim, int chroma,
				   uint8_t depth, bool align16)
{
	switch (p->ePlaneId) {
	case AL_PLANE_Y:
		p->iOffset = 0;
		p->iPitch = AL_GetRecPitch(depth, dim.iWidth);
		break;
	case AL_PLANE_UV:
		p->iOffset = AL_GetAllocSize_EncReference(dim, depth, AL_CHROMA_4_0_0, false);
		p->iPitch = AL_GetRecPitch(depth, dim.iWidth);
		break;
	case AL_PLANE_MAP_Y:
		p->iOffset = AL_GetAllocSize_EncReference(dim, depth, chroma, false);
		p->iPitch = AL_GetEncoderFbcMapPitch(dim.iWidth);
		break;
	case AL_PLANE_MAP_UV:
		p->iOffset = AL_GetAllocSize_EncReference(dim, depth, chroma, false) +
			     AL_GetEncoderFbcMapSize(AL_CHROMA_4_0_0, dim.iWidth, dim.iHeight,
						     align16 ? 16 : 8);
		p->iPitch = AL_GetEncoderFbcMapPitch(dim.iWidth);
		break;
	default:
		assert(0);
	}
}

/* ---- between the two passes of AVC on several cores ---- */
/* full: room for blocks of ctb pixels coded without gain, otherwise a fixed size */
int AL_GetCompLcuSize(uint8_t ctb, uint8_t depth, int chroma, bool full)
{
	int bits = ctb * ctb * depth, size = bits >> 3;

	if (!full)
		return 0x520;
	switch (chroma) {
	case AL_CHROMA_4_2_0: size += bits >> 4; break;
	case AL_CHROMA_4_2_2: size *= 2; break;
	case AL_CHROMA_4_4_4: size *= 3; break;
	}
	return (size + 0x33) >> 5 << 5;
}

uint32_t AL_GetAllocSize_CompData(AL_TDimension dim, uint8_t ctb, uint8_t depth, int chroma, bool full)
{
	return GetBlk16x16(dim) * AL_GetCompLcuSize(ctb, depth, chroma, full);
}

#endif

uint32_t AL_GetAllocSize_EncCompMap(AL_TDimension dim, uint8_t ctb, uint8_t cores, bool full)
{
#if ENC_T41
	ctb = 1 << ctb;		/* got its logarithm */
#endif
	if (!full)
		return round_up(GetBlk16x16(dim) * 16, 32);
	return round_up(dim.iHeight, ctb) / ctb * cores * 32;
}

/* ---- motion vectors: 16 bytes for 16x16 pixels, twice for AVC, behind a header ---- */
uint32_t AL_GetAllocSize_MV(AL_TDimension dim, uint8_t log2_ctb, uint32_t codec)
{
	int n;

	assert(log2_ctb >= 4 && log2_ctb <= 6);
	n = blocks(dim, log2_ctb) << (log2_ctb - 4) * 2;
	return n * (codec == AL_CODEC_HEVC ? 16 : 32) + MV_HEADER;
}

/* entry points of the rows, a table for every slice and core */
uint32_t AL_GetAllocSize_WPP(int lcu_rows, int slices, uint8_t cores)
{
	int rows = (lcu_rows + slices - 1) / slices;

	return round_up((rows + cores - 1) / cores * 4, 128) * cores * slices;
}

uint32_t AL_GetAllocSize_SliceSize(uint32_t width, uint32_t height, uint32_t slices, uint32_t log2_ctb)
{
	int lcus = ((width - 1 + (1 << log2_ctb)) >> log2_ctb) *
		   ((height - 1 + (1 << log2_ctb)) >> log2_ctb);

	return round_up(MAX((int)(slices * 32 + lcus) * 4, lcus * 32), 32);
}
