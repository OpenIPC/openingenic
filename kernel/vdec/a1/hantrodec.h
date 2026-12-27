/* SPDX-License-Identifier: (GPL-2.0-or-later WITH Linux-syscall-note) OR MIT */
/* The ioctls of VeriSilicon's hantrodec, as far as the A1's driver has them */
#ifndef _UAPI_HANTRODEC_H
#define _UAPI_HANTRODEC_H

#include <linux/ioctl.h>
#include <linux/types.h>

struct core_desc {
	__u32 id;
	__u32 type;
	__u32 *regs;
	__u32 size;
	__u32 reg_id;
};

struct regsize_desc {
	__u32 slice;
	__u32 id;
	__u32 type;
	__u32 size;
};

struct core_param {
	__u32 slice;
	__u32 id;
	__u32 type;
	__u32 size;
	__u32 asic_id;
};

/* a dma-buf the decoder may use: its bus address, until unmapped or closed */
struct hantrodec_dmabuf {
	__s32 fd;
	__u32 addr;
	__u32 size;
};

#define HANTRODEC_IOC_MAGIC		'k'
#define HANTRODEC_IOCGHWIOSIZE		_IOR(HANTRODEC_IOC_MAGIC, 4, struct regsize_desc *)
#define HANTRODEC_IOC_MC_CORES		_IOR(HANTRODEC_IOC_MAGIC, 8, unsigned int *)
#define HANTRODEC_IOCS_DEC_PUSH_REG	_IOW(HANTRODEC_IOC_MAGIC, 9, struct core_desc *)
#define HANTRODEC_IOCH_DEC_RESERVE	_IO(HANTRODEC_IOC_MAGIC, 11)
#define HANTRODEC_IOCT_DEC_RELEASE	_IO(HANTRODEC_IOC_MAGIC, 12)
#define HANTRODEC_IOCX_DEC_WAIT		_IOWR(HANTRODEC_IOC_MAGIC, 15, struct core_desc *)
#define HANTRODEC_IOX_ASIC_ID		_IOWR(HANTRODEC_IOC_MAGIC, 20, struct core_param *)
#define HANTRODEC_IOX_ASIC_BUILD_ID	_IOWR(HANTRODEC_IOC_MAGIC, 24, __u32 *)

#define HANTRODEC_IOCX_DMABUF_MAP	_IOWR(HANTRODEC_IOC_MAGIC, 64, struct hantrodec_dmabuf)
#define HANTRODEC_IOCT_DMABUF_UNMAP	_IOW(HANTRODEC_IOC_MAGIC, 65, struct hantrodec_dmabuf)

#endif
