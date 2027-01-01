// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Limits of the levels of AVC (ITU-T H.264 table A-1) and HEVC (H.265 tables A.8, A.9);
 * limits of the hardware */
#include "enc_front.h"

#define LEVEL_UNKNOWN 0xff

uint8_t AL_GetRequiredLevel(uint32_t val, const AL_TLevelLimit *limits, int num)
{
	for (; num > 0; num--, limits++)
		if (val <= limits->uLimit)
			return limits->uLevel;
	return LEVEL_UNKNOWN;
}

/* ---- AVC ---- */
bool AL_AVC_CheckLevel(int level)
{
	return (level >= 10 && level <= 13) || (level >= 20 && level <= 62 && level % 10 <= 2);
}

/* in units of 1000 bits, or 1200, see AL_sSettings_GetCpbVclFactor() */
uint32_t AL_AVC_GetMaxCPBSize(int level)
{
	switch (level) {
	case 9: return 350;
	case 10: return 175;
	case 11: return 500;
	case 12: return 1000;
	case 13:
	case 20: return 2000;
	case 21:
	case 22: return 4000;
	case 30: return 10000;
	case 31: return 14000;
	case 32: return 20000;
	case 40: return 25000;
	case 41:
	case 42: return 62500;
	case 50: return 135000;
	case 51:
	case 52:
	case 60: return 240000;
	case 61: return 480000;
	default: return 800000;
	}
}

uint8_t AL_AVC_GetLevelFromFrameSize(uint32_t mbs)
{
	static const AL_TLevelLimit limits[] = {
		{ 99, 10 }, { 396, 11 }, { 792, 21 }, { 1620, 22 }, { 3600, 31 }, { 5120, 32 },
		{ 8192, 40 }, { 8704, 42 }, { 22080, 50 }, { 36864, 51 }, { 139264, 60 },
	};
	return AL_GetRequiredLevel(mbs, limits, ARRAY_LEN(limits));
}

uint8_t AL_AVC_GetLevelFromMBRate(uint32_t mbs)
{
	static const AL_TLevelLimit limits[] = {
		{ 1485, 10 }, { 3000, 11 }, { 6000, 12 }, { 11880, 13 }, { 19800, 21 }, { 20250, 22 },
		{ 40500, 30 }, { 108000, 31 }, { 216000, 32 }, { 245760, 40 }, { 522240, 42 },
		{ 589824, 50 }, { 983040, 51 }, { 2073600, 52 }, { 4177920, 60 }, { 8355840, 61 },
		{ 16711680, 62 },
	};
	return AL_GetRequiredLevel(mbs, limits, ARRAY_LEN(limits));
}

uint8_t AL_AVC_GetLevelFromBitrate(uint32_t rate)
{
	static const AL_TLevelLimit limits[] = {
		{ 64, 10 }, { 128, 9 }, { 192, 11 }, { 384, 12 }, { 768, 13 }, { 2000, 20 },
		{ 4000, 21 }, { 10000, 30 }, { 14000, 31 }, { 20000, 32 }, { 50000, 41 },
		{ 135000, 50 }, { 240000, 51 }, { 480000, 61 }, { 800000, 62 },
	};
	return AL_GetRequiredLevel(rate, limits, ARRAY_LEN(limits));
}

uint8_t AL_AVC_GetLevelFromDPBSize(uint32_t mbs)
{
	static const AL_TLevelLimit limits[] = {
		{ 396, 10 }, { 900, 11 }, { 2376, 12 }, { 4752, 21 }, { 8100, 22 }, { 18000, 31 },
		{ 20480, 32 }, { 32768, 40 }, { 34816, 42 }, { 110400, 50 }, { 184320, 51 },
		{ 696320, 60 },
	};
	return AL_GetRequiredLevel(mbs, limits, ARRAY_LEN(limits));
}

/* ---- HEVC ---- */
bool AL_HEVC_CheckLevel(int level)
{
	switch (level) {
	case 10: case 20: case 21: case 30: case 31: case 40: case 41:
	case 50: case 51: case 52: case 60: case 61: case 62:
		return true;
	default:
		return false;
	}
}

uint32_t AL_HEVC_GetMaxCPBSize(int level, int tier)
{
	bool high = tier == 1;

	switch (level) {
	case 10: return 350;
	case 20: return 1500;
	case 21: return 3000;
	case 30: return 6000;
	case 31: return 10000;
	case 40: return high ? 30000 : 12000;
	case 41: return high ? 50000 : 20000;
	case 50: return high ? 100000 : 25000;
	case 51: return high ? 160000 : 40000;
	case 52: return high ? 240000 : 60000;
	case 60: return high ? 240000 : 60000;
	case 61: return high ? 480000 : 120000;
	default: return high ? 800000 : 240000;
	}
}

static const AL_TLevelLimit hevc_frame_size[] = {
	{ 36864, 10 }, { 122880, 20 }, { 245760, 21 }, { 552960, 30 }, { 983040, 31 },
	{ 2228224, 40 }, { 8912896, 50 }, { 35651584, 60 },
};

uint8_t AL_HEVC_GetLevelFromFrameSize(uint32_t pixels)
{
	return AL_GetRequiredLevel(pixels, hevc_frame_size, ARRAY_LEN(hevc_frame_size));
}

uint8_t AL_HEVC_GetLevelFromPixRate(uint32_t pixels)
{
	static const AL_TLevelLimit limits[] = {
		{ 552960, 10 }, { 3686400, 20 }, { 7372800, 21 }, { 16588800, 30 }, { 33177600, 31 },
		{ 66846720, 40 }, { 133693440, 41 }, { 267386880, 50 }, { 534773760, 51 },
		{ 1069547520, 52 }, { 2139095040, 61 }, { 4278190080, 62 },
	};
	return AL_GetRequiredLevel(pixels, limits, ARRAY_LEN(limits));
}

uint8_t AL_HEVC_GetLevelFromBitrate(uint32_t rate, int tier)
{
	static const AL_TLevelLimit main_tier[] = {
		{ 128, 10 }, { 1500, 20 }, { 3000, 21 }, { 6000, 30 }, { 10000, 31 }, { 12000, 40 },
		{ 20000, 41 }, { 25000, 50 }, { 40000, 51 }, { 60000, 52 }, { 120000, 61 },
		{ 240000, 62 },
	};
	static const AL_TLevelLimit high_tier[] = {
		{ 128, 10 }, { 1500, 20 }, { 3000, 21 }, { 6000, 30 }, { 10000, 31 }, { 30000, 40 },
		{ 50000, 41 }, { 100000, 50 }, { 160000, 51 }, { 240000, 52 }, { 480000, 61 },
		{ 800000, 62 },
	};
	return AL_GetRequiredLevel(rate, tier ? high_tier : main_tier, ARRAY_LEN(main_tier));
}

uint8_t AL_HEVC_GetLevelFromTileCols(uint32_t cols)
{
	static const AL_TLevelLimit limits[] = {
		{ 1, 10 }, { 2, 30 }, { 3, 31 }, { 5, 40 }, { 10, 50 }, { 20, 60 },
	};
	return AL_GetRequiredLevel(cols, limits, ARRAY_LEN(limits));
}

#if ENC_T41
uint8_t AL_HEVC_GetMaxTileRows(int level)
{
	switch (level) {
	case 10: case 20: case 21: return 1;
	case 30: return 2;
	case 31: return 3;
	case 40: case 41: return 5;
	case 50: case 51: case 52: return 11;
	default: return 22;
	}
}
#endif

uint8_t AL_HEVC_GetLevelFromDPBSize(int dpb, int pixels)
{
	int i, max;

	for (i = 0; i < ARRAY_LEN(hevc_frame_size); i++) {
		int limit = hevc_frame_size[i].uLimit;

		if (pixels <= limit / 4)
			max = 16;
		else if (pixels <= limit / 2)
			max = 12;
		else if (pixels <= limit * 3 / 4)
			max = 8;
		else
			max = 6;
		if (dpb <= max)
			return hevc_frame_size[i].uLevel;
	}
	return LEVEL_UNKNOWN;
}

/* ---- pictures to keep ---- */
#if ENC_T41
/* the second field of a frame has the first as a reference */
static int more_refs(const AL_TGopParam *gop, uint32_t codec, uint32_t video_mode)
{
	return gop->bEnableLT + (codec == AL_CODEC_AVC && video_mode != AL_VM_PROGRESSIVE);
}

uint8_t AL_DPBConstraint_GetMaxRef_DefaultGopMngr(const AL_TGopParam *gop, uint32_t codec, uint32_t video_mode)
{
	int n;

	if (gop->eMode == AL_GOP_MODE_LOW_DELAY_B)
		n = codec == AL_CODEC_AVC && gop->uGopLength > 1 ? 3 : 2;
	else
		n = gop->uNumB || (gop->eMode & AL_GOP_FLAG_B_ONLY) ? 2 : 1;
	return n + more_refs(gop, codec, video_mode);
}

/* pyramid of B pictures */
uint8_t AL_DPBConstraint_GetMaxRef_GopMngrCustom(const AL_TGopParam *gop, uint32_t codec, uint32_t video_mode)
{
	int n = 1, b;

	if (gop->eMode == AL_GOP_MODE_LOW_DELAY_B) {
		n = codec == AL_CODEC_AVC && gop->uGopLength > 1 ? 3 : 2;
	} else if (!(gop->eMode & AL_GOP_FLAG_LOW_DELAY) && gop->uNumB) {
		n = codec == AL_CODEC_AVC ? 3 : 2;
		for (b = 3; b <= gop->uNumB; b = b * 2 + 1)
			n++;
	}
	return n + more_refs(gop, codec, video_mode);
}

uint32_t AL_GetGopMngrType(uint32_t mode, uint32_t codec, bool look_ahead)
{
	(void)codec;
	(void)look_ahead;
	if (mode == AL_GOP_MODE_ADAPTIVE || (mode & AL_GOP_FLAG_LOW_DELAY))
		return AL_GOP_MNGR_DEFAULT;
	if (mode & AL_GOP_MODE_PYRAMIDAL)
		return AL_GOP_MNGR_CUSTOM;
	return mode & AL_GOP_MODE_DEFAULT ? AL_GOP_MNGR_DEFAULT : AL_GOP_MNGR_MAX_ENUM;
}

uint8_t AL_DPBConstraint_GetMaxDPBSize(const AL_TEncChanParam *ch)
{
	uint32_t codec = AL_GET_CODEC(ch->eProfile);
	uint8_t n = 0;

	switch (AL_GetGopMngrType(ch->tGopParam.eMode, codec, false)) {
	case AL_GOP_MNGR_DEFAULT:
		n = AL_DPBConstraint_GetMaxRef_DefaultGopMngr(&ch->tGopParam, codec, ch->eVideoMode);
		break;
	case AL_GOP_MNGR_CUSTOM:
	case AL_GOP_MNGR_COMMON:
		n = AL_DPBConstraint_GetMaxRef_GopMngrCustom(&ch->tGopParam, codec, ch->eVideoMode);
		break;
	}
	return codec == AL_CODEC_HEVC ? n + 1 : n;	/* and the current one */
}

/* 0: right, 1: width, 2: height does not suit the chroma format, 3: too small for blocks of 64 */
int AL_ParamConstraints_CheckResolution(uint32_t profile, uint32_t chroma, uint8_t lcu_size,
					uint16_t w, uint16_t h)
{
	(void)profile;
	if ((w & 1) && (chroma == AL_CHROMA_4_2_0 || chroma == AL_CHROMA_4_2_2))
		return 1;
	if ((h & 1) && chroma == AL_CHROMA_4_2_0)
		return 2;
	return lcu_size == 64 && (w < 72 || h < 72) ? 3 : 0;
}

bool AL_ParamConstraints_CheckLFBetaOffset(uint32_t profile, int8_t offset)
{
	(void)profile;
	(void)offset;
	return true;
}

bool AL_ParamConstraints_CheckLFTcOffset(uint32_t profile, int8_t offset)
{
	(void)profile;
	(void)offset;
	return true;
}

static bool chroma_offset_ok(int8_t v)
{
	return v >= -12 && v <= 12;
}

bool AL_ParamConstraints_CheckChromaOffsets(uint32_t profile, int8_t cb_pic, int8_t cr_pic,
					    int8_t cb_slice, int8_t cr_slice)
{
	if (!chroma_offset_ok(cb_pic) || !chroma_offset_ok(cr_pic))
		return false;
	if (AL_GET_CODEC(profile) == AL_CODEC_AVC)
		return true;
	return chroma_offset_ok(cb_slice) && chroma_offset_ok(cr_slice) &&
	       chroma_offset_ok(cb_pic + cb_slice) && chroma_offset_ok(cr_pic + cr_slice);
}

void AL_ParamConstraints_GetQPBounds(uint32_t codec, int *min, int *max)
{
	*min = codec == AL_CODEC_JPEG ? 1 : 0;
	*max = codec == AL_CODEC_JPEG ? 100 : 51;
}
#else
uint8_t AL_DPBConstraint_GetMaxRef_DefaultGopMngr(const AL_TGopParam *gop, uint32_t codec)
{
	int n;

	if (gop->eMode == AL_GOP_MODE_LOW_DELAY_B)
		n = codec == AL_CODEC_AVC && gop->uGopLength > 1 ? 3 : 2;
	else
		n = gop->uNumB || (gop->eMode & AL_GOP_FLAG_B_ONLY) ? 2 : 1;
	return n + gop->bEnableLT;
}

/* pyramid of B pictures */
uint8_t AL_DPBConstraint_GetMaxRef_GopMngrCustom(const AL_TGopParam *gop, uint32_t codec)
{
	int depth = 0, b;

	if (ENC_T40 && !gop->uNumB)
		return 1 + gop->bEnableLT;
	for (b = 3; b <= gop->uNumB; b = b * 2 + 1)
		depth++;
	if (codec == AL_CODEC_AVC)
		depth++;
	return depth + 2 + gop->bEnableLT;
}

uint32_t AL_GetGopMngrType(uint32_t mode, uint32_t codec)
{
	(void)codec;
	if (mode == AL_GOP_MODE_ADAPTIVE || (mode & AL_GOP_MODE_LOW_DELAY_P))
		return AL_GOP_MNGR_DEFAULT;
	if (mode & AL_GOP_MODE_PYRAMIDAL)
		return AL_GOP_MNGR_CUSTOM;
	return mode & AL_GOP_MODE_DEFAULT ? AL_GOP_MNGR_DEFAULT : AL_GOP_MNGR_COMMON;
}

uint8_t AL_DPBConstraint_GetMaxDPBSize(const AL_TEncChanParam *ch)
{
	uint32_t codec = AL_GET_CODEC(ch->eProfile);
	uint8_t n = 0;

	switch (AL_GetGopMngrType(ch->tGopParam.eMode, codec)) {
	case AL_GOP_MNGR_DEFAULT:
		n = AL_DPBConstraint_GetMaxRef_DefaultGopMngr(&ch->tGopParam, codec);
		break;
	case AL_GOP_MNGR_CUSTOM:
		n = AL_DPBConstraint_GetMaxRef_GopMngrCustom(&ch->tGopParam, codec);
		break;
	}
	return codec == AL_CODEC_HEVC ? n + 1 : n;	/* and the current one */
}

/* 0: right, 1: width, 2: height does not suit the chroma format */
int AL_ParamConstraints_CheckResolution(uint32_t profile, uint32_t chroma, uint16_t w, uint16_t h)
{
	(void)profile;
	if ((w & 1) && (chroma == AL_CHROMA_4_2_0 || chroma == AL_CHROMA_4_2_2))
		return 1;
	return (h & 1) && chroma == AL_CHROMA_4_2_0 ? 2 : 0;
}

#endif

/* ---- number of cores ---- */
static int div_up(int64_t v, int64_t n)
{
	return (uint64_t)(v + n - 1) / (uint64_t)n;
}

#if ENC_T41
/* cycles of a second without a margin in percent */
void AL_CoreConstraint_Init(AL_CoreConstraint *c, int freq, int margin, const int *cycles32x32,
			    int min_width, int max_width, int lcu_size)
{
	int i;

	c->iMinWidth = min_width;
	c->iMaxWidth = max_width;
	c->iLcuSize = lcu_size;
	c->iResources = freq - freq / 100 * margin;
	for (i = 0; i < 4; i++)
		c->iCycles32x32[i] = cycles32x32[i];
	c->bEnabled = true;
}

/* cycles a second; framerate in 1/1000, cycles for 32x32 pixels */
uint64_t AL_GetResources(int width, int height, int framerate, int clkratio, int cycles32x32)
{
	int blocks = div_up(width, 32) * div_up(height, 32);

	return clkratio ? (int64_t)div_up((int64_t)blocks * framerate, clkratio) * cycles32x32 : 0;
}

int AL_CoreConstraint_GetExpectedNumberOfCores(const AL_CoreConstraint *c, int width, int height, int chroma,
					       int framerate, int clkratio)
{
	int64_t res = AL_GetResources(width, height, framerate, clkratio, c->iCycles32x32[chroma]);

	return MAX(div_up(width, c->iMaxWidth), div_up(res, c->iResources));
}

void AL_CoreConstraintEnc_Init(AL_CoreConstraint *c, int freq, uint32_t codec)
{
	static const int cycles[4] = { 1919, 1919, -1, -1 };
	static const int jpeg_cycles[4] = { 1024, 1536, 2048, 3072 };

	if (codec == AL_CODEC_JPEG)
		AL_CoreConstraint_Init(c, freq, 6, jpeg_cycles, 0, 0x4000, 1);
	else
		AL_CoreConstraint_Init(c, freq, 6, cycles, codec == AL_CODEC_HEVC ? 256 : 0, 4096, 1);
}

int AL_CoreConstraintEnc_GetExpectedNumberOfCores(const AL_CoreConstraint *c, const AL_TEncChanParam *ch)
{
	int n = AL_CoreConstraint_GetExpectedNumberOfCores(c, ch->uEncWidth, ch->uEncHeight,
							   AL_GET_CHROMA_MODE(ch->ePicFormat),
							   ch->tRCParam.uFrameRate * 1000, ch->tRCParam.uClkRatio);

	return c->iMinWidth > 0 ? MIN(n, MAX(ch->uEncWidth / c->iMinWidth, 1)) : n;
}

/* does the channel share its cores with others? */
bool AL_CoreConstraintEnc_IsTimeSharing(uint32_t enc_options)
{
	return !(enc_options & (AL_OPT_LOWLAT_SYNC | AL_OPT_LOWLAT_INT));
}

int AL_CoreConstraintEnc_GetResources(const AL_CoreConstraint *c, uint32_t enc_options, int width, int height,
				      int chroma, uint16_t framerate, uint16_t clkratio, uint8_t cores)
{
	if (!AL_CoreConstraintEnc_IsTimeSharing(enc_options))
		return cores * c->iResources;
	return AL_GetResources(width, height, framerate * 1000, clkratio, c->iCycles32x32[chroma]);
}
#else
/* freq without a margin in percent; cycles for 32x32 pixels */
void AL_CoreConstraint_Init(AL_CoreConstraint *c, int freq, int margin, int cycles32x32,
			    int min_width, int max_width)
{
	c->iMinWidth = min_width;
	c->iMaxWidth = max_width;
	c->iResources = (freq - freq / 100 * margin) / cycles32x32;
	c->bEnabled = true;
}

/* blocks of 32x32 a second; framerate in 1/1000 */
int AL_GetResources(int width, int height, int framerate, int clkratio)
{
	int blocks = div_up(width, 32) * div_up(height, 32);

	return clkratio ? div_up((int64_t)blocks * framerate, clkratio) : 0;
}

int AL_CoreConstraint_GetExpectedNumberOfCores(const AL_CoreConstraint *c, int width, int height,
					       int framerate, int clkratio)
{
	int res = AL_GetResources(width, height, framerate, clkratio);

	return MAX(div_up(width, c->iMaxWidth), div_up(res, c->iResources));
}

#endif

/* is the picture wide enough for so many columns, each starting at a multiple of 64? */
#if ENC_T41
bool AL_Constraint_NumCoreIsSane(uint32_t codec, int width, int cores, int log2_ctb, AL_NumCoreDiagnostic *diag)
#else
bool AL_Constraint_NumCoreIsSane(int width, int cores, int log2_ctb, AL_NumCoreDiagnostic *diag)
#endif
{
	int ctb = 1 << log2_ctb;
	int required = 9 - log2_ctb;
	int start = 0, end = 0, actual, i;

#if ENC_T41
	if (codec == AL_CODEC_JPEG)
		cores = 1;		/* each works on a picture of its own */
	if (codec == AL_CODEC_HEVC && cores > 1)
		required = 256 / ctb;	/* limit of a tile */
#endif
	actual = div_up(width / cores, ctb);
	for (i = 0; i < cores; i++) {
		end = start + required * ctb;
		start = round_up(end, 64);
	}
	if (diag) {
		diag->requiredWidthInCtbPerCore = required;
		diag->actualWidthInCtbPerCore = actual;
	}
	return actual >= required && end <= round_up(width, ctb);
}
