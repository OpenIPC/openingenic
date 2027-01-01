// SPDX-License-Identifier: MIT
/*
 * The controls of the older chips that the later ones do not have: they came
 * with the Apical core. T21 kept them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "isp.h"
#include "isp_use.h"

#if ISP_GEN < 3

#define NO_DEV		"get_ispdev error !\n"
#define CTRL_FAILED	"%s(%d), set VIDIOC_S_CTRL failed\n"

#define CHECK(arg)	isp_tuning_check(arg, 1, __func__, __LINE__)
#define CHECK_DEV()	isp_tuning_check(NULL, 0, __func__, __LINE__)

uint8_t denoise_by_encoder;

static struct ispdev *dev_running(void)
{
	struct ispdev *dev = gISPdev;

	return dev && dev->tuning && dev->tuning_state == TUNING_RUN ? dev : NULL;
}

static int ctrl_set(struct ispdev *dev, uint32_t id, uint32_t value)
{
	struct isp_ctrl ctrl = { id, value };

	return isp_tuning_ioctl(dev, VIDIOC_S_CTRL_, &ctrl);
}

static int ctrl_get(struct ispdev *dev, uint32_t id, uint32_t *value)
{
	struct isp_ctrl ctrl = { id, -1 };
	int ret = isp_tuning_ioctl(dev, VIDIOC_G_CTRL_, &ctrl);

	if (!ret)
		*value = ctrl.value;
	return ret;
}

#define SET_CTRL(name, id)							\
int name(int mode)								\
{										\
	struct ispdev *dev = dev_running();					\
										\
	return dev ? ctrl_set(dev, id, mode) : -1;				\
}

#define GET_CTRL(name, id)							\
int name(int *mode)								\
{										\
	struct ispdev *dev = dev_running();					\
										\
	return dev && mode ? ctrl_get(dev, id, (uint32_t *)mode) : -1;		\
}

SET_CTRL(IMP_ISP_Tuning_SetSceneMode, CID_SCENE_MODE)
GET_CTRL(IMP_ISP_Tuning_GetSceneMode, CID_SCENE_MODE)
SET_CTRL(IMP_ISP_Tuning_SetColorfxMode, CID_COLORFX)
GET_CTRL(IMP_ISP_Tuning_GetColorfxMode, CID_COLORFX)

int IMP_ISP_Tuning_SetAeStrategy(uint32_t strategy)
{
	if (CHECK_DEV())
		return -1;
	return isp_tuning_ctrl(gISPdev, TUNING_SET, CID_AE_STRATEGY, 0, &strategy);
}

int IMP_ISP_Tuning_GetAeStrategy(uint32_t *strategy)
{
	uint32_t val = 0;
	int ret;

	if (CHECK(strategy))
		return -1;
	ret = isp_tuning_ctrl(gISPdev, TUNING_GET, CID_AE_STRATEGY, 0, &val);
	if (!ret)
		*strategy = val;
	return ret;
}

int IMP_ISP_Tuning_SetAntiFogAttr(uint32_t attr)
{
	struct ispdev *dev = gISPdev;
	int ret;

	if (!dev || dev->tuning_state != TUNING_RUN)
		return -1;
	ret = ctrl_set(dev, CID_ANTIFOG, attr);
	if (ret)
		ISP_ERR("%s(%d),ioctl err \n", __func__, __LINE__);
	return ret;
}

/* ----------------------------- many at a time ------------------------------ */

/*
 * CID_IMAGE_ATTR takes settings of several modules; a byte stands for each
 * that is to be used. The places that are needed here:
 */
#define IMAGE_ATTR_SIZE		0x70
#define TEMPER_ERROR	"%s(%d),ioctl  IMAGE_TUNING_CID_TEMPER_ATTR!\n"

enum {
	DRC_MANUAL	= 0x09,		/* dynamic range */
	DRC_VALUE	= 0x28,		/* strength, its maximum, its minimum */
	DRC_SET		= 0x45,
	DRC_VALUE_SET	= 0x5f,
	SINTER_MANUAL	= 0x0a,		/* noise reduction in space */
	SINTER_VALUE	= 0x2b,
	SINTER_SET	= 0x46,
	SINTER_VALUE_SET = 0x62,
	TEMPER_BY_HAND	= 0x0b,		/* noise reduction over time */
	TEMPER_VALUE	= 0x2e,
	TEMPER_SET	= 0x47,
	TEMPER_VALUE_SET = 0x65,
	TIME_MANUAL	= 0x03,		/* time of the exposure */
	TIME_VALUE	= 0x18,		/* 16 bits, in lines */
	TIME_MAX	= 0x1a,		/* 16 bits */
	TIME_SET	= 0x3f,
	TIME_VALUE_SET	= 0x51,
	TIME_MAX_SET	= 0x52,
};

static int pointer_ctrl(int dir, uint32_t cid, const void *arg, const char *error,
			const char *func, int line)
{
	uint32_t val = (uintptr_t)arg;
	int ret = isp_tuning_ctrl(gISPdev, dir, cid, 0, &val);

	if (ret)
		ISP_LOG_AT(LOG_ERROR, func, line, error, func, line);
	return ret;
}

#define SIMPLE_PTR(dir, cid, arg, error) \
	pointer_ctrl(dir, cid, arg, error, __func__, __LINE__)

static int image_attr(int dir, void *attr, const char *error, const char *func, int line)
{
	return pointer_ctrl(dir, CID_IMAGE_ATTR, attr, error, func, line);
}

/* ------------------------------ dynamic range ------------------------------ */

#if ISP_GEN == 0
/* automatic, but between two strengths; place: that of the strength itself */
static int set_range(uint8_t max, uint8_t min, int module_set, int place, int place_set,
		     const char *error, const char *func, int line)
{
	uint8_t image[IMAGE_ATTR_SIZE] __attribute__((aligned(4))) = { 0 };

	image[module_set] = 1;
	image[place + 1] = max;
	image[place + 2] = min;
	image[place_set + 1] = 1;
	image[place_set + 2] = 1;
	return image_attr(TUNING_SET, image, error, func, line);
}

#define DRC_RANGE	6	/* a mode of IMPISPDrcAttr */
#endif

int IMP_ISP_Tuning_SetRawDRC(const struct isp_raw_drc *attr)
{
	struct ispdev *dev = dev_running();
	uint32_t val = (uintptr_t)attr;
	struct isp_raw_drc *drc;
	int ret = 0;

	if (!dev || !attr)
		return -1;
	drc = &isp_tuning_data.drc;
	if (drc->mode != attr->mode) {
		ret = ctrl_set(dev, CID_DRC_MODE, attr->mode);
		if (!ret)
			drc->mode = attr->mode;
	}
	/* also when the mode was refused, as in the original */
	if (!attr->mode && attr->strength != drc->strength) {
		ret = isp_tuning_ctrl(dev, TUNING_SET, CID_DRC_ATTR, 0, &val);
		if (!ret)
			drc->strength = attr->strength;
	}
#if ISP_GEN == 0
	if (attr->mode == DRC_RANGE && attr->slope_max != attr->slope_min) {
		if (attr->slope_max < attr->slope_min) {
			ISP_ERR("The drc range is abnormal!\n");
			return -1;
		}
		return set_range(attr->slope_max, attr->slope_min, DRC_SET, DRC_VALUE, DRC_VALUE_SET,
				 "%s(%d),ioctl  IMP_ISP_Tuning_SetRawDRC!\n", __func__, __LINE__);
	}
#endif
	return ret;
}

int IMP_ISP_Tuning_GetRawDRC(struct isp_raw_drc *attr)
{
	struct ispdev *dev = dev_running();
	uint32_t val = (uintptr_t)attr;
	int ret;

	if (!dev || !attr)
		return -1;
	ret = isp_tuning_ctrl(dev, TUNING_GET, CID_DRC_ATTR, 0, &val);
	if (!ret)
		isp_tuning_data.drc = *attr;
#if ISP_GEN == 0
	uint8_t image[IMAGE_ATTR_SIZE] __attribute__((aligned(4))) = { 0 };

	/* what the driver does; it has no mode for the range */
	ret = image_attr(TUNING_GET, image, TEMPER_ERROR, __func__, __LINE__);
	attr->mode = image[DRC_MANUAL] ? 0 : 3;
	attr->strength = image[DRC_VALUE];
	attr->slope_max = image[DRC_VALUE + 1];
	attr->slope_min = image[DRC_VALUE + 2];
#endif
	return ret;
}

/* -------------------------- noise reduction in space ----------------------- */

/* IMPISPSinterDenoiseAttr */
struct isp_sinter {
	int enable;
	int type;		/* automatic, by hand; T10 and T20: in a range */
	uint8_t strength;
#if ISP_GEN == 0
	uint8_t max, min;
#endif
};

/* IMPISPITAttr */
struct isp_time {
	int type;		/* automatic, by hand, the longest */
	uint16_t time;
	uint16_t max;
};

#define SINTER_ERROR	"%s(%d),ioctl  IMAGE_TUNING_CID_SINTER_ATTR!\n"
#define TIME_ERROR	"%s(%d),ioctl  IMAGE_TUNING_CID_IT_ATTR!\n"

int IMP_ISP_Tuning_SetSinterDnsAttr(const struct isp_sinter *attr)
{
	uint8_t image[IMAGE_ATTR_SIZE] __attribute__((aligned(4))) = { 0 };

	if (CHECK(attr))
		return -1;
	ISP_ERR("%s pinfo->enable = %d, pinfo->type = %d, pinfo->sinter_strength = %d\n",
		__func__, attr->enable, attr->type, attr->strength);
	switch (attr->type) {
	case 0:
		image[SINTER_SET] = 1;
		break;
	case 1:
		image[SINTER_VALUE] = attr->strength;
		image[SINTER_MANUAL] = 1;
		image[SINTER_SET] = 1;
		image[SINTER_VALUE_SET] = 1;
		break;
#if ISP_GEN == 0
	case 2:
		if (attr->max < attr->min) {
			ISP_ERR("The sinter range is abnormal!\n");
			return -1;
		}
		return set_range(attr->max, attr->min, SINTER_SET, SINTER_VALUE, SINTER_VALUE_SET,
				 SINTER_ERROR, __func__, __LINE__);
#endif
	default:
		/* and goes on with nothing to set */
		ISP_ERR("Do not support this type in Sinter Dns Attr!\n");
	}
	return image_attr(TUNING_SET, image, SINTER_ERROR, __func__, __LINE__);
}

int IMP_ISP_Tuning_GetSinterDnsAttr(struct isp_sinter *attr)
{
	uint8_t image[IMAGE_ATTR_SIZE] __attribute__((aligned(4))) = { 0 };
	int ret;

	if (CHECK(attr))
		return -1;
	ret = image_attr(TUNING_GET, image, SINTER_ERROR, __func__, __LINE__);
	attr->enable = 1;
	attr->type = image[SINTER_MANUAL] != 0;
	attr->strength = image[SINTER_VALUE];
#if ISP_GEN == 0
	attr->max = image[SINTER_VALUE + 1];
	attr->min = image[SINTER_VALUE + 2];
#endif
	return ret;
}

static pthread_mutex_t time_mutex = PTHREAD_MUTEX_INITIALIZER;

int IMP_ISP_Tuning_GetIntegrationTime(struct isp_time *attr)
{
	uint8_t image[IMAGE_ATTR_SIZE] __attribute__((aligned(4))) = { 0 };
	int ret;

	if (CHECK(attr))
		return -1;
	pthread_mutex_lock(&time_mutex);
	ret = image_attr(TUNING_GET, image, TIME_ERROR, __func__, __LINE__);
	attr->type = image[TIME_MANUAL] != 0;
	memcpy(&attr->time, image + TIME_VALUE, sizeof(attr->time));
	memcpy(&attr->max, image + TIME_MAX, sizeof(attr->max));
	pthread_mutex_unlock(&time_mutex);
	return ret;
}

int IMP_ISP_Tuning_SetIntegrationTime(const struct isp_time *attr)
{
	uint8_t image[IMAGE_ATTR_SIZE] __attribute__((aligned(4))) = { 0 };
	int ret;

	if (CHECK(attr))
		return -1;
	switch (attr->type) {
	case 0:
		image[TIME_SET] = 1;
		break;
	case 1:
		if (ISP_GEN != 1 && attr->time > 255) {
			ISP_ERR("The intergration time is overflow!\n");
			return -1;
		}
		memcpy(image + TIME_VALUE, &attr->time, sizeof(attr->time));
		image[TIME_MANUAL] = 1;
		image[TIME_SET] = 1;
		image[TIME_VALUE_SET] = 1;
		break;
	case 2:
		memcpy(image + TIME_MAX, &attr->max, sizeof(attr->max));
		image[TIME_MAX_SET] = 1;
		break;
	default:
		/* and goes on with nothing to set */
		ISP_ERR("Do not support this type in Integration Time Attr!\n");
	}
	pthread_mutex_lock(&time_mutex);
	ret = image_attr(TUNING_SET, image, TIME_ERROR, __func__, __LINE__);
	pthread_mutex_unlock(&time_mutex);
	return ret;
}

#if ISP_GEN < 2
/* ------------------------ exposure area, range, focus ---------------------- */

/* left, top, right and bottom, but as the driver wants them */
int IMP_ISP_Tuning_AE_SetROI(const uint8_t roi[4])
{
	uint32_t val;
	int ret;

	if (CHECK(roi))
		return -1;
	if (roi[1] <= roi[3] || roi[0] <= roi[2]) {
		ISP_ERR("%s(%d),Ae ROI Position Error!\n", __func__, __LINE__);
		return -1;
	}
	memcpy(&val, roi, sizeof(val));
	ret = isp_tuning_ctrl(gISPdev, TUNING_SET, CID_AE_ROI, 0, &val);
	if (ret)
		ISP_ERR("%s(%d),ioctl  IMP_ISP_Tuning_Ae_SetROI failed!\n", __func__, __LINE__);
	return ret;
}

int IMP_ISP_Tuning_AE_GetROI(uint8_t roi[4])
{
	uint32_t val = 0;
	int ret;

	if (CHECK(roi))
		return -1;
	ret = isp_tuning_ctrl(gISPdev, TUNING_GET, CID_AE_ROI, 0, &val);
	if (!ret)
		memcpy(roi, &val, sizeof(val));
	return ret;
}

int IMP_ISP_Tuning_SetWDRAttr(int mode)
{
	struct ispdev *dev = dev_running();
	int ret;

	if (!dev)
		return -1;
	if (isp_tuning_data.wdr == mode)
		return 0;
	ret = ctrl_set(dev, CID_WDR, mode);
	if (!ret)
		isp_tuning_data.wdr = mode;
	return ret;
}

/* after an error: the last one */
int IMP_ISP_Tuning_GetWDRAttr(int *mode)
{
	struct ispdev *dev = dev_running();
	int ret;

	if (!dev || !mode)
		return -1;
	ret = ctrl_get(dev, CID_WDR, (uint32_t *)&isp_tuning_data.wdr);
	*mode = isp_tuning_data.wdr;
	return ret;
}

/* registers of the statistics for the focus, 16 bits of each are used */
#define AF_METRICS	0x880
#define AF_THRESHOLD	0x884
#define AF_THRESHOLD_ON	0x88c

/* the registers or NULL; isp_use_end() after it in any case */
static uint8_t *use_regs(void)
{
	uint8_t *regs;

	pthread_mutex_lock(&isp_use.lock);
	regs = gISPdev ? gISPdev->regs : NULL;
	isp_use.users++;
	pthread_mutex_unlock(&isp_use.lock);
	return regs;
}

int IMP_ISP_Tuning_SetAFThreshold(uint16_t threshold)
{
	uint8_t *regs = use_regs();

	if (regs) {
		*(volatile uint16_t *)(regs + AF_THRESHOLD_ON) = 1;
		*(volatile uint16_t *)(regs + AF_THRESHOLD) = threshold;
	}
	isp_use_end();
	return regs ? 0 : -1;
}

int IMP_ISP_Tuning_GetAFMetrices(uint16_t *metrics)
{
	uint8_t *regs = use_regs();
	int ret = -1;

	/* the original writes through NULL */
	if (regs && metrics) {
		*metrics = *(volatile uint32_t *)(regs + AF_METRICS);
		ret = 0;
	}
	isp_use_end();
	return ret;
}

#if ISP_GEN == 0
#define MESH_SHADING	0x380

int IMP_ISP_Tuning_SetMeshShadingScale(uint32_t scale)
{
	uint8_t *regs = use_regs();
	volatile uint32_t *reg;

	if (regs) {
		reg = (volatile uint32_t *)(regs + MESH_SHADING);
		*reg = (*reg & ~(7 << 2)) | (scale & 7) << 2;
	}
	isp_use_end();
	return regs ? 0 : -1;
}
#endif
#endif

/* ------------------------- noise reduction over time ----------------------- */

static int temper_mode(struct ispdev *dev, int mode)
{
	int ret;

	if (isp_tuning_data.temper.mode == mode)
		return 0;
	ret = ctrl_set(dev, CID_TEMPER_MODE, mode);
	if (!ret)
		isp_tuning_data.temper.mode = mode;
	return ret;
}

#if ISP_GEN == 0
/* the driver gets the address of the strength */
#define TEMPER_ARG(attr)	((uint32_t)(uintptr_t)&(attr)->strength)
#elif ISP_GEN == 1
#define TEMPER_ARG(attr)	((uint32_t)(uintptr_t)(attr))
#else
#define TEMPER_ARG(attr)	((attr)->strength)
#endif

static int temper_strength(struct ispdev *dev, uint32_t cid, uint32_t val, uint8_t strength)
{
	int ret = isp_tuning_ctrl(dev, TUNING_SET, cid, 0, &val);

	if (!ret) {
		isp_tuning_data.temper.strength = strength;
#if ISP_GEN == 1
		isp_tuning_data.strength_unknown = 0;
#endif
	}
	return ret;
}

static int strength_unknown(struct ispdev *dev)
{
	(void)dev;
#if ISP_GEN == 1
	return isp_tuning_data.strength_unknown;
#else
	return 0;
#endif
}

int IMP_ISP_Tuning_SetTemperDnsCtl(const struct isp_temper *attr)
{
	struct ispdev *dev = dev_running();
	int ret;

	if (!dev || !attr)
		return -1;
	if (denoise_by_encoder) {
		ISP_ERR("%s(%d) Into Temper control\n", __func__, __LINE__);
		return 0;
	}
	ret = temper_mode(dev, attr->mode);
	if (ret || attr->mode != TEMPER_MANUAL)
		return ret;
	if (attr->strength == isp_tuning_data.temper.strength && !strength_unknown(dev))
		return 0;
	return temper_strength(dev, CID_TEMPER_MANUAL, attr->strength, attr->strength);
}

int IMP_ISP_Tuning_SetTemperDnsAttr(const struct isp_temper *attr)
{
	struct ispdev *dev = dev_running();
	int ret;

	if (!dev || !attr)
		return -1;
	if (denoise_by_encoder) {
		ISP_ERR("%s(%d), Into Temper control\n", __func__, __LINE__);
		return 0;
	}
#if ISP_GEN == 1
	/* the driver takes the mode from it too */
	ret = SIMPLE_PTR(TUNING_SET, CID_TEMPER_STRENGTH, attr, TEMPER_ERROR);
	/* the original also remembers what the driver refused */
	if (!ret) {
		isp_tuning_data.temper = *attr;
		isp_tuning_data.strength_unknown = 0;
	}
	return ret;
#else
	ret = temper_mode(dev, attr->mode);
#if ISP_GEN == 0
	/* whatever the driver said to the mode, as in the original */
	if (attr->mode == TEMPER_RANGE) {
		if (attr->max < attr->min) {
			ISP_ERR("The temper range is abnormal!\n");
			return -1;
		}
		return set_range(attr->max, attr->min, TEMPER_SET, TEMPER_VALUE, TEMPER_VALUE_SET,
				 TEMPER_ERROR, __func__, __LINE__);
	}
#endif
	if (ret || attr->mode != TEMPER_MANUAL)
		return ret;
	return temper_strength(dev, CID_TEMPER_STRENGTH, TEMPER_ARG(attr), attr->strength);
#endif
}

#if ISP_GEN == 1
int IMP_ISP_Tuning_GetTemperDnsAttr(struct isp_temper *attr)
{
	struct ispdev *dev = dev_running();

	if (!dev || !attr)
		return -1;
	if (SIMPLE_PTR(TUNING_GET, CID_TEMPER_STRENGTH, attr, TEMPER_ERROR))
		return -1;
	isp_tuning_data.temper = *attr;
	return 0;
}
#elif ISP_GEN == 0
int IMP_ISP_Tuning_GetTemperDnsAttr(struct isp_temper *attr)
{
	uint8_t image[IMAGE_ATTR_SIZE] __attribute__((aligned(4))) = { 0 };
	struct ispdev *dev = dev_running();
	uint32_t val;
	int ret;

	if (!dev || !attr)
		return -1;
	ctrl_get(dev, CID_TEMPER_MODE, (uint32_t *)&isp_tuning_data.temper.mode);
	/* the old way to ask; what comes is not used */
	val = TEMPER_ARG(attr);
	isp_tuning_ctrl(dev, TUNING_GET, CID_TEMPER_STRENGTH, 0, &val);
	*attr = isp_tuning_data.temper;
	ret = image_attr(TUNING_GET, image, TEMPER_ERROR, __func__, __LINE__);
	attr->mode = image[TEMPER_BY_HAND] ? TEMPER_MANUAL : TEMPER_AUTO;
	attr->strength = image[TEMPER_VALUE];
	attr->max = image[TEMPER_VALUE + 1];
	attr->min = image[TEMPER_VALUE + 2];
	return ret;
}
#else
/* the result is only that of the strength */
int IMP_ISP_Tuning_GetTemperDnsAttr(struct isp_temper *attr)
{
	struct ispdev *dev = dev_running();
	uint32_t val = 0;
	int ret;

	if (!dev || !attr)
		return -1;
	ctrl_get(dev, CID_TEMPER_MODE, (uint32_t *)&isp_tuning_data.temper.mode);
	ret = isp_tuning_ctrl(dev, TUNING_GET, CID_TEMPER_STRENGTH, 0, &val);
	if (!ret)
		isp_tuning_data.temper.strength = val;
	*attr = isp_tuning_data.temper;
	return ret;
}
#endif

/* --------------------------- mirroring, day and night ---------------------- */

#define TEMPER_FLIP	40		/* strength for the time of the change */
#define TEMPER_FLIP_US	120000

static int flip_ctrl(struct ispdev *dev, uint32_t id, uint32_t on)
{
	if (id == CID_HFLIP_VFLIP)
		return isp_tuning_ctrl(dev, TUNING_SET, id, 0, &on);
	return ctrl_set(dev, id, on);
}

/*
 * The last picture is mirrored the other way: the automatic noise reduction
 * would mix it in, so the strength is fixed until that is over.
 */
static int set_flip(uint32_t id, uint32_t on, int temper, const char *func, int line)
{
	const struct isp_temper weak = { .mode = TEMPER_MANUAL, .strength = TEMPER_FLIP };
	struct isp_temper old = { 0 };
	struct ispdev *dev = gISPdev;
	int ret = 0;

	if (!dev || !dev->tuning) {
		ISP_LOG_AT(LOG_ERROR, func, line, "%s(%d), tuning is NULL\n", func, line);
		return -1;
	}
	if (dev->tuning_state != TUNING_RUN) {
		ISP_LOG_AT(LOG_ERROR, func, line,
			   "%s(%d), ispdev->tuning_state is ISPDEV_STATE_RUN\n", func, line);
		return -1;
	}
	if (temper) {
		ret = IMP_ISP_Tuning_GetTemperDnsAttr(&old);
		if (!ret && old.mode == TEMPER_AUTO)
			ret = IMP_ISP_Tuning_SetTemperDnsAttr(&weak);
		if (ret)
			ISP_LOG_AT(LOG_ERROR, func, line, CTRL_FAILED, func, line);
	}
	if (id == CID_HFLIP_VFLIP)
		ret = 0;
	ret += flip_ctrl(dev, id, on);
	if (ret < 0)
		ISP_LOG_AT(LOG_ERROR, func, line, id == CID_HFLIP_VFLIP ?
			   "%s(%d), set IMAGE_TUNING_CID_HVFLIP failed\n" : CTRL_FAILED, func, line);
	if (temper && old.mode == TEMPER_AUTO) {
		usleep(TEMPER_FLIP_US);
		ret += IMP_ISP_Tuning_SetTemperDnsAttr(&old);
		if (ret)
			ISP_LOG_AT(LOG_ERROR, func, line, CTRL_FAILED, func, line);
	}
#if ISP_GEN >= 2
	set_framesource_changewait_cnt();
#endif
	return ret;
}

int IMP_ISP_Tuning_SetISPHflip(int on)
{
	return set_flip(CID_HFLIP, on, 1, __func__, __LINE__);
}

int IMP_ISP_Tuning_SetISPVflip(int on)
{
	return set_flip(CID_VFLIP, on, !denoise_by_encoder, __func__, __LINE__);
}

#if ISP_GEN < 2
/* the error of the noise reduction does not count here, as in the original */
int IMP_ISP_Tuning_SetISPHVflip(int horizontal, int vertical)
{
	return set_flip(CID_HFLIP_VFLIP, horizontal << 16 | vertical, 1, __func__, __LINE__);
}

int IMP_ISP_Tuning_GetISPHVflip(int *horizontal, int *vertical)
{
	struct ispdev *dev = dev_running();
	uint32_t val = 0;
	int ret;

	if (!dev || !horizontal || !vertical)
		return -1;
	ret = isp_tuning_ctrl(dev, TUNING_GET, CID_HFLIP_VFLIP, 0, &val);
	if (ret) {
		ISP_ERR(TEMPER_ERROR, __func__, __LINE__);
		return ret;
	}
	*horizontal = val >> 16;
	*vertical = val & 0xffff;
	return 0;
}
#endif

/* by night the encoder reduces the noise, if it can */
int IMP_ISP_Tuning_SetISPRunningMode(int mode)
{
	struct ispdev *dev = gISPdev;
	uint32_t val = mode;
	uint32_t type = (mode + 1) << 8;
	struct isp_tuning *tuning;
	int ret;

	if (!dev || !dev->tuning) {
		ISP_ERR(NO_DEV);
		return -1;
	}
	tuning = &isp_tuning_data;
	pthread_mutex_lock(&isp_mode_mutex);
#ifdef ISP_HAS_NCU
	if (mode == 0)
		isp_ncu_day(dev);
#else
	if (mode == 0 && !IMP_Encoder_DisableAllNCUDenoise())
		denoise_by_encoder = 0;
#endif
	ret = isp_tuning_ctrl(dev, TUNING_SET, CID_DAY_NIGHT, 0, &val);
	if (!ret) {
		ctrl_set(dev, CID_CONTRAST, type | tuning->contrast[0]);
		ctrl_set(dev, CID_BRIGHTNESS, type | tuning->brightness[0]);
		ctrl_set(dev, CID_SATURATION, type | tuning->saturation[0]);
		ret = ctrl_set(dev, CID_SHARPNESS, type | tuning->sharpness[0]);
	}
#ifdef ISP_HAS_NCU
	isp_ncu_changed(dev, mode);
#else
	if (mode == 1) {
		denoise_by_encoder = 1;
		if (IMP_Encoder_EnableAllNCUDenoise()) {
			denoise_by_encoder = 0;
			ISP_LOG(LOG_INFO, "EnableAllNCUDenoise!\n");
		}
		/* whatever the driver said, as in the original */
		ret = 0;
	}
#endif
#if ISP_GEN >= 2
	set_framesource_changewait_cnt();
#endif
	pthread_mutex_unlock(&isp_mode_mutex);
	return ret;
}

/* --------------------------- tables of the driver -------------------------- */

/* pairs of a gain and a value for it */
struct isp_table {
	uint32_t id;
	uint32_t rows;
	uint32_t columns;
	uint32_t width;		/* bytes of an element */
	uint32_t get;
	void *data;
};

enum { TABLE_DP_SLOPE = 0x53, TABLE_SINTER_STRENGTH = 0x6d, TABLE_TEMPER_STRENGTH = 0x84 };

#define TABLE_ERROR	"%s(%d),ioctl  IMAGE_TUNING_CID_HILIGHT_DEPRESS_STRENGTH!\n"
#define RATIO_MAX	200

/* sets the values of a table to a percentage of what they are */
static int isp_table_tuning_ratio(uint32_t id, uint32_t ratio)
{
	struct ispdev *dev = gISPdev;
	struct isp_table table = { .id = id, .get = 1 };
	uint32_t arg = (uintptr_t)&table;
	uint32_t i;
	size_t size;

	if (!dev || !dev->tuning) {
		ISP_ERR(NO_DEV);
		return -1;
	}
	if (dev->tuning_state != TUNING_RUN)
		return -1;
	/* without memory: only the size */
	if (isp_tuning_ctrl(dev, TUNING_GET, CID_TABLE, 0, &arg)) {
		ISP_ERR(TABLE_ERROR, __func__, __LINE__);
		return -1;
	}
	size = table.rows * table.columns * table.width;
	/* the original writes behind a table of one column */
	if (!size || table.columns < 2) {
		ISP_ERR("size error !\n");
		return -1;
	}
	table.data = malloc(size);
	if (!table.data) {
		ISP_ERR("malloc error !\n");
		return -1;
	}
	table.get = 1;
	arg = (uintptr_t)&table;
	if (isp_tuning_ctrl(dev, TUNING_GET, CID_TABLE, 0, &arg))
		goto error;
	for (i = 0; i < table.rows; i++) {
		void *data = table.data;

		switch (table.width) {
		case 1:
			((uint8_t *)data)[2 * i + 1] = ((uint8_t *)data)[2 * i + 1] * ratio / 100;
			break;
		case 2:
			((uint16_t *)data)[2 * i + 1] = ((uint16_t *)data)[2 * i + 1] * ratio / 100;
			break;
		case 4:
			((uint32_t *)data)[2 * i + 1] = ((uint32_t *)data)[2 * i + 1] * ratio / 100;
			break;
		default:
			goto error;
		}
	}
	table.get = 0;
	arg = (uintptr_t)&table;
	if (isp_tuning_ctrl(dev, TUNING_SET, CID_TABLE, 0, &arg))
		goto error;
	free(table.data);
	return 0;
error:
	ISP_ERR(TABLE_ERROR, __func__, __LINE__);
	free(table.data);
	return -1;
}

#define SET_RATIO(name, table)							\
int name(uint32_t ratio)							\
{										\
	struct ispdev *dev = gISPdev;						\
	int ret;								\
										\
	if (!dev || dev->tuning_state != TUNING_RUN)				\
		return -1;							\
	ret = isp_table_tuning_ratio(table, ratio < RATIO_MAX ? ratio : RATIO_MAX);	\
	if (ret)								\
		ISP_ERR("%s(%d),isp_table_tuning_ratio\n", __func__, __LINE__);	\
	return ret;								\
}

SET_RATIO(IMP_ISP_Tuning_SetSinterStrength, TABLE_SINTER_STRENGTH)
SET_RATIO(IMP_ISP_Tuning_SetDPStrength, TABLE_DP_SLOPE)
#if ISP_GEN < 2
SET_RATIO(IMP_ISP_Tuning_SetTemperStrength, TABLE_TEMPER_STRENGTH)
#endif
#endif
