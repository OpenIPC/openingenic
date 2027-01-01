/*
 * Serial buses: samples of 8, 16 or 32 bits on any bus.  The mask of a bus says
 * which sizes it can do itself; the others are put together from smaller ones.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/swab.h>

#include "apical_fw.h"
#include "apical_sbus.h"

#define MASK_ADDR_16_SWAPPED	(V4L2_SBUS_MASK_ADDR_16BITS | \
				 V4L2_SBUS_MASK_ADDR_SWAP_BYTES)
#define MASK_ADDR_STEP		(V4L2_SBUS_MASK_ADDR_STEP_16BITS | \
				 V4L2_SBUS_MASK_ADDR_STEP_32BITS)

/* ------------------- unaligned little endian memory --------------------- */

uint16_t mem_read_u16(const uint8_t *p)
{
	return p[0] | p[1] << 8;
}

uint32_t mem_read_u32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

void mem_write_u16(uint8_t *p, uint16_t data)
{
	p[0] = data;
	p[1] = data >> 8;
}

void mem_write_u32(uint8_t *p, uint32_t data)
{
	p[0] = data;
	p[1] = data >> 8;
	p[2] = data >> 16;
	p[3] = data >> 24;
}

/* ------------------------- byte order, address -------------------------- */

static uint32_t swap_u32(uint32_t v, bool bytes, bool words)
{
	if (bytes)
		v = swahb32(v);
	if (words)
		v = swahw32(v);
	return v;
}

static uint32_t swap_sample_u32(const apical_sbus_t *bus, uint32_t sample)
{
	return swap_u32(sample, bus->mask & V4L2_SBUS_MASK_SAMPLE_SWAP_BYTES,
			bus->mask & V4L2_SBUS_MASK_SAMPLE_SWAP_WORDS);
}

/* The address as the bus sends it. */
static uint32_t bus_addr(const apical_sbus_t *bus, uint32_t addr)
{
	uint32_t mask = bus->mask;

	if (mask & V4L2_SBUS_MASK_ADDR_32BITS) {
		/* ADDR_SWAP_WORDS counts only together with ADDR_SWAP_BYTES,
		 * alone it is the samples' bit that swaps the words */
		if (mask & V4L2_SBUS_MASK_ADDR_SWAP_BYTES)
			return swap_u32(addr, true, mask & V4L2_SBUS_MASK_ADDR_SWAP_WORDS);
		return swap_u32(addr, false, mask & V4L2_SBUS_MASK_SAMPLE_SWAP_WORDS);
	}
	if ((mask & MASK_ADDR_16_SWAPPED) == MASK_ADDR_16_SWAPPED)
		return swab16(addr);
	return addr;
}

/* from one 16-bit sample to the next */
static int step_u16(const apical_sbus_t *bus)
{
	return bus->mask & V4L2_SBUS_MASK_ADDR_STEP_16BITS ? 1 : 2;
}

static int step_u32(const apical_sbus_t *bus)
{
	if (bus->mask & V4L2_SBUS_MASK_ADDR_STEP_32BITS)
		return 1;
	return bus->mask & V4L2_SBUS_MASK_ADDR_STEP_16BITS ? 2 : 4;
}

/* -------------------------------- reading ------------------------------- */

/* All ones: the bus can't do it. */
uint8_t apical_sbus_read_u8(apical_sbus_ptr_t p_bus, uint32_t addr)
{
	if (!(p_bus->mask & V4L2_SBUS_MASK_SAMPLE_8BITS))
		return 0xff;
	return p_bus->read_sample(p_bus, bus_addr(p_bus, addr), 1);
}

uint16_t apical_sbus_read_u16(apical_sbus_ptr_t p_bus, uint32_t addr)
{
	uint8_t first, second;
	uint16_t sample;

	if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_16BITS) {
		sample = p_bus->read_sample(p_bus, bus_addr(p_bus, addr), 2);
		if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_SWAP_BYTES)
			sample = swab16(sample);
		return sample;
	}
	if (p_bus->mask & MASK_ADDR_STEP)
		return 0xffff;

	first = apical_sbus_read_u8(p_bus, addr);
	second = apical_sbus_read_u8(p_bus, addr + 1);
	if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_SWAP_BYTES)
		return first << 8 | second;
	return second << 8 | first;
}

uint32_t apical_sbus_read_u32(apical_sbus_ptr_t p_bus, uint32_t addr)
{
	uint32_t sample, first, second;

	if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_32BITS) {
		sample = p_bus->read_sample(p_bus, bus_addr(p_bus, addr), 4);
		return swap_sample_u32(p_bus, sample);
	}
	if (p_bus->mask & V4L2_SBUS_MASK_ADDR_STEP_32BITS)
		return 0xffffffff;

	first = apical_sbus_read_u16(p_bus, addr);
	second = apical_sbus_read_u16(p_bus, addr + step_u16(p_bus));
	if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_SWAP_WORDS)
		return first << 16 | second;
	return second << 16 | first;
}

void apical_sbus_read_data_u8(apical_sbus_ptr_t p_bus, uint32_t addr, uint8_t *p_data, int n_count)
{
	int i;

	for (i = 0; i < n_count; i++)
		p_data[i] = apical_sbus_read_u8(p_bus, addr + i);
}

/* p_data need not be aligned, here and below */
void apical_sbus_read_data_u16(apical_sbus_ptr_t p_bus, uint32_t addr, uint16_t *p_data, int n_count)
{
	uint8_t *p = (uint8_t *)p_data;
	int step = step_u16(p_bus), i;

	for (i = 0; i < n_count; i++, addr += step)
		mem_write_u16(p + 2 * i, apical_sbus_read_u16(p_bus, addr));
}

void apical_sbus_read_data_u32(apical_sbus_ptr_t p_bus, uint32_t addr, uint32_t *p_data, int n_count)
{
	uint8_t *p = (uint8_t *)p_data;
	int step = step_u32(p_bus), i;

	for (i = 0; i < n_count; i++, addr += step)
		mem_write_u32(p + 4 * i, apical_sbus_read_u32(p_bus, addr));
}

/* -------------------------------- writing ------------------------------- */

/* What the bus can't do is left out. */
void apical_sbus_write_u8(apical_sbus_ptr_t p_bus, uint32_t addr, uint8_t sample)
{
	if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_8BITS)
		p_bus->write_sample(p_bus, bus_addr(p_bus, addr), sample, 1);
}

void apical_sbus_write_u16(apical_sbus_ptr_t p_bus, uint32_t addr, uint16_t sample)
{
	if (!(p_bus->mask & V4L2_SBUS_MASK_SAMPLE_16BITS) &&
	    p_bus->mask & MASK_ADDR_STEP)
		return;

	if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_SWAP_BYTES)
		sample = swab16(sample);

	if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_16BITS) {
		p_bus->write_sample(p_bus, bus_addr(p_bus, addr), sample, 2);
	} else {
		apical_sbus_write_u8(p_bus, addr, sample);
		apical_sbus_write_u8(p_bus, addr + 1, sample >> 8);
	}
}

void apical_sbus_write_u32(apical_sbus_ptr_t p_bus, uint32_t addr, uint32_t sample)
{
	if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_32BITS) {
		sample = swap_sample_u32(p_bus, sample);
		p_bus->write_sample(p_bus, bus_addr(p_bus, addr), sample, 4);
		return;
	}
	if (p_bus->mask & V4L2_SBUS_MASK_ADDR_STEP_32BITS)
		return;

	/* the bytes are swapped by apical_sbus_write_u16() */
	if (p_bus->mask & V4L2_SBUS_MASK_SAMPLE_SWAP_WORDS)
		sample = swahw32(sample);
	apical_sbus_write_u16(p_bus, addr, sample);
	apical_sbus_write_u16(p_bus, addr + step_u16(p_bus), sample >> 16);
}

void apical_sbus_write_data_u8(apical_sbus_ptr_t p_bus, uint32_t addr, uint8_t *p_data, int n_count)
{
	int i;

	for (i = 0; i < n_count; i++)
		apical_sbus_write_u8(p_bus, addr + i, p_data[i]);
}

void apical_sbus_write_data_u16(apical_sbus_ptr_t p_bus, uint32_t addr, uint16_t *p_data, int n_count)
{
	const uint8_t *p = (const uint8_t *)p_data;
	int step = step_u16(p_bus), i;

	for (i = 0; i < n_count; i++, addr += step)
		apical_sbus_write_u16(p_bus, addr, mem_read_u16(p + 2 * i));
}

void apical_sbus_write_data_u32(apical_sbus_ptr_t p_bus, uint32_t addr, uint32_t *p_data, int n_count)
{
	const uint8_t *p = (const uint8_t *)p_data;
	int step = step_u32(p_bus), i;

	for (i = 0; i < n_count; i++, addr += step)
		apical_sbus_write_u32(p_bus, addr, mem_read_u32(p + 4 * i));
}

/* n_size bytes, with the largest samples the address and the bus allow */
void apical_sbus_write_data(apical_sbus_ptr_t p_bus, uint32_t addr, void *p_data, int n_size)
{
	uint8_t *p = p_data;
	int shift = 0;		/* log2 of the bytes at one address */
	int bytes;

	if (p_bus->mask & V4L2_SBUS_MASK_ADDR_STEP_32BITS)
		shift = 2;
	else if (p_bus->mask & V4L2_SBUS_MASK_ADDR_STEP_16BITS)
		shift = 1;

	/* up to an address that is a multiple of four bytes */
	switch ((addr << shift) & 3) {
	case 3:
		apical_sbus_write_u8(p_bus, addr, *p);
		if (--n_size == 0)
			return;
		p++;
		addr++;
		break;
	case 1:
		apical_sbus_write_u8(p_bus, addr, *p);
		if (--n_size == 0)
			return;
		p++;
		addr++;
		/* fall through */
	case 2:
		if (n_size == 1) {
			apical_sbus_write_u8(p_bus, addr, *p);
			return;
		}
		apical_sbus_write_u16(p_bus, addr, mem_read_u16(p));
		n_size -= 2;
		if (n_size == 0)
			return;
		p += 2;
		addr += 2 >> shift;
		break;
	}

	if (n_size >= 4 && p_bus->mask & V4L2_SBUS_MASK_SAMPLE_32BITS) {
		bytes = n_size & ~3;
		apical_sbus_write_data_u32(p_bus, addr, (uint32_t *)p, bytes / 4);
		n_size -= bytes;
		p += bytes;
		addr += bytes >> shift;
	}
	if (n_size >= 2 && p_bus->mask & V4L2_SBUS_MASK_SAMPLE_16BITS) {
		bytes = n_size & ~1;
		apical_sbus_write_data_u16(p_bus, addr, (uint16_t *)p, bytes / 2);
		n_size -= bytes;
		p += bytes;
		addr += bytes >> shift;
	}
	if (n_size)
		apical_sbus_write_data_u8(p_bus, addr, p, n_size);
}

/* ------------------------- from one to another -------------------------- */

static void copy_u8(apical_sbus_t *to, uint32_t addr_to, apical_sbus_t *from, uint32_t addr_from)
{
	apical_sbus_write_u8(to, addr_to, apical_sbus_read_u8(from, addr_from));
}

static void copy_u16(apical_sbus_t *to, uint32_t addr_to, apical_sbus_t *from, uint32_t addr_from)
{
	apical_sbus_write_u16(to, addr_to, apical_sbus_read_u16(from, addr_from));
}

static void copy_u32(apical_sbus_t *to, uint32_t addr_to, apical_sbus_t *from, uint32_t addr_from)
{
	apical_sbus_write_u32(to, addr_to, apical_sbus_read_u32(from, addr_from));
}

void apical_sbus_copy(apical_sbus_t *p_bus_to, uint32_t addr_to, apical_sbus_t *p_bus_from, uint32_t addr_from, int n_size)
{
	uint32_t masks = p_bus_to->mask | p_bus_from->mask;
	int step_to, step_from;

	/* It is enough that one of the two can do the size. */
	if (n_size > 4 && masks & V4L2_SBUS_MASK_SAMPLE_32BITS) {
		step_to = step_u32(p_bus_to);
		step_from = step_u32(p_bus_from);
		for (; n_size >= 4; n_size -= 4) {
			copy_u32(p_bus_to, addr_to, p_bus_from, addr_from);
			addr_to += step_to;
			addr_from += step_from;
		}
	} else if (n_size > 4 && masks & V4L2_SBUS_MASK_SAMPLE_16BITS) {
		step_to = step_u16(p_bus_to);
		step_from = step_u16(p_bus_from);
		for (; n_size >= 2; n_size -= 2) {
			copy_u16(p_bus_to, addr_to, p_bus_from, addr_from);
			addr_to += step_to;
			addr_from += step_from;
		}
	} else if (n_size > 4) {
		for (; n_size; n_size--)
			copy_u8(p_bus_to, addr_to++, p_bus_from, addr_from++);
	}

	switch (n_size) {
	case 1:
		copy_u8(p_bus_to, addr_to, p_bus_from, addr_from);
		break;
	case 2:
		copy_u16(p_bus_to, addr_to, p_bus_from, addr_from);
		break;
	case 3:
		copy_u8(p_bus_to, addr_to, p_bus_from, addr_from);
		copy_u8(p_bus_to, addr_to + 1, p_bus_from, addr_from + 1);
		copy_u8(p_bus_to, addr_to + 2, p_bus_from, addr_from + 2);
		break;
	case 4:
		copy_u32(p_bus_to, addr_to, p_bus_from, addr_from);
		break;
	}
}
