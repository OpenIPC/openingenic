/*
 * The tuning interface of the T41 ISP core: the controls of its device node.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TX_ISP_CORE_TUNING_H__
#define __TX_ISP_CORE_TUNING_H__

#include <linux/fs.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/types.h>

#define TUNING_VIN_NUM		1	/* sensors */
#define TUNING_CHANNEL_NUM	3

struct tx_isp_subdev;

/* a sensor's values set last */
struct isp_core_tuning_controls {
	u32 reserved;
	u8 contrast;
	u8 saturation;
	u8 brightness;
	u8 sharpness;
	u8 hue;
	u32 fps;		/* numerator << 16 | denominator */
	u32 hvflip;		/* see isp_hvflip_set() */
	u32 day_night;		/* 0 day, 1 night */
};

enum isp_core_tuning_state {
	TUNING_SLAKED = 1,
	TUNING_ACTIVE,		/* the core works, the node may be opened */
	TUNING_OPENED,
};

struct isp_core_tuning_driver {
	struct tx_isp_subdev *parent;
	struct isp_core_tuning_controls ctrls[TUNING_VIN_NUM];
	spinlock_t slock;
	struct mutex mlock;
	enum isp_core_tuning_state state;
	struct file_operations *fops;
	int (*event)(struct isp_core_tuning_driver *tuning, unsigned int event, void *data);
};

struct isp_core_tuning_driver *isp_core_tuning_init(struct tx_isp_subdev *parent);
void isp_core_tuning_deinit(struct isp_core_tuning_driver *tuning);
void isp_core_tuning_clear(int vinum, struct isp_core_tuning_driver *tuning);
int isp_frame_done_wait(int vinum, int timeout, u64 *count);
void isp_frame_done_wakeup(void *arg);	/* struct tx_isp_initarg */

#endif /* __TX_ISP_CORE_TUNING_H__ */
