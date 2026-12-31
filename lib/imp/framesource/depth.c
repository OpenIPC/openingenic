/* SPDX-License-Identifier: MIT
 * Frame source: frames kept for the application (frame depth), GetFrame, ReleaseFrame. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include "framesource.h"

struct node {
	struct node *next, *prev;
	fs_info info;		/* the application gets its address */
	void *buf;			/* copy of the picture */
	uint32_t cap;
	struct vbm_frame *locked;	/* no copy: we hold a reference to this frame */
};
struct depth {
	int n, nocopy;
	struct node free, ready, used;	/* heads; the oldest frame is first */
	struct node node[];
};

static void list_init(struct node *l) { l->next = l->prev = l; }
static int empty(const struct node *l) { return l->next == l; }

static void move_to(struct node *n, struct node *l)
{
	n->prev->next = n->next;
	n->next->prev = n->prev;
	n->prev = l->prev;
	n->next = l;
	l->prev->next = n;
	l->prev = n;
}

static void unlock_frame(struct node *n)
{
	if (n->locked) VBMUnLockFrame(n->locked);
	n->locked = NULL;
}

void depth_free(struct fs_state *s)
{
	struct depth *d = s->depth;

	if (!d) return;
	s->depth = NULL;
	for (int i = 0; i < d->n; i++) {
		unlock_frame(&d->node[i]);	/* the original keeps the references for ever */
		free(d->node[i].buf);
	}
	free(d);
	pthread_cond_broadcast(&s->ready);	/* whoever waits looks at s->depth again */
}

/* The channel stops: references of frames nobody has fetched must not hold it up. */
void depth_drop_frames(struct depth *d)
{
	if (!d || !d->nocopy) return;
	while (!empty(&d->ready)) {
		unlock_frame(d->ready.next);
		move_to(d->ready.next, &d->free);
	}
}

/* The pool goes away with frames the application did not give back. */
void depth_forget_frames(struct depth *d)
{
	for (int i = 0; d && i < d->n; i++) d->node[i].locked = NULL;
}

static struct depth *depth_alloc(int n, int nocopy, uint32_t size)
{
	struct depth *d = calloc(1, sizeof *d + n * sizeof *d->node);

	if (!d) return NULL;
	d->n = n;
	d->nocopy = nocopy;
	list_init(&d->free);
	list_init(&d->ready);
	list_init(&d->used);
	for (int i = 0; i < n; i++) {
		struct node *e = &d->node[i];

		list_init(e);
		move_to(e, &d->free);
		if (nocopy) continue;
		e->cap = size;
		if (!(e->buf = calloc(1, size))) {
			while (i--) free(d->node[i].buf);
			free(d);
			return NULL;
		}
	}
	return d;
}

/* pack the picture without the lines between luma and chroma */
static int copy_picture(struct fs_chn *c, struct node *n, const struct vbm_frame *f)
{
	uint32_t wh = f->width * f->height, size = c->frame_size;
	uint8_t *dst;

	if (is_nv12(f)) size = wh * 3 / 2;
	else if (f->fourcc == PIX_FMT_HSV || f->fourcc == FMT_32BIT) size = wh * 4;
	else if (size > f->size) size = f->size;
	/* The channel may have been enabled again with a bigger picture. */
	if (size > n->cap) {
		void *b = realloc(n->buf, size);

		if (!b) return -1;
		n->buf = b;
		n->cap = size;
	}
	dst = n->buf;
	if (!has_memory(c)) size = n->cap;	/* only the time and the numbers; the original's picture is black, too */
	else if (is_nv12(f)) {
		memcpy(dst, ptr(f->vaddr), wh);
		memcpy(dst + wh, ptr(chroma(f)), wh / 2);
	} else if (f->fourcc == PIX_FMT_HSV) {	/* H with two bytes, S, V */
		uint32_t plane = ALIGN16(f->height) * f->width;

		memcpy(dst, ptr(f->vaddr), wh * 2);
		memcpy(dst + wh * 2, ptr(f->vaddr + plane * 2), wh);
		memcpy(dst + wh * 3, ptr(f->vaddr + plane * 3), wh);
	} else memcpy(dst, ptr(f->vaddr), size);
	memcpy(&n->info, f, sizeof n->info);
	n->info.size = size;
	n->info.phyAddr = 0;
	n->info.virAddr = (uint32_t)(uintptr_t)dst;
	return 0;
}

/* A new frame: goes to a free node, or takes the place of the oldest copy. */
void depth_add(struct fs_chn *c, struct fs_state *s, struct vbm_frame *f)
{
	struct depth *d = s->depth;
	struct node *n;

	if (!d) return;
	if (!empty(&d->free)) n = d->free.next;
	else if (!d->nocopy && !empty(&d->ready)) n = d->ready.next;
	else return;
	if (d->nocopy) {
		memcpy(&n->info, f, sizeof n->info);
		VBMLockFrame(f);
		n->locked = f;
	} else if (copy_picture(c, n, f) < 0) return;
	move_to(n, &d->ready);
	pthread_cond_signal(&s->ready);
}

#if HAVE_COPY_TYPE
int IMP_FrameSource_SetFrameDepthCopyType(int chn, int nocopy)
{
	struct fs_chn *c = CHANNEL(chn);
	struct fs_state *s = &fs_state[chn];
	int r = FAIL(NOT_SET);

	if (!c) return no_channel(chn);
	pthread_mutex_lock(&s->lock);
	if (!s->depth) {
		s->nocopy = !!nocopy;
		r = 0;
	} else if (nocopy)
		ERR("%s(): Please use before IMP_FrameSource_SetFrameDepth(%d,%d) when b_nocopy_depth(%d) != 0\n", __func__, chn, c->depth, nocopy);
	else
		ERR("%s(): Please use after IMP_FrameSource_SetFrameDepth(%d, 0) when b_nocopy_depth == 0\n", __func__, chn);
	pthread_mutex_unlock(&s->lock);
	return r;
}
#endif

int IMP_FrameSource_SetFrameDepth(int chn, int depth)
{
	struct fs_chn *c = CHANNEL(chn);
	struct fs_state *s = &fs_state[chn];
	int r = 0;

	CALLED("chn:%d,depth:%d\n", __func__, __LINE__, chn, depth);
	if (!c) return no_channel(chn);
	if (depth > 0 && c->state != FS_ENABLED) {
		ERR("%s(): Please use IMP_FrameSource_EnableChn first when depth(%d) > 0 \n", __func__, depth);
		return FAIL(NOT_NOW);
	}
	pthread_mutex_lock(&s->lock);
	if (depth == 0) {
		depth_free(s);
		c->depth = 0;
	} else if (depth > 0 && !s->depth) {
		if (s->nocopy) depth = c->attr.a.nrVBs;
		if (depth > 0 && !(s->depth = depth_alloc(depth, s->nocopy, c->frame_size))) {
			ERR("%s(): list calloc error !\n", __func__);
			r = FAIL(NO_MEM);
		} else if (depth > 0) c->depth = depth;
	}
	pthread_mutex_unlock(&s->lock);
	return r;
}

int IMP_FrameSource_GetFrameDepth(int chn, int *depth)
{
	struct fs_chn *c = CHANNEL(chn);

	if (!c) return no_channel(chn);
	if (!depth) return FAIL(IS_NULL);
	*depth = c->depth;
	return 0;
}

struct timespec fs_deadline(int seconds)
{
	struct timeval now;

	gettimeofday(&now, NULL);
	return (struct timespec){ .tv_sec = now.tv_sec + seconds, .tv_nsec = now.tv_usec * 1000 };
}

int IMP_FrameSource_GetFrame(int chn, IMPFrameInfo **frame)
{
	struct fs_chn *c = CHANNEL(chn);
	struct fs_state *s = &fs_state[chn];
	struct timespec end;
	int r = 0;

	if (!c) return no_channel(chn);
	if (!frame) return FAIL(IS_NULL);
	pthread_mutex_lock(&s->lock);
	/* the lists may be freed, or made anew, while we wait */
	for (end = fs_deadline(2); s->depth && empty(&s->depth->ready) && !r; )
		r = pthread_cond_timedwait(&s->ready, &s->lock, &end);
	if (s->depth && !empty(&s->depth->ready)) {
		struct node *n = NEWEST_FIRST ? s->depth->ready.prev : s->depth->ready.next;

		move_to(n, &s->depth->used);
		*frame = (IMPFrameInfo *)&n->info;
		r = 0;
	} else {
		/* without depth the original returns 0 and leaves *frame as it was */
		ERR("%s(): cannot get frame !\n", __func__);
		*frame = NULL;
		r = FAIL(TOO_LATE);
	}
	pthread_mutex_unlock(&s->lock);
	return r;
}

int IMP_FrameSource_ReleaseFrame(int chn, IMPFrameInfo *frame)
{
	struct fs_chn *c = CHANNEL(chn);
	struct fs_state *s = &fs_state[chn];

	if (!c) return no_channel(chn);
	pthread_mutex_lock(&s->lock);
	if (s->depth) {
		struct node *used = &s->depth->used, *n;

		for (n = used->next; n != used && (void *)&n->info != frame; n = n->next) ;
		if (n != used) {
			unlock_frame(n);
			move_to(n, &s->depth->free);
		}
	}
	pthread_mutex_unlock(&s->lock);
	return 0;
}
