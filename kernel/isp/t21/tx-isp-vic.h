/*
 * T21 ISP driver
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TX_ISP_VIC_H__
#define __TX_ISP_VIC_H__

#include <linux/completion.h>
#include "include/tx-isp-common.h"

#define VIC_CONTROL			0x00
#define VIC_START			(1<<0)
#define REG_ENABLE			(1<<1)
#define VIC_RESET			(1<<2)
#define GLB_SAFE_RST			(1<<4)
#define VIC_RESOLUTION			0x04
#define VIC_FRM_ECC			0x08
#define VIC_INTF_TYPE			0x0c
#define INTF_TYPE_DVP			0x3

#define VIC_DB_CFG			0x10
#define DVP_RAW_ALIG			(1<<20)
#define DVP_RAW8			(0<<17)
#define DVP_RAW10			(1<<17)
#define DVP_RAW12			(2<<17)
#define DVP_RGB565_16BIT		(4<<17)
#define DVP_BRG565_16BIT		(5<<17)
#define DVP_YUV422_8BIT			(6<<17)
#define DVP_SONY_MODE			(2<<15)
#define HSYN_POLAR			(1<<1)
#define VSYN_POLAR			(1<<0)

#define VIC_INPUT_HSYNC_BLANKING	0x20
#define VIC_INPUT_VSYNC_BLANKING	0x3c
#define VIC_AB_VALUE			0x50
#define VIC_FIFO_LEVEL			0x54

#define VIC_INT_STA			0x100
#define VIC_INT_MASK			0x104
#define VIC_INT_CLR			0x108
#define VIC_INT_FRAME_DONE		(1<<0)
#define VIC_INT_ASYNC_VF		(1<<3)
#define VIC_INT_RESTART			(3<<4)	/* the VIC needs a restart */
#define VIC_INT_DMA_DONE		(1<<7)
#define VIC_INT_ERRORS			0x178

#define VIC_DMA_CTRL			0x200
#define VIC_DMA_EN			0x80000000
#define VIC_DMA_RESOLUTION		0x204
#define VIC_DMA_RESET			0x208
#define VIC_DMA_Y_STRID			0x214
#define VIC_DMA_Y_BUF			0x218
#define VIC_DMA_OUTPUT_MAX_WIDTH	2688

struct tx_isp_vic_device {
	struct tx_isp_subdev sd;
	struct tx_isp_video_in vin;
	int state;
	void *pdata;
	spinlock_t slock;
	struct mutex mlock;
	int irq_state;

	/* "snapraw" and "saveraw" */
	unsigned int snap_paddr;
	void *snap_vaddr;
	struct completion snap_comp;
	struct mutex snap_mlock;

	unsigned int vic_frd_c;
	unsigned int vic_restart_c;
};

#define tx_isp_vic_readl(port, reg)						\
	__raw_readl((volatile unsigned int *)((port)->sd.base + (reg)))
#define tx_isp_vic_writel(port, reg, value)					\
	__raw_writel((value), (volatile unsigned int *)((port)->sd.base + (reg)))

extern struct tx_isp_irq_device *test_addr;
extern unsigned int vic_frame_id;

/* channel 0's buffers, the frame channels': the number, and the first one's address */
extern unsigned int msca_ch_nrvbs;
extern unsigned int msca_ch_buf_addr;
extern bool msca_ch_buf_gone;
extern struct mutex msca_ch_mlock;

void dump_vic_reg(struct tx_isp_vic_device *vsd);
void check_vic_error(void);
void tx_vic_enable_irq(void);
void tx_vic_disable_irq(void);

#endif /* __TX_ISP_VIC_H__ */
