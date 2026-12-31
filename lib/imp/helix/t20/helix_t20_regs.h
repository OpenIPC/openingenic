/* SPDX-License-Identifier: MIT */
/* Registers of the encoder that only T10 and T20 have, or have at another place. */
#ifndef HELIX_T20_REGS_H
#define HELIX_T20_REGS_H

#include "helix_regs.h"

/* the QP table, in on-chip memory */
#define SRAM_QP_TAB		0xc5800

/* motion of T20: position of the vector 0 to 15 in quarters, word 0 or 1 */
#define MCE_REF_Y_T20		0x50800
#define MCE_REF_C_T20		0x50804
#define MCE_LUMA_CTRL(p, n)	(0x50900 + 8 * (p) + 4 * (n))
#define MCE_CHROMA_CTRL(p, n)	(0x50980 + 8 * (p) + 4 * (n))
#define MCE_LUMA_TAP(p, n)	(0x50a00 + 16 * (p) + 4 * (n))
#define MCE_CHROMA_TAP(p, n)	(0x50b00 + 16 * (p) + 8 * (n))

/* motion of T10, an older block; 508xx and 50bxx are for the colours */
#define MCE_CTRL_T10		0x50000
#define MCE_CH1_STAT		0x50004
#define MCE_CH2_STAT		0x50804
#define MCE_VDMA_T10		0x5000c
#define MCE_GEOM_T10		0x50050
#define MCE_CHN_BA_T10		0x50054
#define MCE_CHN_SYNC_T10	0x50058
#define MCE_R5C			0x5005c
#define MCE_CH1_STRD		0x5004c
#define MCE_CH2_STRD		0x5084c
#define MCE_REF_Y_T10		0x50304
#define MCE_REF_C_T10		0x50b04
#define MCE_FILTER_T10(p, n)	(0x50d00 + 8 * (p) + 4 * (n))

#define VMAU_QUANT_T10(n)	(0x88040 + 4 * (n))
#define VMAU_DEQUANT_T10(n)	(0x88000 + 4 * (n))

#define DBLK_DHA		0x70000
#define DBLK_CTRL		0x70064
#define DBLK_VTR		0x70068
#define DBLK_GSIZE		0x70074
#define DBLK_GENDA		0x70078
#define DBLK_GPOS		0x7007c
#define DBLK_GPIC_STR		0x70080
#define DBLK_GPIC_YA		0x70084
#define DBLK_GPIC_CA		0x70088
#define DBLK_GP_ENDA		0x7008c

#endif /* HELIX_T20_REGS_H */
