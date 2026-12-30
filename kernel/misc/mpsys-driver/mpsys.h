/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Interface of /dev/mpsys_utils and /dev/mpsys_data, as libimp and the NNA
 * libraries of the T40 and T41 use it.
 */
#ifndef __MPSYS_H__
#define __MPSYS_H__

#include <linux/ioctl.h>
#include <linux/types.h>

/* /dev/mpsys_utils: the memory of the nmem= boot argument, and the NNA lock */
struct mpsys_nmem {
	__s32 size;
	/* physical address, 0 if there is no room; also the ioctl's result */
	__u32 addr;
};

/* the vendor encodes a size of 4 in all numbers, whatever the argument is */
#define MPSYS_NMEM_ALLOC	_IOWR('c', 7, __u32)
#define MPSYS_NNA_LOCK		_IOWR('c', 8, __u32)
#define MPSYS_NNA_UNLOCK	_IOWR('c', 9, __u32)
#define MPSYS_NMEM_FREE		_IOWR('c', 10, __u32)

/*
 * /dev/mpsys_data: one process gives messages (libimp: video frames) to
 * others and is told when they are done with them.
 */
struct mpsys_msg {
	/* the channel a consumer listens to */
	__s32 id;
	/* user pointer to the message, and its size */
	__u32 data;
	__s32 size;
	/* tgid of the producer: set by GET, checked by RELEASE */
	__s32 producer;
};

#define MPSYS_SET_PRODUCER	_IOWR('D', 1, __u32)
#define MPSYS_SET_CONSUMER	_IOWR('D', 2, __u32)
#define MPSYS_GET_DATA		_IOWR('D', 3, __u32)
/* returns how many consumers got the message */
#define MPSYS_PUSH_DATA		_IOWR('D', 4, __u32)
#define MPSYS_RELEASE_DATA	_IOWR('D', 5, __u32)
#define MPSYS_WAIT_RELEASE	_IOWR('D', 6, __u32)

#ifdef __KERNEL__
int mpsys_utils_init(void);
void mpsys_utils_exit(void);
int mpsys_data_init(void);
void mpsys_data_exit(void);
#endif

#endif
