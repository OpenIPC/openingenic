/*
 * SPI as a bus.  p_control is the firmware, or NULL when it does not run.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"
#include "apical_sbus.h"
#include "system_spi.h"

#define SPI_ERROR	0xffffffff

/* Some devices don't have the address's lowest bit. */
static uint32_t spi_addr(const apical_sbus_t *bus, uint32_t addr)
{
	uint32_t mask = bus->mask & (V4L2_SBUS_MASK_SPI_HALF_ADDR |
				     V4L2_SBUS_MASK_ADDR_SWAP_BYTES);

	return mask == V4L2_SBUS_MASK_SPI_HALF_ADDR ? addr >> 1 : addr;
}

static int addr_size(const apical_sbus_t *bus)
{
	if (bus->mask & V4L2_SBUS_MASK_ADDR_8BITS)
		return 1;
	if (bus->mask & V4L2_SBUS_MASK_ADDR_16BITS)
		return 2;
	return bus->mask & V4L2_SBUS_MASK_ADDR_32BITS ? 4 : 0;
}

/* address and data in one word */
static uint32_t transfer_word(apical_sbus_t *bus, uint32_t word, uint8_t size)
{
	struct apical_fw *fw = bus->p_control;

	if (bus->mask & V4L2_SBUS_MASK_SPI_INVERSE_DATA)
		word = ~word;

	if (fw)
		apical_fw_lock(fw);
	word = spi_rw32(1 << bus->device, bus->control, word, size);
	if (fw)
		apical_fw_unlock(fw);
	return word;
}

static uint32_t transfer_u32(apical_sbus_t *bus, uint32_t addr, uint32_t sample)
{
	struct apical_fw *fw = bus->p_control;

	if (fw)
		apical_fw_lock(fw);
	sample = spi_rw48(1 << bus->device, bus->control, addr, addr_size(bus), sample, 4);
	if (fw)
		apical_fw_unlock(fw);
	return sample;
}

static void spi_io_write_sample(apical_sbus_ptr_t p_bus, uint32_t addr, uint32_t sample, uint8_t sample_size)
{
	uint32_t mask = p_bus->mask;

	if (sample_size == 4) {
		transfer_u32(p_bus, addr, sample);
		return;
	}

	addr = spi_addr(p_bus, addr);
	if (mask & V4L2_SBUS_MASK_SPI_LSB) {
		/* the address goes first, it is in the low bits */
		if (mask & V4L2_SBUS_MASK_ADDR_16BITS)
			sample <<= 16;
		else if (mask & V4L2_SBUS_MASK_ADDR_8BITS)
			sample <<= 8;
		else
			return;
	} else {
		if (mask & V4L2_SBUS_MASK_SAMPLE_16BITS)
			addr <<= 16;
		else if (mask & V4L2_SBUS_MASK_SAMPLE_8BITS)
			addr <<= 8;
		else
			return;
	}
	transfer_word(p_bus, addr | sample, sample_size);
}

static uint32_t spi_io_read_sample(apical_sbus_ptr_t p_bus, uint32_t addr, uint8_t sample_size)
{
	uint32_t mask = p_bus->mask;
	uint32_t sample;

	addr = spi_addr(p_bus, addr);
	if (mask & V4L2_SBUS_MASK_SPI_READ_MSB_SET) {
		/* the top bit of the first byte says that it is a read */
		if (mask & V4L2_SBUS_MASK_ADDR_8BITS)
			addr |= 0x80;
		else if (mask & V4L2_SBUS_MASK_ADDR_16BITS)
			addr |= mask & V4L2_SBUS_MASK_ADDR_SWAP_BYTES ? 0x80 : 0x8000;
	}

	if (sample_size == 4)
		return transfer_u32(p_bus, addr, 0);

	if (mask & V4L2_SBUS_MASK_SPI_LSB) {
		if (!(mask & (V4L2_SBUS_MASK_ADDR_8BITS | V4L2_SBUS_MASK_ADDR_16BITS)))
			return SPI_ERROR;
		sample = transfer_word(p_bus, addr, sample_size) >> 16;
	} else {
		if (mask & V4L2_SBUS_MASK_SAMPLE_16BITS)
			addr <<= 16;
		else if (mask & V4L2_SBUS_MASK_SAMPLE_8BITS)
			addr <<= 8;
		else
			return SPI_ERROR;
		sample = transfer_word(p_bus, addr, sample_size);
		if (sample == SPI_ERROR)
			return SPI_ERROR;
	}

	if (sample_size == 1)
		return sample & 0xff;
	if (sample_size == 2)
		return sample & 0xffff;
	return sample;
}

void apical_sbus_spi_init(apical_sbus_ptr_t p_sbus)
{
	p_sbus->read_sample = spi_io_read_sample;
	p_sbus->write_sample = spi_io_write_sample;
	spi_init_access();
}
