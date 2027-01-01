/* SPDX-License-Identifier: MIT */
/* Echo canceller, noise suppression and gain control of one microphone, set up from webrtc_profile.ini. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "audio_process.h"
#include "profile.h"

#define PROFILE "/etc/webrtc_profile.ini"
#define MAGIC 0x61656330	/* "aec0" */
#define AEC_VERSION "v2.1.201201"

#if defined(SOC_T23) || defined(SOC_T41)
#define PATH_ARGUMENT 1		/* the caller names the profile, and the profile may switch recordings on */
#define CREATE_LINE 31
#else
#define PATH_ARGUMENT 0
#define CREATE_LINE 22
#endif
/* all handles use the first one's instance */
#if defined(SOC_T23) || defined(SOC_T40) || defined(SOC_T41)
#define SHARED 1
#else
#define SHARED 0
#endif

struct aec {
	unsigned magic;
	int rate;
	int users;
	struct apm *apm;
	int delay_ms;
	float near_gain, far_gain;
	int16_t far[APM_FRAME_MAX];
	FILE *rec_far, *rec_near, *rec_filter;
};

/* ---- values of the profile */

struct section {
	const char *file, *name;
};

static int text(const struct section *s, const char *key, char *v)
{
	return read_profile(s->file, s->name, key, v) >= 0;
}

/* No value counts as "true", any other word as false. */
static int flag_on(const struct section *s, const char *key)
{
	char v[PROFILE_VALUE];
	return !text(s, key, v) || !strcmp(v, "true");
}

static int integer(const struct section *s, const char *key, int missing)
{
	char v[PROFILE_VALUE];
	return text(s, key, v) ? atoi(v) : missing;
}

static float number(const struct section *s, const char *key, float missing)
{
	char v[PROFILE_VALUE];
	return text(s, key, v) ? (float)atof(v) : missing;
}

/* Index of the value in the list, missing if there is none, -1 for a word that is not in the list. */
static int choice(const struct section *s, const char *key, const char *const *words, int n, int missing)
{
	char v[PROFILE_VALUE];

	if (!text(s, key, v)) return missing;
	for (int i = 0; i < n; i++)
		if (!strcmp(v, words[i])) return i;
	return -1;
}
#define CHOICE(s, key, missing, ...) \
	choice(s, key, (const char *const[]){ __VA_ARGS__ }, sizeof((const char *[]){ __VA_ARGS__ }) / sizeof(char *), missing)

/* ---- settings */

#if AEC_GENERATION == 1
static void read_modes(const struct section *s, AecIngenicConfig *c)
{
	int mode = CHOICE(s, "aec_mode", -1, "user", "dtd_debug", "sup_debug", "can_debug"
#ifdef SOC_T20
		, "dev_debug"
#endif
		);
	char v[PROFILE_VALUE];

	if (mode >= 0) c->aec_mode = mode;
	if (text(s, "enable_ifun", v) && !strcmp(v, "true")) {
		int band = integer(s, "set_ifun_arg1", 0);
		float power = number(s, "set_ifun_arg2", 0);
		float ratio = number(s, "set_ifun_arg3", 0);

		if (band > 0 && power > 0 && ratio > 0) {
			c->dtd_enable = 1;
			c->dtd_band = band < AEC_BANDS ? band : AEC_BANDS - 1;
			c->dtd_pow_thd = power;
			c->dtd_dx_ratio = ratio;
		}
	}
}
#else
static void read_version(const struct section *s)
{
	char v[PROFILE_VALUE];

	if (!text(s, "aec_version", v))
		puts("unknown aec version in webrtc_profile.ini");
	else if (!strncasecmp(v, AEC_VERSION, 5))
		printf("aec version: %s in webrtc_profile.ini and %s in aec lib.\n", v, AEC_VERSION);
	else
		printf("unconformity aec version: %s in webrtc_profile.ini but %s in aec lib\n", v, AEC_VERSION);
}

static void read_modes(const struct section *s, AecIngenicConfig *c)
{
	int mode = CHOICE(s, "aec_mode", -1, "user", "fvd_debug", "dtd_debug", "can_debug", "sup_debug", "mu_debug");
	float v[4];
	int n, center, wide;

	if (mode >= 0) c->aec_mode = mode;
	c->suppression_mode = integer(s, "set_suppression_mode", 0);
	c->far_pow_thd = number(s, "set_far_pow_thd", 75000.0f);

	v[0] = number(s, "set_mu_min", 0);
	v[1] = number(s, "set_mu_decay", 0);
	if (v[0] > 0 && v[0] < 1 && v[1] > 0 && v[1] < 1) {
		c->mu_min = v[0];
		c->mu_decay = v[1];
	}

	v[0] = number(s, "set_cor_thd1", 0);
	v[1] = number(s, "set_cor_thd2", 0);
	v[2] = number(s, "set_cor_thd3", 0);
	v[3] = number(s, "set_cor_thd4", 0);
	if (v[0] > 0 && v[1] > 0 && v[2] > 0 && v[3] > 0) memcpy(c->cor_thd, v, sizeof v);

	if ((n = integer(s, "set_log_interval", 0)) > 0) c->log_interval = n;

	center = integer(s, "set_restrain_band_center", 0);
	wide = integer(s, "set_restrain_band_wide", 0);
	v[0] = number(s, "set_restrain_factor", 0);
	if (wide > 0 && wide < center && v[0] > 0) {
		c->restrain_center = center;
		c->restrain_wide = wide;
		c->restrain_factor = v[0];
	}
}
#endif

/* 1 if the memory is missing */
static int read_aec(struct apm *a, const struct section *s)
{
	AecIngenicConfig *c = apm_aec_config(a);
	char v[PROFILE_VALUE];
	int level, r;

	c->dtd_band = 2;
	c->dtd_dx_ratio = 1.0f;
	c->safe_suppression = 3.0f;
#if AEC_GENERATION == 1
	c->dtd_pow_thd = 5.0e7f;
#else
	c->dtd_pow_thd = 5.0e4f;
	c->far_pow_thd = 75000.0f;
	c->mu_min = 1.0e-5f;
	c->mu_decay = 0.95f;
	c->cor_thd[0] = 0.98f;
	c->cor_thd[1] = 0.9f;
	c->cor_thd[2] = 0.9f;
	c->cor_thd[3] = 0.8f;
	c->log_interval = 100;
#endif

	r = apm_aec_enable(a, flag_on(s, "AEC_enable"));
#if AEC_GENERATION == 2
	read_version(s);
#endif
	apm_aec_drift(a, text(s, "enable_drift_compensation", v) && !strcmp(v, "true"));
	level = CHOICE(s, "set_suppression_level", 1, "kLowSuppression", "kModerateSuppression", "kHighSuppression",
		"kMoreSuppression", "kMostSuppression");
	if (level >= 0) apm_aec_level(a, level);
	read_modes(s, c);
	if (text(s, "set_safe_suppression_value", v)) {
		float safe = atof(v);
		if (safe > 0) {
#if AEC_GENERATION == 1
			printf("set safe_suppression_value %f \n", safe);
#endif
			c->safe_suppression = safe;
		} else {
			printf("safe_suppression_value must > 0, but now is %f \n", safe);
		}
	}
	apm_aec_configure(a);
	apm_aec_metrics(a, flag_on(s, "enable_metrics"));
	apm_aec_delay_logging(a, flag_on(s, "enable_delay_logging"));
	return r == APM_NO_MEMORY;
}

static int read_settings(struct aec *h, const char *file)
{
	struct section s = { file, "AEC" };
	int v, missing;

	missing = read_aec(h->apm, &s);

	s.name = "NS";
	missing |= apm_ns_enable(h->apm, flag_on(&s, "NS_enable")) == APM_NO_MEMORY;
	v = CHOICE(&s, "set_level", 2, "kLow", "kModerate", "kHigh", "kVeryHigh");
	if (v >= 0) apm_ns_level(h->apm, v);

	s.name = "AGC";
	missing |= apm_agc_enable(h->apm, flag_on(&s, "AGC_enable")) == APM_NO_MEMORY;
	v = CHOICE(&s, "set_mode", AGC_FIXED, "kAdaptiveAnalog", "kAdaptiveDigital", "kFixedDigital");
	apm_agc_mode(h->apm, v < 0 ? AGC_DIGITAL : v);
	apm_agc_target(h->apm, integer(&s, "set_target_level_dbfs", 3));
	apm_agc_gain(h->apm, integer(&s, "set_compression_gain_db", 1));
	apm_agc_limiter(h->apm, flag_on(&s, "enable_limiter"));

	s.name = "Set_Near_Frame";
	h->delay_ms = integer(&s, "delay_ms", 150);
	s.name = "Set_Far_Frame";
	h->far_gain = number(&s, "Frame_V", 1.0f);
	s.name = "Set_Near_Frame";
	h->near_gain = number(&s, "Frame_V", 1.0f);
	return missing ? -1 : 0;
}

/* ---- recordings of what goes in and comes out */

#if PATH_ARGUMENT
static FILE *open_record(const char *dir, const char *name)
{
	char path[PROFILE_VALUE + 16];

	snprintf(path, sizeof path, "%s%s", dir, name);
	return fopen(path, "wb+");
}

static void open_records(struct aec *h, const char *file)
{
	struct section s = { file, "PATH" };
	char dir[PROFILE_VALUE];

	if (!text(&s, "AEC_PATH", dir)) {
		puts("cannot find the value of PATH:AEC_PATH,normal audio library");
	} else if (!*dir) {
		puts("PATH:AEC_PATH is empty,normal audio library");
	} else {
		puts("can find the value of PATH:AEC_PATH,debug audio library");
		if (!h->rec_far) h->rec_far = open_record(dir, "far.pcm");
		if (!h->rec_near) h->rec_near = open_record(dir, "near.pcm");
		if (!h->rec_filter) h->rec_filter = open_record(dir, "filter.pcm");
	}
}
#endif

static void record(FILE *f, const void *pcm, int len)
{
	if (f && pcm && len > 0) fwrite(pcm, 1, len, f);
}

static void close_record(FILE *f)
{
	if (f) fclose(f);
}

/* ---- the functions of the library */

static struct aec *start(int rate, const char *file)
{
	struct aec *h = calloc(1, sizeof *h);

	if (!h) {
		printf("err: %s,%d-%s\n", "audio_process_aec_create", CREATE_LINE, strerror(errno));
		return 0;
	}
	if (!(h->apm = apm_create(rate))) {
		puts("AudioProcessing::Create() error !");
		free(h);
		return 0;
	}
	h->magic = MAGIC;
	h->rate = rate;
	h->users = 1;
	if (read_settings(h, file)) {
		puts("err: no memory for the echo canceller");
		apm_free(h->apm);
		free(h);
		return 0;
	}
	return h;
}

#if SHARED
static struct aec *shared;
/* held while the shared instance is used: microphones with a thread each may have it */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
#define LOCK() pthread_mutex_lock(&lock)
#define UNLOCK() pthread_mutex_unlock(&lock)
#else
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
#endif

void *audio_process_aec_create(int rate, const char *profile)
{
	const char *file = PATH_ARGUMENT ? profile : PROFILE;
	struct aec *h;

	LOCK();
#if SHARED
	if ((h = shared)) {
		puts("AEC init again");
		h->users++;
	} else {
		h = shared = start(rate, file);
	}
#else
	h = start(rate, file);
#endif
#if PATH_ARGUMENT
	if (h) open_records(h, file);
#endif
	UNLOCK();
	return h;
}

static void scale(int16_t *to, const int16_t *from, int n, float gain)
{
	for (int i = 0; i < n; i++) to[i] = (int16_t)(int)((float)from[i] * gain);
}

static int process(void *handle, struct aec_io *io)
{
	struct aec *h = handle;
	int n, r;

	if (!h || h->magic != MAGIC) {
		printf("err aec handle error %p\n", handle);
		return -1;
	}
	record(h->rec_far, io->ref, io->len);
	record(h->rec_near, io->in, io->len);
	n = h->rate / 100;
	for (int at = 0; n > 0 && at + n <= io->len / 2; at += n) {
		/* with more samples the rate is not supported, and apm_far() does not read them */
		if (n <= APM_FRAME_MAX) scale(h->far, io->ref + at, n, h->far_gain);
		if ((r = apm_far(h->apm, h->far)) < 0) printf("ProcessReverseStream error : %d---\n", r);
		scale(io->in + at, io->in + at, n, h->near_gain);
		apm_delay(h->apm, h->delay_ms);
		if ((r = apm_near(h->apm, io->in + at)) < 0) printf("ProcessStream() error : %d\n", r);
	}
	record(h->rec_filter, io->out, io->len);
	return 0;
}

int audio_process_aec_process(void *handle, struct aec_io *io)
{
	int r;

	LOCK();
	r = process(handle, io);
	UNLOCK();
	return r;
}

static int release(void *handle)
{
	struct aec *h = handle;

	if (!h || h->magic != MAGIC) {
		printf("err aec handle free error %p\n", handle);
		return -1;
	}
	if (--h->users) return 0;
#if SHARED
	shared = 0;
#endif
	h->magic = 0;
	apm_free(h->apm);
	close_record(h->rec_far);
	close_record(h->rec_near);
	close_record(h->rec_filter);
	free(h);
	return 0;
}

int audio_process_aec_free(void *handle)
{
	int r;

	LOCK();
	r = release(handle);
	UNLOCK();
	return r;
}
