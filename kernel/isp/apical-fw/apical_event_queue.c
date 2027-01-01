/*
 * The ISP firmware's event queue: a ring of event numbers, one byte each.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include "apical_fw.h"

/* The caller keeps the interrupt off.  A full queue drops the event. */
void apical_event_queue_push(struct apical_event_queue *queue, int event)
{
	int head = apical_loop_buffer_write_u8(&queue->buf, 0, event);

	if (head != queue->buf.tail)
		queue->buf.head = head;
}

/* Returns the oldest event or -1. */
int apical_event_queue_pop(struct apical_event_queue *queue)
{
	struct apical_loop_buffer *buf = &queue->buf;
	int event;

	if (buf->head == buf->tail)
		return -1;

	event = apical_loop_buffer_read_u8(buf, 0);
	if (++buf->tail >= buf->size)
		buf->tail -= buf->size;
	return event;
}
