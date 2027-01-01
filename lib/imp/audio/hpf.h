/* SPDX-License-Identifier: MIT */
#ifndef HPF_H
#define HPF_H

#include <stdint.h>

/* State of audio_process_hpf_*: the layout belongs to libaudioProcess.so. */
struct hpf {
	int16_t y[4], x[2];
	const int16_t *coef;		/* b0 b1 b2 -a1 -a2, unit 1/4096 */
};

int Hpf_Version(char *buf, char size);
/* Butterworth high-pass of second order for the given cutoff. */
void Hpf_gen_filter_coefficients(int16_t *coef, int rate, int cutoff);

typedef int hpf_create_fn(int16_t *x, int16_t *y, int, int, int, int);
typedef int hpf_process_fn(struct hpf *, int16_t *buf, int samples);

/* cutoff 0 means the default; own is room for the calculated coefficients. */
int hpf_setup(struct hpf *h, hpf_create_fn *create, int rate, int cutoff, int16_t own[5]);
int hpf_filter(struct hpf *h, hpf_process_fn *process, void *buf, int len, const char *who);

#endif
