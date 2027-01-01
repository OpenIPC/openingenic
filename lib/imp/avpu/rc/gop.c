/*
 * GOP management: which type the next picture gets, in which order pictures are coded, and which
 * pictures it refers to. This file: choice of the manager, search in the decoded picture buffer.
 *
 * SPDX-License-Identifier: MIT
 */
#include "gop.h"

/* `variant` and `more` make no difference here: AV1 has another manager in vcu-ctrl-sw */
#if !RC_T31
int AL_GetGopMngrType(uint32_t mode, uint32_t variant, uint32_t more);
#define MNGR_TYPE(mode, variant) AL_GetGopMngrType(mode, variant, 0)
#else
int AL_GetGopMngrType(uint32_t mode, uint8_t variant);
#define MNGR_TYPE(mode, variant) AL_GetGopMngrType(mode, variant)
#endif

#if RC_T41
bool AL_GopMngr_Init(AL_TGopMngr *g, AL_TAllocator *allocator, const struct gop_config *cfg)
{
	uint32_t gop_mode = cfg->mode, variant = cfg->codec;
#elif RC_T40
bool AL_GopMngr_Init(AL_TGopMngr *g, AL_TAllocator *allocator, uint32_t gop_mode)
{
	const uint32_t variant = 0;
#else
bool AL_GopMngr_Init(AL_TGopMngr *g, AL_TAllocator *allocator, uint32_t gop_mode, uint8_t variant)
{
#endif
	AL_TGopMngrCtx *ctx = (void *)g;
	bool ok = false;

	memset(ctx, 0, sizeof *ctx);
	ctx->allocator = allocator;
	switch (MNGR_TYPE(gop_mode, variant)) {
	case 0: ok = gop_default_init(ctx, allocator); break;
	case 1: ok = gop_pyramid_init(ctx, allocator); break;
	}
	if (!ok)
		return false;
	ctx->mutex = Rtos_CreateMutex();
	if (!ctx->mutex) {
		ctx->Deinit(ctx);
		ctx->Deinit = NULL;
		return false;
	}
	return true;
}

void AL_GopMngr_Deinit(AL_TGopMngr *g)
{
	AL_TGopMngrCtx *ctx = (void *)g;

	if (ctx->Deinit)
		ctx->Deinit(ctx);
	if (ctx->mutex)
		Rtos_DeleteMutex(ctx->mutex);
	ctx->Deinit = NULL;
	ctx->mutex = NULL;
}

/* ---- searches; an absent picture is POC -1, AL_REF_NONE, picture structure 7 ---- */
static int nr_refs(const struct avail_refs *a)
{
	int n = a->nr_short + a->nr_long;

	return n < 32 ? n : 32;
}

static int find_poc(const struct avail_refs *a, int poc)
{
	int i;

	for (i = 0; i < nr_refs(a); i++)
		if (a->poc[i] == poc)
			return i;
	return -1;
}

int refs_marking(const struct avail_refs *a, int poc)
{
	int i = find_poc(a, poc);

	return i < 0 ? AL_REF_NONE : a->marking[i];
}

int refs_pic_struct(const struct avail_refs *a, int poc)
{
	int i = find_poc(a, poc);

	return i < 0 ? 7 : a->pic_struct[i];
}

bool refs_contains(const struct avail_refs *a, int poc)
{
	return find_poc(a, poc) >= 0;
}

static bool other_field(int poc_a, int poc_b)
{
	return (poc_a ^ poc_b) & 1;
}

static int long_term(const struct avail_refs *a, int poc, bool same_field)
{
	int i;

	for (i = 0; i < nr_refs(a); i++)
		if (a->marking[i] == AL_REF_LONG_TERM && !(same_field && other_field(a->poc[i], poc)))
			return a->poc[i];
	return -1;
}

/* T41 knows fields and prefers the one of the same parity */
int refs_long_term(const struct avail_refs *a, int poc)
{
	int found = RC_T41 ? long_term(a, poc, true) : -1;

	return found == -1 ? long_term(a, poc, false) : found;
}

static int nearest(const struct avail_refs *a, int poc, bool same_field)
{
	uint32_t best = UINT32_MAX;
	int i, found = -1;

	for (i = 0; i < nr_refs(a); i++) {
		uint32_t dist = a->poc[i] < poc ? poc - a->poc[i] : a->poc[i] - poc;

		if (same_field && other_field(a->poc[i], poc))
			continue;
		if (RC_T41 && (a->pic_struct[i] == 8 || a->pic_struct[i] == 9))	/* a single field */
			continue;
		if (dist < best) {
			best = dist;
			found = a->poc[i];
		}
	}
	return found;
}

int refs_nearest(const struct avail_refs *a, int poc, bool same_field)
{
	int found = same_field ? nearest(a, poc, true) : -1;

	return found == -1 ? nearest(a, poc, false) : found;
}

int refs_before(const struct avail_refs *a, int poc, bool same_field)
{
	int i;

	for (i = 0; i < nr_refs(a); i++)
		if (a->poc[i] < poc && !(same_field && other_field(a->poc[i], poc)))
			return a->poc[i];
	return -1;
}

int refs_after(const struct avail_refs *a, int poc)
{
	int i;

	for (i = nr_refs(a) - 1; i >= 0; i--)
		if (a->poc[i] > poc)
			return a->poc[i];
	return -1;
}

/* ---- result ---- */
static void ref_none(struct pic_ref *r)
{
	r->marking = AL_REF_NONE;
	r->poc = -1;
#if !RC_T31
	r->reserved[0] = r->reserved[1] = -1;	/* nothing else is ever put there */
#endif
}

void refs_clear(struct pic_refs *refs, struct ref_pic_set *set)
{
	set->before.n = set->keep.n = set->long_term.n = 0;
	ref_none(&refs->ref[0]);
	ref_none(&refs->ref[1]);
	ref_none(&refs->ref[3]);
	ref_none(&refs->ref[4]);
	ref_none(&refs->ref[5]);
}

void refs_set(struct pic_ref *r, const struct avail_refs *a, int poc)
{
	r->poc = poc;
	r->marking = refs_marking(a, poc);
	r->pic_struct = refs_pic_struct(a, poc);
}

static void list_add(struct poc_list *list, int poc)
{
	if (list->n < 16)
		list->poc[list->n++] = poc;
}

void refs_use(struct ref_pic_set *set, const struct pic_ref *r)
{
	if (r->marking == AL_REF_SHORT_TERM)
		list_add(&set->before, r->poc);
	else if (r->marking == AL_REF_LONG_TERM)
		list_add(&set->long_term, r->poc);
}

/* Not used by this picture, but by later ones: the decoder must not drop it. */
void refs_keep(struct pic_refs *refs, struct ref_pic_set *set, int poc, int marking)
{
	int n = set->keep.n;

	if (3 + n < 6) {
		refs->ref[3 + n].marking = marking;
		refs->ref[3 + n].poc = poc;
	}
	list_add(&set->keep, poc);
}

/* A B picture with one reference uses it twice. */
void refs_fill_gap(const AL_TPictureInfo *pic, struct pic_refs *refs)
{
	if (pic->eType != AL_SLICE_B)
		return;
	if (refs->ref[0].marking == AL_REF_NONE)
		refs->ref[0] = refs->ref[1];
	else if (refs->ref[1].marking == AL_REF_NONE)
		refs->ref[1] = refs->ref[0];
}
