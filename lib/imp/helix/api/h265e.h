/*
 * The H.265 encoder of T30 below IMP_Encoder_*, h265e_*: functions and structures of the original's encoder, so that
 * either side can be exchanged alone.  Read from the code of libimp.so 1.0.5; fields nobody here
 * uses are called r<offset>.  Settings that are not here are those of h264e.h.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef H265E_H
#define H265E_H
#include "h264e.h"

enum { H265E_NAL_IDR_W_RADL = 19, H265E_NAL_IDR_N_LP = 20 };

struct h265e_param {
	int chip;			/* 000 3: T30 */
	uint8_t r004, fisheye, r006[2];
	int r008, r00c, r010;
	uint32_t fps_num, fps_den;	/* 014 */
	int gop, r020, csp;		/* 01c */
	int width, height;		/* 028 */
	int coded_width, coded_height;	/* 030 the same numbers */
	int r038[4];
	uint32_t rc_mode;		/* 048 */
	int qp, bitrate;		/* 04c bitrate: of VBR and smart mode the upper limit; kbit/s */
	int r054[7];
	int frm_qp_step, gop_qp_step;	/* 070 */
	int r078[9];
	int max_qp, min_qp, bias, static_time, fluc_level;	/* 09c */
	int r0b0;
	int change_pos, quality;	/* 0b4 */
	int r0bc[29];
	struct h264e_hskip hskip;	/* 130 */
	uint32_t max_hskip;		/* 148 */
	int r14c, max_i_bits;		/* 14c */
	int r154[61];
	h264e_malloc_fn *malloc;	/* 248 */
	h264e_free_fn *free;
	h264e_addr_fn *virt_to_phys, *phys_to_virt;
	int r258[2];
};
H264E_SIZE(struct h265e_param, 0x260); H264E_AT(struct h265e_param, fps_num, 0x14); H264E_AT(struct h265e_param, csp, 0x24);
H264E_AT(struct h265e_param, rc_mode, 0x48); H264E_AT(struct h265e_param, frm_qp_step, 0x70); H264E_AT(struct h265e_param, max_qp, 0x9c);
H264E_AT(struct h265e_param, change_pos, 0xb4); H264E_AT(struct h265e_param, hskip, 0x130); H264E_AT(struct h265e_param, max_i_bits, 0x150);
H264E_AT(struct h265e_param, malloc, 0x248);

/* an SEI message: UUID and bytes are the caller's */
struct h265e_user_data { int size, type; void *data; void *elem; };

struct h265e_picture {
	int64_t number;			/* 000 */
	int type;			/* 008 out */
	int r00c;
	int64_t timestamp;		/* 010 */
	int idr, csp, planes, stride[2];	/* 018 */
	int r02c[2];
	int height[2];			/* 034 */
	int r03c[6];
	uint32_t plane[2];		/* 054 virtual */
	int r05c[2];
	int r064, ncu_valid, r06c[3];
	const void *ncu;		/* 078 */
	int r07c, ref_type;		/* 07c out, IMPRefType */
	int nr_user_data;		/* 084 */
	struct h265e_user_data user_data[8];
	/* called with queue and elem of each message when it has been written */
	int (*release_user_data)(void *queue, void *elem);	/* 108 */
	void *queue;
	uint32_t *stream;		/* 110 where the address of the stream buffer stands; handed through */
	int stream_size;
	/* called when the picture has been read, before it comes out; not if vaddr is 0 */
	int (*release_frame)(void *frame, uint32_t vaddr);	/* 118 */
	uint32_t vaddr;
	void *frame;
	int r124;
};
H264E_SIZE(struct h265e_picture, 0x128); H264E_AT(struct h265e_picture, height, 0x34); H264E_AT(struct h265e_picture, plane, 0x54);
H264E_AT(struct h265e_picture, ncu_valid, 0x68); H264E_AT(struct h265e_picture, ncu, 0x78); H264E_AT(struct h265e_picture, ref_type, 0x80);
H264E_AT(struct h265e_picture, release_user_data, 0x108); H264E_AT(struct h265e_picture, stream, 0x110); H264E_AT(struct h265e_picture, frame, 0x120);

struct h265e_nal { int type, length; uint32_t vaddr; };

/* where h265e_set_param() takes something else than h264e_set_param(); it has no RC_TRIGGER, DENOISE, MBRC, CHANGE_REF */
struct h265e_crop { uint32_t x, y, w, h; };	/* H264E_CROP, in pixels */
struct h265e_rc {				/* H264E_RC */
	uint32_t mode;
	int qp, max_qp, min_qp, static_time, bitrate, bias, change_pos, quality, frm_qp_step, gop_qp_step, fluc_level;
};
struct h265e_fps { uint32_t num, den; };	/* H264E_FPS */
struct h265e_transform { int cb_qp_offset, cr_qp_offset; };	/* H264E_TRANSFORM */

int h265e_param_default(struct h265e_param *);
void *h265e_init(struct h265e_param *);
/* < 0: no picture will come out, and nothing is released */
int h265e_encode(void *enc, struct h265e_picture *);
int h265e_get_bitstream(void *enc, struct h265e_nal **, int *nr, struct h265e_picture **in, struct h265e_picture **out, int *a, void **ctx);
int h265e_release_bitstream(void *enc, int a, void *ctx);
void h265e_get_bitstream_cleanup_route(void *enc) __attribute__((weak));
int h265e_set_param(void *enc, int what, const void *);
int h265e_get_param(void *enc, int what, void *);
void h265e_deinit(void *enc);
#endif
