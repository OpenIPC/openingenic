/*
 * The encoder below IMP_Encoder_*: H.264 (h264e_*) and JPEG (ijpege_*) on /dev/soc_vpu, chips T23, T21, T30, T20 and T10.
 * H.265 of T30 is in h265e.h.
 * The functions and structures of the original's encoder, so that either side can be exchanged alone.
 * Read from the code of libimp.so 1.1.0; fields nobody here uses are called r<offset>.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef H264E_H
#define H264E_H
#include <semaphore.h>
#include <stddef.h>
#include <stdint.h>

#define H264E_AT(type, field, off) _Static_assert(sizeof(void *) != 4 || offsetof(type, field) == (off), #type "." #field)
#define H264E_SIZE(type, n) _Static_assert(sizeof(void *) != 4 || sizeof(type) == (n), #type)

#if defined CHIP_T10 || defined CHIP_T20
#define H264E_T20 1
enum { H264E_CSP_NV12 = 1 };
#else
enum { H264E_CSP_NV12 = 4 };
#endif
#if defined CHIP_T30 || defined H264E_T20
#define H264E_OLD 1		/* the parameters without the two words after gop */
#endif
enum { H264E_NAL_IDR = 5 };

/* What only T23 knows: channel numbers (they lead to a memory pool), the shared reference buffer. */
#ifndef CHIP_T23
typedef uint32_t h264e_malloc_fn(int size, int align);
typedef void h264e_free_fn(uint32_t vaddr);
#else
typedef uint32_t h264e_malloc_fn(int chn, int size, int align);
typedef void h264e_free_fn(int chn, uint32_t vaddr);
#endif
typedef uint32_t h264e_addr_fn(uint32_t);

struct h264e_hskip { uint32_t type; int m, n, same_scene, scenecut, black_enhance; };	/* as IMPEncoderAttrHSkip */

struct h264e_param {
#ifdef CHIP_T23
	int chn;			/* 000 */
#endif
	int chip;			/* 004 1: T10, 2: T20, 3: T30, 4: T21, 5: T23 */
	int r008, r00c, r010, r014, r018;
	int denoise;			/* 01c */
	int r020, r024, threads;
	int gop;			/* 02c */
#ifndef H264E_OLD
	int r030;
	int shared_ref;			/* 034 reference and reconstruction in one buffer */
#endif
	int width, height;		/* 038 */
	int csp;			/* 040 */
	int profile;			/* 044 profile_idc, -1: wrong */
	int r048[25];
	struct h264e_hskip hskip;	/* 0ac */
	uint32_t max_hskip;		/* 0c4 memory is taken for skip types up to this one */
	uint32_t rc_mode;		/* 0c8 */
	int qp, min_qp, max_qp;		/* 0cc */
	int r0d8[3];
	int bitrate;			/* 0e4 kbit/s */
	int r0e8[2];
	int bias;			/* 0f0 */
	int frm_qp_step, gop_qp_step;	/* 0f4 */
	uint8_t adaptive, gop_relation, r0fe[2];	/* 0fc */
	int static_time, max_bitrate, change_pos, quality;	/* 100 */
	int r110[5];
	int max_i_bits;			/* 124 */
	int r128[3];
	int dn_type, dn_i_qp, dn_p_qp;	/* 134 */
	int r140[18];
	int headers;			/* 188 SPS and PPS with every IDR */
	int r18c[3];
	uint32_t fps_num, fps_den;	/* 198 */
	int r1a0[2];
	void *log;			/* 1a8 */
	const char *name;
	int log_level, r1b4;
	h264e_malloc_fn *malloc;	/* 1b8 */
	h264e_free_fn *free;
	h264e_addr_fn *virt_to_phys, *phys_to_virt;
	int pad;			/* 1c8 a second picture below the first */
	uint32_t pad_vaddr, pad_paddr;
	int fisheye;			/* 1d4 */
	int r1d8[4];
};
/* the others have no number of the channel, T30 and before not the two words after gop either; the rest is the same */
#ifdef CHIP_T23
#define H264E_NO_CHN 0
#else
#define H264E_NO_CHN 4
#endif
#ifdef H264E_OLD
#define H264E_LESS 12
#else
#define H264E_LESS H264E_NO_CHN
#endif
H264E_SIZE(struct h264e_param, 0x1e8 - H264E_LESS);
H264E_AT(struct h264e_param, denoise, 0x1c - H264E_NO_CHN); H264E_AT(struct h264e_param, gop, 0x2c - H264E_NO_CHN); H264E_AT(struct h264e_param, profile, 0x44 - H264E_LESS);
H264E_AT(struct h264e_param, hskip, 0xac - H264E_LESS); H264E_AT(struct h264e_param, rc_mode, 0xc8 - H264E_LESS); H264E_AT(struct h264e_param, bitrate, 0xe4 - H264E_LESS);
H264E_AT(struct h264e_param, bias, 0xf0 - H264E_LESS); H264E_AT(struct h264e_param, static_time, 0x100 - H264E_LESS); H264E_AT(struct h264e_param, max_i_bits, 0x124 - H264E_LESS);
H264E_AT(struct h264e_param, dn_type, 0x134 - H264E_LESS); H264E_AT(struct h264e_param, headers, 0x188 - H264E_LESS); H264E_AT(struct h264e_param, fps_num, 0x198 - H264E_LESS);
H264E_AT(struct h264e_param, malloc, 0x1b8 - H264E_LESS); H264E_AT(struct h264e_param, fisheye, 0x1d4 - H264E_LESS);

struct h264e_user_data { int size, type; void *data; };	/* type 5: user data unregistered, begins with its UUID */

/* A picture in and, from h264e_get_bitstream(), out. */
struct h264e_picture {
#ifdef H264E_T20
	int qp;				/* 000 out */
#else
	int type;			/* 000 out */
#endif
	int r004;
	int idr;			/* 008 wanted */
	int r00c;
	int64_t number __attribute__((aligned(4), packed));	/* 010 */
	int64_t r018 __attribute__((aligned(4), packed));
	int64_t timestamp __attribute__((aligned(4), packed));	/* 020 */
	int csp, planes, stride[2];	/* 028 */
	int r038[2];
	int height[2];			/* 040 */
	int r048[6];
	uint32_t plane[2];		/* 060 virtual; direct mode: physical, the second | 0x1000000 */
	int r068[3];
	int ncu_valid;			/* 074 */
#if defined H264E_T20
	/* the map of the picture's noise from filter2D_SIMD() and what the encoder makes of it, physical; from here on less than T30 */
	uint32_t ncu_half, ncu_out, ncu_map;	/* 078 half the picture's size */
	int r084[15];
#elif defined CHIP_T30
	int r078[3];
	const void *ncu;		/* 084 T30: from here on 4, after pad_plane 8, further on 16 bytes less */
	int r088[15];
#else
	int zone_valid;
	int r07c[3];
	const void *ncu, *zone;		/* 088 statistics of the ISP in the frame */
	int r090[15];
#endif
	uint32_t pad_plane[2];		/* 0cc */
#if defined H264E_T20
	int r0d4[7];
#elif defined CHIP_T30
	int r0d4[8];
#else
	int r0d4[10];
#endif
	void *pad;			/* 0fc handed through */
	int ref_type;			/* 100 out, IMPRefType */
	int r104[23];
	int nr_user_data;		/* 160 */
	struct h264e_user_data *user_data;
	void (*free)(void *);		/* 168 called for each data and the list; NULL: the caller keeps them.  Written when h264e_encode() returns. */
	int r16c;
	uint32_t *stream;		/* 170 where the address of the stream buffer stands; handed through */
	int stream_size;		/* 174 */
};
#if defined H264E_T20
H264E_SIZE(struct h264e_picture, 0x160); H264E_AT(struct h264e_picture, ncu_map, 0x80); H264E_AT(struct h264e_picture, pad_plane, 0xc0);
H264E_AT(struct h264e_picture, pad, 0xe4); H264E_AT(struct h264e_picture, nr_user_data, 0x148); H264E_AT(struct h264e_picture, stream, 0x158);
#elif defined CHIP_T30
H264E_SIZE(struct h264e_picture, 0x168); H264E_AT(struct h264e_picture, ncu, 0x84); H264E_AT(struct h264e_picture, pad_plane, 0xc4);
H264E_AT(struct h264e_picture, pad, 0xec); H264E_AT(struct h264e_picture, nr_user_data, 0x150); H264E_AT(struct h264e_picture, stream, 0x160);
#else
H264E_SIZE(struct h264e_picture, 0x178); H264E_AT(struct h264e_picture, ncu, 0x88); H264E_AT(struct h264e_picture, pad_plane, 0xcc);
H264E_AT(struct h264e_picture, pad, 0xfc); H264E_AT(struct h264e_picture, nr_user_data, 0x160); H264E_AT(struct h264e_picture, stream, 0x170);
#endif
H264E_AT(struct h264e_picture, timestamp, 0x20); H264E_AT(struct h264e_picture, height, 0x40); H264E_AT(struct h264e_picture, plane, 0x60);
H264E_AT(struct h264e_picture, ncu_valid, 0x74);

struct h264e_nal { int r00, type, r08, length; uint32_t vaddr; int r14; };
H264E_SIZE(struct h264e_nal, 0x18);

/* h264e_set_param(), h264e_get_param() */
enum {
	H264E_GREY,			/* int */
	H264E_CROP,			/* struct h264e_crop */
	H264E_ROI,			/* struct h264e_roi */
	H264E_RC,			/* struct h264e_rc */
	H264E_RC_TRIGGER,		/* int[2] */
	H264E_FPS,			/* struct h264e_fps */
	H264E_GOP = 7,			/* int */
	H264E_DENOISE,			/* struct h264e_denoise */
	H264E_HSKIP,			/* struct h264e_hskip */
	H264E_BLACK_ENHANCE,		/* int */
	H264E_MBRC,			/* int */
	H264E_CHANGE_REF,		/* int */
	H264E_SUPER_FRAME,		/* struct h264e_super, as IMPEncoderSuperFrmCfg */
	H264E_TRANSFORM,		/* int: chroma_qp_index_offset */
	H264E_QPG,			/* int: IMPEncoderQpgMode */
	H264E_RENC_MULT,		/* int, T30 */
};
struct h264e_crop { int enable; uint32_t x, w, y, h; };	/* in macroblocks */
struct h264e_roi { uint32_t index; uint8_t enable, relative; int8_t qp; uint8_t x0, x1, y0, y1, r0b; };	/* in macroblocks */
struct h264e_rc {
	int r00;
	uint32_t mode;
	int qp, max_qp, min_qp, bitrate, bias, frm_qp_step, gop_qp_step;
	uint8_t adaptive, gop_relation, r26[2];
	int static_time, max_bitrate, change_pos, quality;
};
H264E_SIZE(struct h264e_rc, 0x38);
struct h264e_fps { int r00; uint32_t num, den; };
struct h264e_denoise { int type, i_qp, p_qp; };
struct h264e_super { uint32_t mode, i_bits, p_bits, b_bits, priority; };

void h264e_param_default(struct h264e_param *);
void *h264e_init(struct h264e_param *);
/* < 0: no picture will come out, the stream buffer is not used, the user data are freed if free is set */
int h264e_encode(void *enc, struct h264e_picture *);
/* Waits; cancelling the thread there is allowed.  a: only for the thread pool, 0.  *ctx goes back with the release. */
int h264e_get_bitstream(void *enc, struct h264e_nal **, int *nr, struct h264e_picture **in, struct h264e_picture **out, int *a, void **ctx);
int h264e_release_bitstream(void *enc, int a, void *ctx);
/* The original's waiting thread leaves a lock taken when it is cancelled; this gives it back.  An encoder that does so itself need not have it. */
void h264e_get_bitstream_cleanup_route(void *enc) __attribute__((weak));
int h264e_set_param(void *enc, int what, const void *);
int h264e_get_param(void *enc, int what, void *);
void h264e_deinit(void *enc);

struct ijpege_param {
#ifdef CHIP_T23
	int chn;			/* 00 */
#endif
	int chip;			/* 04 as above */
	int r08, r0c, r10;
#ifdef CHIP_T23
	int r14;
#endif
	int r18;
	int width, height;		/* 1c */
	int csp;			/* 24 */
#ifdef CHIP_T30
	int r20;
#endif
	void *log;
	const char *name;
	int log_level;
	h264e_malloc_fn *malloc;	/* 34 */
	h264e_free_fn *free;
	h264e_addr_fn *virt_to_phys, *phys_to_virt;
};
#if defined CHIP_T30
H264E_SIZE(struct ijpege_param, 0x40); H264E_AT(struct ijpege_param, width, 0x14); H264E_AT(struct ijpege_param, malloc, 0x30);
#elif defined CHIP_T23
H264E_SIZE(struct ijpege_param, 0x44); H264E_AT(struct ijpege_param, width, 0x1c); H264E_AT(struct ijpege_param, malloc, 0x34);
#else
H264E_SIZE(struct ijpege_param, 0x3c); H264E_AT(struct ijpege_param, width, 0x14); H264E_AT(struct ijpege_param, malloc, 0x2c);
#endif

/* only T23 writes into the slot of the stream */
#if defined H264E_T20
enum { H264E_JPEG_TAIL = 9 };
#elif defined CHIP_T30
enum { H264E_JPEG_TAIL = 10 };
#else
enum { H264E_JPEG_TAIL = 12 };
#endif
struct ijpege_picture {
	int quality;			/* 00 the channel's profile */
	int r04;
	int csp, planes, stride[2];	/* 08 */
	int r18[2];
	int height[2];			/* 20 */
	int r28[6];
	uint32_t plane[2];		/* 40 as above */
	int r48[H264E_JPEG_TAIL];
#ifdef CHIP_T23
	uint32_t *stream;		/* 78 as above */
	int stream_size;
#endif
};
#if defined CHIP_T23
H264E_SIZE(struct ijpege_picture, 0x80);
#elif defined CHIP_T30
H264E_SIZE(struct ijpege_picture, 0x70);
#elif defined H264E_T20
H264E_SIZE(struct ijpege_picture, 0x6c);
#else
H264E_SIZE(struct ijpege_picture, 0x78);
#endif

struct ijpege_nal { uint32_t length, vaddr; };	/* not T23: in the encoder's own buffer, valid until the next picture */

void ijpege_param_default(struct ijpege_param *);
void *ijpege_init(struct ijpege_param *);
/* codes at once; < 0: nothing was written, *nal is NULL */
int ijpege_encode(void *enc, struct ijpege_nal **nal, int *nr, struct ijpege_picture *in, struct ijpege_picture *out);
struct ijpege_ql {	/* as IMPEncoderJpegeQl, but T30 aligns the table */
	uint8_t enable;
#ifdef CHIP_T30
	uint8_t r01[7];
#endif
#ifdef H264E_T20
	uint8_t table[256];
#else
	uint8_t table[128];
#endif
};
int ijpege_set_param(void *enc, int what, const struct ijpege_ql *);	/* what: 0 */
int ijpege_get_param(void *enc, int what, struct ijpege_ql *);
void ijpege_deinit(void *enc);

/* The buffer the core writes streams to, for all channels, and its lock.  EncoderInit() makes them. */
extern struct imp_alloc alloc_vpu_bs;
extern sem_t bsbufsem;
#endif
