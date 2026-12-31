/* SPDX-License-Identifier: MIT */
/* Rate control of the Helix H.264 encoder: what T21, T23 and T30 have in common. */
#ifndef RC_COMMON_H
#define RC_COMMON_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>

static inline int clamp(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* Products and sums of rate and time wrap round for very high rates. */
static inline int wmul(int a, int b)
{
	return (int)((uint32_t)a * (uint32_t)b);
}

static inline int wadd(int a, int b)
{
	return (int)((uint32_t)a + (uint32_t)b);
}

static inline int wsub(int a, int b)
{
	return (int)((uint32_t)a - (uint32_t)b);
}

/*
 * QP steps that turn "have" bits into "want", if 6 steps halve them.  Counted
 * in whole sixes from QP 4; 0 where the end of the range is reached.
 */
static inline int rc_qp_step(int qp, int have, int want)
{
	float ratio = have > 1 ? (float)want / (float)have : want < 1 ? want : 1.0f;
	int six = (qp - 4) / 6, q;

	if (ratio < 1.0f) {
		for (q = 51; q >= qp; q--)
			if (ratio < ldexp(1, six - (q - 4) / 6))
				return q - qp;
	} else {
		for (q = qp; q >= 0; q--)
			if (ratio < ldexp(1, six - (q - 4) / 6))
				return q - qp;
	}
	return 0;
}

/* Is this much or little rate for the size of the picture? */
static inline int rc_rate_class(uint32_t pixels, uint32_t fps_num, uint32_t fps_den, uint32_t rate)
{
	static const struct { uint32_t pixels, low, high; } tab[] = {	/* bits per second at 25 fps */
		{ 1920 * 1080, 2000000, 2000000 },
		{ 1280 * 720, 800000, 4000000 },
		{ 640 * 360, 400000, 1000000 },
	};

	for (unsigned i = 0; i < 3; i++) {
		if (pixels < tab[i].pixels)
			continue;
		if (fps_num * tab[i].low / fps_den / 25 >= rate)
			return 0;
		return fps_num * tab[i].high / fps_den / 25 < rate ? 2 : 1;
	}
	return 0;
}

/* QP offsets by the texture of a macroblock: how much of the picture is plain, then which half, then the QP */
static const int8_t rc_texture_tab[4][2][4][7] = {
	{ { { -5, -3, -2, 0, 0, 1, 2 }, { -5, -3, -2, 0, 0, 1, 2 }, { -5, -3, -1, 0, 1, 1, 2 }, { -4, -3, -1, 0, 0, 1, 2 } },
	  { { -5, -3, -2, 0, 0, 1, 2 }, { -5, -2, -1, 0, 0, 1, 2 }, { -5, -2, -1, 0, 1, 2, 2 }, { -5, -2, -1, 0, 0, 1, 2 } } },
	{ { { -6, -4, -2, 0, 1, 2, 3 }, { -6, -4, -2, 0, 1, 2, 3 }, { -6, -4, -2, 0, 1, 2, 3 }, { -6, -4, -2, 0, 1, 2, 3 } },
	  { { -6, -5, -2, 0, 1, 2, 3 }, { -6, -4, -1, 0, 1, 2, 3 }, { -6, -4, -1, 0, 1, 2, 3 }, { -6, -4, -1, 0, 1, 2, 3 } } },
	{ { { -7, -5, -3, 0, 0, 3, 4 }, { -7, -5, -3, 0, 1, 2, 3 }, { -7, -5, -3, 0, 2, 3, 4 }, { -7, -5, -3, 0, 2, 3, 3 } },
	  { { -7, -4, -3, 0, 1, 3, 3 }, { -7, -4, -2, 0, 1, 3, 3 }, { -7, -4, -2, 0, 1, 3, 4 }, { -7, -4, -2, 0, 1, 3, 4 } } },
	{ { { -8, -5, -3, 0, 2, 3, 4 }, { -8, -5, -3, 0, 2, 3, 4 }, { -8, -5, -3, 0, 2, 3, 4 }, { -8, -5, -3, 0, 2, 3, 4 } },
	  { { -8, -5, -2, 0, 2, 4, 5 }, { -8, -5, -2, 0, 2, 4, 5 }, { -8, -5, -2, 1, 2, 4, 5 }, { -8, -5, -2, 1, 2, 3, 5 } } },
};

/* The offsets for this picture from macroblocks by texture in the last one, or NULL. */
static inline const int8_t *rc_texture_offset(int qp, int mbs, uint32_t n_plain, uint32_t n_middle, uint32_t n_rich)
{
	static const struct { float plain, much, both; } band[4] = {
		{ 12, 80, 40 }, { 22, 70, 35 }, { 52, 40, 20 }, { 82, 16, 7 },
	};
	float plain = (float)n_plain * 100.0f / (float)mbs;
	float middle = (float)n_middle * 100.0f / (float)mbs;
	float rich = (float)n_rich * 100.0f / (float)mbs;
	int b = 3, half;

	if (!(plain >= 12 && plain < 92) || qp < 20)
		return NULL;
	while (plain < band[b].plain)
		b--;
	/*
	 * When one of them prevails, the original reads its number behind the end
	 * of a table on the stack.
	 */
	half = rich > band[b].much || middle > band[b].much ||
	       (rich > band[b].both && middle > band[b].both) ? 0 : 3;
	return rc_texture_tab[b][qp < (b == 3 ? 33 : 36)][half];
}

#endif /* RC_COMMON_H */
