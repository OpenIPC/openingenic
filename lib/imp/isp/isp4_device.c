// SPDX-License-Identifier: MIT
/* T40 and T41: the device node of the ISP: opening it, sensors, buffers. */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "isp4.h"

#ifdef CHIP_T41
static const struct isp_version sdk_version = { "T41", "20230620a", "" };
#define MSG_RELEASE	"MSG: TISP_VIDIOC_REGISTER_SENSOR(%s) error!"
#else
static const struct isp_version sdk_version = { "T40", "20220601a", "" };
#define MSG_RELEASE	"MSG: TISP_VIDIOC_RELEASE_SENSOR(%s) error!"
#endif

struct ispdev *gISPdev;

/* --------------------------------- checks -------------------------------- */

/*
 * T40 lets the number 3 through, though there are three cameras. The driver
 * may refuse it; where the library has something for each camera it must not
 * get further.
 */
int isp_check_sensor(int sensor, int what, const char *func, int line)
{
#ifdef CHIP_T41
	(void)what;
	if (!sensor)
		return 0;
	return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_SENSOR,
			   "MSG: Number of sensors overflow!\n");
#else
	if (sensor >= 0 && sensor <= (what & ISP_OWN ? ISP_SENSORS - 1 : ISP_SENSORS))
		return 0;
	return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_PARAM,
			   "MSG: Number of sensors overflow!\n");
#endif
}

static int isp_check_open(int what, const char *func, int line)
{
	if (!gISPdev)
		return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_NOT_OPEN,
				   "MSG: ISPDEV cannot open!\n");
	if (what & ISP_TUNING && !gISPdev->tuning)
		return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_NOT_OPEN,
				   "MSG: ISPTUNING cannot open!\n");
	return 0;
}

static int isp_check_arg(const void *arg, int what, const char *func, int line)
{
	if (!(what & ISP_ARG) || arg)
		return 0;
	return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_NOT_PERMITTED,
			   "MSG: The data pointer is null!\n");
}

int isp_check(int sensor, const void *arg, int what, const char *func, int line)
{
	int ret;

#ifdef CHIP_T41
	/* here a closed device is a tuning that is not open */
	if (what & ISP_TUNING && !gISPdev)
		return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_NOT_OPEN,
				   "MSG: ISPTUNING cannot open!\n");
	ret = isp_check_open(what, func, line);
	if (!ret)
		ret = isp_check_arg(arg, what, func, line);
	if (!ret)
		ret = isp_check_sensor(sensor, what, func, line);
	if (!ret)
		ISP_TRACE_FUNC(func);
#else
	ret = isp_check_sensor(sensor, 0, func, line);
	if (!ret)
		ret = isp_check_open(0, func, line);
	if (!ret)
		ret = isp_check_arg(arg, what, func, line);
	if (!ret)
		ret = isp_check_open(what, func, line);
	if (!ret)
		ret = isp_check_sensor(sensor, what, func, line);
#endif
	if (!ret && what & ISP_RUNNING && gISPdev->tuning_state != TUNING_RUN)
		ret = ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_TUNING,
				  "MSG: isp tuning not running!\n");
	return ret;
}

/* ------------------------------ open and close ----------------------------- */

int IMP_ISP_Open(void)
{
	struct isp_version sdk = sdk_version, driver = { 0 };
	struct ispdev *dev;
	int ret;

	ISP_TRACE_FUNC(__func__);
	if (gISPdev)
		return 0;
	dev = calloc(1, sizeof(*dev));
	if (!dev)
		return ISP_FAIL(ISP_E_NOMEM, "MSG: Failed to alloc gISPdev!\n");
	strcpy(dev->name, "/dev/tx-isp");
	dev->fd = open(dev->name, O_RDWR | O_CLOEXEC, 0);
	if (dev->fd < 0) {
		ret = ISP_FAIL(ISP_E_NOT_OPEN, "MSG: Cannot open %s\n", dev->name);
		/* not kept: the next call would report success for it */
		free(dev);
		return ret;
	}
	if (ioctl(dev->fd, ISPIOC_VERSION, &driver)) {
		/* the original leaves the node open */
		close(dev->fd);
		ret = ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_DRIVER_VERSION error!\n");
		goto err;
	}
	/* the driver may leave no end */
	driver.sdk[sizeof(driver.sdk) - 1] = driver.date[sizeof(driver.date) - 1] = '\0';
	if (strcmp(sdk.sdk, driver.sdk) || strcmp(sdk.date, driver.date)) {
		close(dev->fd);
		ret = ISP_FAIL(ISP_E_VERSION,
			       "MSG: SDK version ( %s:%s )is not match isp driver version(%s:%s)!!!\n",
			       sdk.sdk, sdk.date, driver.sdk, driver.date);
		goto err;
	}
	/* no node yet; 0 would be a file of the application */
	dev->tuning_fd = -1;
	for (int i = 0; i < ISP_SENSORS; i++) {
		dev->sensor[i].state = ISP_OPEN;
#ifdef CHIP_T40
		dev->sensor[i].bypass = BYPASS_NONE;
#endif
	}
	gISPdev = dev;
	ISP_LOG(LOG_DEBUG, "~~~~~~ [ %s:%d ] ~~~~~~~\n", __func__, __LINE__);
	return 0;
err:
	/* the original keeps the pointer, also when it has freed the memory */
	free(dev);
	return ret;
}

static void isp_sensor_free(struct isp_sensor *s)
{
	isp_buffer_free(&s->ncubuf);
	isp_buffer_free(&s->wdrbuf);
#ifdef CHIP_T40
	/* the original keeps it when the device is closed */
	isp_buffer_free(&s->rawbuf);
#endif
}

int IMP_ISP_Close(void)
{
	struct ispdev *dev = gISPdev;

	ISP_TRACE_FUNC(__func__);
	if (!dev)
		return 0;
	for (int i = 0; i < ISP_SENSORS; i++)
		if (dev->sensor[i].state >= ISP_ADDED)
			return ISP_FAIL(ISP_E_NOT_PERMITTED,
					"MSG: Failed to close, because sensor[%d] has been deleted!\n", i);
	/* the original loses its node and memory, and the next EnableTuning hangs */
	if (dev->tuning)
		IMP_ISP_DisableTuning();
	/* of sensors that could not be added */
	for (int i = 0; i < ISP_SENSORS; i++)
		isp_sensor_free(&dev->sensor[i]);
#ifdef CHIP_T40
	isp_buffer_free(&dev->dualbuf);
#endif
	close(dev->fd);
	free(dev);
	gISPdev = NULL;
	return 0;
}

/*
 * A call that does not fit the state of the sensor: T40 refuses it, T41 gives
 * the same warning and goes on.
 */
#ifdef CHIP_T41
#define ISP_MISUSED(...)	((void)ISP_WARN(ISP_E_NOT_PERMITTED, __VA_ARGS__))
#else
#define ISP_MISUSED(...)	return ISP_WARN(ISP_E_NOT_PERMITTED, __VA_ARGS__)
#endif

/* --------------------------- adding a sensor ----------------------------- */

void isp_buffer_free(IMPAlloc **buf)
{
	if (!*buf)
		return;
	IMP_Free(*buf, (*buf)->vaddr);
	free(*buf);
	*buf = NULL;
}

/* the index of the sensor in the list of the driver, -1 if it is not there */
static int isp_find_sensor(struct ispdev *dev, const char *name)
{
	struct isp_input input = { 0 };
	int found = -1;

	for (; !ioctl(dev->fd, ISPIOC_ENUMINPUT, &input); input.index++)
		if (!strncmp(name, input.name, sizeof(input.name)))
			found = input.index;
	return found;
}

/* what the memory is for, and what the messages have of it */
struct isp_buf_use {
	const char *name;
	const char *log;
	const char *no_memory;
	const char *get_error;
	const char *set_error;
	unsigned long get, set;
};

static const struct isp_buf_use use_mdns = {
	"ncubuf", "[ %s:%d ] MDNS(%d): paddr = 0x%x, size = %d\n",
	"MSG: error: IMP_Alloc!\n",
	"MSG: Sensor %d TISP_VIDIOC_GET_BUF_INFO() error!\n",
	"MSG: Sensor %d TISP_VIDIOC_SET_BUF_INFO() error!\n",
	ISPIOC_GET_BUF, ISPIOC_SET_BUF,
};
static const struct isp_buf_use use_wdr = {
	"wdrbuf", "[ %s:%d ] wdr(%d): paddr = 0x%x, size = %d\n",
	"MSG: error: IMP_Alloc!\n",
	"MSG: Sensor %d TISP_VIDIOC_GET_WDR_BUF_INFO() error!\n",
	"MSG: TISP_VIDIOC_SET_WDR_BUF_INFO() error!\n",
	ISPIOC_GET_WDR_BUF, ISPIOC_SET_WDR_BUF,
};
#ifdef CHIP_T40
static const struct isp_buf_use use_dual = {
	"dualsensorbuf", "[ %s:%d ] dualmode(%d): paddr = 0x%x, size = %d\n",
	"error: IMP_Alloc!",
	"MSG: TISP_VIDIOC_GET_DUALSENSOR_BUF_INFO() error!\n",
	"MSG: TISP_VIDIOC_SET_DUALSENSOR_BUF_INFO() error!\n",
	ISPIOC_GET_DUAL_BUF, ISPIOC_SET_DUAL_BUF,
};
#endif

/*
 * Asks the driver how much memory it wants and gives it. The memory of a
 * sensor that was there before is freed when the driver no longer has it.
 */
static int isp_buffer_give(int sensor, IMPAlloc **buf, const struct isp_buf_use *use,
			   const char *func, int line)
{
	struct isp_buf_info info = { .sensor = sensor };
	IMPAlloc *alloc = NULL;

	if (ioctl(gISPdev->fd, use->get, &info))
		return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_IOCTL, use->get_error, sensor);
	info.paddr = 0;
	if (info.size) {
		alloc = malloc(sizeof(*alloc));
		if (!alloc)
			return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_NOMEM,
					   "MSG: error: maloc err!\n");
		if (IMP_Alloc(alloc, info.size, use->name)) {
			free(alloc);
			return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_NOMEM,
					   use->no_memory);
		}
		info.paddr = alloc->paddr;
		ISP_LOG_AT(LOG_INFO, func, line, use->log, func, line, sensor, info.paddr, info.size);
	}
	if (ioctl(gISPdev->fd, use->set, &info)) {
		isp_buffer_free(&alloc);
		return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_IOCTL, use->set_error, sensor);
	}
	isp_buffer_free(buf);
	*buf = alloc;
	return 0;
}

#define BUFFER_GIVE(sensor, buf, use)	isp_buffer_give(sensor, buf, use, __func__, __LINE__)

/* until a sensor is added: the path of its tuning file */
static struct isp_bin_path *bin_path[ISP_SENSORS];

static int isp_give_bin_path(int sensor)
{
	int ret;

	if (!bin_path[sensor])
		return 0;
	ret = ioctl(gISPdev->fd, ISPIOC_SET_BIN_PATH, bin_path[sensor]);
	free(bin_path[sensor]);
	bin_path[sensor] = NULL;
	return ret;
}

/*
 * After an error behind REGISTER_SENSOR: the driver forgets the sensor again, so that the call can be
 * repeated; the original leaves it there, and DelSensor refuses.  The driver looks for the name alone:
 * one that another sensor has stays.
 */
static void isp_add_undo(int sensor, IMPSensorInfo *info, int selected)
{
	struct ispdev *dev = gISPdev;
	struct isp_initarg sel = { 0, sensor };
	struct isp_sensor *s = &dev->sensor[sensor];

	if (selected)
		ioctl(dev->fd, ISPIOC_S_INPUT, &sel);
	for (int i = 0; i < ISP_SENSORS; i++)
		if (i != sensor && dev->sensor[i].state >= ISP_ADDED &&
		    !strncmp(dev->sensor[i].info.name, info->name, sizeof(info->name)))
			return;
	if (ioctl(dev->fd, ISPIOC_RELEASE_SENSOR, info))
		return;		/* it may still use the memory; Close frees that */
	memset(&s->info, 0, sizeof(s->info));
	isp_sensor_free(s);
}

int IMP_ISP_AddSensor(int sensor, IMPSensorInfo *info)
{
	struct ispdev *dev = gISPdev;
	struct isp_initarg sel = { 1, sensor };
	struct isp_sensor *s;
	int selected = 0, undo;
	int ret;

	/* the original writes to it before it looks */
	if (info)
		info->sensor_id = sensor;
	ret = ISP_CHECK(sensor, info, ISP_ARG | ISP_OWN);
	if (ret)
		return ret;
	s = &dev->sensor[sensor];
	undo = s->state < ISP_ADDED;	/* T41 goes on with one that is there */
	if (s->state == ISP_ADDED)
		ISP_MISUSED("MSG: sensor is init, please call 'IMP_ISP_DelSensor' firstly!\n");
	if (s->state > ISP_ADDED)
		ISP_MISUSED("MSG: sensor is runing, please call 'IMP_ISP_DisableSensor' firstly!\n");
#ifdef CHIP_T41
	IMP_ISP_AddSensor_Process(sensor);
#endif
	if (ioctl(dev->fd, ISPIOC_REGISTER_SENSOR, info))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_REGISTER_SENSOR(%s) error!\n",
				info->name);
	ret = isp_give_bin_path(sensor);
	if (ret)
		goto fail;
	if (isp_find_sensor(dev, info->name) == -1) {
		ret = ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: sensor[%s] hasn't been added!\n",
			       info->name);
		goto fail;
	}
	if (ioctl(dev->fd, ISPIOC_S_INPUT, &sel)) {
		ret = ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to select sensor[%s]!\n",
			       info->name);
		goto fail;
	}
	selected = 1;
	s->info = *info;
#ifdef CHIP_T40
	if (s->bypass < BYPASS_NONE) {
		sel.enable = s->bypass;
		if (ioctl(dev->fd, ISPIOC_BYPASS, &sel)) {
			ret = ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_BYPASS_SENSOR error!\n");
			goto fail;
		}
	}
#endif
	ret = BUFFER_GIVE(sensor, &s->ncubuf, &use_mdns);
	if (ret)
		goto fail;
#ifdef CHIP_T41
	if (s->wdr || s->wdr_open)
#else
	if (s->wdr == 1)
#endif
		ret = BUFFER_GIVE(sensor, &s->wdrbuf, &use_wdr);
	if (ret)
		goto fail;
#ifdef CHIP_T40
	/* one for all sensors, with the last one */
	if (dev->mode.dual_mode > 1 && dev->mode.sensors == sensor + 1u) {
		ret = BUFFER_GIVE(sensor, &dev->dualbuf, &use_dual);
		if (ret)
			goto fail;
	}
#endif
	s->state = ISP_ADDED;
	return 0;
fail:
	if (undo)
		isp_add_undo(sensor, info, selected);
	return ret;
}

int IMP_ISP_DelSensor(int sensor, IMPSensorInfo *info)
{
	struct ispdev *dev = gISPdev;
	struct isp_initarg sel = { 0, sensor };
	struct isp_sensor *s;
	int ret = ISP_CHECK(sensor, info, ISP_ARG | ISP_OWN);

	if (ret)
		return ret;
	s = &dev->sensor[sensor];
	if (s->state > ISP_ADDED)
		ISP_MISUSED("MSG: Sensor is runing, please Call 'IMP_ISP_DisableSensor' firstly!\n");
	if (s->state < ISP_ADDED)
		ISP_MISUSED("MSG: Sensor is not added, you do not need to delete it!\n");
	if (ioctl(dev->fd, ISPIOC_S_INPUT, &sel))
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to select sensor[%s]!\n",
				info->name);
	if (ioctl(dev->fd, ISPIOC_RELEASE_SENSOR, info))
		return ISP_FAIL(ISP_E_IOCTL, MSG_RELEASE, info->name);
	memset(&s->info, 0, sizeof(s->info));
	isp_sensor_free(s);
#ifdef CHIP_T40
	isp_buffer_free(&dev->dualbuf);
#endif
	s->state = ISP_OPEN;
	return 0;
}

/* -------------------------------- streaming ------------------------------- */

int IMP_ISP_EnableSensor(int sensor, IMPSensorInfo *info)
{
	struct ispdev *dev = gISPdev;
	struct isp_initarg arg = { 1, sensor };
	struct isp_initarg off = { 0, sensor };
	int ret = ISP_CHECK(sensor, info, ISP_ARG | ISP_OWN);
	int undo;

	if (ret)
		return ret;
	/* what was started before an error stops again; not on T41 a sensor that ran already */
	undo = dev->sensor[sensor].state < ISP_RUN;
	if (dev->sensor[sensor].state >= ISP_RUN)
		ISP_MISUSED("MSG: Do not enable sensor repeatedly!\n");
	/* once: the functions are gone when the thread runs */
	if (sensor < ISP_ALGOS && isp_ae_algo_on[sensor] && ae_func_tmp[sensor])
		IMP_ISP_SetAeAlgoFunc_internal(sensor, ae_func_tmp[sensor]);
	if (sensor < ISP_ALGOS && isp_awb_algo_on[sensor] && awb_func_tmp[sensor])
		IMP_ISP_SetAwbAlgoFunc_internal(sensor, awb_func_tmp[sensor]);

	if (ioctl(dev->fd, ISPIOC_G_INPUT, &arg))
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to Get sensor info!\n");
	if (arg.sensor == -1)
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: sensor hasn't been added!\n");
	if (arg.sensor != sensor)
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: sensor index is wrong!\n");
	if (ioctl(dev->fd, ISPIOC_STREAMON, &arg))
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to enable sensor!\n");
	if (ioctl(dev->fd, ISPIOC_CREATE_LINKS, &arg)) {
		ret = ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to Get sensor info!\n");
		goto stream_off;
	}
	if (ioctl(dev->fd, ISPIOC_LINKS_STREAMON, &arg)) {
		ret = ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to enable sensor!\n");
		goto links_off;
	}
	dev->sensor[sensor].state += ISP_RUN;
	return 0;
links_off:
	if (undo)
		ioctl(dev->fd, ISPIOC_DESTROY_LINKS, &off);
stream_off:
	if (undo)
		ioctl(dev->fd, ISPIOC_STREAMOFF, &off);
	return ret;
}

int IMP_ISP_DisableSensor(int sensor)
{
	struct ispdev *dev = gISPdev;
	struct isp_initarg arg = { 0, sensor };
	int ret;

#ifdef CHIP_T41
	ret = isp_check_sensor(sensor, ISP_OWN, __func__, __LINE__);
	if (ret)
		return ret;
	ISP_TRACE_FUNC(__func__);
	if (!dev)
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: ISPDEV cannot open\n");
#else
	ret = ISP_CHECK(sensor, NULL, ISP_OWN);
	if (ret)
		return ret;
#endif
	if (dev->sensor[sensor].state < ISP_RUN)
		ISP_MISUSED("MSG: Sensor is not enabled, you do not need to disable it!\n");
#ifdef CHIP_T40
	if (dev->sensor[sensor].bypass < BYPASS_NONE) {
		arg.enable = dev->sensor[sensor].bypass;
		if (ioctl(dev->fd, ISPIOC_BYPASS, &arg))
			return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_BYPASS_SENSOR error!\n");
	}
#endif
	if (ioctl(dev->fd, ISPIOC_G_INPUT, &arg))
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to Get sensor info!\n");
	if (arg.sensor == -1)
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: sensor hasn't been added!\n");
	/*
	 * The driver gives its place in the list of sensors, which changes when another one is added or
	 * deleted.  This one was started with its own number; the original stops what it is told.
	 */
	arg.sensor = sensor;
	if (sensor < ISP_ALGOS && isp_ae_algo_on[sensor])
		IMP_ISP_SetAeAlgoFunc_close(sensor);
	if (sensor < ISP_ALGOS && isp_awb_algo_on[sensor])
		IMP_ISP_SetAwbAlgoFunc_close(sensor);
#ifdef CHIP_T41
	if (isp_vic_done_on)
		IMP_ISP_SetVicDoneCbFunc_close();
	isp_raw_off();
#endif
	if (ioctl(dev->fd, ISPIOC_LINKS_STREAMOFF, &arg))
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to disable sensor!\n");
	if (ioctl(dev->fd, ISPIOC_DESTROY_LINKS, &arg))
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to Get sensor info!\n");
	if (ioctl(dev->fd, ISPIOC_STREAMOFF, &arg))
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Failed to disable sensor!\n");
	/* it counts; the original also below 0, and then takes it for running */
	if (dev->sensor[sensor].state >= ISP_RUN)
		dev->sensor[sensor].state -= ISP_RUN;
	return 0;
}

/* ------------------------------ sensor registers --------------------------- */

/* fills reg for the running sensor; 0 or the error to return */
static int isp_reg_prepare(struct isp_sensor_reg *reg, int sensor, const void *arg,
			   const char *func, int line)
{
	const struct isp_sensor *s;
	const char *what;
	int ret = isp_check(sensor, arg, ISP_ARG | ISP_OWN, func, line);

	if (ret)
		return ret;
	s = &gISPdev->sensor[sensor];
	if (s->state < ISP_RUN)
		what = "MSG: Sensor doesn't Run!\n";
	else if (!s->info.cbus_type)
		what = "MSG: There isn't sensor!\n";
	else if (s->info.cbus_type != ISP_SENSOR_BUS_I2C)
		what = "MSG: Don't support spi sensor!\n";
	else {
		memset(reg, 0, sizeof(*reg));
		memcpy(reg->name, s->info.name, sizeof(reg->name));
		reg->sensor = sensor;
		reg->bus_type = s->info.cbus_type;
		return 0;
	}
	return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_NOT_PERMITTED, what);
}

#ifdef CHIP_T41
/* IMPISPSensorRegister */
struct isp_register {
	uint32_t addr;
	uint32_t value;
};
#define REG_ARGS	struct isp_register *r
#define REG_ADDR	(&r->addr)
#define REG_VALUE	(&r->value)
#define MSG_S_REGISTER	"MSG: ioctl s_register failed!\n"
#else
#define REG_ARGS	uint32_t *addr, uint32_t *value
#define REG_ADDR	addr
#define REG_VALUE	value
#define MSG_S_REGISTER	"MSG: TISP_VIDIOC_SET_SENSOR_REGISTER failed!\n"
#endif

int IMP_ISP_SetSensorRegister(int sensor, REG_ARGS)
{
	struct isp_sensor_reg reg;
	int ret = isp_reg_prepare(&reg, sensor, REG_ADDR, __func__, __LINE__);

	if (ret)
		return ret;
	reg.reg = *REG_ADDR;
	reg.val = *REG_VALUE;
	if (ioctl(gISPdev->fd, ISPIOC_S_REGISTER, &reg))
		return ISP_FAIL(ISP_E_IOCTL, MSG_S_REGISTER);
	return 0;
}

int IMP_ISP_GetSensorRegister(int sensor, REG_ARGS)
{
	struct isp_sensor_reg reg;
	int ret = isp_reg_prepare(&reg, sensor, REG_ADDR, __func__, __LINE__);

	if (ret)
		return ret;
	reg.reg = *REG_ADDR;
	if (ioctl(gISPdev->fd, ISPIOC_G_REGISTER, &reg))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: g_register failed!\n");
	*REG_VALUE = reg.val;
	return 0;
}

/* --------------------------------- the rest ------------------------------- */

/* the message has no tag in the original either */
#define LOG_BIN_PATH(text, path)						\
	imp_log_fun(LOG_INFO, IMP_Log_Get_Option(), 2, text, __FILE__,		\
		    __LINE__, __func__, "%s", path)

#ifdef CHIP_T41
/*
 * What can be set before the device is open waits for AddSensor. As in the
 * original it stays for every sensor that is added later.
 */
static struct {
	char *bin_path;
	int have_bypass;
	uint32_t bypass;
	int have_wdr;
	int wdr;
	int night;
	void *ldc;
} pending;

#define LDC_INIT_SIZE	0xe1c	/* IMPISPLDCInitAttr */

void IMP_ISP_AddSensor_Free(int sensor)
{
	(void)sensor;
}

void IMP_ISP_AddSensor_Process(int sensor)
{
	if (sensor)
		return;
	if (pending.bin_path)
		IMP_ISP_SetDefaultBinPath(sensor, pending.bin_path);
	if (pending.have_bypass)
		IMP_ISP_SetISPBypass(sensor, &pending.bypass);
	if (pending.have_wdr)
		IMP_ISP_WDR_ENABLE(sensor, &pending.wdr);
	if (pending.night)
		IMP_ISP_StartNightMode(sensor);
	if (pending.ldc)
		IMP_ISP_LDC_INIT(sensor, pending.ldc);
	IMP_ISP_AddSensor_Free(sensor);
}
#endif

static int isp_store_bin_path(int sensor, const char *path)
{
	/* zeroed: the driver reads all of it */
	if (!bin_path[sensor])
		bin_path[sensor] = calloc(1, sizeof(**bin_path));
	if (!bin_path[sensor])
		return -1;
	bin_path[sensor]->sensor = sensor;
	strncpy(bin_path[sensor]->path, path, ISP_BIN_PATH - 1);
	return 0;
}

int IMP_ISP_SetDefaultBinPath(int sensor, const char *path)
{
	int ret;

#ifdef CHIP_T41
	ret = isp_check_arg(path, ISP_ARG, __func__, __LINE__);
	if (!ret)
		ret = isp_check_sensor(sensor, 0, __func__, __LINE__);
	if (ret)
		return ret;
	ISP_TRACE_FUNC(__func__);
	if (!gISPdev) {
		/* the original copies 64 bytes, whatever the length */
		free(pending.bin_path);
		pending.bin_path = strdup(path);
		return 0;
	}
#else
	ret = ISP_CHECK(sensor, path, ISP_ARG | ISP_OWN);
	if (ret)
		return ret;
#endif
	if (gISPdev->sensor[sensor].state >= ISP_ADDED)
		return ISP_FAIL(ISP_E_NOT_PERMITTED,
				"MSG: sensor is runing, please call 'emuisp_disablesensor' firstly!\n");
	if (strlen(path) >= ISP_BIN_PATH)
		return ISP_FAIL(ISP_E_PARAM, "MSG: path length exceeds upper limit!\n");
	if (isp_store_bin_path(sensor, path))
		return isp_error(ISP_E_NOMEM);
	LOG_BIN_PATH("Bin file path set successfully.new bin path:%s\n", bin_path[sensor]->path);
	return 0;
}

#ifdef CHIP_T41
#define MSG_GET_BIN_PATH	"MSG: TISP_VIDIOC_GET_DEFAULT_BIN_PATH error!\n"
#else
#define MSG_GET_BIN_PATH	"MSG: TISP_VIDIOC_GET_DEFAULT_BIN_PATH(GET) error!\n"
#endif

int IMP_ISP_GetDefaultBinPath(int sensor, char *path)
{
	struct isp_bin_path bin = { .sensor = sensor };
	int ret = ISP_CHECK(sensor, path, ISP_ARG | ISP_OWN);

	if (ret)
		return ret;
	if (!gISPdev->sensor[sensor].state)
		return ISP_FAIL(ISP_E_NOT_PERMITTED,
				"MSG: Sensor is runing, please Call 'EmuISP_DisableSensor' firstly!\n");
	if (ioctl(gISPdev->fd, ISPIOC_GET_BIN_PATH, &bin))
		return ISP_FAIL(ISP_E_IOCTL, MSG_GET_BIN_PATH);
	/* the driver may leave no end */
	bin.path[ISP_BIN_PATH - 1] = '\0';
	memcpy(path, bin.path, sizeof(bin.path));
	LOG_BIN_PATH("Bin file path get successfully.bin path:%s", path);
	return 0;
}

int IMP_ISP_SetFrameDrop(int sensor, void *attr)
{
	struct isp_frame_drop drop = { .sensor = sensor };
	int ret = ISP_CHECK(sensor, attr, ISP_ARG);

	if (ret)
		return ret;
	memcpy(drop.attr, attr, sizeof(drop.attr));
	if (ioctl(gISPdev->fd, ISPIOC_SET_FRAME_DROP, &drop))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_FRAME_DROP error!\n");
	return 0;
}

int IMP_ISP_GetFrameDrop(int sensor, void *attr)
{
	struct isp_frame_drop drop = { .sensor = sensor };
	int ret = ISP_CHECK(sensor, attr, ISP_ARG);

	if (ret)
		return ret;
	if (ioctl(gISPdev->fd, ISPIOC_GET_FRAME_DROP, &drop))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_GET_FRAME_DROP error!\n");
	memcpy(attr, drop.attr, sizeof(drop.attr));
	return 0;
}

static int isp_start_night(int sensor)
{
	if (ioctl(gISPdev->fd, ISPIOC_START_NIGHT, &sensor))
		return ISP_FAIL_AT(LOG_ERROR, "ERR", "IMP_ISP_StartNightMode", __LINE__,
				   ISP_E_IOCTL,
				   "MSG: Sensor %d TISP_VIDIOC_START_NIGHT_MODE error!\n", sensor);
	return 0;
}

static int isp_wdr_switch(int sensor, int mode, const char *func, int line)
{
	if (mode != 0 && mode != 1)
		return 0;
	if (ioctl(gISPdev->fd, mode ? ISPIOC_WDR_ENABLE : ISPIOC_WDR_DISABLE, &sensor))
		return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_IOCTL,
				   mode ? "MSG: IMPISP %d TISP_VIDIOC_SET_WDR_ENABLE() error!\n" :
					  "MSG: IMPISP %d TISP_VIDIOC_SET_WDR_DISABLE() error!\n",
				   sensor);
	gISPdev->sensor[sensor].wdr = mode;
	return 0;
}

int IMP_ISP_WDR_ENABLE_GET(int sensor, int *mode)
{
	int ret = ISP_CHECK(sensor, mode, ISP_ARG | ISP_OWN);

	/* only 0 and 1 are ever stored */
	if (!ret)
		*mode = gISPdev->sensor[sensor].wdr;
	return ret;
}

#ifdef CHIP_T41
int IMP_ISP_StartNightMode(int sensor)
{
	int ret = isp_check_sensor(sensor, 0, __func__, __LINE__);

	if (ret)
		return ret;
	ISP_TRACE_FUNC(__func__);
	if (gISPdev)
		return isp_start_night(sensor);
	pending.night = 1;
	return 0;
}

/* the checks of the functions that also work before Open */
static int isp_check_early(int sensor, const void *arg, const char *func, int line)
{
	int ret = isp_check_arg(arg, ISP_ARG, func, line);

	if (!ret)
		ret = isp_check_sensor(sensor, 0, func, line);
	if (!ret)
		ISP_TRACE_FUNC(func);
	return ret;
}

int IMP_ISP_WDR_ENABLE(int sensor, int *mode)
{
	int ret = isp_check_early(sensor, mode, __func__, __LINE__);

	if (ret)
		return ret;
	if (gISPdev)
		return isp_wdr_switch(sensor, *mode, __func__, __LINE__);
	/* the original stores something else, which AddSensor stumbles over */
	pending.wdr = *mode;
	pending.have_wdr = 1;
	return 0;
}

/* IMPISPWdrOpenAttr */
struct isp_wdr_open {
	int mode;
	uint32_t imode;
};

int IMP_ISP_WDR_OPEN(int sensor, struct isp_wdr_open *attr)
{
	struct {
		uint8_t on;
		uint32_t imode;
	} arg = { 0 };
	int mode = 1;
	int ret = isp_check_early(sensor, attr, __func__, __LINE__);

	if (!ret)
		ret = isp_check_open(0, __func__, __LINE__);
	if (ret)
		return ret;
	switch (attr->mode) {
	case 0:
		arg.imode = attr->imode;
		if (ioctl(gISPdev->fd, ISPIOC_WDR_OPEN, &arg))
			return ISP_FAIL(ISP_E_TUNING_IOCTL,
					"MSG: ioctl TISP_VIDIOC_SET_ISP_WDR_OPEN!\n");
		gISPdev->sensor[sensor].wdr = 0;
		gISPdev->sensor[sensor].wdr_open = attr->imode;
		return 0;
	case 1:
		return IMP_ISP_WDR_ENABLE(sensor, &mode);
	}
	return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: Mode selection error!\n");
}

int IMP_ISP_SetISPBypass(int sensor, uint32_t *enable)
{
	struct isp_initarg arg = { 0 };
	int ret = isp_check_early(sensor, enable, __func__, __LINE__);

	if (ret)
		return ret;
	if (!gISPdev) {
		/* as with WDR */
		pending.bypass = *enable;
		pending.have_bypass = 1;
		return 0;
	}
	arg.enable = *enable;
	if (ioctl(gISPdev->fd, ISPIOC_BYPASS, &arg))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_BYPASS_SENSOR error!\n");
	gISPdev->sensor[sensor].bypass = *enable;
	return 0;
}

int IMP_ISP_GetISPBypass(int sensor, uint32_t *enable)
{
	int ret = ISP_CHECK(sensor, enable, ISP_ARG | ISP_RUNNING);

	if (!ret)
		*enable = gISPdev->sensor[sensor].bypass;
	return ret;
}

/* correction of the lens */
int IMP_ISP_LDC_INIT(int sensor, void *attr)
{
	int ret = isp_check_sensor(sensor, 0, __func__, __LINE__);

	if (ret)
		return ret;
	ISP_TRACE_FUNC(__func__);
	if (gISPdev && gISPdev->sensor[sensor].state >= ISP_ADDED)
		return ISP_FAIL(ISP_E_IOCTL, "MSG: The isp is open!\n");
	/* the original reads through NULL */
	ret = isp_check_arg(attr, ISP_ARG, __func__, __LINE__);
	if (ret)
		return ret;
	if (!gISPdev) {
		if (pending.ldc)
			return 0;
		pending.ldc = malloc(LDC_INIT_SIZE);
		if (pending.ldc)
			memcpy(pending.ldc, attr, LDC_INIT_SIZE);
		return 0;
	}
	if (ioctl(gISPdev->fd, ISPIOC_LDC_INIT, attr))
		return ISP_FAIL(ISP_E_IOCTL,
				"MSG: Sensor %d TISP_VIDIOC_SET_LDC_ENABLE error!\n", sensor);
	return 0;
}

static int isp_ldc(int sensor, void *attr, unsigned long cmd, const char *msg,
		   const char *func, int line)
{
	int ret = isp_check_sensor(sensor, 0, func, line);

	/* the original does not look whether the device is open */
	if (!ret)
		ret = isp_check_open(0, func, line);
	if (ret)
		return ret;
	ISP_TRACE_FUNC(func);
	if (gISPdev->sensor[sensor].state < ISP_RUN)
		return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_NOT_PERMITTED,
				   "MSG: Sensor doesn't Run!\n");
	if (ioctl(gISPdev->fd, cmd, attr))
		return ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_IOCTL, msg, sensor);
	return 0;
}

int IMP_ISP_LDC_SetAttr(int sensor, void *attr)
{
	return isp_ldc(sensor, attr, ISPIOC_LDC_SET,
		       "MSG: Sensor %d TISP_VIDIOC_SET_LDC_ENABLE error!\n", __func__, __LINE__);
}

int IMP_ISP_LDC_GetAttr(int sensor, void *attr)
{
	return isp_ldc(sensor, attr, ISPIOC_LDC_GET,
		       "MSG: Sensor %d TISP_VIDIOC_GET_LDC_ENABLE error!\n", __func__, __LINE__);
}

/* the wrong name in the message is the original's */
static int isp_channel_attr(int sensor, void *attr, unsigned long cmd, const char *func, int line)
{
	int ret = isp_check(sensor, attr, ISP_ARG, func, line);

	if (!ret && ioctl(gISPdev->fd, cmd, attr))
		ret = ISP_FAIL_AT(LOG_ERROR, "ERR", func, line, ISP_E_IOCTL,
				  "MSG: TISP_VIDIOC_GET_FRAME_DROP error!\n");
	return ret;
}

int IMP_ISP_SetInternalChnAttr(int sensor, void *attr)
{
	return isp_channel_attr(sensor, attr, ISPIOC_SET_CHANNEL, __func__, __LINE__);
}

int IMP_ISP_GetInternalChnAttr(int sensor, void *attr)
{
	return isp_channel_attr(sensor, attr, ISPIOC_GET_CHANNEL, __func__, __LINE__);
}

#else /* CHIP_T40 */

int IMP_ISP_StartNightMode(int sensor)
{
	int ret = ISP_CHECK(sensor, NULL, 0);

	return ret ? ret : isp_start_night(sensor);
}

int IMP_ISP_WDR_ENABLE(int sensor, int *mode)
{
	int ret = ISP_CHECK(sensor, mode, ISP_ARG | ISP_OWN);

	return ret ? ret : isp_wdr_switch(sensor, *mode, __func__, __LINE__);
}

/* only kept; the driver gets it with the sensor */
int IMP_ISP_Tuning_SetISPBypass(int sensor, uint32_t *enable)
{
	int ret = ISP_CHECK(sensor, enable, ISP_ARG | ISP_OWN);

	if (!ret)
		gISPdev->sensor[sensor].bypass = *enable;
	return ret;
}

int IMP_ISP_Tuning_GetISPBypass(int sensor, uint32_t *enable)
{
	int ret = ISP_CHECK(sensor, enable, ISP_ARG | ISP_OWN | ISP_RUNNING);

	if (!ret)
		*enable = gISPdev->sensor[sensor].bypass;
	return ret;
}

/* more than one sensor on one ISP */
#define DUAL_BY_HAND	2	/* the application selects the sensor */

int IMP_ISP_SetCameraInputMode(struct isp_camera_mode *mode)
{
	int ret = ISP_CHECK(0, mode, ISP_ARG);

	if (ret)
		return ret;
	if (mode->sensors > 3 || mode->dual_mode > 4 || mode->joint > 4)
		return ISP_FAIL(ISP_E_PARAM,
				"MSG: MULTI SENSOR HAVE NO THIS MODE!!!sensor num is %d, dual mode is %d!\n",
				mode->sensors, mode->dual_mode);
	if (ioctl(gISPdev->fd, ISPIOC_SET_DUAL_MODE, mode))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_DUALSENSOR_MODE() error!\n");
	gISPdev->mode = *mode;
	return 0;
}

int IMP_ISP_GetCameraInputMode(struct isp_camera_mode *mode)
{
	if (!gISPdev || !mode)
		return ISP_FAIL(ISP_E_NOT_OPEN, "MSG: ISPDEV cannot open!\n");
	*mode = gISPdev->mode;
	return 0;
}

int IMP_ISP_SetCameraInputSelect(int sensor)
{
	int ret = ISP_CHECK(0, NULL, 0);

	if (ret)
		return ret;
	if (gISPdev->mode.dual_mode != DUAL_BY_HAND)
		return ISP_FAIL(ISP_E_NOT_SUPPORTED,
				"MSG: This Dual Mode can not handle this, dual mode is %d!\n",
				gISPdev->mode.dual_mode);
	if (sensor < 0 || sensor > 1)
		return ISP_FAIL(ISP_E_NOT_PERMITTED,
				"MSG: This sensor can not be selected, vinum is  %d!\n", sensor);
	if (ioctl(gISPdev->fd, ISPIOC_DUAL_SELECT, &sensor))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_DUALSENSOR_MODE() error!\n");
	return 0;
}

int IMP_ISP_SetPreDqtime(int sensor, void *time)
{
	int ret = ISP_CHECK(sensor, time, ISP_ARG);

	if (!ret && ioctl(gISPdev->fd, ISPIOC_SET_PRE_DQTIME, time))
		ret = ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_PRE_DQTIME error!\n");
	return ret;
}
#endif
