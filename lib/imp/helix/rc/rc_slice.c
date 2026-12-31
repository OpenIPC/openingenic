/* SPDX-License-Identifier: MIT */
/*
 * Rate control of the Helix H.264 encoder: the parameters of the unit.  Nearly
 * all are constants tuned by the vendor; names as in helix_list.h.
 */
#include <string.h>
#include "rc_priv.h"

static const uint8_t scaling[2][64] = { {
	16, 20, 23, 26, 28, 33, 35, 37,
	20, 21, 26, 28, 33, 35, 37, 39,
	23, 26, 28, 33, 35, 37, 39, 41,
	26, 28, 33, 35, 37, 39, 41, 43,
	28, 33, 35, 37, 39, 41, 43, 46,
	33, 35, 37, 39, 41, 43, 46, 48,
	35, 37, 39, 41, 43, 46, 48, 50,
	37, 39, 41, 43, 46, 48, 50, 52,
}, {
	19, 23, 25, 27, 29, 31, 32, 34,
	23, 23, 27, 29, 31, 32, 34, 35,
	25, 27, 29, 31, 32, 34, 35, 37,
	27, 29, 31, 32, 34, 35, 37, 38,
	29, 31, 32, 34, 35, 37, 38, 40,
	31, 32, 34, 35, 37, 38, 40, 42,
	32, 34, 35, 37, 38, 40, 42, 43,
	34, 35, 37, 38, 40, 42, 43, 45,
} };

static const struct h264_mode mode = {
	.lambda = {
		0x8888801f, 0x40011008, 0x44444, 0x88888007, 0x40011001, 0x0c444,
		0x8888803b, 0x40011008, 0x44444, 0x88888037, 0x40011008, 0x44444,
		0x8888802f, 0x40011008, 0x44444, 0x88888800, 0x40011002, 0x14444,
		0x88888800, 0x4001100f, 0x7c444, 0x88888000, 0x40011008, 0x44444,
		0x41111100, 4, 0x41111100, 4, 0x41111100, 4, 0x41111100, 4,
		0x41111100, 4, 0x41111100, 4, 0x41111100, 4, 0x41111100, 4,
	},
	.ac_mask = 0x3fffe,
	.cost = { 21, 11, 21, 21, 11 },
	.fbc_ep = 0xcc,
	.info_en = 1,
	.mvs_all = 1, .mvs_abs = 1,
	.dcm_param = 0x4304,
	.size_x = 1, .size_y = 1,
	.r6_24 = 5, .r6_28 = 5,
	.c0_bit = { 0, 1, 1 },
	.c0_28 = 1, .c0_29 = 1,
	.c4 = { 4, 4, 4, 4, 4, 4, 4, 4 },
	.cc = { 0, 0, 0, 0, 3, 4 },
};

static const struct h264_search search = {
	.chroma = 1,
	.skip_mode = 1,
	.scale = 3, .half_range = 1, .quarter_range = 1,
	.merge = 1,
#ifdef CHIP_T21
	.step_max = 63,
	.mv_max_x = 255, .mv_max_y = 255,
	.r0_10 = 1, .r0_9 = 1,
#else
	.step_max = 31,
	.mv_max_x = 128, .mv_max_y = 128,
#endif
	.lambda_shift = 8,
	.r0_11 = 3, .r0_22 = 1, .r0_23 = 8, .r0_27 = 10,
};

static const struct h264_motion motion = {
	.sw = { 1, 1 },
	.shift = 8, .r16 = 4, .r10 = 1,
	.qp0 = 33, .qp1_en = 1, .r_d0 = 10,
	.qp2 = 33, .qp3 = 33, .qp2_en = 1, .qp3_en = 1,
	.level = { 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3 },
	.thr = { 0x0f0a0505, 0 },
	.count = { 384, 96, 96, 48, 12, 12 },
	.avg = { 1, 1, 1, 1 },
	.still_val = 20,
	.still_words = 20,
	.still_a = { 100, 120, 50, 100, 120, 150 },
	.still_b = { 140, 175, 125, 140, 175, 225 },
	.still_qp = { 250, 252, 254, 0 },
	.still_lim = { 3, 9, 5 },
	.still_lvl0 = { 3, 5 },
	.still_lvl1 = { 4, 5, 6 },
	.still_lvl2 = { 4, 5, 6 },
	.still_thr = { 97, 183, 271, 884 },
};

static void fill_texture(const struct rc *rc, struct h264_slice *s)
{
	static const uint8_t level[5] = { 2, 3, 4, 4, 4 };
	struct h264_texture *t = &s->tex;
	const uint32_t *w = rc->texture;
	const int8_t *offset;

	memset(t->offset, 0, sizeof t->offset);
	if (!rc->frames)
		return;
	t->en = 1;
	t->r74_1 = 0;
	t->r74_2 = 1;
	offset = rc_texture_offset(rc->qp, rc->mbs, (w[0] & 0xffff) + (w[0] >> 16) + (w[1] & 0xffff),
				   (w[1] >> 16) + (w[2] & 0xffff), (w[3] & 0xffff) + (w[2] >> 16));
	if (offset)
		memcpy(t->offset, offset, 7);
	t->thr[0] = 300 << 16 | 150;
	t->thr[1] = 1000 << 16 | 400;
	t->thr[2] = 4000 << 16 | 2000;
	t->thr3 = 0;
	memcpy(t->level, level, sizeof level);
	t->row_rc_7 = 0;
	t->row_rc_30 = 0;
	t->r74_14 = 0;
	t->r74_23 = 0;

	/* no rate control inside the picture */
	s->row = (struct h264_row_rc){
		.rows = rc->mb_h,
		.row_shift = 1,
		.unit_mbs = rc->mb_w,
		.unit_count = rc->mb_h * ((rc->mb_w + 1) / 2),
		.unit_r39a = rc->mb_h * rc->mb_w - rc->mb_w * ((rc->mb_h & 0xff) - 1),
		.target = rc->target,
		.step = { 1, 2, 3, 4, 5, 6, 1, 1, 1, 1, 1, 1, 0xfd, 0xfe, 0xff },
		.qp = { 0, 1, 2, 3, 0xff, 1, 0xff, 1 },
	};
}

void rc_fill_slice(const struct rc *rc, struct h264_slice *s)
{
	static const uint32_t dead_zone[4] = { 21, 11, 21, 11 };
	int intra = rc->type == RC_PIC_I;
	uint8_t qp = rc->qp, over = qp > 33 ? qp - 33 : 0;
	uint32_t luma = rc->ac_count & 0xffff, chroma = rc->ac_count >> 16;

	s->type = intra ? H264_SLICE_I : H264_SLICE_P;
	s->mb_w = rc->mb_w;
	s->mb_h = rc->mb_h;
	s->first_row = 0;
	s->last_row = rc->mb_h - 1;
	s->width = rc->width;
	s->height = rc->height;
	s->qp = qp;
	s->chroma_qp_offset = 0;
	s->slice_start = 1;
	s->tse = 1;
	s->fmvp = 1;
	s->tab_r19 = 0;
	s->tab_r40 = 0x400;
	memcpy(s->dead_zone, dead_zone, sizeof dead_zone);
	memcpy(s->scaling, scaling, sizeof scaling);
	s->deblock = 1;
	s->alpha_offset = 0;
	s->beta_offset = 0;
	s->dcs_en = 0;
	s->dcs_val = 0;
	s->ddma_r28 = 0;
	s->ref_plain = 0;

	s->search = search;
	if (rc->mb_w > 50 && rc->mb_h > 38) {
		s->search.still_en = IS_T21;
		s->search.still_period_x = s->search.still_period_y = 3;
		s->search.still_limit_x = s->search.still_limit_y = 8;
	}
	if (luma && chroma) {
		s->search.r7c_0 = rc->ac_luma / luma;
		s->search.r7c_16 = rc->ac_chroma / chroma;
	}
	s->mode = mode;
	memset(s->region, 0, sizeof s->region);

	s->tex.qp = qp;
	s->tex.qp_max = qp > 38 ? 51 : qp + 13;
	s->tex.qp_min = qp < 12 ? 51 : qp - 12;	/* 51: so the original */
	s->tex.tab_en = 0;
	s->tex.map_en = 0;
	s->tex.map_words = 0;
	s->tex.map = NULL;
	fill_texture(rc, s);

	s->motion = motion;
	s->motion.map = rc->motion_in;
	s->motion.r24 = intra ? 6 : 3;
	s->motion.qp1 = intra ? 25 : 28;

	s->filter = (struct h264_filter){
		.en = !intra, .r7 = 1, .r1 = !intra,
		.r2 = IS_T21 ? 3 : 0, .r4 = IS_T21,
		.r1c = 384 + 48 * over, .r20_0 = 96 + 12 * over, .r20_16 = 96 + 12 * over,
	};
	s->buf.raw_format = 8;
	s->buf.raw_r29e = 0;
	s->buf.vdma_stride_y = ((rc->width + 31) >> 5) * ((rc->height + 15) >> 4);
	s->buf.vdma_stride_c = ((rc->width + 63) >> 6) * ((rc->height + 15) >> 4);
}
