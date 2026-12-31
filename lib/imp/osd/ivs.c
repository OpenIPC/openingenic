/* SPDX-License-Identifier: MIT
 * Intelligent video: gives the frames that pass a group to the application's algorithms.
 *
 * Each channel has an algorithm (IMPIVSInterface) and a thread.  The group's thread calls
 * preProcessSync() and hands the frame over, the channel's thread calls processAsync().  Before T40 that
 * function gives the frame back with IMP_IVS_ReleaseData(), on T40 and T41 the thread does it and
 * IMP_IVS_ReleaseData() has no effect.  A channel that is still busy misses the frame. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/prctl.h>
#include "osd_chip.h"

#define TAG "IVS"
#define DEV_IVS 3
enum { NR_IVS_CHN = 64, NR_IVS_GRP = 1 };
#if defined CHIP_T40 || defined CHIP_T41
#define THREAD_RELEASES 1
#else
#define THREAD_RELEASES 0
#endif

int VBMLockFrameByVaddr(uint32_t);
int VBMUnlockFrameByVaddr(uint32_t);

struct ivs_channel {
	sem_t start;			/* frame is set */
	sem_t idle;			/* 1: the thread can take a frame */
	sem_t result;
	int enabled;
	IMPIVSInterface *algo;		/* NULL: channel does not exist */
	int new_param;			/* call setParam() before the next frame */
	int grp;			/* -1: none */
	struct vbm_frame *frame;
	pthread_t thread;
};

struct ivs {
	struct device *device;
	struct ivs_channel chn[NR_IVS_CHN];
	pthread_mutex_t lock;		/* channels against the group's thread; recursive for the callbacks */
};

static struct ivs *givs;

/* ------------------------------ threads ------------------------------ */
static void drop_frame(void *p)
{
	struct ivs_channel *c = p;

	if (c->frame)
		VBMUnlockFrameByVaddr(c->frame->vaddr);
	c->frame = NULL;
}

static void *ivs_thread(void *arg)
{
	int n = (int)(intptr_t)arg, r;
	struct ivs_channel *c = &givs->chn[n];
	char name[32];

	snprintf(name, sizeof name, "IVS(%d)-%s", n, "ivs_processing");
	prctl(PR_SET_NAME, name);
	/* IMP_IVS_DestroyChn() ends the thread only while it waits */
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
	for (;;) {
		pthread_cleanup_push(drop_frame, c);
		pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
		while (sem_wait(&c->start) < 0)
			;
		pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
		pthread_cleanup_pop(0);
		r = 0;
		if (c->algo->processAsync)
			r = c->algo->processAsync(c->algo, (IMPFrameInfo *)c->frame);
		if (THREAD_RELEASES || !c->algo->processAsync)
			VBMUnlockFrameByVaddr(c->frame->vaddr);
		c->frame = NULL;
		if (r < 0)	/* the original ends the thread here, and the channel never gets a frame again */
			LOGE(TAG, "%s(%d): chnNum=%d ivs process failed\n", "ivs_processing", __LINE__, n);
		if (!r)
			sem_post(&c->result);
		sem_post(&c->idle);
	}
	return NULL;
}

static void give_frame(struct ivs_channel *c, int n, struct vbm_frame *f)
{
	IMPIVSInterface *a = c->algo;

	if (sem_trywait(&c->idle) < 0)
		return;
	if (c->new_param) {
		c->new_param = 0;
		if (a->setParam)
			a->setParam(a, a->param);
	}
	if (a->preProcessSync && a->preProcessSync(a, (IMPFrameInfo *)f) < 0) {
		LOGE(TAG, "ivs chn[%d] PreprocessSync failed\n", n);
		sem_post(&c->idle);	/* the original leaves the channel busy for ever */
		return;
	}
	VBMLockFrameByVaddr(f->vaddr);
	c->frame = f;
	sem_post(&c->start);
}

static void unlock(void *l) { pthread_mutex_unlock(l); }

static int ivs_update(struct group *g, struct vbm_frame *f)
{
	struct ivs *v = (struct ivs *)g->device->priv;
	int i;

	for (i = 0; i < NR_IVS_CHN; i++) {
		struct ivs_channel *c = &v->chn[i];

		pthread_mutex_lock(&v->lock);
		pthread_cleanup_push(unlock, &v->lock);
		if (c->algo && c->grp == g->id && c->enabled)
			give_frame(c, i, f);
		pthread_cleanup_pop(1);
	}
	for (i = 0; i < g->nr_outputs && i < NR_OUTPUTS; i++)
		g->output[i] = f;
	return 0;
}

/* ------------------------------ start and end ------------------------------ */
int IVSInit(void)
{
	struct device *d = alloc_device("IVS", sizeof(struct ivs));
	pthread_mutexattr_t at;
	struct ivs *v;
	int i;

	if (!d) {
		LOGE(TAG, "alloc_device() error\n");
		LOGE(TAG, "ivs_create_dev failed\n");
		return -1;
	}
	d->id = DEV_IVS;
	d->nr_groups = NR_IVS_GRP;
	v = (struct ivs *)d->priv;
	v->device = d;
	pthread_mutexattr_init(&at);
	pthread_mutexattr_settype(&at, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&v->lock, &at);
	pthread_mutexattr_destroy(&at);
	for (i = 0; i < NR_IVS_CHN; i++)
		v->chn[i].grp = -1;
	givs = v;
	return 0;
}

static void end_thread(struct ivs_channel *c)
{
	pthread_mutex_lock(&givs->lock);
	c->enabled = 0;
	pthread_mutex_unlock(&givs->lock);
	pthread_cancel(c->thread);
	pthread_join(c->thread, NULL);
}

int IVSExit(void)
{
	int i;

	if (!givs)
		return 0;
	/* The threads of channels nobody destroyed would go on with freed memory.  Their algorithms belong
	 * to the application, which may have freed them already. */
	for (i = 0; i < NR_IVS_CHN; i++)
		if (givs->chn[i].algo)
			end_thread(&givs->chn[i]);
	free_device(givs->device);
	givs = NULL;
	return 0;
}

/* ------------------------------ groups ------------------------------ */
static int bad_group(int grp, const char *func)
{
	if ((unsigned)grp >= 2) {
		LOGE(TAG, "GrpNum is error !\n");
		return 1;
	}
	if (!givs) {
		LOGE(TAG, "%s: IVS may not init\n", func);
		return 1;
	}
	return 0;
}

int IMP_IVS_CreateGroup(int grp)
{
	struct device *d;
	struct group *g;
	char name[0x30];

	if (bad_group(grp, __func__))
		return -1;
	d = givs->device;
	if (grp >= d->nr_groups) {
		LOGE(TAG, "Invalid group num%d\n", grp);
		goto fail;
	}
	if (d->group[grp]) {
		LOGV(TAG, "IMP_IVS_CreateGroup(%d) had been used !\n", grp);
		return 0;
	}
	snprintf(name, sizeof name, "%s-%d", d->name, grp);
	g = create_group(DEV_IVS, grp, name, ivs_update);
	if (!g)
		goto fail;
	g->device = d;
	g->nr_outputs = 1;
	d->group[grp] = g;
	return 0;
fail:
	LOGE(TAG, "ivs_create_group(%d) error !", grp);
	return -1;
}

int IMP_IVS_DestroyGroup(int grp)
{
	struct device *d;

	if (bad_group(grp, __func__))
		return -1;
	d = givs->device;
	if (grp >= d->nr_groups || !d->group[grp]) {
		LOGV(TAG, "IMP_IVS_CreateGroup(%d) had been not used !\n", grp);
		return 0;
	}
	destroy_group(d->group[grp], DEV_IVS);
	d->group[grp] = NULL;
	return 0;
}

/* ------------------------------ channels ------------------------------ */
static struct ivs_channel *get_chn(int n)
{
	if ((unsigned)n >= NR_IVS_CHN) {	/* the original lets 64 pass */
		LOGE(TAG, "ChnNum is error !\n");
		return NULL;
	}
	if (!givs) {
		LOGE(TAG, "ivs_create_group error !\n");
		return NULL;
	}
	return &givs->chn[n];
}

static struct ivs_channel *used_chn(int n, const char *func)
{
	struct ivs_channel *c = get_chn(n);

	if (c && !c->algo) {
		LOGE(TAG, "%s:not init IMP_IVS_CreateChn!\n", func);
		return NULL;
	}
	return c;
}
#define USED_CHN(n) used_chn(n, __func__)

int IMP_IVS_CreateChn(int n, IMPIVSInterface *a)
{
	struct ivs_channel *c = get_chn(n);

	if (!c)
		return -1;
	if (!a) {
		LOGE(TAG, "IMPIVSInterface is error, handler is null!\n");
		return -1;
	}
	if (!a->param != !a->paramSize) {
		LOGE(TAG, "IMPIVSInterface is error, param(%p) not match paramSize(%d)\n", a->param, a->paramSize);
		return -1;
	}
	if (!a->preProcessSync && !a->processAsync) {
		LOGE(TAG, "IMPIVSInterface is error, preProcessSync(%p) and processAsync(%p) must be used at lest one\n",
			a->preProcessSync, a->processAsync);
		return -1;
	}
	if (c->algo) {
		LOGE(TAG, "IMP_IVS_CreateChn(%d) has been used !\n", n);
		return -1;
	}
	sem_init(&c->start, 0, 0);
	sem_init(&c->idle, 0, 1);
	sem_init(&c->result, 0, 0);
	c->enabled = 0;
	c->new_param = 0;
	c->frame = NULL;
	if (a->init && a->init(a) < 0) {
		LOGE(TAG, "ivs->chn[%d].handler->init failed\n", n);
		goto fail;
	}
	c->algo = a;
	if (pthread_create(&c->thread, NULL, ivs_thread, (void *)(intptr_t)n)) {
		LOGE(TAG, "pthread_create(%d) error !", n);
		c->algo = NULL;
		if (a->exit)
			a->exit(a);
		goto fail;
	}
	return 0;
fail:
	sem_destroy(&c->result);
	sem_destroy(&c->idle);
	sem_destroy(&c->start);
	return -1;
}

int IMP_IVS_DestroyChn(int n)
{
	struct ivs_channel *c = get_chn(n);
	IMPIVSInterface *a;

	if (!c)
		return -1;
	if (!c->algo) {		/* the original cancels thread -1 and calls through NULL */
		LOGE(TAG, "IMP_IVS_DestroyChn(%d) has been not used !\n", n);
		return -1;
	}
	end_thread(c);
	pthread_mutex_lock(&givs->lock);
	a = c->algo;
	c->algo = NULL;
	pthread_mutex_unlock(&givs->lock);
	if (a->exit)
		a->exit(a);
	sem_destroy(&c->result);
	sem_destroy(&c->idle);
	sem_destroy(&c->start);
	return 0;
}

int IMP_IVS_RegisterChn(int grp, int n)
{
	struct ivs_channel *c;

	if ((unsigned)grp >= 2) {
		LOGE(TAG, "GrpNum is error !\n");
		return -1;
	}
	if (!(c = USED_CHN(n)))
		return -1;
	if (c->grp != -1)
		LOGV(TAG, "IMP_IVS_RegisterChn(%d,%d) has been used !\n", grp, n);
	pthread_mutex_lock(&givs->lock);
	c->grp = grp;
	pthread_mutex_unlock(&givs->lock);
	return 0;
}

int IMP_IVS_UnRegisterChn(int n)
{
	struct ivs_channel *c = USED_CHN(n);

	if (!c)
		return -1;
	if (c->grp == -1)
		LOGV(TAG, "IMP_IVS_UnRegisterChn(%d) has been not used !\n", n);
	pthread_mutex_lock(&givs->lock);
	c->grp = -1;
	pthread_mutex_unlock(&givs->lock);
	return 0;
}

int IMP_IVS_StartRecvPic(int n)
{
	struct ivs_channel *c = USED_CHN(n);

	if (!c)
		return -1;
	if (c->enabled)
		LOGV(TAG, "IMP_IVS_StartRecvPic(%d) has been used !\n", n);
	pthread_mutex_lock(&givs->lock);
	c->enabled = 1;
	pthread_mutex_unlock(&givs->lock);
	return 0;
}

int IMP_IVS_StopRecvPic(int n)
{
	struct ivs_channel *c = USED_CHN(n);
	int i, idle;

	if (!c)
		return -1;
	if (!c->enabled)
		LOGV(TAG, "IMP_IVS_StopRecvPic(%d) has been not used !\n", n);
	pthread_mutex_lock(&givs->lock);
	c->enabled = 0;
	pthread_mutex_unlock(&givs->lock);
	if (!c->algo->flushFrame)
		return 0;
	/* flushFrame() must not meet processAsync() */
	for (i = 0; i < 100; i++) {
		sem_getvalue(&c->idle, &idle);
		if (idle > 0) {
			c->algo->flushFrame(c->algo);
			return 0;
		}
		usleep(10000);
	}
	LOGW(TAG, "IMP_IVS_StopRecvPic(%d) hasn't sync the sem_process_end signal, force stoped\n", n);
	return 0;
}

/* ------------------------------ results ------------------------------ */
int IMP_IVS_PollingResult(int n, int ms)
{
	struct ivs_channel *c = USED_CHN(n);
	struct timespec t;
	int r;

	if (!c)
		return -1;
	if (!ms)
		return sem_trywait(&c->result);
	if (ms < 0) {		/* IMP_IVS_DEFAULT_TIMEOUTMS */
		t.tv_sec = time(NULL) + 10;
		t.tv_nsec = 0;
	} else {
		clock_gettime(CLOCK_REALTIME, &t);
		t.tv_sec += ms / 1000;
		t.tv_nsec += ms % 1000 * 1000000;
		if (t.tv_nsec >= 1000000000) {
			t.tv_nsec -= 1000000000;
			t.tv_sec++;
		}
	}
	r = sem_timedwait(&c->result, &t);
	if (r < 0)
		LOGE(TAG, "%s(%d):sem_timedwait() error [%s], ms=%d!\n", __func__, __LINE__, strerror(errno), ms);
	return r;
}

int IMP_IVS_GetResult(int n, void **result)
{
	struct ivs_channel *c = USED_CHN(n);

	if (!c)
		return -1;
	if (c->algo->getResult && c->algo->getResult(c->algo, result) >= 0)
		return 0;
	LOGE(TAG, "handler->getResult(%p) failed!\n", c->algo->getResult);
	return -1;
}

int IMP_IVS_ReleaseResult(int n, void *result)
{
	struct ivs_channel *c = USED_CHN(n);

	if (!c)
		return -1;
	if (c->algo->releaseResult && c->algo->releaseResult(c->algo, result) >= 0)
		return 0;
	LOGE(TAG, "handler->releaseResult(%p) failed!\n", c->algo->releaseResult);
	return -1;
}

int IMP_IVS_ReleaseData(void *vaddr)
{
	return THREAD_RELEASES ? 0 : VBMUnlockFrameByVaddr((uint32_t)(uintptr_t)vaddr);
}

int IMP_IVS_GetParam(int n, void *param)
{
	struct ivs_channel *c;
	int r = -1;

	if (!param) {
		LOGE(TAG, "param is NULL!\n");
		return -1;
	}
	if (!(c = USED_CHN(n)))
		return -1;
	pthread_mutex_lock(&givs->lock);
	if (c->algo->getParam)
		r = c->algo->getParam(c->algo, param);
	pthread_mutex_unlock(&givs->lock);
	return r;
}

/* The group's thread calls setParam() with it before the next frame. */
int IMP_IVS_SetParam(int n, void *param)
{
	struct ivs_channel *c;

	if (!param) {
		LOGE(TAG, "param is NULL!\n");
		return -1;
	}
	if (!(c = USED_CHN(n)))
		return -1;
	if (!c->algo->param || !c->algo->paramSize)
		return 0;
	pthread_mutex_lock(&givs->lock);
	memcpy(c->algo->param, param, c->algo->paramSize);
	c->new_param = 1;
	pthread_mutex_unlock(&givs->lock);
	return 0;
}
