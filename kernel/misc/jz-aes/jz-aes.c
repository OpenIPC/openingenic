/*
 * Cryptographic API.
 *
 * Support for Tseries AES HW.
 *
 * Copyright (c) 2019 Ingenic Corporation
 * Author: Niky shen <xianghui.shen@ingenic.com>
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
#define AES_IRQ		(IRQ_INTC_BASE + IRQ_AES)
#define AES_CLK		"gate_aes"
#else
#include <soc/irq.h>
#define AES_IRQ		IRQ_AES
#define AES_CLK		"aes"
#endif
#include "jz-aes.h"
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc.h"
#endif

#define AES_TIMEOUT	msecs_to_jiffies(1000)

static int aes_open(struct inode *inode, struct file *file)
{
	struct aes_operation *aes = miscdev_to_aesops(file->private_data);

	if (test_and_set_bit(0, &aes->opened)) {
		printk("AES driver is busy, can't be open again!\n");
		return -EBUSY;
	}
	return 0;
}

static int aes_release(struct inode *inode, struct file *file)
{
	struct aes_operation *aes = miscdev_to_aesops(file->private_data);

	/* the next one must not read this one's key, nor go on with its setup */
	mutex_lock(&aes->lock);
	memset(&aes->para, 0, sizeof(aes->para));
	aes->para.status = JZ_AES_STATUS_DONE;
	aes->ready = false;
	mutex_unlock(&aes->lock);
	clear_bit(0, &aes->opened);
	return 0;
}

static int aes_wait(struct aes_operation *aes, struct completion *comp, const char *what)
{
	if (wait_for_completion_timeout(comp, AES_TIMEOUT))
		return 0;
	printk("aes: %s timeout!\n", what);
	aes_reg_write(aes, AES_ASINTM, 0);
	aes_reg_write(aes, AES_ASCR, 0);
	synchronize_irq(aes->irq);	/* it must not end the next wait */
	aes->ready = false;
	return -ETIMEDOUT;
}

/* Set the mode, the IV and the key. */
static int aes_load_key(struct aes_operation *aes, int cbc, int decrypt)
{
	struct aes_para *para = &aes->para;
	unsigned int mode = AES_ASCR_BASE | AES_ASCR_DMAE | AES_ASCR_EN;
	int i;

	if (cbc)
		mode |= AES_ASCR_CBC;
	if (decrypt)
		mode |= AES_ASCR_DECE;

	/* Clear the done bits, then enable their interrupts */
	aes_reg_write(aes, AES_ASSR, aes_reg_read(aes, AES_ASSR));
	aes_reg_write(aes, AES_ASINTM, AES_ASSR_DMAD | AES_ASSR_KEYD);

	aes_reg_write(aes, AES_ASCR, AES_ASCR_BASE | AES_ASCR_CLR | AES_ASCR_EN);
	aes_reg_write(aes, AES_ASCR, mode);
	if (cbc) {
		for (i = 0; i < 4; i++)
			aes_reg_write(aes, AES_ASIV, para->aesiv[i]);
		aes_reg_write(aes, AES_ASCR, aes_reg_read(aes, AES_ASCR) | AES_ASCR_INIT_IV);
	}

	init_completion(&aes->key_comp);
	for (i = 0; i < 4; i++)
		aes_reg_write(aes, AES_ASKY, para->aeskey[i]);
	aes_reg_write(aes, AES_ASCR, aes_reg_read(aes, AES_ASCR) | AES_ASCR_KEYS);

	return aes_wait(aes, &aes->key_comp, "key");
}

/* Run the DMA over @len bytes of the source buffer. */
static int aes_run(struct aes_operation *aes, unsigned int len)
{
	init_completion(&aes->done_comp);
	aes_reg_write(aes, AES_ASTC, len / 16);
	aes_reg_write(aes, AES_ASSA, aes->src_addr_p);
	aes_reg_write(aes, AES_ASDA, aes->dst_addr_p);
	aes_reg_write(aes, AES_ASCR, aes_reg_read(aes, AES_ASCR) | AES_ASCR_DMAS);

	return aes_wait(aes, &aes->done_comp, "data");
}

static int aes_process(struct aes_operation *aes, int decrypt)
{
	struct aes_para *para = &aes->para;
	unsigned int offset = 0, len;
	int ret;

	para->donelen = 0;
	if (para->datalen % 16) {
		printk("The size of data should be 16bytes aligned!\n");
		return -EINVAL;
	}
	if (para->enworkmode >= IN_UNF_CIPHER_WORK_MODE_OTHER) {
		printk("The enworkmode is invalid!\n");
		return -EINVAL;
	}

	while (offset < para->datalen) {
		len = min_t(unsigned int, para->datalen - offset, JZ_AES_DMA_DATALEN);
		if (copy_from_user(aes->src_addr_v, (void __user *)(para->src + offset), len))
			return -EFAULT;

		dma_sync_single_for_device(aes->dev, aes->dst_addr_p, len, DMA_FROM_DEVICE);
		dma_sync_single_for_device(aes->dev, aes->src_addr_p, len, DMA_TO_DEVICE);

#ifndef CONFIG_SOC_T41
		ret = aes_load_key(aes, para->enworkmode == IN_UNF_CIPHER_WORK_MODE_CBC, decrypt);
		if (ret)
			return ret;
#endif
		ret = aes_run(aes, len);
		if (ret)
			return ret;

		if (copy_to_user((void __user *)(para->dst + offset), aes->dst_addr_v, len))
			return -EFAULT;

		offset += len;
		para->donelen = offset;
	}
	return 0;
}

#ifdef CONFIG_SOC_T41
static int aes_init_engine(struct aes_operation *aes)
{
	unsigned int mode = aes->para.enworkmode;

	if (mode >= IN_UNF_CIPHER_WORK_MODE_OTHER) {
		printk("The enworkmode is invalid!\n");
		return -EINVAL;
	}
	return aes_load_key(aes,
			    mode == IN_UNF_CIPHER_WORK_MODE_ENC_CBC || mode == IN_UNF_CIPHER_WORK_MODE_DEC_CBC,
			    mode == IN_UNF_CIPHER_WORK_MODE_DEC_ECB || mode == IN_UNF_CIPHER_WORK_MODE_DEC_CBC);
}
#endif

static long aes_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct aes_operation *aes = miscdev_to_aesops(file->private_data);
	void __user *argp = (void __user *)arg;
	int ret = 0;

	mutex_lock(&aes->lock);
	switch (cmd) {
	case IOCTL_AES_GET_PARA:
		break;
#ifdef CONFIG_SOC_T41
	case IOCTL_AES_INIT:
	case IOCTL_AES_PROCESSING:
#else
	case IOCTL_AES_START_EN_PROCESSING:
	case IOCTL_AES_START_DE_PROCESSING:
#endif
		if (copy_from_user(&aes->para, argp, sizeof(aes->para))) {
			ret = -EFAULT;
			break;
		}
#ifdef CONFIG_SOC_T41
		if (cmd == IOCTL_AES_INIT) {
			aes->ready = false;
			ret = aes_init_engine(aes);
			aes->ready = !ret;
		} else if (!aes->ready) {	/* was not checked: no key in the engine */
			ret = -EINVAL;
		} else {
			ret = aes_process(aes, 0);
		}
#else
		ret = aes_process(aes, cmd == IOCTL_AES_START_DE_PROCESSING);
#endif
		aes->para.status = JZ_AES_STATUS_DONE;
		break;
	default:
		ret = -ENOTTY;
		break;
	}

#ifdef CONFIG_SOC_T41
	if (!ret && cmd != IOCTL_AES_INIT && copy_to_user(argp, &aes->para, sizeof(aes->para)))
#else
	if (!ret && copy_to_user(argp, &aes->para, sizeof(aes->para)))
#endif
		ret = -EFAULT;
	mutex_unlock(&aes->lock);

	return ret;
}

static const struct file_operations aes_fops = {
	.owner = THIS_MODULE,
	.open = aes_open,
	.unlocked_ioctl = aes_ioctl,
	.release = aes_release,
};

static irqreturn_t aes_irq_handler(int irq, void *data)
{
	struct aes_operation *aes = data;
	unsigned int status = aes_reg_read(aes, AES_ASSR);
	unsigned int pending = status & aes_reg_read(aes, AES_ASINTM);

	aes_reg_write(aes, AES_ASSR, status);
	if (pending & AES_ASSR_DMAD)
		complete(&aes->done_comp);
	if (pending & AES_ASSR_KEYD)
		complete(&aes->key_comp);

	return IRQ_HANDLED;
}

static int jz_aes_probe(struct platform_device *pdev)
{
	struct aes_operation *aes;
	struct resource *res;
	int ret;

	aes = kzalloc(sizeof(*aes), GFP_KERNEL);
	if (!aes)
		return -ENOMEM;
	aes->dev = &pdev->dev;
	aes->para.status = JZ_AES_STATUS_DONE;
	mutex_init(&aes->lock);
	init_completion(&aes->done_comp);
	init_completion(&aes->key_comp);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res) {
		dev_err(&pdev->dev, "failed to get dev resources\n");
		ret = -EINVAL;
		goto failed_region;
	}
	aes->res = request_mem_region(res->start, resource_size(res), pdev->name);
	if (!aes->res) {
		dev_err(&pdev->dev, "failed to request regs memory region\n");
		ret = -EBUSY;
		goto failed_region;
	}
	aes->iomem = ioremap(aes->res->start, resource_size(aes->res));
	if (!aes->iomem) {
		dev_err(&pdev->dev, "failed to remap regs memory region\n");
		ret = -ENOMEM;
		goto failed_iomap;
	}

	aes->src_addr_v = dma_alloc_noncoherent(&pdev->dev, JZ_AES_DMA_DATALEN, &aes->src_addr_p, GFP_KERNEL | GFP_DMA);
	if (!aes->src_addr_v) {
		ret = -ENOMEM;
		goto failed_src;
	}
	aes->dst_addr_v = dma_alloc_noncoherent(&pdev->dev, JZ_AES_DMA_DATALEN, &aes->dst_addr_p, GFP_KERNEL | GFP_DMA);
	if (!aes->dst_addr_v) {
		ret = -ENOMEM;
		goto failed_dst;
	}

	aes->clk = clk_get(&pdev->dev, AES_CLK);
	if (IS_ERR(aes->clk)) {
		dev_err(&pdev->dev, "aes clk get failed!\n");
		ret = PTR_ERR(aes->clk);
		goto failed_clk;
	}
	ret = clk_prepare_enable(aes->clk);
	if (ret)
		goto failed_enable;

	aes->irq = platform_get_irq(pdev, 0);
	if (aes->irq <= 0) {
		dev_err(&pdev->dev, "get irq failed\n");
		ret = -EINVAL;
		goto failed_irq;
	}
	ret = request_irq(aes->irq, aes_irq_handler, IRQF_SHARED, "jz-aes", aes);
	if (ret) {
		dev_err(&pdev->dev, "request irq failed\n");
		goto failed_irq;
	}

	platform_set_drvdata(pdev, aes);
	aes->aes_dev.minor = MISC_DYNAMIC_MINOR;
	aes->aes_dev.fops = &aes_fops;
	aes->aes_dev.name = "aes";
	ret = misc_register(&aes->aes_dev);
	if (ret) {
		dev_err(&pdev->dev, "request misc device failed!\n");
		goto failed_misc;
	}
	return 0;

failed_misc:
	free_irq(aes->irq, aes);
failed_irq:
	clk_disable_unprepare(aes->clk);
failed_enable:
	clk_put(aes->clk);
failed_clk:
	dma_free_noncoherent(&pdev->dev, JZ_AES_DMA_DATALEN, aes->dst_addr_v, aes->dst_addr_p);
failed_dst:
	dma_free_noncoherent(&pdev->dev, JZ_AES_DMA_DATALEN, aes->src_addr_v, aes->src_addr_p);
failed_src:
	iounmap(aes->iomem);
failed_iomap:
	release_mem_region(aes->res->start, resource_size(aes->res));
failed_region:
	kfree(aes);
	return ret;
}

static int jz_aes_remove(struct platform_device *pdev)
{
	struct aes_operation *aes = platform_get_drvdata(pdev);

	misc_deregister(&aes->aes_dev);
	aes_reg_write(aes, AES_ASINTM, 0);
	free_irq(aes->irq, aes);
	clk_disable_unprepare(aes->clk);
	clk_put(aes->clk);
	dma_free_noncoherent(&pdev->dev, JZ_AES_DMA_DATALEN, aes->src_addr_v, aes->src_addr_p);
	dma_free_noncoherent(&pdev->dev, JZ_AES_DMA_DATALEN, aes->dst_addr_v, aes->dst_addr_p);
	iounmap(aes->iomem);
	release_mem_region(aes->res->start, resource_size(aes->res));
	kfree(aes);

	return 0;
}

static void platform_aes_release(struct device *dev)
{
}

static struct platform_driver jz_aes_driver = {
	.probe	= jz_aes_probe,
	.remove	= jz_aes_remove,
	.driver	= {
		.name	= "jz-aes",
		.owner	= THIS_MODULE,
		.suppress_bind_attrs = true,	/* an open file must not lose its device */
	},
};

static struct resource jz_aes_resources[] = {
	[0] = {
		.start  = AES_IOBASE,
		.end    = AES_IOBASE + 0x27,
		.flags  = IORESOURCE_MEM,
	},
	[1] = {
		.start  = AES_IRQ,
		.end    = AES_IRQ,
		.flags  = IORESOURCE_IRQ,
	},
};

static struct platform_device jz_aes_device = {
	.name   = "jz-aes",
	.id = 0,
	.resource   = jz_aes_resources,
	.dev = {
		.release = platform_aes_release,
	},
	.num_resources  = ARRAY_SIZE(jz_aes_resources),
};

static int __init jz_aes_mod_init(void)
{
	int ret;

	ret = platform_device_register(&jz_aes_device);
	if (ret) {
		printk("Failed to insmod aes device!!!\n");
		return ret;
	}
	ret = platform_driver_register(&jz_aes_driver);
	if (!ret && !jz_aes_device.dev.driver) {	/* the probe failed and has said why */
		platform_driver_unregister(&jz_aes_driver);
		ret = -ENODEV;
	}
	if (ret)
		platform_device_unregister(&jz_aes_device);
	return ret;
}

static void __exit jz_aes_mod_exit(void)
{
	platform_driver_unregister(&jz_aes_driver);
	platform_device_unregister(&jz_aes_device);
}

module_init(jz_aes_mod_init);
module_exit(jz_aes_mod_exit);

MODULE_DESCRIPTION("Ingenic AES hw support.");
MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Elvis Wang");
