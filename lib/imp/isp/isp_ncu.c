// SPDX-License-Identifier: MIT
/*
 * T30: who reduces the noise over time. Some versions of the chip have the
 * NCU, a unit between the ISP and the encoder. /etc/sensor/ncu_<sensor>.bin
 * says how the two share the work; without that file the ISP does it alone.
 */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "isp.h"

#ifdef ISP_HAS_NCU

/* get_cpu_id(): the versions with an NCU */
#define CPU_NCU_FIRST	6
#define CPU_NCU_LAST	11

/* ispdev.ncu_mode */
enum {
	NCU_ALWAYS,		/* the ISP never */
	NCU_BY_NIGHT,		/* the ISP by day */
	NCU_NEVER,
};

#define ISP_TOP_REG	0x13380040
#define ISP_TOP_NO_TEMPER 0x400		/* switches off that part of the ISP */

#define NCU_BIN_VERSION	1

/* the size of the picture as the sensor sends it */
static unsigned int sensor_width, sensor_height;
static size_t buf_size;		/* of dev->ncubuf */
static int temper_wanted;	/* tuning is on and the ISP is to do it */
static uint32_t temper_paddr;	/* what the driver has */

int isp_has_ncu(void)
{
	return get_cpu_id() >= CPU_NCU_FIRST && get_cpu_id() <= CPU_NCU_LAST;
}

void isp_ncu_sensor_size(unsigned int width, unsigned int height)
{
	sensor_width = width;
	sensor_height = height;
}

/* the mode that the file asks for, -1 when it cannot be read */
static int read_mode(const char *sensor)
{
	uint32_t head[2] = { 0 };	/* the first one is not used */
	char path[64];
	unsigned int mode;
	FILE *f;

	/* the name may fill its 32 bytes */
	snprintf(path, sizeof(path) - 1, "/etc/sensor/ncu_%.32s.bin", sensor);
	if (access(path, R_OK)) {
		printf("warn: do not have %s, try to use temper\n", path);
		return NCU_NEVER;
	}
	f = fopen(path, "r");
	if (!f) {
		puts("err: fopen fp err");
		return -1;
	}
	if (fread(&head[0], sizeof(head[0]), 1, f) != 1 ||
	    fread(&head[1], sizeof(head[1]), 1, f) != 1) {
		printf("error: ncubin file %s, read error %s\n", path, strerror(errno));
		/* the original leaves it open */
		fclose(f);
		return -1;
	}
	fclose(f);
	printf("flags = 0x%x\n", head[1]);
	if (head[1] >> 24 != NCU_BIN_VERSION) {
		puts("error: nuc parameter version is not correct");
		ISP_LOG_AT(LOG_ERROR, "IMP_ISP_EnableSensor", __LINE__,
			   "error: nuc parameter version is not correct\n");
		assert(0);
	}
	mode = head[1] >> 16 & 3;
	if (mode > NCU_NEVER) {
		printf("error: do not support this 3d mode %d\n", mode);
		return -1;
	}
	return mode;
}

/*
 * The memory that the NCU or the ISP keeps the last picture in. What is there
 * already is used again: the hardware has its address.
 */
static int get_buffer(struct ispdev *dev, size_t size, const char *func, int line)
{
	IMPAlloc *alloc;

	if (dev->ncubuf && buf_size >= size)
		return 0;
	alloc = malloc(sizeof(*alloc));
	if (!alloc) {
		printf("error(%s,%d): maloc err\n", func, line);
		return -1;
	}
	if (IMP_Alloc(alloc, size, "ncubuf")) {
		printf("error(%s,%d): IMP_Alloc\n", func, line);
		free(alloc);
		return -1;
	}
	isp_buffer_free(&dev->ncubuf);
	dev->ncubuf = alloc;
	buf_size = size;
	return 0;
}

static int temper_start(struct ispdev *dev, const char *func, int line)
{
	const struct isp_temper temper = { .mode = TEMPER_AUTO };
	uint32_t paddr = dev->ncubuf->paddr;
	uint32_t before = temper_paddr;

	if (isp_tuning_ctrl(dev, TUNING_SET, CID_TEMPER_BUF, 0, &paddr)) {
		printf("%s,%d: IMAGE_TUNING_CID_TEMPER_BUF error\n", func, line);
		return -1;
	}
	temper_paddr = dev->ncubuf->paddr;
	/* another buffer only: the user may have changed the rest */
	if (before)
		return 0;
	if (IMP_ISP_Tuning_SetTemperDnsAttr(&temper)) {
		ISP_LOG_AT(LOG_ERROR, func, line, "IMP_ISP_Tuning_SetTemperDnsCtl error !\n");
		return -1;
	}
	isp_tuning_data.strength_unknown = 1;
	return 0;
}

/* before the streams start; isp_size: the picture behind the ISP, 0 if as before it */
int isp_ncu_start(struct ispdev *dev, uint32_t isp_size, const char *func, int line)
{
	unsigned int width = isp_size >> 16, height = isp_size & 0xffff;
	unsigned int lines = sensor_height;
	int mode = NCU_ALWAYS;
	size_t size;

	if (!width) {
		width = sensor_width;
		height = sensor_height;
	}
	ISP_LOG_AT(LOG_DEBUG, func, line, "sensor:%s, isp widht = %d, isp height = %d\n",
		   dev->sensor.name, width, height);
	if (!isp_has_ncu()) {
		dev->ncu_mode = NCU_ALWAYS;
		return 0;
	}
	mode = read_mode(dev->sensor.name);
	/* nobody reduces the noise then, but there is a picture */
	if (mode < 0)
		return 0;
	if (mode == NCU_ALWAYS) {
		if (ncu_hal_init(dev->sensor.name, width, height))
			goto no_ncu;
		size = ncu_hal_buf_size();
		if (get_buffer(dev, size, func, line))
			return -1;
	} else {
		/*
		 * NCU_NEVER: the original takes the width for the height too;
		 * a picture that is higher than wide needs more than that
		 */
		if (mode == NCU_NEVER && lines < sensor_width)
			lines = sensor_width;
		size = sensor_width * lines * 4;
		if (get_buffer(dev, size, func, line))
			return -1;
		if (mode == NCU_BY_NIGHT && ncu_hal_init(dev->sensor.name, width, height))
			goto no_ncu;
	}
	if (mode != NCU_NEVER) {
		if (ncu_hal_buf_init(dev->ncubuf->vaddr, dev->ncubuf->paddr, size)) {
			printf("error(%s,%d): ncu_hal_buf_init\n", func, line);
			return -1;
		}
		ncu_ctrl_bypass(mode == NCU_BY_NIGHT);
	}
	dev->ncu_mode = mode;
	/* the memory of the last time is gone, but the driver has its address */
	if (mode != NCU_ALWAYS && temper_wanted && dev->tuning &&
	    temper_paddr != dev->ncubuf->paddr)
		return temper_start(dev, func, line);
	return 0;
no_ncu:
	ISP_LOG_AT(LOG_ERROR, func, line, "Failed to alloc framesource!\n");
	return -1;
}

/* at the end of EnableTuning */
int isp_ncu_tuning(struct ispdev *dev, const char *func, int line)
{
	temper_paddr = 0;
	temper_wanted = dev->ncu_mode != NCU_ALWAYS;
	if (!temper_wanted) {
		denoise_by_encoder = 1;
		return 0;
	}
	/* while the sensor is off there is none; the original gives what it freed */
	return dev->ncubuf ? temper_start(dev, func, line) : 0;
}

static void isp_temper_off(int off)
{
	uint32_t top;

	if (read_reg_32(ISP_TOP_REG, &top))
		return;
	write_reg_32(ISP_TOP_REG, off ? top | ISP_TOP_NO_TEMPER : top & ~ISP_TOP_NO_TEMPER);
}

/* before the driver changes to the day */
void isp_ncu_day(struct ispdev *dev)
{
	if (dev->ncu_mode != NCU_BY_NIGHT)
		return;
	ncu_ctrl_bypass(1);
	denoise_by_encoder = 0;
	isp_temper_off(0);
}

/* after the driver has changed */
void isp_ncu_changed(struct ispdev *dev, int mode)
{
	if (mode == 1 && dev->ncu_mode == NCU_BY_NIGHT) {
		isp_temper_off(1);
		denoise_by_encoder = 1;
		ncu_ctrl_bypass(0);
		if (isp_has_ncu())
			ncu_ctrl_update_mode(1);
	}
	if (dev->ncu_mode == NCU_ALWAYS && isp_has_ncu())
		ncu_ctrl_update_mode(mode);
}

/* once a second: the values for the present gain */
int isp_ncu_update(uint32_t gain)
{
	struct ispdev *dev = gISPdev;

	return dev && dev->ncu_mode != NCU_NEVER ? ncu_ctrl_update(gain) : 0;
}
#endif
