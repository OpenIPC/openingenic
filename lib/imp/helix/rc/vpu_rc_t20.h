/* SPDX-License-Identifier: MIT */
/* Rate control of the Helix H.264 encoder of the T20. */
#ifndef VPU_RC_T20_H
#define VPU_RC_T20_H

#include <stdint.h>
#include "rc_cfg.h"

enum { RC20_I = 1, RC20_P = 3 };

/* By the residual of the macroblocks that are not still. */
enum rc20_scene { RC20_STILL, RC20_SLIGHT, RC20_WAKING, RC20_MOTION, RC20_STRONG };

/* What the encoder counted. */
struct rc20_stats {
	uint32_t cost;			/* what the model predicts the bits from */
	uint32_t moved;			/* macroblocks that are not still */
	uint32_t residual;
};

struct rc20_frame {
	int intra;
	int layer;			/* 1 and 2 in the skip types that have layers, else 0 */
	struct rc20_stats ref;		/* of the reference picture; not looked at for an I picture */
	const uint8_t *luma;		/* only used for the QP of each macroblock */
	int stride;
};

struct rc20_fit {
	float x[4], y[4], a, b;		/* the last pictures, the newest first */
	int n;
};

#define RC20_GOPS 5

struct rc20 {
	/* settings */
	enum rc_mode mode;
	int fps, gop, i_bias, gop_step, qp_max, qp_min, qp_max_big, carry, quality;
	int mb_w, mb_h;
	int qp_i, qp_p;			/* fixed QP */
	int rate, rate_max;		/* bits per second */
	int big_gop, big_gops;		/* from which rate on qp_max_big holds, and for how many pictures more */
	uint32_t super_i, super_p;
	int mb_rc, layer_again;

	/* the picture */
	int frames, pos, gops, last_gop;	/* pos: pictures in this GOP, I included */
	int type, prev_type, layer;
	int qp;
	int tries, layer_tries;
	enum rc20_scene scene, prev_scene;
	int bits;			/* of the last picture */
	struct rc20_stats ref;

	/* QP */
	int p_step;			/* follows the scene */
	int p_lo, p_hi, i_lo, i_hi;
	int last_i_qp, last_p_qp, p_qp_sum, p_qp, recent_qp;	/* p_qp: mean of the last GOP, recent_qp: of its last five */
	int qps[2];
	int limit_en, limit, limit_count;

	/* bits */
	int gop_min, gop_mid, gop_max, gop_bits;
	int avg, left, used;
	int debt, debt_goal, debt_step;
	int last_i_bits, base_i_bits;	/* the latter without the layers above */
	int p_bits;			/* of the last GOP without its I picture */
	int64_t cost_sum;
	struct { int qp, rate, cost; } history[RC20_GOPS];	/* of the last GOPs, VBR */

	struct rc20_fit bits_of_step, next_cost;

	int smooth;			/* smart mode: the encoder smooths the picture */

	/* QP of each macroblock */
	int map_en;
	int map_words, map_mean;	/* words of the packed map; mean QP */
	int8_t class_offset[7];
	uint8_t *mb_class, *mb_luma, *mb_qp;	/* a byte per macroblock each, from the caller */
	uint32_t *map;			/* RC20_MAP_WORDS words, or NULL: no map */
};

/* The packed QPs: a byte for each macroblock at most, and one more at the end. */
#define RC20_MAP_WORDS(mbs) (((mbs) + 1 + 3) / 4)

void rc20_setup(struct rc20 *rc, const struct rc_cfg *cfg);
/* rc->qp and rc->type are for this picture. */
void rc20_frame_start(struct rc20 *rc, const struct rc20_frame *f);
/* 1: encode the picture again, with the new rc->qp. */
int rc20_frame_end(struct rc20 *rc, uint32_t bits);

/* mb_rc.c */
void rc20_mb_classes(struct rc20 *rc, const uint8_t *luma, int stride);
void rc20_mb_map(struct rc20 *rc);
void rc20_mb_map_again(struct rc20 *rc);

#endif
