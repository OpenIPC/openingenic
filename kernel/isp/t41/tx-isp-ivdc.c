/*
 * The T41's IVDC: it passes the picture from the ISP to the video encoder
 * through a buffer of some lines, without a frame in memory ("direct mode").
 * As a subdevice it sits between the core's channel 0 and the frame source,
 * and passes their events on.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>

#include <txx-funcs.h>
#include "include/tx-isp-common.h"
#include "tx-isp-ivdc.h"
#include "tx-isp-videobuf.h"
#include "../../compat/isp-clk.h"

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

#define IVDC_FRAME_ID_JPEG	0x3788
#define IVDC_FRAME_ID_H26X	0x3288
#define IVDC_FRAME_ID_MASK	0x700

#define IVDC_INT_ALL		0x244fc0ff

/* registers of the ISP core */
#define ISP_REG(off)		((void __iomem *)CKSEG1ADDR(0x13300000 + (off)))
#define ISP_BUS_CTRL		ISP_REG(0x00100)
#define ISP_BUS_DIRECT		5
#define ISP_IVDC_ENABLE		ISP_REG(0xf0030)
#define ISP_IVDC_VB_CNT		ISP_REG(0xf08f0)	/* clocks from the frame's end to the report */

/* for the copy to memory: the clock and enable bit of the block that makes it */
#define CPM_CLKGR1		((void __iomem *)CKSEG1ADDR(0x10000028))
#define CPM_CLKGR1_IDMA		(1 << 14)
#define IDMA_CTRL		((void __iomem *)CKSEG1ADDR(0x132b0004))
#define IDMA_ENABLE		(1 << 0)

/* the encoder's RAM, and how modes with both kinds of lines share it */
#define IVDC_RAM_SIZE		0x48000
#define IVDC_RAM_Y_SIZE		0x30000
#define IVDC_RAM_UV_SIZE	0x18000
#define IVDC_RAM_MIN_WIDTH	3072		/* wider: only luma fits */
#define IVDC_DDR_LINES		3840		/* the most lines in memory */
#define IVDC_CMD_VB_CNT_MIN	1000

struct tx_isp_ivdc_device *g_ivdc;
unsigned char ivdc_vb_type = IVDC_VB_FRAME_START;
long vb_time;

static unsigned int ivdc_mem_paddr;	/* a line buffer of the application's, 0: ours */
static unsigned int ivdc_fmt_cnt;

static unsigned char snapyuv_mode;	/* a buffer from 0: the kernel, 1: the ISP's own memory */
static char ivdc_cmd_buf[32];

/* what the core was told last of the stream */
enum {
	IVDC_STREAM_OVERFLOW	= 1,
	IVDC_STREAM_DONE	= 2,
};
static unsigned int ivdc_stream_state;

/* interrupts seen */
static unsigned int ivdc_fifo_c_overflow;
static unsigned int ivdc_fifo_y_overflow;
static unsigned int ivdc_ddr_y_overflow;
static unsigned int isp_frm_done;
static unsigned int isp_frm_start;
static unsigned int vpu0_end;
static unsigned int vpu0_half_end;
static unsigned int vpu1_end;
static unsigned int vpu1_half_end;
static unsigned int vpu_err;
static unsigned int isp_rst;
static unsigned int isp_frm_err;
static unsigned int vpu_stop_over;
static unsigned int vpu_discard_over;
static unsigned int ivdc_dma_done;

#define IVDC_INT_DMA_DONE	(1 << 22)

/* in the order that the status is looked at */
static const struct {
	unsigned int bit;
	unsigned int *count;
	unsigned int state;		/* to report to the core, 0: nothing */
} ivdc_ints[] = {
	{ 1 << 3, &ivdc_fifo_c_overflow, IVDC_STREAM_OVERFLOW },
	{ 1 << 2, &ivdc_fifo_y_overflow, IVDC_STREAM_OVERFLOW },
	{ 1 << 1, &ivdc_fifo_c_overflow },	/* the buffer in memory, chroma */
	{ 1 << 0, &ivdc_ddr_y_overflow },
	{ 1 << 16, &isp_frm_done, IVDC_STREAM_DONE },
	{ 1 << 17, &isp_frm_start },
	{ 1 << 18, &vpu0_end },
	{ 1 << 14, &vpu0_half_end },
	{ 1 << 19, &vpu1_end },
	{ 1 << 15, &vpu1_half_end },
	{ 1 << 26, &vpu_err },
	{ 1 << 7, &isp_rst },
	{ 1 << 6, &isp_frm_err },
	{ 1 << 5, &vpu_stop_over },
	{ 1 << 4, &vpu_discard_over },
	{ IVDC_INT_DMA_DONE, &ivdc_dma_done },
};

static void ivdc_enable_irq(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned long flags = 0;

	private_spin_lock_irqsave(&ivdc->slock, flags);
	if (sd->irqdev.enable_irq && !sd->irqdev.irq_enabled[0]) {
		sd->irqdev.enable_irq(&sd->irqdev, 0);
		sd->irqdev.irq_enabled[0] = 1;
		tx_isp_sd_writel(sd, IVDC_INTC_ENABLE, IVDC_INT_ALL);
	}
	private_spin_unlock_irqrestore(&ivdc->slock, flags);
}

static void ivdc_disable_irq(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned long flags = 0;

	private_spin_lock_irqsave(&ivdc->slock, flags);
	if (sd->irqdev.disable_irq && sd->irqdev.irq_enabled[0] == 1) {
		sd->irqdev.disable_irq(&sd->irqdev, 0);
		sd->irqdev.irq_enabled[0] = 0;
	}
	private_spin_unlock_irqrestore(&ivdc->slock, flags);
}

/* the core learns of a change only */
static void ivdc_sync_stream_state(struct tx_isp_subdev *sd, unsigned int state)
{
	struct tx_isp_core_info info = {
		.cmd = TX_ISP_SYNC_CORE_INFO_DM,
		.data = &ivdc_stream_state,
	};

	if (ivdc_stream_state == state)
		return;
	ivdc_stream_state = state;
	tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_SYNC_CORE_INFO, &info);
}

static irqreturn_t ivdc_core_interrupt_service_routine(struct tx_isp_subdev *sd, u32 status, bool *handled)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	int i;

	status = tx_isp_sd_readl(&ivdc->sd, IVDC_INTC_STATE);
	tx_isp_sd_writel(&ivdc->sd, IVDC_INTC_CLEAR, status);
	for (i = 0; i < ARRAY_SIZE(ivdc_ints); i++) {
		if (!(status & ivdc_ints[i].bit))
			continue;
		(*ivdc_ints[i].count)++;
		if (ivdc_ints[i].state)
			ivdc_sync_stream_state(sd, ivdc_ints[i].state);
	}
	if (status & IVDC_INT_DMA_DONE) {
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
			 (height & 0xfff) << 16 | (width & 0xfff));
	tx_isp_sd_writel(sd, IVDC_VPU1_SIZE, (height & 0xfff) << 16 | (ALIGN(width, 32) & 0xfff));
	tx_isp_sd_writel(sd, IVDC_STRIDE, (stride / 256) << 16 | stride);
}

static int ivdc_frame_channel_set_fmt(struct tx_isp_subdev *sd, struct frame_image_format *fmt)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned int width = fmt->pix.width;
	unsigned int height = fmt->pix.height;

	memcpy(&ivdc->fmt, fmt, sizeof(*fmt));
	ISP_INFO("width = %d, height = %d\n", width, height);
	ivdc_set_size(sd, width, height);

	/* H.264/H.265 until the encoder says something else */
	if (!(tx_isp_sd_readl(sd, IVDC_VPU_FRAME_ID) & IVDC_FRAME_ID_MASK))
		tx_isp_sd_writel(sd, IVDC_VPU_FRAME_ID, IVDC_FRAME_ID_H26X);
	tx_isp_sd_writel(sd, IVDC_TOP_INFO, 0x702);
	tx_isp_sd_writel(sd, IVDC_ISP_INFO, 0x7);
	tx_isp_sd_writel(sd, IVDC_FIFO_CTRL, 0x1);
	tx_isp_sd_writel(sd, IVDC_VPU_INFO0, 0x10000);
	tx_isp_sd_writel(sd, IVDC_VPU_INFO1, 0x3000001);

	if (!ivdc_threshold_line)
		ivdc_threshold_line = height / 2;
	tx_isp_sd_writel(sd, IVDC_ISP_STOP_THRD, ivdc_threshold_line);
	tx_isp_sd_writel(sd, IVDC_ISP_DISCARD_THRD, height - ivdc_threshold_line);
	tx_isp_sd_writel(sd, IVDC_FIFO_BASE_ADDR, 0x10000000);
	tx_isp_sd_writel(sd, IVDC_DDR_HALF_FULL_THRD, 32);
	tx_isp_sd_writel(sd, IVDC_ISP_HALF_DONE_THRD, 32);
	tx_isp_sd_writel(sd, IVDC_VPU_HALF_DONE_THRD, 32);
	tx_isp_sd_writel(sd, IVDC_PICTURE_SIZE, height << 16 | width);
	return tx_isp_send_event_to_remote(sd->inpads, TX_ISP_EVENT_FRAME_CHAN_SET_FMT, fmt);
}

static int ivdc_frame_channel_streamon(struct tx_isp_subdev *sd)
{
	ivdc_enable_irq(sd);
	tx_isp_sd_writel(sd, IVDC_ISP_CTRL, 0x2);
	tx_isp_sd_writel(sd, IVDC_VPU_CTRL, 0xc);
	return ivdc_no_ops_ok(tx_isp_send_event_to_remote(sd->inpads,
							  TX_ISP_EVENT_FRAME_CHAN_STREAM_ON, NULL));
}

static int ivdc_frame_channel_streamoff(struct tx_isp_subdev *sd)
{
	ivdc_disable_irq(sd);
	return ivdc_no_ops_ok(tx_isp_send_event_to_remote(sd->inpads,
							  TX_ISP_EVENT_FRAME_CHAN_STREAM_OFF, NULL));
}

/* the line buffer: luma, and from its end on chroma */
static int ivdc_frame_channel_reqbufs(struct tx_isp_subdev *sd, void *data)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned int width = ivdc->fmt.pix.width;
	unsigned int height = ivdc->fmt.pix.height;
	unsigned int stride = ALIGN(width, 256);
	unsigned int uv_lines = 0, y_lines = 0, uv_base = 0;

	if (!ivdc_mem_line) {
		ivdc_mem_line = height / 4;
		ivdc->size = height * 3 * stride / 8;
	} else {
		ivdc->size = ivdc_mem_line * 3 * stride / 2;
	}
	if (ivdc_mem_paddr) {
		ivdc->paddr = ivdc_mem_paddr;
		ivdc->vaddr = phys_to_virt(ivdc_mem_paddr);
	} else {
		ivdc->vaddr = dma_alloc_coherent(sd->module.dev, ivdc->size, &ivdc->paddr, GFP_KERNEL);
	}
	if (!ivdc->vaddr) {
		ISP_ERROR("dma alloc frame buffer Failed\n");
		return -ENOMEM;
	}
	ISP_INFO("ivdc_paddr = 0x%08x\n", ivdc->paddr);

	if (width > IVDC_RAM_MIN_WIDTH)
		direct_mode = IVDC_DIRECT_RAM_Y;
	switch (direct_mode) {
	case IVDC_DIRECT_RAM_YUV:
		y_lines = IVDC_RAM_Y_SIZE / stride;
		uv_lines = IVDC_RAM_UV_SIZE / stride;
		uv_base = y_lines * stride / 8;
		break;
	case IVDC_DIRECT_RAM_Y:
		y_lines = IVDC_RAM_SIZE / stride;
		break;
	case IVDC_DIRECT_RAM_UV:
		uv_lines = IVDC_RAM_SIZE / stride;
		break;
	case IVDC_DIRECT_DDR:
		break;
	default:
		ISP_ERROR("[%s %d] Error!!! direct_mode = %d is invalid\n", __func__, __LINE__, direct_mode);
		return -EINVAL;
	}
	tx_isp_sd_writel(sd, IVDC_RAM_MAX_LINE, uv_lines << 16 | y_lines);
	tx_isp_sd_writel(sd, IVDC_RAM_BASE_ADDR, uv_base << 16);

	y_lines = min_t(unsigned int, ivdc_mem_line, IVDC_DDR_LINES);
	uv_lines = min_t(unsigned int, ivdc_mem_line / 2, IVDC_DDR_LINES);
	tx_isp_sd_writel(sd, IVDC_DDR_MAX_LINE, uv_lines << 16 | y_lines);
	tx_isp_sd_writel(sd, IVDC_DDR_Y_BASE_ADDR, ivdc->paddr);
	tx_isp_sd_writel(sd, IVDC_DDR_UV_BASE_ADDR, ivdc->paddr + stride * y_lines);
	return tx_isp_send_event_to_remote(sd->inpads, TX_ISP_EVENT_FRAME_CHAN_REQUEST_BUFFER, data);
}

static int ivdc_frame_channel_freebufs(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	int ret;

	ret = tx_isp_send_event_to_remote(sd->inpads, TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER, NULL);
	if (ret && ret != -ENOIOCTLCMD)
		return ret;
	if (ivdc->vaddr) {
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
		return ivdc_no_ops_ok(tx_isp_send_event_to_remote(sd->inpads, event, data));
	case TX_ISP_EVENT_FRAME_CHAN_SET_FMT:
		return ivdc_frame_channel_set_fmt(sd, data);
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_ON:
		return ivdc_frame_channel_streamon(sd);
	case TX_ISP_EVENT_FRAME_CHAN_STREAM_OFF:
		return ivdc_frame_channel_streamoff(sd);
	case TX_ISP_EVENT_FRAME_CHAN_QUEUE_BUFFER:
		return tx_isp_send_event_to_remote(sd->inpads, event, data);
	case TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER:
		return tx_isp_send_event_to_remote(sd->outpads, event, data);
	case TX_ISP_EVENT_FRAME_CHAN_REQUEST_BUFFER:
		return ivdc_frame_channel_reqbufs(sd, data);
	case TX_ISP_EVENT_FRAME_CHAN_FREE_BUFFER:
		return ivdc_frame_channel_freebufs(sd);
	default:
		return 0;
	}
}

/* the subdevice */

static int ivdc_core_ops_init(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_ivdc_device *ivdc = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	if (IS_ERR_OR_NULL(ivdc)) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	writel(1, ISP_IVDC_ENABLE);
	if (!init->enable) {
		ivdc->state = TX_ISP_MODULE_DEINIT;
		return 0;
	}
	if (ivdc->state == TX_ISP_MODULE_INIT)
		return 0;
	if (direct_mode == IVDC_DIRECT_OFF) {
		tx_isp_sd_writel(sd, IVDC_TOP_INFO1, 1);
		return 0;
	}

	writel(ISP_BUS_DIRECT, ISP_BUS_CTRL);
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
	return ivdc_no_ops_ok(tx_isp_subdev_call(sd, core, init, arg));
}

static int ivdc_video_s_stream(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	return 0;
}

static int ivdc_link_setup(const struct tx_isp_subdev_pad *local,
			   const struct tx_isp_subdev_pad *remote, u32 flags)
{
	return 0;
}

static int ivdc_activate_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	unsigned long flags = 0;
	int i;

	if (IS_ERR_OR_NULL(ivdc))
		return -EINVAL;
	if (ivdc->state != TX_ISP_MODULE_SLAKE)
		return 0;

	private_spin_lock_irqsave(&ivdc->slock, flags);
	ivdc->state = TX_ISP_MODULE_ACTIVATE;
	private_spin_unlock_irqrestore(&ivdc->slock, flags);

	/* outside of the spinlock, since it may sleep */
	for (i = 0; i < sd->clk_num; i++)
		private_clk_prepare_enable(sd->clks[i]);
	return 0;
}

static int ivdc_slake_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	struct tx_isp_initarg init = { .enable = 0 };
	unsigned long flags = 0;
	int i;

	if (IS_ERR_OR_NULL(ivdc))
		return -EINVAL;
	if (ivdc->state == TX_ISP_MODULE_SLAKE)
		return 0;

	if (ivdc->state > TX_ISP_MODULE_DEINIT)
		ivdc_core_ops_init(sd, &init);
	private_spin_lock_irqsave(&ivdc->slock, flags);
	ivdc->state = TX_ISP_MODULE_SLAKE;
	private_spin_unlock_irqrestore(&ivdc->slock, flags);
	for (i = sd->clk_num - 1; i >= 0; i--)
		private_clk_disable_unprepare(sd->clks[i]);
	return 0;
}

static int ivdc_suspend_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	if (IS_ERR_OR_NULL(ivdc))
		return -EINVAL;
	if (ivdc->state >= TX_ISP_MODULE_ACTIVATE)
		ISP_INFO("[%s %d] Enter the suspend ... \n", __func__, __LINE__);
	return 0;
}

static int ivdc_resume_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_ivdc_device *ivdc = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	if (IS_ERR_OR_NULL(ivdc))
		return -EINVAL;
	if (ivdc->state >= TX_ISP_MODULE_ACTIVATE)
		ISP_INFO("[%s %d] Enter the resume ... \n", __func__, __LINE__);
	return 0;
}

static struct tx_isp_subdev_internal_ops ivdc_internal_ops = {
	.activate_module = ivdc_activate_module,
	.slake_module = ivdc_slake_module,
	.suspend_module = ivdc_suspend_module,
	.resume_module = ivdc_resume_module,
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

	if (vb_time && sd->clk_num > 2) {
		unsigned long rate = private_clk_get_rate(sd->clks[2]);
		unsigned long cnt = rate / 1000000 * vb_time;

		private_seq_printf(m, "clk is %d, fmt_cnt_max is %ld, suggest set %ld ~ %ld\n",
				   (int)rate, cnt, cnt >> 1, cnt);
		private_seq_printf(m, "such as:\necho ivdc_vb_cnt %ld > /proc/jz/isp/isp-ivdc\n", cnt >> 1);
	}
	private_seq_printf(m, "****************** IVDC INFO **********************\n");
	private_seq_printf(m, " IVDC DDR Addr               : 0x%08x\n", ivdc->paddr);
	private_seq_printf(m, " IVDC DDR Buffer Size        : %d\n", ivdc->size);
	private_seq_printf(m, " IVDC DMA Frame Done         : %d\n", ivdc_dma_done);
	private_seq_printf(m, " IVDC Check Sum Err          : %d\n", 0);
	private_seq_printf(m, " IVDC Vpu Err                : %d\n", vpu_err);
	private_seq_printf(m, " IVDC ISP Rst                : %d\n", isp_rst);
	private_seq_printf(m, " IVDC ISP Frm Err            : %d\n", isp_frm_err);
	private_seq_printf(m, " IVDC Vpu Stop over          : %d\n", vpu_stop_over);
	private_seq_printf(m, " IVDC Vpu discard over       : %d\n", vpu_discard_over);
	private_seq_printf(m, " IVDC FIFO Overflow          : %d\n",
			   ivdc_fifo_c_overflow + ivdc_fifo_y_overflow);
	private_seq_printf(m, " IVDC DDR Overflow           : %d\n", ivdc_ddr_y_overflow);
	private_seq_printf(m, " VPU0 End                    : %d\n", vpu0_end);
	private_seq_printf(m, " VPU0 Half End               : %d\n", vpu0_half_end);
	private_seq_printf(m, " VPU1 End                    : %d\n", vpu1_end);
	private_seq_printf(m, " VPU1 Half End               : %d\n", vpu1_half_end);
	private_seq_printf(m, " ISP Frame Start             : %d\n", isp_frm_start);
	private_seq_printf(m, " ISP Frame Done              : %d\n", isp_frm_done);
	lines = tx_isp_sd_readl(sd, IVDC_MAX_DDR_LINE);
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
static int ivdc_snap_yuv(struct tx_isp_subdev *sd, struct seq_file *m)
{
	struct tx_isp_ivdc_device *ivdc = tx_isp_get_subdevdata(sd);
	unsigned int width = ivdc->fmt.pix.width;
	unsigned int height = ivdc->fmt.pix.height;
	unsigned int size = width * height * 3 / 2;
	unsigned int stride = ALIGN(width, 16);
	dma_addr_t paddr = 0, paddr_uv;
	void *vaddr;
	int i;

	ISP_INFO("wait...\n");
	writel(readl(CPM_CLKGR1) & ~CPM_CLKGR1_IDMA, CPM_CLKGR1);
	writel(readl(IDMA_CTRL) | IDMA_ENABLE, IDMA_CTRL);

	if (snapyuv_mode == 0) {
		vaddr = dma_alloc_coherent(sd->module.dev, size, &paddr, GFP_KERNEL);
		ISP_INFO("Enter mode 0!!!\n");
	} else if (snapyuv_mode == 1) {
		paddr = isp_malloc_buffer(size);
		/* 0: there is no memory left */
		vaddr = paddr ? phys_to_virt(paddr) : NULL;
		ISP_INFO("Enter mode 1!!!\n");
	} else {
		private_seq_printf(m, "snapyuv mode error!\n");
		return -1;
	}
	if (!vaddr) {
		ISP_ERROR("dma alloc snap image buffer Failed\n");
		return 0;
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
		msleep(1);
	}
	if (i < 100) {
		ivdc_write_file("/tmp/snap0.yuv", vaddr, size);
		ISP_WARNING("ivdc snap picture end\n");
		tx_isp_sd_writel(sd, IVDC_IDMA_ENABLE, 0);
	} else {
		ISP_WARNING("ivdc snapyuv timeout!\n");
	}
	if (snapyuv_mode == 0)
		dma_free_coherent(sd->module.dev, size, vaddr, paddr);
	else
		isp_free_buffer(paddr);
	return 0;
}

static void ivdc_set_vb_cnt(unsigned int cnt)
{
	if (cnt <= IVDC_CMD_VB_CNT_MIN) {
		ISP_WARNING("ivdc_vb_cnt small, you need to reconfigure!\n");
		return;
	}
	ISP_WARNING("ivdc_fmt_cnt old is %d, will set %d\n", ivdc_fmt_cnt, cnt);
	ivdc_fmt_cnt = cnt;
	writel(cnt, ISP_IVDC_VB_CNT);
	ivdc_vb_type = IVDC_VB_FRAME_DONE;
}

static ssize_t proc_ivdc_writel(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct seq_file *m = file->private_data;
	struct tx_isp_subdev *sd = m->private;
	char *cmd = ivdc_cmd_buf;
	struct clk *gate, *bus;
	ssize_t ret = count;
	unsigned int mode;

	if (IS_ERR_OR_NULL(sd) || IS_ERR_OR_NULL(tx_isp_get_subdevdata(sd)))
		return -EINVAL;

	if (count >= sizeof(ivdc_cmd_buf)) {
		cmd = private_kmalloc(count + 1, GFP_KERNEL);
		if (!cmd) {
			ISP_ERROR("ivdc kmalloc cmd buf Failed\n");
			return -ENOMEM;
		}
	}
	if (private_copy_from_user(cmd, buffer, count)) {
		ISP_ERROR("[%s %d] copy_from_user Failed\n", __func__, __LINE__);
		goto out;
	}
	cmd[count] = '\0';	/* was missing */

	if (!strncmp(cmd, "snapyuv", 7)) {
		gate = isp_clk_hold("ivdc");
		bus = isp_clk_hold("ispa");
		if (ivdc_snap_yuv(sd, m))
			ret = -1;
		isp_clk_release(bus);
		isp_clk_release(gate);
	} else if (!strncmp(cmd, "set_msca_ivdc", 13)) {
		ivdc_vb_type = IVDC_VB_FRAME_START;
	} else if (!strncmp(cmd, "ivdc_vb_cnt", 11)) {
		/* without a value the terminator is the end of the buffer */
		ivdc_set_vb_cnt(cmd[11] ? simple_strtoull(cmd + 12, NULL, 0) : 0);
	} else if (!strncmp(cmd, "mode", 4)) {
		mode = (unsigned char)(cmd[4] ? simple_strtoull(cmd + 5, NULL, 0) : 0);
		snapyuv_mode = mode;
		if (mode > 2) {
			ISP_WARNING("Can not support this snapraw mode!!!");
			ret = -1;
		} else {
			ISP_INFO("snapyuv mode set to %d\n", mode);
		}
	} else {
		ISP_WARNING("\n");
		ISP_WARNING("\t Usage: echo snapyuv > /proc/jz/isp/isp-ivdc\n");
		ISP_WARNING("\t Usage: echo set_msca_ivdc > /proc/jz/isp/isp-ivdc\n");
		ISP_WARNING("\t Usage: echo ivdc_vb_cnt 500000 > /proc/jz/isp/isp-ivdc\n");
		ISP_WARNING("\n\n");
	}
out:
	if (cmd != ivdc_cmd_buf)
		private_kfree(cmd);
	return ret;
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
	.owner = THIS_MODULE,	/* see tx_isp_fops */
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
	struct tx_isp_device_descriptor *desc = pdev->dev.platform_data;
	int ret;

	ivdc = private_kmalloc(sizeof(*ivdc), GFP_KERNEL);
	if (!ivdc) {
		ISP_ERROR("Failed to allocate ivdc device\n");
		return -ENOMEM;
	}
	memset(ivdc, 0, sizeof(*ivdc));
	sd = &ivdc->sd;
	if (tx_isp_subdev_init(pdev, sd, &ivdc_subdev_ops)) {
		ISP_ERROR("Failed to init isp module(%d.%d)\n", desc->parentid, desc->unitid);
		ret = -ENOMEM;
		goto err_init;
	}
	private_spin_lock_init(&ivdc->slock);
	private_mutex_init(&ivdc->mlock);
	private_init_completion(&ivdc->comp);
	ivdc->pdata = pdev->dev.platform_data;
	if (!sd->num_inpads || !sd->num_outpads) {
		ret = -EINVAL;
		goto err_subdev;
	}
	sd->inpads->event = ivdc_pad_event_handle;
	sd->inpads->priv = ivdc;
	sd->outpads->event = ivdc_pad_event_handle;
	sd->outpads->priv = ivdc;

	ivdc->state = TX_ISP_MODULE_SLAKE;
	private_platform_set_drvdata(pdev, sd);
	tx_isp_set_subdev_debugops(sd, &ivdc_proc_fops);
	tx_isp_set_subdevdata(sd, ivdc);

	ivdc->misc.minor = MISC_DYNAMIC_MINOR;
	ivdc->misc.name = "misc-ivdc";
	ivdc->misc.fops = &ivdc_misc_fops;
	if (private_misc_register(&ivdc->misc) < 0) {
		ISP_ERROR("Failed to register isp-ivdc!\n");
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
