/*
 * Copyright (c) 2015 Ingenic Semiconductor Co., Ltd.
 *              http://www.ingenic.com/
 *
 * Input file for Ingenic bus_monitor driver
 *
 * This  program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 */

/*
 * Counts the accesses of the bus masters, by id, by address range or by time. Either with IOCTL_MONITOR_START and
 * IOCTL_MONITOR_DUMP_REG on /dev/monitor, or for all masters of a bus with
 *   echo CHECK AXI ID > /proc/jz/bus_monitor/check
 *   echo CHECK AXI ADDR 0x40000 0x280000 > /proc/jz/bus_monitor/check
 *   echo CHECK AXI VALS > /proc/jz/bus_monitor/check
 * and the same with AHB. The results go to the kernel log.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/slab.h>
#include <linux/clk.h>
#include <linux/mutex.h>
#include <linux/atomic.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/uaccess.h>
#include <linux/interrupt.h>
#include <linux/platform_device.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/proc_fs.h>
#include <linux/delay.h>
#include <jz_proc.h>
#include <soc/base.h>
#include <dt-bindings/interrupt-controller/mips-irq.h>
#include <dt-bindings/interrupt-controller/t41-irq.h>
#include "bus_monitor.h"
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../../compat/misc.h"
#endif

/* the first 8 interrupts are the processor's own */
#ifndef fallthrough
#define fallthrough do {} while (0)	/* fall through */
#endif

#define MONITOR_IRQ	(IRQ_INTC_BASE + IRQ_MON)

#define MONITOR_AXI_IDS	14	/* MONITOR_LCDC ... MONITOR_CPU, the rest are AHB masters */

/* channels 5 and 7 are AHB, the others AXI */
static bool is_ahb(unsigned int chn)
{
	return chn == 5 || chn == 7;
}

/*
 * The masters by their MONITOR_ id: the channel each is on; for AXI also its number on that channel and how far left the
 * number stands in the bus id; for AHB its number among the counters of the channel.
 */
static const struct monitor_master {
	const char *name;
	unsigned char chn;
	unsigned char num;
	unsigned char shift;
} masters[] = {
	[MONITOR_LCDC]    = {"LCDC", 0, 1, 5},
	[MONITOR_LDC]     = {"LDC", 0, 2, 5},
	[MONITOR_AIP]     = {"AIP", 1, 0, 4},
	[MONITOR_ISP]     = {"ISP", 2, 0, 5},
	[MONITOR_IVDC_W]  = {"IVDC write", 2, 1, 5},
	[MONITOR_IPU]     = {"IPU", 3, 0, 5},
	[MONITOR_MSC0]    = {"MSC0", 3, 1, 5},
	[MONITOR_MSC1]    = {"MSC1", 3, 2, 5},
	[MONITOR_I2D]     = {"I2D", 3, 3, 5},
	[MONITOR_DRAWBOX] = {"DRAWBOX", 3, 4, 5},
	[MONITOR_JILOO]   = {"JILOO", 4, 0, 6},
	[MONITOR_EL]      = {"EL", 4, 1, 6},
	[MONITOR_IVDC_R]  = {"IVDC read", 4, 2, 6},
	[MONITOR_CPU]     = {"CPU", 6, 0, 4},
	[MONITOR_USB]     = {"USB", 5, 0},
	[MONITOR_DMIC]    = {"DMIC", 5, 1},
	[MONITOR_AES]     = {"AES", 5, 2},
	[MONITOR_SFC0]    = {"SFC0", 5, 3},
	[MONITOR_GMAC]    = {"GMAC", 5, 4},
	[MONITOR_AHB_BRI] = {"AHB_BRI", 5, 5},
	[MONITOR_HASH]    = {"HASH", 5, 6},
	[MONITOR_SFC1]    = {"SFC1", 5, 7},
	[MONITOR_PWM]     = {"PWM", 5, 8},
	[MONITOR_PDMA]    = {"PDMA", 5, 9},
	[MONITOR_CPU_LEP] = {"CPU_LEP", 7, 0},
};

/* write and read counter of an AHB master, in MONITOR_CHKID_FUN_EN and _CLR */
static unsigned int ahb_master_bits(unsigned int id)
{
	return 0x10001 << masters[id].num;
}

#define DUMP(reg)	dev_info(monitor->dev, #reg "(%u) = 0x%x\n", chn, reg_read(monitor, MONITOR_##reg(chn)))

static void dump_chk_id(struct jz_monitor *monitor, unsigned int id)
{
	unsigned int chn = monitor->chn;
	unsigned int num;

	if (id < MONITOR_AXI_IDS) {
		DUMP(AWID_ZONE0_NUM);
		DUMP(AWID_ZONE1_NUM);
		DUMP(AWID_ZONE2_NUM);
		DUMP(ARID_ZONE0_NUM);
		DUMP(ARID_ZONE1_NUM);
		DUMP(ARID_ZONE2_NUM);
		DUMP(WID_ZONE0_NUM);
		DUMP(WID_ZONE1_NUM);
		DUMP(WID_ZONE2_NUM);
		DUMP(RID_ZONE0_NUM);
		DUMP(RID_ZONE1_NUM);
		DUMP(RID_ZONE2_NUM);
		DUMP(BID_ZONE0_NUM);
		DUMP(BID_ZONE1_NUM);
		DUMP(BID_ZONE2_NUM);
		reg_write(monitor, MONITOR_CHKID_FUN_CLR(chn), 0x11111);
	} else {
		num = masters[id].num;
		dev_info(monitor->dev, "MST_WR_%02u_NUM(%u) = 0x%x\n", num, chn,
			 reg_read(monitor, MONITOR_AHB_MST_WR_00_NUM(chn) + num * 4));
		dev_info(monitor->dev, "MST_RD_%02u_NUM(%u) = 0x%x\n", num, chn,
			 reg_read(monitor, MONITOR_AHB_MST_RD_00_NUM(chn) + num * 4));
		reg_write(monitor, MONITOR_CHKID_FUN_CLR(chn), ahb_master_bits(id));
	}
	msleep(10);
}

static void dump_chk_addr(struct jz_monitor *monitor)
{
	unsigned int chn = monitor->chn;

	DUMP(AWAADDR_ZONE0_NUM);
	DUMP(AWAADDR_ZONE1_NUM);
	DUMP(AWAADDR_ZONE2_NUM);
	DUMP(ARAADDR_ZONE0_NUM);
	DUMP(ARAADDR_ZONE1_NUM);
	DUMP(ARAADDR_ZONE2_NUM);
	reg_write(monitor, MONITOR_CHKADDR_FUN_CLR(chn), 0x11);
	msleep(10);
}

static void dump_vals(struct jz_monitor *monitor)
{
	unsigned int chn = monitor->chn;

	/* Manual timing */
	reg_write(monitor, MONITOR_CHKVALS_FUN_EN(chn), 0x1041041);
	msleep(200);
	reg_write(monitor, MONITOR_CHKVALS_FUN_EN(chn), 0);

	if (is_ahb(chn)) {
		/* the time comes from channel 0; the registers have other meanings than the AXI ones of the same name */
		dev_info(monitor->dev, "AWVAL_CLK_NUM(0) = 0x%x\n", reg_read(monitor, MONITOR_AWVAL_CLK_NUM(0)));
		dev_info(monitor->dev, "AWVAL_SEQ_NUM(%u) = 0x%x\n", chn, reg_read(monitor, MONITOR_AWVAL_CLK_NUM(chn)));
		dev_info(monitor->dev, "AWVAL_RDY_NUM(%u) = 0x%x\n", chn, reg_read(monitor, MONITOR_AWVAL_VLD_NUM(chn)));
		dev_info(monitor->dev, "ARVAL_SEQ_NUM(%u) = 0x%x\n", chn, reg_read(monitor, MONITOR_ARVAL_CLK_NUM(chn)));
		dev_info(monitor->dev, "ARVAL_VLD_NUM(%u) = 0x%x\n", chn, reg_read(monitor, MONITOR_ARVAL_VLD_NUM(chn)));
		reg_write(monitor, MONITOR_CHKVALS_FUN_CLR(chn), 0x11);
		return;
	}

	if (reg_read(monitor, MONITOR_WVAL_RDY_ID_NUM(chn)) || reg_read(monitor, MONITOR_RVAL_RDY_ID_NUM(chn))) {
		DUMP(AWVAL_CLK_NUM);
		DUMP(AWVAL_VLD_NUM);
		DUMP(AWVAL_RDY_NUM);
		DUMP(AWVAL_HIT_NUM);
		DUMP(ARVAL_CLK_NUM);
		DUMP(ARVAL_VLD_NUM);
		DUMP(ARVAL_RDY_NUM);
		DUMP(ARVAL_HIT_NUM);
		DUMP(WVAL_CLK_NUM);
		DUMP(WVAL_VLD_NUM);
		DUMP(WVAL_RDY_NUM);
		DUMP(WVAL_HIT_NUM);
		DUMP(RVAL_CLK_NUM);
		DUMP(RVAL_VLD_NUM);
		DUMP(RVAL_RDY_NUM);
		DUMP(RVAL_HIT_NUM);
		DUMP(BVAL_CLK_NUM);
		DUMP(BVAL_VLD_NUM);
		DUMP(BVAL_RDY_NUM);
		DUMP(BVAL_HIT_NUM);
		DUMP(WVAL_VLD_ID_NUM);
		DUMP(WVAL_RDY_ID_NUM);
		DUMP(WVAL_HIT_ID_NUM);
		DUMP(RVAL_VLD_ID_NUM);
		DUMP(RVAL_RDY_ID_NUM);
		DUMP(RVAL_HIT_ID_NUM);
	} else {
		dev_info(monitor->dev, "No data is monitored.\n");
	}
	reg_write(monitor, MONITOR_CHKVALS_FUN_CLR(chn), 0x1041041);
}

static void dump_valm(struct jz_monitor *monitor)
{
	unsigned int chn = monitor->chn;

	DUMP(AWVAL_MAX_NUM);
	DUMP(ARVAL_MAX_NUM);
	DUMP(WVAL_MAX_NUM);
	DUMP(RVAL_MAX_NUM);
	DUMP(BVAL_MAX_NUM);
	reg_write(monitor, MONITOR_CHKVALM_FUN_CLR(chn), 0x1041041);
}

/* of the channel started last; the caller's monitor_chn is not looked at */
static int dump_chx_all_reg_value(struct jz_monitor *monitor, const struct monitor_param *ip)
{
	switch (ip->monitor_mode) {
	case MONITOR_CHK_ID:
		if (ip->monitor_id >= ARRAY_SIZE(masters))
			return -EINVAL;
		dump_chk_id(monitor, ip->monitor_id);
		break;
	case MONITOR_ID_ADDR:
		dev_info(monitor->dev, "ARID_AWID_NUM(%u) = 0x%x\n", monitor->chn,
			 reg_read(monitor, MONITOR_CHKADDR_FUN_MODE(monitor->chn)));
		fallthrough;
	case MONITOR_CHK_ADDR:
		dump_chk_addr(monitor);
		break;
	case MONITOR_VALS:
		dump_vals(monitor);
		break;
	case MONITOR_VALM:
		dump_valm(monitor);
		break;
	default:
		return -EINVAL;
	}
	dev_info(monitor->dev, "%d interrupts\n", atomic_xchg(&monitor->irq_num, 0));

	return 0;
}

static void monitor_func_clear(struct jz_monitor *monitor)
{
	unsigned int chn = monitor->chn;

	if (is_ahb(chn)) {
		reg_write(monitor, MONITOR_CHKID_FUN_CLR(chn), 0xfffffff);
	} else {
		reg_write(monitor, MONITOR_CHKID_INT_CLR(chn), 0x77777);
		reg_write(monitor, MONITOR_CHKID_FUN_CLR(chn), 0x11111);
		reg_write(monitor, MONITOR_CHKADDR_INT_CLR(chn), 0x77);
		reg_write(monitor, MONITOR_CHKADDR_FUN_CLR(chn), 0x11);
		reg_write(monitor, MONITOR_CHKVALS_INT_CLR(chn), 0x1041041);
		reg_write(monitor, MONITOR_CHKVALS_FUN_CLR(chn), 0x1041041);
	}
	atomic_set(&monitor->irq_num, 0);
}

/* the ids of the master and of the next one, for addresses, data and responses */
static void set_id_switch_fun(struct jz_monitor *monitor, unsigned int id)
{
	unsigned int chn = monitor->chn;
	unsigned int val;

	val = (masters[id].num << masters[id].shift) | (((masters[id].num + 1) << masters[id].shift) << 8);
	reg_write(monitor, MONITOR_AWID_VALUE(chn), val);
	reg_write(monitor, MONITOR_ARID_VALUE(chn), val);
	reg_write(monitor, MONITOR_WID_VALUE(chn), val);
	reg_write(monitor, MONITOR_RID_VALUE(chn), val);
	reg_write(monitor, MONITOR_BID_VALUE(chn), val);
}

static void set_valm_fun(struct jz_monitor *monitor, const struct monitor_param *ip)
{
	unsigned int chn = monitor->chn;

	set_id_switch_fun(monitor, ip->monitor_id);
	reg_write(monitor, MONITOR_CHKVALM_FUN_EN(chn), 0x11111);
	reg_write(monitor, MONITOR_CHKVALM_INT_EN(chn), 0x11111);
}

static void set_vals_fun(struct jz_monitor *monitor, const struct monitor_param *ip)
{
	/* by monitor_fun_mode; 0 and 1 run as long as dump_vals() lets them, the others stop after a time of their own */
	static const unsigned int fun_modes[] = {
		0x1041041,	/* user control */
		0x1041041,	/* user control */
		0x0,		/* max time 0xffffffff */
		0x2082082,	/* max time 0x80000-1 */
		0x1e79e79e,	/* max time 0x8888000-1 */
		0x10410410,	/* max time 0x8000000-1 */
	};
	unsigned int chn = monitor->chn;

	if (is_ahb(chn)) {
		reg_write(monitor, MONITOR_CHKVALS_FUN_MODE(0), 0x1041041);	/* get time */
		reg_write(monitor, MONITOR_CHKVALS_FUN_MODE(chn), 0x990000);	/* user control, this is pdma setting */
		/* bit 0 for writes, bit 4 for reads */
		reg_write(monitor, MONITOR_CHKVALS_INT_EN(chn), 0x11);
		reg_write(monitor, MONITOR_CHKVALS_FUN_EN(chn), 0x11);
		return;
	}

	set_id_switch_fun(monitor, ip->monitor_id);
	reg_write(monitor, MONITOR_CHKVALS_FUN_MODE(chn), fun_modes[ip->monitor_fun_mode]);
	/* an interrupt for each hit, or for each eighth */
	reg_write(monitor, MONITOR_CHKVALS_INT_EN(chn), ip->monitor_fun_mode ? 0x30c30c3 : 0x1041041);
	if (ip->monitor_fun_mode > 1)
		reg_write(monitor, MONITOR_CHKVALS_FUN_EN(chn), 0x1041041);
}

static void set_chk_addr_fun(struct jz_monitor *monitor, const struct monitor_param *ip)
{
	unsigned int chn = monitor->chn;

	if (ip->monitor_mode == MONITOR_ID_ADDR) {
		reg_write(monitor, MONITOR_CHKADDR_FUN_MODE(chn), 0x1100);
		set_id_switch_fun(monitor, ip->monitor_id);
	} else {
		reg_write(monitor, MONITOR_CHKADDR_FUN_MODE(chn), 0x0);
	}
	reg_write(monitor, MONITOR_AWADDR_VALUE0(chn), ip->monitor_start);
	reg_write(monitor, MONITOR_AWADDR_VALUE1(chn), ip->monitor_end);
	reg_write(monitor, MONITOR_ARADDR_VALUE0(chn), ip->monitor_start);
	reg_write(monitor, MONITOR_ARADDR_VALUE1(chn), ip->monitor_end);
	reg_write(monitor, MONITOR_CHKADDR_FUN_EN(chn), 0x11);
}

static void set_chk_id_fun(struct jz_monitor *monitor, const struct monitor_param *ip)
{
	unsigned int chn = monitor->chn;

	if (ip->monitor_id < MONITOR_AXI_IDS) {
		reg_write(monitor, MONITOR_CHKID_FUN_MODE(chn), 0x0);
		set_id_switch_fun(monitor, ip->monitor_id);
		reg_write(monitor, MONITOR_CHKID_FUN_EN(chn), 0x11111);
	} else {
		reg_write(monitor, MONITOR_CHKID_FUN_EN(chn), ahb_master_bits(ip->monitor_id));
	}
}

static int monitor_check_param(const struct monitor_param *ip)
{
	if (ip->monitor_chn > MONITOR_MAX_CHN)
		return -EINVAL;

	switch (ip->monitor_mode) {
	case MONITOR_CHK_ID:
		return ip->monitor_id < ARRAY_SIZE(masters) ? 0 : -EINVAL;
	case MONITOR_CHK_ADDR:
		return 0;
	case MONITOR_VALS:
		if (is_ahb(ip->monitor_chn))
			return ip->monitor_fun_mode < 2 ? 0 : -EINVAL;
		if (ip->monitor_fun_mode > 5)
			return -EINVAL;
		fallthrough;
	case MONITOR_ID_ADDR:
	case MONITOR_VALM:
		return ip->monitor_id < MONITOR_AXI_IDS ? 0 : -EINVAL;
	default:
		return -EINVAL;
	}
}

static int bus_monitor_init(struct jz_monitor *monitor, const struct monitor_param *ip)
{
	int ret;

	ret = monitor_check_param(ip);
	if (ret)
		return ret;

	monitor->chn = ip->monitor_chn;
	/* the interrupt has to answer for everything that runs, not only for what was started last */
	monitor->modes[monitor->chn] |= BIT(ip->monitor_mode);

	switch (ip->monitor_mode) {
	case MONITOR_CHK_ID:
		set_chk_id_fun(monitor, ip);
		break;
	case MONITOR_CHK_ADDR:
	case MONITOR_ID_ADDR:
		set_chk_addr_fun(monitor, ip);
		break;
	case MONITOR_VALS:
		set_vals_fun(monitor, ip);
		break;
	case MONITOR_VALM:
		set_valm_fun(monitor, ip);
		break;
	}

	return 0;
}

static long monitor_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct jz_monitor *monitor = container_of(filp->private_data, struct jz_monitor, misc_dev);
	struct monitor_param iparam;
	int ret = 0;

	switch (cmd) {
	case IOCTL_MONITOR_START:
	case IOCTL_MONITOR_DUMP_REG:
	case IOCTL_MONITOR_FUNC_CLEAR:
		if (copy_from_user(&iparam, (void __user *)arg, sizeof(iparam)))
			return -EFAULT;
		break;
	case IOCTL_MONITOR_BUF_UNLOCK:
		/* nothing waits for it any more */
		return 0;
	default:
		return -ENOTTY;
	}

	mutex_lock(&monitor->mutex);
	if (cmd == IOCTL_MONITOR_START)
		ret = bus_monitor_init(monitor, &iparam);
	else if (cmd == IOCTL_MONITOR_DUMP_REG)
		ret = dump_chx_all_reg_value(monitor, &iparam);
	else
		monitor_func_clear(monitor);
	mutex_unlock(&monitor->mutex);

	return ret;
}

static int monitor_open(struct inode *inode, struct file *filp)
{
	return 0;
}

static int monitor_release(struct inode *inode, struct file *filp)
{
	return 0;
}

static const struct file_operations monitor_ops = {
	.owner = THIS_MODULE,
	.open = monitor_open,
	.release = monitor_release,
	.unlocked_ioctl = monitor_ioctl,
};

static bool monitor_ack(struct jz_monitor *monitor, int state, int clr)
{
	unsigned int status = reg_read(monitor, state);

	if (status)
		reg_write(monitor, clr, status);
	return status != 0;
}

static irqreturn_t monitor_irq_handler(int irq, void *data)
{
	struct jz_monitor *monitor = data;
	unsigned int chn, modes;
	bool hit = false;

	for (chn = 0; chn <= MONITOR_MAX_CHN; chn++) {
		modes = ACCESS_ONCE(monitor->modes[chn]);
		if (modes & BIT(MONITOR_CHK_ID))
			hit |= monitor_ack(monitor, MONITOR_CHKID_INT_STATE(chn), MONITOR_CHKID_INT_CLR(chn));
		if (modes & (BIT(MONITOR_CHK_ADDR) | BIT(MONITOR_ID_ADDR)))
			hit |= monitor_ack(monitor, MONITOR_CHKADDR_INT_STATE(chn), MONITOR_CHKADDR_INT_CLR(chn));
		if (modes & BIT(MONITOR_VALS))
			hit |= monitor_ack(monitor, MONITOR_CHKVALS_INT_STATE(chn), MONITOR_CHKVALS_INT_CLR(chn));
		if (modes & BIT(MONITOR_VALM))
			hit |= monitor_ack(monitor, MONITOR_CHKVALM_INT_STATE(chn), MONITOR_CHKVALM_INT_CLR(chn));
	}
	if (!hit)
		return IRQ_NONE;
	atomic_inc(&monitor->irq_num);

	return IRQ_HANDLED;
}

/************proc_cmd**************/

/* all masters of one bus, one after the other */
static int bus_monitor_set(struct jz_monitor *monitor, bool ahb, int mode, unsigned int start, unsigned int end)
{
	struct monitor_param param = {
		.monitor_mode = mode,
		.monitor_start = start,
		.monitor_end = end,
	};
	unsigned int id = ahb ? MONITOR_AXI_IDS : 0;
	unsigned int last = ahb ? ARRAY_SIZE(masters) : MONITOR_AXI_IDS;
	int ret = 0;

	for (; id < last && !ret; id++) {
		param.monitor_id = id;
		param.monitor_chn = masters[id].chn;

		if (mutex_lock_interruptible(&monitor->mutex))
			return -ERESTARTSYS;
		dev_info(monitor->dev, "Start monitoring %s:\n", masters[id].name);
		ret = bus_monitor_init(monitor, &param);
		if (!ret)
			ret = dump_chx_all_reg_value(monitor, &param);
		mutex_unlock(&monitor->mutex);
	}

	return ret;
}

static ssize_t monitor_cmd_read(struct file *file, char __user *buffer, size_t count, loff_t *f_pos)
{
	return 0;
}

static ssize_t monitor_cmd_write(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct jz_monitor *monitor = PDE_DATA(file_inode(file));
	unsigned int start = 0x40000, end = 0x280000;
	char buf[100], bus[4], what[5], from[12], to[12];
	int mode, n, ret;

	if (count >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, buffer, count))
		return -EFAULT;
	buf[count] = '\0';

	n = sscanf(buf, "CHECK %3s %4s %11s %11s", bus, what, from, to);
	if (n < 2 || (strcmp(bus, "AXI") && strcmp(bus, "AHB")))
		goto usage;
	if (!strcmp(what, "ID"))
		mode = MONITOR_CHK_ID;
	else if (!strcmp(what, "VALS"))
		mode = MONITOR_VALS;
	else if (!strcmp(what, "ADDR") && n == 4 && !kstrtouint(from, 16, &start) && !kstrtouint(to, 16, &end))
		mode = MONITOR_CHK_ADDR;
	else
		goto usage;

	ret = bus_monitor_set(monitor, !strcmp(bus, "AHB"), mode, start, end);
	return ret ? ret : count;

usage:
	dev_info(monitor->dev, "e.g.: echo CHECK AXI VALS > /proc/jz/bus_monitor/check\n");
	dev_info(monitor->dev, "e.g.: echo CHECK AXI ADDR 0x40000 0x280000 > /proc/jz/bus_monitor/check\n");
	return -EINVAL;
}

static const struct file_operations monitor_cmd_fops = {
	.owner = THIS_MODULE,
	.read = monitor_cmd_read,
	.write = monitor_cmd_write,
};

static int monitor_probe(struct platform_device *pdev)
{
	struct jz_monitor *monitor;
	struct resource *res;
	int ret;

	monitor = kzalloc(sizeof(*monitor), GFP_KERNEL);
	if (!monitor)
		return -ENOMEM;

	strlcpy(monitor->name, "monitor", sizeof(monitor->name));
	monitor->misc_dev.minor = MISC_DYNAMIC_MINOR;
	monitor->misc_dev.name = monitor->name;
	monitor->misc_dev.fops = &monitor_ops;
	monitor->dev = &pdev->dev;
	mutex_init(&monitor->mutex);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res) {
		dev_err(&pdev->dev, "failed to get dev resources\n");
		ret = -EINVAL;
		goto err_get_res;
	}
	monitor->res = request_mem_region(res->start, resource_size(res), pdev->name);
	if (!monitor->res) {
		dev_err(&pdev->dev, "failed to request regs memory region\n");
		ret = -EBUSY;
		goto err_get_res;
	}
	monitor->iomem = ioremap(monitor->res->start, resource_size(monitor->res));
	if (!monitor->iomem) {
		dev_err(&pdev->dev, "failed to remap regs memory region\n");
		ret = -ENOMEM;
		goto err_ioremap;
	}

	monitor->clk = clk_get(monitor->dev, "gate_monitor");
	if (IS_ERR(monitor->clk)) {
		dev_err(&pdev->dev, "monitor clk get failed!\n");
		ret = PTR_ERR(monitor->clk);
		goto err_get_clk;
	}
	monitor->ahb0_gate = clk_get(monitor->dev, "gate_ahb0");
	if (IS_ERR(monitor->ahb0_gate)) {
		dev_err(&pdev->dev, "ahb0 clk get failed!\n");
		ret = PTR_ERR(monitor->ahb0_gate);
		goto err_get_ahb0;
	}
	/*
	 * AHB0 is the bus of the video units too. Its clock runs from the start without being counted, so giving our count back
	 * could stop it under them: it stays enabled, also after the driver is gone.
	 */
	ret = clk_prepare_enable(monitor->ahb0_gate);
	if (ret)
		goto err_enable;
	ret = clk_prepare_enable(monitor->clk);
	if (ret)
		goto err_enable;

	monitor->irq = platform_get_irq(pdev, 0);
	if (monitor->irq <= 0) {
		dev_err(&pdev->dev, "get irq failed\n");
		ret = -EINVAL;
		goto err_req_irq;
	}
	ret = request_irq(monitor->irq, monitor_irq_handler, IRQF_SHARED, monitor->name, monitor);
	if (ret) {
		dev_err(&pdev->dev, "request irq failed\n");
		goto err_req_irq;
	}

	platform_set_drvdata(pdev, monitor);
	ret = misc_register(&monitor->misc_dev);
	if (ret) {
		dev_err(&pdev->dev, "register misc device failed!\n");
		goto err_misc;
	}

	/* proc info */
	monitor->proc = jz_proc_mkdir("bus_monitor");
	if (!monitor->proc || !proc_create_data("check", S_IRUGO | S_IWUSR, monitor->proc, &monitor_cmd_fops, monitor)) {
		dev_err(&pdev->dev, "create proc entry failed!\n");
		ret = -ENOMEM;
		goto err_proc;
	}

	dev_info(&pdev->dev, "version %s\n", MONITOR_VERSION);
	return 0;

err_proc:
	proc_remove(monitor->proc);
	misc_deregister(&monitor->misc_dev);
err_misc:
	free_irq(monitor->irq, monitor);
err_req_irq:
	clk_disable_unprepare(monitor->clk);
err_enable:
	clk_put(monitor->ahb0_gate);
err_get_ahb0:
	clk_put(monitor->clk);
err_get_clk:
	iounmap(monitor->iomem);
err_ioremap:
	release_mem_region(monitor->res->start, resource_size(monitor->res));
err_get_res:
	kfree(monitor);

	return ret;
}

static int monitor_remove(struct platform_device *pdev)
{
	struct jz_monitor *monitor = platform_get_drvdata(pdev);

	proc_remove(monitor->proc);
	misc_deregister(&monitor->misc_dev);
	free_irq(monitor->irq, monitor);
	clk_disable_unprepare(monitor->clk);
	clk_put(monitor->ahb0_gate);
	clk_put(monitor->clk);
	iounmap(monitor->iomem);
	release_mem_region(monitor->res->start, resource_size(monitor->res));
	kfree(monitor);

	return 0;
}

static void monitor_device_release(struct device *dev)
{
}

static struct platform_driver jz_monitor_driver = {
	.probe	= monitor_probe,
	.remove = monitor_remove,
	.driver = {
		.name = "jz-monitor",
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,	/* an open file must not lose its device */
	},
};

static struct resource jz_monitor_resources[] = {
	[0] = {
		.start  = MONITOR_IOBASE,
		.end    = MONITOR_IOBASE + 0x8000 - 1,
		.flags  = IORESOURCE_MEM,
	},
	[1] = {
		.start  = MONITOR_IRQ,
		.end    = MONITOR_IRQ,
		.flags  = IORESOURCE_IRQ,
	},
};

static struct platform_device jz_monitor_device = {
	.name   = "jz-monitor",
	.id = 0,
	.dev = {
		.release = monitor_device_release,
	},
	.resource   = jz_monitor_resources,
	.num_resources  = ARRAY_SIZE(jz_monitor_resources),
};

static int __init monitordev_init(void)
{
	int ret;

	ret = platform_device_register(&jz_monitor_device);
	if (ret)
		return ret;
	ret = platform_driver_register(&jz_monitor_driver);
	if (ret)
		platform_device_unregister(&jz_monitor_device);
	return ret;
}

static void __exit monitordev_exit(void)
{
	platform_driver_unregister(&jz_monitor_driver);
	platform_device_unregister(&jz_monitor_device);
}

module_init(monitordev_init);
module_exit(monitordev_exit);

MODULE_DESCRIPTION("JZ BUS_MONITOR driver");
MODULE_AUTHOR("jiansheng.zhang <jiansheng.zhang@ingenic.cn>");
MODULE_LICENSE("GPL");
