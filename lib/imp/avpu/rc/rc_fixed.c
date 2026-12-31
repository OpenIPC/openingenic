/*
 * Algorithms without a model: constant QP, bypass, low latency.
 *
 * SPDX-License-Identifier: MIT
 */
#include "rc_int.h"

/* arguments of CheckCompliance that these do not look at */
#if RC_T41
#define CHECK_ARGS const AL_TPictureInfo *pic, int bits, int limit_skips
#else
#define CHECK_ARGS const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits
#endif

static void no_stream_info(AL_TRateCtrl_Self *self, int width, int height) {}
static void no_update(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits, bool skipped, int filler) {}
#if !RC_T31
static void no_learning(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits, const int *result) {}
#endif

static void always_fits(AL_TRateCtrl_Self *self, CHECK_ARGS, int *result)
{
	*result = 0;
}

/* ----
 * Constant QP: the initial QP, plus the IP delta for P and the IP and PB deltas for B pictures. The buffer
 * is reported as half full. T41 takes a QP or an offset with the picture. Two test modes of the T31
 * library: the QP runs up and down between the limits by one per picture; every picture gets 10 bytes of
 * filler.
 */
struct fixed {
	RC_CALLS
	uint8_t first;			/* 00 (28) */
	int qp;				/* 04 */
#if RC_T41
	int offset;			/* (30) the last one that came with a picture */
#else
	int constant;			/* 08 */
#endif
	int dir;			/* 0c */
	int min_qp[NR_QP_LIMITS];	/* 10 (38) */
	int max_qp[NR_QP_LIMITS];
	uint32_t bitrate, cpb;		/* 18 */
	uint16_t p_delta, b_delta;	/* 20 against I */
};
RC_SIZE(struct fixed, RC_OFF(0x24, 0x5c)); RC_AT(struct fixed, bitrate, RC_OFF(0x18, 0x50));

static void fixed_set_param(AL_TRateCtrl_Self *self, const AL_TRCParam *p, const AL_TGopParam *gop)
{
	struct fixed *s = rc_state(self);
	int i, type = s->first ? AL_SLICE_I : AL_SLICE_P;

	for (i = 0; i < NR_QP_LIMITS; i++) {
		s->min_qp[i] = rcp_min_qp(p)[i];
		s->max_qp[i] = rcp_max_qp(p)[i];
	}
	/* an initial QP outside the limits stops the original */
	s->qp = clamp(s->first ? p->iInitialQP : s->qp, s->min_qp[limit_index(type)], s->max_qp[limit_index(type)]);
	if (!s->first && !RC_T41)
		return;
	if (s->first) {
		s->cpb = p->uCPBSize;
		s->bitrate = p->uMaxBitRate;
#if RC_T41
		s->offset = 0;
#endif
	}
	s->p_delta = p->uIPDelta < 0 ? 0 : p->uIPDelta;
	s->b_delta = s->p_delta + (p->uPBDelta < 0 ? 0 : p->uPBDelta);
	s->first = 0;
}

static void ten_bytes_filler(AL_TRateCtrl_Self *self, CHECK_ARGS, int *result)
{
	*result = 10;
}

static void fixed_choose_qp(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, int16_t *out)
{
	struct fixed *s = rc_state(self);
	int qp = s->qp + pic_qp_offset(pic), min = s->min_qp[limit_index(pic->eType)], max = s->max_qp[limit_index(pic->eType)];

	if (pic->eType == AL_SLICE_P)
		qp += s->p_delta;
	else if (pic->eType == AL_SLICE_B)
		qp += s->b_delta;
#if RC_T41
	if (pic->bQPOffsetSet && !pic->bQPSet)
		s->offset = pic->iQPOffsetSet;
	*out = clamp(pic->bQPSet ? pic->iQPSet : qp + s->offset, min, max);
#else
	*out = clamp(qp, min, max);
	if (s->constant)
		return;
	if (s->qp >= max)
		s->dir = -1;
	else if (s->qp <= min)
		s->dir = 1;
	s->qp += s->dir;
#endif
}

static void fixed_removal_delay(AL_TRateCtrl_Self *self, int *ticks)
{
	const struct fixed *s = rc_state(self);

	*ticks = muldiv(s->cpb >> 1, TICKS, s->bitrate);
}

#if !RC_T41
static void fixed_half(AL_TRateCtrl_Self *self, int *value)
{
	*value = ((struct fixed *)rc_state(self))->cpb >> 1;
}
#endif

bool fixed_init(AL_TRateCtrl_Ctx *ctx, enum fixed_kind kind)
{
	struct rc_calls *c = rc_new(ctx, sizeof(struct fixed));
	struct fixed *s = ctx->state;
	int i;

	if (!c)
		return false;
	c->SetStreamInfo = no_stream_info;
	c->SetParam = fixed_set_param;
	c->CheckCompliance = kind == FIXED_FILLER ? ten_bytes_filler : always_fits;
#if !RC_T31
	c->Learn = no_learning;
#endif
	c->Update = no_update;
	c->ChoosePictureQP = fixed_choose_qp;
	c->GetRemovalDelay = fixed_removal_delay;
#if RC_T41
	s->p_delta = s->b_delta = 0;
#else
	c->GetBufferLevel = c->GetBufferSpace = fixed_half;
	s->constant = kind == FIXED_CONST;
#endif
	s->first = 1;
	s->qp = 26;
	s->dir = -1;
	for (i = 0; i < NR_QP_LIMITS; i++) {
		s->min_qp[i] = 0;
		s->max_qp[i] = 51;
	}
	return true;
}

/* ----
 * Bypass: the QP comes with the picture, else the initial one. T31 and T40 keep that one in a global
 * variable for all channels; here it has its place in the context, which needs no other state.
 */
#if RC_T41
struct bypass {
	RC_CALLS
	int qp;				/* (28) */
};
RC_SIZE(struct bypass, 0x2c);
#endif

static void bypass_set_param(AL_TRateCtrl_Self *self, const AL_TRCParam *p, const AL_TGopParam *gop)
{
#if RC_T41
	((struct bypass *)self)->qp = p->iInitialQP;
#else
	self->state = (void *)(intptr_t)p->iInitialQP;
#endif
}

static int bypass_qp(AL_TRateCtrl_Self *self)
{
#if RC_T41
	return ((struct bypass *)self)->qp;
#else
	return (intptr_t)self->state;
#endif
}

static void bypass_check(AL_TRateCtrl_Self *self, CHECK_ARGS, int *result) {}
static void bypass_get(AL_TRateCtrl_Self *self, int *value) {}

static void bypass_choose_qp(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, int16_t *qp)
{
	*qp = pic->bQPSet ? pic->iQPSet : bypass_qp(self);
}

bool bypass_init(AL_TRateCtrl_Ctx *ctx)
{
#if RC_T41
	struct rc_calls *c = rc_new(ctx, sizeof(struct bypass));

	if (!c)
		return false;
	((struct bypass *)ctx->state)->qp = 0;
#else
	struct rc_calls *c = &ctx->call;

	ctx->state = NULL;
	c->GetBufferLevel = c->GetBufferSpace = bypass_get;
#endif
	c->SetStreamInfo = no_stream_info;
	c->SetParam = bypass_set_param;
	c->CheckCompliance = bypass_check;
#if !RC_T31
	c->Learn = no_learning;
#endif
	c->Update = no_update;
	c->ChoosePictureQP = bypass_choose_qp;
	c->GetRemovalDelay = bypass_get;
	return true;
}

/* ----
 * Low latency: the hardware steers the QP inside the picture. Here only the starting QP follows, by type:
 * the average QP of the last picture, one more if it exceeded its target, one less if it stayed below
 * two thirds of it.
 */
#define NR_TYPES (RC_T41 ? 10 : 9)
struct low_latency {
	RC_CALLS
	uint8_t first;			/* 00 (28) */
	struct hrd hrd;			/* 08 */
	int last_type;			/* 48 (70) */
	uint32_t target[NR_TYPES];	/* 4c bits by type */
	int16_t qp[NR_TYPES];		/* 70 (9c) by type */
	int16_t min_qp[NR_QP_LIMITS];	/* 82 (b0) */
	int16_t max_qp[NR_QP_LIMITS];
	int16_t initial_qp;		/* 86 (bc) */
};
RC_SIZE(struct low_latency, RC_OFF(0x88, 0xc0)); RC_AT(struct low_latency, target, RC_OFF(0x4c, 0x74));
RC_AT(struct low_latency, min_qp, RC_OFF(0x82, 0xb0));

static void ll_reset_qp(struct low_latency *s)
{
	int i;

	for (i = 0; i < NR_TYPES; i++)
		s->qp[i] = s->initial_qp;
}

static void ll_set_stream_info(AL_TRateCtrl_Self *self, int width, int height)
{
	struct low_latency *s = rc_state(self);

	if (s->first)
		s->last_type = AL_SLICE_I;
	else
		ll_reset_qp(s);
}

static void ll_set_param(AL_TRateCtrl_Self *self, const AL_TRCParam *p, const AL_TGopParam *gop)
{
	struct low_latency *s = rc_state(self);
	uint32_t rate = p->uMaxBitRate & ~63u, timescale = p->uFrameRate * 1000;
	int i;

	if (!rate)
		rate = 64;
	if (s->first) {
		uint32_t delay = p->uInitialRemDelay < p->uCPBSize ? p->uInitialRemDelay : p->uCPBSize;

		hrd_init(&s->hrd, buffer_size(p->uCPBSize, rate), delay, p->uClkRatio, timescale, rate, true, true);
		s->first = 0;
	} else {
		hrd_change(&s->hrd, p->uClkRatio, timescale, rate);
	}
	memcpy(s->min_qp, rcp_min_qp(p), sizeof s->min_qp);
	memcpy(s->max_qp, rcp_max_qp(p), sizeof s->max_qp);
	s->initial_qp = p->iInitialQP;
	for (i = 0; i < NR_TYPES; i++)
		s->target[i] = GetTargetSize(p, gop, i);
	ll_reset_qp(s);
}

static void ll_update(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits,
		      bool skipped, int filler_bits)
{
	static const uint8_t fields[3] = { 2, 4, 6 };	/* frame, doubling, tripling */
	struct low_latency *s = rc_state(self);
	uint32_t blocks = nr_blocks8(st), limit;
	int qp = blocks ? (uint32_t)st->iSumQP / blocks : s->qp[pic->eType];

	limit = (pic->ePicStruct < 3 ? fields[pic->ePicStruct] : 0) * s->target[pic->eType] >> 1;
	if (bits > (int)limit)
		qp++;
	else if (bits < (int)(limit * 2) / 3)
		qp--;
	s->last_type = pic->eType;
	s->qp[pic->eType] = qp;
}

static void ll_choose_qp(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, int16_t *out)
{
	const struct low_latency *s = rc_state(self);

	*out = clamp(s->qp[pic->eType], s->min_qp[limit_index(pic->eType)], s->max_qp[limit_index(pic->eType)]);
}

static void ll_removal_delay(AL_TRateCtrl_Self *self, int *ticks)
{
	*ticks = hrd_margin(&((struct low_latency *)rc_state(self))->hrd);
}

#if !RC_T41
static void ll_level(AL_TRateCtrl_Self *self, int *bits)
{
	*bits = hrd_level(&((struct low_latency *)rc_state(self))->hrd);
}

static void ll_space(AL_TRateCtrl_Self *self, int *bits)
{
	const struct hrd *h = &((struct low_latency *)rc_state(self))->hrd;

	*bits = to_int((int64_t)h->size - hrd_level(h));
}
#endif

bool low_latency_init(AL_TRateCtrl_Ctx *ctx)
{
	struct rc_calls *c = rc_new(ctx, sizeof(struct low_latency));
	struct low_latency *s = ctx->state;
	int i;

	if (!c)
		return false;
	c->SetStreamInfo = ll_set_stream_info;
	c->SetParam = ll_set_param;
	c->CheckCompliance = always_fits;
#if !RC_T31
	c->Learn = no_learning;
#endif
	c->Update = ll_update;
	c->ChoosePictureQP = ll_choose_qp;
	c->GetRemovalDelay = ll_removal_delay;
#if !RC_T41
	c->GetBufferLevel = ll_level;
	c->GetBufferSpace = ll_space;
#endif
	for (i = 0; i < NR_QP_LIMITS; i++) {
		s->min_qp[i] = 0;
		s->max_qp[i] = 51;
	}
	s->first = 1;
	return true;
}
