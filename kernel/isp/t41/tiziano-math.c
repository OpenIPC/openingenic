/*
 * Fixed-point arithmetic of the ISP firmware.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <txx-funcs.h>

#include "tiziano-math.h"

/* 2^(i / 32) with 30 fraction bits */
static const unsigned int __pow2_lut[33] = {
	1073741824, 1097253708, 1121280436, 1145833280, 1170923762, 1196563654, 1222764986, 1249540052,
	1276901417, 1304861917, 1333434672, 1362633090, 1392470869, 1422962010, 1454120821, 1485961921,
	1518500250, 1551751076, 1585730000, 1620452965, 1655936265, 1692196547, 1729250827, 1767116489,
	1805811301, 1845353420, 1885761398, 1927054196, 1969251188, 2012372174, 2056437387, 2101467502,
	2147483648U,
};

uint32_t tisp_math_exp2(uint32_t val, const unsigned char shift_in, const unsigned char shift_out)
{
	unsigned int fract_part = val & ((1 << shift_in) - 1);
	unsigned int int_part = val >> shift_in;
	unsigned int index, fract, a, b;

	if (shift_in <= 5)
		return __pow2_lut[fract_part << (5 - shift_in)] >> (30 - shift_out - int_part);

	index = fract_part >> (shift_in - 5);
	fract = fract_part & ((1 << (shift_in - 5)) - 1);
	a = __pow2_lut[index];
	b = __pow2_lut[index + 1];
	a += ((uint64_t)(b - a) * fract) >> (shift_in - 5);
	return a >> (30 - shift_out - int_part);
}
EXPORT_SYMBOL(tisp_math_exp2);

uint64_t fix_point_add(int point, uint64_t a, uint64_t b)
{
	return a + b;
}

uint64_t fix_point_sub(int point, uint64_t a, uint64_t b)
{
	if (a < b)
		ISP_ERROR("error: do not support negative number\n");
	return a - b;
}

uint64_t fix_point_mult2(int point, uint64_t a, uint64_t b)
{
	uint64_t mask = point ? ~0ULL >> (64 - point) : 0;
	uint64_t ai = a >> point, af = a & mask;
	uint64_t bi = b >> point, bf = b & mask;

	return ((ai * bi) << point) + ai * bf + af * bi + ((af * bf) >> point);
}

uint64_t fix_point_mult3(int point, uint64_t a, uint64_t b, uint64_t c)
{
	return fix_point_mult2(point, fix_point_mult2(point, a, b), c);
}

uint64_t fix_point_add_64(int point, uint64_t a, uint64_t b)
{
	return a + b;
}

uint64_t fix_point_sub_64(int point, uint64_t a, uint64_t b)
{
	if (a < b)
		ISP_ERROR("error: do not support negative number\n");
	return a - b;
}

uint64_t fix_point_mult2_64(int point, uint64_t a, uint64_t b)
{
	uint64_t mask = ~0ULL >> (64 - point);
	uint64_t ai = a >> point, af = a & mask;
	uint64_t bi = b >> point, bf = b & mask;

	return ((ai * bi) << point) + ai * bf + af * bi + ((af * bf) >> point);
}

uint64_t fix_point_mult3_64(int point, uint64_t a, uint64_t b, uint64_t c)
{
	return fix_point_mult2_64(point, fix_point_mult2_64(point, a, b), c);
}

/* long division: the integer part, then one fraction bit after the other */
uint64_t fix_point_div(int point, uint64_t a, uint64_t b)
{
	uint64_t quot = div64_u64(a, b);
	uint64_t rem = a - quot * b;
	uint64_t fract = 0;
	int i;

	for (i = 0; i != point; i++) {
		rem <<= 1;
		fract <<= 1;
		if (rem > b) {
			fract |= 1;
			rem -= b;
		} else if (rem == b) {
			fract = (fract | 1) << (point - 1 - i);
			break;
		}
	}
	return (quot << point) | fract;
}

uint64_t fix_point_div_64(int point, uint64_t a, uint64_t b)
{
	return fix_point_div(point, a, b);
}

uint32_t fix_point_add_32(int point, uint32_t a, uint32_t b)
{
	return a + b;
}

uint32_t fix_point_sub_32(int point, uint32_t a, uint32_t b)
{
	if (a < b)
		ISP_ERROR("error: do not support negative number\n");
	return a - b;
}

uint32_t fix_point_mult2_32(int point, uint32_t a, uint32_t b)
{
	uint32_t mask = 0xffffffff >> (32 - point);
	uint32_t ai = a >> point, af = a & mask;
	uint32_t bi = b >> point, bf = b & mask;

	return ((ai * bi) << point) + ai * bf + af * bi + ((af * bf) >> point);
}

uint32_t fix_point_mult3_32(int point, uint32_t a, uint32_t b, uint32_t c)
{
	return fix_point_mult2_32(point, fix_point_mult2_32(point, a, b), c);
}

uint32_t fix_point_div_32(int point, uint32_t a, uint32_t b)
{
	uint32_t quot = a / b;
	uint32_t rem = a - quot * b;
	uint32_t fract = 0;
	int i;

	for (i = 0; i != point; i++) {
		rem <<= 1;
		fract <<= 1;
		if (rem > b) {
			fract |= 1;
			rem -= b;
		} else if (rem == b) {
			fract = (fract | 1) << (point - 1 - i);
			break;
		}
	}
	return ((uint64_t)quot << point) | fract;
}
EXPORT_SYMBOL(fix_point_div_32);

/*
 * Meant to interpolate between (x0, y0) and (x1, y1), but the firmware never
 * did: x is not used, and two different values of y always give 0.
 */
uint32_t fix_point_intp(uint32_t point, uint32_t x0, uint32_t x1,
			uint32_t y0, uint32_t y1, uint32_t x)
{
	if (x0 > x1)
		ISP_ERROR("%s,%d: error\n", __func__, __LINE__);
	if (y0 == y1)
		return y0;
	if (x0 == x1)
		ISP_ERROR("%s,%d: error\n", __func__, __LINE__);
	return 0;
}

uint32_t table_intp(uint32_t point, const struct table_point *table,
		    uint32_t num, uint32_t x)
{
	uint8_t i;

	if (x <= table[0].x)
		return table[0].y;
	for (i = 1; i < num; i++)
		if (x <= table[i].x)
			return fix_point_intp(point, table[i - 1].x, table[i].x,
					      table[i - 1].y, table[i].y, x);
	return table[num - 1].y;
}

/* |b - a| * fraction / 65536, rounded to the nearest */
static inline int intp_diff(int a, int b, int fraction)
{
	int diff = (b > a ? b - a : a - b) * fraction;

	return (diff >> 16) + ((diff & 0x8000) >> 15);
}

int tisp_simple_intp(unsigned int index, int fraction, const int *table)
{
	int a, b, diff;

	if (index >= TISP_INTP_NUM - 1)
		return table[TISP_INTP_NUM - 1];

	a = table[index];
	b = table[index + 1];
	if (a == b)
		return b;
	diff = intp_diff(a, b, fraction);
	return b > a ? a + diff : a - diff;
}

uint8_t tisp_simple_intp_int8(unsigned int index, int fraction, const uint8_t *table)
{
	uint8_t a, b, diff;

	if (index >= TISP_INTP_NUM - 1)
		return table[TISP_INTP_NUM - 1];

	a = table[index];
	b = table[index + 1];
	if (a == b)
		return b;
	diff = intp_diff(a, b, fraction);
	return b > a ? a + diff : a - diff;
}

uint16_t tisp_simple_intp_int16(unsigned int index, int fraction, const uint16_t *table)
{
	uint16_t a, b, diff;

	if (index >= TISP_INTP_NUM - 1)
		return table[TISP_INTP_NUM - 1];

	a = table[index];
	b = table[index + 1];
	if (a == b)
		return b;
	diff = intp_diff(a, b, fraction);
	return b > a ? a + diff : a - diff;
}

static int leading_one_position(uint32_t val)
{
	int pos = 0;

	if (val >= 1 << 16) { val >>= 16; pos += 16; }
	if (val >= 1 << 8)  { val >>= 8;  pos += 8; }
	if (val >= 1 << 4)  { val >>= 4;  pos += 4; }
	if (val >= 1 << 2)  { val >>= 2;  pos += 2; }
	if (val >= 1 << 1)  { pos += 1; }
	return pos;
}

uint32_t tisp_log2_int_to_fixed(const uint32_t val, const uint8_t out_precision, const uint8_t shift_out)
{
	uint32_t result = 0;
	uint32_t a;
	int i, pos;

	if (!val)
		return 0;

	/* the integral part, then a bit of the fraction with each squaring */
	pos = leading_one_position(val);
	a = pos <= 15 ? val << (15 - pos) : val >> (pos - 15);
	for (i = 0; i < out_precision; i++) {
		a *= a;
		result <<= 1;
		if (a & (1U << 31)) {
			result++;
			a >>= 16;
		} else {
			a >>= 15;
		}
	}
	return (((pos << out_precision) + result) << shift_out) | ((a & 0x7fff) >> (15 - shift_out));
}

uint32_t tisp_log2_fixed_to_fixed(const uint32_t val, const int in_fix_point, const uint8_t out_fix_point)
{
	return tisp_log2_int_to_fixed(val, out_fix_point, 0) - (in_fix_point << out_fix_point);
}
EXPORT_SYMBOL(tisp_log2_fixed_to_fixed);

uint32_t tisp_log2_int_to_fixed_64(uint64_t val, uint8_t out_precision, uint8_t shift_out)
{
	uint64_t result = 0;
	uint64_t a;
	int i, pos;

	if (!val)
		return 0;

	pos = val >> 32 ? 32 + leading_one_position(val >> 32) : leading_one_position(val);
	a = pos <= 15 ? val << (15 - pos) : val >> (pos - 15);
	for (i = 0; i < out_precision; i++) {
		a *= a;
		result <<= 1;
		if (a & ~0x7fffffffULL) {
			result++;
			a >>= 16;
		} else {
			a >>= 15;
		}
	}
	return (((pos << out_precision) + result) << shift_out) | ((a & 0x7fff) >> (15 - shift_out));
}

int32_t tisp_log2_fixed_to_fixed_64(uint64_t val, int32_t in_fix_point, uint8_t out_fix_point)
{
	return tisp_log2_int_to_fixed_64(val, out_fix_point, 0) - (in_fix_point << out_fix_point);
}

s64 tisp_round_int64(s64 value, int bits)
{
	if (bits < 1 || bits > 62)
		return value;
	return (value >> bits) + ((value >> (bits - 1)) & 1);
}

s64 tisp_max(s64 a, s64 b)
{
	return a > b ? a : b;
}

s64 tisp_min(s64 a, s64 b)
{
	return a < b ? a : b;
}

u32 tisp_ratio(u8 ratio, u32 v, u32 limit)
{
	if (ratio == 128)
		return v;
	if (ratio < 128)
		return ratio * v >> 7;
	return ((ratio - 128) * (limit - v) >> 7) + v;
}
