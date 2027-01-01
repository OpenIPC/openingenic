/* SPDX-License-Identifier: MIT */
/* T21 and T23: memory, statistics and rate control of the H.264 unit. */
#include <stdlib.h>
#include "h264_int.h"
#include "vpu_rc.h"

#define LIST_ALIGN	0x100
#define WORK_SIZE	0x100000	/* list and tables of the unit */
#define SHARED_ROWS	256		/* a shared picture moves up in its buffer */
#define SHARED_MARGIN	3

/* Read after each picture, all of them as the original does; the names are those used below. */
enum {
	STAT_AC_LUMA = 12, STAT_AC_CHROMA, STAT_AC_COUNT, STAT_TEXTURE = 16,
	STAT_RESIDUAL_0 = 20, STAT_RESIDUAL_1, STAT_CODED_8_4 = 23, STAT_CODED_2
};
static const uint32_t stat_regs[] = {
	0x80120, 0x80124, 0x80128, 0x8012c, 0x80130, 0x80134, 0x80138, 0x8013c, 0x80140, 0x80144, 0x80148, 0x8014c,
	0x500e8, 0x500ec, 0x500f0, 0x80080, 0x40094, 0x40098, 0x4009c, 0x400a0, 0x800e8, 0x800ec, 0x800e4, 0x800e0,
	0x80168, 0x80114, 0x80118, 0x8011c, 0x80034, 0x800d8, 0x800dc, 0x80084, 0x80088, 0x8008c, 0x80090, 0x80094,
	0x800f0, 0x800f4, 0x800f8
};

#define STAT_REGS (sizeof stat_regs / sizeof *stat_regs)

struct h264_chip {
	struct vpu_reg stat[STAT_REGS];
	uint32_t work;				/* list, then the unit's tables */
	struct rc rc;
	struct h264_slice slice;
	uint8_t ctx[H264_CTX_COUNT];
};

static int channel_of(const struct h264e_param *p)
{
#ifdef CHIP_T23
	return p->chn;
#else
	(void)p;
	return 0;
#endif
}

int chip_memory(struct h264_enc *h)
{
	const struct h264e_param *p = &h->par;
	int w = ALIGN16(p->width), rows = ALIGN16(p->height), places, picture, i;
	uint32_t at;

	h->chip = calloc(1, sizeof *h->chip);
	if (!h->chip)
		return -1;
	for (i = 0; i < (int)STAT_REGS; i++)
		h->chip->stat[i].addr = stat_regs[i];
	h->gop.places = p->shared_ref ? 0 : h264_gop_places(p->hskip.type, p->max_hskip);
	places = p->shared_ref ? 1 : h->gop.places;
	if (p->shared_ref)
		rows += SHARED_ROWS;
	h->luma_size = w * rows + 0x100;
	picture = h->luma_size / 2 * 3;
	h->mem = enc_malloc(p, channel_of(p), WORK_SIZE + places * (picture + 0x100), LIST_ALIGN);
	if (!h->mem) {
		free(h->chip);
		return -1;
	}

	at = h->mem;
	if (p->shared_ref) {
		h->chip->work = at;
		at += WORK_SIZE;
	}
	for (i = 0; i < places; i++) {
		h->place[i] = at;
		at += (picture + 0xff) & ~0xff;
	}
	if (!p->shared_ref)
		h->chip->work = at;
	return 0;
}

int chip_rc_setup(struct h264_enc *h, int qp_first, int at_least)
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
		.qp_first = qp_first,
		.i_bias = p->bias, .i_step = p->gop_qp_step, .p_step = p->frm_qp_step,
		.change_pos = p->change_pos, .quality = p->quality,
		.super_i = p->max_i_bits, .super_p = PAR_SUPER_P(p),
		.super_i_only = p->shared_ref,
	};

	(void)at_least;
	return rc_setup(&h->chip->rc, &cfg);
}

/* With several GOPs to an IDR: a strongly changed scene gets one at the next GOP. */
int chip_scene_idr(const struct h264_enc *h)
{
	const struct h264e_param *p = &h->par;

	return h->gop.idr_distance > p->gop && p->rc_mode != RC_FIXQP && h->scene == RC_STRONG &&
		h->gop.pos >= p->gop && (h->gop.pos + 1) % p->gop == 0;
}

static uint32_t phys(const struct h264_enc *h, uint32_t vaddr)
{
	return vaddr ? h->par.virt_to_phys(vaddr) : 0;
}

/* What the rate control does not fill, and overwrites each time. */
static void fill_slice(struct h264_enc *h, int qp)
{
	const struct h264e_picture *in = &h->in;
	struct h264_slice *s = &h->chip->slice;
	struct h264_buffers *b = &s->buf;
	uint32_t rec = h->place[h->gop.place], work = phys(h, h->chip->work);
	int direct = vpu_direct(in->plane[0]);

	h264_cabac_states(h->chip->ctx, h->gop.kind == KIND_IDR ? H264_I : H264_P, qp, 0);
	s->ctx = h->chip->ctx;
	s->chroma_qp_offset = PAR_CHROMA_QP(&h->par);
	s->dcs_en = 0;
	s->dcs_val = h->vpu.node.channel;

	b->rec_y = phys(h, rec);
	b->rec_c = phys(h, rec + h->luma_size);
	b->ref_y = b->ref_c = 0;
	if (h->gop.kind != KIND_IDR) {
		b->ref_y = phys(h, h->place[h->gop.ref]);
		b->ref_c = phys(h, h->place[h->gop.ref] + h->luma_size);
	}
	b->raw_y = direct ? in->plane[0] : phys(h, in->plane[0]);
	b->raw_c = h->grey ? phys(h, h->grey) : direct ? in->plane[1] : phys(h, in->plane[1]);
	/* The lines lie as far apart as the picture is wide, whatever its strides say. */
	b->raw_stride_y = b->raw_stride_c = direct ? 0x1000 : ALIGN16(h->par.width);
	b->stream = b->stream_tab = vpu_stream_phys();
	b->mb_qp = work + RC_WORK_MB_QP;
	b->row_in = work + RC_WORK_ROW_IN;
	b->r4c = work + RC_WORK_4C;
	b->motion = work + RC_WORK_MOTION;
	b->r54 = work + RC_WORK_54;
	b->still = work + RC_WORK_STILL;

#ifdef CHIP_T23
	/* Through the ISP's line buffer, see h264_list(): three classes of motion stay out. */
	if (direct && h->par.width % 128)
		s->motion.qp1_en = s->motion.qp2_en = s->motion.qp3_en = s->motion.avg[1] = 0;
#endif

	s->share = (struct h264_share) { 0 };
	if (h->par.shared_ref)
		s->share = (struct h264_share) { .en = 1, .margin = SHARED_MARGIN, .count = h->gop.pos };
}

/* As the frame has it; struct rc_motion has two words the other way round. */
struct frame_motion {
	uint32_t width, height;
	uint32_t r08;
	uint8_t r0c, block, r0e, r0f;
	uint32_t stride;
	uint32_t r14;
	const uint16_t *map;
};

void chip_rc_start(struct h264_enc *h)
{
	const struct frame_motion *m = h->in.ncu_valid ? h->in.ncu : NULL;
	struct rc_motion motion;
	struct rc_frame f = {
		.intra = h->gop.kind == KIND_IDR,
		.work = (uint8_t *)(uintptr_t)h->chip->work,
	};

	if (m) {
		motion = (struct rc_motion) { m->width, m->height, m->r08, m->r0c, m->block, m->r0e, m->r0f, m->r14, m->stride, m->map };
		f.motion = &motion;
	}
	rc_frame_start(&h->chip->rc, &f, &h->chip->slice);
	h->scene = h->chip->rc.scene;
	h->qp = h->chip->rc.qp;
}

static struct rc_stats stats_of(const struct h264_enc *h)
{
	const struct vpu_reg *r = h->chip->stat;
	uint32_t c84 = r[STAT_CODED_8_4].value, c2 = r[STAT_CODED_2].value;
	struct rc_stats st = {
		.bits = h->vpu.node.length * 8,
		.ac_luma = r[STAT_AC_LUMA].value,
		.ac_chroma = r[STAT_AC_CHROMA].value,
		.ac_count = r[STAT_AC_COUNT].value,
		.residual = (r[STAT_RESIDUAL_0].value & 0x7ffffff) + (r[STAT_RESIDUAL_1].value & 0x7ffffff),
		.coded = (c84 >> 16 & 0x7fff) / 16 + (c2 & 0x7fff) / 4 + (c84 & 0x7fff),
	};
	int i;

	for (i = 0; i < 4; i++)
		st.texture[i] = r[STAT_TEXTURE + i].value;
	return st;
}

/* Codes the picture, more than once if the rate control wants it.  *qp: with which it was coded in the end. */
int chip_run(struct h264_enc *h, int *qp)
{
	struct rc_stats st;
	int again;

	for (;;) {
		*qp = h->chip->rc.qp;
		fill_slice(h, *qp);
		h264_list((uint32_t *)(uintptr_t)h->chip->work, &h->chip->slice);
		if (vpu_run(&h->vpu, phys(h, h->chip->work), vpu_direct(h->in.plane[0]))) {
			h264_log(h, LOG_ERROR, "icodec_enc failed\n");
			return -1;
		}
		vpu_read(&h->vpu, h->chip->stat, STAT_REGS);
		st = stats_of(h);
		again = rc_frame_end(&h->chip->rc, &st, &h->chip->slice);
		h->qp = h->chip->rc.qp;
		/* A shared buffer no longer holds the reference. */
		if (!again || h->par.shared_ref)
			return h264_better_idr(h);
		vpu_done();
		h->scene = h->chip->rc.scene;
	}
}

void chip_settings_picture(struct h264_enc *h)
{
	(void)h;
}

void chip_picture_out(const struct h264_enc *h, struct h264e_picture *o)
{
	o->plane[0] = h->place[h->gop.place];
	o->plane[1] = h->place[h->gop.place] + h->luma_size;
	o->stride[0] = o->stride[1] = ALIGN16(h->par.width);
}

void chip_exit(struct h264_enc *h)
{
	if (!h->chip)
		return;
	rc_free(&h->chip->rc);
	enc_free(&h->par, channel_of(&h->par), h->mem);
	free(h->chip);
	h->chip = NULL;
}
