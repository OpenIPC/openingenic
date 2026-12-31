/* SPDX-License-Identifier: MIT */
/* Rate control of the Helix H.264 encoder of the T10. */
#ifndef VPU_RC_T10_H
#define VPU_RC_T10_H

#include <stdint.h>
#include "rc_cfg.h"

enum { RC10_I = 1, RC10_P = 3 };

/* By the cost of a P picture against that of the last I picture. */
enum rc10_scene { RC10_STILL, RC10_SLIGHT, RC10_MOVING };

#define RC10_WINDOW 20
#define RC10_GOPS 5

struct rc10_line {		/* y over x, the newest first, and what was fitted to it */
	float x[RC10_WINDOW], y[RC10_WINDOW], a, b;
	int n;
};

struct rc10 {
	int qp;				/* for this picture */
	/*
	 * Set by the caller before each rc10_frame_start() in the skip types 5 and 6:
	 * 2 for a picture that begins a layer, 1 for the one after it, else 0.
	 */
	int layer;

	/* settings */
	enum rc_mode mode;
	int fps, gop, area;
	int qp_min, qp_max, qp_max_more;	/* the largest QP grows by the latter while the rate is far exceeded */
	int i_bias, i_step, p_step;
	int carry, quality;
	float big_gop;
	int rate, rate_max;		/* bits per second */
	int budget[3];			/* bits of a GOP, by scene */
	uint32_t super_i, super_p;	/* kbit */

	/* the picture */
	int started, type, prev_type;
	int pos;			/* pictures in this GOP, I included */
	int gops, last_gop;		/* whole ones seen, and the length of the last */
	int tried;
	int used_qp;			/* that the control reckons with, also when the picture is encoded again */
	int idr, keys;			/* IDR pictures after the first */
	int percent;			/* density of the P picture in that of the I picture, 100 at most */
	enum rc10_scene scene, prev_scene;	/* the latter: at the end of the last GOP */
	double i_density, p_density;	/* cost per pixel; I: of the last one without a layer */

	/* QP */
	int p_lo, p_hi, i_lo, i_hi;
	int last_i_qp, p_qp_sum, p_qp, all_qp;	/* means of the last GOP: of its P pictures, of all */
	int recent_sum, recent_qp;	/* of its last five */
	int more;			/* qp_max_more holds */

	/* bits */
	int gop_bits, last_gop_bits, avg, left, used;
	int debt, debt_goal, debt_step;
	int bits, last_i_bits, base_i_bits, p_bits;	/* base: as with i_density */
	int raised;
	int64_t cost_sum;
	struct { int qp, rate, cost; } history[RC10_GOPS];

	struct rc10_line bits_of_step, next_cost;
};

void rc10_setup(struct rc10 *rc, const struct rc_cfg *cfg);
/*
 * Gives rc->qp.  Intra: 1, or 2 where a GOP begins without an IDR in the skip types 5
 * and 6.  Cost: of the reference picture; for an I picture what the last P picture
 * got.  Bits: of the reference picture; for an I picture of the one encoded last.
 */
void rc10_frame_start(struct rc10 *rc, int intra, uint32_t cost, uint32_t bits);
/* With the bits of the picture; 1: encode it again, with the new rc->qp. */
int rc10_frame_end(struct rc10 *rc, uint32_t bits);

#endif
