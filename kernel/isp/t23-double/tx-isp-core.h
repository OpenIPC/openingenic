/*
 * The T23 ISP core device: one core that takes the pictures of two sensors in
 * turn.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TX_ISP_CORE_H__
#define __TX_ISP_CORE_H__

#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>

#include "include/tx-isp-common.h"
#include "tiziano-core.h"
#include "tx-isp-frame-channel.h"
#include "tx-isp-vic.h"

#define TISP_DEV	0	/* what the firmware has once for both sensors goes by the first */

/* queued for channel 0 in direct mode */
#define ISP_DIRECT_Y_ADDR	0x80000000
#define ISP_DIRECT_UV_ADDR	0x81000000

/* the channels of a sensor; the core's outputs are the first sensor's three, then the second's */
enum isp_video_channel_define {
	ISP_FR_VIDEO_CHANNEL,
	ISP_DS1_VIDEO_CHANNEL,
	ISP_DS2_VIDEO_CHANNEL,
	ISP_MAX_OUTPUT_VIDEOS,
};

#define ISP_CHAN(vi, ch)	((vi) * ISP_MAX_OUTPUT_VIDEOS + (ch))

/* a sensor register to be written after the frame's start */
enum tx_isp_i2c_index {
	TX_ISP_I2C_SET_AGAIN,
	TX_ISP_I2C_SET_AGAIN_SHORT,
	TX_ISP_I2C_SET_DGAIN,
	TX_ISP_I2C_SET_INTEGRATION,
	TX_ISP_I2C_SET_INTEGRATION_SHORT,
	TX_ISP_I2C_SET_VFLIP,
	TX_ISP_I2C_SET_EXPO,		/* gain and time in one */
	TX_ISP_I2C_SET_BUTTON,
};

struct tx_isp_i2c_msg {
	unsigned int flag;
	unsigned int value;
};

struct isp_core_input_control {
	unsigned int infmt;
	unsigned short inwidth;
	unsigned short inheight;
	unsigned int pattern;
	unsigned int fmt_start;		/* range of isp_output_fmt[] for this input */
	unsigned int fmt_end;
};

struct isp_core_output_channel {
	struct frame_image_format fmt;
	int index;
	int state;
	struct tx_isp_subdev_pad *pad;
	void *priv;

	unsigned int max_width;
	unsigned int max_height;
	unsigned int min_width;
	unsigned int min_height;
	bool has_crop;
	bool has_scaler;
	struct list_head fifo;
	spinlock_t slock;
	unsigned int reserved[8];
	unsigned int lineoffset;
	unsigned char reserved1[3];
	unsigned char num_buffers;

	/*
	 * The hardware has one queue per channel for both sensors.  So a buffer
	 * waits in "queue" and goes there just before its sensor's turn; "busy"
	 * are those it has.  The nodes are copies: struct frame_channel_buffer's
	 * own list belongs to the frame channels.
	 */
	struct list_head queue;
	struct list_head busy;
	struct list_head free;
	struct frame_channel_buffer *bufs;
};

struct isp_core_tuning_driver;

struct tx_isp_core_device {
	/* the common parameters */
	struct tx_isp_subdev sd;
	spinlock_t slock;
	struct mutex mlock;
	int state;
	struct tx_isp_video_in vin[SENSORNUM];	/* by the sensors' ids */
	void *pdata;

	/* the special parameters of a instance */
	struct isp_core_input_control contrl;
	struct isp_core_output_channel *chans;
	unsigned int num_chans;
	unsigned int chan_state;
	int bypass;
	unsigned int frame_sequeue;

	/* frame state */
	unsigned int frame_state;	/* 0 : idle, 1 : processing */
	unsigned int vflip_state;	/* 0: disable, 1: enable */
	unsigned int vflip_change;
	unsigned int hflip_state;
	unsigned int hflip_change;
	unsigned int isp_daynight_switch[TISP_SENSORS];
	unsigned int wdr_en;
	/* i2c sync messages */
	struct tx_isp_i2c_msg i2c_msgs[SENSORNUM][TX_ISP_I2C_SET_BUTTON];
	struct task_struct *process_thread;
	struct isp_core_tuning_driver *tuning;
	struct vic_raw_pipe raw_pipe;	/* with "bypass" set: the VIC does channel 0's work */
	char bin_path[64];		/* of the sensor's tuning file, or "" */
};

#define sd_to_tx_isp_core_device(x) (container_of((x), struct tx_isp_core_device, sd))

extern struct tx_isp_subdev *ispcore_sd;
extern unsigned char vi_num;		/* the sensor whose picture is processed */

int sensor_early_init(struct tx_isp_core_device *core);
void sensor_early_exit(void);

#endif /* __TX_ISP_CORE_H__ */
