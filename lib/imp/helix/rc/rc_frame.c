/* SPDX-License-Identifier: MIT */
/* Rate control of the Helix H.264 encoder: before a picture. */
#include <math.h>
#include <string.h>
#include "rc_priv.h"

/* VBR: the smaller the QP of the last GOP, the less of the free rate it gets. */
static int vbr_gop_bits(const struct rc *rc)
{
	static const uint8_t qp_tab[3][10] = {
		{ 32, 35, 38, 42, 44, 46, 48, 50, 50, 50 },
		{ 26, 29, 32, 35, 38, 42, 45, 47, 49, 49 },
		{ 20, 23, 26, 29, 32, 35, 38, 42, 45, 47 },
	};
	int moving = rc->scene > RC_JUMP, qp = rc->p_qp, step = 0;
	const uint8_t *tab = qp_tab[moving ? clamp(rc->rate_class + 1, 0, 2) : rc->rate_class];

	while (step < 10 && qp >= tab[step])
		step++;
	step += 4;
	if (qp > 36) {
		if (moving)
			step = 9;
		else
			step += qp < 42 ? 1 : qp < 46 ? 2 : 3;
	}
	return wadd(wmul(wsub(rc->gop_max, rc->gop_min), clamp(step, 0, 9)) / 10, rc->gop_min);
}

/* I picture against the P pictures of the GOP that ends. */
static void share_of_i(struct rc *rc)
{
	int i_bits = rc->last_i_bits, n = rc->gop - 1, spent, planned;
	float r;

	if (rc->pos != rc->gop) {
		rc->i_share = 0.0001f;
		return;
	}
	spent = (rc->gop_used - i_bits) / n;
	if (spent < 1)
		spent = 1;
	planned = (rc->gop_bits - i_bits) / n;
	if (planned < 1)
		planned = 1;
	if (planned == 1)
		planned = spent;
	if (rc->p_qp < 1)
		rc->p_qp = 1;
	if (rc->last_i_qp < 1)
		rc->last_i_qp = 1;
	rc->ip_ratio = wmul(i_bits, 10) / planned;
	r = (float)rc->ip_ratio / 10.0f * (float)rc->last_i_qp / (float)rc->p_qp;
	rc->i_share = (float)rc->gop * r / ((float)n + r);
}

static void end_gop(struct rc *rc)
{
	rc->gops_used = wadd(rc->gops_used, rc->gop_used);
	if (rc->pos < rc->gop >> 1) {
		rc->gops_left = 0;	/* cut short */
	} else {
		rc->gops++;
		rc->gops_left--;
	}
	if (rc->gop > 1) {
		if (rc->prev_type == RC_PIC_P) {
			if (rc->p_qp_weight < 0.1f)
				rc->p_qp_weight = 0.1f;
			rc->p_qp = (int)(rc->p_qp_sum / rc->p_qp_weight);
		} else {
			rc->p_qp = rc->last_qp + 2;
		}
		share_of_i(rc);
	}
	if (rc->mode == RC_CBR) {
		if (!rc->gops_left) {
			rc->gops_left = rc->stat_sec / rc->gop_sec;
			rc->gops_used = 0;
			rc->time_used = 0;
			rc->gops = 0;
			rc->debt = rc->slack;
			rc->p_left = rc->time_frames - rc->gops_left;
		}
		rc->avg = wsub(rc->time_bits, rc->time_used) / (rc->gops_left * rc->gop);
	} else {
		rc->gops_left = rc->stat_sec / rc->gop_sec;
		rc->gops_used = 0;
		rc->time_used = 0;
		rc->gops = 0;
		rc->p_left = rc->gop - 1;
		rc->gop_bits = vbr_gop_bits(rc);
		rc->slack = wmul(rc->gop_bits, 10) / 100;
		rc->avg = rc->gop_bits / rc->gop;
		rc->left = rc->gop_bits;
		rc->debt = rc->slack;
	}
	rc->pos = 0;
	rc->gop_used = 0;
	rc->p_qp_sum = 0;
	rc->p_qp_weight = 0;
}

/* QP of an I picture or anchor from the mean of the P pictures before. */
static int8_t key_qp(const struct rc *rc)
{
	static const int8_t up[] = { 2, 3, 4, 5, 6 }, down[] = { -1, -2, -2, -2, -3, -4, -5, -6 };
	int sec = rc->gop * rc->fps_den / rc->fps_num;
	int step = clamp(rc->p_qp - rc->last_key_qp, -8, 8);

	/* follow large steps and every step down slowly */
	if (step > 3)
		return rc->last_key_qp + up[step - 4];
	if (step < 0)
		return rc->last_key_qp + down[-step - 1];
	return rc->p_qp - 1 - (sec > 2 ? 2 : sec);
}

static void start_i(struct rc *rc)
{
	rc->from_anchor = 0;
	if (!rc->frames) {
		int qp = rc->qp_first;

		if (qp < 0)
			qp = 26 + rc_qp_step(26, 1000, rc->rate)
				+ rc_qp_step(26, 25, rc->fps_num / rc->fps_den)
				+ rc_qp_step(26, 1280 * 720, rc->pixels);
		rc->qp = qp;
		return;
	}
	if (rc->gop != 1)
		end_gop(rc);
	if (rc->prev_type == RC_PIC_I) {
		rc->qp = rc->last_i_qp;
		rc->target = rc->last_i_bits;
		return;
	}
	rc->qp = key_qp(rc);
	if (rc->p_qp >= rc->last_key_qp && rc->p_qp <= rc->last_key_qp + 3 && rc->ip_ratio > 100)
		rc->qp++;
	rc->qp += rc->i_bias;
	rc->target = clamp((int)floor((float)rc->avg * rc->i_share), rc->i_min, rc->i_max);
}

/* First P picture of a GOP: no statistics of its own yet. */
static void start_first_p(struct rc *rc)
{
	static const int8_t delta[] = { 2, 3, 2, 2, 1, 0 };
	int qp;

	if (rc->frames == 1)
		rc->qp = rc->last_qp + RC_IP_DELTA;
	else
		rc->qp = rc->last_qp + delta[rc->scene] - rc->i_bias;
	if (rc->p_left < 1)
		return;
	rc->target = rc->left / rc->p_left;
	if (rc->target > 0 && rc->scene < RC_SETTLED) {
		qp = rc->qp;
		rc->qp = clamp((int8_t)rc_model_qp(rc), qp - 3, qp + 3);
	}
}

/* Bits for a P picture: an equal part of what is left, and paying off the debt. */
static void p_target(struct rc *rc)
{
	int goal = wsub(rc->debt_goal, rc->debt_step), part, v;

	rc->debt_goal = goal;
	if (rc->p_left < 1)
		rc->p_left = 1;
	part = rc->left / rc->p_left;
	if (part < 0)
		part = 0;
	v = wsub(rc->avg, wmul(wsub(rc->debt, goal), 50) / 100);
	if (v < 0) {
		rc->debt_step = wsub(rc->debt, rc->slack) / rc->p_left;
		rc->debt_goal = wsub(rc->debt, rc->debt_step);
		v = rc->avg - wmul(rc->debt_step, 50) / 100;
		if (v < 0)
			v = 0;
	}
	rc->target = wadd(part, v) >> 1;
	if (rc->target < 0)
		rc->target = 0;
}

static void start_p(struct rc *rc)
{
	p_target(rc);
	if (rc->time_used < rc->time_limit && rc->target)
		rc->qp = rc_model_qp(rc);
	else
		rc->qp = rc->last_qp + rc->p_step;
	if (rc->last_p_bits < 1)
		rc->last_p_bits = 1;
	rc->p_ratio = wmul(rc->target, 100) / rc->last_p_bits;
	if (!rc->target)
		return;
	/* the model may not go against the last picture */
	if (rc->p_ratio > rc->ratio_high && rc->qp >= rc->last_p_qp)
		rc->qp = rc->last_p_qp - 1;
	else if (rc->p_ratio < rc->ratio_low && rc->qp <= rc->last_p_qp)
		rc->qp = rc->last_p_qp + 1;
}

/*
 * For RC_WINDOW pictures after a change of the scene, the QP may move further
 * up and not down when motion begins, and only a little down when it ends.
 * Without a change in this GOP the one of the GOP before counts.
 */
static void scene_window(struct rc *rc, int8_t *lo, int8_t *hi)
{
	static const int8_t room[] = { 6, 5, 4, 4, 3, 3 };
	int8_t jump[2] = { -1, -1 }, settled[2] = { -1, -1 };	/* this GOP, the one before; 8 bits also in long GOPs */
	int old, last, i, up, missing;

	/* on T23 the original's counter has 8 bits, too: endless from a GOP of 128 on */
	for (i = 0; i < rc->gop; i++) {
		old = i > rc->pos;
		if (rc->scenes[i] == RC_JUMP)
			jump[old] = i;
		else if (rc->scenes[i] == RC_SETTLED)
			settled[old] = i;
	}
	old = jump[0] == settled[0];
	if (jump[old] == settled[old])
		return;
	last = jump[old] > settled[old] ? jump[old] : settled[old];
	if (rc->pos > last + RC_WINDOW - (old ? rc->gop : 0))
		return;

	if (jump[old] < settled[old]) {
		if (rc->scene > (rc->by_motion ? RC_SETTLED : RC_STILL))
			return;
		if (*lo < rc->last_qp - 2)
			*lo = rc->last_qp - 2;
		return;
	}
	if (rc->scene < (rc->by_motion ? RC_JUMP : RC_MOTION))
		return;
	missing = (int8_t)(rc->ratio_low - rc->p_ratio);
	if (rc->p_ratio >= rc->ratio_low && !(rc->by_motion && rc->scene == RC_JUMP))
		return;
	up = rc->last_qp + room[rc->qp_level];
	if (up < *hi)
		up = *hi;
	if (rc->prev_scene <= RC_MOTION)
		rc->qp = missing <= (rc->prev_scene < RC_MOTION ? 20 : 50) ? up / 2 + rc->last_p_qp : up;
	*hi = up;
	if (*lo < rc->last_qp)
		*lo = rc->last_qp;
}

static void limit_step(struct rc *rc)
{
	int step = rc->prev_type == RC_PIC_I ? rc->i_step : rc->prev_type == RC_PIC_ANCHOR ? 0 : rc->p_step;
	int8_t lo = rc->last_qp - step, hi = rc->last_qp + step;

	scene_window(rc, &lo, &hi);
	rc->qp = clamp(rc->qp, lo, hi);
}

void rc_frame_start(struct rc *rc, const struct rc_frame *f, struct h264_slice *s)
{
	rc->target = 0;
	if (f->intra)
		rc->type = RC_PIC_I;
	else if (rc->mode == RC_SMART && rc->from_anchor % rc->gop == 0)
		rc->type = RC_PIC_ANCHOR;
	else
		rc->type = RC_PIC_P;

	if (rc->mode == RC_FIXQP) {
		rc->qp = rc->type == RC_PIC_I ? rc->qp_i : rc->qp_p;
	} else {
		if (rc->frames && rc->by_motion)
			rc_judge_motion(rc, f->motion);
		if (rc->type == RC_PIC_I) {
			start_i(rc);
			if (rc->qp < rc->qp_min_i)
				rc->qp = rc->qp_min_i;
		} else {
			if (rc->type == RC_PIC_ANCHOR) {
				if (rc->gop != 1 && rc->frames)
					end_gop(rc);
				rc->qp = key_qp(rc) + rc->i_bias;
			} else if (rc->pos == 1) {
				start_first_p(rc);
			} else {
				start_p(rc);
			}
			limit_step(rc);
		}
		rc->qp = rc->qp < rc->qp_min ? rc->qp_min : rc->qp > rc->qp_max ? rc->qp_max : rc->qp;
	}

	/* where the unit finds and leaves its tables */
	s->buf.mb_qp_v = (uint32_t *)(f->work + RC_WORK_MB_QP);
	s->buf.row_in_v = (uint32_t *)(f->work + RC_WORK_ROW_IN);
	s->buf.motion_v = (uint32_t *)(f->work + RC_WORK_MOTION);
	s->buf.still_v = (uint32_t *)(f->work + RC_WORK_STILL);
	rc->motion_in = rc->motion_out;
	rc_fill_slice(rc, s);
}

static int too_large(struct rc *rc, uint32_t bits, int *want)
{
	uint32_t max = rc->type == RC_PIC_I ? rc->super_i : rc->super_p;

	if (rc->mode == RC_FIXQP || (rc->super_i_only && rc->type != RC_PIC_I))
		return 0;
	if (!rc->frames) {
		uint32_t first = rc->rate <= 1000 << 10 ? 1400 << 10 : (uint32_t)(rc->rate * 1.4);

		max = !IS_T21 && rc->super_i < first ? rc->super_i : first;
	}
	*want = max * 95 / 100;
	if (bits > max && rc->tries < rc->tries_max)
		return 1;
	rc->tries = 0;	/* not for a P picture above: there the count of the I picture stays */
	return 0;
}

/* Bits per P picture -> how far the next may be from it, and how much room the QP gets. */
static void set_ratio_limits(struct rc *rc, uint32_t bits)
{
	static const struct { uint32_t bits; uint8_t pct; } tab[] = {
		{ 10000, 50 }, { 20000, 40 }, { 30000, 30 }, { 40000, 25 },
		{ 60000, 20 }, { 80000, 18 }, { 100000, 12 }, { 120000, 8 },
	};
	int i = 0;

	while (i < 8 && bits >= tab[i].bits)
		i++;
	rc->ratio_high = 100 + (i < 8 ? tab[i].pct : 0);
	rc->ratio_low = 100 - (i < 8 ? tab[i].pct : 0);
	rc->qp_level = rc->qp < 25 ? 0 : rc->qp < 28 ? 1 : rc->qp < 33 ? 2 : rc->qp < 37 ? 3 : rc->qp < 42 ? 4 : 5;
}

static void account(struct rc *rc, int bits)
{
	rc->gop_used = wadd(rc->gop_used, bits);
	rc->time_used = wadd(rc->time_used, bits);
	if (rc->mode == RC_CBR && rc->type == RC_PIC_I) {
		/* the I pictures to come will cost the same */
		rc->left = wsub(rc->time_bits, wmul(bits, rc->gops_left));
		rc->debt = wmul(rc->slack - rc->avg + bits, rc->gops_left);
		if (rc->gops) {
			rc->left = wsub(rc->left, rc->gops_used);
			rc->debt = wadd(rc->debt, wsub(rc->gops_used, wmul(rc->gops, rc->gop_bits)));
		}
		return;
	}
	/* an anchor is charged like the I picture */
	if (rc->mode != RC_CBR && rc->type == RC_PIC_ANCHOR && (uint32_t)bits < (uint32_t)rc->last_i_bits)
		bits = rc->last_i_bits;
	rc->debt = wadd(rc->debt, bits - rc->avg);
	rc->left = wsub(rc->left, bits);
	if (rc->type == RC_PIC_P && rc->pos == 2) {
		if (rc->p_left < 1)
			rc->p_left = 1;
		rc->debt_goal = rc->debt;
		rc->debt_step = wsub(rc->debt, rc->slack) / rc->p_left;
	}
}

int rc_frame_end(struct rc *rc, const struct rc_stats *st, struct h264_slice *s)
{
	int step, want;

	rc->motion_out = s->buf.motion_v;
	if (too_large(rc, st->bits, &want)) {
		step = rc_qp_step(rc->qp, st->bits, want);
		rc->qp = clamp(rc->qp + (step > 0 ? step : 1), 0, 51);
		rc->target = want;
		rc_fill_slice(rc, s);
		rc->tries++;
		return 1;
	}

	rc->ac_luma = st->ac_luma;
	rc->ac_chroma = st->ac_chroma;
	rc->ac_count = st->ac_count;
	rc->residual = st->residual;
	rc->coded = st->coded;
	memcpy(rc->texture, st->texture, sizeof rc->texture);

	if (++rc->frames == ~0u)
		rc->frames = 15;	/* not the first pictures again */
	rc->pos++;
	rc->from_anchor++;
	if (rc->type == RC_PIC_P)
		rc->p_left--;
	if (rc->mode == RC_FIXQP)
		return 0;

	if (rc->type == RC_PIC_P) {
		rc->p_qp_sum = (float)(rc->p_qp_sum * 0.95) + rc->qp;
		rc->p_qp_weight = (float)(rc->p_qp_weight * 0.95) + 1.0f;
		set_ratio_limits(rc, st->bits);
		rc->last_p_qp = rc->qp;
		rc->last_p_bits = st->bits;
	} else {
		rc->last_key_qp = rc->qp;
		if (rc->type == RC_PIC_I) {
			rc->last_i_qp = rc->qp;
			rc->last_i_bits = st->bits;
		} else {
			rc->last_p_qp = rc->qp;
			rc->last_p_bits = st->bits;
		}
	}
	rc->last_qp = rc->qp;
	rc->prev_scene = rc->scene;
	rc->prev_type = rc->type;
	account(rc, st->bits);

	if (rc->type == RC_PIC_P) {
		if (!rc->by_motion)
			rc_judge_residual(rc);
		if (rc->pos != 2)
			rc_model_update(rc, st->bits);
	}
	return 0;
}
