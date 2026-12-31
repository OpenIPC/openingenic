// SPDX-License-Identifier: MIT
#include "sched.h"
#if ENC_T31
#include "../api/enc_frame.h"
#else
/* T40 and T41: the frame of the glue, as far as it is for us */
struct enc_frame {
	uint8_t unk00[0x88];
	uint64_t start, end;		/* 88 */
	uint8_t unk98[ENC_T41 ? 0x24 : 0x14];
	void (*wait_avail)(struct enc_frame *, int lines);	/* ac, T41 bc: as on T31 */
	void (*set_release)(void *chn, struct enc_frame *);
	void (*release)(void *chn, struct enc_frame *, int end);
#if ENC_T41
	void (*start_a)(struct enc_frame *), (*start_b)(struct enc_frame *);	/* called by the core code */
#endif
	struct enc_frame *self;
	void *chn;			/* bc, d4 */
#if ENC_T41
	uint8_t unkd8[0x10];
	int quality;			/* e8: JPEG */
#endif
};
ENC_OFF(struct enc_frame, wait_avail, ENC_T41 ? 0xbc : 0xac);
ENC_OFF(struct enc_frame, chn, ENC_T41 ? 0xd4 : 0xbc);
#if ENC_T41
ENC_OFF(struct enc_frame, quality, 0xe8);

int hook_jpeg_quality(uint64_t src_handle)
{
	const struct enc_frame *f = hook_frame(src_handle);

	return f ? f->quality : 0;
}
#endif
#endif

static void set_start(struct enc_frame *f)
{
#if ENC_T31
	set_frame_time(&f->f, T_START, Rtos_GetTime());
#else
	f->start = Rtos_GetTime();
#endif
}

static void set_end(struct enc_frame *f)
{
#if ENC_T31
	set_frame_time(&f->f, T_END, Rtos_GetTime());
#else
	f->end = Rtos_GetTime();
#endif
}

AL_HANDLE AlignedAlloc(AL_TAllocator *a, const char *name, uint32_t size, uint32_t align, uint32_t *allocated,
		       uint32_t *offset);

bool dma_buf_alloc(struct dma_buf *b, AL_TAllocator *dma, const char *name, size_t size)
{
	uint32_t allocated, offset;
	AL_VADDR virt;

#if ENC_T41
	b->handle = AL_Allocator_AllocNamed(dma, size, name);
	allocated = size;
	offset = 0;
#else
	b->handle = AlignedAlloc(dma, name, size, 32, &allocated, &offset);
#endif
	if (!b->handle)
		return false;
	virt = AL_Allocator_GetVirtualAddr(dma, b->handle);
	if (!virt) {
		dma_buf_free(b, dma);
		return false;
	}
	Rtos_Memset(virt, 0, allocated);
	b->virt = virt + offset;
	b->phys = AL_Allocator_GetPhysicalAddr(dma, b->handle) + offset;
	return true;
}

void dma_buf_free(struct dma_buf *b, AL_TAllocator *dma)
{
	if (b->handle)
		AL_Allocator_Free(dma, b->handle);
	memset(b, 0, sizeof(*b));
}

/*
 * The frame that the application or the frame source gave to IMP_Encoder hangs on the source picture. It wants to
 * know when the core starts and when it no longer reads.
 */
struct enc_frame *hook_frame(uint64_t src_handle)
{
	const AL_TBuffer *b = (const AL_TBuffer *)(uintptr_t)src_handle;

	return b ? b->pChunkUser[0] : NULL;
}

void hook_frame_start(const struct channel *ch, const AL_TEncRequest *req)
{
	struct enc_frame *f = hook_frame(req->tEncInfo.SrcHandle);

#if ENC_T41
	_Static_assert(offsetof(struct enc_frame, start_a) == offsetof(struct avpu_start_hooks, pfnA), "one object");
	ch->core->pHooks = (struct avpu_start_hooks *)f;
#endif
	if (!f)
		return;
	if (f->wait_avail)
		f->wait_avail(f, 2 << ch->p.uMaxCuSize);
	if (f->set_release)
		f->set_release(f->chn, f);
	set_start(f);
}

static bool frame_end(struct enc_frame *f)
{
	if (!f || !f->release || !f->self)
		return false;
	f->release(f->chn, f->self, 1);
	set_end(f);
	return true;
}

#if ENC_T31
/* where the statistics go or NULL */
static void *frame_end_stat(struct enc_frame *f)
{
	return frame_end(f) ? (char *)f->stat_base + STAT_OFFSET : NULL;
}

void hook_jpeg_end(struct enc_frame *f, const AL_TEncSliceStatus *st, int quality)
{
	IMPEncoderJpegInfo *out = frame_end_stat(f);

	if (!out)
		return;
	out->iNumBytes = st->uNumBytes;
	out->iQPfactor = quality;
}

void hook_video_end(struct enc_frame *f, const AL_TEncSliceStatus *st)
{
	IMPEncoderStreamInfo *out = frame_end_stat(f);

	if (!out)
		return;
	out->iNumBytes = st->uNumBytes;
	out->uNumIntra = st->uNumIntra;
	out->uNumSkip = st->uNumSkip;
	out->uNumCU8x8 = st->uNumCU8x8;
	out->uNumCU16x16 = st->uNumCU16x16;
	out->uNumCU32x32 = st->uNumCU32x32;
	out->uNumCU64x64 = st->uNumCU64x64;
	out->iSliceQP = st->iSliceQP;
	out->iMinQP = st->iMinQP;
	out->iMaxQP = st->iMaxQP;
}
#else
/* T40 has no statistics there and lets the frame go first of all */
void hook_core_end(struct enc_frame *f)
{
	frame_end(f);
}
#endif
