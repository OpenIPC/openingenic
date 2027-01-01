/*
 * Hardware timer driver: /dev/timer sets the time of a timer channel, starts and stops it; each interrupt toggles a pin.
 * The channel is the one named in timer_driver, the pin is CON_GPIO. See sample_timer.c for the use from user space.
 */

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/miscdevice.h>
#include <linux/interrupt.h>
#include <linux/fs.h>
#include <linux/mfd/core.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/err.h>
#include <linux/gpio.h>
#include <soc/gpio.h>
#include <linux/mfd/jz_tcu.h>
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc_tcu.h"
#endif

#define CON_GPIO GPIO_PB(17)
#define DEFAULT_TIME 100 // 100ms
static unsigned int def_time = DEFAULT_TIME;
module_param(def_time, uint, S_IRUGO);
MODULE_PARM_DESC(def_time, "Timer default time\n");

#define TIMER_STOP 0x1
#define TIMER_START 0x2
#define TIMER_SET_TIME 0x3

#define TCU_PRESCALE TCU_PRESCALE_1024 //TCU PRESCALE
#define TCU_PRE (0x1 << (TCU_PRESCALE << 1))

/* counts per millisecond, and the longest time the 16 bit counter can do */
#define TCU_PER_MS (24 * 1024 * 1024 / TCU_PRE / 1000)
#define TIMER_MAX_MS (0xffff / TCU_PER_MS)

struct timer_dev {
	const struct mfd_cell *cell;
	struct device *dev;
	struct miscdevice misc_dev;
	struct jz_tcu_chn *tcu;
	struct mutex lock;
	bool running;
	int irqn;
	int level;
};

static int timer_open(struct inode *inode, struct file *file)
{
	return 0;
}

static int timer_release(struct inode *inode, struct file *file)
{
	return 0;
}

static void timer_set_time(struct timer_dev *tdev, unsigned int ms)
{
	/* a longer time than the counter can do becomes the longest one */
	unsigned int tdfr = TCU_PER_MS * min_t(unsigned int, ms, TIMER_MAX_MS + 1);

	tdfr = tdfr < 2 ? 1 : tdfr - 1;
	jz_tcu_set_period(tdev->tcu, min_t(unsigned int, tdfr, 0xffff));
	jz_tcu_set_count(tdev->tcu, 0); // Clear Count
}

static void timer_start(struct timer_dev *tdev)
{
	jz_tcu_start_counter(tdev->tcu);
	jz_tcu_enable_counter(tdev->tcu);
	enable_irq(tdev->irqn);
	tdev->running = true;
}

static void timer_stop(struct timer_dev *tdev)
{
	disable_irq(tdev->irqn);
	jz_tcu_disable_counter(tdev->tcu); // stop counting
	jz_tcu_stop_counter(tdev->tcu);    // stop the counter's clock
	tdev->running = false;
}

static long timer_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct timer_dev *tdev = container_of(filp->private_data, struct timer_dev, misc_dev);
	unsigned int ms;
	long ret = 0;

	mutex_lock(&tdev->lock);
	switch (cmd) {
	/* the interrupt's enable is counted, so a second stop or start must do nothing */
	case TIMER_STOP:
		if (tdev->running)
			timer_stop(tdev);
		break;
	case TIMER_START:
		if (!tdev->running)
			timer_start(tdev);
		break;
	case TIMER_SET_TIME:
		if (get_user(ms, (unsigned int __user *)arg))
			ret = -EFAULT;
		else
			timer_set_time(tdev, ms);
		break;
	default:
		ret = -ENOTTY;
		break;
	}
	mutex_unlock(&tdev->lock);

	return ret;
}

static irqreturn_t timer_interrupt(int irq, void *devid)
{
	struct timer_dev *tdev = devid;

	tdev->level = !tdev->level;
	gpio_set_value(CON_GPIO, tdev->level);
	return IRQ_HANDLED;
}

static const struct file_operations timer_fops = {
	.owner = THIS_MODULE,
	.open = timer_open,
	.release = timer_release,
	.unlocked_ioctl = timer_ioctl,
};

static int timer_probe(struct platform_device *pdev)
{
	struct timer_dev *tdev;
	int ret;

	tdev = kzalloc(sizeof(*tdev), GFP_KERNEL);
	if (!tdev)
		return -ENOMEM;
	tdev->dev = &pdev->dev;
	mutex_init(&tdev->lock);

	tdev->cell = mfd_get_cell(pdev);
	if (!tdev->cell || !tdev->cell->platform_data) {
		ret = -ENOENT;
		dev_err(&pdev->dev, "Failed to get mfd cell\n");
		goto error_free;
	}
	tdev->tcu = (void *)tdev->cell->platform_data;

	ret = gpio_request(CON_GPIO, "timer_irq");
	if (ret) {
		dev_err(&pdev->dev, "request gpio:%d fail !!!\n", CON_GPIO);
		goto error_free;
	}
	ret = gpio_direction_output(CON_GPIO, 1);
	if (ret)
		goto error_gpio;

	jz_tcu_disable_counter(tdev->tcu);
	jz_tcu_stop_counter(tdev->tcu);
	tdev->tcu->irq_type = FULL_IRQ_MODE;
	tdev->tcu->clk_src = TCU_CLKSRC_EXT; // 24M
	tdev->tcu->prescale = TCU_PRESCALE;
	jz_tcu_config_chn(tdev->tcu);

	timer_set_time(tdev, def_time);

	tdev->irqn = platform_get_irq(pdev, 0);
	if (tdev->irqn < 0) {
		ret = tdev->irqn;
		dev_err(&pdev->dev, "Failed to get platform irq: %d\n", ret);
		goto error_gpio;
	}
	ret = request_irq(tdev->irqn, timer_interrupt, 0, "tcu_irq", tdev);
	if (ret) {
		dev_err(&pdev->dev, "Failed to request irq %d\n", ret);
		goto error_gpio;
	}
	disable_irq(tdev->irqn);

	platform_set_drvdata(pdev, tdev);

	tdev->misc_dev.minor = MISC_DYNAMIC_MINOR;
	tdev->misc_dev.name = "timer";
	tdev->misc_dev.fops = &timer_fops;
	ret = misc_register(&tdev->misc_dev);
	if (ret < 0) {
		dev_err(&pdev->dev, "misc_register failed\n");
		goto error_misc_register;
	}

	return 0;

error_misc_register:
	free_irq(tdev->irqn, tdev);
error_gpio:
	gpio_free(CON_GPIO);
error_free:
	kfree(tdev);
	return ret;
}

static int timer_remove(struct platform_device *pdev)
{
	struct timer_dev *tdev = platform_get_drvdata(pdev);

	misc_deregister(&tdev->misc_dev);
	if (tdev->running)
		timer_stop(tdev);
	free_irq(tdev->irqn, tdev);
	gpio_free(CON_GPIO);
	kfree(tdev);

	return 0;
}

/* the timer channel; the driver has its own name, as other drivers are called like a channel, too */
static const struct platform_device_id timer_ids[] = {
	{ "tcu_chn3" },
	{},
};

static struct platform_driver timer_driver = {
	.id_table = timer_ids,
	.probe = timer_probe,
	.remove = timer_remove,
	.driver = {
		.name = "timer-t23",
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,	/* an open file must not lose its device */
	},
};

static int __init sample_timer_init(void)
{
	return platform_driver_register(&timer_driver);
}

static void __exit sample_timer_exit(void)
{
	platform_driver_unregister(&timer_driver);
}

module_init(sample_timer_init);
module_exit(sample_timer_exit);

MODULE_LICENSE("GPL");
