/* SPDX-License-Identifier: MIT */
/*
 * IMP_Decoder_*(): one channel that decodes JPEG pictures.
 *
 * Streams and frames share handlers, which go round: free, busy (a stream waits for the unit), done (a frame waits for
 * the user), out (the user has the frame).  One thread decodes; another one lets it start at most the wanted number of
 * pictures per second.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>
#include "decoder.h"
#include "jpegd.h"

#define TAG "Decoder"
#define NR_CHN 1
#define MAX_SIZE 16384			/* width and height; the sizes of the buffers fit an int */

/* ------------------------------ device ------------------------------ */
enum { DEV_ID_DECODER = 2 };
struct decoder { struct device *device; };
static struct decoder *decoder;
static int ready;	/* DecoderInit() was called once */

static int destroy_channel(void);

static struct decoder *alloc_decoder(void)
{
	struct device *d = alloc_device(TAG, 16);
	struct decoder *p;

	if (!d) {
		LOGE(TAG, "alloc_device() error\n");
		return NULL;
	}
	d->id = DEV_ID_DECODER;
	d->nr_groups = 1;
	p = (struct decoder *)d->priv;
	p->device = d;
	return p;
}

int DecoderInit(void)
{
	decoder = alloc_decoder();
	if (!decoder) {
		LOGE(TAG, "alloc gDecoder failed\n");
		return -1;
	}
	ready = 1;
	return 0;
}

int DecoderExit(void)
{
	/* the original forgets a channel that is still there, with its threads and memory */
	destroy_channel();
	if (decoder)
		free_device(decoder->device);
	decoder = NULL;
	return 0;
}

/* ------------------------------ channel ------------------------------ */
struct handler {
	struct handler *next;
	int out;
	struct dec_frame frame;
	uint32_t width, height;		/* of the last picture decoded into it */
	int len;
	uint8_t *stream;
	int64_t timestamp;
};

struct queue { struct handler *first, **last; };

static struct {
	int live;			/* api lock */
	int users;			/* calls that wait without the lock */
	int running;
	IMPDecoderCHNAttr attr;
	struct jpegd *jpeg;
	sem_t free_sem, busy_sem, done_sem, tick_sem;
	pthread_mutex_t lock;		/* of the queues */
	struct queue free, busy, done;
	struct handler *handler;
	pthread_t decode_thread, tick_thread;
} chn = { .lock = PTHREAD_MUTEX_INITIALIZER };
static pthread_mutex_t api = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t no_users = PTHREAD_COND_INITIALIZER;

static void queue_init(struct queue *q)
{
	q->first = NULL;
	q->last = &q->first;
}

static void push(struct queue *q, struct handler *h)
{
	pthread_mutex_lock(&chn.lock);
	h->next = NULL;
	*q->last = h;
	q->last = &h->next;
	pthread_mutex_unlock(&chn.lock);
}

static struct handler *pop(struct queue *q)
{
	struct handler *h;

	pthread_mutex_lock(&chn.lock);
	h = q->first;
	if (h) {
		q->first = h->next;
		if (!q->first)
			q->last = &q->first;
	}
	pthread_mutex_unlock(&chn.lock);
	return h;
}

static void *channel_tick_process(void *arg)
{
	uint64_t us = 1000000ull * chn.attr.rate_den / chn.attr.rate_num;

	if (us > 0x7fffffff)
		us = 0x7fffffff;
	for (;;) {
		if (__atomic_load_n(&chn.running, __ATOMIC_RELAXED))
			sem_post(&chn.tick_sem);
		usleep(us);
	}
	return arg;
}

static void channel_do_decode_jpeg_process(void)
{
	const struct timespec32 wait = { 0, 100000000 };

	/* DestroyChn() cancels the thread: only while it waits, not while it logs or the unit works */
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
	for (;;) {
		struct handler *h;
		int n = 0, r;

		pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
		sem_getvalue(&chn.busy_sem, &n);
		if (n)		/* behind: go on at once */
			sem_trywait(&chn.tick_sem);
		else
			sem_wait(&chn.tick_sem);
		r = video_sem_timedwait(&chn.busy_sem, &wait);
		pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
		if (r < 0) {
			LOGW(TAG, "video_sem_timedwait busyHandlerSem failed\n");
			continue;
		}
		h = pop(&chn.busy);
		if (!h) {
			LOGW(TAG, "busyStreamHandler should have member but empty\n");
			continue;
		}
		/* The encoders use this buffer too; the original does not take their semaphore. */
		pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
		while (sem_wait(&bsbufsem) < 0 && errno == EINTR)
			;
		pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
		/* as in the original a picture that fails goes to the user with what the frame held before */
		jpegd_decode(chn.jpeg, h->stream, h->len, (uint8_t *)(uintptr_t)h->frame.vaddr, &h->width, &h->height);
		sem_post(&bsbufsem);
		push(&chn.done, h);
		sem_post(&chn.done_sem);
	}
}

static void *channel_do_decode_process(void *arg)
{
	char name[64];

	snprintf(name, sizeof name, "DEC(%d)-%s", 0, __func__);
	prctl(PR_SET_NAME, name);
	channel_do_decode_jpeg_process();
	return arg;
}

static int pixel_format_to_csp(int format)
{
	switch (format) {
	case FMT_YUV420P: return CSP_I420;
	case FMT_NV12: return CSP_NV12;
	case FMT_NV21: return CSP_NV21;
	}
	LOGE(TAG, "unsupported required format\n");
	return -1;
}

static int channel_ijpegd_decoder_init(void)
{
	const IMPDecoderCHNAttr *a = &chn.attr;
	int csp;
#if defined CHIP_T21 || defined CHIP_T23
	int id = get_cpu_id();

	/* the original knows the older chips by number, but has no code for them and crashes */
#ifdef CHIP_T21
	if (id < 11 || id > 14) {
#else
	if (id != 15) {
#endif
		LOGE(TAG, "soc type (%d) not support yet\n", id);
		return -1;
	}
#endif
	csp = pixel_format_to_csp(a->format);
	if (csp < 0) {
		LOGE(TAG, "Unsupport pixelFormat %d\n", a->format);
		return -1;
	}
	if (a->max_width > MAX_SIZE || a->max_height > MAX_SIZE) {	/* the original's sizes overflow */
		LOGE(TAG, "%ux%u is too large\n", a->max_width, a->max_height);
		return -1;
	}
	chn.jpeg = jpegd_open(csp, a->max_width, a->max_height);
	if (!chn.jpeg) {
		LOGE(TAG, "ijpegd_init failed\n");
		return -1;
	}
	return 0;
}

static int channel_decoder_init(void)
{
	if (chn.attr.type != TYPE_JPEG) {
		LOGE(TAG, "Unsupport decoder protocol %d\n", chn.attr.type);
		return -1;
	}
	if (!chn.attr.rate_num) {	/* the tick thread divides by it */
		LOGE(TAG, "invalid frame rate %u/%u\n", chn.attr.rate_num, chn.attr.rate_den);
		return -1;
	}
	return channel_ijpegd_decoder_init();
}

static void free_handlers(int n)
{
	while (n--) {
		VBM_FREE(chn.handler[n].frame.vaddr);
		free(chn.handler[n].stream);
	}
	free(chn.handler);
	chn.handler = NULL;
}

static int channel_decoder_thread_init(void)
{
	const IMPDecoderCHNAttr *a = &chn.attr;
	uint32_t i;
	int size = ALIGN_UP(a->max_width, 16) * ALIGN_UP(a->max_height, 16) * 3 / 2;

	chn.handler = calloc(a->nr_keep, sizeof *chn.handler);
	if (!chn.handler) {
		LOGE(TAG, "calloc dec_chn->container.streamHandler failed\n");
		return -1;
	}
	for (i = 0; i < a->nr_keep; i++) {
		struct handler *h = &chn.handler[i];
		struct dec_frame *f = &h->frame;

		f->width = a->max_width;
		f->height = a->max_height;
		f->format = a->format;
		f->size = size;
		f->vaddr = VBM_MALLOC(size, 4096);
		if (!f->vaddr) {
			LOGE(TAG, "video_vbm_malloc(%d) failed\n", size);
			goto err_handlers;
		}
		f->paddr = video_vbm_virt_to_phys(f->vaddr);
		h->stream = malloc(size);
		if (!h->stream) {
			LOGE(TAG, "malloc decoderNal->p_payload failed\n");
			VBM_FREE(f->vaddr);
			goto err_handlers;
		}
	}
	if (sem_init(&chn.free_sem, 0, a->nr_keep) < 0) {
		LOGE(TAG, "sem_init freeHandlerSem failed\n");
		goto err_handlers;
	}
	if (sem_init(&chn.busy_sem, 0, 0) < 0) {
		LOGE(TAG, "sem_init busyHandlerSem failed\n");
		goto err_free_sem;
	}
	if (sem_init(&chn.done_sem, 0, 0) < 0) {
		LOGE(TAG, "sem_init doneHandlerSem failed\n");
		goto err_busy_sem;
	}
	if (sem_init(&chn.tick_sem, 0, 0) < 0) {
		LOGE(TAG, "sem_init tickSem failed\n");
		goto err_done_sem;
	}
	queue_init(&chn.free);
	queue_init(&chn.busy);
	queue_init(&chn.done);
	for (i = 0; i < a->nr_keep; i++)
		push(&chn.free, &chn.handler[i]);
	/* the original looks for negative results and goes on without the thread */
	if (pthread_create(&chn.decode_thread, NULL, channel_do_decode_process, NULL)) {
		LOGE(TAG, "pthread_create workThread failed\n");
		goto err_tick_sem;
	}
	if (pthread_create(&chn.tick_thread, NULL, channel_tick_process, NULL)) {
		LOGE(TAG, "pthread_create workThread failed\n");
		goto err_thread;
	}
	return 0;
err_thread:
	pthread_cancel(chn.decode_thread);
	pthread_join(chn.decode_thread, NULL);
err_tick_sem:
	sem_destroy(&chn.tick_sem);
err_done_sem:
	sem_destroy(&chn.done_sem);
err_busy_sem:
	sem_destroy(&chn.busy_sem);
err_free_sem:
	sem_destroy(&chn.free_sem);
err_handlers:
	free_handlers(i);
	return -1;
}

static void channel_decoder_thread_exit(void)
{
	pthread_cancel(chn.tick_thread);
	pthread_join(chn.tick_thread, NULL);
	pthread_cancel(chn.decode_thread);
	pthread_join(chn.decode_thread, NULL);
	sem_destroy(&chn.tick_sem);
	sem_destroy(&chn.done_sem);
	sem_destroy(&chn.busy_sem);
	sem_destroy(&chn.free_sem);
	free_handlers(chn.attr.nr_keep);
}

/* ------------------------------ interface ------------------------------ */
/* logs in the name of the function that the user called */
#define CHECK_NUMBER(n) \
	if ((n) < 0 || (n) >= NR_CHN) { \
		LOGE(TAG, "Invalid Channel Num: %d\n", n); \
		return -1; \
	}
#define NOT_CREATED(n) LOGE(TAG, "the Decoder Channel id=%d hasn't been created\n", n)

int IMP_Decoder_CreateChn(int n, const IMPDecoderCHNAttr *attr)
{
	int ret = -1;

	CHECK_NUMBER(n);
	if (!attr) {
		LOGE(TAG, "Invalid attr, channel Num: %d\n", n);
		return -1;
	}
	pthread_mutex_lock(&api);
	/* before DecoderInit() there is no channel to have, and the original says it so */
	if (!ready || chn.live || chn.users) {
		LOGE(TAG, "the Decoder Channel id=%d has been created\n", n);
		goto out;
	}
	chn.attr = *attr;
	chn.running = 0;
	if (channel_decoder_init() < 0) {
		LOGE(TAG, "channel_decoder_init decChn=%d failed\n", n);
		goto out;
	}
	if (channel_decoder_thread_init() < 0) {
		LOGE(TAG, "channel_decoder_thread_init decChn=%d failed\n", n);
		jpegd_close(chn.jpeg);
		goto out;
	}
	/* only now: after a failure the original takes the channel for created */
	chn.live = 1;
	ret = 0;
out:
	pthread_mutex_unlock(&api);
	return ret;
}

/* Gives 1 if the channel lives, and keeps it until leave(). */
static int enter(void)
{
	pthread_mutex_lock(&api);
	int live = chn.live;
	chn.users += live;
	pthread_mutex_unlock(&api);
	return live;
}

static void leave(void)
{
	pthread_mutex_lock(&api);
	if (!--chn.users)
		pthread_cond_broadcast(&no_users);
	pthread_mutex_unlock(&api);
}

/* 0, or -1 after the time or if DestroyChn() came meanwhile */
static int wait_for(sem_t *sem, uint32_t ms)
{
	const struct timespec32 t = { ms / 1000, ms % 1000 * 1000000 };
	int r = video_sem_timedwait(sem, &t);

	return r < 0 || !__atomic_load_n(&chn.live, __ATOMIC_ACQUIRE) ? -1 : 0;
}

static int destroy_channel(void)
{
	int i;

	pthread_mutex_lock(&api);
	if (!chn.live) {
		pthread_mutex_unlock(&api);
		return -1;
	}
	__atomic_store_n(&chn.live, 0, __ATOMIC_RELEASE);
	/* the original frees everything under a thread that still waits */
	for (i = 0; i < chn.users; i++) {
		sem_post(&chn.free_sem);
		sem_post(&chn.done_sem);
	}
	while (chn.users)
		pthread_cond_wait(&no_users, &api);
	channel_decoder_thread_exit();
	jpegd_close(chn.jpeg);
	chn.jpeg = NULL;
	pthread_mutex_unlock(&api);
	return 0;
}

int IMP_Decoder_DestroyChn(int n)
{
	CHECK_NUMBER(n);
	if (destroy_channel() < 0) {
		NOT_CREATED(n);
		return -1;
	}
	return 0;
}

int IMP_Decoder_StartRecvPic(int n)
{
	CHECK_NUMBER(n);
	if (!enter()) {
		NOT_CREATED(n);
		return -1;
	}
	__atomic_store_n(&chn.running, 1, __ATOMIC_RELAXED);
	leave();
	return 0;
}

int IMP_Decoder_StopRecvPic(int n)
{
	CHECK_NUMBER(n);
	if (!enter()) {
		NOT_CREATED(n);
		return -1;
	}
	__atomic_store_n(&chn.running, 0, __ATOMIC_RELAXED);
	leave();
	return 0;
}

int IMP_Decoder_SendStreamTimeout(int n, IMPDecoderStream *stream, uint32_t ms)
{
	struct handler *h;
	int ret = -1;

	CHECK_NUMBER(n);
	if (!enter()) {
		NOT_CREATED(n);
		return -1;
	}
	/* the original copies whatever it is told to, also a negative length */
	if (!stream || !stream->data || (chn.attr.nr_keep && (uint32_t)stream->len > chn.handler[0].frame.size)) {
		LOGE(TAG, "Channel Num:%d invalid stream or more than %u bytes\n", n, chn.attr.nr_keep ? chn.handler[0].frame.size : 0);
		goto out;
	}
	if (wait_for(&chn.free_sem, ms) < 0) {
		LOGE(TAG, "Channel Num:%d video_sem_timedwait freeHandlerSem failed\n", n);
		goto out;
	}
	h = pop(&chn.free);
	if (!h) {
		LOGE(TAG, "Channel Num:%d pop freeStreamHandler failed\n", n);
		goto out;
	}
	h->len = stream->len;
	h->timestamp = stream->timestamp;
	memcpy(h->stream, stream->data, stream->len);
	push(&chn.busy, h);
	sem_post(&chn.busy_sem);
	ret = 0;
out:
	leave();
	return ret;
}

int IMP_Decoder_PollingFrame(int n, uint32_t ms)
{
	int ret;

	CHECK_NUMBER(n);
	if (!enter()) {
		NOT_CREATED(n);
		return -1;
	}
	ret = wait_for(&chn.done_sem, ms);
	if (ret < 0)
		LOGE(TAG, "channel num=%d, video_sem_timedwait timeout\n", n);
	leave();
	return ret;
}

int IMP_Decoder_GetFrame(int n, struct dec_frame **frame)
{
	struct handler *h;
	int ret = -1;

	CHECK_NUMBER(n);
	if (!enter()) {
		NOT_CREATED(n);
		return -1;
	}
	if (!frame) {
		LOGE(TAG, "Channel Num:%d no place for the frame\n", n);
		goto out;
	}
	h = pop(&chn.done);
	if (!h) {
		NOT_CREATED(n);		/* the original's text, though only no frame is there */
		goto out;
	}
	h->frame.width = h->width;
	h->frame.height = h->height;
	h->frame.timestamp = h->timestamp;
	__atomic_store_n(&h->out, 1, __ATOMIC_RELAXED);
	*frame = &h->frame;
	ret = 0;
out:
	leave();
	return ret;
}

int IMP_Decoder_ReleaseFrame(int n, struct dec_frame *frame)
{
	uint32_t i;
	int ret = -1;

	CHECK_NUMBER(n);
	if (!enter()) {
		NOT_CREATED(n);
		return -1;
	}
	/* the original takes any address, and a second release makes the queue a ring */
	for (i = 0; i < chn.attr.nr_keep; i++)
		if (&chn.handler[i].frame == frame && __atomic_exchange_n(&chn.handler[i].out, 0, __ATOMIC_RELAXED))
			break;
	if (i == chn.attr.nr_keep) {
		LOGE(TAG, "Channel Num:%d %p is not a frame of the user\n", n, (void *)frame);
	} else {
		push(&chn.free, &chn.handler[i]);
		sem_post(&chn.free_sem);
		ret = 0;
	}
	leave();
	return ret;
}
