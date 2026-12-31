/* SPDX-License-Identifier: MIT */
/*
 * Command record of the T41 encoder core: 0x400 words of 32 bits per slice.  The notation is that of avpu_cmd.h,
 * which includes this file.
 *
 * Words 0-ff go with the first pass, 200-2ff with the second (entropy coding of AVC on more than one core).
 * From word 170 on the core writes the status of the first pass, from word 370 on that of the second.
 * TEMPLATE: the same for the whole channel, set once by ChanParamToCmdRegs; the slice parameters leave it alone.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef AVPU_CMD_T41_H
#define AVPU_CMD_T41_H

#define AVPU_CMD_WORDS	0x400
#define AVPU_CMD_SIZE	0x1000
#define AVPU_ENC2_OFFSET	0x800		/* bytes: second pass in the record */
#define AVPU_STATUS_OFFSET	0x5c0		/* bytes: status, from the start of either pass */
#define AVPU_STATUS_SIZE	0xb0
#define AVPU_STATUS2_SIZE	8

/* word 0: format */
#define CMD_CODEC		0x00, 0, 3	/* [A] TEMPLATE: 0 AVC, 1 HEVC */
#define CMD_LOG2_MIN_TU		0x00, 8, 2	/* [A] TEMPLATE: -2 */
#define CMD_LOG2_MAX_TU		0x00, 10, 2	/* [A] TEMPLATE: -2 */
#define CMD_LOG2_MIN_CU		0x00, 20, 3	/* [A] TEMPLATE: -4, signed */
#define CMD_LOG2_MAX_CU		0x00, 24, 3	/* [A] TEMPLATE: -4, signed */
#define CMD_LOWLAT_INT		0x00, 30, 1	/* [B] interrupt per slice */
#define CMD_LAST		0x00, 31, 1	/* [A] last record of the chain for this core */

#define CMD_WIDTH8		0x01, 0, 11	/* [A] width / 8, -1 */
#define CMD_HEIGHT8		0x01, 16, 11	/* [A] height / 8, -1 */

/* word 2: pictures */
#define CMD_REC_COMPRESSED	0x02, 1, 1	/* [B] TEMPLATE: AL_OPT_COMPRESS */
#define CMD_MMA			0x02, 2, 1	/* [B] references in rings */
#define CMD_LUMA_DEPTH		0x02, 8, 4	/* [A] TEMPLATE: bits per sample - 8 */
#define CMD_CHROMA_DEPTH	0x02, 12, 4	/* [A] TEMPLATE */
#define CMD_CHROMA_MODE		0x02, 16, 2	/* [A] TEMPLATE: 0 4:0:0, 1 4:2:0, 2 4:2:2 */

/* word 3: tools */
#define CMD_QP_DELTA_DEPTH	0x03, 0, 3	/* [A] diff_cu_qp_delta_depth */
#define CMD_MAX_MERGE		0x03, 4, 3	/* [A] HEVC MaxNumMergeCand */
#define CMD_CABAC_INIT		0x03, 8, 2	/* [A] TEMPLATE: cabac_init_idc */
#define CMD_CABAC		0x03, 10, 1	/* [A] TEMPLATE: 1 CABAC, 0 CAVLC */
#define CMD_ONE_PASS		0x03, 11, 1	/* [A] first pass writes the final stream; also selects the status words */
#define CMD_LOWLAT_SYNC		0x03, 12, 1	/* [B] */
#define CMD_COL_FROM_L0		0x03, 23, 1	/* [B] collocated_from_l0 */
#define CMD_DISABLE_INTRA	0x03, 26, 1	/* [C] picture flag bit 3 */
#define CMD_PCM			0x03, 27, 1	/* [C] TEMPLATE: bit 11 of the encoding tools */
#define CMD_TEMPORAL_MVP	0x03, 30, 1	/* [B] */
#define CMD_TRANSFO_SKIP	0x03, 31, 1	/* [B] TEMPLATE */

#define CMD_SLICE_SIZE		0x04, 0, 16	/* [A] target size of a slice in bytes, 0 off */
#define CMD_SLICE_MARGIN	0x04, 16, 8	/* [B] */
#define CMD_NUM_LCU		0x05, 0, 20	/* [A] -1; this word and the next only with ONE_PASS */
#define CMD_TAIL		0x06, 0, 24	/* [A] CAVLC: last bits of the slice header */
#define CMD_TAIL_BITS		0x06, 24, 5	/* [A] their number */

/* words 8-d: order counts */
#define CMD_POC			0x08, 0, 32	/* [A] */
#define CMD_REF_A_POC		0x09, 0, 32	/* [A] */
#define CMD_REF_B_POC		0x0a, 0, 32	/* [A] */
#define CMD_COL_POC		0x0b, 0, 32	/* [A] */
#define CMD_COL_REF_A_POC	0x0c, 0, 32	/* [A] */
#define CMD_COL_REF_B_POC	0x0d, 0, 32	/* [A] */

/* words 18-1d: slice */
#define CMD_CB_SLICE_OFFSET	0x18, 0, 5	/* [A] TEMPLATE: signed */
#define CMD_CR_SLICE_OFFSET	0x18, 8, 5	/* [A] TEMPLATE: signed */
#define CMD_HIGH_FREQ		0x18, 15, 1	/* [B] TEMPLATE */
#define CMD_QP			0x18, 16, 8	/* [A] */
#define CMD_RDO_COST_MODE	0x18, 24, 1	/* [B] */
#define CMD_TILE		0x18, 27, 1	/* [A] TEMPLATE */
#define CMD_SLICE_TYPE		0x18, 28, 2	/* [A] 0 B, 1 P, 2 I */
#define CMD_PLAIN		0x18, 30, 1	/* [B] skipped picture */
#define CMD_DEPENDENT		0x18, 31, 1	/* [A] */
#define CMD_TC_OFFSET		0x19, 0, 5	/* [A] signed */
#define CMD_BETA_OFFSET		0x19, 8, 6	/* [A] signed */
#define CMD_SAO_LUMA		0x19, 16, 1	/* [B] HEVC */
#define CMD_SAO_CHROMA		0x19, 17, 1	/* [B] HEVC */
#define CMD_LF_DISABLE		0x19, 18, 1	/* [A] */
#define CMD_LF_X_SLICE		0x19, 19, 1	/* [A] TEMPLATE */
#define CMD_CORE		0x19, 20, 2	/* [A] */
#define CMD_R19_22		0x19, 22, 1	/* [C] always 0 */
#define CMD_SPATIAL_DIRECT	0x19, 30, 1	/* [B] */
#define CMD_FIRST_X		0x1a, 0, 10	/* [A] first LCU of the slice */
#define CMD_FIRST_Y		0x1a, 12, 10	/* [A] */
#define CMD_REF_A_LT		0x1a, 22, 1	/* [A] long-term reference */
#define CMD_REF_B_LT		0x1a, 23, 1	/* [A] */
#define CMD_NUM_REF_L0		0x1a, 24, 4	/* [A] -1 */
#define CMD_NUM_REF_L1		0x1a, 28, 4	/* [A] -1 */
#define CMD_LAST_X		0x1b, 0, 10	/* [A] last LCU */
#define CMD_REF_A_USED		0x1b, 10, 1	/* [A] */
#define CMD_REF_B_USED		0x1b, 11, 1	/* [A] */
#define CMD_LAST_Y		0x1b, 12, 10	/* [A] */
#define CMD_REF_A_LT2		0x1b, 22, 1	/* [C] AL_TRefInfo.bRefALongTermFlag */
#define CMD_REF_B_LT2		0x1b, 23, 1	/* [C] */
#define CMD_REF_A_IDX		0x1b, 24, 4	/* [A] place in the list */
#define CMD_REF_B_IDX		0x1b, 28, 4	/* [A] */
#define CMD_CB_PIC_OFFSET	0x1c, 0, 5	/* [A] signed */
#define CMD_CR_PIC_OFFSET	0x1c, 5, 5	/* [A] signed */
#define CMD_COL_REF_B_LT	0x1c, 11, 1	/* [A] AVC */
#define CMD_COL_MODE		0x1c, 15, 1	/* [B] AVC: reference 0 of the co-located picture is in list 0; HEVC: NoBackwardPred */
#define CMD_COL_REF_A_LT	0x1c, 18, 1	/* [A] AVC */
#define CMD_STRONG_INTRA	0x1c, 18, 1	/* [B] TEMPLATE, HEVC */
#define CMD_CONST_INTRA		0x1c, 19, 1	/* [A] TEMPLATE */
#define CMD_WEIGHTED_PRED	0x1c, 20, 1	/* [B] TEMPLATE */
#define CMD_MAX_LCU_BITS	0x1d, 0, 18	/* [B] */

/* words 20-22: tile, place of the core in the picture */
#define CMD_SLICE_COLS		0x20, 0, 10	/* [A] LCUs of this core, -1 */
#define CMD_SLICE_ROWS		0x20, 12, 10	/* [A] -1 */
#define CMD_TILE_LEFT		0x20, 24, 1	/* [B] neighbours that exist */
#define CMD_TILE_TOP_LEFT	0x20, 25, 1	/* [B] */
#define CMD_TILE_TOP_RIGHT	0x20, 26, 1	/* [B] */
#define CMD_TILE_TOP		0x20, 27, 1	/* [B] */
#define CMD_TILE_RIGHT		0x20, 28, 1	/* [B] */
#define CMD_LF_X_TILE		0x20, 31, 1	/* [A] TEMPLATE */
#define CMD_ENTRY_X		0x21, 0, 10	/* [A] first LCU of this core */
#define CMD_ENTRY_Y		0x21, 12, 10	/* [A] */
#define CMD_ME_RANGE_X		0x21, 24, 3	/* [B] / 8, -1 */
#define CMD_FIX_PREDICTOR	0x21, 27, 1	/* [B] TEMPLATE */
#define CMD_ME_RANGE_Y		0x21, 28, 3	/* [B] / 8, -1 */
#define CMD_TILE_X		0x22, 0, 10	/* [A] first column */
#define CMD_TILE_COLS		0x22, 12, 10	/* [A] -1 */
#define CMD_NUM_CORE		0x22, 24, 2	/* [A] -1 */
#define CMD_CORE_BEFORE		0x22, 30, 1	/* [B] WPP */
#define CMD_CORE_AFTER		0x22, 31, 1	/* [B] */

/* addresses: the low word of two; the others are set by the scheduler */
#define CMD_SRD_ADDR		0x38		/* [B] */
#define CMD_SRD_THRESHOLD	0x3a, 0, 8	/* [B] static region: below it a block counts as unchanged */
#define CMD_SRD			0x3a, 28, 1	/* [B] */
#define CMD_REF_A_MAP_U		0x4a		/* [B] maps of the compressed pictures */
#define CMD_REF_A_MAP_V		0x4c		/* [B] */
#define CMD_REF_B_MAP_U		0x56		/* [B] */
#define CMD_REF_B_MAP_V		0x58		/* [B] */
#define CMD_REC_MAP_U		0x78		/* [B] */
#define CMD_REC_MAP_V		0x7a		/* [B] */
#define CMD_NO_REC		0x82, 0, 1	/* [A] reconstruction not written */
#define CMD_NO_MV		0x82, 1, 1	/* [A] */
#define CMD_STREAM_AVAIL	0x8d, 0, 32	/* [A] what is left of the stream buffer */

/* words 98, 99: tables and vectors */
#define CMD_QP_TABLE		0x98, 0, 1	/* [A] */
#define CMD_AUTO_QP		0x98, 1, 1	/* [B] */
#define CMD_AUTO_QP_LOAD	0x98, 2, 1	/* [B] */
#define CMD_QP_TABLE_REL	0x98, 3, 1	/* [A] */
#define CMD_CUSTOM_LDA		0x98, 4, 1	/* [B] */
#define CMD_LDA_LOAD		0x98, 5, 1	/* [B] */
#define CMD_SCALING_LIST	0x98, 6, 1	/* [A] TEMPLATE */
#define CMD_SCL_LOAD		0x98, 7, 1	/* [A] */
#define CMD_CLIP_MV		0x99, 0, 1	/* [B] */
#define CMD_CLIP_X		0x99, 1, 10	/* [B] / 64, -1 */
#define CMD_CLIP_Y		0x99, 13, 10	/* [B] / 8, -1 */

/* words b0-b5: rate control in the core */
#define CMD_RC_ROWS		0xb0, 0, 6	/* [B] -1 */
#define CMD_RC_COLS		0xb0, 6, 10	/* [B] -1 */
#define CMD_RC_R0_16		0xb0, 16, 8	/* [C] only read */
#define CMD_RC_R5		0xb0, 26, 1	/* [C] */
#define CMD_RC_R4		0xb0, 27, 1	/* [C] */
#define CMD_RC_R3		0xb0, 28, 1	/* [C] */
#define CMD_RC_STORE		0xb0, 29, 1	/* [B] */
#define CMD_RC_LOAD		0xb0, 30, 1	/* [B] */
#define CMD_RC_FIRST		0xb0, 31, 1	/* [B] */
#define CMD_RC_TARGET		0xb1, 0, 24	/* [B] bits per unit */
#define CMD_RC_CORE		0xb1, 28, 2	/* [B] */
#define CMD_RC_LEFT_CORE	0xb1, 30, 1	/* [B] */
#define CMD_RC_RIGHT_CORE	0xb1, 31, 1	/* [B] */
#define CMD_RC_MAX_BITS		0xb2, 0, 24	/* [B] */
#define CMD_RC_LEVEL		0xb2, 24, 8	/* [B] / 0x8000, -1 */
#define CMD_RC_MIN_QP		0xb3, 0, 8	/* [B] */
#define CMD_RC_MAX_QP		0xb3, 8, 8	/* [B] */
#define CMD_RC_START_QP		0xb3, 16, 8	/* [B] */
#define CMD_RC_MIN_START_QP	0xb3, 24, 8	/* [B] */
#define CMD_RC_STEP		0xb4, 0, 16	/* [B] / 8 */
#define CMD_RC_R24_20		0xb4, 20, 8	/* [C] */
#define CMD_RC_R1D		0xb4, 30, 1	/* [C] */
#define CMD_RC_SCENE		0xb4, 31, 1	/* [B] */
#define CMD_HWRC		0xb5, 0, 1	/* [B] use these words */

#define CMD_GDR_POS		0xc0, 0, 10	/* [B] */
#define CMD_GDR_MODE		0xc0, 28, 2	/* [B] */

/* words 170-: status of the first pass */
#define STA_BYTES		0x170, 0, 30	/* [A] stream bytes; with two passes, bytes of the data between */
#define STA_LCU_OVERFLOW	0x170, 31, 1	/* [B] */
#define STA_BINS		0x171, 0, 32	/* [B] */
#define STA_BITS_RES		0x172, 0, 32	/* [B] */
#define STA_4X4_RES		0x173, 0, 32	/* [B] */
#define STA_INTRA		0x174, 0, 32	/* [B] */
#define STA_SKIP		0x175, 0, 32	/* [B] */
#define STA_CU8			0x176, 0, 32	/* [B] */
#define STA_CU16		0x177, 0, 32	/* [B] */
#define STA_CU32		0x178, 0, 32	/* [B] */
#define STA_CU64		0x179, 0, 16	/* [B] */
#define STA_TAG_SIZE		0x179, 16, 16	/* [C] */
#define STA_SUM_CPLX		0x17a, 0, 32	/* [B] */
#define STA_SUM_QP		0x17b, 0, 28	/* [B] */
#define STA_MIN_QP		0x17c, 0, 8	/* [A] */
#define STA_MAX_QP		0x17c, 8, 8	/* [A] */
#define STA_NUM_SLICES		0x17c, 16, 16	/* [B] */
#define STA_R17D		0x17d		/* [C] seven words, sums for the vendor's rate control */
#define STA_SUM_A		0x184		/* [C] 64 bits, low word first */
#define STA_SUM_B		0x186		/* [C] */

/* words 200-205: second pass */
#define CMD2_MAX_LCU_BITS	0x200, 0, 14	/* [B] */
#define CMD2_HEADER_SIZE	0x200, 16, 10	/* [A] */
#define CMD2_LOWLAT_INT		0x200, 30, 1	/* [B] */
#define CMD2_LAST		0x200, 31, 1	/* [A] */
#define CMD2_TRANSFO_8X8	0x201, 1, 1	/* [A] TEMPLATE */
#define CMD2_DIRECT_8X8		0x201, 2, 1	/* [B] TEMPLATE */
#define CMD2_CONST_INTRA	0x201, 3, 1	/* [A] TEMPLATE */
#define CMD2_NUM_CORE		0x201, 4, 2	/* [A] -1 */
#define CMD2_CABAC_INIT		0x201, 8, 2	/* [A] TEMPLATE */
#define CMD2_CABAC		0x201, 10, 1	/* [A] TEMPLATE */
#define CMD2_ONE_PASS		0x201, 11, 1	/* [A] */
#define CMD2_QP			0x201, 16, 6	/* [A] */
#define CMD2_CHROMA_MODE	0x201, 24, 2	/* [A] */
#define CMD2_SLICE_TYPE		0x201, 28, 2	/* [A] */
#define CMD2_CORES		0x202, 0, 8	/* [B] cores of the picture, one bit each */
#define CMD2_LUMA_DEPTH		0x202, 24, 4	/* [A] bits per sample - 8 */
#define CMD2_CHROMA_DEPTH	0x202, 28, 4	/* [A] */
#define CMD2_FIRST_Y		0x203, 0, 10	/* [A] */
#define CMD2_WIDTH		0x203, 12, 10	/* [A] in macroblocks, -1 */
#define CMD2_NUM_REF_L0		0x203, 24, 4	/* [A] -1 */
#define CMD2_NUM_REF_L1		0x203, 28, 4	/* [A] -1 */
#define CMD2_NUM_LCU		0x204, 0, 20	/* [A] -1 */
#define CMD2_TAIL		0x205, 0, 24	/* [A] as word 6 */
#define CMD2_TAIL_BITS		0x205, 24, 5	/* [A] */

/* words 370, 371: status of the second pass */
#define STA2_BYTES		0x370, 0, 30	/* [A] */
#define STA2_LCU_OVERFLOW	0x370, 31, 1	/* [B] */
#define STA2_BINS		0x371, 0, 32	/* [B] */

/*
 * JPEG: written to the registers of the core instead of memory.  Only the words listed in core.c are.
 */
#define JPG_CHROMA_MODE		0, 0, 2		/* [A] 0 4:0:0, 1 4:2:0, 2 4:2:2 */
#define JPG_R0_2		0, 2, 1		/* [C] bit 0 of the source mode */
#define JPG_R0_8		0, 8, 1		/* [C] */
#define JPG_LOSSLESS		0, 9, 1		/* [B] */
#define JPG_DENSITY_UNIT	0, 12, 2	/* [B] JFIF units */
#define JPG_RESTART		0, 16, 16	/* [B] restart interval */
#define JPG_HEIGHT		1, 0, 16	/* [A] -1 */
#define JPG_WIDTH		1, 16, 16	/* [A] -1 */
#define JPG_DENSITY_Y		2, 0, 16	/* [B] */
#define JPG_DENSITY_X		2, 16, 16	/* [B] */
#define JPG_PITCH		0xd, 0, 18	/* [A] luma */
#define JPG_PITCH_C		0xe, 0, 18	/* [A] chroma, the same */
#define JPG_STA			0x170		/* [B] status word, then bytes */

/*
 * Registers
 */
#define AVPU_REG_UID		0
#define AVPU_REG_ID		4
#define AVPU_REG_DATE		8
#define AVPU_REG_REV		0xc
#define AVPU_ID			0x71000260
#define AVPU_REG_CORE_ON	0x10		/* [C] bit 16 + core */
#define AVPU_REG_IRQ_MASK	0x14		/* [A] */
#define AVPU_REG_IRQ_PEND	0x18		/* [A] write 1 to clear */
#define AVPU_CORE(n)		(((n) + 1) * 0x1000)
/* for the first pass; 0x800 further on for the second */
#define AVPU_CORE_CMD		0x00		/* [A] address of the record chain, 64 bits */
#define AVPU_CORE_STATUS	0x08		/* [A] address for the status, 64 bits */
#define AVPU_CORE_STRIDE	0x10		/* [B] size of a record, twice 16 bits */
#define AVPU_CORE_START		0x18		/* [A] 1 JPEG, 2 pass */
#define AVPU_CORE_BUSY		0x1c		/* [A] bit 1 */
#define AVPU_CORE_ENC2		0x800
#define AVPU_CORE_RESET		0x28		/* [A] */
#define AVPU_CORE_CLOCK		0x2c		/* [B] low two bits: 0 off, 1 on, 2 during a reset */
#define AVPU_CORE_JPG_STA	0x600		/* [B] two words: ?, bytes */
#define AVPU_CORE_SUM_QP	0x62c		/* [B] status word 17b of the slice under way */
#define AVPU_IRQ_ENC1(core)	((core) * 2)
#define AVPU_IRQ_ENC2(core)	((core) * 2 + 1)
#define AVPU_IRQ_COUNT		32
#endif
