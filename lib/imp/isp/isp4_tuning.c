// SPDX-License-Identifier: MIT
/* T40 and T41: the node of the tuning and the controls of the picture. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "isp4.h"
#include "isp_convert.h"

#define MASK_FILE	"/tmp/isp_tuning_func"
#define MASK_SIZE	32

/* sensors whose rate the frame source is told when tuning starts */
#define RATE_SENSORS	(ISP_SENSORS < 2 ? ISP_SENSORS : 2)

#define RUNNING		(ISP_ARG | ISP_TUNING | ISP_RUNNING)

static pthread_mutex_t isp_mode_mutex = PTHREAD_MUTEX_INITIALIZER;
int is_isp_day = 1;

/* ------------------------------- on and off ------------------------------ */

int isp_tuning_ctrl(int sensor, int dir, uint32_t cid, uint32_t *value)
{
	struct isp_tuning_arg arg = { sensor, dir, cid, *value };
	int ret = ioctl(gISPdev->tuning_fd, ISPIOC_TUNING, &arg);

	*value = arg.value;
	return ret;
}

int isp_tuning_ptr(int sensor, int dir, uint32_t cid, void *arg)
{
	uint32_t value = (uintptr_t)arg;

	return isp_tuning_ctrl(sensor, dir, cid, &value);
}

/*
 * On the older chips a thread looks after the picture, and this file switches
 * its functions; here it has none, only the file is still written.
 */
static void isp_write_mask(void)
{
	/* zeroed: all of it goes to the file */
	char buf[MASK_SIZE] = "0x00000000\n";
	FILE *f = fopen(MASK_FILE, "w+");

	if (!f)
		return;
	fwrite(buf, 1, sizeof(buf), f);
	fclose(f);
}

int IMP_ISP_EnableTuning(void)
{
	struct ispdev *dev = gISPdev;
	struct isp_tuning *tuning;
	uint32_t fps = 0;

	ISP_TRACE_FUNC(__func__);
	if (!dev)
#ifdef CHIP_T41
		return ISP_FAIL(ISP_E_TUNING, "MSG: get_ispdev error!\n");
#else
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: ISPDEV cannot open!\n");
#endif
	if (dev->tuning)
		return 0;
	strcpy(dev->tuning_name, "/dev/isp-m0");
	dev->tuning_fd = open(dev->tuning_name, O_RDWR | O_CLOEXEC, 0);
	if (dev->tuning_fd < 0)
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: Cannot open %s\n", dev->tuning_name);
	tuning = calloc(1, sizeof(*tuning));
	if (!tuning) {
		close(dev->tuning_fd);
		dev->tuning_fd = -1;
#ifdef CHIP_T41
		return ISP_FAIL(ISP_E_TUNING, "MSG: get_ispdev error!\n");
#else
		return ISP_FAIL(ISP_E_TUNING, "MSG: get_ispdev error! [%s:%d]\n", __func__, __LINE__);
#endif
	}
	/* the middle */
	memset(tuning->brightness, 0x80, sizeof(tuning->brightness));
	memset(tuning->contrast, 0x80, sizeof(tuning->contrast));
	memset(tuning->sharpness, 0x80, sizeof(tuning->sharpness));
	memset(tuning->saturation, 0x80, sizeof(tuning->saturation));
	memset(tuning->hue, 0x80, sizeof(tuning->hue));
	dev->tuning = tuning;
	dev->tuning_state = TUNING_RUN;
	for (int i = 0; i < RATE_SENSORS; i++)
		if (dev->sensor[i].state >= ISP_RUN &&
		    !isp_tuning_ctrl(i, TUNING_GET, CID_FPS, &fps))
			set_framesource_fps(fps >> 16, fps & 0xffff);
	isp_write_mask();
	return 0;
}

int IMP_ISP_DisableTuning(void)
{
	struct ispdev *dev = gISPdev;

	ISP_TRACE_FUNC(__func__);
	if (!dev)
#ifdef CHIP_T41
		return 0;
#else
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: ISPDEV cannot open!\n");
#endif
	if (!dev->tuning)
		return 0;
#ifdef CHIP_T41
	isp_raw_exit();
#endif
	free(dev->tuning);
	dev->tuning = NULL;
	close(dev->tuning_fd);
	dev->tuning_fd = -1;
	dev->tuning_state = 0;
	return 0;
}

/* ------------------------------ plain controls ----------------------------- */

/* a control with its message; the checks were done */
static int isp_ctrl_log(int sensor, int dir, uint32_t cid, void *arg, const char *text,
			const char *func, int line)
{
	if (!isp_tuning_ptr(sensor, dir, cid, arg))
		return 0;
	return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_TUNING_IOCTL, "MSG: ioctl %s", text);
}

#define SET_LOG(sensor, cid, arg, text)						\
	isp_ctrl_log(sensor, TUNING_SET, cid, arg, text, __func__, __LINE__)

static int isp_plain(int sensor, int dir, uint32_t cid, void *arg, const char *text,
		     const char *func, int line)
{
	int ret = isp_check(sensor, arg, RUNNING, func, line);

	return ret ? ret : isp_ctrl_log(sensor, dir, cid, arg, text, func, line);
}

#define SET(name, cid, text)	int name(int sensor, void *arg)			\
{ return isp_plain(sensor, TUNING_SET, cid, arg, text, __func__, __LINE__); }
#define GET(name, cid, text)	int name(int sensor, void *arg)			\
{ return isp_plain(sensor, TUNING_GET, cid, arg, text, __func__, __LINE__); }
#define BOTH(kind, ...)		kind(__VA_ARGS__)
#ifdef CHIP_T40
#define T40(kind, ...)		kind(__VA_ARGS__)
#define T41(kind, ...)
#define DIR(what, dir)		"IMAGE_TUNING_CID_" what "(" dir ")!\n"
#else
#define T40(kind, ...)
#define T41(kind, ...)		kind(__VA_ARGS__)
#define DIR(what, dir)		"IMAGE_TUNING_CID_" what "!\n"
#endif

#include "isp4_tuning_table.h"

/* these look at the first word before they hand it on */
int IMP_ISP_Tuning_SetAntiFlickerAttr(int sensor, uint32_t *attr)
{
	int ret = ISP_CHECK(sensor, attr, ISP_ARG | ISP_TUNING);

	if (ret)
		return ret;
	if (gISPdev->tuning_state != TUNING_RUN)
		return ISP_FAIL(ISP_E_TUNING, "MSG: get_tuning error!\n");
	if (*attr > 2)
		return ISP_FAIL(ISP_E_PARAM, "MSG: Antiflicker mode(%d) overflow!!!!\n", *attr);
	return SET_LOG(sensor, CID_ANTIFLICKER, attr, DIR("AE_ANTIFLICKER_ATTR", "SET"));
}

#define GAMMA_CURVES	(ISP_SENSORS == 1 ? 5 : 4)

int IMP_ISP_Tuning_SetGammaAttr(int sensor, uint32_t *attr)
{
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (ret)
		return ret;
	if (*attr >= GAMMA_CURVES)
		return ISP_FAIL(ISP_E_PARAM, "MAG: Gamma type(%d) overflow!\n", *attr);
	return SET_LOG(sensor, CID_GAMMA, attr, DIR("GAMMA_ATTR", "SET"));
}

int IMP_ISP_Tuning_SwitchBin(int sensor, uint32_t *attr)
{
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (ret)
		return ret;
	if (*attr > 1)
		return ISP_FAIL(ISP_E_NOT_SUPPORTED, "MSG: please set the bin state!\n");
	return SET_LOG(sensor, CID_SWITCH_BIN, attr, "IMAGE_TUNING_CID_SWITCH_BIN!\n");
}

#ifdef CHIP_T40
int IMP_ISP_SetScalerLv(int sensor, void *attr)
#else
int IMP_ISP_Tuning_SetScalerLv(int sensor, void *attr)
#endif
{
	/* it does not ask for the tuning, only for its state */
	int ret = ISP_CHECK(sensor, attr, ISP_ARG | ISP_RUNNING);

	if (!ret && isp_tuning_ptr(sensor, TUNING_SET, CID_SCALER_LEVEL, attr))
		ret = ISP_FAIL(ISP_E_TUNING_IOCTL, "MSG: ioctl IMAGE_TUNING_CID_SCALER_LEVEL!\n");
	return ret;
}

int IMP_ISP_Tuning_GetSensorAttr(int sensor, struct isp_sensor_attr *attr)
{
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (!ret && isp_tuning_ptr(sensor, TUNING_GET, CID_SENSOR, attr))
#ifdef CHIP_T41
		ret = ISP_FAIL(ISP_E_IOCTL, "MSG: ioctl IMP_ISP_Tuning_GetSensorAttr!\n");
#else
		ret = ISP_FAIL(ISP_E_IOCTL,
			       "MSG: ioctl IMAGE_TUNING_CID_SENSOR_ATTR_CONTROL(GET)!\n");
#endif
	return ret;
}

/* ------------------------ brightness and its kind ------------------------- */

static int isp_set_level(int sensor, uint32_t cid, uint8_t *value, size_t kept, const char *text,
			 const char *func, int line)
{
	int ret = isp_check(sensor, value, RUNNING | ISP_OWN, func, line);

	if (ret)
		return ret;
	ret = isp_ctrl_log(sensor, TUNING_SET, cid, value, text, func, line);
	if (ret)
		return ret;
	((uint8_t *)gISPdev->tuning)[kept + sensor] = *value;
	return 0;
}

/* the driver cannot be asked: what was set last. T40 looks at no argument. */
static int isp_get_level(int sensor, uint8_t *value, size_t kept, const char *func, int line)
{
	int ret = isp_check(sensor, value, ISP_ARG | ISP_TUNING | ISP_OWN, func, line);

	if (!ret)
		*value = ((uint8_t *)gISPdev->tuning)[kept + sensor];
	return ret;
}

#define LEVEL(what, field, cid, text)						\
int IMP_ISP_Tuning_Set##what(int sensor, uint8_t *value)			\
{										\
	return isp_set_level(sensor, cid, value, offsetof(struct isp_tuning, field),	\
			     DIR(text, "SET"), __func__, __LINE__);		\
}										\
										\
int IMP_ISP_Tuning_Get##what(int sensor, uint8_t *value)			\
{										\
	return isp_get_level(sensor, value, offsetof(struct isp_tuning, field),	\
			     __func__, __LINE__);				\
}

LEVEL(Brightness, brightness, CID_BRIGHTNESS, "BRIGHTNESS")
LEVEL(Contrast, contrast, CID_CONTRAST, "CONTRAST")
LEVEL(Sharpness, sharpness, CID_SHARPNESS, "SHARPNESS")
LEVEL(Saturation, saturation, CID_SATURATION, "SATURATION")
LEVEL(BcshHue, hue, CID_HUE, "BCSH_HUE")

/* -------------------------- mirror, day and night ------------------------- */

#define MSG_HVFLIP	"MSG: HVFLIP Can not support this Mode!\n"

#ifdef CHIP_T41
/* the sensor and the three channels: 0 no, 1 mirrored, 2 upside down, 3 both */
int IMP_ISP_Tuning_SetHVFLIP(int sensor, uint32_t *mode)
{
	int ret = ISP_CHECK(sensor, mode, RUNNING);

	if (ret)
		return ret;
	for (int i = 0; i < 4; i++)
		if (mode[i] > 3)
			return ISP_FAIL(ISP_E_PARAM, MSG_HVFLIP);
	return SET_LOG(sensor, CID_HVFLIP, mode, "IMAGE_TUNING_CID_HV_FLIP!\n");
}
#else
/* the modes of the sensor, then those of the ISP and of both */
int IMP_ISP_Tuning_SetHVFLIP(int sensor, uint32_t *mode)
{
	int ret = ISP_CHECK(sensor, mode, RUNNING | ISP_OWN);

	if (ret)
		return ret;
	if (*mode > 8)
		return ISP_FAIL(ISP_E_PARAM, MSG_HVFLIP);
	ret = SET_LOG(sensor, CID_HVFLIP, mode, "IMAGE_TUNING_CID_HV_FLIP(SET)!\n");
	if (!ret)
		gISPdev->tuning->hvflip[sensor] = *mode;
	return ret;
}

int IMP_ISP_Tuning_GetHVFlip(int sensor, uint32_t *mode)
{
	int ret = isp_check_sensor(sensor, 0, __func__, __LINE__);

	if (ret)
		return ret;
	if (!mode)
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: The data pointer is null!\n");
	if (!gISPdev || !gISPdev->tuning)
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: ISPTUNING cannot open!\n");
	ret = isp_check_sensor(sensor, ISP_OWN, __func__, __LINE__);
	if (ret)
		return ret;
	*mode = gISPdev->tuning->hvflip[sensor];
	return 0;
}
#endif

#ifdef CHIP_T41
#define MSG_RUNNING_MODE	"ISP Running mode (%d) is overflow!\n"
#else
#define MSG_RUNNING_MODE	"MSG: ISP Running mode (%d) is overflow!\n"
#endif

/* day, night or as the user has it */
int IMP_ISP_Tuning_SetISPRunningMode(int sensor, uint32_t *mode)
{
	int ret = ISP_CHECK(sensor, mode, ISP_ARG | ISP_TUNING);

	if (ret)
		return ret;
	if (*mode > 2)
		return ISP_FAIL(ISP_E_PARAM, MSG_RUNNING_MODE, *mode);
	pthread_mutex_lock(&isp_mode_mutex);
	ret = isp_tuning_ptr(sensor, TUNING_SET, CID_DAY_NIGHT, mode);
	if (!ret) {
		is_isp_day = *mode == 0;
		set_framesource_changewait_cnt();
	}
	pthread_mutex_unlock(&isp_mode_mutex);
	return ret;
}

int IMP_ISP_Tuning_GetISPRunningMode(int sensor, uint32_t *mode)
{
	uint32_t value = 0;
	int ret = ISP_CHECK(sensor, mode, RUNNING);

	if (ret)
		return ret;
	if (isp_tuning_ctrl(sensor, TUNING_GET, CID_DAY_NIGHT, &value))
		return ISP_FAIL(ISP_E_TUNING_IOCTL, "ioctl %s", DIR("DAY_OR_NIGHT", "GET"));
	*mode = value;
	return 0;
}

/* -------------------------------- frame rate ------------------------------- */

static int isp_set_fps(int sensor, uint32_t num, uint32_t den, const char *func, int line)
{
	uint32_t value = num << 16 | den;

	if (isp_tuning_ctrl(sensor, TUNING_SET, CID_FPS, &value))
		return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_TUNING_IOCTL,
				   "MSG: ioctl %s", DIR("CONTROL_FPS", "SET"));
	set_framesource_fps(num, den);
	isp_ae_algo_notify(sensor, 0, NULL);
	return 0;
}

static int isp_get_fps(int sensor, uint32_t *num, uint32_t *den)
{
	uint32_t value = 0;
	int ret = isp_tuning_ctrl(sensor, TUNING_GET, CID_FPS, &value);

	if (ret)
		return ret;
	*num = value >> 16;
	*den = value & 0xffff;
	set_framesource_fps(*num, *den);
	return 0;
}

#ifdef CHIP_T41
/* IMPISPSensorFps */
struct isp_fps {
	uint32_t num;
	uint32_t den;
};

int IMP_ISP_Tuning_SetSensorFPS(int sensor, struct isp_fps *fps)
{
	int ret = ISP_CHECK(sensor, fps, ISP_ARG | ISP_TUNING);

	return ret ? ret : isp_set_fps(sensor, fps->num, fps->den, __func__, __LINE__);
}

int IMP_ISP_Tuning_GetSensorFPS(int sensor, struct isp_fps *fps)
{
	int ret = ISP_CHECK(sensor, fps, ISP_ARG | ISP_TUNING);

	return ret ? ret : isp_get_fps(sensor, &fps->num, &fps->den);
}
#else
int IMP_ISP_Tuning_SetSensorFPS(int sensor, uint32_t *num, uint32_t *den)
{
	/* the original reads through NULL, and takes the rate 0 for one */
	const void *arg = num && den && (*num << 16 | *den) ? num : NULL;
	int ret = ISP_CHECK(sensor, arg, ISP_ARG | ISP_TUNING);

	return ret ? ret : isp_set_fps(sensor, *num, *den, __func__, __LINE__);
}

int IMP_ISP_Tuning_GetSensorFPS(int sensor, uint32_t *num, uint32_t *den)
{
	int ret = ISP_CHECK(sensor, den ? num : NULL, ISP_ARG | ISP_TUNING);

	return ret ? ret : isp_get_fps(sensor, num, den);
}
#endif

/* IMPISPWaitFrameAttr: the timeout goes in, the rest comes out */
struct isp_wait_frame {
	uint32_t timeout;
	uint32_t pad;
	uint64_t count;
	uint32_t reserved[2];
};

#ifdef CHIP_T41
#define MSG_WAIT_FRAME	"MSG: ioctl IMAGE_TUNING_CID_ISP_EV_ATTR!\n"
#else
#define MSG_WAIT_FRAME	"MSG: ioctl TISP_VIDIOC_DEFAULT_CMD_ISP_TUNING!\n"
#endif

int IMP_ISP_Tuning_WaitFrameDone(int sensor, struct isp_wait_frame *attr)
{
	struct isp_wait_frame wait = { 0 };
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (ret)
		return ret;
	wait.timeout = attr->timeout;
	if (isp_tuning_ptr(sensor, TUNING_GET, CID_WAIT_FRAME, &wait))
		return ISP_FAIL(ISP_E_TUNING_IOCTL, MSG_WAIT_FRAME);
	attr->count = wait.count;
	attr->reserved[0] = wait.reserved[0];
	return 0;
}

/* ------------------------------ colour matrices ---------------------------- */

#define CSC_OWN		4	/* the matrix of the user, else one of the driver */
#define CSC_ONE		1024
#define CSC_MASK	0x3ff

/* IMPISPCSCAttr */
struct isp_csc {
	uint32_t gamut;
	float m[9];
	uint8_t offset[2];
	uint8_t clip[4];
};

struct isp_csc_arg {
	uint32_t gamut;
	uint32_t m[9];
	uint8_t offset[2];
	uint8_t clip[4];
	uint32_t reserved[12];	/* the driver copies them too */
};

#ifdef CHIP_T41
#define MSG_CSC_SET	"MSG: IOCTL IMAGE_TUNING_CID_CSC_ATTR Error!!!\n"
#else
#define MSG_CSC_SET	"MSG: IMAGE_TUNING_CID_CSC_ATTR(SET) Error!!!\n"
#endif

int IMP_ISP_Tuning_SetISPCSCAttr(int sensor, struct isp_csc *attr)
{
	struct isp_csc_arg arg = { 0 };
	int ret = ISP_CHECK(sensor, attr, ISP_ARG | ISP_TUNING);

	if (ret)
		return ret;
	if (attr->gamut > CSC_OWN)
		return ISP_FAIL(ISP_E_PARAM, "MSG: ISP CSC ATTR (%d) is overflow!\n", attr->gamut);
	arg.gamut = attr->gamut;
	if (attr->gamut == CSC_OWN) {
		/* a negative one is cut too; the driver knows which are */
		for (int i = 0; i < 9; i++)
			arg.m[i] = (int)((double)(attr->m[i] * CSC_ONE) + 0.5) & CSC_MASK;
		memcpy(arg.offset, attr->offset, sizeof(arg.offset));
		memcpy(arg.clip, attr->clip, sizeof(arg.clip));
	}
	ret = isp_tuning_ptr(sensor, TUNING_SET, CID_CSC, &arg);
	if (ret < 0)
		return ISP_FAIL(ISP_E_TUNING_IOCTL, MSG_CSC_SET);
	return ret;
}

int IMP_ISP_Tuning_GetISPCSCAttr(int sensor, struct isp_csc *attr)
{
	struct isp_csc_arg arg = { 0 };
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (ret)
		return ret;
	if (isp_tuning_ptr(sensor, TUNING_GET, CID_CSC, &arg))
		return ISP_FAIL(ISP_E_TUNING_IOCTL, "IOCTL IMAGE_TUNING_CID_CSC_ATTR Error!\n");
	if (arg.gamut != CSC_OWN) {
		memset(attr, 0, sizeof(*attr));
		attr->gamut = arg.gamut;
		return 0;
	}
	attr->gamut = arg.gamut;
	for (int i = 0; i < 9; i++)
		attr->m[i] = (float)(int)arg.m[i] / CSC_ONE;
	/* of U and V: always negative, and without a sign in the driver */
	attr->m[3] = -attr->m[3];
	attr->m[4] = -attr->m[4];
	attr->m[7] = -attr->m[7];
	attr->m[8] = -attr->m[8];
	memcpy(attr->offset, arg.offset, sizeof(arg.offset));
	memcpy(attr->clip, arg.clip, sizeof(arg.clip));
	return 0;
}

#ifdef CHIP_T41
#define MSG_CCM_SET	"MSG: ioctl IMP_ISP_Tuning_SetCCMAttr!\n"
#define MSG_CCM_GET	"MSG: ioctl IMP_ISP_Tuning_GetCCMAttr!\n"
#else
#define MSG_CCM_SET	"MSG: ioctl  IMAGE_TUNING_CID_CCM_ATTR!\n"
#define MSG_CCM_GET	"MSG: ioctl IMAGE_TUNING_CID_CCM_ATTR(GET)!\n"
#endif

int IMP_ISP_Tuning_SetCCMAttr(int sensor, struct isp_ccm *attr)
{
	struct isp_ccm_arg arg = { 0 };
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (ret)
		return ret;
	arg.manual = attr->manual;
	arg.sat = attr->sat;
	for (int i = 0; i < 9; i++)
		arg.m[i] = ccm_to_reg(&attr->m[i]);
	if (isp_tuning_ptr(sensor, TUNING_SET, CID_CCM, &arg))
		return ISP_FAIL(ISP_E_TUNING_IOCTL, MSG_CCM_SET);
	return 0;
}

int IMP_ISP_Tuning_GetCCMAttr(int sensor, struct isp_ccm *attr)
{
	struct isp_ccm_arg arg = { 0 };
	int ret = ISP_CHECK(sensor, attr, RUNNING);
	int err;

	if (ret)
		return ret;
	err = isp_tuning_ptr(sensor, TUNING_GET, CID_CCM, &arg);
	attr->manual = arg.manual;
	attr->sat = arg.sat;
	for (int i = 0; i < 9; i++)
		attr->m[i] = ccm_from_reg(arg.m[i]);
	if (err)
		return ISP_FAIL(ISP_E_TUNING_IOCTL, MSG_CCM_GET);
	return 0;
}

/* --------------------------------- the rest ------------------------------- */

/* for lost pictures: these drivers report none, so nobody calls it */
static void (*video_drop)(void);

int IMP_ISP_Tuning_SetVideoDrop(void (*cb)(void))
{
	ISP_TRACE_FUNC(__func__);
	if (!gISPdev)
#ifdef CHIP_T41
		return ISP_FAIL(ISP_E_TUNING, "MSG: get_ispdev error!\n");
#else
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: ISPDEV cannot open!\n");
#endif
	if (gISPdev->tuning_state != TUNING_RUN)
		return ISP_FAIL(ISP_E_TUNING, "MSG: isp tuning not running!\n");
	video_drop = cb;
	return 0;
}
