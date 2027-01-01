/* SPDX-License-Identifier: MIT
 * Loops over bytes for motion detection, in MXU2 or MXU3 if there is one.  n is
 * a multiple of VEC; no alignment is needed, except by v_sum(): c on 4 bytes. */
#ifndef VEC_H
#define VEC_H
#include <stdint.h>
#include <stdlib.h>
#include "mxu3.h"
#include "mxu2.h"

#ifdef VEC_MXU3
#define VEC 64
#else
#define VEC 16
#endif
#define ROUND(n) (((n)+VEC-1) & -VEC)

#ifndef V_ADDED
#define V_ADDED 2	/* pixels in one value of v_min3_add() */
#endif

#if !defined(MXU2) && !defined(VEC_MXU3)
/* d[i] = s[2*i] */
static inline void v_even(uint8_t *d, const uint8_t *s, int n)
{
	int i;
	for (i=0; i<n; i++) d[i] = s[2*i];
}

/* d[i] = |a[i]-b[i]| > t */
static inline void v_differ(uint8_t *d, const uint8_t *a, const uint8_t *b, int n, int t)
{
	int i;
	for (i=0; i<n; i++) d[i] = abs(a[i]-b[i]) > t;
}

/* d[i] = |a[i]-b[i]|, or 0 below t */
static inline void v_far(uint8_t *d, const uint8_t *a, const uint8_t *b, int n, int t)
{
	int i, k;
	for (i=0; i<n; i++) k = abs(a[i]-b[i]), d[i] = k < t ? 0 : k;
}

static inline int v_least(int a, int b, int c)
{
	if (b < a) a = b;
	return c < a ? c : a;
}

/* d[i] = smallest of p[i], q[i], r[i] */
static inline void v_min3(uint8_t *d, const uint8_t *p, const uint8_t *q, const uint8_t *r, int n)
{
	int i;
	for (i=0; i<n; i++) d[i] = v_least(p[i], q[i], r[i]);
}

/* the same, and the sum of each two added to a value of d */
static inline void v_min3_add(uint16_t *d, const uint8_t *p, const uint8_t *q, const uint8_t *r, int n)
{
	int i;
	for (i=0; i<n; i++) d[i/2] += v_least(p[i], q[i], r[i]);
}

/* sum[k+1] = sum[k] + the 16 bytes, 0 or 1, at c+16*k */
static inline void v_sum(int *sum, const uint8_t *c, int n)
{
	int i, k = *sum;
	for (i=0; i<n; i++) {
		k += c[i];
		if (i%16 == 15) *++sum = k;
	}
}
#endif
#endif
