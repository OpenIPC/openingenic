// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Small helpers, default allocator, memory descriptors, FIFO */
#include <string.h>
#include "enc_front.h"

int AL_CLEAN_BUFFERS;

/* 0 for 1; n must not be 0 */
int ceil_log2(uint16_t n)
{
	int r = 0;

	assert(n > 0);
	for (n--; n; n >>= 1)
		r++;
	return r;
}

#if ENC_T41
int GetBlkNumber(int width, int height, int block_width, int block_height)
{
	return round_up(height, block_height) / block_height * (round_up(width, block_width) / block_width);
}

/* ---- FIFO of numbers in an array of the caller; iHead -1: empty ---- */
void IntFifo_Init(IntFifo *f, int32_t *elems, int max)
{
	f->pElems = elems;
	f->iTail = -1;
	f->iHead = -1;
	f->iMaxElem = max;
	for (; max > 0; max--)
		*elems++ = 0;
}

bool IntFifo_Empty(const IntFifo *f)
{
	return f->iHead == -1;
}

int IntFifo_Size(const IntFifo *f)
{
	return f->iHead == -1 ? 0 : (f->iHead + f->iMaxElem - f->iTail) % f->iMaxElem + 1;
}

bool IntFifo_Queue(IntFifo *f, int32_t v)
{
	if (IntFifo_Size(f) == f->iMaxElem)
		return false;
	if (IntFifo_Empty(f))
		f->iTail = 0;
	f->iHead = (f->iHead + 1) % f->iMaxElem;
	f->pElems[f->iHead] = v;
	return true;
}

/* -1: empty */
int32_t IntFifo_Dequeue(IntFifo *f)
{
	int32_t v;

	if (IntFifo_Empty(f))
		return -1;
	v = f->pElems[f->iTail];
	if (IntFifo_Size(f) == 1)
		f->iTail = f->iHead = -1;
	else
		f->iTail = (f->iTail + 1) % f->iMaxElem;
	return v;
}
#endif

/* Room for size bytes at a multiple of align: *offset from the start of the piece of *allocated bytes */
AL_HANDLE AlignedAlloc(AL_TAllocator *a, const char *name, uint32_t size, uint32_t align,
		       uint32_t *allocated, uint32_t *offset)
{
	AL_HANDLE h;
	AL_PADDR phys;

	*allocated = 0;
	*offset = 0;
	size += align;
	h = AL_Allocator_AllocNamed(a, size, name);
	if (!h)
		return NULL;
	*allocated = size;
	phys = AL_Allocator_GetPhysicalAddr(a, h);
	*offset = (phys + align - 1) / align * align - phys;
	return h;
}

void AL_CleanupMemory(void *p, size_t n)
{
	if (AL_CLEAN_BUFFERS)
		memset(p, 0, n);
}

/* ---- default allocator: malloc() ---- */
static AL_HANDLE default_alloc(AL_TAllocator *a, size_t size)
{
	(void)a;
	return Rtos_Malloc(size);
}

static bool default_free(AL_TAllocator *a, AL_HANDLE h)
{
	(void)a;
	Rtos_Free(h);
	return true;
}

static AL_VADDR default_get_virt(AL_TAllocator *a, AL_HANDLE h)
{
	(void)a;
	return h;
}

static AL_PADDR default_get_phys(AL_TAllocator *a, AL_HANDLE h)
{
	(void)a;
	(void)h;
	return 32;	/* none, but 0 would be an error */
}

static const AL_TAllocatorVtable default_vtable = {
	.pfnAlloc = default_alloc,
	.pfnFree = default_free,
	.pfnGetVirtualAddr = default_get_virt,
	.pfnGetPhysicalAddr = default_get_phys,
};
static AL_TAllocator default_allocator = { &default_vtable };

AL_TAllocator *AL_GetDefaultAllocator(void)
{
	return &default_allocator;
}

/* ---- memory descriptors ---- */
void MemDesc_Init(TMemDesc *md)
{
	if (md)
		*md = (TMemDesc){ 0 };
}

bool MemDesc_AllocNamed(TMemDesc *md, AL_TAllocator *a, size_t size, const char *name)
{
	AL_HANDLE h;

	if (!md || !a)
		return false;
	h = AL_Allocator_AllocNamed(a, size, name);
	if (!h)
		return false;
	md->pAllocator = a;
	md->hAllocBuf = h;
	md->uSize = size;
	md->pVirtualAddr = AL_Allocator_GetVirtualAddr(a, h);
	md->uPhysicalAddr = AL_Allocator_GetPhysicalAddr(a, h);
	return true;
}

bool MemDesc_Alloc(TMemDesc *md, AL_TAllocator *a, size_t size)
{
	return MemDesc_AllocNamed(md, a, size, "unknown");
}

bool MemDesc_Free(TMemDesc *md)
{
	if (!md || !md->pAllocator || !md->hAllocBuf)
		return false;
	AL_Allocator_Free(md->pAllocator, md->hAllocBuf);
	MemDesc_Init(md);
	return true;
}

/* ---- FIFO of pointers ---- */
bool AL_Fifo_Init(AL_TFifo *f, size_t max)
{
	size_t size = (max + 1) * sizeof(void *);

	*f = (AL_TFifo){ .zMaxElem = max + 1 };
	f->ElemBuffer = Rtos_Malloc(size);
	if (!f->ElemBuffer)
		return false;
	Rtos_Memset(f->ElemBuffer, 0xcd, size);
	f->hCountSem = Rtos_CreateSemaphore(0);
	f->hSpaceSem = Rtos_CreateSemaphore(max);
	f->hMutex = Rtos_CreateMutex();
	if (f->hCountSem && f->hSpaceSem && f->hMutex)
		return true;
	AL_Fifo_Deinit(f);
	return false;
}

void AL_Fifo_Deinit(AL_TFifo *f)
{
	Rtos_Free(f->ElemBuffer);
	Rtos_DeleteSemaphore(f->hCountSem);
	Rtos_DeleteSemaphore(f->hSpaceSem);
	Rtos_DeleteMutex(f->hMutex);
	*f = (AL_TFifo){ 0 };	/* called again after a failed creation */
}

bool AL_Fifo_Queue(AL_TFifo *f, void *elem, uint32_t wait)
{
	if (!Rtos_GetSemaphore(f->hSpaceSem, wait))
		return false;
	Rtos_GetMutex(f->hMutex);
	f->ElemBuffer[f->zTail] = elem;
	f->zTail = (f->zTail + 1) % f->zMaxElem;
	Rtos_ReleaseMutex(f->hMutex);
	Rtos_ReleaseSemaphore(f->hCountSem);
	return true;
}

void *AL_Fifo_Dequeue(AL_TFifo *f, uint32_t wait)
{
	void *elem;

	if (!Rtos_GetSemaphore(f->hCountSem, wait))
		return NULL;
	Rtos_GetMutex(f->hMutex);
	elem = f->ElemBuffer[f->zHead];
	f->zHead = (f->zHead + 1) % f->zMaxElem;
	Rtos_ReleaseMutex(f->hMutex);
	Rtos_ReleaseSemaphore(f->hSpaceSem);
	return elem;
}
