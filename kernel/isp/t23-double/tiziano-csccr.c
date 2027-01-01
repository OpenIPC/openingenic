/*
 * Compression or stretching of the YUV range after the colour conversion (csccr).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>
#include <linux/string.h>
#include "tiziano-modules.h"

#define CSCCR_UPDATE	0xc010
#define CSCCR_Y_SLOPE	0xc040
#define CSCCR_Y_RANGE	0xc044
#define CSCCR_UV_SLOPE	0xc050
#define CSCCR_UV_RANGE	0xc054

/* the tuning parameters: a word for each byte here */
struct csccr_para {
	u8 mode;
	u8 in_y_min, in_y_max;
	u8 out_y_min, out_y_max;
	u8 in_uv_min, in_uv_max;
	u8 out_uv_min, out_uv_max;
	u8 tuning_only;		/* 1: the user's ranges are ignored */
	u8 source;		/* who changed something last, enum csccr_source */
	u8 to_api;		/* 1: the user sees changes of the parameters */
	u8 from_api;		/* 1: and the parameters those by the user */
};

enum csccr_source {
	CSCCR_FROM_INIT,
	CSCCR_FROM_TUNING,
	CSCCR_FROM_API,
};

/* the registers' fields; the slopes have 10 fraction bits */
struct csccr_regs {
	u16 y_slope;
	u16 in_y_min;
	u16 out_y_range;
	u16 out_y_min;
	u16 uv_slope;
	u16 out_uv_min;		/* signed, 0 is grey */
	u16 out_uv_max;
};

static struct tisp_csccr_attr CSCCR_DEFAULT_MODE = {
	TISP_CSCCR_DEFAULT, 0, 255, 0, 255, 0, 255, 0, 255,
};

static struct tisp_csccr_attr CSCCR_STRETCH_MODE = {
	TISP_CSCCR_STRETCH, 16, 235, 0, 255, 16, 240, 0, 255,
};

static struct tisp_csccr_attr CSCCR_COMPRESS_MODE = {
	TISP_CSCCR_COMPRESS, 0, 255, 16, 235, 0, 255, 16, 240,
};

static struct tisp_csccr_attr csccr_ap[TISP_SENSORS] = {
	[0 ... TISP_SENSORS - 1] = {
		TISP_CSCCR_DEFAULT, 0, 255, 0, 255, 0, 255, 0, 255,
	},
};

static struct csccr_para csccr_bp[TISP_SENSORS] = {
	[0 ... TISP_SENSORS - 1] = {
		.in_y_max = 255, .out_y_max = 255, .in_uv_max = 255, .out_uv_max = 255,
	},
};

static struct csccr_regs csccr_cp[TISP_SENSORS] = {
	[0 ... TISP_SENSORS - 1] = {
		.y_slope = 1024, .out_y_range = 255,
		.uv_slope = 1024, .out_uv_min = -128, .out_uv_max = 127,
	},
};

struct {
	struct csccr_para *para;
	struct csccr_regs *regs;
	struct tisp_csccr_attr *attr;
} csccr_para_test[TISP_SENSORS];

void tisp_csccr_print_para(void)
{
}

/* fill in the ranges of a mode that has its own; "out" is of the user's type or the parameters' */
void tisp_csccr_para_refresh_by_mode(u32 mode, u8 is_attr, void *out)
{
	static const struct tisp_csccr_attr *const modes[TISP_CSCCR_MODE_NUM] = {
		[TISP_CSCCR_DEFAULT] = &CSCCR_DEFAULT_MODE,
		[TISP_CSCCR_STRETCH] = &CSCCR_STRETCH_MODE,
		[TISP_CSCCR_COMPRESS] = &CSCCR_COMPRESS_MODE,
	};
	struct csccr_para *para = out;

	if (mode >= TISP_CSCCR_MODE_NUM)
		return;

	if (is_attr == 1) {
		memcpy(out, modes[mode], sizeof(*modes[mode]));
	} else {
		para->mode = modes[mode]->mode;
		memcpy(&para->in_y_min, &modes[mode]->in_y_min, 8);
	}
}

/* to the registers, when the hardware turns to this sensor */
void tisp_csccr_write_reg(u8 vi)
{
	const struct csccr_regs *r = csccr_para_test[vi].regs;

	system_reg_write(CSCCR_Y_SLOPE, r->y_slope & 0x7ff);
	system_reg_write(CSCCR_Y_RANGE, (r->out_y_min & 0xff) << 16 | (r->out_y_range & 0xff) << 8 |
			 (r->in_y_min & 0xff));
	system_reg_write(CSCCR_UV_SLOPE, r->uv_slope & 0x7ff);
	system_reg_write(CSCCR_UV_RANGE, (r->out_uv_max & 0x1ff) << 16 | (r->out_uv_min & 0x1ff));
	system_reg_write(CSCCR_UPDATE, 0xffffffff);
}

static int csccr_slope(int in, int out)
{
	return min_t(u32, (out * 1024 + in / 2) / in, 0x7ff);
}

/* the registers' fields for the ranges in use; -1 if these make no sense */
int tisp_csccr_update_para(u8 vi)
{
	const struct csccr_para *para = csccr_para_test[vi].para;
	struct csccr_regs *r = csccr_para_test[vi].regs;
	struct {
		u8 in_y_min, in_y_max;
		u8 out_y_min, out_y_max;
		u8 in_uv_min, in_uv_max;
		u8 out_uv_min, out_uv_max;
	} v;

	if (para->tuning_only == 1 ||
	    (para->tuning_only == 0 && para->source < CSCCR_FROM_API))
		memcpy(&v, &para->in_y_min, sizeof(v));
	else
		memcpy(&v, &csccr_para_test[vi].attr->in_y_min, sizeof(v));

	if (v.in_y_max < v.in_y_min || v.out_y_max < v.out_y_min ||
	    v.in_uv_max < v.in_uv_min || v.out_uv_max < v.out_uv_min)
		return -1;
	/* these are the divisors */
	if (v.in_y_max == v.in_y_min || v.in_uv_max == v.in_uv_min)
		return -1;

	r->y_slope = csccr_slope(v.in_y_max - v.in_y_min, v.out_y_max - v.out_y_min);
	r->in_y_min = v.in_y_min;
	r->out_y_range = v.out_y_max - v.out_y_min;
	r->out_y_min = v.out_y_min;
	r->uv_slope = csccr_slope(v.in_uv_max - v.in_uv_min, v.out_uv_max - v.out_uv_min);
	r->out_uv_min = v.out_uv_min - 128;
	r->out_uv_max = v.out_uv_max - 128;

	return 0;
}

/* copy the ranges to the user's settings, or from there, if the parameters want that */
int tisp_csccr_sync_api_para(u8 vi, int to_api)
{
	struct csccr_para *para = csccr_para_test[vi].para;
	struct tisp_csccr_attr *attr = csccr_para_test[vi].attr;

	if (to_api == 1) {
		if (para->to_api == 1) {
			attr->mode = para->mode;
			memcpy(&attr->in_y_min, &para->in_y_min, 8);
		}
	} else if (para->from_api == 1) {
		para->mode = attr->mode;
		memcpy(&para->in_y_min, &attr->in_y_min, 8);
	}

	return 0;
}

/* the tuning parameters have a word for each byte of struct csccr_para */
static void csccr_from_words(int vi, const u32 *word)
{
	u8 *para = (u8 *)csccr_para_test[vi].para;
	int i;

	for (i = 0; i < sizeof(struct csccr_para); i++)
		para[i] = word[i];
}

int tisp_csccr_init(u8 vi)
{
	struct csccr_para *para = &csccr_bp[vi];

	csccr_para_test[vi].para = &csccr_bp[vi];
	csccr_para_test[vi].regs = &csccr_cp[vi];
	csccr_para_test[vi].attr = &csccr_ap[vi];

	csccr_from_words(vi, tparamsP[vi]->csccr_mode);
	para->tuning_only = 0;
	para->source = CSCCR_FROM_INIT;
	tisp_csccr_para_refresh_by_mode(para->mode, 0, para);
	tisp_csccr_update_para(vi);

	return 0;
}

int tisp_csccr_param_array_get(u8 vi, void *buf, int *size)
{
	const u8 *para = (const u8 *)csccr_para_test[vi].para;
	u32 word[sizeof(struct csccr_para)];
	int i;

	for (i = 0; i < ARRAY_SIZE(word); i++)
		word[i] = para[i];
	memcpy(buf, word, sizeof(word));
	*size = sizeof(word);

	return 0;
}

int tisp_csccr_param_array_set(u8 vi, void *buf)
{
	struct csccr_para *para = csccr_para_test[vi].para;
	u32 word[sizeof(struct csccr_para)];

	memcpy(word, buf, sizeof(word));
	csccr_from_words(vi, word);
	para->source = CSCCR_FROM_TUNING;
	tisp_csccr_para_refresh_by_mode(para->mode, 0, para);
	tisp_csccr_sync_api_para(vi, 1);
	tisp_csccr_update_para(vi);

	return 0;
}

int tisp_csccr_api_set(u8 vi, const struct tisp_csccr_attr *attr)
{
	csccr_para_test[vi].para->source = CSCCR_FROM_API;
	memcpy(csccr_para_test[vi].attr, attr, sizeof(*attr));
	tisp_csccr_para_refresh_by_mode(attr->mode, 1, csccr_para_test[vi].attr);
	tisp_csccr_sync_api_para(vi, 0);
	tisp_csccr_update_para(vi);

	return 0;
}

int tisp_csccr_api_get(u8 vi, struct tisp_csccr_attr *attr)
{
	memcpy(attr, csccr_para_test[vi].attr, sizeof(*attr));

	return 0;
}
