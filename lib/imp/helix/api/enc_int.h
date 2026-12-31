/*
 * What the encoder of T23, T21, T30, T20 and T10 needs from the rest of the library.  Not imp_int.h, because that brings the
 * T31's public structures, which have the same names and other contents.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_INT_H
#define ENC_INT_H
#if !defined CHIP_T10 && !defined CHIP_T20 && !defined CHIP_T21 && !defined CHIP_T23 && !defined CHIP_T30
#error "no CHIP_xxx given"
#endif
#include <pthread.h>
#include <semaphore.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "imp_encoder_t23.h"

#define AT(type, field, off) _Static_assert(sizeof(void *) != 4 || offsetof(type, field) == (off), #type "." #field)
#define SIZE(type, n) _Static_assert(sizeof(void *) != 4 || sizeof(type) == (n), #type)

int IMP_Log_Get_Option(void);
void imp_log_fun(int level, int option, int type, const char *tag, const char *file, int line, const char *func, const char *fmt, ...);
#define LOG_AT(level, func, line, ...) imp_log_fun(level, IMP_Log_Get_Option(), 2, TAG, __FILE__, line, func, __VA_ARGS__)
#define IMP_LOG(level, ...) LOG_AT(level, __func__, __LINE__, __VA_ARGS__)
#define LOGD(tag, ...) IMP_LOG(3, __VA_ARGS__)
#define LOGI(tag, ...) IMP_LOG(4, __VA_ARGS__)
#define LOGW(tag, ...) IMP_LOG(5, __VA_ARGS__)
#define LOGE(tag, ...) IMP_LOG(6, __VA_ARGS__)

enum { NR_GROUPS = 6, DEV_ID_ENC = 1, QUEUE_LEN = 16 };
struct module;
struct frame;
struct device {
	char name[0x20];
	int id, nr_groups;
	struct group *group[NR_GROUPS];
	char priv[];
};
AT(struct device, group, 0x28); AT(struct device, priv, 0x40);
struct group {
	struct device *device;
	struct module *module;
	int id, nr_outputs;
	struct frame *output[3];
	int (*update)(struct group *, struct frame *);
};
SIZE(struct group, 0x20);
struct device *alloc_device(const char *name, int priv_size);
void free_device(struct device *);
struct group *create_group(int dev, int grp, const char *name, int (*update)(struct group *, struct frame *));
int destroy_group(struct group *, int dev);

#ifdef T10_T20
struct imp_alloc { char name[0x40], tag[0x20]; uint32_t vaddr, paddr, size; int ref, extra; };
SIZE(struct imp_alloc, 0x74); AT(struct imp_alloc, vaddr, 0x60);
#else
struct imp_alloc { char name[0x60], tag[0x20]; uint32_t vaddr, paddr, size; int ref, extra; };
SIZE(struct imp_alloc, 0x94); AT(struct imp_alloc, vaddr, 0x80);
#endif
int IMP_Alloc(struct imp_alloc *, int size, const char *name);
int IMP_Free(struct imp_alloc *, uint32_t vaddr);
uint32_t IMP_Virt_to_Phys(uint32_t vaddr);
uint32_t IMP_Phys_to_Virt(uint32_t paddr);

/* a frame of the frame source; the first part is IMPFrameInfo */
struct frame {
	int index, pool, width, height;
	uint32_t fourcc, size, paddr, vaddr;
#ifdef CHIP_T21
	int64_t timestamp __attribute__((aligned(4), packed));	/* 20 */
	uint32_t fps_num, fps_den;	/* 28 */
	int ncu_valid, zone_valid;	/* 30 */
	uint32_t ncu[7];		/* 38 */
	uint8_t zone[0x384];		/* 54 */
	int r3d8[2];
#elif defined CHIP_T30
	int64_t timestamp __attribute__((aligned(4), packed));	/* 20 */
	uint32_t fps_num, fps_den;	/* 28 */
	uint32_t ncu[7];		/* 30 the size of the picture and the statistics */
	int r4c[2];
#elif defined T10_T20
	int64_t timestamp __attribute__((aligned(4), packed));	/* 20 */
	uint32_t fps_num, fps_den;	/* 28 */
#else
	uint32_t direct_paddr, r24;	/* 20 */
	int64_t timestamp __attribute__((aligned(4), packed));	/* 28 */
	uint32_t fps_num, fps_den;	/* 30 */
	int ncu_valid, zone_valid;	/* 38 */
	uint32_t ncu[7];		/* 40 */
	uint8_t zone[0x384];		/* 5c */
	int r3e0[2];
	uint32_t max_line, max_ahead;	/* 3e8 direct: up to where the ISP's writer may be */
	uint8_t type, sensor, r3f2[2];	/* 3f0 FRAME_DIRECT: no memory, straight from the ISP */
#endif
};
#ifdef CHIP_T21
SIZE(struct frame, 0x3e0); AT(struct frame, fps_num, 0x28); AT(struct frame, zone, 0x54);
#elif defined CHIP_T30
SIZE(struct frame, 0x54); AT(struct frame, fps_num, 0x28); AT(struct frame, ncu, 0x30);
#elif defined T10_T20
SIZE(struct frame, 0x30); AT(struct frame, fps_num, 0x28);
#else
SIZE(struct frame, 0x3f4); AT(struct frame, fps_num, 0x30); AT(struct frame, zone, 0x5c); AT(struct frame, max_line, 0x3e8);
#endif
#ifdef CHIP_T30
extern int g_frame_get_sta_flag;	/* the frame source fills in the statistics */
#endif
int VBMLockFrameByVaddr(uint32_t);
int VBMUnlockFrameByVaddr(uint32_t);

int get_cpu_id(void);
int read_reg_32(uint32_t addr, uint32_t *value);
uint64_t system_gettime(int clock);
int get_sensor_resolution(unsigned *width, unsigned *height);
#ifdef T10_T20
#define c_reduce_fraction h264e_reduce_fraction	/* there only under this name */
int write_reg_32(uint32_t addr, uint32_t value);
int IMP_ISP_Tuning_SetSharpness_internal(uint8_t value, int own);
#endif
void c_reduce_fraction(uint32_t *num, uint32_t *den);
typedef void resize_fn(const uint8_t *src, uint8_t *dst, int w, int h, int dw, int dh, int crop, int offset, int cw, int ch, int threads, uint16_t *tmp);
resize_fn c_resize_c;
#ifndef CHIP_T23
resize_fn c_resize_simd __attribute__((weak));	/* not in every version of the library */
int is_has_simd128(void);
/* once in each thread before the first MXU2 instruction; the library's own scaler and filter leave it to the caller */
static inline void mxu_unlock(void)
{
#ifdef __mips__
	__asm__ volatile(".word 0x7000600c, 0x7000184c, 0x7000008c, 0x700048cc");
#endif
}
#endif
#endif
