/* SPDX-License-Identifier: MIT */
/*
 * Rate control of the Helix encoders of the T30, and the parameters of the H.264 unit.
 *
 * CBR gives each P picture an equal part of what is left and pays off the debt of
 * the I picture.  The QP follows from the quadratic model of JVT-G012,
 *	bits / cost = a / step + b / step^2,	cost = c * last cost + d,
 * fitted to the last ten pictures without the outliers.  With H.265 it follows from
 * the published model of rate and Lagrange multiplier (JCTVC-K0103),
 *	lambda = alpha * bpp ^ beta,	QP = 4.2005 * ln(lambda) + 13.7122,
 * fitted as a line of ln(lambda) by ln(bpp).
 * VBR and smart mode keep one QP and move it at the GOP and a few times in it.
 */
#include <math.h>
#include <string.h>
#include "../rc_common.h"
#include "../rc_fit.h"
#include "rc_t30_priv.h"

#define QP_LN		4.2005
#define QP_OFFSET	13.7122
#define E		2.718282
#define SCENE_RUN	20		/* pictures that make a still or moving scene last */

static uint32_t limit(uint32_t v, uint32_t lo, uint32_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static int is_vbr(const struct rc30 *rc)
{
	return rc->mode == RC_VBR || rc->mode == RC_SMART;
}

static int8_t to_range(const struct rc30 *rc, int8_t qp)
{
	return qp < rc->qp_min ? rc->qp_min : qp > rc->qp_max ? rc->qp_max : qp;
}

/* Settings */

void rc30_setup(struct rc30 *rc, const struct rc_cfg *cfg)
{
	static const uint8_t share[] = { 90, 80, 70, 60, 50, 40, 30, 20, 10 };
	uint32_t kbit = limit(cfg->kbit, 2, 120400), max_bits;
	uint8_t old_min_i = rc->old_min_i;

	memset(rc, 0, offsetof(struct rc30, row_used));
	rc->old_min_i = old_min_i;
	rc->mode = cfg->mode;
	rc->anchors = cfg->mode == RC_SMART;
	rc->width = cfg->width;
	rc->height = cfg->height;
	rc->mb_w = (cfg->width + 15) >> 4;
	rc->mb_h = (cfg->height + 15) >> 4;
	rc->pixels = cfg->width * cfg->height;
	rc->mbs = rc->mb_w * rc->mb_h;
	rc->gop = limit(cfg->gop, 1, 0xffff);
	rc->fps_num = limit(cfg->fps_num, 1, 240);
	rc->fps_den = limit(cfg->fps_den, 1, rc->fps_num);
	max_bits = (uint32_t)(rc->pixels * 3 >> 1) << 3;
	rc->super_i = cfg->super_i < max_bits ? cfg->super_i : max_bits;
	rc->super_p = cfg->super_p < max_bits ? cfg->super_p : max_bits;
	if (cfg->mode == RC_FIXQP) {
		rc->qp_i = limit((uint8_t)(cfg->qp - 3), 0, 51);
		rc->qp_p = limit(cfg->qp, 0, 51);
		return;
	}

	rc->qp_first = cfg->qp_first > 0 ? clamp(cfg->qp_first, 0, 51) : 26;
	rc->qp_max = limit(cfg->qp_max, 0, 51);
	rc->qp_min = limit(cfg->qp_min, 0, 51);
	/* VBR and smart mode do not set this limit: the one of the mode before stays */
	rc->qp_min_i = is_vbr(rc) ? old_min_i : rc->qp_min;
	if (rc->qp_min_i < rc->qp_min)
		rc->qp_min_i = rc->qp_min;
	else if (rc->qp_min_i > rc->qp_max)
		rc->qp_min_i = rc->qp_max;
	rc->old_min_i = is_vbr(rc) ? rc->qp_min_i : 3;
	rc->i_bias = clamp(cfg->i_bias, -10, 10);
	rc->first_delta = is_vbr(rc) ? clamp(cfg->i_bias, -10, 30) : 3;
	rc->over_i = 20;
	rc->steady_part = rc->gop / 5 < 1 ? 1 : rc->gop / 5;
	rc->i_step = limit(cfg->i_step, 0, 30);
	rc->p_step = cfg->p_step;
	/* the original divides by a rate of 0 */
	rc->tries_max = cfg->fps_den ? limit((uint8_t)(cfg->fps_num / cfg->fps_den >> 1), 0, 3) : 0;

	rc->gop_sec = rc->gop * rc->fps_den / rc->fps_num;
	if (rc->gop_sec < 1)
		rc->gop_sec = 1;
	rc->stat_sec = limit(cfg->stat_time, 1, 60);
	if (rc->stat_sec % rc->gop_sec)
		rc->stat_sec = rc->gop_sec;
	rc->time_frames = rc->fps_num * rc->stat_sec / rc->fps_den;
	rc->rate = kbit << 10;
	if (is_vbr(rc)) {
		rc->rate_max = rc->rate;
		rc->rate = limit(cfg->change_pos, 50, 100) * (uint32_t)rc->rate_max / 100;
		rc->quality = limit(cfg->quality, 1, 8);
		/* 9 and above: the original reads behind its table, and before it from 128 on */
		rc->gop_step = cfg->quality < 9 ? cfg->quality - 4 : cfg->quality < 128 ? 2 : 9;
		rc->rate_share = wmul(rc->rate_max, share[rc->quality]) / 100;
	} else {
		rc->time_bits = wmul(rc->rate, rc->stat_sec);
	}
	rc->rate_class = rc_rate_class(rc->pixels, rc->fps_num, rc->fps_den, rc->rate);
}

/* GOP */

static void first_gop(struct rc30 *rc)
{
	rc->gops_left = rc->stat_sec / rc->gop_sec;
	rc->gop_bits = wmul(rc->gop_sec, rc->rate);
	rc->p_left = rc->gop - 1;
	if (rc->mode == RC_CBR) {
		rc->p_left *= rc->gops_left;
		return;
	}
	rc->gop_min = wmul(rc->gop_sec, rc->rate_share);
	rc->gop_max = wmul(rc->gop_sec, rc->rate_max);
	rc->gop_mid = wmul(rc->gop_sec, wmul(rc->rate_share, 100) / 200);
	rc->gop_over = wmul(rc->gop_sec, wmul(rc->rate_max, rc->hevc ? 200 : 180) / 100);
}

/* VBR: the smaller the QP of the last GOP, the less of the free rate it gets. */
static int vbr_gop_bits(const struct rc30 *rc)
{
	static const uint8_t qp_tab[3][10] = {
		{ 32, 35, 38, 42, 44, 46, 48, 50, 50, 50 },
		{ 26, 29, 32, 35, 38, 42, 45, 47, 49, 49 },
		{ 20, 23, 26, 29, 32, 35, 38, 42, 45, 47 },
	};
	int moving = rc->scene >= RC30_MOTION, step = 0;
	const uint8_t *tab = qp_tab[moving ? clamp(rc->rate_class + 1, 0, 2) : rc->rate_class];

	while (step < 10 && rc->p_qp >= tab[step])
		step++;
	step = moving && rc->p_qp > 36 ? 9 : clamp(step + rc->gop_step, 0, 9);
	return wadd(wmul(wsub(rc->gop_max, rc->gop_min), step) / 10, rc->gop_min);
}

/* VBR: the QP for the next GOP. */
static int8_t steady_qp(const struct rc30 *rc, int pos)
{
	int8_t qp = rc->p_qp;
	int used = rc->gop_used;

	if (pos != rc->gop || used >= rc->gop_over)
		return to_range(rc, (rc->p_qp ? qp : rc->last_qp) + 2);
	if (!rc->p_qp)
		qp = rc->last_qp + 3;
	if (rc->still_run > SCENE_RUN) {
		if (used > rc->gop_max)
			qp++;
		else if (used < rc->gop_min)
			qp -= rc->quality < 3 ? 1 : 2;
	}
	qp = to_range(rc, qp);
	if (rc->motion_run > SCENE_RUN) {
		if (used < rc->gop_min)
			qp -= 2;
		else if (used > wmul(rc->gop_max, 150) / 100)
			qp++;
		else if (used < wmul(rc->gop_max, 120) / 100 || used < rc->gop_max)
			qp--;
	}
	return to_range(rc, qp);
}

static void next_gop(struct rc30 *rc)
{
	int pos = rc->pos;

	if (!rc->frames) {
		first_gop(rc);
		return;
	}
	rc->gops_used = wadd(rc->gops_used, rc->gop_used);
	if (pos < rc->gop / 2) {
		rc->gops_left = 0;	/* cut short */
	} else {
		rc->gops++;
		rc->gops_left--;
	}
	if (rc->gop == 1 || pos == 1) {
		rc->p_qp = rc->last_qp + 3;
	} else {
		if (pos < 2)
			pos = 2;
		rc->p_qp = (pos + rc->p_qp_sum - 2) / (pos - 1);
	}

	if (is_vbr(rc) || !rc->gops_left) {
		rc->gops = 0;
		rc->gops_used = 0;
		rc->time_used = 0;
		rc->in_period = 0;
		rc->debt = 0;
		rc->gops_left = rc->stat_sec / rc->gop_sec;
		rc->p_left = is_vbr(rc) ? rc->gop - 1 : rc->time_frames - rc->gops_left;
	}
	if (is_vbr(rc)) {
		rc->gop_bits = vbr_gop_bits(rc);
		rc->left = rc->gop_bits;
		rc->steady = steady_qp(rc, pos);
	} else {
		rc->avg = wsub(rc->time_bits, rc->time_used) / (rc->gops_left * rc->gop);
	}
	rc->pos = 0;
	rc->gop_used = 0;
	rc->p_qp_sum = 0;
}

/* Model */

typedef void fit_fn(const float *x, const float *y, int n, const uint8_t *out, int round_last, float *a, float *b);
typedef float off_fn(const struct rc30_fit *f, float x, float y);	/* what the function gives, less y */

static float bits_off(const struct rc30_fit *f, float x, float y)
{
	return f->a / x + f->b / (x * x) - y;
}

static float cost_at(const struct rc30_fit *f, float x)
{
	return f->a * x + f->b;
}

static float cost_off(const struct rc30_fit *f, float x, float y)
{
	return cost_at(f, x) - y;
}

static void note(struct rc30_fit *f, float x, float y)
{
	memmove(f->x + 1, f->x, sizeof f->x - sizeof *f->x);
	memmove(f->y + 1, f->y, sizeof f->y - sizeof *f->y);
	f->x[0] = x;
	f->y[0] = y;
}

/* Takes one more picture into use and fits twice: with all, then without those off by more than the deviation. */
static void learn(struct rc30_fit *f, fit_fn *fit, off_fn *off)
{
	uint8_t out[RC30_HISTORY] = { 0 };
	float err[RC30_HISTORY], sum = 0, dev;
	int i;

	if (f->n < RC30_HISTORY)
		f->n++;
	fit(f->x, f->y, f->n, out, 1, &f->a, &f->b);
	for (i = 0; i < f->n; i++) {
		err[i] = off(f, f->x[i], f->y[i]);
		sum += err[i] * err[i];
	}
	dev = f->n < 3 ? 0 : sqrtf(sum / (float)f->n);
	for (i = 1; i < f->n; i++)	/* the last picture always counts */
		out[i] = fabsf(err[i]) > dev;
	fit(f->x, f->y, f->n, out, 1, &f->a, &f->b);
}

static void model_update(struct rc30 *rc, uint32_t bits)
{
	note(&rc->bits_of_step, pow(2, (rc->qp - 12) / 6.0) * 0.85, (float)(int)bits / (float)rc->cost);
	learn(&rc->bits_of_step, rc_fit_bits, bits_off);
	note(&rc->next_cost, rc->next_cost.y[0], rc->cost);
	learn(&rc->next_cost, rc_fit_cost, cost_off);
}

static int8_t model_qp(const struct rc30 *rc)
{
	float a = rc->bits_of_step.a, b = rc->bits_of_step.b, target = rc->target;
	float cost = cost_at(&rc->next_cost, rc->cost), linear = cost * a, step;
	double root = 0;
	float disc, qp;

	step = (double)linear / rc->target;
	if (!(b < 1e-7)) {
		disc = cost * linear * a + cost * (b * 4.0f) * target;
		if (!(disc < 1e-7)) {
			root = sqrt(disc) - linear;
			if (!(root < 1e-7))
				step = cost * (b + b) / root;
		}
	}
	qp = log(step / 0.85) * 6.0 / 0.6931471805599453 + 12.0;
	/* no number, or too large: the unit of the CPU gives the largest int, then cut to 8 bits */
	if (!(fabsf(qp) < 0x1p30f))
		return -1;
	return (int)(qp + 0.5);
}

static int8_t lambda_qp(const struct rc30 *rc)
{
	float lambda = pow((float)rc->target / (float)rc->pixels, rc->lambda.b) * rc->lambda.a;

	return (int)(log(lambda) * QP_LN + QP_OFFSET + 0.5);
}

static float lambda_off(const struct rc30_fit *f, float x, float y)
{
	return log(f->a) + f->b * x - y;
}

static void fit_lambda(const float *xs, const float *ys, int count, const uint8_t *out, int round_last, float *a, float *b)
{
	double n = 0, sx = 0, sxx = 0, sy = 0, sxy = 0, det;
	int i;

	(void)round_last;
	for (i = 0; i < count; i++) {
		float x = xs[i], y = ys[i];

		if (out[i])
			continue;
		n += 1;
		sx += x;
		sxx += x * x;
		sy += y;
		sxy += x * y;
	}
	det = n * sxx - sx * sx;
	if (fabs(det) > 1e-6) {
		*b = (n * sxy - sx * sy) / det;
		*a = pow(E, (float)((sxx * sy - sx * sxy) / det));
		*a = *a < 0.05 ? 0.05f : *a > 200.0f ? 200.0f : *a;
	} else {
		*a = 1;
		*b = sy / n;
	}
	*b = *b < -3.0f ? -3.0f : *b > -0.1 ? -0.1f : *b;
}

static void lambda_update(struct rc30 *rc, int bits)
{
	float lambda = pow(E, (rc->qp - QP_OFFSET) / QP_LN);

	note(&rc->lambda, log((double)bits / rc->pixels), log(lambda));
	learn(&rc->lambda, fit_lambda, lambda_off);
}

/* Before a picture */

/* I picture or anchor, from the P pictures before. */
static int8_t key_qp(const struct rc30 *rc)
{
	int sec = rc->gop * rc->fps_den / rc->fps_num;
	int8_t qp;

	if (sec > 2)
		sec = 2;
	if (is_vbr(rc))
		return rc->steady - 1 - sec;
	qp = rc->p_qp - 1 - sec;
	if (rc->type == RC30_I && rc->still_run > SCENE_RUN &&
	    (unsigned)(qp + rc->i_bias - rc->last_i_qp + 2) < 5)
		qp = rc->last_i_qp - rc->i_bias;	/* nearly the same: keep it */
	return qp;
}

static void start_i(struct rc30 *rc)
{
	rc->from_i = 0;
	next_gop(rc);
	if (!rc->frames) {
		rc->qp = rc->qp_first;
		if (is_vbr(rc))
			rc->steady = rc->qp;
	} else {
		rc->qp = (rc->prev_type == RC30_I ? rc->last_i_qp : key_qp(rc)) + rc->i_bias;
	}
	if (rc->qp < rc->qp_min_i)
		rc->qp = rc->qp_min_i;
}

static void start_first_p(struct rc30 *rc)
{
	static const uint8_t delta[] = { 4, 6, 4, 4, 2, 2, 2, 4 };

	if (rc->frames == 1 || !rc->p_qp)
		rc->qp = rc->last_qp + rc->first_delta;
	else if (is_vbr(rc))
		rc->qp = rc->steady;
	else
		rc->qp = rc->last_qp + delta[rc->scene] - rc->i_bias;
	if (rc->p_left)		/* the original divides by 0: a P picture with a GOP of 1 */
		rc->target = rc->left / rc->p_left;
}

/* CBR: half an equal part of what is left, half the mean less some of the debt. */
static void start_p(struct rc30 *rc)
{
	static const uint8_t weight[] = { 50, 70, 50, 70, 25, 25, 50, 50 };
	int w = weight[rc->scene], part, v;

	rc->debt_goal = wsub(rc->debt_goal, rc->debt_step);
	if (rc->p_left < 1)
		rc->p_left = 1;
	part = rc->left / rc->p_left;
	if (part < 0)
		part = 0;
	v = wsub(rc->avg, wmul(wsub(rc->debt, rc->debt_goal), w) / 100);
	if (v < 0) {
		rc->debt_step = rc->debt / rc->p_left;
		rc->debt_goal = wsub(rc->debt, rc->debt_step);
		v = wsub(rc->avg, wmul(w, rc->debt_step) / 100);
		if (v < 0)
			v = 0;
	}
	rc->target = wadd(part, v) >> 1;
	if (rc->target < 0)
		rc->target = 0;
	if (!rc->target)
		rc->qp = rc->last_qp + rc->p_step;
	else
		rc->qp = rc->hevc ? lambda_qp(rc) : model_qp(rc);
}

static void limit_step(struct rc30 *rc)
{
	int step = rc->prev_type == RC30_I ? rc->i_step : rc->prev_type == RC30_P ? rc->p_step : 0;
	int8_t lo = rc->last_qp - step, hi = rc->last_qp + step;

	if (is_vbr(rc) && rc->gop_used < rc->gop_over) {
		hi = rc->last_i_qp + rc->over_i;
		if (rc->qp > hi)
			rc->qp = hi;
		return;
	}
	rc->qp = rc->qp < lo ? lo : rc->qp > hi ? hi : rc->qp;
}

/* The unit's parameters */

/*
 * What may be spent from each row on: an equal part, moved by a quarter towards
 * where the last picture had its bits.
 */
static void fill_rows(struct rc30 *rc, struct t30_h264_slice *s)
{
	int rows = rc->mb_h, target = rc->target, i;
	uint32_t sum = 0;

	if (rc->type == RC30_I || rc->mode == RC_FIXQP) {
		s->row_en = s->row_qp_en = 0;
		s->row_r1e0 = 1;
		s->row_r1e1 = 3;
		s->rows = s->row_mbs = 0;
		s->row_bits = s->row_low = s->row_high = 0;
		s->row_goal = NULL;
		return;
	}
	s->gop = rc->gop;
	s->row_en = rc->type == RC30_P;
	s->row_qp_en = s->row_en && target && rc->prev_target && rc->gop != 1;
	if (!s->row_en)
		s->row_goal = NULL;
	if (!rc->cost) {
		s->row_qp_en = 0;
		rc->cost = 2;
	}
	s->row_r1e0 = 1;
	s->row_r1e1 = 3;
	s->rows = rows;
	s->row_mbs = rc->mb_w;
	s->row_bits = target / rows;
	s->row_low = wmul(target, 24) / 32;
	s->row_high = wmul(target, 40) / 32;
	if (!s->row_en)
		return;
	if (!s->row_qp_en) {
		s->row_low = 0;
		s->row_high = INT32_MAX;
	}
	/* the original leaves this table on its stack, and writes behind it from 129 rows on */
	for (i = 0; i < rows && i < RC30_ROWS; i++) {
		int even = wmul(target, rows - i - 1) / rows, was;

		sum += rc->row_used[i];
		was = (int64_t)(uint32_t)(rc->cost - sum) * target / rc->cost;
		rc->row_goal[i] = wadd(even, wsub(was, even) / 4);
	}
	s->row_goal = rc->row_goal;
}

static void fill_classes(const struct rc30 *rc, struct t30_h264_slice *s)
{
	static const uint16_t thr[6] = { 150, 300, 400, 1000, 2000, 4000 };
	static const uint8_t level[5] = { 2, 3, 4, 4, 4 };
	const int8_t *offset;

	s->class_en = s->class_r193 = rc->mode != RC_FIXQP;
	s->cost_en = 0;
	if (rc->mode == RC_FIXQP)
		return;
	s->cost_r192 = 0;
	offset = rc_texture_offset(rc->qp, rc->mbs, rc->plain, rc->middle, rc->rich);
	memset(s->class_offset, 0, sizeof s->class_offset);
	if (offset)
		memcpy(s->class_offset, offset, 7);
	memcpy(s->class_thr, thr, sizeof thr);
	memcpy(s->class_level, level, sizeof level);
}

/*
 * qp is that of the picture; rc->qp, which chooses the classes, stays behind when a
 * picture is encoded again, as in the original.
 */
static void fill_slice(struct rc30 *rc, uint8_t qp, struct t30_h264_slice *s)
{
	static const uint32_t dead_zone[4] = { 21, 11, 21, 11 };
	int small = rc->width <= 1936 && rc->height <= 1104;
	int large = rc->mb_w > 50 && rc->mb_h > 38;
	int calm = large && rc->scene > RC30_STILL;

	s->type = rc->type == RC30_I ? RC30_I : RC30_P;
	s->mb_w = rc->mb_w;
	s->mb_h = rc->mb_h;
	s->first_row = 0;
	s->last_row = rc->mb_h - 1;
	s->width = rc->width;
	s->height = rc->height;

	s->r60_14 = s->r60_15 = s->r60_30 = s->r60_31 = 0;
	s->scale = small ? 3 : 2;
	s->half_range = s->quarter_range = s->r00_4 = 1;
	s->step_max = small ? 63 : 15;
	s->mv_max_x = s->mv_max_y = 500;
	s->lambda_shift = 8;
	s->still_en = 0;
	s->still_period_x = s->still_period_y = large ? 3 : 0;
	s->still_limit_x = s->still_limit_y = large ? 8 : 0;
	memset(s->scaling, 16, sizeof s->scaling);
	memcpy(s->dead_zone, dead_zone, sizeof dead_zone);
	s->tab_r80 = s->tab_r84 = 0;
	s->r30_8 = s->r30_9 = s->r30_11 = s->r30_10 = 0;

	s->skip_bias_en = calm;
	memcpy(s->skip_bias, calm ? (uint8_t[]){ 9, 8, 7, 6 } : (uint8_t[4]){ 0 }, 4);
	memcpy(s->mode_r91, (uint8_t[17]){ 0, 1, 0, 51, 1, 1, 1, [13] = calm, calm ? 9 : 0, 0xcc }, 17);
	s->info_en = calm;
	s->info_r6 = calm ? 3 : 0;
	memcpy(s->mode_ra4, (uint8_t[5]){ 1, 0, 0, 1, 1 }, 5);
	s->lambda_ac = s->lambda_b0 = 0;
	s->rb4 = 2;
	s->rb5 = 4;
	s->rb6 = 42;
	s->rb8 = 512;
	s->rbc = 768;
	s->rc0 = 1024;
	s->rc4 = 0;
	s->lambda_c8 = 0x30774533;
	s->deblock = 1;
	s->deblock_cd = 0;
	s->alpha_offset = s->beta_offset = 0;
	s->qp = qp;
	s->slice_start = 1;
	s->r_da = 0;
	s->r_db = s->r_dc = 1;
	memcpy(s->mosaic, (uint8_t[5]){ 0, 1, 4, 8, 6 }, 5);
	s->r1f3 = 1;

	s->tex_qp = qp;
	s->tex_qp_max = qp > 38 ? 51 : qp + 13;
	s->tex_qp_min = qp < 12 ? 51 : qp - 12;		/* 51: so the original */
	s->tab_en = 0;
	s->tab_words = 0;
	s->tab = 0;
	memset(s->region, 0, sizeof s->region);
	if (!rc->frames) {
		memset(s->cost_offset, 0, sizeof s->cost_offset);
		memset(s->class_offset, 0, sizeof s->class_offset);
		return;
	}
	fill_classes(rc, s);
	fill_rows(rc, s);
}

void rc30_choose_qp(struct rc30 *rc, int intra)
{
	rc->target = 0;
	if (intra)
		rc->type = RC30_I;
	else if (rc->anchors && rc->from_i % rc->gop == 0)
		rc->type = RC30_ANCHOR;
	else
		rc->type = RC30_P;

	if (rc->mode == RC_FIXQP) {
		rc->qp = rc->type == RC30_I ? rc->qp_i : rc->qp_p;
	} else {
		if (rc->type == RC30_I) {
			start_i(rc);
		} else {
			if (rc->type == RC30_ANCHOR) {
				next_gop(rc);
				rc->qp = key_qp(rc) + rc->i_bias;
			} else if (rc->pos == 1) {
				start_first_p(rc);
			} else if (is_vbr(rc)) {
				rc->qp = rc->steady;
			} else {
				start_p(rc);
			}
			limit_step(rc);
		}
		rc->qp = to_range(rc, rc->qp);
	}
}

void rc30_frame_start(struct rc30 *rc, int intra, struct t30_h264_slice *s)
{
	rc30_choose_qp(rc, intra);
	fill_slice(rc, rc->qp, s);
}

/* After a picture */

int rc30_too_large(struct rc30 *rc, uint32_t bits, uint8_t *coded_qp)
{
	uint32_t max = rc->type == RC30_I ? rc->super_i : rc->super_p, want = max * 95 / 100;
	int step, qp;

	if (rc->pos == 1 && !rc->gops)
		return 0;	/* the count of tries stays, too */
	if (bits <= max || rc->tries >= rc->tries_max) {
		rc->tries = 0;
		return 0;
	}
	step = rc_qp_step(*coded_qp, bits, want);
	qp = *coded_qp + (step ? step : 1);
	rc->target = want;
	rc->tries++;
	*coded_qp = qp > 51 ? 51 : qp;
	return 1;
}

static void judge_scene(struct rc30 *rc, const struct rc30_stats *st)
{
	float residual = (float)(int)st->residual / (float)rc->mbs;
	float intra = (float)(rc->hevc ? st->intra : rc->mbs - st->mbs_a - st->mbs_b) / (float)rc->mbs;
	int run = clamp((int8_t)rc->gop, 25, 100);
	int8_t *count, *other;

	if (intra > 0.98) {
		rc->scene = RC30_NEW;
		rc->still_run = rc->motion_run = 0;
		return;
	}
	if (residual < 5) {
		rc->scene = rc->motion_run == run ? RC30_SETTLED : residual < 0.8f ? RC30_STILL : RC30_SLIGHT;
		count = &rc->still_run;
		other = &rc->motion_run;
	} else {
		rc->scene = rc->still_run == run ? RC30_JUMP : residual < 32 ? RC30_MOTION : RC30_STRONG;
		count = &rc->motion_run;
		other = &rc->still_run;
	}
	*other = 0;
	if (*count < run)
		++*count;
}

/* VBR: moves the QP a few times in a GOP, by the bits the GOP will have at this pace. */
static void move_steady(struct rc30 *rc, int bits, int used)
{
	static const int8_t move[2][6][6] = {	/* motion lasts, by bits, by QP */
		{ { 0 }, { -2, -2, -2, -2, -3, -3 }, { -1, -1, -2, -2, -3, -3 },
		  { 3, 2, 2, 2, 1, 1 }, { 3, 2, 2, 2, 1, 1 }, { 4, 4, 3, 3, 2, 2 } },
		{ { -1, -1, -1, -1, -1, -1 }, { -2, -2, -2, -2, -3, -3 }, { -1, -1, -2, -2, -3, -3 },
		  { 0 }, { 3, 2, 2, 2, 1, 1 }, { 4, 4, 3, 3, 2, 2 } },
	};
	int will = wadd(wadd(wmul(rc->p_left, rc->p_mean), bits), used);
	int max = rc->gop_max, lasts, level, band, sudden;
	int8_t qp = rc->steady;

	if (rc->rate_max / rc->fps_num < bits)
		rc->over_run++;
	else
		rc->over_run = 0;

	band = qp < 30 ? 0 : qp < 33 ? 1 : qp < 36 ? 2 : qp < 39 ? 3 : qp < 42 ? 4 : 5;
	lasts = rc->motion_run > SCENE_RUN;
	if (will < rc->gop_mid)
		level = 1;
	else if (will < rc->gop_min)
		level = 2;
	else if (will < max || will < wmul(max, 120) / 100)
		level = 0;
	else if (will < wmul(max, 150) / 100)
		level = 3;
	else
		level = will < rc->gop_over ? 4 : 5;

	sudden = rc->over_run == 6 || rc->still_run == 6;
	if (sudden && !level && !lasts)
		qp += rc->over_run == 6 ? 1 : -1;
	else if (sudden || rc->pos % rc->steady_part == 0)
		qp += move[lasts][level][band];
	rc->steady = to_range(rc, qp);
}

/* Mean of the last P pictures, the older the more; 0 for long GOPs, whose sizes are not kept. */
static void mean_of_p(struct rc30 *rc)
{
	float sum = 0, weight = 0;

	for (int i = 0; i < RC30_MEAN && rc->p_bits[i]; i++) {
		sum = (float)(sum * 0.95) + (float)rc->p_bits[i];
		weight = (float)(weight * 0.95) + 1.0f;
	}
	rc->p_mean = weight ? floor(sum / weight + 0.5) : 0;
}

static void account_vbr(struct rc30 *rc, int bits)
{
	if (rc->scene >= RC30_MOTION && rc->gop_bits < rc->gop_max) {
		rc->left = wsub(rc->gop_max, rc->gop_used);
		rc->gop_bits = rc->gop_max;
	}
	/* an anchor is charged like the I picture */
	if (rc->type == RC30_ANCHOR && bits < rc->last_i_bits)
		bits = rc->last_i_bits;
	/* in a GOP of 2 that goes on, one picture counts as left */
	if (rc->type == RC30_P && rc->pos == 2 && rc->p_left < 1)
		rc->p_left = 1;
	rc->left = wsub(rc->left, bits);
}

static void account_cbr(struct rc30 *rc, int bits)
{
	int over = wsub(bits, rc->avg);

	if (rc->type == RC30_I) {
		/* the I pictures to come will cost the same */
		rc->left = wsub(rc->time_bits, wmul(bits, rc->gops_left));
		rc->debt = wmul(over, rc->gops_left);
		if (rc->gops) {
			rc->left = wsub(rc->left, rc->gops_used);
			rc->debt = wadd(rc->debt, wsub(rc->gops_used, wmul(rc->gops, rc->gop_bits)));
		}
		return;
	}
	if (rc->type == RC30_ANCHOR)
		return;
	rc->debt = wadd(rc->debt, over);
	rc->left = wsub(rc->left, bits);
	if (rc->in_period == 2) {
		if (rc->p_left < 1)
			rc->p_left = 1;
		rc->debt_goal = rc->debt;
		rc->debt_step = rc->debt / rc->p_left;
	}
}

void rc30_account(struct rc30 *rc, const struct rc30_stats *st, uint8_t coded_qp)
{
	int bits = st->bits, used = rc->gop_used;

	rc->qp = coded_qp;
	rc->cost = st->cost;
	rc->plain = st->plain;
	rc->middle = st->middle;
	rc->rich = st->rich;
	if (++rc->frames == ~0u)
		rc->frames = 15;	/* not the first pictures again */
	rc->pos++;
	rc->from_i++;
	rc->in_period++;
	if (rc->type == RC30_P)
		rc->p_left--;
	rc->gop_used = wadd(rc->gop_used, bits);
	rc->time_used = wadd(rc->time_used, bits);
	if (rc->mode == RC_FIXQP)
		return;

	rc->last_qp = rc->qp;
	rc->prev_type = rc->type;
	if (rc->type == RC30_P)
		rc->p_qp_sum += rc->qp;
	if (rc->type == RC30_I) {
		rc->last_i_qp = rc->qp;
		rc->last_i_bits = bits;
		rc->prev_target = 0;
		rc->over_run = 0;
	} else {
		rc->prev_target = rc->target;
		if (rc->gop <= 100) {
			for (int i = (rc->gop < RC30_MEAN ? rc->gop : RC30_MEAN) - 1; i > 0; i--)
				rc->p_bits[i] = rc->p_bits[i - 1];
			rc->p_bits[0] = bits;
		}
		if (is_vbr(rc))
			move_steady(rc, bits, used);
	}
	if (is_vbr(rc)) {
		account_vbr(rc, bits);
		mean_of_p(rc);
	} else {
		account_cbr(rc, bits);
	}
	if (rc->type == RC30_P) {
		judge_scene(rc, st);
		if (rc->pos == 2 || is_vbr(rc))
			return;
		if (rc->hevc)
			lambda_update(rc, bits);
		else
			model_update(rc, bits);
	}
}

int rc30_frame_end(struct rc30 *rc, const struct rc30_stats *st, struct t30_h264_slice *s)
{
	if (rc30_too_large(rc, st->bits, &s->qp)) {
		fill_slice(rc, s->qp, s);
		return 1;
	}
	rc30_account(rc, st, s->qp);
	return 0;
}
