/* SPDX-License-Identifier: MIT */
/*
 * Physical memory.  The kernel leaves a region to us (rmem=<size>@<address> on its command line);
 * /dev/rmem maps it and writes back caches.  IMP_Alloc() takes pieces of it, first fit.
 * IMP_MemPool_InitPool() sets one piece aside, and IMP_PoolAlloc() divides that one the same way.
 *
 * The vendor's library has more methods (/dev/pmem, malloc, buddy), but sets "kmalloc" and
 * "continuous" itself in IMP_init(): no caller can reach the others.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include "frame.h"
#include "map.h"	/* small/src/common: never mmap(), the application replaces it */
#include "chip.h"

/* The original has no lock here, though every part allocates from its own thread. */
static pthread_mutex_t mem_lock = PTHREAD_MUTEX_INITIALIZER;

/* ------------------------------ heap ------------------------------ */
struct block {			/* ring in the order of addresses */
	struct block *prev, *next;
	uint32_t addr;
	int size, used;
	char name[32];		/* of the last user */
};

struct heap {
	struct block *first;	/* never merged into the one before it, so it stays the first */
	const char *tag;	/* for the log */
	char end;		/* of the lines of a dump */
	int nr_used;
};

static void heap_totals(const struct heap *h, int64_t *used, int64_t *unused)
{
	const struct block *b = h->first;

	*used = *unused = 0;
	do *(b->used ? used : unused) += b->size; while ((b = b->next) != h->first);
}

static void heap_dump(const struct heap *h)
{
	const struct block *b = h->first;
	int64_t used, unused;

	heap_totals(h, &used, &unused);
	LOGI(h->tag, "\n================ continuous dump info ============\n");
	do {
		LOGI(h->tag, "\ninfo->addr = 0x%08x%c", b->addr, h->end);
		LOGI(h->tag, "info->size = %d%c", b->size, h->end);
		LOGI(h->tag, "info->used = %d%c", b->used, h->end);
	} while ((b = b->next) != h->first);
	LOGI(h->tag, "\nMem Total Size: %d\n", (int)(used + unused));
	LOGI(h->tag, "Mem Used  Size: %d\n", (int)used);
	LOGI(h->tag, "Mem Free  Size: %d\n", (int)unused);
	LOGI(h->tag, "Mem Usage Rate: %lld%%\n", (long long)(used * 100 / (used + unused)));
	LOGI(h->tag, "\n=============== continuous dump info End ============\n");
}

static int heap_init(struct heap *h, uint32_t base, int size)
{
	if (!base) {
		LOGE(h->tag, "Mem Manager mode init error, base addr is NULL\n");
		return -1;
	}
	if (size < ALLOC_UNIT) {
		LOGE(h->tag, "Mem Manager mode init error, continuous size is too small\n");
		return -1;
	}
	h->first = malloc(sizeof *h->first);
	if (!h->first) {
		LOGE(h->tag, "%s malloc error\n", "continuous_init_list");
		LOGE(h->tag, "continuous base init error\n");
		return -1;
	}
	*h->first = (struct block){ h->first, h->first, base, size, 0, "" };
	h->nr_used = 0;
	memset((void *)(uintptr_t)base, 0, size);
	return 0;
}

/* returns the address, 0: no room */
static uint32_t heap_take(struct heap *h, int size, const char *name)
{
	struct block *b = h->first, *rest;
	int need;

	if (size < 1) {
		LOGE(h->tag, "continuous alloc size(%d) error\n", size);
		return 0;
	}
	/* rounded up, the largest sizes would become negative */
	need = size > 0x7fffffff - ALLOC_UNIT ? 0x7fffffff : (size + ALLOC_UNIT - 1) & -ALLOC_UNIT;
	while (b->used || b->size < need) {
		b = b->next;
		if (b != h->first) continue;
		LOGE(h->tag, "space isn't enough, t_info:used=%d,addr=0x%x,size=%d\n", b->used, b->addr, b->size);
		goto err;
	}
	if (b->size > need) {
		rest = malloc(sizeof *rest);
		if (!rest) {
			LOGE(h->tag, "%s malloc info error\n", "continuous_request_block");
			goto err;
		}
		*rest = (struct block){ b, b->next, b->addr + need, b->size - need, 0, "" };
		b->next->prev = rest;
		b->next = rest;
		b->size = need;
	}
	b->used = 1;
	snprintf(b->name, sizeof b->name, "%s", name ? name : "");
	h->nr_used++;
	return b->addr;
err:
	LOGE(h->tag, "Can't alloc memery: %d\n", size);
	heap_dump(h);
	return 0;
}

/* put the free block behind b into b */
static void merge(struct block *b)
{
	struct block *n = b->next;

	b->size += n->size;
	b->next = n->next;
	n->next->prev = b;
	free(n);
}

static int heap_give(struct heap *h, uint32_t addr)
{
	struct block *b = h->first;

	while (!b->used || b->addr != addr) {
		b = b->next;
		if (b != h->first) continue;
		LOGE(h->tag, "Can't free memery\n");
		heap_dump(h);
		return -1;
	}
	b->used = 0;
	h->nr_used--;
	if (!b->next->used && b->next != h->first) merge(b);
	if (!b->prev->used && b != h->first) merge(b->prev);
	return 0;
}

/* ------------------------------ /dev/rmem ------------------------------ */
#define KMEM "KMEM Method"
static struct { int fd, size; uint32_t paddr, vaddr; } rmem = { .fd = -1 };

/* a number with K, M or G behind it, as the kernel reads it */
static uint32_t memparse(const char *s, char **end)
{
	uint32_t v = strtoull(s, end, 0);

	switch (**end) {
	case 'G': case 'g': v <<= 10; /* fall through */
	case 'M': case 'm': v <<= 10; /* fall through */
	case 'K': case 'k': v <<= 10; ++*end;
	}
	return v;
}

static int get_kmem_info(void)
{
	static const char file[] = "/proc/cmdline";
	char line[512 + 1], *p;
	int n;
	FILE *f = fopen(file, "r");

	if (!f) {
		LOGE(KMEM, "%s open file (%s) error\n", __func__, file);
		return -1;
	}
	/* the original neither ends a line of 512 characters nor closes the file after an error */
	n = fread(line, 1, sizeof line - 1, f);
	fclose(f);
	line[n > 0 ? n : 0] = 0;
	p = strstr(line, "rmem=");
	if (!p) {
		LOGE(KMEM, "%s fread (%s) error\n", __func__, file);
		return -1;
	}
	rmem.size = memparse(p + 5, &p);
	rmem.paddr = *p == '@' ? memparse(p + 1, &p) : 0;
	LOGD(KMEM, "CMD Line Rmem Size:%d, Addr:0x%08x\n", rmem.size, rmem.paddr);
	return 0;
}

static int rmem_open(void)
{
	void *v;

	if (get_kmem_info() < 0) {
		LOGE(KMEM, "get kmem info failed\n");
		return -1;
	}
	if (!rmem.paddr || rmem.size < 1) {
		LOGE(KMEM, "%s mmap Addr %x and Size %d error\n", "alloc_kmem_init", rmem.paddr, rmem.size);
		return -1;
	}
	rmem.fd = open("/dev/rmem", O_RDWR);
	if (rmem.fd < 0) {
		LOGE(KMEM, "open %s failed\n", "/dev/rmem");
		return -1;
	}
	v = map_file(rmem.size, PROT_READ | PROT_WRITE, MAP_SHARED, rmem.fd, rmem.paddr);
	if (v == MAP_FAILED) {	/* the original compares with NULL and writes to address -1 */
		LOGE(KMEM, "mmap failed\n");
		close(rmem.fd);
		rmem.fd = -1;
		return -1;
	}
	rmem.vaddr = (uintptr_t)v;
	LOGD(KMEM, "alloc->mem_alloc.method = %s\n \t\t\talloc->mem_alloc.vaddr = 0x%08x\n \t\t\talloc->mem_alloc.paddr = 0x%08x\n \t\t\talloc->mem_alloc.length = %d\n",
	     "kmalloc", rmem.vaddr, rmem.paddr, rmem.size);
	return 0;
}

static void rmem_close(void)
{
	munmap((void *)(uintptr_t)rmem.vaddr, rmem.size);
	close(rmem.fd);
	rmem.fd = -1;
}

/* The end of the region is still accepted: callers ask for the end of a buffer. */
static uint32_t to_phys(uint32_t vaddr)
{
	if (vaddr - rmem.vaddr <= (uint32_t)rmem.size) return vaddr - rmem.vaddr + rmem.paddr;
	LOGE(KMEM, "vaddr input error %08x\n", vaddr);
	return 0;
}

static uint32_t to_virt(uint32_t paddr)
{
	if (paddr - rmem.paddr <= (uint32_t)rmem.size) return paddr - rmem.paddr + rmem.vaddr;
	LOGE(KMEM, "paddr input error\n");
	return 0;
}

/* ------------------------------ the pieces ------------------------------ */
#define MANAGER "Alloc Manager"
#define API "IMP Alloc APIs"

struct info {
	struct info *next;
	char owner[32];
	uint32_t vaddr, paddr;
	int size, ref, attr;
};

static struct heap heap = { .tag = "Continuous Alloc", .end = '\n' };
static struct info infos;	/* an empty entry begins the list, and the dumps show it */

static int init(const char *func)
{
	static int ready;

	if (ready) return 0;
	LOGI(MANAGER, "MEM Alloc Method is %s\n", "kmalloc");
	if (rmem_open() < 0) {
		LOGE(MANAGER, "%s function Mem Alloc init error\n", "allocInit");
		goto err;
	}
	LOGI(MANAGER, "MEM Manager Method is %s\n", "continuous");
	if (heap_init(&heap, rmem.vaddr, rmem.size) < 0) {
		LOGE(MANAGER, "%s function Mem Manager init error\n", "allocInit");
		rmem_close();
		goto err;
	}
	ready = 1;
	return 0;
err:
	LOGE(API, "alloc init failed\n");
	imp_log_fun(6, IMP_Log_Get_Option(), 2, API, __FILE__, __LINE__, func, "imp init failed\n");
	return -1;
}

/* for the functions that only need the region: afterwards nothing changes any more */
static int init_locked(const char *func)
{
	int r;

	pthread_mutex_lock(&mem_lock);
	r = init(func);
	pthread_mutex_unlock(&mem_lock);
	return r;
}

static struct info *lookup(uint32_t vaddr)
{
	struct info *i = &infos;

	while (i && i->vaddr != vaddr) i = i->next;
	return i;
}

static struct info *find(uint32_t vaddr, const char *func)
{
	struct info *i = lookup(vaddr);

	if (!i) LOGE(MANAGER, "%s alloc get info failed\n", func);
	return i;
}

static void fill(struct imp_alloc *a, const struct info *i)
{
#if HAVE_ALLOC_TAG
	snprintf(a->tag, sizeof a->tag, "%s", i->owner);
#endif
	a->vaddr = i->vaddr;
	a->paddr = i->paddr;
	a->size = i->size;
	a->ref = i->ref;
	a->extra = i->attr;
}

static void dump_log(void)
{
	heap_dump(&heap);
	for (const struct info *i = &infos; i; i = i->next) {
		LOGI(MANAGER, "\ninfo->n_info = %p\n", (void *)i->next);
		LOGI(MANAGER, "info->owner = %s\n", i->owner);
		LOGI(MANAGER, "info->vaddr = 0x%08x\n", i->vaddr);
		LOGI(MANAGER, "info->paddr = 0x%08x\n", i->paddr);
		LOGI(MANAGER, "info->length = %d\n", i->size);
		LOGI(MANAGER, "info->ref_cnt = %d\n", i->ref);
		LOGI(MANAGER, "info->mem_attr = %d\n", i->attr);
	}
}

/* The files show the state after the last call and are written each time. */
static void dump_blocks(const struct heap *h, const char *file, int names)
{
	const struct block *b = h->first;
	int64_t used, unused;
	FILE *f = fopen(file, "w");

	if (!f) {
		LOGE(h->tag, "Open %s failed\n", file);
		return;
	}
	fputs("\n================ continuous dump info ============\n", f);
	do
		if (names) fprintf(f, "\nname = [%s] begin addr = 0x%08x size = %d used = %d", b->name, b->addr, b->size, b->used);
		else fprintf(f, "\ninfo->addr = 0x%08x\ninfo->size = %d\ninfo->used = %d\n", b->addr, b->size, b->used);
	while ((b = b->next) != h->first);
	heap_totals(h, &used, &unused);
	fprintf(f, "\nMem Total Size: %d\nMem Used  Size: %d\nMem Free  Size: %d\nMem Usage Rate: %lld%%\n",
		(int)(used + unused), (int)used, (int)unused, (long long)(used * 100 / (used + unused)));
	fputs("\n=============== continuous dump info End ============\n", f);
	fclose(f);
}

static void dump_files(void)
{
	static const char pieces[] = "/tmp/alloc_manager_info";
	FILE *f;

	if (!HAVE_DUMP_FILES) return;
	dump_blocks(&heap, "/tmp/continuous_mem_info", 0);
	f = fopen(pieces, "w");
	if (!f) {
		LOGE(MANAGER, "Open %s failed\n", pieces);
		return;
	}
	for (const struct info *i = &infos; i; i = i->next)
		fprintf(f, "\ninfo->n_info = %p\ninfo->owner = %s\ninfo->vaddr = 0x%08x\ninfo->paddr = 0x%08x\n"
			"info->length = %d\ninfo->ref_cnt = %d\ninfo->mem_attr = %d\n",
			(void *)i->next, i->owner, i->vaddr, i->paddr, i->size, i->ref, i->attr);
	fclose(f);
}

static int alloc(struct imp_alloc *a, int size, const char *name)
{
	struct info *i, *last = &infos;
	uint32_t v;

	if (!a) {
		LOGE(API, "IMPAlloc *alloc = NULL\n");
		return -1;
	}
	if (init(__func__) < 0) return -1;
	v = heap_take(&heap, size, name);
	if (!v) {
		LOGE(MANAGER, "%s mem_manager->alloc is failed\n", "allocMem");
		goto err;
	}
	i = calloc(1, sizeof *i);
	if (!i) {
		LOGE(MANAGER, "Alloc Info struct malloc failed\n");
		heap_give(&heap, v);	/* the original keeps it */
		goto err;
	}
	snprintf(i->owner, sizeof i->owner, "%s", name ? name : "");
	i->vaddr = v;
	i->paddr = to_phys(v);
	i->size = size;
	i->ref = 1;
	while (last->next) last = last->next;
	last->next = i;
	fill(a, i);
	dump_files();
	return 0;
err:
	LOGE(API, "g_alloc.alloc_mem failed\n");
	dump_log();
	return -1;
}

static int release(struct imp_alloc *a, uint32_t vaddr)
{
	struct info *i, *p = &infos;

	if (!a || !vaddr) {
		LOGE(API, "IMPAlloc *alloc == NULL or ptr == NULL\n");
		return -1;
	}
	if (init(__func__) < 0) return -1;
	i = lookup(vaddr);
	if (!i) {
		LOGE(API, "get alloc info error\n");
		LOGE(API, "IMP_Get_info failed\n");
		return -1;
	}
	fill(a, i);
	if (!--i->ref) {
		heap_give(&heap, vaddr);
		while (p->next != i) p = p->next;
		p->next = i->next;
		free(i);
	}
	if (!--a->ref) a->vaddr = a->paddr = 0;
	dump_files();
	return 0;
}

int IMP_Alloc(struct imp_alloc *a, int size, const char *name)
{
	int r;

	if (!ALLOC_TAKES_NAME) name = NULL;
	pthread_mutex_lock(&mem_lock);
	r = alloc(a, size, name);
	pthread_mutex_unlock(&mem_lock);
	return r;
}

int IMP_Free(struct imp_alloc *a, uint32_t vaddr)
{
	int r;

	pthread_mutex_lock(&mem_lock);
	r = release(a, vaddr);
	pthread_mutex_unlock(&mem_lock);
	return r;
}

int IMP_Sp_Alloc(struct imp_alloc *a, uint32_t vaddr)
{
	struct info *i;
	int r = -1;

	if (!a || !vaddr) {
		LOGE(API, "IMPAlloc *alloc == NULL or ptr == NULL\n");
		return -1;
	}
	pthread_mutex_lock(&mem_lock);
	if (init(__func__) < 0) goto out;
	i = find(vaddr, "spAllocMem");
	if (!i) {
		LOGE(API, "g_alloc.alloc_mem failed\n");
		goto out;
	}
	i->ref++;
	fill(a, i);
	dump_files();
	r = 0;
out:
	pthread_mutex_unlock(&mem_lock);
	return r;
}

/* a number the owner may keep with the piece */
static int attr(struct imp_alloc *a, int set, const char *func)
{
	struct info *i;
	int r = -1;

	if (!a) {
		LOGE(API, "IMPAlloc *alloc == NULL\n");
		return -1;
	}
	pthread_mutex_lock(&mem_lock);
	if (init(func) < 0) goto out;
	i = find(a->vaddr, set ? "setMemAttr" : "getMemAttr");
	if (set) {
		if (i) i->attr = a->extra, r = 0;
	} else r = a->extra = i ? i->attr : -1;
out:
	pthread_mutex_unlock(&mem_lock);
	return r;
}

int IMP_Alloc_Get_Attr(struct imp_alloc *a) { return attr(a, 0, __func__); }
int IMP_Alloc_Set_Attr(struct imp_alloc *a) { return attr(a, 1, __func__); }

void IMP_Alloc_Dump(void)
{
	pthread_mutex_lock(&mem_lock);
	if (!init(__func__)) dump_log();
	pthread_mutex_unlock(&mem_lock);
}

void IMP_Alloc_Dump_To_File(void)
{
	pthread_mutex_lock(&mem_lock);
	if (!init(__func__)) dump_files();
	pthread_mutex_unlock(&mem_lock);
}

uint32_t IMP_Virt_to_Phys(uint32_t vaddr) { return init_locked(__func__) ? 0 : to_phys(vaddr); }
uint32_t IMP_Phys_to_Virt(uint32_t paddr) { return init_locked(__func__) ? 0 : to_virt(paddr); }

int IMP_FlushCache(uint32_t vaddr, int size, int dir)
{
	struct rmem_flush f = { vaddr, RMEM_FLUSH_SIZE(size), dir };

	return init_locked(__func__) ? -1 : ioctl(rmem.fd, RMEM_FLUSH, &f);
}

#if defined CHIP_T10 || defined CHIP_T20
int IMP_Mem_Get_Info(struct mem_info *i)
{
	int r = -1;

	pthread_mutex_lock(&mem_lock);
	if (heap.first) {
		*i = (struct mem_info){ rmem.vaddr, rmem.paddr, rmem.size };
		r = 0;
	}
	pthread_mutex_unlock(&mem_lock);
	return r;
}
#endif

/* ------------------------------ pools ------------------------------ */
#if HAVE_MEMPOOL
#define POOL "JZ_MEMPOOL"
enum { NR_MEMPOOLS = 32 };

struct pool {
	struct mempool pub;	/* first: IMP_MemPool_GetById() gives it out */
	struct imp_alloc mem;
	struct heap heap;
	char file[80];		/* shows its blocks */
};
static struct pool *pools[NR_MEMPOOLS];

/* The original looks behind its table for numbers out of range. */
static struct pool *get_pool(int id)
{
	struct pool *p = id >= 0 && id < NR_MEMPOOLS ? pools[id] : NULL;

	if (!p) fprintf(stderr, "should request poolId, poolId: %d\n", id);
	return p;
}

int IMP_MemPool_InitPool(int id, int size, const char *name)
{
	struct pool *p = NULL;
	int r = -1;

	if (id < 0 || id >= NR_MEMPOOLS) return -1;
	pthread_mutex_lock(&mem_lock);
	if (pools[id]) {
		fputs("already request\n", stderr);
		goto out;
	}
	p = calloc(1, sizeof *p);
	if (!p) {
		fprintf(stderr, "malloc error: %d\n", __LINE__);
		goto out;
	}
	if (alloc(&p->mem, size, name) < 0) {
		fputs("IMP Alloc error\n", stderr);
		goto out;
	}
	p->pub.id = id;
	p->pub.vaddr = p->mem.vaddr;
	p->pub.paddr = p->mem.paddr;
	p->pub.size = size;
	p->pub.mem = &p->mem;
	p->heap.tag = "MEMPOOL Continuous Alloc";
	p->heap.end = ' ';
	snprintf(p->file, sizeof p->file, "/tmp/mempool-%s", name);
	/* after an error the original keeps the memory, and the pool's number stays taken */
	if (heap_init(&p->heap, p->pub.vaddr, size) < 0) {
		release(&p->mem, p->mem.vaddr);
		goto out;
	}
	pools[id] = p;
	p = NULL;
	r = 0;
out:
	pthread_mutex_unlock(&mem_lock);
	free(p);
	return r;
}

struct mempool *IMP_MemPool_GetById(int id)
{
	struct pool *p;

	pthread_mutex_lock(&mem_lock);
	p = get_pool(id);
	pthread_mutex_unlock(&mem_lock);
	return p ? &p->pub : NULL;
}

int IMP_MemPool_Release(int id)
{
	struct pool *p;
	int r = -1;

	pthread_mutex_lock(&mem_lock);
	p = id >= 0 && id < NR_MEMPOOLS ? pools[id] : NULL;
	if (!p) fprintf(stderr, "pool null error, poolId: %d\n", id);
	else if (p->heap.nr_used)
		fprintf(stderr, "error, you need free continus block rmem, poolId: %d, node num: %d\n", id, p->heap.nr_used);
	else {
		pools[id] = NULL;	/* the original leaves the freed pool in the table */
		release(&p->mem, p->mem.vaddr);
		r = 0;
	}
	pthread_mutex_unlock(&mem_lock);
	if (r) return r;
	if (p->pub.client_release) p->pub.client_release(p->pub.client);
	free(p->heap.first);
	free(p);
	return 0;
}

int IMP_PoolAlloc(int id, struct imp_alloc *a, int size, const char *name)
{
	struct pool *p;
	uint32_t v = 0;

	if (!a) return -1;
	pthread_mutex_lock(&mem_lock);
	p = get_pool(id);
	if (!p) LOGE(POOL, "get Jz mempool error\n");
	else {
		LOGD(POOL, "poolId: %d================> %s, %d, owner: %s, size: %d\n", id, __func__, __LINE__, name ? name : "", size);
		v = heap_take(&p->heap, size, name);
		if (!v) LOGE(POOL, "g_alloc.alloc_mem failed\n");
		else {
			struct info i = { .vaddr = v, .paddr = to_phys(v), .size = size, .ref = 1 };

			snprintf(i.owner, sizeof i.owner, "%s", name ? name : "");
			fill(a, &i);
			dump_blocks(&p->heap, p->file, 1);
		}
	}
	pthread_mutex_unlock(&mem_lock);
	return v ? 0 : -1;
}

int IMP_PoolFree(int id, struct imp_alloc *a, uint32_t vaddr)
{
	struct pool *p;
	int r = -1;

	if (!a || !vaddr) {
		LOGE(POOL, "IMPAlloc *alloc == NULL or ptr == NULL\n");
		return -1;
	}
	pthread_mutex_lock(&mem_lock);
	p = get_pool(id);
	if (!p) LOGE(POOL, "get Jz mempool error\n");
	else {
		LOGD(POOL, "poolId: %d================> %s, %d, owner: %s, size: %d\n", id, __func__, __LINE__, a->tag, (int)a->size);
		/* the original counts a wrong address as freed, too */
		r = heap_give(&p->heap, vaddr);
		if (!r && !--a->ref) a->vaddr = a->paddr = 0;
		dump_blocks(&p->heap, p->file, 1);
	}
	pthread_mutex_unlock(&mem_lock);
	return r;
}

/* The vendor writes one more file if somebody has created it before; left out. */
void IMP_PoolAlloc_Dump(int id)
{
	struct pool *p;

	pthread_mutex_lock(&mem_lock);
	p = get_pool(id);
	if (p) dump_blocks(&p->heap, p->file, 1);
	else LOGE(POOL, "get jz mempool error: %d\n", id);
	pthread_mutex_unlock(&mem_lock);
}

/* not more in the original either */
int IMP_PoolAlloc_Get_Attr(int id, struct imp_alloc *a) { return 0; }
int IMP_PoolAlloc_Set_Attr(int id, struct imp_alloc *a) { return 0; }
uint32_t IMP_PoolVirt_to_Phys(int id, uint32_t vaddr) { return 0; }
uint32_t IMP_PoolPhys_to_Virt(int id, uint32_t paddr) { return 0; }
int IMP_PoolFlushCache(int id, uint32_t vaddr, int size, int dir) { return 0; }
#endif
