/* SPDX-License-Identifier: MIT */
#include <limits.h>
#include "h264_gop.h"

int h264_gop_places(int skip_type, int max_skip_type)
{
	return skip_type > 1 || max_skip_type > 1 ? 3 : 2;
}

static int clip(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

void h264_gop_setup(struct h264_gop *g, int gop, const struct h264e_hskip *skip, int shared)
{
	int type = shared ? 0 : skip->type;
	int scenes = skip->same_scene > 1 ? skip->same_scene : 1;

	g->idr_distance = gop;
	g->base_period = 2;
	g->key_period = 0;
	g->long_term = type != 0;
	switch (type) {
	case 0:
		g->idr_distance = gop * scenes;
		g->base_period = 1;
		break;
	case 1:
		g->key_period = 2;
		break;
	case 2:
		g->key_period = 4;
		break;
	case 3:
	case 4:
		/* The original divides by zero with a GOP of 2. */
		g->key_period = gop > 2 ? (gop - 1) / 2 * 2 : 2;
		if (type == 4)
			g->key_period = clip(skip->n * 2ll > INT_MAX ? INT_MAX : skip->n * 2, 2, g->key_period);
		break;
	case 5:
	case 6:
		g->idr_distance = gop * scenes;
		/* With 0 no GOP follows without an IDR, and m says where such a picture is within one. */
		g->base_period = skip->same_scene > 0 ? gop : clip(skip->m, 0, gop - 1) + 1;
		if (type == 6)
			g->key_period = g->base_period;
		break;
	}
}

/* The long-term picture must stay; the one before may be the reference. */
static int free_place(const struct h264_gop *g)
{
	int i = 0;

	if (g->used == 2)
		return g->key >= 0 ? !g->key : !g->last;
	while (i == g->key || i == g->last)
		i++;
	return i;
}

void h264_gop_next(struct h264_gop *g, int idr)
{
	g->before = g->last;
	g->pos = idr || g->pos < 0 ? 0 : (g->pos + 1) % g->idr_distance;
	if (!g->pos) {
		g->kind = KIND_IDR;
		g->place = 0;
		g->ref = -1;
		g->key = g->long_term ? 0 : -1;
	} else {
		if (g->key_period && g->pos % g->key_period == 0)
			g->kind = KIND_KEY;
		else if (g->pos % g->base_period == 0)
			g->kind = KIND_BASE;
		else
			g->kind = KIND_PLAIN;
		g->ref = g->kind == KIND_PLAIN || g->key < 0 ? g->last : g->key;
		g->place = g->places ? free_place(g) : 0;
		if (g->kind == KIND_KEY)
			g->key = g->place;
	}
	g->last = g->place;
}

/*
 * The picture was not coded but written as a copy of its reference: the next one is predicted from where that is.
 * The original goes on to a place that nobody has written, and the decoder's pictures drift from the unit's.
 */
void h264_gop_skipped(struct h264_gop *g)
{
	g->place = g->last = g->ref;
}
