/*
 * T10 and T20: noise reduction in the encoder.  T20's encoder takes a map of where the picture moves; filter2D_SIMD()
 * makes it from the picture and the last one.  The memory is what the kernel's command line calls ispmem.
 *
 * SPDX-License-Identifier: MIT
 */
#include "enc_chn.h"
#ifdef T10_T20
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

enum { NR_BANKS = 2, SMALL_BANK = 0x128e00, SMALL_PICTURE = 1600000, STILL_SIZE = 0x4000, CLOCK_NCU = 0x13380040, NCU_ON = 0x400 };

/* as in ../../ncu, the values of the sensor's file; from 0x1ac on the filter's */
struct ncu_params {
	uint32_t r000[4];
	int width, height, r018[10];
	int psn_number, r044[90];
	int block_h, block_w, block_h_ds, block_w_ds;		/* 1ac */
	int skip_h, skip_w, skip_h_ds, skip_w_ds;		/* 1bc */
	int radius, radius_ds;					/* 1cc */
	int blur_diff, blur_diff_change_ds, diff_num, pixel_diff;	/* 1d4 */
	int busy, busy_ds;					/* 1e4 */
};
AT(struct ncu_params, width, 0x10); AT(struct ncu_params, psn_number, 0x40); AT(struct ncu_params, block_h, 0x1ac); AT(struct ncu_params, busy_ds, 0x1e8);
const struct ncu_params *get_ncu_params(void);
void filter2D_SIMD(uint8_t *map, uint8_t *still, const uint8_t *last, const uint8_t *now, int w, int h, int bh, int bw, int stepy, int stepx,
	int r, int hot, int cell, int hits, int wide, int unused, int limit, int busy,
	int bh2, int bw2, int stepy2, int stepx2, int r2, int less, int busy2);

static struct { int used; uint32_t paddr, size; uint8_t *vaddr; } bank[NR_BANKS];	/* chn_lock */
static int all_on;	/* channels to come begin with it */

/* "ispmem=8M@0x3000000" */
static unsigned long number(const char *s, char **end)
{
	unsigned long n = strtoul(s, end, 0);

	switch (**end | 0x20) {
	case 'g': n <<= 10;	/* fall through */
	case 'm': n <<= 10;	/* fall through */
	case 'k': n <<= 10; ++*end;
	}
	return n;
}

static int find_memory(uint32_t *paddr, uint32_t *size)
{
	char line[0x200], *p;
	FILE *f = fopen("/proc/cmdline", "r");
	size_t n;

	if (!f) {
		LOGE(TAG, "%s open file (%s) error\n", "init_ispmem_info", "/proc/cmdline");
		return -1;
	}
	n = fread(line, 1, sizeof line - 1, f);
	fclose(f);
	line[n] = 0;
	p = strstr(line, "ispmem=");
	if (!p) {
		LOGE(TAG, "%s fread (%s) error\n", "init_ispmem_info", "/proc/cmdline");
		return -1;
	}
	*paddr = 0;
	*size = number(p + 7, &p);
	if (*p == '@')
		*paddr = number(p + 1, &p);
	/* less than the small bank: the original then had banks outside the memory */
	if (!*paddr || *size <= SMALL_BANK) {
		LOGE(TAG, "%s mmap Addr %x and Size %d error\n", "init_ispmem_info", *paddr, *size);
		return -1;
	}
	return 0;
}

/* Without the memory everything else works. */
void ncu_memory_init(void)
{
	uint32_t paddr, size;
	void *v;
	int fd;

	if (find_memory(&paddr, &size) < 0)
		return;
	fd = open("/dev/rmem", O_RDWR);
	if (fd < 0) {
		LOGE(TAG, "open %s failed\n", "/dev/rmem");
		return;
	}
	/* not mmap(): programs that use this library have an own one with another offset */
	v = (void *)syscall(SYS_mmap2, NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, paddr >> 12);
	close(fd);
	if (v == MAP_FAILED) {
		LOGE(TAG, "ispmem mmap failed\n");
		return;
	}
	bank[0].vaddr = v;
	bank[0].paddr = paddr;
	bank[0].size = size - SMALL_BANK;
	bank[1].vaddr = bank[0].vaddr + bank[0].size;
	bank[1].paddr = paddr + bank[0].size;
	bank[1].size = SMALL_BANK;
}

void ncu_memory_exit(void)
{
	if (bank[0].vaddr)
		munmap(bank[0].vaddr, bank[0].size + bank[1].size);
	memset(bank, 0, sizeof bank);
}

/* A bank holds the map (half a picture's luma), the last picture and what the encoder writes. */
void ncu_open(struct enc_channel *c)
{
	uint32_t size = ALIGN16(c->attr.encAttr.picWidth) * ALIGN16(c->attr.encAttr.picHeight), need = size * 5 / 2;
	struct enc_ncu *u = &c->ncu;
	int i = need > SMALL_PICTURE ? 0 : 1, used;

	if (need > bank[0].size) {
		LOGE(TAG, "channel-%d: picture size is too large\n", c->index);
		return;
	}
	if (need > bank[i].size)	/* the original wrote behind the small bank */
		i = 0;
	pthread_mutex_lock(&chn_lock);
	used = bank[i].used;
	bank[i].used = 1;
	pthread_mutex_unlock(&chn_lock);
	if (used) {
		LOGE(TAG, "channel-%d: no valid bank available(%d) %d\n", c->index, i, need);
		return;
	}
	u->bank = i + 1;
	u->still = calloc(1, STILL_SIZE);
	if (!u->still) {
		LOGE(TAG, "channel-%d: malloc \n", c->index);
		ncu_close(c);
		return;
	}
	memset(bank[i].vaddr, 0, bank[i].size);
	u->size = size;
	u->map = bank[i].vaddr;
	u->last = u->map + size / 2;
	u->map_paddr = bank[i].paddr;
	u->out_paddr = bank[i].paddr + size / 2 + size;
	u->on = all_on;
}

void ncu_close(struct enc_channel *c)
{
	struct enc_ncu *u = &c->ncu;

	free(u->still);
	/* the original gave back the first bank for a channel without one, too */
	if (u->bank) {
		pthread_mutex_lock(&chn_lock);
		bank[u->bank - 1].used = 0;
		pthread_mutex_unlock(&chn_lock);
	}
	memset(u, 0, sizeof *u);
}

/* The picture's map into c->pic.  A T10 cannot use it. */
void ncu_filter(struct enc_channel *c, const struct frame *f)
{
	struct h264e_picture *p = &c->pic;
	struct enc_ncu *u = &c->ncu;
	const struct ncu_params *a;
	const uint8_t *now = (const uint8_t *)(uintptr_t)f->vaddr;
	int cpu = get_cpu_id();

	p->ncu_valid = u->on && cpu >= 3 && cpu <= 5;
	p->ncu_half = p->ncu_valid ? u->size / 2 : 0;
	p->ncu_map = p->ncu_valid ? u->map_paddr : 0;
	p->ncu_out = p->ncu_valid ? u->out_paddr : 0;
	a = p->ncu_valid ? get_ncu_params() : NULL;
	if (!a)
		return;
	if (u->has_last) {
		mxu_unlock();
		filter2D_SIMD(u->map, u->still, u->last, now, f->width, f->height, a->block_h, a->block_w, a->skip_h, a->skip_w,
			a->radius, a->blur_diff, a->pixel_diff, a->diff_num, a->width, a->height, a->psn_number, a->busy,
			a->block_h_ds, a->block_w_ds, a->skip_h_ds, a->skip_w_ds, a->radius_ds, a->blur_diff_change_ds, a->busy_ds);
	}
	memcpy(u->last, now, u->size);
	u->has_last = 1;
}

/* ---------------------------------------------------------------- all channels at once */
static void clock_ncu(int on)
{
	uint32_t v = 0;

	if (read_reg_32(CLOCK_NCU, &v) == 0)
		write_reg_32(CLOCK_NCU, on ? v | NCU_ON : v & ~NCU_ON);
}

static struct enc_channel *video_channel(int n)
{
	struct enc_channel *c = NULL;

	if (chn_find(n, &c, "%d\n", __func__, __LINE__) <= 0)
		return NULL;
	if (!JPEG(c))
		return c;
	chn_put(c);
	return NULL;
}

/* on: with an empty history.  -1: this one has no memory */
static int switch_channel(struct enc_channel *c, int on)
{
	struct enc_ncu *u = &c->ncu;
	int r = 0;

	pthread_mutex_lock(&c->feed_lock);
	if (on && !u->bank) {
		r = -1;
	} else if (on) {
		u->has_last = 0;
		memset(bank[u->bank - 1].vaddr, 0, bank[u->bank - 1].size);
		memset(u->still, 0, STILL_SIZE);
	}
	u->on = on && !r;
	pthread_mutex_unlock(&c->feed_lock);
	return r;
}

static int switch_all(int on)
{
	struct enc_channel *c;
	int i, r = 0;

	for (i = 0; i < NR_ENC_CHN && !r; i++) {
		c = video_channel(i);
		if (c) {
			r = switch_channel(c, on);
			chn_put(c);
		}
	}
	return r;
}

/* All or none: one H.264 channel without memory is enough to switch it off for the others. */
int IMP_Encoder_EnableAllNCUDenoise(void)
{
	if (!get_ncu_params())
		return -1;
	usleep(200000);
	clock_ncu(1);
	if (switch_all(1) < 0) {
		switch_all(0);
		return -1;
	}
	all_on = 1;
	return 0;
}

int IMP_Encoder_DisableAllNCUDenoise(void)
{
	if (!get_ncu_params())
		return -1;
	switch_all(0);
	usleep(100000);
	clock_ncu(0);
	usleep(100000);
	all_on = 0;
	return 0;
}
#endif
