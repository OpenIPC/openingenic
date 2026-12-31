/* SPDX-License-Identifier: MIT
 * The unit behind /dev/dbox of T40 and T41: draws lines and rectangles on a frame. */
#include "osd_int.h"
#if HAVE_DBOX
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define IOCTL_DBOX_START	_IO('X', 106)

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int dbox_fd = -1;

int dbox_draw(const struct dbox_param *p)
{
	int cancel, r = -1;

	/* the group's thread, which may be cancelled, must not take the lock along */
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancel);
	pthread_mutex_lock(&lock);
	if (dbox_fd < 0)		/* stays open, as in the original */
		dbox_fd = open("/dev/dbox", O_RDWR);
	if (dbox_fd >= 0)
		r = ioctl(dbox_fd, IOCTL_DBOX_START, p);
	pthread_mutex_unlock(&lock);
	pthread_setcancelstate(cancel, NULL);
	return r < 0 ? -1 : 0;
}
#endif
