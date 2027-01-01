/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The sensor drivers are V4L2 subdevices with a g_chip_ident operation, which Linux 3.11 removed: it powers the sensor
 * up and tells whether it is there. On a new kernel the sensors fill the structures below in place of the kernel's,
 * under the same names, and v4l2_i2c_subdev_init() takes them apart. Only sensor-common.h includes this. The ISP driver
 * itself, which also reads that header, keeps the kernel's structures: it defines TX_ISP_DRIVER.
 */
#ifndef __TX_ISP_SENSOR_OPS_H__
#define __TX_ISP_SENSOR_OPS_H__

#include <linux/version.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0) && !defined(TX_ISP_DRIVER)

struct tx_isp_sensor_core_ops {
	int (*g_chip_ident)(struct v4l2_subdev *sd, struct v4l2_dbg_chip_ident *chip);
	int (*init)(struct v4l2_subdev *sd, u32 val);
	int (*reset)(struct v4l2_subdev *sd, u32 val);
	int (*s_power)(struct v4l2_subdev *sd, int on);
	long (*ioctl)(struct v4l2_subdev *sd, unsigned int cmd, void *arg);
#ifdef CONFIG_VIDEO_ADV_DEBUG
	int (*g_register)(struct v4l2_subdev *sd, struct v4l2_dbg_register *reg);
	int (*s_register)(struct v4l2_subdev *sd, const struct v4l2_dbg_register *reg);
#endif
};

struct tx_isp_sensor_video_ops {
	int (*s_stream)(struct v4l2_subdev *sd, int enable);
	/* no one calls these two, and the kernel has no place for them any more */
	int (*g_parm)(struct v4l2_subdev *sd, struct v4l2_streamparm *parm);
	int (*s_parm)(struct v4l2_subdev *sd, struct v4l2_streamparm *parm);
};

struct tx_isp_sensor_ops {
	const struct tx_isp_sensor_core_ops *core;
	const struct tx_isp_sensor_video_ops *video;
};

static inline void tx_isp_sensor_init(struct v4l2_subdev *sd, struct i2c_client *client,
				      const struct tx_isp_sensor_ops *ops)
{
	struct tx_isp_sensor *sensor = container_of(sd, struct tx_isp_sensor, sd);

	sensor->g_chip_ident = ops->core->g_chip_ident;
	sensor->core_ops.init = ops->core->init;
	sensor->core_ops.reset = ops->core->reset;
	sensor->core_ops.s_power = ops->core->s_power;
	sensor->core_ops.ioctl = ops->core->ioctl;
#ifdef CONFIG_VIDEO_ADV_DEBUG
	sensor->core_ops.g_register = ops->core->g_register;
	sensor->core_ops.s_register = ops->core->s_register;
#endif
	sensor->video_ops.s_stream = ops->video->s_stream;
	sensor->ops.core = &sensor->core_ops;
	sensor->ops.video = &sensor->video_ops;
	v4l2_i2c_subdev_init(sd, client, &sensor->ops);
	sd->entity.function = MEDIA_ENT_F_CAM_SENSOR;
}

/* the sensors pass the number they have read and check it themselves; chip is always NULL */
static inline int v4l2_chip_ident_i2c_client(struct i2c_client *client, struct v4l2_dbg_chip_ident *chip, u32 ident,
					     u32 revision)
{
	return 0;
}

/* /proc/jz/isp/cmd asks for the sensor as V4L2_CHIP_MATCH_SUBDEV, VIDIOC_DBG_G_REGISTER can also give a name or an address */
static inline int v4l2_chip_match_i2c_client(struct i2c_client *client, const struct v4l2_dbg_match *match)
{
	const char *name;
	size_t len;

	switch (match->type) {
	case V4L2_CHIP_MATCH_I2C_DRIVER:
		name = client->dev.driver ? client->dev.driver->name : NULL;
		len = name ? strlen(name) : 0;
		return len && !strncmp(name, match->name, len);
	case V4L2_CHIP_MATCH_I2C_ADDR:
		return client->addr == match->addr;
	case V4L2_CHIP_MATCH_SUBDEV:
		return 1;
	default:
		return 0;
	}
}

#define v4l2_subdev_core_ops	tx_isp_sensor_core_ops
#define v4l2_subdev_video_ops	tx_isp_sensor_video_ops
#define v4l2_subdev_ops		tx_isp_sensor_ops
#define v4l2_i2c_subdev_init	tx_isp_sensor_init

#endif
#endif /* __TX_ISP_SENSOR_OPS_H__ */
