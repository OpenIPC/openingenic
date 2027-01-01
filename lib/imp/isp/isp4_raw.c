// SPDX-License-Identifier: MIT
/*
 * T40 and T41: raw pictures of the sensor. On T41 also a call at the end of
 * each frame, raw pictures by a callback, and from and to a file.
 */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "isp4.h"
#include "isp_use.h"

#ifdef CHIP_T40

/* IMPISPGETRawiConfig */
struct isp_raw_config {
	uint32_t paddr;
	uint32_t vaddr;
	uint32_t size;
	uint32_t width;
	uint32_t height;
	uint8_t bits;
	uint16_t sensor_id;
};

int IMP_ISP_GetRaw(int sensor, struct isp_raw_config *raw)
{
	struct isp_sensor *s;
	IMPAlloc *alloc;
	uint32_t size;
	int ret;

	/* the original writes to it before it looks */
	if (raw)
		raw->sensor_id = sensor;
	ret = ISP_CHECK(sensor, raw, ISP_ARG | ISP_OWN);
	if (ret)
		return ret;
	/* the message has the number of the sensor, not the bits */
	if (raw->bits != 8 && raw->bits != 16)
		return ISP_FAIL(ISP_E_IOCTL,
				"MSG: Set raw %dbit  error! Support 8bit or 16bit\n", sensor);
	size = raw->width * raw->height * (raw->bits / 8);

	s = &gISPdev->sensor[sensor];
	/* the driver writes all of it: the original keeps one that is too small */
	if (s->rawbuf && s->rawbuf->size < size)
		isp_buffer_free(&s->rawbuf);
	if (!s->rawbuf) {
		alloc = malloc(sizeof(*alloc));
		if (!alloc)
			return ISP_FAIL(ISP_E_NOMEM, "MSG: error: maloc err!\n");
		if (IMP_Alloc(alloc, size, "getrawbuf")) {
			free(alloc);
			return ISP_FAIL(ISP_E_NOMEM, "MSG: error: IMP_Alloc!\n");
		}
		s->rawbuf = alloc;
		ISP_LOG(LOG_INFO, "[ %s:%d ] GETRAW(%d): paddr = 0x%x, size = %d\n",
			__func__, __LINE__, sensor, alloc->paddr, alloc->size);
	}
	raw->paddr = s->rawbuf->paddr;
	raw->vaddr = s->rawbuf->vaddr;
	raw->size = s->rawbuf->size;
	if (ioctl(gISPdev->fd, ISPIOC_GET_RAW, raw))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: Sensor %d TISP_VIDIOC_GET_RAW error!\n", sensor);
	return 0;
}

#else /* CHIP_T41 */

/* --------------------------- the end of a frame -------------------------- */

int isp_vic_done_on;
static pthread_t vic_thread;

static void *impisp_vic_done_cb_thread(void *arg)
{
	struct ispdev *dev = arg;
	int done;

	for (;;) {
		done = -1;
		pthread_testcancel();
		if (ioctl(dev->fd, ISPIOC_VIC_DONE_WAIT, &done)) {
			ISP_FAIL(ISP_E_IOCTL, "MSG: ioctl TISP_VIDIOC_GET_VIC_DONE_CB error!\n");
			return NULL;
		}
		if (done)
			dev->vic_done();
	}
}

int IMP_ISP_SetVicDoneCbFunc(void (*cb)(void))
{
	struct ispdev *dev = gISPdev;
	int on = 1, off = 0;
	int err;

	ISP_TRACE_FUNC(__func__);
	if (!dev)
		return ISP_FAIL(ISP_E_TUNING, "MSG: get_ispdev error!\n");
	if (dev->tuning_state != TUNING_RUN)
		return ISP_FAIL(ISP_E_TUNING, "MSG: isp tuning not running!\n");
	if (isp_vic_done_on)
		return ISP_FAIL(ISP_E_TUNING, "MSG: %s has been registered!\n", __func__);
	/* the original has the thread call NULL */
	if (!cb)
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: The data pointer is null!\n");
	ISP_WARN(ISP_E_NOT_PERMITTED, "MSG: Set vic done callback function enable !\n");
	if (ioctl(dev->fd, ISPIOC_VIC_DONE_ON, &on))
		return ISP_FAIL(ISP_E_TUNING_IOCTL,
				"MSG: ioctl TISP_VIDIOC_SET_VIC_DONE_CB error!\n");
	dev->vic_done = cb;
	err = pthread_create(&vic_thread, NULL, impisp_vic_done_cb_thread, dev);
	if (err) {
		/* the original goes on, and later stops a thread that is none */
		ioctl(dev->fd, ISPIOC_VIC_DONE_ON, &off);
		return ISP_FAIL(ISP_E_NOT_PERMITTED, "MSG: pthread_create failed : ret = %d\n", err);
	}
	isp_vic_done_on = 1;
	return 0;
}

int IMP_ISP_SetVicDoneCbFunc_close(void)
{
	int off = 0;

	ISP_TRACE_FUNC(__func__);
	if (!gISPdev || !isp_vic_done_on)
		return 0;
	pthread_cancel(vic_thread);
	pthread_join(vic_thread, NULL);
	/* the thread is gone, also when the driver refuses */
	isp_vic_done_on = 0;
	ISP_WARN(ISP_E_NOT_PERMITTED, "MSG: Set vic done callback function close !\n");
	if (ioctl(gISPdev->fd, ISPIOC_VIC_DONE_ON, &off))
		return ISP_FAIL(ISP_E_IOCTL, "MSG: TISP_VIDIOC_SET_VIC_DONE_CB_CLOSE error!\n");
	return 0;
}

/* ------------------------------- raw pictures ----------------------------- */

#define RAW_BUFS	4
#define MSG_MODULE	"MSG: This module is not supported!!!\n"
#define MSG_NO_RMEM	"MSG: Description Failed to assign rmem !!!\n"
#define RUNNING		(ISP_ARG | ISP_TUNING)

/* IMPISPRawRwInfo, for the callback */
struct raw_info {
	int sensor;
	uint32_t width;
	uint32_t height;
	int dtype;		/* 0: 8 bits, 1: 16 */
	uint32_t vaddr;
};

/* IMPISPRawRwAttr */
struct raw_rw_attr {
	int enable;
	int dtype;
	int module;
	uint32_t bufs;
	int (*frame_done)(struct raw_info *info);
};

struct raw_rw_arg {
	int enable;
	int dtype;
	int module;
	uint32_t paddr[RAW_BUFS];
};

/* the memory of the three kinds; vaddr is 0 while there is none */
static IMPAlloc raw_all, raw_in, raw_out;
static int row_on;	/* RowControl */

/*
 * The thread of RwControl. It cannot be cancelled while it waits for a frame,
 * and the driver only wakes it with the next one. So it is not joined: it
 * looks here whether it is still the one that is wanted, and ends by itself.
 * busy says that the callback uses the memory.
 */
static pthread_mutex_t raw_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t raw_idle = PTHREAD_COND_INITIALIZER;
static struct {
	unsigned int run;	/* counts; the thread knows its own */
	int on;
	int busy;
	int fd;
	pthread_t thread;	/* while busy */
	struct raw_info info;
	int (*frame_done)(struct raw_info *info);
} raw_rw;

static void raw_free(IMPAlloc *buf)
{
	if (buf->vaddr)
		IMP_Free(buf, buf->vaddr);
	buf->vaddr = 0;
}

static int raw_alloc(IMPAlloc *buf, uint32_t size, const char *name)
{
	raw_free(buf);
	if (!IMP_Alloc(buf, size, name))
		return 0;
	buf->vaddr = 0;
	return -1;
}

/* calls the user for one frame; 0 if the thread is no longer wanted */
static int raw_frame(unsigned int run, uint32_t paddr)
{
	struct raw_info info;
	int wanted;

	pthread_mutex_lock(&raw_mutex);
	wanted = raw_rw.on && raw_rw.run == run;
	if (wanted && raw_rw.frame_done && raw_all.vaddr) {
		info = raw_rw.info;
		info.vaddr = raw_all.vaddr + (paddr - raw_all.paddr);
		raw_rw.busy = 1;
		raw_rw.thread = pthread_self();
		pthread_mutex_unlock(&raw_mutex);
		raw_rw.frame_done(&info);
		pthread_mutex_lock(&raw_mutex);
		raw_rw.busy = 0;
		pthread_cond_broadcast(&raw_idle);
		wanted = raw_rw.on && raw_rw.run == run;
	}
	pthread_mutex_unlock(&raw_mutex);
	return wanted;
}

/* not by isp_tuning_ptr(): the device may be closed while this waits, and opened again */
static int raw_ctrl(int fd, int dir, uint32_t *paddr)
{
	struct isp_tuning_arg arg = { 0, dir, CID_RAW_FRAME, (uintptr_t)paddr };
	int now = isp_use_fd(gISPdev);
	int ret = ioctl(now == fd ? fd : -1, ISPIOC_TUNING, &arg);

	isp_use_end();
	return ret;
}

static void *impisp_raw_thread(void *arg)
{
	unsigned int run = (uintptr_t)arg;
	uint32_t paddr = 0;
	int fd, err;

	pthread_mutex_lock(&raw_mutex);
	fd = raw_rw.fd;
	pthread_mutex_unlock(&raw_mutex);
	for (;;) {
		if (raw_ctrl(fd, TUNING_GET, &paddr)) {
			err = ISP_FAIL(ISP_E_TUNING_IOCTL,
				       "MSG: ioctl IMAGE_TUNING_CID_RAW_RW_HANDLER(GET) error!\n");
			return (void *)(intptr_t)err;
		}
		if (!raw_frame(run, paddr))
			return NULL;
		if (raw_ctrl(fd, TUNING_SET, &paddr)) {
			err = ISP_FAIL(ISP_E_TUNING_IOCTL,
				       "MSG: ioctl IMAGE_TUNING_CID_RAW_RW_HANDLER(SET) error!\n");
			return (void *)(intptr_t)err;
		}
	}
}

/* no callback runs or starts after it, but for the one it is called from */
static void raw_stop(void)
{
	pthread_mutex_lock(&raw_mutex);
	raw_rw.on = 0;
	while (raw_rw.busy && !pthread_equal(raw_rw.thread, pthread_self()))
		pthread_cond_wait(&raw_idle, &raw_mutex);
	pthread_mutex_unlock(&raw_mutex);
}

/* the driver stops to write to the memory */
static int raw_driver_off(void)
{
	struct raw_rw_arg arg = { 0 };

	return isp_tuning_ptr(0, TUNING_SET, CID_RAW_RW, &arg);
}

/* DisableSensor: the driver has forgotten both */
void isp_raw_off(void)
{
	raw_stop();
	row_on = 0;
}

void isp_raw_exit(void)
{
	/* not after DisableSensor: then the pictures have stopped already */
	if (raw_rw.on)
		raw_driver_off();
	raw_stop();
	raw_free(&raw_all);
	raw_free(&raw_in);
	raw_free(&raw_out);
	row_on = 0;
}

static int raw_start(const struct raw_rw_attr *attr, const struct isp_sensor_attr *size)
{
	unsigned int run;
	pthread_t id;

	pthread_mutex_lock(&raw_mutex);
	raw_rw.info = (struct raw_info){ 0, size->width, size->height, attr->dtype, 0 };
	raw_rw.frame_done = attr->frame_done;
	raw_rw.fd = gISPdev->tuning_fd;
	raw_rw.on = 1;
	run = ++raw_rw.run;
	pthread_mutex_unlock(&raw_mutex);
	/* the number, not a struct that the original frees while the thread reads it */
	if (pthread_create(&id, NULL, impisp_raw_thread, (void *)(uintptr_t)run)) {
		raw_stop();
		return -1;
	}
	pthread_detach(id);
	return 0;
}

int IMP_ISP_RAW_RwControl(int sensor, struct raw_rw_attr *attr)
{
	struct raw_rw_arg arg = { 0 };
	struct isp_sensor_attr size;
	uint32_t frame;
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (ret)
		return ret;
	if (attr->module)
		return ISP_FAIL(ISP_E_TUNING, MSG_MODULE);
	if (gISPdev->tuning_state != TUNING_RUN)
		return ISP_FAIL(ISP_E_TUNING, "MSG: isp tuning not running!\n");
	if (attr->bufs > RAW_BUFS)
		return ISP_FAIL(ISP_E_PARAM, "MSG: nrvbs upper limit !!!\n");
	arg.enable = attr->enable;
	arg.dtype = attr->dtype;
	arg.module = attr->module;
	/* the original goes on without the size */
	ret = IMP_ISP_Tuning_GetSensorAttr(sensor, &size);
	if (ret)
		return ret;
	if (attr->enable) {
		/* on already: the driver has the memory, which is given anew */
		if (raw_rw.on)
			raw_driver_off();
		raw_stop();
		frame = size.width * size.height * (attr->dtype + 1);
		if (raw_alloc(&raw_all, frame * attr->bufs, "ioraw"))
			return ISP_FAIL(ISP_E_NOMEM, MSG_NO_RMEM);
		for (uint32_t i = 0; i < attr->bufs; i++)
			arg.paddr[i] = raw_all.paddr + i * frame;
		if (raw_start(attr, &size)) {
			raw_free(&raw_all);
			return ISP_FAIL(ISP_E_NOMEM, MSG_NO_RMEM);
		}
	}
	if (isp_tuning_ptr(sensor, TUNING_SET, CID_RAW_RW, &arg)) {
		if (attr->enable) {
			raw_stop();
			raw_free(&raw_all);
		}
		return ISP_FAIL(ISP_E_TUNING_IOCTL,
				"MSG: ioctl IMAGE_TUNING_CID_RAW_RW_CONTROL(SET) error!\n");
	}
	/* after the driver: the original frees what is still written to */
	if (!attr->enable) {
		raw_stop();
		raw_free(&raw_all);
	}
	return 0;
}

/* a picture from a file into the ISP, or one from the sensor to the user */
struct raw_row_attr {
	int enable;
	char path[ISP_BIN_PATH];
	struct {
		int enable;
		int dtype;
		int module;
	} read;
	struct {
		uint32_t vaddr;		/* comes back */
		int enable;
		int dtype;
		int module;
	} write;
};

struct raw_row_arg {
	int enable;
	struct {
		uint32_t paddr;
		int enable;
		int dtype;
		int module;
	} read, write;
};

static int raw_load(const char *path, IMPAlloc *buf, size_t size)
{
	char *to = (char *)(uintptr_t)buf->vaddr;
	size_t have = 0;
	ssize_t n;
	int fd;

	if (access(path, R_OK | W_OK))
		return -1;
	fd = open(path, O_RDWR | O_APPEND);
	/* the original reads from -1 */
	if (fd < 0)
		return -1;
	while (have < size && (n = read(fd, to + have, size - have)) > 0)
		have += n;
	close(fd);
	/* a file that is too short */
	memset(to + have, 0, size - have);
	return 0;
}

/*
 * The driver has the addresses of a row until it is switched off, and answers
 * 0 to a second one that it does not take. So then the memory stays. The
 * original takes new memory each time and loses the old.
 */
static int raw_row_buf(IMPAlloc *buf, uint32_t size, const char *name)
{
	if (buf->vaddr && buf->size >= size)
		return 0;
	if (buf->vaddr && row_on)
		return -1;	/* switching it off here could wait for a picture that never comes */
	return raw_alloc(buf, size, name);
}

int IMP_ISP_RAW_RowControl(int sensor, struct raw_row_attr *attr)
{
	struct raw_row_arg arg = { 0 };
	struct isp_sensor_attr size;
	uint32_t pixels, bytes;
	int ret = ISP_CHECK(sensor, attr, RUNNING);

	if (ret)
		return ret;
	if (attr->read.module || attr->write.module)
		return ISP_FAIL(ISP_E_TUNING, MSG_MODULE);
	if (gISPdev->tuning_state != TUNING_RUN)
		return ISP_FAIL(ISP_E_TUNING, "MSG: isp tuning not running!\n");
	arg.enable = attr->enable;
	arg.read.enable = attr->read.enable;
	arg.read.dtype = attr->read.dtype;
	memcpy(&arg.write, &attr->write, sizeof(arg.write));
	if (attr->enable != 1)
		goto set;

	if (attr->read.enable == 1 && attr->write.enable == 1)
		return ISP_FAIL(ISP_E_TUNING,
				"MSG: The RAW image cannot be read or written at the same time !!!\n");
	if (!attr->read.enable && !attr->write.enable)
		return ISP_FAIL(ISP_E_TUNING,
				"MSG: You need to enable reading or writing RAW images !!!\n");
	ret = IMP_ISP_Tuning_GetSensorAttr(sensor, &size);
	if (ret)
		return ret;
	pixels = size.width * size.height;
	if (attr->read.enable == 1) {
		bytes = pixels * (attr->read.dtype + 1);
		if (raw_row_buf(&raw_in, bytes, "iraw"))
			return ISP_FAIL(ISP_E_NOMEM, MSG_NO_RMEM);
		/* each time: the original gives no address for the same path again */
		if (raw_load(attr->path, &raw_in, bytes))
			return ISP_FAIL(ISP_E_NOMEM, "MSG: The file does not exist !!!\n");
		arg.read.paddr = raw_in.paddr;
	} else if (!row_on) {
		raw_free(&raw_in);
	}
	if (attr->write.enable == 1) {
		bytes = pixels * (attr->write.dtype + 1);
		if (raw_row_buf(&raw_out, bytes, "oraw"))
			return ISP_FAIL(ISP_E_NOMEM, MSG_NO_RMEM);
		arg.write.paddr = raw_out.paddr;
		attr->write.vaddr = raw_out.vaddr;
	} else if (!row_on) {
		raw_free(&raw_out);
	}
set:
	if (isp_tuning_ptr(sensor, TUNING_SET, CID_RAW_ROW, &arg))
		return ISP_FAIL(ISP_E_TUNING_IOCTL,
				"MSG: ioctl IMAGE_TUNING_CID_RAW_ROW_CONTROL(SET) error!\n");
	/* off: the picture stays for the user, until the tuning ends */
	row_on = attr->enable == 1;
	return 0;
}
#endif
