/*
 * Tables that describe a module's tuning parameters.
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
#include <asm/unaligned.h>

/* devices: every module has a set of everything for each */
#define TIZ_PIPE_NUM	2

/* tiz_pipe.gain before the first refresh */
#define TIZ_GAIN_NONE	0xffffffff
/* gains are 16.16 fixed point: log2 of the gain in the upper half */
#define TIZ_GAIN_1X	0x10000

/* entries of a table over the gain, one per doubling */
#define TIZ_GAIN_POINTS	11

/* the strength knobs: 128 leaves the tuned values as they are */
#define TIZ_RATIO_UNITY	128

/*
 * A value that follows the gain, or num of them in a row: where its table of
 * TIZ_GAIN_POINTS entries is in the parameters, and where the value goes.
 */
struct tiz_intp {
	u16 table;
	u16 out;
	u16 num;
	u8 size;		/* of a table's entry and of the value: 1 or 2 bytes */
};

/* one device's state of a module */
struct tiz_pipe {
	void *param;		/* the parameters in use, a part of tparamsP */
	void *val;		/* the values at the current gain */
	u32 gain;		/* the current gain, or TIZ_GAIN_NONE */
};

struct tiz_module {
	u32 offset;		/* of the parameters in struct tisp_tuning */
	u32 param_size;
	u32 val_size;
	const struct tiz_intp *intp;
	int intp_num;
	struct tiz_pipe *pipe;	/* TIZ_PIPE_NUM of them */
};

#define TIZ_SIZEOF(type, member)	sizeof(((type *)0)->member)

/* what one entry covers: a table u8 x[POINTS], or several u8 x[n][POINTS] */
#define TIZ_INTP_ENTRY(ptype, vtype, tab, val) {				\
	.table = offsetof(ptype, tab),						\
	.out = offsetof(vtype, val) +						\
		BUILD_BUG_ON_ZERO(TIZ_SIZEOF(ptype, tab) !=			\
				  TIZ_SIZEOF(vtype, val) * TIZ_GAIN_POINTS),	\
	.num = TIZ_SIZEOF(vtype, val) / __alignof__(((vtype *)0)->val),		\
	.size = __alignof__(((vtype *)0)->val),					\
}

/* give both structs a member of the same name */
#define TIZ_INTP(ptype, vtype, name)	TIZ_INTP_ENTRY(ptype, vtype, name, name)

/* Find a device's parameters and allocate its values, all zero; 0 or -ENOMEM. */
int tiz_pipe_init(const struct tiz_module *mod, int dev);
void tiz_pipe_deinit(const struct tiz_module *mod, int dev);

/* all parameters of a module at once, for tiziano-params.c */
int tiz_param_get(const struct tiz_module *mod, int dev, void *buf, u32 *size);
void tiz_param_set(const struct tiz_module *mod, int dev, const void *buf);

/* all values at a gain */
void tiz_interpolate(const struct tiz_module *mod, int dev, u32 gain);

/*
 * Is a new gain to be used? Not while it stays closer than step to the
 * current one. If it is, it becomes the current one.
 */
enum tiz_gain_change {
	TIZ_GAIN_KEEP,
	TIZ_GAIN_MOVED,
	TIZ_GAIN_FIRST,		/* there was none before */
};
enum tiz_gain_change tiz_update_gain(const struct tiz_module *mod, int dev, u32 gain,
				     u32 step);

static inline u32 tiz_absdiff(u32 a, u32 b)
{
	return a < b ? b - a : a - b;
}

/* four bytes in a row as a register's value, the first one lowest */
static inline u32 tiz_pack8(const u8 *v)
{
	return get_unaligned_le32(v);
}

/* two values as a register's fields, for 10-bit fields of values with 8 bits */
static inline u32 tiz_pack10(u8 lo, u8 hi)
{
	return lo << 2 | hi << 18;
}

/* the same with 16 bits each */
static inline u32 tiz_pack16(u16 lo, u16 hi)
{
	return lo | hi << 16;
}

#endif /* __TIZIANO_TABLE_H__ */
