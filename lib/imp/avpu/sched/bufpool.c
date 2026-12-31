// SPDX-License-Identifier: MIT
/* Stream buffers of the application and intermediate buffers of a channel */
#include "sched.h"

#if ENC_T41
uint32_t AL_GetAllocSizeEP1(uint8_t codec);
uint32_t AL_GetAllocSizeFlexibleEP2(AL_TDimension dim, uint8_t codec, uint8_t log2_lcu, uint8_t granularity);
#else
uint32_t AL_GetAllocSizeEP1(void);
uint32_t AL_GetAllocSizeEP2(AL_TDimension dim, uint8_t codec);
#endif
uint32_t AL_GetAllocSize_SliceSize(uint32_t width, uint32_t height, uint32_t slices, uint32_t log2_lcu);
void AL_CleanupMemory(void *p, size_t size);
extern int AL_CLEAN_BUFFERS;

/* ---- streams */
struct stream_mngr *stream_mngr_create(void)
{
	struct stream_mngr *m = Rtos_Malloc(sizeof(*m));

	if (!m)
		return NULL;
	memset(m, 0, sizeof(*m));
	m->mutex = Rtos_CreateMutex();
	if (!m->mutex) {
		Rtos_Free(m);
		return NULL;
	}
	return m;
}

void stream_mngr_destroy(struct stream_mngr *m)
{
	if (!m)
		return;
	Rtos_DeleteMutex(m->mutex);
	Rtos_Free(m);
}

bool stream_put(struct stream_mngr *m, const struct stream_buf *b)
{
	bool ok;

	Rtos_GetMutex(m->mutex);
	ok = b->phys && b->virt && m->count < MAX_STREAMS;
	if (ok)
		m->buf[(m->first + m->count++) % MAX_STREAMS] = *b;
	Rtos_ReleaseMutex(m->mutex);
	return ok;
}

bool stream_get(struct stream_mngr *m, struct stream_buf *b)
{
	bool ok;

	Rtos_GetMutex(m->mutex);
	ok = m->count > 0;
	if (ok) {
		*b = m->buf[m->first];
		m->first = (m->first + 1) % MAX_STREAMS;
		m->count--;
	}
	Rtos_ReleaseMutex(m->mutex);
	return ok;
}

/* ---- intermediate buffers: tables (EP1), sizes of rows or slices, QP table (EP2) */
bool interm_init(struct interm_mngr *m, const AL_TEncChanParam *p)
{
	AL_TDimension dim = { p->uEncWidth, p->uEncHeight };

	memset(m, 0, sizeof(*m));
	m->mutex = Rtos_CreateMutex();
	if (!m->mutex)
		return false;
#if ENC_T41
	m->ep1_size = AL_GetAllocSizeEP1(AL_GET_CODEC(p->eProfile));
	m->ep2_size = AL_GetAllocSizeFlexibleEP2(dim, AL_GET_CODEC(p->eProfile), p->uMaxCuSize, 1);
#else
	m->ep1_size = AL_GetAllocSizeEP1();
	m->ep2_size = AL_GetAllocSizeEP2(dim, AL_GET_CODEC(p->eProfile));
#endif
	m->wpp_size = p->uSliceSize ? AL_GetAllocSize_SliceSize(p->uEncWidth, p->uEncHeight, p->uNumSlices, p->uMaxCuSize)
				    : (uint32_t)AL_GetAllocSize_WPP(lcu_height(p), p->uNumSlices, p->uNumCore);
	return true;
}

void interm_deinit(struct interm_mngr *m)
{
	Rtos_DeleteMutex(m->mutex);
}

size_t interm_size(const struct interm_mngr *m)
{
	return m->ep1_size + m->wpp_size + m->ep2_size;
}

bool interm_add(struct interm_mngr *m, AL_PADDR phys, AL_VADDR virt, const void *ep1)
{
	struct interm_buf *b;

	if (!phys || !virt)
		return false;
	if (ep1)
		Rtos_Memcpy(virt, ep1, m->ep1_size);
	else
		Rtos_Memset(virt, 0, m->ep1_size);
#if ENC_T41
	Rtos_Memset(virt + m->ep1_size + m->wpp_size, 0, m->ep2_size);
#endif
	Rtos_GetMutex(m->mutex);
	b = m->num < MAX_INTERM ? &m->buf[m->num++] : NULL;
	Rtos_ReleaseMutex(m->mutex);
	if (!b)
		return false;
	b->phys = phys;
	b->virt = virt;
	interm_release(m, b, false);
	return true;
}

struct interm_buf *interm_get(struct interm_mngr *m)
{
	struct interm_buf *b = NULL;

	Rtos_GetMutex(m->mutex);
	if (m->num_free) {
		b = m->free[m->first];
		m->first = (m->first + 1) % MAX_INTERM;
		m->num_free--;
	}
	Rtos_ReleaseMutex(m->mutex);
	if (b && AL_CLEAN_BUFFERS)
		AL_CleanupMemory(b->virt + m->ep1_size, m->wpp_size + m->ep2_size);
	return b;
}

/* to_front: not used after all, the next one to take */
void interm_release(struct interm_mngr *m, struct interm_buf *b, bool to_front)
{
	Rtos_GetMutex(m->mutex);
	if (to_front) {
		m->first = (m->first + MAX_INTERM - 1) % MAX_INTERM;
		m->free[m->first] = b;
	} else {
		m->free[(m->first + m->num_free) % MAX_INTERM] = b;
	}
	m->num_free++;
	Rtos_ReleaseMutex(m->mutex);
}
