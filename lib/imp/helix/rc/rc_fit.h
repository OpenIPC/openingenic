/* SPDX-License-Identifier: MIT */
/* Least squares for the quadratic model of JVT-G012, y = a * u + b * v, over the last n pictures without those marked out. */
#ifndef RC_FIT_H
#define RC_FIT_H

#include <math.h>
#include <stdint.h>

/* u, v = 1/x, 1/x^2: the bits. "same" tells that all x are equal to the last one, which T30 rounds to an integer. */
static inline void rc_fit_bits(const float *xs, const float *ys, int count, const uint8_t *out, int round_last, float *a, float *b)
{
	double n = 0, s1 = 0, s2 = 0, sy = 0, sxy = 0, det;
	int i, used = 0, varies = 0;
	float last = 0;

	*a = *b = 0;
	for (i = 0; i < count; i++)
		if (!out[i]) {
			used++;
			last = round_last ? (float)(int)xs[i] : xs[i];
		}
	for (i = 0; i < count; i++) {
		float x = xs[i], y = ys[i];

		if (out[i])
			continue;
		varies |= x != last;
		*a += x * y / (float)used;
		n += 1;
		sy += y;
		sxy += x * y;
		s1 += 1.0 / x;
		s2 += 1.0 / (x * x);
	}
	if (!varies)
		return;
	det = n * s2 - s1 * s1;
	if (fabs(det) > 1e-6) {
		*a = (s2 * sxy - s1 * sy) / det;
		*b = (n * sy - s1 * sxy) / det;
	} else {
		*a = sxy / n;
	}
}

/* u, v = x, 1: the cost of a picture from that of the one before */
static inline void rc_fit_cost(const float *xs, const float *ys, int count, const uint8_t *out, int round_last, float *a, float *b)
{
	float n = 0, sx = 0, sxx = 0, sy = 0, sxy = 0, det, last = 0;
	int i, used = 0, varies = 0;

	*a = *b = 0;
	for (i = 0; i < count; i++)
		if (!out[i]) {
			used++;
			last = round_last ? (float)(int)ys[i] : ys[i];
		}
	for (i = 0; i < count; i++) {
		float x = xs[i], y = ys[i];

		if (out[i])
			continue;
		varies |= y != last;
		*a += y / ((float)used * x);
		n += 1;
		sx += x;
		sxx += x * x;
		sy += y;
		sxy += x * y;
	}
	if (!varies)
		return;
	det = n * sxx - sx * sx;
	if (fabs(det) > 1e-6) {
		*b = (sxx * sy - sx * sxy) / det;
		*a = (n * sxy - sx * sy) / det;
	} else {
		*a = sy / sx;
	}
}

#endif
