/*
 * T23 ISP driver
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TX_ISP_SENSOR_H__
#define __TX_ISP_SENSOR_H__
#include <tx-isp-common.h>
#include <linux/proc_fs.h>

struct tx_isp_vin_device {
	struct tx_isp_subdev sd;
	struct list_head sensors;
	struct tx_isp_sensor *active[SENSORNUM]; /* the sensor instances, by sensor_id */

	struct mutex mlock;
	/* state[0] is the pipeline's too; the others only tell whether the device is open */
	int state[SENSORNUM];
	unsigned int refcnt;
	/*struct tx_isp_subdev_platform_data *pdata;*/
};

#define sd_to_vin_device(sd) (container_of(sd, struct tx_isp_vin_device, sd))
#endif /* __TX_ISP_SENSOR_H__ */
