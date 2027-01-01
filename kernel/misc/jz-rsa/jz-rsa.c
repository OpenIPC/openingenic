/*
 * Cryptographic API.
 *
 * Support for Tseries RSA HW.
 *
 * Copyright (c) 2020 Ingenic Corporation
 * Author: Weijie Xu <weijie.xu@ingenic.com>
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
#include <linux/version.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/clk.h>
#include <linux/platform_device.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <soc/base.h>
#include "jz-rsa.h"
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc.h"
#endif

#ifndef RSA_IOBASE	/* missing in the kernel headers of T31 */
#define RSA_IOBASE	0x134c0000
#endif

#define RSA_CLOCK	400000000	/* at most 500 MHz */
#define RSA_TIMEOUT	msecs_to_jiffies(1000)

static int rsa_open(struct inode *inode, struct file *filp)
{
	struct rsa_operation *rsa = miscdev_to_rsaops(filp->private_data);

	if (test_and_set_bit(0, &rsa->opened)) {
		printk("RSA driver is busy,can't open again!\n");
		return -EBUSY;
	}
	return 0;
}

static int rsa_release(struct inode *inode, struct file *filp)
{
	struct rsa_operation *rsa = miscdev_to_rsaops(filp->private_data);

	clear_bit(0, &rsa->opened);
	return 0;
}

static int rsa_wait(struct rsa_operation *rsa, unsigned int bit, unsigned int value)
{
	unsigned long end = jiffies + RSA_TIMEOUT;

	while ((rsa_reg_read(rsa, RSAC) & bit) != value) {
		if (time_after(jiffies, end) && (rsa_reg_read(rsa, RSAC) & bit) != value) {
			printk("rsa: timeout, RSAC = 0x%08x\n", rsa_reg_read(rsa, RSAC));
			return -ETIMEDOUT;
		}
		usleep_range(20, 50);
	}
	return 0;
}

static int rsa_run(struct rsa_operation *rsa, int words)
{
	int ret, i;

	rsa_bit_clr(rsa, RSAC, RSAC_EN);
	rsa_bit_set(rsa, RSAC, RSAC_EN);
	if (words == RSA_MAX_WORDS)
		rsa_bit_set(rsa, RSAC, RSAC_2048);
	else
		rsa_bit_clr(rsa, RSAC, RSAC_2048);

	for (i = 0; i < words; i++)
		rsa_reg_write(rsa, RSAE, rsa->key[i]);
	for (i = 0; i < words; i++)
		rsa_reg_write(rsa, RSAN, rsa->n[i]);
	for (i = 0; i < words; i++)
		rsa_reg_write(rsa, RSAM, rsa->data[i]);

	rsa_bit_set(rsa, RSAC, RSAC_PRES);
	ret = rsa_wait(rsa, RSAC_PRED, RSAC_PRED);
	if (!ret) {
		rsa_bit_set(rsa, RSAC, RSAC_PROS);
		ret = rsa_wait(rsa, RSAC_PROD, RSAC_PROD);
	}
	for (i = 0; i < words && !ret; i++) {
		ret = rsa_wait(rsa, RSAC_EMPTY, 0);
		if (!ret)
			rsa->data[words - i - 1] = swab32(rsa_reg_read(rsa, RSAP));
	}

	rsa_reg_write(rsa, RSAC, RSAC_DONE);
	rsa_reg_write(rsa, RSAC, RSAC_DEFAULT);
	return ret;
}

static int rsa_enc_dec(struct rsa_operation *rsa, struct rsa_data *para)
{
	unsigned int size = para->rsa_mode / 8;
	int ret;

	if (para->rsa_mode != 1024 && para->rsa_mode != 2048) {
		printk("rsa unsupport this mode!!!\n");
		return -EPERM;
	}
	if (copy_from_user(rsa->key, (void __user *)para->e_or_d, size) ||
	    copy_from_user(rsa->n, (void __user *)para->n, size) ||
	    copy_from_user(rsa->data, (void __user *)para->input, size))
		ret = -EFAULT;
	else
		ret = rsa_run(rsa, size / 4);
	memset(rsa->key, 0, sizeof(rsa->key));
	if (!ret && copy_to_user((void __user *)para->output, rsa->data, size))
		ret = -EFAULT;
	memset(rsa->data, 0, sizeof(rsa->data));
	return ret;
}

static long rsa_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct rsa_operation *rsa = miscdev_to_rsaops(filp->private_data);
	struct rsa_data para;
	int ret;

	if (cmd != IOCTL_RSA_ENC_DEC)
		return -ENOTTY;
	if (copy_from_user(&para, (void __user *)arg, sizeof(para)))
		return -EFAULT;

	mutex_lock(&rsa->lock);
	ret = rsa_enc_dec(rsa, &para);
	mutex_unlock(&rsa->lock);
	return ret;
}

static const struct file_operations rsa_fops = {
	.owner = THIS_MODULE,
	.open = rsa_open,
	.unlocked_ioctl = rsa_ioctl,
	.release = rsa_release,
};

#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
static int rsa_clk_get(struct rsa_operation *rsa)
{
	struct clk *mux, *mpll;
	int ret;

	rsa->clk = clk_get(rsa->dev, "gate_rsa");
	if (IS_ERR(rsa->clk))
		return PTR_ERR(rsa->clk);
	rsa->divclk = clk_get(rsa->dev, "div_rsa");
	if (IS_ERR(rsa->divclk)) {
		ret = PTR_ERR(rsa->divclk);
		goto put_clk;
	}

	mux = clk_get(rsa->dev, "mux_rsa");
	mpll = clk_get(NULL, "mpll");
	if (IS_ERR(mux) || IS_ERR(mpll) || clk_set_parent(mux, mpll))
		dev_err(rsa->dev, "rsa clk set parent failed!\n");
	if (!IS_ERR(mpll))
		clk_put(mpll);
	if (!IS_ERR(mux))
		clk_put(mux);

	ret = clk_set_rate(rsa->divclk, RSA_CLOCK);
	if (ret)
		goto put_div;
	ret = clk_prepare_enable(rsa->divclk);
	if (ret)
		goto put_div;
	ret = clk_prepare_enable(rsa->clk);
	if (!ret)
		return 0;

	clk_disable_unprepare(rsa->divclk);
put_div:
	clk_put(rsa->divclk);
put_clk:
	clk_put(rsa->clk);
	return ret;
}

static void rsa_clk_put(struct rsa_operation *rsa)
{
	clk_disable_unprepare(rsa->clk);
	clk_disable_unprepare(rsa->divclk);
	clk_put(rsa->clk);
	clk_put(rsa->divclk);
}
#else
static int rsa_clk_get(struct rsa_operation *rsa)
{
	int ret;

	rsa->clk = clk_get(rsa->dev, "rsa");
	if (IS_ERR(rsa->clk))
		return PTR_ERR(rsa->clk);
	rsa->divclk = clk_get(rsa->dev, "cgu_rsa");
	if (IS_ERR(rsa->divclk)) {
		ret = PTR_ERR(rsa->divclk);
		goto put_clk;
	}

	ret = clk_set_rate(rsa->divclk, RSA_CLOCK);
	if (ret)
		goto put_div;
	/* The kernel of T31 has "rsa" below the bus clock, so that it does not switch this one on by itself. */
	ret = clk_enable(rsa->divclk);
	if (ret)
		goto put_div;
	ret = clk_enable(rsa->clk);
	if (!ret)
		return 0;

	clk_disable(rsa->divclk);
put_div:
	clk_put(rsa->divclk);
put_clk:
	clk_put(rsa->clk);
	return ret;
}

static void rsa_clk_put(struct rsa_operation *rsa)
{
	clk_disable(rsa->clk);
	clk_disable(rsa->divclk);
	clk_put(rsa->clk);
	clk_put(rsa->divclk);
}
#endif

static int jz_rsa_probe(struct platform_device *pdev)
{
	struct rsa_operation *rsa;
	struct resource *res;
	int ret;

	rsa = kzalloc(sizeof(*rsa), GFP_KERNEL);
	if (!rsa)
		return -ENOMEM;
	rsa->dev = &pdev->dev;
	mutex_init(&rsa->lock);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res) {
		dev_err(&pdev->dev, "failed to get dev io resources\n");
		ret = -EINVAL;
		goto failed_region;
	}
	rsa->io_res = request_mem_region(res->start, resource_size(res), pdev->name);
	if (!rsa->io_res) {
		dev_err(&pdev->dev, "failed to request rsa regs memory region\n");
		ret = -EBUSY;
		goto failed_region;
	}
	rsa->iomem = ioremap(rsa->io_res->start, resource_size(rsa->io_res));
	if (!rsa->iomem) {
		dev_err(&pdev->dev, "failed to remap regs memory region\n");
		ret = -ENOMEM;
		goto failed_iomap;
	}
	ret = rsa_clk_get(rsa);
	if (ret) {
		dev_err(&pdev->dev, "rsa clk set failed!\n");
		goto failed_clk;
	}

	platform_set_drvdata(pdev, rsa);
	rsa->rsa_dev.minor = MISC_DYNAMIC_MINOR;
	rsa->rsa_dev.fops = &rsa_fops;
	rsa->rsa_dev.name = "rsa";
	ret = misc_register(&rsa->rsa_dev);
	if (ret) {
		dev_err(&pdev->dev, "request misc device failed!\n");
		goto failed_misc;
	}
	return 0;

failed_misc:
	rsa_clk_put(rsa);
failed_clk:
	iounmap(rsa->iomem);
failed_iomap:
	release_mem_region(rsa->io_res->start, resource_size(rsa->io_res));
failed_region:
	kfree(rsa);
	return ret;
}

static int jz_rsa_remove(struct platform_device *pdev)
{
	struct rsa_operation *rsa = platform_get_drvdata(pdev);

	misc_deregister(&rsa->rsa_dev);
	rsa_clk_put(rsa);
	iounmap(rsa->iomem);
	release_mem_region(rsa->io_res->start, resource_size(rsa->io_res));
	kfree(rsa);
	return 0;
}

static void platform_rsa_release(struct device *dev)
{
}

static struct platform_driver jz_rsa_driver = {
	.probe = jz_rsa_probe,
	.remove = jz_rsa_remove,
	.driver = {
		.name = "jz-rsa",
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,	/* an open file must not lose its device */
	},
};

static struct resource jz_rsa_resources[] = {
	[0] = {
		.start  = RSA_IOBASE,
		.end    = RSA_IOBASE + 0x13,
		.flags  = IORESOURCE_MEM,
	},
};

static struct platform_device jz_rsa_device = {
	.name   = "jz-rsa",
	.id = 0,
	.resource   = jz_rsa_resources,
	.dev = {
		.release = platform_rsa_release,
	},
	.num_resources  = ARRAY_SIZE(jz_rsa_resources),
};

static int __init jz_rsa_mod_init(void)
{
	int ret;

	ret = platform_device_register(&jz_rsa_device);
	if (ret) {
		printk("Failed to insmod rsa device driver!!!\n");
		return ret;
	}
	ret = platform_driver_register(&jz_rsa_driver);
	if (!ret && !jz_rsa_device.dev.driver) {	/* the probe failed and has said why */
		platform_driver_unregister(&jz_rsa_driver);
		ret = -ENODEV;
	}
	if (ret)
		platform_device_unregister(&jz_rsa_device);
	return ret;
}

static void __exit jz_rsa_mod_exit(void)
{
	platform_driver_unregister(&jz_rsa_driver);
	platform_device_unregister(&jz_rsa_device);
}

module_init(jz_rsa_mod_init);
module_exit(jz_rsa_mod_exit);

MODULE_DESCRIPTION("Ingenic RSA hw support");
MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Weijie Xu");
