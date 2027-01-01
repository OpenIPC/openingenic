// SPDX-License-Identifier: MIT
/* Shares the cores among the channels: one for video, one for JPEG */
#include <unistd.h>
#include "sched.h"

enum {
	/* written once, before the cores */
	REG_START = ENC_T41 ? 0x10 : 0x8010, REG_START_VALUE = ENC_T41 ? 1 : 0x1000,
	MAX_WPP_WIDTH = ENC_T41 ? 0x1000 : 0xa20,
	MIN_WPP_WIDTH = 0x88,
	JPEG_CORE = 1,
	ERR_NOT_ENOUGH_CORES = 0xa1,	/* T41 */
};

static struct channel *find_channel(struct scheduler *s, uint8_t id)
{
	return id < MAX_CHANNELS ? s->channel[id] : NULL;
}

struct channel *GetChMngrCtx(void *h, uint8_t id)
{
	return find_channel(h, id);
}

/* ---------------------------------------------------------------- cores */
static bool core_is_running(const struct core_state *c)
{
	return c->running[0] || c->running[1];
}

static bool channel_is_idle(const struct scheduler *s, const struct channel *ch)
{
	const struct core_state *c = &s->state[ch->core0];
	int i;

	for (i = 0; i < NUM_MODULES; i++)
		if (c->running[i] && c->channel[i] == ch->id)
			return false;
	return true;
}

#if ENC_T41
static const int32_t enc1_module[1] = { AVPU_ENC1 };

static void start_clock(struct core_state *c, struct channel *ch)
{
	if (!c->clock[AVPU_ENC1])
		AL_EncCore_TurnOnGC(ch->core, enc1_module, 1);
	c->clock[AVPU_ENC1] = true;
}

/* An idle core loses its clock, the JPEG core, too. */
static void stop_clocks(struct scheduler *s)
{
	int i;

	for (i = 0; i < s->num_cores + 1; i++) {
		bool stop = s->state[i].clock[AVPU_ENC1] && !core_is_running(&s->state[i]);

		AL_EncCore_TurnOffGC(&s->core[i], enc1_module, stop);
		if (stop)
			s->state[i].clock[AVPU_ENC1] = false;
	}
}
#else
static void one_module(AL_TModuleArray *m, int core, int module)
{
	m->tModules[0].iCore = core;
	m->tModules[0].iModule = module;
	m->iCount = 1;
}

static void start_clock(struct core_state *c, struct channel *ch)
{
	AL_TModuleArray m = { .iCount = 0 };

	if (!c->clock[AVPU_ENC1]) {
		one_module(&m, ch->core0, AVPU_ENC1);
		c->clock[AVPU_ENC1] = true;
	}
	AL_EncCore_TurnOnGC(ch->core, &m);
}

/* An idle video core loses its clock; the JPEG core keeps it. */
static void stop_clocks(struct scheduler *s)
{
	int i;

	for (i = 0; i < s->num_cores; i++) {
		AL_TModuleArray m = { .iCount = 0 };

		if (s->state[i].clock[AVPU_ENC1] && !core_is_running(&s->state[i])) {
			one_module(&m, i, AVPU_ENC1);
			s->state[i].clock[AVPU_ENC1] = false;
		}
		AL_EncCore_TurnOffGC(&s->core[i], &m);
	}
}
#endif

/* ---------------------------------------------------------------- work */
static void remove_channel(struct scheduler *s, struct channel *ch)
{
	void (*done)(void *) = ch->destroyed;
	void *user = ch->destroyed_user;
	uint8_t id = ch->id;

	s->state[ch->core0].free_resources += ch->resources;
	turn_remove(&s->active, id);
	s->channel[id] = NULL;
	chan_deinit(ch);
	AL_Allocator_Free(s->alloc, ch);
	turn_add(&s->free_ids, id);
	if (done)
		done(user);
}

static void remove_dead_channels(struct scheduler *s)
{
	int i;

	for (i = 0; i < MAX_CHANNELS; i++) {
		struct channel *ch = s->channel[i];

		if (ch && ch->dying && channel_is_idle(s, ch))
			remove_channel(s, ch);
	}
}

static void start_channel(struct scheduler *s, struct channel *ch)
{
	struct core_state *c = &s->state[ch->core0];

	/* its next turn comes after all others */
	turn_remove(&s->active, ch->id);
	turn_add(&s->active, ch->id);
#if ENC_T41
	AL_EncCore_Reset(ch->core);
#endif
	start_clock(c, ch);
	c->channel[AVPU_ENC1] = ch->id;
	c->running[AVPU_ENC1] = true;
	chan_encode(ch);
}

/* Starts at most one picture: the end of the round looks for more only if something has happened since. */
static void start_next(struct scheduler *s)
{
	struct turn_list turns = s->active;
	bool taken[MAX_CORES] = { false };
	int i;

	for (i = 0; i < turns.count; i++) {
		struct channel *ch = find_channel(s, turns.id[i]);

		if (!ch || taken[ch->core0] || !channel_is_idle(s, ch) || !chan_prepare(ch))
			continue;
		if (!core_is_running(&s->state[ch->core0])) {
			start_channel(s, ch);
			return;
		}
		/* this channel waits for the core, so nobody after it may have it first */
		taken[ch->core0] = true;
	}
}

/* Hands finished pictures over, without the lock: the user may call us from there. */
static void output_pictures(struct scheduler *s)
{
	struct turn_list turns;
	struct finished f;
	int i;

	Rtos_GetMutex(s->mutex);
	turns = s->active;
	for (i = 0; i < turns.count; i++) {
		struct channel *ch;

		while ((ch = find_channel(s, turns.id[i])) && chan_next_output(ch, &f)) {
			struct channel_cb cb = ch->cb;

			Rtos_ReleaseMutex(s->mutex);
			cb.end(cb.end_user, f.eos ? NULL : &f.status, f.stream_user);
			Rtos_GetMutex(s->mutex);
		}
	}
	Rtos_ReleaseMutex(s->mutex);
}

/* One thread at a time does the work; the others only leave word that there is more. */
static void process(struct scheduler *s)
{
	Rtos_GetMutex(s->mutex);
	s->again = true;
	if (s->busy) {
		Rtos_ReleaseMutex(s->mutex);
		return;
	}
	s->busy = true;
	while (s->again) {
		s->again = false;
#if ENC_T31
		Rtos_ReleaseMutex(s->mutex);
		output_pictures(s);
		Rtos_GetMutex(s->mutex);
#endif
		stop_clocks(s);
		remove_dead_channels(s);
		start_next(s);
		Rtos_ReleaseMutex(s->mutex);
		output_pictures(s);
		Rtos_GetMutex(s->mutex);
	}
	s->busy = false;
	Rtos_ReleaseMutex(s->mutex);
}

/* ---------------------------------------------------------------- interrupts */
static void core_done(void *user, uint8_t core)
{
	struct scheduler *s = user;

	Rtos_GetMutex(s->mutex);
	s->state[core].channel[AVPU_ENC1] = NO_CHANNEL;
	s->state[core].running[AVPU_ENC1] = false;
	Rtos_ReleaseMutex(s->mutex);
	process(s);
}

/* The channel of a running core is not removed, so it is safe to use without the lock. */
static void end_of_core(void *user, uint8_t core, int pass)
{
	struct scheduler *s = user;
	struct channel *ch = NULL;

	if (core >= MAX_CORES || pass >= NUM_MODULES)
		return;
	Rtos_GetMutex(s->mutex);
	if (s->state[core].running[pass])
		ch = find_channel(s, s->state[core].channel[pass]);
	Rtos_ReleaseMutex(s->mutex);
	if (ch && !chan_end_encoding(ch))
		process(s);
}

/* ---------------------------------------------------------------- creation */
static void init_state(struct core_state *c, const AL_CoreConstraint *limit)
{
	memset(c, 0, sizeof(*c));
	memset(c->channel, NO_CHANNEL, sizeof(c->channel));
#if ENC_T41
	c->free_resources = limit->iResources;
	c->max_width = limit->iMaxWidth;
#else
	c->free_resources = limit->resources;
	c->max_width = limit->maxWidth;
#endif
}

bool scheduler_init(struct scheduler *s, AL_TAllocator *a, AL_TAllocator *dma, AL_TIpCtrl *ip, int num_cores,
		    uint32_t frequency)
{
	const AL_TEncCoreCallBack cb = { end_of_core, s };
	AL_CoreConstraint limit;
	int i;

	assert(ip && a && dma && num_cores < MAX_CORES);
	memset(s, 0, sizeof(*s));
	s->num_cores = num_cores;
	s->frequency = frequency;
	s->ip = ip;
	s->alloc = a;
	s->dma = dma;
	s->mutex = Rtos_CreateMutex();
	s->core_mutex = Rtos_CreateMutex();
	if (!s->mutex || !s->core_mutex) {
		Rtos_DeleteMutex(s->mutex);
		Rtos_DeleteMutex(s->core_mutex);
		return false;
	}
	for (i = 0; i < MAX_CHANNELS; i++)
		turn_add(&s->free_ids, i);
	AL_BitStreamLite_Init(&s->bs, s->bs_buf, sizeof(s->bs_buf));
	ip->vtable->pfnWriteRegister(ip, REG_START, REG_START_VALUE);

	AL_CoreConstraintEnc_Init(&limit, frequency, AL_CODEC_AVC);
	for (i = 0; i < num_cores; i++) {
		init_state(&s->state[i], &limit);
		AL_EncCore_Init(&s->core[i], &cb, ip, i, &s->core_mutex);
	}
	AL_CoreConstraintEnc_Init(&limit, frequency, AL_CODEC_JPEG);
	init_state(&s->state[num_cores], &limit);
	AL_EncJpegCore_Init(&s->core[num_cores], &cb, ip, num_cores, num_cores, &s->core_mutex);
	return true;
}

/* The thread that removed the last channel may still be on its way out of process(). */
static void wait_until_unused(struct scheduler *s)
{
	bool busy;

	do {
		Rtos_GetMutex(s->mutex);
		busy = s->busy;
		Rtos_ReleaseMutex(s->mutex);
		if (busy)
			usleep(1000);
	} while (busy);
}

void scheduler_deinit(struct scheduler *s)
{
	int i;

	wait_until_unused(s);
	AL_BitStreamLite_Deinit(&s->bs);
	for (i = 0; i < s->num_cores + ENC_T41; i++)	/* T41: that for JPEG, too */
		AL_EncCore_Deinit(&s->core[i]);
	Rtos_DeleteMutex(s->core_mutex);
	Rtos_DeleteMutex(s->mutex);
}

/* Entropy coding by rows needs at least one row per slice and is limited in width. */
static bool wpp_fits(const AL_TEncChanParam *p)
{
	int lcu = AL_IS_AVC(p->eProfile) ? 16 : AL_IS_HEVC(p->eProfile) ? 32 : 64;

	return p->uEncWidth >= MIN_WPP_WIDTH && p->uNumSlices * lcu <= p->uEncHeight;
}

/* Finds a core for the channel; the number of cores it would need is a matter of its size and rate. */
static AL_ERR choose_core(struct scheduler *s, AL_TEncChanParam *p, uint8_t *core0, uint32_t *resources)
{
	uint32_t codec = AL_GET_CODEC(p->eProfile);
	const struct core_state *c;
	AL_CoreConstraint limit;
	int needed, num_cores;
	AL_ERR err;

	AL_CoreConstraintEnc_Init(&limit, s->frequency, codec);
	needed = AL_CoreConstraintEnc_GetExpectedNumberOfCores(&limit, p);
	num_cores = p->uNumCore ? p->uNumCore : needed;
	if (ENC_T41 && (num_cores != 1 || needed != 1))
		return ERR_NOT_ENOUGH_CORES;
	p->uNumCore = 1;
	err = chan_check_param(p);
	if (AL_IS_ERROR_CODE(err))
		return err;
	*core0 = codec == AL_CODEC_JPEG ? JPEG_CORE : 0;
	c = &s->state[*core0];
#if ENC_T41
	*resources = AL_CoreConstraintEnc_GetResources(&limit, p->eEncOptions, p->uEncWidth, p->uEncHeight,
						       AL_GET_CHROMA_MODE(p->ePicFormat), p->tRCParam.uFrameRate,
						       p->tRCParam.uClkRatio, p->uNumCore);
#else
	*resources = AL_CoreConstraintEnc_GetResources(&limit, codec, p->uEncWidth, p->uEncHeight,
						       p->tRCParam.uFrameRate, p->tRCParam.uClkRatio);
#endif
	if (c->free_resources < (int)*resources || p->uEncWidth > c->max_width || num_cores > 1 ||
	    (p->eEncTools & AL_OPT_WPP && p->uEncWidth > MAX_WPP_WIDTH))
		return AL_ERR_CHAN_CREATION_RESOURCE_UNAVAILABLE;
	if (p->eEncTools & AL_OPT_WPP && !wpp_fits(p))
		return AL_ERR_CHAN_CREATION_LOAD_DISTRIBUTION;
	return err;
}

/* the number of the channel or -1 */
int scheduler_create_channel(struct scheduler *s, AL_TEncChanParam *p, const void *ep1, const struct channel_cb *cb,
			     AL_TAllocator *dma, AL_ERR *err)
{
	struct channel_cb chan_cb = *cb;
	struct channel *ch = NULL;
	uint32_t resources;
	uint8_t core0;
	int id = -1;

	Rtos_GetMutex(s->mutex);
	*err = choose_core(s, p, &core0, &resources);
	if (AL_IS_ERROR_CODE(*err))
		goto out;
	if (!s->free_ids.count) {
		*err = AL_ERR_CHAN_CREATION_NO_CHANNEL_AVAILABLE;
		goto out;
	}
	ch = AL_Allocator_Alloc(s->alloc, sizeof(*ch));
	if (!ch) {
		*err = AL_ERR_NO_MEMORY;
		goto out;
	}
	memset(ch, 0, sizeof(*ch));
	ch->bs = &s->bs;
	chan_cb.core_done = core_done;
	chan_cb.sched = s;
	if (!chan_init(ch, p, &s->core[core0], core0, s->free_ids.id[0], resources, s->alloc, dma, &chan_cb, ep1)) {
		AL_Allocator_Free(s->alloc, ch);
		*err = AL_ERROR;
		goto out;
	}
	id = ch->id;
	turn_remove(&s->free_ids, id);
	s->channel[id] = ch;
	s->state[core0].free_resources -= resources;
	turn_add(&s->active, id);
out:
	Rtos_ReleaseMutex(s->mutex);
	return id;
}

/* ---------------------------------------------------------------- requests of the user */
/* done() is called when the core no longer works for the channel and all is freed */
void scheduler_destroy_channel(struct scheduler *s, uint8_t id, void (*done)(void *), void *user)
{
	struct channel *ch;

	Rtos_GetMutex(s->mutex);
	ch = find_channel(s, id);
	if (ch)
		chan_schedule_destroy(ch, done, user);
	Rtos_ReleaseMutex(s->mutex);
	if (ch)
		process(s);
}

void scheduler_put_stream(struct scheduler *s, uint8_t id, AL_PADDR phys, AL_VADDR virt, int size, int offset,
			  uint64_t user, AL_VADDR mv_out)
{
	struct channel *ch;
	bool ok;

	Rtos_GetMutex(s->mutex);
	ch = find_channel(s, id);
	ok = ch && chan_put_stream(ch, phys, virt, size, offset, user, mv_out);
	Rtos_ReleaseMutex(s->mutex);
	if (ok)
		process(s);
}

bool scheduler_encode(struct scheduler *s, uint8_t id, const AL_TEncInfo *info, const AL_TEncRequestInfo *cmd,
		      const AL_TEncPicBufAddrs *addrs)
{
	struct channel *ch;
	bool ok;

	Rtos_GetMutex(s->mutex);
	ch = find_channel(s, id);
	ok = ch && chan_put_frame(ch, info, cmd, addrs);
	Rtos_ReleaseMutex(s->mutex);
	if (ch)
		process(s);
	return ok;
}
