/* SPDX-License-Identifier: MIT */
/*
 * The node of the tuning and the mapped registers go away with IMP_ISP_DisableTuning(), while
 * other threads may be in the middle of a call.  So a call counts itself in, and DisableTuning
 * takes the node out first, waits for those inside and closes it then.
 */
#ifndef ISP_USE_H
#define ISP_USE_H
#include <pthread.h>
#include <sys/ioctl.h>
#include <unistd.h>

#pragma GCC visibility push(hidden)
extern struct isp_use {
	pthread_mutex_t lock;
	int users;
} isp_use;
#pragma GCC visibility pop

static inline void isp_use_end(void)
{
	pthread_mutex_lock(&isp_use.lock);
	isp_use.users--;
	pthread_mutex_unlock(&isp_use.lock);
}

/* The node or -1; isp_use_end() after it in any case. */
static inline int isp_use_fd(struct ispdev *dev)
{
	int fd;

	pthread_mutex_lock(&isp_use.lock);
	fd = dev ? dev->tuning_fd : -1;
	isp_use.users++;
	pthread_mutex_unlock(&isp_use.lock);
	return fd;
}

static inline int isp_tuning_ioctl(struct ispdev *dev, unsigned long cmd, void *arg)
{
	int ret = ioctl(isp_use_fd(dev), cmd, arg);

	isp_use_end();
	return ret;
}

/*
 * After the node was taken out.  One that waits for a picture can take long: after a second it is
 * in the driver for sure, which keeps the file for it, so that closing does no harm.
 */
static inline void isp_use_wait(void)
{
	int users = 1;

	for (int i = 0; users && i < 100; i++) {
		if (i)
			usleep(10000);
		pthread_mutex_lock(&isp_use.lock);
		users = isp_use.users;
		pthread_mutex_unlock(&isp_use.lock);
	}
}
#endif
