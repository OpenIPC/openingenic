/*
 * The tuning interface of the T23 ISP core: the controls of its device node.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TX_ISP_CORE_TUNING_H__
#define __TX_ISP_CORE_TUNING_H__

#include <linux/fs.h>
#include <linux/types.h>

#include "tiziano-core.h"

struct tx_isp_subdev;

/* the values set last, for reading them back; both sensors share all but the last */
struct isp_core_tuning_controls {
	u32 brightness;
	u32 contrast;
	u32 saturation;
	u32 sharpness;
	u32 hflip;
	u32 vflip;
	u32 flicker;		/* 0 off, 1 50 Hz, 2 60 Hz */
	u32 fps;
	u32 day_night[TISP_SENSORS];	/* 0 day, 1 night */
};

enum isp_core_tuning_state {
	TUNING_SLAKED = 1,
	TUNING_ACTIVE,		/* the core works, the node may be opened */
	TUNING_OPENED,
};

struct isp_core_tuning_driver {
	struct tx_isp_subdev *parent;
	struct isp_core_tuning_controls ctrls;
	enum isp_core_tuning_state state;
	const struct file_operations *fops;
	int (*event)(struct isp_core_tuning_driver *tuning, unsigned int event, void *data);
};

struct isp_core_tuning_driver *isp_core_tuning_init(struct tx_isp_subdev *parent);
void isp_core_tuning_deinit(struct isp_core_tuning_driver *tuning);
void isp_frame_done_wakeup(void);

#endif /* __TX_ISP_CORE_TUNING_H__ */
