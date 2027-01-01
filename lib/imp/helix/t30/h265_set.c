/* SPDX-License-Identifier: MIT */
/* Settings of the H.265 encoder: defaults, limits, changes while it runs. */
#include <string.h>
#include "h265_int.h"

/* These begin at an IDR, with a rate control that is set up again. */
#define AT_IDR (1u << H264E_GREY | 1u << H264E_CROP | 1u << H264E_RC | 1u << H264E_FPS | 1u << H265E_EVERY_IDR | \
	1u << H264E_GOP | 1u << H264E_HSKIP | 1u << H264E_SUPER_FRAME | 1u << H264E_TRANSFORM | 1u << H264E_QPG)

#define P_SMALLER	1.4f	/* than an I picture */
#define B_SMALLER	1.3f

static int clip(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

int h265e_param_default(struct h265e_param *p)
{
	static const struct h265e_param defaults = {
		.chip = 3, .r008 = 5, .r00c = 4,
		.fps_num = 25, .fps_den = 1, .gop = 50, .csp = H264E_CSP_NV12,
		/* no use known but for the chroma offsets (03c), the block of a QP (098) and the larger pictures (14c) */
		.r038 = { [1] = -3, -3 },
		.qp = 42,
		.r054 = { [1] = 0x33333333, 0x3fe33333, 0x60000000, 0x3ff66666, 0xc0000000, 0x3ff4cccc },	/* 0.6, 1.4, 1.3 */
		.frm_qp_step = 3, .gop_qp_step = 15,
		.r078 = { [3] = 0x3ff00000, [6] = 0xcccccccd, 0x3feccccc, 16 },	/* 1.0, 0.9 */
		.max_qp = 69, .static_time = 2, .fluc_level = 2,
		.change_pos = 80, .quality = 4,
		.max_hskip = -1, .r14c = 2,
		.r154 = {
			[2] = 1, [7] = 5, [9] = 2, 2, 2, [22] = 8, 1, 0x10101, [27] = 1, 1, 0x100, [31] = 250, 64, 8,
			[35] = 32, 1, 1, [42] = 2, 3, [45] = 1, 2, 57, 1000000, [51] = 1, 2, [60] = 2,
		},
	};

	*p = defaults;
	PAR_LOG(p) = (int)(uintptr_t)enc_log_default;
	return 0;
}

#define RENC_MULT_DEFAULT 0x3f99999a		/* 1.2f; the caller's setting is a float */

/* 0: as many as allowed */
static int limit_bits(int v, int max)
{
	return v ? clip(v, 1024, max) : max;
}

void h265_limit(struct h265_enc *h)
{
	struct h265e_param *p = &h->par;
	unsigned rate;
	int mbs, max;

	p->width = clip(ALIGN(p->width, 16), 256, 4096);
	p->height = clip(ALIGN(p->height, 8), 16, 2304);
	mbs = (p->width >> 4) * ((p->height + 15) >> 4);
	if (!p->fps_num || !p->fps_den) {
		p->fps_num = 25000;
		p->fps_den = 1000;
	}
	/*
	 * A GOP takes a second or 25 pictures at least, so the rate decides over "each picture an IDR", too.
	 * As the original: a lower rate lowers the limit, a higher one does not raise it again.
	 */
	rate = p->fps_num / p->fps_den;
	if (rate < h->min_gop)
		h->min_gop = rate ? rate : 1;
	if ((unsigned)p->gop < h->min_gop)
		p->gop = h->min_gop;
	PAR_CB_QP(p) = clip(PAR_CB_QP(p) > PAR_CR_QP(p) ? PAR_CB_QP(p) : PAR_CR_QP(p), -12, 12);
	PAR_CR_QP(p) = PAR_CB_QP(p);
	PAR_QP_BLOCK(p) = clip(PAR_QP_BLOCK(p), 8, 64);

	p->rc_mode = clip(p->rc_mode, RC_FIXQP, RC_SMART);
	if (p->rc_mode == RC_FIXQP)
		p->bitrate = 0;
	p->qp = clip(p->qp, 0, 51);
	p->max_qp = clip(p->max_qp, 0, 51);
	p->min_qp = clip(p->min_qp, 0, p->max_qp);
	p->bias = clip(p->bias, -10, 10);
	if (!p->static_time)
		p->static_time = 1;
	p->fluc_level = clip(p->fluc_level, 0, 4);
	p->change_pos = clip(p->change_pos, 50, 100);
	p->quality = clip(p->quality, 0, 7);
	if (p->frm_qp_step > 15)
		p->frm_qp_step = 15;
	if (p->gop_qp_step > 30)
		p->gop_qp_step = 30;

	p->hskip.same_scene = clip(p->hskip.same_scene, 1, 100);
	p->hskip.m = p->hskip.type ? clip(p->hskip.m, 0, p->gop - 1) : p->gop > 0 ? p->gop - 1 : 0;
	p->hskip.n = 1;

	PAR_SUPER_MODE(p) = clip(PAR_SUPER_MODE(p), 0, 2);
	PAR_SUPER_PRIO(p) = clip(PAR_SUPER_PRIO(p), 0, 2);
	/* the most a picture may have, as for the bit rate */
	max = (p->width <= 800 ? mbs / 2 : mbs * 3 / 10) * 1024;
	p->max_i_bits = limit_bits(p->max_i_bits, max);
	PAR_SUPER_P(p) = limit_bits(PAR_SUPER_P(p), p->max_i_bits / P_SMALLER);
	PAR_SUPER_B(p) = limit_bits(PAR_SUPER_B(p), PAR_SUPER_P(p) / B_SMALLER);
}

void h265_settings_init(struct h265_enc *h)
{
	pthread_mutex_init(&h->set.lock, NULL);
	h->set.want = h->par;
	h->renc_mult = RENC_MULT_DEFAULT;
}

void h265_settings_exit(struct h265_enc *h)
{
	pthread_mutex_destroy(&h->set.lock);
}

void h265_settings_picture(struct h265_enc *h)
{
	pthread_mutex_lock(&h->set.lock);
	/* H.265 has none.  What was set with the skip type is lost by then, too, as in the original. */
	if (h->set.black_enhance_set)
		h->par.hskip.black_enhance = 0;
	h->set.black_enhance_set = false;
	memcpy(h->roi, h->set.roi, sizeof h->roi);
	if (h->set.renc_mult_set)
		h->renc_mult = h->set.renc_mult;
	h->set.renc_mult_set = false;
	pthread_mutex_unlock(&h->set.lock);
}

int h265_grey(struct h265_enc *h)
{
	int size = ALIGN(h->par.width, 16) * ALIGN(h->par.height, 16) / 2;

	if (!h->grey) {
		h->grey = h->par.malloc(size, 0x100);
		if (!h->grey)
			return -1;
		memset((void *)(uintptr_t)h->grey, 0x7f, size);
	}
	return 0;
}

/* As the original, which takes the limits of the columns for the lines and puts them in their place. */
static void apply_crop(struct h265_enc *h, const struct h265e_crop *c)
{
	int max = h->par.width - 256, right = c->x + c->w - 1;
	struct h265_window *w = &h->window;

	w->left = clip(c->x, 0, max);
	w->right = right < max ? right : max;
	w->top = w->left;
	w->bottom = w->right < w->top ? w->top : w->right;
}

static void apply_rc(struct h265e_param *p, const struct h265e_param *want)
{
	p->rc_mode = want->rc_mode;
	if (p->rc_mode == RC_FIXQP) {
		p->qp = want->qp;
		p->max_qp = want->max_qp;
		p->min_qp = want->min_qp;
		return;
	}
	p->max_qp = want->max_qp;
	p->min_qp = want->min_qp;
	p->bitrate = want->bitrate;
	p->bias = want->bias;
	p->static_time = want->static_time;
	p->frm_qp_step = want->frm_qp_step;
	p->gop_qp_step = want->gop_qp_step;
	p->fluc_level = want->fluc_level;
	if (p->rc_mode != RC_CBR) {
		p->change_pos = want->change_pos;
		p->quality = want->quality;
	}
}

bool h265_settings_idr(struct h265_enc *h)
{
	struct h265_settings *s = &h->set;
	struct h265e_param *p = &h->par, *want = &s->want;
	unsigned changed;

	pthread_mutex_lock(&s->lock);
	changed = s->at_idr;
	s->at_idr = 0;
	if (changed & 1 << H264E_GREY) {
		PAR_GREY(p) = PAR_GREY(want);
		if (PAR_GREY(p) && h265_grey(h)) {
			h265_log(LOG_WARNING, "ckMalloc m_uvColor2GrayBuf failed\n");
			PAR_GREY(p) = PAR_GREY(want) = 0;
		}
	}
	if (changed & 1 << H264E_CROP)
		apply_crop(h, &s->crop);
	if (changed & 1 << H264E_RC)
		apply_rc(p, want);
	if (changed & 1 << H264E_FPS) {
		p->fps_num = want->fps_num;
		p->fps_den = want->fps_den;
	}
	if (changed & (1 << H264E_GOP | 1 << H265E_EVERY_IDR))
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
	if (changed & 1 << H264E_TRANSFORM) {
		PAR_CB_QP(p) = PAR_CB_QP(want);
		PAR_CR_QP(p) = PAR_CR_QP(want);
	}
	if (changed & 1 << H264E_QPG)
		PAR_QPG(p) = PAR_QPG(want);
	if (changed) {
		h265_limit(h);
		h->renc_mult = RENC_MULT_DEFAULT;	/* goes with the rate control, which starts anew */
	}
	pthread_mutex_unlock(&s->lock);
	return changed;
}

/* ---- from other threads ---- */

static int set_roi(struct h265_enc *h, const struct h264e_roi *r)
{
	if (r->index >= ROI_MAX) {
		h265_log(LOG_ERROR, "invalid reconfig roi param idx(%d) out of range [0, 15]!\n", r->index);
		return -1;
	}
	h->set.roi[r->index] = *r;
	return 0;
}

static int set_rc(struct h265e_param *w, const struct h265e_rc *r)
{
	if (r->mode > RC_SMART) {
		h265_log(LOG_ERROR, "unsupport rcMethod = %d\n", r->mode);
		return -1;
	}
	w->rc_mode = r->mode;
	if (r->mode == RC_FIXQP) {
		/* I and P pictures: factors 1.4 and 1.3 of the quantiser step, six QPs for 2 */
		w->qp = clip(r->qp, 1, 51);
		w->min_qp = clip(w->qp - 3, 1, 51);
		w->max_qp = clip(w->qp + 2, 1, 51);
		return 0;
	}
	w->max_qp = clip(r->max_qp, 1, 51);
	w->min_qp = clip(r->min_qp, 1, 51);
	w->static_time = r->static_time ? r->static_time : 1;
	w->bitrate = r->bitrate;
	w->bias = clip(r->bias, -10, 10);
	w->frm_qp_step = r->frm_qp_step < 0 ? 0 : r->frm_qp_step;
	w->gop_qp_step = r->gop_qp_step < 0 ? 0 : r->gop_qp_step;
	w->fluc_level = clip(r->fluc_level, 0, 4);
	if (r->mode != RC_CBR) {
		w->change_pos = clip(r->change_pos, 50, 100);
		w->quality = clip(r->quality, 0, 7);
	}
	return 0;
}

static int set_fps(struct h265e_param *w, const struct h265e_fps *f)
{
	if (!f->num || !f->den) {
		h265_log(LOG_ERROR, "set reconfig fps param error! fpsDen=%u, fpsDen=%u\n", f->num, f->den);
		return -1;
	}
	w->fps_num = f->num;
	w->fps_den = f->den;
	return 0;
}

static int set_hskip(struct h265_enc *h, const struct h264e_hskip *s)
{
	/* The original takes 2 to 6 where memory for them was asked for, and stops the process at the next picture. */
	if (s->type > 1 || (s->type && h->par.max_hskip < (int)s->type)) {
		h265_log(LOG_ERROR, "invalid reconfig i_skip_type=%d!\n", s->type);
		return -1;
	}
	h->set.want.hskip = *s;
	return 0;
}

static void set_super(struct h265e_param *w, const struct h264e_super *s)
{
	PAR_SUPER_MODE(w) = clip(s->mode, 0, 2);
	w->max_i_bits = s->i_bits;
	PAR_SUPER_P(w) = s->p_bits;
	PAR_SUPER_B(w) = s->b_bits;
	PAR_SUPER_PRIO(w) = clip(s->priority, 0, 2);
}

int h265e_set_param(void *enc, int what, const void *v)
{
	struct h265_enc *h = enc;
	struct h265e_param *w = &h->set.want;
	const struct h265e_transform *t = v;
	const int *n = v;
	int r = 0;

	pthread_mutex_lock(&h->set.lock);
	switch (what) {
	case H264E_GREY:		PAR_GREY(w) = !!*n; break;
	case H264E_CROP:		h->set.crop = *(const struct h265e_crop *)v; break;
	case H264E_ROI:			r = set_roi(h, v); break;
	case H264E_RC:			r = set_rc(w, v); break;
	case H264E_FPS:			r = set_fps(w, v); break;
	case H265E_EVERY_IDR:		h->set.every_idr = *n; break;
	case H264E_GOP:			w->gop = *n; break;
	case H264E_HSKIP:		r = set_hskip(h, v); break;
	case H264E_BLACK_ENHANCE:
		w->hskip.black_enhance = !!*n;
		h->set.black_enhance_set = true;
		break;
	case H264E_SUPER_FRAME:		set_super(w, v); break;
	case H264E_TRANSFORM:
		PAR_CB_QP(w) = t->cb_qp_offset;
		PAR_CR_QP(w) = t->cr_qp_offset;
		break;
	case H264E_QPG:			PAR_QPG(w) = *n; break;
	case H264E_RENC_MULT:
		h->set.renc_mult = *n;
		h->set.renc_mult_set = true;
		break;
	case H264E_RC_TRIGGER:
	case H264E_DENOISE:
	case H264E_MBRC:
	case H264E_CHANGE_REF:		break;		/* taken, without effect */
	default:
		h265_log(LOG_ERROR, "error param id\n");
		r = -1;
	}
	if (!r)
		h->set.at_idr |= 1u << what & AT_IDR;
	pthread_mutex_unlock(&h->set.lock);
	return r;
}

static struct h265e_crop get_crop(const struct h265_window *w)
{
	return (struct h265e_crop){ w->left, w->top, w->right - w->left + 1, w->bottom - w->top + 1 };
}

static int get_roi(const struct h265_enc *h, struct h264e_roi *r)
{
	if (r->index >= ROI_MAX) {
		h265_log(LOG_ERROR, "invalid reconfig roi param idx(%d) out of range [0, 15]!\n", r->index);
		return -1;
	}
	memcpy(&r->enable, &h->roi[r->index].enable, 7);
	return 0;
}

static struct h265e_rc get_rc(const struct h265e_param *p)
{
	return (struct h265e_rc){
		.mode = p->rc_mode, .qp = p->qp, .max_qp = p->max_qp, .min_qp = p->min_qp,
		.static_time = p->static_time, .bitrate = p->bitrate, .bias = p->bias,
		.change_pos = p->change_pos, .quality = p->quality,
		.frm_qp_step = p->frm_qp_step, .gop_qp_step = p->gop_qp_step, .fluc_level = p->fluc_level,
	};
}

/* What is in effect, not what waits for an IDR. */
int h265e_get_param(void *enc, int what, void *v)
{
	struct h265_enc *h = enc;
	const struct h265e_param *p = &h->par;
	int *n = v, r = 0;

	pthread_mutex_lock(&h->set.lock);
	switch (what) {
	case H264E_GREY:	*n = PAR_GREY(p); break;
	case H264E_CROP:	*(struct h265e_crop *)v = get_crop(&h->window); break;
	case H264E_ROI:		r = get_roi(h, v); break;
	case H264E_RC:		*(struct h265e_rc *)v = get_rc(p); break;
	case H264E_FPS:		*(struct h265e_fps *)v = (struct h265e_fps){ p->fps_num, p->fps_den }; break;
	case H265E_EVERY_IDR:	*n = h->set.every_idr; break;
	case H264E_GOP:		*n = p->gop; break;
	case H264E_HSKIP:	*(struct h264e_hskip *)v = p->hskip; break;
	case H264E_BLACK_ENHANCE: *n = p->hskip.black_enhance; break;
	case H264E_SUPER_FRAME:
		*(struct h264e_super *)v = (struct h264e_super){ PAR_SUPER_MODE(p), p->max_i_bits, PAR_SUPER_P(p), PAR_SUPER_B(p), PAR_SUPER_PRIO(p) };
		break;
	case H264E_TRANSFORM:	*(struct h265e_transform *)v = (struct h265e_transform){ PAR_CB_QP(p), PAR_CR_QP(p) }; break;
	case H264E_QPG:		*n = PAR_QPG(p); break;
	case H264E_RENC_MULT:	*n = h->renc_mult; break;
	case H264E_RC_TRIGGER:
	case H264E_DENOISE:
	case H264E_MBRC:
	case H264E_CHANGE_REF:	break;
	default:
		h265_log(LOG_ERROR, "error param id\n");
		r = -1;
	}
	pthread_mutex_unlock(&h->set.lock);
	return r;
}
