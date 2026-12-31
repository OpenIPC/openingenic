/*
 * From h264e to the client: finished pictures wait in slots.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>
#include "enc_chn.h"

/* ---------------------------------------------------------------- slots */
/* with lock */
void enc_queue_put(struct enc_queue *q, struct enc_slot *s)
{
	s->next = NULL;
	if (q->first)
		q->last->next = s;
	else
		q->first = s;
	q->last = s;
}

static struct enc_slot *queue_get(struct enc_queue *q)
{
	struct enc_slot *s = q->first;

	if (s)
		q->first = s->next;
	return s;
}

struct enc_slot *enc_slot_take(struct enc_channel *c)
{
	struct enc_slot *s;

	pthread_mutex_lock(&c->lock);
	s = queue_get(&c->free);
	if (s) {
		s->state = SLOT_CODING;
		s->locked = 0;
		s->direct = 0;
	}
	pthread_mutex_unlock(&c->lock);
	return s;
}

void enc_slot_give(struct enc_channel *c, struct enc_slot *s)
{
	pthread_mutex_lock(&c->lock);
	s->state = SLOT_FREE;
	c->released++;
	enc_queue_put(&c->free, s);
	pthread_mutex_unlock(&c->lock);
}

/* only a picture that a client has: the original put any slot into the queue, as often as asked */
int enc_release_stream(struct enc_channel *c, const IMPEncoderPack *pack)
{
	struct enc_slot *s = NULL;
	int i;

	pthread_mutex_lock(&c->lock);
	for (i = 0; i < c->cfg.max_streams; i++)
		if (pack == c->slots[i].pack && c->slots[i].state == SLOT_CLIENT) {
			s = &c->slots[i];
			s->state = SLOT_CODING;
		}
	pthread_mutex_unlock(&c->lock);
	if (!s)
		return -1;
	enc_slot_give(c, s);
	return 0;
}

/* ---------------------------------------------------------------- finished pictures */
void enc_deliver(struct enc_channel *c, struct enc_slot *s, int bytes)
{
	uint64_t one = 1;

	pthread_mutex_lock(&c->stream_lock);
	pthread_mutex_lock(&c->lock);
	s->state = SLOT_READY;
	enc_queue_put(&c->filled, s);
	c->stat.curPacks = s->nr_packs;
	c->stat.leftStreamFrames = ++c->ready;
	c->stat.leftStreamBytes = c->attr.encAttr.bufSize - bytes;
	pthread_mutex_unlock(&c->lock);
	if (HAS_FD && write(c->eventfd, &one, sizeof one) < 0)
		LOGE(TAG, "enc[%d]: eventfd: %s\n", c->index, strerror(errno));
	sem_post(&c->poll);
	pthread_cond_signal(&c->stream_cond);
	pthread_mutex_unlock(&c->stream_lock);
}

/* The packs one after the other; both return the size of the stream so far, -1: it is of no use. */
static int begin_slot(struct enc_slot *s, int nr, int64_t number, int ref_type)
{
	if (nr > NR_PACKS) {
		LOGE(TAG, "%s:Err:nal count=%d is out of NR_MAX_PACK_IN_FRAME=%d\n", __func__, nr, NR_PACKS);
		return -1;
	}
	s->seq = (uint32_t)number;
	s->nr_packs = nr;
	s->ref_type = ref_type;
	return 0;
}

static int fill_pack(struct enc_slot *s, int i, uint32_t vaddr, int length, int type, int64_t timestamp)
{
	s->pack[i].virAddr = vaddr;
	s->pack[i].length = length;
	s->pack[i].timestamp = timestamp;
	s->pack[i].frameEnd = i == s->nr_packs - 1;
	s->pack[i].dataType = type;
	return vaddr - s->buffer + length;
}

/* Without memory between, the encoder can be too slow for the ISP: the picture is bad, and all that refer to it. */
static int is_lost(struct enc_channel *c, const struct enc_slot *s)
{
#ifdef CHIP_T23
	uint32_t v = 0;

	if (s->direct) {
		read_reg_32(0x1320007c, &v);
		if (v >> 31) {
			LOGD(TAG, "xh264 frame%d is bad\n", s->seq);
			c->wait_idr = 1;
			return 1;
		}
	}
	if (c->wait_idr) {
		if (!s->nr_packs || s->pack[s->nr_packs - 1].dataType != H264E_NAL_IDR)
			return 1;
		c->wait_idr = 0;
	}
#endif
	return 0;
}

static void leave_h264(void *enc)
{
	if (h264e_get_bitstream_cleanup_route)
		h264e_get_bitstream_cleanup_route(enc);
}

/* Both wait for a picture and take it; here is the only place where IMP_Encoder_DestroyChn() may end this thread.  NULL: there will be no more. */
static struct enc_slot *take_h264(struct enc_channel *c, int *bytes)
{
	struct h264e_nal *nal = NULL;
	struct h264e_picture *in = NULL, *out = NULL;
	struct enc_slot *s;
	int nr = 0, pool = 0, r, i;
	void *ctx = NULL;

	pthread_cleanup_push(leave_h264, c->h264);
	pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
	r = h264e_get_bitstream(c->h264, &nal, &nr, &in, &out, &pool, &ctx);
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
	pthread_cleanup_pop(0);
	if (r < 0) {
		LOGE(TAG, "h264 get_bitstream failed");
		return NULL;
	}
	s = container_of(out->stream, struct enc_slot, buffer);
	*bytes = begin_slot(s, nr, out->number, out->ref_type);
	for (i = 0; i < nr && *bytes >= 0; i++)
		*bytes = fill_pack(s, i, nal[i].vaddr, nal[i].length, nal[i].type, out->timestamp);
	h264e_release_bitstream(c->h264, pool, ctx);
	return s;
}

#ifdef CHIP_T30
static void leave_h265(void *enc)
{
	if (h265e_get_bitstream_cleanup_route)
		h265e_get_bitstream_cleanup_route(enc);
}

static struct enc_slot *take_h265(struct enc_channel *c, int *bytes)
{
	struct h265e_nal *nal = NULL;
	struct h265e_picture *in = NULL, *out = NULL;
	struct enc_slot *s;
	int nr = 0, pool = 0, r, i;
	void *ctx = NULL;

	pthread_cleanup_push(leave_h265, c->h265);
	pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
	r = h265e_get_bitstream(c->h265, &nal, &nr, &in, &out, &pool, &ctx);
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
	pthread_cleanup_pop(0);
	if (r < 0) {
		LOGE(TAG, "h265 get_bitstream failed");
		return NULL;
	}
	s = container_of(out->stream, struct enc_slot, buffer);
	*bytes = begin_slot(s, nr, out->number, out->ref_type);
	for (i = 0; i < nr && *bytes >= 0; i++)
		*bytes = fill_pack(s, i, nal[i].vaddr, nal[i].length, nal[i].type, out->timestamp);
	h265e_release_bitstream(c->h265, pool, ctx);
	return s;
}
#else
#define take_h265 take_h264
#endif

/* -1: that was the end */
static int finish_one(struct enc_channel *c)
{
	int bytes = -1;
	struct enc_slot *s = H265(c) ? take_h265(c, &bytes) : take_h264(c, &bytes);

	if (!s)
		return -1;
	if (s->locked)
		VBMUnlockFrameByVaddr(s->locked);
	if (bytes >= 0 && is_lost(c, s))
		bytes = -1;
	if (bytes < 0)
		enc_slot_give(c, s);	/* after too many packs the original lost the slot */
	else
		enc_deliver(c, s, bytes);

	pthread_mutex_lock(&c->lock);
	c->request_idr |= bytes < 0;
	c->encoded++;
	pthread_cond_broadcast(&c->coded);
	pthread_mutex_unlock(&c->lock);
	return 0;
}

void *enc_stream_thread(void *arg)
{
	struct enc_channel *c = arg;
	char name[32];

	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
	snprintf(name, sizeof name, "ENC(%d)-%s", c->index, "update_frmstrm");
	prctl(PR_SET_NAME, name);
	while (finish_one(c) == 0)
		;
	return NULL;
}

/* ---------------------------------------------------------------- client */
static void unlock(void *lock) { pthread_mutex_unlock(lock); }

/* with stream_lock and something ready */
static struct enc_slot *take_ready(struct enc_channel *c)
{
	struct pollfd p = { .fd = c->eventfd, .events = POLLIN };
	struct enc_slot *s;
	uint64_t n;

	/* the client may have read it itself, then this would wait for ever */
	if (HAS_FD && poll(&p, 1, 0) > 0 && read(c->eventfd, &n, sizeof n) < 0)
		LOGE(TAG, "enc[%d]: eventfd: %s\n", c->index, strerror(errno));
	pthread_mutex_lock(&c->lock);
	s = queue_get(&c->filled);
	s->state = SLOT_CLIENT;
	c->stat.leftStreamFrames = --c->ready;
	pthread_mutex_unlock(&c->lock);
	return s;
}

/* now: without waiting.  -1: there is none, or the channel was stopped meanwhile */
int enc_get_stream(struct enc_channel *c, IMPEncoderStream *st, int now)
{
	struct enc_slot *s = NULL;
	unsigned stops;

	pthread_mutex_lock(&c->stream_lock);
	pthread_cleanup_push(unlock, &c->stream_lock);
	stops = c->stops;
	while (!now && !c->ready && stops == c->stops && c->state == CHN_LIVE)
		pthread_cond_wait(&c->stream_cond, &c->stream_lock);
	if (c->ready)
		s = take_ready(c);
	pthread_cleanup_pop(1);
	if (!s)
		return -1;
	st->pack = s->pack;
	st->packCount = s->nr_packs;
	st->seq = s->seq;
	st->refType = s->ref_type;	/* the original left it as it was for JPEG */
	return 0;
}

static void in_ms(struct timespec *t, int ms)
{
	clock_gettime(CLOCK_MONOTONIC, t);
	t->tv_sec += (t->tv_nsec / 1000000 + ms) / 1000;
	t->tv_nsec = (t->tv_nsec / 1000000 + ms) % 1000 * 1000000;
}

/*
 * No more pictures; those under way are finished and thrown away.  What a client holds stays with it.
 * The original waited ten seconds for polls a client had already taken, and left waiting clients where they were.
 */
int enc_stop(struct enc_channel *c)
{
	struct group *g = NULL;
	int round, silent = 0, coding, r = 0;

	pthread_mutex_lock(&c->stop_lock);
	pthread_mutex_lock(&c->stream_lock);
	c->receiving = 0;
	c->stops++;
	pthread_cond_broadcast(&c->stream_cond);
	pthread_mutex_unlock(&c->stream_lock);

	pthread_mutex_lock(&chn_lock);
	if (c->group && enc_device())
		g = enc_device()->device->group[c->group->id];
	pthread_mutex_unlock(&chn_lock);

	for (round = 0; round < 10; round++) {
		pthread_mutex_lock(&c->lock);
		coding = c->frames_in != c->encoded;
		pthread_mutex_unlock(&c->lock);
		if (!coding && !c->ready && c->stat.work_done && !(g && enc_module_busy(g)))
			break;
		while (coding || c->ready) {
			IMPEncoderStream st;
			struct timespec t;

			if (enc_get_stream(c, &st, 1) == 0) {
				sem_trywait(&c->poll);
				enc_release_stream(c, st.pack);
			}
			pthread_mutex_lock(&c->lock);
			coding = c->frames_in != c->encoded;
			if (coding && !c->ready) {
				in_ms(&t, 1000);
				silent = pthread_cond_timedwait(&c->coded, &c->lock, &t) ? silent + 1 : 0;
				coding = c->frames_in != c->encoded;
			}
			pthread_mutex_unlock(&c->lock);
			if (silent == 10) {
				LOGE(TAG, "enc[%d]: the encoder does not finish\n", c->index);
				r = -1;
				goto out;
			}
		}
		usleep(10000);
	}
	enc_end_repeat(c);
out:
	pthread_mutex_unlock(&c->stop_lock);
	return r;
}
