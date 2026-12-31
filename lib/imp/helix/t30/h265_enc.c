/* SPDX-License-Identifier: MIT */
/* H.265 on T30: a picture from the caller to the finished stream. */
#include <stdlib.h>
#include <string.h>
#include "h265_int.h"
#include "helix_regs.h"

/* Memory: the places, for each some room to align it, and the register list. */
#define LIST_SIZE	0x5000
#define PLACE_ALIGN	0x100
#define EDGE		16		/* lines and columns around a reconstructed picture */
#define LUMA_LINES	32
#define LUMA_MORE	0x400
#define CHROMA_LINES	40
#define CHROMA_MORE	0x380

/* From imp_isp.h of T30. */
enum { ISP_DAY = 0, TEMPER_AUTO = 1 };
struct isp_temper { int type; uint8_t strength; };
int IMP_ISP_Tuning_GetISPRunningMode(int *mode);
int IMP_ISP_Tuning_GetTemperDnsAttr(struct isp_temper *);
#define CHANGED_MUCH	60u		/* residual for each macroblock */
#define WEAK_LIGHT	94		/* strength of the denoising from which on it is dark */

_Static_assert(LIST_SIZE >= 8 * H265_LIST_MAX(RC30_H265_MAP), "register list");

void h265_log(int level, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	enc_log_default("i265e", level, fmt, ap);
	va_end(ap);
}

/* What concerns the unit has its name in the log. */
static void __attribute__((format(printf, 1, 2))) unit_error(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	enc_log_default("hwicodec", LOG_ERROR, fmt, ap);
	va_end(ap);
}

/* ---- setup ---- */

static void setup_level(struct h265_enc *h)
{
	const struct h265e_param *p = &h->par;
	const char *profile = PAR_STILL_PROFILE(p) ? "Main Still Picture" : "Main", *tier;

	h->level = h265_level(p->width, p->height, p->fps_num, p->fps_den, p->bitrate);
	h->high_tier = h265_high_tier(h->level, p->bitrate);
	if (!h->level)
		h->level = 255;		/* 8.5: no limits */
	tier = h->high_tier ? "High" : "Main";
	if (h->level % 30)
		h265_log(LOG_INFO, "%s profile, Level-%d.%d (%s tier)\n", profile, h->level / 30, h->level % 30 / 3, tier);
	else
		h265_log(LOG_INFO, "%s profile, Level-%d (%s tier)\n", profile, h->level / 30, tier);
}

/* The rate control brings the bit rate into its limits, and it stays there. */
static void setup_rc(struct h265_enc *h)
{
	struct h265e_param *p = &h->par;
	struct rc_cfg *c = &h->rc_cfg;

	c->mode = p->rc_mode;
	c->width = p->width;
	c->height = p->height;
	c->gop = p->gop;
	c->fps_num = p->fps_num;
	c->fps_den = p->fps_den;
	c->stat_time = p->static_time;
	c->kbit = p->bitrate;
	c->qp = p->qp;
	c->qp_min = p->min_qp;
	c->qp_max = p->max_qp;
	c->i_bias = p->bias;
	c->i_step = p->gop_qp_step;
	c->p_step = p->frm_qp_step;
	c->change_pos = p->change_pos;
	c->quality = p->quality;
	c->i_gops = p->hskip.same_scene;
	h->changed_much = false;
	rc30_h265_setup(&h->rc, c);
	if (p->rc_mode != RC_FIXQP)
		p->bitrate = c->kbit;
}

static int setup_memory(struct h265_enc *h)
{
	const struct h265e_param *p = &h->par;
	int stride = p->width + 2 * EDGE, lines = ALIGN(p->height, 16), places, place, size, i;

	h->dpb.max_refs = (int)p->max_hskip >= 2 ? 2 : 1;
	places = h->dpb.max_refs + 1;
	h->luma_size = stride * (lines + LUMA_LINES) + LUMA_MORE;
	place = h->luma_size + stride * (lines / 2 + CHROMA_LINES) + CHROMA_MORE;
	size = LIST_SIZE + places * (place + PLACE_ALIGN);
	h->mem = p->malloc(size, PLACE_ALIGN);
	if (!h->mem) {
		unit_error("malloc buf_base size:%d failed\n", size);
		unit_error("init bpool failed\n");
		return -1;
	}
	place = ALIGN(place, PLACE_ALIGN);
	for (i = 0; i < places; i++) {
		h->place[i] = h->mem + i * place + stride * EDGE + EDGE * 16;
		h->dpb.free[i] = i;
	}
	h->dpb.nr_free = places;
	h->list = (uint32_t *)(uintptr_t)(h->mem + places * place);
	return 0;
}

void *h265e_init(struct h265e_param *par)
{
	struct h265_enc *h = calloc(1, sizeof *h);
	struct h265e_param *p;

	if (!h)
		return NULL;
	p = &h->par;
	*p = *par;
	if (p->hskip.type > 1 || !p->malloc || !p->free || !p->virt_to_phys) {
		h265_log(LOG_ERROR, "invalid param\n");
		goto fail_param;
	}
	if (p->csp != H264E_CSP_NV12) {
		h265_log(LOG_WARNING, "clip to NV12 format for we only supported it internally, csp=%d\n", p->csp);
		p->csp = H264E_CSP_NV12;
	}
	h->min_gop = 25;
	h265_limit(h);
	setup_rc(h);
	setup_level(h);
	/* The original ends the process where one of these two fails. */
	if (vpu_open(&h->vpu, VPU_H265))
		goto fail_open;
	if (setup_memory(h))
		goto fail_memory;
	if (PAR_GREY(p) && h265_grey(h)) {
		h265_log(LOG_WARNING, "malloc m_uvColor2GrayBuf failed\n, close color to gray function\n");
		PAR_GREY(p) = 0;
	}
	h265_settings_init(h);
	h->pos = -1;
	pthread_mutex_init(&h->lock, NULL);
	pthread_cond_init(&h->cond, NULL);
	return h;

fail_memory:
	vpu_close(&h->vpu);
fail_open:
	unit_error("init failed\n");
	h265_log(LOG_ERROR, "hwicodec_init failed\n");
	h265_log(LOG_ERROR, "codec_init failed\n");
fail_param:
	free(h);
	return NULL;
}

void h265e_deinit(void *enc)
{
	struct h265_enc *h = enc;

	if (!h)
		return;
	if (h->grey)
		h->par.free(h->grey);
	h->par.free(h->mem);
	vpu_close(&h->vpu);
	h265_settings_exit(h);
	pthread_cond_destroy(&h->cond);
	pthread_mutex_destroy(&h->lock);
	free(h);
}

/* ---- the references ---- */

static void drop_refs(struct h265_dpb *d, int keep)
{
	int i;

	for (i = keep; i < d->nr_refs; i++)
		d->free[d->nr_free++] = d->ref[i].place;
	if (d->nr_refs > keep)
		d->nr_refs = keep;
}

/* The picture before becomes the nearest reference, and the next free place is that of this one. */
static void add_ref(struct h265_dpb *d)
{
	drop_refs(d, d->max_refs - 1);
	if (d->nr_refs)
		d->ref[1] = d->ref[0];
	d->ref[0].place = d->free[0];
	d->ref[0].pos = d->last;
	d->nr_refs++;
	memmove(d->free, d->free + 1, --d->nr_free);
}

/* The day mode, but the picture is so noisy that the ISP smooths it strongly. */
static bool is_weak_light(void)
{
	int mode;
	struct isp_temper dns;

	if (IMP_ISP_Tuning_GetISPRunningMode(&mode) < 0 || mode != ISP_DAY)
		return false;
	return IMP_ISP_Tuning_GetTemperDnsAttr(&dns) >= 0 && dns.type == TEMPER_AUTO && dns.strength >= WEAK_LIGHT;
}

static void next_picture(struct h265_enc *h)
{
	const struct h264e_hskip *s = &h->par.hskip;
	unsigned gop = h->par.gop;
	struct h265_dpb *d = &h->dpb;
	bool sparse = h->weak_light && s->type == 1 && s->m;	/* only every (m + 1)th becomes a reference */

	h->idr = h->pos < 0 || h->in.idr;
	h->pos++;
	if (!h->idr && gop && h->pos % gop == 0)
		h->idr = h->pos % (gop * s->same_scene) == 0 || h->scene == RC30_STRONG;
	if (h->idr) {
		h->pos = 0;
		drop_refs(d, 0);
	} else if (!sparse || h->pos % (s->m + 1) == 1 || h->changed_much) {
		add_ref(d);
	}
	d->last = h->pos;
}

/* ---- the stream ---- */

static uint8_t *stream_end(const struct h265_enc *h)
{
	return (uint8_t *)(uintptr_t)*h->in.stream + h->length;
}

static int add_nal(struct h265_enc *h, int type, const uint8_t *head, size_t head_len, const uint8_t *data, size_t len)
{
	size_t n = head_len ? h265_write_nal(stream_end(h), h->in.stream_size - h->length, type, head, head_len, data, len) : 0;

	if (!n) {
		h265_log(LOG_ERROR, "bitstream buf size %d is too small\n", h->in.stream_size);
		return -1;
	}
	h->nal[h->nr_nal++] = (struct h265e_nal){ .type = type, .length = n, .vaddr = (uint32_t)(uintptr_t)stream_end(h) };
	h->length += n;
	return 0;
}

static struct h265_seq sequence(const struct h265_enc *h)
{
	const struct h265e_param *p = &h->par;

	struct h265_seq seq = {
		.profile = PAR_STILL_PROFILE(p) ? 3 : 1, .level = h->level, .high_tier = h->high_tier,
		.width = p->width, .height = p->height, .refs = REFS_MAX, .sao = true,
		.num_units = p->fps_den, .time_scale = p->fps_num,
	};

	/* As the original: the numbers of columns and lines, where E.3.1 wants distances from the edges in units of chroma. */
	if (h->window.left > 0 && h->window.left < h->window.right)
		memcpy(seq.display, (int[]){ h->window.left, h->window.right, h->window.top, h->window.bottom }, sizeof seq.display);
	return seq;
}

/* The smallest block with a QP of its own has 64 >> n lines. */
static int qp_depth(const struct h265e_param *p)
{
	int n = 0;

	while (n < 3 && 64 >> n > PAR_QP_BLOCK(p))
		n++;
	return n;
}

static int add_parameter_sets(struct h265_enc *h)
{
	const struct h265e_param *p = &h->par;
	struct h265_seq seq = sequence(h);
	struct h265_pic_set pic = { .qp_depth = qp_depth(p), .cb_qp_offset = PAR_CB_QP(p), .cr_qp_offset = PAR_CR_QP(p) };
	uint8_t rbsp[256];

	return add_nal(h, H265_NAL_VPS, rbsp, h265_write_vps(rbsp, sizeof rbsp, &seq), NULL, 0) ||
		add_nal(h, H265_NAL_SPS, rbsp, h265_write_sps(rbsp, sizeof rbsp, &seq), NULL, 0) ||
		add_nal(h, H265_NAL_PPS, rbsp, h265_write_pps(rbsp, sizeof rbsp, &pic), NULL, 0) ? -1 : 0;
}

static int add_user_data(struct h265_enc *h, const struct h265e_user_data *d)
{
	size_t max = d->size + d->size / 255 + 32;
	uint8_t *rbsp = malloc(max);
	int r;

	if (!rbsp)
		return -1;
	r = add_nal(h, H265_NAL_SEI, rbsp, h265_write_user_data(rbsp, max, d->data, d->size), NULL, 0);
	free(rbsp);
	return r;
}

static int add_slice(struct h265_enc *h, const struct h265_slice *s)
{
	const struct h265_dpb *d = &h->dpb;
	struct h265_seq seq = sequence(h);
	struct h265_slice_head head = {
		.idr = h->idr, .intra = h->idr, .poc = h->pos,
		.sao_luma = s->sao_luma, .sao_chroma = s->sao_chroma,
		.merge_cand = s->merge_cand, .qp = s->qp,
	};
	uint8_t bits[64];
	int i;

	if (!h->idr)
		head.nr_refs = d->nr_refs;
	for (i = 0; i < head.nr_refs; i++) {
		head.ref[i] = h->pos - d->ref[i].pos;
		head.used[i] = true;
	}
	return add_nal(h, h->idr ? H265_NAL_IDR : H265_NAL_P, bits, h265_write_slice(bits, sizeof bits, &seq, &head),
		vpu_stream(), vpu_stream_length(h->vpu.node.length));
}

/* ---- a picture ---- */

static uint32_t phys(const struct h265_enc *h, uint32_t vaddr)
{
	return h->par.virt_to_phys(vaddr);
}

static void fill_slice(struct h265_enc *h, struct h265_slice *s)
{
	const struct h265e_picture *in = &h->in;
	const struct h265e_param *p = &h->par;
	uint32_t rec = h->place[h->dpb.free[0]];
	int i;

	s->width = p->width;
	s->height = p->height;
	s->raw_format = 0;
	s->raw_y = phys(h, in->plane[0]);
	s->raw_c = phys(h, PAR_GREY(p) ? h->grey : in->plane[1]);
	s->raw_stride_y = in->stride[0];
	s->raw_stride_c = in->stride[1];
	s->rec_y = phys(h, rec);
	s->rec_c = phys(h, rec + h->luma_size);
	s->rec_stride_y = p->width / 2;
	s->rec_stride_c = p->width;
	s->ref_y = s->ref_c = 0;
	if (!h->idr) {
		uint32_t ref = h->place[h->dpb.ref[0].place];

		s->ref_y = phys(h, ref);
		s->ref_c = phys(h, ref + h->luma_size);
	}
	s->ref_stride_y = s->ref_stride_c = p->width;
	s->stream = vpu_stream_phys();
	s->r118 = qp_depth(p);
	s->wpp = 1;
	s->r37 = PAR_CB_QP(p);
	h265_ctx_start(h->ctx, h->idr, s->qp);
	s->ctx = h->ctx;
	for (i = 0; i < ROI_MAX; i++) {
		const struct h264e_roi *r = &h->roi[i];

		s->region[i] = (struct h264_region){
			.on = r->enable, .relative = r->relative, .qp = r->qp,
			.corners = r->x0 | r->x1 << 8 | r->y0 << 16 | (uint32_t)r->y1 << 24,
		};
	}
}

struct reg_reader {
	struct vpu *vpu;
	bool failed;
};

static uint32_t read_reg(void *ctx, uint32_t reg)
{
	struct reg_reader *rd = ctx;
	struct vpu_reg r = { .addr = reg - HELIX_BASE };

	/* One that fails is reported, and the rest is not asked for. */
	if (!rd->failed)
		rd->failed = vpu_read(rd->vpu, &r, 1);
	return r.value;
}

/* Runs the unit until the rate control is content.  0: the stream buffer is ours until vpu_done(). */
static int run(struct h265_enc *h, struct rc30_h265_unit *u)
{
	struct rc30_stats st;

	for (;;) {
		struct reg_reader rd = { .vpu = &h->vpu };

		fill_slice(h, &u->s);
		if (!qp_depth(&h->par))		/* no block may have a QP of its own */
			u->s.crp_sizes = 0;
		h265_list(h->list, &u->s);
		if (vpu_run(&h->vpu, phys(h, (uint32_t)(uintptr_t)h->list), 0))
			return -1;
		memset(&st, 0, sizeof st);
		st.bits = h->vpu.node.length * 8;
		st.cost = h->vpu.node.cost;
		rc30_h265_read(&h->rc, read_reg, &rd, &st);
		if (!rc30_h265_end(&h->rc, &st, u)) {
			if (h->rc.type == RC30_P && h->rc.mode != RC_FIXQP)
				h->changed_much = st.residual > CHANGED_MUCH * h->rc.mbs;
			return 0;
		}
		vpu_done();
	}
}

static int encode_picture(struct h265_enc *h)
{
	const struct h265e_picture *in = &h->in;
	struct rc30_h265_unit *u = &h->unit[h->nr_pictures++ % 2];
	int i, r;

	next_picture(h);
	if (h->idr) {
		if (h->par.hskip.type == 1 && h->par.hskip.m > 1)	/* otherwise it stays as it was, as in the original */
			h->weak_light = is_weak_light();
		if (h265_settings_idr(h)) {
			setup_rc(h);
			setup_level(h);
		}
	}
	h265_settings_picture(h);
	h->scene = h->rc.scene;		/* the next picture knows this one's, as in the original */
	rc30_h265_start(&h->rc, h->idr, u);

	if (h->idr && add_parameter_sets(h))
		return -1;
	for (i = 0; i < in->nr_user_data; i++)
		if (add_user_data(h, &in->user_data[i]))
			return -1;
	if (run(h, u))
		return -1;
	r = add_slice(h, &u->s);
	vpu_done();
	h->out.type = u->s.qp;
	return r;
}

static int check_picture(const struct h265_enc *h, const struct h265e_picture *pic)
{
	const struct h265e_param *p = &h->par;

	if (pic->csp != H264E_CSP_NV12)
		h265_log(LOG_ERROR, "Invalid input colorspace:%d\n", pic->csp);
	else if (pic->stride[0] < p->width || pic->stride[1] < p->width)
		h265_log(LOG_ERROR, "invalidate input picture stride:(%d, %d)\n", pic->stride[0], pic->stride[1]);
	else if (pic->height[0] < p->height || pic->height[1] < p->height / 2)
		h265_log(LOG_ERROR, "invalidate input picture lines(%d, %d)\n", pic->height[0], pic->height[1]);
	else if (!pic->stream || !*pic->stream || pic->stream_size <= 0 || (unsigned)pic->nr_user_data > USER_DATA_MAX)
		h265_log(LOG_ERROR, "invalidate input nal buffer\n");
	else
		return 0;
	return -1;
}

static void unlock(void *mutex)
{
	pthread_mutex_unlock(mutex);
}

static void wait_slot(struct h265_enc *h, enum slot want)
{
	pthread_mutex_lock(&h->lock);
	pthread_cleanup_push(unlock, &h->lock);
	while (h->slot != want)
		pthread_cond_wait(&h->cond, &h->lock);
	pthread_cleanup_pop(1);
}

static void set_slot(struct h265_enc *h, enum slot s)
{
	pthread_mutex_lock(&h->lock);
	h->slot = s;
	pthread_cond_broadcast(&h->cond);
	pthread_mutex_unlock(&h->lock);
}

int h265e_encode(void *enc, struct h265e_picture *pic)
{
	struct h265_enc *h = enc;
	int i;

	wait_slot(h, SLOT_EMPTY);
	if (check_picture(h, pic))
		return -1;
	h->in = h->out = *pic;
	h->nr_nal = h->length = 0;
	if (encode_picture(h)) {
		/* The place of this picture is spoilt, and nobody has seen it. */
		h->pos = -1;
		return -1;
	}
	h->out.idr = h->idr;
	h->out.ref_type = h->idr ? 0 : 2;
	if (pic->release_frame && pic->vaddr)
		pic->release_frame(pic->frame, pic->vaddr);
	for (i = 0; pic->release_user_data && i < pic->nr_user_data; i++)
		pic->release_user_data(pic->queue, pic->user_data[i].elem);
	set_slot(h, SLOT_FULL);
	return 0;
}

int h265e_get_bitstream(void *enc, struct h265e_nal **nal, int *nr, struct h265e_picture **in, struct h265e_picture **out, int *a, void **ctx)
{
	struct h265_enc *h = enc;

	wait_slot(h, SLOT_FULL);
	set_slot(h, SLOT_TAKEN);
	*nal = h->nal;
	*nr = h->nr_nal;
	*in = &h->in;
	*out = &h->out;
	*a = 0;
	*ctx = h;
	return 0;
}

/* Our wait gives its lock back itself.  Without this the caller would find the one of an original library loaded besides. */
void h265e_get_bitstream_cleanup_route(void *enc)
{
	(void)enc;
}

int h265e_release_bitstream(void *enc, int a, void *ctx)
{
	(void)a;
	(void)ctx;
	set_slot(enc, SLOT_EMPTY);
	return 0;
}
