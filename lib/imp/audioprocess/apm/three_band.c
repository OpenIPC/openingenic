/*
 *  Copyright (c) 2015 The WebRTC project authors. All Rights Reserved.
 *
 *  Use of this source code is governed by a BSD-style license
 *  that can be found in the LICENSE file in the root of the source
 *  tree. An additional intellectual property rights grant can be found
 *  in the file PATENTS.  All contributing project authors may
 *  be found in the AUTHORS file in the root of the source tree.
 */

/*
 * From modules/audio_processing/three_band_filter_bank.cc and
 * common_audio/sparse_fir_filter.cc: a filter bank of three bands with DCT
 * modulation. The past samples stand in front of the new ones, which saves the
 * second loop of the FIR filter; the results are the same to the bit.
 */
#include <math.h>
#include <string.h>
#include "apm.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum { BANDS = 3, SPARSITY = 4, COEFFS = 4, SPLIT = 160, PAST = 15 };

static const float lowpass[BANDS * SPARSITY][COEFFS] = {
	{-0.00047749f, -0.00496888f, +0.16547118f, +0.00425496f},
	{-0.00173287f, -0.01585778f, +0.14989004f, +0.00994113f},
	{-0.00304815f, -0.02536082f, +0.12154542f, +0.01157993f},
	{-0.00383509f, -0.02982767f, +0.08543175f, +0.00983212f},
	{-0.00346946f, -0.02587886f, +0.04760441f, +0.00607594f},
	{-0.00154717f, -0.01136076f, +0.01387458f, +0.00186353f},
	{+0.00186353f, +0.01387458f, -0.01136076f, -0.00154717f},
	{+0.00607594f, +0.04760441f, -0.02587886f, -0.00346946f},
	{+0.00983212f, +0.08543175f, -0.02982767f, -0.00383509f},
	{+0.01157993f, +0.12154542f, -0.02536082f, -0.00304815f},
	{+0.00994113f, +0.14989004f, -0.01585778f, -0.00173287f},
	{+0.00425496f, +0.16547118f, -0.00496888f, -0.00047749f}
};

void three_band_init(struct three_band *t)
{
	memset(t, 0, sizeof *t);
	for (int i = 0; i < BANDS * SPARSITY; i++)
		for (int j = 0; j < BANDS; j++)
			t->dct[i][j] = 2.f * cos(2.f * M_PI * i * (2.f * j + 1.f) / (BANDS * SPARSITY));
}

/* in has PAST samples of the past in front */
static float fir(const float *in, const float *c)
{
	float sum = 0.f;
	sum += in[0] * c[0];
	sum += in[-SPARSITY] * c[1];
	sum += in[-2 * SPARSITY] * c[2];
	sum += in[-3 * SPARSITY] * c[3];
	return sum;
}

void three_band_split(struct three_band *t, const float *in, float *const *out)
{
	float buf[PAST + SPLIT];

	for (int i = 0; i < BANDS; i++) memset(out[i], 0, SPLIT * sizeof **out);
	for (int i = 0; i < BANDS; i++) {
		memcpy(buf, t->analysis[i], sizeof t->analysis[i]);
		for (int k = 0; k < SPLIT; k++) buf[PAST + k] = in[BANDS * k + BANDS - 1 - i];
		for (int j = 0; j < SPARSITY; j++) {
			const float *c = lowpass[i + j * BANDS], *dct = t->dct[i + j * BANDS];
			for (int k = 0; k < SPLIT; k++) {
				const float v = fir(buf + PAST + k - j, c);
				out[0][k] += dct[0] * v;
				out[1][k] += dct[1] * v;
				out[2][k] += dct[2] * v;
			}
		}
		memcpy(t->analysis[i], buf + SPLIT, sizeof t->analysis[i]);
	}
}

void three_band_merge(struct three_band *t, const float *const *in, float *out)
{
	float buf[PAST + SPLIT];

	memset(out, 0, BANDS * SPLIT * sizeof *out);
	for (int i = 0; i < BANDS; i++) {
		for (int j = 0; j < SPARSITY; j++) {
			const float *c = lowpass[i + j * BANDS], *dct = t->dct[i + j * BANDS];
			float *past = t->synthesis[i + j * BANDS];
			memcpy(buf, past, sizeof t->synthesis[0]);
			for (int k = 0; k < SPLIT; k++) {
				float v = 0;
				v += dct[0] * in[0][k];
				v += dct[1] * in[1][k];
				v += dct[2] * in[2][k];
				buf[PAST + k] = v;
			}
			for (int k = 0; k < SPLIT; k++) out[BANDS * k + i] += BANDS * fir(buf + PAST + k - j, c);
			memcpy(past, buf + SPLIT, sizeof t->synthesis[0]);
		}
	}
}
