// SPDX-License-Identifier: MIT
/*
 * A thread that once a second calls a few functions: the total gain, the
 * contrast that follows it, and a look at the counter of lost frames.
 * /tmp/isp_tuning_func has a bit for each, to switch them off by hand.
 * T23 has the list of the functions, but no thread that calls them.
 */
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/time.h>
#include <errno.h>
#include <unistd.h>

#include "isp.h"
#include "isp_use.h"

#define MASK_FILE	"/tmp/isp_tuning_func"
#if ISP_GEN > 0
#define DROP_FILE	"/proc/jz/isp/isp-w02"
#else
#define DROP_FILE	"/proc/jz/vic/isp_vic_frd"
#endif
#define JOBS		10

struct daemon_job {
	char name[20];
	int used;
	int (*func)(void *);
	void *arg;
};

static pthread_mutex_t daemon_mutex = PTHREAD_MUTEX_INITIALIZER;
#if ISP_GEN == 1
static pthread_cond_t daemon_cond = PTHREAD_COND_INITIALIZER;
#endif
static struct {
	int running;
	pthread_t thread;
	struct daemon_job jobs[JOBS];
	unsigned int mask;
} daemon_state;
static int daemon_inited;

static uint32_t total_gain;
static void (*video_drop_cb)(void);

#ifdef ISP_DAEMON_THREAD
/* a second, without the lock; T30: not longer than until the thread has to end */
static void daemon_wait(const char *func, int line)
{
#if ISP_GEN == 1
	struct timespec until;
	struct timeval now;
	int ret;

	gettimeofday(&now, NULL);
	until.tv_sec = now.tv_sec + 1;
	until.tv_nsec = now.tv_usec * 1000;
	ret = pthread_cond_timedwait(&daemon_cond, &daemon_mutex, &until);
	if (ret && ret != ETIMEDOUT)
		ISP_LOG_AT(LOG_WARN, func, line, "%s(%d) time wait error\n", func, line);
	/* the other functions get their turn */
	pthread_mutex_unlock(&daemon_mutex);
#else
	(void)func, (void)line;
	pthread_mutex_unlock(&daemon_mutex);
	sleep(1);
#endif
	pthread_mutex_lock(&daemon_mutex);
}

static void *isp_tuning_deamon_thread(void *arg)
{
	(void)arg;
	prctl(PR_SET_NAME, "isp_tuning_deamon_thread");
	pthread_mutex_lock(&daemon_mutex);
	while (daemon_state.running) {
		FILE *f = fopen(MASK_FILE, "r");
		int called = 0;
		int i;

		if (f) {
			if (fscanf(f, "%x", &daemon_state.mask) != 1) {
				/* empty or not a number: keep the last one */
			}
			fclose(f);
		}
		for (i = 0; i < JOBS; i++) {
			struct daemon_job *job = &daemon_state.jobs[i];

			if (!job->used || !job->func || !(daemon_state.mask & 1u << i))
				continue;
			called++;
			job->func(job->arg);
		}
		if (!called) {
			ISP_LOG(LOG_WARN, "%s(%d)fnum=0\n", __func__, __LINE__);
			break;
		}
		daemon_wait(__func__, __LINE__);
	}
	pthread_mutex_unlock(&daemon_mutex);
	return NULL;
}
#endif

int isp_tuning_deamon_init(void)
{
	int ret = 0;

	pthread_mutex_lock(&daemon_mutex);
	if (daemon_inited == 1) {
		ISP_ERR("err: tuning deamon init already\n");
		ret = -1;
	} else {
		memset(&daemon_state, 0, sizeof(daemon_state));
		daemon_inited = 1;
	}
	pthread_mutex_unlock(&daemon_mutex);
	return ret;
}

int isp_tuning_deamon_deinit(void)
{
	int ret = -1;

	pthread_mutex_lock(&daemon_mutex);
	if (!daemon_inited) {
		ISP_ERR("err: tuning deamon deinit already\n");
		goto out;
	}
	if (daemon_state.running && daemon_state.thread) {
		daemon_state.running = 0;
#if ISP_GEN == 1
		pthread_cond_signal(&daemon_cond);
#endif
		pthread_mutex_unlock(&daemon_mutex);
		ret = pthread_join(daemon_state.thread, NULL);
		pthread_mutex_lock(&daemon_mutex);
		if (ret) {
			ISP_ERR("err: pthread_join failed\n");
			ret = -1;
			goto out;
		}
	}
	daemon_inited = 0;
	ret = 0;
out:
	pthread_mutex_unlock(&daemon_mutex);
	return ret;
}

int isp_tuning_deamon_func_add(const char *name, int (*func)(void *))
{
	struct daemon_job *job;
	int ret = 0;
	int i;

	if (!name || !func)
		return -1;
	if (strlen(name) >= sizeof(job->name)) {
		ISP_ERR("err: name too long!\n");
		return -1;
	}
	if (!daemon_inited) {
		ISP_ERR("err:not init!\n");
		return -1;
	}
	pthread_mutex_lock(&daemon_mutex);
	for (i = 0; i < JOBS; i++) {
		job = &daemon_state.jobs[i];
		if (job->used && job->func == func && !strcmp(job->name, name)) {
			ISP_ERR("warning: %s func has added!\n", name);
			goto out;
		}
	}
	for (i = 0; i < JOBS; i++) {
		job = &daemon_state.jobs[i];
		if (!job->used && !job->func)
			break;
	}
	if (i == JOBS) {
		ISP_ERR("err:isp deamon funcs if full!\n");
		ret = -1;
		goto out;
	}
	strcpy(job->name, name);
	job->used = 1;
	job->func = func;
	job->arg = NULL;
	daemon_state.mask |= 1u << i;
#ifdef ISP_DAEMON_THREAD
	if (!daemon_state.running && !daemon_state.thread) {
		int err = pthread_create(&daemon_state.thread, NULL, isp_tuning_deamon_thread, NULL);

		if (err) {
			daemon_state.thread = 0;
			ISP_ERR("err: pthread_create failed:ret=%d\n", err);
		} else {
			daemon_state.running = 1;
		}
	}
#endif
out:
	pthread_mutex_unlock(&daemon_mutex);
	return ret;
}

int isp_tuning_deamon_func_del(const char *name, int (*func)(void *))
{
	int deleted = 0;
	int i;

	if (!name || !func)
		return -1;
	if (!daemon_inited) {
		ISP_ERR("err:not init!\n");
		return -1;
	}
	pthread_mutex_lock(&daemon_mutex);
	for (i = 0; i < JOBS; i++) {
		struct daemon_job *job = &daemon_state.jobs[i];

		if (job->used && job->func == func && !strcmp(job->name, name)) {
			memset(job, 0, sizeof(*job));
			deleted++;
		}
	}
	if (deleted > 1)
		ISP_ERR("err:find same funcs, and deleted\n");
	pthread_mutex_unlock(&daemon_mutex);
	return 0;
}

unsigned int isp_tuning_deamon_mask(void)
{
	return daemon_state.mask;
}

/* the number of the last frame that was lost stands still: none come */
static int isp_tuning_func_video_drop(void *arg)
{
	static int last, drops, same;
	int count = 0;
	FILE *f;

	(void)arg;
	f = fopen(DROP_FILE, "r");
	if (!f) {
		ISP_ERR("err:fopen %s\n", DROP_FILE);
		return -1;
	}
	if (fscanf(f, "%d", &count) != 1) {
		ISP_ERR("err:fscanf %s\n", DROP_FILE);
		fclose(f);
		return -1;
	}
	if (count == last) {
		same++;
	} else {
		last = count;
		drops = 0;
	}
	if (same > 1) {
		same = 0;
		if (++drops < 4) {
			ISP_ERR("err:video drop \n");
			if (video_drop_cb)
				video_drop_cb();
		}
	}
	fclose(f);
	return 0;
}

int IMP_ISP_Tuning_SetVideoDrop(void (*cb)(void))
{
	if (!gISPdev || gISPdev->tuning_state != TUNING_RUN)
		return -1;
	pthread_mutex_lock(&daemon_mutex);
	video_drop_cb = cb;
	pthread_mutex_unlock(&daemon_mutex);
	return 0;
}

/* the driver gets the gain together with the contrast */
static int isp_tuning_func_contrast_judge(void *arg)
{
	static uint32_t last_gain;
	struct ispdev *dev = gISPdev;
	struct isp_ctrl ctrl = { .id = CID_CONTRAST };

	(void)arg;
	if (!dev || !dev->tuning) {
		ISP_ERR("get_ispdev error !\n");
		return -1;
	}
	if (!total_gain || total_gain == last_gain)
		return 0;
	last_gain = total_gain;
	ctrl.value = isp_tuning_data.contrast[0] | total_gain << 8;
	return isp_tuning_ioctl(dev, VIDIOC_S_CTRL_, &ctrl);
}

static int isp_tuning_func_update_total_gain(void *arg)
{
	uint32_t gain = 0;
	int ret;

	(void)arg;
	ret = IMP_ISP_Tuning_GetTotalGain(&gain);
	total_gain = ret < 0 ? 0 : gain;
	return ret < 0 ? -1 : 0;
}

#if ISP_GEN > 0
uint32_t isp_get_total_gain(void)
{
	return total_gain;
}
#endif

#if ISP_GEN < 2
/* the noise reduction behind the ISP follows the gain */
static int isp_tuning_func_update_ncu_params(void *arg)
{
	(void)arg;
	if (!total_gain)
		return 0;
#ifdef ISP_HAS_NCU
	if (isp_has_ncu()) {
		if (isp_ncu_update(total_gain) < 0)
			ISP_ERR("ncu_ctrl_update failed");
		return 0;
	}
#endif
	if (refresh_ncu_params(total_gain) < 0)
		ISP_ERR("refresh_ncu_params failed");
	return 0;
}
#endif

const struct isp_daemon_job isp_daemon_jobs[ISP_DAEMON_JOBS] = {
	{ "update_total_gain", isp_tuning_func_update_total_gain },
	{ "contrastjudge", isp_tuning_func_contrast_judge },
	{ "videodrop", isp_tuning_func_video_drop },
#if ISP_GEN < 2
	{ "update_ncu_params", isp_tuning_func_update_ncu_params },
#endif
};
