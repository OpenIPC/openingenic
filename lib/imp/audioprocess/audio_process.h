/* SPDX-License-Identifier: MIT */
/* The functions of libaudioProcess.so, as libimp calls them. */
#ifndef AUDIO_PROCESS_H
#define AUDIO_PROCESS_H

#include <stddef.h>
#include <stdint.h>
#include "webrtc/modules/audio_processing/agc/legacy/gain_control.h"
#include "apm/apm.h"

/* Gain control. mode: 1 adaptive analog, 2 adaptive digital, 3 fixed digital. 0, or -1 for an error. */
void *audio_process_agc_create(void);
int audio_process_agc_set_config(void *h, int min_level, int max_level, int mode, int rate, WebRtcAgcConfig config);
int audio_process_agc_get_config(void *h, WebRtcAgcConfig *config);
int audio_process_agc_process(void *h, const int16_t *const *in, int bands, int samples, int16_t *const *out,
	int mic_in, int *mic_out, int echo, uint8_t *saturated);
void audio_process_agc_free(void *h);

/* Noise suppression, 10 ms of float samples. mode: 0 (mild) to 3. */
void *audio_process_ns_create(void);
int audio_process_ns_set_config(void *h, int rate, int mode);
void audio_process_ns_get_config(void);
void audio_process_ns_process(void *h, const float *const *in, int bands, float *const *out);
void audio_process_ns_free(void *h);

/* High-pass filter. create only fills x and y. */
void audio_process_hpf_create(int16_t *x, int16_t *y, int x_value, int y_value, int x_count, int y_count);
int audio_process_hpf_process(struct apm_hpf *f, int16_t *pcm, int samples);
void audio_process_hpf_free(void);

/* Echo canceller, noise suppression and gain control with the settings of webrtc_profile.ini. */
struct aec_io {
	const int16_t *ref;	/* what the speaker plays */
	int16_t *in;		/* from the microphone; the result goes here too */
	int16_t *out;		/* not used */
	int len;		/* bytes */
};
/* The path is used on T23 and T41 only; elsewhere it is /etc/webrtc_profile.ini. */
void *audio_process_aec_create(int rate, const char *profile);
int audio_process_aec_process(void *h, struct aec_io *io);
int audio_process_aec_free(void *h);

/* Suppression of howling, T23 and T41. len in bytes. */
void *audio_process_hs_create(void);
int audio_process_hs_process(void *h, const int16_t *in, int16_t *out, int len);
int audio_process_hs_free(void *h);

#endif
