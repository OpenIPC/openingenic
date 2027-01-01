/*
 * Copyright (c) 2016 Engenic Semiconductor Co., Ltd.
 *              http://www.ingenic.com/
 *
 * JZ-T20 orion board lcd setup routines.
 * LCD control code for truly
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <linux/delay.h>
#include <linux/gpio.h>
#include <linux/slab.h>
#include <linux/fb.h>
#include <linux/lcd.h>
#include <soc/base.h>
#include <soc/gpio.h>
#include <soc/irq.h>
#include "include/jzfb.h"
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc.h"
#endif

/*
 * The pins of the board.  These are an example for T31; change them, and
 * SLCD_PINS below, to what your board uses.
 */
#define GPIO_LCD_CS            GPIO_PB(20)
#define GPIO_LCD_RD            GPIO_PB(18)
#define GPIO_BL_PWR_EN         GPIO_PC(18)
#define GPIO_LCD_RST           GPIO_PC(19)

/* Data and control pins of the controller, port B, function 3 */
#define SLCD_PINS              (0x3f<<6 | 0x3<<13 | 0x3<<15 | 0x1<<21)

/*ifdef is 18bit,6-6-6 ,ifndef default 5-6-6*/
/* #define CONFIG_SLCD_TRULY_18BIT */

struct truly_tft240240_data {
	int lcd_power;
	struct lcd_device *lcd;
	struct lcd_platform_data *ctrl;
};

static const struct gpio truly_tft240240_gpios[] = {
	{ GPIO_LCD_RST,		GPIOF_OUT_INIT_HIGH,	"lcd rst" },
	{ GPIO_LCD_CS,		GPIOF_OUT_INIT_HIGH,	"lcd cs" },
	{ GPIO_LCD_RD,		GPIOF_OUT_INIT_HIGH,	"lcd rd" },
	{ GPIO_BL_PWR_EN,	GPIOF_OUT_INIT_LOW,	"BL PWR" },
};

static int truly_tft240240_power_reset(struct lcd_device *ld)
{
	gpio_direction_output(GPIO_LCD_RST, 0);
	msleep(20);
	gpio_direction_output(GPIO_LCD_RST, 1);
	msleep(10);

	return 0;
}

static int truly_tft240240_power_on(struct lcd_device *ld, int enable)
{
	if (enable) {
		gpio_direction_output(GPIO_LCD_CS, 1);
		gpio_direction_output(GPIO_LCD_RD, 1);

		truly_tft240240_power_reset(ld);

		msleep(5);
		gpio_direction_output(GPIO_LCD_CS, 0);
	} else {
		gpio_direction_output(GPIO_BL_PWR_EN, 0);
		msleep(5);
		gpio_direction_output(GPIO_LCD_CS, 0);
		gpio_direction_output(GPIO_LCD_RD, 0);
		gpio_direction_output(GPIO_LCD_RST, 0);
	}
	return 0;
}

static struct lcd_platform_data truly_tft240240_pdata = {
	.reset    = truly_tft240240_power_reset,
	.power_on = truly_tft240240_power_on,
};

static struct smart_lcd_data_table truly_tft240240_data_table[] = {
	/* LCD init code */
	{SMART_CONFIG_CMD, 0x01},  //soft reset, 120 ms = 120 000 us
	{SMART_CONFIG_UDELAY, 120000},
	{SMART_CONFIG_CMD, 0x11},
	{SMART_CONFIG_UDELAY, 5000},	  /* sleep out 5 ms  */

	{SMART_CONFIG_CMD, 0x36},
#ifdef	CONFIG_TRULY_240X320_ROTATE_180
	/*{0x36, 0xc0, 2, 0}, //40*/
	{SMART_CONFIG_DATA, 0xd0}, //40
#else
	{SMART_CONFIG_DATA, 0x00}, //40
#endif

	{SMART_CONFIG_CMD, 0x2a},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0xef},

	{SMART_CONFIG_CMD, 0x2b},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0xef},


	{SMART_CONFIG_CMD, 0x3a},
#if defined(CONFIG_SLCD_TRULY_18BIT)  //if 18bit/pixel unusual. try to use 16bit/pixel
	{SMART_CONFIG_DATA, 0x06}, //6-6-6
#else
	{SMART_CONFIG_DATA, 0x05}, //5-6-5
#endif

	{SMART_CONFIG_CMD, 0xb2},
	{SMART_CONFIG_DATA, 0x7f},
	{SMART_CONFIG_DATA, 0x7f},
	{SMART_CONFIG_DATA, 0x01},
	{SMART_CONFIG_DATA, 0xde},
	{SMART_CONFIG_DATA, 0x33},

	{SMART_CONFIG_CMD, 0xb3},
	{SMART_CONFIG_DATA, 0x10},
	{SMART_CONFIG_DATA, 0x05},
	{SMART_CONFIG_DATA, 0x0f},

	{SMART_CONFIG_CMD, 0xb4},
	{SMART_CONFIG_DATA, 0x0b},

	{SMART_CONFIG_CMD, 0xb7},
	{SMART_CONFIG_DATA, 0x35},

	{SMART_CONFIG_CMD, 0xbb},
	{SMART_CONFIG_DATA, 0x28}, //23

	{SMART_CONFIG_CMD, 0xbc},
	{SMART_CONFIG_DATA, 0xec},

	{SMART_CONFIG_CMD, 0xc0},
	{SMART_CONFIG_DATA, 0x2c},

	{SMART_CONFIG_CMD, 0xc2},
	{SMART_CONFIG_DATA, 0x01},

	{SMART_CONFIG_CMD, 0xc3},
	{SMART_CONFIG_DATA, 0x1e}, //14

	{SMART_CONFIG_CMD, 0xc4},
	{SMART_CONFIG_DATA, 0x20},

	{SMART_CONFIG_CMD, 0xc6},
	/*{SMART_CONFIG_DATA, 0x14},*/
	{SMART_CONFIG_DATA, 0x1F},

	{SMART_CONFIG_CMD, 0xd0},
	{SMART_CONFIG_DATA, 0xa4},
	{SMART_CONFIG_DATA, 0xa1},

	{SMART_CONFIG_CMD, 0xe0},
	{SMART_CONFIG_DATA, 0xd0},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0x08},
	{SMART_CONFIG_DATA, 0x07},
	{SMART_CONFIG_DATA, 0x05},
	{SMART_CONFIG_DATA, 0x29},
	{SMART_CONFIG_DATA, 0x54},
	{SMART_CONFIG_DATA, 0x41},
	{SMART_CONFIG_DATA, 0x3c},
	{SMART_CONFIG_DATA, 0x17},
	{SMART_CONFIG_DATA, 0x15},
	{SMART_CONFIG_DATA, 0x1a},
	{SMART_CONFIG_DATA, 0x20},

	{SMART_CONFIG_CMD, 0xe1},
	{SMART_CONFIG_DATA, 0xd0},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0x00},
	{SMART_CONFIG_DATA, 0x08},
	{SMART_CONFIG_DATA, 0x07},
	{SMART_CONFIG_DATA, 0x04},
	{SMART_CONFIG_DATA, 0x29},
	{SMART_CONFIG_DATA, 0x44},
	{SMART_CONFIG_DATA, 0x42},
	{SMART_CONFIG_DATA, 0x3b},
	{SMART_CONFIG_DATA, 0x16},
	{SMART_CONFIG_DATA, 0x15},
	{SMART_CONFIG_DATA, 0x1b},
	{SMART_CONFIG_DATA, 0x1f},

	{SMART_CONFIG_CMD, 0x35}, // TE on
	{SMART_CONFIG_DATA, 0x00}, // TE mode: 0, mode1; 1, mode2
	//{SMART_CONFIG_CMD, 0x34}, // TE off

	/* {SMART_CONFIG_CMD, 0x30}, */
	/* {SMART_CONFIG_DATA, 0}, */
	/* {SMART_CONFIG_DATA, 0x30}, */
	/* {SMART_CONFIG_DATA, 0}, */
	/* {SMART_CONFIG_DATA, 0xc0}, */
	/* {SMART_CONFIG_CMD, 0x12}, */

	{SMART_CONFIG_CMD, 0x29},

	/* set window size*/
	{SMART_CONFIG_CMD, 0x2a},
	{SMART_CONFIG_DATA, 0},
	{SMART_CONFIG_DATA, 0},
	{SMART_CONFIG_DATA, (239>> 8) & 0xff},
	{SMART_CONFIG_DATA, 239 & 0xff},
#ifdef	CONFIG_TRULY_240X320_ROTATE_180
	{SMART_CONFIG_CMD, 0x2b},
	{SMART_CONFIG_DATA, ((320-240)>>8)&0xff},
	{SMART_CONFIG_DATA, ((320-240)>>0)&0xff},
	{SMART_CONFIG_DATA, ((320-1)>>8) & 0xff},
	{SMART_CONFIG_DATA, ((320-1)>>0) & 0xff},
#else
	{SMART_CONFIG_CMD, 0x2b},
	{SMART_CONFIG_DATA, 0},
	{SMART_CONFIG_DATA, 0},
	{SMART_CONFIG_DATA, (239>> 8) & 0xff},
	{SMART_CONFIG_DATA, 239 & 0xff},
#endif
	{SMART_CONFIG_CMD, 0x2C},
	{SMART_CONFIG_CMD, 0x2C},
	{SMART_CONFIG_CMD, 0x2C},
	{SMART_CONFIG_CMD, 0x2C},

};

static unsigned long truly_cmd_buf[] = {
	0x2C2C2C2C,
};

static struct fb_videomode jzfb0_videomode = {
	.name = "240x240",
	.refresh = 60,
	.xres = 240,
	.yres = 240,
	.pixclock = KHZ2PICOS(25000),
	.left_margin = 0,
	.right_margin = 0,
	.upper_margin = 0,
	.lower_margin = 0,
	.hsync_len = 0,
	.vsync_len = 0,
	.sync = FB_SYNC_HOR_HIGH_ACT | FB_SYNC_VERT_HIGH_ACT,
	.vmode = FB_VMODE_NONINTERLACED,
	.flag = 0,
};

static struct jzfb_platform_data jzfb_pdata = {
	.num_modes = 1,
	.modes = &jzfb0_videomode,
	.lcd_type = LCD_TYPE_SLCD,
	.bpp    = 16,
	.width = 240,
	.height = 240,
	.pinmd  = 0,
	/* rsply_cmd_high setting of LCDC should correspond with LCD.  */
	.smart_config.rsply_cmd_high       = 0,
	.smart_config.csply_active_high    = 0,
	.smart_config.cfg_fmt_conv =  1,
	/* write graphic ram command, in word, for example 8-bit bus, write_gram_cmd=C3C2C1C0. */
	.smart_config.write_gram_cmd = truly_cmd_buf,
	.smart_config.length_cmd = ARRAY_SIZE(truly_cmd_buf),
	.smart_config.bus_width = 8,
	.smart_config.length_data_table =  ARRAY_SIZE(truly_tft240240_data_table),
	.smart_config.data_table = truly_tft240240_data_table,
	.dither_enable = 0,
};

static int truly_tft240240_set_power(struct lcd_device *lcd, int power)
{
	struct truly_tft240240_data *dev = lcd_get_data(lcd);

	if (!power && dev->lcd_power) {
		dev->ctrl->power_on(lcd, 1);
		gpio_direction_output(GPIO_BL_PWR_EN, 1);
	} else if (power && !dev->lcd_power) {
		if (dev->ctrl->reset)
			dev->ctrl->reset(lcd);
		dev->ctrl->power_on(lcd, 0);
	}
	dev->lcd_power = power;
	return 0;
}

static int truly_tft240240_get_power(struct lcd_device *lcd)
{
	struct truly_tft240240_data *dev = lcd_get_data(lcd);

	return dev->lcd_power;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
static int truly_tft240240_set_mode(struct lcd_device *lcd, u32 xres, u32 yres)
#else
static int truly_tft240240_set_mode(struct lcd_device *lcd, struct fb_videomode *mode)
#endif
{
	return 0;
}

static struct lcd_ops truly_tft240240_ops = {
	.set_power = truly_tft240240_set_power,
	.get_power = truly_tft240240_get_power,
	.set_mode = truly_tft240240_set_mode,
};

static int truly_tft240240_probe(struct platform_device *pdev)
{
	struct truly_tft240240_data *dev;
	int ret;

	dev = kzalloc(sizeof(struct truly_tft240240_data), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	dev->ctrl = pdev->dev.platform_data;
	if (!dev->ctrl || !dev->ctrl->power_on) {
		dev_err(&pdev->dev, "no platform data!\n");
		ret = -EINVAL;
		goto err_free;
	}

	ret = gpio_request_array(truly_tft240240_gpios, ARRAY_SIZE(truly_tft240240_gpios));
	if (ret) {
		dev_err(&pdev->dev, "can't request the pins: %d\n", ret);
		goto err_free;
	}

	dev->ctrl->power_on(NULL, 1);
	dev->lcd_power = FB_BLANK_UNBLANK;

	dev->lcd = lcd_device_register("truly_tft240240_slcd", &pdev->dev,
				       dev, &truly_tft240240_ops);
	if (IS_ERR(dev->lcd)) {
		ret = PTR_ERR(dev->lcd);
		dev_err(&pdev->dev, "lcd device register error: %d\n", ret);
		goto err_power_off;
	}

	gpio_direction_output(GPIO_BL_PWR_EN, 1);
	dev_set_drvdata(&pdev->dev, dev);
	return 0;

err_power_off:
	dev->ctrl->power_on(NULL, 0);
	gpio_free_array(truly_tft240240_gpios, ARRAY_SIZE(truly_tft240240_gpios));
err_free:
	kfree(dev);
	return ret;
}

static int truly_tft240240_remove(struct platform_device *pdev)
{
	struct truly_tft240240_data *dev = dev_get_drvdata(&pdev->dev);

	lcd_device_unregister(dev->lcd);
	if (dev->lcd_power == FB_BLANK_UNBLANK)
		dev->ctrl->power_on(NULL, 0);
	gpio_free_array(truly_tft240240_gpios, ARRAY_SIZE(truly_tft240240_gpios));
	dev_set_drvdata(&pdev->dev, NULL);
	kfree(dev);

	return 0;
}

static struct platform_driver truly_tft240240_driver = {
	.driver		= {
		.name	= "truly_tft240240_slcd",
		.owner	= THIS_MODULE,
	},
	.probe		= truly_tft240240_probe,
	.remove		= truly_tft240240_remove,
};

static const struct resource jz_fb_resources[] = {
	[0] = {
		.start = LCDC_IOBASE,
		.end = LCDC_IOBASE + 0x10000 - 1,
		.flags = IORESOURCE_MEM,
	},
	[1] = {
		.start = IRQ_LCDC,
		.end = IRQ_LCDC,
		.flags = IORESOURCE_IRQ,
	},
};

/*
 * Both devices are allocated by the platform core: jzfb may still hold its
 * device when this module is gone.
 */
static const struct platform_device_info truly_tft240240_info = {
	.name		= "truly_tft240240_slcd",
	.id		= 0,
	.data		= &truly_tft240240_pdata,
	.size_data	= sizeof(truly_tft240240_pdata),
};

static const struct platform_device_info jz_fb_info = {
	.name		= "jz-fb",
	.id		= 0,
	.res		= jz_fb_resources,
	.num_res	= ARRAY_SIZE(jz_fb_resources),
	.data		= &jzfb_pdata,
	.size_data	= sizeof(jzfb_pdata),
	.dma_mask	= DMA_BIT_MASK(32),
};

static struct platform_device *truly_tft240240_device;
static struct platform_device *jz_fb_device;

static int __init truly_tft240240_init(void)
{
	int ret;

	ret = jzgpio_set_func(GPIO_PORT_B, GPIO_FUNC_3, SLCD_PINS);
	if (ret < 0)
		return ret;

	ret = platform_driver_register(&truly_tft240240_driver);
	if (ret)
		return ret;

	truly_tft240240_device = platform_device_register_full(&truly_tft240240_info);
	if (IS_ERR(truly_tft240240_device)) {
		ret = PTR_ERR(truly_tft240240_device);
		goto err_driver;
	}
	/* the panel needs its reset before jzfb sends it the init table */
	if (!platform_get_drvdata(truly_tft240240_device)) {
		ret = -ENODEV;
		goto err_panel;
	}

	jz_fb_device = platform_device_register_full(&jz_fb_info);
	if (IS_ERR(jz_fb_device)) {
		ret = PTR_ERR(jz_fb_device);
		goto err_panel;
	}
	return 0;

err_panel:
	platform_device_unregister(truly_tft240240_device);
err_driver:
	platform_driver_unregister(&truly_tft240240_driver);
	return ret;
}
module_init(truly_tft240240_init);

static void __exit truly_tft240240_exit(void)
{
	platform_device_unregister(jz_fb_device);
	platform_device_unregister(truly_tft240240_device);
	platform_driver_unregister(&truly_tft240240_driver);
}
module_exit(truly_tft240240_exit);

MODULE_DESCRIPTION("TRULY TFT240240 lcd panel driver");
MODULE_LICENSE("GPL");
