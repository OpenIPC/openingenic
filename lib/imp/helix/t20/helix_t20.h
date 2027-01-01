/* SPDX-License-Identifier: MIT */
/*
 * The register lists of T10 and T20: the picture for the encoder, and the
 * settings of the noise unit that works on it first. JPEG pictures take
 * jpeg_list() of ../core/helix_list.h.
 *
 * One library serves both chips, so both are always built.
 */
#ifndef HELIX_T20_H
#define HELIX_T20_H

#include <stdbool.h>
#include <stdint.h>

#include "helix_list.h"

struct ncu_params;

/* pairs of words; on T20 the QP table is part of the list */
#define H264_T10_LIST_MAX	635
#define H264_T20_LIST_MAX(map_words) (755 + (map_words))

/*
 * What only these chips have, beside struct h264_slice; "?" as there.
 * Of struct h264_slice they use the geometry, qp to fmvp, ctx, dcs, region[],
 * the filter's settings, and of buf rec, ref, raw and stream; T20 also
 * search, mode and the QP table of tex. Everything else is not looked at.
 */
struct h264_t20 {
	uint8_t r50_3, r50_4;		/* ?, VMAU_VIDEO_TYPE bits 3 and 4, also in MD_CFG0 */
	uint8_t r30_11, r30_10;		/* ?, VMAU_MD_CFG0 */
	uint8_t deblock_r1;		/* ?, DBLK_CTRL bits 2:1 */
};

struct h264_t10 {
	uint8_t scaling[4][16];		/* intra luma, inter luma, intra chroma, inter chroma; 1 to 255 */
	uint8_t deblock_r4;		/* ?, DBLK_CTRL bit 4 */
	uint8_t deblock_r1;
};

/* These write the list and return the number of pairs. */
unsigned h264_list_t10(uint32_t *list, const struct h264_slice *s, const struct h264_t10 *x);
unsigned h264_list_t20(uint32_t *list, const struct h264_slice *s, const struct h264_t20 *x);

#define NCU_LIST_PAIRS	50		/* what the kernel driver takes, the unused ones 0 */

struct ncu_picture {
	uint32_t width, height;
	uint32_t raw;			/* physical; Y, the colours follow at once */
	uint32_t out;			/* the result, which the encoder reads */
	uint32_t noise;			/* what the unit remembers from picture to picture */
	bool first;			/* there is no result of a picture before */
};

/* {register, value}, the other way round than the encoder's list */
void ncu_list(uint32_t list[2 * NCU_LIST_PAIRS], const struct ncu_picture *p, const struct ncu_params *n);

/*
 * Marks the blocks of 32x32 that differ from the picture before by more than
 * limit per pixel. The marks are a picture of 3 times the width and height with
 * half a byte per pixel, width * height / 2 * 9 bytes. Nothing in the library
 * calls it.
 */
void ncu_mark_changes(uint8_t *mark, const uint8_t *before, const uint8_t *now,
		      int width, int height, int limit);

#endif /* HELIX_T20_H */
