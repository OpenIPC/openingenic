/* SPDX-License-Identifier: MIT */
/*
 * Rate control of the Helix H.264 encoder: bits against QP, and the scene.
 *
 * The model is the published one of rate and Lagrange multiplier,
 *	lambda = alpha * bpp ^ beta,	QP = 4.2005 * ln(lambda) + 13.7122,
 * whose alpha and beta follow the pictures.
 */
#include <math.h>
#include <string.h>
#include "rc_priv.h"

#define QP_LN		4.2005
#define QP_OFFSET	13.7122
#define E		2.718282

/* The QP for the target of this picture. */
int rc_model_qp(struct rc *rc)
{
	rc->lambda = pow((float)rc->target / (float)rc->pixels, rc->beta) * rc->alpha;
	return log(rc->lambda) * QP_LN + QP_OFFSET + 0.5;
}

void rc_model_update(struct rc *rc, int bits)
{
	static const struct { double bpp; float beta, alpha; } speed[] = {
		{ 0.03, 0.0025f, 0.005f }, { 0.08, 0.0125f, 0.025f }, { 0.2, 0.025f, 0.05f },
		{ 0.5, 0.05f, 0.1f }, { INFINITY, 0.1f, 0.2f },
	};
	double alpha = rc->alpha, beta = rc->beta, bpp, err;
	int i = 0;

	if (rc->frames == 2) {
		rc->lambda = pow(E, (rc->last_qp - QP_OFFSET) / QP_LN);
		alpha = 3.2003f;
		beta = -1.367f;
	}
	bpp = (float)bits / (float)rc->pixels;
	if (bpp > 0.0001) {
		while (bpp >= speed[i].bpp)
			i++;
		err = log(rc->lambda) - log((float)(pow(bpp, beta) * alpha));
		rc->alpha = err * speed[i].alpha * alpha + alpha;
		rc->beta = err * speed[i].beta * log(bpp) + beta;
	} else {
		rc->alpha = alpha * 0.96;
		rc->beta = beta * 0.98;
	}
	rc->alpha = rc->alpha < 0.05f ? 0.05f : rc->alpha > 200.0f ? 200.0f : rc->alpha;
	rc->beta = rc->beta < -3.0f ? -3.0f : rc->beta > -0.1f ? -0.1f : rc->beta;
}

/* The original counts back in 8 bits: a jump 129 to 261 pictures ago is lately, too. */
static int jumped_lately(const struct rc *rc)
{
	for (int i = rc->pos - 1, back = 0; i >= 0; i--, back++)
		if ((int8_t)back < RC_WINDOW && i < rc->gop && rc->scenes[i] == RC_JUMP)	/* the original also looks behind its table */
			return 1;
	return 0;
}

static void count_run(struct rc *rc, int scene)
{
	int8_t *run;

	if (scene == RC_SETTLED || scene == RC_MOTION || scene == RC_STRONG) {
		rc->still_run = 0;
		run = &rc->motion_run;
	} else {
		rc->motion_run = 0;
		run = &rc->still_run;
	}
	if (*run < RC_RUN_MAX)
		++*run;
}

/* The scene of the coming picture, from the noise filter. */
void rc_judge_motion(struct rc *rc, const struct rc_motion *m)
{
	int n, x, y, w, h, block, little = 0, moving = 0, before = rc->motion_scene, scene;

	if (!m || !m->map) {
		rc->by_motion = 0;	/* until the next rc_setup() */
		return;
	}
	block = m->block ? m->block : 1;
	w = (m->width + block - 1) / block;
	h = (m->height + block - 1) / block;
	n = w * h;
	for (y = 0; y < h; y++) {
		const uint16_t *line = (const uint16_t *)((const uint8_t *)m->map + y * m->stride);

		for (x = 0; x < w; x++) {
			moving += (line[x] & 15) != 0;
			little += (line[x] & 15) == 1;
		}
	}

	if (moving > n * 3 / 4) {
		if (little > n / 3 || before >= RC_MOTION)
			scene = RC_SETTLED;
		else
			scene = moving > n * 7 / 8 ? RC_STILL : RC_SLIGHT;
		if (!jumped_lately(rc) && wmul(rc->avg, 5) < rc->last_p_bits)
			scene = RC_JUMP;
	} else if (jumped_lately(rc)) {
		scene = RC_MOTION;
	} else if (before > RC_STILL) {
		scene = wmul(rc->avg, 5) < rc->last_p_bits ? RC_JUMP : RC_MOTION;
	} else {
		scene = RC_JUMP;
	}
	rc->motion_scene = scene;
	count_run(rc, scene);
	if (rc->pos < rc->gop)
		rc->scenes[rc->pos] = scene;
	rc->prev_scene = rc->scene;
	rc->scene = scene;
}

/* The scene of the last picture, from the residual per macroblock. */
void rc_judge_residual(struct rc *rc)
{
	static const float level_tab[3][4] = {
		{ 0.8f, 5, 32, 80 }, { 1.2f, 7, 48, 100 }, { 2, 10, 64, 120 },
	};
	const float *tab = level_tab[rc->rate_class];
	float residual = (float)(rc->residual >> 2) / (float)rc->mbs;
	int coded_pct = (int8_t)(rc->coded * 100 / rc->mbs);
	int before = rc->prev_scene, level = 0, settled, jump, scene;

	while (level < 4 && residual >= tab[level])
		level++;

	settled = before != RC_SETTLED && rc->motion_run == RC_RUN_MAX;
	if (before == RC_JUMP)
		jump = 0;
	else if (rc->still_run == RC_RUN_MAX)
		jump = 1;
	else
		jump = !jumped_lately(rc) && wmul(rc->avg, 5) < rc->last_p_bits;

	switch (level) {
	case 0:
		scene = settled ? RC_SETTLED : RC_STILL;
		break;
	case 1:
		scene = settled ? RC_SETTLED : RC_SLIGHT;
		break;
	case 2:
		scene = jump ? RC_JUMP : RC_MOTION;
		break;
	case 3:
		scene = jump || (rc->last_qp < 37 && coded_pct > 5 &&
				 (before < RC_JUMP || before == RC_MOTION)) ? RC_JUMP : RC_STRONG;
		break;
	default:
		scene = RC_STILL;	/* so the original */
	}
	rc->scene = scene;
	count_run(rc, scene);
	/* longer GOPs than set: the original writes behind its table */
	if (rc->pos >= 1 && rc->pos <= rc->gop)
		rc->scenes[rc->pos - 1] = scene;
}
