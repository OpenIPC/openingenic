/* SPDX-License-Identifier: MIT */
/*
 * Rate control of the Helix H.265 encoder of the T30, on the state of vpu_rc_t30.h.
 * The register list of ../t30 takes the parameters as they are here.
 */
#ifndef VPU_RC_T30_H265_H
#define VPU_RC_T30_H265_H

#include "helix_t30.h"
#include "vpu_rc_t30.h"

#define RC30_H265_ROWS	64
#define RC30_H265_MAP	17		/* words; larger pictures than 1920x1088 have no map */

/* One for each picture the caller has in hand.  Zero it once. */
struct rc30_h265_unit {
	struct h265_slice s;
	uint32_t rows[RC30_H265_ROWS];
	uint32_t map[RC30_H265_MAP];
};

/*
 * Settings as they come from the application.  What is over a limit is changed in *cfg
 * and stays so for the next call, as in the original: a rate cut for 5 pictures a second
 * does not come back with 25.  qp_first and super_* of rc_cfg are not used.  Call it
 * before the first picture and before the IDR picture that follows a change.  The first
 * call wants a zeroed struct rc30, later ones the same.
 */
void rc30_h265_setup(struct rc30 *rc, struct rc_cfg *cfg);
/*
 * Fills all of u->s but the sizes, the addresses, raw_format, ctx, r37, wpp and r118.
 * rc->type is the type of the picture and u->s.qp its QP.
 */
void rc30_h265_start(struct rc30 *rc, int intra, struct rc30_h265_unit *u);
/* Reads the statistics of a picture; the bits are the caller's. */
void rc30_h265_read(const struct rc30 *rc, uint32_t (*read_reg)(void *ctx, uint32_t reg), void *ctx, struct rc30_stats *st);
/* 1: too large, encode again with the new parameters, then call again. */
int rc30_h265_end(struct rc30 *rc, const struct rc30_stats *st, struct rc30_h265_unit *u);

#endif /* VPU_RC_T30_H265_H */
