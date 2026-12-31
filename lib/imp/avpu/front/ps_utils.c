// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Helpers for the parameter sets: colour, HRD values, aspect ratio */
#include "enc_ctx.h"

uint8_t AL_H273_ColourDescToColourPrimaries(uint32_t desc)
{
	static const uint8_t primaries[] = { 0, 2, 4, 6, 5, 1, 9, 7, 10, 11, 12, 22, 8 };

	assert(desc != ARRAY_LEN(primaries));
	return desc < sizeof(primaries) ? primaries[desc] : 2;
}

/* y = (*y' + 1) << *x, as the HRD parameters code it; 0 becomes 2^32 - 1 */
void AL_Decomposition(uint32_t *y, uint8_t *x)
{
	*x = 0;
	while (*y && !(*y & 1) && *x < 15) {
		*y >>= 1;
		(*x)++;
	}
	(*y)--;
}

void AL_Reduction(uint32_t *n, uint32_t *d)
{
	static const uint8_t primes[] = { 2, 3, 5, 7, 11, 13, 17, 19, 23 };
	int i;

	for (i = 0; i < ARRAY_LEN(primes); i++) {
		/* the original never comes back when both are 0 */
		while ((*n | *d) && *n % primes[i] == 0 && *d % primes[i] == 0) {
			*n /= primes[i];
			*d /= primes[i];
		}
	}
}

#define RATIO_AUTO	0
#define RATIO_1_1	1
#define RATIO_4_3	2
#define RATIO_16_9	3
#define RATIO_NONE	4

struct sar {
	uint16_t width, height;		/* height 1088: anything from 1073 on */
	uint8_t idc;
};

static const struct sar sar_4_3[] = {
	{ 352, 240, 3 }, { 352, 288, 2 }, { 352, 480, 7 }, { 352, 576, 6 },
	{ 480, 480, 11 }, { 480, 576, 10 }, { 528, 480, 5 }, { 528, 576, 4 },
	{ 640, 480, 1 }, { 720, 480, 3 }, { 720, 576, 2 }, { 1440, 1088, 1 },
};
static const struct sar sar_16_9[] = {
	{ 352, 480, 8 }, { 352, 576, 9 }, { 480, 480, 7 }, { 480, 576, 6 },
	{ 528, 480, 13 }, { 528, 576, 12 }, { 720, 480, 5 }, { 720, 576, 4 },
	{ 960, 1088, 16 }, { 1280, 720, 1 }, { 1280, 1088, 15 }, { 1440, 1088, 14 },
	{ 1920, 1088, 1 },
};

static uint8_t find_sar(const struct sar *s, int num, uint32_t width, uint32_t height)
{
	for (; num > 0; num--, s++)
		if (s->width == width &&
		    s->height == (s->height == 1088 ? (uint32_t)round_up(height, 16) : height))
			return s->idc;
	return 0;
}

void AL_UpdateAspectRatio(AL_TVuiParam *vui, uint32_t width, uint32_t height, uint32_t ratio)
{
	uint32_t w = width, h = height;
	bool fixed = ratio != RATIO_AUTO;

	vui->aspect_ratio_info_present_flag = 0;
	vui->aspect_ratio_idc = 0;
	vui->sar_width = 0;
	vui->sar_height = 0;
	if (ratio == RATIO_NONE)
		return;
	if (!fixed)
		ratio = width <= 720 ? RATIO_4_3 : RATIO_16_9;

	if (ratio == RATIO_4_3) {
		vui->aspect_ratio_idc = find_sar(sar_4_3, ARRAY_LEN(sar_4_3), width, height);
		w = width * 3;
		h = height * 4;
	} else if (ratio == RATIO_16_9) {
		vui->aspect_ratio_idc = find_sar(sar_16_9, ARRAY_LEN(sar_16_9), width, height);
		w = width * 9;
		h = height * 16;
	} else if (ratio == RATIO_1_1) {
		vui->aspect_ratio_idc = 1;
	}
	if (!vui->aspect_ratio_idc) {
		if (!fixed)
			return;
		if (w == h) {
			vui->aspect_ratio_idc = 1;
		} else {
			AL_Reduction(&w, &h);
			vui->sar_width = h;
			vui->sar_height = w;
			vui->aspect_ratio_idc = 255;
		}
	}
	vui->aspect_ratio_info_present_flag = 1;
}

bool AL_IsGdrEnabled(const AL_TEncChanParam *ch)
{
	return ch->tGopParam.eGdrMode & 2;
}

/* time_scale / num_units_in_tick is ticks times the frame rate */
void enc_set_timing(AL_TVuiParam *vui, uint16_t framerate, uint16_t clkratio, int ticks)
{
	vui->vui_timing_info_present_flag = 1;
	vui->vui_num_units_in_tick = clkratio;
	vui->vui_time_scale = framerate * 1000 * ticks;
	AL_Reduction(&vui->vui_time_scale, &vui->vui_num_units_in_tick);
}

void enc_set_signal_type(AL_TVuiParam *vui, const AL_TEncSettings *s)
{
	vui->video_format = 5;			/* unspecified */
	vui->colour_primaries = AL_H273_ColourDescToColourPrimaries(s->eColourDescription);
	vui->transfer_characteristics = s->eTransferCharacteristics;
	vui->matrix_coefficients = s->eColourMatrixCoeffs;
#if ENC_T41
	vui->video_full_range_flag = s->tChParam[0].bVideoFullRange;
	vui->colour_description_present_flag = vui->colour_primaries != 2 ||
		vui->transfer_characteristics != 2 || vui->matrix_coefficients != 2;
	vui->video_signal_type_present_flag = vui->video_full_range_flag || vui->colour_description_present_flag;
#else
	vui->video_full_range_flag = 0;
	vui->colour_description_present_flag = 1;
	vui->video_signal_type_present_flag = 1;
#endif
}

#if ENC_T41
/* ---- parameter sets in use ----
 * A picture holds its SPS (one for a resolution) and its PPS (one for the QP offsets of the chroma
 * planes) until it is written; an id is written with the first picture that has it. */
uint8_t AL_GetSps(AL_THeadersCtx *h, uint16_t width, uint16_t height)
{
	AL_TSpsCtx *c = &h->spsCtx[h->iPrevSps];

	if (c->size.iWidth != width || c->size.iHeight != height) {
		h->iPrevSps = (h->iPrevSps + 1) % MAX_SPS_IDS;
		c = &h->spsCtx[h->iPrevSps];
		assert(c->iRefCnt == 0);
		*c = (AL_TSpsCtx){ .size = { width, height } };
	}
	c->iRefCnt++;
	return h->iPrevSps;
}

uint8_t AL_GetPps(AL_THeadersCtx *h, uint8_t sps, int8_t cb, int8_t cr)
{
	AL_TPpsCtx *c = &h->ppsCtx[h->iPrevPps];

	if (c->uSpsId != sps || c->iQpCbOffset != cb || c->iQpCrOffset != cr) {
		h->iPrevPps = (h->iPrevPps + 1) % MAX_PPS_IDS;
		c = &h->ppsCtx[h->iPrevPps];
		assert(c->iRefCnt == 0);
		*c = (AL_TPpsCtx){ .uSpsId = sps, .iQpCbOffset = cb, .iQpCrOffset = cr };
	}
	c->iRefCnt++;
	return h->iPrevPps;
}

static AL_TSpsCtx *sps_in_use(AL_THeadersCtx *h, uint8_t id)
{
	assert(id < MAX_SPS_IDS);
	assert(h->spsCtx[id].iRefCnt > 0);
	return &h->spsCtx[id];
}

static AL_TPpsCtx *pps_in_use(AL_THeadersCtx *h, uint8_t id)
{
	assert(id < MAX_PPS_IDS);
	assert(h->ppsCtx[id].iRefCnt > 0);
	return &h->ppsCtx[id];
}

void AL_ReleaseSps(AL_THeadersCtx *h, uint8_t id)
{
	AL_TSpsCtx *c = sps_in_use(h, id);

	c->bHasBeenSent = true;
	c->iRefCnt--;
}

void AL_ReleasePps(AL_THeadersCtx *h, uint8_t id)
{
	AL_TPpsCtx *c = pps_in_use(h, id);

	c->bHasBeenSent = true;
	c->iRefCnt--;
}

bool AL_IsWriteSps(AL_THeadersCtx *h, uint8_t id)
{
	return !sps_in_use(h, id)->bHasBeenSent;
}

bool AL_IsWritePps(AL_THeadersCtx *h, uint8_t id)
{
	return !pps_in_use(h, id)->bHasBeenSent;
}

AL_TDimension AL_GetPpsDim(AL_THeadersCtx *h, uint8_t sps)
{
	return sps_in_use(h, sps)->size;
}
#endif
