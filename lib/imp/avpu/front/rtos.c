// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* OS layer of the encoder library */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "enc_base.h"

int IMP_FlushCache(uint32_t vaddr, uint32_t size, uint32_t dir);

struct event {
	pthread_mutex_t mutex;
	pthread_cond_t cond;
	bool set;
};

void *Rtos_Malloc(size_t size)
{
	return malloc(size);
}

void Rtos_Free(void *p)
{
	free(p);
}

void *Rtos_Memcpy(void *dst, const void *src, size_t n)
{
	return memcpy(dst, src, n);
}

void *Rtos_Memset(void *dst, int c, size_t n)
{
	return memset(dst, c, n);
}

#if ENC_T41
int64_t Rtos_GetTime(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

int Rtos_Log(int level, const char *fmt, ...)
{
	va_list ap;
	int r;

	if (level > 0)
		return 0;
	va_start(ap, fmt);
	r = vprintf(fmt, ap);
	va_end(ap);
	return r;
}

void Rtos_SetCurrentThreadName(const char *name)
{
	prctl(PR_SET_NAME, name, 0, 0, 0);
}
#else
int64_t Rtos_GetTime(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}
#endif

AL_MUTEX Rtos_CreateMutex(void)
{
	pthread_mutexattr_t attr;
	pthread_mutex_t *m = malloc(sizeof(*m));

	if (ENC_T41 && !m)
		return NULL;
	assert(m);
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(m, &attr);
	pthread_mutexattr_destroy(&attr);
	return m;
}

void Rtos_DeleteMutex(AL_MUTEX m)
{
	if (m) {
		pthread_mutex_destroy(m);
		free(m);
	}
}

bool Rtos_GetMutex(AL_MUTEX m)
{
	if (ENC_T41 && !m)
		return false;
	assert(m);
	return pthread_mutex_lock(m) >= 0;
}

bool Rtos_ReleaseMutex(AL_MUTEX m)
{
	if (ENC_T41 && !m)
		return false;
	assert(m);
	return pthread_mutex_unlock(m) >= 0;
}

AL_SEMAPHORE Rtos_CreateSemaphore(int count)
{
	sem_t *s = malloc(sizeof(*s));

	if (s)
		sem_init(s, 0, count);
	return s;
}

void Rtos_DeleteSemaphore(AL_SEMAPHORE s)
{
	if (s) {
		sem_destroy(s);
		free(s);
	}
}

bool Rtos_GetSemaphore(AL_SEMAPHORE s, uint32_t wait_ms)
{
	int r;

	if (!s)
		return false;
	/* A limited wait does not wait, as in the original, which gives sem_timedwait()
	 * the length of the wait where it wants the time of its end. */
	do
		r = wait_ms == AL_WAIT_FOREVER ? sem_wait(s) : sem_trywait(s);
	while (r < 0 && errno == EINTR);
	return r == 0;
}

bool Rtos_ReleaseSemaphore(AL_SEMAPHORE s)
{
	if (!s)
		return false;
	sem_post(s);
	return true;
}

AL_EVENT Rtos_CreateEvent(bool set)
{
	struct event *e = malloc(sizeof(*e));

	if (e) {
		pthread_mutex_init(&e->mutex, NULL);
		pthread_cond_init(&e->cond, NULL);
		e->set = set;
	}
	return e;
}

void Rtos_DeleteEvent(AL_EVENT ev)
{
	struct event *e = ev;

	if (e) {
		pthread_cond_destroy(&e->cond);
		pthread_mutex_destroy(&e->mutex);
	}
	free(e);
}

bool Rtos_WaitEvent(AL_EVENT ev, uint32_t wait_ms)
{
	struct event *e = ev;
	struct timespec end;
	struct timeval now;
	bool got;
	int r = 0;

	if (!e)
		return false;
	if (wait_ms != AL_WAIT_FOREVER) {
		gettimeofday(&now, NULL);
		end.tv_sec = now.tv_sec + wait_ms / 1000;
		end.tv_nsec = (now.tv_usec + wait_ms % 1000 * 1000) * 1000;
		/* the original leaves a second or more here: EINVAL, no wait */
		if (end.tv_nsec >= 1000000000) {
			end.tv_nsec -= 1000000000;
			end.tv_sec++;
		}
	}
	pthread_mutex_lock(&e->mutex);
	while (!e->set && !r)
		r = wait_ms == AL_WAIT_FOREVER ? pthread_cond_wait(&e->cond, &e->mutex)
					       : pthread_cond_timedwait(&e->cond, &e->mutex, &end);
	got = !r;
	if (got)
		e->set = false;
	pthread_mutex_unlock(&e->mutex);
	return got;
}

bool Rtos_SetEvent(AL_EVENT ev)
{
	struct event *e = ev;
	int r;

	pthread_mutex_lock(&e->mutex);
	e->set = true;
	r = pthread_cond_signal(&e->cond);
	pthread_mutex_unlock(&e->mutex);
	return r == 0;
}

AL_THREAD Rtos_CreateThread(void *(*fn)(void *), void *arg)
{
	pthread_t *t = malloc(sizeof(*t));

	/* the original returns a handle without a thread; joining it crashes */
	if (t && pthread_create(t, NULL, fn, arg)) {
		free(t);
		t = NULL;
	}
	return t;
}

bool Rtos_JoinThread(AL_THREAD t)
{
	return pthread_join(*(pthread_t *)t, NULL) == 0;
}

void Rtos_DeleteThread(AL_THREAD t)
{
	free(t);
}

void *Rtos_DriverOpen(const char *name)
{
	int fd = open(name, O_RDWR | (ENC_T41 ? O_NONBLOCK : 0));

	return fd == -1 ? NULL : (void *)(intptr_t)fd;
}

int Rtos_DriverClose(void *drv)
{
	return close((intptr_t)drv);
}

int Rtos_DriverIoctl(void *drv, unsigned long req, void *arg)
{
	return ioctl((intptr_t)drv, req, arg);
}

#if ENC_T41
struct driver_poll {
	uint32_t events, revents;	/* POLL* */
	int timeout;
};

int Rtos_DriverPoll(void *drv, struct driver_poll *dp)
{
	struct pollfd p = { .fd = (intptr_t)drv, .events = dp->events };
	int r = poll(&p, 1, dp->timeout);

	if (r <= 0)
		return r;
	dp->revents = p.revents;
	return 1;
}
#else
/* flags: 1 priority data, 2 data, 4 writable, 8 error */
int Rtos_DriverPoll(void *drv, int timeout, uint32_t flags)
{
	struct pollfd p = { .fd = (intptr_t)drv };

	if (flags & 1)
		p.events |= POLLPRI;
	if (flags & 2)
		p.events |= POLLIN;
	if (flags & 4)
		p.events |= POLLOUT;
	if (flags & 8)
		p.events |= POLLERR;
	return poll(&p, 1, timeout);
}
#endif

int32_t Rtos_AtomicIncrement(int32_t *p)
{
	return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST);
}

int32_t Rtos_AtomicDecrement(int32_t *p)
{
	return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST);
}

#if ENC_T41
/* Nothing in the library sets a callback, so that these two do nothing: the
 * functions that reach the cache are the two after them. */
void Rtos_FlushCacheMemory(void *p, uint32_t size)
{
	(void)p;
	(void)size;
}

void Rtos_InvalidateCacheMemory(void *p, uint32_t size)
{
	(void)p;
	(void)size;
}

void Rtos_FlushCacheMemory_Jz(void *p, uint32_t size)
{
	IMP_FlushCache((uintptr_t)p, size, 1);
}

void Rtos_InvalidateCacheMemory_Jz(void *p, uint32_t size)
{
	IMP_FlushCache((uintptr_t)p, size, 2);
}
#else
void Rtos_FlushCacheMemory(void *p, uint32_t size)
{
	IMP_FlushCache((uintptr_t)p, size, 1);
}
#endif
