/*
 * T23 ISP driver
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TX_ISP_VIC_H__
#define __TX_ISP_VIC_H__

#include <linux/list.h>
#include <linux/completion.h>
#include "include/tx-isp-common.h"

#define VIC_CONTROL			0x00
#define VIC_START			(1<<0)
#define REG_ENABLE			(1<<1)
#define VIC_RESET			(1<<2)
#define GLB_SAFE_RST			(1<<4)
#define VIC_RESOLUTION			0x04
#define VIC_INTF_TYPE			0x0c
#define INTF_TYPE_BT656			0x0
#define INTF_TYPE_BT601			0x1
#define INTF_TYPE_MIPI			0x2
#define INTF_TYPE_DVP			0x3
#define INTF_TYPE_BT1120		0x4

#define VIC_DB_CFG			0x10
#define DVP_HCOMP_EN			31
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
#define DB_CFG_MIPI_SONY		0x20000
#define DB_CFG_BT656			0x800c0000
#define DB_CFG_BT1120			0x800c0000
#define DB_CFG_BT601_8BIT		0x800c8000
#define DB_CFG_BT601_16BIT		0x88060820

#define VIC_IDI_TYPE			0x14
#define VIC_INPUT_HSYNC_BLANKING	0x18
#define VIC_BT601_TIMING0		0x1c
#define VIC_BT601_TIMING1		0x30
#define VIC_BT601_TIMING2		0x34
#define VIC_BT601_TIMING3		0x38
#define VIC_INPUT_VSYNC_BLANKING	0x3c

#define MIPI_ALL_WIDTH_4BYTE		0x100
#define MIPI_VCROP_DEL01		0x104
#define MIPI_VCROP_DEL23		0x108
#define MIPI_SENSOR_CTRL		0x10c
#define MIPI_HCROP_CH0			0x110
#define MIPI_HCROP_CH1			0x114
#define MIPI_HCROP_CH2			0x118
#define MIPI_HCROP_CH3			0x11c

#define VIC_FRAME_MODE			0x1a0
#define VIC_FIFO_LEVEL			0x1a4
#define VIC_WDR_CTRL0			0x1a8
#define VIC_WDR_CTRL1			0x1ac
#define VIC_WDR_CTRL2			0x1b0
#define VIC_WDR_CTRL3			0x1b4
#define VIC_REG_DUMP_END		0x1b4
#define VIC_BT656_CTRL0			0x1d0
#define VIC_BT656_CTRL1			0x1d4

/* switches the MIPI lanes from one sensor to the other, by pin PA07 */
#define VIC_SWITCH_CTRL			0x200
#define VIC_SWITCH_CTRL_ON		0x80010001
#define VIC_SWITCH_DELAY		0x208	/* in cycles of the ISP clock */
#define VIC_SWITCH_PIN			(1<<7)
#define VIC_SENSOR_SWITCH		0x08
#define VIC_SENSOR_SWITCH_ON		0x4

/* two interrupt banks: errors and frame done, then the DMA */
#define VIC_INT_STA			0x1e0
#define VIC_INT_STA2			0x1e4
#define VIC_INT_MASK			0x1e8
#define VIC_INT_MASK2			0x1ec
#define VIC_INT_CLR			0x1f0
#define VIC_INT_CLR2			0x1f4
#define VIC_INT_FRAME_DONE		(1<<0)
#define VIC_INT_HOR_ERR_CH0		(1<<10)
/* asfifo overflow, or a wrong line or frame size: the VIC needs a restart */
#define VIC_INT_RESTART			0xde00
#define VIC_INT2_DMA_CH0		(1<<0)
#define VIC_INT2_DMA_CH1		(1<<1)
#define VIC_INT2_ARB_OVF		(1<<2)
#define VIC_INT2_CHID_OVF		(1<<3)

#define VIC_DMA_CTRL			0x300
#define VIC_DMA_EN			0x80000020
#define VIC_DMA_BUF_NUM(n)		(((n) & 0xf) << 16)
#define VIC_DMA_BUF_NUM_MASK		(0xf << 16)
#define VIC_DMA_RESOLUTION		0x304
#define VIC_DMA_RESET			0x308
#define VIC_DMA_Y_STRID			0x310
#define VIC_DMA_UV_STRID		0x314
#define VIC_DMA_Y_BUF(n)		(0x318 + (n) * 4)
#define VIC_DMA_NV12_UV_BUF(n)		(0x32c + (n) * 4)
#define VIC_DMA_UV_BUF(n)		(0x340 + (n) * 4)
#define VIC_DMA_DONE_ADDR		0x380
#define VIC_DMA_OUTPUT_MAX_WIDTH	2688

#define VIC_DMA_BANKS			5
#define VIC_DMA_MAX_NUM			8

/* ISP core registers that "saveraw" borrows */
#define ISP_TOP_CTRL			0x7804
#define ISP_MDNS_CTRL0			0x7810
#define ISP_MDNS_CTRL1			0x7814
#define ISP_MDNS_BUF_ADDR		0x7820

#define VIC_ERR_NUM			13

/* a frame buffer on its way through the VIC's DMA */
struct vic_pipo_buffer {
	struct list_head entry;
	unsigned int addr;
	unsigned int reserved0;
	unsigned int bank_id;
	unsigned int reserved1[2];
};

/*
 * What a frame channel passes in TX_ISP_EVENT_FRAME_CHAN_CREATE_PRIVATE_PIPO:
 * it fills in the callback, the VIC fills in the rest.
 */
struct vic_raw_pipe {
	int (*qbuf)(struct tx_isp_subdev *sd, struct vic_pipo_buffer *buf);
	int (*dqbuf)(void *priv, struct vic_pipo_buffer *buf);
	int (*clearbuf)(struct tx_isp_subdev *sd);
	int (*s_stream)(struct tx_isp_subdev *sd, int enable);
	struct tx_isp_subdev *sd;
	void *priv;
};

extern int isp_memopt;		/* the firmware's, a module parameter */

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
	unsigned int snap_step;		/* from one frame to the next */
	unsigned int snap_bank[2];	/* the bank the DMA writes, by channel */
	unsigned int snap_left[2];	/* frames to go, by channel */
	unsigned int snap_stop;		/* vic_frd_c when a capture was stopped */

	unsigned int vic_frd_c;
	unsigned int vic_err[VIC_ERR_NUM];
	bool started;

	/* the raw pipe */
	struct vic_raw_pipe *raw_pipe;
	struct vic_pipo_buffer pipo_buf[VIC_DMA_BANKS];
	spinlock_t buf_lock;
	struct list_head queue_head;	/* from the channel, no bank yet */
	struct list_head free_head;	/* idle banks */
	struct list_head busy_head;	/* banks the DMA has */
	int pipo_stream;
	int pipo;
	unsigned int busy_count;

	struct isp_set_gpio_attr gpio;
	int gpio_switch_state;
};

#define tx_isp_vic_readl(port, reg)						\
	__raw_readl((volatile unsigned int *)((port)->sd.base + (reg)))
#define tx_isp_vic_writel(port, reg, value)					\
	__raw_writel((value), (volatile unsigned int *)((port)->sd.base + (reg)))

#endif /* __TX_ISP_VIC_H__ */
