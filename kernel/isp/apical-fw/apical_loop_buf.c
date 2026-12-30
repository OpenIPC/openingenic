/*
 * A ring of bytes.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

static int wrap(const struct apical_loop_buffer *buf, int pos)
{
	return pos < buf->size ? pos : pos - buf->size;
}

void apical_loop_buffer_init(struct apical_loop_buffer *buf, u8 *data, int size)
{
	buf->head = 0;
	buf->tail = 0;
	buf->data = data;
	buf->size = size;
}

/* the byte pos places behind the tail */
u8 apical_loop_buffer_read_u8(struct apical_loop_buffer *buf, int pos)
{
	return buf->data[wrap(buf, buf->tail + pos)];
}

/* Writes pos places behind the head; returns the place after it. */
int apical_loop_buffer_write_u8(struct apical_loop_buffer *buf, int pos, u8 sample)
{
	pos = wrap(buf, buf->head + pos);
	buf->data[pos] = sample;
	return wrap(buf, pos + 1);
}
