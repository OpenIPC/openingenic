/* Helpers shared by the GOP managers. SPDX-License-Identifier: MIT */
#ifndef GOP_H
#define GOP_H
#include "rc_int.h"

#define NO_IDR 0x7fffffff

HIDDEN void refs_clear(struct pic_refs *, struct ref_pic_set *);
HIDDEN void refs_fill_gap(const AL_TPictureInfo *, struct pic_refs *);
HIDDEN void refs_set(struct pic_ref *, const struct avail_refs *, int poc);
HIDDEN void refs_use(struct ref_pic_set *, const struct pic_ref *);
HIDDEN void refs_keep(struct pic_refs *, struct ref_pic_set *, int poc, int marking);
HIDDEN int refs_marking(const struct avail_refs *, int poc);
HIDDEN int refs_pic_struct(const struct avail_refs *, int poc);
/* `same_field`: only pictures of the same parity; nearest: if there is one */
HIDDEN int refs_long_term(const struct avail_refs *, int poc);
HIDDEN int refs_nearest(const struct avail_refs *, int poc, bool same_field);
HIDDEN int refs_before(const struct avail_refs *, int poc, bool same_field);
HIDDEN int refs_after(const struct avail_refs *, int poc);
HIDDEN bool refs_contains(const struct avail_refs *, int poc);

static inline int pic_fields(uint32_t pic_struct)
{
	static const uint8_t n[3] = { 2, 4, 6 };	/* frame, doubling, tripling */

	return pic_struct < 3 ? n[pic_struct] : 0;
}

HIDDEN bool gop_default_init(AL_TGopMngrCtx *, AL_TAllocator *);
HIDDEN bool gop_pyramid_init(AL_TGopMngrCtx *, AL_TAllocator *);
#endif
