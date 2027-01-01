/*
 * From the group's thread into h264e, h265e or ijpege: frame rate, pictures used more than once, scaling, user data and
 * the direct way from the ISP.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "enc_chn.h"

/* The end of struct module, which stands before its group in memory.  Its beginning differs between the versions. */
struct module_tail {
	sem_t full, empty;
	pthread_t thread;
	pthread_mutex_t lock;
	int busy, processed;
};
SIZE(struct module_tail, 0x44);
#define TAIL(g) ((struct module_tail *)(g) - 1)

int enc_module_busy(const struct group *g) { return TAIL(g)->busy == 1; }

static int left_pictures(struct group *g)
{
	int empty, full;

	sem_getvalue(&TAIL(g)->empty, &empty);
	sem_getvalue(&TAIL(g)->full, &full);
	return QUEUE_LEN - empty > full ? QUEUE_LEN - empty : full;
}

/* ---------------------------------------------------------------- scaling */
static struct frame *resize(struct enc_channel *c, struct frame *f)
{
	const IMPEncoderAttr *a = &c->attr.encAttr;
	unsigned w = ALIGN16(a->picWidth), h = ALIGN16(a->picHeight), sw = ALIGN16(f->width), sh = ALIGN16(f->height);
	unsigned mw = f->width > w ? f->width : w, mh = f->height > h ? f->height : h;
	int size = w * h * 3 / 2;
	uint32_t dst;

	if (!c->resize_frame) {
		c->resize_frame = malloc(sizeof *c->resize_frame);
		if (!c->resize_frame) {
			LOGE(TAG, "malloc resize_frame failed:%s\n", strerror(errno));
			return NULL;
		}
	}
	if (!c->resize_tmp) {
		c->resize_tmp = malloc((mh * 6 + mw * 5 + 0xa20) * 2);
		if (!c->resize_tmp) {
			LOGE(TAG, "malloc resize_tmp_buf failed:%s\n", strerror(errno));
			return NULL;
		}
	}
	if (c->resize_in_place) {
		dst = f->vaddr;
	} else {
		if (!c->resize_buf)
#ifndef CHIP_T23
			c->resize_buf = video_vbm_malloc(size, 0x100);
#else
			c->resize_buf = video_vbm_malloc(c->index, size, 0x100);
#endif
		if (!c->resize_buf) {
			LOGE(TAG, "video_vbm_malloc resize_buf failed\n");
			return NULL;
		}
		dst = c->resize_buf;
	}
#ifndef CHIP_T23
	c->resize = c_resize_simd && is_has_simd128() ? c_resize_simd : c_resize_c;
	if (c->resize != c_resize_c)
		mxu_unlock();
#else
	c->resize = c_resize_c;
#endif
	*c->resize_frame = *f;
	c->resize_frame->vaddr = dst;
	c->resize_frame->paddr = video_vbm_virt_to_phys(dst);
	c->resize_frame->width = a->picWidth;
	c->resize_frame->height = a->picHeight;
	c->resize((uint8_t *)(uintptr_t)f->vaddr, (uint8_t *)(uintptr_t)dst, sw, sh, w, h,
		a->crop.enable, sw * a->crop.y + a->crop.x, (a->crop.w + 1) & ~1, (a->crop.h + 1) & ~1, 4, c->resize_tmp);
	return c->resize_frame;
}

/* ---------------------------------------------------------------- frame rate */
static int make_mask(struct enc_channel *c)
{
	const IMPEncoderFrmRate *in = &c->in_rate, *out = &c->attr.rcAttr.outFrmRate;
	uint32_t a = out->frmRateDen * in->frmRateNum, b = out->frmRateNum * in->frmRateDen, i, n = 0, next = 0;

	if (a == b) {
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
	uint32_t gop = c->attr.rcAttr.maxGop, seconds = out->frmRateDen * gop / out->frmRateNum, unit;
	int in_changed = 0, out_changed = 0;

	if (!in->frmRateNum || !in->frmRateDen || in->frmRateNum * den != in->frmRateDen * num) {
		in->frmRateNum = num;
		in->frmRateDen = den;
		c_reduce_fraction(&in->frmRateNum, &in->frmRateDen);
		LOGI(TAG, "framePriv->i_fps_num=%u, framePriv->i_fps_den=%u\n", num, den);
		in_changed = 1;
	}
	if (in_changed || set->frmRateDen * out->frmRateNum != set->frmRateNum * out->frmRateDen) {
		/* no more pictures than come in */
		int limit = in->frmRateNum * set->frmRateDen < set->frmRateNum * in->frmRateDen;

		new = limit ? *in : *set;
		if (!limit || out->frmRateNum * in->frmRateDen != out->frmRateDen * in->frmRateNum) {
			struct h264e_fps fps = { 0 };

			c_reduce_fraction(&new.frmRateNum, &new.frmRateDen);
			*out = new;
			fps.num = new.frmRateNum;
			fps.den = new.frmRateDen;
			if (VIDEO_SET(c, H264E_FPS, H265(c) ? (void *)&fps.num : &fps) < 0) {	/* H.265: without the first word */
				LOGE(TAG, "i264e_set_param I264E_RCFG_FPS_ID failed\n");
				return -1;
			}
			/* the GOP keeps its duration */
			c->set_gop = (seconds * out->frmRateNum + out->frmRateDen - 1) / out->frmRateDen;
			out_changed = 1;
		}
	}
	if (!out_changed && c->set_gop != gop) {
		unit = out->frmRateNum * out->frmRateDen;
		c->set_gop = (c->set_gop + unit - 1) / unit * unit;
	} else if (!out_changed) {
		if (!in_changed)
			return 0;
		c->request_idr = 1;
		return make_mask(c);
	}
	c->attr.rcAttr.maxGop = c->set_gop;
	if (VIDEO_SET(c, H264E_GOP, &c->set_gop) < 0) {
		LOGE(TAG, "i264e set gopsize param failed, encchn\n");
		return -1;
	}
	c->request_idr = 1;
	return in_changed || out_changed ? make_mask(c) : 0;
}

/* 1: encode this picture */
static int is_wanted(struct enc_channel *c, const struct frame *f)
{
	int r = 0;

	if (!f->fps_num || !f->fps_den) {
		LOGE(TAG, "invalid isp frame:framePriv->i_fps_num=%u, framePriv->i_fps_den=%u\n", f->fps_num, f->fps_den);
		return 0;
	}
	pthread_mutex_lock(&c->lock);
	if (apply_settings(c, f->fps_num, f->fps_den) == 0 && c->fps_len) {
		c->fps_mask = c->fps_mask << 1 | (c->fps_mask >> (c->fps_len - 1) & 1);
		if (c->fps_len < 64)
			c->fps_mask &= (1ull << c->fps_len) - 1;
		r = c->fps_mask & 1;
	}
	pthread_mutex_unlock(&c->lock);
	return r;
}

/* ---------------------------------------------------------------- frames in use */
/* Only frames of the pool are locked: neither scaled copies nor pictures without memory. */
static uint32_t lock_frame(struct enc_channel *c, const struct frame *f)
{
#ifdef CHIP_T23
	if (c->direct_mode)
		return 0;
#endif
	return !RESIZED(c) && VBMLockFrameByVaddr(f->vaddr) == 0 ? f->vaddr : 0;
}

static void end_repeat(struct enc_channel *c)
{
	if (c->repeat_lock)
		VBMUnlockFrameByVaddr(c->repeat_lock);
	c->repeat_lock = 0;
	c->repeats = 0;
	c->again = NULL;
}

void enc_end_repeat(struct enc_channel *c)
{
	pthread_mutex_lock(&c->feed_lock);
	end_repeat(c);
	pthread_mutex_unlock(&c->feed_lock);
}

#ifdef T10_T20
/*
 * attrDemask: for some pictures after one with a QP above the threshold, attrFrmUsed's mode is on and the ISP sharpens
 * less.  isAutoMode switches this off.  As in the original it is asked twice for each picture.
 */
static int is_masking(struct enc_channel *c)
{
	const IMPEncoderAttrDemask *a = &c->attr.rcAttr.attrDemask;
	int qp = c->last_qp, limit = a->demaskThresd;

	if (a->enable && !a->isAutoMode) {
		if (qp <= limit && limit < c->demask_qp && qp >= limit - 1) {
			c->demask_left = a->demaskCnt;
			return c->demask_left != 0;	/* demask_qp stays */
		}
		if (qp > limit)
			c->demask_left = a->demaskCnt;
		else if (c->demask_left > 0)
			c->demask_left--;
		c->demask_qp = qp;
	} else if (a->enable) {
		LOGW(TAG, "Demask AutoMode is not implement yet\n");
	}
	return c->demask_left != 0;
}

static void after_picture(struct enc_channel *c)
{
	int s = -1;

	pthread_mutex_lock(&c->lock);
	if (c->attr.rcAttr.attrDemask.enable) {
		s = c->demask_sharpness;
		if (is_masking(c))
			s = s < 21 ? 0 : s - 20;
		else
			s = s < 108 ? s + 20 : 128;
		c->demask_sharpness = s;
	}
	pthread_mutex_unlock(&c->lock);
	if (s >= 0)
		IMP_ISP_Tuning_SetSharpness_internal(s, s != 128);
	pthread_mutex_lock(&c->lock);
	c->last_qp = c->pic.qp;
	pthread_mutex_unlock(&c->lock);
}
#define MASKING(c) is_masking(c)
#else
#define after_picture(c) (void)0
#define MASKING(c) 0
#endif

/*
 * attrFrmUsed: ENC_FRM_REUSED codes one picture frmUsedTimes times in place of the following ones, ENC_FRM_SKIP
 * twice and then none until frmUsedTimes have passed.  NULL: nothing to code now.
 * The picture stays locked as long as it is needed.  The original locked it once for ENC_FRM_SKIP and gave it back
 * twice, so that the ISP could write into it.
 */
static struct frame *choose_frame(struct enc_channel *c, struct frame *f)
{
	IMPEncoderAttrFrmUsed used;

	pthread_mutex_lock(&c->lock);
	used = c->attr.rcAttr.attrFrmUsed;
	used.enable = used.enable || MASKING(c);
	pthread_mutex_unlock(&c->lock);
	if (!used.enable || (used.frmUsedMode != ENC_FRM_REUSED && used.frmUsedMode != ENC_FRM_SKIP)) {
		end_repeat(c);
		return f;
	}
	if (!c->repeats) {
		if (!used.frmUsedTimes)
			return f;
		c->repeats = used.frmUsedTimes;
		c->repeat_lock = lock_frame(c, f);
		c->again = f;
		if (f != c->resize_frame) {
			c->repeated = *f;	/* the pool may go before the next picture */
			c->again = &c->repeated;
		}
	}
	if (used.frmUsedMode == ENC_FRM_SKIP && c->repeats < used.frmUsedTimes - 1) {
		c->number++;
		if (!--c->repeats)
			end_repeat(c);
		return NULL;
	}
	return c->again;
}

/* ---------------------------------------------------------------- one picture */
static void set_planes(uint32_t plane[2], const struct frame *f)
{
#ifdef CHIP_T23
	if (IS_DIRECT(f)) {
		plane[0] = f->direct_paddr;
		plane[1] = f->direct_paddr | 0x1000000;
		return;
	}
#endif
	plane[0] = f->vaddr;
	plane[1] = f->vaddr + ALIGN16(f->width) * ALIGN16(f->height);
}

#ifdef CHIP_T30
/* the statistics are of the ISP's picture, they do not fit a scaled one */
static int has_ncu(const struct frame *f) { return g_frame_get_sta_flag && f->width == f->ncu[0] && f->height == f->ncu[1]; }
#endif

/* SEI messages that wait for a picture */
static int take_user_data(struct enc_channel *c, struct video_list *elem[2])
{
	struct video_container *u = c->user_data;
	int i;

	for (i = 0; u && i < u->nr && i < 2; i++) {
		imp_video_pop_queue(&u->queue[1].lock, &u->queue[1].list, &elem[i]);
		if (!elem[i])
			break;
	}
	return i;
}

static int give_back_user_data(void *u, void *elem)
{
	imp_video_push_queue_tail(&((struct video_container *)u)->queue[0].lock, &((struct video_container *)u)->queue[0].list, elem);
	return 0;
}

static int encode_h264(struct enc_channel *c, struct enc_slot *slot, struct frame *f, int idr)
{
	struct h264e_user_data data[2];
	struct video_list *elem[2] = { NULL, NULL };
	struct h264e_picture *p = &c->pic;
	int i, n = take_user_data(c, elem), r;

	set_planes(p->plane, f);
#if defined T10_T20
	ncu_filter(c, f);
#elif defined CHIP_T30
	p->ncu_valid = has_ncu(f);
	if (p->ncu_valid)
		p->ncu = f->ncu;
#else
	p->ncu_valid = f->ncu_valid;
	p->zone_valid = f->zone_valid;
	p->ncu = f->ncu;
	p->zone = f->zone;
#endif
	p->timestamp = f->timestamp;
	p->number = c->number++;

	p->user_data = data;
	p->free = NULL;
	for (i = 0; i < n; i++) {
		int *d = ((struct video_elem *)elem[i])->data;

		data[i] = (struct h264e_user_data) { d[0], 5, d + 1 };
	}
	p->nr_user_data = n;
	p->idr = idr;
	p->stream = &slot->buffer;
	p->stream_size = c->attr.encAttr.bufSize;
	r = h264e_encode(c->h264, p);
	after_picture(c);
	for (i = 0; i < n; i++)
		give_back_user_data(c->user_data, elem[i]);
	return r;
}

#ifdef CHIP_T30
/* The picture is locked for the encoder, which gives it back as soon as it has been read. */
static int release_frame(void *slot, uint32_t vaddr)
{
	((struct enc_slot *)slot)->locked = 0;
	VBMUnlockFrameByVaddr(vaddr);
	return 0;
}

static int encode_h265(struct enc_channel *c, struct enc_slot *slot, struct frame *f, int idr)
{
	struct video_list *elem[2] = { NULL, NULL };
	struct h265e_picture *p = &c->pic265;
	int i, n = take_user_data(c, elem), r;

	set_planes(p->plane, f);
	p->ncu_valid = has_ncu(f);
	if (p->ncu_valid)
		p->ncu = f->ncu;
	p->timestamp = f->timestamp;
	p->number = c->number++;

	memset(p->user_data, 0, sizeof p->user_data);
	for (i = 0; i < n; i++) {
		int *d = ((struct video_elem *)elem[i])->data;

		p->user_data[i] = (struct h265e_user_data) { d[0], 5, d + 1, elem[i] };
	}
	p->nr_user_data = n;
	p->release_user_data = n ? give_back_user_data : NULL;
	p->queue = c->user_data;
	p->idr = idr;
	p->stream = &slot->buffer;
	p->stream_size = c->attr.encAttr.bufSize;
	p->release_frame = release_frame;
	p->vaddr = slot->locked;
	p->frame = slot;
	r = h265e_encode(c->h265, p);
	for (i = 0; r < 0 && i < n; i++)
		give_back_user_data(c->user_data, elem[i]);
	return r;
}
#else
#define encode_h265 encode_h264
#endif

/* -1: nothing came out of it */
static int encode(struct enc_channel *c, struct enc_slot *slot, struct frame *f)
{
	uint32_t locked = lock_frame(c, f);
	int idr, r;

	slot->locked = locked;
	slot->direct = IS_DIRECT(f);
	pthread_mutex_lock(&c->lock);
	idr = c->request_idr;
	c->request_idr = 0;
	c->stat.work_done = 0;
	c->frames_in++;
	pthread_mutex_unlock(&c->lock);
	r = H265(c) ? encode_h265(c, slot, f, idr) : encode_h264(c, slot, f, idr);
	if (r < 0) {
		/* the original forgot the slot and the frame, and waited for the picture when it stopped */
		LOGE(TAG, "enc[%d]: %s_encode failed\n", c->index, H265(c) ? "i265e" : "i264e");
		if (locked)
			VBMUnlockFrameByVaddr(locked);
		enc_slot_give(c, slot);
		pthread_mutex_lock(&c->lock);
		c->frames_in--;
		c->request_idr = 1;
		pthread_mutex_unlock(&c->lock);
	}
	return r < 0 ? -1 : 0;
}

static void picture_done(struct enc_channel *c, struct group *g)
{
	int left = left_pictures(g);

	pthread_mutex_lock(&c->lock);
	c->stat.leftPics = left;
	c->stat.work_done = 1;
	pthread_mutex_unlock(&c->lock);
}

static int feed_video(struct enc_channel *c, struct group *g, struct frame *f)
{
	struct enc_slot *slot;
	int r = 0;

	if (!is_wanted(c, f)) {
		LOG_DROP("[%s]encoder_get_fps_mask is zero\n", (char *)g->module);
		return 0;
	}
	pthread_mutex_lock(&c->feed_lock);
	f = choose_frame(c, f);
	if (!f)
		goto out;
	slot = enc_slot_take(c);
	if (!slot) {
		LOG_DROP("[%s][chn%d]get_empty_framestream_noblock: the bitstream buf is full\n", (char *)g->module, c->index);
		end_repeat(c);
		r = -1;
		goto out;
	}
	r = encode(c, slot, f);
	if (c->repeats && !--c->repeats)
		end_repeat(c);
	picture_done(c, g);
out:
	pthread_mutex_unlock(&c->feed_lock);
	return r;
}

static int feed_jpeg(struct enc_channel *c, struct group *g, struct frame *f)
{
	struct ijpege_nal *nal = NULL;
	struct ijpege_picture out, *p = &c->jpic;
	struct enc_slot *slot = enc_slot_take(c);
	int nr = 0, r, size = 0;

	if (!slot) {
		LOG_DROP("get_empty_framestream_noblock(%d) failed\n", c->index);
		return -1;
	}
	set_planes(p->plane, f);
	pthread_mutex_lock(&c->lock);
	c->frames_in++;
	c->stat.work_done = 0;
	pthread_mutex_unlock(&c->lock);
#ifdef CHIP_T23
	p->stream = &slot->buffer;
	p->stream_size = c->attr.encAttr.bufSize;
#endif
	r = ijpege_encode(c->jpeg, &nal, &nr, p, &out);
	slot->seq = c->number++;
	slot->nr_packs = 1;
	slot->ref_type = 0;
	if (r < 0 || !nal) {	/* the original read the length at address 0 */
		LOGE(TAG, "enc[%d]: ijpege_encode failed\n", c->index);
		r = -1;
	} else if (nal->length > c->attr.encAttr.bufSize) {
		LOGE(TAG, "Stream size=%d is out of encoder buffer size=%d", nal->length, c->attr.encAttr.bufSize);
		r = -1;
	} else {
		size = nal->length;
		r = 0;
#ifndef CHIP_T23
		memcpy((void *)(uintptr_t)slot->buffer, (void *)(uintptr_t)nal->vaddr, size);
#endif
	}
#ifdef CHIP_T23
	if (!r && IS_DIRECT(f)) {
		uint32_t v = 0;

		read_reg_32(0x1320007c, &v);
		if (v >> 31) {
			LOGD(TAG, "jpeg frame%d is bad\n", slot->seq);
			r = 1;
		}
	}
#endif
	if (r) {
		enc_slot_give(c, slot);		/* too long: the original lost the slot */
	} else {
		slot->pack[0].virAddr = slot->buffer;
		slot->pack[0].length = size;
		slot->pack[0].timestamp = f->timestamp;
		slot->pack[0].frameEnd = 1;
		enc_deliver(c, slot, size);
	}
	pthread_mutex_lock(&c->lock);
	c->encoded++;
	pthread_cond_broadcast(&c->coded);
	pthread_mutex_unlock(&c->lock);
	picture_done(c, g);
	return r < 0 ? -1 : 0;
}

/* ---------------------------------------------------------------- group->update */
static int feed(struct enc_channel *c, struct group *g, struct frame *f)
{
	if (f->width != c->attr.encAttr.picWidth || f->height != c->attr.encAttr.picHeight) {
		if (IS_DIRECT(f)) {
			LOGE(TAG, "IVDC Unsupport Encoder Scaler\n");
			return -1;
		}
		f = resize(c, f);
		if (!f)
			return -1;
	}
	return JPEG(c) ? feed_jpeg(c, g, f) : feed_video(c, g, f);
}

#ifdef CHIP_T23
/* The frames of two sensors share the ISP's line memory, and the encoder must follow one while it is written. */
static int in_time(struct enc_channel *c, const struct frame *f)
{
	uint32_t line = 0, in = 0, out = 0, ahead;

	if (c->direct_mode != 2)
		return 1;
	if (f->sensor < 2 && (c->index & ~2) != f->sensor) {
		LOGI(TAG, "Encoder Group%d sensor_id = %d, enc_chn = %d\n", f->sensor, f->sensor, c->index);
		return 0;
	}
	read_reg_32(0x1320002c, &line);
	if (line > f->max_line) {
		LOGE(TAG, "An overflow has occurred, need to drop!\n");
		return 0;
	}
	read_reg_32(0x13200208, &in);
	read_reg_32(0x132003a8, &out);
	in >>= 16;	/* there the upper half, in the other register the lower one */
	ahead = (in & 0x7fff) - (out & 0x7fff);
	if ((in ^ out) & 0x8000)	/* one lap */
		ahead += c->direct_lines;
	if (ahead > f->max_ahead) {
		LOGE(TAG, "Drop valid_data_line = %d, data_threshold = %d\n", ahead, f->max_ahead);
		return 0;
	}
	return 1;
}

/* A direct picture can be read once: a JPEG channel that waits for one gets it, else channel 0 of the group. */
static void choose_direct(struct enc_channel *chn[NR_IN_GROUP])
{
	int i, k = 0;

	for (i = 0; i < NR_IN_GROUP; i++)
		if (chn[i] && JPEG(chn[i])) {
			k = i;
			break;
		}
	for (i = 0; i < NR_IN_GROUP; i++)
		if (chn[i] && i != k) {
			chn_put(chn[i]);
			chn[i] = NULL;
		}
}

static int feed_direct(struct enc_channel *c, struct group *g, struct frame *f)
{
	if (enc_two_sensors)
		return in_time(c, f) ? feed(c, g, f) : 0;
	/* the first pictures are not good yet */
	if (!c->frames_in && c->direct_skipped < 3) {
		c->direct_skipped++;
		return 0;
	}
	c->direct_skipped = 0;
	return feed(c, g, f);
}
static pthread_mutex_t direct_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

int enc_group_update(struct group *g, struct frame *f)
{
	struct encoder *enc = (struct encoder *)g->device->priv;
	struct enc_channel *chn[NR_IN_GROUP];
	int i, r = 0;

	g->output[0] = f;
	/* references instead of the lock: a channel may go while the other is fed */
	pthread_mutex_lock(&chn_lock);
	for (i = 0; i < NR_IN_GROUP; i++) {
		chn[i] = enc->group[g->id].chn[i];
		if (chn[i] && (!chn[i]->receiving || chn[i]->state != CHN_LIVE))
			chn[i] = NULL;
		if (chn[i])
			chn_hold(chn[i]);
	}
	pthread_mutex_unlock(&chn_lock);
#ifdef CHIP_T23
	int two = enc_two_sensors;

	if (two)
		pthread_mutex_lock(&direct_lock);
	if (two && IS_DIRECT(f))
		choose_direct(chn);
#endif
	for (i = 0; i < NR_IN_GROUP; i++) {
		if (!chn[i])
			continue;
#ifdef CHIP_T23
		if (IS_DIRECT(f))
			r += feed_direct(chn[i], g, f);
		else
#endif
			r += feed(chn[i], g, f);
		chn_put(chn[i]);
	}
#ifdef CHIP_T23
	if (two)
		pthread_mutex_unlock(&direct_lock);
#endif
	return r;
}
