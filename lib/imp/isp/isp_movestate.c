// SPDX-License-Identifier: MIT
/*
 * "Move state": while the camera turns, another set of values for noise
 * reduction and exposure, read from /etc/sensor/<sensor>move.txt.
 */
#include <stdio.h>
#include <string.h>

#include "isp.h"

/*
 * CID_IMAGE_ATTR: many settings at once. The drivers of T23 and T31 no longer
 * have it. A byte that says whether a value is set stands before or after it.
 */
#define IMAGE_ATTR_SIZE		0x70

enum { MOVE_VALUES = 14 };

static int move[MOVE_VALUES];
/* where the values of the file go, and which one by day and by night */
static const struct {
	uint8_t offset, day, night;
} move_map[] = {
	{ 0x2e, 0, 1 },
	{ 0x2d, 2, 4 }, { 0x2c, 3, 5 },
	{ 0x24, 6, 8 }, { 0x23, 7, 9 },
	{ 0x27, 10, 12 }, { 0x26, 11, 13 },
};

/* marks of the values that EnableMovestate sets, and more at day */
static const uint8_t marks[] = { 0x0b, 0x47, 0x65, 0x63, 0x64, 0x5a, 0x5b, 0x5d, 0x5e };
static const uint8_t marks_day[] = { 0x52, 0x0a, 0x46, 0x62 };
/* those of the values that DisableMovestate sets back */
static const uint8_t marks_back[] = { 0x47, 0x52, 0x46, 0x65, 0x63, 0x64, 0x5a, 0x5b, 0x5d, 0x5e };

static uint8_t saved[IMAGE_ATTR_SIZE] __attribute__((aligned(4)));
static int saved_mode;

void isp_movestate_load(const char *sensor)
{
	char path[64];
	FILE *f;

	memset(saved, 0, sizeof(saved));
	saved_mode = 0;
	memset(move, 0, sizeof(move));
	/* the name may fill its 32 bytes */
	snprintf(path, sizeof(path), "/etc/sensor/%.32smove.txt", sensor);
	f = fopen(path, "r");
	if (!f)
		return;
	for (int i = 0; i < MOVE_VALUES; i++)
		if (fscanf(f, " %02x", (unsigned int *)&move[i]) != 1)
			break;
	fclose(f);
}

static void set_marks(uint8_t *attr, const uint8_t *list, size_t n)
{
	while (n--)
		attr[*list++] = 1;
}

static int image_attr(struct ispdev *dev, int sensor, int dir, void *attr)
{
	uint32_t val = (uintptr_t)attr;

	return isp_tuning_ctrl(dev, dir, CID_IMAGE_ATTR, sensor, &val);
}

/* the frames of the sensor in the time that 30 take, for the day */
static void move_day(uint8_t *attr)
{
	unsigned int den = saved[0x21] * saved[0x1d] / 30;
	uint16_t time;

	/* no rate known: the original divides by 0 */
	attr[0x2b] = (den ? saved[0x20] * saved[0x1c] / den : 0) + 1;
	memcpy(&time, saved + 0x1a, sizeof(time));
	time = time * 3 / 5;
	memcpy(attr + 0x1a, &time, sizeof(time));
	set_marks(attr, marks_day, sizeof(marks_day));
}

static int move_enable(int sensor, int (*get_mode)(int *), const char *func, int line)
{
	uint8_t attr[IMAGE_ATTR_SIZE] __attribute__((aligned(4))) = { 0 };
	struct ispdev *dev = gISPdev;
	int mode;

	if (isp_tuning_check(NULL, 0, func, line))
		return -1;
	pthread_mutex_lock(&isp_mode_mutex);
	if (get_mode(&mode)) {
		ISP_LOG_AT(LOG_ERROR, func, line,
			   "%s(%d),IMP_ISP_Tuning_GetISPRunningMode is failed!\n", func, line);
		saved_mode = -1;
		goto out;
	}
	saved_mode = mode;
	memset(saved, 0, sizeof(saved));
	if (image_attr(dev, sensor, TUNING_GET, saved)) {
		ISP_LOG_AT(LOG_ERROR, func, line, "%s(%d)\n", func, line);
		goto out;
	}
	for (size_t i = 0; i < sizeof(move_map) / sizeof(move_map[0]); i++)
		attr[move_map[i].offset] = move[mode ? move_map[i].night : move_map[i].day];
	if (!mode)
		move_day(attr);
	set_marks(attr, marks, sizeof(marks));
	if (image_attr(dev, sensor, TUNING_SET, attr))
		ISP_LOG_AT(LOG_ERROR, func, line, "%s(%d)\n", func, line);
out:
	pthread_mutex_unlock(&isp_mode_mutex);
	return 0;
}

static int move_disable(int sensor, int (*get_mode)(int *), const char *func, int line)
{
	struct ispdev *dev = gISPdev;
	int mode;

	if (isp_tuning_check(NULL, 0, func, line))
		return -1;
	pthread_mutex_lock(&isp_mode_mutex);
	if (get_mode(&mode)) {
		ISP_LOG_AT(LOG_ERROR, func, line,
			   "%s(%d),IMP_ISP_Tuning_GetISPRunningMode is failed!\n", func, line);
	} else if (mode == saved_mode) {
		set_marks(saved, marks_back, sizeof(marks_back));
		if (image_attr(dev, sensor, TUNING_SET, saved))
			ISP_LOG_AT(LOG_ERROR, func, line, "%s(%d)\n", func, line);
	}
	pthread_mutex_unlock(&isp_mode_mutex);
	IMP_Encoder_RequestIDR(0);
	return 0;
}

/* the two sensors share what is saved, as in the original */
#define MOVESTATE(sec, sensor)							\
int IMP_ISP_Tuning_EnableMovestate##sec(void)					\
{										\
	return move_enable(sensor, IMP_ISP_Tuning_GetISPRunningMode##sec, __func__, __LINE__);	\
}										\
										\
int IMP_ISP_Tuning_DisableMovestate##sec(void)					\
{										\
	return move_disable(sensor, IMP_ISP_Tuning_GetISPRunningMode##sec, __func__, __LINE__);	\
}

MOVESTATE(, 0)
SECOND(MOVESTATE(_Sec, 1))
