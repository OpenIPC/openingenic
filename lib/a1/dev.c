// SPDX-License-Identifier: MIT
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "dev.h"
#include "../../kernel/vdec/a1/hantrodec.h"

struct heap_alloc {
	uint64_t len;
	uint32_t fd;
	uint32_t fd_flags;
	uint64_t heap_flags;
};

struct buf_sync {
	uint64_t flags;
};

#define HEAP_ALLOC		_IOWR('H', 0x0, struct heap_alloc)
#define BUF_SYNC		_IOW('b', 0, struct buf_sync)
#define BUF_SYNC_READ		(1 << 0)
#define BUF_SYNC_WRITE		(2 << 0)
#define BUF_SYNC_END		(1 << 2)

#define HEAP_DIR		"/dev/dma_heap"

static int xioctl(int fd, unsigned long request, void *arg)
{
	int ret;

	do
		ret = ioctl(fd, request, arg);
	while (ret < 0 && errno == EINTR);

	return ret < 0 ? -errno : ret;
}

static int heap_open(void)
{
	static const char * const names[] = { "default_cma_region", "reserved",
					      "linux,cma" };
	char path[64];
	unsigned int i;
	int fd;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		snprintf(path, sizeof(path), HEAP_DIR "/%s", names[i]);
		fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd >= 0)
			return fd;
	}

	return -errno;
}

int dev_heap_alloc(size_t size)
{
	struct heap_alloc req = {
		.len = size, .fd_flags = O_RDWR | O_CLOEXEC,
	};
	int heap = heap_open(), ret;

	if (heap < 0)
		return heap;
	ret = xioctl(heap, HEAP_ALLOC, &req);
	close(heap);

	return ret < 0 ? ret : (int)req.fd;
}

void dev_sync(int fd, bool start, unsigned int access)
{
	struct buf_sync sync = {
		.flags = (access & DEV_READ ? BUF_SYNC_READ : 0) |
			 (access & DEV_WRITE ? BUF_SYNC_WRITE : 0) |
			 (start ? 0 : BUF_SYNC_END),
	};

	xioctl(fd, BUF_SYNC, &sync);
}

int dev_vc_open(void)
{
	int fd = open("/dev/hantrodec", O_RDWR | O_CLOEXEC);

	return fd < 0 ? -errno : fd;
}

int dev_vc_id(int vc, uint32_t *id)
{
	struct core_param param = { 0 };
	int ret = xioctl(vc, HANTRODEC_IOX_ASIC_ID, &param);

	if (ret < 0)
		return ret;
	*id = param.asic_id;

	return 0;
}

int dev_vc_map(int vc, int fd, uint32_t *addr, uint32_t *size)
{
	struct hantrodec_dmabuf req = { .fd = fd };
	int ret = xioctl(vc, HANTRODEC_IOCX_DMABUF_MAP, &req);

	if (ret < 0)
		return ret;
	*addr = req.addr;
	*size = req.size;

	return 0;
}

void dev_vc_unmap(int vc, uint32_t addr)
{
	struct hantrodec_dmabuf req = { .addr = addr };

	xioctl(vc, HANTRODEC_IOCT_DMABUF_UNMAP, &req);
}

int dev_vc_run(int vc, uint32_t regs[VC_REGS])
{
	uint32_t status[2] = { 0 };
	struct core_desc push = { .regs = regs, .size = VC_REGS * 4 };
	struct core_desc wait = { .regs = status, .size = sizeof(status) };
	int ret;

	ret = xioctl(vc, HANTRODEC_IOCH_DEC_RESERVE, NULL);
	if (ret < 0)
		return ret;
	ret = xioctl(vc, HANTRODEC_IOCS_DEC_PUSH_REG, &push);
	if (ret >= 0)
		ret = xioctl(vc, HANTRODEC_IOCX_DEC_WAIT, &wait);
	xioctl(vc, HANTRODEC_IOCT_DEC_RELEASE, NULL);

	return ret < 0 ? ret : (int)(status[1] & 0x7fffffff);
}
