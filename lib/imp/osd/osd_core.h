/* SPDX-License-Identifier: MIT
 * In place of common/imp_int.h, which describes T31 only: what the OSD and IVS use of the rest of
 * libimp, with the layouts of the other chips. */
#ifndef OSD_CORE_H
#define OSD_CORE_H
#include <pthread.h>
#include <semaphore.h>
#include <stddef.h>
#include <stdint.h>

#define AT(type, field, off) _Static_assert(sizeof(void *) != 4 || offsetof(type, field) == (off), #type "." #field)
#define SIZE(type, n) _Static_assert(sizeof(void *) != 4 || sizeof(type) == (n), #type)

int IMP_Log_Get_Option(void);
void imp_log_fun(int level, int option, int type, const char *tag, const char *file, int line, const char *func, const char *fmt, ...);
#define OSD_LOG(level, tag, ...) imp_log_fun(level, IMP_Log_Get_Option(), 2, tag, __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOGD(tag, ...) OSD_LOG(3, tag, __VA_ARGS__)
#define LOGI(tag, ...) OSD_LOG(4, tag, __VA_ARGS__)
#define LOGW(tag, ...) OSD_LOG(5, tag, __VA_ARGS__)
#define LOGE(tag, ...) OSD_LOG(6, tag, __VA_ARGS__)

enum { NR_RGN = 512, NR_OSD_GRP = 4 };
enum { NR_GROUPS = 6, NR_OBSERVERS = 5, NR_OUTPUTS = 3 };
struct module;
struct group;
struct device {
	char name[0x20];
	int id, nr_groups;
	struct group *group[NR_GROUPS];
	char priv[];			/* 40 */
};
AT(struct device, priv, 0x40);

struct vbm_frame {			/* begins as IMPFrameInfo */
	int index, pool;
	int width, height;
	uint32_t fourcc, size, paddr, vaddr;
#if defined CHIP_T23 || defined CHIP_T41
	uint32_t direct_paddr;
#endif
#if defined CHIP_T40 || defined CHIP_T41
	void *pool_ptr;
#endif
	int64_t timestamp;		/* 28 us; 20 on T30 and older */
#if defined CHIP_T40 || defined CHIP_T41
	uint8_t r30[0x34];
	uint8_t type;			/* 64 */
	uint32_t cpu_reg;		/* 68 register with the line the ISP writes */
#endif
#ifdef CHIP_T41
	uint8_t r6c[0x3c];
	int own_align;			/* a8 the two below count */
	int width_align, height_align;
#endif
};
#ifdef CHIP_T41
AT(struct vbm_frame, own_align, 0xa8);
#endif
#if defined CHIP_T40 || defined CHIP_T41
AT(struct vbm_frame, type, 0x64); AT(struct vbm_frame, cpu_reg, 0x68);
#endif
#if !OLD_API
AT(struct vbm_frame, timestamp, 0x28);
#else
AT(struct vbm_frame, timestamp, 0x20);
#endif

struct group {
	struct device *device;
	struct module *module;
	int id, nr_outputs;
	struct vbm_frame *output[NR_OUTPUTS];
	int (*update)(struct group *, struct vbm_frame *);
};
SIZE(struct group, 0x20);

struct module {
	char name[0x10];
	struct module *subject;
	struct { struct module *module; struct vbm_frame **frame; } observer[NR_OBSERVERS];
	int nr_observers;		/* 3c */
	int (*add_observer)(struct module *, struct module *, struct vbm_frame **);
	int (*remove_observer)(struct module *, struct module *);
	int (*notify_observers)(struct module *);
	int (*put)(struct module *, struct vbm_frame **);
	int (*process)(struct group *, struct vbm_frame *);	/* 50 */
	void (*done)(struct group *, struct vbm_frame *);	/* 54 optional */
#if defined CHIP_T40 || defined CHIP_T41
	char priv[0x128 - 0x58];
#else
	char priv[0x124 - 0x58];
#endif
	struct group group[];
};
AT(struct module, nr_observers, 0x3c); AT(struct module, process, 0x50); AT(struct module, done, 0x54);
#if defined CHIP_T40 || defined CHIP_T41
AT(struct module, group, 0x128);
#else
AT(struct module, group, 0x124);
#endif

struct imp_alloc {
#if MAY_BE_T10
	char name[0x40], tag[0x20];
#else
	char name[0x60], tag[0x20];
#endif
	uint32_t vaddr, paddr, size;	/* 80; 60 on T10 and T20 */
	int ref, extra;
};
SIZE(struct imp_alloc, MAY_BE_T10 ? 0x74 : 0x94); AT(struct imp_alloc, vaddr, MAY_BE_T10 ? 0x60 : 0x80);

struct device *alloc_device(const char *name, int priv_size);
void free_device(struct device *);
struct group *create_group(int dev, int grp, const char *name, int (*update)(struct group *, struct vbm_frame *));
int destroy_group(struct group *, int dev);
struct module *get_module(int dev, int grp);
int IMP_Alloc(struct imp_alloc *, int size, const char *name);
int IMP_Free(struct imp_alloc *, uint32_t vaddr);
int VBMLockFrame(struct vbm_frame *);
int VBMUnLockFrame(struct vbm_frame *);
#endif
