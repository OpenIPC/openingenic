/* SPDX-License-Identifier: MIT */
/* What the base offers to the other parts of libimp, beyond imp_int.h. */
#ifndef BASE_H
#define BASE_H
#include <stdint.h>
#include "chip.h"
#if OWN_CORE
#include "core.h"
#else
#include "imp_int.h"
#endif

/* memory.c */
void IMP_Alloc_Dump(void);
void IMP_Alloc_Dump_To_File(void);
int IMP_Alloc_Get_Attr(struct imp_alloc *);
int IMP_Alloc_Set_Attr(struct imp_alloc *);
int IMP_Sp_Alloc(struct imp_alloc *, uint32_t vaddr);	/* one more user of a piece; IMP_Free() takes one away */
/* T41: /dev/rmem of kernel 4.4 takes the program's address for a physical one, and the kernel crashes on it.  From the size of the
 * second-level cache up it writes back the whole cache and does not use the address. */
#ifdef CHIP_T41
#define RMEM_FLUSH_SIZE(n) ((uint32_t)(n) < 0x100000 ? 0x100000 : (n))
#else
#define RMEM_FLUSH_SIZE(n) (n)
#endif

/* A part of the physical memory set aside for some channels. */
struct mempool {
	int id;
	uint32_t vaddr, paddr;
	int size;
	struct imp_alloc *mem;
	void *client;				/* 14 for the encoder's allocator, freed with the pool: */
	void (*client_release)(void *client);	/* 18 */
};
int IMP_MemPool_InitPool(int id, int size, const char *name);
struct mempool *IMP_MemPool_GetById(int id);
int IMP_MemPool_Release(int id);
int IMP_PoolFree(int id, struct imp_alloc *, uint32_t vaddr);
void IMP_PoolAlloc_Dump(int id);
int IMP_PoolAlloc_Get_Attr(int id, struct imp_alloc *);
int IMP_PoolAlloc_Set_Attr(int id, struct imp_alloc *);
uint32_t IMP_PoolVirt_to_Phys(int id, uint32_t vaddr);
uint32_t IMP_PoolPhys_to_Virt(int id, uint32_t paddr);
int IMP_PoolFlushCache(int id, uint32_t vaddr, int size, int dir);

/* encpool.c: which pool an encoder channel uses.  The frame source has the same for its channels. */
int IMP_Encoder_SetPool(int chn, int pool);
int IMP_Encoder_GetPool(int chn);
int IMP_Encoder_ClearPoolId(void);
int IMP_FrameSource_GetPool(int chn);
int IMP_FrameSource_ClearPoolId(void);

/* system.c */
extern int64_t timestamp_base;
int cpuinfo_has_mxu2(void);
int is_has_simd128(void);
int read_reg_32(uint32_t addr, uint32_t *val);
int write_reg_32(uint32_t addr, uint32_t val);
uint32_t read_reg_32_addr(volatile uint32_t *reg);
/* maps the register at phys; undo with munmap(*map, *len) */
int get_mapped_addr(uint32_t phys, int size, int writable, volatile uint32_t **reg, void **map, uint32_t *len);
int system_bind(const IMPCell *src, const IMPCell *dst);
int system_unbind(const IMPCell *src, const IMPCell *dst);
int system_get_bind_src(const IMPCell *dst, IMPCell *src);
int system_attach(const IMPCell *cell, const IMPCell *dst);	/* put cell between dst and its source */

/* vbm.c */
struct vbm_frame *VBMGetFrameInstance(int id, int index);
struct vbm_frame *vbm_get_frame(int id, int index);
void vbm_drop_frame(struct vbm_frame *);	/* gives back a reference of somebody who does not work on the frame */
int VBMLockFrameByVaddr(uint32_t vaddr);
int VBMUnlockFrameByVaddr(uint32_t vaddr);
void VBMDumpPoolInfo(void);

/* fifo.c: queue of n records of the same size; the callers lock */
struct fifo;
struct fifo_node;
struct fifo *fifo_alloc(int n, int size);
void fifo_free(struct fifo *);
int fifo_put(struct fifo *, const void *rec);	/* -1: full */
int fifo_get(struct fifo *, void *rec);		/* -1: empty; rec may be NULL */
int fifo_clear(struct fifo *);
int fifo_num(struct fifo *);
int fifo_pre_get_ptr(struct fifo *, int n, void **rec);	/* the n-th record stays in the queue */
/* walk: *node is NULL behind the last record */
int fifo_head(struct fifo *, struct fifo_node **node, void **rec);
int fifo_node_next(struct fifo *, struct fifo_node **node, void **rec);

/* common.c */
void c_log(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
uint32_t c_align(uint32_t v, uint32_t to);
int c_clip3(int v, int lo, int hi);
void c_reduce_fraction(uint32_t *num, uint32_t *den);
#endif
