/* SPDX-License-Identifier: MIT */
/* T30: memory, statistics and rate control of the H.264 unit. */
#include <stdlib.h>
#include <string.h>
#include "h264_int.h"
#include "helix_t30.h"
#include "vpu_rc_t30.h"

#define LIST_SIZE	0x5000

/* Around each reconstructed picture */
#define EDGE		16
#define LUMA_LINES	32
#define CHROMA_LINES	40
#define LUMA_MORE	0x400
#define CHROMA_MORE	0x380
#define PLACE_ALIGN	0x100
/* the picture of the first pass, laid out otherwise */
#define PAGE		0x1000
#define FILTERED_LINES	48
#define PAGES(x)	(((x) + PAGE - 1) & -(uint32_t)PAGE)

/* A first pass codes the picture so that its reconstruction has less noise. */
enum { DN_OFF, DN_LIKE_PICTURE, DN_INTRA };

#define RAW_NV12	8

/* Read after each picture, all of them as the original does; the names are those used below. */
enum { STAT_MOVED, STAT_RESIDUAL_0, STAT_RESIDUAL_1, STAT_PLAIN = 10, STAT_MIDDLE, STAT_RICH };
static const uint32_t stat_regs[] = {
	0x800e4, 0x800e8, 0x800ec, 0x80034, 0x80088, 0x8008c, 0x40094, 0x40098, 0x4009c, 0x400a0, 0x400b8, 0x400bc, 0x400c0,
	0x80120, 0x80124, 0x80128, 0x8012c, 0x80130, 0x80134, 0x80138, 0x8013c, 0x80140, 0x80144, 0x80148, 0x8014c
};
#define STAT_REGS (sizeof stat_regs / sizeof *stat_regs)

#define ROW_SELECT	0x80150
#define ROW_BITS	0x80154

struct h264_chip {
	struct vpu_reg stat[STAT_REGS];
	uint32_t *list;
	uint32_t filtered_y, filtered_c;	/* the picture after the first pass, 0: no memory for it */
	int stride;				/* of all pictures the unit writes */
	struct rc30 rc;
	struct t30_h264_slice block;		/* what the rate control wants of the unit */
	struct h264_region region[8];
	uint8_t ctx[H264_CTX_COUNT];
};

static uint32_t phys(const struct h264_enc *h, uint32_t vaddr)
{
	return h->par.virt_to_phys(vaddr);
}

int chip_memory(struct h264_enc *h)
{
	const struct h264e_param *p = &h->par;
	int stride = ALIGN16(p->width) + 2 * EDGE, lines = ALIGN16(p->height), place, i;
	uint32_t size, filtered = 0, at;
	struct h264_chip *c = calloc(1, sizeof *c);

	if (!c)
		return -1;
	for (i = 0; i < (int)STAT_REGS; i++)
		c->stat[i].addr = stat_regs[i];
	c->stride = stride;
	h->gop.places = h264_gop_places(p->hskip.type, p->max_hskip);
	h->luma_size = stride * (lines + LUMA_LINES) + LUMA_MORE;
	place = h->luma_size + stride * (lines / 2 + CHROMA_LINES) + CHROMA_MORE;
	size = LIST_SIZE + h->gop.places * (place + PLACE_ALIGN);
	place = (place + PLACE_ALIGN - 1) & -PLACE_ALIGN;
	if (p->denoise) {
		filtered = PAGES(stride * (lines + FILTERED_LINES) + PAGE);
		size += filtered / 2 * 3 + 0x100;
	}
	h->mem = enc_malloc(p, ANY_CHN, size, 0x100);
	if (!h->mem) {
		free(c);
		return -1;
	}
	for (i = 0; i < h->gop.places; i++)
		h->place[i] = h->mem + i * place + stride * EDGE + EDGE * 16;
	at = h->mem + i * place;
	c->list = (uint32_t *)(uintptr_t)at;
	at += LIST_SIZE;
	if (p->denoise) {
		c->filtered_y = PAGES(at) + stride * EDGE + EDGE * 16;
		c->filtered_c = at + filtered;
	}
	h->chip = c;
	return 0;
}

void chip_exit(struct h264_enc *h)
{
	if (!h->chip)
		return;
	enc_free(&h->par, ANY_CHN, h->mem);
	free(h->chip);
	h->chip = NULL;
}

void chip_picture_out(const struct h264_enc *h, struct h264e_picture *o)
{
	o->plane[0] = h->place[h->gop.place];
	o->plane[1] = h->place[h->gop.place] + h->luma_size;
	o->stride[0] = o->stride[1] = h->chip->stride;
}

void chip_settings_picture(struct h264_enc *h)
{
	const struct h264e_denoise *dn = &h->set.denoise;
	int i;

	h->par.dn_type = h->chip->filtered_y ? dn->type : DN_OFF;
	h->par.dn_i_qp = dn->i_qp;
	h->par.dn_p_qp = dn->p_qp;
	for (i = 0; i < 8; i++) {
		const struct h264e_roi *r = &h->set.roi[i];

		h->chip->region[i] = (struct h264_region) {
			.on = r->enable, .relative = r->relative, .qp = r->qp,
			.corners = r->x0 | r->x1 << 8 | r->y0 << 16 | (uint32_t)r->y1 << 24,
		};
	}
}

/* ---- rate control ---- */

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
	};

	(void)at_least;
	if (qp >= 0)
		cfg.qp_first = qp < p->min_qp ? p->min_qp : qp > p->max_qp ? p->max_qp : qp;
	rc30_setup(&h->chip->rc, &cfg);
	return 0;
}

/* For the rate control every GOP begins with an I picture, although only an IDR is one. */
void chip_rc_start(struct h264_enc *h)
{
	struct h264_chip *c = h->chip;

	rc30_frame_start(&c->rc, h->gop.pos % h->par.gop == 0, &c->block);
	h->qp = c->rc.qp;
}

/* The original asks T20's rate control, which does not run here: a changed scene waits for the next IDR. */
int chip_scene_idr(const struct h264_enc *h)
{
	(void)h;
	return 0;
}

static void read_rows(struct h264_enc *h)
{
	struct h264_chip *c = h->chip;
	uint32_t i;

	for (i = 0; i < c->block.rows; i++) {
		struct vpu_reg bits = { .addr = ROW_BITS };

		if (vpu_write(&h->vpu, ROW_SELECT, i))
			return;
		vpu_read(&h->vpu, &bits, 1);
		c->rc.row_used[i] = bits.value;
	}
}

static struct rc30_stats stats_of(const struct h264_enc *h)
{
	const struct vpu_reg *r = h->chip->stat;

	return (struct rc30_stats) {
		.bits = h->vpu.node.length * 8,
		.cost = h->vpu.node.cost,
		.residual = (r[STAT_RESIDUAL_0].value & 0x7ffffff) + (r[STAT_RESIDUAL_1].value & 0x7ffffff),
		.mbs_a = r[STAT_MOVED].value & 0x7fff,
		.mbs_b = r[STAT_MOVED].value >> 16 & 0x7fff,
		.plain = r[STAT_PLAIN].value & 0x1ffff,
		.middle = r[STAT_MIDDLE].value & 0x1ffff,
		.rich = r[STAT_RICH].value & 0x1ffff,
	};
}

/* ---- the list ---- */

/* One run of the unit; a picture may take several. */
struct pass {
	int intra, qp;
	uint32_t ref;			/* place, not if intra */
	int from_filtered, to_filtered;
};

static struct h264_buffers buffers_of(const struct h264_enc *h, const struct pass *a)
{
	const struct h264e_picture *in = &h->in;
	const struct h264_chip *c = h->chip;
	uint32_t rec = h->place[h->gop.place];
	struct h264_buffers b = {
		.rec_y = phys(h, a->to_filtered ? c->filtered_y : rec),
		.rec_c = phys(h, a->to_filtered ? c->filtered_c : rec + h->luma_size),
		.raw_y = phys(h, in->plane[0]),
		.raw_c = phys(h, h->grey ? h->grey : in->plane[1]),
		.raw_stride_y = ALIGN16(h->par.width),
		.raw_stride_c = ALIGN16(h->par.width),
		.raw_format = h->par.csp == CSP_TILED ? 0 : RAW_NV12,
		.stream = vpu_stream_phys(),
	};

	if (!a->intra) {
		b.ref_y = phys(h, h->place[a->ref]);
		b.ref_c = phys(h, h->place[a->ref] + h->luma_size);
	}
	if (a->from_filtered) {
		b.raw_y = phys(h, c->filtered_y);
		b.raw_c = phys(h, c->filtered_c);
		b.raw_format = 0;
	}
	if (h->par.r020 && in->ncu_valid)	/* the noise unit reads the luma */
		b.raw_y = b.raw_stride_y = 0;
	return b;
}

static void fill_list(struct h264_enc *h, const struct pass *a)
{
	struct h264_chip *c = h->chip;
	const struct t30_h264_slice *b = &c->block;
	struct h264_slice s = {
		.type = !a->intra,
		.mb_w = b->mb_w, .mb_h = b->mb_h, .first_row = b->first_row, .last_row = b->last_row,
		.width = b->width, .height = b->height,
		.qp = b->qp,
		.chroma_qp_offset = PAR_CHROMA_QP(&h->par),	/* as the PPS says; the original leaves it 0 */
		.slice_start = b->slice_start, .tse = b->r_db, .fmvp = b->r_dc,
		.deblock = b->deblock, .alpha_offset = b->alpha_offset, .beta_offset = b->beta_offset,
		.ctx = c->ctx,
		.dcs_en = h->par.r018, .dcs_val = h->vpu.node.channel,
		.search = {
			.edge_left = b->r60_14, .edge_right = b->r60_15, .edge_top = b->r60_30, .edge_bottom = b->r60_31,
			.scale = b->scale, .half_range = b->half_range, .quarter_range = b->quarter_range, .merge = b->r00_4,
			.step_max = b->step_max, .mv_max_x = b->mv_max_x, .mv_max_y = b->mv_max_y,
			.lambda_shift = b->lambda_shift,
			.still_en = b->still_en, .still_period_x = b->still_period_x, .still_period_y = b->still_period_y,
			.still_limit_x = b->still_limit_x, .still_limit_y = b->still_limit_y,
		},
		.mode = {
			.ac_mask = b->tab_r80, .type_mask = b->tab_r84,
			.cost_bias_en = b->skip_bias_en, .i4_bias = b->skip_bias[0], .i16_bias = b->skip_bias[1],
			.l0_bias = b->skip_bias[2], .skip_bias = b->skip_bias[3],
			.ipmy_bias_en = b->mode_r91[0], .ipmc_bias_en = b->mode_r91[1],
			.ipm_bias_qp = { b->mode_r91[2], b->mode_r91[3] },
			.ipm_bias = { b->mode_r91[4], b->mode_r91[5], b->mode_r91[6] },
			.csse_bias_en = b->mode_r91[7], .csse_bias_qp = { b->mode_r91[8], b->mode_r91[9] },
			.csse_bias = { b->mode_r91[10], b->mode_r91[11], b->mode_r91[12] },
			.lmd_bias_en = b->mode_r91[13], .lmd_bias = b->mode_r91[14],
			.fbc_ep = b->mode_r91[15], .jm_lambda2_en = b->mode_r91[16],
			.inter_nei_en = b->info_en, .skip_bias_en = b->info_r6, .info_en = b->mode_ra4[0],
			.mvds_all = b->mode_ra4[1], .mvds_abs = b->mode_ra4[2], .mvs_all = b->mode_ra4[3], .mvs_abs = b->mode_ra4[4],
			.ysse_thr = b->lambda_ac, .csse_thr = b->lambda_b0,
		},
		.tex = {
			.qp = b->tex_qp, .qp_max = b->tex_qp_max, .qp_min = b->tex_qp_min,
			.en = b->class_en, .r74_1 = b->cost_en, .r74_2 = b->cost_r192,
			.thr3 = b->cost_thr[6],
		},
		.buf = buffers_of(h, a),
	};
	struct h264_t20 x = {
		.r50_3 = b->r30_8, .r50_4 = b->r30_9, .r30_11 = b->r30_11, .r30_10 = b->r30_10,
		.deblock_r1 = b->deblock_cd,
	};
	struct h264_t30 t = {
		.r7_0 = b->rb4, .r7_4 = b->rb5, .r7_8 = b->rb6, .r8_0 = b->rb8, .r8_15 = b->rbc, .r9 = b->rc0,
		.cfg1_10 = b->rc4, .thr6 = b->lambda_c8,
		.r74_3 = b->class_r193,
		.crp_level = { b->cost_r1aa[1], b->cost_r1aa[2], b->cost_r1aa[0] },
		/* the bits of the rows; the unit's words for it are those of its still areas */
		.history = h->gop.pos, .still_mode = b->row_en, .r74_7 = b->row_qp_en,
		.still_thr = { b->row_bits, b->row_low, b->row_high },
		.still_words = b->rows, .still_r14 = b->row_mbs, .r74_4 = b->row_r1e0, .r74_14 = b->row_r1e1,
		.still_map = (const uint32_t *)b->row_goal,
		.mosaic_en = b->mosaic[0], .mosaic = { b->mosaic[1], b->mosaic[2], b->mosaic[3], b->mosaic[4] },
	};

	memcpy(s.dead_zone, b->dead_zone, sizeof s.dead_zone);
	memcpy(s.tex.thr, b->cost_thr, sizeof s.tex.thr);
	memcpy(s.tex.offset, b->cost_offset, sizeof s.tex.offset);
	memcpy(t.areas.thr, b->class_thr, sizeof t.areas.thr);
	memcpy(t.areas.level, b->class_level, sizeof t.areas.level);
	memcpy(t.area_qp, b->class_offset, sizeof t.area_qp);
	memcpy(t.region, c->region, sizeof c->region);
	h264_cabac_states(c->ctx, a->intra ? H264_I : H264_P, a->qp, 0);
	h264_list_t30(c->list, &s, &x, &t);
}

static int run(struct h264_enc *h, const struct pass *a)
{
	struct h264_chip *c = h->chip;

	fill_list(h, a);
	if (vpu_run(&h->vpu, phys(h, (uint32_t)(uintptr_t)c->list), 0)) {
		h264_log(h, LOG_ERROR, "icodec_enc failed\n");
		return -1;
	}
	vpu_read(&h->vpu, c->stat, STAT_REGS);
	if (!a->intra)
		read_rows(h);
	return 0;
}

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

int chip_run(struct h264_enc *h, int *qp)
{
	struct h264_chip *c = h->chip;
	struct pass a = { .intra = h->gop.kind == KIND_IDR, .ref = h->gop.ref, .qp = h->qp };
	struct rc30_stats st;

	if (h->par.dn_type && c->filtered_y) {
		if (filter_pass(h, &a))
			return -1;
		a.from_filtered = 1;
	}
	for (;;) {
		if (run(h, &a))
			return -1;
		*qp = a.qp;
		st = stats_of(h);
		if (!rc30_frame_end(&c->rc, &st, &c->block))
			break;
		a.qp = c->block.qp;
		vpu_done();
	}
	h->qp = c->rc.qp;
	return h264_better_idr(h);
}
