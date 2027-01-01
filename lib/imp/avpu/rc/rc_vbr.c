/*
 * Variable bit rate and its capped forms.
 *
 * The buffer fills at the maximal rate and pauses when full. The paused time is the measure of the
 * average rate: with the target rate it would be (max - target) / max of the stream's time. The QP falls
 * when a picture was smaller than its share and the pause is long enough, it rises when the picture was
 * bigger and the pause too short. The buffer must not run empty; full does not matter.
 *
 * Capped VBR and capped quality: the same, but the QP does not fall further once the PSNR of a picture
 * exceeds the limit. Capped quality also lowers the QP without looking at the pause, so bits that quiet
 * scenes save are not saved for later. (AL_RC_CAPPED_QUALITY differs from capped VBR in this only.)
 *
 * T41 also raises the QP for a picture above the maximal rate although the average allows it: at twice that
 * size at once, else if the stream did not pause enough.
 *
 * SPDX-License-Identifier: MIT
 */
#include <math.h>
#include "rc_int.h"

/* ticks a picture lasts, as a fraction in lowest terms */
static uint64_t picture_ticks(const struct hrd *h, uint32_t *per)
{
	uint64_t ticks = (uint64_t)h->clk * TICKS, a = ticks, b = at_least_1(h->timescale), t;

	while (b) {
		t = a % b;
		a = b;
		b = t;
	}
	*per = at_least_1(h->timescale) / a;
	return ticks / a;
}

/* pause so far, in ticks, that belongs to an average rate */
static uint64_t pause_at(const struct hrd *h, uint32_t rate)
{
	uint32_t per;
	uint64_t ticks = picture_ticks(h, &per);

	return (uint64_t)(h->bitrate - rate) * h->pictures * ticks / ((uint64_t)h->bitrate * per);
}

/*
 * After seven hours, or before the product above passes 64 bits, the older half of the account is dropped; the
 * average stays. In the original the product wraps, at 4 Mbit/s after an hour, and the rate leaves its target.
 * On T40 idle can be below zero for one picture.
 */
static void shorten_account(struct hrd *h)
{
	uint32_t per;
	uint64_t ticks = picture_ticks(h, &per);

	if ((h->pictures * ticks / per > 0x80000000 || h->pictures > UINT64_MAX / 2 / h->bitrate / at_least_1(ticks)) &&
	    h->idle < 0xf0000000) {
		h->idle /= 2;
		h->pictures /= 2;
		h->total_bits /= 2;
	}
}

/* state before the picture was put into the buffer */
struct before { int level; uint64_t pause_high, pause_low; };

static int next_change(struct adaptive *s, const AL_TPictureInfo *pic, struct pic_result *r, const struct before *before)
{
	bool below;
	int level = hrd_level(&s->hrd), cap = s->hrd.size, type = pic->eType, wanted, pictures, dqp = 0, end;
	struct sizes z;

	if (type != AL_SLICE_I && three_quarters(level) < r->bits)
		adaptive_catch_peak(s, r->bits, level);
	wanted = adaptive_wanted(s, pic, r, false, 0, NULL);
	below = RC_T41 ? (uint32_t)r->bits < (uint32_t)wanted : r->bits < wanted;	/* a B picture's can pass 2^31 */
	if (below) {
		if (!s->limit_credit || before->pause_low <= s->hrd.idle)
			dqp = adaptive_search(s, pic, r->bits, wanted, -1);
	} else if (r->bits > wanted && s->hrd.idle <= before->pause_high) {
		dqp = adaptive_search(s, pic, r->bits, wanted, 1);
	} else if (RC_T41 && r->bits > wanted && type != AL_SLICE_I) {
		int most = s->max_bits;

		if (before->pause_low < s->hrd.idle)
			most *= 2;
		if (r->bits > most)
			dqp = adaptive_search(s, pic, r->bits, most, 1);
	}

	pictures = adaptive_look_ahead(s);
	adaptive_predict(s, dqp, cap, &z);
	end = to_int((int64_t)pictures * (int)s->max_bits + level - adaptive_drain(s, &z, pictures));
	if (s->gop.eMode & GOP_FLAG_LOW_DELAY) {
		if (end < cap / 6 && dqp < 1)
			dqp += s->unit;
	} else if (s->gop.uGopLength > 1 && type != AL_SLICE_I) {
		int qp = s->qp + dqp + s->ip_delta;
		int i_size = predict_size(s->bits[AL_SLICE_I], s->bits_qp[AL_SLICE_I], qp < 0 ? 0 : qp, s->step[AL_SLICE_I], s->max_change);

		if (end < cap / 4 + i_size && dqp < 1)
			dqp += s->unit;
	} else if (level < cap / 6 && level < before->level) {
		dqp += s->unit;
	}
	if (r->still)
		dqp = adaptive_still(s, dqp);
	return clamp(dqp, -s->max_change, s->max_change);
}

static int vbr_change(struct adaptive *s, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits, bool skipped,
		      int filler_bits)
{
	struct pic_result r;
	struct before before;
	uint32_t high = muldiv(s->target_rate, 104, 100);

	adaptive_measure(&r, st, bits);
	if (pic->eType == AL_SLICE_P && s->auto_ip)
		adaptive_auto_ip(s, r.intra_pct);
	shorten_account(&s->hrd);
	before.pause_high = pause_at(&s->hrd, high < s->hrd.bitrate ? high : s->hrd.bitrate);
	before.pause_low = pause_at(&s->hrd, muldiv(s->target_rate, 95, 100));
	before.level = hrd_level(&s->hrd);
	adaptive_account(s, pic, &r, filler_bits);
	if (RC_T41 && (pic->uFlags & AL_PICT_INFO_NOT_SHOWABLE))
		return 0;
	if (skipped)
		return adaptive_after_skip(s, r.still);
	if (!(pic->uFlags & AL_PICT_INFO_IS_REF) && s->gop.uGopLength > 1)
		return 0;
	return next_change(s, pic, &r, &before);
}

static void change_qp(struct adaptive *s, int dqp, const AL_TPictureInfo *pic)
{
	int qp = (int16_t)(s->qp + dqp);

	/*
	 * T41 has no limits for skipped pictures, and the original's index finds these two instead of a table
	 * entry. It shows: after a lower maximum prev_qp can be above it, and the level rises past it.
	 */
	if (RC_T41 && pic->eType == AL_SLICE_SKIP)
		s->qp = clamp(qp, s->base_qp, s->prev_qp);
	else
		s->qp = clip_qp(s, qp, pic->eType);
}

static void vbr_update(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits,
		       bool skipped, int filler_bits)
{
	struct adaptive *s = rc_state(self);

	change_qp(s, vbr_change(s, pic, st, bits, skipped, filler_bits), pic);
}

/*
 * Older compilers call libgcc for this, and that may be built for the other FPU
 * mode.  Both halves are exact, so the sum is rounded once, as in one conversion.
 */
static double to_double(uint64_t v)
{
	return (double)(uint32_t)(v >> 32) * 4294967296.0 + (double)(uint32_t)v;
}

/* PSNR in 1/1000 dB / 10: 1000 * log10(peak^2 / mean squared error) */
static int psnr(const struct adaptive *s, const AL_TEncSliceStatus *st)
{
	uint64_t mse = s->num_pel ? st->uUnk60 * 1000 / (int64_t)s->num_pel : 0;
	uint64_t ratio = (uint64_t)(int64_t)(s->max_pel * s->max_pel * 1000) / (mse ? mse : 1);

	if (!ratio)			/* log10(0): what minus infinity becomes on these CPUs */
		return !RC_T31 ? INT32_MIN : INT32_MAX;
	return (int)(log10(to_double(ratio)) * 1000.0);
}

static void capped_update(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits,
			  bool skipped, int filler_bits)
{
	struct adaptive *s = rc_state(self);
	int dqp = vbr_change(s, pic, st, bits, skipped, filler_bits);
	int quality = RC_T41 || dqp < 0 ? psnr(s, st) : 0;

	if (dqp < 0 && s->max_quality < quality)
		dqp = 0;
#if RC_T41
	s->quality[pic->eType % 10] = quality;
#endif
	change_qp(s, dqp, pic);
}

bool vbr_init(AL_TRateCtrl_Ctx *ctx, const struct rc_kind *kind)
{
	struct rc_calls *c = adaptive_init(ctx, kind);

	if (!c)
		return false;
	c->Update = vbr_update;
	return true;
}

bool capped_init(AL_TRateCtrl_Ctx *ctx, const struct rc_kind *kind)
{
	struct rc_calls *c = adaptive_init(ctx, kind);

	if (!c)
		return false;
	c->Update = capped_update;
	return true;
}
