/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <semaphore.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "helix_regs.h"
#include "vpu.h"
#if defined CHIP_T10 || defined CHIP_T20
struct imp_alloc {			/* theirs has a shorter name than that of imp_int.h */
	char name[0x40];
	char tag[0x20];
	uint32_t vaddr, paddr, size;
};
#else
#include "imp_int.h"
#endif

#define VPU_REQUEST	_IOWR('c', 0, struct vpu_node)
#define VPU_RELEASE	_IOWR('c', 1, struct vpu_node)
#define VPU_RUN		_IOWR('c', 2, struct vpu_node)
/* The driver made this number with the node, too, but wants struct reg_access. */
#define VPU_REG		_IOWR('c', 7, struct vpu_node)

#define VPU_REGS	HELIX_BASE
#if defined CHIP_T10 || defined CHIP_T20
#define UNIT_ANY_HELIX	-1
#define OPEN_H264	O_CLOEXEC
#define READ_NAME	"hwicodec_pf_h264e_t20_set_priv"
#else
#define UNIT_ANY_HELIX	0x2000001
#define OPEN_H264	0
#ifdef CHIP_T30
#define READ_NAME	(v->node.codec == VPU_H265 ? "hwicodec_pf_h265e_t30_set_priv" : "hwicodec_pf_h264e_t30_set_priv")
#define UNIT_H265	0x4000001
#else
#define READ_NAME	"hwicodec_pf_h264e_t21_set_priv"
#endif
#endif
#define PHASE_RELEASE	2

_Static_assert(sizeof(struct vpu_node) == (sizeof(((struct vpu_node *)0)->clist) * (offsetof(struct vpu_node, n_addr) / 4 + 1)
#ifdef CHIP_T23
	+ 4
#endif
	), "struct channel_node");

struct reg_access { uint32_t phys, value, write; };

void enc_log_default(const char *name, int level, const char *fmt, va_list ap)
{
	static const char *const text[] = { "error", "warning", "info", "debug" };

	fprintf(stderr, "%s[%s]: ", name, level >= 0 && level < 4 ? text[level] : "unknown");
	vfprintf(stderr, fmt, ap);
}

static void __attribute__((format(printf, 2, 3))) vlog(int level, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	enc_log_default("hwicodec", level, fmt, ap);
	va_end(ap);
}

int vpu_open(struct vpu *v, enum vpu_codec codec)
{
	v->fd = open("/dev/soc_vpu", O_RDWR | O_DSYNC | (codec == VPU_JPEG ? O_CLOEXEC : OPEN_H264));
	if (v->fd < 0) {
		vlog(LOG_ERROR, "open %s failed\n", "/dev/soc_vpu");
		return -1;
	}
	memset(&v->node, 0, sizeof v->node);
	v->node.wait = 20000;
	v->node.codec = codec;
	v->node.thread = -1;
	if (ioctl(v->fd, VPU_REQUEST, &v->node) < 0) {
		vlog(LOG_ERROR, "request channel failed\n");
		close(v->fd);
		v->fd = -1;
		return -1;
	}
	return 0;
}

void vpu_close(struct vpu *v)
{
	if (v->fd < 0)
		return;
	v->node.phase = PHASE_RELEASE;
	ioctl(v->fd, VPU_RELEASE, &v->node);
	close(v->fd);
	v->fd = -1;
}

int vpu_run(struct vpu *v, uint32_t list, int direct)
{
#ifdef CHIP_T23
	/* The original sets none for JPEG on T23. */
	if (v->node.codec == VPU_H264)
#endif
		v->node.unit = UNIT_ANY_HELIX;
#ifdef CHIP_T30
	if (v->node.codec == VPU_H265)
		v->node.unit = UNIT_H265;
#endif
	v->node.list = list;
#ifdef CHIP_T23
	v->node.frame_type = direct ? 3 : 0;
#else
	(void)direct;
#endif
	while (sem_wait(&bsbufsem) < 0 && errno == EINTR)
		;
	if (ioctl(v->fd, VPU_RUN, &v->node) < 0) {
		vlog(LOG_ERROR, "vpu channel run failed\n");
		/* The original keeps the buffer here, and every encoder waits for ever. */
		sem_post(&bsbufsem);
		return -1;
	}
	return 0;
}

void vpu_done(void)
{
	sem_post(&bsbufsem);
}

#ifdef CHIP_T30
int vpu_write(struct vpu *v, uint32_t addr, uint32_t value)
{
	struct reg_access a = { .phys = VPU_REGS + addr, .value = value, .write = 1 };

	if (!ioctl(v->fd, VPU_REG, &a))
		return 0;
	vlog(LOG_WARNING, "%s:write %x failed\n", "read_ref_mad_bu", a.phys);
	return -1;
}
#endif

int vpu_read(struct vpu *v, struct vpu_reg *r, unsigned n)
{
	for (; n--; r++) {
		struct reg_access a = { .phys = VPU_REGS + r->addr };

		if (ioctl(v->fd, VPU_REG, &a)) {
			vlog(LOG_WARNING, "%s:read %x failed\n", READ_NAME, a.phys);
			return -1;
		}
		r->value = a.value;
	}
	return 0;
}

uint32_t vpu_stream_phys(void)
{
	return alloc_vpu_bs.paddr;
}

const uint8_t *vpu_stream(void)
{
	return (const uint8_t *)(uintptr_t)alloc_vpu_bs.vaddr;
}

size_t vpu_stream_length(size_t n)
{
	return n < alloc_vpu_bs.size ? n : alloc_vpu_bs.size;
}
