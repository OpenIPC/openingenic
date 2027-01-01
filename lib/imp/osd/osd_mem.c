/* SPDX-License-Identifier: MIT
 * Pictures of OSD_REG_PIC_RMEM regions in the OSD's pool of physical memory.
 *
 * New pictures go behind the last one.  Freed room is used again only when the end of the pool is
 * reached, by a new picture or by the copies ipu.c makes: then all pictures move together, and the
 * caller has to tell the regions. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "osd_int.h"

#if HAVE_DBOX		/* T40, T41 */
#define SAY(...) LOGE("OSD_MEM", __VA_ARGS__)
#else
#define SAY(...) printf(__VA_ARGS__)
#endif

void osd_mem_init(struct osd_mem *m, uint32_t base, uint32_t size)
{
	m->base = base;
	m->size = size;
	m->first = NULL;
}

void osd_mem_exit(struct osd_mem *m)
{
	struct osd_mem_node *n;

	while ((n = m->first)) {
		m->first = n->next;
		free(n);
	}
}

/* end of the last picture */
uint32_t osd_mem_used(const struct osd_mem *m)
{
	const struct osd_mem_node *n;
	uint32_t end = 0;

	for (n = m->first; n; n = n->next)
		if (n->busy)
			end = n->addr + n->size - m->base;
	return end;
}

uint32_t osd_mem_busy(const struct osd_mem *m)
{
	const struct osd_mem_node *n;
	uint32_t busy = 0;

	for (n = m->first; n; n = n->next)
		if (n->busy)
			busy += n->size;
	return busy;
}

/* osd_mem_used() with freed pictures */
static uint32_t tail(const struct osd_mem *m)
{
	const struct osd_mem_node *n = m->first;

	while (n && n->next)
		n = n->next;
	return n ? n->addr + n->size - m->base : 0;
}

void osd_mem_compact(struct osd_mem *m)
{
	struct osd_mem_node **p = &m->first, *n;
	uint32_t to = m->base;

	while ((n = *p)) {
		if (!n->busy) {
			*p = n->next;
			free(n);
			continue;
		}
		if (n->addr != to)
			memmove((void *)(uintptr_t)to, (void *)(uintptr_t)n->addr, n->size);
		n->addr = to;
		to += n->size;
		p = &n->next;
	}
}

uint32_t osd_mem_alloc(struct osd_mem *m, size_t size)
{
	struct osd_mem_node **p, *new;

	if (size & 3) {
		SAY("%s,%d: alloc size need 4 bypts aligned\n", "OSD_mem_alloc", __LINE__);
		return 0;
	}
	if (size > m->size - osd_mem_busy(m)) {
		SAY("[%s][%d]err!!not enough space,size=%d,remainsize:%d,total_size:%d\n", "OSD_mem_alloc", __LINE__, (int)size,
			(int)(m->size - osd_mem_busy(m)), (int)m->size);
		return 0;
	}
	new = calloc(1, sizeof *new);
	if (!new) {
		SAY("%s,%d: malloc failed!\n", "OSD_mem_alloc", __LINE__);
		return 0;
	}
	if (size > m->size - tail(m))
		osd_mem_compact(m);
	new->addr = new->old = m->base + tail(m);
	new->size = size;
	new->busy = 1;
	for (p = &m->first; *p; p = &(*p)->next)
		;
	*p = new;
	return new->addr;
}

int osd_mem_free(struct osd_mem *m, uint32_t addr)
{
	struct osd_mem_node *n;

	for (n = m->first; n; n = n->next)
		if (n->busy && n->addr == addr) {
			n->busy = 0;
			return 0;
		}
	SAY("%s,%d: free mem do not found!\n", "OSD_mem_free", __LINE__);
	return -1;
}
