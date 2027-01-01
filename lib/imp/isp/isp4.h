/* SPDX-License-Identifier: MIT */
/*
 * Shared by the files of the ISP part for T40 and T41. Every call has the
 * number of the camera; the ioctls are those of kernel/isp/<chip>/include/
 * tx-isp-videodev.h of open-isp.
 */
#ifndef ISP4_H
#define ISP4_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/ioctl.h>

#include "isp_types.h"

#if defined(CHIP_T41)
#define ISP_SENSORS		1
#define ISP_ALGOS		1
#define ISP_CODE_BASE		0x1000
#define ISP_LOG_WARN		LOG_WARN
#elif defined(CHIP_T40)
#define ISP_SENSORS		3
#define ISP_ALGOS		2	/* the third sensor has none */
#define ISP_CODE_BASE		0
#define ISP_LOG_WARN		LOG_ERROR
#else
#error "no such chip"
#endif

/* -------------------------------- errors --------------------------------- */

enum isp_error {
	ISP_E_IOCTL = 1,	/* the device refused */
	ISP_E_NOMEM,
	ISP_E_VERSION,		/* the driver is another one */
	ISP_E_PARAM,
	ISP_E_TUNING,		/* tuning does not run */
	ISP_E_TUNING_IOCTL,	/* it refused */
	ISP_E_NO_ALGO,
	ISP_E_NOT_OPEN,
	ISP_E_NOT_PERMITTED,	/* also a NULL */
	ISP_E_NOT_SUPPORTED,
	ISP_E_SENSOR = 12,	/* no such camera; T40 has ISP_E_PARAM */
};

/* The error of the API: on T41 the upper bits say which module it is from. */
#define ISP_CODE(code)		(ISP_CODE_BASE + (code))

/* The value to return is negative, but T41 only makes the module so. */
static inline int isp_error(enum isp_error code)
{
	return ISP_CODE_BASE ? (int)code - ISP_CODE_BASE : -(int)code;
}

/* Logs an error in its two lines; the value is the one to return. */
#define ISP_FAIL_AT(level, what, func, line, code, ...)				\
	(ISP_LOG_AT(level, func, line, what ": [%s & %d]  CODE=%d", func, line,	\
		    ISP_CODE(code)),						\
	 ISP_LOG_AT(level, func, line, __VA_ARGS__), isp_error(code))

#define ISP_FAIL(code, ...)							\
	ISP_FAIL_AT(LOG_ERROR, "ERR", __func__, __LINE__, code, __VA_ARGS__)
#define ISP_WARN(code, ...)							\
	ISP_FAIL_AT(ISP_LOG_WARN, "WARNING", __func__, __LINE__, code, __VA_ARGS__)

/* --------------------------------- ioctls -------------------------------- */

/* IMPSensorInfo and tx_isp_sensor_register_info are the same */
typedef struct {
	char name[32];
	int cbus_type;
	union {
		struct {
			char type[20];
			int addr;
			int i2c_adapter_id;
		} i2c;
		struct {
			char modalias[32];
			int bus_num;
		} spi;
	};
	int rst_gpio;
	int pwdn_gpio;
	int power_gpio;
	uint16_t sensor_id;
	int video_interface;
	int mclk;
	int default_boot;
} IMPSensorInfo;

enum { ISP_SENSOR_BUS_I2C = 1, ISP_SENSOR_BUS_SPI };

struct isp_version {
	char sdk[32];
	char date[32];
	char reserved[32];
};

struct isp_input {
	int index;
	char name[32];
	char reserved[16];
};

/* struct tx_isp_initarg */
struct isp_initarg {
	int enable;
	int sensor;
};

struct isp_buf_info {
	int sensor;
	uint32_t paddr;
	uint32_t size;
};

struct isp_sensor_reg {
	char name[32];
	int sensor;
	int bus_type;
	uint32_t size;
	uint64_t reg;
	uint64_t val;
};

#define ISP_BIN_PATH	0x40

struct isp_bin_path {
	int sensor;
	char path[ISP_BIN_PATH];
};

struct isp_frame_drop {
	int sensor;
	uint32_t attr[9];	/* IMPISPFrameDropAttr */
};

/* a control of the core: get or set */
struct isp_tuning_arg {
	int sensor;
	uint32_t dir;
	uint32_t cid;
	uint32_t value;		/* or a pointer to it */
};

enum { TUNING_SET, TUNING_GET };

#define ISPIOC(dir, nr, type)	dir('T', nr, type)
#define ISPIOC_VERSION		ISPIOC(_IOW, 1, int)
#define ISPIOC_ENUMINPUT	ISPIOC(_IOWR, 2, int)
#define ISPIOC_G_INPUT		ISPIOC(_IOW, 3, struct isp_initarg)
#define ISPIOC_S_INPUT		ISPIOC(_IOWR, 4, struct isp_initarg)
#define ISPIOC_REGISTER_SENSOR	ISPIOC(_IOW, 5, IMPSensorInfo)
#define ISPIOC_RELEASE_SENSOR	ISPIOC(_IOW, 6, IMPSensorInfo)
#define ISPIOC_STREAMON		ISPIOC(_IOW, 7, struct isp_initarg)
#define ISPIOC_STREAMOFF	ISPIOC(_IOW, 8, struct isp_initarg)
#define ISPIOC_CREATE_LINKS	ISPIOC(_IOW, 9, struct isp_initarg)
#define ISPIOC_DESTROY_LINKS	ISPIOC(_IOW, 10, struct isp_initarg)
#define ISPIOC_LINKS_STREAMON	ISPIOC(_IOWR, 11, struct isp_initarg)
#define ISPIOC_LINKS_STREAMOFF	ISPIOC(_IOWR, 12, struct isp_initarg)
#define ISPIOC_S_REGISTER	ISPIOC(_IOWR, 13, struct isp_sensor_reg)
#define ISPIOC_G_REGISTER	ISPIOC(_IOW, 14, struct isp_sensor_reg)
#define ISPIOC_SET_BUF		ISPIOC(_IOW, 15, struct isp_buf_info)
#define ISPIOC_GET_BUF		ISPIOC(_IOW, 16, struct isp_buf_info)
#define ISPIOC_SET_WDR_BUF	ISPIOC(_IOW, 17, struct isp_buf_info)
#define ISPIOC_GET_WDR_BUF	ISPIOC(_IOW, 18, struct isp_buf_info)
#define ISPIOC_WDR_ENABLE	ISPIOC(_IOW, 19, int)
#define ISPIOC_WDR_DISABLE	ISPIOC(_IOW, 20, int)
#define ISPIOC_SET_DUAL_MODE	ISPIOC(_IOWR, 21, int)
#define ISPIOC_SET_DUAL_BUF	ISPIOC(_IOWR, 22, struct isp_buf_info)
#define ISPIOC_GET_DUAL_BUF	ISPIOC(_IOW, 23, struct isp_buf_info)
#define ISPIOC_BYPASS		ISPIOC(_IOW, 24, struct isp_initarg)
#define ISPIOC_DUAL_SELECT	ISPIOC(_IOWR, 25, int)
#define ISPIOC_GET_AE_INFO	ISPIOC(_IOWR, 27, int)
#define ISPIOC_SET_AE_ATTR	ISPIOC(_IOWR, 28, int)
#define ISPIOC_AE_OPEN		ISPIOC(_IOWR, 29, int)
#define ISPIOC_AE_CLOSE		ISPIOC(_IOWR, 30, int)
#define ISPIOC_GET_AE_INFO_SEC	ISPIOC(_IOWR, 32, int)
#define ISPIOC_GET_AWB_INFO	ISPIOC(_IOWR, 35, int)
#define ISPIOC_SET_AWB_ATTR	ISPIOC(_IOWR, 36, int)
#define ISPIOC_AWB_OPEN		ISPIOC(_IOWR, 37, int)
#define ISPIOC_AWB_CLOSE	ISPIOC(_IOWR, 38, int)
#define ISPIOC_GET_AWB_INFO_SEC	ISPIOC(_IOWR, 40, int)
#define ISPIOC_SET_BIN_PATH	ISPIOC(_IOWR, 42, int)
#define ISPIOC_GET_BIN_PATH	ISPIOC(_IOWR, 43, int)
#define ISPIOC_SET_FRAME_DROP	ISPIOC(_IOWR, 44, int)
#define ISPIOC_GET_FRAME_DROP	ISPIOC(_IOWR, 45, int)
#define ISPIOC_START_NIGHT	ISPIOC(_IOWR, 46, int)
#ifdef CHIP_T41
#define ISPIOC_SET_CHANNEL	ISPIOC(_IOWR, 47, int)
#define ISPIOC_GET_CHANNEL	ISPIOC(_IOWR, 48, int)
#define ISPIOC_VIC_DONE_ON	ISPIOC(_IOWR, 49, int)
#define ISPIOC_VIC_DONE_WAIT	ISPIOC(_IOWR, 50, int)
#define ISPIOC_LDC_INIT		ISPIOC(_IOWR, 121, int)
#define ISPIOC_LDC_SET		ISPIOC(_IOWR, 122, int)
#define ISPIOC_LDC_GET		ISPIOC(_IOWR, 123, int)
#define ISPIOC_WDR_OPEN		ISPIOC(_IOWR, 141, int)
#else
#define ISPIOC_GET_RAW		ISPIOC(_IOWR, 47, int)
#define ISPIOC_SET_PRE_DQTIME	ISPIOC(_IOWR, 48, int)
#endif
/* on the node of the tuning */
#define ISPIOC_TUNING		ISPIOC(_IOWR, 53, struct isp_tuning_arg)

/* the controls of the core; those of isp4_tuning_table.h are only there */
#define CID_GAMMA		0x08000025
#define CID_ANTIFLICKER		0x08000026
#define CID_SENSOR		0x08000033
#define CID_FPS			0x08000070	/* numerator << 16 | denominator */
#define CID_DAY_NIGHT		0x08000071
#define CID_HVFLIP		0x08000073
#define CID_MASK		0x08000074
#define CID_CCM			0x08000080
#define CID_HUE			0x08000081
#define CID_WAIT_FRAME		0x08000091
#define CID_BRIGHTNESS		0x08000092
#define CID_SHARPNESS		0x08000093
#define CID_SATURATION		0x08000094
#define CID_CONTRAST		0x08000095
#define CID_CSC			0x08000096
#define CID_DRAW		0x080000a0
#define CID_SWITCH_BIN		0x080000a5
#define CID_SCALER_LEVEL	0x080000a6
#define CID_RAW_RW		0x080000a7
#define CID_RAW_FRAME		0x080000a8
#define CID_RAW_ROW		0x080000a9

/* --------------------------------- state --------------------------------- */

#ifdef CHIP_T40
/* IMPISPDrawUnitAttr */
struct isp_draw_unit {
	int type;		/* line, frame or window */
	int is_yuv;
	uint8_t enable;
	uint16_t left, top, width, height;
	struct isp_color color;
	uint8_t line_width;
	uint8_t alpha;
	uint16_t extend;
};

/* IMPISP_MASK_BLOCK_PAR */
struct isp_mask_unit {
	uint8_t enable;
	uint16_t top, left, width, height;
	int is_yuv;
	struct isp_color color;
};

#define ISP_DRAWS	(2 * 16)	/* channels, blocks */
#define ISP_MASKS	(3 * 4)

/* IMPISPCameraInputMode */
struct isp_camera_mode {
	uint32_t sensors;
	uint32_t dual_mode;
	uint32_t dual_switch[3];
	uint32_t joint;
};
#endif

/* sensor output, IMPISPSENSORAttr */
struct isp_sensor_attr {
	uint32_t hts;
	uint32_t vts;
	uint32_t fps;
	uint32_t width;
	uint32_t height;
};

/* what was set last, as the getters give it back */
struct isp_tuning {
	uint8_t brightness[ISP_SENSORS];
	uint8_t contrast[ISP_SENSORS];
	uint8_t sharpness[ISP_SENSORS];
	uint8_t saturation[ISP_SENSORS];
	uint8_t hue[ISP_SENSORS];
#ifdef CHIP_T40
	uint32_t hvflip[ISP_SENSORS];
	struct isp_mask_unit mask[ISP_SENSORS][ISP_MASKS];
	struct isp_draw_unit draw[ISP_SENSORS][ISP_DRAWS];
#else
	struct isp_mask_block mask[12];
	struct isp_draw_block draw;	/* block 0 */
#endif
};

/* isp_sensor.state */
#define ISP_OPEN	1
#define ISP_ADDED	2
#define ISP_RUN		3	/* added to it while the sensor is enabled */

/* isp_sensor.bypass on T40: not set, the driver keeps its own */
#define BYPASS_NONE	2

/* ispdev.tuning_state */
#define TUNING_RUN	3

struct isp_sensor {
	unsigned int state;
	IMPSensorInfo info;
	uint32_t bypass;
	int wdr;
#ifdef CHIP_T41
	int wdr_open;		/* how WDR_OPEN set it */
#endif
	IMPAlloc *ncubuf;
	IMPAlloc *wdrbuf;
#ifdef CHIP_T40
	IMPAlloc *rawbuf;	/* of GetRaw */
#endif
};

struct ispdev {
	char name[32];
	int fd;
	struct isp_sensor sensor[ISP_SENSORS];
	char tuning_name[32];
	int tuning_fd;
	struct isp_tuning *tuning;
	int tuning_state;
#ifdef CHIP_T40
	struct isp_camera_mode mode;
	IMPAlloc *dualbuf;
#else
	void (*vic_done)(void);
#endif
	struct isp_algo_ops ae[ISP_ALGOS];
	struct isp_algo_ops awb[ISP_ALGOS];
};

/* the API as used between the files */
int IMP_ISP_Tuning_GetSensorAttr(int sensor, struct isp_sensor_attr *attr);
int IMP_ISP_SetAeAlgoFunc_internal(int sensor, struct isp_algo_ops *ops);
int IMP_ISP_SetAwbAlgoFunc_internal(int sensor, struct isp_algo_ops *ops);
int IMP_ISP_SetAeAlgoFunc_close(int sensor);
int IMP_ISP_SetAwbAlgoFunc_close(int sensor);
int IMP_ISP_DisableTuning(void);
void IMP_ISP_AddSensor_Process(int sensor);
void IMP_ISP_AddSensor_Free(int sensor);
int IMP_ISP_SetDefaultBinPath(int sensor, const char *path);
int IMP_ISP_SetISPBypass(int sensor, uint32_t *enable);
int IMP_ISP_WDR_ENABLE(int sensor, int *mode);
int IMP_ISP_StartNightMode(int sensor);
int IMP_ISP_LDC_INIT(int sensor, void *attr);
int IMP_ISP_SetVicDoneCbFunc_close(void);

#pragma GCC visibility push(hidden)
/* ispdev.tuning points to it while tuning is on.  It is never freed: a call may still be at it then. */
extern struct isp_tuning isp_tuning_data;
extern struct ispdev *gISPdev;

/*
 * The checks that nearly all functions begin with: the number of the camera,
 * the device or the tuning, the argument. 0 or the error to return.
 */
#define ISP_ARG		1	/* arg must not be NULL */
#define ISP_TUNING	2	/* EnableTuning was called */
#define ISP_RUNNING	4	/* and the tuning runs */
#define ISP_OWN		8	/* the library keeps something for the sensor */
int isp_check(int sensor, const void *arg, int what, const char *func, int line);
#define ISP_CHECK(sensor, arg, what)	isp_check(sensor, arg, what, __func__, __LINE__)
int isp_check_sensor(int sensor, int what, const char *func, int line);

/* a control; the pointer or the value goes to the driver as it is */
int isp_tuning_ctrl(int sensor, int dir, uint32_t cid, uint32_t *value);
int isp_tuning_ptr(int sensor, int dir, uint32_t cid, void *arg);

void isp_buffer_free(IMPAlloc **buf);

/* 3A algorithms of the user */
extern int isp_ae_algo_on[ISP_ALGOS], isp_awb_algo_on[ISP_ALGOS];
extern struct isp_algo_ops *ae_func_tmp[ISP_ALGOS], *awb_func_tmp[ISP_ALGOS];
void isp_ae_algo_notify(int sensor, int event, void *data);


#ifdef CHIP_T41
/* the frames of the sensor */
extern int isp_vic_done_on;
void isp_raw_off(void);
void isp_raw_exit(void);

/* the list of the last calls */
extern unsigned int isp_trace_max;
void isp_trace_add(const char *func);
#define ISP_TRACE_FUNC(func)	(isp_trace_max ? isp_trace_add(func) : (void)0)
#else
#define ISP_TRACE_FUNC(func)	((void)(func))
#endif
#pragma GCC visibility pop

/* 1 by day; the encoder reads it before each picture, so it is exported */
extern int is_isp_day;
#endif
