/*
 * Cryptographic API.
 *
 * Copyright (c) 2016 Ingenic Corporation
 * Author: Elvis Wang <huan.wang@ingenic.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as published
 * by the Free Software Foundation.
 *
 */

#include <linux/err.h>
#include <linux/module.h>
#include <linux/init.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/clk.h>
#include <linux/platform_device.h>
#include <linux/scatterlist.h>
#include <linux/io.h>
#include <linux/crypto.h>
#include <linux/interrupt.h>
#include <crypto/scatterwalk.h>
#include <linux/proc_fs.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/jiffies.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <soc/base.h>
#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
#include <dt-bindings/interrupt-controller/mips-irq.h>
#endif
#if defined(CONFIG_SOC_T41)
#include <dt-bindings/interrupt-controller/t41-irq.h>
#elif defined(CONFIG_SOC_T40)
#include <dt-bindings/interrupt-controller/t40-irq.h>
#else
#include <soc/irq.h>
#endif
#include "jz-dtrng.h"
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc.h"
#endif
#define SBUFF_SIZE		128
#ifdef DEBUG
#define dtrng_debug(format, ...) {printk(format, ## __VA_ARGS__);}
#else
#define dtrng_debug(format, ...) do{ } while(0)
#endif

static int dtrng_release(struct inode *inode, struct file *file)
{
	struct miscdevice *dev = file->private_data;
	dtrng_operation_t *dtrng = miscdev_to_dtrngops(dev);
	clear_bit(0, &dtrng->opened);
	return 0;
}

static ssize_t dtrng_read(struct file *file, char __user * buffer, size_t count, loff_t * ppos)
{
	return 0;
}

static ssize_t dtrng_write(struct file *file, const char __user * buffer, size_t count, loff_t * ppos)
{
	return 0;
}

static int dtrng_open(struct inode *inode, struct file *file)
{
	struct miscdevice *dev = file->private_data;
	dtrng_operation_t *dtrng = miscdev_to_dtrngops(dev);
	if (test_and_set_bit(0, &dtrng->opened)) {
		printk("dtrng driver is busy,can't open again!\n");
		return -EBUSY;
	}
	return 0;

}

#define DTRNG_TIMEOUT	msecs_to_jiffies(1000)

/*
 * The number register takes in one new bit after the other, from zero when the generator is switched on, and the ready
 * bit stays set meanwhile.  Without a wait a number would be mostly zeros or share its bits with the one before.
 */
#define DTRNG_FILL_US	50

static int dtrng_read_number(dtrng_operation_t *dtrng)
{
	unsigned long end = jiffies + DTRNG_TIMEOUT;

	while (!(dtrng_reg_read(dtrng, DTRNG_STAT) & 0x1)) {
		if (time_after(jiffies, end) && !(dtrng_reg_read(dtrng, DTRNG_STAT) & 0x1))
			return -ETIMEDOUT;
		cpu_relax();
	}
	usleep_range(DTRNG_FILL_US, 2 * DTRNG_FILL_US);

	dtrng->random[0] = dtrng_reg_read(dtrng, DTRNG_RANDOMNUM);
	return 0;
}

/* both are called with the lock held */
static int dtrng_cpu_get_random(dtrng_operation_t *dtrng)
{
	unsigned int reg;

	reg = dtrng_reg_read(dtrng, DTRNG_CFG);
	reg |= 8 << 1 | 1 << 11 | 1 << 0 | (dtrng->random[0]<<16);//div_num = 8, mask irq, enable dtrng
	dtrng_reg_write(dtrng, DTRNG_CFG, reg);

	return dtrng_read_number(dtrng);
}

static int dtrng_irqmode_random(dtrng_operation_t *dtrng)
{
	unsigned int reg;
	int ret;

	/* an interrupt left over from before must not end this wait: the caller would get no random number */
	init_completion(&dtrng->dtrng_complete);
	dtrng_bit_clr(dtrng, 0x0, 11);   // no mask
	reg = dtrng_reg_read(dtrng, DTRNG_CFG);
	reg |= 8 << 1 | 1 << 0 | (dtrng->random[0]<<16);//div_num = 8, not mask irq, enable dtrng
	dtrng_reg_write(dtrng, DTRNG_CFG, reg);

	if (!wait_for_completion_timeout(&dtrng->dtrng_complete, DTRNG_TIMEOUT)) {
		dtrng_bit_set(dtrng, 0x0, 11);
		synchronize_irq(dtrng->irq);
		dtrng_bit_clr(dtrng, 0x0, 0);//disable dtrng
		return -ETIMEDOUT;
	}
	ret = dtrng_read_number(dtrng);
	dtrng_bit_clr(dtrng, 0x0, 0);//disable dtrng
	return ret;
}

static long dtrng_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct miscdevice *dev = file->private_data;
	dtrng_operation_t *dtrng = miscdev_to_dtrngops(dev);
	void __user *argp  = (void __user *)arg;
	int ret = 0;

	switch(cmd) {
	case IOCTL_DTRNG_CPU_GET_RANDOM:
	case IOCTL_DTRNG_DMA_GET_RANDOM:
		mutex_lock(&dtrng->lock);
		if (copy_from_user(dtrng->random, argp, sizeof(unsigned int)))
			ret = -EFAULT;
		else if (cmd == IOCTL_DTRNG_CPU_GET_RANDOM)
			ret = dtrng_cpu_get_random(dtrng);
		else
			ret = dtrng_irqmode_random(dtrng);
		if (!ret && copy_to_user(argp, dtrng->random, sizeof(unsigned int)))
			ret = -EFAULT;
		mutex_unlock(&dtrng->lock);
		break;
	case IOCTL_DTRNG_GET_CNT:
		break;
	default:
		ret = -ENOTTY;
		break;
	}
	return ret;
}

static irqreturn_t dtrng_ope_irq_handler(int irq, void *data)
{
	dtrng_operation_t *dtrng = data;

	if (dtrng_reg_read(dtrng, DTRNG_CFG) & (1 << 11))
		return IRQ_NONE;

	dtrng_bit_set(dtrng, 0x0, 12);//clear interrupt
	dtrng_bit_set(dtrng, 0x0, 11);//mask the interrupt
	dtrng_bit_clr(dtrng, 0x0, 12);//normal work
	complete(&dtrng->dtrng_complete);
	return IRQ_HANDLED;
}

const struct file_operations dtrng_fops = {
	.owner = THIS_MODULE,
	.read = dtrng_read,
	.write = dtrng_write,
	.open = dtrng_open,
	.unlocked_ioctl = dtrng_ioctl,
	.release = dtrng_release,
};

dtrng_operation_t *dtrng_g = NULL;
static ssize_t dtrng_proc_read(struct file *filp, char __user * buff, size_t len, loff_t * offset)
{
	ssize_t ret;

	mutex_lock(&dtrng_g->lock);
	ret = simple_read_from_buffer(buff, len, offset, dtrng_g->sbuff, strlen(dtrng_g->sbuff));
	mutex_unlock(&dtrng_g->lock);
	return ret;
}

//echo 0/1 10000 > /proc/dtrng/jz_dtrng: irq or cpu mode, how many numbers, seed
static ssize_t dtrng_proc_write(struct file *filp, const char __user * buff, size_t len, loff_t * offset)
{
	unsigned int control[3] = {0};
	char *p = dtrng_g->sbuff;
	int ret = 0;
	unsigned int i;

	len = min_t(size_t, len, SBUFF_SIZE - 1);
	mutex_lock(&dtrng_g->lock);
	memset(dtrng_g->sbuff, 0, SBUFF_SIZE);
	if (copy_from_user(dtrng_g->sbuff, buff, len)) {
		mutex_unlock(&dtrng_g->lock);
		return -EFAULT;
	}
	for (i = 0; i < 3; i++) {
		control[i] = simple_strtoul(p, &p, 0);
		if (*p == ' ')
			p++;
	}
	mutex_unlock(&dtrng_g->lock);

	for (i = 0; i < control[1] && control[0] <= 1 && !ret; i++) {
		if (signal_pending(current)) {
			ret = -EINTR;
			break;
		}
		/* not for the whole loop: others want numbers, too */
		mutex_lock(&dtrng_g->lock);
		dtrng_g->random[0] = control[2];
		ret = control[0] ? dtrng_cpu_get_random(dtrng_g) : dtrng_irqmode_random(dtrng_g);
		if (!ret)
			printk("random:	0x%08x\n", dtrng_g->random[0]);
		mutex_unlock(&dtrng_g->lock);
	}
	if (control[0] == 1) {
		mutex_lock(&dtrng_g->lock);
		dtrng_bit_set(dtrng_g, 0x0, 12);//clear interrupt
		dtrng_bit_clr(dtrng_g, 0x0, 12);//dtrng normal work
		dtrng_bit_clr(dtrng_g, 0x0, 0);//diable dirng
		mutex_unlock(&dtrng_g->lock);
	}
	return ret ? ret : len;
}

const struct file_operations dtrng_devices_fileops = {
	.owner		= THIS_MODULE,
	.read		= dtrng_proc_read,
	.write		= dtrng_proc_write,
};

static struct proc_dir_entry *proc_dtrng_dir = NULL;
static struct proc_dir_entry *entry = NULL;

static int jz_dtrng_probe(struct platform_device *pdev)
{
	int ret = 0;
	dtrng_operation_t *dtrng_ope = (dtrng_operation_t *)kzalloc(sizeof(dtrng_operation_t), GFP_KERNEL);
	if (!dtrng_ope) {
		dev_err(&pdev->dev, "alloc dtrng mem_region failed!\n");
		return -ENOMEM;
	}
	dtrng_ope->dev = &pdev->dev;
	dtrng_g = dtrng_ope;
	mutex_init(&dtrng_ope->lock);
	init_completion(&dtrng_ope->dtrng_complete);
	sprintf(dtrng_ope->name, "jz-dtrng");
	dtrng_ope->res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!dtrng_ope->res) {
		dev_err(&pdev->dev, "failed to get dev resources\n");
		ret = -EINVAL;
		goto failed_get_mem;
	}

	dtrng_ope->res = request_mem_region(dtrng_ope->res->start,
			dtrng_ope->res->end - dtrng_ope->res->start + 1,
			pdev->name);
	if (!dtrng_ope->res) {
		dev_err(&pdev->dev, "failed to request regs memory region\n");
		ret = -EINVAL;
		goto failed_req_region;
	}

	dtrng_ope->iomem = ioremap(dtrng_ope->res->start, resource_size(dtrng_ope->res));
	if (!dtrng_ope->iomem) {
		dev_err(&pdev->dev, "failed to remap regs memory region\n");
		ret = -EINVAL;
		goto failed_iomap;
	}
	dtrng_debug("%s, dtrng iomem is :0x%08x\n", __func__, (unsigned int)dtrng_ope->iomem);

#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
	dtrng_ope->clk = clk_get(dtrng_ope->dev, "gate_dtrng");
	if (IS_ERR(dtrng_ope->clk)) {
		dev_err(&pdev->dev, "dtrng clk get failed!\n");
		ret = -EINVAL;
		goto failed_clk;
	}

	ret = clk_prepare_enable(dtrng_ope->clk);
	if (ret) {
		dev_err(&pdev->dev, "dtrng clk enable failed!\n");
		clk_put(dtrng_ope->clk);
		goto failed_clk;
	}
#else
	dtrng_ope->clk = clk_get(dtrng_ope->dev, "dtrng");
	if (IS_ERR(dtrng_ope->clk)) {
		dev_err(&pdev->dev, "dtrng clk get failed!\n");
		ret = -EINVAL;
		goto failed_clk;
	}

	ret = clk_enable(dtrng_ope->clk);
	if (ret) {
		dev_err(&pdev->dev, "dtrng clk enable failed!\n");
		clk_put(dtrng_ope->clk);
		goto failed_clk;
	}

#endif
	platform_set_drvdata(pdev,dtrng_ope);

	dtrng_ope->sbuff = kzalloc(SBUFF_SIZE, GFP_KERNEL);
	if(!dtrng_ope->sbuff){
		ret = -ENOMEM;
		goto failed_alloc_buf;
	}
	dtrng_ope->irq = platform_get_irq(pdev, 0);
	if (request_irq(dtrng_ope->irq, dtrng_ope_irq_handler, IRQF_SHARED, dtrng_ope->name, dtrng_ope)) {
		dev_err(&pdev->dev, "request irq failed\n");
		ret = -EINVAL;
		goto failed_get_irq;
	}
	dtrng_debug("%s, dtrng irq is : %d\n",__func__, dtrng_ope->irq);

	proc_dtrng_dir = proc_mkdir("dtrng", NULL);
	if (!proc_dtrng_dir){
		ret = -ENOMEM;
		goto failed_mkdir_dtrng;
	}

	entry = proc_create("jz_dtrng", 0, proc_dtrng_dir,&dtrng_devices_fileops);
	if (!entry) {
		printk("%s: create proc_create error!\n", __func__);
		ret = -EINVAL;
		goto failed_create_dtrng;
	}

	dtrng_ope->dtrng_dev.minor = MISC_DYNAMIC_MINOR;
	dtrng_ope->dtrng_dev.fops = &dtrng_fops;
	dtrng_ope->dtrng_dev.name = "dtrng";

	ret = misc_register(&dtrng_ope->dtrng_dev);
	if(ret) {
		dev_err(&pdev->dev,"request misc device failed!\n");
		ret = -EINVAL;
		goto failed_misc_register;
	}
	dtrng_debug("%s: probe() done\n", __func__);
	return 0;
failed_misc_register:
	proc_remove(entry);
failed_create_dtrng:
	proc_remove(proc_dtrng_dir);
failed_mkdir_dtrng:
	free_irq(dtrng_ope->irq, dtrng_ope);
failed_get_irq:
	kfree(dtrng_ope->sbuff);
failed_alloc_buf:
#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
	clk_disable_unprepare(dtrng_ope->clk);
#else
	clk_disable(dtrng_ope->clk);
#endif
	clk_put(dtrng_ope->clk);
failed_clk:
	iounmap(dtrng_ope->iomem);
failed_iomap:
	release_mem_region(dtrng_ope->res->start, dtrng_ope->res->end - dtrng_ope->res->start + 1);
failed_req_region:
failed_get_mem:
	kfree(dtrng_ope);
	return ret;
}

static int jz_dtrng_remove(struct platform_device *pdev)
{
	struct dtrng_operation *dtrng_ope = platform_get_drvdata(pdev);
	misc_deregister(&dtrng_ope->dtrng_dev);
	proc_remove(entry);
	proc_remove(proc_dtrng_dir);
	dtrng_bit_set(dtrng_ope, 0x0, 11);//mask the interrupt
	free_irq(dtrng_ope->irq, dtrng_ope);
#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
	clk_disable_unprepare(dtrng_ope->clk);
#else
	clk_disable(dtrng_ope->clk);
#endif
	clk_put(dtrng_ope->clk);
	iounmap(dtrng_ope->iomem);
	release_mem_region(dtrng_ope->res->start, resource_size(dtrng_ope->res));
	kfree(dtrng_ope->sbuff);
	kfree(dtrng_ope);
	return 0;
}

static void platform_dtrng_release(struct device *dev)
{
	return ;
}

static struct resource jz_dtrng_resources[] = {
	[0] = {
		.start  = DTRNG_IOBASE,
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
		/* less than in the device tree: the kernel would forget that its own driver has the registers */
		.end    = DTRNG_IOBASE + 0xb,
#else
		.end    = DTRNG_IOBASE + 0x20,
#endif
		.flags  = IORESOURCE_MEM,
	},
#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
	[1] = {
		.start  = IRQ_INTC_BASE + IRQ_DTRNG,
		.end    = IRQ_INTC_BASE + IRQ_DTRNG,
		.flags  = IORESOURCE_IRQ,
	},
#else
	[1] = {
		.start  = IRQ_DTRNG,
		.end    = IRQ_DTRNG,
		.flags  = IORESOURCE_IRQ,
	},
#endif
};

struct platform_device jz_dtrng_device = {
	.name = "jz-dtrng",
	.id = 0,
	.resource = jz_dtrng_resources,
	.dev = {
		.release = platform_dtrng_release,
	},
	.num_resources = ARRAY_SIZE(jz_dtrng_resources),
};

static struct platform_driver jz_dtrng_driver = {
	.probe	= jz_dtrng_probe,
	.remove	= jz_dtrng_remove,
	.driver	= {
		.name	= "jz-dtrng",
		.owner	= THIS_MODULE,
		.suppress_bind_attrs = true,	/* an open file must not lose its device */
	},
};

static int __init jz_dtrng_mod_init(void)
{
	int ret = 0;
	dtrng_debug("loading %s driver\n", "jz-dtrng");
	ret = platform_device_register(&jz_dtrng_device);
	if(ret){
		printk("Failed to insmod dtrng device!!!\n");
		return ret;
	}
	ret = platform_driver_register(&jz_dtrng_driver);
	if (!ret && !jz_dtrng_device.dev.driver) {	/* the probe failed and has said why */
		platform_driver_unregister(&jz_dtrng_driver);
		ret = -ENODEV;
	}
	if (ret)
		platform_device_unregister(&jz_dtrng_device);
	return ret;
}

static void __exit jz_dtrng_mod_exit(void)
{
	platform_device_unregister(&jz_dtrng_device);
	platform_driver_unregister(&jz_dtrng_driver);
}

module_init(jz_dtrng_mod_init);
module_exit(jz_dtrng_mod_exit);

MODULE_DESCRIPTION("Ingenic DTRNG hw support.");
MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Elvis Wang");
