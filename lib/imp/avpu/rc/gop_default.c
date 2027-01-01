/*
 * GOP manager for the default, low-delay and adaptive modes.
 *
 * Default: I or P pictures with up to four B pictures between them; the picture after the B pictures is
 * coded first, `b_left` counts the B pictures then due. Low delay: no reordering, the IDR interval is the
 * GOP, a gradual refresh (GDR) can replace IDR pictures; in the B form each picture of a group gets a QP
 * offset by position. Adaptive: the number of B pictures rises while there are few intra blocks and
 * falls when there are many.
 *
 * SPDX-License-Identifier: MIT
 */
#include "gop.h"

struct gop_default {
	AL_TGopParam p;			/* 00 */
	uint8_t first;			/* 1c; T41 20 */
	int b_left;			/* 20 B pictures to code before the next reference; low delay B: position */
	int to_i, to_idr;		/* 24 pictures */
	int to_lt;			/* 2c */
	int order;			/* 30 source number of the next picture */
#if RC_T41
	uint8_t second;			/* 38 interlaced: the second field of the frame is next */
#endif
	int idr_order;			/* 34; T41 3c, in fields */
#if !RC_T41
	int poc_sum;			/* 38 */
#endif
	int frame_num;			/* 3c; T41 40 and so on */
	int video_mode;			/* 40 0 = progressive */
	int restart_window;		/* 44 a restart may shorten the GOP by this */
	uint32_t restart_at, scene_at;	/* 48 bit n: picture n from now */
	uint8_t nr_b, wanted_b, max_b;	/* 50 */
#if RC_T41
	uint8_t owed;			/* 57 references replaced by repetitions: so many B pictures less */
#endif
	uint8_t started;		/* 53; T41 58 */
	uint8_t make_lt, use_lt, have_lt;	/* 54 */
	uint8_t flag_next;		/* 57 */
	uint8_t b_only;			/* 58 */
	uint16_t lcu_width, lcu_height;	/* 5a */
	int gdr_start;			/* 60 */
#if RC_T41
	uint8_t restarting;		/* 68 a refresh that begins with an IDR picture is not finished */
	uint8_t gdr_request;		/* 69 */
#endif
	int codec;			/* 64 1 = H.265 */
	int to_golden;			/* 68 */
	uint8_t golden;			/* 6c */
};
RC_SIZE(struct gop_default, RC_OFF(0x70, 0x78)); RC_AT(struct gop_default, video_mode, RC_OFF(0x40, 0x44));
RC_AT(struct gop_default, gdr_start, RC_OFF(0x60, 0x64)); RC_AT(struct gop_default, nr_b, RC_OFF(0x50, 0x54));
RC_AT(struct gop_default, lcu_width, RC_OFF(0x5a, 0x5e)); RC_AT(struct gop_default, golden, RC_OFF(0x6c, 0x74));

#if RC_T41
#define SECOND(s) (s)->second
#define OWED(s) (s)->owed
#define FIELDS(s) ((s)->video_mode ? 2 : 1)
#else
#define SECOND(s) 0
#define OWED(s) 0
#define FIELDS(s) 1
#endif

/* pictures to the next IDR picture: the interval or the first request, not inside a group of B pictures */
static void plan_idr(struct gop_default *s)
{
	int n;

	s->to_idr = s->restart_at ? __builtin_ctz(s->restart_at) : NO_IDR;
	if (s->p.uFreqIDR < NO_IDR) {
		n = s->idr_order / FIELDS(s) - s->order + s->p.uFreqIDR;
		if (n < s->b_left)
			n = s->b_left;
		if (n < s->to_idr)
			s->to_idr = n;
	}
}

static void set_stream_info(AL_TGopMngrCtx *ctx, int codec, int video_mode, uint16_t lcu_width, uint16_t lcu_height)
{
	struct gop_default *s = ctx->state;

	s->video_mode = video_mode;
	s->codec = codec;
	s->lcu_width = lcu_width;
	s->lcu_height = lcu_height;
}

/* a multiple of the GOP length, except in low delay */
static uint32_t idr_interval(const AL_TGopParam *p)
{
	uint32_t n = p->uFreqIDR, len = p->uGopLength;

	if (n >= NO_IDR)
		return NO_IDR;
	return !(p->eMode & GOP_FLAG_LOW_DELAY) && len > 1 ? (n + len - 1) / len * len : n;
}

static void first_param(struct gop_default *s, const AL_TGopParam *p)
{
	uint8_t b;

	s->p = *p;
	s->p.uFreqIDR = idr_interval(p);
	s->b_only = p->eMode & AL_GOP_FLAG_B_ONLY;
	switch (p->eMode) {
	case AL_GOP_MODE_LOW_DELAY_P: s->max_b = 0; break;
	case AL_GOP_MODE_LOW_DELAY_B: s->max_b = p->uGopLength; break;
	case AL_GOP_MODE_ADAPTIVE: s->max_b = p->uNumB; break;
	default: s->max_b = p->uGopLength < 6 ? p->uGopLength - 2 : 4;
	}
	b = p->eMode == AL_GOP_MODE_ADAPTIVE ? 0 : p->uNumB < s->max_b ? p->uNumB : s->max_b;
	s->nr_b = s->wanted_b = b;
	s->restart_window = p->uGopLength > 64 ? 32 : p->uGopLength / 2;
	s->b_left = s->to_i = s->to_idr = s->to_lt = 0;
	s->order = s->idr_order = s->frame_num = 0;
#if RC_T41
	s->second = s->owed = s->gdr_request = 0;
	s->restarting = p->eGdrMode != 0;
#else
	s->poc_sum = 0;
#endif
	s->restart_at = s->scene_at = 1;
	s->started = s->make_lt = s->use_lt = s->have_lt = s->flag_next = 0;
	s->gdr_start = 0;
	s->to_golden = p->uFreqGoldenRef;
	s->golden = p->uFreqGoldenRef != 0;
	s->first = 0;
}

/* While running: length, IDR interval, number of B pictures. */
#if RC_T41
static void set_param(AL_TGopMngrCtx *ctx, const AL_TGopParam *p)
#else
static void set_param(AL_TGopMngrCtx *ctx, const AL_TGopParam *p, int codec)
#endif
{
	struct gop_default *s = ctx->state;
	int old_len = s->p.uGopLength, to_i;
	uint32_t interval;

	if (s->first) {
		first_param(s, p);
		return;
	}
	if (p->eMode != s->p.eMode)	/* not supported; the original stops the process */
		return;
	s->p.uGopLength = p->uGopLength;
	interval = idr_interval(p);
	if (s->p.uFreqIDR != interval) {
		s->p.uFreqIDR = interval;
		plan_idr(s);
	}
	to_i = s->to_i + p->uGopLength - old_len;
	s->to_i = s->to_idr < to_i ? s->to_idr : to_i;
	if (s->p.uNumB != p->uNumB) {
		s->wanted_b = p->uNumB;
		if (!s->b_left)
			s->nr_b = p->uNumB;
		s->p.uNumB = p->uNumB;
	}
}

#if RC_T41
int AL_DPBConstraint_GetMaxRef_DefaultGopMngr(const AL_TGopParam *, int codec, int video_mode);

static int get_max_ref(AL_TGopMngrCtx *ctx)
{
	struct gop_default *s = ctx->state;

	return AL_DPBConstraint_GetMaxRef_DefaultGopMngr(&s->p, s->codec, s->video_mode);
}
#else
int AL_DPBConstraint_GetMaxRef_DefaultGopMngr(const AL_TGopParam *, int codec);

static int get_max_ref(AL_TGopMngrCtx *ctx, int codec)
{
	return AL_DPBConstraint_GetMaxRef_DefaultGopMngr(ctx->state, codec);
}
#endif

static bool golden_due(const struct gop_default *s, int type)
{
	return s->golden && (type == AL_SLICE_I || (type == AL_SLICE_P && s->to_golden < 1));
}

/* index into the reference sets of the parameter set; more B pictures than those know get 0 */
static uint8_t set_index(const uint8_t table[8], unsigned int n)
{
	return n < 8 ? table[n] : 0;
}

/* default modes: type, number of pictures coded later but shown before */
static int next_reordered(struct gop_default *s, AL_TPictureInfo *pic, bool *is_b)
{
	static const uint8_t i_set[8] = { 0, 2, 3, 13, 18 }, p_set[8] = { 1, 4, 5, 14, 19 };
	int nr_b = s->nr_b > OWED(s) ? s->nr_b - OWED(s) : 0, ahead;
	bool no_i = SECOND(s) && s->p.uGopLength > 1;	/* the second field of an I frame is a P field */

	if (s->to_i < 1 && s->to_idr < 1) {
		pic->eType = no_i ? s->b_only ^ 1 : AL_SLICE_I;
		if (!SECOND(s))
			pic->uFlags |= AL_PICT_INFO_IS_IDR;
		pic->uGopPos = no_i && s->b_only ? 7 : 0;
		return 0;
	}
	if (s->b_left > 0) {
		pic->eType = AL_SLICE_B;
		pic->uGopPos = 6;
		*is_b = true;
		return 0;
	}
	if (nr_b < s->to_i) {
		pic->eType = s->b_only ^ 1;
		pic->uGopPos = s->b_only ? 7 : set_index(p_set, nr_b);
		return nr_b;
	}
	if (s->to_idr <= nr_b && s->to_idr <= s->to_i) {
		/* last pictures before an IDR picture */
		pic->eType = s->b_only ^ 1;
		pic->uGopPos = s->b_only ? 7 : s->to_idr ? set_index(p_set, s->to_idr - 1) : 0;
		return s->to_i < 2 ? 0 : s->to_i - 1;
	}
	ahead = s->to_i < 0 ? 0 : s->to_i;
	pic->eType = no_i ? AL_SLICE_P : AL_SLICE_I;
	pic->uGopPos = set_index(i_set, ahead);
	return ahead;
}

static uint32_t gdr_pictures(const struct gop_default *s)
{
	return s->p.eGdrMode == AL_GDR_VERTICAL ? s->lcu_width :
	       RC_T41 || s->p.eGdrMode == AL_GDR_HORIZONTAL ? s->lcu_height : 0;
}

#if RC_T41
/* place in the refresh period; it has its own length */
static uint32_t gdr_pos(const struct gop_default *s)
{
	return s->p.uFreqRP ? (uint32_t)(s->order - s->gdr_start) % s->p.uFreqRP : 0;
}

static void next_low_delay(struct gop_default *s, AL_TPictureInfo *pic)
{
	bool idr = s->to_idr < 1 || s->restart_at == 1, b = s->p.eMode == AL_GOP_MODE_LOW_DELAY_B;
	int len = s->p.uGopLength;

	if (s->p.eGdrMode) {
		uint32_t pos = gdr_pos(s), n = gdr_pictures(s);

		idr = s->restarting && s->gdr_start == s->order;
		if (s->gdr_request || (!s->restarting && pos < n)) {
			pic->eGdrMode = s->p.eGdrMode;
			pic->uGdrPos = s->gdr_request ? 0 : pos;
			if (!pic->uGdrPos)
				pic->iRecoveryCnt = n - 1;
		}
		if ((s->codec == 1 || s->codec == 5) && !s->video_mode)
			pic->iRecoveryCnt *= 2;	/* in POC */
	}
	if (idr && !SECOND(s)) {
		pic->eType = AL_SLICE_I;
		pic->uFlags |= AL_PICT_INFO_IS_IDR;
	} else if (idr && len < 2) {
		pic->eType = AL_SLICE_I;
	} else {
		pic->eType = b ? AL_SLICE_B : AL_SLICE_P;
		pic->uGopPos = idr ? b : b && s->to_i < len - 1 ? len + 9 - s->b_left : 1;
	}
}
#else
static void next_low_delay(struct gop_default *s, AL_TPictureInfo *pic)
{
	bool idr = s->to_idr < 1, b = s->p.eMode == AL_GOP_MODE_LOW_DELAY_B;
	int len = s->p.uGopLength;

	if (s->p.eGdrMode) {
		uint32_t pos = idr || !s->p.uFreqIDR ? 0 : (uint32_t)(s->order - s->gdr_start) % s->p.uFreqIDR;
		uint32_t n = gdr_pictures(s);

		if (pos < n) {		/* one column or row of intra LCUs per picture */
			pic->eGdrMode = s->p.eGdrMode;
			pic->uGdrPos = pos;
			if (!pos)
				pic->iRecoveryCnt = n - 1;
		}
		if (s->codec == 1 && !s->video_mode)
			pic->iRecoveryCnt *= 2;	/* in POC */
		if (s->order)
			idr = false;
	}
	if (idr) {
		pic->eType = AL_SLICE_I;
		pic->uFlags |= AL_PICT_INFO_IS_IDR;
	} else {
		pic->eType = b ? AL_SLICE_B : AL_SLICE_P;
		pic->uGopPos = b && s->to_i < len - 1 ? len + 9 - s->b_left : 1;
	}
	if (b && len > 1)
		pic->uGopPosLowDelay = s->b_left == 2 ? 1 : s->b_left == len ? 3 : 2;
}
#endif

/* T40: a refresh moves idr_order for the IDR interval, but the POC runs on. */
static int poc_start(const struct gop_default *s)
{
	return RC_T40 && s->p.eGdrMode ? 0 : s->idr_order;
}

static void next_picture(AL_TGopMngrCtx *ctx, AL_TPictureInfo *pic)
{
	struct gop_default *s = ctx->state;
	bool is_b = false, low_delay = s->p.eMode & GOP_FLAG_LOW_DELAY;
	int ahead = 0;

	memset(pic, 0, sizeof *pic);
	pic->uFlags = PICT_FRAME;
	if (low_delay)
		next_low_delay(s, pic);
	else
		ahead = next_reordered(s, pic, &is_b);

	if (golden_due(s, pic->eType))
		pic->uFlags |= PICT_IS_GOLDREF;
	if (s->scene_at & (1u << (ahead & 31)))
		pic->uFlags |= AL_PICT_INFO_SCN_CHG;
	if (is_b) {
		pic->uSrcOrder = s->order - 1;
	} else {
		pic->uFlags |= AL_PICT_INFO_IS_REF;
		pic->uSrcOrder = s->order + ahead;
	}
	pic->uSrcOrder = pic->uSrcOrder * FIELDS(s) + SECOND(s);
	if (!(pic->uFlags & AL_PICT_INFO_IS_IDR)) {
		pic->iFrameNum = s->frame_num;
		pic->iPOC = pic->uSrcOrder - poc_start(s);
	}
	if (!s->video_mode)
		pic->iPOC *= 2;
	if (RC_T41 && s->p.uGopLength < 2)
		return;
	pic->uDpbOutputDelay = is_b || low_delay ? 2 : (ahead + (s->max_b ? 2 : 1)) * 2;
}

static void mark_picture(AL_TGopMngrCtx *ctx, AL_TPictureInfo *pic)
{
	struct gop_default *s = ctx->state;
	bool lt = false;

	if (pic->uFlags & AL_PICT_INFO_IS_REF)
		lt = (s->to_lt < 1 && s->p.uFreqLT) || s->make_lt || ((pic->uFlags & AL_PICT_INFO_IS_IDR) && s->have_lt);
	pic->eMarking = lt ? AL_REF_LONG_TERM : AL_REF_SHORT_TERM;
	if (s->use_lt && s->have_lt)
		pic->uFlags |= PICT_USE_LT;
	if (s->flag_next && pic->eType != AL_SLICE_I)
		pic->uFlags |= AL_PICT_INFO_NOT_SHOWABLE;
}

/* Pictures not referred to now that later pictures need: the long-term one and the nearest. */
static void keep_others(struct pic_refs *refs, struct ref_pic_set *set, int long_term, int near, int second)
{
	if (long_term < 0)
		return;
	if (long_term == refs->ref[0].poc) {
		if (long_term != near && !(RC_T41 && near == refs->ref[1].poc))
			refs_keep(refs, set, near, AL_REF_SHORT_TERM);
		if (long_term != refs->ref[1].poc)
			return;
	} else if (long_term != refs->ref[1].poc) {
		refs_keep(refs, set, long_term, AL_REF_LONG_TERM);
		return;
	}
	if (long_term != second && !(RC_T41 && second == refs->ref[0].poc))
		refs_keep(refs, set, second, AL_REF_SHORT_TERM);
}

static void get_references(AL_TGopMngrCtx *ctx, AL_TPictureInfo *pic, const struct avail_refs *avail, struct pic_refs *refs,
			   struct ref_pic_set *set)
{
	const struct gop_default *s = ctx->state;
	int index = (int8_t)pic->uGopPos, long_term, first, second = -1;
	bool use_lt = pic->uFlags & PICT_USE_LT;

	refs_clear(refs, set);
	pic->uGopPos = -1;
	if (pic->eType == AL_SLICE_I) {
		if (pic->uFlags & AL_PICT_INFO_IS_IDR)
			return;
		if (avail->nr_long)
			refs_keep(refs, set, refs_long_term(avail, pic->iPOC), AL_REF_LONG_TERM);
		refs_keep(refs, set, refs_nearest(avail, pic->iPOC, false), AL_REF_SHORT_TERM);
		return;
	}
	long_term = refs_long_term(avail, pic->iPOC);

	if (pic->eType == AL_SLICE_B) {
		first = refs_before(avail, pic->iPOC, false);
		switch (index) {
		case 1: second = first; break;
		case 6: second = refs_after(avail, pic->iPOC); break;
		case 7: second = refs_before(avail, first, false); break;
		default: second = pic->iPOC - (index - 7) * pic_fields(pic->ePicStruct); break;
		}
		refs_set(&refs->ref[0], avail, first);
		refs_set(&refs->ref[1], avail, use_lt ? long_term : second);
		refs_fill_gap(pic, refs);
		refs_use(set, &refs->ref[0]);
		if (refs->ref[1].poc != refs->ref[0].poc)
			refs_use(set, &refs->ref[1]);
	} else {
		first = refs_nearest(avail, pic->iPOC, false);
		refs_set(&refs->ref[0], avail, use_lt ? long_term : first);
		refs_use(set, &refs->ref[0]);
		if (s->p.bLTRC && refs_marking(avail, long_term) != AL_REF_NONE && long_term != refs->ref[0].poc) {
			second = long_term;
			refs_set(&refs->ref[1], avail, second);
			refs_use(set, &refs->ref[1]);
		}
	}
	keep_others(refs, set, long_term, first, second);
}

/* The planned picture is replaced by a repetition of the last one. */
static void make_repeat(AL_TGopMngrCtx *ctx, AL_TPictureInfo *pic)
{
	const struct gop_default *s = ctx->state;

	if (pic->eType != AL_SLICE_B && !SECOND(s)) {
		pic->uSrcOrder = s->order * FIELDS(s);
		pic->iPOC = pic->uSrcOrder - poc_start(s);
		if (!RC_T41 || !s->video_mode)
			pic->iPOC *= 2;
	}
	pic->eType = AL_SLICE_SKIP;
	pic->iFrameNum = s->frame_num;
	pic->uFlags = PICT_FRAME;
	if (!RC_T41 || !s->video_mode)
		pic->ePicStruct = 0;
	pic->uGopPos = -1;
}

/* Requests move one picture nearer; one that was due stays due if the picture was only a repetition. */
static uint32_t shift_request(uint32_t mask, bool repeat)
{
	return mask >> 1 | (repeat && (mask & 1));
}

/* A repetition instead of a reference: the next group has a B picture less. T41 keeps count of them. */
static void drop_b(struct gop_default *s)
{
#if RC_T41
	if (s->nr_b)
		s->owed++;
#else
	if (s->nr_b)
		s->nr_b--;
#endif
}

/* number of B pictures of the next group */
static void next_group(struct gop_default *s, int type, bool repeat)
{
	int left = s->b_left - 1, n;
	bool limited = true;

	if (s->p.eMode == AL_GOP_MODE_LOW_DELAY_B) {
		s->b_left = left;
		if (left < 1) {
			s->nr_b = s->wanted_b;
			s->b_left = s->p.uGopLength;
		}
		return;
	}
	if (s->b_left >= 1)
		s->b_left = left;
	if (repeat) {
		if (!RC_T41 || left < 0)
			drop_b(s);
		return;
	}
	if (left >= 0) {
		if (!left)
			s->nr_b = s->wanted_b;
		return;
	}

	/* a reference was coded; its B pictures come now, fewer at the end of the GOP */
	n = s->nr_b > OWED(s) ? s->nr_b - OWED(s) : 0;
	if (n < s->to_idr || s->to_i < s->to_idr) {
		limited = s->to_i < n;
		if (limited)
			n = s->to_i;
	} else if (s->to_i - 1 <= n) {
		n = s->to_i - 1;
	}
	s->b_left = n;
	if (limited)
		s->nr_b = n;
#if RC_T41
	else
		s->owed = 0;
#endif
	if ((type == AL_SLICE_I && s->to_i < 1) || (s->p.eMode == AL_GOP_MODE_ADAPTIVE && !s->b_left))
		s->nr_b = s->wanted_b;
	if (s->golden && (type == AL_SLICE_P || type == AL_SLICE_I))
		s->to_golden--;
}

#if RC_T41
static void advance_gdr(struct gop_default *s, const AL_TPictureInfo *pic)
{
	bool requested = s->gdr_request;

	s->gdr_request = 0;
	if (requested)
		s->restarting = 0;
	if (pic->eGdrMode && !pic->uGdrPos)
		s->gdr_start = s->order;
	if (s->restarting && gdr_pictures(s) - 1 == gdr_pos(s))
		s->restarting = 0;
}
#endif

static void advance(AL_TGopMngrCtx *ctx, const AL_TPictureInfo *pic)
{
	struct gop_default *s = ctx->state;
	int type = pic->eType;
	bool repeat = type == AL_SLICE_SKIP, restart = pic->uFlags & AL_PICT_INFO_IS_IDR;
	bool second_of_i = false;

	if (restart) {
		s->idr_order = pic->uSrcOrder;
		s->frame_num = 0;
#if !RC_T41
		s->poc_sum = 0;
#endif
	}
	s->use_lt = 0;
#if RC_T41
	second_of_i = s->p.eMode == AL_GOP_MODE_LOW_DELAY_B ? pic->iPOC == 1 : s->to_i < 1 && s->second;
	advance_gdr(s, pic);
	if (pic->eMarking == AL_REF_LONG_TERM) {
		s->have_lt = 1;
		s->make_lt = 0;
	}
	if (s->video_mode) {
		s->second ^= 1;
		if (s->second)
			return;
	}
	s->order++;
#else
	if (pic->eGdrMode && !pic->uGdrPos) {
		restart = true;
		if (RC_T40)
			s->idr_order = pic->uSrcOrder;
		s->gdr_start = s->order;
	}
	s->order++;
#endif
	if (repeat && !s->started)
		return;
	s->started = 1;

	if (golden_due(s, type))
		s->to_golden = s->p.uFreqGoldenRef;
	if (restart || second_of_i) {
		if (restart)
			s->to_golden = s->nr_b ? 0 : s->p.uFreqGoldenRef;
		s->b_left = 0;
		s->nr_b = s->wanted_b;
		if (s->golden)
			s->to_golden--;
	} else {
		next_group(s, type, repeat);
	}
	s->restart_at = shift_request(s->restart_at, repeat);
	s->scene_at = shift_request(s->scene_at, repeat);

	if (restart || second_of_i)
		plan_idr(s);
	else
		s->to_idr--;
	if (restart || second_of_i || type == AL_SLICE_I) {
		if (s->to_i < 0)
			s->to_i = 0;
		if (s->to_idr < s->p.uGopLength)
			s->to_i = s->to_idr;
		else
			s->to_i += s->p.uGopLength - 1;
	} else {
		s->to_i--;
	}

	if (pic->eMarking == AL_REF_LONG_TERM) {
		s->have_lt = 1;
		s->make_lt = 0;
		s->to_lt = s->p.uFreqLT - 1;
	} else {
		s->to_lt--;
	}
	if (pic->uFlags & AL_PICT_INFO_NOT_SHOWABLE)
		s->flag_next = 0;
#if !RC_T41
	s->poc_sum += pic_fields(pic->ePicStruct);
#endif
	if (pic->uFlags & AL_PICT_INFO_IS_REF)
		s->frame_num++;
}

#if RC_T41
static void update_stats(AL_TGopMngrCtx *ctx, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st)
#else
static void update_stats(AL_TGopMngrCtx *ctx, int unused, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st)
#endif
{
	struct gop_default *s = ctx->state;
	uint32_t blocks = nr_blocks8(st);
	int intra;

	if (s->p.eMode != AL_GOP_MODE_ADAPTIVE)
		return;
	if (pic->uFlags & AL_PICT_INFO_SCN_CHG) {
		s->nr_b = s->wanted_b = 0;
		return;
	}
	if (pic->eType != AL_SLICE_P || !blocks)
		return;
	intra = percent(st->uNumIntra, blocks);
	if (intra > 35 && s->wanted_b)
		s->wanted_b--;
	else if (intra < 10 && s->wanted_b < s->max_b)
		s->wanted_b++;
}

/* The picture `delay` pictures from now becomes an IDR picture. */
static void restart_gop(AL_TGopMngrCtx *ctx, unsigned int delay)
{
	struct gop_default *s = ctx->state;
	int n = delay;

	if (!SECOND(s)) {
		if (n <= s->to_idr)
			s->to_idr = n;
		if (n < s->to_i || (!s->restart_at && n <= s->to_i + s->restart_window))
			s->to_i = n;
		s->nr_b = (s->to_i > s->wanted_b ? s->wanted_b : s->to_i < 1 ? 0 : s->to_i - 1) + OWED(s);
		s->restart_at |= 1u << (delay & 31);
	}
#if RC_T41
	s->restarting = s->p.eGdrMode != 0;
	if (s->restarting)
		s->gdr_start = s->order;
#endif
}

#if RC_T41
/* Begin a refresh with the next picture. */
static void restart_gdr(AL_TGopMngrCtx *ctx)
{
	((struct gop_default *)ctx->state)->gdr_request = 1;
}
#endif

static void scene_change(AL_TGopMngrCtx *ctx, unsigned int delay)
{
	struct gop_default *s = ctx->state;

	if (delay > 31)			/* the original stops the process */
		return;
	s->scene_at |= 1u << delay;
	restart_gop(ctx, delay);
}

static void mark_long_term(AL_TGopMngrCtx *ctx)
{
	struct gop_default *s = ctx->state;

	if (s->p.bEnableLT)
		s->make_lt = 1;
}

static void use_long_term(AL_TGopMngrCtx *ctx)
{
	struct gop_default *s = ctx->state;

	if (s->p.bEnableLT)
		s->use_lt = 1;
}

static void flag_picture(AL_TGopMngrCtx *ctx)
{
	((struct gop_default *)ctx->state)->flag_next = 1;
}

static void deinit(AL_TGopMngrCtx *ctx)
{
	AL_Allocator_Free(ctx->allocator, ctx->handle);
}

bool gop_default_init(AL_TGopMngrCtx *ctx, AL_TAllocator *allocator)
{
	struct gop_default *s = ctx_alloc(allocator, sizeof *s, &ctx->handle);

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
	ctx->MarkLongTerm = mark_long_term;
	ctx->UseLongTerm = use_long_term;
	ctx->FlagPicture = flag_picture;
#if RC_T41
	ctx->RestartGdr = restart_gdr;
#endif
	ctx->Deinit = deinit;
	return true;
}
