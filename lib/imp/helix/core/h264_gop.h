/* SPDX-License-Identifier: MIT */
/* Which picture is an IDR, what each one predicts from and where it is written. */
#ifndef H264_GOP_H
#define H264_GOP_H

#include "h264e.h"

enum h264_kind {			/* as IMPRefType */
	KIND_IDR,
	KIND_KEY,			/* from the long-term picture, and replaces it */
	KIND_BASE,			/* from the long-term picture, if there is one */
	KIND_PLAIN			/* from the picture before */
};

enum { GOP_PLACES_MAX = 3 };

struct h264_gop {
	/* settings */
	int places;			/* for reconstructed pictures; 0: one, shared */
	int used;			/* of them, with this skip type */
	int idr_distance;
	int base_period, key_period;	/* 0: no such pictures */
	int long_term;

	/* the picture */
	int pos;			/* since the IDR; -1: the next one is an IDR */
	enum h264_kind kind;
	int place, ref;
	int last, key;			/* places of the newest picture and the long-term one, -1: none */
	int before;			/* place of the picture before this one */
};

int h264_gop_places(int skip_type, int max_skip_type);
void h264_gop_setup(struct h264_gop *, int gop, const struct h264e_hskip *, int shared);
void h264_gop_next(struct h264_gop *, int idr);
void h264_gop_skipped(struct h264_gop *);

#endif /* H264_GOP_H */
