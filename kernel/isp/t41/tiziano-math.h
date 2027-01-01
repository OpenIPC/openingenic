/*
 * T41 ISP driver
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_MATH_H__
#define __TIZIANO_MATH_H__

#include <linux/types.h>

/*
 * Fixed-point arithmetic of the ISP firmware.  "point" is the number of
 * fraction bits, the same in all operands and in the result.
 */
uint64_t fix_point_add(int point, uint64_t a, uint64_t b);
uint64_t fix_point_sub(int point, uint64_t a, uint64_t b);
uint64_t fix_point_mult2(int point, uint64_t a, uint64_t b);
uint64_t fix_point_mult3(int point, uint64_t a, uint64_t b, uint64_t c);
uint64_t fix_point_div(int point, uint64_t a, uint64_t b);

uint64_t fix_point_add_64(int point, uint64_t a, uint64_t b);
uint64_t fix_point_sub_64(int point, uint64_t a, uint64_t b);
uint64_t fix_point_mult2_64(int point, uint64_t a, uint64_t b);
uint64_t fix_point_mult3_64(int point, uint64_t a, uint64_t b, uint64_t c);
uint64_t fix_point_div_64(int point, uint64_t a, uint64_t b);

uint32_t fix_point_add_32(int point, uint32_t a, uint32_t b);
uint32_t fix_point_sub_32(int point, uint32_t a, uint32_t b);
uint32_t fix_point_mult2_32(int point, uint32_t a, uint32_t b);
uint32_t fix_point_mult3_32(int point, uint32_t a, uint32_t b, uint32_t c);
uint32_t fix_point_div_32(int point, uint32_t a, uint32_t b);

struct table_point {
	uint32_t y;
	uint32_t x;
};
uint32_t fix_point_intp(uint32_t point, uint32_t x0, uint32_t x1,
			uint32_t y0, uint32_t y1, uint32_t x);
uint32_t table_intp(uint32_t point, const struct table_point *table,
		    uint32_t num, uint32_t x);

/* y = table[index] + (table[index + 1] - table[index]) * fraction / 65536 */
#define TISP_INTP_NUM	11	/* entries of the tables */
int tisp_simple_intp(unsigned int index, int fraction, const int *table);
uint8_t tisp_simple_intp_int8(unsigned int index, int fraction, const uint8_t *table);
uint16_t tisp_simple_intp_int16(unsigned int index, int fraction, const uint16_t *table);

/* 2^val, val with shift_in and the result with shift_out fraction bits */
uint32_t tisp_math_exp2(uint32_t val, const unsigned char shift_in, const unsigned char shift_out);

/* log2(val) with out_precision + shift_out fraction bits; 0 for 0 */
uint32_t tisp_log2_int_to_fixed(const uint32_t val, const uint8_t out_precision, const uint8_t shift_out);
uint32_t tisp_log2_int_to_fixed_64(uint64_t val, uint8_t out_precision, uint8_t shift_out);
/* the same for a val with in_fix_point fraction bits */
uint32_t tisp_log2_fixed_to_fixed(const uint32_t val, const int in_fix_point, const uint8_t out_fix_point);
int32_t tisp_log2_fixed_to_fixed_64(uint64_t val, int32_t in_fix_point, uint8_t out_fix_point);

/* value / 2^bits, rounded to the nearest one; bits is 1..62, or value stays */
s64 tisp_round_int64(s64 value, int bits);
s64 tisp_max(s64 a, s64 b);
s64 tisp_min(s64 a, s64 b);

/* a tuned value v by the user's strength: 128 is as tuned, 0 is 0, 255 about limit */
u32 tisp_ratio(u8 ratio, u32 v, u32 limit);

#endif /* __TIZIANO_MATH_H__ */
