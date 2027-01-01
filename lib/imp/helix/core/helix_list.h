/* SPDX-License-Identifier: MIT */
/*
 * The register lists of the Helix unit (T21, T23): one H.264 picture or one
 * JPEG picture in, pairs of words out.  Build with -DCHIP_T21 or -DCHIP_T23.
 *
 * What a field does is known from its register; "?" marks those of which only
 * the register and the bits are known.
 */
#ifndef HELIX_LIST_H
#define HELIX_LIST_H

#include <stdint.h>

#define H264_LIST_MAX	1056	/* pairs */
#define JPEG_LIST_MAX	660
#define H264_CTX_COUNT	460
#define JPEG_FMT_TILED	0

enum h264_slice_type { H264_SLICE_I, H264_SLICE_P };

struct h264_search {
	uint8_t edge_left, edge_right, edge_top, edge_bottom;	/* vectors may leave the picture */
	uint8_t chroma;			/* ? */
	uint8_t ref2;			/* a second reference is there */
	uint8_t skip_mode;		/* ?, the CABAC coder gets it too */
	uint8_t scale, half_range, quarter_range;
	uint8_t merge;
	uint8_t step_max;
	uint32_t mv_max_x, mv_max_y;
	uint8_t lambda_shift;
	/* large still areas are not searched */
	uint8_t still_en;
	uint32_t still_mode;		/* ? */
	uint8_t still_period_x, still_period_y, still_limit_x, still_limit_y;
	uint8_t r0_10, r0_11, r0_9;	/* ?, MCE_GLB_CTRL bit 10, 13:11, 9 */
	uint32_t r7c_0, r7c_16;		/* ? */
	uint8_t r0_22, r0_23, r0_27;	/* ? */
};

/* Names as in the mode decision registers of the kernel driver. */
struct h264_mode {
	uint32_t lambda[40];		/* 80198, ? */
	uint32_t type_mask;		/* allowed intra modes and more, 19 bits */
	uint32_t ac_mask;
	uint32_t cost[5];		/* ? */
	uint8_t sw[8];			/* ?, eight switches in CFG3, CFG5, CFG7 */
	uint8_t cost_bias_en, i4_bias, r4_24, i16_bias, l0_bias, r4_28, skip_bias;
	uint8_t ipmy_bias_en, ipmc_bias_en, ipm_bias_qp[2], ipm_bias[3];
	uint8_t csse_bias_en, csse_bias_qp[2], csse_bias[3];
	uint8_t lmd_bias_en, lmd_bias, fbc_ep;
	uint8_t jm_lambda2_en, inter_nei_en, skip_bias_en, info_en;
	uint8_t mvds_all, mvds_abs, mvs_all, mvs_abs;
	uint8_t dcm_en;
	uint32_t ysse_thr, csse_thr, dcm_param;
	uint8_t size_x, size_y;
	uint16_t iw_thr, mvr_thr1;
	uint32_t mvr_thr2, mvr_thr3;
	uint8_t r6_24, r6_28;		/* ? */
	uint8_t c0_bit[12];		/* 801c0 bits 0 to 11 */
	uint8_t c0_val[4];		/* and four values of four bits */
	uint8_t c0_28, c0_29;		/* c0_29 from offset 18b */
	uint8_t c8[8], c4[8], cc[6];	/* four bits each */
	uint8_t d4[8], d0[8];
	uint8_t r194;			/* six bits */
};

struct h264_region {
	uint8_t on;
	uint8_t relative;		/* qp is added to the picture's */
	uint8_t qp;
	uint32_t corners;		/* x0, y0, x1, y1 in macroblocks */
};

/* QP per macroblock from the texture of the picture (QPG, CRP) */
struct h264_texture {
	uint8_t qp, qp_max, qp_min;
	uint8_t tab_en;
	uint8_t map_en;			/* one QP per macroblock from a table */
	uint32_t map_words;
	const uint32_t *map;
	uint8_t en, r74_1, r74_2;
	uint8_t row_rc_7, row_rc_30, r74_14, r74_23;
	uint32_t thr[3];
	uint16_t thr3;
	int8_t offset[8];
	uint8_t level[5];
};

/* Rate control inside the picture, by units of some macroblocks. */
struct h264_row_rc {
	uint8_t mode;			/* bit 0: units, bit 1: rows; 0 off */
	uint8_t rows;
	uint8_t row_shift;		/* a line of the target table lasts 2^(n-1) rows */
	uint16_t unit_mbs, unit_count, unit_r39a;
	uint8_t r12c_8;
	uint32_t target, r16c, bits[3];
	uint8_t step[15];
	uint8_t qp[8];
	uint16_t thr[2];
	const uint32_t *mb_cost;	/* one word per macroblock */
	const uint32_t *targets;
};

/* Moving and still areas (SAS). */
struct h264_motion {
	uint8_t en;
	const uint32_t *map;		/* half a word per macroblock */
	uint8_t sw[4];			/* 3d8 to 3db */
	uint8_t shift, r16, r10, r11, r12, r24;
	uint8_t qp0, qp0_en, qp1, qp1_en, r_d0, qp2, qp3, qp2_en, qp3_en;
	uint8_t level[24];
	uint32_t thr[2];
	uint16_t count[6];
	uint8_t avg[4];
	uint8_t still_on, still_mode, still_val;
	uint8_t still_map_en;
	uint32_t still_words;
	const uint32_t *still_map;
	uint8_t still_a[6], still_b[6];
	uint8_t still_qp[4];
	uint8_t still_lim[3];
	uint8_t still_lvl0[2], still_lvl1[3], still_lvl2[3];
	uint16_t still_thr[4];
};

struct h264_filter {			/* b0000 */
	uint8_t en, r7, r1, r2, r4;
	uint8_t r18;			/* T23 only */
	uint16_t r1c, r20_0, r20_16;
};

struct h264_buffers {
	uint32_t rec_y, rec_c;
	uint32_t ref_y, ref_c, ref2_y, ref2_c;
	uint32_t raw_y, raw_c, raw_v;
	uint32_t raw_stride_y, raw_stride_c;
	uint8_t raw_format;		/* bits 4:2 of EFE_CTRL: 0 tiled, 8 NV12, 12 NV21 */
	uint8_t raw_r29e;
	uint32_t stream, stream_tab;	/* the stream; its address again for the table reader */
	uint32_t mb_qp, row_in, r4c, motion, still, r54;	/* physical */
	uint32_t *mb_qp_v, *row_in_v, *motion_v, *still_v;	/* the same, for us */
	/* second set, only without the shared buffer */
	uint32_t out_y, out_c, end_y, end_c;
	uint32_t vdma[4];
	uint32_t vdma_stride_y, vdma_stride_c;
};

/*
 * Reconstruction and reference in one buffer: each picture is written some
 * rows before the reference it is read from, and wraps around at the end.
 */
struct h264_share {
	uint8_t en;
	uint8_t margin;			/* rows of 64 lines between them, minus one */
	uint32_t count;			/* pictures since the last I picture */
};

struct h264_slice {
	uint8_t type;
	uint8_t mb_w, mb_h, first_row, last_row;
	int width, height;
	uint8_t qp;
	uint8_t chroma_qp_offset;
	uint8_t slice_start;		/* 1c8 */
	uint8_t tse, fmvp;		/* 1ca, 1cb: EFE_CTRL bits 31, 30 */
	uint8_t tab_r19;		/* 1c1, T23 only */
	uint32_t tab_r40;
	uint32_t dead_zone[4];		/* intra luma, inter luma, intra chroma, inter chroma */
	uint8_t scaling[2][64];		/* intra and inter, 8x8 in lines */
	uint8_t deblock;
	int8_t alpha_offset, beta_offset;
	const uint8_t *ctx;		/* preCtxState of H.264 9.3.1.1, 460 */
	uint8_t dcs_en, dcs_val;
	uint8_t ddma_r28, ref_plain;	/* 3a5, 3a6 */
	struct h264_search search;
	struct h264_mode mode;
	struct h264_region region[8];
	struct h264_texture tex;
	struct h264_row_rc row;
	struct h264_motion motion;
	struct h264_filter filter;
	struct h264_buffers buf;
	struct h264_share share;
};

/* Writes the list and copies the tables; returns the number of pairs. */
unsigned h264_list(uint32_t *list, const struct h264_slice *s);

struct jpeg_picture {
	const uint32_t *quant;		/* 256 words, from jpeg_quant_words() */
	uint32_t stream;
	uint32_t last_mcu;
	uint8_t restart;
	uint8_t format;			/* as raw_format; 0 tiled */
	uint32_t tile_y, tile_c;	/* tiled picture */
	uint32_t raw_y, raw_c, raw_v;	/* any other */
	uint32_t stride_y, stride_c;
	uint32_t mcu_w, mcu_h;
	uint32_t width, height;
};

unsigned jpeg_list(uint32_t *list, const struct jpeg_picture *p);

#endif /* HELIX_LIST_H */
