/*
 * Common part of CBR, VBR, capped VBR and capped quality.
 *
 * One number is steered: s->qp, the QP of a P picture. I and B pictures and "golden" P pictures get
 * fixed offsets to it, or, with a negative IP delta, an I offset that follows the share of intra blocks.
 * After each picture the buffer model is advanced, the size and QP are remembered by type, and the
 * algorithm's Update chooses a new s->qp. From two pictures of a type the size per QP step is learned,
 * from pictures of different types their size ratios, which split the bits of a GOP between them.
 *
 * SPDX-License-Identifier: MIT
 */
#include "rc_int.h"

#define STEP_START 11225			/* 2^(1/6) */
#define RATIO_MAX 500000
#define NO_REF (RC_T41 ? 10 : -1)
#define SKIP_JUMP 60			/* percent; more change means other content */

static int auto_ip_delta(const struct adaptive *s) { return is_fine(s) ? 15 : 4; }
static int auto_b_delta(const struct adaptive *s) { return is_fine(s) ? 10 : 2; }

static bool is_golden(const struct adaptive *s, const AL_TPictureInfo *pic)
{
	return s->golden && (pic->uFlags & PICT_IS_GOLDREF);
}

/* class whose sizes and steps apply to a picture */
static int pic_class(const struct adaptive *s, const AL_TPictureInfo *pic)
{
	return is_golden(s, pic) && pic->eType != AL_SLICE_I ? SLICE_GOLDEN : pic->eType;
}

/* QP of a class relative to s->qp */
static int qp_offset(const struct adaptive *s, int class)
{
	switch (class) {
	case AL_SLICE_B: return s->pb_delta;
	case AL_SLICE_I: return -s->ip_delta;
	case SLICE_GOLDEN: return -s->golden_delta;
	default: return 0;
	}
}

/* ---- parameters ---- */
static void reset_model(struct adaptive *s)
{
	int i, ratio = muldiv(s->initial_level, RC_RATIO_ONE, s->target_bits);

	s->bits[AL_SLICE_B] = s->bits[AL_SLICE_P] = s->bits[SLICE_GOLDEN] = s->target_bits;
	s->bits[AL_SLICE_I] = 0;
	for (i = 0; i < 4; i++) {
		s->bits_qp[i] = s->initial_qp;
		s->step[i] = is_fine(s) ? 10233 : STEP_START;	/* 2^(1/30) */
	}
	memset(s->mismatch, 0, sizeof s->mismatch);
	s->skip_pct = SKIP_JUMP;
	s->last_bits = s->p_wanted = s->target_bits;
	s->i_ratio = ratio > 10 * RC_RATIO_ONE ? 10 * RC_RATIO_ONE : ratio;
	s->b_ratio = RC_RATIO_ONE / 3;
	s->golden_ratio = s->golden ? s->golden_delta * RC_RATIO_ONE : 0;
}

static void reset(struct adaptive *s)
{
	s->pad98 = 0;
	s->since_i = 0;
	s->gop_bits = s->target_bits;
#if RC_T41
	s->last_class = NO_REF;
#endif
	s->last_ref = s->last_ref2 = NO_REF;
	s->window = s->window_max;
	s->prev_qp = s->qp = s->initial_qp;
	if (s->gop.uGopLength > 1 && s->auto_ip)
		s->ip_delta = auto_ip_delta(s);
	reset_model(s);
}

/* called again when the picture size changes */
static void set_stream_info(AL_TRateCtrl_Self *self, int width, int height)
{
	struct adaptive *s = rc_state(self);

	if (!s->first)
		reset(s);
}

/* a negative IP delta leaves both to us; at the start T41 takes a PB delta nevertheless */
static int b_delta_of(const struct adaptive *s, const AL_TRCParam *p)
{
	if (((RC_T41 && s->first) || p->uIPDelta >= 0) && p->uPBDelta >= 0)
		return p->uPBDelta;
	return s->gop.eMode == AL_GOP_MODE_LOW_DELAY_B || (s->gop.eMode & AL_GOP_MODE_PYRAMIDAL) ? 0 : auto_b_delta(s);
}

/* Rates are multiples of 64, as the HRD syntax needs. Less than one bit per picture cannot be calculated with. */
static uint32_t hrd_rate(uint32_t rate)
{
	rate &= ~63u;
	return rate ? rate : 64;
}

static void set_gop(struct adaptive *s, const AL_TGopParam *gop)
{
	s->gop.uNumB = gop->uNumB;
	s->gop.uGopLength = gop->uGopLength ? gop->uGopLength : 1;
}

static void set_limits(struct adaptive *s, const AL_TRCParam *p)
{
	memcpy(s->min_qp, rcp_min_qp(p), sizeof s->min_qp);
	memcpy(s->max_qp, rcp_max_qp(p), sizeof s->max_qp);
}

static void first_param(struct adaptive *s, const AL_TRCParam *p, const AL_TGopParam *gop)
{
	bool cbr = p->eRCMode == AL_RC_CBR;
	uint32_t timescale = p->uFrameRate * 1000, delay = p->uInitialRemDelay;

	/* The original stops the process if the delay is longer than the buffer or the target above the maximum. */
	if (delay > p->uCPBSize)
		delay = p->uCPBSize;
	s->max_rate = hrd_rate(p->uMaxBitRate);
	s->target_rate = hrd_rate(p->uTargetBitRate);
	if (s->target_rate > s->max_rate)
		s->target_rate = s->max_rate;
	s->gop = *gop;
	set_gop(s, gop);

	hrd_init(&s->hrd, buffer_size(p->uCPBSize, p->uMaxBitRate), delay, p->uClkRatio, timescale, s->max_rate,
		 cbr, p->eRCMode != (!RC_T31 ? 8 : 9));
	s->initial_level = hrd_level(&s->hrd);

	set_limits(s, p);
	s->initial_qp = s->base_qp = p->iInitialQP;
	s->timescale = timescale;
	s->clk = p->uClkRatio;
	s->open_loop_i = (p->eOptions & (AL_RC_OPT_SCN_CHG_RES | AL_RC_OPT_STATIC_SCENE)) != AL_RC_OPT_SCN_CHG_RES;
	s->scn_chg_res = p->eOptions & AL_RC_OPT_SCN_CHG_RES;
	s->delayed = !!(p->eOptions & AL_RC_OPT_DELAYED);
	s->sc_prevention = !!(p->eOptions & AL_RC_OPT_SC_PREVENTION);
	s->qp_lowered = 0;
#if RC_T41
	s->calm = 1;
	s->max_skips = p->uMaxConsecSkip;
	s->skips = 0;
	memset(s->quality, 0, sizeof s->quality);
#endif
	s->carry = 0;
	s->target_bits = at_least_1(muldiv(s->clk, s->target_rate, timescale));
	s->max_bits = muldiv(s->clk, s->max_rate, timescale);

	s->golden = p->bUseGoldenRef;
	s->golden_freq = s->golden ? p->uGoldenRefFrequency : 0;
	if (s->golden)
		s->golden_delta = p->uPGoldenDelta < 0 ? auto_b_delta(s) : p->uPGoldenDelta;

	s->auto_ip = p->uIPDelta < 0;
	s->ip_delta = 0;
	s->pb_delta = b_delta_of(s, p);
	if (s->gop.uGopLength > 1) {
		s->ip_delta = s->auto_ip ? auto_ip_delta(s) : p->uIPDelta;
		s->initial_qp = clip_qp(s, s->initial_qp + s->ip_delta, AL_SLICE_P);
	}

	s->unit = is_fine(s) ? 5 : 1;
	s->step_min = is_fine(s) ? 10190 : 11180;
	s->step_max = is_fine(s) ? 14000 : 20000;
	s->step_max_b = is_fine(s) ? 14000 : s->gop.eMode == AL_GOP_MODE_LOW_DELAY_B ? 20000 : 16000;

	s->window_step = s->window_min = s->window_max = 0;
	if (s->gop.eMode & GOP_FLAG_LOW_DELAY) {	/* one to three seconds */
		s->window_step = 2;
		s->window_min = s->clk ? s->timescale / s->clk : 0;
		s->window_max = s->window_min * 3;
	}
	s->num_pel = p->uNumPel;
	s->max_quality = p->uMaxPSNR;
	s->max_pel = p->uMaxPelVal;
	reset(s);
	s->first = 0;
}

/* New rates, QP limits, offsets and GOP length while running. Mode, options and buffer size stay. */
static void change_param(struct adaptive *s, const AL_TRCParam *p, const AL_TGopParam *gop)
{
	int timescale = p->uFrameRate * 1000, clk = p->uClkRatio, qp, delta;
	uint32_t target = hrd_rate(p->uTargetBitRate), max = hrd_rate(p->uMaxBitRate);
	bool new_fps = s->timescale != timescale || s->clk != clk, keep_model;
	int limits = s->gop.uGopLength < 2 ? AL_SLICE_I : AL_SLICE_P;	/* types that there are */

	set_limits(s, p);
	if (RC_T41 && s->target_rate != target)
		s->gop_bits = s->target_bits;
	if (new_fps || s->target_rate != target) {
		uint32_t bits = at_least_1(muldiv(clk, target, timescale));

#if RC_T41
		/* go to the QP for the new size at once, and take it for the average of this GOP */
		s->qp = find_qp(s->target_bits, s->qp, bits, STEP_START, s->min_qp[limits], s->max_qp[limits]);
		s->p_qp_sum = s->qp;
		s->p_count = 1;
#endif
		s->target_bits = bits;
	}
	if (new_fps || s->max_rate != max || (RC_T41 && s->target_rate != target)) {
		s->max_bits = muldiv(clk, max, timescale);
		hrd_change(&s->hrd, clk, timescale, max);
	}
	s->target_rate = target;
	s->max_rate = max;
	s->timescale = timescale;
	s->clk = clk;

	s->initial_qp = clip_qp(s, s->initial_qp, limits);
	s->base_qp = clip_qp(s, s->base_qp, limits);
	qp = clip_qp(s, s->qp, limits);
	keep_model = qp == s->qp;
	if (!keep_model) {
		s->qp = qp;
		reset_model(s);
	}

	if (p->uIPDelta >= 0 || !s->auto_ip) {
		delta = s->gop.uGopLength < 2 ? 0 : p->uIPDelta < 0 ? auto_ip_delta(s) : p->uIPDelta;
		if (keep_model)
			s->i_ratio = scale_qp(s->i_ratio, s->ip_delta - delta, s->step[AL_SLICE_I]);
		s->ip_delta = delta;
		s->auto_ip = p->uIPDelta < 0;
	}
	delta = b_delta_of(s, p);
	if (keep_model)
		s->b_ratio = scale_qp(s->b_ratio, delta - s->pb_delta, s->step[AL_SLICE_B]);
	s->pb_delta = delta;
	set_gop(s, gop);
}

void adaptive_set_param(AL_TRateCtrl_Self *self, const AL_TRCParam *p, const AL_TGopParam *gop)
{
	struct adaptive *s = rc_state(self);

	if (s->first)
		first_param(s, p, gop);
	else
		change_param(s, p, gop);
}

/* ---- QP of the next picture ---- */
/* P pictures between two I pictures, golden ones not counted */
static int plain_p_pictures(const struct adaptive *s, int golden_freq, int *nr_b, int *nr_golden)
{
	int len = s->gop.uGopLength, nr_p;

	*nr_b = len / (s->gop.uNumB + 1) * s->gop.uNumB;
	nr_p = len - *nr_b - 1;
	*nr_golden = s->golden && golden_freq ? nr_p / golden_freq : 0;
	return nr_p - *nr_golden;
}

/*
 * QP that an I picture is measured from, if it need not make room for the others: the average of the last
 * GOP, more if the P pictures were to get fewer bits towards its end.
 */
static int base_of_i(const struct adaptive *s)
{
	int n, base;
#if RC_T41
	uint64_t limit = (uint64_t)s->gop.uGopLength * s->target_bits;

	n = s->p_count;
#else
	int nr_b, nr_golden;

	n = plain_p_pictures(s, s->golden_freq, &nr_b, &nr_golden);
#endif
	if (n < 1)
		n = 1;
	base = (n / 2 + s->p_qp_sum) / n;
	if (s->p_wanted < s->bits[AL_SLICE_P] && s->p_wanted) {
		int more = s->bits[AL_SLICE_P] / s->p_wanted;

		base += RC_T41 && more > 51 ? 51 : more;
	}
#if RC_T41
	/* not more than 3/4 of the buffer or of what the whole GOP gets */
	if (limit > s->hrd.size)
		limit = s->hrd.size;
	n = find_qp(s->bits[AL_SLICE_I], s->bits_qp[AL_SLICE_I], muldiv(limit, 75, 100), s->step[AL_SLICE_I],
		    s->min_qp[AL_SLICE_I], s->max_qp[AL_SLICE_I]) + s->ip_delta;
	if (n > base)
		base = n;
#endif
	return (int16_t)base;
}

static void choose_picture_qp(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, int16_t *out)
{
	struct adaptive *s = rc_state(self);
	int class = pic_class(s, pic), base = s->qp, bits, limit, max = s->max_qp[limit_index(class)];
	bool scene = pic->uFlags & AL_PICT_INFO_SCN_CHG;
	int16_t qp;

	if (pic->bQPSet) {
		*out = clip_qp(s, pic->iQPSet, pic->eType);
		return;
	}
#if RC_T41
	/* capped modes: the last I picture was better than needed, one QP step for each dB */
	if (class == AL_SLICE_I && s->quality[AL_SLICE_I] > 0) {
		int excess = s->quality[AL_SLICE_I] - s->max_quality;

		if (excess >= 0 && base < s->ip_delta + s->bits_qp[AL_SLICE_I] + excess / 100)
			base = s->ip_delta + s->bits_qp[AL_SLICE_I] + excess / 100;
	} else
#endif
	if (scene) {
		if (base < s->initial_qp)
			base = s->initial_qp;
	} else if (s->open_loop_i && class == AL_SLICE_I && s->bits[AL_SLICE_I] && s->gop.uGopLength > 1 &&
		   !(RC_T41 && (s->gop.eMode & GOP_FLAG_LOW_DELAY))) {
		base = base_of_i(s);
	}

	qp = base + qp_offset(s, class);
	if (RC_T41 && class >= SLICE_GOLDEN) {
		*out = qp + pic_qp_offset(pic);
		return;
	}
	bits = s->bits[class];
	limit = three_quarters(hrd_level(&s->hrd));
	if (bits && limit > 0 && qp < max && !scene) {
		int from = s->bits_qp[class], max_steps = max - (RC_T40 ? qp : from);

		if (RC_T41 && max_steps < 0)
			max_steps = -max_steps;
		if ((int)predict_size(bits, from, qp, s->step[class], max_steps) > limit)
			qp = find_qp(bits, from, limit, s->step[class], s->min_qp[limit_index(class)], max);
	}
	qp += pic_qp_offset(pic);
	*out = clip_qp(s, qp, class);
}

/* ---- learning from a finished picture ---- */
static uint32_t size_ratio(uint32_t bits, int reference)
{
	if (!reference || (int)bits / reference > 500)
		return RATIO_MAX;
	return muldiv(bits, RC_RATIO_ONE, reference);
}

static uint32_t golden_ratio_of(uint32_t bits, int reference)
{
	uint32_t ratio = size_ratio(bits, reference);

	return ratio < RC_RATIO_ONE ? RC_RATIO_ONE : ratio;
}

/* size of the last picture of a class at another QP */
static uint32_t size_at(const struct adaptive *s, int class, int qp)
{
	return predict_size(s->bits[class], s->bits_qp[class], clip_qp(s, qp, class), s->step[class], s->max_change);
}

static void learn_class_step(struct adaptive *s, int class, int bits, int qp, int max)
{
	s->step[class] = learn_step(s->bits[class], s->bits_qp[class], bits, qp, s->step[class], s->step_min, max);
}

static void learn(struct adaptive *s, int class, uint32_t bits, int qp)
{
	int ref;

	if (class != AL_SLICE_P) {
		ref = s->bits[AL_SLICE_P] ? size_at(s, AL_SLICE_P, s->qp) : 0;
		if (class == AL_SLICE_B) {
			if (!s->bits[AL_SLICE_P])
				return;
			/* a picture without bits: the original divides by zero */
			s->b_ratio = !ref || !bits || ref / (int)bits > 500 ? 2 : muldiv(bits, RC_RATIO_ONE, ref);
			learn_class_step(s, AL_SLICE_B, bits, qp, s->step_max_b);
			return;
		}
		if (s->bits[AL_SLICE_P]) {
			if (class == AL_SLICE_I)
				s->i_ratio = size_ratio(bits, ref);
			else
				s->golden_ratio = golden_ratio_of(bits, ref);
		}
		if (class == AL_SLICE_I && !s->open_loop_i && s->gop.uGopLength > 1)
			return;
		if (s->bits[class])
			learn_class_step(s, class, bits, qp, s->step_max);
		return;
	}

	if (s->bits[AL_SLICE_P])
		learn_class_step(s, AL_SLICE_P, bits, qp, s->step_max);
	if (s->bits[AL_SLICE_I] && s->last_ref2 == AL_SLICE_I)
		s->i_ratio = size_ratio(size_at(s, AL_SLICE_I, s->qp - s->ip_delta), bits);
	else if (s->bits[SLICE_GOLDEN] && s->last_ref2 == SLICE_GOLDEN)
		s->golden_ratio = golden_ratio_of(size_at(s, SLICE_GOLDEN, s->qp - s->golden_delta), bits);
	if (s->bits[AL_SLICE_B]) {
		ref = size_at(s, AL_SLICE_B, s->qp + s->pb_delta);
		s->b_ratio = !ref || (int)bits / ref > 500 ? 2 : muldiv(ref, RC_RATIO_ONE, bits);
	}
}

static int last_class(const struct adaptive *s)
{
#if RC_T41
	return s->last_class;
#else
	return s->last_ref;
#endif
}

/* the share of skipped blocks changed a lot: do not trust one picture */
static bool other_content(int skip_pct, int jump)
{
	return jump > SKIP_JUMP || jump < -SKIP_JUMP || (RC_T41 && skip_pct > 98);
}

/* The slice QP may differ from the chosen one (hardware rate control): follow it. */
static void follow_qp(struct adaptive *s, int type, int qp)
{
	int chosen = s->delayed ? s->prev_qp : s->qp;

	s->prev_qp = s->qp;
	s->qp += qp - qp_offset(s, type) - chosen;
}

/* Remember size and QP of a picture. A negative result means it is encoded again as skipped. */
static void learn_picture(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits,
			  const int *result)
{
	struct adaptive *s = rc_state(self);
	int type = pic->eType, class, qp, skip, intra, jump;
	uint32_t blocks = nr_blocks8(st);
	bool smooth;

	if (type == AL_SLICE_SKIP || (RC_T41 && type == SLICE_REPEAT))
		return;
	skip = percent(st->uNumSkip, blocks);
	intra = percent(st->uNumIntra, blocks);
	class = is_golden(s, pic) ? SLICE_GOLDEN : type;
	if (!RC_T41 && intra > 80)
		class = AL_SLICE_I;		/* as good as one */

	if (!pic->bQPSet && *result >= 0)
		follow_qp(s, type, (int16_t)(st->iSliceQP - pic_qp_offset(pic)));
	qp = clip_qp(s, s->qp + qp_offset(s, class), class);
	if (skip < 95) {
		learn(s, class, bits, qp);
		if (RC_T41 && s->step[class] == s->step_max)
			s->qp_lowered = 0;
	}

	if (class == type || class == SLICE_GOLDEN)
		s->mismatch[type] = 0;
	else
		s->mismatch[type]++;

	jump = skip - s->skip_pct;
	smooth = last_class(s) == AL_SLICE_P && class == AL_SLICE_P && other_content(skip, jump);
	if (smooth) {
		s->bits[AL_SLICE_P] = (bits + s->last_bits) / 2;
	} else {
		s->bits[class] = bits;
		if (RC_T41 && type != AL_SLICE_I && intra > 80) {
			s->bits[AL_SLICE_I] = bits;	/* as good as one */
			s->bits_qp[AL_SLICE_I] = qp;
		}
	}
	if (RC_T41 || !smooth)
		s->bits_qp[class] = qp;
	s->last_bits = bits;
	if (s->mismatch[type] > 2) {
		s->bits[type] = bits;
		s->bits_qp[type] = qp;
		s->mismatch[type] = 0;
	}
	if (type == AL_SLICE_P)
		s->p_qp_sum += qp;
	else if (type == AL_SLICE_I)
		s->p_qp_sum = 0;
#if RC_T41
	s->p_count = type == AL_SLICE_P ? s->p_count + 1 : type == AL_SLICE_I ? 0 : s->p_count;
	if (pic->uFlags & AL_PICT_INFO_IS_REF)
		s->last_class = class;
#endif
	if (pic->uFlags & AL_PICT_INFO_IS_REF) {
		s->last_ref2 = s->last_ref;
		s->last_ref = type;
	}
}

#if RC_T41
static void check_compliance(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, int bits, int limit_skips, int *result)
{
	*result = adaptive_check(rc_state(self), bits, limit_skips);
}

/* After max_skips pictures dropped in a row the next one is sent, too big or not. */
int adaptive_check(struct adaptive *s, int bits, bool limit_skips)
{
	int result = hrd_check(&s->hrd, bits);

	if (!limit_skips)
		return result;
	if (result >= 0) {
		s->skips = 0;
	} else if (s->skips == s->max_skips) {
		s->skips = 0;
		result = 0;
	} else {
		s->skips++;
	}
	return result;
}
#else
static void check_compliance(AL_TRateCtrl_Self *self, const AL_TPictureInfo *pic, const AL_TEncSliceStatus *st, int bits,
			     int *result)
{
	*result = hrd_check(&((struct adaptive *)rc_state(self))->hrd, bits);
	if (!RC_T40)
		learn_picture(self, pic, st, bits, result);
}
#endif

/* ---- parts of Update ---- */
void adaptive_measure(struct pic_result *r, const AL_TEncSliceStatus *st, int bits)
{
	uint32_t blocks = nr_blocks8(st);

	r->bits = bits;
	r->skip_pct = percent(st->uNumSkip, blocks);
	r->intra_pct = percent(st->uNumIntra, blocks);
	r->residual_pct = percent(st->uUnk14, RC_T41 && !bits ? 1 : bits);
}

/* Many intra blocks in P pictures: an I picture that is better than its followers does not pay. */
void adaptive_auto_ip(struct adaptive *s, int intra_pct)
{
	int delta = intra_pct > 80 ? 0 : intra_pct > 60 ? 1 : intra_pct > 40 ? 2 : intra_pct > 20 ? 3 : 4;
	int down = s->qp - s->min_qp[limit_index(AL_SLICE_I)], up = s->max_qp[limit_index(AL_SLICE_I)] - s->qp, room = down < up ? down : up;

	delta *= s->unit;
	if (delta > room)
		delta = room;
	s->i_ratio = scale_qp(s->i_ratio, s->ip_delta - delta, s->step[AL_SLICE_I]);
	s->ip_delta = delta;
}

void adaptive_account(struct adaptive *s, const AL_TPictureInfo *pic, struct pic_result *r, int filler_bits)
{
	int jump = r->skip_pct - s->skip_pct;

	hrd_add(&s->hrd, filler_bits + r->bits);
	if (last_class(s) == AL_SLICE_P && pic->eType == AL_SLICE_P && other_content(r->skip_pct, jump))
		r->bits = s->bits[AL_SLICE_P];	/* the smoothed size */
	if (!RC_T41 || pic->eType == AL_SLICE_P)
		s->skip_pct = r->skip_pct;
	s->since_i = pic->eType == AL_SLICE_I ? 1 : s->since_i + 1;

	if (pic->uFlags & AL_PICT_INFO_SCN_CHG) {
		s->bits_qp[SLICE_GOLDEN] = s->bits_qp[AL_SLICE_B] = s->bits_qp[AL_SLICE_P] = s->initial_qp;
		s->bits[SLICE_GOLDEN] = s->bits[AL_SLICE_B] = s->bits[AL_SLICE_P] = s->target_bits;
		if (s->qp < s->initial_qp)
			s->qp = s->initial_qp;
	}
	r->still = s->sc_prevention;
	if (r->still && r->skip_pct < 96)
		r->still = r->skip_pct > 85 && r->residual_pct < 70;
	if (s->open_loop_i)
		r->still = false;
}

int adaptive_after_skip(const struct adaptive *s, bool still)
{
	return still && s->scn_chg_res && s->initial_qp <= s->qp ? 0 : 3 * s->unit;
}

/* A picture took more than 3/4 of what is left: jump to the QP at which it would not have. The caller tests it. */
void adaptive_catch_peak(struct adaptive *s, int bits, int level)
{
	s->qp = find_qp(bits, s->qp, three_quarters(level), s->step[AL_SLICE_I], s->min_qp[limit_index(AL_SLICE_I)],
			s->max_qp[limit_index(AL_SLICE_I)]);
}

/*
 * Size this picture should have had: the bits of a GOP, split by the learned ratios. With correct_i
 * (CBR) what an I picture took too much or too little is spread over the P pictures of its GOP;
 * i_size gets the size of the next I picture if the ratio must not be used for it (T31, T40).
 * `pictures` are left in this GOP.
 */
int adaptive_wanted(struct adaptive *s, const AL_TPictureInfo *pic, const struct pic_result *r, bool correct_i,
		    int pictures, int *i_size)
{
	int type = pic->eType, wanted, nr_b, nr_golden, nr_p, len = s->gop.uGopLength;
	bool open = correct_i && s->open_loop_i;
	uint32_t weight, p_weight, p_size;

	if (s->gop.eMode & GOP_FLAG_LOW_DELAY) {
		if (!s->golden)
			return s->target_bits;
		p_weight = s->golden_freq * RC_RATIO_ONE;
		p_size = muldiv(p_weight, s->target_bits, s->golden_ratio + p_weight);
		if (type == AL_SLICE_I)
			return at_least_1(muldiv(p_size, s->i_ratio, RC_RATIO_ONE));
		if (pic->uFlags & PICT_IS_GOLDREF)
			return at_least_1(muldiv(p_size, s->golden_ratio, RC_RATIO_ONE));
		return (int)p_size > 0 ? p_size : 1;
	}
	if (len < 2)
		return s->target_bits;

	/* VBR takes the frequency from the GOP parameters */
	nr_p = plain_p_pictures(s, correct_i ? s->golden_freq : s->gop.uFreqGoldenRef, &nr_b, &nr_golden);
	p_weight = nr_p * RC_RATIO_ONE;
	weight = nr_b * s->b_ratio + nr_golden * s->golden_ratio + p_weight;
	if (open) {
		/* the I picture is given, the rest goes to the others */
		if (type == AL_SLICE_I) {
			s->gop_bits = to_int((int64_t)((uint64_t)((uint32_t)len * s->clk) * s->target_rate / at_least_1(s->timescale)) - r->bits) / (len - 1);
			if (RC_T41 && (int)s->gop_bits < 1)
				s->gop_bits = 1;
		} else if (RC_T41 && r->intra_pct > 80 && (int)(r->bits - s->gop_bits) > 0) {
			s->gop_bits -= (int)(r->bits - s->gop_bits) / pictures;
		}
		p_size = muldiv((len - 1) * RC_RATIO_ONE, s->gop_bits, weight);
	} else {
		weight += s->i_ratio;
		p_size = muldiv(len * RC_RATIO_ONE, correct_i ? s->gop_bits : s->target_bits, weight);
		if (correct_i)
			p_size += s->carry;
	}

	if (type == AL_SLICE_B)
		return at_least_1(muldiv(p_size, s->b_ratio, RC_RATIO_ONE));
	if (type == AL_SLICE_P) {
		if (open && !RC_T41)
			*i_size = predict_size(s->bits[AL_SLICE_I], s->bits_qp[AL_SLICE_I], s->qp - s->ip_delta,
					       s->step[AL_SLICE_I], s->max_qp[0] - s->bits_qp[AL_SLICE_I]);
		if (pic->uFlags & PICT_IS_GOLDREF)
			return at_least_1(muldiv(p_size, s->golden_ratio, RC_RATIO_ONE));
		return (int)p_size > 0 ? p_size : 1;
	}

	wanted = at_least_1(muldiv(p_size, s->i_ratio, RC_RATIO_ONE));
	if (correct_i && !open && nr_p > 0) {
		int diff = wanted - r->bits;

		s->carry = diff < 0 ? -(int)(muldiv(-diff, p_weight, weight) / nr_p) : (int)(muldiv(diff, p_weight, weight) / nr_p);
	}
	return wanted;
}

/* Number of QP steps, in direction dir, that bring `bits` within one step of `wanted`. */
int adaptive_search(const struct adaptive *s, const AL_TPictureInfo *pic, int bits, int wanted, int dir)
{
	uint32_t step = s->step[pic_class(s, pic)], size = bits, ratio;
	int n = 0;

	do {
		n++;
		size = scale_qp(size, dir, step);
		ratio = dir > 0 ? muldiv(size, STEP_ONE, wanted) : muldiv(wanted, STEP_ONE, size);
	} while (ratio > step && n < s->max_change);
	return dir * n;
}

/* Pictures to plan for: to the next I picture, or a window that shrinks from three seconds to one. */
int adaptive_look_ahead(struct adaptive *s)
{
	int n;

	if (!(s->gop.eMode & GOP_FLAG_LOW_DELAY))
		return s->since_i < s->gop.uGopLength ? s->gop.uGopLength - s->since_i : 1;
	n = s->window;
	s->window = clamp(n - s->window_step, s->window_min, s->window_max);
	return n;
}

/* Sizes of the next pictures if the QP changes by dqp, none above `cap`. */
void adaptive_predict(const struct adaptive *s, int dqp, int cap, struct sizes *out)
{
	static const uint8_t class[3] = { AL_SLICE_B, AL_SLICE_P, SLICE_GOLDEN };
	int i, size[3];

	for (i = 0; i < 3; i++) {
		int c = class[i], qp = s->qp + dqp + (c == AL_SLICE_B ? s->pb_delta : 0);

		size[i] = predict_size(s->bits[c], s->bits_qp[c], qp < 0 ? 0 : qp, s->step[c], s->max_change);
		if (size[i] > cap)
			size[i] = cap;
	}
	out->b = size[0];
	out->p = size[1];
	out->golden = size[2];
}

/* Bits that so many pictures of the GOP's usual mix take. */
int64_t adaptive_drain(const struct adaptive *s, const struct sizes *z, int pictures)
{
	int n = s->gop.uNumB, major = z->b, minor = z->p;

	if (s->gop.eMode == AL_GOP_MODE_LOW_DELAY_B)
		return (int64_t)pictures * z->b;
	if (!n && s->golden) {
		n = s->golden_freq;
		major = z->p;
		minor = z->golden;
	}
	return (uint64_t)(uint32_t)pictures * (uint32_t)(n * major + minor) / (n + 1);
}

/* Still picture: go back to the initial QP step by step, never beyond. */
int adaptive_still(const struct adaptive *s, int dqp)
{
	if (s->qp < s->base_qp)
		return s->unit;
	if (s->qp == s->base_qp)
		return 0;
	return dqp < 0 ? -s->unit : dqp;
}

static void get_removal_delay(AL_TRateCtrl_Self *self, int *ticks)
{
	*ticks = hrd_margin(&((struct adaptive *)rc_state(self))->hrd);
}

#if RC_T41
static void shift_initial_qp(AL_TRateCtrl_Self *self, int16_t offset)
{
	struct adaptive *s = rc_state(self);

	s->initial_qp += offset;
	s->qp = s->initial_qp;
}

static int get_initial_qp(AL_TRateCtrl_Self *self)
{
	return ((struct adaptive *)rc_state(self))->initial_qp;
}
#else
static void get_level(AL_TRateCtrl_Self *self, int *bits)
{
	*bits = hrd_level(&((struct adaptive *)rc_state(self))->hrd);
}

static void get_space(AL_TRateCtrl_Self *self, int *bits)
{
	const struct hrd *h = &((struct adaptive *)rc_state(self))->hrd;

	*bits = to_int((int64_t)h->size - hrd_level(h));
}
#endif

struct rc_calls *adaptive_init(AL_TRateCtrl_Ctx *ctx, const struct rc_kind *kind)
{
	struct rc_calls *c = rc_new(ctx, sizeof(struct adaptive));
	struct adaptive *s = ctx->state;
	int i;

	if (!c)
		return NULL;
	c->SetStreamInfo = set_stream_info;
	c->SetParam = adaptive_set_param;
	c->CheckCompliance = check_compliance;
#if !RC_T31
	c->Learn = learn_picture;
#endif
	c->ChoosePictureQP = choose_picture_qp;
	c->GetRemovalDelay = get_removal_delay;
#if RC_T41
	c->ShiftInitialQP = shift_initial_qp;
	c->GetInitialQP = get_initial_qp;
	s->codec = kind->codec;
	s->limit_skips = kind->limit_skips;
	s->max_skips = s->skips = 0;
#else
	c->GetBufferLevel = get_level;
	c->GetBufferSpace = get_space;
	s->fine_qp = kind->fine_qp;
#endif
	s->first = 1;
	for (i = 0; i < NR_QP_LIMITS; i++) {
		s->min_qp[i] = 0;
		s->max_qp[i] = 51;
	}
	s->max_change = is_fine(s) ? 20 : 4;
	s->auto_ip = 1;
	s->limit_credit = kind->limit_credit;
	return c;
}
