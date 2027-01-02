/* SPDX-License-Identifier: GPL-2.0 */
/* Platform data for i2c-gpio with GPIO numbers. New kernels take the lines from the device tree. */
#ifndef __LINUX_I2C_GPIO_H__
#define __LINUX_I2C_GPIO_H__

struct i2c_gpio_platform_data {
	unsigned int	sda_pin;
	unsigned int	scl_pin;
	int		udelay;
	int		timeout;
	unsigned int	sda_is_open_drain:1;
	unsigned int	scl_is_open_drain:1;
	unsigned int	scl_is_output_only:1;
};

#endif
