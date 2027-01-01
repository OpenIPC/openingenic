/*
 *  Copyright (c) 2012 The WebRTC project authors. All Rights Reserved.
 *
 *  Use of this source code is governed by a BSD-style license
 *  that can be found in the LICENSE file in the root of the source
 *  tree. An additional intellectual property rights grant can be found
 *  in the file PATENTS.  All contributing project authors may
 *  be found in the AUTHORS file in the root of the source tree.
 */

/*
 * WebRTC's AudioProcessing for one channel, in C. Made from the C++ classes of
 * webrtc/modules/audio_processing and webrtc/common_audio; ORIGIN.md lists them.
 * Only the parts that the library uses are here: high-pass filter, echo
 * canceller, noise suppression, gain control and the splitting into bands.
 */
#ifndef APM_H
#define APM_H

#include <stddef.h>
#include <stdint.h>
#include "webrtc/modules/audio_processing/aec/aec_ingenic.h"

/* AudioProcessing::Error, as far as it is used */
enum {
	APM_UNSPECIFIED = -1,
	APM_NO_MEMORY = -2,
	APM_UNSUPPORTED = -4,
	APM_BAD_PARAMETER = -6,
	APM_BAD_RATE = -7,
	APM_NOT_SET = -11,
	APM_WARNING = -13
};

#define APM_FRAME_MAX 480	/* 10 ms at 48 kHz */

/* values of apm_agc_mode() */
enum { AGC_ANALOG, AGC_DIGITAL, AGC_FIXED };

struct apm;

/* 0 if there is no memory. With a rate other than 8, 16, 32 and 48 kHz each frame gives APM_BAD_RATE. */
struct apm *apm_create(int rate);
void apm_free(struct apm *a);

/* Settings; the result is 0 or an error. */
int apm_aec_enable(struct apm *a, int on);
int apm_aec_drift(struct apm *a, int on);
int apm_aec_level(struct apm *a, int level);
int apm_aec_metrics(struct apm *a, int on);
int apm_aec_delay_logging(struct apm *a, int on);
/* Ingenic's settings; the caller changes them and calls apm_aec_configure() */
AecIngenicConfig *apm_aec_config(struct apm *a);
int apm_aec_configure(struct apm *a);
int apm_ns_enable(struct apm *a, int on);
int apm_ns_level(struct apm *a, int level);
int apm_agc_enable(struct apm *a, int on);
int apm_agc_mode(struct apm *a, int mode);
int apm_agc_target(struct apm *a, int dbfs);
int apm_agc_gain(struct apm *a, int db);
int apm_agc_limiter(struct apm *a, int on);
void apm_delay(struct apm *a, int ms);

/* 10 ms each. apm_near() changes the samples in place, but leaves them if there is an error. */
int apm_far(struct apm *a, const int16_t *pcm);
int apm_near(struct apm *a, int16_t *pcm);

/* The biquad of WebRTC's high-pass filter. */
struct apm_hpf {
	int16_t y[4], x[2];
	const int16_t *ba;
};
void apm_hpf_run(struct apm_hpf *f, int16_t *pcm, int n);

/* 480 samples to 160 */
struct decimate3 {
	float in[512], kernel[32];
};
void decimate3_init(struct decimate3 *d);
void decimate3_run(struct decimate3 *d, const int16_t *in, float *out);

/* 480 samples to 3 bands of 160 and back */
struct three_band {
	float analysis[3][15], synthesis[12][15], dct[12][3];
};
void three_band_init(struct three_band *t);
void three_band_split(struct three_band *t, const float *in, float *const *out);
void three_band_merge(struct three_band *t, const float *const *in, float *out);

#endif
