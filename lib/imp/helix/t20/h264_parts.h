/* SPDX-License-Identifier: MIT */
/* Parts of the H.264 list of T20 that the list of T30 has as well. */
#ifndef H264_PARTS_H
#define H264_PARTS_H

#include "helix_regs.h"
#include "helix_t20.h"

/* where in the on-chip memory the blocks keep what they tell each other */
struct h264_sram {
	uint32_t top_mv, top_pa, me, mau, dblk, sde;
};

extern const struct h264_sram h264_sram_t20;

void h264_put_input(struct list *l, const struct h264_slice *s, const struct h264_sram *m);
void h264_put_statistics(struct list *l, const struct h264_slice *s);
/* esti: the fixed bits of MCE_ESTI_CTRL */
void h264_put_search_t20(struct list *l, const struct h264_slice *s, uint32_t esti);
/* more bits for VMAU_GBL_CTR and VMAU_MD_CFG1 */
void h264_put_mode_t20(struct list *l, const struct h264_slice *s,
		       const struct h264_t20 *x, uint32_t gbl_ctr, uint32_t cfg1);
void h264_put_mode_contexts(struct list *l, const struct h264_slice *s);
void h264_put_deblock(struct list *l, const struct h264_slice *s,
		      const struct h264_sram *m, uint32_t r1, uint32_t r4);
void h264_put_cabac(struct list *l, const struct h264_slice *s, const struct h264_sram *m);
void h264_put_start(struct list *l, const struct h264_slice *s);

#endif /* H264_PARTS_H */
