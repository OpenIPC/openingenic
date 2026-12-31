/* SPDX-License-Identifier: MIT */
/*
 * Rate control of the Helix H.264 encoder of the T10.
 *
 * How the bits are shared out:
 * A GOP gets a budget: in CBR the rate, in VBR by how
 * costly the last GOPs were, in smart mode by the scene.  A P picture aims
 * between an equal share of what is left and the mean less its part of the debt;
 * the quadratic model of JVT-G012 turns that into a QP.
 */
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "../rc_common.h"
#include "../rc_fit.h"
#include "vpu_rc_t10.h"

/* The part of the largest rate that is always left, by quality */
static const double share_vbr[8] = { 0.8, 0.7, 0.6, 0.5, 0.4, 0.3, 0.2, 0.1 };
static const double share_smart[8] = { 0.8, 0.6, 0.4, 0.3, 0.25, 0.2, 0.15, 0.1 };

/* As the CPU does: too large and not a number give the largest. */
static int to_int(double v)
{
	return v < 2147483648.0 && v > -2147483649.0 ? (int)v : INT_MAX;
}

/* The original ends with a trap at a frame rate of 0 and where a GOP goes on without an I picture. */
static int div0(int a, int b)
{
	return b ? (int)((int64_t)a / b) : 0;
}

/* Steps of the QP for a ratio of bits, 6 for the double.  At exactly 4 the original finds none. */
static int steps_for(double ratio)
{
	static const float at[] = { 1, 1.125, 1.25, 1.375, 1.625, 1.75, 2, 2.25, 2.5, 2.75, 3.25, 3.5, 4 };
	int n = 0;

	if (ratio == 4)
		return 0;
	while (n < 13 && ratio >= at[n])
		n++;
	return n;
}

static void setup_budgets(struct rc10 *rc, const struct rc_cfg *cfg)
{
	int smart = cfg->mode == RC_SMART;
	const double *share = (rc->quality < 8) == smart ? share_smart : share_vbr;
	double least = share[rc->quality & 7];
	int floor = 200, low;

	rc->rate = (uint32_t)wmul(rc->rate_max, cfg->change_pos) / 100;
	if (!smart && rc->fps >= 5)
		floor = to_int(cfg->kbit / 125.0 * (3 * rc->fps));	/* 60 % at 25 pictures/s */
	floor = wmul(floor, 1024);

	rc->budget[RC10_SLIGHT] = div0(wmul(rc->gop, rc->rate), rc->fps);
	rc->budget[RC10_MOVING] = div0(wmul(rc->gop, rc->rate_max), rc->fps);
	if (smart) {
		low = to_int(rc->budget[RC10_MOVING] * least);
		floor = div0(wmul(rc->gop, floor), rc->fps);
		rc->budget[RC10_STILL] = low > floor ? low : floor;
	} else {
		low = to_int(rc->rate_max * least);
		rc->budget[RC10_STILL] = div0(wmul(rc->gop, low > floor ? low : floor), rc->fps);
	}
	rc->gop_bits = rc->budget[RC10_SLIGHT];
}

void rc10_setup(struct rc10 *rc, const struct rc_cfg *cfg)
{
	memset(rc, 0, sizeof *rc);
	rc->mode = cfg->mode;
	rc->gop = cfg->gop;
	rc->fps = cfg->fps_den ? (uint8_t)(cfg->fps_num / cfg->fps_den) : 0;
	rc->area = ((cfg->width + 15) & ~15) * ((cfg->height + 15) & ~15);
	if (cfg->mode == RC_FIXQP) {
		rc->qp = cfg->qp;
		return;
	}

	rc->qp_min = cfg->qp_min;
	rc->qp_max = cfg->qp_max;
	rc->qp_max_more = (uint8_t)(cfg->qp_max_big - cfg->qp_max);
	rc->i_bias = cfg->i_bias;
	rc->i_step = cfg->i_step;
	rc->p_step = cfg->p_step;
	rc->carry = cfg->carry;
	rc->quality = cfg->quality;
	rc->big_gop = cfg->big_gop;
	rc->super_i = (int)cfg->super_i / 1024;
	rc->super_p = (int)cfg->super_p / 1024;
	rc->bits_of_step.a = rc->next_cost.a = 1;
	rc->rate = rc->rate_max = wmul(cfg->kbit, 1024);
	if (cfg->mode == RC_CBR) {
		rc->avg = div0(rc->rate, rc->fps);
		rc->gop_bits = div0(wmul(rc->rate, rc->gop), rc->fps);
	} else {
		setup_budgets(rc, cfg);
	}
	rc->left = rc->gop_bits;
}

/* The picture before */

static void account(struct rc10 *rc)
{
	int qp = rc->used_qp;

	if (rc->prev_type == RC10_I) {
		rc->last_i_qp = qp;
		rc->last_i_bits = rc->bits;
		rc->i_lo = qp - rc->i_step;
		rc->i_hi = qp + rc->i_step;
	} else {
		rc->p_qp_sum += qp;
		if (rc->pos > rc->gop - 5)
			rc->recent_sum += qp;
	}
	rc->p_lo = qp - rc->p_step;
	rc->p_hi = qp + rc->p_step;
	rc->used = wadd(rc->used, rc->bits);
	rc->debt = wadd(rc->debt, wsub(rc->bits, rc->avg));
	rc->left = wsub(rc->left, rc->bits);
	if (rc->mode != RC_SMART || rc->prev_type != RC10_I)
		return;
	if (rc->layer == 0)
		rc->base_i_bits = rc->bits;
	else if (rc->layer == 1 && rc->scene == RC10_STILL)
		rc->left = wsub(rc->left, abs(wsub(rc->base_i_bits, rc->bits)));
	if (rc->left < 0)	/* carried over */
		rc->left = wadd(rc->bits, rc->p_bits);
	rc->avg = div0(rc->left, rc->gop);
}

static void judge_scene(struct rc10 *rc, int cost)
{
	double density = (double)cost / rc->area;

	if (rc->prev_type == RC10_I) {
		if (rc->mode != RC_SMART || rc->layer == 0) {
			rc->i_density = density;
			rc->prev_scene = rc->scene;
		}
	} else {
		rc->p_density = density;
	}
	if (rc->type == RC10_I) {
		rc->percent = 100;
		return;
	}
	if (rc->p_density > rc->i_density)
		rc->percent = 100;
	else if (rc->i_density != 0)
		rc->percent = to_int(100 * rc->p_density / rc->i_density);
	rc->scene = rc->percent <= 25 ? RC10_STILL : rc->percent <= 40 ? RC10_SLIGHT : RC10_MOVING;
}

/* A larger budget for the rest of the GOP */
static void raise_budget(struct rc10 *rc)
{
	int bits = rc->gop_bits, rest = rc->gop - rc->pos, due;

	if (rc->pos <= 2 || rest <= 0)
		return;
	if (rc->mode == RC_VBR) {
		if (rc->raised || rc->bits <= wmul(2, rc->avg))
			return;
		rc->raised = 1;
		bits = rc->budget[bits < rc->budget[RC10_SLIGHT] ? RC10_SLIGHT : RC10_MOVING];
	} else {
		if (bits > rc->budget[RC10_MOVING] ||
		    !((rc->scene != RC10_STILL && bits == rc->budget[RC10_STILL]) ||
		      (rc->scene == RC10_MOVING && bits == rc->budget[RC10_SLIGHT])))
			return;
		bits = rc->budget[rc->scene];
	}

	rc->gop_bits = bits;
	rc->avg = div0(bits, rc->gop);
	due = wmul(rc->avg, rc->pos);
	if (rc->mode == RC_SMART && rc->used <= due)
		rc->left = wmul(rc->avg, rest);
	else
		rc->left = wsub(bits, rc->used);
	rc->debt = rc->debt_goal = wsub(rc->used, due);
	rc->debt_step = rc->debt / rest;
}

/* GOP */

/* VBR: by how the GOP compares with the last five in cost and QP, and by how good its QP is. */
static int budget_from_history(struct rc10 *rc)
{
	static const uint8_t limit[7][6] = {	/* of the QP, by quality; the original has no more rows */
		{ 20, 23, 26, 29, 32, 35 }, { 22, 25, 28, 31, 34, 37 }, { 24, 27, 30, 33, 36, 39 }, { 26, 29, 31, 34, 37, 40 },
		{ 28, 31, 34, 37, 40, 43 }, { 30, 33, 36, 39, 42, 45 }, { 32, 35, 38, 41, 44, 47 },
	};
	static const uint8_t percent[6] = { 75, 82, 90, 100, 110, 118 };
	const uint8_t *row = limit[rc->quality < 7 ? rc->quality : 0];
	int n = rc->gops < RC10_GOPS ? rc->gops : RC10_GOPS, qp, qps = 0, i;
	int64_t rate = 0, cost = 0;
	double factor = 1.25, weight;

	memmove(rc->history + 1, rc->history, sizeof rc->history - sizeof *rc->history);
	rc->history[0].qp = rc->p_qp;
	rc->history[0].rate = div0(wmul(rc->fps, rc->used), rc->gop);
	rc->history[0].cost = rc->cost_sum / rc->gop;
	for (i = 0; i < RC10_GOPS; i++) {
		qps = wadd(qps, rc->history[i].qp);
		rate += rc->history[i].rate;
		cost += rc->history[i].cost;
	}
	rate /= n;
	cost /= n;

	qp = rc->all_qp - steps_for((double)rc->rate_max / rc->history[0].rate);
	for (i = 0; i < 6; i++)
		if (qp < row[i]) {
			factor = percent[i] / 100.0;
			break;
		}
	if (qp == row[5])
		factor = 1;

	weight = (double)to_int(rc->history[0].cost * ((double)rc->history[0].cost / (int)cost)) / (int)cost;
	weight *= (double)rc->history[0].qp / (qps / n);
	return to_int(weight * factor * div0(wmul(rc->gop, rate), rc->fps));
}

/* Is the GOP so far above its budget that a larger QP is allowed? */
static int far_above(const struct rc10 *rc)
{
	float ratio = (float)rc->used / (float)(rc->mode == RC_CBR ? rc->gop_bits : rc->budget[RC10_MOVING]);

	return ratio > rc->big_gop || rc->p_qp + (ratio > 1 ? steps_for(ratio) : 0) > rc->qp_max;
}

static void next_gop(struct rc10 *rc)
{
	int whole = rc->pos == rc->gop;

	if (rc->pos > 1) {
		rc->p_qp = (float)rc->p_qp_sum / (float)(rc->pos - 1) + 0.5f;
		rc->all_qp = (float)(rc->p_qp_sum + rc->last_i_qp) / (float)rc->pos + 0.5f;
		if (rc->gop > 5)
			rc->recent_qp = rc->recent_sum / 5.0 + 0.5;
	}
	rc->last_gop = rc->pos;
	rc->last_gop_bits = rc->gop_bits;
	rc->keys += rc->idr;
	if (whole) {
		rc->gops++;
		if (rc->mode == RC_VBR)
			rc->gop_bits = budget_from_history(rc);
		rc->more = far_above(rc);
		if (rc->mode == RC_SMART) {
			rc->p_bits = wsub(rc->used, rc->last_i_bits);
			rc->gop_bits = rc->budget[rc->scene];
		}
	}
	if (rc->mode == RC_VBR) {
		if (rc->gop_bits > rc->budget[RC10_MOVING])
			rc->gop_bits = rc->budget[RC10_MOVING];
		if (rc->gop_bits < rc->budget[RC10_STILL])
			rc->gop_bits = rc->budget[RC10_STILL];
	}
	if (rc->mode != RC_CBR)
		rc->avg = div0(rc->gop_bits, rc->gop);

	if (rc->carry) {
		rc->left = wadd(rc->left, rc->gop_bits);
	} else {
		rc->left = rc->gop_bits;
		rc->debt = 0;
	}
	rc->pos = rc->used = rc->raised = 0;
	rc->p_qp_sum = rc->recent_sum = 0;
	rc->cost_sum = 0;
}

/* Model */

static float value_at(const struct rc10_line *l, int inverse, float x)
{
	return inverse ? l->a / x + l->b / (x * x) : l->a * x + l->b;
}

/* Takes a pair in and fits; then again without those further off than usual, though always with the new one. */
static void learn(struct rc10_line *l, int inverse, float x, float y, int fit)
{
	void (*solve)(const float *, const float *, int, const uint8_t *, int, float *, float *) = inverse ? rc_fit_bits : rc_fit_cost;
	uint8_t out[RC10_WINDOW] = { 0 };
	float off[RC10_WINDOW], sum = 0, usual;
	int i;

	memmove(l->x + 1, l->x, sizeof l->x - sizeof *l->x);
	memmove(l->y + 1, l->y, sizeof l->y - sizeof *l->y);
	l->x[0] = x;
	l->y[0] = y;
	if (!fit)
		return;
	if (l->n < RC10_WINDOW)
		l->n++;
	solve(l->x, l->y, l->n, out, 0, &l->a, &l->b);
	for (i = 0; i < l->n; i++) {
		off[i] = value_at(l, inverse, l->x[i]) - l->y[i];
		sum += off[i] * off[i];
	}
	usual = l->n > 2 ? sqrtf(sum / (float)l->n) : 0;
	for (i = 1; i < l->n; i++)
		out[i] = fabsf(off[i]) > usual;
	solve(l->x, l->y, l->n, out, 0, &l->a, &l->b);
}

static int model_qp(const struct rc10 *rc, int cost_now, int bits)
{
	float a = rc->bits_of_step.a, b = rc->bits_of_step.b, target = bits;
	float cost = value_at(&rc->next_cost, 0, cost_now), linear = cost * a, step = linear / target, disc, qp;
	double root;

	if (b > 1e-6) {
		disc = cost * (b * 4.0f) * target + a * (cost * linear);
		if (disc >= 0) {
			root = sqrt(disc) - linear;
			if (root > 1e-6)
				step = cost * (b + b) / root;
		}
	}
	qp = log(step / 0.85) * 6.0 / 0.6931471805599453;
	return qp < 0 ? 12 : to_int(qp + 12.0f);
}

/* QP */

/* 1024 bits per picture at 25 pictures/s get the middle, 50 for any real size. */
static int first_qp(const struct rc10 *rc)
{
	int per = wmul(rc->rate, rc->fps) / 25600;
	int qp = 37 + rc->i_bias + steps_for(wmul(rc->area, 256) / 921600.0f);

	return per > 1024 ? qp - steps_for(per / 1024.0f) : qp + steps_for(1024.0f / per);
}

/* The same beyond 4, 12 more for each 4, up to 51 */
static int all_steps_for(double ratio)
{
	int fours, steps;

	if (!(ratio < 51))
		return 51;
	fours = (int)(ratio / 4);
	steps = fours * 12 + steps_for(ratio - fours * 4);
	return steps < 51 ? steps : 51;
}

/*
 * Smart mode, scenes still: from the last I picture's QP.  The less of the budget
 * it took, the lower; higher when the budget has become smaller.
 */
static int still_i_qp(const struct rc10 *rc)
{
	return rc->last_i_qp + 5 - all_steps_for((double)rc->last_gop_bits / rc->last_i_bits) +
	       all_steps_for((double)rc->last_gop_bits / rc->gop_bits);
}

static int i_qp(const struct rc10 *rc)
{
	int qp = rc->p_qp, end = rc->recent_qp - 2;

	if (!rc->started)
		return first_qp(rc);
	if (rc->mode != RC_SMART)
		return rc->prev_type == RC10_I ? rc->last_i_qp : qp + rc->i_bias;
	if (rc->gops && (rc->prev_type == RC10_I || rc->last_gop < rc->gop))
		return rc->last_i_qp;
	if (rc->idr && rc->keys > 2 && rc->scene == RC10_STILL && rc->prev_scene == RC10_STILL)
		return still_i_qp(rc);
	if (rc->gop <= 5)
		return qp;
	if (qp < rc->last_i_qp - 2)
		return end < qp ? end : qp;
	if (qp > rc->last_i_qp + 2)
		return end > qp ? end : qp;
	return qp;
}

static int p_target(struct rc10 *rc)
{
	int avg = rc->avg, few = rc->scene == RC10_STILL ? wmul(avg, 3) / 5 : avg, share, v, most;

	if (rc->pos == 2) {
		rc->debt_goal = rc->debt;
		rc->debt_step = div0(rc->debt, rc->gop - 2);
	}
	rc->debt_goal = wsub(rc->debt_goal, rc->debt_step);
	if (rc->left < 0)
		return few;
	share = div0(rc->left, rc->gop - rc->pos);
	v = to_int(wadd(avg, to_int(0.5 * wsub(rc->debt_goal, rc->debt))) * 0.5 + share * 0.5);
	if (v < wmul(avg, 3) / 5)
		return few;
	if (v <= avg || rc->bits <= avg)
		return v;
	most = wmul(rc->bits, 2) / 3;	/* a costly picture is not halved at once */
	if (most > avg)
		return most < wmul(avg, 2) ? most : wmul(avg, 2);
	return v < rc->bits ? v : rc->bits;
}

static int within_limits(const struct rc10 *rc, int qp)
{
	int max = rc->qp_max + (rc->more ? rc->qp_max_more : 0);

	max = max > 51 ? 51 : max;
	if (rc->type == RC10_P) {
		qp = qp > rc->p_hi ? rc->p_hi : qp < rc->p_lo ? rc->p_lo : qp;
		qp = qp > rc->i_hi ? rc->i_hi : qp < rc->i_lo ? rc->i_lo : qp;
	}
	qp = qp > max ? max : qp;
	return qp < rc->qp_min ? rc->qp_min : qp;
}

void rc10_frame_start(struct rc10 *rc, int intra, uint32_t cost, uint32_t bits)
{
	int qp;

	rc->tried = 0;
	rc->prev_type = rc->type;
	rc->type = intra ? RC10_I : RC10_P;
	rc->idr = intra == 1 && rc->layer != 2;
	if (rc->mode == RC_FIXQP)
		return;

	rc->bits = bits;
	if (rc->started) {
		account(rc);
		judge_scene(rc, cost);
		rc->cost_sum += (int)cost;
		if (rc->mode != RC_CBR)
			raise_budget(rc);
		if (intra)
			next_gop(rc);
	}
	if (rc->prev_type == RC10_P) {
		learn(&rc->bits_of_step, 1, pow(2, (rc->used_qp - 12.0) / 6.0) * 0.85, (float)rc->bits / (float)(int)cost, rc->pos >= 2);
		learn(&rc->next_cost, 0, rc->next_cost.y[0], (int)cost, rc->pos >= 2);
	}

	if (intra)
		qp = i_qp(rc);
	else if (rc->prev_type == RC10_I)
		qp = rc->mode == RC_SMART && rc->layer == 0 && rc->scene == RC10_STILL ? rc->p_qp : rc->last_i_qp;
	else
		qp = model_qp(rc, cost, p_target(rc));
	rc->used_qp = within_limits(rc, qp);
	rc->qp = (uint8_t)rc->used_qp;
	rc->started = 1;
	rc->pos++;
}

/*
 * Only VBR looks for large pictures.  The original compares bits with kbit, so
 * that nearly every picture is encoded twice.  Smart mode repeats each picture
 * that begins a layer, at the QP given: the caller predicts it from another one.
 */
int rc10_frame_end(struct rc10 *rc, uint32_t bits)
{
	if (rc->mode == RC_SMART && rc->layer == 2 && !rc->tried) {
		rc->tried = 1;
		return 1;
	}
	if (rc->mode != RC_VBR || rc->tried || bits <= (rc->type == RC10_I ? rc->super_i : rc->super_p))
		return 0;
	rc->tried = 1;
	rc->qp = clamp(rc->qp + 3, INT_MIN, rc->qp_max);
	if (rc->qp < rc->qp_min)
		rc->qp = rc->qp_min;
	return 1;
}
