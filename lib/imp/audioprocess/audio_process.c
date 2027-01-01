/* SPDX-License-Identifier: MIT */
#include "audio_process.h"
#include "webrtc/common_audio/signal_processing/include/signal_processing_library.h"
#include "webrtc/modules/audio_processing/ns/include/noise_suppression.h"

void *audio_process_agc_create(void)
{
	return WebRtcAgc_Create();
}

int audio_process_agc_set_config(void *h, int min_level, int max_level, int mode, int rate, WebRtcAgcConfig config)
{
	if (!h || WebRtcAgc_Init(h, min_level, max_level, mode, rate)) return -1;
	return -(WebRtcAgc_set_config(h, config) != 0);
}

int audio_process_agc_get_config(void *h, WebRtcAgcConfig *config)
{
	if (!h || !config) return -1;
	return WebRtcAgc_get_config(h, config);
}

int audio_process_agc_process(void *h, const int16_t *const *in, int bands, int samples, int16_t *const *out,
	int mic_in, int *mic_out, int echo, uint8_t *saturated)
{
	if (!h) return -1;
	return -(WebRtcAgc_Process(h, in, bands, samples, out, mic_in, mic_out, echo, saturated) != 0);
}

void audio_process_agc_free(void *h)
{
	if (h) WebRtcAgc_Free(h);
}

void *audio_process_ns_create(void)
{
	return WebRtcNs_Create();
}

int audio_process_ns_set_config(void *h, int rate, int mode)
{
	if (!h || WebRtcNs_Init(h, rate)) return -1;
	return -(WebRtcNs_set_policy(h, mode) != 0);
}

void audio_process_ns_get_config(void)
{
}

void audio_process_ns_process(void *h, const float *const *in, int bands, float *const *out)
{
	if (!h || !in || !*in || !out || !*out || !bands) return;
	WebRtcNs_Analyze(h, in[0]);
	WebRtcNs_Process(h, in, bands, out);
}

void audio_process_ns_free(void *h)
{
	if (h) WebRtcNs_Free(h);
}

void audio_process_hpf_create(int16_t *x, int16_t *y, int x_value, int y_value, int x_count, int y_count)
{
	if (x) WebRtcSpl_MemSetW16(x, x_value, x_count);
	if (y) WebRtcSpl_MemSetW16(y, y_value, y_count);
}

int audio_process_hpf_process(struct apm_hpf *f, int16_t *pcm, int samples)
{
	if (!f || !pcm) return -1;
	apm_hpf_run(f, pcm, samples);
	return 0;
}

void audio_process_hpf_free(void)
{
}
