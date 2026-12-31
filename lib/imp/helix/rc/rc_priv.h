/* SPDX-License-Identifier: MIT */
#ifndef RC_PRIV_H
#define RC_PRIV_H

#include "rc_common.h"
#include "vpu_rc.h"

#ifdef CHIP_T21
#define IS_T21 1
#else
#define IS_T21 0
#endif

#define RC_WINDOW	5	/* pictures a change of the scene counts */
#define RC_RUN_MAX	10
#define RC_IP_DELTA	3

/* rc_frame.c */
void rc_fill_slice(const struct rc *rc, struct h264_slice *s);

/* rc_model.c */
int rc_model_qp(struct rc *rc);
void rc_model_update(struct rc *rc, int bits);
void rc_judge_motion(struct rc *rc, const struct rc_motion *m);
void rc_judge_residual(struct rc *rc);

#endif /* RC_PRIV_H */
