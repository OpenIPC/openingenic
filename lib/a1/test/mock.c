// SPDX-License-Identifier: MIT
/*
 * dev.c for the build host: memory from memfd, and a decoder that does not
 * decode but checks that every address it is given lies in a live buffer that
 * is large enough.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "dev.h"
#include "frame.h"

#define MAPS	256

static struct map {
	uint32_t addr, size;
	int vc, fd;
} maps[MAPS];
static uint32_t next_addr = 0x10000000;
/* fail this often, in 1/1000, to test the ways out */
int mock_fail;
unsigned long mock_runs;
uint32_t mock_id = 0x80010000;
/* every run's registers and tables go there */
FILE *mock_dump;

static bool mock_failure(void)
{
	return mock_fail && rand() % 1000 < mock_fail;
}

int dev_heap_alloc(size_t size)
{
	int fd;

	if (mock_failure())
		return -ENOMEM;
	fd = memfd_create("a1", MFD_CLOEXEC);
	if (fd >= 0 && ftruncate(fd, size))
		abort();

	return fd;
}

void dev_sync(int fd, bool start, unsigned int access)
{
	(void)start;
	(void)access;
	if (fcntl(fd, F_GETFD) < 0)
		abort();
}

int dev_vc_open(void)
{
	return open("/dev/null", O_RDWR | O_CLOEXEC);
}

int dev_vc_map(int vc, int fd, uint32_t *addr, uint32_t *size)
{
	struct stat st;
	unsigned int i;

	if (mock_failure())
		return -EINVAL;
	if (fstat(fd, &st))
		abort();
	for (i = 0; i < MAPS && maps[i].size; i++)
		;
	if (i == MAPS)
		abort();
	if (next_addr > 0xc0000000)
		next_addr = 0x10000000;
	maps[i] = (struct map) { next_addr, st.st_size, vc, dup(fd) };
	next_addr += ALIGN(st.st_size, 4096) + 4096;
	*addr = maps[i].addr;
	*size = maps[i].size;

	return 0;
}

void dev_vc_unmap(int vc, uint32_t addr)
{
	unsigned int i;

	for (i = 0; i < MAPS; i++) {
		if (maps[i].size && maps[i].vc == vc && maps[i].addr == addr) {
			maps[i].size = 0;
			close(maps[i].fd);
			return;
		}
	}
	fprintf(stderr, "unmapping %#x, which is not mapped\n", addr);
	abort();
}

static void check(int vc, const char *what, uint32_t addr, uint64_t size)
{
	unsigned int i;

	for (i = 0; i < MAPS; i++)
		if (maps[i].size && maps[i].vc == vc && addr >= maps[i].addr &&
		    addr + size <= (uint64_t)maps[i].addr + maps[i].size)
			return;
	fprintf(stderr, "%s: %#x + %#llx is not in a buffer\n", what, addr,
		(unsigned long long)size);
	abort();
}

int dev_vc_id(int vc, uint32_t *id)
{
	(void)vc;
	*id = mock_id;

	return 0;
}

static const uint8_t *map_of(int vc, uint32_t addr, uint32_t *size)
{
	unsigned int i;

	for (i = 0; i < MAPS; i++) {
		if (maps[i].size && maps[i].vc == vc && addr >= maps[i].addr &&
		    addr < maps[i].addr + maps[i].size) {
			*size = maps[i].size;
			return mmap(NULL, *size, PROT_READ, MAP_SHARED,
				    maps[i].fd, 0);
		}
	}
	abort();
}

/* one line of registers, then one of the tables, in hexadecimal words */
static void dump(int vc, const uint32_t r[VC_REGS], uint32_t tables)
{
	uint32_t size, i;
	const uint8_t *p = map_of(vc, tables, &size);

	fprintf(mock_dump, "regs");
	for (i = 0; i < VC_REGS; i++)
		fprintf(mock_dump, " %x", r[i]);
	fprintf(mock_dump, "\ntables ");
	for (i = 0; i < 4096; i++)
		fprintf(mock_dump, "%02x", p[i]);
	fprintf(mock_dump, "\n");
	munmap((void *)p, size);
}

int dev_vc_run(int vc, uint32_t r[VC_REGS])
{
	bool h265 = r[3] >> 27 == 12;
	uint32_t unit = h265 ? 1 << (r[12] >> 13 & 7) : 8;
	uint32_t w = (r[4] >> 19) * unit, h = (r[4] >> 6 & 0x1fff) * unit;
	uint32_t luma, mv, table = 0, cols, edge;
	uint32_t in_w = r[331] >> 16, in_h = r[331] & 0xffff;
	uint32_t stride = r[329] >> 16;
	unsigned int i;

	mock_runs++;
	/* output as the core makes it: the width may be cut off, not the height */
	in_w *= 2;
	in_h *= 2;
	if (!w || !h || !in_w || in_w > w || in_h != h ||
	    r[332] != (in_w << 16 | in_h) || stride < in_w ||
	    (r[329] & 0xffff) != stride) {
		fprintf(stderr, "bad size %ux%u, %ux%u\n", w, h, in_w, in_h);
		abort();
	}
	if (h265) {
		luma = ALIGN(w * 4, 64);
		mv = ALIGN(w, 16) / 16 * (ALIGN(h, 16) / 16) * 16;
		table = ALIGN(w, 64) * ALIGN(h, 64) / 64;
	} else {
		luma = w * 4;
		mv = w / 16 * (h / 16) * 80;
	}
	if (r[3] >> 27 != (h265 ? 12 : 15) || r[314] != (luma << 16 | luma))
		abort();
	luma *= ALIGN(h, h265 ? 64 : 16) / 4;
	for (i = 0; i < 17; i++) {
		uint32_t y = r[65 + i * 2], c = r[99 + i * 2];
		uint32_t m = r[133 + i * 2];

		/* H.264: which field is closer */
		if (!h265 && i && (y & 1) == (c & 1)) {
			y &= ~1;
			c &= ~1;
		}

		check(vc, "luma", y, luma);
		check(vc, "chroma", c, luma / 2);
		check(vc, "motion", m, mv);
		if (r[64 + i * 2] | r[98 + i * 2] | r[132 + i * 2])
			abort();
		if (y == r[326] || y == r[169] || y & 127 || c & 127 ||
		    m & 127 || c < y + luma || m < c + luma / 2 + 128)
			abort();
		if (h265) {
			check(vc, "luma table", r[190 + i * 2], table);
			check(vc, "chroma table", r[224 + i * 2], table);
			if (r[190 + i * 2] < m + mv || r[190 + i * 2] & 15 ||
			    r[224 + i * 2] < r[190 + i * 2] + table ||
			    r[224 + i * 2] & 15)
				abort();
		}
	}
	/* an entry of a list that has no reference reads a valid picture */
	if ((r[4] & 31) < 1 || (r[4] & 31) > 16)
		abort();
	check(vc, "output", r[326], (uint64_t)stride * in_h);
	check(vc, "output chroma", r[328], (uint64_t)stride * in_h / 2);
	check(vc, "stream", r[169], r[258]);
	if (r[169] & 15 || (uint64_t)r[6] + 64 > r[258] || !r[6] || r[5] >> 25)
		abort();
	if (h265) {
		check(vc, "tiles", r[167], 22 * 4);
		check(vc, "scaling", r[171], 1008);
		cols = r[10] >> 17 & 127;
		if (cols > 1) {
			edge = ALIGN(h, 64) * (cols - 1);
			check(vc, "tile filter", r[179], edge * 60);
			if (r[183] != r[179] + edge * 8 ||
			    r[181] != r[183] + edge * 4)
				abort();
		} else if (r[179] | r[181] | r[183]) {
			abort();
		}
	} else {
		check(vc, "tables", r[175], 4096);
	}
	if (mock_dump)
		dump(vc, r, h265 ? r[167] : r[175]);
	if (mock_failure())
		return rand() & 1 ? -ETIMEDOUT : 1 << 16;

	return 1 << 12 | 1 << 8;
}
