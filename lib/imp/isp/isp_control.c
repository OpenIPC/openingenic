// SPDX-License-Identifier: MIT
/* Switching tuning on and off, and the controls that V4L2 has too. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "map.h"		/* ../../small/src/common, never mmap() itself */
#include <unistd.h>

#include "isp.h"
#include "isp_use.h"

struct isp_use isp_use = { .lock = PTHREAD_MUTEX_INITIALIZER };
struct isp_tuning isp_tuning_data;

#define REGS_BASE	0x13380000
#define REGS_SIZE	0x1b000
#define MASK_FILE	"/tmp/isp_tuning_func"

static const unsigned long ctrl_get_cmd[] = { VIDIOC_G_CTRL_, VIDIOC_G_CTRL_SEC };
static const unsigned long ctrl_set_cmd[] = { VIDIOC_S_CTRL_, VIDIOC_S_CTRL_SEC };

/*
 * SetContrast and SetSharpness keep what the user wants; the internal
 * functions may override it for a while (mode 1) and come back (mode 0).
 */
static uint8_t user_contrast[ISP_SENSORS] = { [0 ... ISP_SENSORS - 1] = 0x80 };
static uint8_t user_sharpness[ISP_SENSORS] = { [0 ... ISP_SENSORS - 1] = 0x80 };
enum { FROM_USER, OVERRIDE, SET_USER };
static int user_mode = 2;

/* the tuning of an open device in working state, else NULL */
static struct isp_tuning *tuning_running(void)
{
	struct ispdev *dev = gISPdev;

	return dev && dev->tuning_state == TUNING_RUN ? dev->tuning : NULL;
}

static struct isp_tuning *tuning_or_log(const char *func, int line)
{
	struct ispdev *dev = gISPdev;

	if (!dev || !dev->tuning) {
		ISP_LOG_AT(LOG_ERROR, func, line, "%s(%d), tuning is NULL\n", func, line);
		return NULL;
	}
	if (dev->tuning_state != TUNING_RUN) {
		ISP_LOG_AT(LOG_ERROR, func, line,
			   "%s(%d), ispdev->tuning_state is ISPDEV_STATE_RUN\n", func, line);
		return NULL;
	}
	return &isp_tuning_data;
}

static int ctrl_set(int sensor, uint32_t id, uint32_t value)
{
	struct isp_ctrl ctrl = { id, value };

	return isp_tuning_ioctl(gISPdev, ctrl_set_cmd[sensor], &ctrl);
}

static int ctrl_get(int sensor, uint32_t id, uint32_t *value)
{
	struct isp_ctrl ctrl = { id, -1 };
	int ret = isp_tuning_ioctl(gISPdev, ctrl_get_cmd[sensor], &ctrl);

	if (!ret)
		*value = ctrl.value;
	return ret;
}

static int ctrl_set_log(int sensor, uint32_t id, uint32_t value, uint8_t *cache,
			const char *func, int line)
{
	int ret = ctrl_set(sensor, id, value);

	if (ret < 0)
		ISP_LOG_AT(LOG_ERROR, func, line, "%s(%d), set VIDIOC_S_CTRL failed\n", func, line);
	else if (cache)
		*cache = value;
	return ret;
}

#define SET_CTRL8(name, sensor, id, field)					\
int name(uint8_t value)								\
{										\
	struct isp_tuning *tuning = tuning_or_log(__func__, __LINE__);		\
										\
	if (!tuning)								\
		return -1;							\
	return ctrl_set_log(sensor, id, value, &tuning->field[sensor], __func__, __LINE__);	\
}

#define GET_CTRL8(name, sensor, id, field)					\
int name(uint8_t *value)							\
{										\
	struct isp_tuning *tuning = tuning_running();				\
	uint32_t val;								\
	int ret;								\
										\
	if (!tuning || !value)							\
		return -1;							\
	ret = ctrl_get(sensor, id, &val);					\
	if (!ret)								\
		*value = tuning->field[sensor] = val;				\
	return ret;								\
}

SET_CTRL8(IMP_ISP_Tuning_SetBrightness, 0, CID_BRIGHTNESS, brightness)
SECOND(SET_CTRL8(IMP_ISP_Tuning_SetBrightness_Sec, 1, CID_BRIGHTNESS, brightness))
GET_CTRL8(IMP_ISP_Tuning_GetBrightness, 0, CID_BRIGHTNESS, brightness)
SECOND(GET_CTRL8(IMP_ISP_Tuning_GetBrightness_Sec, 1, CID_BRIGHTNESS, brightness))
SET_CTRL8(IMP_ISP_Tuning_SetSaturation, 0, CID_SATURATION, saturation)
SECOND(SET_CTRL8(IMP_ISP_Tuning_SetSaturation_Sec, 1, CID_SATURATION, saturation))
GET_CTRL8(IMP_ISP_Tuning_GetSaturation, 0, CID_SATURATION, saturation)
SECOND(GET_CTRL8(IMP_ISP_Tuning_GetSaturation_Sec, 1, CID_SATURATION, saturation))

/* 1: send *value to the driver; 0: only kept; -1: no such mode */
static int user_or_override(uint8_t *user, uint8_t *value, int mode)
{
	switch (mode) {
	case SET_USER:
		*user = *value;
		return user_mode != OVERRIDE;
	case OVERRIDE:
		user_mode = OVERRIDE;
		return 1;
	case FROM_USER:
		*value = *user;
		user_mode = SET_USER;
		return 1;
	}
	return -1;
}

static int unsupported_mode(const char *func, int line)
{
	ISP_LOG_AT(LOG_ERROR, func, line, "%s(%d), We do not support this mode\n", func, line);
	return -1;
}

static int unsupported_sharpness_mode(const char *func, int line)
{
	(void)func, (void)line;
	puts("We do not support this mode");
	return -1;
}

#define SET_CTRL_MODE(name, sensor, id, field, unsupported)			\
int name(uint8_t value, int mode)						\
{										\
	struct isp_tuning *tuning = tuning_or_log(__func__, __LINE__);		\
										\
	if (!tuning)								\
		return -1;							\
	switch (user_or_override(&user_##field[sensor], &value, mode)) {	\
	case 0:									\
		return 0;							\
	case -1:								\
		return unsupported(__func__, __LINE__);				\
	}									\
	return ctrl_set_log(sensor, id, value, &tuning->field[sensor], __func__, __LINE__);	\
}

#define GET_CTRL_USER(name, sensor, field)					\
int name(uint8_t *value)							\
{										\
	struct isp_tuning *tuning = tuning_running();				\
										\
	if (!tuning || !value)							\
		return -1;							\
	*value = tuning->field[sensor] = user_##field[sensor];			\
	return 0;								\
}

SET_CTRL_MODE(IMP_ISP_Tuning_SetContrast_internal, 0, CID_CONTRAST, contrast, unsupported_mode)
SECOND(SET_CTRL_MODE(IMP_ISP_Tuning_SetContrast_internal_Sec, 1, CID_CONTRAST, contrast, unsupported_mode))
SET_CTRL_MODE(IMP_ISP_Tuning_SetSharpness_internal, 0, CID_SHARPNESS, sharpness, unsupported_sharpness_mode)
SECOND(SET_CTRL_MODE(IMP_ISP_Tuning_SetSharpness_internal_Sec, 1, CID_SHARPNESS, sharpness, unsupported_sharpness_mode))
GET_CTRL_USER(IMP_ISP_Tuning_GetContrast, 0, contrast)
SECOND(GET_CTRL_USER(IMP_ISP_Tuning_GetContrast_Sec, 1, contrast))
GET_CTRL_USER(IMP_ISP_Tuning_GetSharpness, 0, sharpness)
SECOND(GET_CTRL_USER(IMP_ISP_Tuning_GetSharpness_Sec, 1, sharpness))

#define SET_CTRL_USER(name, sec)						\
int name##sec(uint8_t value)							\
{										\
	return name##_internal##sec(value, SET_USER);				\
}

SET_CTRL_USER(IMP_ISP_Tuning_SetContrast, )
SECOND(SET_CTRL_USER(IMP_ISP_Tuning_SetContrast, _Sec))
SET_CTRL_USER(IMP_ISP_Tuning_SetSharpness, )
SECOND(SET_CTRL_USER(IMP_ISP_Tuning_SetSharpness, _Sec))

#if ISP_GEN >= 3
#define SET_FLIP(name, sensor, id)						\
int name(int on)								\
{										\
	int ret;								\
										\
	if (!tuning_or_log(__func__, __LINE__))					\
		return -1;							\
	ret = ctrl_set_log(sensor, id, on, NULL, __func__, __LINE__);		\
	set_framesource_changewait_cnt();					\
	return ret;								\
}

SET_FLIP(IMP_ISP_Tuning_SetISPHflip, 0, CID_HFLIP)
SET_FLIP(IMP_ISP_Tuning_SetISPVflip, 0, CID_VFLIP)
#endif

#define GET_FLIP(name, sensor, id)						\
int name(int *on)								\
{										\
	if (!tuning_running() || !on)						\
		return -1;							\
	return ctrl_get(sensor, id, (uint32_t *)on);				\
}

GET_FLIP(IMP_ISP_Tuning_GetISPHflip, 0, CID_HFLIP)
GET_FLIP(IMP_ISP_Tuning_GetISPVflip, 0, CID_VFLIP)

#define ANTIFLICKER_MAX	2	/* off, 50 Hz, 60 Hz */

static int set_antiflicker(int sensor, int attr)
{
	struct isp_tuning *tuning = tuning_running();
	int ret;

	if (!tuning)
		return -1;
	if (tuning->antiflicker[sensor] == attr)
		return 0;
	if (attr < 0 || attr > ANTIFLICKER_MAX)
		return -1;
	ret = ctrl_set(sensor, CID_POWER_LINE, attr);
	if (!ret)
		tuning->antiflicker[sensor] = attr;
	return ret;
}

static int get_antiflicker(int sensor, int *attr)
{
	struct isp_tuning *tuning = tuning_running();
	uint32_t val;
	int ret;

	if (!tuning || !attr)
		return -1;
	ret = ctrl_get(sensor, CID_POWER_LINE, &val);
	if (ret)
		return ret;
	if (val > ANTIFLICKER_MAX)
		return -1;
	*attr = tuning->antiflicker[sensor] = val;
	return 0;
}

#define ANTIFLICKER(sec, sensor)						\
int IMP_ISP_Tuning_SetAntiFlickerAttr##sec(int attr)				\
{										\
	return set_antiflicker(sensor, attr);					\
}										\
										\
int IMP_ISP_Tuning_GetAntiFlickerAttr##sec(int *attr)				\
{										\
	return get_antiflicker(sensor, attr);					\
}

ANTIFLICKER(, 0)
SECOND(ANTIFLICKER(_Sec, 1))

static int set_once(uint32_t id, int value, int *cache)
{
	int ret;

	if (*cache == value)
		return 0;
	ret = ctrl_set(0, id, value);
	if (!ret)
		*cache = value;
	return ret;
}

int IMP_ISP_Tuning_SetISPProcess(int mode)
{
	struct isp_tuning *tuning = tuning_running();

	return tuning ? set_once(CID_ISP_PROCESS, mode, &tuning->isp_process) : -1;
}

int IMP_ISP_Tuning_SetFWFreeze(int mode)
{
	struct isp_tuning *tuning = tuning_running();

	return tuning ? set_once(CID_FW_FREEZE, mode, &tuning->fw_freeze) : -1;
}

int IMP_ISP_Tuning_SetShading(int en)
{
	int ret;

	if (!tuning_running())
		return -1;
	ret = ctrl_set(0, CID_SHADING, en);
	printf("##### %s,%s,%d en = %d, ret = %d\n", __FILE__, __func__, __LINE__, en, ret);
	return ret;
}

#if ISP_GEN == 0
int IMP_ISP_Tuning_SetISPBypass(int enable)
{
	if (!gISPdev) {
		ISP_ERR("get_ispdev error !\n");
		return -1;
	}
	if (ctrl_set(0, CID_ISP_PROCESS, enable)) {
		ISP_ERR("VIDIOC_S_CTRL error !\n");
		return -1;
	}
	return 0;
}
#else
/* the parts of the driver are taken apart and put together in another way */
static int links_off(const char *func, int line)
{
	struct ispdev *dev = gISPdev;
	int link = -1;

	if (!dev) {
		ISP_LOG_AT(LOG_ERROR, func, line, "get_ispdev error !\n");
		return -1;
	}
	if (ioctl(dev->fd, VIDIOC_LINKS_STREAMOFF, 0)) {
		ISP_LOG_AT(LOG_ERROR, func, line, "Failed to DISABLE links!\n");
		return -1;
	}
	if (ioctl(dev->fd, VIDIOC_DESTROY_LINKS, &link)) {
		ISP_LOG_AT(LOG_ERROR, func, line, "Failed to destroy links!\n");
		return -1;
	}
	return 0;
}

static int links_on(int link, const char *func, int line)
{
	if (ioctl(gISPdev->fd, VIDIOC_CREATE_LINKS, &link)) {
		ISP_LOG_AT(LOG_ERROR, func, line, "Failed to create links!\n");
		return -1;
	}
	if (ioctl(gISPdev->fd, VIDIOC_LINKS_STREAMON, 0)) {
		ISP_LOG_AT(LOG_ERROR, func, line, "Failed to enable links!\n");
		return -1;
	}
	return 0;
}

enum { LINKS_NORMAL, LINKS_NO_ISP, LINKS_LDC };

int IMP_ISP_Tuning_SetISPBypass(int enable)
{
	int link = enable ? LINKS_NORMAL : LINKS_NO_ISP;

	if (links_off(__func__, __LINE__))
		return -1;
	if (ctrl_set(0, CID_ISP_PROCESS, enable)) {
		ISP_ERR("VIDIOC_S_CTRL error !\n");
		return -1;
	}
	return links_on(link, __func__, __LINE__);
}
#endif

#if ISP_GEN == 1
/* the correction of the lens has a unit of its own */
int IMP_ISP_Tuning_SetISPLDC(int enable)
{
	if (links_off(__func__, __LINE__))
		return -1;
	return links_on(enable ? LINKS_LDC : LINKS_NORMAL, __func__, __LINE__);
}
#endif

/* -------------------------------- frame rate ------------------------------- */

/* what is kept is shared by the sensors */
static int set_fps(struct ispdev *dev, int sensor, uint32_t num, uint32_t den)
{
	uint32_t val = num << 16 | den;
	int ret = isp_tuning_ctrl(dev, TUNING_SET, CID_FPS, sensor, &val);

	if (ret)
		return ret;
	isp_tuning_data.fps_num = num;
	isp_tuning_data.fps_den = den;
	set_framesource_fps(num, den);
#if ISP_GEN >= 3
	isp_ae_algo_notify(dev, 0, NULL);
#endif
	return 0;
}

static int get_fps(struct ispdev *dev, int sensor)
{
	uint32_t val = 0;
	int ret = isp_tuning_ctrl(dev, TUNING_GET, CID_FPS, sensor, &val);

	if (ret)
		return ret;
	isp_tuning_data.fps_num = val >> 16;
	isp_tuning_data.fps_den = val & 0xffff;
	set_framesource_fps(isp_tuning_data.fps_num, isp_tuning_data.fps_den);
	return 0;
}

#define SENSOR_FPS(sec, sensor)							\
int IMP_ISP_Tuning_SetSensorFPS##sec(uint32_t num, uint32_t den)		\
{										\
	struct ispdev *dev = gISPdev;						\
										\
	if (!dev || !dev->tuning) {						\
		ISP_ERR("get_ispdev error !\n");				\
		return -1;							\
	}									\
	return set_fps(dev, sensor, num, den);					\
}										\
										\
int IMP_ISP_Tuning_GetSensorFPS##sec(uint32_t *num, uint32_t *den)		\
{										\
	struct ispdev *dev = gISPdev;						\
	int ret;								\
										\
	if (!dev || !dev->tuning || !num || !den) {				\
		ISP_ERR("get_ispdev error !\n");				\
		return -1;							\
	}									\
	ret = get_fps(dev, sensor);						\
	if (ret)								\
		return ret;							\
	*num = isp_tuning_data.fps_num;						\
	*den = isp_tuning_data.fps_den;						\
	return 0;								\
}

SENSOR_FPS(, 0)
SECOND(SENSOR_FPS(_Sec, 1))

/* --------------------------------- on, off -------------------------------- */

/* 0, 1: no /dev/mem, 2: no mapping */
static int map_regs(struct ispdev *dev)
{
	dev->mem_fd = open("/dev/mem", O_RDWR | O_DSYNC);
	if (dev->mem_fd < 0)
		return 1;
	dev->regs = map_file(REGS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, dev->mem_fd, REGS_BASE);
	/* the original only looks for NULL */
	if (dev->regs == MAP_FAILED) {
		dev->regs = NULL;
		close(dev->mem_fd);
		dev->mem_fd = 0;
		return 2;
	}
	return 0;
}

static void write_mask_file(void)
{
	/* always 32 bytes; none of the stack */
	char buf[32] = "";
	FILE *f;

	sprintf(buf, "0x%08x\n", isp_tuning_deamon_mask());
	f = fopen(MASK_FILE, "w+");
	if (!f)
		return;
	fwrite(buf, 1, sizeof(buf), f);
	fclose(f);
}

int IMP_ISP_EnableTuning(void)
{
	struct ispdev *dev = gISPdev;
	uint8_t val;

	if (!dev)
		return -1;
	if (dev->tuning)
		return 0;
	strcpy(dev->tuning_name, ISP_TUNING_NODE);
	dev->tuning_fd = open(dev->tuning_name, O_RDWR | O_CLOEXEC, 0);
	if (dev->tuning_fd < 0) {
		ISP_ERR("Cannot open %s\n", dev->tuning_name);
		return -1;
	}
	memset(&isp_tuning_data, 0, sizeof(isp_tuning_data));
	dev->tuning = &isp_tuning_data;
	dev->tuning_state = TUNING_RUN;
	switch (map_regs(dev)) {
	case 1:
		ISP_ERR("Failed to open %s\n", "/dev/mem");
		break;
	case 2:
		ISP_ERR("Failed to mmap isp base addr\n");
		break;
	}
	get_fps(dev, 0);
	memcpy(isp_tuning_data.contrast, user_contrast, sizeof(user_contrast));
	IMP_ISP_Tuning_GetSharpness(&val);
	IMP_ISP_Tuning_GetBrightness(&val);
	IMP_ISP_Tuning_GetSaturation(&val);

	isp_tuning_deamon_init();
	for (int i = 0; i < ISP_DAEMON_JOBS; i++)
		isp_tuning_deamon_func_add(isp_daemon_jobs[i].name, isp_daemon_jobs[i].func);
	write_mask_file();
	isp_movestate_load(dev->sensor.name);
#ifdef ISP_HAS_NCU
	return isp_ncu_tuning(dev, __func__, __LINE__);
#else
	return 0;
#endif
}

int IMP_ISP_DisableTuning(void)
{
	struct ispdev *dev = gISPdev;
	void *regs;
	int fd;

	if (!dev)
		return 0;
	/* first, as the thread uses all that goes away here */
	for (int i = ISP_DAEMON_JOBS - 1; i >= 0; i--)
		isp_tuning_deamon_func_del(isp_daemon_jobs[i].name, isp_daemon_jobs[i].func);
	isp_tuning_deamon_deinit();
	pthread_mutex_lock(&isp_use.lock);
	fd = dev->tuning ? dev->tuning_fd : -1;
	regs = dev->regs;
	dev->tuning = NULL;
	dev->tuning_fd = -1;
	dev->regs = NULL;
	pthread_mutex_unlock(&isp_use.lock);
	isp_use_wait();
	if (fd >= 0)
		close(fd);
	if (regs) {
		munmap(regs, REGS_SIZE);
		close(dev->mem_fd);
		dev->mem_fd = 0;
	}
	dev->tuning_state = 0;
	return 0;
}
