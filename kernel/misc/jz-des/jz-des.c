/*
 * Cryptographic API.
 *
 * Support for Tseries DES HW.
 *
 * Copyright (c) 2019 Ingenic Corporation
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
#include <linux/dmaengine.h>
#include <linux/io.h>
#include <linux/completion.h>
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <soc/base.h>
#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
#include <dt-bindings/dma/ingenic-pdma.h>
#define DES_DMA_TX	INGENIC_DMA_REQ_DES_TX
#define DES_DMA_RX	INGENIC_DMA_REQ_DES_RX
#define DES_CLK		"gate_des"
#else
#include <soc/irq.h>
#include <mach/jzdma.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#define DES_DMA_TX	JZDMA_REQ_DES_TX
#define DES_DMA_RX	JZDMA_REQ_DES_RX
#else
#define DES_DMA_TX	GET_MAP_TYPE(JZDMA_REQ_DES)
#define DES_DMA_RX	GET_MAP_TYPE(JZDMA_REQ_DES)
#endif
#define DES_CLK		"des"
#endif
#include "jz-des.h"
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc.h"
#endif

/*
 * 32 bytes a burst.  The DMA driver of kernel 3.10 wants bytes here, that of 4.4 words.  Ingenic's driver has 8 on T31 too,
 * and the DMA never finishes.
 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
#define DES_BURST	8
#else
#define DES_BURST	32
#endif

/* Shorter data goes through the FIFO without DMA. */
#define DES_DMA_MIN	32
#define DES_TIMEOUT	msecs_to_jiffies(1000)

static int des_open(struct inode *inode, struct file *filp)
{
	struct des_operation *des = miscdev_to_desops(filp->private_data);

	if (test_and_set_bit(0, &des->opened)) {
		printk("DES driver is busy,can't open again!\n");
		return -EBUSY;
	}
	return 0;
}

static int des_release(struct inode *inode, struct file *filp)
{
	struct des_operation *des = miscdev_to_desops(filp->private_data);

	/* the next one must not read this one's key */
	mutex_lock(&des->lock);
	memset(&des->para, 0, sizeof(des->para));
	mutex_unlock(&des->lock);
	clear_bit(0, &des->opened);
	return 0;
}

static int des_register_config(struct des_operation *des, int decrypt)
{
	struct des_para *para = &des->para;

	if (para->enworkmode >= IN_UNF_CIPHER_WORK_MODE_OTHER) {
		printk("The enworkmode is invalid!\n");
		return -EINVAL;
	}
	if (para->algorithms >= JZ_DES_ALGORITHME_OTHER) {
		printk("The encrypt algorithms is invalid!\n");
		return -EINVAL;
	}

	des_reg_bit(des, DESCR1, DESCR1_EN, 0);
	des_reg_bit(des, DESCR2, DESCR2_LITTLE, 1);
	des_reg_bit(des, DESCR2, DESCR2_DECRYPT, decrypt);
	des_reg_bit(des, DESCR2, DESCR2_DMA, para->datalen >= DES_DMA_MIN);
	des_reg_bit(des, DESCR2, DESCR2_CBC, para->enworkmode == IN_UNF_CIPHER_WORK_MODE_CBC);
	des_reg_bit(des, DESCR2, DESCR2_TDES, para->algorithms == JZ_DES_ALGORITHME_TDES);
	return 0;
}

/*
 * The engine does not keep the keys: they have to be written before each run.  Ingenic's driver writes them once per
 * call, and everything after the first 16 KiB comes out wrong.
 */
static void des_start(struct des_operation *des)
{
	int keys = des->para.algorithms == JZ_DES_ALGORITHME_TDES ? 6 : 2;
	int i;

	for (i = 0; i < keys; i++)
		des_reg_write(des, DESK1L + i * 4, des->para.deskeys[i]);
	if (des->para.enworkmode == IN_UNF_CIPHER_WORK_MODE_CBC) {
		des_reg_write(des, DESIVL, des->para.desiv[0]);
		des_reg_write(des, DESIVR, des->para.desiv[1]);
	}
	des_reg_bit(des, DESCR1, DESCR1_EN, 1);
}

static int des_cpu_operation(struct des_operation *des)
{
	struct des_para *para = &des->para;
	unsigned int buf[DES_DMA_MIN / 4];
	unsigned int words = para->datalen / 4, i;
	unsigned long end;
	int ret = 0;

	if (copy_from_user(buf, (void __user *)para->src, para->datalen))
		return -EFAULT;

	des_start(des);
	for (i = 0; i < words; i++)
		des_reg_write(des, DESDIN, buf[i]);

	end = jiffies + DES_TIMEOUT;
	for (i = 0; i < words && !ret; i++) {
		while (des_reg_read(des, DESSR) & DESSR_OUT_EMPTY) {
			if (time_after(jiffies, end)) {
				printk("des: data timeout!\n");
				ret = -ETIMEDOUT;
				break;
			}
		}
		buf[i] = des_reg_read(des, DESDOUT);
	}
	des_reg_bit(des, DESCR1, DESCR1_EN, 0);
	if (ret)
		return ret;

	if (copy_to_user((void __user *)para->dst, buf, para->datalen))
		return -EFAULT;
	para->donelen = para->datalen;
	return 0;
}

static void des_dma_callback(void *data)
{
	complete(data);
}

static int des_dma_submit(struct des_operation *des, struct dma_chan *chan, dma_addr_t addr, unsigned int len,
			  enum dma_transfer_direction dir, struct completion *comp)
{
	struct dma_async_tx_descriptor *desc;

	desc = dmaengine_prep_slave_single(chan, addr, len, dir, DMA_CTRL_ACK | DMA_PREP_INTERRUPT);
	if (!desc) {
		printk("des: failed to prepare dma desc\n");
		return -EIO;
	}
	init_completion(comp);
	desc->callback = des_dma_callback;
	desc->callback_param = comp;
	if (dmaengine_submit(desc) < 0) {
		printk("des: DMA request error\n");
		return -EIO;
	}
	return 0;
}

static int des_dma_block(struct des_operation *des, unsigned int len)
{
	unsigned int dma_len = ALIGN(len, 32);
	int ret;

	dma_sync_single_for_device(des->dev, des->dst_addr_p, dma_len, DMA_FROM_DEVICE);
	dma_sync_single_for_device(des->dev, des->src_addr_p, dma_len, DMA_TO_DEVICE);

	ret = des_dma_submit(des, des->dma_chan_tx, des->src_addr_p, dma_len, DMA_MEM_TO_DEV, &des->dma_tx_done_comp);
	if (!ret)
		ret = des_dma_submit(des, des->dma_chan_rx, des->dst_addr_p, dma_len, DMA_DEV_TO_MEM,
				     &des->dma_rx_done_comp);
	if (!ret) {
		des_start(des);
		dma_async_issue_pending(des->dma_chan_tx);
		dma_async_issue_pending(des->dma_chan_rx);

		if (!wait_for_completion_timeout(&des->dma_tx_done_comp, DES_TIMEOUT) ||
		    !wait_for_completion_timeout(&des->dma_rx_done_comp, DES_TIMEOUT)) {
			printk("des: DMA timeout!\n");
			ret = -ETIMEDOUT;
		}
		des_reg_bit(des, DESCR1, DESCR1_EN, 0);
	}
	if (ret) {
		dmaengine_terminate_all(des->dma_chan_tx);
		dmaengine_terminate_all(des->dma_chan_rx);
	}
	return ret;
}

static int des_dma_operation(struct des_operation *des)
{
	struct des_para *para = &des->para;
	unsigned int offset = 0, len;
	int ret;

	while (offset < para->datalen) {
		len = min_t(unsigned int, para->datalen - offset, JZ_DES_DMA_DATALEN);
		if (copy_from_user(des->src_addr_v, (void __user *)(para->src + offset), len))
			return -EFAULT;
		ret = des_dma_block(des, len);
		if (ret)
			return ret;
		if (copy_to_user((void __user *)(para->dst + offset), des->dst_addr_v, len))
			return -EFAULT;
		offset += len;
		para->donelen = offset;
	}
	return 0;
}

static int des_process(struct des_operation *des, int decrypt)
{
	struct des_para *para = &des->para;
	int ret;

	para->donelen = 0;
	if (para->datalen % 8) {
		printk("The size of data should be 8 bytes aligned!\n");
		return -EINVAL;
	}
	ret = des_register_config(des, decrypt);
	if (ret)
		return ret;
	if (para->datalen >= DES_DMA_MIN)
		return des_dma_operation(des);
	return des_cpu_operation(des);
}

static long des_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct des_operation *des = miscdev_to_desops(file->private_data);
	void __user *argp = (void __user *)arg;
	int ret = 0;

	mutex_lock(&des->lock);
	switch (cmd) {
	case IOCTL_DES_GET_PARA:
		break;
	case IOCTL_DES_START_EN_PROCESSING:
	case IOCTL_DES_START_DE_PROCESSING:
		if (copy_from_user(&des->para, argp, sizeof(des->para))) {
			ret = -EFAULT;
			break;
		}
		ret = des_process(des, cmd == IOCTL_DES_START_DE_PROCESSING);
		des->para.status = JZ_DES_STATUS_STOP;
		break;
	default:
		ret = -ENOTTY;
		break;
	}
	if (!ret && copy_to_user(argp, &des->para, sizeof(des->para)))
		ret = -EFAULT;
	mutex_unlock(&des->lock);

	return ret;
}

static const struct file_operations des_fops = {
	.owner = THIS_MODULE,
	.open = des_open,
	.unlocked_ioctl = des_ioctl,
	.release = des_release,
};

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#define des_dma_request(mask, filter, des, type) ingenic_dma_request_channel(type)
#else
#define des_dma_request(mask, filter, des, type) dma_request_channel(mask, filter, des)

static bool des_dma_tx_filter(struct dma_chan *chan, void *param)
{
	return ((struct des_operation *)param)->dma_tx_type == (int)chan->private;
}

static bool des_dma_rx_filter(struct dma_chan *chan, void *param)
{
	return ((struct des_operation *)param)->dma_rx_type == (int)chan->private;
}
#endif

static int des_dma_prepare(struct des_operation *des)
{
	struct dma_slave_config config;
	dma_cap_mask_t mask;
	int ret;

	dma_cap_zero(mask);
	dma_cap_set(DMA_SLAVE, mask);
	des->dma_chan_tx = des_dma_request(mask, des_dma_tx_filter, des, DES_DMA_TX);
	if (!des->dma_chan_tx) {
		printk("Request DMA TX channel error!\n");
		return -EBUSY;
	}
	des->dma_chan_rx = des_dma_request(mask, des_dma_rx_filter, des, DES_DMA_RX);
	if (!des->dma_chan_rx) {
		printk("Request DMA RX channel error!\n");
		dma_release_channel(des->dma_chan_tx);
		return -EBUSY;
	}

	memset(&config, 0, sizeof(config));
	config.src_addr_width = DMA_SLAVE_BUSWIDTH_4_BYTES;
	config.dst_addr_width = DMA_SLAVE_BUSWIDTH_4_BYTES;
	config.src_maxburst = DES_BURST;
	config.dst_maxburst = DES_BURST;

	config.direction = DMA_MEM_TO_DEV;
	config.dst_addr = (dma_addr_t)(DES_IOBASE + DESDIN);
	ret = dmaengine_slave_config(des->dma_chan_tx, &config);
	if (ret)
		goto failed;

	config.direction = DMA_DEV_TO_MEM;
	config.dst_addr = 0;
	config.src_addr = (dma_addr_t)(DES_IOBASE + DESDOUT);
	ret = dmaengine_slave_config(des->dma_chan_rx, &config);
	if (ret)
		goto failed;

	return 0;

failed:
	printk("des: DMA configuration failed!\n");
	dma_release_channel(des->dma_chan_tx);
	dma_release_channel(des->dma_chan_rx);
	return ret;
}

static void des_dma_release(struct des_operation *des)
{
	dma_release_channel(des->dma_chan_tx);
	dma_release_channel(des->dma_chan_rx);
}

static int jz_des_probe(struct platform_device *pdev)
{
	struct des_operation *des;
	struct resource *res;
	int ret;

	des = kzalloc(sizeof(*des), GFP_KERNEL);
	if (!des)
		return -ENOMEM;
	des->dev = &pdev->dev;
	des->dma_tx_type = DES_DMA_TX;
	des->dma_rx_type = DES_DMA_RX;
	mutex_init(&des->lock);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res) {
		dev_err(&pdev->dev, "failed to get dev io resources\n");
		ret = -EINVAL;
		goto failed_region;
	}
	des->io_res = request_mem_region(res->start, resource_size(res), pdev->name);
	if (!des->io_res) {
		dev_err(&pdev->dev, "failed to request regs memory region\n");
		ret = -EBUSY;
		goto failed_region;
	}
	des->iomem = ioremap(des->io_res->start, resource_size(des->io_res));
	if (!des->iomem) {
		dev_err(&pdev->dev, "failed to remap regs memory region\n");
		ret = -ENOMEM;
		goto failed_iomap;
	}

	des->src_addr_v = dma_alloc_noncoherent(&pdev->dev, JZ_DES_DMA_DATALEN, &des->src_addr_p, GFP_KERNEL | GFP_DMA);
	if (!des->src_addr_v) {
		ret = -ENOMEM;
		goto failed_src;
	}
	des->dst_addr_v = dma_alloc_noncoherent(&pdev->dev, JZ_DES_DMA_DATALEN, &des->dst_addr_p, GFP_KERNEL | GFP_DMA);
	if (!des->dst_addr_v) {
		ret = -ENOMEM;
		goto failed_dst;
	}
	ret = des_dma_prepare(des);
	if (ret)
		goto failed_dma;

	des->clk = clk_get(&pdev->dev, DES_CLK);
	if (IS_ERR(des->clk)) {
		dev_err(&pdev->dev, "des clk get failed!\n");
		ret = PTR_ERR(des->clk);
		goto failed_clk;
	}
	ret = clk_prepare_enable(des->clk);
	if (ret)
		goto failed_enable;

	platform_set_drvdata(pdev, des);
	des->des_dev.minor = MISC_DYNAMIC_MINOR;
	des->des_dev.fops = &des_fops;
	des->des_dev.name = "des";
	ret = misc_register(&des->des_dev);
	if (ret) {
		dev_err(&pdev->dev, "request misc device failed!\n");
		goto failed_misc;
	}
	return 0;

failed_misc:
	clk_disable_unprepare(des->clk);
failed_enable:
	clk_put(des->clk);
failed_clk:
	des_dma_release(des);
failed_dma:
	dma_free_noncoherent(&pdev->dev, JZ_DES_DMA_DATALEN, des->dst_addr_v, des->dst_addr_p);
failed_dst:
	dma_free_noncoherent(&pdev->dev, JZ_DES_DMA_DATALEN, des->src_addr_v, des->src_addr_p);
failed_src:
	iounmap(des->iomem);
failed_iomap:
	release_mem_region(des->io_res->start, resource_size(des->io_res));
failed_region:
	kfree(des);
	return ret;
}

static int jz_des_remove(struct platform_device *pdev)
{
	struct des_operation *des = platform_get_drvdata(pdev);

	misc_deregister(&des->des_dev);
	des_dma_release(des);
	clk_disable_unprepare(des->clk);
	clk_put(des->clk);
	dma_free_noncoherent(&pdev->dev, JZ_DES_DMA_DATALEN, des->dst_addr_v, des->dst_addr_p);
	dma_free_noncoherent(&pdev->dev, JZ_DES_DMA_DATALEN, des->src_addr_v, des->src_addr_p);
	iounmap(des->iomem);
	release_mem_region(des->io_res->start, resource_size(des->io_res));
	kfree(des);

	return 0;
}

static void platform_des_release(struct device *dev)
{
}

static struct platform_driver jz_des_driver = {
	.probe = jz_des_probe,
	.remove = jz_des_remove,
	.driver = {
		.name = "jz-des",
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,	/* an open file must not lose its device */
	},
};

static struct resource jz_des_resources[] = {
	[0] = {
		.start  = DES_IOBASE,
		.end    = DES_IOBASE + 0x37,
		.flags  = IORESOURCE_MEM,
	},
};

static struct platform_device jz_des_device = {
	.name   = "jz-des",
	.id = 0,
	.resource   = jz_des_resources,
	.dev = {
		.release = platform_des_release,
	},
	.num_resources  = ARRAY_SIZE(jz_des_resources),
};

static int __init jz_des_mod_init(void)
{
	int ret;

	ret = platform_device_register(&jz_des_device);
	if (ret) {
		printk("Failed to insmod des device!!!\n");
		return ret;
	}
	ret = platform_driver_register(&jz_des_driver);
	if (!ret && !jz_des_device.dev.driver) {	/* the probe failed and has said why */
		platform_driver_unregister(&jz_des_driver);
		ret = -ENODEV;
	}
	if (ret)
		platform_device_unregister(&jz_des_device);
	return ret;
}

static void __exit jz_des_mod_exit(void)
{
	platform_driver_unregister(&jz_des_driver);
	platform_device_unregister(&jz_des_device);
}

module_init(jz_des_mod_init);
module_exit(jz_des_mod_exit);

MODULE_DESCRIPTION("Ingenic DES hw support");
MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Weijie Xu");
