/* SPDX-License-Identifier: MIT */
/* IMP_System_*: start and end of all parts, binding, time, chip, registers. */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include "base.h"
#include "map.h"	/* small/src/common: never mmap(), the application replaces it */
#include "chip.h"

#define TAG "System"

/* ------------------------------ registers ------------------------------ */
/* Maps the pages of /dev/mem that hold [phys, phys + size); returns the file or -1. */
static int map_reg(uint32_t phys, int size, int writable, volatile uint32_t **reg, void **map, uint32_t *len)
{
	uint32_t page = getpagesize(), off = phys & (page - 1);
	int fd = open("/dev/mem", (writable ? O_RDWR : O_RDONLY) | O_DSYNC);

	if (fd < 0) {
		LOGE(TAG, "open /dev/mem failed\n");
		return -1;
	}
	*len = (off + size + page - 1) & -page;
	*map = map_file(*len, writable ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, phys - off);
	if (*map == MAP_FAILED) {
		LOGE(TAG, "mmap failed\n");
		close(fd);
		return -1;
	}
	*reg = (volatile uint32_t *)((char *)*map + off);
	return fd;
}

int get_mapped_addr(uint32_t phys, int size, int writable, volatile uint32_t **reg, void **map, uint32_t *len)
{
	int fd = map_reg(phys, size, writable, reg, map, len);

	if (fd < 0) return -1;
	close(fd);
	return 0;
}

#if KEEP_REGS
enum { REG_BASE = 0x10000000, REG_LEN = 0x4000000 };
int g_devmem_fd = -1;
uint32_t g_devmem_base_paddr, g_devmem_base_vaddr;
static pthread_mutex_t reg_lock = PTHREAD_MUTEX_INITIALIZER;

int sys_devmem_map(void)
{
	void *map;
	int fd = open("/dev/mem", O_RDWR | O_DSYNC);

	if (fd < 0) {
		LOGE(TAG, "error:(%s,%d),open /dev/mem failed.\n", __func__, __LINE__);
		return -1;
	}
	map = map_file(REG_LEN, PROT_READ | PROT_WRITE, MAP_SHARED, fd, REG_BASE);
	if (map == MAP_FAILED) {
		LOGE(TAG, "error:(%s,%d\n),mmap failed.\n", __func__, __LINE__);
		close(fd);	/* the original goes on with the closed file and address -1 at the next access */
		return -1;
	}
	g_devmem_base_paddr = REG_BASE;
	g_devmem_base_vaddr = (uintptr_t)map;
	g_devmem_fd = fd;
	return 0;
}

int sys_devmem_unmap(void)
{
	pthread_mutex_lock(&reg_lock);
	if (g_devmem_fd < 0) {
		LOGE(TAG, "error(%s,%d): already unmaped \n", __func__, __LINE__);
	} else {
		if (munmap((void *)(uintptr_t)g_devmem_base_vaddr, REG_LEN)) LOGE(TAG, "error:(%s,%d),munmap failed\n", __func__, __LINE__);
		close(g_devmem_fd);
		g_devmem_fd = -1;
		g_devmem_base_paddr = g_devmem_base_vaddr = 0;
	}
	pthread_mutex_unlock(&reg_lock);
	return 0;
}

static int access_reg(uint32_t addr, uint32_t *val, int write)
{
	int r = -1;

	pthread_mutex_lock(&reg_lock);
	if (g_devmem_fd < 0 && sys_devmem_map() < 0) {
		LOGE(TAG, "error:(%s,%d),sys_devmem_map failed.\n", "regrw", __LINE__);
	} else if (addr - REG_BASE < REG_LEN) {		/* others crash the original */
		volatile uint32_t *reg = (volatile uint32_t *)(uintptr_t)(g_devmem_base_vaddr + (addr - REG_BASE));

		if (write) *reg = *val;
		else *val = *reg;
		r = 0;
	}
	pthread_mutex_unlock(&reg_lock);
	return r;
}
#else
static int access_reg(uint32_t addr, uint32_t *val, int write)
{
	volatile uint32_t *reg;
	uint32_t len;
	void *map;
	int fd = map_reg(addr, 0x20, write, &reg, &map, &len);

	if (fd < 0) return -1;
	if (write) *reg = *val;
	else *val = *reg;
	if (munmap(map, len)) LOGE(TAG, "munmap failed\n");
	close(fd);
	return 0;
}
#endif

int read_reg_32(uint32_t addr, uint32_t *val) { return access_reg(addr, val, 0); }
int write_reg_32(uint32_t addr, uint32_t val) { return access_reg(addr, &val, 1); }
uint32_t read_reg_32_addr(volatile uint32_t *reg) { return *reg; }

uint32_t IMP_System_ReadReg32(uint32_t addr)
{
	uint32_t v = 0;

	if (read_reg_32(addr, &v) < 0) LOGE(TAG, "%s(): failed\n", __func__);
	return v;
}

void IMP_System_WriteReg32(uint32_t addr, uint32_t val)
{
	if (write_reg_32(addr, val) < 0) LOGE(TAG, "%s(): failed\n", __func__);
}

/* ------------------------------ chip ------------------------------ */
enum { SOC_ID = 0x1300002c, CPPSR = 0x10000034, EFUSE_SUBTYPE1 = 0x13540230, EFUSE_SUBTYPE2 = 0x13540238, EFUSE_SUBTYPE3 = 0x13540250 };

enum {
	T10_N, T10_LITE, T10_LITE2, T20_N, T20_LITE, T20_X, T30_LITE, T30_N, T30_X, T30_A, T30_Z,
	T21_L, T21_N, T21_X, T21_Z,
#if defined CHIP_T40 || defined CHIP_T41
	T31_L, T31_N, T31_X, T31_A, T31_ZL, T31_ZX,
	T40_N, T40_XP, T40_A,
	T41_L, T41_N, T41_ZL, T41_ZN, T41_ZX, T41_A, T41_LC, T41_LQ, T41_NQ, T41_XQ,
#else
	T31_L, T31_N, T31_X, T31_A, T31_AL, T31_ZL, T31_ZC, T31_LC, T31_ZX,
#endif
	T23_N = T31_L,		/* these numbers have two meanings */
	T30_ZB = T21_L,
};

struct subtype { uint16_t id; int8_t chip; };

/* the last entry counts for all others */
static int __attribute__((unused)) by_subtype(const struct subtype *t, uint32_t id)
{
	while (t->id && t->id != id) t++;
	return t->chip;
}

#if defined CHIP_T40 || defined CHIP_T41
static void not_burnt(void)
{
	LOGW(TAG, "%s: the chip's type is not in its fuses\n", "get_cpu_id");
	puts("\x1b[31m Warning: This's chip vesion not burn, Please Burn it first!!!\x1b[37m");
}
#endif

#if defined CHIP_T10 || defined CHIP_T20
static int read_cpu_id(void)
{
	static uint32_t id = -1, cppsr = -1;
	uint32_t rev;

	if ((id == -1u && read_reg_32(SOC_ID, &id) < 0) || (cppsr == -1u && read_reg_32(CPPSR, &cppsr) < 0)) {
		LOGE(TAG, "%s:%d get_cpuinfo error\n", "get_cpu_id", __LINE__);
		return -1;
	}
	rev = cppsr & 0xff;
	if (id >> 28 != 1) return -1;
	switch (id >> 12 & 0xffff) {
	case 0x0005: return rev == 0x01 ? T10_N : rev == 0x00 ? T10_LITE : rev == 0x10 ? T10_LITE2 : -1;
	case 0x2000: return rev == 0x01 ? T20_N : rev == 0x10 ? T20_LITE : -1;
	}
	return -1;
}
#elif defined CHIP_T41
static int read_cpu_id(void)
{
	static const struct subtype t41[] = { { 0x1111, T41_N }, { 0x3333, T41_L }, { 0x2222, T41_XQ }, { 0x5555, T41_ZL }, { 0x7777, T41_ZN },
		{ 0x6666, T41_ZX }, { 0x4444, T41_A }, { 0x8888, T41_LC }, { 0x9999, T41_LQ }, { 0xaaaa, T41_NQ }, { 0, -1 } };
	static uint32_t id = -1, cppsr = -1, sub2 = -1, sub3 = -1, sub1 = -1;

	/* only two of them count, but each must be readable */
	if ((id == -1u && read_reg_32(SOC_ID, &id) < 0) || (cppsr == -1u && read_reg_32(CPPSR, &cppsr) < 0) ||
	    (sub2 == -1u && read_reg_32(EFUSE_SUBTYPE2, &sub2) < 0) || (sub3 == -1u && read_reg_32(EFUSE_SUBTYPE3, &sub3) < 0) ||
	    (sub1 == -1u && read_reg_32(EFUSE_SUBTYPE1, &sub1) < 0)) {
		LOGE(TAG, "%s:%d get_cpuinfo error\n", "get_cpu_id", __LINE__);
		return -1;
	}
	if (id >> 28 != 1) return -1;
	if (sub3 >> 16) return by_subtype(t41, sub3 >> 16);
	not_burnt();
	return T41_L;
}
#elif defined CHIP_T30
static int read_cpu_id(void)
{
	static const struct subtype t30[] = { { 0x3333, T30_LITE }, { 0x1111, T30_N }, { 0x2222, T30_X }, { 0x4444, T30_A },
		{ 0x5555, T30_Z }, { 0x6666, T30_ZB }, { 0, T30_X } };
	static uint32_t id = -1, cppsr = -1;
	uint32_t rev, sub = 0;

	if ((id == -1u && read_reg_32(SOC_ID, &id) < 0) || (cppsr == -1u && read_reg_32(CPPSR, &cppsr) < 0)) {
		LOGE(TAG, "%s:%d get_cpuinfo error\n", "get_cpu_id", __LINE__);
		return -1;
	}
	rev = cppsr & 0xff;
	if (id >> 28 != 1) return -1;
	switch (id >> 12 & 0xffff) {
	case 0x0005: return rev == 0x01 ? T10_N : rev == 0x00 ? T10_LITE : rev == 0x10 ? T10_LITE2 : -1;
	case 0x2000:
		if (rev == 0x01) return T20_N;
		if (rev == 0x10) return T20_LITE;
		LOGE(TAG, "%s:%d get_cpuinfo cppsr reg 0x%x error\n", "get_cpu_id", __LINE__, cppsr);
		return -1;
	case 0x0030:
		if (rev == 0x10) return T30_LITE;
		if (rev != 0x01) return -1;
		read_reg_32(EFUSE_SUBTYPE2, &sub);
		return by_subtype(t30, sub >> 16);
	}
	LOGE(TAG, "%s:%d get_cpuinfo id reg 0x%x error\n", "get_cpu_id", __LINE__, id >> 12 & 0xffff);
	return -1;
}
#else
/* Older fuses: some bits of a byte set, by package; 0 leaves the decision to the subtype. */
static int by_package(uint32_t pkg, int small, int normal)
{
	if (pkg == 1 || pkg == 7) return normal;
	if (pkg == 3 || pkg == 15) return small;
	return -1;
}

static int read_cpu_id(void)
{
	static const struct subtype t30[] = { { 0x3333, T30_N }, { 0x1111, T30_N }, { 0x2222, T30_X }, { 0x4444, T30_A },
		{ 0x5555, T30_Z }, { 0, T30_X } };
	static const struct subtype t21[] = { { 0x3333, T21_L }, { 0x1111, T21_N }, { 0x5555, T21_Z }, { 0, T21_X } };
#ifndef CHIP_T21	/* older than T31 */
#ifdef CHIP_T40
	static const struct subtype t31[] = { { 0x3333, T31_L }, { 0x1111, T31_N }, { 0x2222, T31_X }, { 0x4444, T31_A }, { 0x5555, T31_ZL }, { 0, T31_ZX } };
	static const struct subtype t40[] = { { 0x1111, T40_N }, { 0x7777, T40_XP }, { 0x4444, T40_A }, { 0, -1 } };
	static uint32_t sub3 = -1;
#else
	static const struct subtype t31[] = { { 0x3333, T31_L }, { 0x1111, T31_N }, { 0x2222, T31_X }, { 0x4444, T31_A },
		{ 0x5555, T31_ZL }, { 0x6666, T31_ZX }, { 0xcccc, T31_AL }, { 0xdddd, T31_ZC }, { 0xeeee, T31_LC }, { 0, T31_ZX } };
#endif
#endif
	static uint32_t id = -1, cppsr = -1, sub2 = -1, sub1 = -1;
	uint32_t rev, type, pkg;

	if ((id == -1u && read_reg_32(SOC_ID, &id) < 0) || (cppsr == -1u && read_reg_32(CPPSR, &cppsr) < 0) ||
	    (sub2 == -1u && read_reg_32(EFUSE_SUBTYPE2, &sub2) < 0) ||
#ifdef CHIP_T40
	    (sub3 == -1u && read_reg_32(EFUSE_SUBTYPE3, &sub3) < 0) ||
#endif
	    (sub1 == -1u && read_reg_32(EFUSE_SUBTYPE1, &sub1) < 0)) {
		LOGE(TAG, "%s:%d get_cpuinfo error\n", "get_cpu_id", __LINE__);
		return -1;
	}
	rev = cppsr & 0xff;
	type = sub2 >> 16;
	pkg = sub1 >> 24;
	if (id >> 28 != 1) return -1;
	switch (id >> 12 & 0xffff) {
	case 0x0005: return rev == 0x01 ? T10_N : rev == 0x00 ? T10_LITE : rev == 0x10 ? T10_LITE2 : -1;
	case 0x2000:
		if (rev == 0x01) return T20_N;
		if (rev == 0x10) return T20_LITE;
		LOGE(TAG, "%s:%d get_cpuinfo cppsr reg 0x%x error\n", "get_cpu_id", __LINE__, cppsr);
		return -1;
	case 0x0030:
		if (rev == 0x10) return T30_LITE;
		if (rev != 0x01) return -1;
		if (type == 0x3333) LOGW(TAG, "%s:%d get_cpuinfo subtype reg 0x%x error\n", "get_cpu_id", __LINE__, type);
		return by_subtype(t30, type);
	case 0x0021:
		if (rev == 0x10) return T21_L;
		if (rev != 0x01) return -1;
		return pkg ? by_package(pkg, T21_L, T21_N) : by_subtype(t21, type);
#ifndef CHIP_T21
#ifdef CHIP_T40
	case 0x0031:
		if (rev == 0x10) return T31_L;
		if (rev != 0x01) return -1;
		return pkg ? by_package(pkg, T31_L, T31_N) : by_subtype(t31, type);
	case 0x0040:
		if (sub3 >> 16) return by_subtype(t40, sub3 >> 16);
		not_burnt();
		return T40_N;
#else
	case 0x0031: return pkg ? by_package(pkg, T31_L, T31_N) : by_subtype(t31, type);
#endif
#endif
	}
	LOGE(TAG, "%s:%d get_cpuinfo id reg 0x%x error\n", "get_cpu_id", __LINE__, id >> 12 & 0xffff);
	return -1;
}

#endif

/* the number other parts and the application's IMP_System_GetCPUInfo() go by; -1: unknown */
int get_cpu_id(void)
{
#ifdef CHIP_T23
	(void)read_cpu_id;
	return T23_N;
#else
	return read_cpu_id();
#endif
}

const char *IMP_System_GetCPUInfo(void)
{
	static const char *const name[] = {
		"T10", "T10-Lite", "T10-Lite", "T20", "T20-Lite", "T20-X",
#if !defined CHIP_T10 && !defined CHIP_T20
		"T30-Lite", "T30-N", "T30-X", "T30-A", "T30-Z",
#ifdef CHIP_T30
		"T30-ZB",
#else
		"T21-L", "T21-N", "T21-X", "T21-Z",
#endif
#endif
#if defined CHIP_T31
		"T31-L", "T31-N", "T31-X", "T31-A", "T31-AL", "T31-ZL", "T31-ZC", "T31-LC", "T31-ZX",
#elif defined CHIP_T23
		"T23-N",
#elif defined CHIP_T40 || defined CHIP_T41
		"T31-L", "T31-N", "T31-X", "T31-A", "T31-ZL", "T31-ZX", "T40-N", "T40-XP", "T40-A",
#ifdef CHIP_T41
		"T41-L", "T41-N", "T41-ZL", "T41-ZN", "T41-ZX", "T41-A", "T41-LC", "T41-LQ", "T41-NQ", "T41-XQ",
#endif
#endif
	};
	int id = get_cpu_id();

	return id >= 0 && id < (int)(sizeof name / sizeof *name) ? name[id] : "Unknown";
}

int cpuinfo_has_mxu2(void)
{
	FILE *f = fopen("/proc/cpuinfo", "r");
	int found = 0;
	char line[512];

	if (!f) {
		LOGD(TAG, "[ignored]fopen %s returns NULL\n", "/proc/cpuinfo");
		return 0;
	}
	while (!found && fgets(line, sizeof line, f)) {
		char *p = strstr(line, "ASEs implemented");

		found = p && strstr(p, "mxu_v2");
	}
	if (!found) LOGD(TAG, "[ignored]read %s ret is NULL", "/proc/cpuinfo");
	fclose(f);
	return found;
}

#ifdef CHIP_T31
/* bits lo .. lo+n-1 */
static uint32_t field(uint32_t v, int lo, int n) { return v >> lo & ((1u << n) - 1); }

/* MHz of the clock the PLL register gives; 0 for a register nobody has set up (the original divides by 0) */
static uint32_t pll_mhz(uint32_t pll)
{
	uint32_t n = field(pll, 14, 6), od1 = field(pll, 11, 3), od0 = field(pll, 8, 3);

	return n && od1 && od0 ? 24 * field(pll, 20, 8) / n / od1 / od0 : 0;
}

/* Drive strength of port B's pads for the Ethernet PHY, by the function pin 8 has and the PHY's clock. */
int modify_phyclk_strength(void)
{
	enum { PB = 0x10011000, FUNC_INT = 0x10, FUNC_MASK = 0x20, FUNC_PAT1 = 0x30, FUNC_PAT0 = 0x40,
		STRENGTH = 0x130, SET0 = 0x134, CLR0 = 0x138, SET1 = 0x144, CLR1 = 0x148, CPM = 0x10000000 };
	static const uint32_t addr[] = { PB + FUNC_INT, PB + FUNC_MASK, PB + FUNC_PAT1, PB + FUNC_PAT0, PB + STRENGTH, CPM + 0x28, CPM + 0x54 };
	uint32_t v[7] = { 0 }, pll = 0, clk;

	for (int i = 0; i < 7; i++) read_reg_32(addr[i], &v[i]);
	clk = v[6];
	read_reg_32(CPM + (clk >> 30 == 0 ? 0x10 : clk >> 30 == 1 ? 0x14 : 0xe0), &pll);

	/* pin 8 must have device function 0 (then the MAC must not be gated) or 1 */
	if (field(v[0], 8, 1) || field(v[1], 8, 1) || field(v[2], 8, 1)) return 0;
	if (!field(v[3], 8, 1) && !field(v[5], 4, 1)) {
		if (!field(v[4], 14, 2)) {
			uint32_t mhz = pll_mhz(pll) / ((clk & 0xff) + 1);

			if (mhz == 25 || mhz == 50) {
				write_reg_32(PB + CLR0, 0xc000);
				write_reg_32(PB + SET0, mhz == 25 ? 0x4000 : 0x8000);
			}
		}
		write_reg_32(PB + CLR0, 0xfcff3000);
		write_reg_32(PB + SET0, 0x54551000);
		write_reg_32(PB + CLR1, 3);
		write_reg_32(PB + SET1, 1);
	} else if (field(v[3], 8, 1)) {
		write_reg_32(PB + CLR0, 0x30000);
		write_reg_32(PB + SET0, 0x20000);
		write_reg_32(PB + CLR0, 0x3cfc0000);
		write_reg_32(PB + SET0, 0x14540000);
	}
	return 0;
}
#endif

/* ------------------------------ time ------------------------------ */
int64_t timestamp_base;		/* us; the audio part of some chips reads it, too */
/* 64 bits are two loads on this CPU */
static pthread_mutex_t time_lock = PTHREAD_MUTEX_INITIALIZER;

static int get_us(clockid_t clock, int64_t *us)
{
	struct timespec t;

	if (clock_gettime(clock, &t) < 0) return -1;
	*us = t.tv_sec * 1000000LL + t.tv_nsec / 1000;
	return 0;
}

static int set_base(int64_t now)
{
	int64_t us;

	if (get_us(CLOCK_MONOTONIC_RAW, &us) < 0) return -1;
	pthread_mutex_lock(&time_lock);
	timestamp_base = us - now;
	pthread_mutex_unlock(&time_lock);
	return 0;
}

/* The CPU times are relative to the base, too, so only differences of them mean something. */
uint64_t system_gettime(int which)
{
	static const clockid_t clock[] = { CLOCK_MONOTONIC_RAW, CLOCK_PROCESS_CPUTIME_ID, CLOCK_THREAD_CPUTIME_ID };
	int64_t us;

	if (which < 0 || which > 2) return -1;
	if (get_us(clock[which], &us) < 0) return 0;
	pthread_mutex_lock(&time_lock);
	us -= timestamp_base;
	pthread_mutex_unlock(&time_lock);
	return us;
}

int64_t IMP_System_GetTimeStamp(void) { return system_gettime(0); }
int IMP_System_RebaseTimeStamp(int64_t now) { return set_base(now); }

/* ------------------------------ start and end ------------------------------ */
int FrameSourceInit(void), FrameSourceExit(void), IVSInit(void), IVSExit(void), OSDInit(void), OSDExit(void);
int EncoderInit(void), EncoderExit(void);
#if HAVE_DECODER
int DecoderInit(void), DecoderExit(void);
#endif
/* The vendor's debug server, only there in a run mixed with the original. */
int __attribute__((weak)) DsystemInit(void);
int __attribute__((weak)) DsystemExit(void);

static int debug_init(void) { return DsystemInit ? DsystemInit() : 0; }
static int debug_exit(void) { return DsystemExit ? DsystemExit() : 0; }

static int nothing(void) { return 0; }

struct sys_func sys_funcs[] = {
	{ "DSystem", debug_init, debug_exit, { PARTS ? PARTS : 7 } },
	{ "FrameSource", FrameSourceInit, FrameSourceExit, { PARTS ? PARTS : 7 } },
	{ "IVS", IVSInit, IVSExit, { PARTS ? PARTS : 7 } },
	{ "OSD", OSDInit, OSDExit, { PARTS ? PARTS : 7 } },
	{ "Encoder", EncoderInit, EncoderExit, { PARTS ? PARTS : 7 } },
#if HAVE_DECODER
	{ "Decoder", DecoderInit, DecoderExit, { PARTS ? PARTS : 0x1000 } },
#endif
	{ "FB", nothing, nothing, { PARTS ? PARTS & ~7 : 0x1000 } }	/* empty in the original, too */,
};
enum { PART_ENCODER = 4, PART_DECODER, NR_FUNCS = sizeof sys_funcs / sizeof *sys_funcs };
static char live[NR_FUNCS];	/* started and not yet ended */
static char up;			/* since an IMP_System_Init() without an error */
static pthread_mutex_t init_lock = PTHREAD_MUTEX_INITIALIZER;	/* start and end */

/* The frame source refuses to end while a channel exists and stays for the next call.  The original then ended the
 * others a second time, too, and crashed in the OSD's. */
static void end_part(int i)
{
#if HAVE_DECODER
	/* A decoder channel still open uses the encoder's stream buffer: end the decoder before that is freed.
	 * The original ends the encoder first. */
	if (i == PART_ENCODER) end_part(PART_DECODER);
#endif
	if (live[i] && sys_funcs[i].exit() >= 0) live[i] = 0;
}

/* T41 does not look at the chip here; the others do, needed or not */
#ifdef CHIP_T41
#define ASK_CHIP 0
#else
#define ASK_CHIP 1
#endif

static int for_chip(int i, int chip)
{
	return !PARTS || (chip >= 0 && chip < 32 && sys_funcs[i].r28[0] >> chip & 1);
}

#ifdef CHIP_T41
/* one more bit in a register of the cache controller */
static void modify_cache(void)
{
	enum { L2_CTRL = 0x12200fe0 };
	uint32_t v = 0;

	read_reg_32(L2_CTRL, &v);
	write_reg_32(L2_CTRL, v | 0x40);
}
#endif

static int system_init(void)
{
	int i, chip, r = 0;

	LOGD(TAG, "%s()\n", __func__);
	if (set_base(0) < 0) {
		LOGE(TAG, "Time init error\n");
		return -1;
	}
	/* The original starts every part again: channels, regions and the memory of the first start are lost.
	 * What a client sees of it stays: the result and the time, which begins at 0 again. */
	if (up) {
		LOGI(TAG, "%s: is up already\n", __func__);
		return 0;
	}
	chip = ASK_CHIP ? get_cpu_id() : 0;
	for (i = 0; i < NR_FUNCS; i++) {
		if (!for_chip(i, chip)) continue;
		LOGD(TAG, "Calling %s\n", sys_funcs[i].name);
		r = sys_funcs[i].init();
		if (r >= 0) {
			live[i] = 1;
			continue;
		}
		LOGE(TAG, "%s failed\n", sys_funcs[i].name);
		/* the original calls the exit of the part that failed, i times */
		while (i--) end_part(i);
		break;
	}
#ifdef CHIP_T41
	modify_cache();
#endif
	up = r >= 0;
	return r;
}

int IMP_System_Init(void)
{
	int r;

	LOGD(TAG, "%s SDK Version:%s-%s built: %s %s\n", __func__, IMP_VERSION, "open", __DATE__, __TIME__);
#ifdef CHIP_T31
	modify_phyclk_strength();
#endif
	pthread_mutex_lock(&init_lock);
	r = system_init();
	pthread_mutex_unlock(&init_lock);
	return r;
}

int IMP_System_Exit(void)
{
	int chip;

	LOGD(TAG, "%s\n", __func__);
	LOGD(TAG, "%s\n", "system_exit");
	pthread_mutex_lock(&init_lock);
	up = 0;
	chip = ASK_CHIP ? get_cpu_id() : 0;
	for (int i = 0; i < NR_FUNCS; i++) {
		if (!for_chip(i, chip)) continue;
		LOGD(TAG, "Calling %s\n", sys_funcs[i].name);
		end_part(i);
	}
#if KEEP_REGS
	sys_devmem_unmap();
#endif
	pthread_mutex_unlock(&init_lock);
	return 0;
}

int IMP_System_GetVersion(IMPVersion *v)
{
	if (!v) return -1;
	sprintf(v->aVersion, "IMP-%s", IMP_VERSION);
	return 0;
}

/* ------------------------------ binding ------------------------------ */
static int invalid(const char *func, const char *which, const IMPCell *c)
{
	LOGE(TAG, "%s() error: invalid %s channel(%d.%d.%d)\n", func, which, c->deviceID, c->groupID, c->outputID);
	return -1;
}

/* the two modules of a binding; they stay until let_go() */
struct pair {
	struct module *s, *d;
	int cancel;	/* a thread that ends with them would keep them for ever */
};

static void take(struct pair *p, const IMPCell *src, const IMPCell *dst)
{
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &p->cancel);
	p->s = src ? module_ref(src->deviceID, src->groupID) : NULL;
	p->d = module_ref(dst->deviceID, dst->groupID);
}

static int let_go(struct pair *p, int ret)
{
	module_unref(p->s);
	module_unref(p->d);
	pthread_setcancelstate(p->cancel, NULL);
	return ret;
}

int system_bind(const IMPCell *src, const IMPCell *dst)
{
	struct pair p;

	take(&p, src, dst);
	if (!p.s) return let_go(&p, invalid(__func__, "src", src));
	if (!p.d) return let_go(&p, invalid(__func__, "dst", dst));
	LOGD(TAG, "%s(): bind DST-%s(%d.%d.%d) to SRC-%s(%d.%d.%d)\n", __func__, p.d->name, dst->deviceID, dst->groupID, dst->outputID,
	     p.s->name, src->deviceID, src->groupID, src->outputID);
	/* a negative output passes in the original */
	if (src->outputID < 0 || src->outputID >= p.s->group->nr_outputs) {
		LOGE(TAG, "%s() error: invalid SRC:%s()\n", __func__, p.s->name);
		return let_go(&p, -1);
	}
	BindObserverToSubject(p.s, p.d, &p.s->group->output[src->outputID]);
	return let_go(&p, 0);
}

int system_unbind(const IMPCell *src, const IMPCell *dst)
{
	struct pair p;

	take(&p, src, dst);
	if (!p.s) return let_go(&p, invalid(__func__, "src", src));
	if (!p.d) return let_go(&p, invalid(__func__, "dst", dst));
	LOGD(TAG, "%s(): unbind DST-%s(%d.%d.%d) from SRC-%s(%d.%d.%d)\n", __func__, p.d->name, dst->deviceID, dst->groupID, dst->outputID,
	     p.s->name, src->deviceID, src->groupID, src->outputID);
	UnBindObserverFromSubject(p.s, p.d);
	return let_go(&p, 0);
}

/* As in the original outputID becomes the place among the source's observers, not the output. */
int system_get_bind_src(const IMPCell *dst, IMPCell *src)
{
	struct pair p;
	int r, place, dev, grp;

	take(&p, NULL, dst);
	if (!p.d) {
		LOGE(TAG, "%s() error: invalid dst channel\n", __func__);
		return let_go(&p, -1);
	}
	r = get_module_subject(p.d, &dev, &grp, &place);
	if (r > 0) {
		LOGE(TAG, "%s() error: dst channel(%s) has not been binded\n", __func__, p.d->name);
		return let_go(&p, -1);
	}
	src->outputID = place;
	if (r < 0) return let_go(&p, -1);
	src->deviceID = dev;
	src->groupID = grp;
	return let_go(&p, 0);
}

int system_attach(const IMPCell *cell, const IMPCell *dst)
{
	struct pair p;
	IMPCell src;
	int r = system_get_bind_src(dst, &src);

	if (r >= 0) r = system_unbind(&src, dst);
	if (r >= 0) {
		r = system_bind(&src, cell);
		if (r >= 0) {
			r = system_bind(cell, dst);
			if (r >= 0) return r;
			system_unbind(&src, cell);
		}
		system_bind(&src, dst);
	}
	take(&p, NULL, dst);
	LOGE(TAG, "%s() error: attach %s error\n", __func__, p.d ? p.d->name : "(null)");
	return let_go(&p, r);
}

static int no_cell(const char *func, const char *which)
{
	LOGE(TAG, "%s(): %s channel is NULL\n", func, which);
	return -1;
}

int IMP_System_Bind(IMPCell *src, IMPCell *dst)
{
	if (!src) return no_cell(__func__, "src");
	if (!dst) return no_cell(__func__, "dst");
	return system_bind(src, dst);
}

int IMP_System_UnBind(IMPCell *src, IMPCell *dst)
{
	if (!src) return no_cell(__func__, "src");
	if (!dst) return no_cell(__func__, "dst");
	return system_unbind(src, dst);
}

int IMP_System_GetBindbyDest(IMPCell *dst, IMPCell *src)
{
	if (!dst) return no_cell(__func__, "dst");
	if (!src) return no_cell(__func__, "src");
	return system_get_bind_src(dst, src);
}

/* ------------------------------ small things ------------------------------ */
const char *IMPPixfmtToString(IMPPixelFormat fmt)
{
	static const char *const name[] = {
		"YUV420Planar", "YUYV422", "UYVY422", "YUV422P", "YUV444P", "YUV410P", "YUV411P", "GRAY8", "MONOWHITE", "MONOBLACK",
		"NV12", "NV21", "RGB24", "BGR24", "ARGB", "RGBA", "ABGR", "BGRA", "RGB565BE", "RGB565LE", "RGB555BE", "RGB555LE",
		"BGR565BE", "BGR565LE", "BGR555BE", "BGR555LE", "0RGB", "RGB0", "0BGR", "BGR0", "BGGR8", "RGGB8", "GBRG8", "GRBG8",
	};

	return (unsigned)fmt < sizeof name / sizeof *name ? name[fmt] : NULL;
}

#if HAVE_MEMPOOL
int IMP_System_MemPoolRequest(int id, size_t size, const char *name) { return IMP_MemPool_InitPool(id, size, name); }
#endif

#if HAVE_POOL_FREE
int IMP_System_MemPoolFree(int id)
{
	if (IMP_MemPool_Release(id) < 0) return -1;
	IMP_FrameSource_ClearPoolId();
	IMP_Encoder_ClearPoolId();
	return 0;
}
#endif
