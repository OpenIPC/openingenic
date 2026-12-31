/* SPDX-License-Identifier: MIT */
/*
 * The register lists of T30: a picture for the H.264 unit or for the H.265
 * unit. JPEG pictures take jpeg_list() of ../core/helix_list.h.
 *
 * What a field does is known from its register; "?" marks those of which only
 * the register and the bits are known.
 */
#ifndef HELIX_T30_H
#define HELIX_T30_H

#include <stdint.h>

#include "helix_list.h"
#include "helix_t20.h"

#define T30_REGIONS		16

/* pairs of words; the tables are part of the list */
#define H264_T30_LIST_MAX(map_words, still_words) (785 + (map_words) + (still_words))
#define H265_LIST_MAX(map_words)	(575 + 2 * (map_words))

/* QP by moving and still areas */
struct t30_areas {
	uint16_t thr[6];
	uint8_t level[5];
};

/*
 * What T30 has beside struct h264_slice and struct h264_t20. Of h264_slice it
 * uses what T20 uses except region[]; of tex also the classes, of mode also
 * the thresholds of CFG6 to CFG9.
 */
struct h264_t30 {
	struct h264_region region[T30_REGIONS];
	int8_t r74_4, r74_7, r74_14;		/* ?, QPG_CTRL, signed */
	uint8_t r74_3;
	uint8_t crp_level[3];
	uint8_t cfg1_10;			/* ?, MD_CFG1 bit 10 */
	uint32_t thr6;				/* ?, MD_CFG6 */
	uint8_t r7_0, r7_4;
	uint16_t r7_8;
	uint16_t r8_0;
	uint32_t r8_15, r9;
	struct t30_areas areas;
	int8_t area_qp[8];
	/* a word of flags per still area; only P pictures with a history */
	int history;				/* used from 2 up */
	uint8_t still_mode;
	const uint32_t *still_map;
	uint32_t still_words;			/* at most 127 */
	uint32_t still_thr[3];
	uint32_t still_r14;			/* ? */
	uint8_t mosaic_en, mosaic[4];		/* deblocking of mosaics */
};

unsigned h264_list_t30(uint32_t *list, const struct h264_slice *s, const struct h264_t20 *x,
		       const struct h264_t30 *t);

enum h265_slice_type { H265_SLICE_P = 1, H265_SLICE_I = 2 };	/* slice_type of the standard */

#define H265_CTX_COUNT		153

/* one way to choose an intra mode: a switch and five values, 70014 to 70024 */
struct h265_intra {
	uint8_t on, v[5];
};

/* a switch and four bits, MD_CFG2 to MD_CFG4 */
struct h265_bias {
	uint8_t on, value;
};

struct h265_slice {
	uint8_t type;
	uint16_t width, height;
	uint8_t qp;
	uint8_t raw_format;
	uint32_t raw_y, raw_c, rec_y, rec_c, ref_y, ref_c, stream;
	uint16_t raw_stride_y, raw_stride_c, rec_stride_y, rec_stride_c, ref_stride_y, ref_stride_c;
	const uint8_t *ctx;		/* the states of all contexts, H265_CTX_COUNT */

	uint8_t dqp_en;			/* cu_qp_delta_enabled_flag */
	uint8_t r37;			/* ?, DT_CFG0 and the filter */
	uint8_t efe_r8;			/* ?, two bits; narrow pictures have 3 */
	struct h264_region region[T30_REGIONS];

	/* syntax of the slice, in the coder and the filters */
	uint8_t r110;			/* ?, DT_CFG1, DBLK_GLB_CTRL bits 0 and 1 */
	uint8_t sao, sao_luma, sao_chroma;	/* ?, SDE_CFG0 bits 15 to 17 */
	uint8_t merge_cand;		/* ?, three bits */
	uint8_t r119, wpp;		/* ? */
	uint8_t r118;			/* depth of the blocks with a QP of their own */
	uint8_t filter_r6;		/* ? */
	uint8_t beta, tc;		/* ?, DBLK_FLT_PARA */

	/* blocks the search and the mode decision may use, each 0 or 1 */
	uint8_t pu64;
	uint8_t pu32[3], pu16[3], pu8;
	uint8_t merge32, merge16, merge8;
	uint8_t intra;			/* bit 0: 8x8, 1: 16x16, 2: 32x32 */
	uint8_t half_range, quarter_range, scale;
	uint8_t esti_29, esti_30, esti_31;	/* ? */

	struct h265_intra ipred[4];
	uint8_t ipred_r15, ipred_r28, ipred_r8;	/* ?, IPRED_CTRL */
	uint8_t ipred_fast;		/* ?, IPRED_CTRL bit 4 */
	uint8_t ipred_r0, ipred_r3, ipred_r6;	/* ?, IPRED_MOD_CTRL */
	uint8_t ipred_r30;		/* ?, IPRED_SLV_MODE bit 30 */
	uint8_t r38000_21, r38000_31;	/* ? */

	uint8_t cfg2_1, cfg2_3, cfg2_9, cfg2_29;	/* ?, two bits each */
	struct h265_bias cfg2[3], cfg3[4], cfg4[3];
	uint8_t cfg3_7;
	uint8_t cfg4_20, cfg4_24;
	uint8_t cfg5_0, cfg5_2;
	uint8_t cost[4][2][16];		/* ?, MD_SCFG; entry i starts at bit i of its half */
	uint8_t rcfg_en, rcfg_period, rcfg_20;
	uint16_t rcfg[4];
	uint8_t table_words;		/* at most 64 */
	const uint32_t *table;

	/* QP by texture */
	uint8_t qp_max, qp_min;
	uint8_t crp_sizes;		/* bits 7:4: 1 to 3, which sizes of blocks */
	uint8_t crp_en, crp_r6, crp_r7;
	uint16_t crp_thr[7][2];
	int8_t crp_qp16[8], crp_qp32[8];
	uint8_t crp_level[4];
	uint16_t map_words;
	const uint32_t *map;
	/* QP by moving and still areas */
	uint16_t area_thr0[3];		/* 9, 10 and 13 bits */
	uint16_t area_thr1[3], area_thr2[6];
	int8_t area_qp16[7], area_qp32[7];
};

unsigned h265_list(uint32_t *list, const struct h265_slice *s);

#endif /* HELIX_T30_H */
