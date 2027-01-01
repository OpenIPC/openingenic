// SPDX-License-Identifier: MIT
/*
 * T30: the NCU. The ISP part starts it with the sensor and tells it the gain
 * and whether it is night; the values for the filter come from
 * /etc/sensor/ncu_<sensor>.bin.
 */
#ifdef CHIP_T30
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../include/imp/imp_log.h"

#include "ncu.h"

/* from other parts of the library */
int read_reg_32(uint32_t addr, uint32_t *value);
int write_reg_32(uint32_t addr, uint32_t value);
uint32_t isp_get_total_gain(void);

#define NCU_BASE	0x13090000

/* the last picture: ref0 and ref1 are the same one */
#define REF0_Y		0x38
#define REF0_UV		0x48
#define REF1_Y		0x50
#define REF1_UV		0x58
#define PSN_STRIDE(i)	(0x68 + (i) * 12)
/* three kinds of statistics; only the first one is used */
#define STA_LAST	0x88	/* number of pictures - 1 */
#define STA_ADDR(i)	(0x8c + (i) * 12)
#define STA_LINE(i)	(0x90 + (i) * 12)
#define STA_STRIDE(i)	(0x94 + (i) * 12)

#define STA_BLOCK	28	/* pixels */
#define STA_PICTURES	50

/* the file; the second half is for the night */
static struct {
	uint32_t head;
	struct ncu_filter filter[2];
	uint32_t tail;
} file;
_Static_assert(sizeof(file) == 0xec8, "what the file has");

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;	/* registers and all below */
static struct ncu_filter filter;	/* what is in use */
static int loaded, night;
static struct {
	int width, height;
	int sta_line;		/* bytes of a row of blocks */
	int sta_stride;		/* of a picture: a row with its number, then the rows */
	const uint8_t *sta;
} ncu;

int g_frame_get_sta_flag;

uint32_t ncu_read(uint32_t reg)
{
	uint32_t value = 0;

	read_reg_32(NCU_BASE + reg, &value);
	return value;
}

void ncu_write(uint32_t reg, uint32_t value)
{
	write_reg_32(NCU_BASE + reg, value);
}

static uint32_t align16(uint32_t n)
{
	return (n + 15) & ~15;
}

/* with the lock */
static void update(uint32_t gain)
{
	if (ncu_filter_write(&filter, gain, ncu.width, ncu.height))
		puts("error: ncu block size");
}

static void use_values(void)
{
	/* the original then divides by a block size of 0 */
	if (!loaded) {
		puts("warn: ncu param do not inited");
		return;
	}
	filter = file.filter[!!night];
	update(isp_get_total_gain());
}

/* with the lock */
static int load(const char *path)
{
	static __typeof__(file) new;
	FILE *f = fopen(path, "r");
	size_t n;

	if (!f) {
		puts("err: fopen fp err");
		return -1;
	}
	n = fread(&new, sizeof(new), 1, f);
	if (n != 1)
		printf("error: ncubin file %s, read error %s\n", path, strerror(errno));
	/* the original leaves it open after an error */
	fclose(f);
	if (n != 1)
		return -1;
	file = new;
	loaded = 1;
	return 0;
}

int ncu_hal_init(const char *sensor, int width, int height)
{
	uint32_t line[3], psn[3];
	char path[64];
	int i;

	pthread_mutex_lock(&lock);
	ncu.width = width;
	ncu.height = height;
	ncu.sta_line = align16(((uint32_t)width + STA_BLOCK - 1) / STA_BLOCK);
	line[0] = ncu.sta_line;
	line[1] = line[2] = align16(((uint32_t)width + 15) / 16);
	psn[0] = align16((uint32_t)width / 2);
	psn[1] = psn[2] = align16((uint32_t)width / 4);
	for (i = 0; i < 3; i++)
		ncu_write(PSN_STRIDE(i), psn[i]);
	for (i = 0; i < 3; i++)
		ncu_write(PSN_STRIDE(i) + 4, 0);
	for (i = 0; i < 3; i++)
		ncu_write(STA_LINE(i), line[i]);
	for (i = 0; i < 3; i++)
		ncu_write(STA_STRIDE(i), 0);
	/* all functions off */
	ncu_write(NCU_TOP, ncu_read(NCU_TOP) & 0xff);
	printf("funcs: 0x%x\n", 0);
	imp_log_fun(IMP_LOG_LEVEL_INFO, IMP_Log_Get_Option(), IMP_LOG_OUT_SERVER, "NCUFUNC",
		    __FILE__, __LINE__, "ncu_func_init", "--------------\n");

	snprintf(path, sizeof(path) - 1, "/etc/sensor/ncu_%s.bin", sensor);
	if (access(path, R_OK))
		printf("warn: do not have %s\n", path);
	else if (load(path))
		puts("err: ncu_load_param");
	else
		use_values();
	pthread_mutex_unlock(&lock);
	return 0;
}

static uint32_t picture_size(void)
{
	return (uint32_t)(ncu.width * ncu.height * 3) / 2;
}

static int sta_stride(void)
{
	return ncu.sta_line * (((uint32_t)ncu.height + STA_BLOCK - 1) / STA_BLOCK + 1);
}

int ncu_hal_buf_size(void)
{
	return picture_size() + sta_stride() * STA_PICTURES;
}

/* first the last picture, then the statistics */
int ncu_hal_buf_init(uint32_t vaddr, uint32_t paddr, uint32_t size)
{
	uint32_t uv = paddr + ncu.width * ncu.height;
	uint32_t sta = picture_size();

	/* the original goes on without addresses */
	if (size < (uint32_t)ncu_hal_buf_size()) {
		printf("%s,%d: ncu buf too small\n", "ncu_all_buf_alloc", __LINE__);
		return -1;
	}
	pthread_mutex_lock(&lock);
	ncu.sta_stride = sta_stride();
	ncu.sta = (const uint8_t *)(uintptr_t)(vaddr + sta);
	ncu_write(REF0_Y, paddr);
	ncu_write(REF0_UV, uv);
	ncu_write(REF1_Y, paddr);
	ncu_write(REF1_UV, uv);
	ncu_write(STA_LAST, STA_PICTURES - 1);
	ncu_write(STA_STRIDE(0), ncu.sta_stride);
	ncu_write(STA_ADDR(0), paddr + sta);
	ncu_write(STA_ADDR(1), 0);
	ncu_write(STA_ADDR(2), 0);
	pthread_mutex_unlock(&lock);
	return 0;
}

/* the original does this without a lock while the ISP's thread may set values */
int ncu_ctrl_bypass(int on)
{
	uint32_t top = 0;

	pthread_mutex_lock(&lock);
	if (!on) {
		top = ncu_filter_top(&filter, ncu_read(NCU_TOP));
		ncu_write(NCU_CTRL, ncu_read(NCU_CTRL) | 2);
	}
	ncu_write(NCU_TOP, top);
	ncu_write(NCU_UPDATE, NCU_UPDATE_ON);
	pthread_mutex_unlock(&lock);
	return 0;
}

int ncu_ctrl_update(uint32_t gain)
{
	pthread_mutex_lock(&lock);
	if (!loaded)
		puts("warn: ncu param do not inited");
	else if (!(filter.flags & NCU_FIXED))
		update(gain);
	pthread_mutex_unlock(&lock);
	return 0;
}

int ncu_ctrl_update_mode(int mode)
{
	pthread_mutex_lock(&lock);
	night = mode;
	use_values();
	pthread_mutex_unlock(&lock);
	return 0;
}

int ncu_get_frame_info(struct ncu_frame_info *info)
{
	info->width = ncu.width;
	info->height = ncu.height;
	info->block = STA_BLOCK;
	info->stride = ncu.sta_line;
	info->size = ncu.sta_stride - ncu.sta_line;
	info->r18 = 0;
	return 0;
}

int ncu_get_sta_data(int frame, void *stats)
{
	int i, ret = -1;

	if (!stats) {
		printf("error(%s, %d): ptr data is null, frame_num = %d\n", __func__, __LINE__, frame);
		return -1;
	}
	pthread_mutex_lock(&lock);
	/* the original does not look whether there is memory */
	for (i = 0; ncu.sta && i < STA_PICTURES; i++) {
		const uint8_t *sta = ncu.sta + i * ncu.sta_stride;

		if (*(const volatile int32_t *)sta != frame)
			continue;
		if (g_frame_get_sta_flag == 1)
			memcpy(stats, sta + ncu.sta_line, ncu.sta_stride - ncu.sta_line);
		ret = 0;
		break;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}
#endif
