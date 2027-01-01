/* SPDX-License-Identifier: MIT */
/* The video unit behind /dev/soc_vpu: one channel per encoder, one stream buffer for all. */
#ifndef VPU_H
#define VPU_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "h264e.h"

typedef void enc_log_fn(const char *name, int level, const char *fmt, va_list);
enum { LOG_ERROR, LOG_WARNING, LOG_INFO };
/* to stderr, for callers that set nothing else */
void enc_log_default(const char *name, int level, const char *fmt, va_list);

/* struct channel_node of the driver */
struct vpu_node {
	uint32_t clist, vlist;		/* the kernel's; go back as they came */
	uint32_t wait;			/* ms */
	uint32_t channel;
	uint32_t unit;
	uint32_t codec;
	uint32_t phase;
	uint32_t status;
	uint32_t length;		/* of the stream */
	uint32_t list;			/* physical */
	uint32_t thread;
	uint32_t cost;
	uint32_t n_flag, n_addr;
#ifdef CHIP_T23
	uint32_t frame_type;		/* 3: straight from the ISP */
#endif
};

/* T23: a picture straight from the ISP comes with its physical address, above all virtual ones. */
static inline int vpu_direct(uint32_t plane)
{
#ifdef CHIP_T23
	return (int32_t)plane < 0;
#else
	(void)plane;
	return 0;
#endif
}

enum vpu_codec { VPU_H264 = 0, VPU_JPEG = 0x10000, VPU_H265 = 0x10 };	/* H.265: T30 */

struct vpu {
	int fd;
	struct vpu_node node;
};

struct vpu_reg { uint32_t addr, value; };

int vpu_open(struct vpu *, enum vpu_codec);
void vpu_close(struct vpu *);
/*
 * Runs the list at the physical address.  0: the stream buffer is ours until
 * vpu_done(); -1: it is not.
 */
int vpu_run(struct vpu *, uint32_t list, int direct);
void vpu_done(void);
/* Values of registers after a run; what cannot be read keeps its old value.  -1: not all were read. */
#ifdef CHIP_T30
int vpu_write(struct vpu *, uint32_t addr, uint32_t value);
#endif
int vpu_read(struct vpu *, struct vpu_reg *, unsigned n);

uint32_t vpu_stream_phys(void);
const uint8_t *vpu_stream(void);
/* of n bytes that the unit reports, as many as the buffer can hold */
size_t vpu_stream_length(size_t n);

#endif /* VPU_H */
