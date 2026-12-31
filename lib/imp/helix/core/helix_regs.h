/* SPDX-License-Identifier: MIT */
/*
 * Registers of the Helix unit that a register list sets.  Offsets from the
 * unit's base; the names are those of the kernel driver where it has one,
 * otherwise block and offset.
 */
#ifndef HELIX_REGS_H
#define HELIX_REGS_H

#include <stdint.h>

/* on-chip addresses, as the blocks of the unit see them */
#if defined CHIP_T10 || defined CHIP_T20 || defined CHIP_T21 || defined CHIP_T30 || defined CHIP_T41
#define HELIX_BASE		0x13200000
#else
#define HELIX_BASE		0x13100000
#endif
#define SRAM_TOPPA		(HELIX_BASE + 0xc4000)
#define SRAM_TOPMV		(HELIX_BASE + 0xc4800)
#define SRAM_MAU_CHAIN		(HELIX_BASE + 0xc4c00)
#define SRAM_DBLK_CHAIN		(HELIX_BASE + 0xc5000)
#define SRAM_ME_CHAIN		(HELIX_BASE + 0xc5400)
#define SRAM_SDE_CHAIN		(HELIX_BASE + 0xc5600)
#define SRAM_COEF		(HELIX_BASE + 0xc0000)
#define SRAM_RAW		(HELIX_BASE + 0xf0000)
#define SRAM_END_WORD		(HELIX_BASE + 0xffffc)

/* T41 has the JPEG core and the picture input alone, at other places */
#ifdef CHIP_T41
#define EFE_BASE		0xa0000
#define JPGC_BASE		0xb0000
#define HELIX_RC0000		0xf0000
#else
#define EFE_BASE		0x40000
#define JPGC_BASE		0xe0000
#define HELIX_RC0000		0xc0000
#endif

/* scheduler */
#define SCH_SCHC		0x00060
#define SCH_BND			0x00064
#define SCH_SCHG0		0x00068
#define SCH_CH_LAST		0x0007c
/* address of a scheduler register for the blocks that report to it */
#define SCH_SYNC(n)		(HELIX_BASE + 0x70 + 4 * (n))

/* list DMA, also the plain copy of the reference */
#define VDMA_LOCK		0x10000
#define VDMA_UNLK		0x10004
#define VDMA_TASKRG		0x10008
#define VDMA_TASKST		0x1000c
#define VDMA_STRIDE		0x10010
#define VDMA_REF_Y		0x10014
#define VDMA_REF_C		0x10018
#define VDMA_REF_STRIDE		0x1001c
#define VDMA_R20		0x10020
#define VDMA_R24		0x10024
#define VDMA_REF2_Y		0x10028
#define VDMA_REF2_C		0x1002c

/* tables in memory */
#define TAB_CTRL		0x30000
#define TAB_STREAM		0x30004
#define TAB_MB_QP		0x30018
#define TAB_ROW_IN		0x3001c
#define TAB_R24			0x30024
#define TAB_R40			0x30040
#define TAB_ROW_IN2		0x30048
#define TAB_R4C			0x3004c
#define TAB_MOTION		0x30050
#define TAB_R54			0x30054
#define TAB_STILL		0x30058

/* picture input */
#define EFE_CTRL		(EFE_BASE + 0x000)
#define EFE_GEOM		(EFE_BASE + 0x004)
#define EFE_COEF_BA		(EFE_BASE + 0x00c)
#define EFE_RAWY_SBA		(EFE_BASE + 0x010)
#define EFE_RAWC_SBA		(EFE_BASE + 0x014)
#define EFE_TOPMV_BA		(EFE_BASE + 0x018)
#define EFE_TOPPA_BA		(EFE_BASE + 0x01c)
#define EFE_MECHN_BA		(EFE_BASE + 0x020)
#define EFE_MAUCHN_BA		(EFE_BASE + 0x024)
#define EFE_DBLKCHN_BA		(EFE_BASE + 0x028)
#define EFE_SDECHN_BA		(EFE_BASE + 0x02c)
#define EFE_RAW_DBA		(EFE_BASE + 0x030)
#define EFE_RAWV_SBA		(EFE_BASE + 0x034)
#define EFE_RAW_STRD		(EFE_BASE + 0x038)
#define EFE_ROI_MAX_QP		(EFE_BASE + 0x040)
#define EFE_ROI_INFO(n)		(EFE_BASE + 0x044 + 4 * (n))
#define EFE_ROI_POS(n)		(EFE_BASE + 0x04c + 4 * (n))
#define EFE_QP_GEN_TAB		(EFE_BASE + 0x06c)
#define EFE_QPG_CTRL		(EFE_BASE + 0x074)
#define EFE_CRP_CTRL		(EFE_BASE + 0x078)
#define EFE_CRP_THR(n)		(EFE_BASE + 0x07c + 4 * (n))
#define EFE_CRP_MB_OFST(n)	(EFE_BASE + 0x08c + 4 * (n))
#define EFE_SAS_THDG2		(EFE_BASE + 0x0ac)
#define EFE_SAS_MB_OFST(n)	(EFE_BASE + 0x0b0 + 4 * (n))
#define EFE_SAS_QP		(EFE_BASE + 0x0bc)
#define EFE_SAS_CTRL		(EFE_BASE + 0x0c0)
#define EFE_SAS_CLASS_QP	(EFE_BASE + 0x0c4)
#define EFE_SAS_LEVEL(n)	(EFE_BASE + 0x0c8 + 4 * (n))
#define EFE_SAS_THR(n)		(EFE_BASE + 0x0d4 + 4 * (n))
#define EFE_SAS_COUNT(n)	(EFE_BASE + 0x0dc + 4 * (n))
#define EFE_SAS_STILL(n)	(EFE_BASE + 0x0e8 + 4 * (n))
#define EFE_SSAD		(EFE_BASE + 0x108)
#define EFE_DCS			(EFE_BASE + 0x10c)
#define EFE_CQP_OFST		(EFE_BASE + 0x120)
#define EFE_ROW_BU		(EFE_BASE + 0x128)
#define EFE_ROW_CTRL		(EFE_BASE + 0x12c)
#define EFE_ROW_SIZE		(EFE_BASE + 0x130)
#define EFE_ROW_BITS(n)		(EFE_BASE + 0x134 + 4 * (n))
#define EFE_ROW_TARGET		(EFE_BASE + 0x140)
#define EFE_ROW_STEP(n)		(EFE_BASE + 0x144 + 4 * (n))
#define EFE_ROW_QP(n)		(EFE_BASE + 0x158 + 4 * (n))
#define EFE_ROW_THR(n)		(EFE_BASE + 0x164 + 4 * (n))
#define EFE_ROW_R16C		(EFE_BASE + 0x16c)
#define EFE_R170		(EFE_BASE + 0x170)
#define EFE_R174		(EFE_BASE + 0x174)

/* motion */
#define MCE_GLB_CTRL		0x50000
#define MCE_COMP_CTRL		0x50010
#define MCE_ESTI_CTRL		0x50040
#define MCE_MRGI		0x50044
#define MCE_MVR			0x50048
#define MCE_FSC			0x5004c
#define MCE_FRM_SIZE		0x50060
#define MCE_FRM_STRD		0x50064
#define MCE_SLC_SPOS		0x50068
#define MCE_REF_Y		0x5006c
#define MCE_REF_C		0x50070
#define MCE_REF2_Y		0x50074
#define MCE_REF2_C		0x50078
#define MCE_R7C			0x5007c
#define MCE_TMV_BA		0x50104
#define MCE_CHN_SYNC		0x50108
#define MCE_CHN_BA		0x5010c
#define MCE_RAW_Y		0x50110
#define MCE_RAW_C		0x50114

/* output of the reconstruction */
#define DDMA_CTRL		0x60000
#define DDMA_GEOM		0x60004
#define DDMA_Y			0x60008
#define DDMA_C			0x6000c
#define DDMA_STRIDE		0x60010
#define DDMA_BASE_Y		0x60014
#define DDMA_BASE_C		0x60018
#define DDMA_END_Y		0x6001c
#define DDMA_END_C		0x60020

#define DBLK_PARA		0x7005c
#define DBLK_TRIG		0x70060

/* mode decision, transform, quantiser */
#define VMAU_NCCHN_ADDR		0x8000c
#define VMAU_TOP_BASE		0x80028
#define VMAU_CTX		0x8002c
#define VMAU_MD_CFG0		0x80030
#define VMAU_MD_CFG1		0x80034
#define VMAU_MD_CFG2		0x80038
#define VMAU_MD_CFG3		0x8003c
#define VMAU_GBL_RUN		0x80040
#define VMAU_GBL_CTR		0x80044
#define VMAU_VIDEO_TYPE		0x80050
#define VMAU_Y_GS		0x80054
#define VMAU_DEC_DONE		0x80058
#define VMAU_ENC_DONE		0x8005c
#define VMAU_DEADZONE		0x80078
#define VMAU_ACMASK		0x8007c
#define VMAU_MD_CFG4		0x800d8
#define VMAU_MD_CFG5		0x800dc
#define VMAU_MD_CFG6		0x800fc
#define VMAU_MD_CFG7		0x80114
#define VMAU_MD_CFG8		0x80118
#define VMAU_MD_CFG9		0x8011c
#define VMAU_COEF_CTX		0x80174
#define VMAU_R194		0x80194
#define VMAU_LAMBDA		0x80198
#define VMAU_DEADZONE2		0x8019c
#define VMAU_R1C0		0x801c0
#define VMAU_R1C4		0x801c4
#define VMAU_R1C8		0x801c8
#define VMAU_R1CC		0x801cc
#define VMAU_R1D0		0x801d0
#define VMAU_R1D4		0x801d4
#define VMAU_R1E0		0x801e0
#define VMAU_R1E4		0x801e4
#define VMAU_QUANT		0x80800	/* 64 words */
#define VMAU_DEQUANT		0x80900	/* 32 words */

/* CABAC coder */
#define SDE_STAT		0x90000
#define SDE_SL_CTRL		0x90004
#define SDE_SL_GEOM		0x90008
#define SDE_GL_CTRL		0x9000c
#define SDE_CODEC_ID		0x90010
#define SDE_CFG0		0x90014
#define SDE_CFG1		0x90018
#define SDE_CFG2		0x9001c
#define SDE_CFG3		0x90020
#define SDE_CFG4		0x90024
#define SDE_CFG5		0x90028
#define SDE_CTX			0x92000	/* 460 words */

/* reads the reference and the picture for the search for moving areas */
#define IPF_CTRL		0xb0000
#define IPF_SIZE		0xb0004
#define IPF_RAW_Y		0xb0008
#define IPF_RAW_C		0xb000c
#define IPF_STRIDE		0xb0010
#define IPF_REF_Y		0xb0014
#define IPF_REF_C		0xb0018
#define IPF_R1C			0xb001c
#define IPF_R20			0xb0020
#define IPF_BASE_Y		0xb0030
#define IPF_BASE_C		0xb0034

/* JPEG */
#define JPGC_TRIG		(JPGC_BASE + 0x000)
#define JPGC_GLBI		(JPGC_BASE + 0x004)
#define JPGC_STAT		(JPGC_BASE + 0x008)
#define JPGC_BSA		(JPGC_BASE + 0x00c)
#define JPGC_P0A		(JPGC_BASE + 0x010)
#define JPGC_P1A		(JPGC_BASE + 0x014)
#define JPGC_NMCU		(JPGC_BASE + 0x028)
#define JPGC_NRSM		(JPGC_BASE + 0x02c)
#define JPGC_P0C		(JPGC_BASE + 0x030)
#define JPGC_P1C		(JPGC_BASE + 0x034)
#define JPGC_P2C		(JPGC_BASE + 0x038)
#define JPGC_MAX_BS		(JPGC_BASE + 0x068)
#define JPGC_QMEM		(JPGC_BASE + 0x1400)	/* 256 words */
#define JPGC_HUFE		(JPGC_BASE + 0x1800)	/* 384 words */

/* A list is pairs of words: the value, then where it goes. */
#define LIST_REG		0x80000000u
#define LIST_LAST		0x40000000u

struct list {
	uint32_t *p;
};

static inline void put(struct list *l, uint32_t reg, uint32_t val)
{
	l->p[0] = val;
	l->p[1] = LIST_REG | reg;
	l->p += 2;
}

static inline void put_last(struct list *l, uint32_t reg, uint32_t val)
{
	put(l, LIST_LAST | reg, val);
}

/* the low n bits of v at bit pos */
static inline uint32_t bits(uint32_t v, int n, int pos)
{
	return (v & ((1u << n) - 1)) << pos;
}

#endif /* HELIX_REGS_H */
