// SPDX-License-Identifier: MIT
/*
 * Exposure and white balance by algorithms of the user: for each a thread
 * that takes the statistics of every frame from the driver, lets the user's
 * function look at them and gives the result back.
 */
#include <stdlib.h>
#include <string.h>

#include "isp.h"

#if ISP_GEN >= 3

#define ALGO_VERSION	0x336ac

#define EXPR_UNIT_US	1

/* IMPISPAeInfo */
struct ae_info {
	uint32_t zone[15][15];
	uint32_t hist_256bin[256];
	uint8_t hist[16];
	uint32_t unit;
	uint32_t integration_time;
	uint32_t gains[7];
	uint32_t wdr_mode;
	uint32_t hts;
	uint32_t vts;
	uint32_t fps;			/* numerator << 16 | denominator */
	uint32_t width;
	uint32_t height;
};

/* IMPISPAeAttr */
struct ae_attr {
	uint32_t change;
	uint32_t unit;
	uint32_t integration_time;
	uint32_t again;
	uint32_t dgain;
	uint32_t isp_dgain;
	uint32_t short_integration_time;
	uint32_t short_again;
	uint32_t short_dgain;
	uint32_t short_isp_dgain;
	uint32_t luma;
	uint32_t luma_scene;
};

/* IMPISPAwbInfo, IMPISPAwbAttr */
struct awb_info {
	uint32_t gains[6];
	uint8_t zone[3][225];
} __attribute__((packed));

struct awb_attr {
	uint32_t change;
	uint32_t rgain;
	uint32_t bgain;
	uint32_t ct;
};

/* IMPISPAeInitAttr */
struct ae_init_attr {
	uint32_t words[30];
};

/* what the driver reads and writes: a version before each of them */
#define ALGO_MSG(type)			\
	struct {			\
		uint32_t version;	\
		uint32_t reserved;	\
		type data;		\
	} __attribute__((packed, aligned(4)))

static ALGO_MSG(struct ae_init_attr) ae_init;

struct isp_algo_ops *ae_func_tmp;
struct isp_algo_ops *awb_func_tmp;
int isp_ae_algo_on;
int isp_awb_algo_on;

static void *ae_priv;
static void *awb_priv;
static pthread_t ae_thread;
static pthread_t awb_thread;
static int ae_running;
static int awb_running;

/* microseconds to lines: vts lines take the time of one frame */
static void ae_us_to_lines(struct ae_attr *attr, const struct ae_info *info)
{
	uint32_t line_us = 0;

	if (info->vts)
		line_us = (info->fps & 0xffff) * 1000000 / info->vts * (info->fps >> 16);
	/* no picture size or rate yet: leave the times, do not trap */
	if (!line_us)
		return;
	attr->integration_time /= line_us;
	attr->short_integration_time /= line_us;
}

static void *impisp_algo_thread1(void *arg)
{
	struct ispdev *dev = gISPdev;
	ALGO_MSG(struct ae_info) info = { .version = ALGO_VERSION };
	ALGO_MSG(struct ae_attr) attr = { .version = ALGO_VERSION };

	(void)arg;
	for (;;) {
		pthread_testcancel();
		if (ioctl(dev->fd, VIDIOC_GET_AE_HANDLE, &info)) {
			ISP_ERR("[ %s:%d ] TISP_VIDIOC_GET_AE_ALGO_HANDLE error!\n",
				__func__, __LINE__);
			return NULL;
		}
		dev->ae.handle(ae_priv, &info.data, &attr.data);
		if (attr.data.unit == EXPR_UNIT_US)
			ae_us_to_lines((void *)&attr.data, (void *)&info.data);
		if (ioctl(dev->fd, VIDIOC_SET_AE_HANDLE, &attr)) {
			ISP_ERR("[ %s:%d ] TISP_VIDIOC_SET_AE_ALGO_HANDLE error!\n",
				__func__, __LINE__);
			return NULL;
		}
	}
}

static void *impisp_algo_thread5(void *arg)
{
	struct ispdev *dev = gISPdev;
	ALGO_MSG(struct awb_info) info = { .version = ALGO_VERSION };
	ALGO_MSG(struct awb_attr) attr = { .version = ALGO_VERSION };

	(void)arg;
	for (;;) {
		pthread_testcancel();
		if (ioctl(dev->fd, VIDIOC_GET_AWB_HANDLE, &info)) {
			ISP_ERR("[ %s:%d ] TISP_VIDIOC_GET_AWB_ALGO_HANDLE error!\n",
				__func__, __LINE__);
			return NULL;
		}
		dev->awb.handle(awb_priv, &info.data, &attr.data);
		if (ioctl(dev->fd, VIDIOC_SET_AWB_HANDLE, &attr)) {
			ISP_ERR("[ %s:%d ] TISP_VIDIOC_SET_AWB_ALGO_HANDLE error!\n",
				__func__, __LINE__);
			return NULL;
		}
	}
}

/* keeps the functions until the sensor is enabled */
static int algo_store(struct isp_algo_ops **to, const struct isp_algo_ops *ops, int *on)
{
	struct isp_algo_ops *copy;

	if (!ops)
		return -1;
	copy = malloc(sizeof(*copy));
	if (!copy)
		return -1;
	*copy = *ops;
	free(*to);
	*to = copy;
	*on = 1;
	return 0;
}

int IMP_ISP_SetAeAlgoFunc(struct isp_algo_ops *ops)
{
	return algo_store(&ae_func_tmp, ops, &isp_ae_algo_on);
}

int IMP_ISP_SetAwbAlgoFunc(struct isp_algo_ops *ops)
{
	return algo_store(&awb_func_tmp, ops, &isp_awb_algo_on);
}

/* the functions are used up, also when the driver refuses */
static void algo_drop(struct isp_algo_ops **ops)
{
	free(*ops);
	*ops = NULL;
}

int IMP_ISP_SetAeAlgoFunc_internal(struct isp_algo_ops *ops)
{
	struct ispdev *dev = gISPdev;

	if (!dev) {
		ISP_ERR("[ %s:%d ] ISPDEV cannot open\n", __func__, __LINE__);
		return -1;
	}
	if (dev->state >= ISP_RUN) {
		ISP_ERR("[ %s:%d ] Sensor is runing, please Call 'EmuISP_DisableSensor' firstly\n",
			__func__, __LINE__);
		return -1;
	}
	if (!ops) {
		ISP_ERR("[ %s:%d ] Ae algo functions has no defintion\n", __func__, __LINE__);
		return -1;
	}
	ae_priv = ops->priv;
	ae_init.version = ALGO_VERSION;
	if (ioctl(dev->fd, VIDIOC_AE_OPEN, &ae_init)) {
		ISP_ERR("[ %s:%d ] TISP_VIDIOC_SET_AE_ALGO_OPEN error!\n", __func__, __LINE__);
		algo_drop(&ae_func_tmp);
		isp_ae_algo_on = 0;
		return -1;
	}
	/* the address of the pointer, as the original has it */
	ops->open(&ae_priv, &ae_init.data);
	/* before the thread, which calls them */
	dev->ae = *ops;
	ae_running = !pthread_create(&ae_thread, NULL, impisp_algo_thread1, NULL);
	algo_drop(&ae_func_tmp);
	return 0;
}

int IMP_ISP_SetAwbAlgoFunc_internal(struct isp_algo_ops *ops)
{
	struct ispdev *dev = gISPdev;

	if (!dev) {
		ISP_ERR("[ %s:%d ] ISPDEV cannot open\n", __func__, __LINE__);
		return -1;
	}
	if (dev->state >= ISP_RUN) {
		ISP_ERR("[ %s:%d ] Sensor is runing, please Call 'EmuISP_DisableSensor' firstly\n",
			__func__, __LINE__);
		return -1;
	}
	if (!ops) {
		ISP_ERR("[ %s:%d ] Awb algo functions has no defintion\n", __func__, __LINE__);
		return -1;
	}
	awb_priv = ops->priv;
	if (ioctl(dev->fd, VIDIOC_AWB_OPEN, 0)) {
		ISP_ERR("[ %s:%d ] TISP_VIDIOC_SET_AWB_ALGO_OPEN error!\n", __func__, __LINE__);
		algo_drop(&awb_func_tmp);
		isp_awb_algo_on = 0;
		return -1;
	}
	ops->open(awb_priv, NULL);
	dev->awb = *ops;
	awb_running = !pthread_create(&awb_thread, NULL, impisp_algo_thread5, NULL);
	algo_drop(&awb_func_tmp);
	return 0;
}

static void algo_stop(int *running, pthread_t thread)
{
	if (!*running)
		return;
	pthread_cancel(thread);
	pthread_join(thread, NULL);
	*running = 0;
}

void IMP_ISP_SetAeAlgoFunc_close(void)
{
	struct ispdev *dev = gISPdev;
	uint32_t buf[3] = { 0 };

	/* set, but no sensor was enabled since */
	if (!dev || !ae_running)
		return;
	algo_stop(&ae_running, ae_thread);
	isp_ae_algo_on = 0;
	if (ioctl(dev->fd, VIDIOC_AE_CLOSE, buf)) {
		ISP_ERR("[ %s:%d ] TISP_VIDIOC_SET_AE_ALGO_CLOSE error!\n", __func__, __LINE__);
		return;
	}
	dev->ae.close(ae_priv);
}

void IMP_ISP_SetAwbAlgoFunc_close(void)
{
	struct ispdev *dev = gISPdev;
	uint32_t buf[3] = { 0 };

	if (!dev || !awb_running)
		return;
	algo_stop(&awb_running, awb_thread);
	isp_awb_algo_on = 0;
	if (ioctl(dev->fd, VIDIOC_AWB_CLOSE, buf)) {
		ISP_ERR("[ %s:%d ] TISP_VIDIOC_SET_AWB_ALGO_CLOSE error!\n", __func__, __LINE__);
		return;
	}
	dev->awb.close(awb_priv);
}

void isp_ae_algo_notify(struct ispdev *dev, int event, void *data)
{
	/* the functions are not there before a sensor is enabled */
	if (isp_ae_algo_on == 1 && dev->ae.notify)
		dev->ae.notify(ae_priv, event, data);
}
#endif
