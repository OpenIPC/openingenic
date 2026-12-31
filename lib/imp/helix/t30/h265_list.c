/* SPDX-License-Identifier: MIT */
/*
 * One H.265 picture as a register list for the encoder of T30. The unit's own
 * DMA works the list off in the order given here; some registers appear more
 * than once, so the order matters.
 */
#include <stdbool.h>

#include "helix_regs.h"
#include "helix_t30.h"
#include "radix_regs.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* contexts that also have a register of their own */
#define CTX_SPLIT_OR_PART	0x0d	/* ? */
#define CTX_SAO_MERGE		0x97
#define CTX_SAO_TYPE		0x98

static bool is_p(const struct h265_slice *s)
{
	return s->type != H265_SLICE_I;
}

/* how many units of n samples cover it, minus one */
static uint32_t last(uint32_t samples, uint32_t n)
{
	return (samples + n - 1) / n - 1;
}

static uint32_t pair(uint32_t low, uint32_t high)
{
	return low | high << 16;
}

static uint32_t four_qps(const int8_t *q)
{
	return bits(q[0], 6, 0) | bits(q[1], 6, 8) | bits(q[2], 6, 16) | bits(q[3], 6, 24);
}

static uint32_t three_qps(const int8_t *q)
{
	return bits(q[0], 6, 0) | bits(q[1], 6, 8) | bits(q[2], 6, 16);
}

/* sizes of blocks predicted from the reference: bit 0 8x8 to bit 3 64x64 */
static uint32_t inter_sizes(const struct h265_slice *s)
{
	if (!is_p(s))
		return 0;
	return (s->pu8 | s->merge8) |
	       (s->pu16[0] | s->pu16[1] | s->pu16[2] | s->merge16) << 1 |
	       (s->pu32[0] | s->pu32[1] | s->pu32[2] | s->merge32) << 2 | s->pu64 << 3;
}

/* The bit counter gets the states of the contexts it needs, in its own order. */
static void put_bit_counter(struct list *l, const struct h265_slice *s)
{
	static const struct { uint8_t first, count; } run[] = {
		{ 0x00, 10 }, { 0x0c, 3 }, { 0x13, 5 }, { 0x1a, 2 }, { 0x96, 1 },
		{ 0x25, 1 }, { 0x22, 3 }, { 0x1c, 6 }, { 0x10, 1 }, { 0x26, 2 },
		{ 0x54, 15 }, { 0x66, 15 }, { 0x2a, 27 }, { 0x78, 16 }, { 0x90, 4 },
	};
	uint32_t reg = RDX_BC_STATE_BASE;
	unsigned r, i;

	put(l, RDX_BC_CFG0, 1 << 21 | bits(s->wpp, 1, 20) | bits(s->type, 2, 18) |
			    bits(s->height / 8 - 1, 9, 9) | bits(s->width / 8 - 1, 9, 0));
	put(l, RDX_BC_CFG1, 1 | bits(s->qp, 6, 1) | bits(s->merge_cand, 3, 7) |
			    bits(s->r119, 1, 10));
	for (r = 0; r < COUNT(run); r++)
		for (i = 0; i < run[r].count; i++, reg += 4)
			put(l, reg, s->ctx[run[r].first + i]);
}

static void put_cabac(struct list *l, const struct h265_slice *s)
{
	uint32_t reg = RDX_SDE_STATE_BASE;
	int i;

	put(l, RDX_SDE_CFG0,
	    bits(s->type, 2, 2) | bits(s->wpp, 1, 4) | bits(s->qp, 6, 5) |
	    bits(s->merge_cand, 3, 11) | bits(s->r119, 1, 14) | bits(s->sao, 1, 15) |
	    bits(s->sao_luma, 1, 16) | bits(s->sao_chroma, 1, 17) | bits(s->r118, 2, 18));
	put(l, RDX_SDE_CFG1, (s->width / 16u - 1) << 24 | bits(s->height / 16 - 1, 8, 16));
	put(l, RDX_SDE_BS_ADDR, s->stream);
	put(l, RDX_SDE_BS_LENG, 0);
	put(l, RDX_SDE_INIT, 1);
	for (i = 0; i < H265_CTX_COUNT; i++) {
		if (i == 0x18 || i == 0x19)	/* the unit has no place for these two */
			continue;
		put(l, reg, s->ctx[i]);
		reg += 4;
	}
}

static uint32_t intra_mode(const struct h265_intra *m)
{
	return m->v[0] | m->v[1] << 6 | m->v[2] << 12 | m->v[3] << 18 |
	       (uint32_t)m->v[4] << 24 | (uint32_t)m->on << 31;
}

static void put_intra(struct list *l, const struct h265_slice *s)
{
	bool small = is_p(s) && (s->pu8 | s->merge8);
	int i;

	put(l, RDX_IPRED_BC_ST, s->ctx[CTX_SPLIT_OR_PART]);
	put(l, RDX_IPRED_BC_INIT, 1);
	put(l, RDX_IPRED_FRM_SIZE, pair(s->width - 1, s->height - 1));
	put(l, RDX_IPRED_SLV_MODE, intra_mode(&s->ipred[0]) | (uint32_t)s->ipred_r30 << 30);
	put(l, RDX_IPRED_MOD_CTRL, 0x9200 | s->ipred_r0 | s->ipred_r3 << 3 | s->ipred_r6 << 6);
	for (i = 1; i < 4; i++)
		put(l, RDX_IPRED_MODE0 + 4 * (i - 1), intra_mode(&s->ipred[i]));
	put(l, RDX_IPRED_CTRL, 0x7e01821 | s->ipred_fast << 4 | bits(s->ipred_r8, 3, 8) |
			       bits(s->ipred_r15, 3, 15) | bits(s->intra, 3, 18) |
			       (!small || !s->ipred_fast) << 27 | (uint32_t)s->ipred_r28 << 28);

	put(l, RDX_R38000, 0xc000182 | !is_p(s) << 15 | bits(s->r38000_21, 5, 21) |
			   (uint32_t)s->r38000_31 << 31);
	put(l, RDX_R3807C, pair(s->width, s->height));
	put(l, RDX_R38004, 1);
}

static uint32_t biases(const struct h265_bias *b, int n)
{
	uint32_t v = 0;
	int i;

	for (i = 0; i < n; i++)
		v |= bits(b[i].on, 1, 12 + i) | bits(b[i].value, 4, 16 + 4 * i);
	return v;
}

static uint32_t costs(const uint8_t v[2][16])
{
	uint32_t sum = 0;
	int i;

	for (i = 0; i < 16; i++)
		sum += (v[0][i] << i) + ((uint32_t)v[1][i] << 16 << i);
	return sum;
}

static void put_mode(struct list *l, const struct h265_slice *s)
{
	uint32_t intra = bits(s->intra, 3, 0), inter = inter_sizes(s);
	uint32_t all = intra | inter, p = is_p(s);
	int i;

	put(l, RDX_MD_CFG0,
	    bits(s->type, 2, 0) | inter << 4 | intra << 8 | 1 << 12 | all << 16 |
	    bits(s->dqp_en, 1, 20) | !!(s->width & 15) << 22 | !!(s->height & 15) << 23 |
	    1 << 27 | (s->width <= 384 ? 1 << 24 | 1 << 29 : 0) | !!s->sao << 30);
	put(l, RDX_MD_CFG1, bits(last(s->width, 64), 8, 8) | last(s->height, 64) << 24);
	put(l, RDX_MD_CFG2,
	    (p & intra & inter & !!s->ipred_fast) | bits(s->cfg2_1, 2, 1) | bits(s->cfg2_3, 2, 3) |
	    (p & all) << 8 | bits(s->cfg2_9, 2, 9) | biases(s->cfg2, 3) |
	    (p & all >> 1) << 28 | bits(s->cfg2_29, 2, 29));
	put(l, RDX_MD_CFG3, bits(s->qp, 6, 0) | 0x40 | bits(s->cfg3_7, 1, 7) |
			    (s->r118 == 2) << 8 | biases(s->cfg3, 4));
	/* three switches at the bottom, their values above them */
	put(l, RDX_MD_CFG4,
	    bits(s->cfg4[0].on, 1, 0) | bits(s->cfg4[1].on, 1, 1) | bits(s->cfg4[2].on, 1, 2) |
	    bits(s->cfg4[0].value, 4, 4) | bits(s->cfg4[1].value, 4, 8) |
	    bits(s->cfg4[2].value, 4, 12) | 0xf0000 |
	    bits(s->cfg4_20, 4, 20) | bits(s->cfg4_24, 4, 24));
	put(l, RDX_MD_CFG5, (p & s->cfg5_0) | (s->width > 2048) << 1 | bits(s->cfg5_2, 2, 2));
	for (i = 0; i < 4; i++)
		put(l, RDX_MD_SCFG(i), costs(s->cost[i]));
	put(l, RDX_MD_RCFG0, bits(s->rcfg_en, 1, 0) | bits(s->rcfg_period - 1, 12, 4) | 1 << 18 |
			     bits(s->rcfg_20, 2, 20));
	put(l, RDX_MD_RCFG1, pair(s->rcfg[0], s->rcfg[1]));
	put(l, RDX_MD_RCFG2, pair(s->rcfg[2], s->rcfg[3]));
	for (i = 0; i < s->table_words; i++)
		put(l, RDX_MD_TABLE(i), s->table[i]);
	put(l, RDX_MD_INIT, 1);
}

static void put_transform_and_filter(struct list *l, const struct h265_slice *s)
{
	uint32_t size = pair(s->width - 1, s->height - 1);

	put(l, RDX_DT_CFG0, 0x6040 | bits(s->type, 4, 8) | !!s->dqp_en << 16 | s->r37 << 20);
	put(l, RDX_DT_CFG1, 0x70 + s->r110);
	put(l, RDX_DT_INIT, 1);

	put(l, RDX_DBLK_GLB_TRIG, 0x10110);
	put(l, RDX_DBLK_GLB_CTRL, 0x2e00 | s->r110 | s->r110 << 1 | s->sao << 2 | s->filter_r6 << 6 |
				  !!(s->height & 15) << 16 | !!(s->width & 15) << 17);
	put(l, RDX_DBLK_MB_SIZE, last(s->height, 16) << 8 | last(s->width, 16));
	put(l, RDX_DBLK_FLT_PARA, s->tc | s->beta << 8 | s->r37 << 16 | (uint32_t)s->r37 << 24);
	put(l, RDX_DBLK_FRM_SIZE, size);
	put(l, RDX_DBLK_GLB_TRIG, 0x11100);
}

static void put_output(struct list *l, const struct h265_slice *s)
{
	put(l, RDX_ODMA_GLB_CTRL, 1 << 29 | (uint32_t)s->height << 14 | s->width);
	put(l, RDX_ODMA_GLB_TRIG, 4);
	put(l, RDX_ODMA_PLY_BA, 0);
	put(l, RDX_ODMA_PLC_BA, 0);
	put(l, RDX_ODMA_PL_STR, 0);
	put(l, RDX_ODMA_TLY_BA, s->rec_y);
	put(l, RDX_ODMA_TLC_BA, s->rec_c);
	put(l, RDX_ODMA_TL_STR, pair(s->rec_stride_y, s->rec_stride_c));
	put(l, RDX_ODMA_GLB_TRIG, 0x24);
}

#define TAPS(a, b, c, d) \
	(((a) & 0xff) | ((b) & 0xff) << 8 | ((c) & 0xff) << 16 | (uint32_t)((d) & 0xff) << 24)

/*
 * The interpolation of H.265 8.5.3.3.3: luma by x + 4 * y quarters in one or
 * two passes, the colours by eighths.
 */
static void put_interpolation(struct list *l)
{
	static const uint32_t luma[4][2] = {
		{ TAPS(1, 0, 0, 0), 0 },
		{ TAPS(-1, 4, -10, 58), TAPS(17, -5, 1, 0) },
		{ TAPS(-1, 4, -11, 40), TAPS(40, -11, 4, -1) },
		{ TAPS(0, 1, -5, 17), TAPS(58, -10, 4, -1) },
	};
	static const uint32_t chroma[8] = {
		TAPS(1, 0, 0, 0), TAPS(-2, 58, 10, -2), TAPS(-4, 54, 16, -2), TAPS(-6, 46, 28, -4),
		TAPS(-4, 36, 36, -4), TAPS(-4, 28, 46, -6), TAPS(-2, 16, 54, -4), TAPS(-2, 10, 58, -2),
	};
	int p;

	for (p = 0; p < 16; p++) {
		int x = p & 3, y = p >> 2;
		const uint32_t *first = luma[x ? x : y];
		uint32_t ctrl = !p ? 0 : x && y ? 0x80200000 : x ? 0x80200600 : 0x81200600;

		put(l, RDX_MCE_LUMA_CTRL(p, 0), ctrl);
		put(l, RDX_MCE_LUMA_CTRL(p, 1), x && y ? 0x81000c00 : 0);
		put(l, RDX_MCE_LUMA_TAP(p, 0), first[0]);
		put(l, RDX_MCE_LUMA_TAP(p, 1), first[1]);
		put(l, RDX_MCE_LUMA_TAP(p, 2), x && y ? luma[y][0] : 0);
		put(l, RDX_MCE_LUMA_TAP(p, 3), x && y ? luma[y][1] : 0);
	}
	for (p = 0; p < 8; p++) {
		put(l, RDX_MCE_CHROMA_CTRL(p, 0), p ? 0x80200600 : 0);
		put(l, RDX_MCE_CHROMA_CTRL(p, 1), p ? 0x01000c00 : 0);
		put(l, RDX_MCE_CHROMA_TAP(p, 0), chroma[p]);
		put(l, RDX_MCE_CHROMA_TAP(p, 1), 0);
	}
}

static void put_search(struct list *l, const struct h265_slice *s)
{
	bool large = s->width > 1936 || s->height > 1104;

	put(l, RDX_MCE_FRM_SIZE, pair(s->width - 1, s->height - 1));
	put(l, RDX_MCE_FRM_STRD, pair(s->ref_stride_y, s->ref_stride_c));
	put(l, RDX_MCE_COMP_CTRL, 0x801e8031);
	put(l, RDX_MCE_ESTI_CTRL,
	    (!!s->pu8) | (!!s->pu16[2]) << 1 | (!!s->pu16[1]) << 2 | (!!s->pu16[0]) << 3 |
	    !!s->pu32[2] << 4 | !!s->pu32[1] << 5 | !!s->pu32[0] << 6 | !!s->pu64 << 9 |
	    bits(s->half_range, 2, 12) | bits(s->quarter_range, 2, 14) |
	    (large ? 0xfa0000 : 0x170000) | bits(s->scale, 2, 24) | 1 << 26 |
	    bits(s->esti_29, 1, 29) | bits(s->esti_30, 1, 30) | (uint32_t)s->esti_31 << 31);
	put(l, RDX_MCE_MRGI, (!!s->merge8) | (!!s->merge16) << 3 | (!!s->merge32) << 6 | (!!s->pu64) << 9);
	put(l, RDX_MCE_MVR, 0x2000200);
	put(l, RDX_MCE_REF_Y, s->ref_y);
	put(l, RDX_MCE_REF_C, s->ref_c);
	put_interpolation(l);
	put(l, RDX_MCE_SLC_SPOS, 0);
	put(l, RDX_MCE_GLB_CTRL, 0x11);
}

static void put_sao(struct list *l, const struct h265_slice *s)
{
	put(l, RDX_STC_CFG0, bits(s->width, 13, 0) | bits(s->height, 13, 13) | 1u << 31);
	put(l, RDX_STC_CFG1, 0x550000 | bits(last(s->height, 64) + 1, 8, 8) |
			     bits(last(s->width, 64) + 1, 8, 0));
	put(l, RDX_STC_SAO_MG, s->ctx[CTX_SAO_MERGE]);
	put(l, RDX_STC_SAO_TP, s->ctx[CTX_SAO_TYPE] | 1u << 31);
	put(l, RDX_SAO_GLB_INFO, 0x714 | bits(s->sao, 1, 1));
	put(l, RDX_SAO_PIC_SIZE, pair(s->height, s->width));
	put(l, RDX_SAO_SLICE_XY, 0);
	put(l, RDX_SAO_SLICE_INIT, 1);
}

static void put_regions(struct list *l, const struct h264_region *r)
{
	static const uint32_t info[] = {
		RDX_EFE_ROI_INFOA, RDX_EFE_ROI_INFOB, RDX_EFE_ROI_INFOC, RDX_EFE_ROI_INFOD,
	};
	unsigned i, k;

	for (i = 0; i < COUNT(info); i++) {
		uint32_t v = 0;

		for (k = 0; k < 4; k++) {
			const struct h264_region *g = &r[4 * i + k];

			v |= (bits(g->on, 1, 0) | bits(g->relative, 1, 1) | bits(g->qp, 6, 2)) << 8 * k;
		}
		put(l, info[i], v);
	}
	for (i = 0; i < T30_REGIONS; i++)
		put(l, RDX_EFE_ROI_POS(i), r[i].corners);
}

static void put_input(struct list *l, const struct h265_slice *s)
{
	bool p = is_p(s);

	put(l, RDX_EFE_GLB_CTRL,
	    (p ? s->pu64 : 0) | s->raw_format << 1 | (!p || s->intra) << 3 | p << 4 |
	    (s->ipred_fast || s->ipred[0].on) << 5 |
	    (s->width <= 384 ? 3 : s->efe_r8) << 8 | s->sao << 10 | 1 << 11);
	put_regions(l, s->region);
	put(l, RDX_EFE_RAWY_BA, s->raw_y);
	put(l, RDX_EFE_RAWC_BA, s->raw_c);
	put(l, RDX_EFE_RAW_STR, pair(s->raw_stride_y, s->raw_stride_c));
	put(l, RDX_EFE_FRM_SIZE, pair(s->width, s->height));
	put(l, RDX_EFE_TILE_INFO, last(s->width, 64) << 16 | last(s->height, 64) << 24);
}

static void put_texture(struct list *l, const struct h265_slice *s)
{
	/* QPG_CTRL bits 4 to 1 for blocks of one size, of the other, of both */
	static const uint8_t sizes[16] = { [1] = 0x0c, [2] = 0x02, [3] = 0x12 };
	int i;

	put(l, RDX_EFE_QPG_CTRL,
	    s->crp_en | sizes[s->crp_sizes >> 4] | s->crp_r6 << 6 | s->crp_r7 << 7 | s->qp << 8 |
	    s->qp_min << 16 | (uint32_t)s->qp_max << 24);
	for (i = 0; i < 7; i++)
		put(l, RDX_EFE_CRP_THR(i), pair(s->crp_thr[i][0], s->crp_thr[i][1]));
	put(l, RDX_EFE_CRP_CU16_OFST0, four_qps(s->crp_qp16));
	put(l, RDX_EFE_CRP_CU16_OFST1, four_qps(s->crp_qp16 + 4));
	put(l, RDX_EFE_CRP_CU32_OFST0, four_qps(s->crp_qp32));
	put(l, RDX_EFE_CRP_CU32_OFST1, four_qps(s->crp_qp32 + 4));
	put(l, RDX_EFE_CRP_FILT, s->crp_level[2] | s->crp_level[3] << 4 | s->crp_level[1] << 8 |
				 s->crp_level[0] << 12);
	put(l, RDX_EFE_QP_TAB_LEN, s->map_words);
	for (i = 0; i < s->map_words; i++) {
		put(l, RDX_EFE_TAB_ADDR, i | 1u << 31);
		put(l, RDX_EFE_TAB_DATA, s->map[i]);
	}
}

static void put_areas(struct list *l, const struct h265_slice *s)
{
	int i;

	put(l, RDX_EFE_SAS_THDG0(0), s->area_thr0[0] | s->area_thr0[1] << 9 |
				     (uint32_t)s->area_thr0[2] << 19);
	put(l, RDX_EFE_SAS_THDG0(1), pair(s->area_thr1[0], s->area_thr1[1]));
	put(l, RDX_EFE_SAS_THDG0(2), s->area_thr1[2]);
	for (i = 0; i < 3; i++)
		put(l, RDX_EFE_SAS_THDG1(i), pair(s->area_thr2[2 * i], s->area_thr2[2 * i + 1]));
	put(l, RDX_EFE_SAS_CU16_OFSTA, four_qps(s->area_qp16));
	put(l, RDX_EFE_SAS_CU16_OFSTB, three_qps(s->area_qp16 + 4));
	put(l, RDX_EFE_SAS_CU32_OFSTA, four_qps(s->area_qp32));
	put(l, RDX_EFE_SAS_CU32_OFSTB, three_qps(s->area_qp32 + 4));
}

unsigned h265_list(uint32_t *list, const struct h265_slice *s)
{
	struct list l = { list };

	put_bit_counter(&l, s);
	put_cabac(&l, s);
	put_intra(&l, s);
	put_mode(&l, s);
	put_transform_and_filter(&l, s);
	put_output(&l, s);
	if (is_p(s))
		put_search(&l, s);
	put_sao(&l, s);
	put_input(&l, s);
	put_texture(&l, s);
	put_areas(&l, s);
	put(&l, RDX_EFE_STAT, 1);
	put_last(&l, RDX_R08008, 0);
	return (l.p - list) / 2;
}
