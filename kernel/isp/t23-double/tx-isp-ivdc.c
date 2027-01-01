/*
 * The T23's IVDC: it passes the picture from the ISP to the video encoder
 * through a buffer of some lines, without a frame in memory ("direct mode").
 * As a subdevice it sits between the channel 0 of each sensor in the core and
 * the frame source, and passes their events on: pad 0 is the first sensor's,
 * pad 1 the second's.  Both use the same lines; what belongs to them is done
 * for pad 0.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>

#include <txx-funcs.h>
#include "include/tx-isp-common.h"
#include "include/tx-isp-debug.h"
#include "tx-isp-core.h"
#include "tx-isp-ivdc.h"
#include "tiziano-core.h"

/* registers */
#define IVDC_RESET		0x00
#define IVDC_ISP_CTRL		0x04
#define IVDC_VPU_CTRL		0x08
#define IVDC_ISP_SIZE		0x10
#define IVDC_ISP_ALN		0x14
#define IVDC_VPU0_SIZE		0x18
#define IVDC_VPU1_SIZE		0x1c
#define IVDC_STRIDE		0x20
#define IVDC_VPU_FRAME_ID	0x24
#define IVDC_RAM_MAX_LINE	0x28
#define IVDC_RAM_BASE_ADDR	0x2c
#define IVDC_DDR_MAX_LINE	0x30
#define IVDC_DDR_Y_BASE_ADDR	0x34
#define IVDC_DDR_UV_BASE_ADDR	0x38
#define IVDC_FIFO_BASE_ADDR	0x3c
#define IVDC_INTC_ENABLE	0x40
#define IVDC_INTC_STATE		0x44
#define IVDC_DDR_HALF_FULL_THRD	0x48
#define IVDC_ISP_HALF_DONE_THRD	0x4c
#define IVDC_VPU_HALF_DONE_THRD	0x50
#define IVDC_INTC_CLEAR		0x54
#define IVDC_TOP_INFO1		0x5c
#define IVDC_TOP_INFO		0x60
#define IVDC_ISP_INFO		0x64
#define IVDC_VPU_INFO0		0x68
#define IVDC_VPU_INFO1		0x6c
#define IVDC_VPU0_START		0x70
#define IVDC_VPU0_CLR_FIFO	0x74
#define IVDC_VPU0_RUN_FIFO	0x78
#define IVDC_VPU0_FIFO_STATE	0x80
#define IVDC_FIFO_CTRL		0x84
#define IVDC_VPU1_START		0x88
#define IVDC_VPU1_CLR_FIFO	0x8c
#define IVDC_VPU1_RUN_FIFO	0x90
#define IVDC_VPU1_FIFO_STATE	0x98
#define IVDC_FIFO_THRD		0x9c
#define IVDC_ISP_STOP_THRD	0xa4
#define IVDC_ISP_DISCARD_THRD	0xa8
#define IVDC_IDMA_ENABLE	0xb0
#define IVDC_IDMA_Y_ADDR	0xb4
#define IVDC_IDMA_UV_ADDR	0xb8
#define IVDC_IDMA_STRIDE	0xbc
#define IVDC_VPU0_END_CFG0	0xc0
#define IVDC_VPU1_END_CFG0	0xc4
#define IVDC_VPU0_END_CFG1	0xc8
#define IVDC_VPU1_END_CFG1	0xcc
#define IVDC_TIMEOUT_ENABLE	0xd0
#define IVDC_TIMEOUT_WAIT_THRD	0xd4
#define IVDC_MAX_DDR_LINE	0xec	/* 30:16 chroma, 14:0 luma */
#define IVDC_PICTURE_SIZE	0x1c0

#define IVDC_FRAME_ID_JPEG	0x388
#define IVDC_FRAME_ID_H26X	0x3288
#define IVDC_FRAME_ID_MASK	0x700

#define IVDC_INT_ALL		0x244fc0ff

/* the output's registers of the ISP core */
#define ISP_BUS_CTRL		0x001c		/* 31:29 the direct output */
#define ISP_BUS_DIRECT		0xa0000000
#define ISP_IVDC_ENABLE		0xd060
#define ISP_IVDC_VB_CNT		0xd068		/* clocks from the frame's end to the report */
#define ISP_CH0_Y_STRIDE	0xd140
#define ISP_CH0_UV_STRIDE	0xd160
#define ISP_DIRECT_STRIDE	4096

/* for the copy to memory: the clock and enable bit of the block that makes it */
#define CPM_CLKGR1		((void __iomem *)CKSEG1ADDR(0x10000028))
#define CPM_CLKGR1_IDMA		(1 << 14)
#define IDMA_CTRL		((void __iomem *)CKSEG1ADDR(0x132b0004))
#define IDMA_ENABLE		(1 << 0)

#define IVDC_RAM_SIZE		0x48000		/* in the encoder, for wide pictures */
#define IVDC_RAM_MIN_WIDTH	3072		/* wider: with the RAM */
#define IVDC_DDR_LINES		3840		/* the most lines in memory */
#define IVDC_CMD_VB_CNT_MIN	1000

struct tx_isp_ivdc_device *g_ivdc;
unsigned char ivdc_vb_type = IVDC_VB_FRAME_START;
long vb_time;
unsigned int ivdc_overflow_cnt;	/* pictures that lost lines */

static unsigned int ivdc_mem_paddr;	/* a line buffer of the application's, 0: ours */
static unsigned int ivdc_fmt_cnt;

/* interrupts seen, by their bits in the status */
enum {
	INT_FIFO_C_OVERFLOW,
	INT_FIFO_Y_OVERFLOW,
	INT_DDR_C_OVERFLOW,
	INT_DDR_Y_OVERFLOW,
	INT_ISP_FRM_DONE,
	INT_ISP_FRM_START,
	INT_VPU0_END,
	INT_VPU0_HALF_END,
	INT_VPU1_END,
	INT_VPU1_HALF_END,
	INT_VPU_ERR,
	INT_ISP_RST,
	INT_ISP_FRM_ERR,
	INT_VPU_STOP_OVER,
	INT_VPU_DISCARD_OVER,
	INT_DMA_DONE,
	INT_NUM
};

static const unsigned int ivdc_int_bit[INT_NUM] = {
	[INT_FIFO_C_OVERFLOW]	= 1 << 3,
	[INT_FIFO_Y_OVERFLOW]	= 1 << 2,
	[INT_DDR_C_OVERFLOW]	= 1 << 1,
	[INT_DDR_Y_OVERFLOW]	= 1 << 0,
	[INT_ISP_FRM_DONE]	= 1 << 16,
	[INT_ISP_FRM_START]	= 1 << 17,
	[INT_VPU0_END]		= 1 << 18,
	[INT_VPU0_HALF_END]	= 1 << 14,
	[INT_VPU1_END]		= 1 << 19,
	[INT_VPU1_HALF_END]	= 1 << 15,
	[INT_VPU_ERR]		= 1 << 26,
	[INT_ISP_RST]		= 1 << 7,
	[INT_ISP_FRM_ERR]	= 1 << 6,
	[INT_VPU_STOP_OVER]	= 1 << 5,
	[INT_VPU_DISCARD_OVER]	= 1 << 4,
	[INT_DMA_DONE]		= 1 << 22,
};
#define IVDC_INT_OVERFLOW	0xf	/* the first four */

static unsigned int ivdc_int_count[INT_NUM];

/* registers */

int dump_ivdc_regs(int offset)
{
	static const struct {
		unsigned int reg;
		const char *name;
	} regs[] = {
		{ IVDC_RESET, "RESET" },
		{ IVDC_ISP_CTRL, "ISP_CTRL" },
		{ IVDC_VPU_CTRL, "VPU_CTRL" },
		{ IVDC_ISP_SIZE, "ISP_SIZE" },
		{ IVDC_ISP_ALN, "ISP_ALN" },
		{ IVDC_VPU0_SIZE, "VPU0_SIZE" },
		{ IVDC_VPU1_SIZE, "VPU1_SIZE" },
		{ IVDC_STRIDE, "STRIDE" },
		{ IVDC_VPU_FRAME_ID, "VPU_FRAME_ID" },
		{ IVDC_RAM_MAX_LINE, "RAM_MAX_LINE" },
		{ IVDC_RAM_BASE_ADDR, "RAM_BASE_ADDR" },
		{ IVDC_DDR_MAX_LINE, "DDR_MAX_LINE" },
		{ IVDC_DDR_Y_BASE_ADDR, "DDR_Y_BASE_ADDR" },
		{ IVDC_DDR_UV_BASE_ADDR, "DDR_UV_BASE_ADDR" },
		{ IVDC_FIFO_BASE_ADDR, "FIFO_BASE_ADDR" },
		{ IVDC_INTC_ENABLE, "INTC_ENABLE" },
		{ IVDC_INTC_STATE, "INTC_STATE" },
		{ IVDC_DDR_HALF_FULL_THRD, "DDR_HALF_FULL_THRD" },
		{ IVDC_ISP_HALF_DONE_THRD, "ISP_HALF_DONE_THRD" },
		{ IVDC_VPU_HALF_DONE_THRD, "VPU_HALF_DONE_THRD" },
		{ IVDC_TOP_INFO1, "TOP_INFO1" },
		{ IVDC_TOP_INFO, "TOP_INFO" },
		{ IVDC_ISP_INFO, "ISP_INFO" },
		{ IVDC_VPU_INFO0, "VPU_INFO0" },
		{ IVDC_VPU_INFO1, "VPU_INFO1" },
		{ IVDC_VPU0_START, "VPU0_START" },
		{ IVDC_VPU0_CLR_FIFO, "VPU0_CLR_FIFO" },
		{ IVDC_VPU0_RUN_FIFO, "VPU0_RUN_FIFO" },
		{ IVDC_VPU0_FIFO_STATE, "VPU0_FIFO_STATE" },
		{ IVDC_VPU1_START, "VPU1_START" },
		{ IVDC_VPU1_CLR_FIFO, "VPU1_CLR_FIFO" },
		{ IVDC_VPU1_RUN_FIFO, "VPU1_RUN_FIFO" },
		{ IVDC_VPU1_FIFO_STATE, "VPU1_FIFO_STATE" },
		{ IVDC_ISP_STOP_THRD, "ISP_STOP_THRD" },
		{ IVDC_ISP_DISCARD_THRD, "ISP_DISCARD_THRD" },
		{ IVDC_IDMA_ENABLE, "IDMA_ENABLE" },
		{ IVDC_IDMA_Y_ADDR, "IDMA_Y_ADDR" },
		{ IVDC_IDMA_UV_ADDR, "IDMA_UV_ADDR" },
		{ IVDC_IDMA_STRIDE, "IDMA_STRIDE" },
		{ IVDC_VPU0_END_CFG0, "VPU0_END_CFG0" },
		{ IVDC_VPU1_END_CFG0, "VPU1_END_CFG0" },
		{ IVDC_VPU0_END_CFG1, "VPU0_END_CFG1" },
		{ IVDC_VPU1_END_CFG1, "VPU1_END_CFG1" },
		{ IVDC_TIMEOUT_ENABLE, "TIMEOUT_ENABLE" },
		{ IVDC_TIMEOUT_WAIT_THRD, "TIMEOUT_WAIT_THRD" },
	};
	int i;

	ISP_WARNING("ivdc reg base addr = 0x%08x, irq num = 13, offset = %08x\n", IVDC_IOBASE, offset);
	for (i = 0; i < ARRAY_SIZE(regs); i++)
		ISP_WARNING("------ (0x%02x)IVDC_%-18s = 0x%08x\n", regs[i].reg, regs[i].name,
			    tx_isp_sd_readl(&g_ivdc->sd, offset + regs[i].reg));
	return 0;
}

static void ivdc_enable_irq(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned long flags = 0;

	private_spin_lock_irqsave(&ivdc->slock, flags);
	if (sd->irqdev.enable_irq) {
		sd->irqdev.enable_irq(&sd->irqdev);
		tx_isp_sd_writel(sd, IVDC_INTC_ENABLE, IVDC_INT_ALL);
	}
	private_spin_unlock_irqrestore(&ivdc->slock, flags);
}

static void ivdc_disable_irq(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned long flags = 0;

	private_spin_lock_irqsave(&ivdc->slock, flags);
	if (sd->irqdev.disable_irq)
		sd->irqdev.disable_irq(&sd->irqdev);
	private_spin_unlock_irqrestore(&ivdc->slock, flags);
	synchronize_irq(sd->irqdev.irq);	/* the thread may still run; was waited for under the lock */
}

static irqreturn_t ivdc_core_interrupt_service_routine(struct tx_isp_subdev *sd, u32 status, bool *handled)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	int i;

	status = tx_isp_sd_readl(sd, IVDC_INTC_STATE);
	tx_isp_sd_writel(sd, IVDC_INTC_CLEAR, status);
	if (status & IVDC_INT_OVERFLOW) {
		ivdc_overflow_cnt++;
		tx_isp_sd_writel(sd, IVDC_RAM_BASE_ADDR, ivdc_overflow_cnt);	/* for the encoder */
	}
	if (status & ivdc_int_bit[INT_ISP_FRM_START]) {
		/* the addresses only stand for the picture */
		struct frame_channel_buffer buf = { .addr = ISP_DIRECT_Y_ADDR, .priv = ISP_DIRECT_UV_ADDR };

		if (vi_num < sd->num_outpads)
			tx_isp_send_event_to_remote(&sd->outpads[vi_num],
						    TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, &buf);
	}
	for (i = 0; i < INT_NUM; i++)
		if (status & ivdc_int_bit[i])
			ivdc_int_count[i]++;
	if (status & ivdc_int_bit[INT_DMA_DONE]) {
		private_complete(&ivdc->comp);
		ISP_WARNING("### IVDC ISP Dma Frame Done! ###\n");
	}
	return IRQ_HANDLED;
}

/* the events between the core (at our input) and the frame source (at our output) */

static int ivdc_no_ops_ok(int ret)
{
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static void ivdc_set_size(struct tx_isp_subdev *sd, unsigned int width, unsigned int height)
{
	unsigned int stride = ALIGN(width, 256);

	tx_isp_sd_writel(sd, IVDC_ISP_SIZE, (height & 0xfff) << 16 | (width & 0xfff));
	tx_isp_sd_writel(sd, IVDC_ISP_ALN, (height / 2 & 0xfff) << 16 | (ALIGN(width, 8) & 0xfff));
	tx_isp_sd_writel(sd, IVDC_VPU0_SIZE,
			 (ALIGN(height, 8) & 0xfff) << 16 | (ALIGN(width, 16) & 0xfff));
	tx_isp_sd_writel(sd, IVDC_VPU1_SIZE, (height & 0xfff) << 16 | (ALIGN(width, 32) & 0xfff));
	tx_isp_sd_writel(sd, IVDC_STRIDE, (stride / 256) << 16 | stride);
}

static int ivdc_frame_channel_set_fmt(struct tx_isp_subdev *sd, int index, struct frame_image_format *fmt)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned int width = fmt->pix.width;
	unsigned int height = fmt->pix.height;

	memcpy(&ivdc->fmt, fmt, sizeof(*fmt));
	ISP_INFO("width = %d, height = %d\n", width, height);
	ivdc_set_size(sd, width, height);

	/* JPEG until the encoder says something else */
	if (!(tx_isp_sd_readl(sd, IVDC_VPU_FRAME_ID) & IVDC_FRAME_ID_MASK))
		tx_isp_sd_writel(sd, IVDC_VPU_FRAME_ID, IVDC_FRAME_ID_JPEG);
	tx_isp_sd_writel(sd, IVDC_TOP_INFO, 0x702);
	tx_isp_sd_writel(sd, IVDC_ISP_INFO, 0x3);
	tx_isp_sd_writel(sd, IVDC_FIFO_CTRL, 0x1);
	tx_isp_sd_writel(sd, IVDC_VPU_INFO0, 0);
	tx_isp_sd_writel(sd, IVDC_VPU_INFO1, 0x3000001);

	if (!ivdc_threshold_line)
		ivdc_threshold_line = height / 2;
	tx_isp_sd_writel(sd, IVDC_ISP_STOP_THRD, ivdc_threshold_line);
	tx_isp_sd_writel(sd, IVDC_ISP_DISCARD_THRD, height - ivdc_threshold_line);
	tx_isp_sd_readl(sd, IVDC_VPU0_END_CFG0);
	tx_isp_sd_writel(sd, IVDC_FIFO_BASE_ADDR, 0x10000000);
	tx_isp_sd_writel(sd, IVDC_DDR_HALF_FULL_THRD, 32);
	tx_isp_sd_writel(sd, IVDC_ISP_HALF_DONE_THRD, 32);
	tx_isp_sd_writel(sd, IVDC_VPU_HALF_DONE_THRD, 32);
	tx_isp_sd_writel(sd, IVDC_PICTURE_SIZE, height << 16 | width);
	tx_isp_sd_writel(sd, IVDC_FIFO_THRD, 128);

	system_reg_write(ISP_CH0_Y_STRIDE, ISP_DIRECT_STRIDE);
	system_reg_write(ISP_CH0_UV_STRIDE, ISP_DIRECT_STRIDE);
	return tx_isp_send_event_to_remote(&sd->inpads[index], TX_ISP_EVENT_FRAME_CHAN_SET_FMT, fmt);
}

static int ivdc_frame_channel_streamon(struct tx_isp_subdev *sd, int index)
{
	if (index == 0)
		ivdc_enable_irq(sd);
	tx_isp_sd_writel(sd, IVDC_ISP_CTRL, 0x2);
	tx_isp_sd_writel(sd, IVDC_VPU_CTRL, 0xc);
	return ivdc_no_ops_ok(tx_isp_send_event_to_remote(&sd->inpads[index],
							  TX_ISP_EVENT_FRAME_CHAN_STREAM_ON, NULL));
}

static int ivdc_frame_channel_streamoff(struct tx_isp_subdev *sd, int index)
{
	if (index == 0)
		ivdc_disable_irq(sd);
	return ivdc_no_ops_ok(tx_isp_send_event_to_remote(&sd->inpads[index],
							  TX_ISP_EVENT_FRAME_CHAN_STREAM_OFF, NULL));
}

/* the line buffer: luma, and from its end on chroma */
static int ivdc_alloc_lines(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned int width = ivdc->fmt.pix.width;
	unsigned int height = ivdc->fmt.pix.height;
	unsigned int stride = ALIGN(width, 256);
	unsigned int uv_lines, y_lines;

	if (!ivdc_mem_line) {
		ivdc_mem_line = height / 2;
		ivdc->size = height * 3 * stride / 4;
	} else {
		ivdc->size = ivdc_mem_line * 3 * stride / 2;
	}
	if (ivdc_mem_paddr) {
		ivdc->paddr = ivdc_mem_paddr;
		ivdc->vaddr = (void *)CKSEG0ADDR(ivdc_mem_paddr);
	} else {
		ivdc->vaddr = dma_alloc_coherent(sd->module.dev, ivdc->size, &ivdc->paddr, GFP_KERNEL);
	}
	if (!ivdc->vaddr) {
		ISP_ERROR("dma alloc frame buffer Failed\n");
		return -ENOMEM;
	}
	ISP_INFO("ivdc_paddr = 0x%08x\n", ivdc->paddr);

	if (width > IVDC_RAM_MIN_WIDTH) {
		direct_mode = 2;
		tx_isp_sd_writel(sd, IVDC_RAM_MAX_LINE, IVDC_RAM_SIZE / stride);
	} else if (direct_mode != 1 && direct_mode != 2) {
		ISP_ERROR("[%s %d] Error!!! direct_mode = %d is invalid\n", __func__, __LINE__, direct_mode);
		return -EINVAL;
	} else {
		tx_isp_sd_writel(sd, IVDC_RAM_MAX_LINE, 0);
	}
	tx_isp_sd_writel(sd, IVDC_RAM_BASE_ADDR, 0);

	y_lines = min_t(unsigned int, ivdc_mem_line, IVDC_DDR_LINES);
	uv_lines = min_t(unsigned int, ivdc_mem_line / 2, IVDC_DDR_LINES);
	tx_isp_sd_writel(sd, IVDC_DDR_MAX_LINE, uv_lines << 16 | y_lines);
	tx_isp_sd_writel(sd, IVDC_DDR_Y_BASE_ADDR, ivdc->paddr);
	tx_isp_sd_writel(sd, IVDC_DDR_UV_BASE_ADDR, ivdc->paddr + stride * y_lines);
	return 0;
}

static int ivdc_frame_channel_reqbufs(struct tx_isp_subdev *sd, int index, void *data)
{
	int ret = 0;

	if (index == 0)
		ret = ivdc_alloc_lines(sd);
	return ret ? ret : tx_isp_send_event_to_remote(&sd->inpads[index],
						       TX_ISP_EVENT_FRAME_CHAN_REQUEST_BUFFER, data);
}

static int ivdc_frame_channel_freebufs(struct tx_isp_subdev *sd, int index)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	int ret;

	ret = tx_isp_send_event_to_remote(&sd->inpads[index], TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER, NULL);
	if (ret && ret != -ENOIOCTLCMD)
		return ret;
	if (index == 0 && ivdc->vaddr) {
		if (ivdc_mem_paddr)
			ivdc_mem_paddr = 0;
		else
			dma_free_coherent(sd->module.dev, ivdc->size, ivdc->vaddr, ivdc->paddr);
		ivdc->vaddr = NULL;
		ivdc->paddr = 0;
	}
	return ret;
}

static int ivdc_pad_event_handle(struct tx_isp_subdev_pad *pad, unsigned int event, void *data)
{
	struct tx_isp_subdev *sd;

	if (pad->type == TX_ISP_PADTYPE_UNDEFINE)
		return 0;

	sd = pad->sd;
	switch (event) {
	case TX_ISP_EVENT_FRAME_CHAN_GET_FMT:
		return ivdc_no_ops_ok(tx_isp_send_event_to_remote(&sd->inpads[pad->index], event, data));
	case TX_ISP_EVENT_FRAME_CHAN_SET_FMT:
		return ivdc_frame_channel_set_fmt(sd, pad->index, data);
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_ON:
		return ivdc_frame_channel_streamon(sd, pad->index);
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_OFF:
		return ivdc_frame_channel_streamoff(sd, pad->index);
	case TX_ISP_EVENT_FRAME_CHAN_QUEUE_BUFFER:
		return tx_isp_send_event_to_remote(&sd->inpads[pad->index], event, data);
	case TX_ISP_EVENT_FRAME_CHAN_REQUEST_BUFFER:
		return ivdc_frame_channel_reqbufs(sd, pad->index, data);
	case TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER:
		return ivdc_frame_channel_freebufs(sd, pad->index);
	default:
		return 0;
	}
}

/* the subdevice */

static int ivdc_core_ops_init(struct tx_isp_subdev *sd, int on)
{
	struct tx_isp_ivdc_device *ivdc = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	if (IS_ERR_OR_NULL(ivdc)) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	system_reg_write(ISP_IVDC_ENABLE, 1);
	if (!on) {
		ivdc->state = TX_ISP_MODULE_DEINIT;
		return 0;
	}
	if (ivdc->state == TX_ISP_MODULE_INIT)
		return 0;
	if (!direct_mode) {
		tx_isp_sd_writel(sd, IVDC_TOP_INFO1, 1);
		return 0;
	}

	system_reg_write(ISP_BUS_CTRL, (system_reg_read(ISP_BUS_CTRL) & 0x1fffffff) | ISP_BUS_DIRECT);
	tx_isp_sd_writel(sd, IVDC_RESET, 1);
	while (tx_isp_sd_readl(sd, IVDC_RESET) & 1) {
		tx_isp_sd_writel(sd, IVDC_VPU0_START, 0x30);
		tx_isp_sd_writel(sd, IVDC_VPU1_START, 0x30);
	}
	ISP_WARNING("Ivdc init! direct_mode is %d\n", direct_mode);
	ivdc->state = TX_ISP_MODULE_INIT;
	return 0;
}

static int ivdc_core_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	if (cmd != TX_ISP_EVENT_SUBDEV_INIT)
		return 0;
	return ivdc_no_ops_ok(tx_isp_subdev_call(sd, core, init, (int)arg));
}

static int ivdc_video_s_stream(struct tx_isp_subdev *sd, int enable)
{
	return 0;
}

static int ivdc_link_setup(const struct tx_isp_subdev_pad *local,
			   const struct tx_isp_subdev_pad *remote, u32 flags)
{
	return 0;
}

#ifdef __INGENIC_COMPAT_H__
/*
 * The vendor's kernel leaves the unit's clock on and the driver does not know
 * it.  A new kernel stops the clocks that nobody asked for.  clk_enable() may
 * sleep there: not under a spinlock.
 */
static struct clk *ivdc_clk_on(struct tx_isp_subdev *sd)
{
	struct clk *clk = clk_get(sd->module.dev, "ivdc");

	if (!IS_ERR(clk) && clk_enable(clk)) {
		clk_put(clk);
		clk = ERR_PTR(-EIO);
	}
	if (IS_ERR(clk))
		ISP_ERROR("Failed to turn the ivdc clock on\n");
	return clk;
}

static void ivdc_clk_off(struct clk *clk)
{
	if (IS_ERR_OR_NULL(clk))
		return;
	clk_disable(clk);
	clk_put(clk);
}
#else
#define ivdc_clk_on(sd)		NULL
#define ivdc_clk_off(clk)	do { (void)(clk); } while (0)
#endif

static struct clk *ivdc_clk;	/* on from activate to slake */

static int ivdc_activate_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	unsigned long flags = 0;
	int i;

	if (IS_ERR_OR_NULL(ivdc))
		return -EINVAL;
	if (ivdc->state != TX_ISP_MODULE_SLAKE)
		return 0;

	ivdc_clk = ivdc_clk_on(sd);
	if (IS_ERR(ivdc_clk))
		return PTR_ERR(ivdc_clk);
	private_spin_lock_irqsave(&ivdc->slock, flags);
	ivdc->state = TX_ISP_MODULE_ACTIVATE;
	for (i = 0; i < sd->clk_num; i++)
		private_clk_enable(sd->clks[i]);
	private_spin_unlock_irqrestore(&ivdc->slock, flags);
	return 0;
}

static int ivdc_slake_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	unsigned long flags = 0;
	int i;

	if (IS_ERR_OR_NULL(ivdc))
		return -EINVAL;
	if (ivdc->state == TX_ISP_MODULE_SLAKE)
		return 0;

	if (ivdc->state > TX_ISP_MODULE_DEINIT)
		ivdc_core_ops_init(sd, 0);
	private_spin_lock_irqsave(&ivdc->slock, flags);
	ivdc->state = TX_ISP_MODULE_SLAKE;
	for (i = sd->clk_num - 1; i >= 0; i--)
		private_clk_disable(sd->clks[i]);
	private_spin_unlock_irqrestore(&ivdc->slock, flags);
	ivdc_clk_off(ivdc_clk);
	ivdc_clk = NULL;
	return 0;
}

static struct tx_isp_subdev_internal_ops ivdc_internal_ops = {
	.activate_module = ivdc_activate_module,
	.slake_module = ivdc_slake_module,
};

static struct tx_isp_subdev_core_ops ivdc_core_ops = {
	.init = ivdc_core_ops_init,
	.ioctl = ivdc_core_ops_ioctl,
	.interrupt_service_routine = ivdc_core_interrupt_service_routine,
};

static struct tx_isp_subdev_video_ops ivdc_video_ops = {
	.s_stream = ivdc_video_s_stream,
	.link_setup = ivdc_link_setup,
};

static struct tx_isp_subdev_ops ivdc_subdev_ops = {
	.core = &ivdc_core_ops,
	.video = &ivdc_video_ops,
	.internal = &ivdc_internal_ops,
};

/* the /proc entry */

static int tx_isp_ivdc_show(struct seq_file *m, void *v)
{
	struct tx_isp_subdev *sd = m->private;
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned int lines;
	struct clk *clk;

	/* the clocks are the platform's to give, and it gives none */
	if (vb_time && sd->clk_num > 2) {
		unsigned long rate = private_clk_get_rate(sd->clks[2]);
		unsigned long cnt = rate / 1000000 * vb_time;

		private_seq_printf(m, "clk is %ld, fmt_cnt_max is %ld, suggest set %ld ~ %ld\n",
				   rate, cnt, cnt >> 1, cnt);
		private_seq_printf(m, "such as:\necho ivdc_vb_cnt %ld > /proc/jz/isp/isp-ivdc\n", cnt >> 1);
	}
	private_seq_printf(m, "****************** IVDC INFO **********************\n");
	private_seq_printf(m, " IVDC DDR Addr               : 0x%08x\n", ivdc->paddr);
	private_seq_printf(m, " IVDC DDR Buffer Size        : %d\n", ivdc->size);
	private_seq_printf(m, " IVDC DMA Frame Done         : %d\n", ivdc_int_count[INT_DMA_DONE]);
	private_seq_printf(m, " IVDC Check Sum Err          : %d\n", 0);
	private_seq_printf(m, " IVDC Vpu Err                : %d\n", ivdc_int_count[INT_VPU_ERR]);
	private_seq_printf(m, " IVDC ISP Rst                : %d\n", ivdc_int_count[INT_ISP_RST]);
	private_seq_printf(m, " IVDC ISP Frm Err            : %d\n", ivdc_int_count[INT_ISP_FRM_ERR]);
	private_seq_printf(m, " IVDC Vpu Stop over          : %d\n", ivdc_int_count[INT_VPU_STOP_OVER]);
	private_seq_printf(m, " IVDC Vpu discard over       : %d\n", ivdc_int_count[INT_VPU_DISCARD_OVER]);
	private_seq_printf(m, " IVDC FIFO Overflow          : %d\n",
			   ivdc_int_count[INT_FIFO_C_OVERFLOW] + ivdc_int_count[INT_FIFO_Y_OVERFLOW]);
	private_seq_printf(m, " IVDC DDR Overflow           : %d\n",
			   ivdc_int_count[INT_DDR_C_OVERFLOW] + ivdc_int_count[INT_DDR_Y_OVERFLOW]);
	private_seq_printf(m, " VPU0 End                    : %d\n", ivdc_int_count[INT_VPU0_END]);
	private_seq_printf(m, " VPU0 Half End               : %d\n", ivdc_int_count[INT_VPU0_HALF_END]);
	private_seq_printf(m, " VPU1 End                    : %d\n", ivdc_int_count[INT_VPU1_END]);
	private_seq_printf(m, " VPU1 Half End               : %d\n", ivdc_int_count[INT_VPU1_HALF_END]);
	private_seq_printf(m, " ISP Frame Start             : %d\n", ivdc_int_count[INT_ISP_FRM_START]);
	private_seq_printf(m, " ISP Frame Done              : %d\n", ivdc_int_count[INT_ISP_FRM_DONE]);
	clk = ivdc_clk_on(sd);
	lines = tx_isp_sd_readl(sd, IVDC_MAX_DDR_LINE);
	ivdc_clk_off(clk);
	private_seq_printf(m, " IVDC Y Max ddr line         : %d\n", lines & 0x7fff);
	private_seq_printf(m, " IVDC UV Max ddr line        : %d\n", lines >> 16 & 0x7fff);
	private_seq_printf(m, " help:\n");
	private_seq_printf(m, " clean Max ddr line : set 0x132000ec to 0\n,such as:devmem 0x132000ec 32 0x0\n");
	return 0;
}

static int proc_ivdc_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, tx_isp_ivdc_show, PDE_DATA(inode), 0x800);
}

static void ivdc_write_file(const char *name, const void *buf, size_t size)
{
	struct file *file;
	mm_segment_t fs;

	file = private_filp_open(name, O_WRONLY | O_CREAT | O_TRUNC, 0766);
	if (IS_ERR(file)) {
		ISP_WARNING("Failed to open %s\n", name);
		return;
	}
	fs = private_get_fs();
	private_set_fs(KERNEL_DS);
	private_vfs_write(file, buf, size, &file->f_pos);
	private_filp_close(file, NULL);
	private_set_fs(fs);
}

/* writes the next picture to /tmp/snap0.yuv */
static void ivdc_snap_yuv(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned int width = ivdc->fmt.pix.width;
	unsigned int height = ivdc->fmt.pix.height;
	unsigned int size = width * height * 3 / 2;
	unsigned int stride = ALIGN(width, 16);
	dma_addr_t paddr, paddr_uv;
	void *vaddr;
	int i;

	ISP_INFO("wait...\n");
	writel(readl(CPM_CLKGR1) & ~CPM_CLKGR1_IDMA, CPM_CLKGR1);
	writel(readl(IDMA_CTRL) | IDMA_ENABLE, IDMA_CTRL);

	vaddr = dma_alloc_coherent(sd->module.dev, size, &paddr, GFP_KERNEL);
	if (!vaddr) {
		ISP_ERROR("dma alloc snap image buffer Failed\n");
		return;
	}
	memset(vaddr, 0, size);
	paddr_uv = paddr + width * height;
	ISP_WARNING("snap picture width = %d, height = %d, size = %d, paddr = 0x%08x, paddr_uv = 0x%08x\n\n",
		    width, height, size, paddr, paddr_uv);
	tx_isp_sd_writel(sd, IVDC_IDMA_ENABLE, 1);
	tx_isp_sd_writel(sd, IVDC_IDMA_STRIDE, stride << 16 | stride);
	tx_isp_sd_writel(sd, IVDC_IDMA_Y_ADDR, paddr);
	tx_isp_sd_writel(sd, IVDC_IDMA_UV_ADDR, paddr_uv);

	/* only a signal ends the wait early */
	for (i = 0; i < 100; i++) {
		if (private_wait_for_completion_interruptible(&ivdc->comp) >= 0)
			break;
		private_msleep(1);
	}
	if (i < 100) {
		ivdc_write_file("/tmp/snap0.yuv", vaddr, size);
		ISP_WARNING("ivdc snap picture end\n");
		tx_isp_sd_writel(sd, IVDC_IDMA_ENABLE, 0);
	} else {
		ISP_WARNING("ivdc snapyuv timeout!\n");
	}
	dma_free_coherent(sd->module.dev, size, vaddr, paddr);
}

static void ivdc_set_vb_cnt(unsigned int cnt)
{
	if (cnt <= IVDC_CMD_VB_CNT_MIN) {
		ISP_WARNING("ivdc_vb_cnt small, you need to reconfigure!\n");
		return;
	}
	ISP_WARNING("ivdc_fmt_cnt old is %d, will set %d\n", ivdc_fmt_cnt, cnt);
	ivdc_fmt_cnt = cnt;
	system_reg_write(ISP_IVDC_VB_CNT, cnt);
	ivdc_vb_type = IVDC_VB_FRAME_DONE;
}

static ssize_t proc_ivdc_writel(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct seq_file *m = file->private_data;
	struct tx_isp_subdev *sd = m->private;
	char *cmd;

	if (IS_ERR_OR_NULL(sd) || IS_ERR_OR_NULL(tx_isp_get_subdevdata(sd)))
		return -EINVAL;

	cmd = private_kmalloc(count + 1, GFP_KERNEL);
	if (!cmd) {
		ISP_ERROR("ivdc kmalloc cmd buf Failed\n");
		return -ENOMEM;
	}
	if (private_copy_from_user(cmd, buffer, count)) {
		ISP_ERROR("[%s %d] copy_from_user Failed\n", __func__, __LINE__);
		private_kfree(cmd);
		return count;
	}
	cmd[count] = '\0';	/* was missing */

	if (!strncmp(cmd, "snapyuv", 7)) {
		ivdc_snap_yuv(sd);
	} else if (!strncmp(cmd, "set_msca_ivdc", 13)) {
		ivdc_vb_type = IVDC_VB_FRAME_START;
	} else if (!strncmp(cmd, "ivdc_vb_cnt", 11)) {
		/* without a value the terminator is the end of the buffer */
		ivdc_set_vb_cnt(cmd[11] ? simple_strtoull(cmd + 12, NULL, 0) : 0);
	} else {
		ISP_WARNING("\n");
		ISP_WARNING("\t Usage: echo snapyuv > /proc/jz/isp/isp-ivdc\n");
		ISP_WARNING("\t Usage: echo set_msca_ivdc > /proc/jz/isp/isp-ivdc\n");
		ISP_WARNING("\t Usage: echo ivdc_vb_cnt 500000 > /proc/jz/isp/isp-ivdc\n");
		ISP_WARNING("\n\n");
	}
	private_kfree(cmd);
	return count;
}

static struct file_operations ivdc_proc_fops = {
	.read = private_seq_read,
	.open = proc_ivdc_open,
	.llseek = private_seq_lseek,
	.release = private_single_release,
	.write = proc_ivdc_writel,
};

/* the device node, for the encoder's library */

static long ivdc_misc_unlocked_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct miscdevice *mdev = file->private_data;
	struct tx_isp_ivdc_device *ivdc = container_of(mdev, struct tx_isp_ivdc_device, misc);
	void __user *user = (void __user *)arg;
	int ret;

	switch (cmd) {
	case TISP_VIDIOC_SET_JPEG:
		tx_isp_sd_writel(&ivdc->sd, IVDC_VPU_FRAME_ID, IVDC_FRAME_ID_JPEG);
		return 0;
	case TISP_VIDIOC_SET_H264_H265:
		tx_isp_sd_writel(&ivdc->sd, IVDC_VPU_FRAME_ID, IVDC_FRAME_ID_H26X);
		return 0;
	case TISP_VIDIOC_GET_DIRECT:
		ret = private_copy_to_user(user, &direct_mode, sizeof(direct_mode));
		if (ret)
			ISP_ERROR("Get direct_mode err! Failed to copy to user\n");
		return ret;
	case TISP_VIDIOC_SET_DIRECT:
		ret = private_copy_from_user(&direct_mode, user, sizeof(direct_mode));
		if (ret)
			ISP_ERROR("Set direct_mode err! Failed to copy form user\n");
		return ret;
	case TISP_VIDIOC_SET_PADDR:
		ret = private_copy_from_user(&ivdc_mem_paddr, user, sizeof(ivdc_mem_paddr));
		if (ret)
			ISP_ERROR("Set ivdc_mem_paddr err! Failed to copy from user\n");
		return ret;
	case TISP_VIDIOC_MEM_LINE:
		ret = private_copy_to_user(user, &ivdc_mem_line, sizeof(ivdc_mem_line));
		if (ret)
			ISP_ERROR("Get ivdc_mem_line err! Failed to copy to user\n");
		return ret;
	default:
		ISP_ERROR("unsupport ivdc ioclt cmd\n");
		return -1;
	}
}

static int ivdc_misc_open(struct inode *inode, struct file *file)
{
	return 0;
}

static int ivdc_misc_release(struct inode *inode, struct file *file)
{
	return 0;
}

static ssize_t ivdc_misc_read(struct file *file, char __user *buffer, size_t count, loff_t *f_pos)
{
	return 0;
}

static struct file_operations ivdc_misc_fops = {
	.owner = THIS_MODULE,	/* no rmmod while it is open: was missing */
	.open = ivdc_misc_open,
	.release = ivdc_misc_release,
	.read = ivdc_misc_read,
	.unlocked_ioctl = ivdc_misc_unlocked_ioctl,
};

/* the driver */

static int tx_isp_ivdc_probe(struct platform_device *pdev)
{
	struct tx_isp_ivdc_device *ivdc;
	struct tx_isp_subdev *sd;
	int i, ret;

	ivdc = private_kmalloc(sizeof(*ivdc), GFP_KERNEL);
	if (!ivdc) {
		ISP_ERROR("Failed to allocate ivdc device\n");
		return -ENOMEM;
	}
	memset(ivdc, 0, sizeof(*ivdc));
	sd = &ivdc->sd;
	if (tx_isp_subdev_init(pdev, sd, &ivdc_subdev_ops)) {
		ISP_ERROR("Failed to init isp module %s\n", pdev->name);
		ret = -ENOMEM;
		goto err_init;
	}
	private_spin_lock_init(&ivdc->slock);
	private_mutex_init(&ivdc->mlock);
	private_init_completion(&ivdc->comp);
	ivdc->pdata = pdev->dev.platform_data;
	if (!sd->num_outpads) {
		ret = -EINVAL;
		goto err_subdev;
	}
	for (i = 0; i < sd->num_outpads; i++) {
		sd->outpads[i].event = ivdc_pad_event_handle;
		sd->outpads[i].priv = ivdc;
	}
	for (i = 0; i < sd->num_inpads; i++) {
		sd->inpads[i].event = ivdc_pad_event_handle;
		sd->inpads[i].priv = ivdc;
	}

	ivdc->state = TX_ISP_MODULE_SLAKE;
	private_platform_set_drvdata(pdev, sd);
	tx_isp_set_subdev_debugops(sd, &ivdc_proc_fops);
	tx_isp_set_subdevdata(sd, ivdc);

	ivdc->misc.minor = MISC_DYNAMIC_MINOR;
	ivdc->misc.name = "misc-ivdc";
	ivdc->misc.fops = &ivdc_misc_fops;
	if (private_misc_register(&ivdc->misc) < 0) {
		ISP_ERROR("Failed to register isp-ivdc!\n");
		private_platform_set_drvdata(pdev, NULL);	/* it is freed */
		ret = -ENOENT;
		goto err_subdev;
	}
	g_ivdc = ivdc;
	return 0;

err_subdev:
	tx_isp_subdev_deinit(sd);
err_init:
	private_kfree(ivdc);
	return ret;
}

static int __exit tx_isp_ivdc_remove(struct platform_device *pdev)
{
	struct tx_isp_subdev *sd = private_platform_get_drvdata(pdev);
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);

	g_ivdc = NULL;
	private_misc_deregister(&ivdc->misc);
	tx_isp_subdev_deinit(sd);
	private_kfree(ivdc);
	return 0;
}

struct platform_driver tx_isp_ivdc_driver = {
	.probe = tx_isp_ivdc_probe,
	.remove = __exit_p(tx_isp_ivdc_remove),
	.driver = {
		.name = TX_ISP_IVDC_NAME,
		.owner = THIS_MODULE,
	},
};
