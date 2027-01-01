/* SPDX-License-Identifier: MIT */
/*
 * Suppression of howling, T23 and T41: tones that stay are looked for in the spectrum, and a notch filter is put on
 * each. The samples are taken as 8 kHz.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "NE10_dsp.h"

enum {
	RATE = 8000, FRAME = 128, BINS = FRAME / 2, STEP = 64,
	HISTORY = 5,		/* frames; a tone must be in more than half of them */
	KEEP = 1000,		/* frames for which it is taken for one afterwards */
	MAX_TONES = BINS / 4 + 1,
	RING = 30,
	MAX_COEFFS = 2 * MAX_TONES + 1
};

/* the constants of the closed library; both are not quite right in the last digits */
#define PI 3.14159265356
#define HALF_POWER 0.707106781188095

struct howling {
	ne10_fft_r2c_cfg_float32_t fft;
	float window[FRAME], power[BINS];
	uint8_t history[HISTORY][BINS];
	int next;
	int ttl[BINS];

	int tones, tone[MAX_TONES];		/* bins */
	int coeffs;
	double b[MAX_COEFFS], a[MAX_COEFFS];
	double x[RING], y[RING];		/* the newest sample is at xi and yi, older ones follow */
	int xi, yi;
};

void *audio_process_hs_create(void)
{
	struct howling *h = calloc(1, sizeof *h);
	float sum = 0;

	if (!h) return 0;
	if (!(h->fft = ne10_fft_alloc_r2c_float32(FRAME))) {
		free(h);
		return 0;
	}
	for (int i = 0; i < FRAME; i++) {
		h->window[i] = (float)(cos((2 * i - (FRAME - 1)) * PI / 127.0) * 0.5 + 0.5);
		sum += h->window[i];
	}
	for (int i = 0; i < FRAME; i++) h->window[i] = h->window[i] * 64.0f / sum;
	h->coeffs = 1;
	h->a[0] = h->b[0] = 1;
	h->xi = h->yi = RING - 1;
	puts("HD_CREATE is over.");
	return h;
}

int audio_process_hs_free(void *handle)
{
	struct howling *h = handle;

	if (h) free(h->fft);
	free(h);
	puts("HD_DESTORY is over.");
	return 0;
}

/* T41's library was built from a source that calculates with float here. */
#ifdef SOC_T41
static float decibel(float v) { return log10f(v) * 10; }
static float decibel_f(float v) { return decibel(v); }
#else
static double decibel(float v) { return log10(v) * 10; }
static float decibel_f(float v) { return (float)decibel(v); }
#endif

/* Power of each bin, and those that stand out from the mean, from a fixed level and from their neighbours. */
static void analyze(struct howling *h, const int16_t *pcm, uint8_t *found)
{
	ne10_fft_cpx_float32_t out[FRAME];
	float in[FRAME], sum = 0;

	for (int i = 0; i < FRAME; i++) in[i] = pcm[i] * h->window[i] / 32768.0f;
	ne10_fft_r2c_1d_float32_c(out, in, h->fft);
	out[0].i = out[BINS].r;		/* as the closed library packs it: bin 0 holds the highest frequency too */
	for (int i = 0; i < BINS; i++) {
		h->power[i] = out[i].r * out[i].r + out[i].i * out[i].i;
		sum += h->power[i];
	}
	memset(found, 0, BINS);
	for (int i = 5; i <= 58; i++) {
		const float *p = h->power + i;
		found[i] = decibel_f(p[0] / (sum / 64.0f)) > 5.0f && decibel_f(p[0]) > 7.0f &&
			decibel(p[0] / p[-2]) > 5.0f && decibel(p[0] / p[-5]) > 5.0f &&
			decibel(p[0] / p[2]) > 5.0f && decibel(p[0] / p[5]) > 5.0f;
	}
}

/* Chooses the tones; of two that are less than 4 bins apart only one stays. */
static int choose(struct howling *h, int *tone)
{
	int n = 0, last = 0;

	for (int i = 0; i < BINS; i++) {
		int found = 0;
		for (int k = 0; k < HISTORY; k++) found += h->history[k][i];
		if (found > HISTORY / 2) h->ttl[i] = h->ttl[i] < 1 ? KEEP : KEEP - 1;
	}
	for (int i = 0; i < BINS; i++) {
		if (h->ttl[i] <= 0) continue;
		if (n && i - last <= 3) {
			/* a new one gives way, unless the other is new as well and weaker */
			if (h->ttl[i] == KEEP && (h->ttl[last] != KEEP - 1 || !(h->power[last] < h->power[i]))) {
				h->ttl[i] = 0;
				continue;
			}
			h->ttl[last] = 0;
			n--;
		}
		tone[n++] = last = i;
		h->ttl[i]--;
	}
	return n;
}

static void multiply(double *p, int n, const double *q)
{
	double r[MAX_COEFFS];

	for (int k = 0; k < n + 2; k++) {
		r[k] = 0;
		for (int j = k > 2 ? k - 2 : 0; j <= k && j < n; j++) r[k] += p[j] * q[k - j];
	}
	memcpy(p, r, (n + 2) * sizeof *p);
}

static void add_notch(struct howling *h, float freq)
{
	const double w = (freq + freq) / (float)RATE;	/* 1 is half the sample rate */
	const double bw = w / 1.2f * PI;
	const double beta = sqrt(1.0 - HALF_POWER * HALF_POWER) / HALF_POWER * tan(bw / 2.0);
	const double gain = 1.0 / (beta + 1.0);
	const double c = cos(w * PI);
	const double b[3] = { gain, c * -2.0 * gain, gain };
	const double a[3] = { 1.0, gain * -2.0 * c, gain + gain - 1.0 };

	multiply(h->b, h->coeffs, b);
	multiply(h->a, h->coeffs, a);
	h->coeffs += 2;
}

static void detect(struct howling *h, const int16_t *pcm)
{
	int tone[MAX_TONES], n;

	analyze(h, pcm, h->history[h->next]);
	h->next = (h->next + 1) % HISTORY;
	n = choose(h, tone);
	if (n && !tone[0]) memmove(tone, tone + 1, --n * sizeof *tone);
	if (n == h->tones && !memcmp(tone, h->tone, n * sizeof *tone)) return;
	h->tones = n;
	memcpy(h->tone, tone, n * sizeof *tone);
	h->coeffs = 1;
	h->a[0] = h->b[0] = 1;
	for (int i = 0; i < n; i++) add_notch(h, (float)tone[i] * RATE / 128.0f);
}

static int16_t filter(struct howling *h, int16_t in)
{
	double b = 0, a = 0, y;
	int k;

	h->xi = h->xi ? h->xi - 1 : RING - 1;
	h->x[h->xi] = in;
	/* with more than 14 tones the ring is too short and is read twice, as in the closed library */
	k = h->xi;
	for (int i = 0; i < h->coeffs; i++) {
		b += h->x[k] * h->b[i];
		if (++k == RING) k = 0;
	}
	k = h->yi;
	for (int i = 1; i < h->coeffs; i++) {
		a += h->y[k] * h->a[i];
		if (++k == RING) k = 0;
	}
	h->yi = h->yi ? h->yi - 1 : RING - 1;
	h->y[h->yi] = y = b - a;
	return y > 32767.0 ? 32767 : y < -32768.0 ? -32768 : (int16_t)(int)y;
}

/* len in bytes */
int audio_process_hs_process(void *handle, const int16_t *in, int16_t *out, int len)
{
	struct howling *h = handle;
	const int n = len / 2;

	if (!h) return -1;
	for (int i = 0; i < n; i++) {
		if (i % STEP == 0 && n - i > FRAME) detect(h, in + i);
		out[i] = filter(h, in[i]);
	}
	return 0;
}
