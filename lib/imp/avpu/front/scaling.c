// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Scaling lists in the form the hardware reads.  Every list is given in raster order. */
#include "enc_front.h"
#include "enc_ps.h"

/* 2^24 / level scale of the remainder of the QP */
static const int hevc_scale[6] = { 419430, 372827, 328965, 294337, 262144, 233016 };

static void hevc_fwd(uint32_t *dst, const uint8_t *src, int n, int q)
{
	while (n--)
		*dst++ = hevc_scale[q] / *src++;
}

void AL_HEVC_GenerateHwScalingList(const AL_TSCLParam *scl, AL_THwScalingList *hw)
{
	int dir, q, c;

	for (dir = 0; dir < 2; dir++) {
		for (q = 0; q < 6; q++) {
			AL_THwScalingLevels *l = &(*hw)[dir][q];

			hevc_fwd(l->t32x32, scl->ScalingList[3][3 * dir], 64, q);
			for (c = 0; c < 3; c++) {
				hevc_fwd(l->t16x16[c], scl->ScalingList[2][3 * dir + c], 64, q);
				hevc_fwd(l->t8x8[c], scl->ScalingList[1][3 * dir + c], 64, q);
				hevc_fwd(l->t4x4[c], scl->ScalingList[0][3 * dir + c], 16, q);
			}
			hevc_fwd(l->tDC, &scl->scaling_list_dc_coeff[0][3 * dir], 3, q);
			hevc_fwd(&l->tDC[3], &scl->scaling_list_dc_coeff[1][3 * dir], 1, q);
		}
	}
}

/* quantiser of a place, by the kind of its column and row */
static const uint16_t avc_quant4[6][2][2] = {
	{ { 13107, 8066 }, { 8066, 5243 } }, { { 11916, 7490 }, { 7490, 4660 } },
	{ { 10082, 6554 }, { 6554, 4194 } }, { { 9362, 5825 }, { 5825, 3647 } },
	{ { 8192, 5243 }, { 5243, 3355 } }, { { 7282, 4559 }, { 4559, 2893 } },
};
static const uint16_t avc_quant8[6][3][3] = {
	{ { 13107, 12222, 16777 }, { 12222, 11428, 15481 }, { 16777, 15481, 20972 } },
	{ { 11916, 11058, 14980 }, { 11058, 10826, 14290 }, { 14980, 14290, 19174 } },
	{ { 10082, 9675, 12710 }, { 9675, 8943, 11985 }, { 12710, 11985, 15978 } },
	{ { 9362, 8931, 11984 }, { 8931, 8228, 11259 }, { 11984, 11259, 14913 } },
	{ { 8192, 7740, 10486 }, { 7740, 7346, 9777 }, { 10486, 9777, 13159 } },
	{ { 7282, 6830, 9118 }, { 6830, 6428, 8640 }, { 9118, 8640, 11570 } },
};

static uint32_t div_x16(uint32_t n, uint32_t d)
{
	return (n * 16 + d / 2) / d;
}

static void avc_fwd4(uint32_t *dst, const uint8_t *src, int q)
{
	int i;

	for (i = 0; i < 16; i++)
		dst[i] = div_x16(avc_quant4[q][i >> 2 & 1][i & 1], src[i]);
}

static void avc_fwd8(uint32_t *dst, const uint8_t *src, int q)
{
	static const uint8_t kind[4] = { 0, 1, 2, 1 };
	int i;

	for (i = 0; i < 64; i++)
		dst[i] = div_x16(avc_quant8[q][kind[i >> 3 & 3]][kind[i & 3]], src[i]);
}

#if ENC_T41
#define NUM_8x8	(idc == 3 ? 3 : 1)
#else
#define NUM_8x8	1
#endif

void AL_AVC_GenerateHwScalingList(const AL_TSCLParam *scl, ENC_SCL_IDC AL_THwScalingList *hw)
{
	int dir, q, c;

	for (dir = 0; dir < 2; dir++) {
		for (q = 0; q < 6; q++) {
			AL_THwScalingLevels *l = &(*hw)[dir][q];

			for (c = 0; c < NUM_8x8; c++)
				avc_fwd8(l->t8x8[c], scl->ScalingList[1][3 * dir + c], q);
			for (c = 0; c < 3; c++)
				avc_fwd4(l->t4x4[c], scl->ScalingList[0][3 * dir + c], q);
		}
	}
}

/* ---- order of the hardware ---- */
enum order { AVC_4x4, AVC_8x8, HEVC_4x4, HEVC_8x8, HEVC_16x16 };

/* place in the list of the coefficient that goes to place i */
static int scan(enum order o, int i)
{
	if (ENC_T41 && o == AVC_8x8)
		o = AVC_4x4;
	if (ENC_T41 && o == HEVC_8x8)
		o = HEVC_16x16;
	switch (o) {
	case AVC_4x4:			/* rows */
		return i;
	case AVC_8x8:			/* pairs of rows: left halves, then right halves */
		return (i & 0x33) | (i & 4) << 1 | (i & 8) >> 1;
	case HEVC_4x4:			/* columns */
		return (i & 3) << 2 | i >> 2;
	case HEVC_8x8:			/* pairs of columns: upper halves, then lower halves */
		return (i & 3) << 3 | (i >> 2 & 1) | (i >> 3 & 1) << 5 | (i >> 4) << 1;
	default:			/* columns */
		return (i & 7) << 3 | i >> 3;
	}
}

static uint32_t *write_fwd(uint32_t *buf, const uint32_t *src, int n, enum order o)
{
	int i;

	for (i = 0; i < n; i++)
		*buf++ = src[scan(o, i)];
	return buf;
}

static uint32_t *write_inv(uint32_t *buf, const uint8_t *src, int n, enum order o)
{
	int i;

	for (i = 0; i < n; i += 4)
		*buf++ = src[scan(o, i)] | src[scan(o, i + 1)] << 8 |
			 src[scan(o, i + 2)] << 16 | (uint32_t)src[scan(o, i + 3)] << 24;
	return buf;
}

static uint32_t *write_zero(uint32_t *buf, int n)
{
	while (n--)
		*buf++ = 0;
	return buf;
}

void AL_AVC_WriteEncHwScalingList(const AL_TSCLParam *scl, const AL_THwScalingList *hw,
				  ENC_SCL_IDC uint8_t *out)
{
	uint32_t *buf = (uint32_t *)out;
	int dir, q, c;

	assert(((uintptr_t)out & 1) == 0);
	for (dir = 0; dir < 2; dir++)
		for (c = 0; c < NUM_8x8; c++)
			buf = write_inv(buf, scl->ScalingList[1][3 * dir + c], 64, AVC_8x8);
	for (c = 0; c < 6; c++)
		buf = write_inv(buf, scl->ScalingList[0][c], 16, AVC_4x4);
	for (q = 0; q < 6; q++)
		for (dir = 0; dir < 2; dir++)
			for (c = 0; c < NUM_8x8; c++)
				buf = write_fwd(buf, (*hw)[dir][q].t8x8[c], 64, AVC_8x8);
	for (q = 0; q < 6; q++)
		for (dir = 0; dir < 2; dir++)
			for (c = 0; c < 3; c++)
				buf = write_fwd(buf, (*hw)[dir][q].t4x4[c], 16, AVC_4x4);
}

void AL_HEVC_WriteEncHwScalingList(const AL_TSCLParam *scl, const AL_THwScalingList *hw, uint8_t *out)
{
	const uint8_t (*dc)[6] = scl->scaling_list_dc_coeff;
	uint32_t *buf = (uint32_t *)out;
	int dir, q, c;

	buf = write_inv(buf, scl->ScalingList[3][0], 64, HEVC_16x16);
	buf = write_inv(buf, scl->ScalingList[3][3], 64, HEVC_16x16);
	for (c = 0; c < 6; c++)
		buf = write_inv(buf, scl->ScalingList[2][c], 64, HEVC_16x16);
	for (c = 0; c < 6; c++)
		buf = write_inv(buf, scl->ScalingList[1][c], 64, HEVC_8x8);
	for (c = 0; c < 6; c++)
		buf = write_inv(buf, scl->ScalingList[0][c], 16, HEVC_4x4);
	*buf++ = dc[0][0] | dc[0][1] << 8 | dc[0][2] << 16;
	*buf++ = dc[0][3] | dc[0][4] << 8 | dc[0][5] << 16;
	buf = write_zero(buf, 6);
	*buf++ = dc[1][0] | dc[1][3] << 8;
	buf = write_zero(buf, 7);

	for (q = 0; q < 6; q++)
		for (dir = 0; dir < 2; dir++)
			buf = write_fwd(buf, (*hw)[dir][q].t32x32, 64, HEVC_16x16);
	for (q = 0; q < 6; q++)
		for (dir = 0; dir < 2; dir++)
			*buf++ = (*hw)[dir][q].tDC[3];
	buf = write_zero(buf, 4);

	for (q = 0; q < 6; q++)
		for (dir = 0; dir < 2; dir++)
			for (c = 0; c < 3; c++)
				buf = write_fwd(buf, (*hw)[dir][q].t16x16[c], 64, HEVC_16x16);
	for (q = 0; q < 6; q++)
		for (dir = 0; dir < 2; dir++)
			for (c = 0; c < 3; c++)
				*buf++ = (*hw)[dir][q].tDC[c];
	buf = write_zero(buf, 4);

	for (q = 0; q < 6; q++)
		for (dir = 0; dir < 2; dir++)
			for (c = 0; c < 3; c++)
				buf = write_fwd(buf, (*hw)[dir][q].t8x8[c], 64, HEVC_8x8);
	for (q = 0; q < 6; q++)
		for (dir = 0; dir < 2; dir++)
			for (c = 0; c < 3; c++)
				buf = write_fwd(buf, (*hw)[dir][q].t4x4[c], 16, HEVC_4x4);
}
