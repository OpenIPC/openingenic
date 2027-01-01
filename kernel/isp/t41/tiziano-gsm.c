/*
 * The global histogram: read in the interrupt, evaluated in the firmware thread (gsm).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"

#define GSM_IRQ(dev)		((dev) * TISP_SEC_IRQ + 7)
#define GSM_EVENT		16

/* the hardware counts in two halves */
#define GSM_BASE		0x1b000
#define GSM_CLEAR(half)		(0x1b000 + (half) * 0x40)
#define GSM_DONE(half)		(0x1b004 + (half) * 0x40)
#define GSM_CTRL		0x1b020
#define GSM_REG_NUM		13

/* the memories with the histograms */
#define GSM_RAM(half)		(0x501a0 + (half) * 0x10)
#define GSM_RAM_DATA(half)	(0x501a8 + (half) * 0x10)
#define GSM_RAM_COUNT		0x3fffff
#define GSM_RAM_READ		0x201
#define GSM_RAM_END		((GSM_HIST_NUM - 1) << 16 | 0x202)

/* the image's size to the shares: 31 fraction bits, 15 more than the result */
#define GSM_DIV_ONE		0x80000000u
#define GSM_DIV_SHIFT		15
#define GSM_SHARE_SUM		0xffff

/* what the interrupt read */
static u32 s_gsm_hist0[GSM_HIST_NUM];
static u32 s_gsm_hist1[GSM_HIST_NUM];

/* the thread's work copies */
static struct {
	u32 half0[GSM_HIST_NUM];
	u32 half1[GSM_HIST_NUM];
	u32 sum[GSM_HIST_NUM];
	u16 ctrl;
} gsm_hist_para = {
	.ctrl = 0x4080,
};

/* the last result, and the nodes that the user sets */
static struct gsm_hist gsm_ae_hist = {
	.bin = { 0xffff, 0, 0, 0, 0 },
	.node = { 13, 64, 144, 192 },
	.zone_hor = 15,
	.zone_ver = 15,
};

static u64 s_gsm_image_area_div = 1;
static u32 s_gsm_image_area = 1;

static spinlock_t gsm_spin_luck_stat;		/* s_gsm_hist0, s_gsm_hist1 */
static spinlock_t gsm_spin_luck_api_get;	/* the result */
static spinlock_t gsm_spin_luck_api_set;	/* the nodes */

int tisp_gsm_pm_get_regsize(int dev, u32 *num)
{
	*num += GSM_REG_NUM;

	return 0;
}

int tisp_gsm_pm_resume(int dev)
{
	return 0;
}

int tisp_gsm_pm_suspend(int dev, u32 **buf)
{
	colour_pm_save(buf, GSM_BASE, GSM_BASE + (GSM_REG_NUM - 1) * 4);

	return 0;
}

/* the event's function: the shares of the parts between the nodes */
int tisp_gsm_process(void)
{
	u32 bin[GSM_BIN_NUM] = { 0 };
	unsigned long flags = 0;
	u32 node[GSM_BIN_NUM + 1];
	u32 i, k;

	node[0] = 0;
	private_spin_lock_irqsave(&gsm_spin_luck_api_set, flags);
	for (k = 0; k < GSM_BIN_NUM - 1; k++)
		node[k + 1] = gsm_ae_hist.node[k];
	private_spin_unlock_irqrestore(&gsm_spin_luck_api_set, flags);
	node[GSM_BIN_NUM] = GSM_HIST_NUM;

	private_spin_lock_irqsave(&gsm_spin_luck_stat, flags);
	memcpy(gsm_hist_para.half0, s_gsm_hist0, sizeof(s_gsm_hist0));
	memcpy(gsm_hist_para.half1, s_gsm_hist1, sizeof(s_gsm_hist1));
	private_spin_unlock_irqrestore(&gsm_spin_luck_stat, flags);

	memset(gsm_hist_para.sum, 0, sizeof(gsm_hist_para.sum));
	for (k = 0; k < GSM_BIN_NUM; k++) {
		for (i = node[k]; i < node[k + 1]; i++) {
			gsm_hist_para.sum[i] = gsm_hist_para.half0[i] + gsm_hist_para.half1[i];
			bin[k] += gsm_hist_para.sum[i];
		}
	}

	if (bin[0] + bin[1] + bin[2] + bin[3] + bin[4] != s_gsm_image_area)
		isp_printf(ISP_ERROR_LEVEL, "[%s %d] %s:%d: hist error!!!\n",
			   __func__, __LINE__, __func__, __LINE__);

	for (k = 1; k < GSM_BIN_NUM; k++)
		bin[k] = bin[k] * s_gsm_image_area_div >> GSM_DIV_SHIFT;
	bin[0] = GSM_SHARE_SUM - bin[1] - bin[2] - bin[3] - bin[4];

	private_spin_lock_irqsave(&gsm_spin_luck_api_get, flags);
	memcpy(gsm_ae_hist.hist, gsm_hist_para.sum, sizeof(gsm_ae_hist.hist));
	memcpy(gsm_ae_hist.bin, bin, sizeof(gsm_ae_hist.bin));
	private_spin_unlock_irqrestore(&gsm_spin_luck_api_get, flags);

	return 0;
}

void tisp_gsm_read_ram(void)
{
	unsigned long flags = 0;
	int i;

	system_reg_write(GSM_RAM(0), GSM_RAM_READ);
	system_reg_write(GSM_RAM(1), GSM_RAM_READ);
	private_spin_lock_irqsave(&gsm_spin_luck_stat, flags);
	for (i = 0; i < GSM_HIST_NUM; i++) {
		s_gsm_hist0[i] = system_reg_read(GSM_RAM_DATA(0)) & GSM_RAM_COUNT;
		s_gsm_hist1[i] = system_reg_read(GSM_RAM_DATA(1)) & GSM_RAM_COUNT;
	}
	private_spin_unlock_irqrestore(&gsm_spin_luck_stat, flags);
	system_reg_write(GSM_RAM(0), GSM_RAM_END);
	system_reg_write(GSM_RAM(1), GSM_RAM_END);
	system_reg_write(GSM_CLEAR(0), 1);
	system_reg_write(GSM_CLEAR(1), 1);
}

int tisp_gsm_interrupt_hist(void)
{
	u32 done0 = system_reg_read(GSM_DONE(0));
	u32 done1 = system_reg_read(GSM_DONE(1));
	struct tisp_event event;

	if (done0 == 1 && done1 == 1) {
		tisp_gsm_read_ram();
		event.id = GSM_EVENT;
		tisp_event_push(0, &event);
	} else {
		isp_printf(ISP_WARNING_LEVEL,
			   " %s:%d ----- GSM read ram data failed ! ------\n",
			   __func__, __LINE__);
	}

	return 2;
}

int tisp_gsm_init(int dev, const struct gsm_size *size)
{
	u32 width = size->width, height = size->height;

	private_spin_lock_init(&gsm_spin_luck_stat);
	private_spin_lock_init(&gsm_spin_luck_api_get);
	private_spin_lock_init(&gsm_spin_luck_api_set);
	system_irq_func_set(dev, GSM_IRQ(dev), tisp_gsm_interrupt_hist);
	tisp_event_set_cb(dev, GSM_EVENT, tisp_gsm_process);

	s_gsm_image_area = width * height;
	s_gsm_image_area_div = GSM_DIV_ONE / s_gsm_image_area;
	system_reg_write(GSM_CTRL, gsm_hist_para.ctrl);

	tpm_cb[TISP_PM_GSM].get_regsize = tisp_gsm_pm_get_regsize;
	tpm_cb[TISP_PM_GSM].suspend = tisp_gsm_pm_suspend;
	tpm_cb[TISP_PM_GSM].resume = tisp_gsm_pm_resume;

	return 0;
}

/* only the nodes can be set */
int tisp_gsm_api_set(int dev, const struct gsm_hist *hist)
{
	unsigned long flags = 0;

	private_spin_lock_irqsave(&gsm_spin_luck_api_set, flags);
	memcpy(gsm_ae_hist.node, hist->node, sizeof(gsm_ae_hist.node));
	private_spin_unlock_irqrestore(&gsm_spin_luck_api_set, flags);

	return 0;
}

int tisp_gsm_api_get(int dev, struct gsm_hist *hist)
{
	unsigned long flags = 0;

	private_spin_lock_irqsave(&gsm_spin_luck_api_get, flags);
	memcpy(hist, &gsm_ae_hist, sizeof(*hist));
	private_spin_unlock_irqrestore(&gsm_spin_luck_api_get, flags);

	return 0;
}
