// SPDX-License-Identifier: MIT
/* Source pictures of a channel, numbered from 0 in the order in which they came */
#include "sched.h"

bool src_init(struct src_queue *q)
{
	memset(q, 0, sizeof(*q));
	q->mutex = Rtos_CreateMutex();
	return q->mutex != NULL;
}

void src_deinit(struct src_queue *q)
{
	Rtos_DeleteMutex(q->mutex);
}

/* A new picture's place is free unless more than MAX_SOURCES are under way. */
static struct src_entry *slot(struct src_queue *q, int order)
{
	return &q->entry[(unsigned int)order % MAX_SOURCES];
}

static struct src_entry *find(struct src_queue *q, int order)
{
	struct src_entry *e = slot(q, order);

	return e->busy && e->order == order ? e : NULL;
}

/* addrs NULL: end of stream */
bool src_add(struct src_queue *q, const AL_TEncPicBufAddrs *a, const AL_TEncInfo *i, const AL_TEncRequestInfo *r)
{
	struct src_entry *e;
	bool ok;

	Rtos_GetMutex(q->mutex);
	e = slot(q, q->num_added);
	ok = !e->busy;
	if (ok) {
		memset(e, 0, sizeof(*e));
		if (a) {
			e->addrs = *a;
			e->info = *i;
			e->cmd = *r;
		}
		e->order = q->num_added++;
		e->state = SRC_AHEAD;
		e->busy = true;
	}
	Rtos_ReleaseMutex(q->mutex);
	return ok;
}

/* pictures the GOP manager has seen, but not yet taken */
int src_num_waiting(struct src_queue *q)
{
	int i, n = 0;

	Rtos_GetMutex(q->mutex);
	for (i = 0; i < MAX_SOURCES; i++)
		n += q->entry[i].busy && q->entry[i].state == SRC_READY;
	Rtos_ReleaseMutex(q->mutex);
	return n;
}

bool src_all_seen(struct src_queue *q)
{
	bool ret;

	Rtos_GetMutex(q->mutex);
	ret = q->num_added == q->num_seen;
	Rtos_ReleaseMutex(q->mutex);
	return ret;
}

bool src_eos_next(struct src_queue *q)
{
	const struct src_entry *e;
	bool ret;

	Rtos_GetMutex(q->mutex);
	e = find(q, q->num_seen);
	ret = e && !e->addrs.pSrc_Y;
	Rtos_ReleaseMutex(q->mutex);
	return ret;
}

/*
 * Offers one more picture to the GOP manager and returns the commands that came with it.  The end of the stream is never
 * passed: it must still be the next one when the last waiting picture is taken.
 */
const AL_TEncRequestInfo *src_next(struct src_queue *q)
{
	struct src_entry *e;

	Rtos_GetMutex(q->mutex);
	e = find(q, q->num_seen);
	if (e && !e->addrs.pSrc_Y)
		e = NULL;
	if (e) {
		e->state = SRC_READY;
		q->num_seen++;
	}
	Rtos_ReleaseMutex(q->mutex);
	return e ? &e->cmd : NULL;
}

bool src_is_ready(struct src_queue *q, int order)
{
	const struct src_entry *e;
	bool ret;

	Rtos_GetMutex(q->mutex);
	e = find(q, order);
	ret = e && e->state == SRC_READY;
	Rtos_ReleaseMutex(q->mutex);
	return ret;
}

/* The entry stays as it is until src_end(). */
const struct src_entry *src_find(struct src_queue *q, int order)
{
	const struct src_entry *e;

	Rtos_GetMutex(q->mutex);
	e = find(q, order);
	Rtos_ReleaseMutex(q->mutex);
	return e;
}

void src_set_used(struct src_queue *q, int order, bool used)
{
	struct src_entry *e;

	Rtos_GetMutex(q->mutex);
	e = find(q, order);
	if (e)
		e->state = used ? SRC_USED : SRC_READY;
	Rtos_ReleaseMutex(q->mutex);
}

void src_end(struct src_queue *q, int order)
{
	struct src_entry *e;

	Rtos_GetMutex(q->mutex);
	e = find(q, order);
	if (e)
		e->busy = false;
	Rtos_ReleaseMutex(q->mutex);
}
