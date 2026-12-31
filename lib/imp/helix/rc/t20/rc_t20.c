/* SPDX-License-Identifier: MIT */
/*
 * Rate control of the Helix H.264 encoder of the T20.
 *
 * All modes follow a target for the GOP: in CBR the rate, in VBR a value between a
 * minimum and the largest rate by how costly the last GOPs were, in smart mode one
 * of three by the scene.  A P picture gets half an equal part of what is left and
 * half the mean less some of the debt; its QP follows from the quadratic model of
 * JVT-G012, see rc_fit.h.
 */
#include <limits.h>
#include <math.h>
#include <string.h>
#include "../rc_common.h"
#include "../rc_fit.h"
#include "vpu_rc_t20.h"

static const double min_share[8] = { 0.8, 0.7, 0.6, 0.5, 0.4, 0.3, 0.2, 0.1 };	/* by quality */

/* As the CPU does: too large and not a number give the largest. */
static int to_int(double v)
{
	return v < 2147483648.0 && v > -2147483649.0 ? (int)v : INT_MAX;
}

/* The original divides by 0 at a rate or a GOP of 0 or where a GOP goes on without an I picture. */
static int div0(int a, int b)
{
	return b ? (int)((int64_t)a / b) : 0;
}

/* QP steps that make up for a ratio of bits: 6 for the double, -3 at least. */
static int qp_step(double ratio)
{
	static const float sixth[6] = { 0.625, 0.6875, 0.8125, 0.875, 1, 1.125 };
	int i;

	for (i = 0; i < 51; i++)
		if (ratio < ldexp(sixth[i % 6], i / 6))
			break;
	return i - 3;
}

/* Settings */

void rc20_setup(struct rc20 *rc, const struct rc_cfg *cfg)
{
	uint8_t *mb_class = rc->mb_class, *mb_luma = rc->mb_luma, *mb_qp = rc->mb_qp;
	uint32_t *map = rc->map;
	struct rc20_stats ref = rc->ref;
	int kbit = cfg->kbit, base, level;

	memset(rc, 0, sizeof *rc);
	rc->mb_class = mb_class;
	rc->mb_luma = mb_luma;
	rc->mb_qp = mb_qp;
	rc->map = map;
	rc->ref = ref;		/* I pictures that follow take these */
	rc->ref.cost = 1;

	rc->mode = cfg->mode;
	rc->gop = cfg->gop;
	rc->fps = cfg->fps_den ? (uint8_t)(cfg->fps_num / cfg->fps_den) : 0;
	rc->mb_w = (cfg->width + 15) >> 4;
	rc->mb_h = (cfg->height + 15) >> 4;
	rc->mb_rc = (uint8_t)cfg->mb_rc;
	if (cfg->mode == RC_FIXQP) {
		rc->qp_i = (uint8_t)(cfg->qp - 3);
		rc->qp_p = (uint8_t)cfg->qp;
		return;
	}

	rc->i_bias = (int8_t)cfg->i_bias;
	rc->gop_step = (uint8_t)cfg->i_step;
	rc->p_step = (uint8_t)cfg->p_step;
	rc->qp_max = (uint8_t)cfg->qp_max;
	rc->qp_min = (uint8_t)cfg->qp_min;
	rc->qp_max_big = cfg->qp_max_big;
	rc->carry = cfg->carry;
	rc->super_i = (int)cfg->super_i / 1024 << 10;
	rc->super_p = (int)cfg->super_p / 1024 << 10;
	rc->layer_again = cfg->layer_again;
	rc->quality = (uint8_t)cfg->quality < 7 ? (uint8_t)cfg->quality : 7;

	base = wmul(to_int(cfg->big_gop), 2000);
	level = to_int((float)base * (logf((float)(rc->mb_w * rc->mb_h) / 3600.0f) + 1.0f));
	if (level < kbit)
		level = wmul(kbit, 2);
	if (level < base)
		level = base;
	rc->big_gop = to_int((kbit * 0.2 + level * 0.8) * 1024.0);
	rc->big_gops = cfg->fps_den ? cfg->fps_num * 2 / cfg->fps_den : 0;

	rc->rate = rc->rate_max = wmul(kbit, 1024);
	rc->limit = rc->qp_max_big;
	rc->type = RC20_I;
	rc->last_p_qp = 51;
	rc->bits_of_step.a = rc->next_cost.a = 1;
	if (cfg->mode == RC_CBR) {
		rc->avg = div0(rc->rate, rc->fps);
		rc->left = wmul(rc->avg, rc->gop);
		return;
	}

	rc->rate = to_int((float)cfg->kbit * (float)(uint8_t)cfg->change_pos / 100.0f * 1024.0f);
	rc->gop_min = to_int(rc->rate_max * min_share[rc->quality]);
	if (cfg->mode == RC_SMART && rc->gop_min > 2000000)
		rc->gop_min = 2000000;
	rc->gop_min = div0(wmul(rc->gop, rc->gop_min), rc->fps);
	rc->gop_mid = div0(wmul(rc->gop, rc->rate), rc->fps);
	rc->gop_max = div0(wmul(rc->gop, rc->rate_max), rc->fps);
	rc->gop_bits = cfg->mode == RC_SMART ? rc->gop_max / 2 : rc->gop_mid;
	rc->left = rc->gop_bits;
	rc->avg = div0(rc->gop_bits, rc->gop);
}

/* The picture before */

static void judge_scene(struct rc20 *rc)
{
	static const uint8_t step[] = { 1, 5, 5, 2, 3 };	/* a P picture's QP may move by so much */
	uint32_t moved = rc->ref.moved, mean;
	int calm = rc->scene < RC20_WAKING;

	rc->prev_scene = rc->scene;
	if (moved) {
		mean = (int)rc->ref.residual / (int)moved;
		if (moved > (uint32_t)(rc->mb_w * rc->mb_h * 5) / 6 && mean <= 6)
			rc->scene = calm ? RC20_STILL : RC20_SLIGHT;
		else if (mean > 32)
			rc->scene = RC20_STRONG;
		else
			rc->scene = calm ? RC20_WAKING : RC20_MOTION;
	}
	rc->p_step = step[rc->scene];
}

/* Another limit for the QP while the GOP is far above the rate, and some pictures longer. */
static void check_big_gop(struct rc20 *rc)
{
	double rate = (double)rc->used * rc->fps / rc->pos;
	int qp = rc->p_qp + qp_step(rate / rc->rate_max), over = rc->big_gop < rate && rc->qp_max < qp;

	rc->limit_en = over || (rc->limit_count > 0 && rc->limit_count < rc->big_gops);
	if (!rc->limit_en) {
		rc->limit_count = 0;
		return;
	}
	if (qp > rc->qp_max_big)
		qp = rc->qp_max_big;
	rc->limit = qp < rc->qp_min ? rc->qp_min : qp;
	rc->limit_count++;
}

/* Smart mode: the I picture was charged with half of the largest rate, or its layer changes the budget. */
static void smart_after_i(struct rc20 *rc, int bits)
{
	int diff;

	rc->last_i_bits = bits;
	if (rc->layer == 0) {
		rc->base_i_bits = bits;
	} else if (rc->layer == 1 && rc->scene == RC20_STILL) {
		diff = wsub(rc->base_i_bits, bits);
		rc->left = wsub(rc->left, diff < 0 ? wsub(0, diff) : diff);
	}
	if (rc->left < 0)
		rc->left = wadd(bits, rc->p_bits);
	rc->avg = div0(rc->left, rc->gop);
}

static void account(struct rc20 *rc)
{
	int bits = rc->bits, qp = rc->qp, smart = rc->mode == RC_SMART;

	if (smart)
		judge_scene(rc);
	rc->p_lo = qp - rc->p_step;
	rc->p_hi = qp + rc->p_step;
	if (rc->prev_type == RC20_I) {
		rc->last_i_qp = qp;
		rc->i_lo = qp - rc->gop_step;
		rc->i_hi = qp + rc->gop_step;
		if (smart)
			smart_after_i(rc, bits);
	} else {
		if (!smart)
			judge_scene(rc);
		rc->last_p_qp = qp;
		rc->p_qp_sum += qp;
		rc->qps[1] = rc->qps[0];
		rc->qps[0] = qp;
		if (rc->mode == RC_VBR)
			rc->cost_sum += rc->ref.cost;
	}
	rc->used = wadd(rc->used, bits);
	rc->left = wsub(rc->left, bits);
	rc->debt = wadd(rc->debt, wsub(bits, rc->avg));
	check_big_gop(rc);
}

/* Model */

static float bits_at(const struct rc20_fit *f, float x)
{
	return f->a / x + f->b / (x * x);
}

static float cost_at(const struct rc20_fit *f, float x)
{
	return f->a * x + f->b;
}

/* A new picture; all are replaced by it where the scene has just changed. */
static void remember(struct rc20_fit *f, float x, float y, int all)
{
	for (int i = 3; i > 0; i--) {
		f->x[i] = all ? x : f->x[i - 1];
		f->y[i] = all ? y : f->y[i - 1];
	}
	f->x[0] = x;
	f->y[0] = y;
}

/* Fits twice: with all, then without those off by more than the deviation. */
static void learn(struct rc20_fit *f, void (*fit)(const float *, const float *, int, const uint8_t *, int, float *, float *),
		  float (*at)(const struct rc20_fit *, float))
{
	uint8_t out[4] = { 0 };
	float err[4], sum = 0, dev;
	int i;

	if (f->n < 4)
		f->n++;
	fit(f->x, f->y, f->n, out, 0, &f->a, &f->b);
	for (i = 0; i < f->n; i++) {
		err[i] = at(f, f->x[i]) - f->y[i];
		sum += err[i] * err[i];
	}
	dev = f->n > 2 ? sqrtf(sum / (float)(f->n - 2)) : 0;
	for (i = 1; i < f->n; i++)	/* the last picture always counts */
		out[i] = fabsf(err[i]) > dev;
	fit(f->x, f->y, f->n, out, 0, &f->a, &f->b);
}

static void update_model(struct rc20 *rc)
{
	int all = rc->scene == RC20_SLIGHT || rc->scene == RC20_WAKING;
	float cost = (int)rc->ref.cost;

	if (rc->prev_type != RC20_P)
		return;
	remember(&rc->bits_of_step, pow(2, (rc->qp - 12.0) / 6.0) * 0.85, (float)(int)rc->bits / cost, all);
	if (rc->pos >= 2)
		learn(&rc->bits_of_step, rc_fit_bits, bits_at);
	remember(&rc->next_cost, rc->next_cost.y[0], cost, all);
	if (rc->pos >= 2)
		learn(&rc->next_cost, rc_fit_cost, cost_at);
}

static int model_qp(const struct rc20 *rc, int bits)
{
	float a = rc->bits_of_step.a, b = rc->bits_of_step.b, target = bits;
	float cost = cost_at(&rc->next_cost, (int)rc->ref.cost), linear = cost * a, step = linear / target, disc, qp;
	double root;

	if (b > 1e-6) {
		disc = cost * (b * 4.0f) * target + a * (cost * linear);
		if (!(disc < 0)) {
			root = sqrt(disc) - linear;
			if (!(root <= 1e-6))
				step = cost * (b + b) / root;
		}
	}
	qp = log(step / 0.85) * 6.0 / 0.6931471805599453;
	return qp < 0 ? 12 : to_int(qp + 12.0f);
}

/* GOP */

/* What the I picture closes. */
static void mean_qp(struct rc20 *rc)
{
	int n = rc->pos > 5 ? 5 : rc->pos - 1;

	rc->last_gop = rc->pos;
	if (rc->pos < 2)
		return;
	rc->p_qp = (float)rc->p_qp_sum / (float)(rc->pos - 1) + 0.5;
	/* the original's history repeats the picture before the last */
	if (rc->prev_type == RC20_P)
		rc->recent_qp = (double)(rc->qps[0] + (n - 1) * rc->qps[1]) / n + 0.5;
}

/* VBR: how costly the GOP was, compared with the last ones, and how good its QP. */
static int vbr_gop_bits(struct rc20 *rc)
{
	static const int8_t percent[] = { -25, -18, -10, 0, 10, 18 };
	static const uint8_t limits[7][6] = {	/* of the QP, by quality */
		{ 20, 23, 26, 29, 32, 35 }, { 22, 25, 28, 31, 34, 37 }, { 24, 27, 30, 33, 36, 39 }, { 26, 29, 31, 34, 37, 40 },
		{ 28, 31, 34, 37, 40, 43 }, { 30, 33, 36, 39, 42, 45 }, { 32, 35, 38, 41, 44, 47 },
	};
	/* the original has no row for quality 7 */
	const uint8_t *row = limits[rc->quality < 7 ? rc->quality : 0];
	int n = rc->gops < RC20_GOPS ? rc->gops : RC20_GOPS, i, qp, bits;
	int64_t rate = 0, cost = 0;
	int qps = 0;
	double weight, factor;

	memmove(rc->history + 1, rc->history, sizeof rc->history - sizeof *rc->history);
	rc->history[0].qp = rc->p_qp;
	/* a GOP of 1 has no P pictures: the original divides by 0 */
	rc->history[0].cost = rc->pos > 1 ? rc->cost_sum / (rc->pos - 1) : 0;
	rc->history[0].rate = div0(wmul(rc->fps, rc->used), rc->pos);
	for (i = 0; i < n; i++) {
		qps = wadd(qps, rc->history[i].qp);
		rate += rc->history[i].rate;
		cost += rc->history[i].cost;
	}
	rate /= n;
	cost /= n;

	qp = (float)(rc->p_qp_sum + rc->last_i_qp) / (float)rc->pos + 0.5;
	qp -= qp_step((double)rc->rate_max / rc->history[0].rate);
	for (i = 0; i < 6 && qp >= row[i]; i++)
		;
	factor = i < 6 ? (percent[i] + 100.0) / 100.0 : qp == row[5] ? 1 : 1.25;

	weight = (double)to_int(rc->history[0].cost * ((double)rc->history[0].cost / (int)cost)) / (int)cost;
	weight *= (double)rc->history[0].qp / (qps / n);
	bits = to_int(weight * factor * div0(wmul(rc->pos, rate), rc->fps));

	if (rc->scene < RC20_WAKING) {
		if (bits > rc->gop_mid)
			bits = rc->gop_mid;
		if (bits < rc->gop_min)
			bits = rc->gop_min;
	} else if (rc->scene == RC20_STRONG) {
		if (bits > rc->gop_max)
			bits = rc->gop_max;
		if (bits < rc->gop_mid)
			bits = rc->gop_mid;
	} else {
		bits = rc->gop_mid;
	}
	if (bits > rc->gop_max)
		bits = rc->gop_max;
	return bits < rc->gop_min ? rc->gop_min : bits;
}

static void next_gop(struct rc20 *rc)
{
	int whole = rc->pos == rc->gop, bits;

	mean_qp(rc);
	switch (rc->mode) {
	case RC_CBR:
		rc->gops++;
		bits = wmul(rc->avg, rc->gop);
		break;
	case RC_VBR:
		if (whole) {
			rc->gops++;
			rc->gop_bits = vbr_gop_bits(rc);
		}
		bits = rc->gop_bits;
		break;
	default:
		if (whole) {
			rc->gops++;
			rc->p_bits = wsub(rc->used, rc->last_i_bits);
		}
		if (rc->scene == RC20_STILL)
			bits = to_int(rc->gop_max * min_share[rc->quality]);
		else
			bits = rc->scene < RC20_STRONG ? rc->gop_mid : rc->gop_max;
		rc->gop_bits = bits;
	}
	if (rc->mode != RC_CBR)
		rc->avg = div0(bits, rc->gop);
	if (rc->carry) {
		rc->left = wadd(rc->left, bits);
	} else {
		rc->left = bits;
		rc->debt = 0;
	}
	rc->pos = 0;
	rc->used = 0;
	rc->p_qp_sum = 0;
	rc->cost_sum = 0;
	rc->qps[0] = rc->qps[1] = 0;
}

/* VBR: a high QP frees the whole rate, a scene that wakes a part of it. */
static void raise_vbr(struct rc20 *rc)
{
	int all = div0(wmul(rc->rate_max, rc->gop), rc->fps), bits = rc->gop_bits;

	if (rc->prev_type != RC20_P || rc->pos <= 2 || bits >= all)
		return;
	if (rc->last_p_qp >= 39)
		bits = all;
	else if (bits < div0(wmul(rc->gop, rc->rate), rc->fps) && rc->scene == RC20_WAKING)
		bits = rc->fps ? to_int((double)rc->rate_max * min_share[1] * rc->gop / rc->fps) : 0;
	rc->gop_bits = bits;
	rc->left = wsub(bits, rc->used);
	rc->avg = div0(bits, rc->gop);
	rc->debt = rc->debt_goal = wsub(rc->used, wmul(rc->avg, rc->pos));
	rc->debt_step = div0(rc->debt, rc->gop - rc->pos);
}

/* Smart mode: the same when a scene wakes or becomes strong. */
static void raise_smart(struct rc20 *rc)
{
	int rest = rc->gop - rc->pos, due;

	if (rc->pos <= 2 || rc->gop_bits >= rc->gop_max)
		return;
	if (rc->gop_bits < rc->gop_mid && rc->prev_scene < RC20_WAKING && rc->scene >= RC20_WAKING)
		rc->gop_bits = rc->gop_mid;
	else if (rc->prev_scene < RC20_STRONG && rc->scene == RC20_STRONG)
		rc->gop_bits = rc->gop_max;
	else
		return;
	rc->avg = div0(rc->gop_bits, rc->gop);
	due = wmul(rc->pos, rc->avg);
	rc->left = due < rc->used ? wsub(rc->gop_bits, rc->used) : wmul(rc->avg, rest);
	rc->debt = rc->debt_goal = wsub(rc->used, due);
	rc->debt_step = div0(rc->debt, rest);
}

/* QP */

/* The very first: 36 for 1024 bits per picture of 1280x720 at 25 pictures/s. */
static int first_qp(const struct rc20 *rc)
{
	int area = rc->mb_w * 16 * rc->mb_h * 16, per = wmul(rc->rate, rc->fps) / 25600, qp;

	qp = area <= 921600 ? -qp_step(921600.0f / (float)area) : qp_step((float)area / 921600.0f);
	qp += per <= 1024 ? qp_step(1024.0f / (float)per) : -qp_step((float)per / 1024.0f);
	if (rc->i_bias)
		return qp + 37 + rc->i_bias;
	return qp + (rc->scene < RC20_WAKING ? 36 : rc->scene < RC20_STRONG ? 37 : 39);
}

/* I picture: the mean of the P pictures, unless it is far from the last I picture and the end of the GOP says otherwise. */
static int key_qp(const struct rc20 *rc)
{
	int qp = rc->p_qp;

	if (qp < rc->last_i_qp - 2) {
		if (qp >= rc->recent_qp - 1)
			qp = rc->recent_qp - 2;
	} else if (qp > rc->last_i_qp + 2) {
		if (qp < rc->recent_qp - 2)
			qp = rc->recent_qp - 2;
	}
	return qp >= rc->last_p_qp - 1 ? rc->last_p_qp - 2 : qp;
}

static int i_qp(const struct rc20 *rc)
{
	if (!rc->gops)
		return first_qp(rc);
	if (rc->mode == RC_SMART)
		return key_qp(rc);
	if (rc->last_gop < rc->gop && rc->prev_type == RC20_I)
		return rc->last_i_qp + rc->i_bias;
	return key_qp(rc) + rc->i_bias;
}

/* Half an equal part of what is left, half the mean less some of the debt, but not far from the last picture. */
static int p_target(struct rc20 *rc)
{
	int calm = rc->scene < RC20_WAKING, avg = rc->avg, low = wmul(avg, 3) / 5, bits = rc->bits, v, part;

	if (rc->pos == 2 || (rc->pos == 1 && rc->layer == 1)) {
		rc->debt_goal = rc->debt;
		rc->debt_step = div0(rc->debt, rc->gop - (rc->pos == 2 ? 2 : 1));
	}
	rc->debt_goal = wsub(rc->debt_goal, rc->debt_step);
	if (rc->left < 0)
		return calm ? low : avg;
	part = div0(rc->left, rc->gop - rc->pos);
	v = to_int((double)wadd(avg, to_int((calm ? 0.5 : 0.25) * wsub(rc->debt_goal, rc->debt))) * 0.5 + part * 0.5);
	if (v < low)
		return calm ? low : avg;
	if (bits <= avg)
		return v;
	if (avg * 1.5 < v || wmul(avg, 2) < bits)
		return avg;
	part = wmul(bits, 2) / 3;
	if (avg < part)
		return part;
	return v < bits ? v : bits;
}

static int p_qp(struct rc20 *rc)
{
	if (rc->pos == 1 && rc->layer == 0)
		return rc->last_i_qp;
	return model_qp(rc, p_target(rc));
}

static int limit_qp(const struct rc20 *rc, int qp)
{
	int max = rc->limit_en && (rc->type == RC20_I ? rc->frames : rc->gops) ? rc->limit : rc->qp_max;

	if (rc->type == RC20_P) {
		qp = qp > rc->p_hi ? rc->p_hi : qp;
		qp = qp < rc->p_lo ? rc->p_lo : qp;
		qp = qp > rc->i_hi ? rc->i_hi : qp;
		qp = qp < rc->i_lo ? rc->i_lo : qp;
	}
	qp = qp > max ? max : qp;
	return qp < rc->qp_min ? rc->qp_min : qp;
}

static int next_qp(struct rc20 *rc, int intra)
{
	int qp;

	if (rc->frames) {
		account(rc);
		if (intra)
			next_gop(rc);
		if (rc->mode == RC_VBR)
			raise_vbr(rc);
		else if (rc->mode == RC_SMART)
			raise_smart(rc);
	}
	update_model(rc);
	if (intra) {
		qp = i_qp(rc);
	} else {
		qp = p_qp(rc);
		if (rc->mode == RC_SMART && rc->pos == 1 && rc->scene == RC20_STILL && rc->layer == 0 && qp < rc->recent_qp)
			qp = rc->recent_qp;
	}
	return limit_qp(rc, qp);
}

void rc20_frame_start(struct rc20 *rc, const struct rc20_frame *f)
{
	rc->layer = f->layer;
	rc->prev_type = rc->type;
	rc->type = f->intra ? RC20_I : RC20_P;
	if (!f->intra) {
		rc->ref = f->ref;
		rc->ref.cost = f->ref.cost >> 8 ? f->ref.cost >> 8 : 1;
	}
	rc->tries = 0;
	rc->layer_tries = 0;
	rc->map_en = 0;
	rc->map_words = 0;
	if (rc->mode == RC_FIXQP) {
		if (rc->pos == rc->gop)
			rc->pos = 0;
		rc->qp = f->intra ? rc->qp_i : rc->qp_p;
	} else {
		if (rc->frames == INT_MAX)
			rc->frames = 1;		/* not the first picture again */
		rc->qp = next_qp(rc, f->intra);
	}
	rc->frames++;
	rc->pos++;
	if (rc->mode == RC_SMART)
		rc->smooth = !(rc->gop_max * min_share[rc->quality] < rc->gop_bits);
	if (rc->mode == RC_FIXQP || !rc->mb_rc || !rc->map)
		return;
	rc20_mb_classes(rc, f->luma, f->stride);
	rc->map_en = 1;
	rc20_mb_map(rc);
}

/* After a picture */

static int too_large(struct rc20 *rc, uint32_t bits)
{
	uint32_t max = rc->type == RC20_I ? rc->super_i : rc->super_p;
	int step, qp;

	/* at a QP of 49 it only helps to give up the map, which the original then does at any size */
	if (rc->tries >= 3 || (rc->qp < 49 ? bits <= max : !rc->map_en)) {
		rc->tries = 0;
		return 0;
	}
	if (rc->qp >= 49) {
		rc->map_en = 0;
		rc->map_words = 0;
	}
	step = qp_step((double)bits / max);
	qp = (uint8_t)(rc->qp + step);
	rc->qp = qp > 51 ? 51 : qp;
	if (rc->qp < rc->qp_min)
		rc->qp = rc->qp_min;
	rc->tries++;
	if (rc->map_en && step)
		rc20_mb_map_again(rc);
	return 1;
}

int rc20_frame_end(struct rc20 *rc, uint32_t bits)
{
	int again = 0;

	rc->bits = bits;
	if (rc->mode == RC_FIXQP)
		return 0;
	if (rc->mode == RC_SMART && rc->layer == 1 && rc->layer_again && rc->layer_tries < 2) {
		rc->layer_tries++;
		again = 1;
	} else {
		rc->layer_tries = 0;
	}
	return too_large(rc, bits) || again;
}
