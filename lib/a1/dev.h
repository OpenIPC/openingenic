/* SPDX-License-Identifier: MIT */
#ifndef A1_DEV_H
#define A1_DEV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VC_REGS		437

/* What the library needs of the kernel; test/mock.c replaces this one */
int dev_heap_alloc(size_t size);
#define DEV_READ		(1 << 0)
#define DEV_WRITE		(1 << 1)

/* around CPU access; the kernel wants to know what kind */
void dev_sync(int fd, bool start, unsigned int access);

int dev_vc_open(void);
/* swreg0 */
int dev_vc_id(int vc, uint32_t *id);
int dev_vc_map(int vc, int fd, uint32_t *addr, uint32_t *size);
void dev_vc_unmap(int vc, uint32_t addr);
/* swreg1 as the core left it, or a negative errno */
int dev_vc_run(int vc, uint32_t regs[VC_REGS]);

#endif
