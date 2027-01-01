/*
 * Memory, waiting and queues for the video blocks.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "enc_int.h"
#include "video_common.h"

#define TAG "VIDEOCOMMON"
enum { NR_VBM = 16 };

static struct vbm_mem { struct imp_alloc mem; int used; uint32_t vaddr; } vbm[NR_VBM];
static pthread_mutex_t vbm_lock = PTHREAD_MUTEX_INITIALIZER;

#ifdef CHIP_T23
int IMP_Encoder_GetPool(int chn);
int IMP_PoolAlloc(int pool, struct imp_alloc *, int size, const char *name);
int IMP_PoolFree(int pool, struct imp_alloc *, uint32_t vaddr);
static int pool_of[NR_VBM];		/* the original asks for the pool again when it frees */

static int get(struct vbm_mem *m, int chn, int size)
{
	int pool = pool_of[m - vbm] = IMP_Encoder_GetPool(chn);

	return pool < 0 ? IMP_Alloc(&m->mem, size, "video") : IMP_PoolAlloc(pool, &m->mem, size, "video");
}
static void give(struct vbm_mem *m)
{
	int pool = pool_of[m - vbm];

	if (pool < 0)
		IMP_Free(&m->mem, m->mem.vaddr);
	else
		IMP_PoolFree(pool, &m->mem, m->mem.vaddr);
}
#define VBM_CHN int chn,
#else
#define get(m, chn, size) IMP_Alloc(&(m)->mem, size, "video")
#define give(m) IMP_Free(&(m)->mem, (m)->mem.vaddr)
#define VBM_CHN
#endif

uint32_t video_vbm_malloc(VBM_CHN int size, int align)
{
	struct vbm_mem *m;

	pthread_mutex_lock(&vbm_lock);
	for (m = vbm; m < vbm + NR_VBM && m->used; m++)
		;
	if (m == vbm + NR_VBM) {
		LOGE(TAG, "can't find unused alloc info elem\n");
		goto fail;
	}
	if (get(m, chn, size + align) < 0) {
		LOGE(TAG, "video_vbm_malloc(%d, %d, video) failed\n", size, align);
		goto fail;
	}
	m->vaddr = (m->mem.vaddr + align - 1) & -align;
	m->used = 1;
	pthread_mutex_unlock(&vbm_lock);
	return m->vaddr;
fail:
	pthread_mutex_unlock(&vbm_lock);
	return 0;
}

void video_vbm_free(VBM_CHN uint32_t vaddr)
{
	struct vbm_mem *m;

	if (!vaddr)
		return;
	pthread_mutex_lock(&vbm_lock);
	for (m = vbm; m < vbm + NR_VBM; m++)
		if (m->used && m->vaddr == vaddr) {
			give(m);
			memset(m, 0, sizeof *m);
			break;
		}
	pthread_mutex_unlock(&vbm_lock);
	/* the original went on with the element behind the table */
	if (m == vbm + NR_VBM)
		LOGW(TAG, "%s:can't free vaddr=%x\n", __func__, vaddr);
}

uint32_t video_vbm_virt_to_phys(uint32_t vaddr) { return IMP_Virt_to_Phys(vaddr); }
uint32_t video_vbm_phys_to_virt(uint32_t paddr) { return IMP_Phys_to_Virt(paddr); }

int video_sem_timedwait(sem_t *sem, const struct timespec32 *wait)
{
	struct timespec t;
	long ns;

	if (clock_gettime(CLOCK_REALTIME, &t) < 0) {
		LOGI(TAG, "clock_gettime CLOCK_REALTIME failed\n");
		return -1;
	}
	ns = t.tv_nsec + wait->nsec;
	t.tv_sec += wait->sec + ns / 1000000000;
	t.tv_nsec = ns % 1000000000;
	return sem_timedwait(sem, &t);
}

static void list_init(struct video_list *l) { l->prev = l->next = l; }

void imp_video_push_queue_head(pthread_mutex_t *lock, struct video_list *q, struct video_list *e)
{
	pthread_mutex_lock(lock);
	e->next = q->next;
	e->prev = q;
	q->next->prev = e;
	q->next = e;
	pthread_mutex_unlock(lock);
}

void imp_video_push_queue_tail(pthread_mutex_t *lock, struct video_list *q, struct video_list *e)
{
	pthread_mutex_lock(lock);
	e->prev = q->prev;
	e->next = q;
	q->prev->next = e;
	q->prev = e;
	pthread_mutex_unlock(lock);
}

void imp_video_pop_queue(pthread_mutex_t *lock, struct video_list *q, struct video_list **res)
{
	struct video_list *e;

	pthread_mutex_lock(lock);
	e = q->next;
	if (e == q) {
		e = NULL;
	} else {
		q->next = e->next;
		e->next->prev = q;
		list_init(e);
	}
	*res = e;
	pthread_mutex_unlock(lock);
}

struct video_container *imp_video_container_init(unsigned nr, size_t size)
{
	struct video_container *c = calloc(1, sizeof *c);
	unsigned i;

	if (!c) {
		LOGE(TAG, "calloc imp_video_container_t failed\n");
		return NULL;
	}
	c->elem = calloc(nr, sizeof *c->elem);
	if (!c->elem) {
		LOGE(TAG, "calloc imp_video_list_elem_t failed\n");
		free(c);
		return NULL;
	}
	for (i = 0; i < nr; i++) {
		c->elem[i].data = calloc(1, size);
		if (!c->elem[i].data) {
			LOGE(TAG, "calloc pcontainer->pelem[%d].data failed\n", i);
			while (i--)
				free(c->elem[i].data);
			free(c->elem);
			free(c);
			return NULL;
		}
		c->elem[i].size = size;
		list_init(&c->elem[i].list);
	}
	c->nr = nr;
	for (i = 0; i < 3; i++) {
		pthread_mutex_init(&c->queue[i].lock, NULL);
		list_init(&c->queue[i].list);
	}
	for (i = 0; i < nr; i++)
		imp_video_push_queue_tail(&c->queue[0].lock, &c->queue[0].list, &c->elem[i].list);
	return c;
}

void imp_video_container_deinit(struct video_container *c)
{
	struct video_list *l;
	int i;

	if (!c)
		return;
	for (i = 0; i < 3; i++) {
		while (imp_video_pop_queue(&c->queue[i].lock, &c->queue[i].list, &l), l) {
			struct video_elem *e = (struct video_elem *)l;

			if (e->data && e->release)
				e->release(e->data);
		}
		pthread_mutex_destroy(&c->queue[i].lock);
	}
	for (i = c->nr - 1; i >= 0; i--)
		free(c->elem[i].data);
	free(c->elem);
	free(c);
}
