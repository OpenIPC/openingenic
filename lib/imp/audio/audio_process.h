/* SPDX-License-Identifier: MIT */
/*
 * Access to libaudioProcess.so. That library holds the WebRTC audio code
 * (noise suppression, gain control, echo cancelling) and the high-pass
 * filter; libimp opens it at run time when the first effect is enabled.
 */
#ifndef AUDIO_PROCESS_H
#define AUDIO_PROCESS_H

#include <stdint.h>
#include "hpf.h"

struct fun_address {
	const char *name;
	void *ptr;		/* address of the function pointer to fill */
};

void *load_audioProcess_library(const char **dirs, int num, const char *file, const char *paths);
int free_audioProcess_library(void *lib);
int get_fun_address(void *lib, const struct fun_address *f, int num);

/* Gain control. The configuration is passed by value. */
struct agc_config {
	int16_t target_level_dbfs, compression_gain_db;
	uint8_t limiter;
};

struct agc_api {
	void *(*create)(void);
	int (*set_config)(void *, int min, int max, int mode, int rate, struct agc_config);
	void *get_config;
	int (*process)(void *, int16_t *const *in, int bands, int samples,
		int16_t *const *out, int mic_in, int *mic_out, int echo, uint8_t *saturated);
	int (*free)(void *);
};

struct ns_api {
	void *(*create)(void);
	int (*set_config)(void *, int rate, int mode);
	void *get_config;
	void (*process)(void *, float *const *in, int bands, float *const *out);
	int (*free)(void *);
};

struct aec_io {
	void *ref, *in, *out;
	int len;		/* bytes */
};

struct aec_api {
	void *(*create)(int rate, const char *profile);
	int (*process)(void *, struct aec_io *);
	int (*free)(void *);
};

struct hpf_api {
	hpf_create_fn *create;
	hpf_process_fn *process;
	void *free;
};

struct hs_api {
	void *(*create)(void);
	int (*process)(void *, void *in, void *out, int len);
	int (*free)(void *);
};

int load_agc(struct agc_api *);
int load_ns(struct ns_api *);
int load_aec(struct aec_api *);
int load_hpf(struct hpf_api *);
int load_hs(struct hs_api *);

/* One instance of the gain control. */
struct agc {
	struct agc_api api;
	void *handle;
	int samples;		/* per call, 0 when the rate is not supported */
};

/* Samples of 10 ms, or of the shorter blocks the library wants above 16 kHz. */
int effect_samples(int rate);
int agc_run(struct agc *a, void *buf, int len, const char *who);

#endif
