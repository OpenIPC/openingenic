/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "abuf.h"

#define PERR(fmt, ...) \
	printf("err: (%s:%d)" fmt "\n", __FILE__, __LINE__, ##__VA_ARGS__)

struct audio_node {
	int index;
	int queued;
	struct audio_node *next;
	void *info, *data;
};

struct queue {
	int num;
	struct audio_node *head, *tail;
};

struct audio_buf {
	int num;
	size_t dsize;
	struct queue q[2];
	struct audio_node node[];
};

static void push(struct queue *q, struct audio_node *n)
{
	n->next = 0;
	n->queued = 1;
	if (q->num++) q->tail->next = n;
	else q->head = n;
	q->tail = n;
}

struct audio_buf *audio_buf_alloc(int num, int size, int infosize)
{
	size_t isize = (infosize + 3u) & -4u;
	size_t dsize = (size + 3u) & -4u;
	struct audio_buf *ab = 0;
	char *info, *data;
	int i;

	/* fix: a negative or huge count or size must not wrap the total */
	if (num >= 0 && size >= 0 && infosize >= 0 &&
	    (!num || (dsize + isize + sizeof *ab->node) <= 0x7fffffff / num))
		ab = calloc(1, sizeof *ab + num * (sizeof *ab->node + isize + dsize));
	else
		errno = ENOMEM;
	if (!ab) {
		PERR("malloc err %s", strerror(errno));
		return 0;
	}
	ab->num = num;
	ab->dsize = dsize;
	info = (char *)(ab->node + num);
	data = info + num * isize;
	for (i = 0; i < num; i++) {
		ab->node[i].index = i;
		ab->node[i].info = info + i * isize;
		ab->node[i].data = data + i * dsize;
		push(&ab->q[ABUF_FREE], ab->node + i);
	}
	return ab;
}

void audio_buf_free(struct audio_buf *ab)
{
	if (!ab) {
		printf("warn: (%s:%d)blist == NULL\n", __FILE__, __LINE__);
		return;
	}
	free(ab);
}

struct audio_node *audio_buf_try_get_node(struct audio_buf *ab, enum abuf_queue q)
{
	if (!ab) {
		PERR("ab == NULL");
		return 0;
	}
	return ab->q[q].num ? ab->q[q].head : 0;
}

struct audio_node *audio_buf_get_node(struct audio_buf *ab, enum abuf_queue q)
{
	struct audio_node *n = audio_buf_try_get_node(ab, q);

	if (n) {
		ab->q[q].head = n->next;
		ab->q[q].num--;
		n->queued = 0;
	}
	return n;
}

void audio_buf_put_node(struct audio_buf *ab, struct audio_node *n, enum abuf_queue q)
{
	if (!ab) {
		PERR("ab == NULL");
		return;
	}
	if (!n) {
		PERR("n == NULL");
		return;
	}
	push(&ab->q[q], n);
}

int audio_buf_give_back(struct audio_buf *ab, const void *data)
{
	uintptr_t off;

	if (!ab->num) return -1;
	off = (uintptr_t)data - (uintptr_t)ab->node[0].data;
	if (off / ab->dsize >= ab->num || off % ab->dsize ||
	    ab->node[off / ab->dsize].queued) return -1;
	push(&ab->q[ABUF_FREE], ab->node + off / ab->dsize);
	return 0;
}

void audio_buf_clear(struct audio_buf *ab)
{
	struct audio_node *n;

	if (!ab) {
		PERR("malloc err %s", strerror(errno));
		return;
	}
	while ((n = audio_buf_get_node(ab, ABUF_FULL)))
		audio_buf_put_node(ab, n, ABUF_FREE);
}

int audio_buf_get_num(struct audio_buf *ab, enum abuf_queue q)
{
	if (!ab) {
		PERR("ab == NULL");
		return 0;
	}
	return ab->q[q].num;
}

void *audio_buf_node_get_info(struct audio_node *n)
{
	return n->info;
}

void *audio_buf_node_get_data(struct audio_node *n)
{
	return n->data;
}

int audio_buf_node_index(struct audio_node *n)
{
	return n->index;
}
