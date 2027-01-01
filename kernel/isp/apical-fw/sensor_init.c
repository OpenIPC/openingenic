/*
 * Register sequences for a sensor or the ISP.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/delay.h>

#include "apical_fw.h"
#include "sensor_init.h"

/* all little endian and unaligned */
uint16_t sequence_read_u16(const uint8_t *p)
{
	return p[0] | p[1] << 8;
}

uint32_t sequence_read_u32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
}

void sequence_write_u16(uint8_t *p, uint16_t data)
{
	p[0] = data;
	p[1] = data >> 8;
}

void sequence_write_u32(uint8_t *p, uint32_t data)
{
	p[0] = data;
	p[1] = data >> 8;
	p[2] = data >> 16;
	p[3] = data >> 24;
}

/* Bytes up to an even address, then the largest samples that are left. */
static void sensor_write_data(apical_sbus_ptr_t p_sbus, uint32_t addr, const uint8_t *data, int size)
{
	if (size && addr & 1) {
		apical_sbus_write_u8(p_sbus, addr++, *data++);
		size--;
	}
	for (; size >= 4; size -= 4, addr += 4, data += 4)
		apical_sbus_write_u32(p_sbus, addr, sequence_read_u32(data));
	for (; size >= 2; size -= 2, addr += 2, data += 2)
		apical_sbus_write_u16(p_sbus, addr, sequence_read_u16(data));
	for (; size > 0; size--)
		apical_sbus_write_u8(p_sbus, addr++, *data++);
}

/* Up to four bytes at addr: those bits of data that mask has. */
static void sensor_write_masked(apical_sbus_ptr_t p_sbus, uint32_t addr, const uint8_t *data, const uint8_t *mask, int size)
{
	uint32_t old, m;
	uint8_t buf[4];
	int pos = 0;

	if (size - pos >= 4) {
		old = apical_sbus_read_u32(p_sbus, addr + pos);
		m = sequence_read_u32(mask + pos);
		sequence_write_u32(buf + pos, (old & ~m) | (sequence_read_u32(data + pos) & m));
		pos += 4;
	}
	if (size - pos >= 2) {
		old = apical_sbus_read_u16(p_sbus, addr + pos);
		m = sequence_read_u16(mask + pos);
		sequence_write_u16(buf + pos, (old & ~m) | (sequence_read_u16(data + pos) & m));
		pos += 2;
	}
	if (size - pos >= 1) {
		old = apical_sbus_read_u8(p_sbus, addr + pos);
		m = mask[pos];
		buf[pos] = (old & ~m) | (data[pos] & m);
	}
	sensor_write_data(p_sbus, addr, buf, size);
}

/*
 * A binary sequence begins with the offsets, 16 bits each, of its groups.  A
 * group is a list of commands: a byte, then what it needs.  Addresses are
 * relative to a base that the group sets.
 */
enum {
	SEQ_END		= 0x00,
	SEQ_BASE_U16	= 0x01,		/* u16 */
	SEQ_BASE_U32	= 0x02,		/* u32 */
	SEQ_BASE_ADD	= 0x10,		/* u8 */
	SEQ_BASE_SUB	= 0x11,		/* u8 */
	SEQ_WAIT_U8	= 0xe0,		/* us, u8 */
	SEQ_WAIT_U16	= 0xe1,
	SEQ_WAIT_U32	= 0xe2,

	/* the upper half of these; the lower is the number of bytes - 1 */
	SEQ_WRITE	= 0x2,		/* offset (u8), data */
	SEQ_WRITE_MASKED = 0x3,		/* offset (u8), data, mask */
	SEQ_CALL	= 0xf,		/* the lower half is a group */
};

static void sequence_wait(uint32_t us)
{
	usleep_range(us, us + 100);
}

void sensor_load_binary_sequence(apical_sbus_ptr_t p_sbus, const char *sequence, int group)
{
	const uint8_t *seq = (const uint8_t *)sequence;
	const uint8_t *p = seq + sequence_read_u16(seq + 2 * group);
	uint32_t base = 0;
	uint8_t cmd;
	int size;

	for (;;) {
		cmd = *p++;
		switch (cmd) {
		case SEQ_END:
			return;
		case SEQ_BASE_U16:
			base = sequence_read_u16(p);
			p += 2;
			continue;
		case SEQ_BASE_U32:
			base = sequence_read_u32(p);
			p += 4;
			continue;
		case SEQ_BASE_ADD:
			base += *p++;
			continue;
		case SEQ_BASE_SUB:
			base -= *p++;
			continue;
		case SEQ_WAIT_U8:
			sequence_wait(*p++);
			continue;
		case SEQ_WAIT_U16:
			sequence_wait(sequence_read_u16(p));
			p += 2;
			continue;
		case SEQ_WAIT_U32:
			sequence_wait(sequence_read_u32(p));
			p += 4;
			continue;
		}

		size = (cmd & 0xf) + 1;
		switch (cmd >> 4) {
		case SEQ_WRITE:
			sensor_write_data(p_sbus, base + p[0], p + 1, size);
			p += 1 + size;
			break;
		case SEQ_WRITE_MASKED:
			/* more than four bytes are skipped */
			if (size <= 4)
				sensor_write_masked(p_sbus, base + p[0], p + 1, p + 1 + size, size);
			p += 1 + 2 * size;
			break;
		case SEQ_CALL:
			sensor_load_binary_sequence(p_sbus, sequence, cmd & 0xf);
			break;
		}
	}
}

/* Registers of one byte each, up to address 0; 0xffff: wait value ms. */
void sensor_load_array_sequence(apical_sbus_ptr_t p_sbus, const sensor_reg_t **sequence, int group)
{
	const sensor_reg_t *reg;
	uint8_t value;

	for (reg = sequence[group]; reg->address; reg++) {
		if (reg->address == 0xffff) {
			sequence_wait(reg->value * 1000);
		} else {
			value = reg->value;
			sensor_write_data(p_sbus, reg->address, &value, SENSOR_SEQUENCE_ELEMENT_SIZE_BYTES);
		}
	}
}
