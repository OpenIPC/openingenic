/* SPDX-License-Identifier: MIT */
/*
 * Rate control of the Helix H.264 encoder of the T30: QP of each picture and the
 * parameters of the unit.  Calls as in vpu_rc.h; no memory of its own.
 */
#ifndef VPU_RC_T30_H
#define VPU_RC_T30_H

#include <stdint.h>
#include "rc_cfg.h"

#define RC30_ROWS 128		/* the unit's table; 2048 lines */
#define RC30_MEAN 5

/* The block from which the unit's list is made, laid out as the original has it. */
struct t30_h264_slice {
	uint8_t type;			/* enum rc30_pic, never the anchor */
	uint8_t mb_w, mb_h, first_row, last_row;
	uint8_t pad05[3];
	int32_t width, height;
	/* motion search: 50060, 50040, 50044, 5004c */
	uint8_t r60_14, r60_15, r60_30, r60_31;
	uint8_t scale, half_range, quarter_range, r00_4;
	uint32_t step_max;
	uint32_t mv_max_x, mv_max_y;
	uint8_t lambda_shift;
	uint8_t still_en, still_period_x, still_period_y;
	uint32_t still_limit_x, still_limit_y;
	uint8_t scaling[64];
	uint32_t dead_zone[4];		/* luma intra, inter, chroma intra, inter */
	uint32_t tab_r80, tab_r84;
	uint8_t r30_8, r30_9, r30_11, r30_10;
	/* mode decision: 80034, 80038, 8003c */
	uint8_t skip_bias_en, skip_bias[4];
	uint8_t mode_r91[17];
	uint8_t info_en;		/* a2 */
	uint8_t info_r6, mode_ra4[5];
	uint8_t pad_a9[3];
	uint32_t lambda_ac, lambda_b0;	/* 800d8, 800dc */
	uint8_t rb4, rb5;		/* 80114 */
	uint16_t rb6, rb8;
	uint8_t pad_ba[2];
	uint32_t rbc, rc0;
	uint8_t rc4, pad_c5[3];
	uint32_t lambda_c8;		/* 800fc */
	uint8_t deblock, deblock_cd;
	int8_t alpha_offset, beta_offset;
	uint32_t ctx, stream;		/* d0, d4: not from here */
	uint8_t qp;			/* d8 */
	uint8_t slice_start, r_da, r_db, r_dc;
	uint8_t pad_dd[3];
	uint32_t buffers[13];		/* e0 to 113: not from here */
	uint8_t region[16][7];
	/* offsets of the QP: 40074 to 400c8 */
	uint8_t tex_qp, tex_qp_max, tex_qp_min;
	uint8_t tab_en;
	uint32_t tab_words, tab;
	uint8_t class_en, cost_en, cost_r192, class_r193;
	uint16_t cost_thr[7];
	int8_t cost_offset[8];
	uint8_t cost_r1aa[4];
	uint16_t class_thr[6];
	int8_t class_offset[8];
	uint8_t class_level[5];
	/* bits by row of macroblocks: 80100 to 80158, 80800 */
	uint8_t row_en, row_qp_en;	/* 1c7 */
	uint8_t pad_1c9[3];
	int32_t row_bits, row_low, row_high;
	uint32_t rows, row_mbs;
	uint8_t row_r1e0, row_r1e1, pad_1e2[2];
	const int32_t *row_goal;	/* a table in struct rc30 */
	uint32_t gop;
	/* deblocking of mosaic: 70240, 4010c */
	uint8_t mosaic[5], r1f1, r1f2, r1f3;
};

enum rc30_pic { RC30_P = 1, RC30_I = 2, RC30_ANCHOR = 6 };	/* anchor: P that begins a GOP in smart mode */

enum rc30_scene {
	RC30_SLIGHT, RC30_STILL, RC30_SETTLED, RC30_JUMP, RC30_MOTION, RC30_STRONG,
	RC30_NEW			/* nearly all macroblocks intra */
};

struct rc30_stats {
	uint32_t bits;
	uint32_t cost;			/* of the picture; what the model takes the bits from */
	uint32_t residual;
	uint32_t mbs_a, mbs_b;		/* H.264: macroblocks of two sorts; few of both: a new scene */
	uint32_t plain, middle, rich;	/* macroblocks by texture */
	/* H.265 */
	uint32_t intra;			/* macroblocks; nearly all: a new scene */
	uint32_t plain32, middle32, rich32;	/* blocks of 32x32 by texture */
};

#define RC30_HISTORY 10

/* y as a function of x over the last pictures; which function, see rc_t30.c */
struct rc30_fit {
	float x[RC30_HISTORY], y[RC30_HISTORY];
	float a, b;
	int n;				/* pictures in use */
};

struct rc30 {
	/* settings */
	enum rc_mode mode;
	int hevc, anchors;
	int width, height, mb_w, mb_h, pixels, mbs;
	int gop, fps_num, fps_den, gop_sec, stat_sec;
	int rate, rate_max, rate_share;	/* bits per second: aim, limit, lowest aim of VBR */
	int rate_class, quality, gop_step;
	int8_t qp_i, qp_p, qp_first, qp_min, qp_max, qp_min_i, i_bias;
	uint8_t old_min_i;		/* lowest QP of I pictures left by the mode before */
	int8_t first_delta;		/* first P picture against its I picture */
	int8_t vbr_first_delta;		/* H.265: left for VBR by the CBR before */
	int8_t i_step, p_step;
	int8_t over_i;			/* VBR: a P picture at most so far above the last I picture */
	int tries_max;
	uint32_t super_i, super_p;
	int time_frames, time_bits;

	/* the picture */
	unsigned frames;
	int type, prev_type;
	int pos, from_i, in_period;
	int8_t qp;
	int target, prev_target;	/* bits; 0: none */
	int tries;

	/* the pictures before */
	int8_t last_qp, last_i_qp;
	int last_i_bits;
	uint32_t cost;
	uint32_t plain, middle, rich;
	uint32_t plain32, middle32, rich32;
	int scene;
	int8_t still_run, motion_run;

	/* GOP */
	int gop_bits, gop_min, gop_max;
	int gop_used, gops, gops_left, gops_used, time_used;
	int p_qp_sum, p_qp;
	int p_left;
	/* CBR */
	int avg, left, debt, debt_goal, debt_step;
	struct rc30_fit bits_of_step, next_cost;
	struct rc30_fit lambda;		/* H.265: ln(lambda) by ln(bits per pixel) */
	/* VBR and smart: one QP, moved a few times in a GOP */
	int8_t steady;
	int8_t over_run;		/* pictures in a row above the largest rate */
	int gop_mid, gop_over;
	int steady_part;		/* pictures from one move to the next */
	int p_bits[RC30_MEAN], p_mean;

	/* rows: bits of each in the last picture, from outside, and those to spend from each on */
	int32_t row_used[RC30_ROWS], row_goal[RC30_ROWS];
};

/* The first call wants a zeroed struct rc30, later ones the same: a little of it stays. */
void rc30_setup(struct rc30 *rc, const struct rc_cfg *cfg);
/* Fills all of the block but ctx, stream and buffers.  Zero it once, and keep it from picture to picture. */
void rc30_frame_start(struct rc30 *rc, int intra, struct t30_h264_slice *s);
/* 1: too large, encode again with the new block, then call again. */
int rc30_frame_end(struct rc30 *rc, const struct rc30_stats *st, struct t30_h264_slice *s);

#endif /* VPU_RC_T30_H */
