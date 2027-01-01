// SPDX-License-Identifier: MIT
#include "sched.h"

void turn_add(struct turn_list *l, uint8_t id)
{
	if (l->count < MAX_CHANNELS)
		l->id[l->count++] = id;
}

void turn_remove(struct turn_list *l, uint8_t id)
{
	uint8_t *p = memchr(l->id, id, l->count);

	if (!p)
		return;
	l->count--;
	memmove(p, p + 1, l->id + l->count - p);
}

/* called by the core code */
SCHED_API int AL_ModuleArray_IsEmpty(const AL_TModuleArray *m)
{
	return m->iCount == 0;
}
