/*
 * The ISP firmware of T10, T20 and T30: the image stabilisation's library.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __DIS_H__
#define __DIS_H__

#include <linux/types.h>

#define DIS_MAX_BLOCKS		256
#define DIS_MAP_WORDS		(DIS_MAX_BLOCKS / 32)

struct dis_vector {
	s32 x;
	s32 y;
};

/* What the hardware found for one zone of the picture. */
struct dis_block {
	struct dis_vector motion;
	s32 min_diff;				/* the difference at the best match */
	s32 reserved;				/* the same as max_diff */
	s32 max_diff;				/* ... and elsewhere */
	u32 valid;
};						/* 24 */

struct dis_settings {
	u32 method;				/* 0: the only one */
	s32 cols;				/* zones */
	s32 rows;
	s32 max_x;				/* of the correction */
	s32 max_y;
	u32 reserved;
	u32 sigma;				/* 2, 4, 8 or 16: of the gauss method */
	u32 reserved2;
};						/* 32 */

/* exp() by the square of the distance of two vectors */
struct dis_gauss_lut {
	const u32 *values;
	u32 size;
	u32 sigma;
};						/* 12 */

struct dis_context;
typedef int (*dis_estimate_t)(struct dis_context *ctx, const struct dis_block *blocks,
			      s32 cols, s32 rows, struct dis_vector *motion);

/* Once for a filter with floating point; the filters in use have none of it. */
struct dis_filter_state {
	u32 reserved[45];			/*  40 */
	u32 gain;				/* 220: 0.1, a float */
	u32 limit_low;				/* 224 */
	u32 limit_high;				/* 228 */
	u32 reserved2[3];
};						/* 204 */

struct dis_context {
	u32 reserved;
	struct dis_settings settings;		/*   4 */
	dis_estimate_t estimate;		/*  36 */
	struct dis_filter_state filter;		/*  40 */
	u32 damping_x;				/* 244: 0.45, a float; not used */
	u32 damping_y;				/* 248 */
	struct dis_gauss_lut lut;		/* 252 */
	u32 type;				/* 264: 1 */
	u32 background[DIS_MAP_WORDS];		/* 268: a bit per block: it moves with the picture */
};						/* 300 */

/* dis.c: these return 0 or -1 */
int dis_get_default_settings(struct dis_settings *settings);
int dis_reset(struct dis_context *ctx);
int dis_set_settings(struct dis_context *ctx, const struct dis_settings *settings);
int dis_get_settings(struct dis_context *ctx, struct dis_settings *settings);
int dis_check_settings(struct dis_settings settings);
int dis_open(struct dis_context **ctx, struct dis_settings settings, u32 type);
int dis_close(struct dis_context *ctx);
int dis_clip_gmv_vector(struct dis_context *ctx, struct dis_vector *vec);
int dis_analyze(struct dis_context *ctx, struct dis_block *blocks,
		struct dis_vector *correction, struct dis_vector *motion);
/* ... and this one the number of blocks in the background */
int dis_update_bg_map(struct dis_context *ctx, const struct dis_block *blocks,
		      const struct dis_vector *motion);

/* dis_filter.c */
int iir_filter_reset(struct dis_context *ctx);
int iir_filter_v2(struct dis_context *ctx, struct dis_vector motion, struct dis_vector *out);
int iir_filter_v3(struct dis_context *ctx, struct dis_vector motion, struct dis_vector *out);
int iir_filter_v4(struct dis_context *ctx, struct dis_vector motion, struct dis_vector *out);

/* dis_gauss_lut.c */
#define DIS_GAUSS_LUT_SIZE	16
extern u32 exp_lut_16fx[DIS_GAUSS_LUT_SIZE];
extern u32 exp_lut_8fx[DIS_GAUSS_LUT_SIZE];
extern u32 exp_lut_4fx[DIS_GAUSS_LUT_SIZE];
extern u32 exp_lut_2fx[DIS_GAUSS_LUT_SIZE];

/* dis_gauss_method.c */
u32 get_exp(u32 distance, const struct dis_gauss_lut *lut);
int get_gmv_gauss_init(struct dis_gauss_lut *lut, u32 sigma);
int get_gmv_gauss_method_fast_v1(struct dis_context *ctx, const struct dis_block *blocks,
				 s32 cols, s32 rows, struct dis_vector *motion);
int get_gmv_gauss_method_fast_v2(struct dis_context *ctx, const struct dis_block *blocks,
				 s32 cols, s32 rows, struct dis_vector *motion);
int get_gmv_gauss_method_fast_v3(struct dis_context *ctx, const struct dis_block *blocks,
				 s32 cols, s32 rows, struct dis_vector *motion);

/* dis_validation.c */
int get_common_estimations(const struct dis_block *blocks, u32 cols, u32 rows,
			   u32 *mean_diff, s32 *max_min_diff);
int validate_smooth_test(const struct dis_block *block, s32 threshold);
int validate_complexity_test(const struct dis_block *block, s32 threshold);
int validate_borders(s32 x, s32 y, s32 width, s32 height, s32 border);
int validate_motion_vectors(struct dis_context *ctx, struct dis_block *blocks, s32 cols, s32 rows);

#endif /* __DIS_H__ */
