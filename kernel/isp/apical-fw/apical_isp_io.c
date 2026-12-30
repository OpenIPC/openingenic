/*
 * Register access: the ISP's own below 0x1ffff, from 0x40100 on the firmware's
 * software registers, which are bytes in memory.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

#define ISP_REGS_END	0x1ffff
#define EXT_REGS_BASE	APICAL_EXT_SYSTEM_ADDR_MIN
#define EXT_REGS_SIZE	(APICAL_EXT_SYSTEM_ADDR_MAX - APICAL_EXT_SYSTEM_ADDR_MIN + 1)

extern uint8_t apical_ext_sytem_mem[EXT_REGS_SIZE];

/*
 * The software register at addr, or NULL.  An access that begins in the last
 * bytes must not run out of the array.
 */
static u8 *ext_reg(uint32_t addr, uint32_t size)
{
	addr -= EXT_REGS_BASE;
	if (addr > EXT_REGS_SIZE - size)
		return NULL;
	return &apical_ext_sytem_mem[addr];
}

uint32_t APICAL_READ_32(uint32_t addr)
{
	const u8 *p;

	if (addr < ISP_REGS_END)
		return system_isp_read_32(addr);

	p = ext_reg(addr, 4);
	return p ? p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24 : 0;
}

uint16_t APICAL_READ_16(uint32_t addr)
{
	const u8 *p;

	if (addr < ISP_REGS_END)
		return system_isp_read_16(addr);

	p = ext_reg(addr, 2);
	return p ? p[0] | p[1] << 8 : 0;
}

uint8_t APICAL_READ_8(uint32_t addr)
{
	const u8 *p;

	if (addr < ISP_REGS_END)
		return system_isp_read_8(addr);

	p = ext_reg(addr, 1);
	return p ? *p : 0;
}

void APICAL_WRITE_32(uint32_t addr, uint32_t data)
{
	u8 *p;

	if (addr < ISP_REGS_END) {
		system_isp_write_32(addr, data);
		return;
	}

	p = ext_reg(addr, 4);
	if (p) {
		p[0] = data;
		p[1] = data >> 8;
		p[2] = data >> 16;
		p[3] = data >> 24;
	}
}

void APICAL_WRITE_16(uint32_t addr, uint16_t data)
{
	u8 *p;

	if (addr < ISP_REGS_END) {
		system_isp_write_16(addr, data);
		return;
	}

	p = ext_reg(addr, 2);
	if (p) {
		p[0] = data;
		p[1] = data >> 8;
	}
}

void APICAL_WRITE_8(uint32_t addr, uint8_t data)
{
	u8 *p;

	if (addr < ISP_REGS_END) {
		system_isp_write_8(addr, data);
		return;
	}

	p = ext_reg(addr, 1);
	if (p)
		*p = data;
}
