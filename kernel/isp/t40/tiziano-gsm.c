/*
 * The global histogram: read in the interrupt, evaluated in the firmware thread (gsm).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "tiziano-colour.h"
#include "tiziano-math.h"

#define GSM_IRQ			7
#define GSM_EVENT_MAIN		20
#define GSM_EVENT_SEC		21

#define GSM_CLEAR(dev)		(0x1b000 + (dev) * 0x40)
#define GSM_DONE(dev)		(0x1b004 + (dev) * 0x40)
#define GSM_CTRL(dev)		(0x1b020 + (dev) * 0x40)
/* the memories with the histograms */
#define GSM_RAM(dev)		(0x501a0 + (dev) * 0x10)
#define GSM_RAM_DATA(dev)	(0x501a8 + (dev) * 0x10)
#define GSM_RAM_COUNT		0x3fffff

#define GSM_RAM_READ		0x201
#define GSM_RAM_END		((GSM_HIST_NUM - 1) << 16 | 0x202)

/* a pipe's histogram as the interrupt reads it */
struct gsm_raw {
	u32 hist[GSM_HIST_NUM];
};

#define GSM_HIST_INIT { \
	.node = { 13, 64, 144, 192 }, .zone_hor = 15, .zone_ver = 15, \
}

/* the work copies, and the last results: the user reads them and sets their nodes */
static struct tisp_gsm_hist tisp_gsm_main_hist = GSM_HIST_INIT;
static struct tisp_gsm_hist tisp_gsm_main_hist_last = GSM_HIST_INIT;
static struct tisp_gsm_hist tisp_gsm_sec_hist = GSM_HIST_INIT;
static struct tisp_gsm_hist tisp_gsm_sec_hist_last = GSM_HIST_INIT;

static struct gsm_raw stMainGsmInterOri;
static struct gsm_raw stSecGsmInterOri;
static struct gsm_raw *pstMainGsmOri;
static struct gsm_raw *pstSecGsmOri;

/* for the last results */
static spinlock_t main_gsm_slock_hist;
static spinlock_t sec_gsm_slock_hist;

void tisp_gsm_params_transmit(struct gsm_raw **gsm, struct gsm_raw *raw)
{
	*gsm = raw;
}

/* one sensor: each pipe has counted a half of the picture */
int tisp_gsm_single_get_hist(struct gsm_raw **gsm)
{
	u32 *hist = (*gsm)->hist;
	int i, done;

	done = system_reg_read(GSM_DONE(0));
	if (done != 1)
		return 1;
	done = system_reg_read(GSM_DONE(1));
	if (done != 1)
		return done;

	system_reg_write(GSM_RAM(0), GSM_RAM_READ);
	system_reg_write(GSM_RAM(1), GSM_RAM_READ);
	for (i = 0; i < GSM_HIST_NUM; i++) {
		hist[i] = system_reg_read(GSM_RAM_DATA(0)) & GSM_RAM_COUNT;
		hist[i] += system_reg_read(GSM_RAM_DATA(1)) & GSM_RAM_COUNT;
	}
	system_reg_write(GSM_RAM(0), GSM_RAM_END);
	system_reg_write(GSM_RAM(1), GSM_RAM_END);
	system_reg_write(GSM_CLEAR(0), 1);
	system_reg_write(GSM_CLEAR(1), 1);

	return 0;
}

int tisp_gsm_dual_get_hist(struct gsm_raw **gsm, int dev)
{
	u32 *hist = (*gsm)->hist;
	int i, done;

	done = system_reg_read(GSM_DONE(dev));
	if (done != 1)
		return done;

	system_reg_write(GSM_RAM(dev), GSM_RAM_READ);
	for (i = 0; i < GSM_HIST_NUM; i++)
		hist[i] = (system_reg_read(GSM_RAM_DATA(dev)) & GSM_RAM_COUNT) * 2;
	system_reg_write(GSM_RAM(dev), GSM_RAM_END);
	system_reg_write(GSM_CLEAR(dev), 1);

	return 0;
}

int tisp_gsm_interrupt_hist(void)
{
	bool single = tisp_par_info.dual.sensor_num == 1;
	u32 main_done = system_reg_read(GSM_DONE(0));
	u32 sec_done = system_reg_read(GSM_DONE(1));
	struct tisp_event event;

	if (single) {
		if (main_done == 1 && sec_done == 1)
			tisp_gsm_single_get_hist(&pstMainGsmOri);
	} else if (main_done == 1) {
		tisp_gsm_dual_get_hist(&pstMainGsmOri, 0);
	} else if (sec_done == 1) {
		tisp_gsm_dual_get_hist(&pstSecGsmOri, 1);
	}

	if (single || main_done == 1) {
		event.id = GSM_EVENT_MAIN;
		tisp_event_push(0, &event);
	} else if (sec_done == 1) {
		event.id = GSM_EVENT_SEC;
		tisp_event_push(1, &event);
	}

	return 2;
}

/* the shares of the parts between the nodes; an empty histogram counts as all dark */
static void gsm_calc_bins(struct tisp_gsm_hist *h, const u32 *hist)
{
	u32 total, i;
	int k;

	memset(h->bin, 0, sizeof(h->bin));
	i = 0;
	for (k = 0; k < GSM_BIN_NUM - 1; k++)
		for (; i < h->node[k]; i++)
			h->bin[k] += hist[i];
	for (; i < GSM_HIST_NUM; i++)
		h->bin[k] += hist[i];

	total = h->bin[0] + h->bin[1] + h->bin[2] + h->bin[3] + h->bin[4];
	if (!total) {
		h->bin[0] = 0xffff;
		return;
	}
	for (k = 1; k < GSM_BIN_NUM; k++)
		h->bin[k] = fix_point_div(0, fix_point_mult2(0, h->bin[k], 0xffff), total);
	h->bin[0] = 0xffff - h->bin[4] - (h->bin[1] + h->bin[2] + h->bin[3]);
}

static void gsm_process(const struct gsm_raw *raw, struct tisp_gsm_hist *h,
			struct tisp_gsm_hist *last, spinlock_t *lock)
{
	unsigned long flags = 0;

	memcpy(h->hist, raw->hist, sizeof(h->hist));
	private_spin_lock_irqsave(lock, flags);
	memcpy(h->node, last->node, sizeof(*h) - offsetof(struct tisp_gsm_hist, node));
	private_spin_unlock_irqrestore(lock, flags);

	gsm_calc_bins(h, raw->hist);

	private_spin_lock_irqsave(lock, flags);
	memcpy(last->hist, h->hist, sizeof(h->hist));
	memcpy(last->bin, h->bin, sizeof(h->bin));
	private_spin_unlock_irqrestore(lock, flags);
}

void tisp_gsm_main_long_process_api(struct gsm_raw **gsm)
{
	gsm_process(*gsm, &tisp_gsm_main_hist, &tisp_gsm_main_hist_last, &main_gsm_slock_hist);
}

int tisp_gsm_main_process(void)
{
	tisp_gsm_main_long_process_api(&pstMainGsmOri);

	return 0;
}

void tisp_gsm_sec_long_process_api(struct gsm_raw **gsm)
{
	gsm_process(*gsm, &tisp_gsm_sec_hist, &tisp_gsm_sec_hist_last, &sec_gsm_slock_hist);
}

int tisp_gsm_sec_process(void)
{
	tisp_gsm_sec_long_process_api(&pstSecGsmOri);

	return 0;
}

int tisp_gsm_main_init(void)
{
	tisp_gsm_params_transmit(&pstMainGsmOri, &stMainGsmInterOri);
	system_irq_func_set(GSM_IRQ, tisp_gsm_interrupt_hist);
	tisp_event_set_cb(0, GSM_EVENT_MAIN, tisp_gsm_main_process);
	private_spin_lock_init(&main_gsm_slock_hist);
	system_reg_write(GSM_CTRL(0), 0x4080);
	system_reg_write(GSM_CTRL(1), 0x4080);

	return 0;
}

int tisp_gsm_sec_init(void)
{
	tisp_gsm_params_transmit(&pstSecGsmOri, &stSecGsmInterOri);
	tisp_event_set_cb(1, GSM_EVENT_SEC, tisp_gsm_sec_process);
	private_spin_lock_init(&sec_gsm_slock_hist);

	return 0;
}

int tisp_gsm_get_hist_bin(int dev, struct tisp_hist_bins *hist)
{
	spinlock_t *lock = dev ? &sec_gsm_slock_hist : &main_gsm_slock_hist;
	unsigned long flags;

	BUILD_BUG_ON(sizeof(*hist) != sizeof(struct tisp_gsm_hist));

	private_spin_lock_irqsave(lock, flags);
	memcpy(hist, dev ? &tisp_gsm_sec_hist_last : &tisp_gsm_main_hist_last, sizeof(*hist));
	private_spin_unlock_irqrestore(lock, flags);

	return 0;
}

int tisp_gsm_set_hist_bin(int dev, const u8 *node)
{
	struct tisp_gsm_hist *last = dev ? &tisp_gsm_sec_hist_last : &tisp_gsm_main_hist_last;
	spinlock_t *lock = dev ? &sec_gsm_slock_hist : &main_gsm_slock_hist;
	unsigned long flags;

	private_spin_lock_irqsave(lock, flags);
	memcpy(last->node, node, sizeof(last->node));
	private_spin_unlock_irqrestore(lock, flags);

	return 0;
}
