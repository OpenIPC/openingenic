/*
 * Constant bit rate.
 *
 * After each reference picture: compare its size with its share of the GOP's bits and change the QP by
 * as many steps as the learned size per step suggests, at most max_change - but only if the buffer,
 * extrapolated to the end of the GOP, leaves a band around its initial level. Then predict the buffer
 * with the new QP and correct by one step if it would come too near to empty or full. In the first
 * pictures of a GOP the QP stays, unless it must rise.
 *
 * T41 also: while many blocks become intra (fast motion, light changes) the first change is limited as
 * long as the buffer is half full, and what such pictures take too much is saved in the rest of the GOP.
 *
 * SPDX-License-Identifier: MIT
 */
#include "rc_int.h"

/* one more step up if the prediction is below lo, down if it is above hi, unless that is happening already */
static int hold_between(const struct adaptive *s, int dqp, int level, int lo, int hi)
{
	if (level < lo) {
		if (dqp < 1)
			return dqp + s->unit;
		return level > hi ? dqp - s->unit : dqp;
	}
	return level > hi && dqp >= 0 ? dqp - s->unit : dqp;
}

static int first_guess(struct adaptive *s, const AL_TPictureInfo *pic, const struct pic_result *r, int wanted, int cap,
		       int level, int pictures, int *end)
{
	int start = s->initial_level, tenth = (int)s->target_rate / 10, slack, n, average;
	struct sizes z;

	adaptive_predict(s, 0, cap, &z);
	if (RC_T41) {
		*end = to_int(level + (int64_t)pictures * (int)s->target_bits - adaptive_drain(s, &z, pictures));
	} else {
		if (s->gop.eMode == AL_GOP_MODE_LOW_DELAY_B) {
			average = z.b;
		} else if (!s->gop.uNumB && s->golden) {
			n = s->golden_freq;
			average = (n * z.p + z.golden) / (n + 1);
		} else {
			n = s->gop.uNumB;
			average = (n * z.b + z.p) / (n + 1);
		}
		*end = to_int(level + (int64_t)((int)s->target_bits - average) * pictures);
	}

	if (r->bits < wanted) {
		slack = cap - start < tenth ? cap - start : tenth;
		if (*end > start + slack)
			return adaptive_search(s, pic, r->bits, wanted, -1);
		if (!RC_T41)
			return 0;
	}
	slack = start < tenth ? start : tenth;
	if (*end >= start - slack)
		return 0;
	if (r->bits > wanted)
		return adaptive_search(s, pic, r->bits, wanted, 1);
	return RC_T41 ? s->unit : 0;
}

/* Greatest rise of the QP after a picture. */
static int max_rise(struct adaptive *s, const struct pic_result *r, int level, int dqp)
{
#if RC_T41
	int start = s->initial_level, max = s->max_change;

	if (r->intra_pct > 85) {
		if (s->calm && level >= start / 2)
			max = level < start * 3 / 4 ? max / 2 : dqp < 1 ? 0 : s->unit;
		s->calm = 0;
		return max;
	}
	if (r->intra_pct < 30)
		s->calm = 1;
#endif
	return s->max_change;
}

static int next_change(struct adaptive *s, const AL_TPictureInfo *pic, const struct pic_result *r)
{
	int level = hrd_level(&s->hrd), start = s->initial_level, cap = s->hrd.size;
	int len = s->gop.uGopLength, type = pic->eType, wanted, pictures, dqp, end, i_size = 0, max;
	struct sizes z;
	bool by_level;

	if (type != AL_SLICE_I && r->intra_pct > 80 && level < r->bits)
		adaptive_catch_peak(s, r->bits, level);
	pictures = adaptive_look_ahead(s);
	wanted = adaptive_wanted(s, pic, r, true, pictures, &i_size);
	if (type == AL_SLICE_P && !(RC_T41 && r->intra_pct > 80))
		s->p_wanted = wanted;
	dqp = first_guess(s, pic, r, wanted, cap, level, pictures, &end);

	adaptive_predict(s, dqp, cap, &z);
	by_level = len < 2 || type == AL_SLICE_I || (RC_T41 && s->open_loop_i);
	if ((s->gop.eMode & GOP_FLAG_LOW_DELAY) || !by_level)
		end = to_int((int64_t)pictures * (int)s->target_bits + level - adaptive_drain(s, &z, pictures));
	if (s->gop.eMode & GOP_FLAG_LOW_DELAY) {
		int band = s->gop.eMode == AL_GOP_MODE_LOW_DELAY_B ? 10 : 15;

		dqp = hold_between(s, dqp, end, muldiv(start, 100 - band, 100), muldiv(start, 100 + band, 100));
	} else if (by_level) {
		if (level < cap / 6)
			dqp += s->unit;
		else if (level > cap / 6 * 5)
			dqp -= s->unit;
	} else {
		if (!s->open_loop_i)
			i_size = muldiv(s->i_ratio, z.p, RC_RATIO_ONE);
		dqp = hold_between(s, dqp, end, i_size + cap / 4, cap / 4 * 3);
	}

	if (len - s->gop.uNumB > 2) {
		if ((s->golden && (pic->uFlags & PICT_IS_GOLDREF)) || type == AL_SLICE_I || type == SLICE_GOLDEN) {
			s->qp_lowered = 0;
			dqp = 0;
		} else if (dqp < 0) {
			s->qp_lowered = 1;
		} else if (s->qp_lowered) {
			/* no rise right after a reduction, if it can wait */
			s->qp_lowered = 0;
			dqp = r->intra_pct > 29 || end < 1 ? s->unit : 0;
		}
		if (s->last_ref2 == AL_SLICE_I && !(RC_T41 && end < 1))
			dqp = 0;
	}
	if (r->still) {
		dqp = adaptive_still(s, dqp);
		if (cap <= end && dqp > 0)
			dqp = 0;
	}
	max = type == AL_SLICE_I ? s->max_change : max_rise(s, r, level, dqp);
	return clamp(dqp, -s->max_change, max);
}

static void update(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits, bool skipped,
		   int filler_bits)
{
	struct adaptive *s = rc_state(self);
	struct pic_result r;
	int dqp;

	adaptive_measure(&r, st, bits);
	if (pic->eType != AL_SLICE_I && (pic->uFlags & AL_PICT_INFO_IS_REF) && s->auto_ip)
		adaptive_auto_ip(s, r.intra_pct);
	adaptive_account(s, pic, &r, filler_bits);
	if (RC_T41 && (pic->uFlags & AL_PICT_INFO_NOT_SHOWABLE))
		return;

	if (skipped)
		dqp = adaptive_after_skip(s, r.still);
	else if (filler_bits)
		dqp = r.still && s->qp <= s->base_qp ? 0 : -2 * s->unit;
	else if ((pic->uFlags & AL_PICT_INFO_IS_REF) || s->gop.uGopLength < 2)
		dqp = next_change(s, pic, &r);
	else
		dqp = 0;
#if RC_T41
	if (pic->eType != AL_SLICE_SKIP && pic->eType != SLICE_REPEAT)
		s->skips = 0;
#endif
	s->qp = clip_qp(s, s->qp + dqp, pic->eType);
}

bool cbr_init(AL_TRateCtrl_Ctx *ctx, const struct rc_kind *kind)
{
	struct rc_calls *c = adaptive_init(ctx, kind);

	if (!c)
		return false;
	c->Update = update;
	return true;
}
