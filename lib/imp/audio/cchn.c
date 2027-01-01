/* SPDX-License-Identifier: MIT */
#include <stddef.h>
#include <sys/time.h>
#include <unistd.h>
#include "cchn.h"

int cchn_open(struct cchn *c, int num, int size)
{
	int ok;

	pthread_mutex_lock(&c->lock);
	if (!c->abuf) {
		c->abuf = audio_buf_alloc(num, size + sizeof(struct cdata), 0);
		c->size = size;
	}
	ok = !!c->abuf;
	pthread_mutex_unlock(&c->lock);
	return ok ? 0 : -1;
}

void cchn_close(struct cchn *c)
{
	pthread_mutex_lock(&c->lock);
	c->enabled = 0;
	if (c->abuf) audio_buf_free(c->abuf);
	c->abuf = 0;
	pthread_mutex_unlock(&c->lock);
}

/* fix: a channel can be destroyed while another thread waits for it */
static struct audio_node *take(struct cchn *c, enum abuf_queue q, int wait, int *gone)
{
	struct audio_node *n = 0;

	for (;;) {
		pthread_mutex_lock(&c->lock);
		*gone = !c->abuf;
		if (c->abuf) n = audio_buf_get_node(c->abuf, q);
		pthread_mutex_unlock(&c->lock);
		if (n || *gone) return n;
		usleep(1000);
		if (!wait) return 0;
	}
}

struct audio_node *cchn_take(struct cchn *c)
{
	int gone;
	return take(c, ABUF_FREE, 1, &gone);
}

void cchn_put(struct cchn *c, struct audio_node *n, enum abuf_queue q)
{
	pthread_mutex_lock(&c->lock);
	if (c->abuf) audio_buf_put_node(c->abuf, n, q);
	pthread_mutex_unlock(&c->lock);
}

int cchn_poll(struct cchn *c, unsigned timeout_ms)
{
	unsigned t = 0;
	int ok;

	for (;;) {
		pthread_mutex_lock(&c->lock);
		ok = c->abuf && audio_buf_try_get_node(c->abuf, ABUF_FULL);
		pthread_mutex_unlock(&c->lock);
		if (ok) return 0;
		if (t >= timeout_ms) return -1;
		t += 20;
		usleep(20000);
	}
}

int cchn_get(struct cchn *c, IMPAudioStream *s, IMPBlock block)
{
	struct cdata *d;
	int gone;
	struct audio_node *n = take(c, ABUF_FULL, !block, &gone);

	/* without data NOBLOCK returns 0 too and leaves the stream alone */
	if (!n) return gone ? -1 : 0;
	d = audio_buf_node_get_data(n);
	s->stream = d->buf;
	s->len = d->len;
	if (GEN3) {
		struct timeval tv;
		gettimeofday(&tv, 0);
		/* only the low 32 bits, with their sign */
		s->timeStamp = (int32_t)((uint32_t)tv.tv_sec * 1000000 + tv.tv_usec);
	}
	return 0;
}

void cchn_release(struct cchn *c, IMPAudioStream *s)
{
	pthread_mutex_lock(&c->lock);
	/* fix: a stream released twice, or not from here, broke the queues */
	if (c->abuf) audio_buf_give_back(c->abuf, s->stream - offsetof(struct cdata, buf));
	pthread_mutex_unlock(&c->lock);
}

void cchn_clear(struct cchn *c)
{
	pthread_mutex_lock(&c->lock);
	audio_buf_clear(c->abuf);
	pthread_mutex_unlock(&c->lock);
}
