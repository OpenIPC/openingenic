/*
 * T40 ISP driver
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

/* the registers of one VIC; the three of them are VIC_REG_STEP apart */
#define VIC_REG_STEP			0x10000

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
#define VIC_BT656_CTRL0			0x1d0
#define VIC_BT656_CTRL1			0x1d4

#define VIC_INT_STA			0x1e0
#define VIC_INT_STA2			0x1e4
#define VIC_INT_MASK			0x1e8
#define VIC_INT_MASK2			0x1ec
#define VIC_INT_CLR			0x1f0
#define VIC_INT_CLR2			0x1f4
#define VIC_INT_FRAME_DONE		(1<<0)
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
#define VIC_DMA_CH1_BUF(n)		(0x340 + (n) * 4)
#define VIC_DMA_BUF_ADD			0x370
#define VIC_DMA_DONE_ADDR		0x380
#define VIC_DMA_OUTPUT_MAX_WIDTH	3840

#define VIC_FSYNC_EN			0x390
#define VIC_FSYNC_PERIOD		0x394
#define VIC_FSYNC_HIGH			0x398

#define VIC_DMA_BANKS			5
#define VIC_DMA_MAX_NUM			8

/* bits 9 to 31 of VIC_INT_STA, then the two DMA overflows of VIC_INT_STA2 */
#define VIC_ERR_INT			23
#define VIC_ERR_ARB_OVF			23
#define VIC_ERR_CHID_OVF		24
#define VIC_ERR_NUM			25

/* TX_ISP_EVENT_DUAL_MODE: how the sensors share the ISP core */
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

/* the raw pipe of one sensor */
struct vic_pipo {
	spinlock_t lock;
	struct list_head queue_head;	/* from the channel, no bank yet */
	struct list_head free_head;	/* idle banks */
	struct list_head busy_head;	/* banks the DMA has */
	int stream;
	unsigned int busy_count;
};

/*
 * Arrays of VICNUM: "by sensor" is by the vinum of the sensor, "by VIC" by the
 * number of the hardware unit, see tx_isp_vic_index_cal().
 */
struct tx_isp_vic_device {
	struct tx_isp_subdev sd;
	struct tx_isp_video_in vin[VICNUM];	/* by sensor */
	int vin_valid[VICNUM];			/* by sensor */
	int bypass[VICNUM];			/* by VIC: frames go to memory, not to the core */
	int vinum[VICNUM];			/* by VIC: whose frames it takes */
	int reserved0[3];
	int state[VICNUM];			/* by sensor */
	unsigned int mux[VICNUM];		/* by VIC: VIC_INPUT_MUX */
	void *pdata;
	spinlock_t slock;
	struct mutex mlock;
	int irq_state;

	/* "snapraw" and TISP_VIDIOC_GET_RAW */
	unsigned int snap_paddr;
	void *snap_vaddr;
	struct completion snap_comp;
	struct mutex snap_mlock;

	unsigned int vic_frd_c[VICNUM];		/* by VIC */
	int giving[VICNUM];			/* by sensor: interrupts that hand back buffers */
	unsigned int vic_mdma_c[VICNUM];	/* by VIC */
	struct tx_isp_dual_mode dual;

	struct priv_pipe *raw_pipe[VICNUM];	/* by sensor */
	struct vic_pipo_buffer pipo_buf[VICNUM][VIC_DMA_BANKS];
	struct vic_pipo pipo[VICNUM];
};

#define tx_isp_vic_readl(port, vic, reg)					\
	tx_isp_sd_readl(&(port)->sd, (vic) * VIC_REG_STEP + (reg))
#define tx_isp_vic_writel(port, vic, reg, value)				\
	tx_isp_sd_writel(&(port)->sd, (vic) * VIC_REG_STEP + (reg), value)

/* TX_ISP_EVENT_GET_RAW: one frame to the caller's memory */
struct vic_raw_request {
	unsigned int paddr;
	unsigned int reserved[2];
	unsigned int width;
	unsigned int height;
	unsigned char bits;		/* 8 or 16 a pixel */
	unsigned char reserved1;
	unsigned short vinum;
};

int ispvic_frame_channel_qbuf(void *handle, int vinum, void *buffer);
int ispvic_frame_channel_clearbuf(void *handle, int vinum, void *buffer);
int ispvic_frame_channel_s_stream(void *handle, int vinum, int enable);
int ispvic_frame_get_raw(struct tx_isp_vic_device *vsd, struct vic_raw_request *req);
int tx_isp_subdev_pipo(struct tx_isp_subdev *sd, void *arg);
void tx_vic_enable_irq(int vic);
void tx_vic_disable_irq(int vic);
void vic_mdma_enable(struct tx_isp_vic_device *vsd, int vinum, int fmt, bool dual,
		     unsigned int num, unsigned int addr);
void vic_mdma_sec_enable(struct tx_isp_vic_device *vsd, int fmt, bool dual,
			 unsigned int num, unsigned int addr);
void dump_vic_reg(struct tx_isp_vic_device *vsd);
void check_vic_error(void);

extern struct platform_driver tx_isp_vic_driver;

#endif /* __TX_ISP_VIC_H__ */
