/* SPDX-License-Identifier: MIT */
#ifndef BUFPOOL_H
#define BUFPOOL_H
#include "al.h"

struct al_fifo {
	uint32_t max, tail, head;	/* one more than the elements it holds */
	void **elem;			/* 0c */
	void *lock, *event;		/* 10 14 */
	int count;			/* 18 */
	uint8_t decommitted;		/* 1c nobody waits any more */
	void *space;			/* 20 semaphore */
};
SIZE(struct al_fifo, 0x24);

struct al_pool {
	struct al_allocator *allocator;
	struct al_buffer **buf;
	uint32_t nr, size;		/* 08 0c */
	struct al_meta *meta;		/* 10 cloned for each buffer */
	struct al_fifo fifo;		/* 14 free buffers */
};
SIZE(struct al_pool, 0x38);

struct al_pool_config { uint32_t nr, size; const char *name; struct al_meta *meta; uint8_t ext; };
SIZE(struct al_pool_config, 0x14);

struct al_pix_config {
	uint32_t nr;
	const char *name;
	struct al_dim dim;		/* 08 */
	uint32_t fourcc;		/* 10 */
	uint8_t ext, r15[3];		/* 14 */
	struct al_plane plane[8];	/* 18 */
	int nr_planes, size;		/* 98 9c; T41 78 7c */
};
SIZE(struct al_pix_config, AL_T41 ? 0x80 : 0xa0);

struct al_frame_info { struct al_dim dim; uint8_t depth; int chroma; };

int Fifo_Init(struct al_fifo *, int nr);
void Fifo_Deinit(struct al_fifo *);
int Fifo_Queue(struct al_fifo *, void *, uint32_t wait);
void *Fifo_Dequeue(struct al_fifo *, uint32_t wait);
void Fifo_Decommit(struct al_fifo *);
int Fifo_GetMaxElements(struct al_fifo *);

enum { AL_BUF_BLOCK, AL_BUF_NONBLOCK };
int AL_BufPool_Init(struct al_pool *, struct al_allocator *, struct al_pool_config *);
void AL_BufPool_Deinit(struct al_pool *);
int AL_sBufPool_Init(struct al_pool *, struct al_allocator *, struct al_pool_config *, struct imp_alloc *);	/* T41: in given memory */
void AL_sBufPool_Deinit(struct al_pool *);
void AL_BufPool_Decommit(struct al_pool *);
struct al_buffer *AL_BufPool_GetBuffer(struct al_pool *, int mode);
int AL_BufPool_AddMetaData(struct al_pool *, struct al_meta *);
uint32_t AL_GetWaitMode(int mode);

void GetBufPoolConfig(struct al_pool_config *, const char *name, struct al_meta *, uint32_t size, uint32_t nr, uint8_t ext);
struct al_pool_config GetQpBufPoolConfig(const struct al_settings *, const struct al_settings *channel, uint32_t nr, uint8_t ext);
struct al_pool_config GetStreamBufPoolConfig(const struct al_settings *, int layer, uint8_t ext, int streams, uint32_t size);
void GetPixMapBufPollConfig(struct al_pix_config *, const struct al_frame_info *, int mode, uint32_t nr, int stride, int height, uint8_t ext);
int PixMapBufPollInit(struct al_pool *, struct al_allocator *, struct al_pix_config *);
struct al_frame_info GetFrameInfo(const struct al_settings *);
int ComputeYPitch(int width, uint32_t fourcc, int stride);
int GetCPlanePitch(int pitch, uint32_t fourcc);
#endif
