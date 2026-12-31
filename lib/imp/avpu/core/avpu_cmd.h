/* SPDX-License-Identifier: MIT */
/*
 * Command record of the T31 and T40 encoder core (AVPU): 128 words of 32 bits.  T41: avpu_cmd_t41.h
 *
 * Each field: word, lowest bit, width; then the meaning.  How sure the meaning is:
 *   [A] certain: seen in what the value is computed from and in the stream or the buffers
 *   [B] from the name of the setting it comes from; its effect was not measured
 *   [C] position and source known, meaning open
 * Positions and widths are all certain: they were compared with the original bit by bit.
 * "-1": stored minus one.  Bits that no field names are left as they are; the channel
 * manager clears a record before its first use.
 *
 * Words 0-26 and 96-111 go with the first pass (motion search, reconstruction, and entropy
 * coding if ONE_PASS), 27-31 and 58-63 with the second pass (entropy coding of AVC on more
 * than one core).  32-63 and 100-111 are addresses and sizes, 65-89 and 121-122 are written
 * by the core.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef AVPU_CMD_H
#define AVPU_CMD_H
#include <stdint.h>

#ifdef CHIP_T41
#include "avpu_cmd_t41.h"
#else
#define AVPU_CMD_WORDS	128
#define AVPU_CMD_SIZE	512

/* word 0: format */
#define CMD_R0_0		0, 0, 3		/* [C] always 1 */
#define CMD_R0_4		0, 4, 3		/* [C] always 1 */
#define CMD_LOG2_MIN_TU		0, 8, 2		/* [A] -2 */
#define CMD_LOG2_MAX_TU		0, 10, 2	/* [A] -2; AVC: 1 allows the 8x8 transform */
#define CMD_LOG2_MIN_CU		0, 20, 3	/* [A] -4, signed: 7 is a CU of 8 */
#define CMD_LOG2_MAX_CU		0, 24, 3	/* [A] -4, signed: size of the LCU */
#define CMD_CODEC		0, 28, 2	/* [A] 0 AVC, 1 HEVC; 3 [C] */
#define CMD_LAST		0, 31, 1	/* [A] last record of the chain for this core */

/* word 1: picture size */
#define CMD_WIDTH8		1, 0, 11	/* [A] width / 8, -1 */
#define CMD_HEIGHT8		1, 12, 11	/* [A] height / 8, -1 */
#define CMD_LUMA_DEPTH4		1, 24, 4	/* [A] bits per sample, as is; see LUMA_DEPTH */
#define CMD_CHROMA_DEPTH4	1, 28, 4	/* [A] */

/* word 2: tools */
#define CMD_QP_DELTA_DEPTH	2, 0, 3		/* [A] diff_cu_qp_delta_depth; not 0 if the QP changes inside a slice */
#define CMD_SRC_COMPRESSED	2, 3, 1		/* [A] source needs the maps of words 100, 101 */
#define CMD_MAX_MERGE		2, 4, 3		/* [A] HEVC MaxNumMergeCand */
#define CMD_CABAC_INIT		2, 8, 2		/* [A] cabac_init_idc */
#define CMD_CABAC		2, 10, 1	/* [A] 1 CABAC, 0 CAVLC */
#define CMD_ONE_PASS		2, 11, 1	/* [A] first pass writes the final stream; also selects the status words */
#define CMD_R2_13		2, 13, 1	/* [C] always 1 */
#define CMD_GMV			2, 14, 1	/* [B] use the global motion vectors of words 96, 97 */
#define CMD_REC_COMPRESSED	2, 15, 1	/* [B] reconstruction and references compressed, maps in words 55-57, 103-105 */
#define CMD_LUMA_DEPTH		2, 16, 2	/* [A] bits per sample - 8 */
#define CMD_CHROMA_DEPTH	2, 18, 2	/* [A] */
#define CMD_CHROMA_MODE		2, 20, 2	/* [A] 0 4:0:0, 1 4:2:0, 2 4:2:2 */
#define CMD_COL_FROM_L0		2, 23, 1	/* [B] collocated_from_l0; another flag for codec 3 */
#define CMD_DISABLE_INTRA	2, 26, 1	/* [C] picture flag bit 3 */
#define CMD_R2_27		2, 27, 1	/* [C] bit 11 of the encoding tools */
#define CMD_TEMPORAL_MVP	2, 30, 1	/* [B] always 1 */
#define CMD_TRANSFO_SKIP	2, 31, 1	/* [B] */

/* word 3: slice */
#define CMD_CB_SLICE_OFFSET	3, 0, 5		/* [A] signed, slice_cb_qp_offset */
#define CMD_CR_SLICE_OFFSET	3, 8, 5		/* [A] signed */
#define CMD_HIGH_FREQ		3, 15, 1	/* [C] bit 13 of the encoding options */
#define CMD_QP			3, 16, 8	/* [A] slice QP */
#define CMD_RDO_COST_MODE	3, 24, 1	/* [C] bit 18 of the encoding options */
#define CMD_WPP			3, 26, 1	/* [A] entropy_coding_sync */
#define CMD_TILE		3, 27, 1	/* [A] */
#define CMD_SLICE_TYPE		3, 28, 2	/* [A] 0 B, 1 P, 2 I */
#define CMD_PLAIN		3, 30, 1	/* [C] set for a picture with flag 0x100 (skipped or loaded picture) */
#define CMD_DEPENDENT		3, 31, 1	/* [B] dependent slice */

/* word 4: loop filter */
#define CMD_TC_OFFSET		4, 0, 5		/* [A] signed, slice_tc_offset_div2, alpha for AVC */
#define CMD_BETA_OFFSET		4, 8, 6		/* [A] signed, slice_beta_offset_div2 */
#define CMD_LF_DISABLE		4, 18, 1	/* [A] */
#define CMD_LF_X_SLICE		4, 19, 1	/* [A] filter across slices */
#define CMD_CORE		4, 20, 2	/* [C] number of this core */

/* words 5, 6: slice area, addresses as column and row of LCUs */
#define CMD_FIRST_X		5, 0, 10	/* [A] first LCU of the slice */
#define CMD_FIRST_Y		5, 12, 10	/* [A] */
#define CMD_REF_A_LT		5, 22, 1	/* [B] reference A is a long-term one */
#define CMD_REF_B_LT		5, 23, 1	/* [B] */
#define CMD_NUM_REF_L0		5, 24, 4	/* [A] -1 */
#define CMD_NUM_REF_L1		5, 28, 4	/* [A] -1 */
#define CMD_LAST_X		6, 0, 10	/* [A] last LCU of the slice */
#define CMD_REF_A_USED		6, 10, 1	/* [B] */
#define CMD_REF_B_USED		6, 11, 1	/* [B] */
#define CMD_LAST_Y		6, 12, 10	/* [A] */
#define CMD_REF_A_LT2		6, 22, 1	/* [B] reference A is marked long-term in the request; CMD_REF_A_LT comes from its picture */
#define CMD_REF_B_LT2		6, 23, 1	/* [B] same for B */
#define CMD_REF_A_IDX		6, 24, 4	/* [B] index of reference A in its list */
#define CMD_REF_B_IDX		6, 28, 4	/* [B] */

/* words 7, 8: this core's part and motion search */
#define CMD_SLICE_COLS		7, 0, 10	/* [A] LCU columns of this core, -1 */
#define CMD_SLICE_ROWS		7, 12, 10	/* [A] LCU rows, -1 */
#define CMD_TILE_LEFT		7, 24, 1	/* [B] neighbour tiles of other cores in the same picture */
#define CMD_TILE_TOP_LEFT	7, 25, 1	/* [B] */
#define CMD_TILE_TOP_RIGHT	7, 26, 1	/* [B] */
#define CMD_TILE_TOP		7, 27, 1	/* [B] */
#define CMD_TILE_RIGHT		7, 28, 1	/* [B] not the last core */
#define CMD_LF_X_TILE		7, 31, 1	/* [A] filter across tiles */
#define CMD_ENTRY_X		8, 0, 10	/* [A] first LCU of this core */
#define CMD_ENTRY_Y		8, 12, 10	/* [A] */
#define CMD_ME_RANGE_X		8, 24, 3	/* [A] samples / 8, -1; 0 becomes 7 */
#define CMD_FIX_PREDICTOR	8, 27, 1	/* [B] search around a fixed predictor */
#define CMD_ME_RANGE_Y		8, 28, 3	/* [A] samples / 8, -1 */

/* word 9: QP and control buffers */
#define CMD_CB_PIC_OFFSET	9, 0, 5		/* [A] signed, chroma_qp_index_offset or pps_cb_qp_offset */
#define CMD_CR_PIC_OFFSET	9, 5, 5		/* [A] signed */
#define CMD_COL_REF_B_LT	9, 11, 1	/* [B] AVC only: L1 reference of the co-located picture is long-term */
#define CMD_COL_MODE		9, 15, 1	/* [B] AVC: first reference of the co-located picture is in L0; HEVC: no reference is later in time; not written for codec 3 */
#define CMD_HWRC		9, 16, 1	/* [A] rate control inside the core, words 20-24 are valid */
#define CMD_R9_17		9, 17, 1	/* [C] always 0 */
#define CMD_COL_REF_A_LT	9, 18, 1	/* [B] AVC: same for its L0 reference; HEVC: always 1 */
#define CMD_CONST_INTRA		9, 19, 1	/* [A] constrained_intra_pred */
#define CMD_R9_20		9, 20, 1	/* [C] always 0 */
#define CMD_NO_REC		9, 22, 1	/* [B] do not store the reconstruction */
#define CMD_NO_MV		9, 23, 1	/* [B] do not store the motion vectors */
#define CMD_QP_TABLE_REL	9, 24, 1	/* [B] QP table holds differences to the slice QP */
#define CMD_QP_TABLE		9, 25, 1	/* [A] one QP per LCU from word 35 */
#define CMD_AUTO_QP		9, 26, 1	/* [A] QP by the activity of a block, limits from word 39 */
#define CMD_AUTO_QP_LOAD	9, 27, 1	/* [B] load these limits */
#define CMD_CUSTOM_LDA		9, 28, 1	/* [A] lambdas from word 39 */
#define CMD_LDA_LOAD		9, 29, 1	/* [B] */
#define CMD_SCALING_LIST	9, 30, 1	/* [A] */
#define CMD_SCL_LOAD		9, 31, 1	/* [B] */

/* words 10-19 */
#define CMD_MAX_LCU_BITS	10, 0, 16	/* [B] limit of an LCU; more is reported as LCU overflow */
#define CMD_R10_16		10, 16, 16	/* [C] T40: (width / 64) * (height / 8) * channel 16 bits at 46 / 100 */
#define CMD_TILE_X		11, 0, 10	/* [A] first LCU column of the tile */
#define CMD_TILE_COLS		11, 12, 10	/* [A] LCU columns of the tile, -1 */
#define CMD_NUM_CORE		11, 24, 2	/* [A] -1 */
#define CMD_CORE_BEFORE		11, 30, 1	/* [B] WPP: another core codes the row above */
#define CMD_CORE_AFTER		11, 31, 1	/* [B] WPP: another core codes the row below */
#define CMD_POC			12, 0, 32	/* [A] */
#define CMD_REF_A_POC		13, 0, 32	/* [A] */
#define CMD_REF_B_POC		14, 0, 32	/* [A] */
#define CMD_COL_POC		15, 0, 32	/* [B] of the picture whose vectors are used */
#define CMD_COL_REF_A_POC	16, 0, 32	/* [B] what that picture referred to */
#define CMD_COL_REF_B_POC	17, 0, 32	/* [B] */
#define CMD_CLIP_X		18, 0, 10	/* [B] range of the vectors: samples / 64, -1 */
#define CMD_CLIP_Y		18, 12, 10	/* [B] samples / 8, -1 */
#define CMD_R18_24		18, 24, 4	/* [C] T40: a number from 4 to 128, -1 */
#define CMD_CLIP_MV		18, 30, 1	/* [B] force the vectors into the picture */
#define CMD_R18_31		18, 31, 1	/* [C] T40 */
/* word 19: T40, only for one kind of core */
#define CMD_R19_0		19, 0, 8	/* [C] */
#define CMD_R19_8		19, 8, 8	/* [C] always 0 */
#define CMD_COL64_FIRST		19, 16, 8	/* [B] columns of the tile in units of 64 samples */
#define CMD_COL64_LAST		19, 24, 8	/* [B] */

/* words 20-24: rate control inside the core, written only with CMD_HWRC */
#define CMD_RC_ROWS		20, 0, 6	/* [B] LCU rows of a unit, -1 */
#define CMD_RC_COLS		20, 6, 10	/* [B] LCU columns of a unit, -1 */
#define CMD_RC_R20_16		20, 16, 8	/* [C] never written, only read back */
#define CMD_RC_R5		20, 26, 1	/* [C] always 1 */
#define CMD_RC_R4		20, 27, 1	/* [C] always 0 */
#define CMD_RC_R3		20, 28, 1	/* [C] always 1 */
#define CMD_RC_STORE		20, 29, 1	/* [B] leave the state in word 45's buffer */
#define CMD_RC_LOAD		20, 30, 1	/* [B] take it from there */
#define CMD_RC_FIRST		20, 31, 1	/* [B] start from RC_LEVEL */
#define CMD_RC_TARGET		21, 0, 24	/* [B] target bits of a unit */
#define CMD_RC_CORE		21, 28, 2	/* [B] */
#define CMD_RC_LEFT_CORE	21, 30, 1	/* [B] another core works to the left */
#define CMD_RC_RIGHT_CORE	21, 31, 1	/* [B] */
#define CMD_RC_MAX_BITS		22, 0, 24	/* [B] bits of a unit at the maximum rate */
#define CMD_RC_LEVEL		22, 24, 8	/* [B] start level / 0x8000, -1 */
#define CMD_RC_MIN_QP		23, 0, 6	/* [B] */
#define CMD_RC_MAX_QP		23, 8, 6	/* [B] */
#define CMD_RC_START_QP		23, 16, 6	/* [B] */
#define CMD_RC_MIN_START_QP	23, 24, 6	/* [B] */
#define CMD_RC_STEP		24, 0, 16	/* [C] a sixteenth of the target, / 8 */
#define CMD_RC_R24_20		24, 20, 8	/* [C] 4 * width / columns of a unit + 1 */
#define CMD_RC_R1D		24, 30, 1	/* [C] always 1 */
#define CMD_RC_SCENE		24, 31, 1	/* [C] first picture after a scene change or the start */

/* words 25, 26 */
#define CMD_SLICE_SIZE		25, 0, 16	/* [B] close the slice before so many bytes, 0: no limit */
#define CMD_SLICE_MARGIN	25, 16, 8	/* [C] 32 with a limit */
#define CMD_GDR_POS		26, 0, 10	/* [B] row or column of the intra refresh */
#define CMD_GDR_MODE		26, 28, 2	/* [B] 0 off, vertical, horizontal */

/* words 27-31: second pass */
#define CMD2_MAX_LCU_BITS	27, 0, 13	/* [B] */
#define CMD2_HEADER_SIZE	27, 16, 10	/* [A] bytes of the slice header the driver has written */
#define CMD2_LUMA_DEPTH		27, 28, 2	/* [A] -8 */
#define CMD2_CHROMA_DEPTH	27, 30, 2	/* [A] */
#define CMD2_TRANSFO_8X8	28, 1, 1	/* [A] transform_8x8_mode_flag */
#define CMD2_R28_2		28, 2, 1	/* [C] always 1; direct_8x8_inference by its place */
#define CMD2_CONST_INTRA	28, 3, 1	/* [A] */
#define CMD2_NUM_CORE		28, 4, 2	/* [A] -1 */
#define CMD2_CABAC_INIT		28, 8, 2	/* [A] */
#define CMD2_CABAC		28, 10, 1	/* [A] */
#define CMD2_ONE_PASS		28, 11, 1	/* [A] */
#define CMD2_QP			28, 16, 6	/* [A] */
#define CMD2_CHROMA_MODE	28, 24, 2	/* [A] */
#define CMD2_SLICE_TYPE		28, 28, 2	/* [A] */
#define CMD2_FIRST_Y		29, 0, 10	/* [A] macroblock row the slice starts in */
#define CMD2_WIDTH		29, 12, 10	/* [A] picture width in macroblocks, -1 */
#define CMD2_NUM_REF_L0		29, 24, 4	/* [A] -1 */
#define CMD2_NUM_REF_L1		29, 28, 4	/* [A] -1 */
#define CMD2_NUM_LCU		30, 0, 20	/* [A] macroblocks of the slice, -1 */
#define CMD2_TAIL_BITS		30, 24, 5	/* [A] CAVLC: bits of the header the core has to write first */
#define CMD2_TAIL		31, 0, 32	/* [A] these bits, right-aligned */

/* words 32-63: buffers (physical addresses) */
#define CMD_SRC_Y		32, 0, 32	/* [A] */
#define CMD_SRC_C		33, 0, 32	/* [A] */
#define CMD_SRC_PITCH		34, 0, 18	/* [A] */
#define CMD_SRC_R19		34, 19, 1	/* [C] */
#define CMD_SRC_FORMAT		34, 28, 3	/* [B] order of the samples, tiled or raster */
#define CMD_SRC_10BIT		34, 31, 1	/* [B] */
#define CMD_QP_TABLE_ADDR	35, 0, 32	/* [A] */
#define CMD_REC_Y		36, 0, 32	/* [A] */
#define CMD_REC_C		37, 0, 32	/* [A] */
#define CMD_REC_PITCH		38, 0, 18	/* [A] also of the references */
#define CMD_REC_R19		38, 19, 1	/* [C] */
#define CMD_REC_FORMAT		38, 28, 3	/* [B] */
#define CMD_REC_10BIT		38, 31, 1	/* [B] */
#define CMD_TABLES		39, 0, 32	/* [A] lambdas, scaling lists and auto QP limits */
#define CMD_REF_A_Y		40, 0, 32	/* [A] */
#define CMD_REF_A_C		41, 0, 32	/* [A] */
#define CMD_REF_B_Y		42, 0, 32	/* [A] */
#define CMD_REF_B_C		43, 0, 32	/* [A] */
#define CMD_MV_COL		44, 0, 32	/* [A] vectors of the co-located picture, after their 0x100 byte header */
#define CMD_HWRC_ADDR		45, 0, 32	/* [A] state of the rate control, 0x1420 bytes per core */
#define CMD_MV			46, 0, 32	/* [A] vectors of this picture */
#define CMD_WPP_ADDR		47, 0, 32	/* [A] table of the sizes of slices or rows, written by the core */
#define CMD_STREAM		48, 0, 32	/* [A] stream buffer */
#define CMD_STREAM_SIZE		49, 0, 32	/* [A] */
#define CMD_STREAM_OFFSET	50, 0, 32	/* [A] where to start in it */
#define CMD_STREAM_AVAIL	51, 0, 32	/* [A] what is left, multiple of 32 */
#define CMD_INTER_MAP		52, 0, 32	/* [B] output of the first of two passes: index */
#define CMD_INTER_DATA		53, 0, 32	/* [B] and data */
#define CMD_INTER_OFFSET	54, 0, 32	/* [B] of this core in it */
#define CMD_REC_MAP_Y		55, 0, 32	/* [B] maps of the compressed pictures */
#define CMD_REF_A_MAP_Y		56, 0, 32	/* [B] */
#define CMD_REF_B_MAP_Y		57, 0, 32	/* [B] */
#define CMD2_INTER_MAP		58, 0, 32	/* [B] input of the second pass */
#define CMD2_INTER_DATA		59, 0, 32	/* [B] */
#define CMD2_STREAM		60, 0, 32	/* [A] */
#define CMD2_STREAM_SIZE	61, 0, 32	/* [A] */
#define CMD2_STREAM_OFFSET	62, 0, 32	/* [A] */
#define CMD2_STREAM_AVAIL	63, 0, 32	/* [A] */

/* words 65-89: status of the first pass */
#define STA_BYTES		65, 0, 30	/* [A] stream bytes; with two passes, bytes of the data between */
#define STA_LCU_OVERFLOW	65, 31, 1	/* [B] */
#define STA_BINS		66, 0, 32	/* [B] */
#define STA_BITS_RES		67, 0, 32	/* [B] bits of the residuals */
#define STA_4X4_RES		68, 0, 32	/* [B] 4x4 blocks with a residual */
#define STA_INTRA		69, 0, 32	/* [B] intra blocks of 8x8 */
#define STA_SKIP		71, 0, 32	/* [B] skipped blocks of 8x8 */
#define STA_CU8			72, 0, 32	/* [B] coding units by size */
#define STA_CU16		73, 0, 32	/* [B] */
#define STA_CU32		74, 0, 32	/* [B] */
#define STA_CU64		75, 0, 16	/* [B] */
#define STA_TAG_SIZE		75, 16, 16	/* [C] */
#define STA_SUM_CPLX		76, 0, 32	/* [B] */
#define STA_SUM_QP		77, 0, 28	/* [B] */
#define STA_MIN_QP		78, 0, 8	/* [A] */
#define STA_MAX_QP		78, 8, 8	/* [A] */
#define STA_NUM_SLICES		78, 16, 16	/* [B] */
#define STA_ESTIM_BYTES		79, 0, 32	/* [B] */
#define STA_R80			80, 0, 32	/* [C] words 80-85: sums for the vendor's rate control */
#define STA_SUM_A_HI		86, 0, 32	/* [C] */
#define STA_SUM_A_LO		87, 0, 32	/* [C] */
#define STA_SUM_B_HI		88, 0, 32	/* [C] */
#define STA_SUM_B_LO		89, 0, 32	/* [C] */

/* T40 */
#define STA_R92			92, 0, 32	/* [C] */
#define STA_R93			93, 0, 32	/* [C] */
#define STA_R98			98, 0, 32	/* [C] */
#define STA_R99			99, 0, 32	/* [C] */

/* words 96-111 */
#define CMD_GMV_A_X		96, 0, 16	/* [B] global motion, signed */
#define CMD_GMV_A_Y		96, 16, 16	/* [B] */
#define CMD_GMV_B_X		97, 0, 16	/* [B] */
#define CMD_GMV_B_Y		97, 16, 16	/* [B] */
#define CMD_SRC_MAP_Y		100, 0, 32	/* [B] */
#define CMD_SRC_MAP_C		101, 0, 32	/* [B] */
#define CMD_REC_MAP_C		103, 0, 32	/* [B] */
#define CMD_REF_A_MAP_C		104, 0, 32	/* [B] */
#define CMD_REF_B_MAP_C		105, 0, 32	/* [B] */
#define CMD_SRD_THRESHOLD	110, 0, 8	/* [B] static region: below it a block counts as unchanged */
#define CMD_SRD			110, 28, 1	/* [B] */
#define CMD_SRD_ADDR		111, 0, 32	/* [B] */

/* words 121, 122: status of the second pass */
#define STA2_BYTES		121, 0, 30	/* [A] */
#define STA2_INTER_OVERFLOW	121, 30, 1	/* [B] */
#define STA2_LCU_OVERFLOW	121, 31, 1	/* [B] */
#define STA2_BINS		122, 0, 32	/* [B] */

/*
 * JPEG: eleven words, written to the registers of the core instead of memory
 */
#define JPG_WORDS		11
#define JPG_CHROMA_MODE		0, 0, 2		/* [A] 0 4:0:0, 1 4:2:0, 2 4:2:2 */
#define JPG_COMPONENTS		0, 4, 2		/* [B] number of components: 1 for 4:0:0, 3 otherwise */
#define JPG_R0_8		0, 8, 1		/* [C] always 1 */
#define JPG_LOSSLESS		0, 9, 1		/* [B] always 0 */
#define JPG_DENSITY_UNIT	0, 12, 2	/* [B] JFIF units, channel byte 60 */
#define JPG_RESTART		0, 16, 16	/* [B] restart interval, channel 16 bits at 5e */
#define JPG_HEIGHT		1, 0, 16	/* [A] -1 */
#define JPG_WIDTH		1, 16, 16	/* [A] -1 */
#define JPG_DENSITY_Y		2, 0, 16	/* [B] channel 16 bits at 64 */
#define JPG_DENSITY_X		2, 16, 16	/* [B] channel 16 bits at 62 */
#define JPG_PITCH		3, 0, 16	/* [A] of the source */
#define JPG_SRC_Y		4, 0, 32	/* [A] */
#define JPG_SRC_C		5, 0, 32	/* [A] */
#define JPG_TABLES		6, 0, 32	/* [A] quantiser and Huffman tables */
#define JPG_STREAM		7, 0, 32	/* [A] */
#define JPG_STREAM_SIZE		8, 0, 32	/* [A] */
#define JPG_STREAM_OFFSET	9, 0, 32	/* [A] */
#define JPG_STREAM_AVAIL	10, 0, 32	/* [A] */

/*
 * Registers
 */
#define AVPU_REG_UID		0x8000
#define AVPU_REG_ID		0x8004
#define AVPU_REG_DATE		0x8008
#define AVPU_REG_REV		0x800c
#ifdef CHIP_T40
#define AVPU_ID			0x72000760
#else
#define AVPU_ID			0x72000460
#endif
#define AVPU_REG_WPP		0x820c		/* [C] 0 after a picture that failed in WPP mode */
#define AVPU_REG_IRQ_MASK	0x8014		/* [A] */
#define AVPU_REG_IRQ_PEND	0x8018		/* [A] write 1 to clear */
#define AVPU_REG_R54		0x8054		/* [C] 0x80 at the start, T31 */
#define AVPU_CORE(n)		(0x8200 + (n) * 0x200)
#define AVPU_CORE_JPG_STA	0x30		/* [B] three words: ?, bytes, bit 1 overflow */
#define AVPU_CORE_SUM_QP	0x134		/* [B] status word 77 of the slice under way */
#define AVPU_CORE_CMD		0x1e0		/* [A] physical address of the record chain */
#define AVPU_CORE_START		0x1e4		/* [A] AVPU_UNIT_x */
#define AVPU_CORE_RESET		0x1f0		/* [A] AVPU_UNIT_x */
#define AVPU_CORE_CLOCK		0x1f4		/* [B] low two bits: 1 on, 0 off */
#define AVPU_CORE_BUSY		0x1f8		/* [A] bit 1 first pass, bit 4 second pass */
#define AVPU_IRQ_ENC1(core)	((core) * 4)
#define AVPU_IRQ_ENC2(core)	((core) * 4 + 2)
#ifdef CHIP_T40
#define AVPU_IRQ_COUNT		32
#else
#define AVPU_IRQ_COUNT		20
#endif
#endif

static inline uint32_t cmd_get(const uint32_t *rec, int word, int shift, int width)
{
	return rec[word] >> shift & 0xffffffffu >> (32 - width);
}

static inline int32_t cmd_gets(const uint32_t *rec, int word, int shift, int width)
{
	return (int32_t)(rec[word] << (32 - width - shift)) >> (32 - width);
}

static inline void cmd_set(uint32_t *rec, int word, int shift, int width, uint32_t value)
{
	uint32_t mask = 0xffffffffu >> (32 - width) << shift;

	rec[word] = (rec[word] & ~mask) | (value << shift & mask);
}
#endif
