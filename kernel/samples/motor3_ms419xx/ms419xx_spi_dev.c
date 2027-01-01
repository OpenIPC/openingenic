/*
 * X1000 SoC SPI_NAND driver
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General  Public License as published by the
 * Free Software Foundation;  either version 2 of the License, or (at your
 * option) any later version.

 *  You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 * */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/spi/spi.h>
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc.h"
#endif
#include "ms419xx_spi_dev.h"

#define SPIDEV_BUF_SIZE	8

static struct spi_device *g_spi;
static DEFINE_MUTEX(g_spi_lock);	/* g_spi and the two buffers */
/* The controller may use DMA, so these can't be on the stack. */
static unsigned char *g_wbuf;
static unsigned char *g_rbuf;

int jz_spidev_read(int addr, char addr_size, int *value, char value_size)
{
	struct spi_message message;
	struct spi_transfer transfer[2];
	int ret;

	if (addr_size < 1 || addr_size > 4 || value_size < 1 || value_size > 4)
		return -EINVAL;

	mutex_lock(&g_spi_lock);
	if (!g_spi) {
		ret = -ENODEV;
		goto out;
	}

	spi_message_init(&message);
	memset(&transfer, 0, sizeof(transfer));
	memset(g_wbuf, 0, SPIDEV_BUF_SIZE);
	memset(g_rbuf, 0, SPIDEV_BUF_SIZE);

	g_wbuf[0] = (addr | 0x40) & 0xff;

	transfer[0].tx_buf = g_wbuf;
	transfer[0].len = addr_size;
	spi_message_add_tail(&transfer[0], &message);

	transfer[1].rx_buf = g_rbuf;
	transfer[1].len = value_size;
	transfer[1].cs_change = 1;
	spi_message_add_tail(&transfer[1], &message);

	ret = spi_sync(g_spi, &message);
	if (ret)
		printk_ratelimited(KERN_ERR "ms419xx: spi read error %d\n", ret);
	else
		*value = g_rbuf[0] | g_rbuf[1] << 8 | g_rbuf[2] << 16 | g_rbuf[3] << 24;
out:
	mutex_unlock(&g_spi_lock);
	return ret;
}

int jz_spidev_write(int addr, char addr_size, int value, char value_size)
{
	struct spi_message message;
	struct spi_transfer transfer[1];
	int ret;

	/* the buffer below is laid out for these only */
	if (addr_size != 1 || value_size < 1 || value_size > 2)
		return -EINVAL;

	mutex_lock(&g_spi_lock);
	if (!g_spi) {
		ret = -ENODEV;
		goto out;
	}

	spi_message_init(&message);
	memset(&transfer, 0, sizeof(transfer));

	g_wbuf[0] = addr & 0xff;
	g_wbuf[1] = value & 0xff;
	g_wbuf[2] = (value >> 8) & 0xff;

	transfer[0].tx_buf = g_wbuf;
	transfer[0].len = addr_size + value_size;
	transfer[0].cs_change = 1;
	spi_message_add_tail(&transfer[0], &message);

	ret = spi_sync(g_spi, &message);
	if (ret) {
		printk_ratelimited(KERN_ERR "ms419xx: spi write error %d\n", ret);
		ret = -EIO;
	}
out:
	mutex_unlock(&g_spi_lock);
	return ret;
}

static int jz_spidev_probe(struct spi_device *spi)
{
	int ret;

	spi->mode = SPI_MODE_3 | SPI_CS_HIGH | SPI_LSB_FIRST | SPI_CPOL | SPI_CPHA;
	ret = spi_setup(spi);
	if (ret) {
		dev_err(&spi->dev, "spi_setup error %d\n", ret);
		return ret;
	}

	mutex_lock(&g_spi_lock);
	g_spi = spi;
	mutex_unlock(&g_spi_lock);
	return 0;
}

static int jz_spidev_remove(struct spi_device *spi)
{
	mutex_lock(&g_spi_lock);
	if (g_spi == spi)
		g_spi = NULL;
	mutex_unlock(&g_spi_lock);
	return 0;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
static void jz_spidev_remove_void(struct spi_device *spi)
{
	jz_spidev_remove(spi);
}
#define jz_spidev_remove jz_spidev_remove_void
#endif

static const struct spi_device_id jz_id_table[] = {
	{
		.name = "spidev",
	},
	{}
};

static struct spi_driver jz_spidev_driver = {
	.driver = {
		.name   = "spidev",
		.owner  = THIS_MODULE,
	},
	.id_table   = jz_id_table,
	.probe      = jz_spidev_probe,
	.remove     = jz_spidev_remove,
};

static struct spi_device *jz_spi_device;

/* On T30 the board file of the kernel has to register the "spidev" device. New kernels have no board files. */
#if !defined(CONFIG_SOC_T30) || LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
static struct spi_board_info jz_spi_board_info[] = {
	[0] = {
		.modalias       = "spidev",
		.bus_num           = 0,//SPI0 = 0; SPI1 = 1
		.chip_select    = 0,//if SPI0:0->use chip_select 0, 1->use chip_select 1;
							//if SPI1:0->use chip_select 0, SPI 1 only support chip_select 0;
		.max_speed_hz   = 1200000,
		.mode = SPI_CS_HIGH | SPI_LSB_FIRST | SPI_CPOL | SPI_CPHA,
	},
};

static void jz_spidev_add_device(void)
{
	struct spi_master *jz_spi_master;

	jz_spi_master = spi_busnum_to_master(jz_spi_board_info->bus_num);
	if (!jz_spi_master) {
		printk(KERN_ERR "ms419xx: there is no spi bus %d\n", jz_spi_board_info->bus_num);
		return;
	}
	/* This fails if the board file has a device there already.  The driver takes that one then. */
	jz_spi_device = spi_new_device(jz_spi_master, jz_spi_board_info);
	spi_master_put(jz_spi_master);
}
#else
static void jz_spidev_add_device(void)
{
}
#endif

int jz_spidev_init(void)
{
	int ret;

	g_wbuf = kzalloc(SPIDEV_BUF_SIZE, GFP_KERNEL);
	g_rbuf = kzalloc(SPIDEV_BUF_SIZE, GFP_KERNEL);
	if (!g_wbuf || !g_rbuf) {
		ret = -ENOMEM;
		goto error_buf;
	}

	jz_spidev_add_device();

	ret = spi_register_driver(&jz_spidev_driver);
	if (ret)
		goto error_driver;

	if (!g_spi) {
		printk(KERN_ERR "ms419xx: no spi device\n");
		ret = -ENODEV;
		goto error_device;
	}
	return 0;

error_device:
	spi_unregister_driver(&jz_spidev_driver);
error_driver:
	if (jz_spi_device)
		spi_unregister_device(jz_spi_device);
	jz_spi_device = NULL;
error_buf:
	kfree(g_rbuf);
	kfree(g_wbuf);
	return ret;
}

void jz_spidev_exit(void)
{
	spi_unregister_driver(&jz_spidev_driver);
	if (jz_spi_device)
		spi_unregister_device(jz_spi_device);
	jz_spi_device = NULL;
	kfree(g_rbuf);
	kfree(g_wbuf);
}
