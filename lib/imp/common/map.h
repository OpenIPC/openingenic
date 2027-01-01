/* SPDX-License-Identifier: MIT */
#ifndef MAP_H
#define MAP_H

#include <sys/syscall.h>
#include <unistd.h>

/*
 * mmap() without the C library. A static or differently built C library
 * or a program may bring its own mmap(), with a 32-bit offset. It also
 * takes the calls from here, where the offset has 64 bits, and maps something
 * else. offset is a multiple of the page size. Returns MAP_FAILED on error.
 */
static inline void *map_file(size_t len, int prot, int flags, int fd,
			     unsigned long offset)
{
	return (void *)syscall(SYS_mmap2, NULL, len, prot, flags, fd,
			       offset >> 12);
}

#endif /* MAP_H */
