/* SPDX-License-Identifier: MIT */
/*
 * One H.264 picture as a register list for the Helix unit of T21 and T23.
 * The unit's own DMA works the list off in the order given here; some
 * registers appear more than once, so the order matters.
 */
#include <stdbool.h>
#include <string.h>

#include "cabac_tab.h"
#include "helix_list.h"
#include "helix_regs.h"

#ifdef CHIP_T21
#define IS_T21 true
#else
#define IS_T21 false
#endif

/* Buffer addresses are given to the table readers in units of a cache line. */
#define TAB_ALIGN 0xffffff80u

/* Where the picture and its reference are, see struct h264_share. */
struct planes {
	uint32_t base_y, base_c;
	uint32_t end_y, end_c;
	uint32_t write_y, write_c;
	uint32_t ref_y, ref_c;
	uint32_t raw_y, raw_c;
	uint8_t wrap_row;		/* row at which the reference wraps; 0xff never */
	uint32_t wrap_flags;
};

static int mbs(int pixels)
{
	return (pixels + 15) / 16;
}

static uint32_t strides(int mb_w, int unit)
{
	return mb_w << 20 | (mb_w * 16 / unit);
}

/* Start of the picture n places before the end of a buffer it wraps in. */
static uint32_t ring_pos(uint32_t base, uint32_t size, uint32_t step, uint32_t n)
{
	uint32_t back = n * step % size;

	return back ? base + size - back : base;
}

static void shared_planes(struct planes *pl, const struct h264_slice *s)
{
	const struct h264_share *sh = &s->share;
	uint32_t stride = s->mb_w * 16;
	uint32_t margin = (sh->margin + 1) * 64;
	uint32_t size_y = (s->mb_h * 16 + margin) * stride;
	uint32_t size_c = (s->mb_h * 8 + margin / 2) * stride;
	uint32_t base_y = s->buf.rec_y, base_c = s->buf.rec_c;
	/* T21 keeps one picture more when there is a second reference */
	uint32_t n = sh->count + (IS_T21 && s->search.ref2 ? 1 : 0);
	uint32_t ref = n ? n - 1 : 0;

	pl->base_y = base_y;
	pl->base_c = base_c;
	pl->raw_y = base_y;
	pl->raw_c = base_c;
	pl->end_y = base_y + size_y;
	pl->end_c = base_c + size_c;
	pl->write_y = ring_pos(base_y, size_y, margin * stride, n);
	pl->write_c = ring_pos(base_c, size_c, margin / 2 * stride, n);
	pl->ref_y = ring_pos(base_y, size_y, margin * stride, ref);
	pl->ref_c = ring_pos(base_c, size_c, margin / 2 * stride, ref);
	pl->wrap_row = (pl->end_y - pl->ref_y) / stride / 16 - 1;

	if (IS_T21) {
		if (s->search.ref2 && !sh->count)
			pl->wrap_row = 0xff;
	} else {
		pl->wrap_flags = 1u << 31;
		if ((pl->end_c - 0x180 - pl->write_c) % (stride * 8) == 0)
			pl->wrap_flags |= 1 << 29;
	}
}

static void separate_planes(struct planes *pl, const struct h264_slice *s)
{
	const struct h264_buffers *b = &s->buf;

	pl->write_y = b->rec_y;
	pl->write_c = b->rec_c;
	pl->base_y = b->out_y;
	pl->base_c = b->out_c;
	pl->end_y = b->end_y;
	pl->end_c = b->end_c;
	pl->ref_y = b->ref_y;
	pl->ref_c = b->ref_c;
	pl->raw_y = b->raw_y;
	pl->raw_c = b->raw_c;
	pl->wrap_row = 0xff;
}

static void put_input(struct list *l, const struct h264_slice *s)
{
	const struct h264_buffers *b = &s->buf;

	put(l, EFE_GEOM, s->first_row << 24 | s->last_row << 8 |
			 bits(mbs(s->width) - 1, 8, 0));
	put(l, EFE_COEF_BA, SRAM_COEF);
	put(l, EFE_RAWY_SBA, b->raw_y);
	put(l, EFE_RAWC_SBA, b->raw_c);
	put(l, EFE_RAWV_SBA, b->raw_v);
	put(l, EFE_RAW_STRD, b->raw_stride_y << 16 | bits(b->raw_stride_c, 16, 0));
	put(l, EFE_TOPMV_BA, SRAM_TOPMV);
	put(l, EFE_TOPPA_BA, SRAM_TOPPA);
	put(l, EFE_MECHN_BA, SRAM_ME_CHAIN);
	put(l, EFE_MAUCHN_BA, SRAM_MAU_CHAIN);
	put(l, EFE_DBLKCHN_BA, SRAM_DBLK_CHAIN);
	put(l, EFE_SDECHN_BA, SRAM_SDE_CHAIN);
	put(l, EFE_RAW_DBA, SRAM_RAW);
}

static void put_regions(struct list *l, const struct h264_slice *s)
{
	const struct h264_region *r = s->region;
	int i, k;

	put(l, EFE_ROI_MAX_QP, s->tex.qp_max);
	for (i = 0; i < 2; i++, r += 4) {
		uint32_t v = 0;

		for (k = 0; k < 4; k++)
			v |= (bits(r[k].on, 1, 0) | bits(r[k].relative, 1, 1) |
			      bits(r[k].qp, 6, 2)) << 8 * k;
		put(l, EFE_ROI_INFO(i), v);
	}
	for (i = 0; i < 8; i++)
		put(l, EFE_ROI_POS(i), s->region[i].corners);
}

static uint32_t four_qps(const uint8_t *q)
{
	return bits(q[0], 6, 0) | bits(q[1], 6, 8) | bits(q[2], 6, 16) | bits(q[3], 6, 24);
}

static void put_texture(struct list *l, const struct h264_slice *s)
{
	const struct h264_texture *t = &s->tex;
	int i;

	put(l, EFE_QP_GEN_TAB, bits(t->map_words, 11, 20) | 0xc5800 | (uint32_t)t->tab_en << 31);
	put(l, EFE_CQP_OFST, bits(s->chroma_qp_offset, 5, 0));
	put(l, EFE_SSAD, 0);
	put(l, EFE_DCS, 0x400000 | bits(s->dcs_en, 1, 16) | bits(s->dcs_val, 4, 24));
	put(l, EFE_QPG_CTRL,
	    t->en | t->r74_1 << 1 | t->r74_2 << 2 | s->row.row_shift << 4 |
	    t->row_rc_7 << 7 | t->qp << 8 | t->r74_14 << 14 | t->qp_min << 16 |
	    t->map_en << 22 | t->r74_23 << 23 | (uint32_t)t->qp_max << 24 |
	    (uint32_t)t->row_rc_30 << 30 | (uint32_t)s->row.mode << 31);
	put(l, EFE_CRP_CTRL,
	    bits(t->level[0], 3, 0) | bits(t->level[1], 3, 4) | bits(t->level[2], 4, 8) |
	    bits(t->level[3], 3, 12) | bits(t->level[4], 3, 16));
	for (i = 0; i < 3; i++)
		put(l, EFE_CRP_THR(i), t->thr[i]);
	put(l, EFE_CRP_THR(3), t->thr3);
	for (i = 0; i < 2; i++)
		put(l, EFE_CRP_MB_OFST(i), four_qps((const uint8_t *)t->offset + 4 * i));
}

/* n fields of three bits */
static uint32_t levels(const uint8_t *v, int n)
{
	uint32_t r = 0;

	while (n--)
		r = r << 3 | (v[n] & 7);
	return r;
}

static void put_motion(struct list *l, const struct h264_slice *s)
{
	const struct h264_motion *m = &s->motion;
	int i;

	put(l, EFE_SAS_CTRL,
	    bits(m->sw[1], 1, 0) | bits(m->sw[2], 1, 1) | bits(m->sw[3], 1, 2) |
	    bits(m->shift, 3, 3) | bits(m->avg[0], 1, 6) | bits(m->avg[1], 1, 7) |
	    bits(m->avg[2], 1, 8) | bits(m->avg[3], 1, 9) | bits(m->r10, 1, 10) |
	    bits(m->r11, 1, 11) | bits(m->r12, 2, 12) | bits(m->en, 1, 14) |
	    bits(s->filter.en, 1, 15) | m->r16 << 16 | (uint32_t)m->r24 << 24);
	put(l, EFE_SAS_CLASS_QP,
	    bits(m->qp0, 6, 0) | bits(m->qp0_en, 1, 6) | bits(m->qp1, 6, 8) |
	    bits(m->qp1_en, 1, 14) | bits(m->qp2, 6, 16) | bits(m->qp2_en, 1, 22) |
	    bits(m->qp3, 6, 24) | bits(m->qp3_en, 1, 30));
	put(l, EFE_SAS_LEVEL(0), levels(m->level, 10));
	put(l, EFE_SAS_LEVEL(1), levels(m->level + 10, 10));
	put(l, EFE_SAS_LEVEL(2), levels(m->level + 20, 4) | (uint32_t)m->r_d0 << 24);
	put(l, EFE_SAS_THR(0), m->thr[0]);
	put(l, EFE_SAS_THR(1), m->thr[1]);
	for (i = 0; i < 3; i++)
		put(l, EFE_SAS_COUNT(i), m->count[i] | (uint32_t)m->count[i + 3] << 16);
}

static void put_still(struct list *l, const struct h264_motion *m)
{
	int i;

	put(l, EFE_SAS_THDG2, bits(m->still_on, 1, 0) | bits(m->still_mode, 2, 1) |
			      bits(m->still_map_en, 1, 3) | bits(m->still_val, 7, 8));
	for (i = 0; i < 6; i += 2)
		put(l, EFE_SAS_MB_OFST(i / 2),
		    m->still_a[i] | m->still_a[i + 1] << 8 | m->still_b[i] << 16 |
		    (uint32_t)m->still_b[i + 1] << 24);
	put(l, EFE_SAS_QP, four_qps(m->still_qp));
	put(l, EFE_SAS_STILL(0),
	    bits(m->still_lim[0], 4, 0) | bits(m->still_lvl0[0], 3, 4) |
	    bits(m->still_lvl0[1], 3, 8) | bits(m->still_thr[1], 10, 11) |
	    bits(m->still_thr[0], 10, 21));
	put(l, EFE_SAS_STILL(1),
	    bits(m->still_lim[1], 4, 0) | bits(m->still_lvl1[0], 3, 8) |
	    bits(m->still_lvl1[1], 3, 12) | bits(m->still_lvl1[2], 3, 16) |
	    bits(m->still_thr[2], 10, 20));
	put(l, EFE_SAS_STILL(2),
	    bits(m->still_lim[2], 4, 0) | bits(m->still_lvl2[0], 3, 8) |
	    bits(m->still_lvl2[1], 3, 12) | bits(m->still_lvl2[2], 3, 16) |
	    bits(m->still_thr[3], 10, 20));
}

static void put_row_rc(struct list *l, const struct h264_slice *s)
{
	const struct h264_row_rc *r = &s->row;
	uint32_t p = IS_T21 ? 1 : s->type;
	const uint8_t *q = r->step;
	int i;

	put(l, EFE_ROW_SIZE, bits(r->unit_r39a, 14, 14) | bits(r->unit_mbs, 14, 0));
	for (i = 0; i < 3; i++)
		put(l, EFE_ROW_BITS(i), r->bits[i]);
	put(l, EFE_ROW_TARGET, bits(r->target, 31, 0));
	for (i = 0; i < 5; i++, q += 3)
		put(l, EFE_ROW_STEP(i), bits(q[0], 6, 0) | bits(q[1], 6, 6) | bits(q[2], 6, 12));
	q = r->qp;
	put(l, EFE_ROW_QP(0), bits(q[0], 6, 0) | bits(q[1], 6, 6) | bits(q[2], 6, 12) |
			      bits(q[3], 6, 18));
	put(l, EFE_ROW_QP(1), bits(q[4], 6, 0) | bits(q[5], 6, 6));
	put(l, EFE_ROW_QP(2), bits(q[6], 6, 0) | bits(q[7], 6, 6));
	put(l, EFE_ROW_THR(0), r->thr[0]);
	put(l, EFE_ROW_THR(1), r->thr[1]);
	put(l, EFE_ROW_R16C, bits(r->r16c, 23, 0));
	put(l, EFE_ROW_BU, bits(r->unit_count, 14, 1) | bits(r->mode, 1, 0));
	put(l, EFE_ROW_CTRL, bits(r->mode >> 1, 1, 0) | bits(r->rows, 7, 1) |
			     bits(r->r12c_8, 1, 8) | (r->target ? bits(p, 1, 10) : 0));
}

static void put_vdma(struct list *l, const struct h264_slice *s)
{
	const struct h264_buffers *b = &s->buf;

	put(l, VDMA_UNLK, s->height << 14 | s->width | 0x20000000 |
			  (uint32_t)s->ref_plain << 27);
	put(l, VDMA_TASKRG, b->vdma[0]);
	put(l, VDMA_TASKST, b->vdma[1]);
	put(l, VDMA_STRIDE, b->vdma_stride_c << 16 | bits(b->vdma_stride_y, 16, 0));
	put(l, VDMA_REF_Y, b->ref_y);
	put(l, VDMA_REF_C, b->ref_c);
	put(l, VDMA_REF_STRIDE, strides(mbs(s->width), 2));
	put(l, VDMA_R20, b->vdma[2]);
	put(l, VDMA_R24, b->vdma[3]);
	put(l, VDMA_REF2_Y, b->ref2_y);
	put(l, VDMA_REF2_C, b->ref2_c);
	put(l, VDMA_LOCK, 0x20);
}

static void put_search(struct list *l, const struct h264_slice *s, const struct planes *pl)
{
	const struct h264_search *m = &s->search;
	int w = IS_T21 ? mbs(s->width) * 16 : s->width;
	/*
	 * The decoder predicts from whole macroblocks.  The original has s->height
	 * here on T23, and the last row drifts until the next IDR.
	 */
	int h = mbs(s->height) * 16;

	put(l, MCE_CHN_BA, SRAM_ME_CHAIN);
	put(l, MCE_TMV_BA, SRAM_TOPMV);
	put(l, MCE_CHN_SYNC, SCH_SYNC(0));
	put(l, MCE_FRM_SIZE, (uint32_t)(h - 1) << 16 | bits(w - 1, 16, 0) |
			     bits(m->edge_left, 1, 14) | bits(m->edge_right, 1, 15) |
			     bits(m->edge_top, 1, 30) | (uint32_t)m->edge_bottom << 31);
	put(l, MCE_FRM_STRD, strides(mbs(s->width), 1));
	put(l, MCE_COMP_CTRL, 0x800a8021);
	put(l, MCE_ESTI_CTRL, 0x4000008 | bits(m->half_range, 2, 12) |
			      bits(m->quarter_range, 2, 14) | m->step_max << 16 |
			      bits(m->scale, 2, 24) | (uint32_t)m->lambda_shift << 28);
	put(l, MCE_MRGI, 0);
	put(l, MCE_MVR, bits(m->mv_max_x, 14, 2) | m->mv_max_y << 18);
	put(l, MCE_REF_Y, pl->ref_y);
	put(l, MCE_REF_C, pl->ref_c);
	put(l, MCE_RAW_Y, pl->raw_y);
	put(l, MCE_RAW_C, pl->raw_c);
	put(l, MCE_REF2_Y, s->buf.ref2_y);
	put(l, MCE_REF2_C, s->buf.ref2_c);
	put(l, MCE_SLC_SPOS, 0);
	put(l, MCE_FSC, m->still_period_x | m->still_period_y << 8 | m->still_limit_x << 16 |
			bits(m->still_limit_y, 7, 24) | bits(m->still_mode, 1, 30) |
			(uint32_t)m->still_en << 31);
	put(l, MCE_R7C, bits(m->r7c_0, 12, 0) | bits(m->r7c_16, 12, 16));
	put(l, MCE_GLB_CTRL,
	    1 | bits(m->merge, 1, 4) | bits(m->chroma, 1, 5) | bits(m->ref2, 1, 6) |
	    (s->ref_plain ? 0 : 1 << 7) | bits(m->skip_mode, 1, 8) | bits(m->r0_9, 1, 9) |
	    bits(m->r0_10, 1, 10) | bits(m->r0_11, 3, 11) | pl->wrap_row << 14 |
	    bits(m->r0_22, 1, 22) | bits(m->r0_23, 4, 23) | bits(m->r0_27, 4, 27));
}

/* The last of the four must not run over into the neighbour. */
static uint32_t nibbles4(const uint8_t *v)
{
	return v[0] | v[1] << 4 | v[2] << 8 | bits(v[3], 4, 12);
}

static uint32_t nibbles8(const uint8_t *v)
{
	uint32_t r = 0;
	int i;

	for (i = 0; i < 8; i++)
		r |= bits(v[i], 4, 4 * i);
	return r;
}

static void put_mode(struct list *l, const struct h264_slice *s)
{
	const struct h264_mode *m = &s->mode;
	int mb_w = mbs(s->width), mb_h = mbs(s->height);
	bool intra = s->type == H264_SLICE_I;

	put(l, VMAU_GBL_RUN, 4);	/* reset */
	put(l, VMAU_VIDEO_TYPE, (intra ? 0x1b00 : 0xb00) | bits(m->type_mask, 17, 14) |
				(uint32_t)s->tse << 31);
	put(l, VMAU_NCCHN_ADDR, SRAM_MAU_CHAIN);
	put(l, VMAU_ENC_DONE, SRAM_END_WORD);
	put(l, VMAU_DEC_DONE, SCH_SYNC(1));
	put(l, VMAU_Y_GS, bits(mb_h, 10, 20) | bits(mb_w, 10, 4));
	put(l, VMAU_GBL_CTR, 0x1000001 | bits(m->type_mask >> 17, 2, 25));
	put(l, VMAU_DEADZONE, bits(s->dead_zone[0], 8, 0) | bits(s->dead_zone[1], 8, 8) |
			      bits(s->dead_zone[2], 8, 16) | s->dead_zone[3] << 24);
	put(l, VMAU_DEADZONE2, bits(m->cost[0], 6, 0) | bits(m->cost[1], 6, 6) |
			       bits(m->cost[2], 6, 12) | bits(m->cost[3], 6, 18) |
			       bits(m->cost[4], 6, 24));
	put(l, VMAU_TOP_BASE, SRAM_TOPPA);
	put(l, VMAU_MD_CFG0, intra | bits(s->type, 1, 1) | bits(s->search.ref2, 1, 14) |
			     bits(s->search.skip_mode, 1, 15) | bits(mb_w - 1, 8, 16) |
			     (uint32_t)(mb_h - 1) << 24);
	put(l, VMAU_MD_CFG1,
	    bits(m->ipmy_bias_en, 1, 0) | bits(m->ipmc_bias_en, 1, 1) |
	    bits(m->cost_bias_en, 1, 2) | bits(m->csse_bias_en, 1, 3) |
	    bits(m->jm_lambda2_en, 1, 4) | bits(m->inter_nei_en, 1, 5) |
	    bits(m->skip_bias_en, 2, 6) | bits(m->lmd_bias_en, 1, 8) |
	    bits(m->info_en, 1, 9) | bits(m->dcm_en, 1, 10) | bits(m->mvds_all, 1, 12) |
	    bits(m->mvds_abs, 1, 13) | bits(m->mvs_all, 1, 14) | bits(m->mvs_abs, 1, 15) |
	    bits(m->l0_bias, 4, 16) | bits(m->skip_bias, 4, 20) | bits(m->i4_bias, 4, 24) |
	    (uint32_t)m->i16_bias << 28);
	put(l, VMAU_MD_CFG2,
	    bits(m->ipm_bias[0], 4, 0) | bits(m->ipm_bias[1], 4, 4) |
	    bits(m->ipm_bias[2], 4, 8) | bits(m->ipm_bias_qp[0], 6, 12) |
	    bits(m->ipm_bias_qp[1], 6, 18) | (uint32_t)m->fbc_ep << 24);
	put(l, VMAU_MD_CFG3,
	    bits(m->csse_bias[0], 4, 0) | bits(m->csse_bias[1], 4, 4) |
	    bits(m->csse_bias[2], 4, 8) | bits(m->csse_bias_qp[0], 6, 12) |
	    bits(m->csse_bias_qp[1], 6, 18) | bits(m->lmd_bias, 4, 24) |
	    bits(m->sw[6], 1, 28) | bits(m->sw[7], 1, 29) | bits(m->sw[3], 1, 30) |
	    (uint32_t)m->sw[4] << 31);
	put(l, VMAU_MD_CFG4, bits(m->ysse_thr, 24, 0) | bits(m->r4_24, 4, 24) |
			     (uint32_t)m->r4_28 << 28);
	put(l, VMAU_MD_CFG5, bits(m->csse_thr, 24, 0) | bits(s->chroma_qp_offset, 5, 24) |
			     bits(m->sw[0], 1, 29) | bits(m->sw[1], 1, 30) |
			     (uint32_t)m->sw[2] << 31);
	put(l, VMAU_MD_CFG6, bits(m->dcm_param, 24, 0) | bits(m->r6_24, 4, 24) |
			     (uint32_t)m->r6_28 << 28);
	put(l, VMAU_MD_CFG7, bits(m->size_x, 4, 0) | bits(m->size_y, 4, 4) |
			     bits(m->iw_thr, 9, 8) | bits(s->tex.qp, 6, 17) |
			     bits(s->alpha_offset, 8, 23) | (uint32_t)m->sw[5] << 31);
	put(l, VMAU_MD_CFG8, bits(m->mvr_thr1, 15, 0) | m->mvr_thr2 << 15);
	put(l, VMAU_MD_CFG9, bits(m->mvr_thr3, 20, 0) | bits(s->beta_offset, 8, 20));
}

/* The coder's contexts whose costs the mode decision needs. */
struct ctx_run {
	uint16_t first, count;
};

/* mb_type, intra modes, cbp, vectors */
static const struct ctx_run ctx_mode[2][4] = {
	{ { 3, 10 }, { 73, 12 }, { 64, 6 }, { 40, 14 } },
	{ { 14, 10 }, { 73, 12 }, { 64, 6 }, { 40, 14 } },
};

/* flags, map, last and levels for each kind of block, the 8x8 one last */
static const struct ctx_run ctx_coef[] = {
	{ 85, 4 }, { 105, 15 }, { 166, 15 }, { 227, 10 },
	{ 89, 4 }, { 120, 14 }, { 181, 14 }, { 237, 10 },
	{ 93, 4 }, { 134, 15 }, { 195, 15 }, { 247, 10 },
	{ 97, 4 }, { 149, 3 }, { 210, 3 }, { 257, 9 },
	{ 101, 4 }, { 152, 14 }, { 213, 14 }, { 266, 10 },
	{ 402, 34 },
};

static void put_ctx_runs(struct list *l, uint32_t reg, const uint8_t *ctx,
			 const struct ctx_run *r, unsigned n)
{
	unsigned i;

	for (; n--; r++)
		for (i = 0; i < r->count; i++)
			put(l, reg, ctx[r->first + i]);
}

static void put_mode_tables(struct list *l, const struct h264_slice *s)
{
	const struct h264_mode *m = &s->mode;
	uint32_t v = 0;
	int i;

	put(l, VMAU_R194, 0x2000000 | bits(s->motion.shift, 4, 21) | bits(m->r194 >> 3, 3, 26) |
			  (s->filter.en || s->motion.sw[1] || s->motion.sw[2] ? 1 << 29 : 0) |
			  ((s->motion.en & 1) || (m->r194 & 2) ? 1u << 31 : 0));
	if (!IS_T21) {
		put(l, VMAU_R1E0, 0x400000);
		put(l, VMAU_R1E4, 0x400000);
	}
	put(l, VMAU_ACMASK, m->ac_mask << 14 | 2);
	for (i = 0; i < 40; i++)
		put(l, VMAU_LAMBDA, m->lambda[i]);
	put_ctx_runs(l, VMAU_CTX, s->ctx, ctx_mode[s->type != H264_SLICE_I], 4);
	put_ctx_runs(l, VMAU_COEF_CTX, s->ctx, ctx_coef, sizeof(ctx_coef) / sizeof(ctx_coef[0]));

	for (i = 0; i < 12; i++)
		v |= bits(m->c0_bit[i], 1, i);
	for (i = 0; i < 4; i++)
		v |= bits(m->c0_val[i], 4, 12 + 4 * i);
	put(l, VMAU_R1C0, v | bits(m->c0_28, 1, 28) | bits(m->c0_29, 1, 29) |
			  bits(s->motion.sw[0], 1, 30));
	put(l, VMAU_R1C4, nibbles8(m->c4));
	put(l, VMAU_R1C8, nibbles8(m->c8));
	for (i = 0, v = 0; i < 6; i++)
		v |= bits(m->cc[i], 4, 4 * i);
	put(l, VMAU_R1CC, v);
	put(l, VMAU_R1D0, nibbles4(m->d0) | nibbles4(m->d0 + 4) << 16);
	put(l, VMAU_R1D4, nibbles4(m->d4) | nibbles4(m->d4 + 4) << 16);
}

/* The unit takes the 8x8 matrices as four 4x4 blocks. */
static const uint8_t *scaling_at(const uint8_t *m, unsigned i)
{
	unsigned block = i / 16, x = i % 4, y = i % 16 / 4;

	return m + (block / 2 * 4 + y) * 8 + block % 2 * 4 + x;
}

static void put_scaling(struct list *l, const struct h264_slice *s)
{
	unsigned t, i;

	for (t = 0; t < 2; t++)
		for (i = 0; i < 64; i += 2)
			put(l, VMAU_QUANT + t * 128 + i * 2,
			    bits(0x1000 / *scaling_at(s->scaling[t], i), 12, 0) |
			    bits(0x1000 / *scaling_at(s->scaling[t], i + 1), 12, 12));
	for (t = 0; t < 2; t++)
		for (i = 0; i < 64; i += 4)
			put(l, VMAU_DEQUANT + t * 64 + i,
			    bits(*scaling_at(s->scaling[t], i), 6, 0) |
			    bits(*scaling_at(s->scaling[t], i + 1), 6, 6) |
			    bits(*scaling_at(s->scaling[t], i + 2), 6, 12) |
			    bits(*scaling_at(s->scaling[t], i + 3), 6, 18));
	put(l, VMAU_GBL_RUN, 1);
}

static void put_deblock(struct list *l, const struct h264_slice *s)
{
	put(l, DBLK_PARA, (s->deblock ? 0 : 1 << 17) | bits(s->beta_offset + 12, 5, 8) |
			  bits(s->alpha_offset + 12, 5, 0));
	put(l, DBLK_TRIG, 8);
}

/* The coder's form of a state: the four ranges of the less probable symbol
 * minus two, the lowest with the more probable symbol below it. */
static uint32_t sde_state(uint8_t pre)
{
	bool mps = pre > 63;
	const uint8_t *r = h264_range_lps[mps ? pre - 64 : 63 - pre];

	return (uint32_t)(r[3] - 2) << 24 | (r[2] - 2) << 16 | (r[1] - 2) << 8 |
	       (r[0] - 2) << 1 | mps;
}

static void put_cabac(struct list *l, const struct h264_slice *s)
{
	unsigned i;

	put(l, SDE_STAT, 0);
	put(l, SDE_GL_CTRL, 0x11);
	put(l, SDE_SL_GEOM, (uint32_t)mbs(s->height) << 24 | bits(mbs(s->width), 8, 16) |
			    s->first_row << 8);
	put(l, SDE_CODEC_ID, 2);
	put(l, SDE_CFG0, 3);
	put(l, SDE_CFG1, (s->type + 1) | s->slice_start << 4 | s->search.skip_mode << 5 |
			 s->search.ref2 << 6 | s->qp << 8);
	put(l, SDE_CFG2, SRAM_SDE_CHAIN);
	put(l, SDE_CFG3, SCH_SYNC(3));
	put(l, SDE_CFG4, s->buf.stream);
	if (!IS_T21)
		put(l, SDE_CFG5, 0x400000);
	for (i = 0; i < H264_CTX_COUNT; i++)
		put(l, SDE_CTX + 4 * i, sde_state(s->ctx[i]));
	put(l, SDE_SL_CTRL, 2);
}

/*
 * Two words per unit of the rate control inside the picture. A unit is two
 * macroblocks wide; with an odd width the last one of a row has only one.
 */
static void copy_units(const struct h264_slice *s)
{
	const struct h264_row_rc *r = &s->row;
	uint32_t *dst = s->buf.row_in_v;
	const uint32_t *mb = r->mb_cost;
	unsigned per_row = (s->mb_w + 1) / 2;
	unsigned per_target = per_row << ((r->row_shift - 1) & 31);
	unsigned i;

	for (i = 0; i < r->unit_count; i++) {
		bool single = (s->mb_w & 1) && i % per_row == per_row - 1;

		*dst++ = bits(mb[0], 15, 0) | bits(mb[1], 15, 16) | 0x8000 |
			 (single ? 0 : 1u << 31);
		*dst++ = bits(r->targets[i / per_target], 31, 0) |
			 (uint32_t)(i % per_target == per_target - 1) << 31;
		mb += single ? 1 : 2;
	}
}

/* Rows only: the target goes into the second word, the first stays. */
static void copy_rows(const struct h264_slice *s)
{
	uint32_t *dst = s->buf.row_in_v;
	unsigned i;

	for (i = 0; i < s->row.rows; i++)
		dst[2 * i + 1] = s->row.targets[i] | 1u << 31;
}

static void put_tables(struct list *l, const struct h264_slice *s)
{
	const struct h264_buffers *b = &s->buf;
	int mb_w = mbs(s->width), mb_h = mbs(s->height);

	put(l, TAB_CTRL, (mb_w - 1) | (mb_h - 1) << 8 | bits(s->tex.map_en, 1, 17) |
			 (s->width <= 528 ? 1 << 18 : 0) | (IS_T21 ? 0 : s->tab_r19 << 19));
	put(l, TAB_STREAM, b->stream_tab & TAB_ALIGN);

	/* T21 goes by the target, T23 by the kind of picture */
	if (s->row.mode & 3 && (IS_T21 ? s->row.target != 0 : s->type != H264_SLICE_I)) {
		if (s->row.mode & 1)
			copy_units(s);
		else
			copy_rows(s);
		put(l, TAB_ROW_IN, b->row_in & TAB_ALIGN);
	}
	if (s->row.mode)
		put(l, TAB_ROW_IN2, b->row_in & TAB_ALIGN);

	if (s->tex.map_en)
		memcpy(b->mb_qp_v, s->tex.map, s->tex.map_words * 4);
	if (s->motion.still_map_en)
		memcpy(b->still_v, s->motion.still_map, s->motion.still_words * 4);
	if (s->motion.en)
		memcpy(b->motion_v, s->motion.map, (s->mb_w * s->mb_h + 1) / 2 * 4);

	put(l, TAB_MB_QP, b->mb_qp & TAB_ALIGN);
	put(l, TAB_R4C, b->r4c & TAB_ALIGN);
	put(l, TAB_MOTION, b->motion & TAB_ALIGN);
	put(l, TAB_STILL, b->still & TAB_ALIGN);
	put(l, TAB_R54, b->r54 & TAB_ALIGN);
	put(l, TAB_R40, s->tab_r40);
	put(l, TAB_R24, 1);
}

/* Which block waits for which. */
static void put_scheduler(struct list *l, const struct h264_slice *s)
{
	uint32_t p = bits(s->type, 1, 0), reg;

	for (reg = SCH_SCHC; reg <= SCH_CH_LAST; reg += 4)
		put(l, reg, 0);
	put(l, SCH_SCHC, 0x8080400 | p << 2);
	put(l, SCH_BND, 0x97850f02 | p);
}

static void put_output(struct list *l, const struct h264_slice *s, const struct planes *pl)
{
	put(l, DDMA_GEOM, s->height << 14 | s->width | pl->wrap_flags |
			  (uint32_t)s->share.en << 30 | (uint32_t)s->ddma_r28 << 28);
	put(l, DDMA_Y, pl->write_y);
	put(l, DDMA_C, pl->write_c);
	put(l, DDMA_STRIDE, strides(mbs(s->width), 2));
	put(l, DDMA_BASE_Y, pl->base_y);
	put(l, DDMA_BASE_C, pl->base_c);
	put(l, DDMA_END_Y, pl->end_y);
	put(l, DDMA_END_C, pl->end_c);
	put(l, DDMA_CTRL, 0x20);
}

static void put_filter(struct list *l, const struct h264_slice *s, const struct planes *pl)
{
	const struct h264_filter *f = &s->filter;
	const struct h264_buffers *b = &s->buf;

	put(l, IPF_SIZE, bits(s->height - 1, 12, 16) | bits(s->width - 1, 12, 0));
	put(l, IPF_RAW_Y, b->raw_y);
	put(l, IPF_RAW_C, b->raw_c);
	put(l, IPF_REF_Y, pl->ref_y);
	put(l, IPF_REF_C, pl->ref_c);
	put(l, IPF_BASE_Y, pl->raw_y);
	put(l, IPF_BASE_C, pl->raw_c);
	put(l, IPF_STRIDE, bits(b->raw_stride_y, 16, 0) | b->raw_stride_c << 16);
	put(l, IPF_R1C, f->r1c);
	put(l, IPF_R20, bits(f->r20_16, 14, 16) | bits(f->r20_0, 14, 0));
	put(l, IPF_CTRL,
	    1 | bits(f->r1, 1, 1) | bits(f->r2, 2, 2) | bits(f->r4, 1, 4) |
	    (s->ref_plain ? 0 : 1 << 5) | bits(f->en, 1, 6) | bits(f->r7, 1, 7) |
	    pl->wrap_row << 8 | (b->raw_format == 8 ? 1 << 17 : 0) |
	    (IS_T21 ? 0 : f->r18 << 18));
}

/* The last word starts the picture. */
static void put_start(struct list *l, const struct h264_slice *s)
{
	uint32_t v = 0x23 | s->buf.raw_format | bits(s->type, 1, 4) |
		     bits(s->buf.raw_r29e, 1, 6) | bits(s->qp, 6, 8) |
		     bits(s->fmvp, 1, 30) | (uint32_t)s->tse << 31;

	if (s->height & 15)
		v |= 1 << 7;
	/* T23 reads the picture from the sensor's line buffer at such an address */
	if (!IS_T21 && s->buf.raw_y >> 31 && s->width & 0x7f)
		v |= 1 << 29;
	put_last(l, EFE_CTRL, v);
}

unsigned h264_list(uint32_t *list, const struct h264_slice *s)
{
	struct list l = { list };
	struct planes pl = { 0 };

	shared_planes(&pl, s);
	if (!s->share.en)
		separate_planes(&pl, s);	/* T23 keeps the flags, they have no effect */

	if (IS_T21)
		put(&l, HELIX_RC0000, 0);
	put_input(&l, s);
	put_regions(&l, s);
	put_texture(&l, s);
	put_motion(&l, s);
	put_still(&l, &s->motion);
	if (s->row.mode)
		put_row_rc(&l, s);
	if (!IS_T21) {
		put(&l, EFE_R170, 0x330);
		put(&l, EFE_R174, 0x80000330);
	}
	put_vdma(&l, s);
	if (s->type != H264_SLICE_I)
		put_search(&l, s, &pl);
	put_mode(&l, s);
	put_mode_tables(&l, s);
	put_scaling(&l, s);
	put_deblock(&l, s);
	put_cabac(&l, s);
	put_tables(&l, s);
	put_scheduler(&l, s);
	put_output(&l, s, &pl);
	put_filter(&l, s, &pl);
	put_start(&l, s);
	return (l.p - list) / 2;
}
