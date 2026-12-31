/* SPDX-License-Identifier: MIT */
/*
 * T20 and T10: memory, the register list, the rate control and the runs of
 * the H.264 unit. One library serves both; the setting "chip" says which.
 */
#include <stdlib.h>
#include <string.h>
#include "h264_int.h"
#include "helix_t20.h"
#include "ncu_params.h"
#include "vpu_rc_t10.h"
#include "vpu_rc_t20.h"

enum { CHIP_IS_T10 = 1, CHIP_IS_T20 = 2 };

#define LIST_SIZE	0x5000
#define LIST_ALIGN	0x80
#define PAGE		0x1000
#define ALIGN(x, a)	(((x) + (a) - 1) & -(uint32_t)(a))

/* Around each reconstructed picture: 16 pixels at the sides, three rows of macroblocks above. */
#define EDGE		16
#define ROWS_ABOVE	3
#define LUMA_MORE	(1024 + 256)

#define LARGE_MB_W	51		/* from here on the unit looks for still blocks */
#define LARGE_MB_H	39
#define RAW_NV12	8
#define I_QP_LESS	3		/* with fixed QP */

/* What the unit reads instead of the caller's picture, or writes before the reconstruction. */
enum { DN_OFF, DN_LIKE_PICTURE };	/* any other: all intra */

/* 0x132800e4, e8, ec; the last one is read by the original, too, and used by nobody */
enum { STAT_MOVED, STAT_RESIDUAL_0, STAT_RESIDUAL_1, STAT_REGS = 4 };

struct h264_chip {
	uint32_t *list;
	uint32_t filtered_y, filtered_c;	/* the picture after the first pass, 0: no memory for it */
	int stride;				/* of all pictures the unit writes */
	struct vpu_reg stat[STAT_REGS];
	struct rc20_stats seen[GOP_PLACES_MAX];	/* of the picture in each place */
	uint32_t seen_bits[GOP_PLACES_MAX];
	uint32_t cost, bits;			/* what the rate control was told last */
	int next_qp, next_qp_grows;		/* what chip_rc_setup() was told */
	int idr_qp;				/* of the last IDR */

	struct rc20 rc20;
	/* Fixed QP leaves these two as they were. */
	uint32_t map_words;
	int restless;				/* the scene is not still */
	uint8_t *mb;				/* three bytes and part of two maps for each macroblock */
	uint32_t *best_map;			/* of the best try */
	struct rc10 rc10;

	struct h264_region region[8];
	uint32_t ncu[2 * NCU_LIST_PAIRS];
	int ncu_before;				/* the picture before went through the noise unit */

	struct h264_slice slice;
	struct h264_t10 t10;
	struct h264_t20 t20;
	uint8_t ctx[H264_CTX_COUNT];
};

static int max(int a, int b)
{
	return a > b ? a : b;
}

static int is_t10(const struct h264_enc *h)
{
	return h->par.chip == CHIP_IS_T10;
}

static uint32_t phys(const struct h264_enc *h, uint32_t vaddr)
{
	return h->par.virt_to_phys(vaddr);
}

static int mb_width(const struct h264_enc *h)
{
	return ALIGN16(h->par.width) / 16;
}

static int mb_height(const struct h264_enc *h)
{
	return ALIGN16(h->par.height) / 16;
}

int chip_memory(struct h264_enc *h)
{
	static const uint32_t regs[STAT_REGS] = { 0x800e4, 0x800e8, 0x800ec, 0x80034 };
	const struct h264e_param *p = &h->par;
	int mbs = mb_width(h) * mb_height(h), places, i;
	uint32_t stride = ALIGN16(p->width) + 2 * EDGE;
	uint32_t lines = ALIGN16(p->height) + 16 * ROWS_ABOVE;
	uint32_t picture, filtered = 0, size, at;
	struct h264_chip *c = calloc(1, sizeof *c);

	if (!c)
		return -1;
	c->mb = malloc(3 * mbs + 2 * 4 * RC20_MAP_WORDS(mbs));
	if (!c->mb)
		goto fail;
	c->rc20.map = (uint32_t *)c->mb;
	c->best_map = c->rc20.map + RC20_MAP_WORDS(mbs);
	c->rc20.mb_class = c->mb + 2 * 4 * RC20_MAP_WORDS(mbs);
	c->rc20.mb_luma = c->rc20.mb_class + mbs;
	c->rc20.mb_qp = c->rc20.mb_luma + mbs;
	for (i = 0; i < STAT_REGS; i++)
		c->stat[i].addr = regs[i];
	c->stride = stride;

	places = h->gop.places = h264_gop_places(p->hskip.type, p->max_hskip);
	h->luma_size = ALIGN(stride * lines + LUMA_MORE, 0x100);
	picture = h->luma_size / 2 * 3;
	size = places * (picture + 0x100) + LIST_SIZE;
	if (p->denoise) {
		filtered = ALIGN(stride * lines + PAGE, PAGE);
		size += filtered / 2 * 3 + 0x100;
	}
	h->mem = enc_malloc(p, ANY_CHN, size, 0x100);
	if (!h->mem)
		goto fail;
	at = h->mem;
	for (i = 0; i < places; i++) {
		h->place[i] = at;
		at += ALIGN(picture, 0x100);
	}
	c->list = (uint32_t *)(uintptr_t)ALIGN(at, LIST_ALIGN);
	at += LIST_SIZE;
	if (p->denoise) {
		c->filtered_y = ALIGN(at, PAGE);
		c->filtered_c = at + filtered;
	}
	h->chip = c;
	return 0;

fail:
	free(c->mb);
	free(c);
	return -1;
}

void chip_exit(struct h264_enc *h)
{
	if (!h->chip)
		return;
	enc_free(&h->par, ANY_CHN, h->mem);
	free(h->chip->mb);
	free(h->chip);
	h->chip = NULL;
}

/* Of the first pixel inside the edge */
static uint32_t inside(const struct h264_enc *h)
{
	return h->chip->stride * 16 + EDGE * 16;
}

void chip_picture_out(const struct h264_enc *h, struct h264e_picture *o)
{
	o->plane[0] = h->place[h->gop.place] + inside(h);
	o->plane[1] = h->place[h->gop.place] + h->luma_size;
	o->stride[0] = o->stride[1] = h->chip->stride;
}

/* ---- settings ---- */

void chip_settings_picture(struct h264_enc *h)
{
	const struct h264_settings *s = &h->set;
	struct h264_chip *c = h->chip;
	int i;

	for (i = 0; i < 8; i++) {
		const struct h264e_roi *r = &s->roi[i];

		c->region[i] = (struct h264_region) {
			.on = r->enable, .relative = r->relative, .qp = r->qp,
			.corners = r->x0 | r->x1 << 8 | r->y0 << 16 | (uint32_t)r->y1 << 24,
		};
	}
	h->par.dn_type = c->filtered_y ? s->denoise.type : DN_OFF;
	h->par.dn_i_qp = s->denoise.i_qp;
	h->par.dn_p_qp = s->denoise.p_qp;
	c->rc20.mb_rc = h->par.r110[2] = s->mbrc;
	c->rc20.layer_again = h->par.r110[3] = s->change_ref;
}

/* ---- rate control ---- */

#define BIG_GOP_MIN	2.0f

int chip_rc_setup(struct h264_enc *h, int qp, int at_least)
{
	const struct h264e_param *p = &h->par;
	struct rc_cfg cfg = {
		.mode = p->rc_mode,
		.width = p->width, .height = p->height,
		.gop = p->gop,
		.fps_num = p->fps_num, .fps_den = p->fps_den,
		.stat_time = p->static_time,
		.kbit = p->rc_mode == RC_CBR ? p->bitrate : p->max_bitrate,
		.qp = p->qp, .qp_min = p->min_qp, .qp_max = p->max_qp,
		.i_bias = p->bias, .i_step = p->gop_qp_step, .p_step = p->frm_qp_step,
		.change_pos = p->change_pos, .quality = p->quality,
		.super_i = p->max_i_bits, .super_p = PAR_SUPER_P(p),
		.carry = p->gop_relation,
		.qp_max_big = PAR_TRIGGER(p)[1],
		.mb_rc = p->r110[2], .layer_again = p->r110[3],
	};

	h->chip->next_qp = qp;
	h->chip->next_qp_grows = at_least;
	memcpy(&cfg.big_gop, &PAR_TRIGGER(p)[0], sizeof cfg.big_gop);
	if (!(cfg.big_gop >= BIG_GOP_MIN))
		cfg.big_gop = BIG_GOP_MIN;
	if (is_t10(h))
		rc10_setup(&h->chip->rc10, &cfg);
	else
		rc20_setup(&h->chip->rc20, &cfg);
	return 0;
}

/* The picture that begins a GOP without being an IDR */
static int is_layer(const struct h264_enc *h)
{
	switch (h->par.hskip.type) {
	case 0:
		return h->gop.kind == KIND_BASE && h->gop.pos % h->par.gop == 0;
	case 5:
		return h->gop.kind == KIND_BASE;
	case 6:
		return h->gop.kind == KIND_KEY;
	}
	return 0;
}

/* Pictures that others are predicted from for long have the QP of the IDR, whatever the rate control says. */
static int like_idr(const struct h264_enc *h)
{
	const struct h264e_hskip *s = &h->par.hskip;

	if (h->gop.kind == KIND_KEY)
		return s->type < 5 || !s->same_scene;
	return h->gop.kind == KIND_BASE && s->type == 5 && !s->same_scene;
}

void chip_rc_start(struct h264_enc *h)
{
	struct h264_chip *c = h->chip;
	/* For the rate control every GOP begins with an I picture, although only an IDR is one. */
	int first = h->gop.pos % h->par.gop == 0;
	struct rc20_frame f = {
		.intra = first,
		.layer = is_layer(h) ? 2 : c->rc20.layer,	/* 1: the picture after such a one */
		.luma = (const uint8_t *)(uintptr_t)h->in.plane[0],
		.stride = ALIGN16(h->par.width),
	};

	/* Before a P picture the account gets the bits of the reference, not of the picture before. */
	if (!first) {
		f.ref = c->seen[h->gop.ref];
		c->cost = f.ref.cost;
		c->bits = h->skipped && h->gop.kind == KIND_PLAIN ? h->skipped * 8 : c->seen_bits[h->gop.ref];
	}
	if (is_t10(h)) {
		if (h->par.rc_mode != RC_FIXQP) {
			c->rc10.layer = h->par.hskip.type >= 5 && is_layer(h) ? 2 : c->rc10.layer == 2;
			rc10_frame_start(&c->rc10, first, c->cost, c->bits);
		}
		h->qp = c->rc10.qp;
	} else {
		c->rc20.bits = c->bits;
		rc20_frame_start(&c->rc20, &f);
		if (h->par.rc_mode != RC_FIXQP) {
			c->map_words = c->rc20.map_words;
			c->restless = c->rc20.scene != RC20_STILL;
		}
		c->rc20.layer = is_layer(h);
		h->scene = c->rc20.scene;
		h->qp = c->rc20.qp;
	}
	if (h->par.rc_mode == RC_FIXQP)
		h->qp = first ? max(h->par.qp - I_QP_LESS, 0) : h->par.qp;
	if (c->next_qp >= 0 && (!c->next_qp_grows || c->next_qp > h->qp))
		h->qp = c->next_qp;
	c->next_qp = -1;
	if (like_idr(h))
		h->qp = c->idr_qp;
}

/* The scene has changed strongly within a long distance of IDRs: the next GOP begins with one. */
int chip_scene_idr(const struct h264_enc *h)
{
	const struct h264e_param *p = &h->par;
	int type = p->hskip.type;

	return !is_t10(h) && (type == 0 || type >= 5) && p->hskip.same_scene && p->rc_mode != RC_FIXQP &&
		h->scene == RC20_STRONG && (h->gop.pos + 1) % p->gop == 0;
}

/* ---- a run ---- */

/* One run of the unit; a picture may take several. */
struct pass {
	int intra, qp;
	int run;			/* of this picture, from 0 */
	uint32_t ref, place;		/* read from, not if intra; written to */
	int from_filtered, to_filtered;
	int deblock;
};

static void fill_buffers(struct h264_enc *h, const struct pass *a)
{
	const struct h264e_picture *in = &h->in;
	struct h264_chip *c = h->chip;
	struct h264_buffers *b = &c->slice.buf;
	/* The lines lie as far apart as the picture is wide, whatever its strides say. */
	int stride = ALIGN16(h->par.width), stride_c = stride;

	if (a->to_filtered) {
		b->rec_y = phys(h, c->filtered_y + inside(h));
		b->rec_c = phys(h, c->filtered_c);
	} else {
		b->rec_y = phys(h, h->place[a->place] + inside(h));
		b->rec_c = phys(h, h->place[a->place] + h->luma_size);
	}
	b->ref_y = b->ref_c = 0;
	if (!a->intra) {
		b->ref_y = phys(h, h->place[a->ref] + inside(h));
		b->ref_c = phys(h, h->place[a->ref] + h->luma_size);
	}
	if (a->from_filtered) {
		b->raw_y = phys(h, c->filtered_y + inside(h));
		b->raw_c = phys(h, c->filtered_c);
		b->raw_format = 0;
	} else {
		b->raw_y = phys(h, in->plane[0]);
		b->raw_c = phys(h, h->grey ? h->grey : in->plane[1]);
		b->raw_format = h->par.csp == CSP_TILED ? 0 : RAW_NV12;
	}
	b->raw_v = 0;
	b->raw_stride_y = stride;
	b->raw_stride_c = stride_c;
	b->stream = vpu_stream_phys();
}

/* This unit reads the luma instead of the encoder, and hands it on. */
static void noise_unit(struct h264_enc *h)
{
	const struct h264e_picture *in = &h->in;
	struct h264_chip *c = h->chip;
	struct h264_buffers *b = &c->slice.buf;
	const struct ncu_params *n = !is_t10(h) && h->par.r020 && in->ncu_valid ? get_ncu_params() : NULL;
	struct ncu_picture pic = {
		.width = mb_width(h) * 16, .height = mb_height(h) * 16,
		.raw = b->raw_y, .out = in->ncu_out, .noise = in->ncu_map,
		.first = !c->ncu_before,
	};

	/* The original reads the parameters before there are any. */
	c->ncu_before = !!n;
	h->vpu.node.n_flag = !!n;
	if (!n)
		return;
	ncu_list(c->ncu, &pic, n);
	h->vpu.node.n_addr = (uint32_t)(uintptr_t)c->ncu;
	b->raw_y = b->raw_stride_y = 0;
}

/* The search and the choice of the block types; most of it is only known by its value. */
static void fill_mode(struct h264_slice *s, int smooth)
{
	int large = s->mb_w >= LARGE_MB_W && s->mb_h >= LARGE_MB_H;

	s->search = (struct h264_search) {
		.scale = 3, .half_range = 1, .quarter_range = 1, .merge = 1, .step_max = 0x3f,
		.mv_max_x = 500, .mv_max_y = 500, .lambda_shift = 8,
	};
	if (large) {
		s->search.still_en = 1;
		s->search.still_period_x = s->search.still_period_y = 3;
		s->search.still_limit_x = s->search.still_limit_y = 8;
	}
	s->mode = (struct h264_mode) {
		.ipmc_bias_en = 1, .ipm_bias_qp = { 0, 0x33 }, .ipm_bias = { 1, 1, 1 },
		.fbc_ep = 0xcc, .info_en = 1, .mvs_abs = 1,
	};
	if (large && smooth) {
		s->mode.cost_bias_en = 1;
		s->mode.i4_bias = 9;
		s->mode.i16_bias = 8;
		s->mode.l0_bias = 7;
		s->mode.skip_bias = 6;
		s->mode.inter_nei_en = 1;
		s->mode.skip_bias_en = 3;
		s->mode.lmd_bias_en = 1;
		s->mode.lmd_bias = 9;
	}
}

static unsigned fill_list(struct h264_enc *h, const struct pass *a)
{
	struct h264_chip *c = h->chip;
	struct h264_slice *s = &c->slice;

	*s = (struct h264_slice) {
		.type = !a->intra,
		.mb_w = mb_width(h), .mb_h = mb_height(h), .last_row = mb_height(h) - 1,
		.width = mb_width(h) * 16, .height = mb_height(h) * 16,
		.qp = a->qp, .chroma_qp_offset = PAR_CHROMA_QP(&h->par),
		.slice_start = 1, .tse = 1, .fmvp = 1,
		.tex.qp_max = h->par.max_qp,
		.dead_zone = { 21, 11, 21, 11 },
		.deblock = a->deblock,
		.ctx = c->ctx,
		.dcs_en = h->par.r018, .dcs_val = h->vpu.node.channel,
	};
	h264_cabac_states(c->ctx, a->intra ? H264_I : H264_P, a->qp, 0);
	fill_buffers(h, a);
	noise_unit(h);
	memcpy(s->region, c->region, sizeof s->region);
	if (is_t10(h)) {
		memset(c->t10.scaling, 16, sizeof c->t10.scaling);
		c->t10.deblock_r4 = !a->to_filtered;
		return h264_list_t10(c->list, s, &c->t10);
	}
	fill_mode(s, c->restless);
	if (c->rc20.map_en) {
		memset(s->region, 0, sizeof s->region);
		s->tex.map_en = 1;
		s->tex.map = c->rc20.map;
	}
	if (h->par.rc_mode != RC_FIXQP)
		c->map_words = c->rc20.map_words;
	s->tex.map_words = c->map_words;
	return h264_list_t20(c->list, s, &c->t20);
}

static int run(struct h264_enc *h, const struct pass *a)
{
	fill_list(h, a);
	if (vpu_run(&h->vpu, phys(h, (uint32_t)(uintptr_t)h->chip->list), 0)) {
		h264_log(h, LOG_ERROR, "icodec_enc failed\n");
		return -1;
	}
	if (!is_t10(h))
		vpu_read(&h->vpu, h->chip->stat, STAT_REGS);
	return 0;
}

static void remember_stats(struct h264_enc *h, uint32_t place)
{
	const struct vpu_reg *r = h->chip->stat;
	uint32_t moved = r[STAT_MOVED].value;

	h->chip->seen[place] = (struct rc20_stats) {
		.cost = h->vpu.node.cost,
		.moved = (moved >> 16 & 0x7fff) + (moved & 0x7fff),
		.residual = (r[STAT_RESIDUAL_0].value & 0x7ffffff) + (r[STAT_RESIDUAL_1].value & 0x7ffffff),
	};
}

/* The picture alone first, coded with a QP that takes the noise out of it. */
static int filter_pass(struct h264_enc *h, const struct pass *normal)
{
	struct pass a = *normal;

	if (h->par.dn_type != DN_LIKE_PICTURE)
		a.intra = 1;
	a.qp = a.intra ? h->par.dn_i_qp : h->par.dn_p_qp;
	a.to_filtered = 1;
	if (run(h, &a))
		return -1;
	vpu_done();
	return 0;
}

/* 1: once more, with the new h->qp. A picture that is tried several times counts with the shortest stream so far. */
static int rc_end(struct h264_enc *h, uint32_t bits)
{
	struct h264_chip *c = h->chip;
	int again;

	if (!is_t10(h)) {
		again = rc20_frame_end(&c->rc20, bits);
		if (again)
			h->qp = c->rc20.qp;
		return again;
	}
	if (h->par.rc_mode == RC_FIXQP)
		return 0;
	again = rc10_frame_end(&c->rc10, bits);
	if (again)
		h->qp = c->rc10.qp;
	return again;
}

/* What the rate control hears of this picture later */
static void remember_bits(struct h264_enc *h, uint32_t bits)
{
	h->chip->bits = h->chip->seen_bits[h->gop.place] = bits;
}

/* A run whose stream is the shortest so far, and what it takes to repeat it */
struct try {
	struct pass pass;
	int from_before;
	uint32_t length;
	int map_en;
	uint32_t map_words;
};

/*
 * The first picture of a GOP is coded from the picture a GOP before, and then
 * from the one just before it: the shortest stream is taken.
 */
static int can_choose(const struct h264_enc *h)
{
	return h->par.rc_mode == RC_SMART && h->par.hskip.type && is_layer(h) &&
		(is_t10(h) || h->chip->rc20.layer_again);
}

/* The first try begins behind the nr_nal units and length bytes that the picture has already, each better one again. */
static int keep_try(struct h264_enc *h, struct try *best, const struct pass *a, int nr_nal, int length)
{
	struct h264_chip *c = h->chip;

	*best = (struct try) {
		.pass = *a, .from_before = h->from_before, .length = h->vpu.node.length,
		.map_en = c->rc20.map_en, .map_words = c->rc20.map_words,
	};
	if (best->map_en)
		memcpy(c->best_map, c->rc20.map, best->map_words * 4);
	h->nr_nal = nr_nal;
	h->length = length;
	return h264_add_slice(h, a->qp);
}

/* A place that neither holds one of the two references nor the best try; if there is none, the picture's own. */
static int free_place(const struct h264_enc *h, const struct try *best)
{
	const struct h264_gop *g = &h->gop;

	return g->before == g->ref && best->pass.place == g->place ? 3 - g->ref - g->place : g->place;
}

/*
 * Encoder and decoder must go on from the same picture: all that a run leaves
 * behind is that of the stream taken. Where a later try has overwritten it the
 * run is repeated, and its stream taken instead; the noise unit has moved on.
 */
static int take_best(struct h264_enc *h, struct try *best, const struct pass *last, int nr_nal, int length)
{
	struct h264_gop *g = &h->gop;
	struct h264_chip *c = h->chip;

	h->from_before = best->from_before;
	h->qp = best->pass.qp;
	c->rc20.qp = h->qp;		/* it goes by this one for the next picture; T10's by its own */
	g->place = g->last = best->pass.place;
	if (g->kind == KIND_KEY)
		g->key = g->place;
	if (best->pass.run == last->run || best->pass.place != last->place)
		return 0;

	vpu_done();
	c->rc20.map_en = best->map_en;
	c->rc20.map_words = best->map_words;
	if (best->map_en)
		memcpy(c->rc20.map, c->best_map, best->map_words * 4);
	if (run(h, &best->pass))
		return -1;
	remember_stats(h, g->place);
	if (keep_try(h, best, &best->pass, nr_nal, length)) {
		vpu_done();
		return -1;
	}
	return 0;
}

int chip_run(struct h264_enc *h, int *qp)
{
	struct h264_chip *c = h->chip;
	struct pass a = { .intra = h->gop.kind == KIND_IDR, .ref = h->gop.ref, .place = h->gop.place };
	struct try best = { .length = UINT32_MAX };
	int choose = can_choose(h), nr_nal = h->nr_nal, length = h->length;

	PIC_QP(&h->in) = a.qp = h->qp;
	a.deblock = a.qp > DEBLOCK_OFF_QP;	/* a first pass takes it over */
	if (h->par.dn_type && c->filtered_y) {
		if (filter_pass(h, &a))
			return -1;
		a.from_filtered = 1;
	}
	for (;;) {
		if (run(h, &a))
			return -1;
		remember_stats(h, a.place);
		if (!a.run && h264_better_idr(h)) {
			*qp = a.qp;
			return 1;
		}
		if (choose && h->vpu.node.length < best.length && keep_try(h, &best, &a, nr_nal, length)) {
			vpu_done();
			return -1;
		}
		if (!rc_end(h, (choose ? best.length : h->vpu.node.length) * 8))
			break;
		vpu_done();
		a.run++;
		a.qp = h->qp;
		a.deblock = a.qp > DEBLOCK_OFF_QP;
		if (choose) {
			a.place = free_place(h, &best);
			/* All are too large: a new round begins with the reference that has won this one. */
			if (!is_t10(h) && !c->rc20.layer_tries) {
				best.length = UINT32_MAX;
				h->from_before = best.from_before;
			} else {
				h->from_before = 1;
			}
			a.ref = h->from_before ? h->gop.before : h->gop.ref;
		}
	}
	if (!choose) {
		*qp = a.qp;
		remember_bits(h, h->vpu.node.length * 8);
	} else {
		if (take_best(h, &best, &a, nr_nal, length))
			return -1;
		vpu_done();
		h->sliced = 1;
		*qp = best.pass.qp;
		remember_bits(h, best.length * 8);
	}
	if (a.intra)
		c->idr_qp = *qp;
	return 0;
}
