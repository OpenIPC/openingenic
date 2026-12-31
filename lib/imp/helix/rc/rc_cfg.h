/* SPDX-License-Identifier: MIT */
/* Rate control of the Helix encoder: settings, for all chips. */
#ifndef RC_CFG_H
#define RC_CFG_H

#include <stdint.h>

enum rc_mode { RC_FIXQP, RC_CBR, RC_VBR, RC_SMART };

struct rc_cfg {
	enum rc_mode mode;
	int width, height;
	uint32_t gop;
	uint32_t fps_num, fps_den;
	uint32_t stat_time;		/* seconds the rate is kept over; not with RC_FIXQP */
	uint32_t kbit;			/* rate (CBR) or largest rate (VBR, smart) */
	uint8_t qp;			/* RC_FIXQP */
	uint8_t qp_min, qp_max;
	int8_t qp_first;		/* -1: from the rate */
	int8_t i_bias;			/* added to the QP of I pictures */
	uint8_t i_step;			/* largest QP step after an I picture */
	uint8_t p_step;			/* and after a P picture */
	uint8_t change_pos;		/* VBR: percent of the rate to aim at */
	uint8_t quality;		/* VBR: 1 (best) to 8 */
	/* larger pictures are encoded again */
	uint32_t super_i, super_p;	/* bits */
	uint8_t super_i_only;		/* T23, buffer of the reference shared: only I pictures are judged */
	/* T20 only */
	float big_gop;			/* a GOP far above the rate: from this level on another limit for the QP */
	uint8_t qp_max_big;		/* that limit */
	uint8_t carry;			/* what a GOP left or overdrew goes to the next one */
	uint8_t mb_rc;			/* a QP for each macroblock */
	uint8_t layer_again;		/* smart mode: pictures of layer 1 twice more */
	/* T30 H.265 only */
	uint32_t i_gops;		/* an I picture every so many GOPs; the others begin with an anchor */
};

#endif /* RC_CFG_H */
