/*
 * Fixed point maths of the ISP firmware.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

/* 2^(i/32), Q30 */
const u32 _pow2_lut[33] = {
	0x40000000, 0x4166c34c, 0x42d561b4, 0x444c0740, 0x45cae0f2, 0x47521cc6,
	0x48e1e9ba, 0x4a7a77d4, 0x4c1bf829, 0x4dc69cdd, 0x4f7a9930, 0x51382182,
	0x52ff6b55, 0x54d0ad5a, 0x56ac1f75, 0x5891fac1, 0x5a82799a, 0x5c7dd7a4,
	0x5e8451d0, 0x60962665, 0x62b39509, 0x64dcdec3, 0x6712460b, 0x69540ec9,
	0x6ba27e65, 0x6dfddbcc, 0x70666f76, 0x72dc8374, 0x75606374, 0x77f25cce,
	0x7a92be8b, 0x7d41d96e, 0x80000000,
};

/* The position of the highest bit that is set; 0 for 0. */
uint8_t leading_one_position(const uint32_t in)
{
	return in ? fls(in) - 1 : 0;
}

/*
 * log2(val) with out_precision binary places, then shift_out more places taken
 * from the remaining mantissa (which is linear, not log).
 */
uint32_t log2_int_to_fixed(const uint32_t val, const uint8_t out_precision, const uint8_t shift_out)
{
	uint32_t mantissa, places = 0;
	int pos, i;

	if (!val)
		return 0;

	/* 1.0 <= mantissa < 2.0, Q15; every squaring gives a place */
	pos = leading_one_position(val);
	mantissa = pos <= 15 ? val << (15 - pos) : val >> (pos - 15);
	for (i = 0; i < out_precision; i++) {
		mantissa *= mantissa;
		places <<= 1;
		if (mantissa & 0x80000000) {
			places |= 1;
			mantissa >>= 16;
		} else {
			mantissa >>= 15;
		}
	}
	return ((pos << out_precision) + places) << shift_out |
		(mantissa & 0x7fff) >> (15 - shift_out);
}

uint32_t math_log2(const uint32_t val, const uint8_t out_precision, const uint8_t shift_out)
{
	return log2_int_to_fixed(val, out_precision, shift_out);
}

/* log2 of val / 2^in_fix_point; negative below 1.0 */
uint32_t log2_fixed_to_fixed(const uint32_t val, const int in_fix_point, const uint8_t out_fix_point)
{
	return log2_int_to_fixed(val, out_fix_point, 0) - (in_fix_point << out_fix_point);
}

/* 2^val; val has shift_in binary places, the result shift_out */
uint32_t math_exp2(uint32_t val, const unsigned char shift_in, const unsigned char shift_out)
{
	uint32_t whole = val >> shift_in;
	uint32_t frac = val & ((1u << shift_in) - 1);
	/* negative for a result that does not fit: the processor takes the
	 * lowest five bits, and callers may depend on what comes out */
	int shift = (30 - whole - shift_out) & 31;
	uint32_t low, high, rest;
	const u32 *entry;

	if (shift_in <= 5)
		return _pow2_lut[frac << (5 - shift_in)] >> shift;

	entry = &_pow2_lut[frac >> (shift_in - 5)];
	low = entry[0];
	high = entry[1];
	rest = frac & ((1u << (shift_in - 5)) - 1);
	low += (uint64_t)(high - low) * rest >> (shift_in - 5);
	return low >> shift;
}

uint16_t sqrt32(uint32_t arg)
{
	uint32_t root = 0, bit;

	for (bit = 0x8000; bit; bit >>= 1)
		if ((root + bit) * (root + bit) <= arg)
			root += bit;
	return root;
}

uint8_t sqrt16(uint16_t arg)
{
	uint32_t root = 0, bit;

	for (bit = 0x80; bit; bit >>= 1)
		if ((root + bit) * (root + bit) <= arg)
			root += bit;
	return root;
}

/* log2, Q4, between the powers of two linear; 0 for 0 and 1 */
uint8_t log16(uint16_t arg)
{
	uint8_t res = 0;
	int i;

	for (i = 0; i < 16 && 1 << i < arg; i++)
		res = (i - 1) * 16 + (arg << 4 >> i);
	return res;
}

/* x1, the first factor's binary places, is not used: the result has those. */
uint32_t multiplication_fixed_to_fixed(uint32_t a, uint32_t b, const int x1, const int x2)
{
	return (uint64_t)a * b >> x2;
}

/* The slope through two points; x1 when there is none. */
int32_t solving_lin_equation_a(int32_t y1, int32_t y2, int32_t x1, int32_t x2, int16_t a_fraction_size)
{
	if (x1 == x2)
		return x1;
	return ((y1 - y2) << a_fraction_size) / (x1 - x2);
}

/* and where that line meets the y axis */
int32_t solving_lin_equation_b(int32_t y1, int32_t a, int32_t x1, int16_t a_fraction_size)
{
	return (y1 << a_fraction_size) - a * x1;
}

/* about (1 + x)^0.45, or so its name says: 1 + x / 4 - x / 16 */
int32_t solving_nth_root_045(int32_t x, const int16_t fraction_size)
{
	x <<= fraction_size;
	return (1 << fraction_size) + (x >> 2) - (x >> 4);
}

/* a / b; only a's shift when b is 0 */
uint32_t div_fixed(uint32_t a, uint32_t b, int16_t a_fraction_size)
{
	if (!b)
		return a << a_fraction_size;
	return div64_u64((uint64_t)a << a_fraction_size, b);
}

/* the bytes of a line in memory: a multiple of 128 */
uint16_t line_offset(uint16_t line_len, uint8_t bytes_per_pixel)
{
	return ALIGN(line_len * bytes_per_pixel, 128);
}

/* ------------------------------ sine, cosine ---------------------------- */

#define HALF_PI		(PI / 2)
#define TWO_PI		(2 * PI)
#define COS_STEP	71
#define COS_LAST	(HALF_PI / COS_STEP)	/* 90 */

/*
 * cos(i * COS_STEP), i.e. of i degrees, Q14.  The last entry was missing in the
 * table, but was read.
 */
const int16_t cos_table[COS_LAST + 1] = {
	16384, 16381, 16374, 16361, 16344, 16321, 16294, 16261, 16224, 16182,
	16135, 16082, 16025, 15964, 15897, 15825, 15749, 15668, 15582, 15491,
	15395, 15295, 15190, 15081, 14967, 14848, 14725, 14598, 14466, 14329,
	14188, 14043, 13894, 13740, 13582, 13420, 13254, 13084, 12910, 12732,
	12550, 12365, 12175, 11982, 11785, 11585, 11381, 11173, 10963, 10748,
	10531, 10310, 10086,  9860,  9630,  9397,  9161,  8923,  8682,  8438,
	 8191,  7943,  7691,  7438,  7182,  6924,  6663,  6401,  6137,  5871,
	 5603,  5334,  5062,  4790,  4516,  4240,  3963,  3685,  3406,  3126,
	 2845,  2563,  2280,  1996,  1712,  1427,  1142,   857,   571,   285,
	    0,
};

/* Q12 radians, less than one turn; from 65536 turns on it is not enough */
static uint32_t reduce_angle(uint32_t theta)
{
	uint16_t turns = theta / TWO_PI;

	return theta - turns * TWO_PI;
}

int16_t apical_cosine(uint32_t theta)
{
	theta = reduce_angle(theta);
	if (theta < HALF_PI)
		return cos_table[theta / COS_STEP];
	if (theta < PI)
		return -cos_table[COS_LAST - (theta - HALF_PI) / COS_STEP];
	if (theta < PI + HALF_PI)
		return -cos_table[(theta - PI) / COS_STEP];
	if (theta < TWO_PI)
		return cos_table[COS_LAST - (theta - PI - HALF_PI) / COS_STEP];
	return 0;
}

int16_t apical_sine(uint32_t theta)
{
	theta = reduce_angle(theta);
	if (theta < HALF_PI)
		return cos_table[COS_LAST - theta / COS_STEP];
	if (theta < PI)
		return cos_table[(theta - HALF_PI) / COS_STEP];
	if (theta < PI + HALF_PI)
		return -cos_table[COS_LAST - (theta - PI) / COS_STEP];
	if (theta < TWO_PI)
		return -cos_table[(theta - PI - HALF_PI) / COS_STEP];
	return 0;
}
