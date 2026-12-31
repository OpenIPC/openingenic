// SPDX-License-Identifier: MIT
/*
 * T40 and T41: exposure and white balance by algorithms of the user. For each
 * a thread takes the statistics of every frame from the driver, lets the
 * user's function look at them and gives the result back.
 */
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>

#include "isp4.h"

#define ALGO_VERSION	0x336ac

#define EXPR_UNIT_US	1

/*
 * The highest state in which an algorithm can start. EnableSensor starts them
 * with the state ISP_ADDED: in the originals only the exposure of T41 gets
 * through, all others are refused with "Sensor is runing". Kept.
 */
#ifdef CHIP_T41
#define AE_STATE_MAX	ISP_ADDED
#else
#define AE_STATE_MAX	ISP_OPEN
#endif
#define AWB_STATE_MAX	ISP_OPEN

/* IMPISPAeInfo, as far as it is looked at; not aligned */
struct ae_info {
	uint8_t statistics[0x7ba];
	uint32_t vts;
	uint32_t fps;			/* numerator << 16 | denominator */
	uint32_t width;
	uint32_t height;
} __attribute__((packed));

/* IMPISPAeAttr */
struct ae_attr {
	uint32_t change;
	uint32_t unit;
	uint32_t integration_time;
	uint32_t gains[3];
	uint32_t short_integration_time;
	uint32_t other[5];
};

/* IMPISPAwbInfo, IMPISPAwbAttr */
struct awb_info {
	uint8_t statistics[0xaa4];
};

struct awb_attr {
	uint32_t words[4];
};

/* IMPISPAeInitAttr, IMPISPAwbInitAttr */
struct ae_init_attr {
	uint32_t words[32];
};

struct awb_init_attr {
	uint32_t words[5];
};

/* what the driver reads and writes: a version and the camera before each */
#define ALGO_MSG(type)			\
	struct {			\
		uint32_t version;	\
		int sensor;		\
		type data;		\
	} __attribute__((packed, aligned(4)))

static ALGO_MSG(struct ae_init_attr) ae_init[ISP_ALGOS];
static ALGO_MSG(struct awb_init_attr) awb_init[ISP_ALGOS];

struct isp_algo_ops *ae_func_tmp[ISP_ALGOS];
struct isp_algo_ops *awb_func_tmp[ISP_ALGOS];
int isp_ae_algo_on[ISP_ALGOS];
int isp_awb_algo_on[ISP_ALGOS];

static struct algo_thread {
	pthread_t id;
	int runs;
} ae_thread[ISP_ALGOS], awb_thread[ISP_ALGOS];

#ifdef CHIP_T40
#define SET_NAME(name)		prctl(PR_SET_NAME, name)
#define THREAD_FAILED		((void *)-1)
#define HANDLE_SEC		"AE_ALGO_HANDLE_SEC"
#else
#define SET_NAME(name)		((void)0)
#define THREAD_FAILED		NULL
#define HANDLE_SEC		"AE_ALGO_HANDLE"
#endif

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
	SET_NAME(__func__);
	for (;;) {
		pthread_testcancel();
		if (ioctl(dev->fd, ISPIOC_GET_AE_INFO, &info)) {
			ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_GET_AE_ALGO_HANDLE error!\n");
			return THREAD_FAILED;
		}
		dev->ae[0].handle(dev->ae[0].priv, &info.data, &attr.data);
		if (attr.data.unit == EXPR_UNIT_US)
			ae_us_to_lines((void *)&attr.data, (void *)&info.data);
		if (ioctl(dev->fd, ISPIOC_SET_AE_ATTR, &attr)) {
			ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_AE_ALGO_HANDLE error!\n");
			return THREAD_FAILED;
		}
	}
}

static void *impisp_algo_thread3(void *arg)
{
	struct ispdev *dev = gISPdev;
	ALGO_MSG(struct awb_info) info = { .version = ALGO_VERSION };
	ALGO_MSG(struct awb_attr) attr = { .version = ALGO_VERSION };

	(void)arg;
	SET_NAME(__func__);
	for (;;) {
		pthread_testcancel();
		if (ioctl(dev->fd, ISPIOC_GET_AWB_INFO, &info)) {
			ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_GET_AWB_ALGO_HANDLE error!\n");
			return THREAD_FAILED;
		}
		dev->awb[0].handle(dev->awb[0].priv, &info.data, &attr.data);
		if (ioctl(dev->fd, ISPIOC_SET_AWB_ATTR, &attr)) {
			ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_AWB_ALGO_HANDLE error!\n");
			return THREAD_FAILED;
		}
	}
}

#if ISP_ALGOS > 1
/*
 * The second camera: the original takes its statistics and does nothing with
 * them. It has no place to be cancelled, so stopping it would wait for ever.
 */
static void *impisp_algo_thread2(void *arg)
{
	ALGO_MSG(struct ae_info) info = { .version = ALGO_VERSION, .sensor = 1 };
	struct ispdev *dev = gISPdev;

	(void)arg;
	SET_NAME(__func__);
	do
		pthread_testcancel();
	while (!ioctl(dev->fd, ISPIOC_GET_AE_INFO_SEC, &info));
	ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_GET_AE_ALGO_HANDLE_SEC error!\n");
	return THREAD_FAILED;
}

static void *impisp_algo_thread4(void *arg)
{
	ALGO_MSG(struct awb_info) info = { .version = ALGO_VERSION, .sensor = 1 };
	struct ispdev *dev = gISPdev;

	(void)arg;
	SET_NAME(__func__);
	do
		pthread_testcancel();
	while (!ioctl(dev->fd, ISPIOC_GET_AWB_INFO_SEC, &info));
	ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_GET_AWB_ALGO_HANDLE error!\n");
	return THREAD_FAILED;
}
#endif

static void *(*const ae_thread_func[ISP_ALGOS])(void *) = {
	impisp_algo_thread1,
#if ISP_ALGOS > 1
	impisp_algo_thread2,
#endif
};
static void *(*const awb_thread_func[ISP_ALGOS])(void *) = {
	impisp_algo_thread3,
#if ISP_ALGOS > 1
	impisp_algo_thread4,
#endif
};

/* keeps the functions until the sensor is enabled */
static int algo_store(int sensor, struct isp_algo_ops **to, const struct isp_algo_ops *ops, int *on)
{
	struct isp_algo_ops *copy;

	/* the original writes behind its arrays, and reads through NULL */
	if (sensor < 0 || sensor >= ISP_ALGOS || !ops)
		return isp_error(ISP_E_PARAM);
	copy = malloc(sizeof(*copy));
	if (!copy)
		return isp_error(ISP_E_NOMEM);
	*copy = *ops;
	free(to[sensor]);
	to[sensor] = copy;
	on[sensor] = 1;
	return 0;
}

int IMP_ISP_SetAeAlgoFunc(int sensor, struct isp_algo_ops *ops)
{
	return algo_store(sensor, ae_func_tmp, ops, isp_ae_algo_on);
}

int IMP_ISP_SetAwbAlgoFunc(int sensor, struct isp_algo_ops *ops)
{
	return algo_store(sensor, awb_func_tmp, ops, isp_awb_algo_on);
}

/* the functions are used up, also when the driver refuses */
static void algo_drop(struct isp_algo_ops **ops)
{
	free(*ops);
	*ops = NULL;
}

int IMP_ISP_SetAeAlgoFunc_internal(int sensor, struct isp_algo_ops *ops)
{
	struct ispdev *dev = gISPdev;

	if (!dev)
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: ISPDEV cannot open\n");
	if (sensor < 0 || sensor >= ISP_ALGOS)
		return isp_error(ISP_E_PARAM);
	if (dev->sensor[sensor].state > AE_STATE_MAX)
		return ISP_FAIL(ISP_E_NOT_PERMITTED,
				"MSG: Sensor is runing, please Call 'EmuISP_DisableSensor' firstly\n");
	if (!ops)
		return ISP_FAIL(ISP_E_NO_ALGO, "MSG: Ae algo functions has no defintion\n");
	ae_init[sensor].sensor = sensor;
	ae_init[sensor].version = ALGO_VERSION;
	if (ioctl(dev->fd, ISPIOC_AE_OPEN, &ae_init[sensor])) {
		algo_drop(&ae_func_tmp[sensor]);
		isp_ae_algo_on[sensor] = 0;
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_AE_ALGO_OPEN error!\n");
	}
	ops->open(ops->priv, &ae_init[sensor].data);
	/* before the thread, which calls them */
	dev->ae[sensor] = *ops;
	ae_thread[sensor].runs = !pthread_create(&ae_thread[sensor].id, NULL,
						 ae_thread_func[sensor], NULL);
	algo_drop(&ae_func_tmp[sensor]);
	return 0;
}

int IMP_ISP_SetAwbAlgoFunc_internal(int sensor, struct isp_algo_ops *ops)
{
	struct ispdev *dev = gISPdev;
#ifdef CHIP_T40
	int ret = ISP_CHECK(sensor, ops, ISP_ARG);

	if (ret)
		return ret;
#else
	if (!dev)
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: ISPDEV cannot open\n");
#endif
	if (sensor < 0 || sensor >= ISP_ALGOS)
		return isp_error(ISP_E_PARAM);
	if (dev->sensor[sensor].state > AWB_STATE_MAX)
		return ISP_FAIL(ISP_E_NOT_PERMITTED,
				"MSG: Sensor is runing, please Call 'EmuISP_DisableSensor' firstly\n");
	if (!ops)
		return ISP_FAIL(ISP_E_NO_ALGO, "MSG: Awb algo functions has no defintion\n");
	awb_init[sensor].sensor = sensor;
	awb_init[sensor].version = ALGO_VERSION;
	if (ioctl(dev->fd, ISPIOC_AWB_OPEN, &awb_init[sensor])) {
		algo_drop(&awb_func_tmp[sensor]);
		isp_awb_algo_on[sensor] = 0;
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_AWB_ALGO_OPEN error!\n");
	}
	isp_awb_algo_on[sensor] = 1;
	ops->open(ops->priv, &awb_init[sensor].data);
	dev->awb[sensor] = *ops;
	awb_thread[sensor].runs = !pthread_create(&awb_thread[sensor].id, NULL,
						  awb_thread_func[sensor], NULL);
	algo_drop(&awb_func_tmp[sensor]);
	return 0;
}

/* 0 if the algorithm was not running: set, but refused or no sensor enabled since */
static int algo_stop(struct algo_thread *t)
{
	if (!t->runs)
		return 0;
	pthread_cancel(t->id);
	pthread_join(t->id, NULL);
	t->runs = 0;
	return 1;
}

int IMP_ISP_SetAeAlgoFunc_close(int sensor)
{
	struct ispdev *dev = gISPdev;
	int arg[2] = { ALGO_VERSION, sensor };

	if (!dev || sensor < 0 || sensor >= ISP_ALGOS || !algo_stop(&ae_thread[sensor]))
		return 0;
	isp_ae_algo_on[sensor] = 0;
	if (ioctl(dev->fd, ISPIOC_AE_CLOSE, arg))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_AE_ALGO_CLOSE error!\n");
	dev->ae[sensor].close(dev->ae[sensor].priv);
	return 0;
}

int IMP_ISP_SetAwbAlgoFunc_close(int sensor)
{
	struct ispdev *dev = gISPdev;
	int arg[2] = { ALGO_VERSION, sensor };

	if (!dev || sensor < 0 || sensor >= ISP_ALGOS || !algo_stop(&awb_thread[sensor]))
		return 0;
	isp_awb_algo_on[sensor] = 0;
	if (ioctl(dev->fd, ISPIOC_AWB_CLOSE, arg))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_AWB_ALGO_CLOSE error!\n");
	dev->awb[sensor].close(dev->awb[sensor].priv);
	return 0;
}

void isp_ae_algo_notify(int sensor, int event, void *data)
{
	const struct isp_algo_ops *ops;

	if (sensor >= ISP_ALGOS || !isp_ae_algo_on[sensor])
		return;
	/* the functions are not there before a sensor is enabled */
	ops = &gISPdev->ae[sensor];
	if (ops->notify)
		ops->notify(ops->priv, event, data);
}
