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

/* entries of a table over the gain, one per doubling */
#define TIZ_GAIN_POINTS	9

/* one tuning parameter; its id is its place in the module's table */
struct tiz_param {
	void *data;
	u32 size;
	bool apply;		/* setting it writes the module's registers */
};

/* one value that follows the gain */
struct tiz_intp {
	u32 *table;		/* TIZ_GAIN_POINTS entries */
	u32 *out;
};

struct tiz_module {
	const char *name;
	int first_id;		/* parameter id of param[0] */
	u32 offset;		/* of param[0] in tparams; the rest follows it */
	const struct tiz_param *param;
	int param_num;
	const struct tiz_intp *intp;
	int intp_num;
};

#define TIZ_PARAM(p)		{ .data = &(p), .size = sizeof(p) }
#define TIZ_PARAM_APPLY(p)	{ .data = &(p), .size = sizeof(p), .apply = true }

#define TIZ_INTP(base)		{ .table = base##_array, .out = &base##_intp }

int tiz_param_get(const struct tiz_module *mod, int id, void *buf, int *size);
/* returns the parameter's apply flag, or -1 */
int tiz_param_set(const struct tiz_module *mod, int id, const void *buf);
/* copy the module's parameters from the tuning file's */
void tiz_param_load(const struct tiz_module *mod);
void tiz_interpolate(const struct tiz_module *mod, u32 gain);

/*
 * Write a curve of n points, each scaled by stren, to consecutive registers:
 * fields of the given number of bits, the first one lowest, as many as fit.
 */
void tiz_write_curve(u32 reg, const u32 *curve, int n, int bits, u32 stren);

static inline u32 tiz_absdiff(u32 a, u32 b)
{
	return a < b ? b - a : a - b;
}

#endif /* __TIZIANO_TABLE_H__ */
