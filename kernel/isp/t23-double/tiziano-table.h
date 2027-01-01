/*
 * Tables that describe a filter module's tuning parameters.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_TABLE_H__
#define __TIZIANO_TABLE_H__

#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/types.h>

/* gain_old before the first refresh */
#define TIZ_GAIN_NONE	0xffffffff
/* gains are 16.16 fixed point: log2 of the gain in the upper half */
#define TIZ_GAIN_1X	0x10000
/* added to the last gain when the parameters change under it */
#define TIZ_GAIN_STEP	0x200

/* the strength knobs: 128 leaves the tuned values as they are */
#define TIZ_RATIO_UNITY	128

/* entries of a table over the gain, one per doubling */
#define TIZ_GAIN_POINTS	9

/*
 * Every table exists once per sensor: u32 x[TISP_SENSORS] or x[TISP_SENSORS][n].
 * The descriptions below point to the first sensor's; vi, the sensor's index,
 * selects the one to use.
 */

/* one tuning parameter */
struct tiz_param {
	void *data;
	u32 size;		/* of one sensor's */
	bool matrix;		/* the user can replace it: see tiz_param_load() */
};

/* one value that follows the gain */
struct tiz_intp {
	u32 (*table)[TIZ_GAIN_POINTS];
	u32 (*wdr_table)[TIZ_GAIN_POINTS];	/* for WDR, if there is one ... */
	u32 **now;		/* ... and which of both is in use */
	u32 *out;		/* the value; NULL: nothing to interpolate */
	u32 ratio_max;		/* limit under tiz_apply_ratio(), 0: not scaled */
};

struct tiz_module {
	u32 offset;		/* of param[0] in struct tisp_tuning; the rest follows it */
	const struct tiz_param *param;
	int param_num;
	const struct tiz_intp *intp;
	int intp_num;
};

#define TIZ_PARAM(p)		{ .data = (p), .size = sizeof((p)[0]) }
#define TIZ_PARAM_MATRIX(p)	{ .data = (p), .size = sizeof((p)[0]), .matrix = true }

#define TIZ_INTP(base)		{ .table = base##_array, .out = base##_intp }
#define TIZ_INTP_WDR(base)	{ .table = base##_array, .wdr_table = base##_wdr_array, \
				  .now = base##_array_now, .out = base##_intp }
#define TIZ_INTP_RATIO(base, max) \
				{ .table = base##_array, .wdr_table = base##_wdr_array, \
				  .now = base##_array_now, .out = base##_intp, \
				  .ratio_max = max }

/* all parameters of a module, in the order of its table and without gaps */
int tiz_param_get(const struct tiz_module *mod, int vi, void *buf, int *size);
void tiz_param_set(const struct tiz_module *mod, int vi, const void *buf);
/* only param[first] to param[end - 1]; returns the rest of buf */
const void *tiz_param_set_range(const struct tiz_module *mod, int vi, int first, int end,
				const void *buf);

/* what to copy from the tuning file's parameters */
#define TIZ_LOAD_FIXED	1	/* all but the matrices */
#define TIZ_LOAD_MATRIX	2
#define TIZ_LOAD_ALL	(TIZ_LOAD_FIXED | TIZ_LOAD_MATRIX)
void tiz_param_load(const struct tiz_module *mod, int vi, int what);
/* param as in the module's table: the array itself, not one sensor's part */
const u32 *tiz_param_tuned(const struct tiz_module *mod, int vi, const void *param);

void tiz_select_wdr(const struct tiz_module *mod, int vi, int wdr);
void tiz_interpolate(const struct tiz_module *mod, int vi, u32 gain);
void tiz_apply_ratio(const struct tiz_module *mod, int vi, u32 ratio, int wdr);

static inline u32 tiz_absdiff(u32 a, u32 b)
{
	return a < b ? b - a : a - b;
}

/* the line through (x0, y0) and (x1, y1) at x; x0 <= x <= x1, x0 < x1 */
u32 tiz_line(u32 x, u32 x0, u32 x1, u32 y0, u32 y1);

/* the 3x3 matrices of ccm and bcsh: signed values and 14-bit register fields */
void tiz_matrix_from_reg(s32 *dst, const u32 *src);
void tiz_matrix_to_reg(u32 *dst, const s32 *src);
void tiz_matrix_blend(s32 *dst, const s32 *m0, const s32 *m1, u32 num, u32 den);

#endif /* __TIZIANO_TABLE_H__ */
