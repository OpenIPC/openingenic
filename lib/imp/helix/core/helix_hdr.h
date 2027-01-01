/* SPDX-License-Identifier: MIT */
/* What the library writes itself: parameter sets, SEI, slice headers, NAL units, skipped pictures, JPEG headers. */
#ifndef HELIX_HDR_H
#define HELIX_HDR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- H.264 ---- */
enum { H264_P = 0, H264_I = 2 };	/* slice_type */
enum { NAL_SLICE = 1, NAL_IDR = 5, NAL_SEI = 6, NAL_SPS = 7, NAL_PPS = 8 };
#define H264_FRAME_NUM_BITS 10

struct h264_seq {
	int profile, level, id;
	unsigned width, height;		/* of the picture shown and what is cut off besides */
	unsigned crop_left, crop_top, crop_right, crop_bottom;
	unsigned refs;
	bool bypass;			/* fixed QP 0: as the original, although profile 100 forbids it */
	/* VUI, annex E; what is out of range is left out of the stream */
	unsigned sar_width, sar_height;
	int overscan;			/* 1: not appropriate, 2: appropriate */
	int video_format, full_range;	/* 5: unspecified */
	int primaries, transfer, matrix;	/* 2: unspecified */
	int chroma_loc;			/* 0: not given */
	uint32_t num_units, time_scale;	/* of a frame */
};

struct h264_pic_set {
	int id;
	unsigned refs;
	bool cabac, weighted, transform8;
	int init_qp, chroma_qp_offset;
	bool flat;			/* no scaling lists (T10, T20) */
};

struct h264_slice_head {
	int type;
	bool idr;
	bool long_term;			/* IDR: becomes the long-term picture */
	unsigned set_id, idr_id, frame_num;
	bool cabac, weighted;		/* as in the picture parameter set */
	unsigned set_refs, refs;	/* likewise, and how many this slice uses */
	bool from_long;			/* P: predicts from the long-term picture */
	bool to_long;			/* P: and replaces it */
	bool ref;			/* is a reference itself */
	int cabac_model;		/* cabac_init_idc */
	int qp_delta;
	bool deblock;
	int alpha, beta;		/* offsets / 2 */
};

/* These return the length in bytes, 0 when it does not fit. */
size_t h264_write_sps(uint8_t *, size_t, const struct h264_seq *);
size_t h264_write_pps(uint8_t *, size_t, const struct h264_pic_set *);
size_t h264_write_sei(uint8_t *, size_t, unsigned type, const void *payload, size_t len);
/* Up to the slice data, which begin at a byte. */
size_t h264_write_slice(uint8_t *, size_t, const struct h264_slice_head *);
/* Slice data of a picture that repeats its reference; the header must say the same QP and model. */
size_t h264_write_skipped(uint8_t *, size_t, unsigned mbs, int qp, int model);

enum h264_framing { H264_LENGTH, H264_START };	/* four bytes of length (ISO/IEC 14496-15) or start code (annex B) */
#define H264_NAL_MAX(len) (5 + (len) + (len) / 2)
size_t h264_write_nal(uint8_t *, size_t, enum h264_framing, int ref_idc, int type, const uint8_t *rbsp, size_t len);
/* The same for a slice whose data the unit has written: header and data lie apart. */
size_t h264_write_slice_nal(uint8_t *, size_t, enum h264_framing, int ref_idc, int type, const uint8_t *head, size_t head_len, const uint8_t *data, size_t len);

/* preCtxState of 9.3.1.1 for 460 contexts, as SDE_CTX_TAB wants it */
void h264_cabac_states(uint8_t state[460], int slice_type, int qp, int model);

struct h264_level_use {
	unsigned width, height, refs;
	int mv_range;			/* vertical, in luma samples */
	uint32_t fps_num, fps_den;
};
typedef void h264_warn_fn(void *arg, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* Is it within the level?  warn, if not NULL, gets a line for each limit that is not kept. */
bool h264_level_fits(int level, const struct h264_level_use *, h264_warn_fn *warn, void *arg);
/* Lowest level for it (mv_range 0: whatever the vectors); 0: none */
int h264_level(const struct h264_level_use *);
/* The longest vertical vector in it, in luma samples; 0: no such level */
unsigned h264_level_mv(int level);

/* ---- JPEG ---- */
#define JPEG_HEADER_SIZE 607
/* The built-in quantisers; 64 bytes luma, 64 chroma, in zigzag order */
extern const uint8_t jpeg_quant_table[3][128];

/* SOI to SOS, 4:2:0; the return value is JPEG_HEADER_SIZE or 0 */
size_t jpeg_write_header(uint8_t *, size_t, unsigned width, unsigned height, const uint8_t quant[128]);
size_t jpeg_write_tail(uint8_t *, size_t);
/* JPGC_QMEM */
void jpeg_quant_words(uint32_t word[256], const uint8_t quant[128]);

#endif /* HELIX_HDR_H */
