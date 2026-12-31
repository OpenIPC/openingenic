/*
 * From the group's thread into the codec: frame rate, scaling, IDR and long term requests, and giving
 * the source picture back.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/prctl.h>
#include <unistd.h>
#include "enc_chn.h"
#include "enc_frame.h"
#include "video_common.h"

resize_fn c_resize_c;
uint32_t read_reg_32_addr(volatile uint32_t *reg);
void c_reduce_fraction(uint32_t *num, uint32_t *den);
#if ENC_T31
resize_fn c_resize_simd;
int is_has_simd128(void);
int VBMLockFrameByVaddr(uint32_t);
int VBMUnlockFrameByVaddr(uint32_t);
#define FRAME_LOCK(f) VBMLockFrameByVaddr((f)->vaddr)
#define FRAME_UNLOCK(f) VBMUnlockFrameByVaddr((f)->vaddr)
#define BEST_RESIZE (is_has_simd128() ? c_resize_simd : c_resize_c)
typedef float gop_time;
#else
#define FRAME_LOCK(f) VBMLockFrameByPaddr((f)->paddr)
#define FRAME_UNLOCK(f) VBMUnlockFrameByPaddr((f)->paddr)
#define BEST_RESIZE c_resize_c
#ifdef CHIP_T41
typedef float gop_time;
#else
typedef uint32_t gop_time;	/* parts of a second are lost */
#endif
#endif
extern int is_isp_day __attribute__((weak));	/* IMP_ISP_Tuning_SetISPRunningMode() */

#define ALIGN16(x) (((x) + 15) & ~15u)

/* ---------------------------------------------------------------- giving the picture back */
/* with release_lock */
static void release_locked(struct enc_frame *f)
{
	if (!f->released++ && f->locked)
		FRAME_UNLOCK(&f->f);
}

/* The core has finished with the picture (end), or will have before the frame source needs it. */
void enc_release_frame(struct enc_channel *c, struct enc_frame *f, int end)
{
	uint64_t t;

	if (!f)
		return;
	pthread_mutex_lock(&c->release_lock);
	release_locked(f);
	if (end) {
		f->ended = 1;
		pthread_cond_signal(&c->ended);
	}
	if (end && f->set_release) {
		c->end_time = Rtos_GetTime();
		if (c->start_time < c->end_time)
			c->coding_time = c->end_time - c->start_time;
		t = c->coding_time * 5 / 4;
		if (c->coding_time > c->estimate)
			c->estimate = c->coding_time;
		else if (t < c->estimate)
			c->estimate = t;
	}
	pthread_mutex_unlock(&c->release_lock);
}

static int has_stat(struct enc_channel *c, const struct enc_frame *f)
{
#if ENC_T31
	const IMPEncoderStreamInfo *s = &f->stat.pic;
	int i;

	if (JPEG(c))
		return f->stat.jpeg.iNumBytes != -1 && f->stat.jpeg.iQPfactor != -1;
	for (i = 0; i < 7; i++)
		if (f->stat.word[i] == ~0u)
			return 0;
	return s->iSliceQP != -1 && s->iMinQP != -1 && s->iMaxQP != -1;
#else
	return 1;
#endif
}

/*
 * T31: the core hands out the stream first, then it releases the picture, then it writes the statistics.
 * T40: it releases the picture first, and there are no statistics.
 * After an error it may do nothing.
 */
void enc_wait_release(struct enc_channel *c, struct enc_frame *f)
{
	struct timespec t;
	int i;

	in_ms(&t, 100);
	pthread_mutex_lock(&c->release_lock);
	while (!f->ended && !pthread_cond_timedwait(&c->ended, &c->release_lock, &t))
		;
	if (!f->ended)
		release_locked(f);
	pthread_mutex_unlock(&c->release_lock);
	for (i = 0; f->ended && i < 100 && !has_stat(c, f); i++) {
		__sync_synchronize();
		usleep(100);
	}
}

/* The core starts: let the thread below release the picture after a part of the coding time. */
static void set_release(struct enc_channel *c, struct enc_frame *f)
{
	if (!c || !f)
		return;
	pthread_mutex_lock(&c->release_lock);
	c->start_time = Rtos_GetTime();
	c->release_frame = f;
	c->release_serial = f->serial;
	if (c->release_num && c->release_den)
		sem_post(&c->release_sem);
	pthread_mutex_unlock(&c->release_lock);
}

void *enc_release_thread(void *arg)
{
	struct enc_channel *c = arg;
	struct enc_frame *f;
	unsigned serial;
	uint64_t wait;
#if !ENC_T31
	char name[48];

	snprintf(name, sizeof name, "ENC-releaseFrm(%d)-%s", c->index, "release_frame_thread");
	prctl(PR_SET_NAME, name);
#endif

	for (;;) {
		while (sem_wait(&c->release_sem) < 0)
			;
		pthread_mutex_lock(&c->release_lock);
		if (c->release_stop)
			break;
		f = c->release_frame;
		serial = c->release_serial;
		wait = c->release_den ? c->estimate * c->release_num / c->release_den : 0;
		pthread_mutex_unlock(&c->release_lock);
		if (!f || !wait)
			continue;
		usleep(wait);
		pthread_mutex_lock(&c->release_lock);
		if (f->serial == serial)	/* else the element carries the next picture already */
			release_locked(f);
		pthread_mutex_unlock(&c->release_lock);
	}
	pthread_mutex_unlock(&c->release_lock);
	return NULL;
}

/* Frames given out early are still being written: wait until the ISP is past the lines to be coded.  T40 does not. */
static void wait_avail(struct enc_frame *f, int lines)
{
	int h = f->f.height, shift = h > 960 ? 2 : h > 720, i, rest;

	if (f->f.type != 1)
		return;
	for (i = 0; i < 1000; i++) {	/* the original waits for ever when the ISP stops */
		rest = h - shift * lines - ((int)(read_reg_32_addr((void *)(uintptr_t)f->f.cpu_reg) >> 16) - 1);
		if (rest < 3)
			return;
		usleep(rest * 6);
	}
}

/* ---------------------------------------------------------------- scaling */
static struct chip_frame *resize(struct enc_channel *c, struct chip_frame *f)
{
	const IMPEncoderEncAttr *a = &c->attr.encAttr;
	unsigned w = ALIGN16(a->uWidth), h = ALIGN16(a->uHeight), sw = ALIGN16(f->width), sh = ALIGN16(f->height);
	int size = w * h * 3 / 2;
	uint32_t dst;

	if (!c->resize)
		c->resize = BEST_RESIZE;
	if (!c->resize_frame) {
		c->resize_frame = malloc(sizeof *c->resize_frame);
		if (!c->resize_frame) {
			LOGE(TAG, "malloc resize_frame failed:%s\n", strerror(errno));
			return NULL;
		}
	}
	if (!c->resize_tmp) {
		c->resize_tmp = malloc(((sh > h ? sh : h) * 6 + (sw > w ? sw : w) * 5 + 0xa20) * 2);
		if (!c->resize_tmp) {
			LOGE(TAG, "malloc resize_tmp_buf failed:%s\n", strerror(errno));
			return NULL;
		}
	}
	if (c->resize_in_place) {
		dst = f->vaddr;
	} else {
		if (!c->resize_buf)
			c->resize_buf = video_vbm_malloc(size, 0x100);
		if (!c->resize_buf) {
			LOGE(TAG, "video_vbm_malloc resize_buf failed\n");
			return NULL;
		}
		dst = c->resize_buf;
	}
	*c->resize_frame = *f;
	c->resize_frame->vaddr = dst;
	c->resize_frame->paddr = video_vbm_virt_to_phys(dst);
	c->resize_frame->width = a->uWidth;
	c->resize_frame->height = a->uHeight;
	c->resize_frame->size = size;
	c->resize((uint8_t *)(uintptr_t)f->vaddr, (uint8_t *)(uintptr_t)dst, sw, sh, w, h,
		a->crop.enable, sw * a->crop.y + a->crop.x, (a->crop.w + 1) & ~1, (a->crop.h + 1) & ~1, 4, c->resize_tmp);
	return c->resize_frame;
}

/* ---------------------------------------------------------------- frame rate */
static int apply_bitrate(struct enc_channel *c)
{
	IMPEncoderAttrRcMode *rc = &c->attr.rcAttr.attrRcMode;

	if (rc->rcMode == IMP_ENC_RC_MODE_FIXQP || !c->set_target || !c->set_max)
		return 0;
	if (AL_Codec_Encode_SetBitRate(c->codec->codec, c->set_target, c->set_max) < 0) {
		LOGE(TAG, "%s(%d):Encoder Channel%d Codec_Encode_SetBitRate failed\n", __func__, __LINE__, c->index);
		return -1;
	}
	rc->attrCbr.uTargetBitRate = c->set_target / 1000;
	if (rc->rcMode != IMP_ENC_RC_MODE_CBR)
		rc->attrVbr.uMaxBitRate = c->set_max / 1000;
	c->set_target = c->set_max = 0;
	return 0;
}

#ifdef CHIP_T41
/* the same by kind of picture, and their largest sizes */
static int apply_limits(struct enc_channel *c)
{
	IMPEncoderAttrRcMode *rc = &c->attr.rcAttr.attrRcMode;
	uint32_t *size = enc_max_picture(rc);

	if (rc->rcMode == IMP_ENC_RC_MODE_FIXQP)
		return 0;
	if (c->set_qp.min_i > 0 && c->set_qp.max_i > 0 && c->set_qp.min_p > 0 && c->set_qp.max_p > 0) {
		if (AL_Codec_Encode_SetQpBoundsPerFrameType(c->codec->codec, c->set_qp.min_i, c->set_qp.max_i, c->set_qp.min_p, c->set_qp.max_p) < 0) {
			LOGE(TAG, "%s(%d):Encoder Channel%d Codec_Encode_SetQpBoundsPerFrameType failed\n", __func__, __LINE__, c->index);
			return -1;
		}
		enc_note_qp_bounds(rc, c->set_qp.min_i, c->set_qp.max_i);
		memset(&c->set_qp, 0, sizeof c->set_qp);
	}
	if (c->set_size_i && c->set_size_p) {
		if (AL_Codec_Encode_SetMaxPictureSize(c->codec->codec, c->set_size_i, c->set_size_p) < 0) {
			LOGE(TAG, "%s(%d):Encoder Channel%d Codec_Encode_SetMaxPictureSize failed\n", __func__, __LINE__, c->index);
			return -1;
		}
		if (size)
			*size = c->set_size_i;	/* in bits, where the application gave kbit: as the original */
		c->set_size_i = c->set_size_p = 0;
	}
	return 0;
}
#else
#define apply_limits(c) 0
#endif

/* T31 sets them at once; a minimum of 0 is no wish, as in the original */
static int apply_qp_bounds(struct enc_channel *c)
{
	int min = c->set_min_qp, max = c->set_max_qp;

	if (min <= 0 || max <= 0 || c->attr.rcAttr.attrRcMode.rcMode == IMP_ENC_RC_MODE_FIXQP)
		return 0;
	if (AL_Codec_Encode_SetQpBounds(c->codec->codec, min, max) < 0) {
		LOGE(TAG, "%s(%d):Encoder Channel%d Codec_Encode_SetQpBounds failed\n", __func__, __LINE__, c->index);
		return -1;
	}
	enc_note_qp_bounds(&c->attr.rcAttr.attrRcMode, min, max);
	c->set_min_qp = c->set_max_qp = 0;
	return 0;
}

/* The GOP keeps its duration when the frame rate changes. */
static int apply_gop(struct enc_channel *c, gop_time seconds)
{
	const IMPEncoderFrmRate *out = &c->attr.rcAttr.outFrmRate;
	IMPEncoderGopAttr *s = &c->set_gop;
	struct al_gop gop;

	memset(&gop, 0, sizeof gop);
	s->uGopLength = (uint32_t)(seconds * out->frmRateNum / out->frmRateDen);
	gop.mode = s->uGopCtrlMode == IMP_ENC_GOP_CTRL_MODE_SMARTP ? 2 : s->uGopCtrlMode;
	gop.length = s->uGopLength;
	gop.idr_freq = (s->uMaxSameSenceCnt ? s->uMaxSameSenceCnt : 1) * s->uGopLength;
	gop.lt = s->bEnableLT;
	gop.lt_freq = s->uFreqLT;
	gop.ltrc = s->bLTRC;
	if (AL_Codec_Encode_SetGopParam(c->codec->codec, &gop) < 0) {
		LOGE(TAG, "chnNum=%d, Codec_Encode_SetGopParam faied\n", c->index);
		return -1;
	}
	if (ENC_T41)
		s->uGopLength = gop.length;	/* full seconds */
	c->attr.gopAttr = *s;
	LOGD(TAG, "enc_chn->index=%d, gopAttr->uGopCtrlMode=%u, gopAttr->uGopLength=%u, gopAttr->uNotifyUserLTInter=%u, gopAttr->uMaxSameSenceCnt=%u, gopAttr->bEnableLT=%u, gopAttr->uFreqLT=%u, gopAttr->bLTRC=%d\n",
	     c->index, s->uGopCtrlMode, s->uGopLength, s->uNotifyUserLTInter, s->uMaxSameSenceCnt, s->bEnableLT, s->uFreqLT, s->bLTRC);
	c->request_idr = 1;
	return 0;
}

static int make_mask(struct enc_channel *c)
{
	const IMPEncoderFrmRate *in = &c->in_rate, *out = &c->attr.rcAttr.outFrmRate;
	uint32_t a = out->frmRateDen * in->frmRateNum, b = out->frmRateNum * in->frmRateDen, i, n = 0, next = 0;

	if (a == b || !a) {
		c->fps_mask = 1;
		c->fps_len = 1;
		return 0;
	}
	if (a > 64) {
		LOGE(TAG, "inFrmRate.frmRateNum=%u, outFrmRate.frmRateDen=%u\n", in->frmRateNum, out->frmRateDen);
		LOGE(TAG, "encoder_set_framerate failed\n");
		return -1;
	}
	c->fps_mask = 0;
	c->fps_len = a;
	for (i = 0; i < a; i++) {
		c->fps_mask <<= 1;
		if (i == next) {
			c->fps_mask |= 1;
			next = (int)(a * 1000 / b * ++n + 500) / 1000;
		}
	}
	LOGD(TAG, "enc_chn->index=%d, enc_chn->chnFpsMask=%llx, enc_chn->inFrmRate.frmRateNum=%u, enc_chn->inFrmRate.frmRateDen=%u, enc_chn->setFrmRate.frmRateNum=%u, enc_chn->setFrmRate.frmRateDen=%u, rcAttr->outFrmRate.frmRateNum=%u, rcAttr->outFrmRate.frmRateDen=%u\n",
	     c->index, (unsigned long long)c->fps_mask, in->frmRateNum, in->frmRateDen, c->set_rate.frmRateNum, c->set_rate.frmRateDen, out->frmRateNum, out->frmRateDen);
	return 0;
}

/* Takes over what the setters left and the rate of the picture. */
static int apply_settings(struct enc_channel *c, uint32_t num, uint32_t den)
{
	IMPEncoderFrmRate *in = &c->in_rate, *out = &c->attr.rcAttr.outFrmRate, *set = &c->set_rate, new;
	IMPEncoderGopAttr *gop = &c->attr.gopAttr;
	int in_changed = 0, out_changed = 0;
	gop_time seconds;

	if (!IS_IVPU(c) && (apply_bitrate(c) < 0 || apply_qp_bounds(c) < 0 || apply_limits(c) < 0))
		return -1;
	seconds = (gop_time)(gop->uGopLength * out->frmRateDen) / out->frmRateNum;
	if (!in->frmRateNum || !in->frmRateDen || in->frmRateNum * den != in->frmRateDen * num) {
		in->frmRateNum = num;
		in->frmRateDen = den;
		c_reduce_fraction(&in->frmRateNum, &in->frmRateDen);
		LOGI(TAG, "framePriv->i_fps_num=%u, framePriv->i_fps_den=%u\n", num, den);
		in_changed = 1;
	}
	if (IS_IVPU(c))		/* keeps the rate it was created with, as in the original */
		return in_changed ? make_mask(c) : 0;
	if (in_changed || set->frmRateDen * out->frmRateNum != set->frmRateNum * out->frmRateDen) {
		/* no more pictures than come in */
		int limit = in->frmRateNum * set->frmRateDen < set->frmRateNum * in->frmRateDen;

		new = limit ? *in : *set;
		if (!limit || out->frmRateNum * in->frmRateDen != out->frmRateDen * in->frmRateNum) {
			c_reduce_fraction(&new.frmRateNum, &new.frmRateDen);
			if (AL_Codec_Encode_SetFrameRate(c->codec->codec, new.frmRateNum, new.frmRateDen * 1000) < 0) {
				LOGE(TAG, "Codec_Encode_SetFrameRate failed, outFrmRateOfRcAttr.frmRateNum=%u, outFrmRateOfRcAttr.frmRateDen=%u\n", new.frmRateNum, new.frmRateDen);
				return -1;
			}
			*out = new;
			out_changed = 1;
		}
	}
	if (c->set_gop.uGopLength != gop->uGopLength) {
		uint32_t n = c->set_gop.uGopLength * out->frmRateDen;

		seconds = (gop_time)n / out->frmRateNum;
		if (n % out->frmRateNum)
			seconds += 1;
	} else if (!out_changed && c->set_gop.uMaxSameSenceCnt == gop->uMaxSameSenceCnt) {
		if (!in_changed)
			return 0;
		c->request_idr = 1;
		return make_mask(c);
	}
	if (apply_gop(c, seconds) < 0)
		return -1;
	return in_changed || out_changed ? make_mask(c) : 0;
}

/* 1: encode this picture */
int enc_is_wanted(struct enc_channel *c, const struct chip_frame *f)
{
	uint32_t num = FRAME_FPS(f)[0], den = FRAME_FPS(f)[1];
	int r = 0;

	if (!num || !den) {
		LOGE(TAG, "invalid isp frame:framePriv->i_fps_num=%u, framePriv->i_fps_den=%u\n", num, den);
		return 0;
	}
	pthread_mutex_lock(&c->lock);
	if (apply_settings(c, num, den) == 0) {
		c->fps_mask = c->fps_mask << 1 | (c->fps_mask >> (c->fps_len - 1) & 1);
		if (c->fps_len < 64)
			c->fps_mask &= (1ull << c->fps_len) - 1;
		r = c->fps_mask & 1;
	}
	pthread_mutex_unlock(&c->lock);
	return r;
}

/* ---------------------------------------------------------------- one picture */
/* In night mode there is no colour: a few places tell. */
static int is_day_picture(const struct chip_frame *f)
{
	unsigned w = ALIGN16(f->width), n = w * ALIGN16(f->height), i;
	const uint8_t *p = (uint8_t *)(uintptr_t)f->vaddr + n;
	const unsigned at[] = { 0, 225, w / 2, w / 2 + 327, n / 4, n / 4 + 420, n / 2 - 224, n / 2 - 1 };

	if (n / 2 < 224)
		return 1;
	for (i = 0; i < 8; i++)
		if (at[i] < n / 2 && p[at[i]] != 0x80)
			return 1;
	return 0;
}

/* SmartP: pictures that may refer to the long term reference, and when a new one is made. */
static int use_long_term(struct enc_channel *c, int restarted)
{
	const IMPEncoderGopAttr *g = &c->set_gop;
	int lt = c->lt_count, wrap, use = 0, notify = 1;

	if (!g->uNotifyUserLTInter || !g->bEnableLT) {
		c->idr_count += !ENC_T40;
		c->lt_count++;
		return 0;
	}
	wrap = g->uGopLength * g->uMaxSameSenceCnt == c->idr_count;
	if (wrap)
		c->idr_count = 0;
	c->idr_count++;
	if (!ENC_T40 && restarted) {
		c->idr_count = 1;
		c->lt_count = 0;
	} else if (lt % g->uNotifyUserLTInter == 0) {
		use = 1;
		if (lt >= g->uFreqLT || wrap)
			c->lt_count = 0;
	} else if (lt >= g->uFreqLT || wrap) {
		c->lt_count = 0;
	} else {
		notify = 0;
	}
	if (notify)
		codec_use_long_term(c->codec->codec);
	c->lt_count++;
	return use;
}

#ifdef CHIP_T41
static int direct_skipped;	/* only group 0 has such pictures */

/* The scheduler calls them around the start of the core: the ISP begins to send into it. */
static void direct_start(struct enc_frame *f) { write_reg_32(0x13200070, 1); }
static void direct_run(struct enc_frame *f) { write_reg_32(0x13200078, 0x1000000); }
#endif

static int feed(struct enc_channel *c, struct group *g, struct chip_frame *f)
{
	struct enc_frame *e;
	struct enc_slot *slot;
	int day, restart, empty, full;

	set_frame_time(f, T_ARRIVED, Rtos_GetTime());
	if (!enc_is_wanted(c, f)) {
		LOG_DROP("[%s]encoder_get_fps_mask is zero\n", g->module->name);
		return 0;
	}
	if (IS_SHARED(c)) {
#ifdef CHIP_T41
		/* the picture before, of any channel, must be out of the buffer */
		while (sem_wait(&avpu_sem) < 0)
			;
#endif
		slot = NULL;
	} else {
		slot = enc_slot_take(c);
		if (!slot) {
			LOG_DROP("[%s][chn%d]get_empty_framestream_noblock: the bitstream buf is full\n", g->module->name, c->index);
			return -1;
		}
	}
	e = Fifo_Dequeue(&c->free_frames, AL_FOREVER);

	day = IS_DIRECT(f) || is_day_picture(f);
	pthread_mutex_lock(&c->lock);
	c->stat.work_done = 0;
	if (day != c->is_day && &is_isp_day && is_isp_day == day) {
		c->is_day = day;
		c->request_idr = 1;
		LOGD(TAG, "%s(%d):enc_chn->inStat.is_day=%d\n", __func__, __LINE__, day);
	}
	restart = c->request_idr;
	c->request_idr = 0;
	c->frames_in++;
	pthread_mutex_unlock(&c->lock);
	if (restart)
		AL_Codec_Encode_RestartGop(c->codec->codec);

	pthread_mutex_lock(&c->release_lock);
	e->f = *f;
	e->slot = slot;
#if ENC_T31
	e->stat_base = (char *)&e->stat - STAT_OFFSET;
	memset(&e->stat, 0xff, sizeof e->stat);
	e->stat.pic.isVI = 0;
	e->stat.word[8] &= 0xffff;
	e->stat.word[9] = 0;
#endif
	e->self = e;
	e->chn = c;
	e->release = enc_release_frame;
	e->is_day = c->is_day;
	e->release_sem = &c->release_sem;
	e->release_lock = &c->release_lock;
	e->released = 0;
	e->error = 0;
	e->ended = 0;
	e->serial = ++c->serial;
	/* a scaled copy is not a frame of the pool */
	e->locked = !DIRECT(c) && (f != c->resize_frame || c->resize_in_place) && FRAME_LOCK(f) == 0;
#ifdef CHIP_T41
	e->direct_start = IS_DIRECT(f) ? direct_start : NULL;
	e->direct_run = IS_DIRECT(f) ? direct_run : NULL;
	e->jpeg_qp = JPEG(c) && c->jpeg_qp > 0 ? c->jpeg_qp : 0;
	if (e->jpeg_qp)
		c->attr.rcAttr.attrRcMode.attrFixQp.iInitialQP = c->jpeg_qp;
#endif
	if (f->type == 1) {
		e->wait_avail = ENC_T31 ? wait_avail : NULL;
		e->set_release = set_release;
		if (c->release_num <= 0)
			c->release_num = 1;
		if (c->release_den <= 0)
			c->release_den = 2;
	} else {
		e->wait_avail = NULL;
		e->set_release = NULL;
		if (!IS_DIRECT(f))
			c->release_num = c->release_den = 0;
	}
	pthread_mutex_unlock(&c->release_lock);
	e->use_lt = c->set_gop.uGopCtrlMode == IMP_ENC_GOP_CTRL_MODE_SMARTP ? use_long_term(c, restart) : 0;

	if (AL_Codec_Encode_Process(c->codec->codec, e) < 0) {
		LOGE(TAG, "Codec_Encode_Process failed\n");
		enc_release_frame(c, e, 0);
		pthread_mutex_lock(&c->lock);
		c->frames_in--;
		c->request_idr |= restart;
		c->stat.work_done = 1;
		pthread_mutex_unlock(&c->lock);
		if (slot)
			enc_slot_undo(c, slot);
#ifdef CHIP_T41
		if (IS_SHARED(c))
			sem_post(&avpu_sem);
#endif
		Fifo_Queue(&c->free_frames, e, AL_FOREVER);
		return -1;
	}
	sem_getvalue(&g->module->empty, &empty);
	sem_getvalue(&g->module->full, &full);
	pthread_mutex_lock(&c->lock);
	c->stat.leftPics = QUEUE_LEN - empty > full ? QUEUE_LEN - empty : full;
	c->stat.work_done = 1;
	pthread_mutex_unlock(&c->lock);
	return 0;
}

/* group->update: a picture for all channels of the group */
int enc_group_update(struct group *g, struct vbm_frame *frame)
{
	struct chip_frame *f = (struct chip_frame *)frame;
	struct encoder *enc = (struct encoder *)g->device->priv;
	struct enc_channel *chn[GROUP_CHNS];
	int i, r = 0;

	g->output[0] = frame;
#if !ENC_T31
	f->fourcc = 0x3231564e;		/* NV12 in place of the pool's own number */
#endif
	if (f->type == 2)
		return 0;
	/* references instead of the lock: a channel may go while the others are fed */
	pthread_mutex_lock(&chn_lock);
	for (i = 0; i < GROUP_CHNS; i++) {
		chn[i] = enc->group[g->id].chn[i];
		if (chn[i] && (!chn[i]->receiving || chn[i]->state != CHN_LIVE))
			chn[i] = NULL;
		if (chn[i])
			chn_hold(chn[i]);
	}
	pthread_mutex_unlock(&chn_lock);
	for (i = 0; i < GROUP_CHNS; i++) {
		struct enc_channel *c = chn[i];
		struct chip_frame *p = f;

		if (!c)
			continue;
#ifdef CHIP_T41
		/* the first three pictures of the ISP; one count for all channels, as in the original */
		if (IS_DIRECT(f) && !c->frames_in) {
			if (direct_skipped++ < 3) {
				chn_put(c);
				continue;
			}
			direct_skipped = 0;
		}
		if (IS_DIRECT(f) && (f->width != c->attr.encAttr.uWidth || f->height != c->attr.encAttr.uHeight)) {
			LOGE(TAG, "IVDC Unsupport Encoder Scaler\n");
			chn_put(c);
			r = -1;
			continue;
		}
#endif
		if ((f->width != c->attr.encAttr.uWidth || f->height != c->attr.encAttr.uHeight) && !IS_ROTATED(f))
			p = resize(c, f);
#ifdef CHIP_T41
		if (p && IS_IVPU(c))
			r += ivpu_feed(c, g, p);
		else
#endif
		r += p ? feed(c, g, p) : -1;
		chn_put(c);
	}
	return r;
}
