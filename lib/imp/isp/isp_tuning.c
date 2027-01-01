// SPDX-License-Identifier: MIT
/* The controls of the ISP core, through /dev/isp-m0. */
#include <stdio.h>
#include <string.h>

#include "isp.h"
#include "isp_use.h"
#include "isp_convert.h"

#define NO_DEV	"get_ispdev error !\n"

pthread_mutex_t isp_mode_mutex = PTHREAD_MUTEX_INITIALIZER;
#if ISP_GEN >= 3
int is_isp_day = 1;
#endif

/* the drivers of T10 and T20 want the address of these values */
static int by_address(unsigned int cid)
{
	return ISP_GEN == 0 &&
	       (cid == CID_FPS || cid == CID_DAY_NIGHT || cid == CID_TOTAL_GAIN);
}

/* one of the core's own controls: gets or sets */
int isp_tuning_ctrl(struct ispdev *dev, int dir, unsigned int cid, int sensor, uint32_t *value)
{
	struct isp_tuning_arg arg = { .dir = dir, .cid = cid, .value = *value };
	int ret;

#if ISP_SENSORS > 1
	arg.sensor = sensor;
#else
	(void)sensor;
#endif
	if (by_address(cid)) {
		arg.value = (uintptr_t)value;
		return isp_tuning_ioctl(dev, VIDIOC_ISP_TUNING, &arg);
	}
	ret = isp_tuning_ioctl(dev, VIDIOC_ISP_TUNING, &arg);
	*value = arg.value;
	return ret;
}

/* 0 when controls can be used; without a message when tuning stands still */
int isp_tuning_check(const void *arg, int need_arg, const char *func, int line)
{
	struct ispdev *dev = gISPdev;

	if (!dev || !dev->tuning || (need_arg && !arg)) {
		ISP_LOG_AT(LOG_ERROR, func, line, NO_DEV);
		return -1;
	}
	return dev->tuning_state == TUNING_RUN ? 0 : -1;
}

#define CHECK(arg)	isp_tuning_check(arg, 1, __func__, __LINE__)
#define CHECK_DEV()	isp_tuning_check(NULL, 0, __func__, __LINE__)

/*
 * The body of most functions. A pointer goes to the driver as it is; a value
 * that the driver gives is stored at val, 0 after an error.
 */
static int tuning_simple(int dir, unsigned int cid, int sensor, uint32_t arg, uint32_t *val,
			 const char *error, const char *func, int line)
{
	int ret = isp_tuning_ctrl(gISPdev, dir, cid, sensor, &arg);

	if (ret)
		ISP_LOG_AT(LOG_ERROR, func, line, error, func, line);
	if (val)
		*val = ret ? 0 : arg;
	return ret;
}

#define SIMPLE(dir, cid, sensor, arg, val, text)				\
	tuning_simple(dir, cid, sensor, (uint32_t)(uintptr_t)(arg), val,	\
		      "%s(%d),ioctl" text "\n", __func__, __LINE__)

#define SET_VAL(name, sensor, cid, text)					\
int name(uint32_t arg)								\
{										\
	if (CHECK_DEV())							\
		return -1;							\
	return SIMPLE(TUNING_SET, cid, sensor, arg, NULL, text);		\
}

#define SET_PTR(name, sensor, cid, text)					\
int name(void *arg)								\
{										\
	if (CHECK(arg))								\
		return -1;							\
	return SIMPLE(TUNING_SET, cid, sensor, arg, NULL, text);		\
}

#define GET_PTR(name, sensor, cid, text)					\
int name(void *arg)								\
{										\
	if (CHECK(arg))								\
		return -1;							\
	return SIMPLE(TUNING_GET, cid, sensor, arg, NULL, text);		\
}

#define GET_PTR_ANY(name, sensor, cid, text)					\
int name(void *arg)								\
{										\
	if (CHECK_DEV())							\
		return -1;							\
	return SIMPLE(TUNING_GET, cid, sensor, arg, NULL, text);		\
}

#define GET_VAL(name, sensor, cid, text)					\
int name(uint32_t *arg)								\
{										\
	if (CHECK(arg))								\
		return -1;							\
	return SIMPLE(TUNING_GET, cid, sensor, 0, arg, text);			\
}

#define ONE(kind, name, cid, text)	kind(name, 0, cid, text)
#if ISP_SENSORS > 1
#define BOTH(kind, name, cid, text)	kind(name, 0, cid, text) kind(name##_Sec, 1, cid, text)
#else
#define BOTH(kind, name, cid, text)	kind(name, 0, cid, text)
#endif
#define NONE(kind, name, cid, text)

/* which chips have a function */
#define ALL		BOTH
#define ALL_ONE		ONE
#if ISP_GEN >= 2
#define T21_UP		BOTH
#define T21_UP_ONE	ONE
#else
#define T21_UP		NONE
#define T21_UP_ONE	NONE
#endif
#if ISP_GEN == 2
#define T21		ONE
#else
#define T21		NONE
#endif
#if ISP_GEN >= 3
#define NEW		BOTH
#else
#define NEW		NONE
#endif
#if ISP_GEN < 2
#define APICAL		ONE
#else
#define APICAL		NONE
#endif
#if ISP_GEN == 0
#define T10_T20		ONE
#else
#define T10_T20		NONE
#endif
#ifdef ISP_HAS_WDR
#define WDR		ONE
#else
#define WDR		NONE
#endif

#include "isp_tuning_table.h"

/* ------------------------ values that need more work ----------------------- */

#define SET_BCSH_HUE(name, sensor)						\
int name(uint8_t hue)								\
{										\
	if (CHECK_DEV())							\
		return -1;							\
	return SIMPLE(TUNING_SET, 0x08000101, sensor, hue, NULL,		\
		      "  IMAGE_TUNING_CID_BCSH_HUE!");				\
}

#define GET_BCSH_HUE(name, sensor)						\
int name(uint8_t *hue)								\
{										\
	uint32_t val;								\
	int ret;								\
										\
	if (CHECK(hue))								\
		return -1;							\
	ret = SIMPLE(TUNING_GET, 0x08000101, sensor, 0, &val,			\
		     "  IMAGE_TUNING_CID_BCSH_HUE!");				\
	*hue = val;								\
	return ret;								\
}

#if ISP_GEN >= 3
SET_BCSH_HUE(IMP_ISP_Tuning_SetBcshHue, 0)
SECOND(SET_BCSH_HUE(IMP_ISP_Tuning_SetBcshHue_Sec, 1))
GET_BCSH_HUE(IMP_ISP_Tuning_GetBcshHue, 0)
SECOND(GET_BCSH_HUE(IMP_ISP_Tuning_GetBcshHue_Sec, 1))

/* bit 0 horizontal, bit 1 vertical */
#define SET_HVFLIP(name, sensor)						\
int name(uint32_t mode)								\
{										\
	if (CHECK_DEV())							\
		return -1;							\
	if (mode > 3) {								\
		ISP_ERR("FLIP Can not support this Mode!\n");			\
		return -1;							\
	}									\
	return SIMPLE(TUNING_SET, CID_HVFLIP, sensor, mode, NULL,		\
		      "  IMAGE_TUNING_CID_HV_FLIP!");				\
}

SET_HVFLIP(IMP_ISP_Tuning_SetHVFLIP, 0)
SECOND(SET_HVFLIP(IMP_ISP_Tuning_SetHVFLIP_Sec, 1))
#endif

/* the only one of the pointers that fails without a message */
#define GET_RGB_COEFFT(name, sensor)						\
int name(void *attr)								\
{										\
	uint32_t val = (uintptr_t)attr;						\
										\
	if (CHECK(attr))							\
		return -1;							\
	return isp_tuning_ctrl(gISPdev, TUNING_GET, CID_RGB_COEFFT, sensor, &val);	\
}

GET_RGB_COEFFT(IMP_ISP_Tuning_Awb_GetRgbCoefft, 0)
SECOND(GET_RGB_COEFFT(IMP_ISP_Tuning_Awb_GetRgbCoefft_Sec, 1))

/* IMPISPWB; its mode stays */
struct isp_wb {
	int mode;
	uint16_t rgain;
	uint16_t bgain;
};

#define GET_WB_STATIS(name, sensor, cid)					\
int name(struct isp_wb *wb)							\
{										\
	uint32_t val = 0;							\
	int ret;								\
										\
	if (CHECK(wb))								\
		return -1;							\
	ret = isp_tuning_ctrl(gISPdev, TUNING_GET, cid, sensor, &val);		\
	if (!ret) {								\
		wb->rgain = val >> 16;						\
		wb->bgain = val;						\
	}									\
	return ret;								\
}

GET_WB_STATIS(IMP_ISP_Tuning_GetWB_Statis, 0, CID_WB_STATIS)
SECOND(GET_WB_STATIS(IMP_ISP_Tuning_GetWB_Statis_Sec, 1, CID_WB_STATIS))
#if ISP_GEN >= 2
GET_WB_STATIS(IMP_ISP_Tuning_GetWB_GOL_Statis, 0, CID_WB_GOL_STATIS)
#else
GET_WB_STATIS(IMP_ISP_Tuning_Awb_GetCwfShift, 0, CID_CWF_SHIFT)

int IMP_ISP_Tuning_Awb_SetCwfShift(const struct isp_wb *wb)
{
	if (CHECK(wb))
		return -1;
	return SIMPLE(TUNING_SET, CID_CWF_SHIFT, 0, wb->rgain << 16 | wb->bgain, NULL,
		      "  IMAGE_TUNING_CID_AWB_CWF_SHIFT failed!");
}
#endif
SECOND(GET_WB_STATIS(IMP_ISP_Tuning_GetWB_GOL_Statis_Sec, 1, CID_WB_GOL_STATIS))

/* IMPISPEVAttr */
struct isp_ev {
	uint32_t val[6];
};

#define GET_EV(name, sensor)							\
int name(struct isp_ev *attr)							\
{										\
	struct isp_ev ev = { { 0 } };						\
	int ret;								\
										\
	if (CHECK(attr))							\
		return -1;							\
	ret = SIMPLE(TUNING_GET, CID_EV, sensor, &ev, NULL,			\
		     "  IMAGE_TUNING_CID_ISP_EV_ATTR!");			\
	*attr = ev;								\
	return ret;								\
}

GET_EV(IMP_ISP_Tuning_GetEVAttr, 0)
SECOND(GET_EV(IMP_ISP_Tuning_GetEVAttr_Sec, 1))

/* IMPISPWaitFrameAttr */
struct isp_wait_frame {
	uint32_t timeout;
	uint64_t count;
};

/* the driver writes 8 bytes more than the user has room for */
struct isp_wait_frame_arg {
	uint32_t timeout;
	uint64_t count;
	uint64_t reserved;
};

#define WAIT_FRAME(name, sensor)						\
int name(struct isp_wait_frame *attr)						\
{										\
	struct isp_wait_frame_arg wait = { .timeout = 0 };			\
	int ret;								\
										\
	if (CHECK(attr))							\
		return -1;							\
	wait.timeout = attr->timeout;					\
	ret = SIMPLE(TUNING_GET, CID_WAIT_FRAME, sensor, &wait, NULL,		\
		     "  IMAGE_TUNING_CID_ISP_EV_ATTR!");			\
	attr->count = wait.count;						\
	return ret;								\
}

WAIT_FRAME(IMP_ISP_Tuning_WaitFrame, 0)
SECOND(WAIT_FRAME(IMP_ISP_Tuning_WaitFrame_Sec, 1))

/* also without the state: DisableTuning and this one can meet */
#define GET_TOTAL_GAIN(name, sensor)						\
int name(uint32_t *gain)							\
{										\
	struct ispdev *dev = gISPdev;						\
	uint32_t val = 0;							\
	int ret;								\
										\
	if (!dev || !dev->tuning || !gain) {					\
		ISP_ERR(NO_DEV);						\
		return -1;							\
	}									\
	ret = isp_tuning_ctrl(dev, TUNING_GET, CID_TOTAL_GAIN, sensor, &val);	\
	/* T10 and T20: 0 after an error */					\
	if (!ret || ISP_GEN == 0)						\
		*gain = val;							\
	return ret;								\
}

GET_TOTAL_GAIN(IMP_ISP_Tuning_GetTotalGain, 0)
SECOND(GET_TOTAL_GAIN(IMP_ISP_Tuning_GetTotalGain_Sec, 1))

#if ISP_GEN >= 3
static int set_mode(unsigned int cid, int sensor, uint32_t mode, int *day,
		    const char *func, int line)
{
	struct ispdev *dev = gISPdev;
	int ret;

	if (!dev || !dev->tuning) {
		ISP_LOG_AT(LOG_ERROR, func, line, NO_DEV);
		return -1;
	}
	pthread_mutex_lock(&isp_mode_mutex);
	if (day)
		*day = mode == 0;
	ret = isp_tuning_ctrl(dev, TUNING_SET, cid, sensor, &mode);
	set_framesource_changewait_cnt();
	pthread_mutex_unlock(&isp_mode_mutex);
	return ret;
}

#define SET_MODE(name, sensor, cid, day)						\
int name(int mode)								\
{										\
	return set_mode(cid, sensor, mode, day, __func__, __LINE__);		\
}

SET_MODE(IMP_ISP_Tuning_SetISPRunningMode, 0, CID_DAY_NIGHT, &is_isp_day)
SECOND(SET_MODE(IMP_ISP_Tuning_SetISPRunningMode_Sec, 1, CID_DAY_NIGHT, NULL))
SET_MODE(IMP_ISP_Tuning_SetISPCustomMode, 0, CID_CUSTOM_MODE, NULL)
SECOND(SET_MODE(IMP_ISP_Tuning_SetISPCustomMode_Sec, 1, CID_CUSTOM_MODE, NULL))
#endif

#define GET_MODE(name, sensor, cid)						\
int name(int *mode)								\
{										\
	uint32_t val = 0;							\
	int ret;								\
										\
	if (CHECK(mode))							\
		return -1;							\
	ret = isp_tuning_ctrl(gISPdev, TUNING_GET, cid, sensor, &val);		\
	if (!ret)								\
		*mode = val;							\
	return ret;								\
}

#if ISP_GEN >= 3
GET_MODE(IMP_ISP_Tuning_GetISPCustomMode, 0, CID_CUSTOM_MODE)
SECOND(GET_MODE(IMP_ISP_Tuning_GetISPCustomMode_Sec, 1, CID_CUSTOM_MODE))
#endif
GET_MODE(IMP_ISP_Tuning_GetISPRunningMode, 0, CID_DAY_NIGHT)
SECOND(GET_MODE(IMP_ISP_Tuning_GetISPRunningMode_Sec, 1, CID_DAY_NIGHT))

#if ISP_GEN >= 3
/* -------------------------------- the masks ------------------------------- */

/* IMPISPMASKAttr */
struct isp_mask {
	struct {
		uint8_t enable;
		uint16_t top, left, width, height;
		uint8_t color[3];
	} block[3][4];
	int yuv;		/* else the colours are RGB */
};

/* the driver wants YUV; the colours of the caller are changed to that */
#define SET_MASK(name, sensor)							\
int name(struct isp_mask *attr)							\
{										\
	int i;									\
										\
	/* the original reads through NULL */					\
	if (CHECK(attr))							\
		return -1;							\
	for (i = 0; !attr->yuv && i < 12; i++) {				\
		uint8_t *c = attr->block[i / 4][i % 4].color;			\
		struct isp_rgb_yuv yuv = isp_rgb_to_yuv(c);			\
										\
		memcpy(c, yuv.c, sizeof(yuv.c));				\
	}									\
	return SIMPLE(TUNING_SET, CID_MASK, sensor, attr, NULL,			\
		      "  IMP_ISP_Tuning_SetMask!");				\
}

SET_MASK(IMP_ISP_Tuning_SetMask, 0)
SECOND(SET_MASK(IMP_ISP_Tuning_SetMask_Sec, 1))
BOTH(GET_PTR, IMP_ISP_Tuning_GetMask, CID_MASK, "  IMP_ISP_Tuning_GetMask!")

/* ------------------------------ colour matrix ------------------------------ */

#define SET_CCM(name, sensor)							\
int name(struct isp_ccm *attr)							\
{										\
	struct isp_ccm_arg arg = { 0 };						\
	int i;									\
										\
	/* the original reads through NULL */					\
	if (CHECK(attr))							\
		return -1;							\
	arg.manual = attr->manual;						\
	arg.sat = attr->sat;							\
	for (i = 0; i < 9; i++)							\
		arg.m[i] = ccm_to_reg(&attr->m[i]);				\
	return SIMPLE(TUNING_SET, CID_CCM, sensor, &arg, NULL,			\
		      " IMP_ISP_Tuning_SetCCMAttr!");				\
}

#define GET_CCM(name, sensor)							\
int name(struct isp_ccm *attr)							\
{										\
	struct isp_ccm_arg arg = { 0 };						\
	int ret;								\
	int i;									\
										\
	if (CHECK(attr))							\
		return -1;							\
	ret = SIMPLE(TUNING_GET, CID_CCM, sensor, &arg, NULL,			\
		     " IMP_ISP_Tuning_GetCCMAttr!");				\
	attr->manual = arg.manual;						\
	attr->sat = arg.sat;							\
	for (i = 0; i < 9; i++)							\
		attr->m[i] = ccm_from_reg(arg.m[i]);				\
	return ret;								\
}

SET_CCM(IMP_ISP_Tuning_SetCCMAttr, 0)
SECOND(SET_CCM(IMP_ISP_Tuning_SetCCMAttr_Sec, 1))
GET_CCM(IMP_ISP_Tuning_GetCCMAttr, 0)
SECOND(GET_CCM(IMP_ISP_Tuning_GetCCMAttr_Sec, 1))

/* -------------------------------- exposure -------------------------------- */

/* struct tisp_ae_ctrls of the driver, in words */
#define AE_CTRLS	(0xa0 / 4)

/* where the driver has the words of IMPISPAEAttr */
static const uint8_t ae_attr_map[] = {
	0x00 / 4,				/* freeze */
	0x34 / 4, 0x0c / 4,			/* time: manual, value */
	0x38 / 4, 0x04 / 4,			/* analog gain */
	0x90 / 4, 0x08 / 4,			/* digital gain of the sensor */
	0x3c / 4, 0x10 / 4,			/* digital gain of the ISP */
#ifdef ISP_HAS_WDR
	/* the same for the short frame */
	0x60 / 4,
	0x40 / 4, 0x4c / 4,
	0x44 / 4, 0x48 / 4,
	0x94 / 4, 0x64 / 4,
	0x68 / 4, 0x6c / 4,
#endif
};
#define AE_ATTR_WORDS	(sizeof(ae_attr_map) / sizeof(ae_attr_map[0]))

#define SET_AE_ATTR(name, sensor)						\
int name(const uint32_t *attr)							\
{										\
	uint32_t ctrls[AE_CTRLS] = { 0 };					\
	size_t i;								\
										\
	/* the original reads through NULL */					\
	if (CHECK(attr))							\
		return -1;							\
	for (i = 0; i < AE_ATTR_WORDS; i++)					\
		ctrls[ae_attr_map[i]] = attr[i];				\
	return SIMPLE(TUNING_SET, CID_AE_ATTR, sensor, ctrls, NULL,		\
		      " IMP_ISP_Tuning_SetAeAttr!");				\
}

#define GET_AE_ATTR(name, sensor)						\
int name(uint32_t *attr)							\
{										\
	uint32_t ctrls[AE_CTRLS] = { 0 };					\
	size_t i;								\
	int ret;								\
										\
	if (CHECK(attr))							\
		return -1;							\
	ret = SIMPLE(TUNING_GET, CID_AE_ATTR, sensor, ctrls, NULL,		\
		     " IMP_ISP_Tuning_GetAeAttr!");				\
	for (i = 0; i < AE_ATTR_WORDS; i++)					\
		attr[i] = ctrls[ae_attr_map[i]];				\
	return ret;								\
}

SET_AE_ATTR(IMP_ISP_Tuning_SetAeAttr, 0)
SECOND(SET_AE_ATTR(IMP_ISP_Tuning_SetAeAttr_Sec, 1))
GET_AE_ATTR(IMP_ISP_Tuning_GetAeAttr, 0)
SECOND(GET_AE_ATTR(IMP_ISP_Tuning_GetAeAttr_Sec, 1))
#endif
