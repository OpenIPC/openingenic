/* SPDX-License-Identifier: MIT */
/* ITU-T Recommendation G.711, tables 1 (A-law) and 2 (mu-law). */
#include "chip.h"
#include "codec.h"

static int bits(unsigned x)
{
	return x ? 32 - __builtin_clz(x) : 0;
}

/*
 * A segment has 16 steps, the next one steps twice as wide. The first two
 * segments of the A-law have equal steps. Even bits are inverted on the line.
 */
static uint8_t alaw(int x)
{
	/* fix: T30 had the limits of the negative steps 8 too high, -7...-1 came out as -248 */
	int m = (x < 0 ? ~x : x) >> 4;
	int shift = bits(m >> 5);

	return ((shift << 4) + (m >> shift)) ^ (x < 0 ? 0x55 : 0xd5);
}

static int16_t from_alaw(uint8_t c)
{
	int m = (c ^ 0x55) & 0x7f;
	int shift = m < 32 ? 0 : (m >> 4) - 1;
	int x = (2*(m - (shift << 4)) + 1) << (shift + 3);

	return c & 0x80 ? x : -x;
}

/* With 33 added all segments of the mu-law start at a power of two. */
static uint8_t ulaw(int x)
{
#ifdef CHIP_T30
	int m = (33*4 + (x < 0 ? -x : x)) >> 2, shift;
#else
	int m = x >> 2, shift;

	m = 33 + (m < 0 ? -m : m);
#endif
	if (m > 8191) m = 8191;
	shift = bits(m >> 6);
	return ~((shift << 4) + (m >> (shift + 1)) - 16 + (x < 0 ? 0x80 : 0));
}

static int16_t from_ulaw(uint8_t c)
{
	int m = ~c & 0x7f;
	int x = 4*(((2*(m & 15) + 33) << (m >> 4)) - 33);

	return c & 0x80 ? x : -x;
}

int g711a_encode(uint8_t *out, const int16_t *in, int samples)
{
	int i;
	for (i = 0; i < samples; i++) out[i] = alaw(in[i]);
	return samples;
}

int g711u_encode(uint8_t *out, const int16_t *in, int samples)
{
	int i;
	for (i = 0; i < samples; i++) out[i] = ulaw(in[i]);
	return samples;
}

int g711a_decode(int16_t *out, const uint8_t *in, int bytes)
{
	int i;
	for (i = 0; i < bytes; i++) out[i] = from_alaw(in[i]);
	return 2*i;
}

int g711u_decode(int16_t *out, const uint8_t *in, int bytes)
{
	int i;
	for (i = 0; i < bytes; i++) out[i] = from_ulaw(in[i]);
	return 2*i;
}
