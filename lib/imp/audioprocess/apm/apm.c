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
 * The order of the calls to the components, and the conversions between int16
 * and float samples, are those of audio_processing_impl.cc and audio_buffer.cc:
 * each conversion rounds, so one more or one less changes the result.
 */
#include <stdlib.h>
#include <string.h>
#include "apm.h"
#include "webrtc/common_audio/signal_processing/include/signal_processing_library.h"
#include "webrtc/modules/audio_processing/aec/aec_core.h"
#include "webrtc/modules/audio_processing/aec/include/echo_cancellation.h"
#include "webrtc/modules/audio_processing/agc/legacy/gain_control.h"
#include "webrtc/modules/audio_processing/ns/include/noise_suppression.h"

enum { MAX_BANDS = 3, SPLIT = 160 };

/* Samples as int16 or float or both (IFChannelBuffer). */
struct pcm {
	int bands, len;		/* samples of a band */
	int i_ok, f_ok;
	int16_t *ib[MAX_BANDS];
	float *fb[MAX_BANDS];
	int16_t i[APM_FRAME_MAX];
	float f[APM_FRAME_MAX];
};

struct apm {
	int rate, bands, len;
	int native;
	struct pcm full, split, far, far_split;

	int32_t qmf[4][6], far_qmf[2][6];
	struct three_band three;
	struct decimate3 decimate;
	struct apm_hpf hpf;

	int delay_ms;

	void *aec;
	int aec_on, drift, drift_set, metrics, delay_logging, aec_level, echo;
	AecIngenicConfig aec_config;

	NsHandle *ns;
	int ns_on, ns_level;

	void *agc;
	int agc_on, agc_mode, agc_target, agc_gain, agc_limiter, level;
};

/* ---- samples */

static void pcm_init(struct pcm *p, int bands, int len)
{
	p->bands = bands;
	p->len = len;
	p->i_ok = p->f_ok = 1;
	for (int b = 0; b < bands; b++) {
		p->ib[b] = p->i + b * len;
		p->fb[b] = p->f + b * len;
	}
}

static int16_t to_s16(float v)
{
	if (v > 0) return v >= 32767 - 0.5f ? 32767 : (int16_t)(v + 0.5f);
	return v <= -32768 + 0.5f ? -32768 : (int16_t)(v - 0.5f);
}

static int16_t *const *ints_const(struct pcm *p)
{
	if (!p->i_ok)
		for (int k = 0; k < p->bands * p->len; k++) p->i[k] = to_s16(p->f[k]);
	p->i_ok = 1;
	return p->ib;
}

static float *const *floats_const(struct pcm *p)
{
	if (!p->f_ok)
		for (int k = 0; k < p->bands * p->len; k++) p->f[k] = p->i[k];
	p->f_ok = 1;
	return p->fb;
}

/* for writing: the other form is no longer valid */
static int16_t *const *ints(struct pcm *p)
{
	ints_const(p);
	p->f_ok = 0;
	return p->ib;
}

static float *const *floats(struct pcm *p)
{
	floats_const(p);
	p->i_ok = 0;
	return p->fb;
}

static void pcm_set(struct pcm *p, const int16_t *s)
{
	memcpy(p->i, s, p->bands * p->len * sizeof *s);
	p->i_ok = 1;
	p->f_ok = 0;
}

/* ---- high-pass filter */

#if AEC_GENERATION == 1
static const int16_t hpf_8k[5] = { 3798, -7596, 3798, 7807, -3733 };
static const int16_t hpf_16k[5] = { 4012, -8024, 4012, 8002, -3913 };
#else
/* Ingenic: WebRTC's numbers are those above */
static const int16_t hpf_8k[5] = { 3279, -6558, 3279, 6394, -2627 };
static const int16_t hpf_16k[5] = { 3665, -7330, 3665, 7285, -3280 };
#endif

void apm_hpf_run(struct apm_hpf *f, int16_t *pcm, int n)
{
	int16_t *y = f->y, *x = f->x;
	const int16_t *ba = f->ba;

	for (int i = 0; i < n; i++) {
		int32_t t = y[1] * ba[3];
		t += y[3] * ba[4];
		t >>= 15;
		t += y[0] * ba[3];
		t += y[2] * ba[4];
		/* unsigned: the sum may pass the range of an int, and wraps as the closed library's does */
		t = (int32_t)((uint32_t)t << 1);
		t = (int32_t)((uint32_t)t + pcm[i] * ba[0]);
		t = (int32_t)((uint32_t)t + x[0] * ba[1]);
		t = (int32_t)((uint32_t)t + x[1] * ba[2]);

		x[1] = x[0];
		x[0] = pcm[i];
		y[2] = y[0];
		y[3] = y[1];
		y[0] = (int16_t)(t >> 13);
		y[1] = (int16_t)((uint32_t)(t - y[0] * (1 << 13)) << 2);

		t = (int32_t)((uint32_t)t + 2048);
		t = WEBRTC_SPL_SAT(134217727, t, -134217728);
		pcm[i] = (int16_t)(t >> 12);
	}
}

/* ---- echo canceller */

static int aec_error(struct apm *a)
{
	switch (WebRtcAec_get_error_code(a->aec)) {
	case AEC_UNSUPPORTED_FUNCTION_ERROR: return APM_UNSUPPORTED;
	case AEC_BAD_PARAMETER_ERROR: return APM_BAD_PARAMETER;
	case AEC_BAD_PARAMETER_WARNING: return APM_WARNING;
	}
	return APM_UNSPECIFIED;
}

int apm_aec_configure(struct apm *a)
{
	AecConfig c = {
		.nlpMode = a->aec_level, .skewMode = a->drift, .metricsMode = a->metrics, .delay_logging = a->delay_logging
	};

	if (!a->aec) return 0;
	WebRtcAec_enable_extended_filter(WebRtcAec_aec_core(a->aec), AEC_GENERATION == 1);
	WebRtcAec_enable_delay_agnostic(WebRtcAec_aec_core(a->aec), 0);
	if (WebRtcAec_set_config(a->aec, c)) return aec_error(a);
	WebRtcAec_SetIngenicConfig(WebRtcAec_aec_core(a->aec), &a->aec_config);
	return 0;
}

int apm_aec_enable(struct apm *a, int on)
{
	int r;

	if (!on || a->aec_on) {
		a->aec_on = on;
		return 0;
	}
	if (!a->aec && !(a->aec = WebRtcAec_Create())) return APM_NO_MEMORY;
	r = WebRtcAec_Init(a->aec, a->rate, 48000) ? aec_error(a) : apm_aec_configure(a);
	a->aec_on = !r;
	return r;
}

int apm_aec_drift(struct apm *a, int on)
{
	a->drift = on;
	if (on) a->drift_set = 1;
	return apm_aec_configure(a);
}

int apm_aec_level(struct apm *a, int level)
{
	a->aec_level = level;
	return apm_aec_configure(a);
}

int apm_aec_metrics(struct apm *a, int on)
{
	a->metrics = on;
	return apm_aec_configure(a);
}

int apm_aec_delay_logging(struct apm *a, int on)
{
	a->delay_logging = on;
	return apm_aec_configure(a);
}

AecIngenicConfig *apm_aec_config(struct apm *a)
{
	return &a->aec_config;
}

static int aec_near(struct apm *a, struct pcm *s)
{
	int status = 0, r;

	if (!a->aec_on) return 0;
	/* set once, when it is switched on: the closed library fails from the second frame on */
	if (a->drift && !a->drift_set) return APM_NOT_SET;
	a->echo = 0;
	floats_const(s);
	if (WebRtcAec_Process(a->aec, (const float *const *)s->fb, s->bands, floats(s), s->len, a->delay_ms, 0)) {
		r = aec_error(a);
		if (r != APM_WARNING) return r;
	}
	if (WebRtcAec_get_echo_status(a->aec, &status)) return aec_error(a);
	a->echo = status == 1;
	a->drift_set = 0;
	return 0;
}

/* ---- noise suppression */

int apm_ns_enable(struct apm *a, int on)
{
	if (!on || a->ns_on) {
		a->ns_on = on;
		return 0;
	}
	if (!a->ns && !(a->ns = WebRtcNs_Create())) return APM_NO_MEMORY;
	if (WebRtcNs_Init(a->ns, a->rate) || WebRtcNs_set_policy(a->ns, a->ns_level)) return APM_UNSPECIFIED;
	a->ns_on = 1;
	return 0;
}

int apm_ns_level(struct apm *a, int level)
{
	a->ns_level = level;
	return a->ns && WebRtcNs_set_policy(a->ns, level) ? APM_UNSPECIFIED : 0;
}

/* ---- gain control */

static int agc_configure(struct apm *a)
{
	WebRtcAgcConfig c = {
		.targetLevelDbfs = a->agc_target, .compressionGaindB = a->agc_gain, .limiterEnable = a->agc_limiter
	};

	return a->agc && WebRtcAgc_set_config(a->agc, c) ? APM_UNSPECIFIED : 0;
}

static int agc_init(struct apm *a)
{
	/* WebRTC's names of the modes in gain_control.h are other numbers */
	static const int16_t mode[] = { kAgcModeAdaptiveAnalog, kAgcModeAdaptiveDigital, kAgcModeFixedDigital };

	if (!a->agc && !(a->agc = WebRtcAgc_Create())) return APM_NO_MEMORY;
	if (WebRtcAgc_Init(a->agc, 0, 255, mode[a->agc_mode], a->rate)) return APM_UNSPECIFIED;
	return agc_configure(a);
}

int apm_agc_enable(struct apm *a, int on)
{
	int r = 0;

	if (on && !a->agc_on) r = agc_init(a);
	a->agc_on = on && !r;
	return r;
}

int apm_agc_mode(struct apm *a, int mode)
{
	a->agc_mode = mode;
	return a->agc_on ? agc_init(a) : 0;
}

int apm_agc_target(struct apm *a, int dbfs)
{
	if (dbfs < 0 || dbfs > 31) return APM_BAD_PARAMETER;
	a->agc_target = dbfs;
	return agc_configure(a);
}

int apm_agc_gain(struct apm *a, int db)
{
	if (db < 0 || db > 90) return APM_BAD_PARAMETER;
	a->agc_gain = db;
	return agc_configure(a);
}

int apm_agc_limiter(struct apm *a, int on)
{
	a->agc_limiter = on;
	return agc_configure(a);
}

static int agc_analyze(struct apm *a, struct pcm *s)
{
	int32_t out = 0;
	int r = 0;

	if (!a->agc_on) return 0;
	if (a->agc_mode == AGC_ANALOG) {
		a->level = 0;
		r = WebRtcAgc_AddMic(a->agc, ints(s), s->bands, s->len);
	} else if (a->agc_mode == AGC_DIGITAL) {
		r = WebRtcAgc_VirtualMic(a->agc, ints(s), s->bands, s->len, 0, &out);
		a->level = out;
	}
	return r ? APM_UNSPECIFIED : 0;
}

static int agc_near(struct apm *a, struct pcm *s)
{
	int32_t out = 0;
	uint8_t saturated = 0;

	if (!a->agc_on) return 0;
	/* nobody sets the level of the microphone */
	if (a->agc_mode == AGC_ANALOG) return APM_NOT_SET;
	if (WebRtcAgc_Process(a->agc, (const int16_t *const *)ints_const(s), s->bands, s->len, ints(s), a->level, &out,
			a->echo, &saturated))
		return APM_UNSPECIFIED;
	a->level = out;
	return 0;
}

/* ---- all together */

struct apm *apm_create(int rate)
{
	struct apm *a = calloc(1, sizeof *a);

	if (!a) return 0;
	a->native = rate == 8000 || rate == 16000 || rate == 32000 || rate == 48000;
	a->rate = a->native ? rate : 16000;
	a->len = a->rate / 100;
	a->bands = a->rate > 16000 ? a->rate / 16000 : 1;
	pcm_init(&a->full, 1, a->len);
	pcm_init(&a->split, a->bands, a->len / a->bands);
	pcm_init(&a->far, 1, a->bands == 3 ? SPLIT : a->len);
	pcm_init(&a->far_split, 2, SPLIT);
	if (a->bands == 3) {
		three_band_init(&a->three);
		decimate3_init(&a->decimate);
	}
	a->hpf.ba = rate == 8000 ? hpf_8k : hpf_16k;

	a->aec_level = kAecNlpModerate;
	a->ns_level = 1;
	a->agc_target = 3;
	a->agc_gain = 9;
	a->agc_limiter = 1;
	return a;
}

void apm_free(struct apm *a)
{
	if (!a) return;
	if (a->aec) WebRtcAec_Free(a->aec);
	if (a->ns) WebRtcNs_Free(a->ns);
	if (a->agc) WebRtcAgc_Free(a->agc);
	free(a);
}

void apm_delay(struct apm *a, int ms)
{
	a->delay_ms = ms < 0 ? 0 : ms > 500 ? 500 : ms;
}

int apm_far(struct apm *a, const int16_t *pcm)
{
	struct pcm *s = &a->far;

	if (!a->native) return APM_BAD_RATE;
	if (a->bands == 3) {
		decimate3_run(&a->decimate, pcm, s->f);
		s->f_ok = 1;
		s->i_ok = 0;
	} else {
		pcm_set(s, pcm);
	}
	if (a->bands == 2) {
		s = &a->far_split;
		WebRtcSpl_AnalysisQMF(a->far.i, a->len, s->i, s->i + SPLIT, a->far_qmf[0], a->far_qmf[1]);
		s->i_ok = 1;
		s->f_ok = 0;
	}
	if (a->aec_on && WebRtcAec_BufferFarend(a->aec, floats_const(s)[0], s->len)) return aec_error(a);
	if (a->agc_on && WebRtcAgc_AddFarend(a->agc, ints_const(s)[0], s->len)) return APM_UNSPECIFIED;
	return 0;
}

int apm_near(struct apm *a, int16_t *pcm)
{
	struct pcm *full = &a->full, *s = a->bands > 1 ? &a->split : full;
	int r;

	if (!a->native) return APM_BAD_RATE;
	pcm_set(full, pcm);
	if (a->bands == 2)
		WebRtcSpl_AnalysisQMF(full->i, a->len, ints(s)[0], s->i + SPLIT, a->qmf[0], a->qmf[1]);
	else if (a->bands == 3)
		three_band_split(&a->three, floats_const(full)[0], floats(s));

	apm_hpf_run(&a->hpf, ints(s)[0], s->len);
	if ((r = agc_analyze(a, s))) return r;
	if (a->ns_on) WebRtcNs_Analyze(a->ns, floats_const(s)[0]);
	if ((r = aec_near(a, s))) return r;
	if (a->ns_on) {
		floats_const(s);
		WebRtcNs_Process(a->ns, (const float *const *)s->fb, s->bands, floats(s));
	}
	if ((r = agc_near(a, s))) return r;

	if (a->bands == 2)
		WebRtcSpl_SynthesisQMF(ints_const(s)[0], s->i + SPLIT, SPLIT, ints(full)[0], a->qmf[2], a->qmf[3]);
	else if (a->bands == 3)
		three_band_merge(&a->three, (const float *const *)floats_const(s), floats(full)[0]);
	memcpy(pcm, ints(full)[0], a->len * sizeof *pcm);
	return 0;
}
