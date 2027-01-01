/*
 * The T23's IVDC: it passes the picture from the ISP to the video encoder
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

struct tx_isp_ivdc_device {
	struct miscdevice misc;		/* first: file->private_data points to it */
	struct tx_isp_subdev sd;
	struct frame_image_format fmt;
	int state;
	void *pdata;
	spinlock_t slock;
	struct mutex mlock;
	struct completion comp;		/* a frame copied to memory for "snapyuv" */
	unsigned int reserved;

	/* the line buffer */
	void *vaddr;
	dma_addr_t paddr;
	unsigned int size;
	unsigned int reserved1;
};

extern int direct_mode;			/* 0 off, 1 the first sensor's channel 0, 2 both sensors' */
extern int ivdc_mem_line;		/* lines of the buffer, 0: half of the picture */
extern int ivdc_threshold_line;		/* 0: half of the picture */

extern struct tx_isp_ivdc_device *g_ivdc;
extern unsigned char ivdc_vb_type;
extern unsigned int ivdc_overflow_cnt;
extern long vb_time;			/* us, measured by the core's "get_vb" */

int dump_ivdc_regs(int offset);

#endif /* __TX_ISP_IVDC_H__ */
