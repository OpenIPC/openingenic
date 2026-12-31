// SPDX-License-Identifier: MIT
/* Encoder library on this SoC: physical memory through IMP_Alloc(), device files shared by name */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "enc_front.h"
#include "imp_int.h"

#define NUM_POOLS 32

int IMP_PoolFree(int pool, struct imp_alloc *a, uint32_t vaddr);

/* what is used here of the memory pool of the system part */
struct mempool {
	int id;
	uint32_t vaddr, paddr;
	int size;
	struct imp_alloc *mem;
	void *client;
	void (*client_release)(void *client);
};
struct mempool *IMP_MemPool_GetById(int id);

/* allocator of a pool; the encoder library sees the second member */
struct pool_allocator {
	uint32_t pool;
	AL_TAllocator al;
};

static uint32_t pool_of(AL_TAllocator *a)
{
	return ((struct pool_allocator *)((char *)a - offsetof(struct pool_allocator, al)))->pool;
}

static struct imp_alloc *new_handle(void)
{
	struct imp_alloc *h = calloc(1, sizeof(*h));

	if (!h)
		fputs("malloc the IMP_Alloc varible buf failed\n", stderr);
	return h;
}

/* pool < 0: general memory */
static AL_HANDLE alloc_named(int pool, size_t size, const char *name)
{
	struct imp_alloc *h = new_handle();
	int r;

	if (!h)
		return NULL;
	r = pool < 0 ? IMP_Alloc(h, size, name) : IMP_PoolAlloc(pool, h, size, name);
	if (r >= 0)
		return h;
	free(h);
	fprintf(stderr, "IMP_Alloc fails to alloc the %zu size dma buf\n", size);
	fputs("malloc the IMP_Alloc varible buf failed\n", stderr);
	return NULL;
}

static AL_HANDLE dma_alloc_named(AL_TAllocator *a, size_t size, const char *name)
{
	(void)a;
	return alloc_named(-1, size, name);
}

static AL_HANDLE dma_alloc(AL_TAllocator *a, size_t size)
{
	return dma_alloc_named(a, size, "vcodec");
}

static bool dma_free(AL_TAllocator *a, AL_HANDLE handle)
{
	struct imp_alloc *h = handle;

	(void)a;
	if (h) {
		IMP_Free(h, h->vaddr);
		free(h);
	}
	return true;
}

static AL_HANDLE pool_alloc_named(AL_TAllocator *a, size_t size, const char *name)
{
	return alloc_named(pool_of(a), size, name);
}

static AL_HANDLE pool_alloc(AL_TAllocator *a, size_t size)
{
	return pool_alloc_named(a, size, "vcodec");
}

static bool pool_free(AL_TAllocator *a, AL_HANDLE handle)
{
	struct imp_alloc *h = handle;

	if (h) {
		IMP_PoolFree(pool_of(a), h, h->vaddr);
		free(h);
	}
	return true;
}

static AL_VADDR get_virt(AL_TAllocator *a, AL_HANDLE h)
{
	(void)a;
	return h ? (AL_VADDR)(uintptr_t)((struct imp_alloc *)h)->vaddr : NULL;
}

static AL_PADDR get_phys(AL_TAllocator *a, AL_HANDLE h)
{
	(void)a;
	return h ? ((struct imp_alloc *)h)->paddr : 0;
}

/* a handle without memory; the owner of the memory adds it with set_extra() */
static AL_HANDLE alloc_empty(AL_TAllocator *a, size_t size, const char *name)
{
	struct imp_alloc *h = new_handle();

	(void)a;
	if (h) {
		/* the original copies names of any length */
		snprintf(h->tag, sizeof(h->tag), "%s", name);
		h->size = size;
	}
	return h;
}

static bool free_empty(AL_TAllocator *a, AL_HANDLE h)
{
	(void)a;
	free(h);
	return true;
}

static bool set_extra(AL_TAllocator *a, AL_HANDLE handle, AL_VADDR virt, AL_PADDR phys, size_t size)
{
	struct imp_alloc *h = handle;

	(void)a;
	if (!h)
		return false;
	h->vaddr = (uintptr_t)virt;
	h->paddr = phys;
	assert(h->size <= size);
	return true;
}

static const AL_TAllocatorVtable dma_vtable = {
	.pfnAlloc = dma_alloc,
	.pfnFree = dma_free,
	.pfnGetVirtualAddr = get_virt,
	.pfnGetPhysicalAddr = get_phys,
	.pfnAllocNamed = dma_alloc_named,
	.pfnAllocNamedEmpty = alloc_empty,
	.pfnFreeEmpty = free_empty,
	.pfnSetExtraMemory = set_extra,
};
static const AL_TAllocatorVtable pool_vtable = {
	.pfnAlloc = pool_alloc,
	.pfnFree = pool_free,
	.pfnGetVirtualAddr = get_virt,
	.pfnGetPhysicalAddr = get_phys,
	.pfnAllocNamed = pool_alloc_named,
	.pfnAllocNamedEmpty = alloc_empty,
	.pfnFreeEmpty = free_empty,
	.pfnSetExtraMemory = set_extra,
};
static AL_TAllocator dma_allocator = { &dma_vtable };
static pthread_mutex_t pool_lock = PTHREAD_MUTEX_INITIALIZER;

AL_TAllocator *AL_DmaAlloc_Create(void)
{
	return &dma_allocator;
}

void AL_DmaAlloc_Destroy(AL_TAllocator *a)
{
	(void)a;
}

int AL_DmaAlloc_FlushCache(uint32_t vaddr, uint32_t size, uint32_t dir)
{
	return IMP_FlushCache(vaddr, size, dir);
}

static void release_pool_allocator(void *client)
{
	struct pool_allocator *p = client;

	if (p && p->pool < NUM_POOLS)
		free(p);
}

/* allocator of a memory pool; general memory if there is no such pool */
AL_TAllocator *AL_DmaAlloc_GetAllocator(unsigned int pool)
{
	struct pool_allocator *p;
	struct mempool *mp;

	if (pool >= NUM_POOLS || !(mp = IMP_MemPool_GetById(pool)))
		return &dma_allocator;
	/* two channels may ask at the same time */
	pthread_mutex_lock(&pool_lock);
	p = mp->client;
	if (!p && (p = malloc(sizeof(*p)))) {
		p->pool = pool;
		p->al.vtable = &pool_vtable;
		mp->client = p;
		mp->client_release = release_pool_allocator;
	}
	pthread_mutex_unlock(&pool_lock);
	return p ? &p->al : &dma_allocator;
}

/* -1: not the allocator of a pool */
int AllocatorPoolGetPoolId(AL_TAllocator *a)
{
	/* the original reads the word in front of any allocator, which may be another object */
	return a->vtable == &pool_vtable ? (int)pool_of(a) : -1;
}

/* ---- device files ---- */
static struct {
	char *name;
	int refs;
	int fd;
} devices[32];
static pthread_mutex_t device_lock = PTHREAD_MUTEX_INITIALIZER;

int AL_DevicePool_Open(const char *name)
{
	int i, unused = -1, fd = -1;

	pthread_mutex_lock(&device_lock);
	for (i = 0; i < ARRAY_LEN(devices); i++) {
		if (!devices[i].refs) {
			if (unused < 0)
				unused = i;
		} else if (!strcmp(name, devices[i].name)) {
			break;
		}
	}
	if (i == ARRAY_LEN(devices) && unused >= 0) {
		char *copy = strdup(name);

		if (copy && (fd = open(name, O_RDWR)) >= 0) {
			i = unused;
			devices[i].name = copy;
			devices[i].fd = fd;
		} else {
			free(copy);
		}
	}
	if (i < ARRAY_LEN(devices)) {
		devices[i].refs++;
		fd = devices[i].fd;
	}
	pthread_mutex_unlock(&device_lock);
	return fd;
}

int AL_DevicePool_Close(int fd)
{
	int i, r = -1;

	pthread_mutex_lock(&device_lock);
	for (i = 0; i < ARRAY_LEN(devices); i++)
		if (devices[i].refs && devices[i].fd == fd)
			break;
	if (i < ARRAY_LEN(devices)) {
		r = 0;
		if (!--devices[i].refs) {
			free(devices[i].name);
			devices[i].name = NULL;
			r = close(fd);
		}
	}
	pthread_mutex_unlock(&device_lock);
	return r;
}
