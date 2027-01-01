// SPDX-License-Identifier: GPL-2.0
/*
 * The same for a new kernel. Its own spinand driver knows many more chips than sample_spi_nand.c, so this only tells it
 * that there is a chip on chip select 0 of SSI0. The partitions come from mtdparts= or from the device tree, where a
 * board should have the chip itself, too.
 */
#include <linux/kmod.h>
#include <linux/module.h>
#include <linux/spi/spi.h>
#include "../../compat/misc.h"

static struct spi_device *spi_nand;

static int __init spi_nand_init(void)
{
	struct spi_board_info info = {
		.modalias = "spi-nand",
		.max_speed_hz = 25000000,
		.mode = SPI_MODE_3,
	};
	struct spi_controller *ctlr = spi_busnum_to_master(0);

	if (!ctlr) {
		pr_err("jz_spi_nand: there is no SSI0: it needs the driver spi-ingenic and a node in the device tree\n");
		return -ENODEV;
	}
	spi_nand = spi_new_device(ctlr, &info);
	spi_controller_put(ctlr);
	if (!spi_nand)
		return -EBUSY;

	request_module("spinand");
	if (!spi_nand->dev.driver)
		pr_warn("jz_spi_nand: the kernel's spinand driver does not have the chip (CONFIG_MTD_SPI_NAND)\n");
	return 0;
}

static void __exit spi_nand_exit(void)
{
	spi_unregister_device(spi_nand);
}

module_init(spi_nand_init);
module_exit(spi_nand_exit);

MODULE_DESCRIPTION("SPI NAND on SSI0, for the spinand driver of the kernel");
MODULE_LICENSE("GPL");
