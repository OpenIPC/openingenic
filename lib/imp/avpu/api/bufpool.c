/*
 * Pools of buffers for source pictures and streams, and the queue below them.
 *
 * SPDX-License-Identifier: MIT
 */
#include <math.h>
#include <string.h>
#include "bufpool.h"

int Fifo_Init(struct al_fifo *f, int nr)
{
	memset(f, 0, sizeof *f);
	f->max = nr + 1;
	f->elem = Rtos_Malloc(f->max * sizeof *f->elem);
	f->event = Rtos_CreateEvent(0);
	f->space = Rtos_CreateSemaphore(nr);
	f->lock = Rtos_CreateMutex();
	if (f->elem && f->event && f->space && f->lock)
		return 1;
	Fifo_Deinit(f);
	return 0;
}

void Fifo_Deinit(struct al_fifo *f)
{
	Rtos_Free(f->elem);
	if (f->event)
		Rtos_DeleteEvent(f->event);
	if (f->space)
		Rtos_DeleteSemaphore(f->space);
	if (f->lock)
		Rtos_DeleteMutex(f->lock);
	f->elem = NULL;
	f->event = f->space = f->lock = NULL;
}

int Fifo_Queue(struct al_fifo *f, void *e, uint32_t wait)
{
	int r = Rtos_GetSemaphore(f->space, wait);

	if (!r)
		return r;
	Rtos_GetMutex(f->lock);
	f->elem[f->tail] = e;
	f->tail = (f->tail + 1) % f->max;
	f->count++;
	Rtos_SetEvent(f->event);
	Rtos_ReleaseMutex(f->lock);
	return r;
}

void *Fifo_Dequeue(struct al_fifo *f, uint32_t wait)
{
	int more = 1;
	void *e;

	Rtos_GetMutex(f->lock);
	while (f->count <= 0) {
		if (f->decommitted || !more) {
			/* the event wakes one waiter: hand it on */
			if (f->decommitted)
				Rtos_SetEvent(f->event);
			Rtos_ReleaseMutex(f->lock);
			return NULL;
		}
		Rtos_ReleaseMutex(f->lock);
		more = Rtos_WaitEvent(f->event, wait);
		Rtos_GetMutex(f->lock);
	}
	e = f->elem[f->head];
	f->head = (f->head + 1) % f->max;
	f->count--;
	Rtos_ReleaseMutex(f->lock);
	Rtos_ReleaseSemaphore(f->space);
	return e;
}

void Fifo_Decommit(struct al_fifo *f)
{
	Rtos_GetMutex(f->lock);
	f->decommitted = 1;
	Rtos_SetEvent(f->event);
	Rtos_ReleaseMutex(f->lock);
}

int Fifo_GetMaxElements(struct al_fifo *f)
{
	int n;

	Rtos_GetMutex(f->lock);
	n = f->max;
	Rtos_ReleaseMutex(f->lock);
	return n - 1;
}

static void buffer_free(struct al_buffer *b)
{
	struct al_pool *p = AL_Buffer_GetUserData(b);

	Fifo_Queue(&p->fifo, b, AL_FOREVER);
}

static int pool_init(struct al_pool *p, struct al_allocator *a, uint32_t nr, uint32_t size, struct al_meta *meta)
{
	if (!p || !a)
		goto fail;
	memset(p, 0, sizeof *p);
	p->allocator = a;
	if (!Fifo_Init(&p->fifo, nr))
		goto fail;
	p->size = size;
	p->meta = meta;
	p->buf = Rtos_Malloc(nr * sizeof *p->buf);
	if (p->buf)
		return 1;
	AL_BufPool_Deinit(p);
	return 0;
fail:
	if (meta)
		meta->destroy(meta);
	return 0;
}

static int pool_add(struct al_pool *p, struct al_buffer *b)
{
	if (!b || p->nr >= Fifo_GetMaxElements(&p->fifo))
		return 0;
	AL_Buffer_SetUserData(b, p);
	p->buf[p->nr++] = b;
	return Fifo_Queue(&p->fifo, b, AL_FOREVER);
}

static void deinit(struct al_pool *p, void (*destroy)(struct al_buffer *))
{
	uint32_t i;

	for (i = 0; i < p->nr; i++)
		destroy(p->buf[i]);
	if (p->meta)
		p->meta->destroy(p->meta);
	Fifo_Deinit(&p->fifo);
	Rtos_Free(p->buf);
	memset(p, 0, sizeof *p);
}

void AL_BufPool_Deinit(struct al_pool *p) { deinit(p, AL_Buffer_Destroy); }

#ifdef CHIP_T41
void AL_sBufPool_Deinit(struct al_pool *p) { deinit(p, AL_sBuffer_Destroy); }

static struct al_buffer *new_buffer(struct al_allocator *a, const struct al_pool_config *c, struct imp_alloc *mem)
{
	if (mem)
		return AL_Buffer_Add_And_Named(a, c->size, c->ext, 0, buffer_free, c->name, mem);
	return AL_Buffer_Create_And_AllocateNamed(a, c->size, c->ext, 0, buffer_free, c->name);
}
#define DESTROY (mem ? AL_sBuffer_Destroy : AL_Buffer_Destroy)
#else
#define new_buffer(a, c, mem) AL_Buffer_Create_And_AllocateNamed(a, (c)->size, (c)->ext, 0, buffer_free, (c)->name)
#define DESTROY AL_Buffer_Destroy
#endif

/* mem: T41, NULL: memory of the allocator */
static int fill_pool(struct al_pool *p, struct al_allocator *a, struct al_pool_config *c, struct imp_alloc *mem)
{
	if (!pool_init(p, a, c->nr, c->size, c->meta))
		return 0;
	while (p->nr < c->nr) {
		struct al_buffer *b = new_buffer(a, c, mem);
		struct al_meta *m;

		if (!b)
			goto fail;
		if (c->meta) {
			m = c->meta->clone(c->meta);
			if (!m || !AL_Buffer_AddMetaData(b, m)) {
				if (m)
					m->destroy(m);
				DESTROY(b);
				goto fail;
			}
		}
		if (!pool_add(p, b)) {
			DESTROY(b);
			goto fail;
		}
	}
	return 1;
fail:
	deinit(p, DESTROY);
	return 0;
}

int AL_BufPool_Init(struct al_pool *p, struct al_allocator *a, struct al_pool_config *c) { return fill_pool(p, a, c, NULL); }
#ifdef CHIP_T41
int AL_sBufPool_Init(struct al_pool *p, struct al_allocator *a, struct al_pool_config *c, struct imp_alloc *mem)
{
	return mem && fill_pool(p, a, c, mem);
}
#endif

void AL_BufPool_Decommit(struct al_pool *p) { Fifo_Decommit(&p->fifo); }

int AL_BufPool_AddMetaData(struct al_pool *p, struct al_meta *meta)
{
	uint32_t i;

	for (i = 0; i < p->nr; i++) {
		struct al_meta *m = meta->clone(meta);

		if (!m || !AL_Buffer_AddMetaData(p->buf[i], m)) {
			if (m)
				m->destroy(m);
			return 0;
		}
	}
	return 1;
}

uint32_t AL_GetWaitMode(int mode) { return mode == AL_BUF_BLOCK ? AL_FOREVER : 0; }

struct al_buffer *AL_BufPool_GetBuffer(struct al_pool *p, int mode)
{
	struct al_buffer *b = Fifo_Dequeue(&p->fifo, AL_GetWaitMode(mode));

	if (b)
		AL_Buffer_Ref(b);
	return b;
}

void GetBufPoolConfig(struct al_pool_config *c, const char *name, struct al_meta *meta, uint32_t size, uint32_t nr, uint8_t ext)
{
	c->nr = nr;
	c->size = size;
	c->name = name;
	c->meta = meta;
	c->ext = ext;
}

#ifdef CHIP_T41
#define EP2_SIZE(ch) AL_GetAllocSizeEP2((ch)->width, (ch)->height, (ch)->profile >> 24, (ch)->cu_max)
#else
#define EP2_SIZE(ch) AL_GetAllocSizeEP2((ch)->width, (ch)->height, (ch)->profile >> 24)
#endif

struct al_pool_config GetQpBufPoolConfig(const struct al_settings *s, const struct al_settings *ch, uint32_t nr, uint8_t ext)
{
	struct al_pool_config c = { 0 };

	if (s->qp_table == 1 || s->qp_table == 2)
		GetBufPoolConfig(&c, "qp-ext", NULL, EP2_SIZE(ch), nr, ext);
	return c;
}

int ComputeYPitch(int width, uint32_t fourcc, int stride)
{
	int min = AL_EncGetMinPitch(width, AL_GetBitDepth(fourcc), AL_GetStorageMode(fourcc));

	return stride > min ? stride : min;
}

int GetCPlanePitch(int pitch, uint32_t fourcc) { return AL_IsSemiPlanar(fourcc) ? pitch : pitch / 2; }

static void add_plane(struct al_pix_config *c, int id, int pitch, int size)
{
	struct al_plane *p = &c->plane[c->nr_planes++];

	p->id = id;
	p->offset = c->size;
	p->pitch = pitch;
#ifndef CHIP_T41
	p->size = size;
#endif
	c->size += size;
}

/* height: lines from the beginning of luma to the beginning of chroma, -1: as coded */
void GetPixMapBufPollConfig(struct al_pix_config *c, const struct al_frame_info *f, int mode, uint32_t nr, int stride, int height, uint8_t ext)
{
	int pitch;

	memset(c, 0, sizeof *c);
	c->nr = nr;
	c->name = "PixBuf";
	c->dim = f->dim;
	c->fourcc = AL_GetFourCC(AL_EncGetSrcPicFormat(f->chroma, f->depth, AL_GetSrcStorageMode(mode), AL_IsSrcCompressed(mode)));
	c->ext = ext;
	pitch = ComputeYPitch(f->dim.width, c->fourcc, stride);
	if (height == -1)
		height = (f->dim.height + 7) >> 3 << 3;
	add_plane(c, 0, pitch, AL_GetAllocSizeSrc_Y(mode, pitch, height));
	add_plane(c, AL_PLANE_UV, GetCPlanePitch(pitch, c->fourcc), AL_GetAllocSizeSrc_UV(mode, pitch, height, f->chroma));
#ifndef CHIP_T41
	if (AL_IsCompressed(c->fourcc)) {
		pitch = GetFbcMapPitch(f->dim.width, AL_GetStorageMode(c->fourcc));
		add_plane(c, 2, pitch, AL_GetAllocSizeSrc_MapY(f->dim.width, f->dim.height, mode));
		add_plane(c, 3, pitch, AL_GetAllocSizeSrc_MapUV(f->dim.width, f->dim.height, mode, f->chroma));
	}
#endif
}

int PixMapBufPollInit(struct al_pool *p, struct al_allocator *a, struct al_pix_config *c)
{
	if (!pool_init(p, a, c->nr, c->size, NULL)) {
		fprintf(stderr, "AL_sBufPool_InitStructure failed\n");
		return 0;
	}
	while (p->nr < c->nr) {
		struct al_buffer *b = AL_PixMapBuffer_Create(a, buffer_free, c->dim, c->fourcc);

		if (!b) {
			fprintf(stderr, "AL_PixMapBuffer_Create failed\n");
			goto fail;
		}
		if (!AL_PixMapBuffer_Allocate_And_AddPlanes(b, c->size, c->ext, 0, c->plane, c->nr_planes, "PixMapBuf")) {
			fprintf(stderr, "AL_PixMapBuffer_Allocate_And_AddPlanes failed\n");
			AL_Buffer_Destroy(b);
			goto fail;
		}
		if (!pool_add(p, b)) {
			fprintf(stderr, "AL_sBufPool_AddBuf pPixMapBufPool %d failed\n", p->nr);
			AL_Buffer_Destroy(b);
			goto fail;
		}
	}
	return 1;
fail:
	AL_BufPool_Deinit(p);
	return 0;
}

static int max(int a, int b) { return a > b ? a : b; }

/* size 0: large enough for the largest I picture the rate control may make */
struct al_pool_config GetStreamBufPoolConfig(const struct al_settings *s, int layer, uint8_t ext, int streams, uint32_t size)
{
	const struct al_settings *ch = (const void *)((const char *)s + layer * AL_LAYER_SIZE);
	int area = ch->width * ch->height, bits = s->rc.max, bytes;
	double v = s->rc.max_size[2] * 1.2;
	struct al_pool_config c;

	streams += s->gop.nr_b;
	if (v >= s->rc.max)
		bits = v;
	v = s->rc.target * 1.5;
	if (v >= bits)
		bits = v;
	bytes = max(bits / 8 + 512 + (ch->height + 15) / 16 * 512,
		    AL_GetMitigatedMaxNalSize(ch->width, ch->height, s->pic_format >> 8 & 15, max(s->pic_format >> 4 & 15, s->pic_format & 15)));
	if (s->subframe) {
		bytes = (bytes / s->slices + 0x2000 + 31) / 32 * 32;
		streams *= s->slices;
	}
	if (area < 1920 * 1088)		/* small pictures vary more */
		bytes *= (int)(log10(1920 * 1080 / (double)area) + 1);
	bytes = (bytes + 31) >> 5 << 5;
	GetBufPoolConfig(&c, "stream", AL_StreamMetaData_Create(404), size ? size : bytes, streams, ext);
	return c;
}

struct al_frame_info GetFrameInfo(const struct al_settings *s)
{
	return (struct al_frame_info) { { s->src_width, s->src_height }, s->depth, s->pic_format >> 8 & 15 };
}
