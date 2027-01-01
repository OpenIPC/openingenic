/* SPDX-License-Identifier: MIT */
/* Rate control of the Helix H.264 encoder: settings. */
#include <stdlib.h>
#include <string.h>
#include "rc_priv.h"

static uint32_t limit(uint32_t v, uint32_t lo, uint32_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static void set_budget(struct rc *rc)
{
	static const int8_t quality_share[] = { 90, 80, 70, 60, 50, 40, 30, 20, 10 };
	int slack_pct = rc->mode == RC_CBR ? 100 : 10;
	int gop_bits = wmul(rc->gop_sec, rc->rate);

	rc->time_frames = wmul(rc->stat_sec, rc->fps_num) / rc->fps_den;
	rc->slack = wmul(gop_bits, slack_pct) / 100;
	rc->debt = rc->slack;
	rc->gop_bits = gop_bits;
	rc->gops_left = rc->stat_sec / rc->gop_sec;
	rc->p_left = rc->gop - 1;
	if (rc->mode == RC_CBR) {
		int p = rc->gop - 1;

		rc->rate_max = wmul(slack_pct + 100, rc->rate) / 100;
		rc->time_limit = wmul(rc->rate_max, rc->stat_sec);
		rc->time_bits = wmul(rc->stat_sec, rc->rate);
		rc->p_left = p * rc->gops_left;
		/* an I picture takes the bits of 1 to 100 P pictures */
		rc->i_max = wmul(100, gop_bits) / (p + 100);
		rc->i_min = gop_bits / (p + 1);
		rc->avg = rc->time_bits / (rc->gop * rc->gops_left);
	} else {
		rc->time_limit = wmul(rc->stat_sec, rc->rate);
		rc->gop_max = wmul(rc->rate_max, rc->gop_sec);
		rc->gop_min = wmul(wmul(quality_share[rc->quality], rc->rate_max) / 100, rc->gop_sec);
		rc->avg = gop_bits / rc->gop;
	}
}

int rc_setup(struct rc *rc, const struct rc_cfg *cfg)
{
	unsigned len = (limit(cfg->gop, 1, 0xffff) + 1) & ~1u;
	uint32_t kbit = limit(cfg->kbit, 2, 120400), max_bits;
	int8_t *scenes = rc->scenes;
	const uint32_t *motion = rc->motion_out;
	uint8_t old_min_i = rc->mode == RC_CBR ? 3 : rc->mode == RC_FIXQP ? rc->old_min_i : 10;

	if (!scenes || rc->scenes_len < len) {
		/* the original ends the program without memory */
		scenes = realloc(rc->scenes, len);
		if (!scenes)
			return -1;
	} else {
		len = rc->scenes_len;
	}
	memset(rc, 0, sizeof *rc);
	memset(scenes, 0, len);
	rc->motion_out = motion;
	rc->old_min_i = old_min_i;
	rc->scenes = scenes;
	rc->scenes_len = len;

	rc->mode = cfg->mode;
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
	rc->super_i_only = cfg->super_i_only;

	if (cfg->mode == RC_FIXQP) {
		rc->qp_i = limit((uint8_t)(cfg->qp - 3), 0, 51);
		rc->qp_p = limit(cfg->qp, 0, 51);
		return 0;
	}

	rc->stat_sec = limit(cfg->stat_time, 1, 60);
	rc->qp_max = limit(cfg->qp_max, 0, 51);
	rc->qp_min = limit(cfg->qp_min, 0, 51);
	/* VBR and smart mode never set this limit: the one of the mode before stays */
	rc->qp_min_i = cfg->mode == RC_CBR ? rc->qp_min : old_min_i;
	if (rc->qp_min_i > rc->qp_max)
		rc->qp_min_i = rc->qp_max;
	if (cfg->mode != RC_CBR && rc->qp_min_i < rc->qp_min)
		rc->qp_min_i = rc->qp_min;
	rc->qp_first = clamp(cfg->qp_first, -1, 51);
	rc->i_bias = clamp(cfg->i_bias, -10, 10);
	rc->i_step = limit(cfg->i_step, 0, 30);
	rc->p_step = cfg->p_step;
	rc->tries_max = cfg->fps_den ? limit((uint8_t)(cfg->fps_num / cfg->fps_den >> 1), 0, 3) : 0;
	if (cfg->mode == RC_CBR) {
		rc->rate = kbit << 10;
	} else {
		rc->rate_max = kbit << 10;
		rc->rate = limit(cfg->change_pos, 50, 100) * kbit * 1024 / 100;
		rc->quality = limit(cfg->quality, 1, 8);
	}
	rc->by_motion = 1;
	rc->motion_scene = -1;
	rc->alpha = 3.2003f;
	rc->beta = -1.367f;

	rc->rate_class = rc_rate_class(rc->pixels, rc->fps_num, rc->fps_den, rc->rate);
	rc->gop_sec = rc->fps_den * rc->gop / rc->fps_num;
	if (rc->gop_sec < 1)
		rc->gop_sec = 1;
	if (cfg->mode == RC_CBR)	/* whole GOPs */
		rc->stat_sec = (rc->stat_sec + rc->gop_sec - 1) / rc->gop_sec * rc->gop_sec;
	else
		rc->stat_sec = rc->gop_sec;
	set_budget(rc);
	return 0;
}

void rc_free(struct rc *rc)
{
	free(rc->scenes);
	rc->scenes = NULL;
	rc->scenes_len = 0;
}
