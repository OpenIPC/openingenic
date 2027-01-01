// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Picture formats and their four-character codes, pitches */
#include <string.h>
#include "enc_front.h"

#define FCC(s) FOURCC2((s)[0], (s)[1], (s)[2], (s)[3])
#define T3 AL_FB_TILE_64x4
#define T2 AL_FB_TILE_32x4
#define SP AL_C_ORDER_SEMIPLANAR

#if !ENC_T31
/* mono, 4:2:0, 4:2:2 in tiles; T41 also 4:4:4 */
#if ENC_T41
#define TILED_444(...) , { __VA_ARGS__ }
#else
#define TILED_444(...)
#endif
#define TILED_DEPTH(t, d, depth, s, comp) \
	{ t "m" d, { 0, depth, s, 0, comp, 0 } }, \
	{ t "0" d, { 1, depth, s, SP, comp, 0 } }, \
	{ t "2" d, { 2, depth, s, SP, comp, 0 } } \
	TILED_444(t "4" d, { 3, depth, s, AL_C_ORDER_U_V, comp, 0 })
#define TILED(t, s, comp) \
	TILED_DEPTH(t, "8", 8, s, comp), \
	TILED_DEPTH(t, "A", 10, s, comp), \
	TILED_DEPTH(t, "C", 12, s, comp)
#endif

static const struct {
	char fourcc[4] __attribute__((nonstring));
	AL_TPicFormat fmt;
} formats[] = {
	{ "I420", { 1, 8, 0, AL_C_ORDER_U_V, 0, 0 } },
	{ "IYUV", { 1, 8, 0, AL_C_ORDER_U_V, 0, 0 } },
	{ "YV12", { 1, 8, 0, AL_C_ORDER_V_U, 0, 0 } },
	{ "I422", { 2, 8, 0, AL_C_ORDER_U_V, 0, 0 } },
#if ENC_T41
	{ "YUY2", { 2, 8, 0, AL_C_ORDER_PACKED, 0, 0 } },
	{ "YUVP", { 2, 10, 0, AL_C_ORDER_PACKED, 0, 0 } },
#endif
#if !ENC_T31
	{ "YV16", { 2, 8, 0, AL_C_ORDER_V_U, 0, 0 } },
	{ "I444", { 3, 8, 0, AL_C_ORDER_U_V, 0, 0 } },
#else
	{ "YV16", { 2, 8, 0, AL_C_ORDER_U_V, 0, 0 } },
#endif
	{ "I0AL", { 1, 10, 0, AL_C_ORDER_U_V, 0, 0 } },
	{ "I2AL", { 2, 10, 0, AL_C_ORDER_U_V, 0, 0 } },
#if !ENC_T31
	{ "I4AL", { 3, 10, 0, AL_C_ORDER_U_V, 0, 0 } },
	{ "I0CL", { 1, 12, 0, AL_C_ORDER_U_V, 0, 0 } },
	{ "I2CL", { 2, 12, 0, AL_C_ORDER_U_V, 0, 0 } },
	{ "I4CL", { 3, 12, 0, AL_C_ORDER_U_V, 0, 0 } },
	{ "NV24", { 3, 8, 0, SP, 0, 0 } },
	{ "P410", { 3, 10, 0, SP, 0, 0 } },
	{ "P012", { 1, 12, 0, SP, 0, 0 } },
	{ "P212", { 2, 12, 0, SP, 0, 0 } },
	{ "Y012", { 0, 12, 0, 0, 0, 0 } },
#endif
	{ "NV12", { 1, 8, 0, SP, 0, 0 } },
	{ "NV16", { 2, 8, 0, SP, 0, 0 } },
	{ "P010", { 1, 10, 0, SP, 0, 0 } },
	{ "P210", { 2, 10, 0, SP, 0, 0 } },
	{ "Y800", { 0, 8, 0, 0, 0, 0 } },
	{ "Y010", { 0, 10, 0, 0, 0, 0 } },
#if ENC_T41
	TILED("T6", T3, 0),
	TILED("T5", T2, 0),
	TILED("C6", T3, 1),
	TILED("C5", T2, 1),
#elif ENC_T40
	TILED("T6", T3, 0),
	{ "T648", { 3, 8, T3, SP, 0, 0 } },
	{ "T64A", { 3, 10, T3, SP, 0, 0 } },
	{ "T64C", { 3, 12, T3, SP, 0, 0 } },
	TILED("T5", T2, 0),
	TILED("C6", T3, 1),
	TILED("C5", T2, 1),
#else
	{ "T608", { 1, 8, T3, SP, 0, 0 } },
	{ "T628", { 2, 8, T3, SP, 0, 0 } },
	{ "T6m8", { 0, 8, T3, 0, 0, 0 } },
	{ "T60A", { 1, 10, T3, SP, 0, 0 } },
	{ "T62A", { 2, 10, T3, SP, 0, 0 } },
	{ "T6mA", { 0, 10, T3, 0, 0, 0 } },
	{ "T508", { 1, 8, T2, SP, 0, 0 } },
	{ "T528", { 2, 8, T2, SP, 0, 0 } },
	{ "T5m8", { 0, 8, T2, 0, 0, 0 } },
	{ "T50A", { 1, 10, T2, SP, 0, 0 } },
	{ "T52A", { 2, 10, T2, SP, 0, 0 } },
	{ "T5mA", { 0, 10, T2, 0, 0, 0 } },
	{ "C608", { 1, 8, T3, SP, 1, 0 } },
	{ "C628", { 2, 8, T3, SP, 1, 0 } },
	{ "C6m8", { 0, 8, T3, 0, 1, 0 } },
	{ "C60A", { 1, 10, T3, SP, 1, 0 } },
	{ "C62A", { 2, 10, T3, SP, 1, 0 } },
	{ "C6mA", { 0, 10, T3, 0, 1, 0 } },
	{ "C508", { 1, 8, T2, SP, 1, 0 } },
	{ "C528", { 2, 8, T2, SP, 1, 0 } },
	{ "C5m8", { 0, 8, T2, 0, 1, 0 } },
	{ "C50A", { 1, 10, T2, SP, 1, 0 } },
	{ "C52A", { 2, 10, T2, SP, 1, 0 } },
	{ "C5mA", { 0, 10, T2, 0, 1, 0 } },
#endif
};

bool AL_GetPicFormat(TFourCC fourcc, AL_TPicFormat *fmt)
{
	int i;

	for (i = 0; i < ARRAY_LEN(formats); i++) {
		if (FCC(formats[i].fourcc) == fourcc) {
			*fmt = formats[i].fmt;
			return true;
		}
	}
	assert(0 && "Unknown fourCC");
	return false;
}

TFourCC AL_GetFourCC(AL_TPicFormat f)
{
	int i;

	for (i = 0; i < ARRAY_LEN(formats); i++) {
		const AL_TPicFormat *t = &formats[i].fmt;

		if (t->eChromaMode == f.eChromaMode && t->uBitDepth == f.uBitDepth &&
		    t->eStorageMode == f.eStorageMode && t->eChromaOrder == f.eChromaOrder &&
		    t->bCompressed == f.bCompressed && t->b10bPacked == f.b10bPacked)
			return FCC(formats[i].fourcc);
	}
	assert(0 && "Unknown picture format");
	return 0;
}

int32_t AL_GetChromaMode(TFourCC fourcc)
{
	AL_TPicFormat f;

	return AL_GetPicFormat(fourcc, &f) ? f.eChromaMode : ENC_T41 ? 4 : -1;
}

uint8_t AL_GetBitDepth(TFourCC fourcc)
{
	AL_TPicFormat f;

	return AL_GetPicFormat(fourcc, &f) ? f.uBitDepth : 0xff;
}

bool AL_IsSemiPlanar(TFourCC fourcc)
{
	AL_TPicFormat f;

	return AL_GetPicFormat(fourcc, &f) && f.eChromaOrder == AL_C_ORDER_SEMIPLANAR;
}

bool AL_IsCompressed(TFourCC fourcc)
{
	AL_TPicFormat f;

	return AL_GetPicFormat(fourcc, &f) && f.bCompressed;
}

uint32_t AL_GetStorageMode(TFourCC fourcc)
{
	AL_TPicFormat f;

	return AL_GetPicFormat(fourcc, &f) ? f.eStorageMode : AL_FB_RASTER;
}

AL_TPicFormat AL_EncGetSrcPicFormat(int32_t chroma, uint8_t depth, uint32_t storage, bool comp)
{
	return (AL_TPicFormat){
		.eChromaMode = chroma,
		.uBitDepth = depth,
		.eStorageMode = storage,
		.eChromaOrder = !chroma ? AL_C_ORDER_NONE :
				ENC_T41 && chroma == AL_CHROMA_4_4_4 ? AL_C_ORDER_U_V :
				AL_C_ORDER_SEMIPLANAR,
		.bCompressed = comp,
	};
}

AL_TPicFormat AL_EncGetRecPicFormat(int32_t chroma, uint8_t depth, bool comp)
{
	return AL_EncGetSrcPicFormat(chroma, depth, AL_FB_TILE_64x4, comp);
}

int AL_GetNumLinesInPitch(uint32_t storage)
{
	assert(storage == AL_FB_RASTER || storage == AL_FB_TILE_32x4 || storage == AL_FB_TILE_64x4);
	return storage == AL_FB_RASTER ? 1 : 4;
}

/* bytes from one line, or row of tiles, to the next */
int ComputeRndPitch(int width, uint8_t depth, uint32_t storage, int burst)
{
	int pitch;

	assert(burst > 0 && burst % (ENC_T41 ? 32 : ENC_T40 ? 8 : 16) == 0);
	if (storage == AL_FB_RASTER)
		pitch = depth > 8 ? width * 2 : width;
	else
		pitch = round_up(width, storage == AL_FB_TILE_32x4 ? 32 : 64) *
			AL_GetNumLinesInPitch(storage) * (!ENC_T31 ? (depth + 1) & ~1 : depth > 8 ? 10 : 8) / 8;
	return round_up(pitch, burst);
}

#if ENC_T41
int AL_GetChromaPitch(TFourCC fourcc, int pitch)
{
	AL_TPicFormat f;

	if (!AL_GetPicFormat(fourcc, &f))
		return -1;
	if (f.eChromaMode == AL_CHROMA_4_0_0)
		return 0;
	if (f.eChromaMode != AL_CHROMA_4_4_4)
		pitch = round_up(pitch, f.uBitDepth > 8 ? 4 : 2) / 2;
	return f.eChromaOrder == AL_C_ORDER_SEMIPLANAR ? pitch * 2 : pitch;
}
#endif
