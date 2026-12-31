/* SPDX-License-Identifier: MIT */
/* Queue of records of one size.  All memory is taken once; an entry is either free or in use. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base.h"

#define MAGIC 0x4649464f	/* "FIFO" */

struct fifo_node { struct fifo_node *next; void *rec; };
struct list { struct fifo_node *head, *tail; };

struct fifo {
	uint32_t magic;
	int max, num, size;
	struct list used, free;
	struct fifo_node node[];	/* the records follow */
};

static int check(const struct fifo *f, const char *func, int line)
{
	if (f && f->magic == MAGIC) return 0;
	printf("err(%s,%d): fifo magic  err\n", func, line);
	return -1;
}
#define CHECK(f) check(f, __func__, __LINE__)

static struct fifo_node *pop(struct list *l)
{
	struct fifo_node *n = l->head;

	if (n && !(l->head = n->next)) l->tail = NULL;
	return n;
}

static void push(struct list *l, struct fifo_node *n)
{
	n->next = NULL;
	if (l->tail) l->tail->next = n;
	else l->head = n;
	l->tail = n;
}

struct fifo *fifo_alloc(int n, int size)
{
	struct fifo *f = NULL;

	/* the original computes a too small block from large or negative numbers */
	if (n > 0 && size >= 0 && n < 0x7fffff00 / (size + (int)sizeof *f->node))
		f = calloc(1, sizeof *f + n * (sizeof *f->node + size));
	if (!f) {
		printf("err(%s,%d): malloc err\n", __func__, __LINE__);
		return NULL;
	}
	f->magic = MAGIC;
	f->max = n;
	f->size = size;
	for (int i = 0; i < n; i++) {
		f->node[i].rec = (char *)&f->node[n] + i * size;
		push(&f->free, &f->node[i]);
	}
	return f;
}

void fifo_free(struct fifo *f)
{
	if (CHECK(f)) return;
	f->magic = 0;
	free(f);
}

int fifo_put(struct fifo *f, const void *rec)
{
	struct fifo_node *n;

	if (CHECK(f)) return -1;
	n = pop(&f->free);
	if (!n) {
		printf("err(%s,%d): fifo empty null\n", __func__, __LINE__);
		return -1;
	}
	memcpy(n->rec, rec, f->size);
	push(&f->used, n);
	f->num++;
	return 0;
}

int fifo_get(struct fifo *f, void *rec)
{
	struct fifo_node *n;

	if (CHECK(f)) return -1;
	n = pop(&f->used);
	if (!n) return -1;
	if (rec) memcpy(rec, n->rec, f->size);
	memset(n->rec, 0, f->size);
	push(&f->free, n);
	f->num--;
	return 0;
}

int fifo_clear(struct fifo *f)
{
	if (CHECK(f)) return -1;
	while (!fifo_get(f, NULL)) ;
	return 0;
}

int fifo_num(struct fifo *f)
{
	return CHECK(f) ? -1 : f->num;
}

int fifo_pre_get_ptr(struct fifo *f, int i, void **rec)
{
	struct fifo_node *n;

	if (CHECK(f)) return -1;
	for (n = f->used.head; n && i; i--) n = n->next;
	if (!n) return -1;
	*rec = n->rec;
	return 0;
}

int fifo_head(struct fifo *f, struct fifo_node **node, void **rec)
{
	if (CHECK(f)) return -1;
	*node = f->used.head;
	if (*node) *rec = (*node)->rec;
	return 0;
}

int fifo_node_next(struct fifo *f, struct fifo_node **node, void **rec)
{
	if (CHECK(f) || !*node) return -1;
	*node = (*node)->next;
	if (*node) *rec = (*node)->rec;
	return 0;
}
