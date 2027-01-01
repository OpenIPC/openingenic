// SPDX-License-Identifier: GPL-2.0
/*
 * Only for new kernels. The vendor kernel has the platform devices of the sound drivers and the OSS core, which makes
 * /dev/dsp. Here the module makes both: the devices get their addresses, DMA channels and interrupt from the device
 * tree, and /dev/dsp has the numbers it always had.
 */
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/major.h>
#include <linux/module.h>
#include <linux/of_address.h>
#include <mach/jzsnd.h>
#include "../../../../compat/audio.h"

static void audio_release_device(struct device *dev)
{
}

static u64 audio_dmamask = DMA_BIT_MASK(32);

static struct resource codec_resource;
static struct platform_device codec_device = {
	.name = "jz-codec",
	.id = -1,
	.dev.release = audio_release_device,
	.resource = &codec_resource,
	.num_resources = 1,
};

static struct resource dsp_resource;
static struct platform_device dsp_device = {
	.name = DEV_DSP_NAME,
	.id = SND_DEV_DSP0,
	.dev = {
		.release = audio_release_device,
		.dma_mask = &audio_dmamask,
		.coherent_dma_mask = DMA_BIT_MASK(32),
	},
	.resource = &dsp_resource,
	.num_resources = 1,
};

static int audio_add_device(struct platform_device *pdev, const char *what)
{
	int ret;

	audio_use_node(pdev, what);
	if (!pdev->dev.of_node)
		return -ENODEV;
	ret = of_address_to_resource(pdev->dev.of_node, 0, pdev->resource);
	if (ret)
		return ret;
	return platform_device_register(pdev);
}

int audio_board_init(void)
{
	int ret;

	ret = audio_add_device(&codec_device, "codec");
	if (ret)
		return ret;
	ret = audio_add_device(&dsp_device, "aic");
	if (ret)
		platform_device_unregister(&codec_device);
	return ret;
}

void audio_board_exit(void)
{
	platform_device_unregister(&dsp_device);
	platform_device_unregister(&codec_device);
}

static struct class *dsp_class;
static struct cdev dsp_cdev;

int audio_register_dsp(const struct file_operations *fops, int minor)
{
	dev_t devt = MKDEV(SOUND_MAJOR, minor);
	struct device *dev;
	int ret;

	ret = register_chrdev_region(devt, 1, DEV_DSP_NAME);
	if (ret)
		return ret;
	cdev_init(&dsp_cdev, fops);
	dsp_cdev.owner = THIS_MODULE;
	ret = cdev_add(&dsp_cdev, devt, 1);
	if (ret)
		goto err_region;
	dsp_class = class_create("jz-sound");
	if (IS_ERR(dsp_class)) {
		ret = PTR_ERR(dsp_class);
		goto err_cdev;
	}
	dev = device_create(dsp_class, NULL, devt, NULL, DEV_DSP_NAME);
	if (IS_ERR(dev)) {
		ret = PTR_ERR(dev);
		goto err_class;
	}
	return minor;

err_class:
	class_destroy(dsp_class);
err_cdev:
	cdev_del(&dsp_cdev);
err_region:
	unregister_chrdev_region(devt, 1);
	return ret;
}

void audio_unregister_dsp(int minor)
{
	dev_t devt = MKDEV(SOUND_MAJOR, minor);

	device_destroy(dsp_class, devt);
	class_destroy(dsp_class);
	cdev_del(&dsp_cdev);
	unregister_chrdev_region(devt, 1);
}
