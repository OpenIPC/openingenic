/*
 * From the codec to the client: finished pictures wait in a ring of slots.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>
#include "enc_chn.h"
#include "enc_frame.h"
#include "video_common.h"

/* ---------------------------------------------------------------- ring */
struct enc_slot *enc_slot_take(struct enc_channel *c)
{
	struct enc_slot *s;

	if (sem_trywait(&c->space) < 0)
		return NULL;
	pthread_mutex_lock(&c->lock);
	s = &c->slots[c->slot_in++ % c->nr_slots];
	s->state = SLOT_CODING;
	pthread_mutex_unlock(&c->lock);
	return s;
}

/* the slot taken last was not used */
void enc_slot_undo(struct enc_channel *c, struct enc_slot *s)
{
	pthread_mutex_lock(&c->lock);
	c->slot_in--;
	s->state = SLOT_FREE;
	pthread_mutex_unlock(&c->lock);
	sem_post(&c->space);
}

/* Slots may come back in any order, the ring moves on when the oldest is free. */
void enc_slot_free(struct enc_channel *c, struct enc_slot *s)
{
	pthread_mutex_lock(&c->lock);
	c->released++;
	s->state = SLOT_RELEASED;
	while (c->slot_out != c->slot_in && (s = &c->slots[c->slot_out % c->nr_slots])->state == SLOT_RELEASED) {
		s->state = SLOT_FREE;
		c->slot_out++;
		sem_post(&c->space);
	}
	pthread_mutex_unlock(&c->lock);
}

int enc_release_slot(struct enc_channel *c, struct enc_slot *s)
{
	int ok;

	pthread_mutex_lock(&c->lock);
	ok = s->state == SLOT_CLIENT;
	if (ok)
		s->state = SLOT_CODING;	/* nobody else may have it */
	pthread_mutex_unlock(&c->lock);
	if (!ok)
		return -1;
	if (s->stream)		/* else a copy */
		AL_Codec_Encode_ReleaseStream(c->codec->codec, s->stream, s->src);
	enc_slot_free(c, s);
	return 0;
}

/* The codec must have its buffers back before it goes. */
void enc_release_all(struct enc_channel *c)
{
	unsigned i;

	for (i = 0; i < c->nr_slots; i++) {
		if (c->slots[i].state == SLOT_READY)
			c->slots[i].state = SLOT_CLIENT;
		enc_release_slot(c, &c->slots[i]);
	}
}

/* ---------------------------------------------------------------- finished pictures */
static int is_picture(struct enc_channel *c, const struct al_section *s)
{
	/* the original does not know B pictures and ends the process at the first one */
	return JPEG(c) || s->slice == IMP_ENC_SLICE_P || s->slice == IMP_ENC_SLICE_I || s->slice == IMP_ENC_SLICE_B;
}

/* Moves the parameter sets and messages next to the picture, so that the stream is in one piece. */
static int join_sections(struct enc_channel *c, struct enc_slot *s, int64_t timestamp)
{
	const struct al_stream_meta *m = AL_Buffer_GetMetaData(s->stream, AL_META_STREAM);
	uint8_t *data = AL_Buffer_GetData(s->stream);
	int i, pic = -1, nr = 0, used = 0, begin, end, k;

	for (i = 0; m && i < m->nr; i++) {
		if (!m->section[i].length)
			continue;
		used++;
		if (is_picture(c, &m->section[i])) {
			pic = i;
			nr++;
		}
	}
	if (nr != 1 || used > NR_PACKS) {
		LOGE(TAG, "enc[%d]: %d pictures in %d sections\n", c->index, nr, used);
		return -1;
	}
	begin = m->section[pic].offset;
	end = begin + m->section[pic].length;
	for (i = pic - 1; i >= 0; i--) {
		const struct al_section *x = &m->section[i];

		begin -= x->length;
		if (begin < 0)
			return -1;
		memmove(data + begin, data + x->offset, x->length);
	}
	for (i = pic + 1; i < m->nr; i++) {
		const struct al_section *x = &m->section[i];

		if (end + x->length > s->size)
			return -1;
		memmove(data + end, data + x->offset, x->length);
		end += x->length;
	}
	s->vaddr = (uintptr_t)data + begin;
	for (i = k = 0, end = 0; i < m->nr; i++) {
		const struct al_section *x = &m->section[i];
		IMPEncoderPack *p = &s->pack[k];

		if (!x->length)
			continue;
		p->offset = end;
		p->length = x->length;
		p->timestamp = timestamp;
		p->frameEnd = !!(x->flags & AL_SECTION_END);
		p->nalType.h264NalType = x->nal;
		p->sliceType = x->slice;
		end += x->length;
		k++;
	}
	s->nr_packs = k;
	return end;
}

/* The number is given here: whatever waits has a smaller one than all that come later. */
void enc_deliver(struct enc_channel *c, struct enc_slot *s, int bytes)
{
	uint64_t one = 1;

	pthread_mutex_lock(&c->stream_lock);
	pthread_mutex_lock(&c->lock);
	s->seq = c->seq++;
	s->state = SLOT_READY;
	c->stat.curPacks = s->nr_packs;
	c->stat.leftStreamFrames = c->ready;
	c->stat.leftStreamBytes = c->cfg.stream_size - bytes;
	pthread_mutex_unlock(&c->lock);
	c->ready++;
	if (write(c->eventfd, &one, sizeof one) < 0)
		LOGE(TAG, "enc[%d]: eventfd: %s\n", c->index, strerror(errno));
	sem_post(&c->poll);
	pthread_cond_signal(&c->stream_cond);
	pthread_mutex_unlock(&c->stream_lock);
}

#ifdef CHIP_T41
/* The codec needs its only buffer for the next picture, of whichever channel.  s: NULL when the picture is lost. */
static void copy_stream(struct enc_channel *c, struct enc_slot *s, int bytes)
{
	if (s) {
		uint8_t *to = c->copies + (s - c->slots) * c->copy_size;

		memcpy(to, (void *)(uintptr_t)s->vaddr, bytes);
		s->vaddr = (uintptr_t)to;
		s->size = bytes;
		AL_Codec_Encode_ReleaseStream(c->codec->codec, s->stream, s->src);
		s->stream = NULL;
	}
	sem_post(&avpu_sem);
}

/* The core reads from the ISP: did the lines come in time?  After a bad picture all up to the next I picture go, too. */
static int is_bad(struct enc_channel *c, const struct enc_frame *f, const struct enc_slot *s)
{
	uint32_t status = 0;

	if (!IS_DIRECT(&f->f))
		return 0;
	read_reg_32(0x1320007c, &status);
	if (status & 0xc0000000) {
		c->direct_bad = 1;
		LOGW(TAG, "v0 frame%d is bad\n", c->seq);
	} else if (JPEG(c) || s->pack[s->nr_packs - 1].sliceType == IMP_ENC_SLICE_I) {
		c->direct_bad = 0;
	}
	return c->direct_bad;
}
#else
#define copy_stream(c, s, bytes) (void)0
#define is_bad(c, f, s) 0
#endif

/* takes one picture from the codec; -1: there will be no more */
int enc_finish_one(struct enc_channel *c)
{
	struct al_buffer *stream = NULL, *src = NULL;
	struct enc_frame *f;
	struct enc_slot *s, spare;
	int bytes, lost;

	if (AL_Codec_Encode_GetStream(c->codec->codec, &stream, &src) < 0)
		return -1;
	f = src->user;
	s = f->slot;
	set_frame_time(&f->f, T_TAKEN, Rtos_GetTime());
	enc_wait_release(c, f);

#if ENC_T31
	pthread_mutex_lock(&c->lock);
	/* without the first word, which moves all fields against the declared structure */
	if (JPEG(c))
		memcpy(c->eval, &f->stat.word[1], sizeof(IMPEncoderJpegInfo));
	else
		memcpy(c->eval, &f->stat.word[1], sizeof c->eval);
	pthread_mutex_unlock(&c->lock);
#endif

	if (!s)		/* T41 with one buffer for all: needed only now */
		s = enc_slot_take(c);
	if (!s) {
		LOG_DROP("[chn%d] bitstream buf is full\n", c->index);
		s = &spare;
	}
	memset(s, 0, offsetof(struct enc_slot, state));
	s->is_vi = f->use_lt;
	s->stream = stream;
	s->src = src;
	s->size = AL_Buffer_GetSize(stream);
#if ENC_T31
	s->bytes = f->stat.word[0];
#endif
	bytes = f->error ? -1 : join_sections(c, s, f->f.timestamp);
	if (bytes < 0)	/* the original ends the process */
		LOGE(TAG, "enc[%d]: picture lost, error %x\n", c->index, f->error);
	lost = bytes < 0 || s == &spare;
	if (IS_SHARED(c) && !lost && bytes > (int)c->cfg.stream_size) {	/* the common buffer may be larger */
		LOGE(TAG, "enc[%d]: %d bytes are too much for the buffer of the channel\n", c->index, bytes);
		lost = 1;
	}
	if (!lost && is_bad(c, f, s)) {
		lost = 1;
		c->seq++;	/* the client sees the gap */
	}
	if (lost)
		AL_Codec_Encode_ReleaseStream(c->codec->codec, stream, src);
	if (IS_SHARED(c))
		copy_stream(c, lost ? NULL : s, bytes);
	Fifo_Queue(&c->free_frames, f, AL_FOREVER);
	if (!lost)
		enc_deliver(c, s, bytes);
	else if (s != &spare)
		enc_slot_free(c, s);

	pthread_mutex_lock(&c->lock);
	c->request_idr |= lost;
	c->encoded++;
	pthread_cond_broadcast(&c->coded);
	pthread_mutex_unlock(&c->lock);
	return 0;
}

void *enc_stream_thread(void *arg)
{
	struct enc_channel *c = arg;
	char name[40];

	snprintf(name, sizeof name, "ENC(%d)-%s", c->index, ENC_T41 ? "update_frmstrm_avpu" : "update_frmstrm");
	prctl(PR_SET_NAME, name);
	while (enc_finish_one(c) == 0)
		;
	return NULL;
}

/* ---------------------------------------------------------------- client */
static void unlock(void *lock) { pthread_mutex_unlock(lock); }

/* with stream_lock and something ready */
static struct enc_slot *take_ready(struct enc_channel *c)
{
	struct pollfd p = { .fd = c->eventfd, .events = POLLIN };
	struct enc_slot *s = NULL, *x;
	uint64_t n;
	unsigned i;

	/* the client may have read it itself, then this would wait for ever */
	if (poll(&p, 1, 0) > 0 && read(c->eventfd, &n, sizeof n) < 0)
		LOGE(TAG, "enc[%d]: eventfd: %s\n", c->index, strerror(errno));
	pthread_mutex_lock(&c->lock);
	/* the ring has the order of the frames; with B pictures the stream has another */
	for (i = c->slot_out; i != c->slot_in; i++) {
		x = &c->slots[i % c->nr_slots];
		if (x->state == SLOT_READY && (!s || (int32_t)(x->seq - s->seq) < 0))
			s = x;
	}
	s->state = SLOT_CLIENT;
	c->stat.leftStreamFrames = --c->ready;
	pthread_mutex_unlock(&c->lock);
	return s;
}

/* 0, or 2 when the channel does not receive pictures; force: also then, without waiting */
int enc_get_stream(struct enc_channel *c, IMPEncoderStream *st, int force)
{
	struct enc_slot *s = NULL;
	int r;

	pthread_mutex_lock(&c->stream_lock);
	pthread_cleanup_push(unlock, &c->stream_lock);
	/* the original kept the channel locked here, and stopping it waited for the next picture */
	while (!force && c->receiving && !c->ready)
		pthread_cond_wait(&c->stream_cond, &c->stream_lock);
	r = !(force || c->receiving) || !c->ready ? 2 : 0;
	if (!r)
		s = take_ready(c);
	pthread_cleanup_pop(1);
	if (r)
		return r;
	st->phyAddr = 0;
	st->virAddr = s->vaddr;
	st->streamSize = s->size;
	st->pack = s->pack;
	st->packCount = s->nr_packs;
	st->seq = s->seq;
#ifdef CHIP_T41
	st->isVI = s->is_vi && s->pack[s->nr_packs - 1].sliceType == IMP_ENC_SLICE_P;
#endif
#if ENC_T31
	/* only one byte is filled in; IMP_Encoder_GetChnEvalInfo() has it all */
	*(uint8_t *)&st->streamInfo = s->pack[s->nr_packs - 1].sliceType == IMP_ENC_SLICE_I ? 0 : s->bytes;
#endif
	return 0;
}

void in_ms(struct timespec *t, int ms)
{
	clock_gettime(CLOCK_MONOTONIC, t);
	t->tv_sec += (t->tv_nsec / 1000000 + ms) / 1000;
	t->tv_nsec = (t->tv_nsec / 1000000 + ms) % 1000 * 1000000;
}

/*
 * No more pictures; those under way are finished and thrown away.  What a client holds stays with it.
 * The original waited for that too, and for polls a client had already taken: for ever.
 */
int enc_stop(struct enc_channel *c)
{
	struct group *g = NULL;
	const int held = c->codec ? codec_nr_b(c->codec->codec) : 0;	/* B pictures wait for a P picture that will not come */
	int round, silent = 0, coding, r = 0;

	pthread_mutex_lock(&c->stop_lock);
	pthread_mutex_lock(&c->stream_lock);
	c->receiving = 0;
	pthread_cond_broadcast(&c->stream_cond);
	pthread_mutex_unlock(&c->stream_lock);

	pthread_mutex_lock(&chn_lock);
	if (c->group) {
		struct encoder *enc = (struct encoder *)((char *)(c->group - c->group->id) - offsetof(struct encoder, group));

		g = enc->device->group[c->group->id];
	}
	pthread_mutex_unlock(&chn_lock);

	for (round = 0; round < 10; round++) {
		pthread_mutex_lock(&c->lock);
		coding = c->frames_in - c->encoded;
		pthread_mutex_unlock(&c->lock);
		if (coding <= held && (!coding || silent) && !c->ready && c->stat.work_done && !(g && g->module->busy == 1))
			break;
		while ((coding && !silent) || c->ready || coding > held) {
			IMPEncoderStream st;
			struct timespec t;

			if (enc_get_stream(c, &st, 1) == 0) {
				sem_trywait(&c->poll);
				enc_release_slot(c, container_of(st.pack, struct enc_slot, pack));
			}
			pthread_mutex_lock(&c->lock);
			coding = c->frames_in - c->encoded;
			if (coding && !c->ready) {
				in_ms(&t, coding > held ? 1000 : 200);
				silent = pthread_cond_timedwait(&c->coded, &c->lock, &t) ? silent + 1 : 0;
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
#ifdef CHIP_T41
	if (DIRECT(c) && !c->index)
		write_reg_32(0x13200074, 1);
#endif
out:
	pthread_mutex_unlock(&c->stop_lock);
	return r;
}
