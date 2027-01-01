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

/* the main and the second sensor's: every module has a set of everything for each */
#define TIZ_PIPE_MAIN	0
#define TIZ_PIPE_SEC	1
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
	u16 wdr_table;		/* the one for WDR; the same if there is only one */
	u16 out;
	u8 size;		/* of a table's entry and of the value: 1, 2 or 4 bytes */
	u8 ratio_max;		/* limit under tiz_apply_ratio(), 0: not scaled */
	u16 num;
};

/* one sensor's state of a module */
struct tiz_pipe {
	void *param;		/* the parameters, as in the tuning file */
	void *val;		/* the values at the current gain */
	u32 gain;		/* the current gain, or TIZ_GAIN_NONE */
	int wdr;		/* use the tables for WDR */
};

struct tiz_module {
	u32 offset;		/* of the parameters in the tuning file's */
	u32 param_size;
	u32 val_size;
	const struct tiz_intp *intp;
	int intp_num;
	struct tiz_pipe *pipe;	/* TIZ_PIPE_NUM of them */
};

#define TIZ_SIZEOF(type, member)	sizeof(((type *)0)->member)

/* what one entry covers: a table u8 x[POINTS], or several u8 x[n][POINTS] */
#define TIZ_INTP_ENTRY(ptype, vtype, tab, wdr_tab, val, max) {			\
	.table = offsetof(ptype, tab),						\
	.wdr_table = offsetof(ptype, wdr_tab) +					\
		BUILD_BUG_ON_ZERO(TIZ_SIZEOF(ptype, tab) != TIZ_SIZEOF(ptype, wdr_tab)), \
	.out = offsetof(vtype, val) +						\
		BUILD_BUG_ON_ZERO(TIZ_SIZEOF(ptype, tab) !=			\
				  TIZ_SIZEOF(vtype, val) * TIZ_GAIN_POINTS),	\
	.size = __alignof__(((vtype *)0)->val),					\
	.ratio_max = max,							\
	.num = TIZ_SIZEOF(vtype, val) / __alignof__(((vtype *)0)->val),		\
}

/* give both structs a member of the same name; the WDR table's is wdr_<name> */
#define TIZ_INTP(ptype, vtype, name) \
	TIZ_INTP_ENTRY(ptype, vtype, name, name, name, 0)
#define TIZ_INTP_WDR(ptype, vtype, name) \
	TIZ_INTP_ENTRY(ptype, vtype, name, wdr_##name, name, 0)
#define TIZ_INTP_RATIO(ptype, vtype, name, max) \
	TIZ_INTP_ENTRY(ptype, vtype, name, wdr_##name, name, max)

/* Allocate a sensor's parameters and values, all zero; 0 or -ENOMEM. */
int tiz_pipe_init(const struct tiz_module *mod, int pipe);
void tiz_pipe_deinit(const struct tiz_module *mod, int pipe);

/* all parameters of a module at once, for tiziano-params.c */
int tiz_param_get(const struct tiz_module *mod, int pipe, void *buf, int *size);
void tiz_param_set(const struct tiz_module *mod, int pipe, const void *buf);
/* copy them from the tuning file's */
void tiz_param_load(const struct tiz_module *mod, int pipe);

/* the value of one table of u8, u16 or s32 entries */
u32 tiz_lookup(const void *table, int size, u32 gain);
/* all values at a gain */
void tiz_interpolate(const struct tiz_module *mod, int pipe, u32 gain);

/*
 * Scale the tables that have a ratio_max, from the tuning file's values:
 * below TIZ_RATIO_UNITY towards 0, above it towards ratio_max.
 */
void tiz_apply_ratio(const struct tiz_module *mod, int pipe, u32 ratio);

/*
 * Is a new gain to be used? Not while it stays closer than step to the
 * current one. If it is, it becomes the current one.
 */
enum tiz_gain_change {
	TIZ_GAIN_KEEP,
	TIZ_GAIN_MOVED,
	TIZ_GAIN_FIRST,		/* there was none before */
};
enum tiz_gain_change tiz_update_gain(const struct tiz_module *mod, int pipe, u32 gain,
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
