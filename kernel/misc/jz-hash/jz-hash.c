/*
 * Cryptographic API.
 *
 * Support for Tseries HASH HW.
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
#include <linux/clk.h>
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/interrupt.h>
#include <linux/completion.h>
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <soc/base.h>
#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
#include <dt-bindings/interrupt-controller/mips-irq.h>
#ifdef CONFIG_SOC_T41
#include <dt-bindings/interrupt-controller/t41-irq.h>
#else
#include <dt-bindings/interrupt-controller/t40-irq.h>
#endif
#define HASH_IRQ	(IRQ_INTC_BASE + IRQ_HASH)
#define HASH_CLK	"gate_hash"
#else
#include <soc/irq.h>
#define HASH_IRQ	IRQ_HASH
#define HASH_CLK	"hash"
#endif
#include "jz-hash.h"
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc.h"
#endif

#define HASH_TIMEOUT	msecs_to_jiffies(1000)
#define HASH_MAX_WORDS	16

/*
 * The DMA of T31's engine fails on most messages of more than one block: the digest is wrong or the engine never
 * finishes, with Ingenic's driver too.  Words written by the CPU are always taken correctly.
 */
#ifdef CONFIG_SOC_T31
#define HASH_BY_CPU	1
#else
#define HASH_BY_CPU	0
#endif

static int hash_open(struct inode *inode, struct file *filp)
{
	struct hash_operation *hash = miscdev_to_hashops(filp->private_data);

	if (test_and_set_bit(0, &hash->opened)) {
		printk("HASH driver is busy,can't open again!\n");
		return -EBUSY;
	}
	return 0;
}

static int hash_release(struct inode *inode, struct file *filp)
{
	struct hash_operation *hash = miscdev_to_hashops(filp->private_data);

	clear_bit(0, &hash->opened);
	return 0;
}

static int hash_feed_cpu(struct hash_operation *hash, unsigned int len, unsigned int block)
{
	unsigned int *word = hash->src_addr_v;
	unsigned int i, done;
	unsigned long end;

	for (done = 0; done < len; done += block) {
		hash_reg_write(hash, HASH_HSSR, HASH_HSSR_MRD | HASH_HSSR_ORD);
		hash_reg_write(hash, HASH_HSTC, block / 64);
		for (i = 0; i < block / 4; i++)
			hash_reg_write(hash, HASH_HSDI, *word++);

		end = jiffies + HASH_TIMEOUT;
		while (!(hash_reg_read(hash, HASH_HSSR) & HASH_HSSR_ORD)) {
			if (time_after(jiffies, end) && !(hash_reg_read(hash, HASH_HSSR) & HASH_HSSR_ORD))
				return -ETIMEDOUT;
			cpu_relax();
		}
	}
	return 0;
}

static int hash_feed_dma(struct hash_operation *hash, unsigned int len)
{
	dma_sync_single_for_device(hash->dev, hash->src_addr_p, len, DMA_TO_DEVICE);

	init_completion(&hash->done_comp);
	hash_reg_write(hash, HASH_HSSR, HASH_HSSR_MRD | HASH_HSSR_ORD);
	/*
	 * Only the end of all blocks: Ingenic's driver goes on after the first one as well, when the rest may still be
	 * running.
	 */
	hash_reg_write(hash, HASH_HSINTM, HASH_HSSR_MRD);
	hash_bit_set(hash, HASH_HSCR, HASH_HSCR_DMAE);
	hash_reg_write(hash, HASH_HSTC, len / 64);
	hash_reg_write(hash, HASH_HSSA, hash->src_addr_p);
	hash_bit_set(hash, HASH_HSCR, HASH_HSCR_DMAS);

	return wait_for_completion_timeout(&hash->done_comp, HASH_TIMEOUT) ? 0 : -ETIMEDOUT;
}

static int hash_digest_execute(struct hash_operation *hash, unsigned int cmd)
{
	/* in the order of the ioctls, which is also that of the mode field */
	static const unsigned char words[] = { 4, 5, 7, 8, 12, 16 };
	struct hash_para *para = &hash->para;
	unsigned int mode = _IOC_NR(cmd) - _IOC_NR(IOCTL_HASH_MD5);
	unsigned int block = mode >= 4 ? 128 : 64;
	unsigned int offset = 0, len, i;
	unsigned int digest[HASH_MAX_WORDS];
	int ret;

	/* also an empty message has one block, that of the padding */
	if (!para->plaintext_len || para->plaintext_len % block) {
		printk("The plain text must be 512bit or 1024bit aligned!\n");
		return -EINVAL;
	}

	hash_reg_write(hash, HASH_HSCR, HASH_HSCR_BASE);
	hash_reg_write(hash, HASH_HSINTM, 0);
	hash_reg_write(hash, HASH_HSTC, 0);
	hash_reg_write(hash, HASH_HSSA, 0);
	hash_reg_write(hash, HASH_HSSR, HASH_HSSR_MRD | HASH_HSSR_ORD);
	hash_bit_set(hash, HASH_HSCG, 1);

	hash_bit_set(hash, HASH_HSCR, mode << HASH_HSCR_MODE);
	hash_bit_set(hash, HASH_HSCR, HASH_HSCR_EN);
	hash_bit_set(hash, HASH_HSCR, mode ? HASH_HSCR_SHA : HASH_HSCR_MD5);
	hash_bit_set(hash, HASH_HSCR, HASH_HSCR_INIT);

	while (offset < para->plaintext_len) {
		len = min_t(unsigned int, para->plaintext_len - offset, JZ_HASH_DMA_DATALEN);
		if (copy_from_user(hash->src_addr_v, (void __user *)(para->src + offset), len))
			return -EFAULT;

		ret = HASH_BY_CPU ? hash_feed_cpu(hash, len, block) : hash_feed_dma(hash, len);
		if (ret) {
			printk("hash: timeout!\n");
			hash_reg_write(hash, HASH_HSINTM, 0);
			hash_reg_write(hash, HASH_HSCR, 0);
			synchronize_irq(hash->irq);	/* it must not end the next wait */
			return ret;
		}
		offset += len;
	}

	for (i = 0; i < words[mode]; i++)
		digest[i] = hash_reg_read(hash, HASH_HSDO);
	if (copy_to_user((void __user *)para->dst, digest, words[mode] * 4))
		return -EFAULT;
	para->crypttext_len = words[mode] * 4;
	return 0;
}

static long hash_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct hash_operation *hash = miscdev_to_hashops(filp->private_data);
	void __user *argp = (void __user *)arg;
	int ret = 0;

	mutex_lock(&hash->lock);
	switch (cmd) {
	case IOCTL_HASH_GET_PARA:
		break;
	case IOCTL_HASH_MD5:
	case IOCTL_HASH_SHA1:
	case IOCTL_HASH_SHA224:
	case IOCTL_HASH_SHA256:
	case IOCTL_HASH_SHA384:
	case IOCTL_HASH_SHA512:
		if (copy_from_user(&hash->para, argp, sizeof(hash->para)))
			ret = -EFAULT;
		else
			ret = hash_digest_execute(hash, cmd);
		break;
	default:
		ret = -ENOTTY;
		break;
	}
	if (!ret && copy_to_user(argp, &hash->para, sizeof(hash->para)))
		ret = -EFAULT;
	mutex_unlock(&hash->lock);

	return ret;
}

static const struct file_operations hash_fops = {
	.owner = THIS_MODULE,
	.open = hash_open,
	.unlocked_ioctl = hash_ioctl,
	.release = hash_release,
};

static irqreturn_t hash_irq_handler(int irq, void *data)
{
	struct hash_operation *hash = data;
	unsigned int pending = hash_reg_read(hash, HASH_HSSR) & hash_reg_read(hash, HASH_HSINTM);

	if (!pending)
		return IRQ_NONE;
	hash_reg_write(hash, HASH_HSSR, pending);
	complete(&hash->done_comp);
	return IRQ_HANDLED;
}

static int jz_hash_probe(struct platform_device *pdev)
{
	struct hash_operation *hash;
	struct resource *res;
	int ret;

	hash = kzalloc(sizeof(*hash), GFP_KERNEL);
	if (!hash)
		return -ENOMEM;
	hash->dev = &pdev->dev;
	mutex_init(&hash->lock);
	init_completion(&hash->done_comp);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res) {
		dev_err(&pdev->dev, "failed to get dev io resources\n");
		ret = -EINVAL;
		goto failed_region;
	}
	hash->io_res = request_mem_region(res->start, resource_size(res), pdev->name);
	if (!hash->io_res) {
		dev_err(&pdev->dev, "failed to request regs memory region\n");
		ret = -EBUSY;
		goto failed_region;
	}
	hash->iomem = ioremap(hash->io_res->start, resource_size(hash->io_res));
	if (!hash->iomem) {
		dev_err(&pdev->dev, "failed to remap regs memory region\n");
		ret = -ENOMEM;
		goto failed_iomap;
	}
	hash->src_addr_v = dma_alloc_noncoherent(&pdev->dev, JZ_HASH_DMA_DATALEN, &hash->src_addr_p,
						 GFP_KERNEL | GFP_DMA);
	if (!hash->src_addr_v) {
		ret = -ENOMEM;
		goto failed_src;
	}

	hash->clk = clk_get(&pdev->dev, HASH_CLK);
	if (IS_ERR(hash->clk)) {
		dev_err(&pdev->dev, "hash clk get failed!\n");
		ret = PTR_ERR(hash->clk);
		goto failed_clk;
	}
	ret = clk_prepare_enable(hash->clk);
	if (ret)
		goto failed_enable;

	hash->irq = platform_get_irq(pdev, 0);
	if (hash->irq <= 0) {
		dev_err(&pdev->dev, "get irq failed\n");
		ret = -EINVAL;
		goto failed_irq;
	}
	ret = request_irq(hash->irq, hash_irq_handler, IRQF_SHARED, "jz-hash", hash);
	if (ret) {
		dev_err(&pdev->dev, "request irq failed\n");
		goto failed_irq;
	}

	platform_set_drvdata(pdev, hash);
	hash->hash_dev.minor = MISC_DYNAMIC_MINOR;
	hash->hash_dev.fops = &hash_fops;
	hash->hash_dev.name = "hash";
	ret = misc_register(&hash->hash_dev);
	if (ret) {
		dev_err(&pdev->dev, "request misc device failed!\n");
		goto failed_misc;
	}
	return 0;

failed_misc:
	free_irq(hash->irq, hash);
failed_irq:
	clk_disable_unprepare(hash->clk);
failed_enable:
	clk_put(hash->clk);
failed_clk:
	dma_free_noncoherent(&pdev->dev, JZ_HASH_DMA_DATALEN, hash->src_addr_v, hash->src_addr_p);
failed_src:
	iounmap(hash->iomem);
failed_iomap:
	release_mem_region(hash->io_res->start, resource_size(hash->io_res));
failed_region:
	kfree(hash);
	return ret;
}

static int jz_hash_remove(struct platform_device *pdev)
{
	struct hash_operation *hash = platform_get_drvdata(pdev);

	misc_deregister(&hash->hash_dev);
	hash_reg_write(hash, HASH_HSINTM, 0);
	free_irq(hash->irq, hash);
	clk_disable_unprepare(hash->clk);
	clk_put(hash->clk);
	dma_free_noncoherent(&pdev->dev, JZ_HASH_DMA_DATALEN, hash->src_addr_v, hash->src_addr_p);
	iounmap(hash->iomem);
	release_mem_region(hash->io_res->start, resource_size(hash->io_res));
	kfree(hash);

	return 0;
}

static void platform_hash_release(struct device *dev)
{
}

static struct platform_driver jz_hash_driver = {
	.probe = jz_hash_probe,
	.remove = jz_hash_remove,
	.driver = {
		.name = "jz-hash",
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,	/* an open file must not lose its device */
	},
};

static struct resource jz_hash_resources[] = {
	[0] = {
		.start  = HASH_IOBASE,
		.end    = HASH_IOBASE + 0x1f,
		.flags  = IORESOURCE_MEM,
	},
	[1] = {
		.start  = HASH_IRQ,
		.end    = HASH_IRQ,
		.flags  = IORESOURCE_IRQ,
	},
};

static struct platform_device jz_hash_device = {
	.name   = "jz-hash",
	.id = 0,
	.resource   = jz_hash_resources,
	.dev = {
		.release  = platform_hash_release,
	},
	.num_resources  = ARRAY_SIZE(jz_hash_resources),
};

static int __init jz_hash_mod_init(void)
{
	int ret;

	ret = platform_device_register(&jz_hash_device);
	if (ret) {
		printk("Failed to insmod hash device driver!!!\n");
		return ret;
	}
	ret = platform_driver_register(&jz_hash_driver);
	if (!ret && !jz_hash_device.dev.driver) {	/* the probe failed and has said why */
		platform_driver_unregister(&jz_hash_driver);
		ret = -ENODEV;
	}
	if (ret)
		platform_device_unregister(&jz_hash_device);
	return ret;
}

static void __exit jz_hash_mod_exit(void)
{
	platform_driver_unregister(&jz_hash_driver);
	platform_device_unregister(&jz_hash_device);
}

module_init(jz_hash_mod_init);
module_exit(jz_hash_mod_exit);

MODULE_DESCRIPTION("Ingenic HASH hw support");
MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Weijie Xu");
