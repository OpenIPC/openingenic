/* SPDX-License-Identifier: MIT
 * Frame source of T40 and T41: frames for other processes (/dev/mpsys_data), and
 * IMP_FrameSource_GetFrameEx(), which works in both.
 *
 * The process with the ISP pushes the description of each frame; the driver tells when another one is
 * done with it.  The others get the picture through their own mapping of the reserved memory. */
#include "framesource.h"
#ifdef T4X
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "map.h"

#define NODE		"/dev/mpsys_data"
#define MAX_CONSUMERS	7
#ifdef CHIP_T41
#define NO_NODE_LOG 4
#else
#define NO_NODE_LOG 6
#endif

/* ---------------------------------------------------------------- the process with the ISP */
static int mpc_fd = -1;
static pthread_t release_thread;

/* gives back what another process has released */
static void *wait_release(void *arg)
{
	uint32_t f[sizeof(fs_info) / 4] = { 0 };
	struct mpc_msg m = { .data = (uint32_t)(uintptr_t)f, .size = sizeof f };

	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
	while (access(NODE, R_OK | W_OK) != -1) {
		int r;

		/* as in tick_thread(): the wait must end when the library does */
		pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
		pthread_testcancel();
		pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);
		r = ioctl(mpc_fd, MPC_WAIT_RELEASE, &m);
		pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, NULL);
		pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
		if (r >= 0) {
			VBMUnlockFrameByPaddr(f[6]);
			continue;
		}
		ERR("[%s][%d]ioctl MPSYS_WAIT_RELEASE error\n", "waitfrmrelease", __LINE__);
		pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
		usleep(100000);
		pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
	}
	return NULL;
}

int g_ismainprocess;

int mpc_init(void)
{
	int r;

	if (access(NODE, R_OK | W_OK) == -1) {
		IMP_LOG(NO_NODE_LOG, TAG, "[%s][%d]not have the mpsys_data node:%s\n", __func__, __LINE__, strerror(errno));
		return 0;
	}
	if ((mpc_fd = open(NODE, O_RDWR)) < 0) {
		ERR("[%s][%d]open error:%s\n", __func__, __LINE__, strerror(errno));
		return FAIL(NO_DEVICE);
	}
	if (ioctl(mpc_fd, MPC_SET_PRODUCER, sizeof(fs_info)) < 0) {
		ERR("[%s][%d]MPSYS_SET_PRODUCER error:%s\n", __func__, __LINE__, strerror(errno));
		r = FAIL(NOT_READY);
	} else if (pthread_create(&release_thread, NULL, wait_release, NULL)) {
		ERR("[%s][%d]pthread_create error\n", __func__, __LINE__);
		r = FAIL(NOT_INITED);
	} else return 0;
	close(mpc_fd);
	mpc_fd = -1;
	return r;
}

void mpc_deinit(void)
{
	if (access(NODE, R_OK | W_OK) == -1)
		IMP_LOG(NO_NODE_LOG, TAG, "[%s][%d]not have the mpsys_data node:%s\n", __func__, __LINE__, strerror(errno));
	if (mpc_fd < 0) return;
	pthread_cancel(release_thread);
	pthread_join(release_thread, NULL);
	close(mpc_fd);
	mpc_fd = -1;
}

struct ex_waiter {
	struct ex_waiter *next;
	struct vbm_frame *frame;
	int done;
};

/* The caller has a reference to f. */
void share_frame(struct fs_chn *c, struct fs_state *s, struct vbm_frame *f)
{
	struct mpc_msg m = { .id = f->pool, .data = (uint32_t)(uintptr_t)f, .size = sizeof(fs_info) };
	int taken;

	pthread_mutex_lock(&s->lock);
	if (s->ex) {
		for (; s->ex; s->ex = s->ex->next) {
			VBMLockFrame(f);
			s->ex->frame = f;
			s->ex->done = 1;
		}
		pthread_cond_broadcast(&s->ex_done);
	}
	pthread_mutex_unlock(&s->lock);

	if (mpc_fd < 0) return;
	/* They may release it before we know how many they are. */
	for (int i = 0; i < MAX_CONSUMERS; i++) VBMLockFrame(f);
	if ((taken = ioctl(mpc_fd, MPC_PUSH, &m)) < 0) {
		ERR("[%s][%d]MPSYS_PUSH_DATA err\n", "fs_ipc_setshmfrm", __LINE__);
		taken = 0;		/* the original keeps the references, and the buffer is lost */
	}
	for (int i = taken; i < MAX_CONSUMERS; i++) VBMUnLockFrame(f);
}

/* The channel goes away. */
void ex_give_up(struct fs_state *s)
{
	for (; s->ex; s->ex = s->ex->next) s->ex->done = 1;
	pthread_cond_broadcast(&s->ex_done);
}

static int get_own(int chn, IMPFrameInfo **frame)
{
	struct fs_chn *c = CHANNEL(chn);
	struct fs_state *s = &fs_state[chn];
	struct ex_waiter w = { 0 };

	if (!c) return no_channel(chn);
	pthread_mutex_lock(&s->lock);
	if (c->state == FS_NONE) {
		pthread_mutex_unlock(&s->lock);
		ERR("[%s][%d]sdk should init first\n", "IMP_FrameSource_GetFrameEx", __LINE__);
		return FAIL(NOT_NOW);
	}
	w.next = s->ex;
	s->ex = &w;
	while (!w.done) pthread_cond_wait(&s->ex_done, &s->lock);
	pthread_mutex_unlock(&s->lock);
	if (!w.frame) return FAIL(NOT_INITED);
	*frame = (IMPFrameInfo *)w.frame;
	return 0;
}

static int release_own(int chn, const IMPFrameInfo *frame)
{
	if (!fs) {
		ERR("[%s][%d]: FrameSource is invalid,maybe system was not inited yet.\n", "IMP_FrameSource_ReleaseFrameEx", __LINE__);
		return FAIL(NOT_INITED);
	}
	if (fs->chn[chn].state == FS_NONE) {
		ERR("[%s][%d]sdk should init first\n", "IMP_FrameSource_ReleaseFrameEx", __LINE__);
		return FAIL(NOT_NOW);
	}
	if (frame->pool_idx != chn) {
		ERR("%s(): WARNING,chn not find,chnNum%d,frameidx%d,framephy:%#x\n", "IMP_FrameSource_ReleaseFrameEx", chn, frame->pool_idx, frame->phyAddr);
		return FAIL(NOT_NOW);
	}
	if (VBMUnlockFrameByPaddr(frame->phyAddr) < 0) {
		ERR("[%s][%d] VBMUnlockFrameByPaddr err\n", "IMP_FrameSource_ReleaseFrameEx", __LINE__);
		return FAIL(NOT_INITED);
	}
	return 0;
}

/* ---------------------------------------------------------------- another process */
static pthread_mutex_t other_lock = PTHREAD_MUTEX_INITIALIZER;	/* all below but got */
static int other_fd = -1;
static uint8_t *rmem;
static uint32_t rmem_paddr, rmem_size;
static fs_info got[NR_CHANNELS];		/* one frame of each channel at a time */

static struct mpc_msg message(int chn)
{
	return (struct mpc_msg){ .id = chn, .data = (uint32_t)(uintptr_t)&got[chn], .size = sizeof got[chn] };
}

/* a number as the kernel's memparse() takes it */
static uint32_t parse_size(const char *p, char **end)
{
	uint32_t v = strtoull(p, end, 0);

	switch (**end) {
	case 'G': case 'g': v <<= 10;	/* fall through */
	case 'M': case 'm': v <<= 10;	/* fall through */
	case 'K': case 'k': v <<= 10; ++*end;
	}
	return v;
}

static int map_rmem(void)
{
	char line[1025], *p;
	size_t n;
	FILE *f;
	void *m;
	int fd;

	if (rmem) return 0;
	if (!(f = fopen("/proc/cmdline", "r"))) { ERR("%s open file (%s) error\n", "fs_changeframevir", "/proc/cmdline"); return FAIL(NOT_INITED); }
	n = fread(line, 1, sizeof line - 1, f);
	fclose(f);
	line[n] = 0;
	if (!(p = strstr(line, "rmem="))) { ERR("%s fread (%s) error\n", "fs_changeframevir", "/proc/cmdline"); return FAIL(NOT_NOW); }
	rmem_size = parse_size(p + 5, &p);
	rmem_paddr = *p == '@' ? parse_size(p + 1, &p) : 0;
	IMP_LOG(3, TAG, "FS CMD Line Rmem Size:%d, Addr:0x%08x\n", rmem_size, rmem_paddr);
	if ((fd = open("/dev/rmem", O_RDWR)) < 0) { ERR("%s %d open dev error\n", "fs_changeframevir", __LINE__); return FAIL(NO_DEVICE); }
	m = map_file(rmem_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, rmem_paddr);
	close(fd);
	if (m == MAP_FAILED) { ERR("[%s][%d]mmap failed\n", "fs_changeframevir", __LINE__); return FAIL(NO_MEM); }
	rmem = m;
	return 0;
}

static int open_other(void)
{
	int fd;

	if (other_fd >= 0) return 0;
	for (int i = 0; (fd = open(NODE, O_RDWR)) < 0; i++) {
		if (i == 10) {
			ERR("[%s][%d]Failed to open mpc:%s\n", "IMP_FrameSource_GetFrameEx", __LINE__, strerror(errno));
			return FAIL(NO_DEVICE);
		}
		usleep(10000);
	}
	if (ioctl(fd, MPC_SET_CONSUMER, 0) < 0) {
		ERR("[%s][%d]IOCTL_MPC_SETMUT err:%s\n", "IMP_FrameSource_GetFrameEx", __LINE__, strerror(errno));
		close(fd);
		return FAIL(NOT_READY);
	}
	other_fd = fd;
	return 0;
}

static int get_other(int chn, IMPFrameInfo **frame)
{
	struct mpc_msg m = message(chn);
	uint32_t off;
	int r;

	pthread_mutex_lock(&other_lock);
	r = open_other();
	pthread_mutex_unlock(&other_lock);
	if (r) return r;
	if (ioctl(other_fd, MPC_GET, &m) < 0) {
		ERR("[%s][%d]IOCTL_MPC_GETFRM err:%s\n", "IMP_FrameSource_GetFrameEx", __LINE__, strerror(errno));
		return FAIL(NOT_READY);
	}
	pthread_mutex_lock(&other_lock);
	r = map_rmem();
	pthread_mutex_unlock(&other_lock);
	off = got[chn].phyAddr - rmem_paddr;
	if (!r && (off >= rmem_size || got[chn].size > rmem_size - off)) r = FAIL(NOT_INITED);
	if (r) {
		ERR("[%s][%d]IMP_Framesource_Mmap run failed,check!\n", "IMP_FrameSource_GetFrameEx", __LINE__);
		ioctl(other_fd, MPC_RELEASE, &m);	/* the caller has nothing to release */
		return r;
	}
	got[chn].virAddr = (uint32_t)(uintptr_t)(rmem + off);
	*frame = (IMPFrameInfo *)&got[chn];
	return 0;
}

static int release_other(int chn)
{
	struct mpc_msg m = message(chn);

	if (ioctl(other_fd, MPC_RELEASE, &m) < 0) {
		ERR("[%s][%d]MPSYS_RELEASE_DATA err:%s\n", "IMP_FrameSource_ReleaseFrameEx", __LINE__, strerror(errno));
		return -1;
	}
	return 0;
}

/* The next frame, from any process.  Waits without end, in the original even when the channel goes away. */
int IMP_FrameSource_GetFrameEx(int chn, IMPFrameInfo **frame)
{
	if (chn < 0 || chn >= NR_CHANNELS) { ERR("%s(): Invalid chnNum %d\n", __func__, chn); return FAIL(BAD_CHN); }
	if (!frame) { ERR("%s(): Invalid frame %d\n", __func__, chn); return FAIL(IS_NULL); }
	return g_ismainprocess ? get_own(chn, frame) : get_other(chn, frame);
}

int IMP_FrameSource_ReleaseFrameEx(int chn, IMPFrameInfo *frame)
{
	if (chn < 0 || chn >= NR_CHANNELS) { ERR("[%s][%d]: Invalid chnNum %d\n", __func__, __LINE__, chn); return FAIL(BAD_CHN); }
	if (!frame) { ERR("[%s][%d] Invalid pframe\n", __func__, __LINE__); return FAIL(IS_NULL); }
	return g_ismainprocess ? release_own(chn, frame) : release_other(chn);
}
#endif
