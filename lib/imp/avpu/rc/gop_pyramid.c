/*
 * GOP manager for pyramidal B pictures.
 *
 * A group is a reference picture and the uNumB pictures shown before it. It is coded as a binary tree:
 * first the last picture, then the middle one with both neighbours as references, then the halves.
 * A node stands for a picture, numbered in display order from 1; `half` halves are built when the walk
 * gets there. Deeper levels may get a higher QP (tempDQP). In the B-only form (low delay between groups)
 * the key pictures are B pictures with a second reference in the group before.
 *
 * SPDX-License-Identifier: MIT
 */
#include "gop.h"

#define MAX_GROUP 16

struct node {
	uint8_t level;
	uint8_t span;			/* pictures below this node, itself included */
	int8_t before, after;		/* references: numbers in the group, <= 0 in an earlier one */
	uint8_t left, right;		/* halves still to code */
};

struct gop_pyramid {
	AL_TGopParam p;			/* 00 */
	uint8_t first;			/* 1c; T41 20 */
	uint8_t i_due;			/* 1d the group ends with an I picture; not on T41 */
	int poc;			/* 20 start of the group, in pictures; T41 24, in fields */
	int frame_num;			/* 24 */
	uint32_t coded;			/* 28; T41 2c pictures of the group */
#if RC_T41
	uint8_t second;			/* 30 the second field of the frame is next */
#endif
	int order;			/* 2c; T41 34 source number at the start of the group */
	uint32_t group;			/* 30; T41 38 length of the group */
#if RC_T41
	uint8_t was_i;			/* 3c the first picture of the group is an I picture */
	int to_i;			/* 40 pictures */
#else
	uint32_t groups_to_i;		/* 34 */
#endif
	uint32_t to_lt;			/* 38; T41 44 counted, not used */
	uint32_t restart_at;		/* 3c; T41 48 bit n: picture n from now */
#if RC_T41
	uint32_t scene_at;		/* 4c */
	int video_mode;			/* 50 0 = progressive */
	int codec;			/* 54 */
#endif
	uint8_t progressive;		/* 40; T41 58, always 0 */
	uint8_t b_only;			/* 41 */
	uint8_t prev_middle;		/* 42 distance back to the second reference of a key B picture */
	struct node node[MAX_GROUP + 1];	/* 43; T41 5b [0] unused */
	int8_t current;			/* a9; T41 c1 */
	uint8_t run;			/* aa pictures that follow with the same references */
};
RC_AT(struct gop_pyramid, node, RC_OFF(0x43, 0x5b)); RC_AT(struct gop_pyramid, current, RC_OFF(0xa9, 0xc1));
RC_AT(struct gop_pyramid, order, RC_OFF(0x2c, 0x34)); RC_SIZE(struct gop_pyramid, RC_OFF(0xac, 0xc4));

#if RC_T41
#define SECOND(s) (s)->second
#define SCENE_AT(s) (s)->scene_at
#define PIC_POC 2			/* POC of the next picture */
#else
#define SECOND(s) 0
#define SCENE_AT(s) 0
#define PIC_POC 1
#endif

/* interlaced H.264: each frame is coded as two pictures */
static bool by_field(const struct gop_pyramid *s)
{
#if RC_T41
	return s->video_mode && !s->codec;
#else
	return false;
#endif
}

/* longest group first, then those that split well */
static uint32_t shorter_group(uint32_t n)
{
	return n == 16 ? 8 : n == 8 ? 6 : n == 6 ? 4 : n == 4 && RC_T41 ? 2 : n - 1;
}

/* Start a group; it must end before a requested IDR picture. */
static void plan_group(struct gop_pyramid *s)
{
	uint32_t n = s->p.uNumB + 1;
	struct node *key;

	while (s->restart_at & ((1u << ((n - s->coded) & 31)) - 1))
		n = shorter_group(n);
	s->group = n;
	s->current = n;
	key = &s->node[n];
	key->level = 0;
	key->span = n * 2 - 1;
	key->before = 0;
	key->after = s->b_only ? -s->prev_middle : 0;
	key->left = n > 1;
	key->right = 0;
}

/* middle of the half of `span` pictures next to a picture */
static uint8_t middle(uint8_t number, uint8_t span, bool left)
{
	uint8_t dist = span > 1 && (span & 1) ? (span + 1) / 2 : left ? span : 1;

	return left ? number - dist : number + dist;
}

/* Changes while running are ignored. */
static void first_param(struct gop_pyramid *s, const AL_TGopParam *p)
{
	s->p = *p;
	if (s->p.uNumB >= MAX_GROUP)		/* the original writes behind node[] */
		s->p.uNumB = MAX_GROUP - 1;
	s->poc = -1;
	s->frame_num = 0;
	s->group = s->p.uNumB + 1;
	s->restart_at = 1;
	s->to_lt = 0;
	s->order = by_field(s) ? -2 : -1;
	s->coded = s->p.uNumB;
	s->run = 0;
	s->prev_middle = 0;
	s->b_only = p->eMode & AL_GOP_FLAG_B_ONLY;
	s->first = 0;
}

#if RC_T41
int AL_DPBConstraint_GetMaxRef_GopMngrCustom(const AL_TGopParam *, int codec, int video_mode);

static void set_stream_info(AL_TGopMngrCtx *ctx, int codec, int video_mode, uint16_t lcu_width, uint16_t lcu_height)
{
	struct gop_pyramid *s = ctx->state;

	s->codec = codec;
	s->video_mode = video_mode;
}

static void set_param(AL_TGopMngrCtx *ctx, const AL_TGopParam *p)
{
	struct gop_pyramid *s = ctx->state;

	if (!s->first)
		return;
	first_param(s, p);
	s->progressive = 0;
	s->second = 0;
	s->scene_at = 0;
}

static int get_max_ref(AL_TGopMngrCtx *ctx)
{
	struct gop_pyramid *s = ctx->state;

	return AL_DPBConstraint_GetMaxRef_GopMngrCustom(&s->p, s->codec, s->video_mode);
}

/* The group that starts now ends with an I picture if the GOP does not reach further, unless an IDR picture follows. */
static bool i_is_due(const struct gop_pyramid *s)
{
	int next = (s->poc + s->current * 2) / 2 + 1;

	return !s->coded && !s->second && (int)s->group >= s->to_i && !(next >= 0 && (uint32_t)next >= s->p.uFreqIDR);
}

static bool idr_is_due(const struct gop_pyramid *s)
{
	int n = s->poc / 2 + 1;

	return !s->coded && !s->second && n >= 0 && (uint32_t)n >= s->p.uFreqIDR;
}
#else
int AL_DPBConstraint_GetMaxRef_GopMngrCustom(const AL_TGopParam *, int codec);

static uint32_t groups_per_gop(const struct gop_pyramid *s)
{
	return s->p.uGopLength / (s->p.uNumB + 1);
}

static void set_stream_info(AL_TGopMngrCtx *ctx, int codec, int video_mode, uint16_t lcu_width, uint16_t lcu_height) {}

static void set_param(AL_TGopMngrCtx *ctx, const AL_TGopParam *p, int codec)
{
	struct gop_pyramid *s = ctx->state;

	if (!s->first)
		return;
	first_param(s, p);
	s->progressive = codec == 0;
	s->i_due = 0;
	s->groups_to_i = groups_per_gop(s);
}

static int get_max_ref(AL_TGopMngrCtx *ctx, int codec)
{
	return AL_DPBConstraint_GetMaxRef_GopMngrCustom(ctx->state, codec);
}

static bool i_is_due(const struct gop_pyramid *s)
{
	return s->i_due && !s->coded;
}

static bool idr_is_due(const struct gop_pyramid *s)
{
	return i_is_due(s) && s->poc + 1 >= 0 && (uint32_t)(s->poc + 1) >= s->p.uFreqIDR;
}
#endif

/* pictures that may wait for others: floor(log2(length)) + ... = depth of the tree */
static int depth(uint32_t group)
{
	return 31 - __builtin_clz(group + 1);
}

static void idr_picture(const struct gop_pyramid *s, AL_TPictureInfo *pic)
{
	pic->eType = AL_SLICE_I;
	pic->uFlags |= AL_PICT_INFO_IS_IDR | AL_PICT_INFO_IS_REF;
	if (SCENE_AT(s) & 1)
		pic->uFlags |= AL_PICT_INFO_SCN_CHG;
	pic->uSrcOrder = s->order + (by_field(s) ? 2 : 1);
	pic->uDpbOutputDelay = (depth(s->group) + 1) * 2;
	pic->uGopPos = -1;
}

/* It refers to the first field and is numbered 1. */
static void second_field_of_idr(const struct gop_pyramid *s, AL_TPictureInfo *pic)
{
	pic->eType = AL_SLICE_P;
	pic->uFlags |= AL_PICT_INFO_IS_REF;
	pic->iPOC = 1;
	pic->uSrcOrder = s->order + 1;
	pic->uDpbOutputDelay = (depth(s->group) + 1) * 2;
	pic->iFrameNum = s->frame_num;
	pic->uGopPos = -1;
}

static void next_picture(AL_TGopMngrCtx *ctx, AL_TPictureInfo *pic)
{
	struct gop_pyramid *s = ctx->state;
	const struct node *n = &s->node[s->current];

	memset(pic, 0, sizeof *pic);
	pic->uFlags = PICT_FRAME;
	if (SECOND(s) && !s->poc && !s->current) {
		second_field_of_idr(s, pic);
		return;
	}
	if (((s->restart_at & 1) && !SECOND(s)) || idr_is_due(s)) {
		idr_picture(s, pic);
		return;
	}

	if (n->span != 1 && (n->span & 1))
		pic->uFlags |= AL_PICT_INFO_IS_REF;
	if (i_is_due(s)) {
		pic->eType = AL_SLICE_I;
	} else {
		pic->eType = n->before == n->after ? AL_SLICE_P : AL_SLICE_B;
		if ((pic->uFlags & AL_PICT_INFO_IS_REF) && n->before != n->after)
			pic->uFlags |= PICT_IS_GOLDREF;
	}
	if (!RC_T31 && pic->eType != AL_SLICE_B)	/* T31 forgets it if there are no B pictures */
		pic->uFlags |= AL_PICT_INFO_IS_REF;
	pic->iPOC = s->poc + s->current * PIC_POC + SECOND(s);
	pic->uSrcOrder = s->order + s->current * (by_field(s) ? 2 : 1) + SECOND(s);
	pic->uTempId = s->b_only && n->level ? n->level - 1 : n->level;
	pic->uGopPosLowDelay = n->level ? s->p.tempDQP[(n->level - 1) & 3] : 0;
	pic->uDpbOutputDelay = (s->current - (int)s->coded + depth(s->group)) * 2;
	pic->iFrameNum = s->frame_num;
	pic->uGopPos = -1;
}

static void mark_picture(AL_TGopMngrCtx *ctx, AL_TPictureInfo *pic) {}

/* Code the half next to node `from`. */
static int enter_half(struct gop_pyramid *s, struct node *from, bool left)
{
	uint8_t span = (uint8_t)(from->span - 1) >> 1;
	int8_t number = middle(s->current, span, left);
	struct node *n = &s->node[number];

	if (left)
		from->left = 0;
	else
		from->right = 0;
	n->level = from->level + 1;
	n->span = span;
	n->left = n->right = span > 1 && (span & 1);
	if (left) {
		n->before = from->before;
		n->after = s->current;
	} else {
		n->before = s->progressive ? 0 : s->current;
		n->after = from->after;
	}
	/* an even number of pictures is not split: all of them use the two references */
	s->run = span == 1 || (span & 1) ? 0 : span - 1;
	return number;
}

/* Next node in coding order. */
static void next_node(struct gop_pyramid *s)
{
	while (s->current) {
		struct node *n = &s->node[s->current];

		if (n->left || n->right) {
			s->current = enter_half(s, n, n->left);
			return;
		}
		if (s->run) {
			s->run--;
			s->current++;
			n[1] = *n;
			n[1].left = n[1].right = 0;
			return;
		}
		s->current = n->after;
	}
}

/* Distance to the picture in the middle of the group that ends now: the next key B picture uses it. */
static void keep_middle(struct gop_pyramid *s, bool idr)
{
	if (s->b_only && !s->coded)
		s->prev_middle = idr || s->group < 4 ? 0 : middle(s->group, s->group - 1, true);
}

static void restart_at_idr(struct gop_pyramid *s, const AL_TPictureInfo *pic)
{
	s->order = pic->uSrcOrder;
	s->poc = 0;
	s->frame_num = 0;
	s->coded = 0;
}

static void count_picture(struct gop_pyramid *s, const AL_TPictureInfo *pic)
{
	if (pic->uFlags & AL_PICT_INFO_IS_REF)
		s->frame_num++;
	if (s->p.uFreqLT)
		s->to_lt = (s->to_lt ? s->to_lt : s->p.uFreqLT) - 1;
}

#if RC_T41
static void advance(AL_TGopMngrCtx *ctx, const AL_TPictureInfo *pic)
{
	struct gop_pyramid *s = ctx->state;
	bool idr = pic->uFlags & AL_PICT_INFO_IS_IDR, second_of_idr = pic->iPOC == 1;

	if (!s->second) {
		s->restart_at >>= 1;
		s->scene_at >>= 1;
	}
	keep_middle(s, idr || second_of_idr);
	if (idr) {
		restart_at_idr(s, pic);
		s->current = 0;
	} else if (!s->second && !s->coded) {
		s->was_i = pic->eType == AL_SLICE_I;
	}
	if (by_field(s)) {
		s->second ^= 1;
		if (s->second)
			return;
	}

	if (idr || second_of_idr) {
		s->to_i = s->p.uGopLength;
	} else if (++s->coded >= s->group) {
		s->poc += s->coded * 2;
		s->order += s->coded * (by_field(s) ? 2 : 1);
		s->coded = 0;
		s->to_i = s->was_i ? s->p.uGopLength : s->to_i - (int)s->group;
	}
	if (s->coded)
		next_node(s);
	else
		plan_group(s);
	count_picture(s, pic);
}
#else
static void advance(AL_TGopMngrCtx *ctx, const AL_TPictureInfo *pic)
{
	struct gop_pyramid *s = ctx->state;
	bool idr = pic->uFlags & AL_PICT_INFO_IS_IDR;

	s->restart_at >>= 1;
	keep_middle(s, idr);
	if (idr) {
		restart_at_idr(s, pic);
		s->i_due = 0;
		s->groups_to_i = groups_per_gop(s) - RC_T40;	/* T31 counts the IDR picture as a group */
		plan_group(s);
	} else if (++s->coded >= s->group) {
		s->poc += s->coded;
		s->order += s->coded;
		s->coded = 0;
		if (!--s->groups_to_i) {
			s->i_due = 1;
			s->groups_to_i = groups_per_gop(s);
		}
		plan_group(s);
	} else {
		s->i_due = 0;
		next_node(s);
	}
	count_picture(s, pic);
}
#endif

/* ---- references ---- */
struct search {
	const struct gop_pyramid *s;
	const AL_TPictureInfo *pic;
	const struct avail_refs *avail;
	struct pic_refs *refs;
	struct ref_pic_set *set;
	bool middle_done;		/* prev_middle is in one of the lists */
};

static int poc_of(const struct search *q, int number)
{
	return q->pic->iPOC + (number - q->s->current) * PIC_POC;
}

/* Put a picture of the group, by number, into the reference picture set if it still exists. */
static void need(struct search *q, int number, bool now)
{
	int poc = poc_of(q, number);
	struct pic_ref r = { .poc = poc, .marking = refs_marking(q->avail, poc) };

	if (r.marking == AL_REF_NONE)
		return;
	if (now)
		refs_use(q->set, &r);
	else
		refs_keep(q->refs, q->set, poc, AL_REF_SHORT_TERM);
	if (q->s->prev_middle == number)
		q->middle_done = true;
}

static void set_reference(struct search *q, struct pic_ref *r, int number)
{
	r->marking = AL_REF_SHORT_TERM;
	r->poc = poc_of(q, number);
	if (RC_T41 && r == &q->refs->ref[1] && refs_marking(q->avail, r->poc) == AL_REF_NONE)
		r->poc = q->refs->ref[0].poc;
	r->pic_struct = refs_pic_struct(q->avail, r->poc);
	need(q, number, true);
}

/* The planned reference was lost: take what there is. */
static void replace_missing(struct search *q, struct pic_ref *r, int poc)
{
	struct pic_ref now;

	if (r->marking == AL_REF_NONE || refs_contains(q->avail, r->poc))
		return;
	r->poc = poc;
	now = *r;
	now.marking = refs_marking(q->avail, poc);
	if (now.marking == AL_REF_NONE)
		r->marking = AL_REF_NONE;	/* else short-term: this mode makes no other */
	refs_use(q->set, &now);
}

static void get_references(AL_TGopMngrCtx *ctx, AL_TPictureInfo *pic, const struct avail_refs *avail, struct pic_refs *refs,
			   struct ref_pic_set *set)
{
	const struct gop_pyramid *s = ctx->state;
	const struct node *n = &s->node[s->current];
	struct search q = { s, pic, avail, refs, set, false };
	bool idr_field = RC_T41 && pic->iPOC == 1, same_field = by_field(s);
	int i;

	refs_clear(refs, set);
	if (pic->uFlags & AL_PICT_INFO_IS_IDR)
		return;

	if (idr_field) {			/* the second one: the first is the reference */
		struct pic_ref own = { .poc = pic->iPOC, .marking = refs_marking(avail, pic->iPOC) };

		refs->ref[0].marking = AL_REF_SHORT_TERM;
		refs->ref[0].poc = 0;
		refs->ref[0].pic_struct = refs_pic_struct(avail, 0);
		refs_use(set, &own);
	} else {
		set_reference(&q, &refs->ref[0], n->before);
	}
	if (pic->eType == AL_SLICE_B)
		set_reference(&q, &refs->ref[1], n->after);
	/* the pictures up the tree are references of the other halves */
	if (n->after > 0 && !idr_field)
		for (i = s->node[n->after].after; i > 0; i = s->node[i].after)
			need(&q, i, false);
	if (s->b_only && n->level > 1 && !q.middle_done && !idr_field)
		need(&q, (int8_t)s->prev_middle, false);

	replace_missing(&q, &refs->ref[0], pic->eType == AL_SLICE_B ? refs_before(avail, pic->iPOC, same_field) :
			refs_nearest(avail, pic->iPOC, same_field));
	replace_missing(&q, &refs->ref[1], refs_after(avail, pic->iPOC));
	refs_fill_gap(pic, refs);

	if (pic->eType == AL_SLICE_I && refs->ref[0].marking != AL_REF_NONE) {
		/* not used, but the following B pictures need it */
		refs->ref[3] = refs->ref[0];
		set->keep.n = set->before.n + set->long_term.n;
		set->before.n = set->long_term.n = 0;
		need(&q, n->before, false);
		refs->ref[0].marking = AL_REF_NONE;
		refs->ref[0].poc = -1;
	}
}

/* ---- requests ---- */
static void request(struct gop_pyramid *s, unsigned int delay)
{
	s->restart_at |= 1u << (delay & 31);
	if (!s->coded)
		plan_group(s);
}

#if RC_T41
/*
 * The delay counts fields, restart_at frames; between the fields nothing can be requested. A request that
 * comes before the second field of the first picture of a group skips this field if the group ends later.
 */
static bool delay_in_frames(AL_TGopMngrCtx *ctx, unsigned int *delay)
{
	struct gop_pyramid *s = ctx->state;
	AL_TPictureInfo pic;
	int n = *delay;

	if (!s->video_mode)
		return true;
	if (!((s->second + n) & 1)) {
		*delay = (n + 1) / 2;
	} else {
		*delay = (n + 2) / 2;
		if (n > 1 && !s->coded && s->second) {
			next_picture(ctx, &pic);
			if ((int)s->group * 2 - 1 <= n || pic.iPOC < 2)
				return false;
			advance(ctx, &pic);
		}
	}
	return !s->second;
}

static void restart_gop(AL_TGopMngrCtx *ctx, unsigned int delay)
{
	if (delay_in_frames(ctx, &delay))
		request(ctx->state, delay);
}

static void scene_change(AL_TGopMngrCtx *ctx, unsigned int delay)
{
	struct gop_pyramid *s = ctx->state;

	if (!delay_in_frames(ctx, &delay))
		return;
	s->scene_at |= 1u << (delay & 31);
	request(s, delay);
}

static void update_stats(AL_TGopMngrCtx *ctx, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st) {}
#else
static void restart_gop(AL_TGopMngrCtx *ctx, unsigned int delay)
{
	request(ctx->state, delay);
}

static void scene_change(AL_TGopMngrCtx *ctx, unsigned int delay) {}
static void update_stats(AL_TGopMngrCtx *ctx, int unused, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st) {}
#endif

/* Not possible in this mode. The original stops the process at each of them. */
static void make_repeat(AL_TGopMngrCtx *ctx, AL_TPictureInfo *pic) {}
static void no_long_term(AL_TGopMngrCtx *ctx) {}
static void flag_picture(AL_TGopMngrCtx *ctx) {}

static void deinit(AL_TGopMngrCtx *ctx)
{
	AL_Allocator_Free(ctx->allocator, ctx->handle);
}

bool gop_pyramid_init(AL_TGopMngrCtx *ctx, AL_TAllocator *allocator)
{
	struct gop_pyramid *s = ctx_alloc(allocator, sizeof *s, &ctx->handle);

	if (!s)
		return false;
	ctx->state = s;
	s->first = 1;
	ctx->SetStreamInfo = set_stream_info;
	ctx->SetParam = set_param;
	ctx->GetMaxRef = get_max_ref;
	ctx->NextPicture = next_picture;
	ctx->MarkPicture = mark_picture;
	ctx->GetReferences = get_references;
	ctx->MakeRepeat = make_repeat;
	ctx->Advance = advance;
	ctx->reserved = NULL;
	ctx->UpdateStats = update_stats;
	ctx->RestartGop = restart_gop;
	ctx->SceneChange = scene_change;
	ctx->MarkLongTerm = no_long_term;
	ctx->UseLongTerm = no_long_term;
	ctx->FlagPicture = flag_picture;
	ctx->Deinit = deinit;
	return true;
}
