/* SPDX-License-Identifier: MIT */
/* Settings of the H.264 encoder: defaults, limits, changes while it runs. */
#include <limits.h>
#include <string.h>
#include "h264_int.h"

/* These begin at an IDR, with new parameter sets and a rate control that is set up again. */
#define AT_IDR (1u << H264E_GREY | 1u << H264E_CROP | 1u << H264E_RC | 1u << H264E_RC_TRIGGER | 1u << H264E_FPS | 1u << H264E_EVERY_IDR | \
	1u << H264E_GOP | 1u << H264E_HSKIP | 1u << H264E_SUPER_FRAME | 1u << H264E_TRANSFORM | 1u << H264E_QPG)

static int clip(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

#ifdef H264E_OLD
#define PROFILE	77
#else
#define PROFILE	-1
#endif

void h264e_param_default(struct h264e_param *p)
{
	static const struct h264e_param defaults = {
		.chip = 1, .r00c = 1, .r010 = 1, .r014 = 1, .r024 = -1, .threads = 1,
		.width = 1280, .height = 720, .csp = H264E_CSP_NV12, .profile = PROFILE,
		/* no use known but for the level (048) and the chroma offset (094) */
		.r048 = { [0] = -1, [4] = 5, -1, 2, 2, -1, [11] = 1, 1, [15] = 1, [18] = !FLAT_4X4, [20] = -1, 7, 1 },
		.max_hskip = -1, .rc_mode = RC_CBR, .qp = 30, .max_qp = 51,
		.r0d8 = { 0x3f800000, 0x3fb33333, 0x3fa66666 },	/* 1.0, 1.4, 1.3 */
		.bitrate = 2000, .r0e8 = { 1, 1500 }, .frm_qp_step = 3, .gop_qp_step = 15,
		.static_time = 2, .change_pos = 80, .quality = 4,
		.r110 = { 0x40400000, 51, 1, 1, 2 },
		.max_i_bits = 0x12c0000, .r128 = { 0xd64925, 0xa4d5ce, 1 },
		.dn_i_qp = 24, .dn_p_qp = 26,
		.headers = 1, .r18c = { 1 },
		.fps_num = 25, .fps_den = 1,
		.name = "i264e", .log_level = LOG_INFO, .r1b4 = 1,
	};

	*p = defaults;
	p->log = enc_log_default;
}

static void reduce(uint32_t *a, uint32_t *b)
{
	uint32_t x = *a, y = *b;

	if (!x || !y)
		return;
	while (y) {
		uint32_t t = x % y;

		x = y;
		y = t;
	}
	*a /= x;
	*b /= x;
}

#ifdef H264E_T20
/* The interface takes it from here. */
void h264e_reduce_fraction(uint32_t *num, uint32_t *den)
{
	reduce(num, den);
}
#endif

#ifdef H264E_T20
#define BIAS_MAX 3
#else
#define BIAS_MAX 10
#ifdef H264E_OLD
#define SCENES_MIN 0
#else
#define SCENES_MIN 1
#endif
#endif

#ifdef H264E_T20

/* In every mode, and m and n stay as they came; nobody uses them. */
static void limit_skip(struct h264e_param *p)
{
	struct h264e_hskip *s = &p->hskip;

	s->type = clip(s->type, 0, 6);
	s->same_scene = clip(s->same_scene, 0, 100);
	s->scenecut = !!s->scenecut;
	s->black_enhance = !!s->black_enhance;
	if ((int)p->max_hskip < 0)
		p->max_hskip = s->type;
}
#else
static void limit_skip(struct h264e_param *p)
{
	struct h264e_hskip *s = &p->hskip;

	if (p->rc_mode != RC_SMART)
		*s = (struct h264e_hskip) { .same_scene = SCENES_MIN };
	else if (PAR_SHARED(p))
		s->type = 0;
	s->type = clip(s->type, 0, 6);
	s->same_scene = clip(s->same_scene, SCENES_MIN, 100);
	s->scenecut = !!s->scenecut;
	s->black_enhance = !!s->black_enhance;
	if ((int)p->max_hskip < 0)
		p->max_hskip = s->type;
	if (PAR_SHARED(p))
		p->max_hskip = 0;
	if (p->rc_mode != RC_SMART)
		return;
	switch (s->type) {
	case 1:
		s->m = 1;
		s->n = 1;
		break;
	case 2:
		s->m = 1;
		s->n = 2;
		break;
	case 3:
	case 4:
		s->m = 1;
		s->n = p->gop - 1;
		break;
	default:
		s->m = p->gop - 1;
		s->n = 1;
	}
}
#endif

#define P_SMALLER 1.4f	/* than an I picture */
#define B_SMALLER 1.3f

static void limit_super(struct h264e_param *p)
{
	int pixels = ALIGN16(p->width) * ALIGN16(p->height);
	int lo = pixels * 0.06, hi = pixels * (p->width > 800 ? 2 : 4);

	PAR_SUPER_MODE(p) = clip(PAR_SUPER_MODE(p), 0, 2);
	p->max_i_bits = clip(p->max_i_bits, lo, hi);
	PAR_SUPER_P(p) = clip(PAR_SUPER_P(p), lo, p->max_i_bits / P_SMALLER);
	PAR_SUPER_B(p) = clip(PAR_SUPER_B(p), lo, PAR_SUPER_P(p) / B_SMALLER);
}

void h264_limit(struct h264e_param *p)
{
	if (!p->fps_num || !p->fps_den) {
		p->fps_num = 25;
		p->fps_den = 1;
	}
	reduce(&p->fps_num, &p->fps_den);
	if (p->gop < 1)
		p->gop = clip(p->fps_num, 1, 1500);
	p->qp = clip(p->qp, 0, 51);
	if (p->rc_mode == RC_FIXQP) {
		p->min_qp = p->qp - 3;
		p->max_qp = p->qp + 3;
	}
	p->max_qp = clip(p->max_qp, 0, 51);
	p->min_qp = clip(p->min_qp, 0, p->max_qp);
	p->bias = clip(p->bias, -BIAS_MAX, BIAS_MAX);
	p->frm_qp_step = clip(p->frm_qp_step, 2, 51);
	p->gop_qp_step = clip(p->gop_qp_step, 2, 51);
	if (p->max_bitrate < 128)
		p->max_bitrate = 128;
	p->change_pos = clip(p->change_pos, 50, 100);
	p->quality = clip(p->quality, 0, 6);
	PAR_CHROMA_QP(p) = clip(PAR_CHROMA_QP(p), -12, 12);
	limit_skip(p);
#ifdef H264E_OLD
	p->static_time = clip(p->static_time, 1, INT_MAX);
	PAR_TRIGGER(p)[1] = clip(PAR_TRIGGER(p)[1], p->max_qp, 51);
#else
	p->static_time = clip(p->static_time, 1, p->hskip.same_scene);
#endif
	limit_super(p);
}

int h264_check(struct h264_enc *h)
{
	struct h264e_param *p = &h->par;

	if (p->width < 256 || p->width % 16 || p->height < 16 || p->height % 2) {
		h264_log(h, LOG_ERROR, "invalid width x height (%dx%d)\n", p->width, p->height);
		return -1;
	}
#ifdef H264E_OLD
	if (p->csp != H264E_CSP_NV12 && p->csp != CSP_TILED) {
		h264_log(h, LOG_ERROR, "invalid final encode color space:%d (only support NV12 or T420)\n", p->csp);
		return -1;
	}
#endif
	if (p->rc_mode > RC_SMART) {
		h264_log(h, LOG_ERROR, "no ratecontrol method specified\n");
		return -1;
	}
	if (PAR_LEVEL(p) >= 0 && !h264_level_mv(PAR_LEVEL(p))) {
		h264_log(h, LOG_ERROR, "invalid level_idc: %d\n", PAR_LEVEL(p));
		return -1;
	}
	if (!p->malloc || !p->free || !p->virt_to_phys || !p->phys_to_virt) {
		h264_log(h, LOG_ERROR, "invalidate malloc func\n");
		return -1;
	}
	h264_limit(p);
	return 0;
}

int h264_settings_init(struct h264_enc *h)
{
	struct h264_settings *s = &h->set;

	if (pthread_mutex_init(&s->lock, NULL)) {
		h264_log(h, LOG_ERROR, "pthread_mutex_init failed\n");
		return -1;
	}
	s->want = h->par;
	s->mbrc = h->par.r110[2];
	s->change_ref = h->par.r110[3];
#ifdef H264E_OLD
	s->denoise = (struct h264e_denoise) { h->par.dn_type, h->par.dn_i_qp, h->par.dn_p_qp };
#endif
	return 0;
}

void h264_settings_exit(struct h264_enc *h)
{
	pthread_mutex_destroy(&h->set.lock);
}

void h264_settings_picture(struct h264_enc *h)
{
	pthread_mutex_lock(&h->set.lock);
	if (h->set.black_enhance)
		h->par.hskip.black_enhance = h->set.black_enhance - 1;
	h->set.black_enhance = 0;
	chip_settings_picture(h);
	pthread_mutex_unlock(&h->set.lock);
}

static void apply_grey(struct h264_enc *h)
{
	int size = ALIGN16(h->par.width) * ALIGN16(h->par.height) / 2;

	if (!h->set.grey && h->grey) {
		enc_free(&h->par, ANY_CHN, h->grey);
		h->grey = 0;
	} else if (h->set.grey && !h->grey) {
		h->grey = enc_malloc(&h->par, ANY_CHN, size, 0x100);
		if (h->grey)
			memset((void *)(uintptr_t)h->grey, 0x7f, size);
	}
}

static void apply_crop(struct h264e_param *p, const struct h264e_crop *c, const int *initial)
{
	int *rect = PAR_CROP(p);

	if (!c->enable) {
		memcpy(rect, initial, 4 * sizeof *rect);
		return;
	}
	rect[0] = c->x * 16;
	rect[1] = c->y * 16;
	rect[2] = p->width - (c->x + c->w) * 16;
	rect[3] = p->height - (c->y + c->h) * 16;
}

static void apply_rc(struct h264e_param *p, const struct h264e_param *want)
{
	p->rc_mode = want->rc_mode;
	p->qp = want->qp;
	p->min_qp = want->min_qp;
	p->max_qp = want->max_qp;
	p->bitrate = want->bitrate;
	p->bias = want->bias;
	p->frm_qp_step = want->frm_qp_step;
	p->gop_qp_step = want->gop_qp_step;
	p->adaptive = want->adaptive;
	p->gop_relation = want->gop_relation;
	p->static_time = want->static_time;
	p->max_bitrate = want->max_bitrate;
	p->change_pos = want->change_pos;
	p->quality = want->quality;
}

int h264_settings_idr(struct h264_enc *h)
{
	struct h264_settings *s = &h->set;
	struct h264e_param *p = &h->par;
	struct h264e_param *want = &s->want;
	unsigned changed;

	pthread_mutex_lock(&s->lock);
	changed = s->at_idr;
	s->at_idr = 0;
	if (changed & 1 << H264E_GREY)
		apply_grey(h);
	if (changed & 1 << H264E_CROP)
		apply_crop(p, &s->crop, PAR_CROP(want));
	if (changed & 1 << H264E_RC)
		apply_rc(p, want);
	if (changed & 1 << H264E_RC_TRIGGER)
		memcpy(PAR_TRIGGER(p), PAR_TRIGGER(want), 2 * sizeof(int));
	if (changed & 1 << H264E_FPS) {
		p->fps_num = want->fps_num;
		p->fps_den = want->fps_den;
	}
	if (changed & (1 << H264E_GOP | 1 << H264E_EVERY_IDR))
		p->gop = s->every_idr ? 1 : want->gop;
	if (changed & 1 << H264E_HSKIP)
		p->hskip = want->hskip;
	if (changed & 1 << H264E_SUPER_FRAME) {
		PAR_SUPER_MODE(p) = PAR_SUPER_MODE(want);
		p->max_i_bits = want->max_i_bits;
		PAR_SUPER_P(p) = PAR_SUPER_P(want);
		PAR_SUPER_B(p) = PAR_SUPER_B(want);
		PAR_SUPER_PRIO(p) = PAR_SUPER_PRIO(want);
	}
	if (changed & 1 << H264E_TRANSFORM)
		PAR_CHROMA_QP(p) = PAR_CHROMA_QP(want);
	pthread_mutex_unlock(&s->lock);
	if (changed)
		h264_limit(p);
	return !!changed;
}

/* ---- from other threads ---- */

static int set_crop(struct h264_enc *h, const struct h264e_crop *c)
{
	const struct h264e_param *p = &h->par;
	unsigned mb_w = ALIGN16(p->width) / 16, mb_h = ALIGN16(p->height) / 16;

	if (c->enable) {
		if ((int)c->w < 16 || (int)c->h < 16) {
			h264_log(h, LOG_ERROR, "reconfig param error! mb_width = %d mb_height = %d\n", c->w, c->h);
			return -1;
		}
		/* The original adds up first and takes a sum beyond 2^31. */
		if (c->w > mb_w || c->x > mb_w - c->w || c->h > mb_h || c->y > mb_h - c->h) {
			h264_log(h, LOG_ERROR, "reconfig param error! \n");
			return -1;
		}
	}
	h->set.crop = *c;
	return 0;
}

static int set_roi(struct h264_enc *h, const struct h264e_roi *r)
{
	/* The original takes 8, too, and writes behind the table. */
	if (r->index >= sizeof h->set.roi / sizeof *h->set.roi) {
		h264_log(h, LOG_ERROR, "reconfig param error! \n");
		return -1;
	}
	h->set.roi[r->index] = *r;
	return 0;
}

static int set_rc(struct h264_enc *h, const struct h264e_rc *r)
{
	struct h264e_param *w = &h->set.want;

	if (r->mode > RC_SMART) {
		/* The original remembers the mode and takes it over at the next IDR. */
		h264_log(h, LOG_ERROR, "unsupport rc_method = %d\n", r->mode);
		return -1;
	}
	w->rc_mode = r->mode;
	if (r->mode == RC_FIXQP) {
		w->qp = clip(r->qp, 0, 51);
		w->min_qp = clip(w->qp - 3, 0, 51);
		w->max_qp = clip(w->qp + 3, 0, 51);
		return 0;
	}
	w->min_qp = clip(r->min_qp, 1, 51);
	w->max_qp = clip(r->max_qp, 1, 51);
	w->bias = clip(r->bias, -BIAS_MAX, BIAS_MAX);
	w->frm_qp_step = r->frm_qp_step < 0 ? 0 : r->frm_qp_step;
	w->gop_qp_step = r->gop_qp_step < 0 ? 0 : r->gop_qp_step;
	w->gop_relation = r->gop_relation;
	if (r->mode == RC_CBR) {
		w->bitrate = r->bitrate;
		w->adaptive = r->adaptive;
	} else {
		w->static_time = r->static_time < 1 ? 1 : r->static_time;
		w->max_bitrate = r->max_bitrate < 128 ? 128 : r->max_bitrate;
		w->change_pos = clip(r->change_pos, 0, 100);
		w->quality = clip(r->quality, 0, 6);
	}
	return 0;
}

static int set_fps(struct h264_enc *h, const struct h264e_fps *f)
{
	if (!f->num || !f->den) {
		h264_log(h, LOG_ERROR, "reconfig fps param error! i_fps_num = %u, i_fps_den = %u\n", f->num, f->den);
		return -1;
	}
	h->set.want.fps_num = f->num;
	h->set.want.fps_den = f->den;
	return 0;
}

static int set_denoise(struct h264_enc *h, const struct h264e_denoise *d)
{
	if ((unsigned)d->type > 2) {
		h264_log(h, LOG_ERROR, "reconfig denoise param error! \n");
		return -1;
	}
	h->set.denoise = *d;
	/* The callers are told by reading it back. */
	if (!DENOISE(&h->par))
		h->set.denoise.type = 0;
	return 0;
}

static int set_hskip(struct h264_enc *h, const struct h264e_hskip *s)
{
	if (h->gop.places == 2 && (int)s->type > 1) {
		h264_log(h, LOG_ERROR, "reconfig hskip param error! \n");
		return -1;
	}
	h->set.want.hskip = *s;
	return 0;
}

static void set_super(struct h264e_param *w, const struct h264e_super *s)
{
	PAR_SUPER_MODE(w) = clip(s->mode, 0, 2);
	w->max_i_bits = s->i_bits;
	PAR_SUPER_P(w) = s->p_bits;
	PAR_SUPER_B(w) = s->b_bits;
	PAR_SUPER_PRIO(w) = PAR_SUPER_MODE(w);	/* as the original, whatever was asked */
}

int h264e_set_param(void *enc, int what, const void *v)
{
	struct h264_enc *h = enc;
	struct h264e_param *w = &h->set.want;
	const int *n = v;
	int r = 0;

	pthread_mutex_lock(&h->set.lock);
	switch (what) {
	case H264E_GREY:		h->set.grey = *n; break;
	case H264E_CROP:		r = set_crop(h, v); break;
	case H264E_ROI:			r = set_roi(h, v); break;
	case H264E_RC:			r = set_rc(h, v); break;
	case H264E_RC_TRIGGER:		memcpy(PAR_TRIGGER(w), n, 2 * sizeof *n); break;
	case H264E_FPS:			r = set_fps(h, v); break;
	case H264E_EVERY_IDR:		h->set.every_idr = *n; break;
	case H264E_GOP:			w->gop = *n; break;
	case H264E_DENOISE:		r = set_denoise(h, v); break;
	case H264E_HSKIP:		r = set_hskip(h, v); break;
	case H264E_BLACK_ENHANCE:	w->hskip.black_enhance = !!*n; h->set.black_enhance = 1 + !!*n; break;
	case H264E_MBRC:		h->set.mbrc = !!*n; break;
	case H264E_CHANGE_REF:		h->set.change_ref = !!*n; break;
	case H264E_SUPER_FRAME:		set_super(w, v); break;
	case H264E_TRANSFORM:		PAR_CHROMA_QP(w) = *n; break;
#ifndef H264E_T20
	case H264E_QPG:			h->set.qpg = *n; break;
#endif
#ifdef CHIP_T30
	case H264E_RENC_MULT:		h->set.renc_mult = *n; break;
#endif
	default:
		h264_log(h, LOG_ERROR, "error param id\n");
		r = -1;
	}
	if (!r)
		h->set.at_idr |= 1u << what & AT_IDR;
	pthread_mutex_unlock(&h->set.lock);
	return r;
}

int h264e_get_param(void *enc, int what, void *v)
{
	struct h264_enc *h = enc;
	const struct h264e_param *w = &h->set.want, *p = &h->par;
	struct h264e_roi *roi = v;
	struct h264e_rc *rc = v;
	int *n = v, r = 0;

	pthread_mutex_lock(&h->set.lock);
	switch (what) {
	case H264E_GREY:	*n = h->set.grey; break;
	case H264E_CROP:	*(struct h264e_crop *)v = h->set.crop; break;
	case H264E_ROI:
		if (roi->index >= sizeof h->set.roi / sizeof *h->set.roi) {
			h264_log(h, LOG_ERROR, "reconfig param error! \n");
			r = -1;
			break;
		}
		memcpy(&roi->enable, &h->set.roi[roi->index].enable, 7);
		break;
	case H264E_RC:
		rc->mode = w->rc_mode;
		rc->qp = w->qp;
		rc->max_qp = w->max_qp;
		rc->min_qp = w->min_qp;
		rc->bitrate = w->bitrate;
		rc->bias = w->bias;
		rc->frm_qp_step = w->frm_qp_step;
		rc->gop_qp_step = w->gop_qp_step;
		rc->adaptive = w->adaptive;
		rc->gop_relation = w->gop_relation;
		rc->static_time = w->static_time;
		rc->max_bitrate = w->max_bitrate;
		rc->change_pos = w->change_pos;
		rc->quality = w->quality;
		break;
	case H264E_RC_TRIGGER:	memcpy(n, PAR_TRIGGER(w), 2 * sizeof *n); break;
	case H264E_FPS:
		((struct h264e_fps *)v)->num = w->fps_num;
		((struct h264e_fps *)v)->den = w->fps_den;
		break;
	case H264E_EVERY_IDR:	*n = h->set.every_idr; break;
	case H264E_GOP:		*n = w->gop; break;
	case H264E_DENOISE:	*(struct h264e_denoise *)v = h->set.denoise; break;
	case H264E_HSKIP:	*(struct h264e_hskip *)v = w->hskip; break;
	case H264E_MBRC:	*n = h->set.mbrc; break;
	case H264E_CHANGE_REF:	*n = h->set.change_ref; break;
	case H264E_SUPER_FRAME:
		*(struct h264e_super *)v = (struct h264e_super) { PAR_SUPER_MODE(p), p->max_i_bits, PAR_SUPER_P(p), PAR_SUPER_B(p), PAR_SUPER_PRIO(p) };
		break;
	case H264E_TRANSFORM:	*n = PAR_CHROMA_QP(p); break;
#ifndef H264E_T20
	case H264E_QPG:		*n = h->set.qpg; break;
#endif
#ifdef CHIP_T30
	case H264E_RENC_MULT:	*n = h->set.renc_mult; break;
#endif
	default:
		h264_log(h, LOG_ERROR, "error param id\n");
		r = -1;
	}
	pthread_mutex_unlock(&h->set.lock);
	return r;
}
