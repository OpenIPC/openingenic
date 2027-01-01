/*
 *  Copyright (c) 2013 The WebRTC project authors. All Rights Reserved.
 *
 *  Use of this source code is governed by a BSD-style license
 *  that can be found in the LICENSE file in the root of the source
 *  tree. An additional intellectual property rights grant can be found
 *  in the file PATENTS.  All contributing project authors may
 *  be found in the AUTHORS file in the root of the source tree.
 */

/*
 * From common_audio/resampler/sinc_resampler.cc and push_sinc_resampler.cc,
 * cut down to the ratio 3:1. Each output sample then lies on an input sample,
 * so that only the first of the 33 kernels has a weight. The results are the
 * same to the bit.
 */
#include <math.h>
#include <string.h>
#include "apm.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum { KERNEL = 32, IN = 480 };

void decimate3_init(struct decimate3 *d)
{
	const double scale = 1.0 / 3.0 * 0.9;	/* cut-off frequency */

	memset(d->in, 0, sizeof d->in);
	for (int i = 0; i < KERNEL; i++) {
		const float pre_sinc = (float)(M_PI * (i - KERNEL / 2));
		const float x = (float)i / KERNEL;
		/* Blackman */
		const float window = (float)(0.5 * (1.0 - 0.16) - 0.5 * cos(2.0 * M_PI * x) + 0.5 * 0.16 * cos(4.0 * M_PI * x));
		d->kernel[i] = (float)(window * (pre_sinc == 0 ? scale : sin(scale * pre_sinc) / pre_sinc));
	}
}

static float convolve(const float *in, const float *kernel)
{
	float sum = 0;
	for (int i = 0; i < KERNEL; i++) sum += in[i] * kernel[i];
	return sum;
}

void decimate3_run(struct decimate3 *d, const int16_t *in, float *out)
{
	/* the first sample still belongs to the block before */
	out[0] = convolve(d->in + IN - 2, d->kernel);
	memcpy(d->in, d->in + IN, KERNEL * sizeof *d->in);
	for (int i = 0; i < IN; i++) d->in[KERNEL + i] = in[i];
	for (int i = 1; i < IN / 3; i++) out[i] = convolve(d->in + 3 * i - 2, d->kernel);
}
