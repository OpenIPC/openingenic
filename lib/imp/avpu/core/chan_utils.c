// SPDX-License-Identifier: MIT
/*
 * Offsets in the size table of WPP rows and slices, order of the second pass, load of a channel.
 *
 * SPDX-License-Identifier: MIT
 */
#include "enc_core.h"

#define ALIGN128(x)	(((x) + 127) / 128 * 128)

int GetSliceSizeOffset(const AL_TEncChanSliceView *ch, const AL_TSliceParam *sp, uint8_t core, uint16_t slice)
{
	int cores = ch->tParam.uNumCore, slices = ch->tParam.uNumSlices;
	int first = slice * sp->uLcuHeight / slices, last = (slice + 1) * sp->uLcuHeight / slices;
	int per_core = (last - first) * sp->uLcuWidth * 4 / cores + 128;

	return ALIGN128(per_core * core + slice * 128 * cores + first * sp->uLcuWidth * 4);
}

/* bytes of one core in one slice: 32 bits per LCU row */
int GetWPPSize(const AL_TEncChanSliceView *ch, const AL_TSliceParam *sp)
{
	int cores = ch->tParam.uNumCore, slices = ch->tParam.uNumSlices;

	return ((sp->uLcuHeight + slices - 1) / slices + (cores - 1) * 2) / cores * 4;
}

int GetWPPOffset(const AL_TEncChanSliceView *ch, const AL_TSliceParam *sp, uint8_t core, uint16_t slice)
{
	int cores = ch->tParam.uNumCore;
	int total = AL_GetAllocSize_WPP(sp->uLcuHeight, ch->tParam.uNumSlices, cores);

	return ALIGN128(total / cores * core + slice * ALIGN128(GetWPPSize(ch, sp)));
}

int GetWPPOrSliceSizeOffset(const AL_TEncChanSliceView *ch, const AL_TSliceParam *sp, uint8_t core, uint16_t slice)
{
	if (sp->uSliceSize)
		return GetSliceSizeOffset(ch, sp, core, slice);
	return sp->bWpp ? GetWPPOffset(ch, sp, core, slice) : 0;
}

/* the second pass of slice n starts after the last record that holds one of its LCUs */
int GetSliceEnc2CmdOffset(uint8_t cores, uint16_t slices, uint16_t slice)
{
	return slices - (slices - slice - 1) / cores - 1;
}

int GetCoreFirstEnc2CmdOffset(uint8_t cores, uint16_t slices, uint8_t core)
{
	return slices - (slices + cores - core - 1) / cores;
}

#if !ENC_T41	/* there encfront has these */
#if ENC_T40
#define MAX_WIDTH	4096
#else
#define MAX_WIDTH	2592
#endif

void AL_CoreConstraintEnc_Init(AL_CoreConstraint *c, int frequency, uint32_t codec)
{
	/* clock cycles for 32x32 pixels, 10% of the clock in reserve */
	if (codec == AL_CODEC_JPEG)
		AL_CoreConstraint_Init(c, frequency, 10, 1536, 0, 16384);
	else
		AL_CoreConstraint_Init(c, frequency, 10, 3400, codec == AL_CODEC_HEVC ? 256 : 0, MAX_WIDTH);
}

int AL_CoreConstraintEnc_GetExpectedNumberOfCores(const AL_CoreConstraint *c, const AL_TEncChanParam *cp)
{
	const AL_TRCParam *rc = &cp->tRCParam;
	int num = AL_CoreConstraint_GetExpectedNumberOfCores(c, cp->uEncWidth, cp->uEncHeight,
							     rc->uFrameRate * 1000, rc->uClkRatio);
	int most;

	if (c->minWidth <= 0)
		return num;
	most = cp->uEncWidth / c->minWidth;
	if (most < 1)
		most = 1;
	return num < most ? num : most;
}

int AL_CoreConstraintEnc_GetResources(const AL_CoreConstraint *c, uint32_t codec, int width, int height,
				      uint16_t frame_rate, uint16_t clk_ratio)
{
	return AL_GetResources(width, height, frame_rate * 1000, clk_ratio);
}
#endif
