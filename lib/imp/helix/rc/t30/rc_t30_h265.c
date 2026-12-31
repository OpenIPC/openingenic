/* SPDX-License-Identifier: MIT */
/*
 * Rate control of the Helix H.265 encoder of the T30: settings, statistics and the
 * parameters of the unit.  What chooses the QP is in rc_t30.c.
 */
#include <string.h>
#include "../rc_common.h"
#include "rc_t30_priv.h"
#include "vpu_rc_t30_h265.h"

#define CTU_OF(mbs)	(((mbs) + 3) >> 2)

static uint32_t at_most(uint32_t v, uint32_t max)
{
	return v < max ? v : max;
}

/* Settings */

static uint32_t limit_kbit(int kbit, int mbs, int width, uint32_t num, uint32_t den)
{
	int max = width <= 800 ? mbs / 2 : mbs * 3 / 10;	/* of a picture */
	int64_t low = num / den, high = (int64_t)max * num / den;

	return kbit < low ? low : kbit > high ? high : kbit;
}

void rc30_h265_setup(struct rc30 *rc, struct rc_cfg *cfg)
{
	int8_t vbr_first_delta = rc->vbr_first_delta;
	struct rc_cfg c;

	if (!cfg->fps_num)
		cfg->fps_num = 25000;
	if (!cfg->fps_den)
		cfg->fps_den = 1000;
	cfg->qp = at_most(cfg->qp, 51);
	cfg->qp_max = at_most(cfg->qp_max, 51);
	cfg->qp_min = at_most(cfg->qp_min, cfg->qp_max);
	cfg->i_step = at_most(cfg->i_step, 30);
	cfg->p_step = at_most(cfg->p_step, 15);
	cfg->i_bias = clamp(cfg->i_bias, -10, 10);
	cfg->quality = at_most(cfg->quality, 7);
	c = *cfg;
	c.width = (cfg->width + 15) & ~15;
	c.height = (cfg->height + 7) & ~7;
	c.kbit = cfg->kbit = limit_kbit(cfg->kbit, (c.width >> 4) * ((c.height + 15) >> 4), c.width, c.fps_num, c.fps_den);
	c.qp_first = 40;
	c.super_i = c.width * c.height * 4 / 5;
	c.super_p = c.super_i / 2;
	rc30_setup(rc, &c);

	rc->hevc = 1;
	rc->anchors = cfg->i_gops > 1;
	rc->qp_min_i = rc->qp_min;
	/* The original sets this for CBR only, in a place where its largest QP is left for VBR. */
	if (c.mode == RC_CBR)
		vbr_first_delta = c.qp_max < 30 ? c.qp_max : 30;
	rc->vbr_first_delta = vbr_first_delta;
	rc->first_delta = c.mode == RC_CBR ? 2 : vbr_first_delta;
	rc->gop_step = 0;
	rc->over_i = 10;
	rc->steady_part = rc->gop / 2 < 1 ? 1 : rc->gop / 2;
	rc->tries_max = c.mode == RC_FIXQP ? 0 : 2;
	rc->lambda.a = 3.2003f;
	rc->lambda.b = -1.367f;
}

/* The unit's parameters */

/* QP offsets by the texture of a block, from the shares of plain, middle and rich ones in the last picture. */
static void texture_offsets(int8_t *offset, int size, int qp, int blocks, uint32_t n_plain, uint32_t n_middle, uint32_t n_rich)
{
	/* by tens of plain blocks from 12 % on, then: more middle ones than the limit, more rich ones, neither */
	static const int8_t tab[8][3][7] = {
		{ { -6, -4, -2, 0, 1, 1, 1 }, { -6, -4, -2, 0, 0, 1, 2 }, { -6, -4, -2, 0, 1, 1, 1 } },
		{ { -5, -3, -1, 0, 2, 2, 2 }, { -5, -3, -1, 0, 1, 2, 2 }, { -5, -3, -1, 0, 1, 2, 3 } },
		{ { -5, -3, -1, 0, 1, 2, 3 }, { -5, -3, -1, 0, 1, 2, 3 }, { -5, -3, -1, 0, 1, 2, 3 } },
		{ { -5, -3, -1, 1, 2, 3, 4 }, { -5, -3, -1, 1, 2, 3, 4 }, { -5, -3, -1, 1, 2, 3, 4 } },
		{ { -6, -4, -1, 1, 2, 3, 5 }, { -6, -4, -1, 1, 2, 3, 5 }, { -6, -4, -1, 1, 2, 4, 5 } },
		{ { -6, -4, -1, 1, 3, 4, 6 }, { -6, -4, -1, 1, 2, 4, 7 }, { -6, -4, -1, 1, 2, 4, 7 } },
		{ { -6, -4, -2, 1, 3, 5, 7 }, { -6, -4, -2, 1, 3, 5, 7 }, { -6, -4, -2, 1, 3, 5, 7 } },
		{ { -6, -4, -2, 1, 3, 6, 8 }, { -6, -4, -2, 1, 3, 6, 8 }, { -6, -4, -2, 1, 3, 6, 8 } },
	};
	static const uint8_t limit[8] = { 60, 50, 40, 30, 25, 20, 100, 100 };
	float plain = (float)n_plain * 100.0f / (float)blocks;
	float middle = (float)n_middle * 100.0f / (float)blocks;
	float rich = (float)n_rich * 100.0f / (float)blocks;
	int band = 0, which;

	memset(offset, 0, 7);
	if (!(plain >= 12 && plain < 92) || qp < 25)
		return;
	while (band < 7 && plain >= 22 + 10 * band)
		band++;
	which = middle > limit[band] ? 0 : rich > limit[band] ? 1 : 2;
	memcpy(offset, tab[band][which], 7);
	/* three entries are lower by one for blocks of 32x32 */
	if (size == 32 && ((band == 3 && which) || (band == 4 && which == 1)))
		offset[4]--;
	if (size == 32 && band == 7)
		offset[5]--;
}

static int has_map(const struct rc30 *rc)
{
	return rc->type != RC30_I && rc->mode != RC_FIXQP && rc->width <= 1920 && rc->height <= 1088;
}

static void fill_texture(const struct rc30 *rc, struct h265_slice *s)
{
	static const uint16_t crp_thr[7][2] = {
		{ 300, 1200 }, { 600, 2400 }, { 1000, 4000 }, { 1500, 6000 }, { 2500, 10000 }, { 5000, 20000 }, { 10000, 40000 },
	};
	int w = rc->width, h = rc->height;
	int blocks16 = ((w + 15) >> 4) * ((h + 15) >> 4), blocks32 = ((w + 31) >> 5) * ((h + 31) >> 5);

	s->qp_max = s->qp > 38 ? 51 : s->qp + 13;
	s->qp_min = s->qp == 12 ? 1 : s->qp < 12 ? 51 : s->qp - 12;	/* 51: so the original */
	s->crp_sizes = rc->mode == RC_FIXQP ? 0 : has_map(rc) ? 0x32 : 0x30;
	s->crp_r6 = 1;
	if (!rc->frames || rc->mode == RC_FIXQP) {
		memset(s->crp_qp16, 0, sizeof s->crp_qp16);
		memset(s->crp_qp32, 0, sizeof s->crp_qp32);
		memset(s->area_qp16, 0, sizeof s->area_qp16);
		memset(s->area_qp32, 0, sizeof s->area_qp32);
	}
	if (!rc->frames)
		return;
	s->crp_r7 = 0;
	memcpy(s->area_thr0, (uint16_t[]){ 150, 300, 400 }, sizeof s->area_thr0);
	memcpy(s->area_thr1, (uint16_t[]){ 1000, 2000, 4000 }, sizeof s->area_thr1);
	memcpy(s->area_thr2, (uint16_t[]){ 600, 1200, 1600, 4000, 8000, 16000 }, sizeof s->area_thr2);
	if (rc->mode == RC_FIXQP) {
		memcpy(s->crp_thr, crp_thr, sizeof s->crp_thr);
		memset(s->crp_level, 0, sizeof s->crp_level);
		return;
	}
	texture_offsets(s->area_qp16, 16, rc->qp, blocks16, rc->plain, rc->middle, rc->rich);
	texture_offsets(s->area_qp32, 32, rc->qp, blocks32, rc->plain32, rc->middle32, rc->rich32);
}

/*
 * The same QP offset, 0, for each macroblock of the CTUs: a byte with the value, then
 * one for every 128 that repeat it, from the top of each word.
 */
static void fill_map(const struct rc30 *rc, struct rc30_h265_unit *u)
{
	int left = CTU_OF(rc->mb_w) * CTU_OF(rc->mb_h) * 16 - 1, n;

	u->s.crp_en = has_map(rc);
	u->s.map = u->map;
	u->s.map_words = 0;
	if (!u->s.crp_en)
		return;
	memset(u->map, 0, sizeof u->map);
	u->map[0] = 0xc0u << 24;
	for (n = 1; left > 0; n++, left -= 128)
		u->map[n / 4] |= (left > 128 ? 127u : left - 1u) << (24 - n % 4 * 8);
	u->s.map_words = (n + 3) / 4;
}

/* Bits by row of CTUs */
static void fill_rows(const struct rc30 *rc, struct rc30_h265_unit *u)
{
	static const float factor[2][4] = { { 1.5f, 2.5f, 3.5f, 4 }, { 1, 2, 3, 3.5f } };
	int on = rc->type != RC30_I && rc->mode != RC_FIXQP;
	int rows = CTU_OF(rc->mb_h), bits = rc->target / rows, i;

	u->s.table = u->rows;
	u->s.rcfg_en = on && rc->frames && rc->target > 0;
	if (!rc->frames || (on && rc->target <= 0))
		return;
	u->s.rcfg_period = CTU_OF(rc->mb_w);
	u->s.table_words = rows;
	u->s.rcfg_20 = 1;
	for (i = 0; i < 4; i++)
		u->s.rcfg[i] = (int)((float)bits * factor[on][i]);
	for (i = 0; i < RC30_H265_ROWS; i++)
		u->rows[i] = (uint32_t)bits * (i + 1);
}

static void fill_unit(const struct rc30 *rc, uint8_t qp, struct rc30_h265_unit *u)
{
	static const struct h265_intra intra = { 0, { 0, 1, 10, 26, 2 } };
	struct h265_slice *s = &u->s;
	int is_i = rc->type == RC30_I, level = qp < 44 ? 0 : qp < 48 ? 1 : 2, i;

	s->type = is_i ? H265_SLICE_I : H265_SLICE_P;
	s->qp = qp;
	s->dqp_en = 1;
	s->efe_r8 = 0;
	memset(s->region, 0, sizeof s->region);

	s->r110 = s->sao = s->sao_luma = 1;
	s->sao_chroma = 0;
	s->merge_cand = 2;
	s->r119 = s->filter_r6 = 0;
	s->beta = s->tc = 0xff;

	s->pu64 = s->pu32[0] = s->pu16[0] = s->pu8 = 1;
	s->pu32[1] = s->pu32[2] = s->pu16[1] = s->pu16[2] = 0;
	s->merge32 = s->merge16 = s->merge8 = 1;
	s->intra = 7;
	s->half_range = s->quarter_range = 1;
	s->scale = 3;
	s->esti_29 = s->esti_30 = s->esti_31 = 0;

	for (i = 0; i < 4; i++)
		s->ipred[i] = intra;
	s->ipred_r15 = 7;
	s->ipred_r28 = 0;
	s->ipred_r8 = 3;
	s->ipred_fast = 1;
	s->ipred_r0 = s->ipred_r3 = s->ipred_r6 = s->ipred_r30 = 0;
	s->r38000_21 = is_i ? 0x17 : 0x1f;
	s->r38000_31 = 0;

	s->cfg2_1 = s->cfg2_3 = 3;
	s->cfg2_9 = s->cfg2_29 = 0;
	s->cfg2[0] = s->cfg2[1] = (struct h265_bias){ 1, 10 };
	s->cfg2[2] = (struct h265_bias){ 1, 13 };
	s->cfg3[0] = (struct h265_bias){ !is_i, is_i ? 0 : 10 };
	s->cfg3[1] = (struct h265_bias){ !is_i, is_i ? 0 : 9 };
	s->cfg3[2] = (struct h265_bias){ 1, (uint8_t[2][3]){ { 10, 11, 13 }, { 9, 10, 12 } }[is_i][level] };
	s->cfg3[3] = (struct h265_bias){ 1, (uint8_t[2][3]){ { 9, 11, 13 }, { 10, 10, 15 } }[is_i][level] };
	s->cfg3_7 = 0;
	for (i = 0; i < 3; i++)
		s->cfg4[i] = (struct h265_bias){ 1, 6 };
	s->cfg4_20 = s->cfg4_24 = 15;
	s->cfg5_0 = s->cfg5_2 = 0;
	memset(s->cost, 0, sizeof s->cost);

	fill_texture(rc, s);
	fill_map(rc, u);
	fill_rows(rc, u);
}

/* A picture */

void rc30_h265_start(struct rc30 *rc, int intra, struct rc30_h265_unit *u)
{
	rc30_choose_qp(rc, intra);
	fill_unit(rc, rc->qp, u);
}

void rc30_h265_read(const struct rc30 *rc, uint32_t (*read_reg)(void *ctx, uint32_t reg), void *ctx, struct rc30_stats *st)
{
	enum { RESIDUAL_0, RESIDUAL_1, INTRA_0 = 3, INTRA_1, PLAIN = 16, MIDDLE, RICH, REGS };
	static const uint32_t regs[REGS] = {	/* all of them as the original does */
		0x13640088, 0x1364008c, 0x136400a0, 0x136400a4, 0x136400b0, 0x136400b8, 0x13640028, 0x1364002c,
		0x136200a0, 0x136200a4, 0x136200a8, 0x136200ac, 0x136200b0, 0x136200b4, 0x136200b8, 0x136200bc,
		0x13620128, 0x1362012c, 0x13620130,
	};
	uint32_t v[REGS];
	int i;

	for (i = 0; i < REGS; i++)
		v[i] = read_reg(ctx, regs[i]);
	st->residual = (v[RESIDUAL_0] & 0x7ffffff) + (v[RESIDUAL_1] & 0x7ffffff);
	st->intra = (v[INTRA_0] >> 17) + (v[INTRA_0] >> 2 & 0x7fff) + 4 * (v[INTRA_1] >> 13 & 0x1fff);
	if (rc->mode == RC_FIXQP)
		return;
	st->plain = v[PLAIN] & 0x1ffff;
	st->middle = v[MIDDLE] & 0x1ffff;
	st->rich = v[RICH] & 0x1ffff;
	st->plain32 = v[PLAIN] >> 17;
	st->middle32 = v[MIDDLE] >> 17;
	st->rich32 = v[RICH] >> 17;
}

int rc30_h265_end(struct rc30 *rc, const struct rc30_stats *st, struct rc30_h265_unit *u)
{
	uint8_t qp = u->s.qp;

	if (rc30_too_large(rc, st->bits, &qp)) {
		fill_unit(rc, qp, u);
		return 1;
	}
	rc30_account(rc, st, qp);
	rc->plain32 = st->plain32;
	rc->middle32 = st->middle32;
	rc->rich32 = st->rich32;
	return 0;
}
