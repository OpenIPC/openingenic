// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Buffers with a use count and metadata; picture buffers */
#include "enc_front.h"

AL_TBuffer *AL_Buffer_CreateEmpty(AL_TAllocator *a, PFN_RefCount_CallBack cb)
{
	AL_TBuffer *b = Rtos_Malloc(sizeof(*b));

	if (!b)
		return NULL;
	*b = (AL_TBuffer){ .pAllocator = a, .pCallBack = cb };
	b->hMutex = Rtos_CreateMutex();
	if (!b->hMutex) {
		Rtos_Free(b);
		return NULL;
	}
	return b;
}

/* flag: the piece has no memory yet, see pfnSetExtraMemory */
static AL_HANDLE alloc_chunk(AL_TAllocator *a, size_t size, uint8_t flag, const char *name)
{
	return flag ? a->vtable->pfnAllocNamedEmpty(a, size, name)
		    : AL_Allocator_AllocNamed(a, size, name);
}

static void free_chunk(AL_TAllocator *a, AL_HANDLE h, uint8_t flag)
{
	if (flag)
		a->vtable->pfnFreeEmpty(a, h);
	else
		AL_Allocator_Free(a, h);
}

int AL_Buffer_AddChunk(AL_TBuffer *b, AL_HANDLE h, size_t size, uint8_t flag, void *user)
{
	int i = b->iChunkCnt;

	if (i >= AL_BUFFER_MAX_CHUNK || (size && !h))
		return -1;
	b->hBufs[i] = h;
	b->zSizes[i] = size;
	b->uChunkFlag[i] = flag;
	b->pChunkUser[i] = user;
	b->iChunkCnt++;
	return i;
}

int AL_Buffer_AllocateChunkNamed(AL_TBuffer *b, size_t size, uint8_t flag, void *user, const char *name)
{
	if (b->iChunkCnt >= AL_BUFFER_MAX_CHUNK)
		return -1;
	return AL_Buffer_AddChunk(b, alloc_chunk(b->pAllocator, size, flag, name), size, flag, user);
}

#if ENC_T41
int AL_Buffer_AllocateChunk(AL_TBuffer *b, size_t size, uint8_t flag, void *user)
{
	return AL_Buffer_AllocateChunkNamed(b, size, flag, user, "unknown");
}
#endif

AL_TBuffer *AL_Buffer_Create(AL_TAllocator *a, AL_HANDLE h, size_t size,
			     uint8_t flag, void *user, PFN_RefCount_CallBack cb)
{
	AL_TBuffer *b = AL_Buffer_CreateEmpty(a, cb);

	if (b && AL_Buffer_AddChunk(b, h, size, flag, user) < 0) {
		AL_Buffer_Destroy(b);
		b = NULL;
	}
	return b;
}

AL_TBuffer *AL_Buffer_Create_And_AllocateNamed(AL_TAllocator *a, size_t size, uint8_t flag,
					       void *user, PFN_RefCount_CallBack cb, const char *name)
{
	AL_HANDLE h = alloc_chunk(a, size, flag, name);
	AL_TBuffer *b;

	if (!h)
		return NULL;
	b = AL_Buffer_Create(a, h, size, flag, user, cb);
	if (!b)
		free_chunk(a, h, flag);
	return b;
}

#if ENC_T41
/* memory that the caller has; it goes back with the buffer */
AL_TBuffer *AL_Buffer_Add_And_Named(AL_TAllocator *a, size_t size, uint8_t flag, void *user,
				    PFN_RefCount_CallBack cb, const char *name, AL_HANDLE h)
{
	(void)name;
	return h ? AL_Buffer_Create(a, h, size, flag, user, cb) : NULL;
}
#endif

AL_TBuffer *AL_Buffer_Create_And_Allocate(AL_TAllocator *a, size_t size, uint8_t flag,
					  void *user, PFN_RefCount_CallBack cb)
{
	return AL_Buffer_Create_And_AllocateNamed(a, size, flag, user, cb, "unknown");
}

static void destroy(AL_TBuffer *b, bool memory)
{
	int i;

	Rtos_GetMutex(b->hMutex);
	assert(b->iRefCount == 0);
	for (i = 0; i < b->iMetaCount; i++)
		b->pMeta[i]->MetaDestroy(b->pMeta[i]);
	Rtos_Free(b->pMeta);
	for (i = 0; memory && i < b->iChunkCnt; i++)
		free_chunk(b->pAllocator, b->hBufs[i], b->uChunkFlag[i]);
	Rtos_ReleaseMutex(b->hMutex);
	Rtos_DeleteMutex(b->hMutex);
	Rtos_Free(b);
}

void AL_Buffer_Destroy(AL_TBuffer *b)
{
	destroy(b, true);
}

#if ENC_T41
/* the memory stays with the caller */
void AL_sBuffer_Destroy(AL_TBuffer *b)
{
	destroy(b, false);
}
#endif

void AL_Buffer_SetUserData(AL_TBuffer *b, void *user)
{
	Rtos_GetMutex(b->hMutex);
	b->pUserData = user;
	Rtos_ReleaseMutex(b->hMutex);
}

void *AL_Buffer_GetUserData(AL_TBuffer *b)
{
	void *user;

	Rtos_GetMutex(b->hMutex);
	user = b->pUserData;
	Rtos_ReleaseMutex(b->hMutex);
	return user;
}

int AL_Buffer_Ref(AL_TBuffer *b)
{
	return Rtos_AtomicIncrement(&b->iRefCount);
}

int AL_Buffer_Unref(AL_TBuffer *b)
{
	int n = Rtos_AtomicDecrement(&b->iRefCount);

	assert(n >= 0);
	if (!n && b->pCallBack)
		b->pCallBack(b);
	return n;
}

AL_TMetaData *AL_Buffer_GetMetaData(const AL_TBuffer *b, AL_EMetaType type)
{
	AL_TMetaData *m = NULL;
	int i;

	Rtos_GetMutex(b->hMutex);
	for (i = 0; i < b->iMetaCount && !m; i++)
		if (b->pMeta[i]->eType == type)
			m = b->pMeta[i];
	Rtos_ReleaseMutex(b->hMutex);
	return m;
}

bool AL_Buffer_AddMetaData(AL_TBuffer *b, AL_TMetaData *m)
{
	AL_TMetaData **list;
	int grow = 1;

	Rtos_GetMutex(b->hMutex);
	list = b->pMeta;
#if ENC_T41
	grow = b->iMetaCount == b->iMetaAlloced ? 4 : 0;
	b->iMetaAlloced += grow;
#endif
	if (grow) {
		list = Rtos_Malloc((b->iMetaCount + grow) * sizeof(*list));
		if (list) {
			if (b->iMetaCount)
				Rtos_Memcpy(list, b->pMeta, b->iMetaCount * sizeof(*list));
			Rtos_Free(b->pMeta);
			b->pMeta = list;
		}
	}
	if (list)
		list[b->iMetaCount++] = m;
#if ENC_T41
	else
		b->iMetaAlloced -= grow;
#endif
	Rtos_ReleaseMutex(b->hMutex);
	return list != NULL;
}

uint8_t *AL_Buffer_GetDataChunk(const AL_TBuffer *b, int i)
{
	return i >= 0 && i < b->iChunkCnt ? AL_Allocator_GetVirtualAddr(b->pAllocator, b->hBufs[i]) : NULL;
}

uint8_t *AL_Buffer_GetData(const AL_TBuffer *b)
{
	return AL_Buffer_GetDataChunk(b, 0);
}

AL_PADDR AL_Buffer_GetPhysicalAddressChunk(const AL_TBuffer *b, int i)
{
	return i >= 0 && i < b->iChunkCnt ? AL_Allocator_GetPhysicalAddr(b->pAllocator, b->hBufs[i]) : 0;
}

AL_PADDR AL_Buffer_GetPhysicalAddress(const AL_TBuffer *b)
{
	return AL_Buffer_GetPhysicalAddressChunk(b, 0);
}

size_t AL_Buffer_GetSizeChunk(const AL_TBuffer *b, int i)
{
	return i >= 0 && i < b->iChunkCnt ? b->zSizes[i] : 0;
}

size_t AL_Buffer_GetSize(const AL_TBuffer *b)
{
	return AL_Buffer_GetSizeChunk(b, 0);
}

/* ---- picture buffers ---- */
static AL_TPixMapMetaData *pixmap_of(const AL_TBuffer *b)
{
	return (AL_TPixMapMetaData *)AL_Buffer_GetMetaData(b, AL_META_TYPE_PIXMAP);
}

AL_TBuffer *AL_PixMapBuffer_Create(AL_TAllocator *a, PFN_RefCount_CallBack cb,
				   AL_TDimension dim, TFourCC fourcc)
{
	AL_TBuffer *b = AL_Buffer_CreateEmpty(a, cb);
	AL_TPixMapMetaData *m;

	if (!b)
		return NULL;
	m = AL_PixMapMetaData_CreateEmpty(fourcc);
	if (!m)
		goto err;
	if (!AL_Buffer_AddMetaData(b, &m->tMeta)) {
		m->tMeta.MetaDestroy(&m->tMeta);
		goto err;
	}
	m->tDim = dim;
	return b;
err:
	AL_Buffer_Destroy(b);
	return NULL;
}

static bool add_planes(AL_TPixMapMetaData *m, int chunk, const AL_TPlaneDescription *p, int num)
{
	if (chunk < 0)
		return false;
	for (; num > 0; num--, p++)
		AL_PixMapMetaData_AddPlane(m, (AL_TPlane){ chunk, p->iOffset, p->iPitch }, p->ePlaneId);
	return true;
}

bool AL_PixMapBuffer_Allocate_And_AddPlanes(AL_TBuffer *b, size_t size, uint8_t flag, void *user,
					    const AL_TPlaneDescription *planes, int num, const char *name)
{
	AL_TPixMapMetaData *m = pixmap_of(b);

	return m && add_planes(m, AL_Buffer_AllocateChunkNamed(b, size, flag, user, name), planes, num);
}

bool AL_PixMapBuffer_AddPlanes(AL_TBuffer *b, AL_HANDLE h, size_t size, uint8_t flag, void *user,
			       const AL_TPlaneDescription *planes, int num)
{
	AL_TPixMapMetaData *m = pixmap_of(b);

	return m && add_planes(m, AL_Buffer_AddChunk(b, h, size, flag, user), planes, num);
}

AL_VADDR AL_PixMapBuffer_GetPlaneAddress(const AL_TBuffer *b, AL_EPlaneId id)
{
	AL_TPixMapMetaData *m = pixmap_of(b);
	AL_VADDR p = m ? AL_Buffer_GetDataChunk(b, m->tPlanes[id].iChunkIdx) : NULL;

	return p ? p + m->tPlanes[id].iOffset : NULL;
}

AL_PADDR AL_PixMapBuffer_GetPlanePhysicalAddress(const AL_TBuffer *b, AL_EPlaneId id)
{
	AL_TPixMapMetaData *m = pixmap_of(b);
	AL_PADDR p = m ? AL_Buffer_GetPhysicalAddressChunk(b, m->tPlanes[id].iChunkIdx) : 0;

	return p ? p + m->tPlanes[id].iOffset : 0;
}

int AL_PixMapBuffer_GetPlanePitch(const AL_TBuffer *b, AL_EPlaneId id)
{
	AL_TPixMapMetaData *m = pixmap_of(b);

	return m && m->tPlanes[id].iChunkIdx != -1 ? m->tPlanes[id].iPitch : 0;
}

int AL_PixMapBuffer_GetPlaneChunkIdx(const AL_TBuffer *b, AL_EPlaneId id)
{
	AL_TPixMapMetaData *m = pixmap_of(b);

	return m ? m->tPlanes[id].iChunkIdx : -1;
}

AL_TDimension AL_PixMapBuffer_GetDimension(const AL_TBuffer *b)
{
	AL_TPixMapMetaData *m = pixmap_of(b);

	return m ? m->tDim : (AL_TDimension){ 0, 0 };
}

TFourCC AL_PixMapBuffer_GetFourCC(const AL_TBuffer *b)
{
	AL_TPixMapMetaData *m = pixmap_of(b);

	return m ? m->tFourCC : 0;
}
