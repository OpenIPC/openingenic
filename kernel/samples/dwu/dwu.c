/*
 * Copyright (c) 2015 Ingenic Semiconductor Co., Ltd.
 *              http://www.ingenic.com/
 *
 * Input file for Ingenic DWU driver
 *
 * This  program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 */

/*
 * The DDR watch unit guards one range of DDR addresses against up to four bus devices. IOCTL_DWU_START sets the range and
 * the devices and waits up to 8 seconds: 0 means a device touched the range (the address is in the kernel log),
 * ETIMEDOUT means none did.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/slab.h>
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
#include <linux/completion.h>
#include <soc/base.h>
#include <dt-bindings/interrupt-controller/mips-irq.h>
#include <dt-bindings/interrupt-controller/t40-irq.h>
#include "jz_dwu.h"
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc.h"
#endif

/* the first 8 interrupts are the processor's own */
#define DWU_IRQ		(IRQ_INTC_BASE + IRQ_DDR_DWU)

static const struct dwu_reg_struct jz_dwu_regs_name[] = {
	{"DWU_CTRL", DWU_CTRL},
	{"DWU_PROTECT_START_ADDR", DWU_PROTECT_START_ADDR},
	{"DWU_PROTECT_END_ADDR", DWU_PROTECT_END_ADDR},
	{"DWU_BAD_ADDR", DWU_BAD_ADDR},
	{"DWU_DEVICE0_CTRL", DWU_DEVICE0_CTRL},
	{"DWU_DEVICE1_CTRL", DWU_DEVICE1_CTRL},
	{"DWU_DEVICE2_CTRL", DWU_DEVICE2_CTRL},
	{"DWU_DEVICE3_CTRL", DWU_DEVICE3_CTRL},
	{"DWU_INT_CLR", DWU_INT_CLR},
	{"DWU_ERR_ADDR", DWU_ERR_ADDR},
	{"DWU_ERR_INFO", DWU_ERR_INFO},
};

static void reg_bit_set(struct jz_dwu *dwu, int offset, unsigned int bit)
{
	reg_write(dwu, offset, reg_read(dwu, offset) | bit);
}

static void reg_bit_clr(struct jz_dwu *dwu, int offset, unsigned int bit)
{
	reg_write(dwu, offset, reg_read(dwu, offset) & ~bit);
}

static void dwu_dump_regs(struct jz_dwu *dwu)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(jz_dwu_regs_name); i++)
		dev_dbg(dwu->dev, "%s: 0x%08x\n", jz_dwu_regs_name[i].name,
			reg_read(dwu, jz_dwu_regs_name[i].addr));
}

static void dwu_reset_reg(struct jz_dwu *dwu)
{
	reg_write(dwu, DWU_CTRL, 0x00000000);
	reg_write(dwu, DWU_PROTECT_START_ADDR, 0x00000000);
	reg_write(dwu, DWU_PROTECT_END_ADDR, 0x00000000);
	reg_write(dwu, DWU_BAD_ADDR, 0x00000000);
	reg_write(dwu, DWU_DEVICE0_CTRL, 0x00000000);
	reg_write(dwu, DWU_DEVICE1_CTRL, 0x00000000);
	reg_write(dwu, DWU_DEVICE2_CTRL, 0x00000000);
	reg_write(dwu, DWU_DEVICE3_CTRL, 0x00000000);
	reg_write(dwu, DWU_ERR_ADDR, 0x00000000);
}

static void dwu_reg_set(struct jz_dwu *dwu, const struct dwu_param *ip)
{
	const unsigned int flags = WR_FLAG | RD_FLAG;

	dev_dbg(dwu->dev, "ids %u %u %u %u, %u used, range 0x%08x-0x%08x, error address 0x%08x\n",
		ip->dwu_id0, ip->dwu_id1, ip->dwu_id2, ip->dwu_id3, ip->dwu_dev_num,
		ip->dwu_start_addr, ip->dwu_end_addr, ip->dwu_err_addr);

	if (ip->dwu_dev_num > 0)
		reg_write(dwu, DWU_DEVICE0_CTRL, (ip->dwu_id0 << DEVICE_NUM) | flags | DEVICE0_EN);
	if (ip->dwu_dev_num > 1)
		reg_write(dwu, DWU_DEVICE1_CTRL, (ip->dwu_id1 << DEVICE_NUM) | flags | DEVICE1_EN);
	if (ip->dwu_dev_num > 2)
		reg_write(dwu, DWU_DEVICE2_CTRL, (ip->dwu_id2 << DEVICE_NUM) | flags | DEVICE2_EN);
	if (ip->dwu_dev_num > 3)
		reg_write(dwu, DWU_DEVICE3_CTRL, (ip->dwu_id3 << DEVICE_NUM) | flags | DEVICE3_EN);

	reg_write(dwu, DWU_PROTECT_START_ADDR, ip->dwu_start_addr);
	reg_write(dwu, DWU_PROTECT_END_ADDR, ip->dwu_end_addr);
	reg_write(dwu, DWU_BAD_ADDR, ip->dwu_err_addr);
}

/* with dwu->lock held */
static void dwu_stop(struct jz_dwu *dwu)
{
	reg_bit_clr(dwu, DWU_CTRL, DWU_AXI_EN);
	reg_bit_clr(dwu, DWU_CTRL, DWU_AHB_EN);
	reg_bit_set(dwu, DWU_INT_CLR, INT_CLR);
	reg_write(dwu, DWU_LOCK, 0x00000001);
}

static int dwu_start(struct jz_dwu *dwu, const struct dwu_param *ip)
{
	unsigned long flags;
	long left;

	if (ip->dwu_dev_num > 4)
		return -EINVAL;

	spin_lock_irqsave(&dwu->lock, flags);
	dwu_reset_reg(dwu);
	/* open ddr lock can operation register */
	reg_write(dwu, DWU_LOCK, 0x00000000);
	dwu_reg_set(dwu, ip);
	reinit_completion(&dwu->done_dwu);

	/* start dwu */
	reg_bit_set(dwu, DWU_CTRL, DWU_AXI_EN);
	reg_bit_set(dwu, DWU_CTRL, DWU_AHB_EN);
	spin_unlock_irqrestore(&dwu->lock, flags);

	left = wait_for_completion_interruptible_timeout(&dwu->done_dwu, msecs_to_jiffies(8000));
	if (left > 0)
		return 0;

	dwu_dump_regs(dwu);
	spin_lock_irqsave(&dwu->lock, flags);
	dwu_stop(dwu);
	spin_unlock_irqrestore(&dwu->lock, flags);
	synchronize_irq(dwu->irq);	/* it must not end the next watch */

	return left ? left : -ETIMEDOUT;
}

static long dwu_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct jz_dwu *dwu = container_of(filp->private_data, struct jz_dwu, misc_dev);
	struct dwu_param iparam;
	long ret = 0;

	switch (cmd) {
	case IOCTL_DWU_START:
		if (copy_from_user(&iparam, (void __user *)arg, sizeof(iparam)))
			return -EFAULT;
		if (mutex_lock_interruptible(&dwu->mutex))
			return -ERESTARTSYS;
		ret = dwu_start(dwu, &iparam);
		mutex_unlock(&dwu->mutex);
		break;
	case IOCTL_DWU_BUF_LOCK:
		/* not under dwu->mutex: the one who unlocks must be able to get here */
		ret = wait_for_completion_interruptible_timeout(&dwu->done_buf, msecs_to_jiffies(2000));
		if (ret > 0)
			ret = 0;
		else if (!ret)
			ret = -ETIMEDOUT;
		break;
	case IOCTL_DWU_BUF_UNLOCK:
		/* a second unlock must not let two users in */
		mutex_lock(&dwu->buf_mutex);
		if (!completion_done(&dwu->done_buf))
			complete(&dwu->done_buf);
		mutex_unlock(&dwu->buf_mutex);
		break;
	default:
		ret = -ENOTTY;
		break;
	}

	return ret;
}

static int dwu_open(struct inode *inode, struct file *filp)
{
	return 0;
}

static int dwu_release(struct inode *inode, struct file *filp)
{
	return 0;
}

static const struct file_operations dwu_ops = {
	.owner = THIS_MODULE,
	.open = dwu_open,
	.release = dwu_release,
	.unlocked_ioctl = dwu_ioctl,
};

static irqreturn_t dwu_irq_handler(int irq, void *data)
{
	struct jz_dwu *dwu = data;
	unsigned int status, err_addr, err_info;

	spin_lock(&dwu->lock);
	status = reg_read(dwu, DWU_INT_REG);
	err_addr = reg_read(dwu, DWU_ERR_ADDR);
	err_info = reg_read(dwu, DWU_ERR_INFO);
	reg_write(dwu, DWU_INT_CLR, status);
	dwu_stop(dwu);
	spin_unlock(&dwu->lock);

	/* this is the result: the ioctl has no field for it */
	dev_info(dwu->dev, "err_addr = 0x%08x err_info = 0x%08x status = 0x%08x\n", err_addr, err_info, status);
	complete(&dwu->done_dwu);

	return IRQ_HANDLED;
}

static int dwu_probe(struct platform_device *pdev)
{
	struct jz_dwu *dwu;
	struct resource *res;
	int ret;

	dwu = kzalloc(sizeof(*dwu), GFP_KERNEL);
	if (!dwu)
		return -ENOMEM;

	strlcpy(dwu->name, "dwu", sizeof(dwu->name));
	dwu->misc_dev.minor = MISC_DYNAMIC_MINOR;
	dwu->misc_dev.name = dwu->name;
	dwu->misc_dev.fops = &dwu_ops;
	dwu->dev = &pdev->dev;

	mutex_init(&dwu->mutex);
	mutex_init(&dwu->buf_mutex);
	spin_lock_init(&dwu->lock);
	init_completion(&dwu->done_dwu);
	init_completion(&dwu->done_buf);
	complete(&dwu->done_buf);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res) {
		dev_err(&pdev->dev, "failed to get dev resources\n");
		ret = -EINVAL;
		goto err_get_res;
	}
	dwu->res = request_mem_region(res->start, resource_size(res), pdev->name);
	if (!dwu->res) {
		dev_err(&pdev->dev, "failed to request regs memory region\n");
		ret = -EBUSY;
		goto err_get_res;
	}
	dwu->iomem = ioremap(dwu->res->start, resource_size(dwu->res));
	if (!dwu->iomem) {
		dev_err(&pdev->dev, "failed to remap regs memory region\n");
		ret = -ENOMEM;
		goto err_ioremap;
	}

	/*
	 * The unit is part of the DDR controller, whose clock (gate_ddr) runs as long as the memory does. The driver must not
	 * count it: if nobody else does, giving it back would stop the memory.
	 */
	dwu_reset_reg(dwu);

	dwu->irq = platform_get_irq(pdev, 0);
	if (dwu->irq <= 0) {
		dev_err(&pdev->dev, "get irq failed\n");
		ret = -EINVAL;
		goto err_req_irq;
	}
	/* the handler can't tell whether the unit raised the interrupt, so it can't share it */
	ret = request_irq(dwu->irq, dwu_irq_handler, 0, dwu->name, dwu);
	if (ret) {
		dev_err(&pdev->dev, "request irq failed\n");
		goto err_req_irq;
	}

	platform_set_drvdata(pdev, dwu);
	ret = misc_register(&dwu->misc_dev);
	if (ret) {
		dev_err(&pdev->dev, "register misc device failed!\n");
		goto err_misc;
	}

	return 0;

err_misc:
	free_irq(dwu->irq, dwu);
err_req_irq:
	iounmap(dwu->iomem);
err_ioremap:
	release_mem_region(dwu->res->start, resource_size(dwu->res));
err_get_res:
	kfree(dwu);

	return ret;
}

static int dwu_remove(struct platform_device *pdev)
{
	struct jz_dwu *dwu = platform_get_drvdata(pdev);

	misc_deregister(&dwu->misc_dev);
	free_irq(dwu->irq, dwu);
	iounmap(dwu->iomem);
	release_mem_region(dwu->res->start, resource_size(dwu->res));
	kfree(dwu);

	return 0;
}

static void dwu_device_release(struct device *dev)
{
}

static struct platform_driver jz_dwu_driver = {
	.probe	= dwu_probe,
	.remove = dwu_remove,
	.driver = {
		.name = "jz-dwu",
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,	/* an open file must not lose its device */
	},
};

static struct resource jz_dwu_resources[] = {
	[0] = {
		.start  = DDRC_IOBASE,
		.end    = DDRC_IOBASE + 0x8000 - 1,
		.flags  = IORESOURCE_MEM,
	},
	[1] = {
		.start  = DWU_IRQ,
		.end    = DWU_IRQ,
		.flags  = IORESOURCE_IRQ,
	},
};

static struct platform_device jz_dwu_device = {
	.name   = "jz-dwu",
	.id = 0,
	.dev = {
		.release = dwu_device_release,
	},
	.resource   = jz_dwu_resources,
	.num_resources  = ARRAY_SIZE(jz_dwu_resources),
};

static int __init dwudev_init(void)
{
	int ret;

	ret = platform_device_register(&jz_dwu_device);
	if (ret)
		return ret;
	ret = platform_driver_register(&jz_dwu_driver);
	if (ret)
		platform_device_unregister(&jz_dwu_device);
	return ret;
}

static void __exit dwudev_exit(void)
{
	platform_driver_unregister(&jz_dwu_driver);
	platform_device_unregister(&jz_dwu_device);
}

module_init(dwudev_init);
module_exit(dwudev_exit);

MODULE_DESCRIPTION("JZ DWU driver");
MODULE_AUTHOR("jiansheng.zhang <jiansheng.zhang@ingenic.com>");
MODULE_LICENSE("GPL");
