// SPDX-License-Identifier: MIT
/* The scheduler as the front end of the encoder sees it: handles of channels and their memory */
#include "sched.h"

int AllocatorPoolGetPoolId(AL_TAllocator *a);

enum { NUM_CORES = 1, CORE_FREQUENCY = ENC_T31 ? 800000000 : 1200000000 };

struct cpu_scheduler {
	TScheduler base;
	struct scheduler s;		/* the glue below IMP_Encoder finds it at 4 */
};
ENC_OFF(struct cpu_scheduler, s, 4);

struct chan_handle {
	int32_t id;			/* first: read by the front end */
	struct cpu_scheduler *sched;
	AL_EVENT destroyed;
	AL_MUTEX mutex;			/* of the callback */
	AL_TISchedulerCallBacks cb;
	int pool;			/* memory pool the buffers came from */
	AL_HANDLE buffer[MAX_REC + MAX_INTERM];
	int num_buffers;
};

static void end_encoding(void *user, AL_TEncPicStatus *status, uint64_t stream_user)
{
	struct chan_handle *h = user;

	Rtos_GetMutex(h->mutex);
	if (h->cb.pfnEndEncodingCallBack)
		h->cb.pfnEndEncodingCallBack(h->cb.pEndEncodingCBParam, status, stream_user);
	Rtos_ReleaseMutex(h->mutex);
}

static void channel_gone(void *user)
{
	Rtos_SetEvent(user);
}

static void free_buffers(struct chan_handle *h)
{
	AL_TAllocator *a = AL_DmaAlloc_GetAllocator(h->pool);
	int i;

	for (i = 0; i < h->num_buffers; i++)
		AL_Allocator_Free(a, h->buffer[i]);
	h->num_buffers = 0;
}

static bool alloc_buffers(struct chan_handle *h, AL_TAllocator *dma, int count, size_t size, const char *name)
{
	while (count--) {
		AL_HANDLE b;

		if (h->num_buffers == MAX_REC + MAX_INTERM)
			return false;
		b = AL_Allocator_AllocNamed(dma, size, name);
		if (!b)
			return false;
		h->buffer[h->num_buffers++] = b;
	}
	return true;
}

static bool give_buffers(struct chan_handle *h, AL_TAllocator *dma, const void *ep1)
{
	struct channel *ch = h->sched->s.channel[h->id];
	AL_TAllocator *map = h->sched->s.dma;
	struct channel_buffers need;
	int i;

	chan_buffers(ch, &need);
	if (!alloc_buffers(h, dma, need.num_rec, need.rec_size, "ref + rec + mv") ||
	    !alloc_buffers(h, dma, need.num_interm, need.interm_size, "interm"))
		return false;
	for (i = 0; i < h->num_buffers; i++) {
		AL_PADDR phys = AL_Allocator_GetPhysicalAddr(map, h->buffer[i]);
		AL_VADDR virt = AL_Allocator_GetVirtualAddr(map, h->buffer[i]);

		if (i < need.num_rec ? !ref_mngr_add(&ch->ref, phys, virt, need.rec_size)
				     : !interm_add(&ch->interm, phys, virt, ep1))
			return false;
	}
	return true;
}

static bool destroy_handle(struct chan_handle *h)
{
	bool ret;

	scheduler_destroy_channel(&h->sched->s, h->id, channel_gone, h->destroyed);
	ret = Rtos_WaitEvent(h->destroyed, AL_WAIT_FOREVER);
	Rtos_GetMutex(h->mutex);
	h->cb.pfnEndEncodingCallBack = NULL;
	Rtos_ReleaseMutex(h->mutex);
	Rtos_DeleteEvent(h->destroyed);
	Rtos_DeleteMutex(h->mutex);
	free_buffers(h);
	Rtos_Free(h);
	return ret;
}

static AL_ERR cpu_create_channel(AL_HANDLE *handle, TScheduler *base, TMemDesc *param, TMemDesc *ep1,
#if ENC_T41
				 AL_HANDLE rc_plugin,
#endif
				 AL_TISchedulerCallBacks *cb)
{
	AL_TEncChanParam *p = (AL_TEncChanParam *)param->pVirtualAddr;
	const void *tables = ep1->pVirtualAddr;
	struct channel_cb chan_cb = { .end = end_encoding };
	AL_ERR err = AL_ERR_NO_MEMORY;
	struct chan_handle *h;

	*handle = NULL;
	h = Rtos_Malloc(sizeof(*h));
	if (!h)
		return err;
	memset(h, 0, sizeof(*h));
	h->sched = (struct cpu_scheduler *)base;
	h->pool = AllocatorPoolGetPoolId(param->pAllocator);
	h->cb = *cb;
	h->destroyed = Rtos_CreateEvent(false);
	if (!h->destroyed)
		goto no_event;
	h->mutex = Rtos_CreateMutex();
	if (!h->mutex)
		goto no_mutex;
	chan_cb.end_user = h;
	h->id = scheduler_create_channel(&h->sched->s, p, tables, &chan_cb, param->pAllocator, &err);
	if (h->id < 0)
		goto no_channel;
	if (!give_buffers(h, param->pAllocator, tables)) {
		/* the original left the channel in the scheduler */
		destroy_handle(h);
		return AL_ERR_NO_MEMORY;
	}
	*handle = h;
	return err;

no_channel:
	Rtos_DeleteMutex(h->mutex);
no_mutex:
	Rtos_DeleteEvent(h->destroyed);
no_event:
	Rtos_Free(h);
	return err;
}

static bool cpu_destroy_channel(TScheduler *base, AL_HANDLE handle)
{
	return handle && destroy_handle(handle);
}

static bool cpu_encode(TScheduler *base, AL_HANDLE handle, AL_TEncInfo *info, AL_TEncRequestInfo *cmd,
		       AL_TEncPicBufAddrs *addrs)
{
	struct chan_handle *h = handle;

	return h && scheduler_encode(&h->sched->s, h->id, info, cmd, addrs);
}

static void cpu_put_stream(TScheduler *base, AL_HANDLE handle, AL_TBuffer *b, uint64_t user, uint32_t offset)
{
	const AL_TRateCtrlMetaData *meta = (void *)AL_Buffer_GetMetaData(b, AL_META_TYPE_RATECTRL);
	struct chan_handle *h = handle;

	scheduler_put_stream(&h->sched->s, h->id, AL_Buffer_GetPhysicalAddress(b), AL_Buffer_GetData(b),
			     AL_Buffer_GetSize(b), offset, user, meta ? AL_Buffer_GetData(meta->pMVBuf) : NULL);
}

/* Reconstructed pictures and traces have no way out of IMP_Encoder; the front end checks that it can set a trace. */
static bool cpu_rec_picture(TScheduler *base, AL_HANDLE handle, AL_TRecPic *rec)
{
	return false;
}

#if !ENC_T41
static bool cpu_set_trace(TScheduler *base, AL_HANDLE handle, AL_TraceCallBack cb, void *user)
{
	return handle != NULL;
}
#endif

static void cpu_destroy(TScheduler *base)
{
	struct cpu_scheduler *c = (struct cpu_scheduler *)base;

	scheduler_deinit(&c->s);
	Rtos_Free(c);
}

SCHED_API TScheduler *AL_SchedulerCpu_Create(void *ip, AL_TAllocator *dma)
{
	static const TSchedulerVtable vtable = {
		.destroy = cpu_destroy,
		.createChannel = cpu_create_channel,
		.destroyChannel = cpu_destroy_channel,
		.encodeOneFrame = cpu_encode,
		.putStreamBuffer = cpu_put_stream,
		.getRecPicture = cpu_rec_picture,
		.releaseRecPicture = cpu_rec_picture,
#if !ENC_T41
		.setTraceCallBack = cpu_set_trace,
#endif
	};
	struct cpu_scheduler *c = Rtos_Malloc(sizeof(*c));

	if (!c)
		return NULL;
	if (!scheduler_init(&c->s, AL_GetDefaultAllocator(), dma, ip, NUM_CORES, CORE_FREQUENCY)) {
		Rtos_Free(c);
		return NULL;
	}
	c->base.vtable = &vtable;
	return &c->base;
}

SCHED_API void AL_SchedulerCpu_Destroy(TScheduler *s)
{
	cpu_destroy(s);
}
