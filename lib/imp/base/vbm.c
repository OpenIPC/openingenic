/* SPDX-License-Identifier: MIT */
/*
 * Frame pools.  A pool belongs to a channel of the frame source and lies in one piece of physical
 * memory.  Each frame has a reference count in g_framevolumes[]; the last user's unlock gives the
 * frame back to the owner (ops.release, which queues it to the driver again).
 *
 * The frames differ from chip to chip, see frame.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "frame.h"

#define TAG "VBM"
#if defined CHIP_T10 || defined CHIP_T20
#define VADDR_LOG 6
#else
#define VADDR_LOG 2
#endif
#if defined CHIP_T31 || defined CHIP_T40 || defined CHIP_T41
#define POOL_LOG 4
#else
#define POOL_LOG 6
#endif
int IMP_ISP_Tuning_GetAeZone(IMPISPZone *);

/* On T21 and T23 the word behind the pools is a flag, "no noise statistics", which IMP_FrameSource_CloseNCUInfo() sets
 * through VBMGetInstance(); on T40 and T41 the pools of the 2D unit follow. */
static struct vbm_pool *pools[HAVE_I2D_POOLS ? 2 * VBM_POOLS : VBM_POOLS + 1];
#define NO_NCU ((struct vbm_pool *)1)

/* The locks live for ever, so that a frame can be looked up while another pool comes or goes:
 * an entry counts only if it is still the right one after its lock was taken. */
struct vbm_volume g_framevolumes[NR_VOLUMES] = { [0 ... NR_VOLUMES - 1] = { .lock = PTHREAD_MUTEX_INITIALIZER } };
static pthread_mutex_t pool_lock = PTHREAD_MUTEX_INITIALIZER;	/* taken before a volume's lock */

struct vbm_pool **VBMGetInstance(void) { return pools; }

static struct chip_frame *frame_of(struct vbm_pool *p, int i) { return (struct chip_frame *)p->frame + i; }
/* what the other parts see of it */
static struct vbm_frame *pub(struct chip_frame *f) { return (struct vbm_frame *)(uintptr_t)f; }
static struct vbm_pool *get_pool(int id) { return id >= 0 && id < VBM_POOLS ? pools[id] : NULL; }

/* ------------------------------ references ------------------------------ */
static int is_volume(const struct vbm_volume *v, const struct vbm_frame *f, uint32_t vaddr)
{
	return v->frame && (f ? v->frame == f : v->vaddr == vaddr);
}

/* by frame, or by address if f is NULL; returned locked */
static struct vbm_volume *get_volume(const struct vbm_frame *f, uint32_t vaddr)
{
	for (struct vbm_volume *v = g_framevolumes; v < g_framevolumes + NR_VOLUMES; v++) {
		if (!is_volume(v, f, vaddr)) continue;
		pthread_mutex_lock(&v->lock);
		if (is_volume(v, f, vaddr)) return v;
		pthread_mutex_unlock(&v->lock);
	}
	return NULL;
}

static int lock_volume(struct vbm_volume *v)
{
	v->ref++;
	pthread_mutex_unlock(&v->lock);
	return 0;
}

static int unlock_volume(struct vbm_volume *v)
{
	struct vbm_frame *f = v->frame;
#if HAVE_I2D_POOLS
	struct vbm_pool *p = ((struct chip_frame *)(uintptr_t)f)->owner;
#else
	struct vbm_pool *p = get_pool(f->pool);
#endif
	int r = 0;

	if (!v->ref) {
		LOGE(TAG, "%s(%d):fvol->ref=%d, fvol->frame->pool_idx=%d, fvol->frame->index=%d\n",
		     "vbm_unlock_vol", __LINE__, v->ref, f->pool, f->index);
		r = -1;
	} else if (!--v->ref && p && p->ops.release(f, p->priv) < 0)
		LOGE(TAG, "%s:releaseFrame failed:frame->pool_idx=%d, frame->index=%d\n", "vbm_unlock_vol", f->pool, f->index);
	pthread_mutex_unlock(&v->lock);
	return r;
}

int VBMLockFrame(struct vbm_frame *f)
{
	struct vbm_volume *v = f ? get_volume(f, 0) : NULL;

	if (v) return lock_volume(v);
#if HAVE_I2D_POOLS
	LOGE(TAG, "fvol is NULL\n");
#endif
	return -1;
}

int VBMUnLockFrame(struct vbm_frame *f)
{
	struct vbm_volume *v;

	if (!f) return -1;
	v = get_volume(f, 0);
	if (v) return unlock_volume(v);
#ifdef CHIP_T31
	if (f->type == 2) return 0;
#elif HAVE_I2D_POOLS
	if (((struct chip_frame *)f)->type == 2) return 0;
#endif
	LOGE(TAG, "fvol is NULL, frame->pool_id=%d, frame->index=%d\n", f->pool, f->index);
	return -1;
}

int VBMReleaseFrame(struct vbm_frame *f) { return VBMUnLockFrame(f); }

/* the first failure is worth a look at the table */
static void dump_volumes_once(void)
{
#if defined CHIP_T10 || defined CHIP_T20
	return;
#endif
	static char done;

	if (__atomic_test_and_set(&done, __ATOMIC_RELAXED)) return;
	for (int i = 0; i < NR_VOLUMES; i++) {
		const struct vbm_volume *v = &g_framevolumes[i];

		LOGI(TAG, "fval[%d].frame=%p\n", i, (void *)v->frame);
		LOGI(TAG, "fval[%d].vaddr=0x%x\n", i, v->vaddr);
		LOGI(TAG, "fval[%d].paddr=0x%x\n", i, v->paddr);
		LOGI(TAG, "fval[%d].ref=%d\n", i, v->ref);
	}
}

int VBMLockFrameByVaddr(uint32_t vaddr)
{
	struct vbm_volume *v = get_volume(NULL, vaddr);

	if (v) return lock_volume(v);
	dump_volumes_once();
	return -1;
}

#if !defined CHIP_T21 && !defined CHIP_T30 && !defined CHIP_T31
static struct vbm_volume *volume_at(uint32_t paddr)
{
	for (struct vbm_volume *v = g_framevolumes; v < g_framevolumes + NR_VOLUMES; v++) {
		if (!v->frame || v->paddr != paddr) continue;
		pthread_mutex_lock(&v->lock);
		if (v->frame && v->paddr == paddr) return v;
		pthread_mutex_unlock(&v->lock);
	}
	return NULL;
}

int VBMLockFrameByPaddr(uint32_t paddr)
{
	struct vbm_volume *v = volume_at(paddr);

	if (v) return lock_volume(v);
#if HAVE_I2D_POOLS
	LOGE(TAG, "%s(): fvol is null\n", __func__);
#endif
	return -1;
}

int VBMUnlockFrameByPaddr(uint32_t paddr)
{
	struct vbm_volume *v = volume_at(paddr);

	if (v) return unlock_volume(v);
#if HAVE_I2D_POOLS
	LOGE(TAG, "%s(): not found paddr\n", __func__);
#endif
	return -1;
}
#endif

int VBMUnlockFrameByVaddr(uint32_t vaddr)
{
	struct vbm_volume *v = get_volume(NULL, vaddr);

	if (v) return unlock_volume(v);
	dump_volumes_once();
	IMP_LOG(VADDR_LOG, TAG, "vaddr=%x failed to get fvol\n", vaddr);
	return -1;
}

/* A frame the ISP still writes is a copy, which only its address leads back to the pool. */
void vbm_drop_frame(struct vbm_frame *f)
{
#if HAVE_I2D_POOLS
	if (f->paddr) {
		VBMUnlockFrameByPaddr(f->paddr);
		return;
	}
#endif
	VBMUnLockFrame(f);
}

/* ------------------------------ pools ------------------------------ */
#define FOURCC(a, b, c, d) ((uint32_t)(a) | (b) << 8 | (c) << 16 | (uint32_t)(d) << 24)
static uint32_t align16(uint32_t v) { return (v + 15) & ~15u; }

/* bytes of a picture; -1 for an unknown format, which no memory will satisfy */
#if HAVE_I2D_POOLS
/* the driver's numbers of the formats */
enum { FMT_NV12, FMT_NV21, FMT_YUYV, FMT_UYVY, FMT_4, FMT_5, FMT_8BIT, FMT_7 };
#ifdef CHIP_T41
#define NV12_WIDTH(w) (((w) + 31) & ~31u)
#else
#define NV12_WIDTH(w) align16(w)
#endif
static uint32_t image_size(const struct vbm_format *f)
{
	uint32_t w = f->width, h = f->height;

	switch (f->fourcc) {
	case PIX_FMT_HSV: case PIX_FMT_4BYTES: return align16(h) * w * 4;
	case FMT_NV12: case FMT_NV21: return NV12_WIDTH(w) * 12 / 8 * align16(h);
	case FMT_YUYV: case FMT_UYVY: case FMT_4: case FMT_5: case FMT_7: return w * h * 2;
	case FMT_8BIT: return w * h;
	}
	return -1;
}
#else
static uint32_t image_size(const struct vbm_format *f)
{
	uint32_t w = f->width, h = f->height;

	switch (f->fourcc) {
	case PIX_FMT_HSV: case PIX_FMT_4BYTES: return align16(h) * w * 4;
	case FOURCC('N', 'V', '1', '2'): case FOURCC('Y', 'U', '1', '2'): return align16(w) * 12 / 8 * align16(h);
	case FOURCC('B', 'G', '1', '2'): case FOURCC('B', 'A', '1', '2'): case FOURCC('G', 'B', '1', '2'): case FOURCC('R', 'G', '1', '2'):
#if defined CHIP_T10 || defined CHIP_T20
		return w * h * 2;
	case FOURCC('R', 'G', 'B', 'P'): case FOURCC('Y', 'U', 'Y', 'V'): return w * align16(h) * 2;
	case FOURCC('U', 'Y', 'V', 'Y'): return w * h * 2;
#else
	case FOURCC('R', 'G', 'B', 'P'): case FOURCC('Y', 'U', 'Y', 'V'): case FOURCC('U', 'Y', 'V', 'Y'): return w * h * 2;
#endif
	case FOURCC('B', 'G', 'R', '3'): return w * h * 3;
	case FOURCC('B', 'G', 'R', '4'): return w * h * 4;
	}
	return -1;
}
#endif

static void drop_volumes(struct vbm_pool *p)
{
	for (struct vbm_volume *v = g_framevolumes; v < g_framevolumes + NR_VOLUMES; v++) {
		pthread_mutex_lock(&v->lock);
		if (v->frame && v->frame >= p->frame && v->frame < pub(frame_of(p, p->fmt.nr))) {
			v->frame = NULL;
			v->vaddr = v->paddr = 0;
			v->ref = 0;
		}
		pthread_mutex_unlock(&v->lock);
	}
}

static int add_volume(struct chip_frame *f)
{
	for (struct vbm_volume *v = g_framevolumes; v < g_framevolumes + NR_VOLUMES; v++) {
		if (v->frame) continue;
		pthread_mutex_lock(&v->lock);
		v->vaddr = f->vaddr;
		v->paddr = f->paddr;
		v->ref = 0;
		v->frame = pub(f);
		pthread_mutex_unlock(&v->lock);
		return 0;
	}
	return -1;
}

/* a pool of direct frames has no memory */
static int is_direct(int id, const void *priv)
{
#ifdef CHIP_T23
	int mode = *(const int *)((const char *)priv + id * FS_CHN_SIZE + FS_CHN_DIRECT);

	return (id == 0 && (mode == 1 || mode == 2)) || (id == 3 && mode == 2);
#elif defined CHIP_T41
	const char *chn = (const char *)priv + id * FS_CHN_SIZE;

	return *(const int *)(chn + FS_CHN_DIRECT) && !*(const int *)(chn + FS_CHN_TO_MEMORY);
#else
	return 0;
#endif
}

#if defined CHIP_T10 || defined CHIP_T20
/* raw pictures: the frames lie at the start of the reserved memory, whoever else uses it */
static int is_raw(const struct vbm_pool *p)
{
	switch (p->fmt.fourcc) {
	case FOURCC('B', 'G', '1', '2'): case FOURCC('B', 'A', '1', '2'): case FOURCC('G', 'B', '1', '2'): case FOURCC('R', 'G', '1', '2'): return 1;
	}
	return 0;
}
#else
static int is_raw(const struct vbm_pool *p) { return 0; }
#endif

static int alloc_pool_mem(struct vbm_pool *p, int size)
{
#if defined CHIP_T10 || defined CHIP_T20
	struct mem_info all;

	if (is_raw(p)) {	/* the original neither asks whether there is memory nor whether it is enough */
		if (IMP_Mem_Get_Info(&all) < 0 || size < 0 || size > all.size) return -1;
		p->mem.vaddr = all.vaddr;
		p->mem.paddr = all.paddr;
		return 0;
	}
#endif
#if HAVE_MEMPOOL
	p->mempool = IMP_FrameSource_GetPool(p->id);
	if (p->mempool >= 0) return IMP_PoolAlloc(p->mempool, &p->mem, size, p->mem.name);
#endif
	return IMP_Alloc(&p->mem, size, p->mem.name);
}

/* the original loses all of it after an error */
static void free_pool(struct vbm_pool *p)
{
	drop_volumes(p);
#if !defined CHIP_T10 && !defined CHIP_T20
	for (int i = 0; i < p->fmt.nr; i++) free(frame_of(p, i)->priv);
#endif
#if HAVE_MEMPOOL
	if (p->mem.vaddr && p->mempool >= 0) IMP_PoolFree(p->mempool, &p->mem, p->mem.vaddr);
	else
#endif
	if (p->mem.vaddr && !is_raw(p)) IMP_Free(&p->mem, p->mem.vaddr);
	free(p);
}

#if defined CHIP_T23 || defined CHIP_T21
/* Both chips refuse a pool without it; only T21 uses the answer.  T23's closed driver does not write it: what comes back
 * is what was in the kernel's memory. */
static int ncu_size(void)
{
	struct ncu_info info = { 0 };

#ifdef CHIP_T23
	if (IMP_ISP_Tuning_GetNCUInfo(&info) >= 0) return 0;
#else
	if (IMP_ISP_Tuning_GetNCUInfo(&info) >= 0) return info.size;
#endif
	LOGE(TAG, "%s:IMP_ISP_Tuning_GetNCUInfo failed\n", "VBMCreatePool");
	return -1;
}
#endif

#if HAVE_I2D_POOLS
/* all frames of a new pool are free */
static int list_frames(struct vbm_pool *p)
{
	char *chn = (char *)p->priv + p->id * FS_CHN_SIZE;
	struct frame_list *l = (struct frame_list *)(void *)(chn + FS_CHN_I2D);
	struct frame_node *n[NR_VOLUMES];
	uint64_t count;

	for (int i = 0; i < p->fmt.nr; i++) {
		n[i] = calloc(1, sizeof *n[i]);
		if (n[i]) continue;
		LOGE(TAG, "%s()calloc-err,\n", "VBMCreateI2dPool");
		while (i--) free(n[i]);
		return -1;
	}
	pthread_mutex_lock(&l->lock);
	for (int i = 0; i < p->fmt.nr; i++) {
		*n[i] = (struct frame_node){ l, l->last, NULL, frame_of(p, i) };
		if (l->last) l->last->next = n[i];
		else l->first = n[i];
		l->last = n[i];
	}
	memcpy(&count, chn + FS_CHN_I2D_COUNT, sizeof count);
	count += p->fmt.nr;
	memcpy(chn + FS_CHN_I2D_COUNT, &count, sizeof count);
	pthread_mutex_unlock(&l->lock);
	return 0;
}
#else
static int list_frames(struct vbm_pool *p) { return 0; }
#endif

static int create(int id, const struct vbm_format *fmt, const struct vbm_ops *ops, void *priv, int i2d)
{
	const char *func = i2d ? "VBMCreateI2dPool" : "VBMCreatePool";
	struct vbm_pool **slot = &pools[i2d ? VBM_POOLS + id : id];
	struct vbm_pool *p;
	uint32_t size;
	uint64_t total;
	int r, direct, ncu __attribute__((unused));

	if (!ops || !ops->get || !ops->release) {	/* the original goes on */
		LOGE(TAG, "%s(): Invalid interface\n", "VBMCreatePool");
		return -1;
	}
	if (*slot || fmt->nr < 1 || fmt->nr > NR_VOLUMES) return -1;
	p = calloc(1, sizeof *p + fmt->nr * sizeof(struct chip_frame));
	if (!p) return -1;
	p->id = id;
	p->priv = priv;
	p->fmt = *fmt;
	p->ops = *ops;
	p->mempool = -1;
	direct = !i2d && is_direct(id, priv);
	sprintf(p->mem.name, "VBMPool%d", id);

	size = image_size(&p->fmt);
#if defined CHIP_T31 || defined CHIP_T41
	if (!i2d) LOGI(TAG, "%s()-%d: w=%d h=%d f=%d nrVBs=%d\n", func, id, p->fmt.width, p->fmt.height, (int)p->fmt.fourcc, p->fmt.nr);
	else
#endif
#if !defined CHIP_T31
	IMP_LOG(POOL_LOG, TAG, "%s()-%d: w=%d h=%d f=%d\n", func, id, p->fmt.width, p->fmt.height, (int)p->fmt.fourcc);
#endif
	IMP_LOG(POOL_LOG, TAG, "%s()-%d: pool->config.fmt.fmt.pix.sizeimage=%d sizeimage=%d\n", func, id, (int)p->fmt.sizeimage, (int)size);
	if (size < p->fmt.sizeimage) size = p->fmt.sizeimage;
	total = (uint64_t)size * p->fmt.nr;
	if (total > 0x7fffffff) total = -1;	/* refused; the original's product may overflow to a small number */
	if (!direct) {
		r = alloc_pool_mem(p, total);
		if (!is_raw(p)) LOGE(TAG, "%s()-%d: sizeimage=%d\n", func, id, (int)size);
		if (r < 0) {
			printf("%s[%d] poolid = %d IMP_ALLOC failed size = %d \n", func, __LINE__, id, (int)total);
			memset(&p->mem, 0, sizeof p->mem);
			goto fail;
		}
	}
	p->vaddr = p->mem.vaddr;
	p->paddr = p->mem.paddr;
#if defined CHIP_T30
	struct ncu_frame_info stats = { 0 };
	ncu_get_frame_info(&stats);
	ncu = stats.size;
#elif defined CHIP_T21 || defined CHIP_T23
	ncu = ncu_size();
	if (ncu < 0) goto fail;
#endif

	for (int i = 0; i < p->fmt.nr; i++) {
		struct chip_frame *f = frame_of(p, i);

		f->index = i;
		f->pool = id;
		f->width = p->fmt.width;
		f->height = p->fmt.height;
		f->fourcc = p->fmt.fourcc;
		f->size = size;
		if (!direct) {
			f->vaddr = p->vaddr + i * size;
			f->paddr = p->paddr + i * size;
		}
#if HAVE_I2D_POOLS
		f->owner = p;
#endif
#if defined CHIP_T23 || defined CHIP_T41
		if (direct) f->direct_paddr = 0x80000000;
#endif
		LOGI(TAG, "PoolId:%d, frame=%p, frame->priv=%p, frame[%d].virAddr=%x, frame[%d].phyAddr=%x\n",
		     id, (void *)f, (void *)((char *)f + FRAME_LOGGED), i, f->vaddr, i, f->paddr);
#ifdef CHIP_T30
		memcpy(&f->ncu, &stats, sizeof f->ncu);
#endif
#if defined CHIP_T21 || defined CHIP_T30
		if ((id == 0 || NCU_ALL_POOLS) && !(f->priv = malloc(ncu))) {
			LOGE(TAG, "%s[%d] error alloc ncu sta buf failed\n", "VBMCreatePool", __LINE__);
			goto fail;
		}
#endif
		if (add_volume(f) < 0) {	/* a frame without one crashes the original later */
			LOGE(TAG, "more than %d frames\n", NR_VOLUMES);
			goto fail;
		}
	}
	if (i2d && list_frames(p) < 0) goto fail;
	*slot = p;
	return 0;
fail:
	free_pool(p);
	return -1;
}

static int create_locked(int id, const struct vbm_format *fmt, const struct vbm_ops *ops, void *priv, int i2d)
{
	int r;

	if (id < 0 || id >= VBM_POOLS) return -1;
	pthread_mutex_lock(&pool_lock);
	r = create(id, fmt, ops, priv, i2d);
	pthread_mutex_unlock(&pool_lock);
	return r;
}

static int destroy(int id, int i2d)
{
	struct vbm_pool *p, **slot;

	if (id < 0 || id >= VBM_POOLS) return -1;
	slot = &pools[i2d ? VBM_POOLS + id : id];
	pthread_mutex_lock(&pool_lock);
	p = *slot;
	if (p) {
		drop_volumes(p);
		*slot = NULL;
	}
	pthread_mutex_unlock(&pool_lock);
	if (!p) return -1;
	free_pool(p);
	return 0;
}

int VBMCreatePool(int id, struct vbm_format *fmt, struct vbm_ops *ops, void *priv) { return create_locked(id, fmt, ops, priv, 0); }
int VBMDestroyPool(int id) { return destroy(id, 0); }
#if HAVE_I2D_POOLS
int VBMCreateI2dPool(int id, struct vbm_format *fmt, struct vbm_ops *ops, void *priv) { return create_locked(id, fmt, ops, priv, 1); }
/* The frame source has emptied its list before. */
int VBMDestroyI2dPool(int id) { return destroy(id, 1); }
#endif

#ifdef CHIP_T40
/* With several sensors in one picture a part of the frame may stay without data: let it be black.
 * The original does not look at the result and paints or not by chance while the ISP is closed. */
static void paint_black(const struct chip_frame *f)
{
	int mode[6] = { 0 };
	uint32_t luma = align16(f->height) * f->width;

	if (IMP_ISP_GetCameraInputMode(mode) || !mode[5] || (uint64_t)luma * 3 / 2 > f->size) return;
	memset((void *)(uintptr_t)f->vaddr, 0, luma);
	memset((void *)(uintptr_t)(f->vaddr + luma), 0x80, luma / 2);
}
#endif

/* give all frames to the owner */
int VBMFillPool(int id)
{
	struct vbm_pool *p = get_pool(id);

	if (!p) return -1;
	for (int i = 0; i < p->fmt.nr; i++) {
		struct vbm_frame *f = pub(frame_of(p, i));
		struct vbm_volume *v = get_volume(f, 0);
		int r;

#ifdef CHIP_T40
		paint_black(frame_of(p, i));
#endif
		r = p->ops.release(f, p->priv);

		if (v) pthread_mutex_unlock(&v->lock);
		if (r < 0) LOGE(TAG, "%s:releaseFrame failed:frame->pool_idx=%d, frame->index=%d\n", __func__, f->pool, f->index);
	}
	return 0;
}

/* wait until nobody uses a frame of the pool any more, 10 s for all of them together */
int VBMFlushFrame(int id)
{
	struct vbm_pool *p = get_pool(id);
	int waited = 0;

	if (!p) return -1;
	for (int i = 0; i < p->fmt.nr; i++) {
		struct vbm_frame *f = pub(frame_of(p, i));

		for (;;) {
			struct vbm_volume *v = get_volume(f, 0);
			int ref = v ? v->ref : 0;

			if (v) pthread_mutex_unlock(&v->lock);
			if (ref < 1) break;
			if (waited++ >= 1000) {
				LOGW(TAG, "frame:pool_idx=%d, index=%d, ref=%d, virAddr=%x maybe deadlocked\n", f->pool, f->index, ref, f->vaddr);
				return -1;
			}
			usleep(FLUSH_WAIT);
		}
	}
	return 0;
}

struct vbm_frame *VBMGetFrameInstance(int id, int index)
{
	struct vbm_pool *p = get_pool(id);

	return p && index >= 0 && index < p->fmt.nr ? pub(frame_of(p, index)) : NULL;
}

struct vbm_frame *vbm_get_frame(int id, int index) { return VBMGetFrameInstance(id, index); }

#ifdef CHIP_T21
/* The ISP keeps the noise statistics of the last frames behind its own picture: a header of one line, which
 * begins with the number of the frame, and the lines themselves. */
static int copy_ncu(struct chip_frame *f, uint32_t number)
{
	struct ncu_info i;
	struct imp_alloc *mem;
	const char *stats;
	uint32_t luma, n;

	if (IMP_ISP_Tuning_GetNCUInfo(&i)) return 0;
	if (!f->priv) {
		printf("error(%s, %d): ptr data is null, frame_num = %d\n", "tiziano_ncu_get_sta_data", __LINE__, (int)number);
		return 0;
	}
	mem = IMP_ISP_Tuning_GetNCUAlloc();
	if (!mem) {
		printf("error(%s, %d): pncualloc is null, frame_num = %d\n", "tiziano_ncu_get_sta_data", __LINE__, (int)number);
		return 0;
	}
	if (!i.size || i.stride > i.size) return 0;	/* the original divides by it */
	luma = i.height * 8 * ((i.width + 7) >> 3);
	stats = (const char *)(uintptr_t)(mem->vaddr + luma + luma / 2);
	n = (((i.height + 15) >> 4) + 1) * 320 * ((((i.width + 15) >> 4) + 7) >> 3) / i.size;
	if (n > 20) n = 20;
	for (; n; n--, stats += i.size) {
		if (*(const volatile uint32_t *)stats != number) continue;
		memcpy(f->priv, stats + i.stride, i.size - i.stride);
		f->ncu_width = i.width;
		f->ncu_height = i.height;
		f->ncu_frame = number;
		f->ncu_block = i.block;
		f->ncu_stride = i.stride;
		return 1;
	}
	if (number != 1) printf("warn frm_num = %d\n", (int)number);
	return 0;
}
#endif

/* what the owner said about the frame */
static void take_info(struct chip_frame *f, const struct chip_frame *got)
{
	f->timestamp = got->timestamp;
#if defined CHIP_T31
	/*
	 * The original reads the owner's fields from cpu_reg on one word too far, so that the type is a byte
	 * of an address (88) and never one of the values 1 or 2 the other parts look for.  0 has the
	 * same effect; with the driver's type they would take ways nobody has tried.
	 */
	f->type = 0;
	f->r3e6 = got->r3e6;
	f->cpu_reg = got->cpu_reg;
	memcpy(f->get_ts, got->get_ts, sizeof f->get_ts);
#elif defined CHIP_T23
	f->type = got->type;
	f->r3f1 = got->r3f1;
	memcpy(f->get_ts, got->get_ts, sizeof f->get_ts);
#elif HAVE_I2D_POOLS
	f->type = got->type;
	f->r66 = got->r66;
	f->cpu_reg = got->cpu_reg;
	memcpy(f->get_ts, got->get_ts, sizeof f->get_ts);
#endif
}

#if HAVE_I2D_POOLS
/* A frame the ISP still writes goes out as a copy.  One for each pool: the original has one for all, and the frame of one
 * channel becomes that of another. */
static struct vbm_frame *partial(int id, const struct chip_frame *f, const struct chip_frame *got)
{
	static struct chip_frame copy[VBM_POOLS];

	copy[id] = *f;
	copy[id].type = got->type;
	copy[id].r66 = got->r66;
	copy[id].cpu_reg = got->cpu_reg;
	return pub(&copy[id]);
}
#endif

#ifdef CHIP_T41
static void take_align(struct chip_frame *f, const struct vbm_pool *p)
{
	const int *a = (const int *)((const char *)p->priv + p->id * FS_CHN_SIZE + FS_CHN_ALIGN);

	if (!a[0]) return;
	f->own_align = a[0];
	if (a[1] >= 0 && a[1] <= 2) f->width_align = 8 << a[1];
	else LOGE(TAG, "[%s][%d]param is err\n", "VBMGetFrame", __LINE__);
	if (a[2] >= 0 && a[2] <= 2) f->height_align = 8 << a[2];
	else LOGE(TAG, "[%s][%d]param is err\n", "VBMGetFrame", __LINE__);
}
#endif

/* the next filled frame of the pool, without a reference */
int VBMGetFrame(int id, struct vbm_frame **out)
{
	struct vbm_pool *p = get_pool(id);
	struct chip_frame got = { .pool = id }, *f;

	/* the original goes on with a random frame when the owner has none */
	if (!p || p->ops.get(pub(&got), p->priv) < 0) return -1;
	*out = VBMGetFrameInstance(id, got.index);
	if (!*out) return -1;
	f = frame_of(p, got.index);
#if HAVE_I2D_POOLS
	if (got.type == 2) {
		*out = partial(id, f, &got);
		f = (struct chip_frame *)*out;
	} else
#endif
	take_info(f, &got);
#ifdef CHIP_T41
	take_align(f, p);
#endif
#ifdef CHIP_T30
	/* the frame source puts the ISP's number of the frame here */
	ncu_get_sta_data(got.ncu.r08, f->priv);
#elif defined CHIP_T21 || defined CHIP_T23 || defined CHIP_T31
	if (id == 0) {
		f->ae_zone_valid = IMP_ISP_Tuning_GetAeZone((IMPISPZone *)f->ae_zone) == 0;
		if (!f->ae_zone_valid) LOGD(TAG, "%s(%d):Get Ae_Zone failed!\n", __func__, __LINE__);
	}
#endif
#if defined CHIP_T23
	pools[VBM_POOLS] = NO_NCU;
	f->ncu_valid = 0;
#elif defined CHIP_T21
	f->ncu_valid = id == 0 && pools[VBM_POOLS] != NO_NCU && copy_ncu(f, got.ncu_frame);
#endif
	return 0;
}

#if defined CHIP_T23 || HAVE_I2D_POOLS
int fsgetframeparam(int id, void *frame)
{
	struct vbm_pool *p = get_pool(id);

	if (id < 0 || id >= (HAVE_I2D_POOLS ? 2 : VBM_POOLS)) LOGE(TAG, "chn out range,chn%d\n", id);
	else if (!frame) LOGE(TAG, "pframe is null,check!\n");
	else if (!p) LOGE(TAG, "vbm is null\n");
	else {
		memcpy(frame, frame_of(p, 0), 48);
		return 0;
	}
	return -1;
}
#endif

#if !defined CHIP_T10 && !defined CHIP_T20
void VBMDumpPoolInfo(void)
{
	for (int id = 0; id < VBM_POOLS; id++) {
		struct vbm_pool *p = pools[id];

		if (!p) continue;
		LOGD(TAG, "GROUP:%d\n", id);
		for (int i = 0; i < p->fmt.nr; i++) {
			struct chip_frame *f = frame_of(p, i);

			LOGD(TAG, "FRAME:%d  qcount:%d dqcount:%d\n", f->index, f->releases, FRAME_GETS(f));
		}
	}
}
#endif
