/* SPDX-License-Identifier: MIT */
/* What the library writes itself of an H.265 stream on T30: parameter sets, SEI, slice headers, NAL units. */
#ifndef H265_HDR_H
#define H265_HDR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { H265_NAL_P = 1, H265_NAL_IDR = 19, H265_NAL_VPS = 32, H265_NAL_SPS, H265_NAL_PPS, H265_NAL_SEI = 39 };
#define H265_POC_BITS		8

struct h265_seq {
	int profile;			/* 1 Main, 3 Main Still Picture */
	int level;			/* general_level_idc: 30 times the number */
	unsigned width, height;		/* multiples of 16 and 8 */
	unsigned refs;
	bool sao;
	uint32_t num_units, time_scale;	/* of a picture */
	int display[4];			/* offsets of the default display window: left, right, top, bottom; all 0: none */
	bool high_tier;
};

struct h265_pic_set {
	int qp_depth;			/* the smallest block with a QP of its own is 64 >> qp_depth */
	int cb_qp_offset, cr_qp_offset;	/* the original sets both to the larger one, within +-12 */
};

struct h265_slice_head {
	bool idr;
	bool intra;
	unsigned poc;
	unsigned ref[2];		/* pictures the decoder keeps, by distance, near one first */
	bool used[2];			/* and predicts this one from */
	int nr_refs;
	bool sao_luma, sao_chroma;
	int merge_cand;			/* 1 to 5 */
	int qp;
};

/* These return the bytes written, 0 if there was no room. */
size_t h265_write_vps(uint8_t *buf, size_t size, const struct h265_seq *s);
size_t h265_write_sps(uint8_t *buf, size_t size, const struct h265_seq *s);
size_t h265_write_pps(uint8_t *buf, size_t size, const struct h265_pic_set *p);
size_t h265_write_slice(uint8_t *buf, size_t size, const struct h265_seq *s, const struct h265_slice_head *h);

/* User data as SEI message 5, behind the identifier D.2.7 asks for. */
size_t h265_write_user_data(uint8_t *buf, size_t size, const void *data, size_t len);
/* Start code, header and emulation prevention around the RBSP; data may be empty. */
size_t h265_write_nal(uint8_t *buf, size_t size, int type, const uint8_t *head, size_t head_len, const uint8_t *data, size_t len);

/* The smallest level for the size, the rate and the bit rate (0: not known), general_level_idc; 0 if there is none. */
int h265_level(unsigned width, unsigned height, uint32_t fps_num, uint32_t fps_den, uint32_t kbit);
bool h265_high_tier(int level, uint32_t kbit);

/* The states of all contexts at the start of a picture, in the unit's order (struct h265_slice.ctx). */
#define H265_NR_CTX		153
extern const uint8_t h265_ctx_init[2][H265_NR_CTX];	/* I, P */
void h265_ctx_start(uint8_t ctx[H265_NR_CTX], bool intra, int qp);

#endif /* H265_HDR_H */
