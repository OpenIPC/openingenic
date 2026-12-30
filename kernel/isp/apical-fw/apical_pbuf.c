/*
 * A ring of packets: a byte with the length, then the data.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

/* the length of the oldest packet; 0: there is none */
int apical_pbuf_start_read(struct apical_loop_buffer *buf)
{
	if (buf->tail == buf->head)
		return 0;
	return buf->data[buf->tail];
}

void apical_pbuf_end_read(struct apical_loop_buffer *buf)
{
	int tail = buf->tail;

	if (tail == buf->head)
		return;
	tail += buf->data[tail] + 1;
	buf->tail = tail < buf->size ? tail : tail - buf->size;
}

/* how long the next packet may be */
int apical_pbuf_start_write(struct apical_loop_buffer *buf)
{
	int space = buf->tail - buf->head - 1;

	if (space <= 0)
		space += buf->size;
	return min(space, 255);
}

void apical_pbuf_end_write(struct apical_loop_buffer *buf, int len)
{
	int head = buf->head;

	buf->data[head] = len;
	head += len + 1;
	buf->head = head < buf->size ? head : head - buf->size;
}
