/*
 * sample_timer.c - tcu mfd cell driver.
 *
 * Copyright (C) 2015 Ingenic Semiconductor Co., Ltd.
 * Copyright (C) 2022 Ingenic Semiconductor Co., Ltd.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

/*
 * A timer channel with an interrupt at the end of each period. In the directory of the channel's device, under
 * /sys/bus/platform/drivers/tcu_chn0/ (3.10) or /sys/bus/platform/drivers/tcu_chn2/ (4.4):
 *   echo 0 > enable
 *   echo 174 > period_ms
 *   echo 1 > enable
 *   cat count
 * The interrupts are counted in /proc/interrupts; each is a log line too if DEBUG is defined here.
 * To use another channel change its name in timer_match (4.4) or TIMER_DRV_NAME (3.10).
 */

#include <linux/version.h>
#include <linux/err.h>
#include <linux/irq.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/platform_device.h>
#include <linux/miscdevice.h>
#include <linux/mfd/core.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
#include <linux/mfd/ingenic-tcu.h>
#else
#include <linux/mfd/jz_tcu.h>
#endif

#define TIMER_SRC_FREQ (CONFIG_EXTAL_CLOCK * 1000000)
#define TIMER_DIV (1 << (2 * TCU_PRESCALE_64))
#define TIMER_FREQ (TIMER_SRC_FREQ / TIMER_DIV)
#define TIMER_MAX_PERIOD_MS (0xffff * 1000 / TIMER_FREQ)	/* 174 ms with a 24 MHz crystal */
#define TIMER_DEF_PERIOD (TIMER_FREQ / 600)			/* until period_ms is written */

/* If more than 2 devices, their mdev.name name cannot be the same. */
#define MISC_DEV_NAME "sample_timer"

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)

/* On this kernel the channel comes from timer_match below, this is only the driver's name */
#define TIMER_DRV_NAME "tcu_chn2"

typedef struct ingenic_tcu_chn timer_chn_t;

static inline void timer_chn_enable(timer_chn_t *chn)
{
	tcu_enable_counter(chn->cib.id);
}

static inline void timer_chn_disable(timer_chn_t *chn)
{
	tcu_disable_counter(chn->cib.id);
}

static inline void timer_chn_start(timer_chn_t *chn)
{
	tcu_start_counter(chn->cib.id);
}

static inline void timer_chn_stop(timer_chn_t *chn)
{
	tcu_stop_counter(chn->cib.id);
}

static inline void timer_chn_clear(timer_chn_t *chn)
{
	tcu_set_counter(chn->cib.id, 0);
}

static inline u16 timer_chn_count(timer_chn_t *chn)
{
	return tcu_get_counter(chn->cib.id);
}

static inline void timer_chn_period(timer_chn_t *chn, u16 period)
{
	chn->full_num = period;
	ingenic_tcu_set_period(chn->cib.id, period);
}

static int timer_chn_config(timer_chn_t *chn)
{
	chn->irq_type = FULL_IRQ_MODE;
	chn->clk_src = TCU_CLKSRC_EXT;
	chn->clk_div = TCU_PRESCALE_64;
	chn->is_pwm = 0;
	chn->cib.func = TRACKBALL_FUNC;
	return ingenic_tcu_config(chn) < 0 ? -EINVAL : 0;
}

static int timer_chn_irq(struct platform_device *pdev, timer_chn_t *chn)
{
	ingenic_tcu_channel_to_virq(chn);
	return chn->virq[0];
}

#else

#define TIMER_DRV_NAME "tcu_chn0"	/* Match TCU Channel name */

typedef struct jz_tcu_chn timer_chn_t;

static inline void timer_chn_enable(timer_chn_t *chn)
{
	jz_tcu_enable_counter(chn);
}

static inline void timer_chn_disable(timer_chn_t *chn)
{
	jz_tcu_disable_counter(chn);
}

static inline void timer_chn_start(timer_chn_t *chn)
{
	jz_tcu_start_counter(chn);
}

static inline void timer_chn_stop(timer_chn_t *chn)
{
	jz_tcu_stop_counter(chn);
}

static inline void timer_chn_clear(timer_chn_t *chn)
{
	jz_tcu_set_count(chn, 0);
}

static inline u16 timer_chn_count(timer_chn_t *chn)
{
	return tcu_chn_readl(chn, CHN_TCNT);
}

static inline void timer_chn_period(timer_chn_t *chn, u16 period)
{
	jz_tcu_set_period(chn, period);
}

static int timer_chn_config(timer_chn_t *chn)
{
	chn->irq_type = FULL_IRQ_MODE;
	chn->clk_src = TCU_CLKSRC_EXT;
	chn->prescale = TCU_PRESCALE_64;
	jz_tcu_config_chn(chn);
	return 0;
}

static int timer_chn_irq(struct platform_device *pdev, timer_chn_t *chn)
{
	return platform_get_irq(pdev, 0);
}

#endif

struct sample_timer_data {
	struct device *dev;
	const struct mfd_cell *cell;
	struct miscdevice mdev;

	int irq;
	timer_chn_t *tcu_chn;

	struct mutex lock;
	bool running;
};

static irqreturn_t sample_timer_interrupt(int irq, void *devid)
{
	struct sample_timer_data *timer_data = devid;

	/* echo 8 > /proc/sys/kernel/printk to see this print. */
	dev_dbg(timer_data->dev, "t=%llu\n", sched_clock());

	return IRQ_HANDLED;
}

static ssize_t sample_timer_period_ms_store(struct device *dev, struct device_attribute *attr, const char *buf,
					    size_t count)
{
	struct sample_timer_data *timer_data = dev_get_drvdata(dev);
	unsigned int period_ms;
	int ret;

	ret = kstrtouint(buf, 0, &period_ms);
	if (ret)
		return ret;
	if (!period_ms || period_ms > TIMER_MAX_PERIOD_MS) {
		dev_err(timer_data->dev, "Timer period is 1 to %d\n", TIMER_MAX_PERIOD_MS);
		return -EINVAL;
	}

	mutex_lock(&timer_data->lock);
	timer_chn_period(timer_data->tcu_chn, period_ms * TIMER_FREQ / 1000);
	mutex_unlock(&timer_data->lock);

	return count;
}

static void sample_timer_start(struct sample_timer_data *timer_data)
{
	timer_chn_enable(timer_data->tcu_chn);	/* Enable TCU Channel */
	enable_irq(timer_data->irq);		/* Enable Channel IRQ */
	timer_chn_clear(timer_data->tcu_chn);	/* Clear Count */
	timer_chn_start(timer_data->tcu_chn);	/* start Counter */
	timer_data->running = true;
}

static void sample_timer_stop(struct sample_timer_data *timer_data)
{
	timer_chn_stop(timer_data->tcu_chn);	/* Stop Counter */
	disable_irq(timer_data->irq);		/* Disable Channel IRQ */
	timer_chn_disable(timer_data->tcu_chn);	/* Disable TCU Channel */
	timer_data->running = false;
}

static ssize_t sample_timer_enable_store(struct device *dev, struct device_attribute *attr, const char *buf,
					 size_t count)
{
	struct sample_timer_data *timer_data = dev_get_drvdata(dev);
	unsigned int enable;
	int ret;

	ret = kstrtouint(buf, 0, &enable);
	if (ret)
		return ret;
	if (enable > 1)
		return -EINVAL;

	/* the interrupt's enable is counted, so a second "1" or "0" must do nothing */
	mutex_lock(&timer_data->lock);
	if (enable && !timer_data->running)
		sample_timer_start(timer_data);
	else if (!enable && timer_data->running)
		sample_timer_stop(timer_data);
	mutex_unlock(&timer_data->lock);

	return count;
}

static ssize_t sample_timer_count_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct sample_timer_data *timer_data = dev_get_drvdata(dev);

	return sprintf(buf, "%u\n", timer_chn_count(timer_data->tcu_chn));
}

static DEVICE_ATTR(period_ms, S_IWUSR, NULL, sample_timer_period_ms_store);
static DEVICE_ATTR(enable, S_IWUSR, NULL, sample_timer_enable_store);
static DEVICE_ATTR(count, S_IRUSR, sample_timer_count_show, NULL);

static struct attribute *sample_timer_attributes[] = {
	&dev_attr_period_ms.attr,
	&dev_attr_enable.attr,
	&dev_attr_count.attr,
	NULL
};

static const struct attribute_group sample_timer_attr_group = {
	.attrs = sample_timer_attributes,
};

static int sample_timer_probe(struct platform_device *pdev)
{
	struct sample_timer_data *timer_data;
	int ret;

	timer_data = kzalloc(sizeof(struct sample_timer_data), GFP_KERNEL);
	if (!timer_data)
		return -ENOMEM;
	timer_data->dev = &pdev->dev;
	mutex_init(&timer_data->lock);

	timer_data->cell = mfd_get_cell(pdev);
	if (!timer_data->cell || !timer_data->cell->platform_data) {
		ret = -ENOENT;
		dev_err(&pdev->dev, "Failed to get mfd cell\n");
		goto err_free;
	}
	timer_data->tcu_chn = timer_data->cell->platform_data;

	/* Timer configuration; the channel stands still until "enable" */
	timer_chn_stop(timer_data->tcu_chn);
	timer_chn_disable(timer_data->tcu_chn);
	ret = timer_chn_config(timer_data->tcu_chn);
	if (ret) {
		dev_err(&pdev->dev, "Failed to configure the channel\n");
		goto err_free;
	}
	timer_chn_period(timer_data->tcu_chn, TIMER_DEF_PERIOD);

	timer_data->irq = timer_chn_irq(pdev, timer_data->tcu_chn);
	if (timer_data->irq <= 0) {
		ret = timer_data->irq ? timer_data->irq : -ENXIO;
		dev_err(&pdev->dev, "Failed to get irq: %d\n", ret);
		goto err_free;
	}
	ret = request_irq(timer_data->irq, sample_timer_interrupt, 0, MISC_DEV_NAME, timer_data);
	if (ret) {
		dev_err(&pdev->dev, "Failed to request irq %d\n", ret);
		goto err_free;
	}
	disable_irq(timer_data->irq);

	platform_set_drvdata(pdev, timer_data);

	timer_data->mdev.minor = MISC_DYNAMIC_MINOR;
	timer_data->mdev.name = MISC_DEV_NAME;
	timer_data->mdev.fops = NULL;
	ret = misc_register(&timer_data->mdev);
	if (ret < 0) {
		dev_err(&pdev->dev, "misc_register failed\n");
		goto err_irq;
	}

	ret = sysfs_create_group(&pdev->dev.kobj, &sample_timer_attr_group);
	if (ret < 0)
		goto err_sysfs_create;

	return 0;

err_sysfs_create:
	misc_deregister(&timer_data->mdev);
err_irq:
	free_irq(timer_data->irq, timer_data);
err_free:
	kfree(timer_data);
	return ret;
}

static int sample_timer_remove(struct platform_device *pdev)
{
	struct sample_timer_data *timer_data = platform_get_drvdata(pdev);

	sysfs_remove_group(&pdev->dev.kobj, &sample_timer_attr_group);
	misc_deregister(&timer_data->mdev);
	if (timer_data->running)
		sample_timer_stop(timer_data);
	free_irq(timer_data->irq, timer_data);
	kfree(timer_data);

	return 0;
}

#ifdef CONFIG_OF
static const struct of_device_id timer_match[] = {
	{ .compatible = "ingenic,tcu_chn3", },
	{},
};
MODULE_DEVICE_TABLE(of, timer_match);
#endif

static struct platform_driver sample_timer_driver = {
	.probe	= sample_timer_probe,
	.remove	= sample_timer_remove,
	.driver = {
		.name	= TIMER_DRV_NAME,
		.of_match_table = of_match_ptr(timer_match),
		.owner	= THIS_MODULE,
	},
};

static int __init sample_timer_init(void)
{
	return platform_driver_register(&sample_timer_driver);
}

static void __exit sample_timer_exit(void)
{
	platform_driver_unregister(&sample_timer_driver);
}

module_init(sample_timer_init);
module_exit(sample_timer_exit);

MODULE_LICENSE("GPL");
