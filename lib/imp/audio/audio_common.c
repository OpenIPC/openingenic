/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>
#include "audio_common.h"
#include "audio_process.h"
#include "deps.h"

#define TAG "audio_common"

void *g_lib_audioProcess_handle;
struct audio_dev_info g_audio_dev_info;

static pthread_mutex_t lib_lock = PTHREAD_MUTEX_INITIALIZER;
static int lib_users, lib_close_later;

int clampi(int x, int lo, int hi)
{
	return x < lo ? lo : x > hi ? hi : x;
}

double volume_factor(int vol)
{
	if (vol <= -30) return 0;
	return pow(10.0, (vol * 0.5 - 30.0) / 20.0);
}

void _audio_set_volume(const void *in, void *out, int len, int bits, double vol)
{
	int i;

	if (bits == 8) {
		const uint8_t *s = in;
		uint8_t *d = out;
		for (i = 0; i < len; i++) d[i] = (unsigned)(s[i] * vol);
	} else if (bits == 16) {
		const int16_t *s = in;
		int16_t *d = out;
		for (i = 0; i < len / 2; i++) d[i] = clampi(s[i] * vol, -32767, 32767);
	} else {
		ERR("error pcmbit \n");
	}
}

struct timespec deadline(int ms)
{
	struct timeval tv;

	gettimeofday(&tv, 0);
	tv.tv_sec += ms / 1000;
	tv.tv_usec += ms % 1000 * 1000;
	return (struct timespec){
		.tv_sec = tv.tv_sec + tv.tv_usec / 1000000,
		.tv_nsec = tv.tv_usec % 1000000 * 1000 };
}

int wait_5s(pthread_cond_t *cond, pthread_mutex_t *lock)
{
	struct timespec t = deadline(5000);

	return pthread_cond_timedwait(cond, lock, &t);
}

int wait_thread(pthread_cond_t *cond, pthread_mutex_t *lock,
	const int *running, const int *flag, void (*late)(void))
{
	int n = 0;

	while (*running && !*flag) {
		if (wait_5s(cond, lock) != ETIMEDOUT) continue;
		late();
		if (++n == WAIT_ROUNDS) return *running && !*flag ? -1 : 0;
	}
	return 0;
}

int init_audioProcess_library(const char *file)
{
	const char *dirs[] = { "/usr/lib", "/lib" };
	int ok;

	pthread_mutex_lock(&lib_lock);
	lib_close_later = 0;
	if (!g_lib_audioProcess_handle)
		g_lib_audioProcess_handle = load_audioProcess_library(dirs, 2, file,
			getenv("LD_LIBRARY_PATH"));
	ok = !!g_lib_audioProcess_handle;
	pthread_mutex_unlock(&lib_lock);
	if (ok) return 0;
	puts("Usage:please check file:libaudioProcess.so is in path of /lib or /usr/lib");
	puts("If you put file:libaudioProcess.so in your defined path:");
	puts("  you need to set the enviroment variable LD_LIBRARY_PATH");
	ERR("fun:%s,load shared library failed\n", __func__);
	return -1;
}

static int close_locked(void)
{
	int r = free_audioProcess_library(g_lib_audioProcess_handle);

	g_lib_audioProcess_handle = 0;
	lib_close_later = 0;
	return r;
}

int deinit_audioProcess_library(void)
{
	int r = 0;

	pthread_mutex_lock(&lib_lock);
	/* fix: effects that are still enabled call into the library */
	if (lib_users) lib_close_later = 1;
	else r = close_locked();
	pthread_mutex_unlock(&lib_lock);
	if (r) ERR("fun:%s,free audioProcess library failed\n", __func__);
	return r;
}

void audioProcess_ref(void)
{
	pthread_mutex_lock(&lib_lock);
	lib_users++;
	pthread_mutex_unlock(&lib_lock);
}

void audioProcess_unref(void)
{
	pthread_mutex_lock(&lib_lock);
	if (!--lib_users && lib_close_later) close_locked();
	pthread_mutex_unlock(&lib_lock);
}

void audioProcess_release(unsigned char *self, unsigned char *other)
{
	if (!*other) deinit_audioProcess_library();
	*self = 0;
}

/* Layout of the page that the debug shell shares with a command. */
struct impdbg_arg {
	int pad[2];
	unsigned flags;
	int ret[2];		/* ret[1] is also the first argument */
	int len;
	char text[];
};

char *impdbg_text(void *arg)
{
	return ((struct impdbg_arg *)arg)->text;
}

void impdbg_done(void *arg, int len)
{
	struct impdbg_arg *a = arg;

	a->len = len;
	a->ret[0] = a->ret[1] = 0;
	a->flags |= 0x100;
}

static int dump_close(struct pcm_dump *d, int ret)
{
	if (d->src) fclose(d->src);
	if (d->dst) fclose(d->dst);
	d->src = d->dst = 0;
	return ret;
}

int pcm_dump_cmd(struct pcm_dump *d, void *arg)
{
	struct impdbg_arg *a = arg;
	int n;

	if (!a) return -1;
	remove(d->src_name);
	remove(d->dst_name);
	if (!(d->src = fopen(d->src_name, "wb"))) {
		puts("open source file fail");
		return -1;
	}
	if (!(d->dst = fopen(d->dst_name, "wb"))) {
		puts("open target file fail");
		/* fix: the first file stayed open */
		return dump_close(d, -1);
	}
	n = a->ret[1];
	if (n < 1) {
		printf("input frm(%d) err,clear file!!!\n", n);
		dump_close(d, -1);
		remove(d->src_name);
		remove(d->dst_name);
		return -1;
	}
	d->frames = n;
	while (d->frames) usleep(1000);
	return dump_close(d, 0);
}

void pcm_dump_write(struct pcm_dump *d, const void *buf, int len, int processed)
{
	if (d->frames < 1) return;
	if (!d->src || !d->dst) puts("collect file no exit");
	else if (!len) puts("cannot write 0 byte to fail");
	else fwrite(buf, 1, len, processed ? d->dst : d->src);
}

void pcm_dump_next(struct pcm_dump *d)
{
	if (d->frames > 0) d->frames--;
}
