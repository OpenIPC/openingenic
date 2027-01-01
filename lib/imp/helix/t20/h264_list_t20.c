/* SPDX-License-Identifier: MIT */
/*
 * One H.264 picture as a register list for the encoder of T10 and of T20.
 * The unit's own DMA works the list off in the order given here; some
 * registers appear more than once, so the order matters.
 */
#include <stdbool.h>

#include "cabac_tab.h"
#include "helix_t20.h"
#include "helix_t20_regs.h"
#include "h264_parts.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const struct h264_sram sram_t10 = {
	HELIX_BASE + 0xc4000, HELIX_BASE + 0xc4400, HELIX_BASE + 0xc5000,
	HELIX_BASE + 0xc4800, HELIX_BASE + 0xc4c00, HELIX_BASE + 0xc5200,
};

const struct h264_sram h264_sram_t20 = {
	SRAM_TOPMV, SRAM_TOPPA, SRAM_ME_CHAIN,
	SRAM_MAU_CHAIN, SRAM_DBLK_CHAIN, SRAM_SDE_CHAIN,
};

void h264_put_input(struct list *l, const struct h264_slice *s,
		    const struct h264_sram *m)
{
	const struct h264_buffers *b = &s->buf;

	put(l, HELIX_RC0000, 0);
	put(l, EFE_GEOM, (uint32_t)s->first_row << 24 | s->last_row << 8 | bits(s->mb_w - 1, 8, 0));
	put(l, EFE_COEF_BA, SRAM_COEF);
	put(l, EFE_RAWY_SBA, b->raw_y);
	put(l, EFE_RAWC_SBA, b->raw_c);
	put(l, EFE_RAWV_SBA, b->raw_v);
	put(l, EFE_RAW_STRD, b->raw_stride_y << 16 | bits(b->raw_stride_c, 16, 0));
	put(l, EFE_TOPMV_BA, m->top_mv);
	put(l, EFE_TOPPA_BA, m->top_pa);
	put(l, EFE_MECHN_BA, m->me);
	put(l, EFE_MAUCHN_BA, m->mau);
	put(l, EFE_DBLKCHN_BA, m->dblk);
	put(l, EFE_SDECHN_BA, m->sde);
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

/* one QP per macroblock, four in a word */
static void put_qp_table(struct list *l, const struct h264_slice *s)
{
	const struct h264_texture *t = &s->tex;
	uint32_t i;

	put(l, EFE_QP_GEN_TAB, t->map_words << 21 | SRAM_QP_TAB | (uint32_t)t->map_en << 31);
	if (t->map_en)
		for (i = 0; i < t->map_words; i++)
			put(l, SRAM_QP_TAB + 4 * i, t->map[i]);
	put(l, EFE_CQP_OFST, bits(s->chroma_qp_offset, 5, 0));
}

void h264_put_statistics(struct list *l, const struct h264_slice *s)
{
	put(l, EFE_SSAD, 0);
	put(l, EFE_DCS, 0x400000 | bits(s->dcs_en, 1, 16) | bits(s->dcs_val, 4, 24));
}

/*
 * The interpolation of T20 is programmable. For each position of a vector in
 * quarter samples, x + 4 * y: how its one or two passes run, and their taps.
 * A second pass is there if bit 31 of the second word is set. Luma has the
 * filters of H.264 8.4.2.2.1, the filter for the colours is built in.
 */
static const uint32_t luma_ctrl[16][2] = {
	{ 0x00000000, 0x00000000 }, { 0x80100506, 0x00000000 },
	{ 0x80100500, 0x00000000 }, { 0x80100507, 0x00000000 },
	{ 0x81100506, 0x00000000 }, { 0x8c100500, 0x8d100506 },
	{ 0x80100500, 0x81000a06 }, { 0x8c100501, 0x8d100506 },
	{ 0x81100500, 0x00000000 }, { 0x81100500, 0x80000a06 },
	{ 0x80100500, 0x81000a00 }, { 0x81100500, 0x80000a07 },
	{ 0x81100507, 0x00000000 }, { 0x8c100500, 0x8d100507 },
	{ 0x80100500, 0x81000a07 }, { 0x8c100501, 0x8d100507 },
};

static const uint32_t chroma_ctrl[16][2] = {
	[2] = { 0x80040300 }, [8] = { 0x81040300 }, [10] = { 0x80000000, 0x81200600 },
};

#define TAPS(a, b, c, d) \
	(((a) & 0xff) | ((b) & 0xff) << 8 | ((c) & 0xff) << 16 | (uint32_t)((d) & 0xff) << 24)

static void put_interpolation(struct list *l)
{
	static const uint32_t none[2] = { 0, 0 }, whole[2] = { TAPS(1, 0, 0, 0), 0 };
	static const uint32_t six[2] = { TAPS(1, -5, 20, 20), TAPS(-5, 1, 0, 0) };
	int p;

	for (p = 0; p < 16; p++) {
		const uint32_t *first = p ? six : whole;
		const uint32_t *second = luma_ctrl[p][1] >> 31 ? six : none;

		put(l, MCE_LUMA_CTRL(p, 0), luma_ctrl[p][0]);
		put(l, MCE_LUMA_CTRL(p, 1), luma_ctrl[p][1]);
		put(l, MCE_LUMA_TAP(p, 0), first[0]);
		put(l, MCE_LUMA_TAP(p, 1), first[1]);
		put(l, MCE_LUMA_TAP(p, 2), second[0]);
		put(l, MCE_LUMA_TAP(p, 3), second[1]);
	}
	for (p = 0; p < 16; p++) {
		put(l, MCE_CHROMA_CTRL(p, 0), chroma_ctrl[p][0]);
		put(l, MCE_CHROMA_CTRL(p, 1), chroma_ctrl[p][1]);
		put(l, MCE_CHROMA_TAP(p, 0), p ? 0 : 1);
		put(l, MCE_CHROMA_TAP(p, 1), 0);
	}
}

void h264_put_search_t20(struct list *l, const struct h264_slice *s, uint32_t esti)
{
	const struct h264_search *m = &s->search;
	uint32_t mb_w = (s->width + 15) / 16;

	put(l, MCE_CHN_BA, SRAM_ME_CHAIN);
	put(l, MCE_TMV_BA, SRAM_TOPMV);
	put(l, MCE_CHN_SYNC, SCH_SYNC(0));
	/*
	 * The decoder predicts from whole macroblocks.  The original has s->height
	 * here.  T20 gives whole ones, but on T30 the last row drifts until the next IDR.
	 */
	put(l, MCE_FRM_SIZE, (uint32_t)(((s->height + 15) & ~15) - 1) << 16 | bits(s->width - 1, 16, 0) |
			     bits(m->edge_left, 1, 14) | bits(m->edge_right, 1, 15) |
			     bits(m->edge_top, 1, 30) | (uint32_t)m->edge_bottom << 31);
	put(l, MCE_FRM_STRD, mb_w << 20 | bits(mb_w * 16, 16, 0));
	put(l, MCE_COMP_CTRL, 0x800a8021);
	put(l, MCE_ESTI_CTRL, esti | bits(m->half_range, 2, 12) |
			      bits(m->quarter_range, 2, 14) | m->step_max << 16 |
			      bits(m->scale, 2, 24) | (uint32_t)m->lambda_shift << 28);
	put(l, MCE_MRGI, 0);
	put(l, MCE_MVR, bits(m->mv_max_x, 14, 2) | m->mv_max_y << 18);
	put(l, MCE_REF_Y_T20, s->buf.ref_y);
	put(l, MCE_REF_C_T20, s->buf.ref_c);
	put_interpolation(l);
	put(l, MCE_SLC_SPOS, 0);
	put(l, MCE_FSC, m->still_period_x | m->still_period_y << 8 | m->still_limit_x << 16 |
			bits(m->still_limit_y, 7, 24) | (uint32_t)m->still_en << 31);
	put(l, MCE_GLB_CTRL, 1 | bits(m->merge, 1, 4));
}

struct reg_value {
	uint32_t reg, value;
};

static void put_all(struct list *l, const struct reg_value *r, unsigned n)
{
	for (; n--; r++)
		put(l, r->reg, r->value);
}

/* The motion unit of T10. The search has no settings, and it runs for I pictures too. */
static void put_search_t10(struct list *l, const struct h264_slice *s)
{
	/* as luma_ctrl and chroma_ctrl, but only the filter for the colours */
	static const uint32_t filter[16][2] = {
		[0] = { 0x200 }, [2] = { 0x80003004 }, [8] = { 0x8000b004 },
		[10] = { 0x80000000, 0x8000e020 },
	};
	static const struct reg_value setup[] = {
		{ 0x50030, 0x0cc04000 }, { 0x50830, 0x0001c000 },
		{ 0x50034, 0xa8100500 }, { 0x50038, 0xa1100500 },
		{ 0x5003c, 0x1414fb01 }, { 0x50044, 0x000001fb },
		{ 0x50040, 0x1414fb01 }, { 0x50048, 0x000001fb },
	};
	static const struct reg_value weights[] = {
		{ 0x50020, 0 }, { 0x50820, 0 }, { 0x50024, 0 }, { 0x50824, 0 },
		{ 0x50828, 0 }, { 0x5002c, 0 }, { 0x5082c, 0 },
	};
	uint32_t w = s->mb_w;
	int p;

	put(l, MCE_CH1_STAT, 7);
	put(l, MCE_CH2_STAT, 7);
	put(l, MCE_CTRL_T10, 0xf7c0999);
	put(l, MCE_R5C, 0xa0 | bits(s->tse, 1, 2));
	for (p = 0; p < 16; p++) {
		put(l, MCE_FILTER_T10(p, 0), filter[p][0]);
		put(l, MCE_FILTER_T10(p, 1), filter[p][1]);
	}
	put_all(l, setup, COUNT(setup));
	/* the reference has a border of one macroblock at each side */
	put(l, MCE_REF_Y_T10, s->buf.ref_y + (w + 3) * 256);
	put(l, MCE_REF_C_T10, s->buf.ref_c + (w + 3) * 128);
	put_all(l, weights, COUNT(weights));
	put(l, MCE_CH1_STRD, bits((w + 2) * 16, 12, 16) | 0x1000);
	put(l, MCE_CH2_STRD, bits((w + 2) * 16, 12, 16));
	put(l, MCE_GEOM_T10, s->mb_h << 20 | w << 4);
	put(l, MCE_CHN_SYNC_T10, SCH_SYNC(0));
	put(l, MCE_VDMA_T10, HELIX_BASE + 0x40100);
	put(l, MCE_CHN_BA_T10, sram_t10.me);
}

static void put_dead_zone(struct list *l, const struct h264_slice *s)
{
	put(l, VMAU_DEADZONE, bits(s->dead_zone[0], 8, 0) | bits(s->dead_zone[1], 8, 8) |
			      bits(s->dead_zone[2], 8, 16) | s->dead_zone[3] << 24);
}

void h264_put_mode_t20(struct list *l, const struct h264_slice *s,
		       const struct h264_t20 *x, uint32_t gbl_ctr, uint32_t cfg1)
{
	const struct h264_mode *m = &s->mode;

	put(l, VMAU_GBL_RUN, 4);	/* reset */
	put(l, VMAU_VIDEO_TYPE, 0xb00 | bits(x->r50_3, 1, 3) | bits(x->r50_4, 1, 4) |
				bits(m->type_mask, 17, 14) | (uint32_t)s->tse << 31);
	put(l, VMAU_NCCHN_ADDR, SRAM_MAU_CHAIN);
	put(l, VMAU_ENC_DONE, SRAM_END_WORD);
	put(l, VMAU_DEC_DONE, SCH_SYNC(1));
	put(l, VMAU_Y_GS, s->mb_h << 20 | s->mb_w << 4);
	put(l, VMAU_GBL_CTR, 0x1000001 | gbl_ctr);
	put_dead_zone(l, s);
	put(l, VMAU_TOP_BASE, SRAM_TOPPA);
	put(l, VMAU_MD_CFG0, (s->type == H264_SLICE_I) | bits(s->type, 1, 1) |
			     bits(x->r50_3, 1, 8) | bits(x->r50_4, 1, 9) |
			     bits(x->r30_10, 1, 10) | bits(x->r30_11, 1, 11) |
			     bits(s->mb_w - 1, 8, 16) | (uint32_t)(s->mb_h - 1) << 24);
	put(l, VMAU_MD_CFG1, cfg1 |
	    bits(m->ipmy_bias_en, 1, 0) | bits(m->ipmc_bias_en, 1, 1) |
	    bits(m->cost_bias_en, 1, 2) | bits(m->csse_bias_en, 1, 3) |
	    bits(m->jm_lambda2_en, 1, 4) | bits(m->inter_nei_en, 1, 5) |
	    bits(m->skip_bias_en, 2, 6) | bits(m->lmd_bias_en, 1, 8) |
	    bits(m->info_en, 1, 9) | bits(m->mvds_all, 1, 12) |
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
	    bits(m->csse_bias_qp[1], 6, 18) | bits(m->lmd_bias, 4, 24));
	put(l, VMAU_MD_CFG4, bits(m->ysse_thr, 24, 0));
	put(l, VMAU_MD_CFG5, bits(m->csse_thr, 24, 0));
}

/* The coder's contexts whose costs the mode decision needs: mb_type, intra modes, cbp, vectors. */
void h264_put_mode_contexts(struct list *l, const struct h264_slice *s)
{
	const struct { uint8_t first, count; } run[] = {
		{ s->type == H264_SLICE_I ? 3 : 14, 10 }, { 73, 12 }, { 64, 6 }, { 40, 14 },
	};
	unsigned r, i;

	for (r = 0; r < COUNT(run); r++)
		for (i = 0; i < run[r].count; i++)
			put(l, VMAU_CTX, s->ctx[run[r].first + i]);
}

static void put_mode_t10(struct list *l, const struct h264_slice *s, const struct h264_t10 *x)
{
	const uint8_t *m = x->scaling[0];
	int i;

	put(l, VMAU_GBL_RUN, 4);
	put(l, VMAU_VIDEO_TYPE, 0xb01 | (uint32_t)s->tse << 31);
	put(l, VMAU_NCCHN_ADDR, sram_t10.mau);
	put(l, VMAU_ENC_DONE, SRAM_END_WORD);
	put(l, VMAU_DEC_DONE, SCH_SYNC(1));
	put(l, VMAU_Y_GS, s->mb_w << 4);
	put(l, VMAU_GBL_CTR, 0x1000001);
	put_dead_zone(l, s);
	for (i = 0; i < 64; i += 4)
		put(l, VMAU_DEQUANT_T10(i / 4), m[i] | m[i + 1] << 8 | m[i + 2] << 16 |
						(uint32_t)m[i + 3] << 24);
	for (i = 0; i < 64; i += 2)
		put(l, VMAU_QUANT_T10(i / 2), 256u / m[i] | 256u / m[i + 1] << 16);
}

void h264_put_deblock(struct list *l, const struct h264_slice *s,
		      const struct h264_sram *m, uint32_t r1, uint32_t r4)
{
	uint32_t w = s->mb_w;

	put(l, DBLK_TRIG, 4);		/* reset */
	put(l, DBLK_DHA, m->dblk);
	put(l, DBLK_GENDA, SCH_SYNC(2));
	put(l, DBLK_GSIZE, s->mb_h << 16 | w);
	put(l, DBLK_GPOS, s->first_row << 16);
	put(l, DBLK_CTRL, bits(s->deblock, 1, 0) | bits(r1, 2, 1) | bits(r4, 1, 4));
	put(l, DBLK_GPIC_YA, s->buf.rec_y);
	put(l, DBLK_GPIC_CA, s->buf.rec_c);
	put(l, DBLK_GP_ENDA, SRAM_END_WORD);
	put(l, DBLK_GPIC_STR, w << 23 | w << 8);
	put(l, DBLK_VTR, 1 | bits(s->type, 2, 3) | bits(s->alpha_offset, 8, 16) |
			 (uint32_t)s->beta_offset << 24);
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

void h264_put_cabac(struct list *l, const struct h264_slice *s,
		    const struct h264_sram *m)
{
	unsigned i;

	put(l, SDE_STAT, 0);
	put(l, SDE_GL_CTRL, 0x11);
	put(l, SDE_SL_GEOM, (uint32_t)s->mb_h << 24 | s->mb_w << 16 | s->first_row << 8);
	put(l, SDE_CODEC_ID, 2);
	put(l, SDE_CFG0, 3);
	put(l, SDE_CFG1, (s->type + 1) | s->slice_start << 4 | s->qp << 8);
	put(l, SDE_CFG2, m->sde);
	put(l, SDE_CFG3, SCH_SYNC(3));
	put(l, SDE_CFG4, s->buf.stream);
	for (i = 0; i < H264_CTX_COUNT; i++)
		put(l, SDE_CTX + 4 * i, sde_state(s->ctx[i]));
	put(l, SDE_SL_CTRL, 2);
}

/* Which block waits for which; the last word starts the picture. */
void h264_put_start(struct list *l, const struct h264_slice *s)
{
	uint32_t p = bits(s->type, 1, 0), reg;

	for (reg = SCH_SCHC; reg <= SCH_CH_LAST; reg += 4)
		put(l, reg, 0);
	put(l, SCH_SCHC, 0xc0c0400 | p << 2);
	put(l, SCH_BND, 0x97850fce | p);
	put_last(l, EFE_CTRL, 0x23 | s->buf.raw_format | p << 4 | bits(s->qp, 6, 8) |
			      bits(s->fmvp, 1, 30) | (uint32_t)s->tse << 31);
}

unsigned h264_list_t10(uint32_t *list, const struct h264_slice *s, const struct h264_t10 *x)
{
	struct list l = { list };

	h264_put_input(&l, s, &sram_t10);
	put_regions(&l, s);
	h264_put_statistics(&l, s);
	put_search_t10(&l, s);
	put_mode_t10(&l, s, x);
	h264_put_deblock(&l, s, &sram_t10, x->deblock_r1, x->deblock_r4);
	h264_put_cabac(&l, s, &sram_t10);
	h264_put_start(&l, s);
	return (l.p - list) / 2;
}

unsigned h264_list_t20(uint32_t *list, const struct h264_slice *s, const struct h264_t20 *x)
{
	struct list l = { list };

	h264_put_input(&l, s, &h264_sram_t20);
	put_regions(&l, s);
	put_qp_table(&l, s);
	h264_put_statistics(&l, s);
	if (s->type != H264_SLICE_I)
		h264_put_search_t20(&l, s, 0xc000008);
	h264_put_mode_t20(&l, s, x, 0, 0);
	h264_put_mode_contexts(&l, s);
	put(&l, VMAU_ACMASK, 2);
	put(&l, VMAU_GBL_RUN, 1);
	h264_put_deblock(&l, s, &h264_sram_t20, x->deblock_r1, 0);
	h264_put_cabac(&l, s, &h264_sram_t20);
	h264_put_start(&l, s);
	return (l.p - list) / 2;
}
