// SPDX-License-Identifier: MIT
/* The device node of the ISP: opening it, sensors, buffers, switches. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "isp.h"

#define BIN_PATH_MAX	0x40
#define MSG_RUNNING	"Sensor is runing, please Call 'EmuISP_DisableSensor' firstly\n"

#define CPU_SMALL	11	/* get_cpu_id(): pictures up to this size */
#define SMALL_WIDTH	1280
#define SMALL_HEIGHT	960

struct ispdev *gISPdev;

#if ISP_GEN >= 3
/* the path of the tuning file, until a sensor is added */
static char *bin_path;
#endif

int IMP_ISP_Open(void)
{
	struct ispdev *dev;

	if (gISPdev)
		return 0;
	dev = calloc(1, sizeof(*dev));
	if (!dev) {
		ISP_ERR("Failed to alloc gISPdev!\n");
		return -1;
	}
	strcpy(dev->name, ISP_NODE);
	dev->fd = open(dev->name, O_RDWR | O_CLOEXEC, 0);
	if (dev->fd < 0) {
		ISP_ERR("Cannot open %s\n", dev->name);
		/* not kept: the next call would report success for it */
		free(dev);
		return -1;
	}
	/* no node yet; 0 would be a file of the application */
	dev->tuning_fd = -1;
	dev->state = ISP_OPEN;
	gISPdev = dev;
	ISP_LOG(LOG_DEBUG, "~~~~~~ %s[%d] ~~~~~~~\n", __func__, __LINE__);
	return 0;
}

int IMP_ISP_Close(void)
{
	struct ispdev *dev = gISPdev;

	if (!dev)
		return 0;
	if (dev->state >= ISP_RUN) {
		ISP_ERR("Failed to close, because sensor has been deleted!");
		return -1;
	}
	close(dev->fd);
	free(dev);
	gISPdev = NULL;
	return 0;
}

#if ISP_GEN >= 3
int IMP_ISP_SetDefaultBinPath(const char *path)
{
	struct ispdev *dev = gISPdev;

	if (!dev || !path) {
		ISP_ERR("[ %s:%d ] ISPDEV cannot open\n", __func__, __LINE__);
		return -1;
	}
	if (dev->state >= ISP_RUN) {
		ISP_ERR("[ %s:%d ] sensor is runing, please call 'emuisp_disablesensor' firstly\n",
			__func__, __LINE__);
		return -1;
	}
	if (strlen(path) >= BIN_PATH_MAX) {
		ISP_ERR("[ %s:%d ] path length exceeds upper limit!!!\n", __func__, __LINE__);
		return -1;
	}
	/* zeroed: the driver reads all of it */
	if (!bin_path)
		bin_path = calloc(1, BIN_PATH_MAX);
	if (!bin_path)
		return -1;
	/* not as a format */
	strcpy(bin_path, path);
	/* the tag is missing in the original too */
	imp_log_fun(LOG_INFO, IMP_Log_Get_Option(), 2,
		    "Bin file path set successfully.new bin path:%s\n",
		    __FILE__, __LINE__, __func__, "%s", bin_path);
	return 0;
}

int IMP_ISP_GetDefaultBinPath(char *path)
{
	struct ispdev *dev = gISPdev;
	char buf[BIN_PATH_MAX] = "";

	if (!dev || !path) {
		ISP_ERR("[ %s:%d ] ISPDEV cannot open\n", __func__, __LINE__);
		return -1;
	}
	if (!dev->state) {
		ISP_ERR(MSG_RUNNING);
		return -1;
	}
	if (ioctl(dev->fd, VIDIOC_GET_BIN_PATH, buf))
		return -1;
	/* the driver may leave no end */
	buf[BIN_PATH_MAX - 1] = '\0';
	memcpy(path, buf, sizeof(buf));
	imp_log_fun(LOG_INFO, IMP_Log_Get_Option(), 2,
		    "Bin file path get successfully.bin path:%s",
		    __FILE__, __LINE__, __func__, "%s", path);
	return 0;
}
#endif

/* the index of the sensor in the list of the driver, -1 if it is not there */
static int isp_find_sensor(struct ispdev *dev, const char *name)
{
	struct isp_input input = { 0 };
	int found = -1;

	for (; !ioctl(dev->fd, VIDIOC_ENUMINPUT_, &input); input.index++)
		if (!strncmp(name, input.name, sizeof(input.name)))
			found = input.index;
	return found;
}

void isp_buffer_free(IMPAlloc **buf)
{
	if (!*buf)
		return;
	IMP_Free(*buf, (*buf)->vaddr);
	free(*buf);
	*buf = NULL;
}

#if ISP_GEN >= 2
/*
 * Asks the driver how much memory it wants and gives it. On an error the
 * memory is freed, and so is the one of a sensor that was there before.
 */
static int isp_buffer_give(struct ispdev *dev, IMPAlloc **buf, struct isp_buf_info *info,
			   const char *name, unsigned long set, const char *set_error,
			   const char *func, int line)
{
	IMPAlloc *alloc;

	ISP_LOG_AT(LOG_INFO, func, line, "%s,%d: paddr = 0x%x, size = 0x%x\n",
		   func, line, info->paddr, info->size);
	alloc = malloc(sizeof(*alloc));
	if (!alloc) {
		printf("error(%s,%d): maloc err\n", func, line);
		return -1;
	}
	if (IMP_Alloc(alloc, info->size, name)) {
		printf("error(%s,%d): IMP_Alloc\n", func, line);
		free(alloc);
		return -1;
	}
	isp_buffer_free(buf);
	*buf = alloc;
	info->paddr = alloc->paddr;
	if (ioctl(dev->fd, set, info)) {
		ISP_LOG_AT(LOG_ERROR, func, line, set_error);
		isp_buffer_free(buf);
		return -1;
	}
	return 0;
}
#endif

#if ISP_GEN == 2
/* the driver answers to the selection with the size of the picture */
static int isp_check_resolution(uint32_t size, const char *func, int line)
{
	int width = size >> 16, height = size & 0xffff;
	int max_width = 0, max_height = 0;

	_get_encoder_max_resolution(&max_width, &max_height);
	if (get_cpu_id() == CPU_SMALL &&
	    (max_width > SMALL_WIDTH || max_height > SMALL_HEIGHT) &&
	    (width > SMALL_WIDTH || height > SMALL_HEIGHT)) {
		ISP_LOG_AT(LOG_ERROR, func, line,
			   "Error: width/height is too large!!!! frame->width = %d, frame->height = %d\n",
			   width, height);
		return -1;
	}
	ISP_LOG_AT(LOG_INFO, func, line,
		   "%s,%d: sensor_width = %d, sensor_height = %d, encoder_widht = %d, encoder_height = %d\n",
		   func, line, width, height, max_width, max_height);
	if (set_sensor_resolution(width, height) < 0) {
		ISP_LOG_AT(LOG_ERROR, func, line, "set_sensor_resolution failed\n");
		return -1;
	}
	return 0;
}
#endif

int IMP_ISP_AddSensor(IMPSensorInfo *info)
{
	struct ispdev *dev = gISPdev;
	struct isp_select sel;
	int index;
#if ISP_GEN >= 2
	struct isp_buf_info buf = { 0 };
	char name[32];
	int ret;
#endif

	if (!dev) {
		ISP_ERR("ISPDEV cannot open\n");
		return -1;
	}
	if (dev->state >= ISP_RUN) {
		ISP_ERR(MSG_RUNNING);
		return -1;
	}
	/* the driver gets NULL and refuses; the name would not be readable */
	if (ioctl(dev->fd, VIDIOC_REGISTER_SENSOR, info) || !info) {
		ISP_ERR("VIDIOC_REGISTER_SENSOR(%s) error!\n", info ? info->name : "(null)");
		return -1;
	}
#if ISP_GEN >= 3
	if (bin_path) {
		ret = ioctl(dev->fd, VIDIOC_SET_BIN_PATH, bin_path);
		free(bin_path);
		bin_path = NULL;
		if (ret)
			return ret;
	}
#endif
	index = isp_find_sensor(dev, info->name);
	if (index == -1) {
		ISP_ERR("sensor[%s] hasn't been added!\n", info->name);
		return -1;
	}
#ifdef ISP_HAS_SENSOR_ID
	sel.on = 1;
	sel.sensor_id = info->sensor_id;
	buf.sensor_id = info->sensor_id;
	snprintf(name, sizeof(name), "ncubuf-%d", info->sensor_id);
#else
	sel.index = index;
#endif
	if (ioctl(dev->fd, VIDIOC_S_INPUT_, &sel)) {
		ISP_ERR("Failed to select sensor[%s]!\n", info->name);
		return -1;
	}
	dev->sensor = *info;
#if ISP_GEN == 0
	init_ncu_params(info->name);
	return 0;
#elif ISP_GEN == 1
	/* the driver answers with the size of the picture */
	isp_ncu_sensor_size((uint32_t)sel.index >> 16, sel.index & 0xffff);
	ISP_LOG(LOG_DEBUG, "sensor:%s, widht = %d, height = %d\n",
		dev->sensor.name, (uint32_t)sel.index >> 16, sel.index & 0xffff);
	return 0;
#else
#ifndef ISP_HAS_SENSOR_ID
	strcpy(name, "ncubuf");
#endif
#if ISP_GEN == 2
	if (isp_check_resolution(sel.index, __func__, __LINE__))
		return -1;
#endif

	if (ioctl(dev->fd, VIDIOC_GET_BUF_INFO, &buf)) {
		ISP_ERR("VIDIOC_GET_BUF_INFO() error!\n");
		return -1;
	}
	ret = isp_buffer_give(dev, &dev->ncubuf, &buf, name, VIDIOC_SET_BUF_INFO,
			      "VIDIOC_SET_BUF_INFO() error!\n", __func__, __LINE__);
	if (ret)
		return ret;
#ifdef ISP_HAS_WDR
	if (dev->wdr == 1) {
		buf = (struct isp_buf_info){ 0 };
		if (ioctl(dev->fd, VIDIOC_GET_WDR_BUF_INFO, &buf)) {
			ISP_ERR("VIDIOC_GET_WDR_BUF_INFO() error!\n");
			return -1;
		}
		ret = isp_buffer_give(dev, &dev->wdrbuf, &buf, "wdrbuf", VIDIOC_SET_WDR_BUF_INFO,
				      "VIDIOC_SET_WDR_BUF_INFO() error!\n", __func__, __LINE__);
	}
#endif
	return ret;
#endif
}

int IMP_ISP_DelSensor(IMPSensorInfo *info)
{
	struct ispdev *dev = gISPdev;
	struct isp_select sel;

	if (!dev) {
		ISP_ERR("ISPDEV cannot open\n");
		return -1;
	}
	if (dev->state >= ISP_RUN) {
		ISP_ERR(MSG_RUNNING);
		return -1;
	}
#ifdef ISP_HAS_SENSOR_ID
	sel.on = 0;
	sel.sensor_id = info ? info->sensor_id : 0;
#else
	sel.index = -1;
#endif
	if (ioctl(dev->fd, VIDIOC_S_INPUT_, &sel)) {
		ISP_ERR("Failed to select sensor[%s]!\n", info ? info->name : "(null)");
		return -1;
	}
	if (ioctl(dev->fd, VIDIOC_RELEASE_SENSOR, info)) {
		ISP_ERR("VIDIOC_REGISTER_SENSOR(%s) error!\n", info ? info->name : "(null)");
		return -1;
	}
	memset(&dev->sensor, 0, sizeof(dev->sensor));
	isp_buffer_free(&dev->ncubuf);
#ifdef ISP_HAS_WDR
	isp_buffer_free(&dev->wdrbuf);
#endif
	return 0;
}

#if ISP_GEN == 1
#define NO_INPUT	"Failed to Get sensor input info!\n"
#define NO_LINKS	"Failed to Create subdev links!\n"
#else
#define NO_INPUT	"Failed to Get sensor info!\n"
#define NO_LINKS	"Failed to Get sensor info!\n"
#endif

/* the first drivers want the number of the sensor to start and stop */
#if ISP_GEN == 0
#define STREAM_ARG(index)	(index)
#else
#define STREAM_ARG(index)	0

/* the parts of the driver, one behind the other */
static int isp_create_links(struct ispdev *dev, const char *func, int line)
{
	int link = 0;

	if (ioctl(dev->fd, VIDIOC_CREATE_LINKS, &link)) {
		ISP_LOG_AT(LOG_ERROR, func, line, NO_LINKS);
		return -1;
	}
#if ISP_GEN == 1
	return isp_ncu_start(dev, link, func, line);
#else
	return 0;
#endif
}
#endif

int IMP_ISP_EnableSensor(void)
{
	struct ispdev *dev = gISPdev;
	int index = -1;

	if (!dev) {
		ISP_ERR("ISPDEV cannot open\n");
		return -1;
	}
#if ISP_GEN >= 3
	/* once: the functions are gone when the thread runs */
	if (isp_ae_algo_on == 1 && ae_func_tmp)
		IMP_ISP_SetAeAlgoFunc_internal(ae_func_tmp);
	if (isp_awb_algo_on == 1 && awb_func_tmp)
		IMP_ISP_SetAwbAlgoFunc_internal(awb_func_tmp);
#endif
	if (ioctl(dev->fd, VIDIOC_G_INPUT_, &index)) {
		ISP_ERR(NO_INPUT);
		return -1;
	}
	if (index == -1) {
		ISP_ERR("sensor hasn't been added!\n");
		return -1;
	}
#if ISP_GEN == 1
	/* first: the answer is the size of the picture behind the ISP */
	if (isp_create_links(dev, __func__, __LINE__))
		return -1;
#endif
	if (ioctl(dev->fd, VIDIOC_STREAMON_, STREAM_ARG(&index))) {
		ISP_ERR("Failed to enable sensor!\n");
		return -1;
	}
#if ISP_GEN >= 2
	if (isp_create_links(dev, __func__, __LINE__))
		return -1;
#endif
#if ISP_GEN >= 1
	if (ioctl(dev->fd, VIDIOC_LINKS_STREAMON, 0)) {
		ISP_ERR("Failed to enable sensor!\n");
		return -1;
	}
#endif
	dev->state += ISP_RUN;
	return 0;
}

int IMP_ISP_DisableSensor(void)
{
	struct ispdev *dev = gISPdev;
	int index = -1;

	if (!dev) {
		ISP_ERR("ISPDEV cannot open\n");
		return -1;
	}
	if (ioctl(dev->fd, VIDIOC_G_INPUT_, &index)) {
		ISP_ERR("Failed to Get sensor info!\n");
		return -1;
	}
	if (index == -1) {
		ISP_ERR("sensor hasn't been added!\n");
		return -1;
	}
#if ISP_GEN >= 3
	if (isp_ae_algo_on == 1)
		IMP_ISP_SetAeAlgoFunc_close();
	if (isp_awb_algo_on == 1)
		IMP_ISP_SetAwbAlgoFunc_close();
#endif
#if ISP_GEN >= 1
	if (ioctl(dev->fd, VIDIOC_LINKS_STREAMOFF, 0)) {
		ISP_ERR("Failed to disable sensor!\n");
		return -1;
	}
	index = -1;
	if (ioctl(dev->fd, VIDIOC_DESTROY_LINKS, &index)) {
		ISP_ERR("Failed to Get sensor info!\n");
		return -1;
	}
#endif
	if (ioctl(dev->fd, VIDIOC_STREAMOFF_, STREAM_ARG(&index))) {
		ISP_ERR("Failed to disable sensor!\n");
		return -1;
	}
#ifdef ISP_HAS_NCU
	isp_buffer_free(&dev->ncubuf);
#endif
	/* not below 0 when the sensor was not enabled */
	if (dev->state >= ISP_RUN)
		dev->state -= ISP_RUN;
	return 0;
}

/* second sensor: the top bit of the register */
#define REG_SECOND_SENSOR	0x80000000u

static int isp_sensor_register(int get, uint32_t reg, uint32_t *value, const char *func, int line)
{
	struct ispdev *dev = gISPdev;
	struct isp_sensor_reg arg = { 0 };
	int ret;

	if (!dev) {
		ISP_LOG_AT(LOG_ERROR, func, line, "ISPDEV cannot open\n");
		return -1;
	}
	if (dev->state < ISP_RUN) {
		ISP_LOG_AT(LOG_ERROR, func, line, "Sensor doesn't Run!\n");
		return -1;
	}
	if (!dev->sensor.cbus_type) {
		ISP_LOG_AT(LOG_ERROR, func, line, "There isn't sensor!\n");
		return -1;
	}
	if (dev->sensor.cbus_type != ISP_SENSOR_BUS_I2C) {
		ISP_LOG_AT(LOG_ERROR, func, line, "Don't support spi sensor!\n");
		return -1;
	}
	arg.match.type = ISP_SENSOR_BUS_I2C;
	memcpy(arg.match.name, dev->sensor.name, sizeof(arg.match.name));
	arg.reg = reg;
	if (!get)
		arg.val = *value;
	ret = ioctl(dev->fd, get ? VIDIOC_G_REGISTER : VIDIOC_S_REGISTER, &arg);
	if (ret)
		puts("sorry,g_register failed!");
	if (get)
		*value = arg.val;	/* 0 after an error, not the stack */
	return ret;
}

int IMP_ISP_SetSensorRegister(uint32_t reg, uint32_t value)
{
	return isp_sensor_register(0, reg, &value, __func__, __LINE__);
}

int IMP_ISP_GetSensorRegister(uint32_t reg, uint32_t *value)
{
	uint32_t val = 0;
	int ret = isp_sensor_register(1, reg, value ? value : &val, __func__, __LINE__);

	return ret;
}

#if ISP_SENSORS > 1
int IMP_ISP_SetSensorRegister_Sec(uint32_t reg, uint32_t value)
{
	return isp_sensor_register(0, reg | REG_SECOND_SENSOR, &value, __func__, __LINE__);
}

int IMP_ISP_GetSensorRegister_Sec(uint32_t reg, uint32_t *value)
{
	uint32_t val = 0;

	return isp_sensor_register(1, reg | REG_SECOND_SENSOR, value ? value : &val,
				   __func__, __LINE__);
}
#endif

#ifdef ISP_HAS_WDR
int IMP_ISP_WDR_ENABLE(int mode)
{
	struct ispdev *dev = gISPdev;

	if (!dev) {
		ISP_ERR("ISPDEV cannot open\n");
		return -1;
	}
	if (mode == 1) {
		if (ioctl(dev->fd, VIDIOC_WDR_ENABLE, 0)) {
			ISP_ERR("VIDIOC_SET_WDR_ENABLE() error!\n");
			return -1;
		}
	} else if (mode == 0) {
		if (ioctl(dev->fd, VIDIOC_WDR_DISABLE, 0)) {
			ISP_ERR("VIDIOC_SET_WDR_DISABLE() error!\n");
			return -1;
		}
	} else {
		return 0;
	}
	dev->wdr = mode;
	return 0;
}

int IMP_ISP_WDR_ENABLE_Get(int *mode)
{
	struct ispdev *dev = gISPdev;

	/* the original reads both without looking */
	if (!dev || !mode) {
		ISP_ERR("ISPDEV cannot open\n");
		return -1;
	}
	if (dev->wdr != 0 && dev->wdr != 1)
		ISP_ERR("Can not support this wdr mode!!!\n");
	else
		*mode = dev->wdr;
	return 0;
}
#endif

#if ISP_GEN >= 2
void *IMP_ISP_Tuning_GetNCUAlloc(void)
{
	return gISPdev ? gISPdev->ncubuf : NULL;
}
#endif

#if ISP_GEN >= 3
/* the message comes when it worked, as in the original */
#define FRAME_DROP(name, cmd, text)						\
int name(void *attr)								\
{										\
	struct ispdev *dev = gISPdev;						\
	int ret;								\
										\
	if (!dev || !attr) {							\
		ISP_ERR("get_ispdev error !\n");				\
		return -1;							\
	}									\
	ret = ioctl(dev->fd, cmd, attr);					\
	if (!ret)								\
		ISP_ERR("%s(%d),ioctl " text "!\n", __func__, __LINE__);	\
	return ret;								\
}

FRAME_DROP(IMP_ISP_SetFrameDrop, VIDIOC_SET_FRAME_DROP, "TISP_VIDIOC_SET_FRAME_DROP")
FRAME_DROP(IMP_ISP_GetFrameDrop, VIDIOC_GET_FRAME_DROP, "TISP_VIDIOC_GET_FRAME_DROP")
#if ISP_SENSORS > 1
FRAME_DROP(IMP_ISP_SetFrameDrop_Sec, VIDIOC_SET_FRAME_DROP_SEC, "TISP_VIDIOC_SET_FRAME_DROP")
FRAME_DROP(IMP_ISP_GetFrameDrop_Sec, VIDIOC_GET_FRAME_DROP_SEC, "TISP_VIDIOC_GET_FRAME_DROP")
#endif

static int isp_gpio(unsigned long cmd, void *attr, const char *error, const char *func, int line)
{
	struct ispdev *dev = gISPdev;

	if (!dev || !attr) {
		ISP_LOG_AT(LOG_ERROR, func, line, "get_ispdev error !\n");
		return -1;
	}
	if (ioctl(dev->fd, cmd, attr)) {
		ISP_LOG_AT(LOG_ERROR, func, line, error, func, line);
		return -1;
	}
	return 0;
}

int IMP_ISP_SET_GPIO_INIT_OR_FREE(void *attr)
{
	return isp_gpio(VIDIOC_GPIO_INIT, attr, "%s(%d)ioctl VIDIOC_GPIO_INIT() error!\n",
			__func__, __LINE__);
}

int IMP_ISP_SET_GPIO_STA(void *attr)
{
	return isp_gpio(VIDIOC_GPIO_STA, attr, "%s(%d),ioctl VIDIOC_GPIO_STA() error!\n",
			__func__, __LINE__);
}
#endif
