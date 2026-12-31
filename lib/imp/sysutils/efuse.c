/* SPDX-License-Identifier: MIT */
/*
 * The chip's number from the eFuse registers, for T10, T20 and T30 with a
 * kernel that has no /proc/jz/efuse.
 */
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "../common/map.h"
#include "sysutils.h"

#define EFUSE_BASE	0x13540000

/*
 * Three words of ID, as the driver's file has them, and one that it does not
 * show. On the one T20 looked at the three were 0 and the fourth was not. That
 * the fourth is another one on every chip is not proven.
 */
int read_efuse_id(unsigned int id[4])
{
	static const unsigned short offset[4] = { 0x200, 0x204, 0x208, 0x23c };
	unsigned int page = getpagesize();
	char *map;
	int fd;
	int i;

	fd = open("/dev/mem", O_RDONLY | O_DSYNC);	/* not cached */
	if (fd < 0)
		return -1;
	map = map_file(page, PROT_READ, MAP_SHARED, fd, EFUSE_BASE);
	close(fd);
	if (map == MAP_FAILED)
		return -1;

	/* Low byte first, as the other chips print them. */
	for (i = 0; i < 4; i++)
		id[i] = __builtin_bswap32(*(volatile unsigned int *)(map + offset[i]));
	munmap(map, page);
	return id[0] | id[1] | id[2] | id[3] ? 0 : -1;
}
