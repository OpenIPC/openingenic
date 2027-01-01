/*
 * Constant size for JPEG, T41 only.
 *
 * The "QP" is JPEG quality here: a higher one gives a bigger picture. Every picture is an I picture. From
 * two of them the size per quality step is learned, by the same root of a ratio as in rc_model.c, and the
 * quality goes as many steps up or down as bring the size to its target, at most 20. There is no buffer.
 *
 * SPDX-License-Identifier: MIT
 */
#include "rc_int.h"

#if RC_T41
#define JPEG_STEP 10352			/* 2^(1/20) */
#define JPEG_MAX_CHANGE 20
#define MAX_STEP_CHANGE 5000		/* a greater one is an error of measurement */

static void set_param(AL_TRateCtrl_Self *self, const AL_TRCParam *p, const AL_TGopParam *gop)
{
	struct adaptive *s = rc_state(self);

	adaptive_set_param(self, p, gop);
	s->step[AL_SLICE_I] = JPEG_STEP;
	s->max_change = JPEG_MAX_CHANGE;
}

static void learn_size(struct adaptive *s, int bits, uint16_t quality)
{
	int last = s->bits[AL_SLICE_I], steps = quality - (uint16_t)s->bits_qp[AL_SLICE_I], change;
	uint32_t step = s->step[AL_SLICE_I], ratio;

	if (!last || !steps || (steps > 0 ? bits <= last : bits >= last))
		return;
	if (steps > 0) {
		ratio = muldiv(bits, STEP_ONE, last);
	} else {
		steps = -steps;
		ratio = muldiv(last, STEP_ONE, bits);
	}
	if (!root_of_ratio(ratio, steps, &step, 0, INT32_MAX))
		return;
	change = step - s->step[AL_SLICE_I];
	if (step != STEP_ONE && change <= MAX_STEP_CHANGE && change >= -MAX_STEP_CHANGE)
		s->step[AL_SLICE_I] = step;
}

static void update(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits, bool skipped,
		   int filler_bits)
{
	struct adaptive *s = rc_state(self);
	int quality = s->qp, n;

	learn_size(s, bits, quality);
	s->bits[AL_SLICE_I] = bits;
	s->bits_qp[AL_SLICE_I] = quality;
	if (bits < (int)s->target_bits) {
		n = -adaptive_search(s, pic, bits, s->target_bits, -1);
		if (n > 1)
			quality += n;
	} else if (bits > (int)s->target_bits) {
		quality -= adaptive_search(s, pic, bits, s->target_bits, 1);
	}
	s->qp = clip_qp(s, quality, AL_SLICE_I);
}

bool jpeg_init(AL_TRateCtrl_Ctx *ctx)
{
	static const struct rc_kind kind = { .codec = 4 };
	struct rc_calls *c = adaptive_init(ctx, &kind);

	if (!c)
		return false;
	c->SetParam = set_param;
	c->Update = update;
	return true;
}
#endif
