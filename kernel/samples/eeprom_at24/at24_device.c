// SPDX-License-Identifier: GPL-2.0
/*
 * The same for a new kernel. Its own at24 driver does all that the copy in at24.c does, and gives the contents to other
 * drivers, too. So this only tells it that there is a 24c16 at address 0x50 of I2C bus 1; the contents are in the file
 * "eeprom" of the device, as before. A board should have the chip in its device tree instead.
 */
#include <linux/i2c.h>
#include <linux/kmod.h>
#include <linux/module.h>
#include <linux/property.h>

#define I2C_ADAPTER_ID 1

static const struct property_entry at24_properties[] = {
	PROPERTY_ENTRY_U32("pagesize", 16),
	{ }
};

static const struct software_node at24_node = {
	.properties = at24_properties,
};

static struct i2c_client *at24_client;

static int __init at24_init(void)
{
	struct i2c_board_info info = {
		I2C_BOARD_INFO("24c16", 0x50),
		.swnode = &at24_node,
	};
	struct i2c_adapter *adapter = i2c_get_adapter(I2C_ADAPTER_ID);

	if (!adapter) {
		pr_err("eeprom_at24: there is no I2C bus %d\n", I2C_ADAPTER_ID);
		return -ENODEV;
	}
	at24_client = i2c_new_client_device(adapter, &info);
	i2c_put_adapter(adapter);
	if (IS_ERR(at24_client))
		return PTR_ERR(at24_client);

	request_module("at24");
	if (!at24_client->dev.driver)
		pr_warn("eeprom_at24: no chip answers at address 0x50, or the kernel has no CONFIG_EEPROM_AT24\n");
	return 0;
}

static void __exit at24_exit(void)
{
	i2c_unregister_device(at24_client);
}

module_init(at24_init);
module_exit(at24_exit);

MODULE_DESCRIPTION("24c16 on I2C bus 1, for the at24 driver of the kernel");
MODULE_LICENSE("GPL");
