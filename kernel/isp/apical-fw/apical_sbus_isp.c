/*
 * The ISP's registers as a bus.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"
#include "apical_sbus.h"
#include "apical_sbus_isp.h"

static uint32_t isp_io_read_sample(apical_sbus_ptr_t p_bus, uint32_t addr, uint8_t sample_size)
{
	switch (sample_size) {
	case 1:
		return APICAL_READ_8(addr);
	case 2:
		return addr & 1 ? 0xffffffff : APICAL_READ_16(addr);
	case 4:
		if (addr & 3)
			return 0xffffffff;
		/* fall through */
	default:
		return APICAL_READ_32(addr);
	}
}

/* Small samples are written into their word; misaligned ones are left out. */
static void isp_io_write_sample(apical_sbus_ptr_t p_bus, uint32_t addr, uint32_t sample, uint8_t sample_size)
{
	uint32_t mask, word;
	int shift;

	switch (sample_size) {
	case 1:
		shift = (addr & 3) * 8;
		mask = 0xff;
		break;
	case 2:
		if (addr & 1)
			return;
		shift = (addr & 2) * 8;
		mask = 0xffff;
		break;
	case 4:
		if (addr & 3)
			return;
		/* fall through */
	default:
		APICAL_WRITE_32(addr, sample);
		return;
	}

	addr &= ~3;
	word = APICAL_READ_32(addr) & ~(mask << shift);
	APICAL_WRITE_32(addr, word | sample << shift);
}

void apical_sbus_isp_init(apical_sbus_ptr_t p_bus)
{
	p_bus->read_sample = isp_io_read_sample;
	p_bus->write_sample = isp_io_write_sample;
}
