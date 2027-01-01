/*
 * T41 ISP driver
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

#define VIC_REG_STEP			0x10000	/* to the second VIC, which has no driver here */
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
#define VIC_INPUT_MUX			0x1c0
#define INPUT_MUX_MIPI			(1<<0)
#define INPUT_MUX_PARALLEL		(1<<4)
#define VIC_INPUT_MUX2			0x101c0	/* the other input of the core */
#define VIC_BT656_CTRL0			0x1d0
#define VIC_BT656_CTRL1			0x1d4

#define VIC_INT_STA			0x1e0
#define VIC_INT_STA2			0x1e4
#define VIC_INT_MASK			0x1e8
#define VIC_INT_MASK2			0x1ec
#define VIC_INT_CLR			0x1f0
#define VIC_INT_CLR2			0x1f4
#define VIC_INT_FRAME_DONE		(1<<0)
#define VIC_INT_FRAME_DONE_CH1		(1<<1)
#define VIC_INT_FRAME_DONE_CH2		(1<<2)
#define VIC_INT_FRAME_DONE_CH3		(1<<3)
#define VIC_INT_FRAME_START		(1<<4)
#define VIC_INT_ERR_SHIFT		9	/* this bit and all above are errors */
#define VIC_INT2_DMA_CH0		(1<<0)
#define VIC_INT2_DMA_CH1		(1<<1)
#define VIC_INT2_ARB_OVF		(1<<2)
#define VIC_INT2_CHID_OVF		(1<<3)

#define VIC_DMA_CTRL			0x300
#define VIC_DMA_EN			0x80000020
#define VIC_DMA_BUF_NUM(n)		((n) << 16)
#define VIC_DMA_BUF_NUM_MASK		(0xf << 16)
#define VIC_DMA_RESOLUTION		0x304
#define VIC_DMA_RESET			0x308
#define VIC_DMA_Y_STRID			0x310
#define VIC_DMA_UV_STRID		0x314
#define VIC_DMA_Y_BUF(n)		(0x318 + (n) * 4)
#define VIC_DMA_UV_BUF(n)		(0x32c + (n) * 4)
#define VIC_DMA_CH1_Y_BUF(n)		(0x340 + (n) * 4)
#define VIC_DMA_CH1_UV_BUF(n)		(0x354 + (n) * 4)
#define VIC_DMA_BUF_ADD			0x370
#define VIC_DMA_DONE_ADDR		0x380
#define VIC_DMA_CH1_DONE_ADDR		0x388
#define VIC_DMA_OUTPUT_MAX_WIDTH	3840

#define VIC_HOR_ERR_INFO		0x3a8

#define VIC_DMA_FMT_NV12		7
#define VIC_DMA_BANKS			5
#define VIC_DMA_MAX_NUM			8

/* the kinds of errors that are counted */
enum vic_err_index {
	VIC_ERR_HOR_CH0,
	VIC_ERR_VER_CH0,
	VIC_ERR_HVF,
	VIC_ERR_DVP_HCOMP,
	VIC_ERR_DMA_SYFIFO,
	VIC_ERR_CONTROL_LIMIT,
	VIC_ERR_IMAGE_SYFIFO,
	VIC_ERR_MIPI_FID_ASFIFO,
	VIC_ERR_MIPI_CH0_HCOMP,
	VIC_ERR_MIPI_CH0_VCOMP,
	VIC_ERR_DMA_CHID,
	VIC_ERR_FRAME_ASFIFO,
	VIC_ERR_OTHER,			/* of the channels after the first */
	VIC_ERR_NUM
};

/* TX_ISP_EVENT_DUAL_MODE: how several sensors share the ISP core */
struct tx_isp_dual_mode {
	int sensor_num;
	int mode;
	int reserved[4];
};

/* a frame buffer on its way through the VIC's DMA */
struct vic_pipo_buffer {
	struct list_head entry;
	unsigned int addr;
	unsigned int uv_addr;
	unsigned int bank_id;
	unsigned int reserved[2];
};

/* the frame channels of TX_ISP_EVENT_SET_INTERNAL_INPUT */
#define VIC_INPUT_ATTRS			3

/* sets of banks that the DMA has */
#define VIC_DMA_CHANS			2

/*
 * A frame channel that gets the sensor's frames as they are, without the ISP
 * core: TX_ISP_INTERNAL_CHANNEL_VIC_DMA0 and 1.
 */
struct vic_dma_chan {
	unsigned char vc_index;		/* the sensor's virtual channel */
	unsigned char index;		/* of the DMA channel */
	unsigned char pad_index;	/* of the frame channel */
	int pixelformat;
	struct tx_isp_subdev_pad *pad;	/* set with the format */
	unsigned char valid;		/* pad_index is set */
	unsigned char streamon;		/* start with the stream, not by the application */
	spinlock_t slock;
	struct list_head queue_head;	/* from the frame channel, no bank yet */
	struct list_head free_head;	/* idle banks */
	struct list_head busy_head;	/* banks the DMA has */
	int stream;
	int busy_count;
};

struct tx_isp_vic_device {
	struct tx_isp_subdev sd;
	struct tx_isp_video_in vin[VICNUM];
	int vin_valid[VICNUM];
	int bypass[VICNUM];
	int vinum[VICNUM];
	int reserved0[1];
	int state[VICNUM];
	unsigned int mux;			/* VIC_INPUT_MUX without the input's bit */
	void *pdata;
	spinlock_t slock;			/* the DMA registers that the channels share */
	struct mutex mlock;
	int irq_state;

	/* "snapraw" */
	unsigned int snap_paddr;
	void *snap_vaddr;
	struct completion snap_comp;
	struct mutex snap_mlock;

	/* interrupts seen */
	unsigned int frame_done;		/* of channel 0 to 3 */
	unsigned int frame_done_ch1;
	unsigned int frame_done_ch2;
	unsigned int frame_done_ch3;
	unsigned int dma_done[VIC_DMA_CHANS];
	int giving[VIC_DMA_CHANS];		/* interrupts that hand back buffers, with dma[].slock */
	unsigned int err_sum;

	struct vic_pipo_buffer dma_buf[VIC_DMA_CHANS][VIC_DMA_BANKS];
	struct vic_dma_chan dma[VIC_DMA_CHANS];
	struct tx_isp_internal_input input[VIC_DMA_CHANS];	/* how the core's channels reach dma[] */
};

void tx_vic_enable_irq(int vic);
void tx_vic_disable_irq(int vic);

extern int vic_mdma_bypass_onoff;	/* "snapraw" has the DMA */

/* set by the core's "wait for the VIC's frame done" */
extern struct vicdonecb_wait_attr globe_wait_attr;

extern struct platform_driver tx_isp_vic_driver;

#endif /* __TX_ISP_VIC_H__ */
