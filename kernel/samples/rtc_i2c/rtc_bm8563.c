/*
 * rtc_bm8563.c
 *
 * Copyright (C) 2012 Ingenic Semiconductor Co., Ltd.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 */

/*
 * Shows how to talk to a clock chip (BM8563) over I2C: reading /proc/jz/rtc/date puts the chip's time into the kernel log,
 * writing anything to it sets the chip to a fixed time, 2021-04-29 14:12:00. The system's clock has nothing to do with it:
 * for that use the kernel's own driver for this chip, rtc-pcf8563.
 */

#include <linux/init.h>
#include <linux/module.h>
#include <linux/i2c.h>
#include <linux/bcd.h>
#include <linux/fs.h>
#include <linux/types.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/proc_fs.h>
#include <jz_proc.h>

static unsigned i2c_adapter_nr = 1;
module_param(i2c_adapter_nr, uint, 0644);
MODULE_PARM_DESC(i2c_adapter_nr, "sensor used i2c_adapter nr");

#define RTC_IOC_MAGIC  'S'
#define IOCTL_RTC_GET	_IO(RTC_IOC_MAGIC, 100)
#define IOCTL_RTC_SET	_IO(RTC_IOC_MAGIC, 101)

#define RTC_I2C_ADDR	0x51
#define RTC_REG_CTRL	0x00

/* registers and valid bits, in the order year, month, day, hour, minute, second */
static const struct {
	uint8_t addr;
	uint8_t mask;
	uint8_t set;	/* what a write to the proc file sets */
} rtc_date[] = {
	{0x08, 0xff, 0x21},
	{0x07, 0x1f, 0x04},
	{0x05, 0x3f, 0x29},
	{0x04, 0x3f, 0x14},
	{0x03, 0x7f, 0x12},
	{0x02, 0x7f, 0x00},
};

static int rtc_i2c_write(struct i2c_adapter *adap, uint8_t addr, uint8_t value)
{
	uint8_t buf[2] = {addr, value};
	struct i2c_msg msg = {
		.addr	= RTC_I2C_ADDR,
		.flags	= 0,
		.len	= sizeof(buf),
		.buf	= buf,
	};
	int ret;

	ret = i2c_transfer(adap, &msg, 1);
	if (ret < 0)
		return ret;
	return ret == 1 ? 0 : -EIO;
}

static int rtc_i2c_read(struct i2c_adapter *adap, uint8_t addr, uint8_t *value)
{
	struct i2c_msg msg[2] = {
		[0] = {
			.addr	= RTC_I2C_ADDR,
			.flags	= 0,
			.len	= 1,
			.buf	= &addr,
		},
		[1] = {
			.addr	= RTC_I2C_ADDR,
			.flags	= I2C_M_RD,
			.len	= 1,
			.buf	= value,
		}
	};
	int ret;

	ret = i2c_transfer(adap, msg, 2);
	if (ret < 0)
		return ret;
	return ret == 2 ? 0 : -EIO;
}

static int rtc_set_time(struct i2c_adapter *adap)
{
	int i, ret;

	ret = rtc_i2c_write(adap, RTC_REG_CTRL, 0x0);
	for (i = 0; i < ARRAY_SIZE(rtc_date) && !ret; i++)
		ret = rtc_i2c_write(adap, rtc_date[i].addr, rtc_date[i].set);
	return ret;
}

static int rtc_get_time(struct i2c_adapter *adap)
{
	uint8_t date[ARRAY_SIZE(rtc_date)];
	int i, ret;

	ret = rtc_i2c_write(adap, RTC_REG_CTRL, 0x0);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(rtc_date); i++) {
		ret = rtc_i2c_read(adap, rtc_date[i].addr, &date[i]);
		if (ret)
			return ret;
		date[i] = bcd2bin(date[i] & rtc_date[i].mask);
	}
	printk(KERN_INFO "year:20%02d month:%d day:%d hour:%d minute:%d second:%d\n",
	       date[0], date[1], date[2], date[3], date[4], date[5]);
	return 0;
}

static int rtc_open(struct inode *inode, struct file *filp)
{
	return 0;
}

static ssize_t rtc_read(struct file *filp, char __user *buf, size_t count, loff_t *f_pos)
{
	return 0;
}

static ssize_t rtc_write(struct file *filp, const char __user *buf, size_t len, loff_t *off)
{
	return len;
}

static long rtc_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	switch (cmd) {
	case IOCTL_RTC_GET:
	case IOCTL_RTC_SET:
		/* accepted, but the sample does nothing for them: the time goes through the proc file */
		return 0;
	default:
		return -ENOTTY;
	}
}

static int rtc_release(struct inode *inode, struct file *filp)
{
	return 0;
}

static const struct file_operations rtc_fops = {
	.owner = THIS_MODULE,
	.open = rtc_open,
	.read = rtc_read,
	.write = rtc_write,
	.unlocked_ioctl = rtc_ioctl,
	.release = rtc_release,
};

static struct miscdevice misc_rtc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "rtc",
	.fops = &rtc_fops,
};

static int rtc_proc_do(int (*fn)(struct i2c_adapter *adap))
{
	struct i2c_adapter *adap;
	int ret;

	adap = i2c_get_adapter(i2c_adapter_nr);
	if (!adap) {
		printk(KERN_ERR "rtc: no i2c adapter %u\n", i2c_adapter_nr);
		return -ENODEV;
	}
	ret = fn(adap);
	i2c_put_adapter(adap);
	return ret;
}

static ssize_t rtc_proc_read(struct file *filp, char __user *buf, size_t count, loff_t *f_pos)
{
	return rtc_proc_do(rtc_get_time);
}

static ssize_t rtc_proc_write(struct file *filp, const char __user *buf, size_t len, loff_t *off)
{
	int ret = rtc_proc_do(rtc_set_time);

	return ret ? ret : len;
}

static const struct file_operations rtc_proc_fops = {
	.owner = THIS_MODULE,
	.read = rtc_proc_read,
	.write = rtc_proc_write,
};

static struct proc_dir_entry *g_rtc_proc;

static int __init init_rtc(void)
{
	int ret;

	g_rtc_proc = jz_proc_mkdir("rtc");
	if (!g_rtc_proc)
		return -ENOMEM;
	if (!proc_create_data("date", S_IRUGO | S_IWUSR, g_rtc_proc, &rtc_proc_fops, NULL)) {
		ret = -ENOMEM;
		goto err_proc;
	}
	ret = misc_register(&misc_rtc);
	if (ret) {
		printk(KERN_ERR "rtc misc_register failed\n");
		goto err_proc;
	}
	return 0;

err_proc:
	proc_remove(g_rtc_proc);
	return ret;
}

static void __exit exit_rtc(void)
{
	proc_remove(g_rtc_proc);
	misc_deregister(&misc_rtc);
}

module_init(init_rtc);
module_exit(exit_rtc);

MODULE_DESCRIPTION("A Simple driver for get rtc info ");
MODULE_LICENSE("GPL");
