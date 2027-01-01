/* SPDX-License-Identifier: MIT */
/* In place of common/imp_int.h, which describes T31, for all other chips.  T40 and T41 have seven groups to a device, T10 to
 * T30 no hook "done" in struct module, T10 and T20 no owner's name in struct imp_alloc. */
#ifndef BASE_CORE_H
#define BASE_CORE_H
#include <stdint.h>
#include <stddef.h>
#include <pthread.h>
#include <semaphore.h>
#include "chip.h"
#include "imp_t31_116.h"

#define AT(type, field, off) _Static_assert(sizeof(void *) != 4 || offsetof(type, field) == (off), #type "." #field)
#define SIZE(type, n) _Static_assert(sizeof(void *) != 4 || sizeof(type) == (n), #type)

/* ---------------------------------------------------------------- log (libalog.so) */
int IMP_Log_Get_Option(void);
void imp_log_fun(int level, int option, int type, const char *tag, const char *file, int line, const char *func, const char *fmt, ...);
#define IMP_LOG(level, tag, ...) imp_log_fun(level, IMP_Log_Get_Option(), 2, tag, __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOGD(tag, ...) IMP_LOG(3, tag, __VA_ARGS__)
#define LOGI(tag, ...) IMP_LOG(4, tag, __VA_ARGS__)
#define LOGW(tag, ...) IMP_LOG(5, tag, __VA_ARGS__)
#define LOGE(tag, ...) IMP_LOG(6, tag, __VA_ARGS__)

/* ---------------------------------------------------------------- objects and binding */
/* device = one kind of block (IMPDeviceID), group = one instance with outputs, module = the group's
 * thread with its queue.  A frame goes: module thread -> group->update -> notify_observers -> update()
 * of each bound module -> its queue. */
enum { NR_DEVICES = 24, NR_GROUPS = MODULE_GROUPS, NR_OBSERVERS = 5, NR_OUTPUTS = 3, QUEUE_LEN = 16 };

struct module;
struct group;
struct vbm_frame;

struct device {
	char name[0x20];
	int id;				/* 20 IMPDeviceID: 0 frame source, 1 encoder, 3 IVS, 4 OSD, 6 FB */
	int nr_groups;			/* 24 */
	struct group *group[NR_GROUPS];	/* 28 */
	char priv[];			/* state of the block; size given to alloc_device() */
};
AT(struct device, id, 0x20); AT(struct device, group, 0x28); AT(struct device, priv, 0x28 + 4 * MODULE_GROUPS);

struct message { struct vbm_frame *frame; struct message *next; };

struct group {				/* follows its module in memory */
	struct device *device;		/* 00 */
	struct module *module;		/* 04 */
	int id;				/* 08 */
	int nr_outputs;			/* 0c */
	struct vbm_frame *output[NR_OUTPUTS];	/* 10 frame of each output, taken by the observers */
	int (*update)(struct group *, struct vbm_frame *);	/* 1c the block's work, called in the module's thread */
};
SIZE(struct group, 0x20); AT(struct group, output, 0x10); AT(struct group, update, 0x1c);

struct module {
	char name[0x10];		/* 00 also the thread's name */
	struct module *subject;		/* 10 what this module is bound to */
	struct { struct module *module; struct vbm_frame **frame; } observer[NR_OBSERVERS];	/* 14 */
	int nr_observers;		/* 3c */
	int (*add_observer)(struct module *, struct module *, struct vbm_frame **);	/* 40 */
	int (*remove_observer)(struct module *, struct module *);			/* 44 */
	int (*notify_observers)(struct module *);					/* 48 */
	int (*put)(struct module *, struct vbm_frame **);				/* 4c queue a frame */
	int (*process)(struct group *, struct vbm_frame *);				/* 50 */
#if MODULE_DONE
	void (*done)(struct group *, struct vbm_frame *);				/* 54 optional */
#endif
	struct message queue[QUEUE_LEN];	/* 58 ring */
	struct message *wp, *rp;	/* d8 dc */
	int count;			/* e0 */
	sem_t full, empty;		/* e4 f4 */
	pthread_t thread;		/* 104 */
	pthread_mutex_t lock;		/* 108 */
	int busy;			/* 120 */
	int processed;			/* 124 */
	struct group group[];		/* 128 */
};
AT(struct module, subject, 0x10); AT(struct module, observer, 0x14); AT(struct module, nr_observers, 0x3c);
/* the encoder of T10 to T30 reads the two semaphores itself, for IMP_Encoder_Query() */
#define TAIL_AT(field, off) AT(struct module, field, (off) - 4 * !MODULE_DONE)
AT(struct module, put, 0x4c); TAIL_AT(queue, 0x58); TAIL_AT(wp, 0xd8); TAIL_AT(count, 0xe0);
TAIL_AT(full, 0xe4); TAIL_AT(empty, 0xf4); TAIL_AT(thread, 0x104); TAIL_AT(lock, 0x108);
TAIL_AT(busy, 0x120); TAIL_AT(group, 0x128);

struct device *alloc_device(const char *name, int priv_size);
void free_device(struct device *);
struct group *create_group(int dev, int grp, const char *name, int (*update)(struct group *, struct vbm_frame *));
int destroy_group(struct group *, int dev);
struct module *get_module(int dev, int grp);
int get_module_location(struct module *, int *dev, int *grp);
int get_module_subject(struct module *, int *dev, int *grp, int *place);
struct module *module_ref(int dev, int grp);
void module_unref(struct module *);
void clear_all_modules(void);
struct module *AllocModule(const char *name, int extra);
void FreeModule(struct module *);
void BindObserverToSubject(struct module *src, struct module *dst, struct vbm_frame **output);
void UnBindObserverFromSubject(struct module *src, struct module *dst);
int flush_module_tree_sync(struct module *);

struct sys_func { char name[0x20]; int (*init)(void); int (*exit)(void); int r28[2]; };
SIZE(struct sys_func, 0x30);
uint64_t system_gettime(int clock);	/* us; 0 raw, 1 process, 2 thread */
int get_cpu_id(void);

/* ---------------------------------------------------------------- physical memory */
#if HAVE_ALLOC_OWNER
#define ALLOC_VADDR 0x80
#else
#define ALLOC_VADDR 0x60
#endif
struct imp_alloc {			/* IMPAlloc */
	char name[0x60];		/* 00 set by the caller too */
#if HAVE_ALLOC_OWNER
	char tag[0x20];			/* 60 name given to IMP_Alloc() */
#endif
	uint32_t vaddr, paddr, size;
	int ref;
	int extra;
};
SIZE(struct imp_alloc, ALLOC_VADDR + 0x14); AT(struct imp_alloc, vaddr, ALLOC_VADDR);
int IMP_Alloc(struct imp_alloc *, int size, const char *name);	/* rounds up, see ALLOC_UNIT */
int IMP_PoolAlloc(int pool, struct imp_alloc *, int size, const char *name);
int IMP_Free(struct imp_alloc *, uint32_t vaddr);
uint32_t IMP_Virt_to_Phys(uint32_t);
uint32_t IMP_Phys_to_Virt(uint32_t);
int IMP_FlushCache(uint32_t vaddr, int size, int dir);
#define RMEM_FLUSH 0xc00c7200u		/* ioctl of /dev/rmem */
struct rmem_flush { uint32_t vaddr, size, dir; };	/* 1 to the device, 2 from it, 3 both */

/* ---------------------------------------------------------------- frames */
struct vbm_frame {			/* the part all chips have; frame.h has the rest */
	int index, pool;		/* 00 */
	int width, height;		/* 08 */
	uint32_t fourcc;		/* 10 */
	uint32_t size, paddr, vaddr;	/* 14 18 1c */
};
struct vbm_format { int r0, width, height; uint32_t fourcc; int r10, r14; uint32_t sizeimage; uint8_t r1c[0xb0]; int nr; };
SIZE(struct vbm_format, 0xd0);
struct vbm_ops { int (*get)(struct vbm_frame *, void *priv); int (*release)(struct vbm_frame *, void *priv); };
struct vbm_pool {
	int id;				/* 000 = frame source channel */
	void *priv;			/* 004 for the two functions */
	struct vbm_format fmt;		/* 008 */
	struct imp_alloc mem;		/* 0d8 */
	uint32_t vaddr, paddr;
	struct vbm_ops ops;
	int mempool;			/* -1: none */
	struct vbm_frame frame[];
};
AT(struct vbm_pool, mem, 0xd8); AT(struct vbm_pool, ops, 0xd8 + ALLOC_VADDR + 0x1c); AT(struct vbm_pool, frame, 0x100 + ALLOC_VADDR);

struct vbm_volume { struct vbm_frame *frame; uint32_t vaddr, paddr; int ref; pthread_mutex_t lock; };	/* reference count of a frame */
SIZE(struct vbm_volume, 0x28);
enum { NR_POOLS = 6, NR_VOLUMES = 30 };
extern struct vbm_volume g_framevolumes[NR_VOLUMES];

struct vbm_pool **VBMGetInstance(void);
int VBMCreatePool(int id, struct vbm_format *, struct vbm_ops *, void *priv);
int VBMDestroyPool(int id);
int VBMFillPool(int id);
int VBMFlushFrame(int id);
int VBMGetFrame(int id, struct vbm_frame **);
int VBMReleaseFrame(struct vbm_frame *);
int VBMLockFrame(struct vbm_frame *);
int VBMUnLockFrame(struct vbm_frame *);
#endif
