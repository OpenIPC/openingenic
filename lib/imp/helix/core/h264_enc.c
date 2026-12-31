/* SPDX-License-Identifier: MIT */
/* H.264: a picture from the caller to the finished stream. */
#include <stdlib.h>
#include <string.h>
#include "h264_int.h"

#define STREAM_GAP	0x1080		/* the callers count on a slice that begins here at the latest */
#define STREAM_SPARE	4

void h264_log(const struct h264_enc *h, int level, const char *fmt, ...)
{
	enc_log_fn *log = (enc_log_fn *)h->par.log;
	va_list ap;

	if (!log || level > h->par.log_level)
		return;
	va_start(ap, fmt);
	log(h->par.name, level, fmt, ap);
	va_end(ap);
}

static void __attribute__((format(printf, 2, 3))) level_warning(void *h, const char *fmt, ...)
{
	const struct h264_enc *e = h;
	va_list ap;

	va_start(ap, fmt);
	((enc_log_fn *)e->par.log)(e->par.name, LOG_WARNING, fmt, ap);
	va_end(ap);
}

uint32_t enc_malloc(const struct h264e_param *p, int chn, int size, int align)
{
#ifndef CHIP_T23
	(void)chn;
	return p->malloc(size, align);
#else
	return p->malloc(chn, size, align);
#endif
}

void enc_free(const struct h264e_param *p, int chn, uint32_t vaddr)
{
#ifndef CHIP_T23
	(void)chn;
	p->free(vaddr);
#else
	p->free(chn, vaddr);
#endif
}

/* ---- setup ---- */

static void setup_level(struct h264_enc *h)
{
	const struct h264e_param *p = &h->par;
	struct h264_level_use use = {
		.width = p->width, .height = p->height,
		.refs = PAR_REFS(p),
		.fps_num = p->fps_num, .fps_den = p->fps_den,
	};

	/* The vectors stay as long as the first level allows them. */
	use.mv_range = h->mv_range;
	h->level = PAR_LEVEL(p) >= 0 ? PAR_LEVEL(p) : h264_level(&use);
	if (!h->level)
		h->level = 52;
	if (!h->mv_range)
		h->mv_range = h264_level_mv(h->level);
	use.mv_range = h->mv_range;
	h264_level_fits(h->level, &use, p->log && p->log_level >= LOG_WARNING ? level_warning : NULL, h);
}

#ifdef H264E_OLD
static int profile_of(const struct h264e_param *p)
{
	return p->profile <= 66 ? 66 : p->profile >= 100 ? 100 : p->profile;
}
#else
static int profile_of(const struct h264e_param *p)
{
	(void)p;
	return 100;
}
#endif

static const char *profile_name(int profile)
{
	return profile == 66 ? "Constrained Baseline" : profile == 77 ? "Main" : profile == 100 ? "High" : "High 4:4:4 Predictive";
}

static void setup_gop(struct h264_enc *h)
{
	const struct h264e_param *p = &h->par;

#ifdef H264E_OLD
	h->gop.used = h264_gop_places(p->hskip.type, 0);
#else
	h->gop.used = h->gop.places;
#endif
	h264_gop_setup(&h->gop, p->gop, &p->hskip, PAR_SHARED(p));
}

void *h264e_init(struct h264e_param *p)
{
	struct h264_enc *h = calloc(1, sizeof *h);

	if (!h)
		return NULL;
	h->par = *p;
	h->framing = p->r18c[0] ? H264_START : H264_LENGTH;
	if (h264_check(h))
		goto fail_check;
	h->profile = profile_of(&h->par);
	setup_level(h);
	if (vpu_open(&h->vpu, VPU_H264))
		goto fail_open;
	if (chip_memory(h))
		goto fail_memory;
	h->gop.pos = -1;
	setup_gop(h);
	if (chip_rc_setup(h, -1, 0) || h264_settings_init(h))
		goto fail_rc;
	pthread_mutex_init(&h->lock, NULL);
	pthread_cond_init(&h->cond, NULL);
	if (h->level == 9)
		h264_log(h, LOG_INFO, "profile %s, level 1b\n", profile_name(h->profile));
	else
		h264_log(h, LOG_INFO, "profile %s, level %d.%d\n", profile_name(h->profile), h->level / 10, h->level % 10);
	return h;

fail_rc:
	chip_exit(h);
fail_memory:
	vpu_close(&h->vpu);
fail_open:
	h264_log(h, LOG_ERROR, "hwicodec_init failed\n");
	h264_log(h, LOG_ERROR, "icodec_init failed\n");
fail_check:
	free(h);
	return NULL;
}

void h264e_deinit(void *enc)
{
	struct h264_enc *h = enc;
	const struct h264e_param *p;

	if (!h)
		return;
	p = &h->par;
	if (h->bytes)
		h264_log(h, LOG_INFO, "kb/s:%.2f\n", (float)(h->bytes * 8.0 / h->seconds / 1000));
	h264_settings_exit(h);
	chip_exit(h);
	vpu_close(&h->vpu);
	if (h->grey)
		enc_free(p, ANY_CHN, h->grey);
	pthread_cond_destroy(&h->cond);
	pthread_mutex_destroy(&h->lock);
	free(h);
}

/* ---- the stream ---- */

/* The place behind what is there already. */
static uint8_t *stream_end(const struct h264_enc *h)
{
	return (uint8_t *)(uintptr_t)*h->in.stream + h->length;
}

static size_t stream_left(const struct h264_enc *h)
{
	return h->in.stream_size - h->length;
}

static int add_nal(struct h264_enc *h, int ref_idc, int type, size_t len)
{
	if (!len) {
		h264_log(h, LOG_ERROR, "bitstream buf size %d is too small\n", h->in.stream_size);
		return -1;
	}
	h->nal[h->nr_nal++] = (struct h264e_nal) { .r00 = ref_idc, .type = type, .r08 = 1, .length = len, .vaddr = (uint32_t)(uintptr_t)stream_end(h) };
	h->length += len;
	return 0;
}

static int add_parameter_sets(struct h264_enc *h)
{
	const struct h264e_param *p = &h->par;
	const int *crop = PAR_CROP(p);
	int fixed = p->rc_mode == RC_FIXQP;
	struct h264_seq seq = {
		.profile = h->profile, .level = h->level,
		.width = p->width, .height = p->height,
		.crop_left = crop[0], .crop_top = crop[1], .crop_right = crop[2], .crop_bottom = crop[3],
		.refs = PAR_REFS(p),
		.bypass = fixed && !p->qp,
		.video_format = 5, .full_range = -1, .primaries = 2, .transfer = 2, .matrix = -1,
		.num_units = p->fps_den, .time_scale = p->fps_num,
	};
	struct h264_pic_set pic = {
		.refs = 1, .cabac = true, .transform8 = !FLAT_4X4, .flat = FLAT_4X4,
		.init_qp = fixed ? p->qp : 26, .chroma_qp_offset = PAR_CHROMA_QP(p),
	};
	uint8_t rbsp[256];
	size_t n;

	n = h264_write_sps(rbsp, sizeof rbsp, &seq);
	h->raw += n;
	if (add_nal(h, 3, NAL_SPS, h264_write_nal(stream_end(h), stream_left(h), h->framing, 3, NAL_SPS, rbsp, n)))
		return -1;
	n = h264_write_pps(rbsp, sizeof rbsp, &pic);
	h->raw += n;
	return add_nal(h, 3, NAL_PPS, h264_write_nal(stream_end(h), stream_left(h), h->framing, 3, NAL_PPS, rbsp, n));
}

static int add_sei(struct h264_enc *h, const struct h264e_user_data *d)
{
	size_t max = d->size + d->size / 255 + 16, n;
	uint8_t *rbsp = malloc(max);
	int r;

	if (!rbsp)
		return -1;
	n = h264_write_sei(rbsp, max, d->type, d->data, d->size);
	h->raw += n;
	r = add_nal(h, 0, NAL_SEI, n ? h264_write_nal(stream_end(h), stream_left(h), h->framing, 0, NAL_SEI, rbsp, n) : 0);
	free(rbsp);
	return r;
}

static void free_user_data(struct h264_enc *h)
{
	const struct h264e_picture *pic = &h->in;
	int i;

	if (!h->owns_user_data)
		return;
	for (i = 0; i < pic->nr_user_data; i++)
		pic->free(pic->user_data[i].data);
	pic->free(pic->user_data);
	h->owns_user_data = 0;
}

/* The picture turned into an IDR after all: parameter sets go before the SEI that are there already. */
static int insert_parameter_sets(struct h264_enc *h)
{
	struct h264e_nal sei[USER_DATA_MAX];
	uint8_t *begin, *old;
	int n = h->nr_nal, len = h->length, i;

	if (!h->par.headers)
		return 0;
	memcpy(sei, h->nal, n * sizeof *sei);
	old = malloc(len ? len : 1);
	if (!old)
		return -1;
	begin = stream_end(h) - len;
	memcpy(old, begin, len);
	h->nr_nal = h->length = 0;
	if (add_parameter_sets(h) || (size_t)len > stream_left(h)) {
		free(old);
		return -1;
	}
	memcpy(stream_end(h), old, len);
	for (i = 0; i < n; i++)
		add_nal(h, sei[i].r00, sei[i].type, sei[i].length);
	free(old);
	return 0;
}

/* ---- a picture ---- */

static int add_slice(struct h264_enc *h, int qp, const uint8_t *data, size_t len)
{
	const struct h264e_param *p = &h->par;
	const struct h264_gop *g = &h->gop;
	int idr = g->kind == KIND_IDR, ref_idc = idr ? 3 : 2, type = idr ? NAL_IDR : NAL_SLICE;
	struct h264_slice_head head = {
		.type = idr ? H264_I : H264_P,
		.idr = idr, .long_term = g->long_term,
		.idr_id = h->idr_id, .frame_num = g->pos % (1 << H264_FRAME_NUM_BITS),
		.cabac = true, .set_refs = 1, .refs = 1,
		.from_long = g->long_term && !h->from_before && (g->kind == KIND_KEY || g->kind == KIND_BASE),
		.to_long = g->kind == KIND_KEY,
		.ref = true,
		.qp_delta = qp - (p->rc_mode == RC_FIXQP ? p->qp : 26),
		.deblock = qp > DEBLOCK_OFF_QP,
	};
	uint8_t bits[64];
	size_t n = h264_write_slice(bits, sizeof bits, &head);
	int max = h->in.stream_size - STREAM_GAP - h->raw - (int)n - STREAM_SPARE;

#ifndef CHIP_T23
	/* The original has no limit and an assertion for what does not fit. */
	size_t whole = h264_write_slice_nal(stream_end(h), stream_left(h), h->framing, ref_idc, type, bits, n, data, len);

	if (whole)
		return add_nal(h, ref_idc, type, whole);
#endif
	if (max < 0)
		return add_nal(h, ref_idc, type, 0);
	if (len > (size_t)max) {
		h264_log(h, LOG_WARNING, "frame type=%d, bitsteam buf size %d is too small to real bs %d, force bslen to %d\n",
			idr ? 1 : 3, h->in.stream_size - STREAM_GAP, (int)len, max);
		len = max;
	}
	return add_nal(h, ref_idc, type, h264_write_slice_nal(stream_end(h), stream_left(h), h->framing, ref_idc, type, bits, n, data, len));
}

int h264_add_slice(struct h264_enc *h, int qp)
{
	return add_slice(h, qp, vpu_stream(), vpu_stream_length(h->vpu.node.length));
}

/* One slice of skipped macroblocks instead of a dark picture. */
static int skip_picture(struct h264_enc *h)
{
	uint8_t data[1024];
	size_t n = h264_write_skipped(data, sizeof data, ALIGN16(h->par.width) / 16 * (ALIGN16(h->par.height) / 16), 0, 0);

	h->skipped = n;
	return n ? add_slice(h, 0, data, n) : -1;
}

/* The settings that waited for an IDR. */
static int begin_idr(struct h264_enc *h)
{
	int qp = h->qp;

	if (!h264_settings_idr(h))
		return 0;
	PAR_LEVEL(&h->par) = -1;	/* one that was asked for holds until here */
	setup_level(h);
	setup_gop(h);
	if (chip_rc_setup(h, qp, 0))
		return -1;
	h264_gop_next(&h->gop, 1);
	chip_rc_start(h);
	return 0;
}

/* A scene has changed: a picture larger than the last IDR may as well be one. */
int h264_better_idr(const struct h264_enc *h)
{
	const struct h264e_param *p = &h->par;

	return p->hskip.scenecut && p->hskip.type >= 5 && (h->gop.kind == KIND_KEY || h->gop.kind == KIND_BASE) &&
		h->gop.pos * p->fps_den % p->fps_num == 0 && h->vpu.node.length * 8 > h->last_idr_bits;
}

static int encode_picture(struct h264_enc *h)
{
	int i, qp, r;

	h264_gop_next(&h->gop, h->in.idr || chip_scene_idr(h));
	chip_rc_start(h);
	if (h->gop.kind == KIND_IDR && begin_idr(h))
		return -1;
	h264_settings_picture(h);
	PIC_QP(&h->in) = h->first_qp = h->qp;

	if (h->gop.kind == KIND_IDR && h->par.headers && add_parameter_sets(h))
		return -1;
	for (i = 0; i < h->in.nr_user_data; i++)
		if (add_sei(h, &h->in.user_data[i]))
			return -1;
	free_user_data(h);

	if (h->gop.kind == KIND_PLAIN && h->par.hskip.black_enhance) {
		PIC_QP(&h->in) = h->first_qp = h->qp = 0;
		h264_gop_skipped(&h->gop);
		return skip_picture(h);
	}
	h->skipped = 0;
	r = chip_run(h, &qp);
	if (r < 0)
		return -1;
	if (r) {
		vpu_done();
		h264_gop_next(&h->gop, 1);
		if (chip_rc_setup(h, h->qp, 1))
			return -1;
		chip_rc_start(h);
		if (begin_idr(h) || insert_parameter_sets(h) || chip_run(h, &qp) < 0)
			return -1;
	}
	if (h->gop.kind == KIND_IDR)
		h->last_idr_bits = h->vpu.node.length * 8;
	if (h->sliced)
		return 0;
	r = h264_add_slice(h, qp);
	vpu_done();
	return r;
}

static int check_picture(const struct h264_enc *h, const struct h264e_picture *pic)
{
	unsigned w = ALIGN16(h->par.width), lines = ALIGN16(h->par.height);

	if (pic->csp < CSP_FIRST || pic->csp > CSP_TILED)
		h264_log(h, LOG_ERROR, "Invalid input colorspace:%d\n", pic->csp);
	else if ((unsigned)pic->stride[0] < w || (unsigned)pic->stride[1] < w / 2)
		h264_log(h, LOG_ERROR, "invalidate input picture stride:(%d, %d)\n", pic->stride[0], pic->stride[1]);
	else if (pic->csp != CSP_TILED && ((unsigned)pic->height[0] < lines || (unsigned)pic->height[1] < lines / 2))
		h264_log(h, LOG_ERROR, "invalidate input picture lines(%d, %d)\n", pic->height[0], pic->height[1]);
	else if (!pic->stream || pic->stream_size <= 2 * STREAM_GAP || pic->nr_user_data > USER_DATA_MAX)
		h264_log(h, LOG_ERROR, "invalidate input nal buffer align\n");
	else
		return 0;
	h264_log(h, LOG_ERROR, "update_fenc failed\n");
	return -1;
}

static void picture_out(struct h264_enc *h)
{
	const struct h264_gop *g = &h->gop;
	struct h264e_picture *o = &h->out;

	*o = h->in;
	PIC_QP(o) = h->qp;
	o->r004 = 1;
	o->idr = g->kind == KIND_IDR;
	o->r018 = o->number;
	o->csp = 0;
	o->planes = 2;
	chip_picture_out(h, o);
	o->ref_type = g->kind == KIND_BASE && h->from_before ? KIND_PLAIN : g->kind;
}

static void unlock(void *mutex)
{
	pthread_mutex_unlock(mutex);
}

static void wait_slot(struct h264_enc *h, enum slot want)
{
	pthread_mutex_lock(&h->lock);
	pthread_cleanup_push(unlock, &h->lock);
	while (h->slot != want)
		pthread_cond_wait(&h->cond, &h->lock);
	pthread_cleanup_pop(1);
}

static void set_slot(struct h264_enc *h, enum slot s)
{
	pthread_mutex_lock(&h->lock);
	h->slot = s;
	pthread_cond_broadcast(&h->cond);
	pthread_mutex_unlock(&h->lock);
}

int h264e_encode(void *enc, struct h264e_picture *pic)
{
	struct h264_enc *h = enc;

	wait_slot(h, SLOT_EMPTY);
	h->in = *pic;
	h->owns_user_data = pic->free && pic->user_data;
	h->nr_nal = h->length = h->raw = h->sliced = h->from_before = 0;
	if (check_picture(h, pic)) {
		free_user_data(h);
		return -1;
	}
	if (encode_picture(h)) {
		free_user_data(h);
		/* The place of this picture is spoilt, and nobody has seen it. */
		h->gop.pos = -1;
		h264_log(h, LOG_ERROR, "[func:%s,line:%d]i264e_slice_write failed\n", "i264e_encode", 1427);
		return -1;
	}
	if (h->gop.kind == KIND_IDR)
		h->idr_id ^= 1;
	h->bytes += h->length;
	h->seconds += (double)h->par.fps_den / h->par.fps_num;
	picture_out(h);
#ifdef H264E_T20
	PIC_QP(pic) = h->first_qp;		/* the caller looks at the QP at once, the one it was coded with first */
#endif
	set_slot(h, SLOT_FULL);
	return 0;
}

int h264e_get_bitstream(void *enc, struct h264e_nal **nal, int *nr, struct h264e_picture **in, struct h264e_picture **out, int *a, void **ctx)
{
	struct h264_enc *h = enc;

	wait_slot(h, SLOT_FULL);
	set_slot(h, SLOT_TAKEN);
	*nal = h->nal;
	*nr = h->nr_nal;
	*in = &h->in;
	*out = &h->out;
	(void)a;
	*ctx = h;
	return h->length;
}

/* Our wait gives its lock back itself.  Without this the caller would find the one of an original library loaded besides. */
void h264e_get_bitstream_cleanup_route(void *enc)
{
	(void)enc;
}

int h264e_release_bitstream(void *enc, int a, void *ctx)
{
	(void)a;
	(void)ctx;
	set_slot(enc, SLOT_EMPTY);
	return 0;
}
