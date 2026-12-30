/*
 * The T41 ISP core device.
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
#include <linux/workqueue.h>

#include "include/tx-isp-common.h"
#include "tx-isp-frame-channel.h"
#include "tx-isp-vic.h"

/* the output channels: the three scalers, and the infrared one's */
enum isp_video_channel_define {
	ISP_FR_VIDEO_CHANNEL,
	ISP_DS1_VIDEO_CHANNEL,
	ISP_DS2_VIDEO_CHANNEL,
	ISP_MAX_OUTPUT_VIDEOS,
};
#define ISP_CHANNEL(vinum, channel)	((vinum) * ISP_MAX_OUTPUT_VIDEOS + (channel))

/* a sensor register to be written after the frame's start */
enum tx_isp_i2c_index {
	TX_ISP_I2C_SET_AGAIN,
	TX_ISP_I2C_SET_AGAIN_SHORT,
	TX_ISP_I2C_SET_DGAIN,
	TX_ISP_I2C_SET_INTEGRATION,
	TX_ISP_I2C_SET_INTEGRATION_SHORT,
	TX_ISP_I2C_SET_VFLIP,
	TX_ISP_I2C_SET_EXPO,		/* gain and time in one */
	TX_ISP_I2C_SET_EXPO_SHORT,
	TX_ISP_I2C_SET_DGAIN_SHORT,	/* never passed on */
	TX_ISP_I2C_SET_FPS,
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
	unsigned int fmt_start;
	unsigned int fmt_end;		/* in isp_output_fmt[], the channels' format until one is set */
};

struct isp_core_output_channel {
	struct frame_image_format fmt;
	int index;
	int channel;			/* the scaler of the sensor's pipeline */
	int vinum;			/* the sensor */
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
	unsigned int reserved0[8];
	unsigned int lineoffset;
	unsigned char reserved1[3];
	unsigned char num_bufs;		/* that the application asked for */
	struct tx_isp_internal_input *input;	/* one of the core's inputs */
	struct tx_isp_internal_input_attr attr;
};

/* a sensor's tuning file, or "" */
struct isp_core_bin_path {
	unsigned int vinum;
	char path[128];
};

struct isp_core_tuning_driver;

struct tx_isp_core_device {
	/* the common parameters */
	struct tx_isp_subdev sd;
	spinlock_t slock;
	struct mutex mlock;
	int state[ISPCORENUM];
	int active_count;		/* sensors initialised, */
	int stop_count;			/* and stopped again */
	struct tx_isp_video_in vin[ISPCORENUM];
	void *pdata;

	/* the special parameters of a instance */
	struct isp_core_input_control contrl;
	struct isp_core_output_channel *chans;
	unsigned int num_chans;
	unsigned int chan_state;
	unsigned int frame_sequeue;

	unsigned int bypass;		/* 1: the pictures don't come from the ISP */

	/* frame state */
	unsigned int frame_state;	/* 0 : idle, 1 : processing */
	unsigned int vflip_state;	/* 0: disable, 1: enable */
	unsigned int vflip_change;
	unsigned int hflip_state;
	unsigned int hflip_change;
	unsigned int isp_daynight_switch[ISPCORENUM];
	unsigned int wdr_en[ISPCORENUM];
	/* i2c sync messages */
	struct tx_isp_i2c_msg i2c_msgs[ISPCORENUM][TX_ISP_I2C_SET_BUTTON];
	struct task_struct *process_thread;
	struct isp_core_tuning_driver *tuning;
	/* what a frame channel's events do: from the ISP's outputs, or from the VIC's DMA */
	struct tx_isp_internal_input inputs[TX_ISP_INTERNAL_CHANNEL_VIC_BUTT];
	unsigned char ir_channel;	/* the output channel with the infrared pixels */
	struct isp_core_bin_path bin_path[ISPCORENUM];
	unsigned char wdr_mode;		/* enum tx_sensor_data_type */
	bool raw_rw;			/* raw pictures are read or written, see ISP_CTRL_RAW_RW */
};

#define sd_to_tx_isp_core_device(x) (container_of((x), struct tx_isp_core_device, sd))

extern struct tx_isp_subdev *ispcore_sd;

/* pass the exposure on to the sensors with "expo_fs", queued at the frame's start */
extern struct work_struct main_fs_work;

extern int isp_ch0_pre_dequeue_time;	/* ms, 0: off */
/* the alignment of the frames' width and height in memory */
extern int isp_nv12_wbit;
extern int isp_nv12_hbit;

extern unsigned int isp_err3;		/* counted by the frame channels */
void dump_msca_regs(void);

extern struct platform_driver tx_isp_core_driver;

/* tiziano-sensor.c */
int sensor_early_init(struct tx_isp_core_device *core);
void sensor_early_exit(void);

#endif /* __TX_ISP_CORE_H__ */
