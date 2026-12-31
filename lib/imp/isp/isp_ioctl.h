/* SPDX-License-Identifier: MIT */
/*
 * The interface of the ISP drivers of T10 to T31, as open-isp has it in
 * kernel/isp/<chip>/include/tx-isp-common.h.
 */
#ifndef ISP_IOCTL_H
#define ISP_IOCTL_H

#include <stdint.h>
#include <sys/ioctl.h>

/*
 * ISP_GEN, the generation of the interface: 0 T10 and T20, 1 T30 (both have
 * the Apical core), 2 T21, 3 T23 and T31.
 */
#if defined(CHIP_T31)
#define ISP_GEN			3
#define ISP_SENSORS		1
#define ISP_HAS_WDR
#define ISP_DAEMON_THREAD
#elif defined(CHIP_T23)
#define ISP_GEN			3
#define ISP_SENSORS		2
#define ISP_HAS_SENSOR_ID
#define ISP_HAS_BLOCKS
#elif defined(CHIP_T21)
#define ISP_GEN			2
#define ISP_SENSORS		1
#define ISP_DAEMON_THREAD
#elif defined(CHIP_T30)
#define ISP_GEN			1
#define ISP_SENSORS		1
#define ISP_HAS_NCU
#define ISP_DAEMON_THREAD
#elif defined(CHIP_T10) || defined(CHIP_T20)
#define ISP_GEN			0
#define ISP_SENSORS		1
#define ISP_DAEMON_THREAD
#else
#error "no such chip"
#endif

#if ISP_GEN > 0
#define ISP_NODE		"/dev/tx-isp"
#define ISP_TUNING_NODE		"/dev/isp-m0"
#else
#define ISP_NODE		"/dev/v4l-subdev0"
#define ISP_TUNING_NODE		"/dev/video0"
#endif

/* IMPSensorInfo and tx_isp_sensor_register_info are the same */
typedef struct {
	char name[32];
#ifdef ISP_HAS_SENSOR_ID
	uint16_t sensor_id;
#endif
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
	uint16_t rst_gpio;
	uint16_t pwdn_gpio;
	uint16_t power_gpio;
} IMPSensorInfo;

enum { ISP_SENSOR_BUS_I2C = 1, ISP_SENSOR_BUS_SPI };

/* struct v4l2_input: only its start matters */
struct isp_input {
	uint32_t index;
	char name[32];
	uint32_t other[11];
};

/* struct v4l2_dbg_register with a name to match */
struct isp_sensor_reg {
	struct {
		uint32_t type;
		char name[32];
	} match;
	uint32_t size;
	uint64_t reg;
	uint64_t val;
};

struct isp_select {
#ifdef ISP_HAS_SENSOR_ID
	int on;
	int sensor_id;
#else
	int index;
#endif
};

struct isp_buf_info {
#ifdef ISP_HAS_SENSOR_ID
	uint32_t sensor_id;
#endif
	uint32_t paddr;
	uint32_t size;
};

struct isp_ctrl {
	uint32_t id;
	uint32_t value;
};

/* a private control of the core: get or set */
struct isp_tuning_arg {
	uint32_t dir;
	uint32_t cid;
	uint32_t value;
#if ISP_SENSORS > 1
	uint32_t sensor;
#endif
};

enum { TUNING_SET, TUNING_GET };

#define VIDIOC_G_CTRL_		_IOWR('V', 27, struct isp_ctrl)
#define VIDIOC_S_CTRL_		_IOWR('V', 28, struct isp_ctrl)
#define VIDIOC_G_CTRL_SEC	_IOWR('V', 29, struct isp_ctrl)
#define VIDIOC_S_CTRL_SEC	_IOWR('V', 30, struct isp_ctrl)
#define VIDIOC_ENUMINPUT_	_IOWR('V', 26, struct isp_input)
#define VIDIOC_STREAMON_	_IOW('V', 18, int)
#define VIDIOC_STREAMOFF_	_IOW('V', 19, int)
#define VIDIOC_G_INPUT_		_IOR('V', 38, int)
#define VIDIOC_S_INPUT_		_IOWR('V', 39, int)
#define VIDIOC_S_REGISTER	_IOW('V', 79, struct isp_sensor_reg)
#define VIDIOC_G_REGISTER	_IOWR('V', 80, struct isp_sensor_reg)

#define ISPIOC(dir, nr, type)	dir('V', 192 + (nr), type)
#define VIDIOC_REGISTER_SENSOR	ISPIOC(_IOW, 1, IMPSensorInfo)
#define VIDIOC_RELEASE_SENSOR	ISPIOC(_IOW, 2, IMPSensorInfo)
#define VIDIOC_ISP_TUNING	ISPIOC(_IOWR, 6, struct isp_tuning_arg)
#define VIDIOC_SET_BIN_PATH	ISPIOC(_IOWR, 7, int)
#define VIDIOC_GET_BIN_PATH	ISPIOC(_IOWR, 8, int)
#define VIDIOC_CREATE_LINKS	ISPIOC(_IOW, 16, int)
#define VIDIOC_DESTROY_LINKS	ISPIOC(_IOW, 17, int)
#define VIDIOC_LINKS_STREAMON	ISPIOC(_IOW, 18, int)
#define VIDIOC_LINKS_STREAMOFF	ISPIOC(_IOW, 19, int)
#define VIDIOC_SET_BUF_INFO	ISPIOC(_IOW, 20, struct isp_buf_info)
#define VIDIOC_GET_BUF_INFO	ISPIOC(_IOW, 21, struct isp_buf_info)
#define VIDIOC_SET_WDR_BUF_INFO	ISPIOC(_IOW, 22, struct isp_buf_info)
#define VIDIOC_GET_WDR_BUF_INFO	ISPIOC(_IOW, 23, struct isp_buf_info)
#define VIDIOC_WDR_ENABLE	ISPIOC(_IOW, 24, int)
#define VIDIOC_WDR_DISABLE	ISPIOC(_IOW, 25, int)
#define VIDIOC_GET_AE_HANDLE	ISPIOC(_IOW, 27, int)
#define VIDIOC_SET_AE_HANDLE	ISPIOC(_IOW, 28, int)
#define VIDIOC_AE_OPEN		ISPIOC(_IOW, 29, int)
#define VIDIOC_AE_CLOSE		ISPIOC(_IOW, 30, int)
#define VIDIOC_GET_AWB_HANDLE	ISPIOC(_IOWR, 33, int)
#define VIDIOC_SET_AWB_HANDLE	ISPIOC(_IOWR, 34, int)
#define VIDIOC_AWB_OPEN		ISPIOC(_IOWR, 35, int)
#define VIDIOC_AWB_CLOSE	ISPIOC(_IOWR, 36, int)
#define VIDIOC_SET_FRAME_DROP	ISPIOC(_IOWR, 38, int)
#define VIDIOC_GET_FRAME_DROP	ISPIOC(_IOWR, 39, int)
#define VIDIOC_GPIO_INIT	ISPIOC(_IOWR, 40, int)
#define VIDIOC_GPIO_STA		ISPIOC(_IOWR, 41, int)
#define VIDIOC_SET_FRAME_DROP_SEC ISPIOC(_IOWR, 42, int)
#define VIDIOC_GET_FRAME_DROP_SEC ISPIOC(_IOWR, 43, int)

/* the controls of V4L2 */
#define CID_BRIGHTNESS		0x00980900
#define CID_CONTRAST		0x00980901
#define CID_SATURATION		0x00980902
#define CID_HFLIP		0x00980914
#define CID_VFLIP		0x00980915
#define CID_POWER_LINE		0x00980918
#define CID_SHARPNESS		0x0098091b
#define CID_COLORFX		0x0098091f
#define CID_SCENE_MODE		0x009a091a

/* the controls of the core; those of isp_tuning_table.h are only there */
#define CID_CWF_SHIFT		0x08000001
#define CID_WB_STATIS		0x08000005
#define CID_RGB_COEFFT		0x08000008
#define CID_WB_GOL_STATIS	0x08000009
#define CID_AE_STRATEGY		0x08000022
#define CID_AE_ROI		0x08000024
#define CID_EV			0x08000026
#define CID_TOTAL_GAIN		0x08000027
#define CID_IMAGE_ATTR		0x0800002c
#define CID_AE_ATTR		0x08000035
#define CID_TEMPER_MANUAL	0x08000082
#define CID_TEMPER_STRENGTH	0x08000083
#define CID_TEMPER_BUF		0x08000084
#define CID_DRC_ATTR		0x080000a0
#define CID_FPS			0x080000e0	/* numerator << 16 | denominator */
#define CID_DAY_NIGHT		0x080000e1
#define CID_HFLIP_VFLIP		0x080000e2	/* horizontal << 16 | vertical */
#define CID_HVFLIP		0x080000e4
#define CID_MASK		0x080000e5
#define CID_CUSTOM_MODE		0x080000e7
#define CID_CCM			0x08000100
#define CID_TABLE		0x08000161
#define CID_WAIT_FRAME		0x08000162
#if ISP_GEN > 0
#define CID_ANTIFOG		0x08000163
#define CID_ISP_PROCESS		0x08000164
#define CID_FW_FREEZE		0x08000165
#define CID_SHADING		0x08000166
#define CID_TEMPER_MODE		0x08000167
#define CID_DRC_MODE		0x08000168
#define CID_WDR			0x08000169
#else
#define CID_ANTIFOG		0x0098e903
#define CID_ISP_PROCESS		0x0098e907
#define CID_FW_FREEZE		0x0098e908
#define CID_SHADING		0x0098e90a
#define CID_TEMPER_MODE		0x0098e90c
#define CID_DRC_MODE		0x0098e910
#define CID_WDR			0x0098e912
#endif
#define CID_DRAW_BLOCK		0x08000180
#define CID_OSD_ATTR		0x08000181
#define CID_OSD_BLOCK		0x08000182
#define CID_MASK_BLOCK		0x08000183
#endif
