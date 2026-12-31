/* SPDX-License-Identifier: MIT */
/* The H.265 encoder of T30, between its files. */
#ifndef H265_INT_H
#define H265_INT_H

#include <pthread.h>
#include <stdbool.h>
#include "h265_hdr.h"
#include "helix_t30.h"
#include "h265e.h"
#include "vpu.h"
#include "vpu_rc_t30_h265.h"

#define ALIGN(x, to)	(((x) + (to) - 1) & -(to))

/* fields of struct h265e_param that have no name there */
#define PAR_GREY(p)		((p)->r010)
#define PAR_STILL_PROFILE(p)	((p)->r020)
#define PAR_CB_QP(p)		((p)->r038[1])
#define PAR_CR_QP(p)		((p)->r038[2])
#define PAR_QP_BLOCK(p)		((p)->r078[8])
#define PAR_QPG(p)		((p)->r0b0)
#define PAR_SUPER_MODE(p)	((p)->r14c)
#define PAR_SUPER_P(p)		((p)->r154[0])
#define PAR_SUPER_B(p)		((p)->r154[1])
#define PAR_SUPER_PRIO(p)	((p)->r154[2])
#define PAR_LOG(p)		((p)->r154[57])

/* Between the numbers of h264e.h; nobody uses it: every picture an IDR. */
enum { H265E_EVERY_IDR = 6 };

#define PLACES_MAX	3
#define REFS_MAX	2
#define USER_DATA_MAX	8
#define ROI_MAX		16

/* The part of the picture to show, first and last column and line. */
struct h265_window { int left, right, top, bottom; };

/* What was asked for from other threads; most of it waits for an IDR. */
struct h265_settings {
	pthread_mutex_t lock;
	unsigned at_idr;		/* bits: numbers of settings */
	struct h265e_param want;
	struct h265e_crop crop;
	struct h264e_roi roi[ROI_MAX];
	bool every_idr;
	bool black_enhance_set;
	bool renc_mult_set;
	int renc_mult;
};

/*
 * The places for reconstructed pictures are a queue.  The picture in work has
 * the first one and stays there until it becomes a reference.
 */
struct h265_dpb {
	uint8_t free[PLACES_MAX];
	int nr_free;
	struct { uint8_t place; unsigned pos; } ref[REFS_MAX];	/* the nearest first */
	int nr_refs, max_refs;
	unsigned last;			/* position of the picture in free[0] */
};

enum slot { SLOT_EMPTY, SLOT_FULL, SLOT_TAKEN };

struct h265_enc {
	struct h265e_param par;		/* in effect */
	struct h265_settings set;
	struct h265_window window;
	struct h264e_roi roi[ROI_MAX];
	int renc_mult;			/* read back, and that is all */
	int level;
	bool high_tier;
	unsigned min_gop;
	uint32_t grey;			/* buffer of grey chroma, 0: colour */

	struct vpu vpu;
	uint32_t mem;
	uint32_t place[PLACES_MAX];
	uint32_t luma_size;
	uint32_t *list;

	struct h265_dpb dpb;
	int pos;			/* pictures since the IDR; -1: the next one has to be one */
	bool idr;
	bool weak_light;
	int scene;			/* before the last picture */
	bool changed_much;		/* the last P picture against its reference */

	struct rc30 rc;
	struct rc_cfg rc_cfg;
	struct rc30_h265_unit unit[2];	/* in turn, as in the original: what a picture does not set is that of the last but one */
	unsigned nr_pictures;
	uint8_t ctx[H265_NR_CTX];

	/* the stream of the last picture, from one thread to the other */
	pthread_mutex_t lock;
	pthread_cond_t cond;
	enum slot slot;
	struct h265e_nal nal[4 + USER_DATA_MAX];
	int nr_nal, length;
	struct h265e_picture in, out;
};

void h265_log(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* h265_set.c */
void h265_limit(struct h265_enc *h);
void h265_settings_init(struct h265_enc *);
void h265_settings_exit(struct h265_enc *);
void h265_settings_picture(struct h265_enc *);	/* before every picture */
bool h265_settings_idr(struct h265_enc *);	/* before an IDR; true: something has changed */
int h265_grey(struct h265_enc *);		/* allocates the grey chroma */

#endif /* H265_INT_H */
