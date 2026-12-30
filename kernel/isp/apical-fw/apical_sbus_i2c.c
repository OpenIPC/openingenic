/*
 * I2C as a bus.  p_control is the firmware, or NULL when it does not run.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"
#include "apical_sbus.h"
#include "system_i2c.h"

/* Puts size bytes of v into buf, the lowest first. */
static int put_le(uint8_t *buf, uint32_t v, int size)
{
	int i;

	for (i = 0; i < size; i++, v >>= 8)
		buf[i] = v;
	return size;
}

static int addr_size(const apical_sbus_t *bus)
{
	if (bus->mask & V4L2_SBUS_MASK_ADDR_SKIP)
		return 0;
	if (bus->mask & V4L2_SBUS_MASK_ADDR_16BITS)
		return 2;
	return bus->mask & V4L2_SBUS_MASK_ADDR_32BITS ? 4 : 1;
}

/* Returns 0 when the device does not answer. */
static uint32_t i2c_io_read_sample(apical_sbus_ptr_t p_bus, uint32_t addr, uint8_t sample_size)
{
	struct apical_fw *fw = p_bus->p_control;
	uint8_t error = I2C_OK;
	uint32_t sample = 0;
	uint8_t buf[8];
	int size = put_le(buf, addr, addr_size(p_bus));

	if (fw)
		apical_fw_lock(fw);
	if (size)
		error = I2C_write(p_bus->device, buf, size);
	if (error == I2C_OK)
		error = I2C_read(p_bus->device, buf, sample_size);
	if (fw)
		apical_fw_unlock(fw);

	if (error != I2C_OK)
		return 0;
	while (sample_size--)
		sample = sample << 8 | buf[sample_size];
	return sample;
}

static void i2c_io_write_sample(apical_sbus_ptr_t p_bus, uint32_t addr, uint32_t sample, uint8_t sample_size)
{
	struct apical_fw *fw = p_bus->p_control;
	uint8_t buf[8];
	int size = put_le(buf, addr, addr_size(p_bus));

	size += put_le(buf + size, sample, sample_size);

	if (fw)
		apical_fw_lock(fw);
	I2C_write(p_bus->device, buf, size);
	if (fw)
		apical_fw_unlock(fw);
}

void apical_sbus_i2c_init(apical_sbus_t *p_bus)
{
	p_bus->read_sample = i2c_io_read_sample;
	p_bus->write_sample = i2c_io_write_sample;
}

void i2c_init_access(void)
{
	I2C_init();
}
