/*
 * Raw pictures between the T41 ISP's pipeline and memory: the frames of the
 * sensor can be written to buffers, and frames can be read instead of the
 * sensor's.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/string.h>

#include <txx-funcs.h>
#include "tiziano-modules.h"

/* bits of the second status word */
#define RAW_IRQ_WRITTEN(dev)	((dev) * TISP_SEC_IRQ + 68)
#define RAW_IRQ_READ(dev)	((dev) * TISP_SEC_IRQ + 69)

/* memory to pipeline */
#define RAW_RDMA_START		0x21004
#define RAW_RDMA_MODE		0x21008		/* bytes of a pixel; + 6 with two exposures */
#define RAW_RDMA_ADDR		0x2100c
#define RAW_RDMA_ADDR2		0x21010
#define RAW_RDMA_STRIDE		0x21014
#define RAW_RDMA_STRIDE2	0x21018
#define RAW_RDMA_ADDR_NOW	0x2101c
#define RAW_RDMA_FORMAT		0x21024		/* 0: off */
/* pipeline to memory */
#define RAW_WDMA_START		0x20004
#define RAW_WDMA_FORMAT		0x20014		/* mode << 16 | format */
#define RAW_WDMA_ADDR		0x20018		/* a queue */
#define RAW_WDMA_STRIDE		0x2001c
#define RAW_WDMA_ADDR_DONE	0x20020
/* what the pipeline's input is */
#define RAW_INPUT		0x801a8
#define RAW_INPUT_OFF		0x4444
#define RAW_INPUT_ON		0x4404
#define RAW_INPUT_WDR		0x4410

struct tisp_raw_state {
	u8 count;
	u32 enable;
	u32 rdma;
	u32 wdma;
	struct completion read;
	struct completion written;
};

/*
 * rpars is NULL while the device doesn't run.  What it points to was allocated,
 * and freed under the ones that wait for a frame.
 */
static struct tisp_raw_state raw = {
	.read = COMPLETION_INITIALIZER(raw.read),
	.written = COMPLETION_INITIALIZER(raw.written),
};
struct tisp_raw_state *rpars;
struct tisp_raw_info tisp_raw_info;

/* The interrupts stay registered after tisp_raw_deinit(); rpars was read before the check. */

int tisp_raw_wdma_fd_interrupt(int dev)
{
	if (!rpars) {
		ISP_ERROR("[ISP RAW] rpars is NULL !!!");
		return IRQ_HANDLED;
	}
	if (rpars->wdma == 1) {
		if (rpars->rdma == 1)
			tisp_raw_info.written_frames++;
		private_complete(&rpars->written);
	}
	return IRQ_HANDLED;
}

int tisp_raw_rdma_fd_interrupt(int dev)
{
	if (!rpars) {
		ISP_ERROR("[ISP RAW] rpars is NULL !!!");
		return IRQ_HANDLED;
	}
	if (rpars->rdma == 1) {
		if (rpars->wdma == 1) {
			/* the buffer that was read is the next one to write */
			system_reg_write(RAW_WDMA_ADDR, system_reg_read(RAW_RDMA_ADDR_NOW));
			tisp_raw_info.read_frames++;
		} else {
			printk("[%s %d]\n", __func__, __LINE__);
		}
		private_complete(&rpars->read);
	}
	rpars->count++;
	return IRQ_HANDLED;
}

int tisp_raw_pm_get_regsize(int dev, u32 *num)
{
	return 0;
}

int tisp_raw_pm_suspend(int dev, u32 **buf)
{
	return 0;
}

int tisp_raw_pm_resume(int dev)
{
	return 0;
}

int tisp_raw_init(int dev, const struct tisp_sensor_info *sensor)
{
	raw.count = 0;
	raw.enable = 0;
	raw.rdma = 0;
	raw.wdma = 0;
	raw.read.done = 0;
	raw.written.done = 0;
	rpars = &raw;
	system_irq_func_set(dev, RAW_IRQ_WRITTEN(dev), tisp_raw_wdma_fd_interrupt);
	system_irq_func_set(dev, RAW_IRQ_READ(dev), tisp_raw_rdma_fd_interrupt);

	tisp_raw_info.reserved[0] = 0;
	tisp_raw_info.reserved[1] = 0;
	tisp_raw_info.reserved[2] = 0;
	tisp_raw_info.read_addr = 0;

	tpm_cb[TISP_PM_RAW].get_regsize = tisp_raw_pm_get_regsize;
	tpm_cb[TISP_PM_RAW].suspend = tisp_raw_pm_suspend;
	tpm_cb[TISP_PM_RAW].resume = tisp_raw_pm_resume;

	return 0;
}

int tisp_raw_deinit(int dev)
{
	if (rpars) {
		rpars = NULL;
		/* no more frames */
		private_complete(&raw.read);
		private_complete(&raw.written);
	}
	return 0;
}

int tisp_ddr_to_isp_raw(int dev, const struct tisp_raw_frame *frame)
{
	const struct tisp_raw_chan *read = &frame->read;

	if (!raw.enable) {
		system_reg_write(RAW_INPUT, RAW_INPUT_OFF);
		private_msleep(1000);
	}
	if (!raw.rdma) {
		system_reg_write(RAW_RDMA_START, 1);
		private_msleep(1000);
	}
	system_reg_write(RAW_RDMA_FORMAT, read->format);
	if (frame->wdr) {
		system_reg_write(RAW_RDMA_MODE, read->mode + 6);
		system_reg_write(RAW_RDMA_STRIDE, (read->mode + 1) * frame->width);
		system_reg_write(RAW_RDMA_ADDR, read->addr);
		system_reg_write(RAW_RDMA_STRIDE2, (read->mode + 1) * frame->width);
		system_reg_write(RAW_RDMA_ADDR2, read->addr);
	} else {
		system_reg_write(RAW_RDMA_MODE, read->mode);
		system_reg_write(RAW_RDMA_STRIDE, frame->width * read->mode);
		system_reg_write(RAW_RDMA_ADDR, read->addr);
	}
	printk("[%s %d]\n", __func__, __LINE__);
	return 0;
}

int tisp_isp_to_ddr_raw(int dev, const struct tisp_raw_frame *frame)
{
	const struct tisp_raw_chan *write = &frame->write;

	if (!raw.enable) {
		system_reg_write(RAW_INPUT, RAW_INPUT_OFF);
		private_msleep(1000);
	}
	if (!raw.wdma) {
		system_reg_write(RAW_WDMA_START, 1);
		private_msleep(1000);
	}
	system_reg_write(RAW_WDMA_FORMAT, write->mode << 16 | write->format);
	system_reg_write(RAW_WDMA_STRIDE, frame->width * write->mode);
	system_reg_write(RAW_WDMA_ADDR, write->addr);
	private_msleep(100);
	return 0;
}

int tisp_raw_get_rw_handler(int dev, u32 *addr)
{
	int ret;

	tisp_raw_info.get_calls++;
	if (!rpars)
		return -1;
	ret = private_wait_for_completion_interruptible(&raw.written);
	if (!rpars)
		return -1;
	*addr = system_reg_read(RAW_WDMA_ADDR_DONE);
	return ret;
}

int tisp_raw_set_rw_handler(int dev, u32 *addr)
{
	tisp_raw_info.set_calls++;
	tisp_raw_info.read_addr = *addr;
	/* the variable, not the picture that it points to */
	dma_cache_sync(NULL, addr, 0x100000, DMA_BIDIRECTIONAL);
	system_reg_write(RAW_RDMA_ADDR, *addr);
	return 0;
}

/* For one more frame, but not for ever: with nothing to read or write none comes. */
static int tisp_raw_wait(struct completion *done)
{
	long ret = wait_for_completion_interruptible_timeout(done, msecs_to_jiffies(500));

	return ret < 0 ? ret : 0;
}

/* back to the sensor's pictures, once the frame that is being read is done */
static void tisp_raw_stop(u32 wdr)
{
	system_reg_write(RAW_RDMA_FORMAT, 0);
	system_reg_write(RAW_INPUT, RAW_INPUT_ON);
	if (wdr)
		system_reg_write(RAW_INPUT, RAW_INPUT_WDR);
}

/* Write pictures to the buffers and read the ones that tisp_raw_set_rw_handler() gets. */
int tisp_raw_set_rw_control(int dev, const struct tisp_raw_ctl *ctl)
{
	const struct tisp_raw_frame *frame = &ctl->frame;
	int ret = 0;
	int i;

	if (!rpars || ctl->enable == raw.enable || frame->read.enable == raw.rdma ||
	    frame->write.enable == raw.wdma)
		return -1;

	if (ctl->enable == 1) {
		if (!raw.enable) {
			system_reg_write(RAW_INPUT, RAW_INPUT_OFF);
			private_msleep(1000);
			system_reg_write(RAW_RDMA_START, 1);
			system_reg_write(RAW_WDMA_START, 1);
		}
		system_reg_write(RAW_RDMA_FORMAT, frame->read.format);
		system_reg_write(RAW_RDMA_MODE, frame->wdr ? frame->read.mode + 6 : frame->read.mode);
		system_reg_write(RAW_RDMA_STRIDE, (frame->read.mode + 1) * frame->width);
		system_reg_write(RAW_WDMA_FORMAT, frame->write.mode << 16 | frame->write.format);
		system_reg_write(RAW_WDMA_STRIDE, (frame->write.mode + 1) * frame->width);
		for (i = 0; i < TISP_RAW_BUF_NUM && ctl->buf[i]; i++)
			system_reg_write(RAW_WDMA_ADDR, ctl->buf[i]);
		system_reg_write(RAW_INPUT, RAW_INPUT_ON);
	} else {
		ret = tisp_raw_wait(&raw.read);
		if (!rpars)
			return -1;
		system_reg_write(RAW_INPUT, RAW_INPUT_OFF);
		private_msleep(100);
		tisp_raw_stop(frame->wdr);
	}
	raw.enable = ctl->enable;
	raw.rdma = frame->read.enable;
	raw.wdma = frame->write.enable;
	tisp_raw_info.read_addr = 0;
	return ret;
}

/* Read one picture, or write one. */
int tisp_raw_set_row_control(int dev, const struct tisp_raw_ctl *ctl)
{
	const struct tisp_raw_frame *frame = &ctl->frame;
	int ret = 0;

	if (!rpars || ctl->enable == raw.enable)
		return -1;

	if (!ctl->enable) {
		/* the interrupts complete these only while rdma or wdma is set */
		ret = tisp_raw_wait(raw.wdma ? &raw.written : &raw.read);
		if (!rpars)
			return -1;
		raw.rdma = 0;
		raw.wdma = 0;
		private_msleep(100);
		tisp_raw_stop(frame->wdr);
	} else if (frame->read.enable) {
		if (frame->read.enable == raw.rdma)
			return -1;
		tisp_ddr_to_isp_raw(dev, frame);
		raw.rdma = 1;
		ret = private_wait_for_completion_interruptible(&raw.read);
	} else if (frame->write.enable) {
		if (frame->write.enable == raw.wdma)
			return -1;
		raw.written.done = 0;
		tisp_isp_to_ddr_raw(dev, frame);
		raw.wdma = 1;
	}
	raw.enable = ctl->enable;
	return ret;
}
