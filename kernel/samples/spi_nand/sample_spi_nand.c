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
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/jiffies.h>
#include <linux/log2.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/string.h>

#include <linux/spi/spi.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/nand.h>
#include <linux/mtd/partitions.h>
#include "sample_spi_nand.h"

#define DRVNAME "jz_spi_nand"

/* Much longer than any operation of the supported chips takes */
#define SPINAND_TIMEOUT	msecs_to_jiffies(400)

#define SPINAND_CMD_LEN	8	/* room for a command and its address */

struct jz_spi_nandflash {
	struct spi_device   *spi;
	struct mutex        lock;	/* the chip and the buffers below */
	struct mtd_info     mtd;
	struct nand_chip    chip;	/* only for the bad block table of nand_bbt.c */

	u32 tRD;	/* Read From Array */
	u32 tPROG;	/* Page Programming Time */
	u32 tBERS;	/* Block Erase Time */
	unsigned short column_cmdaddr_bits;/* read from cache ,the bits of cmd + addr */

	/* The SPI driver may use DMA, so nothing is sent from the stack */
	u8 *command;
	u8 *status;
	u8 *data;	/* command, page and oob */
};

static const struct spi_device_id jz_id_table[] = {
	{
		.name = "jz_spi_nand",
	},
	{ }
};

#define SIZE_NAND0  (0x100000 * 16)
#define SIZE_NAND1 0x800000
#define SIZE_NAND2 0x800000
static struct mtd_partition jz_mtd_spinand_partition[] = {
	{
		.name =     "nand0",
		.offset =   0,
		.size =     SIZE_NAND0,
	},
	{
		.name =     "nand1",
		.offset =   SIZE_NAND0,
		.size =     SIZE_NAND1,
	},
	{
		.name =     "nand2",
		.offset =   SIZE_NAND1 + SIZE_NAND0,
		.size =     SIZE_NAND2,
	},
};

static struct jz_spi_support jz_spi_nand_support_table[] = {
	{
		.id_manufactory = 0xc2,
		.id_device = 0x12,
		.name = "MX35LF1GE4AB",
		.page_size = 2 * 1024,
		.oobsize = 64,
		.block_size = 128 * 1024,
		.size = 128 * 1024 * 1024,
		.column_cmdaddr_bits = 24,
		.tRD_maxbusy = 25,
		.tPROG_maxbusy = 600,
		.tBERS_maxbusy = 3500,
	},
	{
		.id_manufactory = 0xc2,
		.id_device = 0x22,
		.name = "MX35LF2GE4AB",
		.page_size = 2 * 1024,
		.oobsize = 64,
		.block_size = 128 * 1024,
		.size = 128 * 1024 * 2048,
		.column_cmdaddr_bits = 24,
		.tRD_maxbusy = 25,
		.tPROG_maxbusy = 600,
		.tBERS_maxbusy = 3500,
	},
	{
		.id_manufactory = 0xc8,
		.id_device = 0xd1,
		.name = "GD5F1GQ4UBYIG",
		.page_size = 2 * 1024,
		.oobsize = 128,
		.block_size = 128 * 1024,
		.size = 128 * 1024 * 1024,
		.column_cmdaddr_bits = 24,
		.tRD_maxbusy = 80,
		.tPROG_maxbusy = 700,
		.tBERS_maxbusy = 5000,
	},
};

/* The chip's own ECC; off for raw access */
#define SPINAND_ECC_ADDR	0xb0
#define SPINAND_ECC_ON		0x10

static struct jz_spi_nand_platform_data jz_spi_nand_data = {
	.jz_spi_support = jz_spi_nand_support_table,
	.num_spi_flash  = ARRAY_SIZE(jz_spi_nand_support_table),
	.mtd_partition  = jz_mtd_spinand_partition,
	.num_partitions = ARRAY_SIZE(jz_mtd_spinand_partition),
};

static struct spi_board_info jz_spi0_board_info = {
	.modalias       =  "jz_spi_nand",
	.platform_data  = &jz_spi_nand_data,
	.controller_data        = 0,
	.max_speed_hz           = 25000000,
	.bus_num                = 0,
	.chip_select            = 0,
};

/* Device created by this module, if the board didn't bring one */
static struct spi_device *jz_spi_nand_device;

/*
 * Send tx, then read rx in the same chip select, if there is an rx.  Ingenic's SPI
 * driver ends the chip select only after a transfer with cs_change.
 */
static int jz_spi_transfer(struct spi_device *spi, const void *tx, size_t txlen,
			   void *rx, size_t rxlen)
{
	struct spi_transfer transfer[2];
	struct spi_message message;
	int ret;

	spi_message_init(&message);
	memset(transfer, 0, sizeof(transfer));

	transfer[0].tx_buf = tx;
	transfer[0].len = txlen;
	spi_message_add_tail(&transfer[0], &message);
	if (rxlen) {
		transfer[1].rx_buf = rx;
		transfer[1].len = rxlen;
		transfer[1].cs_change = 1;
		spi_message_add_tail(&transfer[1], &message);
	} else {
		transfer[0].cs_change = 1;
	}

	ret = spi_sync(spi, &message);
	if (ret)
		dev_err(&spi->dev, "spi transfer failed: %d\n", ret);
	else if (message.actual_length != txlen + rxlen)
		ret = -EIO;
	return ret;
}

static int jz_spi_nandflash_write_enable(struct jz_spi_nandflash *flash)
{
	flash->command[0] = SPINAND_CMD_WREN;
	return jz_spi_transfer(flash->spi, flash->command, 1, NULL, 0);
}

static int jz_spi_nandflash_set_feature(struct jz_spi_nandflash *flash, u8 addr, u8 value)
{
	flash->command[0] = SPINAND_CMD_SET_FEATURE;
	flash->command[1] = addr;
	flash->command[2] = value;
	return jz_spi_transfer(flash->spi, flash->command, 3, NULL, 0);
}

/* Commands with a page address: read into the cache, program, erase */
static int jz_spi_nandflash_page_cmd(struct jz_spi_nandflash *flash, u8 cmd, unsigned int page)
{
	flash->command[0] = cmd;
	flash->command[1] = page >> 16;
	flash->command[2] = page >> 8;
	flash->command[3] = page;
	return jz_spi_transfer(flash->spi, flash->command, 4, NULL, 0);
}

/* Wait until the chip is ready.  Returns its status or an error. */
static int jz_spi_nandflash_wait_ready(struct jz_spi_nandflash *flash)
{
	unsigned long timeout = jiffies + SPINAND_TIMEOUT;
	int last, ret;

	for (;;) {
		last = time_after(jiffies, timeout);

		flash->command[0] = SPINAND_CMD_GET_FEATURE;
		flash->command[1] = SPINAND_FEATURE_ADDR;
		ret = jz_spi_transfer(flash->spi, flash->command, 2, flash->status, 2);
		if (ret)
			return ret;
		if (!(flash->status[0] & SPINAND_IS_BUSY))
			return flash->status[0];
		if (last)
			return -ETIMEDOUT;
		cond_resched();
	}
}

/*
 * Returns 1 if the chip says that the block can't be erased, which is different
 * from a failed transfer: only then the block is bad.
 */
static int jz_spi_nandflash_erase_blk(struct jz_spi_nandflash *flash, uint32_t addr)
{
	int ret;

	ret = jz_spi_nandflash_write_enable(flash);
	if (ret)
		return ret;

	ret = jz_spi_nandflash_page_cmd(flash, SPINAND_CMD_ERASE_128K,
					addr / flash->mtd.writesize);
	if (ret)
		return ret;

	msleep((flash->tBERS + 999) / 1000);
	ret = jz_spi_nandflash_wait_ready(flash);
	if (ret < 0)
		return ret;

	return ret & E_FALI ? 1 : 0;
}

/*
 * Read from one page and its oob area, which follows the page in the chip's
 * cache.  Returns the number of corrected bits as far as the chip tells it, or
 * an error.
 */
static int jz_spi_nandflash_read_page(struct jz_spi_nandflash *flash, unsigned int page,
				      unsigned int column, size_t len, u_char *buf)
{
	unsigned int ecc;
	size_t cmdlen;
	int ret;

	ret = jz_spi_nandflash_page_cmd(flash, SPINAND_CMD_PARD, page);
	if (ret)
		return ret;
	udelay(flash->tRD);
	ret = jz_spi_nandflash_wait_ready(flash);
	if (ret < 0)
		return ret;

	ecc = (ret >> 4) & 0x0f;
	if (ecc == 2) {
		dev_err(&flash->spi->dev, "uncorrectable error in page %u\n", page);
		return -EBADMSG;
	}
	if (ecc == 3)
		ecc = 2;

	if (flash->column_cmdaddr_bits == 24) {
		flash->command[0] = SPINAND_CMD_RDCH;
		flash->command[1] = column >> 8;
		flash->command[2] = column;
		flash->command[3] = 0;
		cmdlen = 4;
	} else {
		/* SPINAND_CMD_RDCH read odd addr may be error */
		flash->command[0] = SPINAND_CMD_FRCH;
		flash->command[1] = 0;
		flash->command[2] = column >> 8;
		flash->command[3] = column;
		flash->command[4] = 0;
		cmdlen = 5;
	}
	ret = jz_spi_transfer(flash->spi, flash->command, cmdlen, flash->data, len);
	if (ret)
		return ret;
	memcpy(buf, flash->data, len);

	return ecc;
}

/* Put data into the chip's cache, from where it is programmed */
static int jz_spi_nandflash_load(struct jz_spi_nandflash *flash, u8 cmd,
				 unsigned int column, size_t len, const u_char *buf)
{
	flash->data[0] = cmd;
	flash->data[1] = column >> 8;
	flash->data[2] = column;
	memcpy(flash->data + 3, buf, len);
	return jz_spi_transfer(flash->spi, flash->data, len + 3, NULL, 0);
}

/* Program one page, its oob area or both */
static int jz_spi_nandflash_write_page(struct jz_spi_nandflash *flash, unsigned int page,
				       const u_char *buf, size_t len,
				       const u_char *oob, unsigned int ooboffs, size_t ooblen)
{
	int ret;

	ret = jz_spi_nandflash_write_enable(flash);
	if (ret)
		return ret;

	if (len) {
		ret = jz_spi_nandflash_load(flash, SPINAND_CMD_PRO_LOAD, 0, len, buf);
	} else {
		/* keep the page as it is */
		ret = jz_spi_nandflash_page_cmd(flash, SPINAND_CMD_PARD, page);
		if (ret)
			return ret;
		udelay(flash->tRD);
		ret = jz_spi_nandflash_wait_ready(flash);
	}
	if (ret < 0)
		return ret;

	if (ooblen) {
		ret = jz_spi_nandflash_load(flash, SPINAND_CMD_PLRd,
					    flash->mtd.writesize + ooboffs, ooblen, oob);
		if (ret)
			return ret;
	}

	ret = jz_spi_nandflash_page_cmd(flash, SPINAND_CMD_PRO_EN, page);
	if (ret)
		return ret;
	udelay(flash->tPROG);
	ret = jz_spi_nandflash_wait_ready(flash);
	if (ret < 0)
		return ret;
	if (ret & p_FAIL) {
		dev_err(&flash->spi->dev, "writing page %u failed\n", page);
		return -EIO;
	}

	return 0;
}

static int jz_spinand_read(struct mtd_info *mtd, loff_t from, size_t len,
			   size_t *retlen, u_char *buf)
{
	struct jz_spi_nandflash *flash = container_of(mtd, struct jz_spi_nandflash, mtd);
	unsigned int page = (unsigned int)from / mtd->writesize;
	unsigned int column = (unsigned int)from % mtd->writesize;
	int bitflips = 0;
	int ret = 0;

	mutex_lock(&flash->lock);
	while (len) {
		size_t rlen = min_t(size_t, len, mtd->writesize - column);

		ret = jz_spi_nandflash_read_page(flash, page, column, rlen, buf);
		if (ret < 0)
			break;
		bitflips = max(bitflips, ret);

		*retlen += rlen;
		buf += rlen;
		len -= rlen;
		column = 0;
		page++;
	}
	mutex_unlock(&flash->lock);

	return ret < 0 ? ret : bitflips;
}

static int jz_spinand_write(struct mtd_info *mtd, loff_t to, size_t len,
			    size_t *retlen, const u_char *buf)
{
	struct jz_spi_nandflash *flash = container_of(mtd, struct jz_spi_nandflash, mtd);
	unsigned int page = (unsigned int)to / mtd->writesize;
	int ret = 0;

	if (to & (mtd->writesize - 1))
		return -EINVAL;

	mutex_lock(&flash->lock);
	while (len) {
		size_t wlen = min_t(size_t, len, mtd->writesize);

		ret = jz_spi_nandflash_write_page(flash, page, buf, wlen, NULL, 0, 0);
		if (ret)
			break;

		*retlen += wlen;
		buf += wlen;
		len -= wlen;
		page++;
	}
	mutex_unlock(&flash->lock);

	return ret;
}

/* Number of pages the request goes over, or an error if it doesn't fit */
static int jz_spinand_check_oob(struct mtd_info *mtd, loff_t addr, struct mtd_oob_ops *ops)
{
	size_t len = ops->datbuf ? ops->len : 0;
	size_t ooblen = ops->oobbuf ? ops->ooblen : 0;
	size_t pages, oobpages = 0;

	if (addr < 0 || addr >= mtd->size || len > mtd->size - addr)
		return -EINVAL;

	pages = DIV_ROUND_UP(((unsigned int)addr & (mtd->writesize - 1)) + len, mtd->writesize);
	if (ooblen) {
		if (ops->ooboffs >= mtd->oobsize)
			return -EINVAL;
		oobpages = DIV_ROUND_UP(ops->ooboffs + ooblen, mtd->oobsize);
	}
	pages = max(pages, oobpages);
	if (pages > ((unsigned int)mtd->size - (unsigned int)addr + mtd->writesize - 1) / mtd->writesize)
		return -EINVAL;

	return pages;
}

static int jz_spinand_read_oob(struct mtd_info *mtd, loff_t addr, struct mtd_oob_ops *ops)
{
	struct jz_spi_nandflash *flash = container_of(mtd, struct jz_spi_nandflash, mtd);
	unsigned int page = (unsigned int)addr / mtd->writesize;
	unsigned int column = (unsigned int)addr % mtd->writesize;
	size_t len = ops->datbuf ? ops->len : 0;
	size_t ooblen = ops->oobbuf ? ops->ooblen : 0;
	u_char *buf = ops->datbuf;
	u_char *oob = ops->oobbuf;
	unsigned int ooboffs = ops->ooboffs;	/* only in the first page */
	int pages = jz_spinand_check_oob(mtd, addr, ops);
	bool raw = ops->mode == MTD_OPS_RAW;
	int bitflips = 0;
	int err;
	int ret = 0;

	if (pages < 0)
		return pages;

	mutex_lock(&flash->lock);
	if (raw)
		ret = jz_spi_nandflash_set_feature(flash, SPINAND_ECC_ADDR, 0);
	for (; pages && ret >= 0; pages--, page++) {
		size_t rlen = min_t(size_t, len, mtd->writesize - column);
		size_t olen = min_t(size_t, ooblen, mtd->oobsize - ooboffs);

		if (rlen) {
			ret = jz_spi_nandflash_read_page(flash, page, column, rlen, buf);
			if (ret < 0)
				break;
			bitflips = max(bitflips, ret);
			ops->retlen += rlen;
			buf += rlen;
			len -= rlen;
			column = 0;
		}
		if (olen) {
			ret = jz_spi_nandflash_read_page(flash, page,
							 mtd->writesize + ooboffs, olen, oob);
			if (ret == -EBADMSG)
				memset(oob, 0, olen);
			if (ret < 0)
				break;
			bitflips = max(bitflips, ret);
			ops->oobretlen += olen;
			oob += olen;
			ooblen -= olen;
			ooboffs = 0;
		}
	}
	if (raw) {
		err = jz_spi_nandflash_set_feature(flash, SPINAND_ECC_ADDR, SPINAND_ECC_ON);
		if (ret >= 0 && err)
			ret = err;
	}
	mutex_unlock(&flash->lock);

	return ret < 0 ? ret : bitflips;
}

static int jz_spinand_write_oob(struct mtd_info *mtd, loff_t addr, struct mtd_oob_ops *ops)
{
	struct jz_spi_nandflash *flash = container_of(mtd, struct jz_spi_nandflash, mtd);
	unsigned int page = (unsigned int)addr / mtd->writesize;
	size_t len = ops->datbuf ? ops->len : 0;
	size_t ooblen = ops->oobbuf ? ops->ooblen : 0;
	const u_char *buf = ops->datbuf;
	const u_char *oob = ops->oobbuf;
	unsigned int ooboffs = ops->ooboffs;	/* only in the first page */
	int pages = jz_spinand_check_oob(mtd, addr, ops);
	bool raw = ops->mode == MTD_OPS_RAW;
	int ret = 0;
	int err;

	if (pages < 0)
		return pages;
	if (len && ((unsigned int)addr & (mtd->writesize - 1)))
		return -EINVAL;

	mutex_lock(&flash->lock);
	if (raw)
		ret = jz_spi_nandflash_set_feature(flash, SPINAND_ECC_ADDR, 0);
	for (; pages && !ret; pages--, page++) {
		size_t wlen = min_t(size_t, len, mtd->writesize);
		size_t olen = min_t(size_t, ooblen, mtd->oobsize - ooboffs);

		ret = jz_spi_nandflash_write_page(flash, page, buf, wlen,
						  oob, ooboffs, olen);
		if (ret)
			break;
		ops->retlen += wlen;
		ops->oobretlen += olen;
		buf += wlen;
		len -= wlen;
		oob += olen;
		ooblen -= olen;
		ooboffs = 0;
	}
	if (raw) {
		err = jz_spi_nandflash_set_feature(flash, SPINAND_ECC_ADDR, SPINAND_ECC_ON);
		if (!ret)
			ret = err;
	}
	mutex_unlock(&flash->lock);

	return ret;
}

/*
 * The table nand_default_bbt() builds has two bits for each block, 0 for a good
 * one.  nand_isbad_bbt() would read it, but the kernel doesn't export it.
 */
static int jz_spinand_block_isbad(struct mtd_info *mtd, loff_t ofs)
{
	struct nand_chip *chip = mtd->priv;
	unsigned int block = (unsigned int)ofs >> chip->bbt_erase_shift;

	if (ofs < 0 || ofs >= mtd->size)
		return -EINVAL;

	return ((chip->bbt[block >> 2] >> ((block & 3) * 2)) & 3) != 0;
}

static int jz_spinand_block_markbad(struct mtd_info *mtd, loff_t ofs)
{
	struct jz_spi_nandflash *flash = container_of(mtd, struct jz_spi_nandflash, mtd);
	struct nand_chip *chip = mtd->priv;
	unsigned int block = (unsigned int)ofs >> chip->bbt_erase_shift;
	uint8_t mark = 0;
	struct mtd_oob_ops ops = {
		.mode = MTD_OPS_PLACE_OOB,
		.ooblen = 1,
		.ooboffs = chip->badblockpos,
		.oobbuf = &mark,
	};
	int ret;

	ret = jz_spinand_block_isbad(mtd, ofs);
	if (ret)	/* If it was bad already, return success and do nothing */
		return ret > 0 ? 0 : ret;

	/* Write bad block marker to OOB */
	ret = jz_spinand_write_oob(mtd, block * mtd->erasesize, &ops);

	/* The block isn't used any more, even if it doesn't take the mark */
	mutex_lock(&flash->lock);
	chip->bbt[block >> 2] |= 1 << ((block & 3) * 2);
	mtd->ecc_stats.badblocks++;
	mutex_unlock(&flash->lock);

	return ret;
}

static int jz_spinand_erase(struct mtd_info *mtd, struct erase_info *instr)
{
	struct jz_spi_nandflash *flash = container_of(mtd, struct jz_spi_nandflash, mtd);
	uint32_t addr = instr->addr;
	uint32_t end = addr + (uint32_t)instr->len;
	int ret = 0;

	if ((addr | (uint32_t)instr->len) & (mtd->erasesize - 1))
		return -EINVAL;

	instr->state = MTD_ERASING;
	mutex_lock(&flash->lock);
	for (; addr < end; addr += mtd->erasesize) {
		ret = jz_spi_nandflash_erase_blk(flash, addr);
		if (ret)
			break;
	}
	mutex_unlock(&flash->lock);

	if (ret) {
		dev_err(&flash->spi->dev, "erasing block %u failed\n", addr / mtd->erasesize);
		if (ret > 0) {
			jz_spinand_block_markbad(mtd, addr);
			ret = -EIO;
		}
		instr->fail_addr = addr;
		instr->state = MTD_ERASE_FAILED;
		return ret;
	}

	instr->state = MTD_ERASE_DONE;
	mtd_erase_callback(instr);
	return 0;
}

static struct jz_spi_support *jz_spi_flash_probe(struct jz_spi_nandflash *flash,
						 struct jz_spi_nand_platform_data *pdata)
{
	struct device *dev = &flash->spi->dev;
	struct jz_spi_support *params;
	u8 *id = flash->data;
	int ret, i;

	flash->command[0] = SPINAND_CMD_RDID;
	flash->command[1] = 0;
	ret = jz_spi_transfer(flash->spi, flash->command, 2, id, 4);
	if (ret)
		return ERR_PTR(ret);

	for (i = 0; i < pdata->num_spi_flash; i++) {
		params = &pdata->jz_spi_support[i];
		if (params->id_manufactory == id[0] && params->id_device == id[1])
			break;
	}
	if (i >= pdata->num_spi_flash) {
		dev_err(dev, "Unsupported ID %02x %02x\n", id[0], id[1]);
		return ERR_PTR(-ENODEV);
	}

	if (params->block_size != SPINAND_OP_BL_128K ||
	    params->page_size <= 0 || !is_power_of_2(params->page_size) ||
	    params->oobsize <= 0 ||
	    (params->column_cmdaddr_bits != 24 && params->column_cmdaddr_bits != 32)) {
		dev_err(dev, "the parameters of %.*s are not supported\n",
			SIZEOF_NAME, params->name);
		return ERR_PTR(-EINVAL);
	}

	return params;
}

static int jz_spi_nand_ext_init(struct jz_spi_nandflash *flash)
{
	int ret;

	/* enable ecc */
	ret = jz_spi_nandflash_set_feature(flash, SPINAND_ECC_ADDR, SPINAND_ECC_ON);
	if (ret)
		return ret;
	/* no block protection */
	return jz_spi_nandflash_set_feature(flash, 0xa0, 0x00);
}

static void jz_spi_nandflash_free(struct jz_spi_nandflash *flash)
{
	struct nand_chip *chip = &flash->chip;

	kfree(chip->bbt);
	if (chip->badblock_pattern &&
	    chip->badblock_pattern->options & NAND_BBT_DYNAMICSTRUCT)
		kfree(chip->badblock_pattern);
	kfree(flash->data);
	kfree(flash->status);
	kfree(flash->command);
	kfree(flash);
}

static int jz_spi_nandflash_probe(struct spi_device *spi)
{
	struct jz_spi_nand_platform_data *pdata = spi->dev.platform_data;
	struct jz_spi_nandflash *flash;
	struct jz_spi_support *params;
	struct nand_chip *chip;
	struct mtd_info *mtd;
	int ret;

	if (!pdata) {
		dev_err(&spi->dev, "no platform data\n");
		return -EINVAL;
	}

	flash = kzalloc(sizeof(*flash), GFP_KERNEL);
	if (!flash)
		return -ENOMEM;
	flash->spi = spi;
	mutex_init(&flash->lock);
	chip = &flash->chip;
	mtd = &flash->mtd;

	ret = -ENOMEM;
	flash->command = kzalloc(SPINAND_CMD_LEN, GFP_KERNEL);
	flash->status = kzalloc(SPINAND_CMD_LEN, GFP_KERNEL);
	flash->data = kzalloc(SPINAND_CMD_LEN, GFP_KERNEL);	/* for the id */
	if (!flash->command || !flash->status || !flash->data)
		goto err_free;

	/*
	 * As in the SDK, without spi_setup(): that would make the chip select active
	 * high, which the chip isn't.
	 */
	spi->mode = SPI_MODE_3 | SPI_CS_HIGH | SPI_LSB_FIRST | SPI_CPOL | SPI_CPHA;

	params = jz_spi_flash_probe(flash, pdata);
	if (IS_ERR(params)) {
		ret = PTR_ERR(params);
		goto err_free;
	}

	kfree(flash->data);
	flash->data = kzalloc(SPINAND_CMD_LEN + max(params->page_size, params->oobsize), GFP_KERNEL);
	if (!flash->data)
		goto err_free;

	flash->column_cmdaddr_bits = params->column_cmdaddr_bits;
	flash->tRD = params->tRD_maxbusy;
	flash->tPROG = params->tPROG_maxbusy;
	flash->tBERS = params->tBERS_maxbusy;

	mtd->name = dev_name(&spi->dev);
	mtd->owner = THIS_MODULE;
	mtd->dev.parent = &spi->dev;
	mtd->type = MTD_NANDFLASH;
	mtd->flags = MTD_CAP_NANDFLASH;
	mtd->erasesize = params->block_size;
	mtd->writesize = params->page_size;
	mtd->size = params->size;
	mtd->oobsize = params->oobsize;
	mtd->writebufsize = mtd->writesize;
	mtd->bitflip_threshold = mtd->ecc_strength = 2;
	mtd->priv = chip;

	mtd->_erase = jz_spinand_erase;
	mtd->_read = jz_spinand_read;
	mtd->_write = jz_spinand_write;
	mtd->_read_oob = jz_spinand_read_oob;
	mtd->_write_oob = jz_spinand_write_oob;
	mtd->_block_isbad = jz_spinand_block_isbad;
	mtd->_block_markbad = jz_spinand_block_markbad;

	/* What nand_default_bbt() needs to know */
	chip->badblockbits = 8;
	chip->page_shift = ffs(mtd->writesize) - 1;
	chip->bbt_erase_shift = chip->phys_erase_shift = ffs(mtd->erasesize) - 1;
	if (mtd->writesize > 512)
		chip->badblockpos = NAND_LARGE_BADBLOCK_POS;
	else
		chip->badblockpos = NAND_SMALL_BADBLOCK_POS;

	ret = jz_spi_nand_ext_init(flash);
	if (ret)
		goto err_free;

	ret = nand_default_bbt(mtd);
	if (ret) {
		dev_err(&spi->dev, "can't read the bad block marks: %d\n", ret);
		goto err_free;
	}

	dev_set_drvdata(&spi->dev, flash);
	ret = mtd_device_parse_register(mtd, NULL, NULL,
					pdata->mtd_partition, pdata->num_partitions);
	if (ret) {
		dev_err(&spi->dev, "can't register the MTD device: %d\n", ret);
		goto err_drvdata;
	}

	dev_info(&spi->dev, "%.*s, %llu MiB\n", SIZEOF_NAME, params->name,
		 (unsigned long long)mtd->size >> 20);
	return 0;

err_drvdata:
	dev_set_drvdata(&spi->dev, NULL);
err_free:
	jz_spi_nandflash_free(flash);
	return ret;
}

static int jz_spi_nandflash_remove(struct spi_device *spi)
{
	struct jz_spi_nandflash *flash = dev_get_drvdata(&spi->dev);
	int ret;

	ret = mtd_device_unregister(&flash->mtd);
	if (ret)
		return ret;	/* still in use */

	dev_set_drvdata(&spi->dev, NULL);
	jz_spi_nandflash_free(flash);
	return 0;
}

static struct spi_driver jz_spi_nand_driver = {
	.driver = {
		.name   = "jz_spi_nand",
		.owner  = THIS_MODULE,
	},
	.id_table   = jz_id_table,
	.probe      = jz_spi_nandflash_probe,
	.remove     = jz_spi_nandflash_remove,
	.shutdown   = NULL, //forever start
};

static int __init jz_spi_nand_init(void)
{
	struct spi_master *master;
	int ret;

	master = spi_busnum_to_master(jz_spi0_board_info.bus_num);
	if (!master) {
		pr_err(DRVNAME ": spi%d is not there, its driver has to come first\n",
		       jz_spi0_board_info.bus_num);
		return -ENODEV;
	}

	/* This fails if the board has a device on this chip select already */
	jz_spi_nand_device = spi_new_device(master, &jz_spi0_board_info);
	spi_master_put(master);
	if (!jz_spi_nand_device)
		pr_info(DRVNAME ": using the device of the board\n");

	ret = spi_register_driver(&jz_spi_nand_driver);
	if (ret && jz_spi_nand_device)
		spi_unregister_device(jz_spi_nand_device);
	return ret;
}

static void __exit jz_spi_nand_exit(void)
{
	spi_unregister_driver(&jz_spi_nand_driver);
	if (jz_spi_nand_device)
		spi_unregister_device(jz_spi_nand_device);
}

module_init(jz_spi_nand_init);
module_exit(jz_spi_nand_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MTD SPI_NAND driver for Ingenic SoC");
MODULE_ALIAS("platform:"DRVNAME);
