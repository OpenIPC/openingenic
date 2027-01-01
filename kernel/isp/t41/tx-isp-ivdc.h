/*
 * The T41's IVDC: it passes the picture from the ISP to the video encoder
 * through a buffer of some lines, without a frame in memory ("direct mode").
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TX_ISP_IVDC_H__
#define __TX_ISP_IVDC_H__

#include <linux/completion.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>

#include "include/tx-isp-common.h"

/* when channel 0's frame is reported in direct mode, ivdc_vb_type */
enum {
	IVDC_VB_FRAME_START,
	IVDC_VB_FRAME_DONE,
};

/* where the lines are that the picture passes through */
enum ivdc_direct_mode {
	IVDC_DIRECT_OFF,
	IVDC_DIRECT_RAM_YUV,		/* the first luma and chroma lines in the encoder's RAM */
	IVDC_DIRECT_RAM_Y,		/* only luma lines there */
	IVDC_DIRECT_RAM_UV,		/* only chroma lines there */
	IVDC_DIRECT_DDR,		/* all in memory */
};

struct tx_isp_ivdc_device {
	struct miscdevice misc;		/* first: file->private_data points to it */
	struct tx_isp_subdev sd;
	struct frame_image_format fmt;
	int state;
	unsigned int reserved;
	void *pdata;
	spinlock_t slock;
	struct mutex mlock;
	struct completion comp;		/* a frame copied to memory for "snapyuv" */
	unsigned int reserved1[4];

	/* the line buffer */
	void *vaddr;
	dma_addr_t paddr;
	unsigned int size;
	unsigned int reserved2;
};

extern int direct_mode;			/* 0 off, else what is in the encoder's RAM: enum ivdc_direct_mode */
extern int ivdc_mem_line;		/* lines of the buffer, 0: a quarter of the picture */
extern int ivdc_threshold_line;		/* 0: half of the picture */

extern struct tx_isp_ivdc_device *g_ivdc;
extern unsigned char ivdc_vb_type;
extern struct platform_driver tx_isp_ivdc_driver;
extern long vb_time;			/* us, measured by the core's "get_vb" */

#endif /* __TX_ISP_IVDC_H__ */
