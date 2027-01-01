/* SPDX-License-Identifier: MIT */
/* Rate control of the T30: what H.264 and H.265 share. */
#ifndef RC_T30_PRIV_H
#define RC_T30_PRIV_H

#include "vpu_rc_t30.h"

/* A picture: its type, QP and target; then its bits. */
void rc30_choose_qp(struct rc30 *rc, int intra);
int rc30_too_large(struct rc30 *rc, uint32_t bits, uint8_t *coded_qp);	/* 1: again, with the new QP */
void rc30_account(struct rc30 *rc, const struct rc30_stats *st, uint8_t coded_qp);

#endif /* RC_T30_PRIV_H */
