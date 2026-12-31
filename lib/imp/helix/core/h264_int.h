/* SPDX-License-Identifier: MIT */
#ifndef H264_INT_H
#define H264_INT_H

#include <pthread.h>
#include "h264_gop.h"
#include "helix_hdr.h"
#include "helix_list.h"
#include "rc_cfg.h"
#include "vpu.h"

/* Words of struct h264e_param that its header leaves without a name. */
#define PAR_LEVEL(p)		((p)->r048[0])
#define PAR_CHROMA_QP(p)	((p)->r048[(0x94 - 0x48) / 4])
#define PAR_CROP(p)		(&(p)->r140[(0x178 - 0x140) / 4])	/* left, top, right, bottom */
#define PAR_TRIGGER(p)		((p)->r110)
#define PAR_SUPER_MODE(p)	((p)->r110[4])
#define PAR_SUPER_P(p)		((p)->r128[0])
#define PAR_SUPER_B(p)		((p)->r128[1])
#define PAR_SUPER_PRIO(p)	((p)->r128[2])
#ifdef H264E_OLD
#define DENOISE(p)		((p)->denoise)		/* there is memory for it */
#else
#define DENOISE(p)		((void)(p), 0)		/* the unit cannot */
#endif

#if defined H264E_T20
#define PAR_REFS(p)		(h264_gop_places((p)->hskip.type, (p)->max_hskip) - 1)
#elif defined CHIP_T30
#define PAR_REFS(p)		((p)->max_hskip > 1 ? 2 : 1)
#else
#define PAR_REFS(p)		((p)->max_hskip ? 2 : 1)
#endif
#ifdef H264E_OLD
#define PAR_SHARED(p)		((void)(p), 0)
#else
#define PAR_SHARED(p)		((p)->shared_ref)
#endif

/* What a picture's first word says after it was coded */
#ifdef H264E_T20
#define PIC_QP(pic)		((pic)->qp)
#else
#define PIC_QP(pic)		((pic)->type)
#endif

/* A setting waits here until the picture from which on it holds. */
struct h264_settings {
	pthread_mutex_t lock;
	unsigned at_idr;			/* 1 << H264E_...: changed */
	struct h264e_param want;
	int grey, every_idr, qpg, mbrc, change_ref;
	int renc_mult;			/* T30; kept for the reader alone */
	int black_enhance;		/* 1 + value: set on its own, for the next picture */
	struct h264e_crop crop;
	struct h264e_roi roi[8];
	struct h264e_denoise denoise;
};

/* Between the numbers of h264e.h; nobody uses it: every picture an IDR. */
enum { H264E_EVERY_IDR = 6 };

#define USER_DATA_MAX 8

enum slot { SLOT_EMPTY, SLOT_FULL, SLOT_TAKEN };

struct h264_enc {
	struct h264e_param par;			/* in effect */
	struct h264_settings set;
	int level, mv_range, profile;
	uint32_t grey;				/* buffer of grey chroma, 0: colour */

	struct vpu vpu;
	struct h264_chip *chip;
	uint32_t mem;				/* the places and what the chip needs */
	uint32_t place[GOP_PLACES_MAX];		/* reconstructed pictures */
	uint32_t luma_size;

	struct h264_gop gop;
	int qp;					/* from the rate control */
	int first_qp;				/* of the picture's first run, for the caller */
	int scene;				/* as it saw it before the last picture */
	int skipped;				/* bytes of the last picture's skipped slice, 0: it was coded */
	unsigned idr_id;
	uint32_t last_idr_bits;
	uint64_t bytes;
	double seconds;

	/* the stream of the last picture, from one thread to the other */
	pthread_mutex_t lock;
	pthread_cond_t cond;
	enum slot slot;
	struct h264e_nal nal[3 + USER_DATA_MAX];
	enum h264_framing framing;
	int nr_nal, length;
	int raw;			/* bytes of this picture's units before they were packed */
	int from_before;		/* a KIND_KEY or KIND_BASE is predicted from the picture before after all */
	int sliced;			/* the chip has written the slice itself */
	struct h264e_picture in, out;
	int owns_user_data;
};

#define DEBLOCK_OFF_QP	15		/* table 8-16: no filtering up to here */
#define ALIGN16(x) (((x) + 15) & ~15)

/* The numbers of the picture formats are the client's; CSP_FIRST to CSP_TILED are taken for the raw picture. */
#if defined CHIP_T10 || defined CHIP_T20
enum { CSP_FIRST = 0, CSP_TILED = 3 };
#else
enum { CSP_FIRST = 1, CSP_TILED = 6 };
#endif
#ifdef H264E_OLD
enum { FLAT_4X4 = 1 };			/* the unit has no other transform and no scaling lists of ours */
#else
enum { FLAT_4X4 = 0 };
#endif

void h264_log(const struct h264_enc *, int level, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

/* h264_set.c */
int h264_check(struct h264_enc *);		/* the settings given at the start; also brings them into their limits */
void h264_limit(struct h264e_param *);
int h264_settings_init(struct h264_enc *);
void h264_settings_exit(struct h264_enc *);
void h264_settings_picture(struct h264_enc *);	/* before every picture */
int h264_settings_idr(struct h264_enc *);	/* before an IDR; 1: something has changed */

/* h264_enc.c */
#define ANY_CHN (-1)
uint32_t enc_malloc(const struct h264e_param *, int chn, int size, int align);
void enc_free(const struct h264e_param *, int chn, uint32_t vaddr);
/* A slice of the h->vpu's stream, behind what is there already. */
int h264_add_slice(struct h264_enc *, int qp);
int h264_better_idr(const struct h264_enc *);	/* for the picture that was just coded */

#include "h264_chip.h"

#endif /* H264_INT_H */
