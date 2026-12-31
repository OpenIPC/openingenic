/* SPDX-License-Identifier: MIT */
/* One H.264 picture as a register list for T30: T20's with more regions, classes and thresholds. */
#include "h264_parts.h"
#include "helix_t30.h"

#define EFE_ROI_INFO_HIGH(n)	(0x40130 + 4 * (n))
#define EFE_ROI_POS_HIGH(n)	(0x40138 + 4 * (n))
#define EFE_SAS_THDG(n)		(0x400a4 + 4 * (n))
#define EFE_SAS_FLT_THR		0x400c8
#define VMAU_MD_CFG6		0x800fc
#define VMAU_MD_CFG7		0x80114
#define VMAU_MD_CFG8		0x80118
#define VMAU_MD_CFG9		0x8011c
#define VMAU_STILL_MODE		0x80100
#define VMAU_STILL_LEN		0x80104
#define VMAU_STILL_THR0		0x80158
#define VMAU_STILL_THR1		0x8010c
#define VMAU_STILL_THR2		0x80108
#define VMAU_STILL_MAP(n)	(0x80800 + 4 * (n))
#define DBLK_MOS_CFG		0x70240
#define DBLK_MOS_ADDR		0x70244
#define SRAM_QP_TAB		0xc5800
#define SRAM_MOSAIC		(HELIX_BASE + 0xc7000)

static uint32_t four_qps(const int8_t *q)
{
	return bits(q[0], 6, 0) | bits(q[1], 6, 8) | bits(q[2], 6, 16) | bits(q[3], 6, 24);
}

static void put_regions(struct list *l, const struct h264_slice *s, const struct h264_region *r)
{
	int i, k;

	put(l, EFE_ROI_MAX_QP, s->tex.qp_max);
	for (i = 0; i < T30_REGIONS / 4; i++) {
		uint32_t v = 0;

		for (k = 0; k < 4; k++) {
			const struct h264_region *g = &r[4 * i + k];

			v |= (bits(g->on, 1, 0) | bits(g->relative, 1, 1) | bits(g->qp, 6, 2)) << 8 * k;
		}
		put(l, i < 2 ? EFE_ROI_INFO(i) : EFE_ROI_INFO_HIGH(i - 2), v);
	}
	for (i = 0; i < T30_REGIONS; i++)
		put(l, i < 8 ? EFE_ROI_POS(i) : EFE_ROI_POS_HIGH(i - 8), r[i].corners);
}

/* as on T20, but the length is one bit lower */
static void put_qp_table(struct list *l, const struct h264_slice *s)
{
	const struct h264_texture *t = &s->tex;
	uint32_t i;

	put(l, EFE_QP_GEN_TAB, bits(t->map_words, 11, 20) | SRAM_QP_TAB | (uint32_t)t->map_en << 31);
	if (t->map_en)
		for (i = 0; i < t->map_words; i++)
			put(l, SRAM_QP_TAB + 4 * i, t->map[i]);
	put(l, EFE_CQP_OFST, bits(s->chroma_qp_offset, 5, 0));
}

static void put_classes(struct list *l, const struct h264_texture *t, const struct h264_t30 *x)
{
	const struct t30_areas *a = &x->areas;
	uint32_t v = 0;
	int i;

	put(l, EFE_QPG_CTRL,
	    t->en | t->r74_1 << 1 | t->r74_2 << 2 | x->r74_3 << 3 | (uint32_t)x->r74_4 << 4 |
	    (uint32_t)x->r74_7 << 7 | t->qp << 8 | (uint32_t)x->r74_14 << 14 |
	    t->qp_min << 16 | (uint32_t)t->qp_max << 24);
	for (i = 0; i < 3; i++)
		put(l, EFE_CRP_THR(i), t->thr[i]);
	put(l, EFE_CRP_THR(3), t->thr3);
	put(l, EFE_CRP_MB_OFST(0), four_qps(t->offset));
	put(l, EFE_CRP_MB_OFST(1), four_qps(t->offset + 4));
	put(l, EFE_CRP_CTRL, x->crp_level[0] | x->crp_level[1] << 4 | x->crp_level[2] << 8);

	for (i = 0; i < 3; i++)
		put(l, EFE_SAS_THDG(i), a->thr[2 * i] | (uint32_t)a->thr[2 * i + 1] << 16);
	put(l, EFE_SAS_MB_OFST(0), four_qps(x->area_qp));
	put(l, EFE_SAS_MB_OFST(1), four_qps(x->area_qp + 4));
	for (i = 0; i < 5; i++)
		v |= bits(a->level[i], 3, 4 * i);
	put(l, EFE_SAS_FLT_THR, v);
}

static void put_thresholds(struct list *l, const struct h264_t30 *x)
{
	put(l, VMAU_MD_CFG6, bits(x->thr6, 24, 0));
	put(l, VMAU_MD_CFG7, bits(x->r7_0, 4, 0) | bits(x->r7_4, 4, 4) | bits(x->r7_8, 9, 8));
	put(l, VMAU_MD_CFG8, bits(x->r8_0, 15, 0) | x->r8_15 << 15);
	put(l, VMAU_MD_CFG9, bits(x->r9, 20, 0));
}

static void put_still(struct list *l, const struct h264_t30 *x)
{
	uint32_t i;

	for (i = 0; i < x->still_words; i++)
		put(l, VMAU_STILL_MAP(i), x->still_map[i]);
	put(l, VMAU_STILL_THR0, x->still_thr[0]);
	put(l, VMAU_STILL_THR1, x->still_thr[1]);
	put(l, VMAU_STILL_THR2, x->still_thr[2]);
	put(l, VMAU_STILL_LEN, bits(x->still_r14, 14, 0) | bits(x->still_words, 7, 14));
	put(l, VMAU_STILL_MODE, bits(x->still_mode, 2, 0));
}

static void put_mosaic(struct list *l, const struct h264_t30 *x)
{
	put(l, DBLK_MOS_CFG, bits(x->mosaic_en, 1, 0) | x->mosaic[0] << 8 | x->mosaic[1] << 16 |
			     bits(x->mosaic[2], 4, 24) | (uint32_t)x->mosaic[3] << 28);
	put(l, DBLK_MOS_ADDR, SRAM_MOSAIC);
}

unsigned h264_list_t30(uint32_t *list, const struct h264_slice *s, const struct h264_t20 *x,
		       const struct h264_t30 *t)
{
	struct list l = { list };

	h264_put_input(&l, s, &h264_sram_t20);
	put_regions(&l, s, t->region);
	put_qp_table(&l, s);
	h264_put_statistics(&l, s);
	put_classes(&l, &s->tex, t);
	if (s->type != H264_SLICE_I)
		h264_put_search_t20(&l, s, 0x4000008);
	h264_put_mode_t20(&l, s, x, bits(s->mode.type_mask >> 17, 2, 25), bits(t->cfg1_10, 1, 10));
	put_thresholds(&l, t);
	h264_put_mode_contexts(&l, s);
	put(&l, VMAU_ACMASK, s->mode.ac_mask << 14 | 2);
	if (s->type != H264_SLICE_I && t->history > 1 && t->still_mode)
		put_still(&l, t);
	put(&l, VMAU_GBL_RUN, 1);
	h264_put_deblock(&l, s, &h264_sram_t20, x->deblock_r1, 0);
	put_mosaic(&l, t);
	h264_put_cabac(&l, s, &h264_sram_t20);
	h264_put_start(&l, s);
	return (l.p - list) / 2;
}
