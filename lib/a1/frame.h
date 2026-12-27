/* SPDX-License-Identifier: MIT */
#ifndef A1_FRAME_H
#define A1_FRAME_H

#include <pthread.h>

#include "a1media.h"

#define ALIGN(x, a)	(((x) + (a) - 1) & ~((a) - 1))
#define MIN(a, b)	((a) < (b) ? (a) : (b))
#define MAX(a, b)	((a) > (b) ? (a) : (b))
#define ARRAY_SIZE(a)	(sizeof(a) / sizeof((a)[0]))

#define FRAME_MIN	16
#define FRAME_MAX	4096
#define STRIDE_ALIGN	64

struct frame_pool;

struct frame {
	struct a1_frame pub;
	struct frame_pool *pool;
	struct frame *next;
	int refs;
	void *map;
	unsigned int access;
	/* the decoder's address of it */
	uint32_t addr;
};

/* Frames that go back to their owner, or away once it has gone */
struct frame_pool {
	pthread_mutex_t lock;
	struct frame *frames;
	unsigned int count, max;
	bool dead;
	/* on the owner's thread; `attach` may fail */
	int (*attach)(void *owner, struct frame *frame);
	void (*detach)(void *owner, struct frame *frame);
	void *owner;
};

static inline struct frame *to_frame(struct a1_frame *pub)
{
	return (struct frame *)pub;
}

uint32_t frame_layout(enum a1_format format, uint32_t width, uint32_t height,
		      uint32_t *stride);
struct frame_pool *pool_create(unsigned int max);
/* the owner goes; frames in use stay */
void pool_destroy(struct frame_pool *pool);
int pool_get(struct frame_pool *pool, enum a1_format format, uint32_t width,
	     uint32_t height, struct frame **frame);
unsigned int pool_in_use(struct frame_pool *pool);

#endif
