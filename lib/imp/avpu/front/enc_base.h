// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Encoder library, T31, T40 and T41: base types, OS layer, allocators, memory descriptors, buffers and metadata */
#ifndef ENC_BASE_H
#define ENC_BASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* one of CHIP_T31 (default), CHIP_T40, CHIP_T41 */
#if defined CHIP_T41
#define ENC_T41 1
#define ENC_T40 0
#elif defined CHIP_T40
#define ENC_T41 0
#define ENC_T40 1
#else
#define ENC_T41 0
#define ENC_T40 0
#endif
#define ENC_T31 (!ENC_T40 && !ENC_T41)

#define ENC_OFF(type, member, off) \
	_Static_assert(offsetof(type, member) == (off), #type "." #member)
#define ENC_SIZE(type, size) _Static_assert(sizeof(type) == (size), #type)

#if ENC_T41
typedef uint64_t AL_PADDR;
#else
typedef uint32_t AL_PADDR;
#endif
typedef uint8_t *AL_VADDR;
typedef void *AL_HANDLE;

/* error codes: below 0x80 warnings */
typedef uint32_t AL_ERR;
#define AL_SUCCESS				0x00
#if ENC_T41
#define AL_WARN_LCU_OVERFLOW			0x03
#define AL_WARN_NUM_SLICES_ADJUSTED		0x04
#else
#define AL_WARN_LCU_OVERFLOW			0x02
#define AL_WARN_NUM_SLICES_ADJUSTED		0x03
#endif
#define AL_ERROR				0x80
#define AL_ERR_NO_MEMORY			0x87
#define AL_ERR_STREAM_OVERFLOW			0x88
#define AL_ERR_TOO_MANY_SLICES			0x89
#define AL_ERR_WATCHDOG_TIMEOUT			0x8b	/* T41 */
#define AL_ERR_CHAN_CREATION_NO_CHANNEL_AVAILABLE 0x8d
#define AL_ERR_CHAN_CREATION_RESOURCE_UNAVAILABLE 0x8e
#define AL_ERR_CHAN_CREATION_LOAD_DISTRIBUTION	0x8f
#define AL_ERR_REQUEST_MALFORMED		0x90
#define AL_ERR_CMD_NOT_ALLOWED			0x91
#define AL_ERR_INVALID_CMD_VALUE		0x92
#define AL_ERR_INTERM_OVERFLOW			0x93
#define AL_ERR_QPLOAD_NOT_ENOUGH_DATA		0x98	/* T41, with bDiagnostic */
#define AL_ERR_QPLOAD_QP_VALUE			0x9a
#define AL_ERR_QPLOAD_FORCE_FLAGS		0x9c
#define AL_ERR_QPLOAD_CU_SIZE			0x9d
#define AL_IS_ERROR_CODE(e)			((e) >= AL_ERROR)

/* ---- lib_rtos ---- */
typedef void *AL_MUTEX, *AL_SEMAPHORE, *AL_EVENT, *AL_THREAD;
#define AL_NO_WAIT	0u
#define AL_WAIT_FOREVER	0xffffffffu

void *Rtos_Malloc(size_t size);
void Rtos_Free(void *p);
void *Rtos_Memcpy(void *dst, const void *src, size_t n);
void *Rtos_Memset(void *dst, int c, size_t n);
#if ENC_T41
int64_t Rtos_GetTime(void);			/* ms */
int Rtos_Log(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));	/* prints from level 0 down */
void Rtos_SetCurrentThreadName(const char *name);
void Rtos_FlushCacheMemory(void *p, uint32_t size);	/* these two do nothing */
void Rtos_InvalidateCacheMemory(void *p, uint32_t size);
void Rtos_FlushCacheMemory_Jz(void *p, uint32_t size);
void Rtos_InvalidateCacheMemory_Jz(void *p, uint32_t size);
#else
int64_t Rtos_GetTime(void);			/* us, monotonic */
#endif
AL_MUTEX Rtos_CreateMutex(void);		/* recursive */
void Rtos_DeleteMutex(AL_MUTEX m);
bool Rtos_GetMutex(AL_MUTEX m);
bool Rtos_ReleaseMutex(AL_MUTEX m);
AL_SEMAPHORE Rtos_CreateSemaphore(int count);
void Rtos_DeleteSemaphore(AL_SEMAPHORE s);
bool Rtos_GetSemaphore(AL_SEMAPHORE s, uint32_t wait_ms);
bool Rtos_ReleaseSemaphore(AL_SEMAPHORE s);
AL_EVENT Rtos_CreateEvent(bool set);
void Rtos_DeleteEvent(AL_EVENT e);
bool Rtos_WaitEvent(AL_EVENT e, uint32_t wait_ms);
bool Rtos_SetEvent(AL_EVENT e);
AL_THREAD Rtos_CreateThread(void *(*fn)(void *), void *arg);
bool Rtos_JoinThread(AL_THREAD t);
void Rtos_DeleteThread(AL_THREAD t);
int32_t Rtos_AtomicIncrement(int32_t *p);	/* new value */
int32_t Rtos_AtomicDecrement(int32_t *p);

/* ---- allocator ---- */
typedef struct AL_TAllocator AL_TAllocator;
typedef struct {
	bool (*pfnDestroy)(AL_TAllocator *a);
	AL_HANDLE (*pfnAlloc)(AL_TAllocator *a, size_t size);
	bool (*pfnFree)(AL_TAllocator *a, AL_HANDLE h);
	AL_VADDR (*pfnGetVirtualAddr)(AL_TAllocator *a, AL_HANDLE h);
	AL_PADDR (*pfnGetPhysicalAddr)(AL_TAllocator *a, AL_HANDLE h);
	/* from here on NULL in the default and the wrapper allocator */
	AL_HANDLE (*pfnAllocNamed)(AL_TAllocator *a, size_t size, const char *name);
#if ENC_T41
	void (*pfnSyncForCpu)(AL_TAllocator *a, AL_VADDR virt, size_t size);	/* always NULL, as the next */
	void (*pfnSyncForDevice)(AL_TAllocator *a, AL_VADDR virt, size_t size);
#endif
	AL_HANDLE (*pfnAllocNamedEmpty)(AL_TAllocator *a, size_t size, const char *name);
	bool (*pfnFreeEmpty)(AL_TAllocator *a, AL_HANDLE h);
	bool (*pfnSetExtraMemory)(AL_TAllocator *a, AL_HANDLE h, AL_VADDR virt, AL_PADDR phys, size_t size);
} AL_TAllocatorVtable;
struct AL_TAllocator {
	const AL_TAllocatorVtable *vtable;
};
ENC_OFF(AL_TAllocatorVtable, pfnAllocNamed, 0x14);
ENC_SIZE(AL_TAllocatorVtable, ENC_T41 ? 0x2c : 0x24);

static inline AL_HANDLE AL_Allocator_Alloc(AL_TAllocator *a, size_t size)
{
	return a->vtable->pfnAlloc(a, size);
}
static inline AL_HANDLE AL_Allocator_AllocNamed(AL_TAllocator *a, size_t size, const char *name)
{
	return a->vtable->pfnAllocNamed ? a->vtable->pfnAllocNamed(a, size, name)
					: a->vtable->pfnAlloc(a, size);
}
static inline bool AL_Allocator_Free(AL_TAllocator *a, AL_HANDLE h)
{
	return a->vtable->pfnFree(a, h);
}
static inline AL_VADDR AL_Allocator_GetVirtualAddr(AL_TAllocator *a, AL_HANDLE h)
{
	return a->vtable->pfnGetVirtualAddr(a, h);
}
static inline AL_PADDR AL_Allocator_GetPhysicalAddr(AL_TAllocator *a, AL_HANDLE h)
{
	return a->vtable->pfnGetPhysicalAddr(a, h);
}
AL_TAllocator *AL_GetDefaultAllocator(void);
AL_TAllocator *AL_DmaAlloc_Create(void);
AL_TAllocator *AL_DmaAlloc_GetAllocator(unsigned int method);

typedef struct {
	AL_VADDR pVirtualAddr;		/* 00 */
	AL_PADDR uPhysicalAddr;		/* 04; T41 08 */
	size_t uSize;			/* 08; T41 10 */
	AL_TAllocator *pAllocator;	/* 0c; T41 14 */
	AL_HANDLE hAllocBuf;		/* 10; T41 18 */
} TMemDesc;
ENC_SIZE(TMemDesc, ENC_T41 ? 0x20 : 0x14);

void MemDesc_Init(TMemDesc *md);
bool MemDesc_Alloc(TMemDesc *md, AL_TAllocator *a, size_t size);
bool MemDesc_AllocNamed(TMemDesc *md, AL_TAllocator *a, size_t size, const char *name);
bool MemDesc_Free(TMemDesc *md);

typedef struct {
	TMemDesc tMD;
	uint32_t uFlags;		/* 14; T41 20: which parts hold data, AL_EP1_* */
} TBufferEP;
ENC_SIZE(TBufferEP, ENC_T41 ? 0x28 : 0x18);

/* ---- buffers ---- */
#if ENC_T41
#define AL_BUFFER_MAX_CHUNK	6
#else
#define AL_BUFFER_MAX_CHUNK	3
#endif

typedef enum {
	AL_META_TYPE_PIXMAP = 0,
	AL_META_TYPE_STREAM = 1,
	AL_META_TYPE_CIRCULAR = 2,
	AL_META_TYPE_PICTURE = 3,
#if ENC_T41
	AL_META_TYPE_SEI = 5,
	AL_META_TYPE_RATECTRL = 6,
#else
	AL_META_TYPE_RATECTRL = 7,
#endif
} AL_EMetaType;

typedef struct AL_TMetaData {
	AL_EMetaType eType;
	bool (*MetaDestroy)(struct AL_TMetaData *m);
	struct AL_TMetaData *(*MetaClone)(struct AL_TMetaData *m);
} AL_TMetaData;
ENC_SIZE(AL_TMetaData, 0xc);

/* larger than in newer versions, where the part from hMutex on is hidden */
typedef struct AL_TBuffer AL_TBuffer;
typedef void (*PFN_RefCount_CallBack)(AL_TBuffer *b);
struct AL_TBuffer {
	AL_TAllocator *pAllocator;			/* 00 */
	int8_t iChunkCnt;				/* 04 */
	size_t zSizes[AL_BUFFER_MAX_CHUNK];		/* 08; T41 the same */
	AL_HANDLE hBufs[AL_BUFFER_MAX_CHUNK];		/* 14; 20 */
	uint8_t uChunkFlag[AL_BUFFER_MAX_CHUNK];	/* 20; 38: argument 4 of AL_Buffer_Create */
	void *pChunkUser[AL_BUFFER_MAX_CHUNK];		/* 24; 40: argument 5; [0] of a source is the frame */
	AL_MUTEX hMutex;				/* 30; 58 */
	int32_t iRefCount;				/* 34; 5c */
	AL_TMetaData **pMeta;				/* 38; 60 */
	int32_t iMetaCount;				/* 3c; 64 */
#if ENC_T41
	int32_t iMetaAlloced;				/* 68: grows by 4 */
#endif
	void *pUserData;				/* 40; 6c */
	PFN_RefCount_CallBack pCallBack;		/* 44; 70 */
};
ENC_OFF(AL_TBuffer, zSizes, 0x08);
ENC_OFF(AL_TBuffer, uChunkFlag, ENC_T41 ? 0x38 : 0x20);
ENC_OFF(AL_TBuffer, hMutex, ENC_T41 ? 0x58 : 0x30);
ENC_OFF(AL_TBuffer, pCallBack, ENC_T41 ? 0x70 : 0x44);
ENC_SIZE(AL_TBuffer, ENC_T41 ? 0x74 : 0x48);

AL_TBuffer *AL_Buffer_CreateEmpty(AL_TAllocator *a, PFN_RefCount_CallBack cb);
AL_TBuffer *AL_Buffer_Create(AL_TAllocator *a, AL_HANDLE h, size_t size,
			     uint8_t flag, void *user, PFN_RefCount_CallBack cb);
AL_TBuffer *AL_Buffer_Create_And_Allocate(AL_TAllocator *a, size_t size,
			     uint8_t flag, void *user, PFN_RefCount_CallBack cb);
AL_TBuffer *AL_Buffer_Create_And_AllocateNamed(AL_TAllocator *a, size_t size,
			     uint8_t flag, void *user, PFN_RefCount_CallBack cb, const char *name);
int AL_Buffer_AddChunk(AL_TBuffer *b, AL_HANDLE h, size_t size, uint8_t flag, void *user);
#if ENC_T41
int AL_Buffer_AllocateChunk(AL_TBuffer *b, size_t size, uint8_t flag, void *user);
int AL_Buffer_AllocateChunkNamed(AL_TBuffer *b, size_t size, uint8_t flag, void *user, const char *name);
AL_TBuffer *AL_Buffer_Add_And_Named(AL_TAllocator *a, size_t size, uint8_t flag, void *user,
				    PFN_RefCount_CallBack cb, const char *name, AL_HANDLE h);
#else
#define AL_Buffer_AllocateChunkNamed AL_Buffer_AllocateChunk	/* the name in T31 and T40 */
int AL_Buffer_AllocateChunk(AL_TBuffer *b, size_t size, uint8_t flag, void *user, const char *name);
#endif
void AL_Buffer_Destroy(AL_TBuffer *b);
#if ENC_T41
void AL_sBuffer_Destroy(AL_TBuffer *b);	/* without its memory: BufPool */
#endif
int AL_Buffer_Ref(AL_TBuffer *b);
int AL_Buffer_Unref(AL_TBuffer *b);
void AL_Buffer_SetUserData(AL_TBuffer *b, void *user);
void *AL_Buffer_GetUserData(AL_TBuffer *b);
uint8_t *AL_Buffer_GetData(const AL_TBuffer *b);
uint8_t *AL_Buffer_GetDataChunk(const AL_TBuffer *b, int i);
AL_PADDR AL_Buffer_GetPhysicalAddress(const AL_TBuffer *b);
AL_PADDR AL_Buffer_GetPhysicalAddressChunk(const AL_TBuffer *b, int i);
size_t AL_Buffer_GetSize(const AL_TBuffer *b);
size_t AL_Buffer_GetSizeChunk(const AL_TBuffer *b, int i);
bool AL_Buffer_AddMetaData(AL_TBuffer *b, AL_TMetaData *m);
AL_TMetaData *AL_Buffer_GetMetaData(const AL_TBuffer *b, AL_EMetaType type);

typedef struct {
	int32_t iWidth, iHeight;
} AL_TDimension;

#if ENC_T41
typedef enum {
	AL_PLANE_Y,
	AL_PLANE_U,
	AL_PLANE_V,
	AL_PLANE_UV,
	AL_PLANE_YUV,
	AL_PLANE_MAP_Y,
	AL_PLANE_MAP_U,
	AL_PLANE_MAP_V,
	AL_PLANE_MAP_UV,
	AL_PLANE_MAX_ENUM,
} AL_EPlaneId;
#else
typedef enum {
	AL_PLANE_Y,
	AL_PLANE_UV,
	AL_PLANE_MAP_Y,
	AL_PLANE_MAP_UV,
	AL_PLANE_MAX_ENUM,
} AL_EPlaneId;
#endif

typedef struct {
	int32_t iChunkIdx;		/* -1: no plane */
	int32_t iOffset;
	int32_t iPitch;
} AL_TPlane;

typedef uint32_t TFourCC;
#define FOURCC2(a, b, c, d) \
	((TFourCC)(a) | (TFourCC)(b) << 8 | (TFourCC)(c) << 16 | (TFourCC)(d) << 24)

typedef struct {
	AL_TMetaData tMeta;
	AL_TDimension tDim;			/* 0c */
	AL_TPlane tPlanes[AL_PLANE_MAX_ENUM];	/* 14 */
	TFourCC tFourCC;			/* 44; T41 80 */
} AL_TPixMapMetaData;
ENC_OFF(AL_TPixMapMetaData, tPlanes, 0x14);
ENC_SIZE(AL_TPixMapMetaData, ENC_T41 ? 0x84 : 0x48);

AL_TBuffer *AL_PixMapBuffer_Create(AL_TAllocator *a, PFN_RefCount_CallBack cb,
				   AL_TDimension dim, TFourCC fourcc);
AL_VADDR AL_PixMapBuffer_GetPlaneAddress(const AL_TBuffer *b, AL_EPlaneId id);
AL_PADDR AL_PixMapBuffer_GetPlanePhysicalAddress(const AL_TBuffer *b, AL_EPlaneId id);
int AL_PixMapBuffer_GetPlanePitch(const AL_TBuffer *b, AL_EPlaneId id);
int AL_PixMapBuffer_GetPlaneChunkIdx(const AL_TBuffer *b, AL_EPlaneId id);
AL_TDimension AL_PixMapBuffer_GetDimension(const AL_TBuffer *b);
TFourCC AL_PixMapBuffer_GetFourCC(const AL_TBuffer *b);

/* eFlags of a section */
#if !ENC_T31
#define AL_SECTION_SEI_PREFIX_FLAG	0x01u
#define AL_SECTION_SYNC_FLAG		0x02u	/* IDR */
#define AL_SECTION_END_FRAME_FLAG	0x04u
#define AL_SECTION_CONFIG_FLAG		0x08u
#define AL_SECTION_FILLER_FLAG		0x10u
#define AL_SECTION_APP_FILLER_FLAG	0x20u
#else
#define AL_SECTION_SEI_PREFIX_FLAG	0x80000000u
#define AL_SECTION_SYNC_FLAG		0x40000000u	/* IDR */
#define AL_SECTION_END_FRAME_FLAG	0x20000000u
#define AL_SECTION_CONFIG_FLAG		0x10000000u
#define AL_SECTION_FILLER_FLAG		0x08000000u
#define AL_SECTION_APP_FILLER_FLAG	0x04000000u
#endif

/* the slice code leaves this list at iStreamPartOffset of the stream buffer */
typedef struct {
	uint32_t uOffset;
	uint32_t uSize;
	int32_t iUnk08;			/* NAL unit type or -1; copied to iUnk0c of the section */
	int32_t iUnk0c;			/* -1; copied to iUnk10 */
} AL_TStreamPart;
ENC_SIZE(AL_TStreamPart, 0x10);

typedef struct {
	uint32_t uOffset;
	uint32_t uLength;
	uint32_t eFlags;
	int32_t iUnk0c;			/* argument 4 of AL_StreamMetaData_AddSection: NAL unit type, or -1 */
	int32_t iUnk10;			/* argument 5, mostly -1 */
} AL_TStreamSection;
ENC_SIZE(AL_TStreamSection, 0x14);

typedef struct {
	AL_TMetaData tMeta;
	uint8_t uTemporalID;		/* 0c */
	AL_TStreamSection *pSections;	/* 10 */
	uint16_t uNumSection;		/* 14 */
	uint16_t uMaxNumSection;	/* 16 */
} AL_TStreamMetaData;
ENC_OFF(AL_TStreamMetaData, uNumSection, 0x14);
ENC_SIZE(AL_TStreamMetaData, 0x18);

AL_TStreamMetaData *AL_StreamMetaData_Create(uint16_t max_sections);
int AL_StreamMetaData_AddSection(AL_TStreamMetaData *m, uint32_t offset, uint32_t length,
				 int32_t unk0c, int32_t unk10, uint32_t flags);
bool AL_StreamMetaData_SetSectionFlags(AL_TStreamMetaData *m, uint16_t i, uint32_t flags);
void AL_StreamMetaData_ClearAllSections(AL_TStreamMetaData *m);

typedef struct {
	AL_TMetaData tMeta;
	int32_t eType;			/* 0c: AL_ESliceType */
#if !ENC_T31
	bool bSkipped;			/* 10 */
#endif
} AL_TPictureMetaData;
ENC_SIZE(AL_TPictureMetaData, ENC_T31 ? 0x10 : 0x14);

AL_TPictureMetaData *AL_PictureMetaData_Create(void);

#endif
