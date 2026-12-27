// SPDX-License-Identifier: MIT
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "dev.h"
#include "frame.h"

/* the JPEG encoder reads whole macroblocks, so past the last line of chroma */
uint32_t frame_layout(enum a1_format format, uint32_t width, uint32_t height,
		      uint32_t *stride)
{
	if (format == A1_XRGB8888) {
		*stride = ALIGN(width * 4, STRIDE_ALIGN);
		return *stride * height;
	}
	*stride = ALIGN(width, STRIDE_ALIGN);

	return *stride * (height + ALIGN(height, 16) / 2);
}

static void frame_destroy(struct frame *frame)
{
	if (frame->map)
		munmap(frame->map, frame->pub.size);
	close(frame->pub.fd);
	free(frame);
}

struct frame_pool *pool_create(unsigned int max)
{
	struct frame_pool *pool = calloc(1, sizeof(*pool));

	if (!pool)
		return NULL;
	pthread_mutex_init(&pool->lock, NULL);
	pool->max = max;

	return pool;
}

/* with the lock held, which is gone after it */
static void pool_release(struct frame_pool *pool)
{
	bool last = pool->dead && !pool->count;

	pthread_mutex_unlock(&pool->lock);
	if (last) {
		pthread_mutex_destroy(&pool->lock);
		free(pool);
	}
}

/* drop the idle frames that are not of this size */
static void pool_trim(struct frame_pool *pool, uint32_t size)
{
	struct frame **p = &pool->frames, *frame;

	while ((frame = *p)) {
		if (frame->refs || frame->pub.size == size) {
			p = &frame->next;
			continue;
		}
		*p = frame->next;
		pool->count--;
		if (pool->detach)
			pool->detach(pool->owner, frame);
		frame_destroy(frame);
	}
}

void pool_destroy(struct frame_pool *pool)
{
	struct frame *frame;

	if (!pool)
		return;
	pthread_mutex_lock(&pool->lock);
	pool_trim(pool, 0);
	for (frame = pool->frames; frame && pool->detach; frame = frame->next)
		pool->detach(pool->owner, frame);
	pool->dead = true;
	pool_release(pool);
}

unsigned int pool_in_use(struct frame_pool *pool)
{
	struct frame *frame;
	unsigned int num = 0;

	pthread_mutex_lock(&pool->lock);
	for (frame = pool->frames; frame; frame = frame->next)
		num += frame->refs > 0;
	pthread_mutex_unlock(&pool->lock);

	return num;
}

static int frame_create(struct frame_pool *pool, uint32_t size,
			struct frame **out)
{
	struct frame *frame = calloc(1, sizeof(*frame));
	int ret;

	if (!frame)
		return -ENOMEM;
	frame->pool = pool;
	frame->pub.size = size;
	frame->pub.fd = dev_heap_alloc(size);
	if (frame->pub.fd < 0) {
		ret = frame->pub.fd;
		free(frame);
		return ret;
	}
	ret = pool->attach ? pool->attach(pool->owner, frame) : 0;
	if (ret) {
		frame_destroy(frame);
		return ret;
	}
	*out = frame;

	return 0;
}

int pool_get(struct frame_pool *pool, enum a1_format format, uint32_t width,
	     uint32_t height, struct frame **out)
{
	uint32_t stride, size = frame_layout(format, width, height, &stride);
	struct frame *frame;
	int ret = 0;

	pthread_mutex_lock(&pool->lock);
	pool_trim(pool, size);
	for (frame = pool->frames; frame; frame = frame->next)
		if (!frame->refs)
			break;
	if (!frame) {
		ret = pool->count < pool->max ?
		      frame_create(pool, size, &frame) : -EAGAIN;
		if (!ret) {
			frame->next = pool->frames;
			pool->frames = frame;
			pool->count++;
		}
	}
	if (!ret) {
		frame->refs = 1;
		frame->pub = (struct a1_frame) {
			.fd = frame->pub.fd, .format = format,
			.width = width, .height = height, .stride = stride,
			.lines = height, .size = size,
		};
		*out = frame;
	}
	pthread_mutex_unlock(&pool->lock);

	return ret;
}

int a1_frame_alloc(struct a1_frame **out, enum a1_format format,
		   uint32_t width, uint32_t height)
{
	struct frame_pool *pool;
	struct frame *frame;
	int ret;

	if (format > A1_XRGB8888 || width < FRAME_MIN || height < FRAME_MIN ||
	    width > FRAME_MAX || height > FRAME_MAX ||
	    (format == A1_NV12 && (width | height) & 1))
		return -EINVAL;
	pool = pool_create(1);
	if (!pool)
		return -ENOMEM;
	ret = pool_get(pool, format, width, height, &frame);
	pool_destroy(pool);
	if (!ret)
		*out = &frame->pub;

	return ret;
}

struct a1_frame *a1_frame_ref(struct a1_frame *pub)
{
	struct frame *frame = to_frame(pub);

	pthread_mutex_lock(&frame->pool->lock);
	frame->refs++;
	pthread_mutex_unlock(&frame->pool->lock);

	return pub;
}

void a1_frame_put(struct a1_frame *pub)
{
	struct frame *frame = to_frame(pub), **p;
	struct frame_pool *pool;

	if (!pub)
		return;
	pool = frame->pool;
	pthread_mutex_lock(&pool->lock);
	if (!--frame->refs && pool->dead) {
		for (p = &pool->frames; *p != frame; p = &(*p)->next)
			;
		*p = frame->next;
		pool->count--;
		frame_destroy(frame);
	}
	pool_release(pool);
}

int a1_frame_map(struct a1_frame *pub, bool write, uint8_t *plane[2])
{
	struct frame *frame = to_frame(pub);
	unsigned int cpp = pub->format == A1_NV12 ? 1 : 4;
	uint8_t *map;

	if (!frame->map) {
		map = mmap(NULL, pub->size, PROT_READ | PROT_WRITE, MAP_SHARED,
			   pub->fd, 0);
		if (map == MAP_FAILED)
			return -errno;
		frame->map = map;
	}
	frame->access = DEV_READ | (write ? DEV_WRITE : 0);
	dev_sync(pub->fd, true, frame->access);
	map = frame->map;
	plane[0] = map + pub->y * pub->stride + pub->x * cpp;
	plane[1] = cpp == 4 ? NULL :
		   map + (pub->lines + pub->y / 2) * pub->stride + pub->x;

	return 0;
}

void a1_frame_unmap(struct a1_frame *pub)
{
	dev_sync(pub->fd, false, to_frame(pub)->access);
}
