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
 * IOCTL_MONITOR_START takes a channel (0-4 and 6: AXI, 5: AHB), a mode and a bus id:
 *   0  watch the address range         1  watch the address range for one id (AHB: watch one id)
 *   2  count the channel's traffic     3  count the traffic of one id          (AXI only)
 * and waits up to 10 seconds for the unit's interrupt, ETIMEDOUT if there was none. The results go to the kernel log.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/slab.h>
#include <linux/clk.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/sched.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/uaccess.h>
#include <linux/interrupt.h>
#include <linux/platform_device.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/delay.h>
#include <linux/completion.h>
#include <soc/base.h>
#include <dt-bindings/interrupt-controller/mips-irq.h>
#include <dt-bindings/interrupt-controller/t40-irq.h>
#include "bus_monitor.h"
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../../compat/misc.h"
#endif

/* the first 8 interrupts are the processor's own */
#define MONITOR_IRQ		(IRQ_INTC_BASE + IRQ_MON)

#define MONITOR_AHB_CHN		5
#define MONITOR_MAX_CHN		6

enum {
	MODE_WATCH_ADDR,
	MODE_WATCH_ID,
	MODE_MONITOR,
	MODE_MONITOR_ID,
};

static const struct monitor_reg_struct axi_cfg_regs[] = {
	{"MONITOR_CTRL", MONITOR_CTRL},
	{"MONITOR_SLOT_CYC_NUM", MONITOR_SLOT_CYC_NUM},
	{"MONITOR_RD_WR_ID", MONITOR_RD_WR_ID},
	{"MONITOR_BUF_LIMIT_CYC", MONITOR_BUF_LIMIT_CYC},
	{"MONITOR_WATCH_ADDRL", MONITOR_WATCH_ADDRL},
	{"MONITOR_WATCH_ADDRH", MONITOR_WATCH_ADDRH},
	{"MONITOR_WATCH_MATCH_WRID", MONITOR_WATCH_MATCH_WRID},
	{"MONITOR_WATCH_MATCH_WADDR", MONITOR_WATCH_MATCH_WADDR},
	{"MONITOR_WATCH_MATCH_ARADDR", MONITOR_WATCH_MATCH_ARADDR},
	{"MONITOR_INT_MASK", MONITOR_INT_MASK},
	{"MONITOR_INT_STA", MONITOR_INT_STA},
};

static const struct monitor_reg_struct axi_cnt_regs[] = {
	{"MONITOR_RD_CYC_CNT", MONITOR_RD_CYC_CNT},
	{"MONITOR_RD_CMD_CNT", MONITOR_RD_CMD_CNT},
	{"MONITOR_RD_ARVALID_CNT", MONITOR_RD_ARVALID_CNT},
	{"MONITOR_RD_RVALID_CNT", MONITOR_RD_RVALID_CNT},
	{"MONITOR_RD_DATA_CNT", MONITOR_RD_DATA_CNT},
	{"MONITOR_RD_LAST_CNT", MONITOR_RD_LAST_CNT},
	{"MONITOR_RD_DA_TO_LAST_CNT", MONITOR_RD_DA_TO_LAST_CNT},
	{"MONITOR_WR_CYC_CNT", MONITOR_WR_CYC_CNT},
	{"MONITOR_WR_CMD_CNT", MONITOR_WR_CMD_CNT},
	{"MONITOR_WR_AWVALID_CNT", MONITOR_WR_AWVALID_CNT},
	{"MONITOR_WR_WVALID_CNT", MONITOR_WR_WVALID_CNT},
	{"MONITOR_WR_DATA_CNT", MONITOR_WR_DATA_CNT},
	{"MONITOR_WR_LAST_CNT", MONITOR_WR_LAST_CNT},
	{"MONITOR_WR_BRESP_CNT", MONITOR_WR_BRESP_CNT},
	{"MONITOR_WR_DA_TO_LAST_CNT", MONITOR_WR_DA_TO_LAST_CNT},
};

/* the AHB channel has registers of its own, their offsets hold the channel already */
static const struct monitor_reg_struct ahb_regs[] = {
	{"AHB_MON_CTRL", AHB_MON_CTRL},
	{"AHB_MON_WATCH_ADDRL", AHB_MON_WATCH_ADDRL},
	{"AHB_MON_WATCH_ADDRH", AHB_MON_WATCH_ADDRH},
	{"AHB_MON_WATCH_MATCH_MAS", AHB_MON_WATCH_MATCH_MAS},
	{"AHB_MON_WATCH_MATCH_WADDR", AHB_MON_WATCH_MATCH_WADDR},
	{"AHB_MON_WATCH_MATCH_RADDR", AHB_MON_WATCH_MATCH_RADDR},
	{"AHB_MON_INT_MASK", AHB_MON_INT_MASK},
	{"AHB_MON_INT_STA", AHB_MON_INT_STA},
};

static void dump_regs(struct jz_monitor *monitor, const struct monitor_reg_struct *regs, int num, unsigned int base)
{
	int i;

	for (i = 0; i < num; i++)
		dev_info(monitor->dev, "%s = 0x%08x\n", regs[i].name, reg_read(monitor, base + regs[i].addr));
}

/* the configuration and what was matched */
static void dump_chx_all_reg_value(struct jz_monitor *monitor)
{
	dev_info(monitor->dev, "channel %u\n", monitor->chn);
	if (monitor->chn == MONITOR_AHB_CHN) {
		dump_regs(monitor, ahb_regs, ARRAY_SIZE(ahb_regs), 0);
	} else {
		dump_regs(monitor, axi_cfg_regs, ARRAY_SIZE(axi_cfg_regs), monitor->chn * 0x100);
		dump_regs(monitor, axi_cnt_regs, ARRAY_SIZE(axi_cnt_regs), monitor->chn * 0x100);
	}
}

static void reg_bit_set(struct jz_monitor *monitor, int offset, unsigned int bit)
{
	unsigned long flags;

	spin_lock_irqsave(&monitor->lock, flags);
	reg_write(monitor, offset, reg_read(monitor, offset) | bit);
	spin_unlock_irqrestore(&monitor->lock, flags);
}

static void reg_bit_clr(struct jz_monitor *monitor, int offset, unsigned int bit)
{
	unsigned long flags;

	spin_lock_irqsave(&monitor->lock, flags);
	reg_write(monitor, offset, reg_read(monitor, offset) & ~bit);
	spin_unlock_irqrestore(&monitor->lock, flags);
}

/* AHB_MON_CTRL is where an AXI channel 5 would have its MONITOR_CTRL, with the same enable and reset bits */
static int monitor_ctrl_reg(unsigned int chn)
{
	return MONITOR_CTRL + chn * 0x100;
}

static void monitor_reg_set_axi(struct jz_monitor *monitor, const struct monitor_param *ip)
{
	unsigned int base = ip->monitor_chn * 0x100;
	unsigned int ids = WRITE_ID_EN | (ip->monitor_id << WRITE_ID) | READ_ID_EN | (ip->monitor_id << READ_ID);

	reg_write(monitor, base + MONITOR_CTRL, 0x0000ff00);
	switch (ip->monitor_mode) {
	case MODE_WATCH_ADDR:
		reg_bit_set(monitor, base + MONITOR_CTRL, MODE_EN_WATCH);
		reg_bit_clr(monitor, base + MONITOR_CTRL, ID_MODE);
		reg_write(monitor, base + MONITOR_WATCH_ADDRL, ip->monitor_start);
		reg_write(monitor, base + MONITOR_WATCH_ADDRH, ip->monitor_end);
		break;
	case MODE_WATCH_ID:
		reg_bit_set(monitor, base + MONITOR_CTRL, MODE_EN_WATCH);
		reg_bit_set(monitor, base + MONITOR_CTRL, ID_MODE);
		reg_bit_clr(monitor, base + MONITOR_CTRL, 0x00000f00);	/* mask id */
		reg_write(monitor, base + MONITOR_WATCH_ADDRL, ip->monitor_start);
		reg_write(monitor, base + MONITOR_WATCH_ADDRH, ip->monitor_end);
		reg_write(monitor, base + MONITOR_RD_WR_ID, ids);
		break;
	case MODE_MONITOR:
		reg_bit_set(monitor, base + MONITOR_CTRL, MODE_EN_MON);
		reg_bit_set(monitor, base + MONITOR_CTRL, CLK_EN);
		reg_write(monitor, base + MONITOR_SLOT_CYC_NUM, 0xffffffff);
		reg_write(monitor, base + MONITOR_BUF_LIMIT_CYC, 0xffffffff);
		break;
	case MODE_MONITOR_ID:
		reg_bit_set(monitor, base + MONITOR_CTRL, MODE_EN_MON);
		reg_bit_clr(monitor, base + MONITOR_CTRL, 0x00000f00);	/* mask id */
		reg_write(monitor, base + MONITOR_SLOT_CYC_NUM, 0xffffffff);
		reg_write(monitor, base + MONITOR_BUF_LIMIT_CYC, 0xffffffff);
		reg_write(monitor, base + MONITOR_RD_WR_ID, ids);
		break;
	}
}

static void monitor_reg_set_ahb(struct jz_monitor *monitor, const struct monitor_param *ip)
{
	reg_write(monitor, AHB_MON_CTRL, 0x00000000);
	reg_bit_set(monitor, AHB_MON_CTRL, AHB_WATCH_EN);
	if (ip->monitor_mode == MODE_WATCH_ADDR) {
		reg_bit_set(monitor, AHB_MON_CTRL, AHB_ID_MODE);
		reg_write(monitor, AHB_MON_WATCH_ADDRL, ip->monitor_start);
		reg_write(monitor, AHB_MON_WATCH_ADDRH, ip->monitor_end);
	} else {
		reg_bit_clr(monitor, AHB_MON_CTRL, AHB_ID_MODE);
		reg_bit_set(monitor, AHB_MON_CTRL, ip->monitor_id << AHB_WATCH_HMASTER);
	}
}

static int monitor_check_param(const struct monitor_param *ip)
{
	if (ip->monitor_chn > MONITOR_MAX_CHN)
		return -EINVAL;
	if (ip->monitor_chn == MONITOR_AHB_CHN) {
		if (ip->monitor_mode > MODE_WATCH_ID)
			return -EINVAL;
		if (ip->monitor_mode == MODE_WATCH_ID && ip->monitor_id > 0xf)
			return -EINVAL;
		return 0;
	}
	if (ip->monitor_mode > MODE_MONITOR_ID)
		return -EINVAL;
	/* the bit above each id enables it */
	if ((ip->monitor_mode == MODE_WATCH_ID || ip->monitor_mode == MODE_MONITOR_ID) && ip->monitor_id > 0x7fff)
		return -EINVAL;
	return 0;
}

/* the counters are read while the drawbox works: wait for its start, 10 seconds at most */
static int monitor_wait_drawbox(struct jz_monitor *monitor)
{
	unsigned long end = jiffies + msecs_to_jiffies(10000);

	while (!(readl(monitor->drawbox) & 0x00000001)) {
		if (time_after(jiffies, end)) {
			dev_info(monitor->dev, "the drawbox did not start, reading the counters without it\n");
			return 0;
		}
		if (msleep_interruptible(5))
			return -ERESTARTSYS;
	}
	return 0;
}

static int monitor_start(struct jz_monitor *monitor, const struct monitor_param *ip)
{
	unsigned int chn = ip->monitor_chn;
	unsigned int base = chn * 0x100;
	bool ahb = chn == MONITOR_AHB_CHN;
	long left;
	int ret;

	ret = monitor_check_param(ip);
	if (ret)
		return ret;

	dev_dbg(monitor->dev, "id %u channel %u mode %u range 0x%08x-0x%08x\n", ip->monitor_id, chn,
		ip->monitor_mode, ip->monitor_start, ip->monitor_end);

	/* the last START left its channel in reset, no interrupt of it is on the way */
	synchronize_irq(monitor->irq);
	monitor->chn = chn;
	reinit_completion(&monitor->done_monitor);

	reg_write(monitor, monitor_ctrl_reg(chn), ahb ? 0x00000000 : 0x0000ff00);
	reg_bit_set(monitor, monitor_ctrl_reg(chn), SOFT_RESET);
	reg_bit_clr(monitor, monitor_ctrl_reg(chn), SOFT_RESET);

	if (ahb) {
		monitor_reg_set_ahb(monitor, ip);
		reg_write(monitor, AHB_MON_INT_MASK, 0x00000000);
	} else {
		monitor_reg_set_axi(monitor, ip);
		reg_write(monitor, base + MONITOR_INT_MASK, 0x00000000);
	}

	/* start monitor */
	reg_bit_set(monitor, monitor_ctrl_reg(chn), FUNC_EN);

	if (ip->monitor_mode == MODE_MONITOR || ip->monitor_mode == MODE_MONITOR_ID) {
		ret = monitor_wait_drawbox(monitor);
		if (ret)
			goto stop;
		reg_bit_set(monitor, base + MONITOR_CTRL, CNT_LOCK);
		reg_bit_set(monitor, base + MONITOR_CTRL, CNT_CAPTURE);
		dev_info(monitor->dev, "channel %u\n", chn);
		dump_regs(monitor, axi_cnt_regs, ARRAY_SIZE(axi_cnt_regs), base);
		reg_bit_set(monitor, base + MONITOR_CTRL, CNT_CLEAR);
	}

	left = wait_for_completion_interruptible_timeout(&monitor->done_monitor, msecs_to_jiffies(10000));
	if (left > 0)
		return 0;
	ret = left;
	if (!left) {
		ret = -ETIMEDOUT;
		if (ip->monitor_mode == MODE_WATCH_ADDR || ip->monitor_mode == MODE_WATCH_ID)
			dump_chx_all_reg_value(monitor);
	}
stop:
	/* as the interrupt does: nothing of this run may end the next one */
	reg_bit_set(monitor, monitor_ctrl_reg(chn), SOFT_RESET);
	return ret;
}

static long monitor_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct jz_monitor *monitor = container_of(filp->private_data, struct jz_monitor, misc_dev);
	struct monitor_param iparam;
	long ret = 0;

	switch (cmd) {
	case IOCTL_MONITOR_START:
		if (copy_from_user(&iparam, (void __user *)arg, sizeof(iparam)))
			return -EFAULT;
		if (mutex_lock_interruptible(&monitor->mutex))
			return -ERESTARTSYS;
		ret = monitor_start(monitor, &iparam);
		mutex_unlock(&monitor->mutex);
		break;
	case IOCTL_MONITOR_BUF_LOCK:
		/* not under monitor->mutex: the one who unlocks must be able to get here */
		ret = wait_for_completion_interruptible_timeout(&monitor->done_buf, msecs_to_jiffies(2000));
		if (ret > 0)
			ret = 0;
		else if (!ret)
			ret = -ETIMEDOUT;
		break;
	case IOCTL_MONITOR_BUF_UNLOCK:
		/* a second unlock must not let two users in */
		mutex_lock(&monitor->buf_mutex);
		if (!completion_done(&monitor->done_buf))
			complete(&monitor->done_buf);
		mutex_unlock(&monitor->buf_mutex);
		break;
	default:
		ret = -ENOTTY;
		break;
	}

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

static irqreturn_t monitor_irq_handler(int irq, void *data)
{
	struct jz_monitor *monitor = data;
	unsigned int chn = monitor->chn;
	unsigned int base = chn * 0x100;
	unsigned int status;

	/* this is the result: the ioctl has no field for it */
	if (chn == MONITOR_AHB_CHN) {
		status = reg_read(monitor, AHB_MON_INT_STA);
		if (!status)
			return IRQ_NONE;
		dev_info(monitor->dev, "channel %u status 0x%08x, match master 0x%08x write 0x%08x read 0x%08x\n", chn,
			 status, reg_read(monitor, AHB_MON_WATCH_MATCH_MAS),
			 reg_read(monitor, AHB_MON_WATCH_MATCH_WADDR), reg_read(monitor, AHB_MON_WATCH_MATCH_RADDR));
		reg_write(monitor, AHB_MON_INT_CLR, status);
	} else {
		status = reg_read(monitor, base + MONITOR_INT_STA);
		if (!status)
			return IRQ_NONE;
		dev_info(monitor->dev, "channel %u status 0x%08x, match id 0x%08x write 0x%08x read 0x%08x\n", chn,
			 status, reg_read(monitor, base + MONITOR_WATCH_MATCH_WRID),
			 reg_read(monitor, base + MONITOR_WATCH_MATCH_WADDR),
			 reg_read(monitor, base + MONITOR_WATCH_MATCH_ARADDR));
		reg_write(monitor, base + MONITOR_INT_CLR, status);
	}

	reg_bit_set(monitor, monitor_ctrl_reg(chn), SOFT_RESET);
	if (status & 0x7f)
		complete(&monitor->done_monitor);

	return IRQ_HANDLED;
}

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
	monitor->chn = 2;

	mutex_init(&monitor->mutex);
	mutex_init(&monitor->buf_mutex);
	spin_lock_init(&monitor->lock);
	init_completion(&monitor->done_monitor);
	init_completion(&monitor->done_buf);
	complete(&monitor->done_buf);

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
	/* only to see whether it works; the region belongs to its own driver */
	monitor->drawbox = ioremap(DRAW_BOX_IOBASE, 4);
	if (!monitor->drawbox) {
		dev_err(&pdev->dev, "failed to remap the drawbox register\n");
		ret = -ENOMEM;
		goto err_drawbox;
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

	reg_bit_set(monitor, monitor_ctrl_reg(monitor->chn), SOFT_RESET);
	reg_bit_clr(monitor, monitor_ctrl_reg(monitor->chn), SOFT_RESET);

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

	return 0;

err_misc:
	free_irq(monitor->irq, monitor);
err_req_irq:
	clk_disable_unprepare(monitor->clk);
err_enable:
	clk_put(monitor->ahb0_gate);
err_get_ahb0:
	clk_put(monitor->clk);
err_get_clk:
	iounmap(monitor->drawbox);
err_drawbox:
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

	misc_deregister(&monitor->misc_dev);
	free_irq(monitor->irq, monitor);
	clk_disable_unprepare(monitor->clk);
	clk_put(monitor->ahb0_gate);
	clk_put(monitor->clk);
	iounmap(monitor->drawbox);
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
