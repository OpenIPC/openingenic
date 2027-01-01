/* SPDX-License-Identifier: MIT */
/*
 * Audio output. SendFrame collects samples in a cache of 40 ms, runs the
 * effects and the volume over it and queues it; a thread writes the queue to
 * the device. There is one device with one channel.
 *
 * Locks: ao.lock guards the queue, the counters and the flags, ao.send_lock
 * the cache.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>
#include "abuf.h"
#include "audio_common.h"
#include "audio_process.h"
#include "cchn.h"
#include "deps.h"
#include "dsp.h"
#include "profile.h"

#define TAG "ao"

/* Info part of each buffer: what to write. */
struct ao_info {
	int len;
	char *buf;
};

static struct ao {
	int enabled, running;
	struct dsp dsp;
	pthread_t thread;
	IMPAudioIOAttr attr;
	int user_samples;	/* numPerFrm as the application set it */
	pthread_mutex_t lock;
	pthread_cond_t work, emptybuf;

	int chn_enabled, paused;
	int minvol, maxvol, setvol, mute;
	double vol, unmuted_vol;
	int gain, dgain;
	pthread_mutex_t vol_lock;

	struct audio_buf *abuf;
	struct audio_buf *playing, *filling;	/* the thread and a sender have a buffer of it */
	int total, free, busy;	/* busy includes the buffer being written */
	int writing;
	int waiting;		/* the thread waits for a filled half of the queue */
	int cache_en;		/* ... which it only does with this set */
	int paused_ack, disabled_ack;
	pthread_cond_t drained, ack;

	pthread_mutex_t send_lock;
	char *cache, *cache_ptr;
	int cache_size, cache_left;

	pthread_mutex_t agc_lock, hpf_lock;
	int agc_on, hpf_on, hpf_cutoff;
} ao = {
	.dsp.fd = -1,
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.vol_lock = PTHREAD_MUTEX_INITIALIZER,
	.send_lock = PTHREAD_MUTEX_INITIALIZER,
	.agc_lock = PTHREAD_MUTEX_INITIALIZER,
	.hpf_lock = PTHREAD_MUTEX_INITIALIZER,
	.work = PTHREAD_COND_INITIALIZER,
	.emptybuf = PTHREAD_COND_INITIALIZER,
	.drained = PTHREAD_COND_INITIALIZER,
	.ack = PTHREAD_COND_INITIALIZER,
};

static struct agc agc;
static int agc_mode = GEN3 ? 0 : 2;	/* 0: as it is */
static struct hpf_api hpf_api;
static struct hpf hpf;
static int16_t hpf_coef[5];

static struct pcm_dump dump = { "ao_source_record.pcm", "ao_target_record.pcm" };

#define CHECK_DEV(n, name) do { if (n) { \
	ERR("Invalid " name " device ID.\n"); return -1; } } while (0)
#define CHECK_CHN(n) do { if (n) { \
	ERR("Invalid ao channel.\n"); return -1; } } while (0)
#define DEV_ENABLED() do { if (!ao.enabled) { \
	ERRLN("Ao device is no enabled.\n"); return -1; } } while (0)
/* fix: NULL pointers */
#define CHECK_PTR(p) do { if (!(p)) { \
	ERR("Invalid param data.\n"); return -1; } } while (0)

/* The usual order of checks. */
#define CHECK(dev, chn) do { \
	CHECK_DEV(dev, "ao"); DEV_ENABLED(); CHECK_CHN(chn); } while (0)

/* ---- play thread ---- */

/*
 * With ao.lock held: the next buffer to write, or 0 when there is nothing to
 * do now. After the queue ran empty the thread waits until half of it is
 * filled again, unless the cache was switched off or is being flushed.
 */
static struct audio_node *next_node(void)
{
	struct audio_node *n;

	if (!ao.chn_enabled) {
		ao.disabled_ack = 1;
		pthread_cond_signal(&ao.ack);
		return 0;
	}
	if (!ao.cache_en) ao.waiting = 0;
	if (ao.paused) {
		ao.paused_ack = 1;
		pthread_cond_signal(&ao.ack);
		return 0;
	}
	if (ao.waiting && ao.free > ao.busy) return 0;
	n = audio_buf_get_node(ao.abuf, ABUF_FULL);
	ao.waiting = !n;
	return n;
}

/*
 * With ao.lock held: free the buffers of a channel that was disabled, unless
 * the thread or a sender still has one of them; then the last one does it.
 */
static void retire(struct audio_buf *abuf)
{
	if (abuf && abuf != ao.playing && abuf != ao.filling) audio_buf_free(abuf);
}

static void write_all(char *buf, int len)
{
	int n;

	for (; len > 3; len -= n, buf += n) {
		n = dsp_ao_write(&ao.dsp, buf, len);
		if (n < 0) {
			ERR("write aofd error\n");
			break;
		}
	}
}

static void *_ao_play_thread(void *arg)
{
	struct audio_buf *abuf;
	struct audio_node *n;
	struct ao_info *info;
	char name[64];

	sprintf(name, "ao-%s", __func__);
	prctl(PR_SET_NAME, name);
	pthread_mutex_lock(&ao.lock);
	while (ao.enabled) {
		if (!(n = next_node())) {
			wait_5s(&ao.work, &ao.lock);
			continue;
		}
		abuf = ao.playing = ao.abuf;
		ao.writing = 1;
		pthread_mutex_unlock(&ao.lock);

		info = audio_buf_node_get_info(n);
		write_all(info->buf, info->len);

		pthread_mutex_lock(&ao.lock);
		ao.writing = 0;
		ao.playing = 0;
		if (abuf != ao.abuf) {
			/* fix: the channel was disabled during a long write */
			retire(abuf);
			continue;
		}
		audio_buf_put_node(abuf, n, ABUF_FREE);
		ao.free++;
		if (!--ao.busy) pthread_cond_signal(&ao.drained);
		pthread_cond_signal(&ao.emptybuf);
	}
	pthread_mutex_unlock(&ao.lock);
	INFO("ao record thread exit\n");
	return 0;
}

static void set_factor(int vol)
{
	/* fix: a double is written in two halves on this machine */
	pthread_mutex_lock(&ao.vol_lock);
	ao.vol = volume_factor(vol);
	pthread_mutex_unlock(&ao.vol_lock);
}

static void *_ao_play_mute_thread(void *arg)
{
	char name[64];
	int v;

	sprintf(name, "ao-%s", __func__);
	prctl(PR_SET_NAME, name);
	for (v = ao.setvol; v > -30; v -= 3) {
		set_factor(v);
		usleep(150000);
	}
	set_factor(-30);
	return 0;
}

#ifndef CHIP_T21
static void *_ao_play_unmute_thread(void *arg)
{
	char name[64];
	int v;

	sprintf(name, "ao-%s", __func__);
	prctl(PR_SET_NAME, name);
	for (v = -30; v < ao.setvol; v += 3) {
		set_factor(v);
		usleep(150000);
	}
	set_factor(ao.setvol);
	return 0;
}
#endif

/* ---- device ---- */

int IMP_AO_SetPubAttr(int dev, IMPAudioIOAttr *attr)
{
	int min;

	CHECK_DEV(dev, "ao");
	CHECK_PTR(attr);
#if OSS3
	if (attr->soundmode != AUDIO_SOUND_MODE_MONO) {
		ERR("ao only support MONO.\n");
		return -1;
	}
#endif
	/* fix: a rate of 0 trapped */
	if (!attr->samplerate || (unsigned)attr->numPerFrm * 1000 / attr->samplerate % 10) {
		ERR("ao  samples(numPerFrm) must be an integer number of 10ms (10ms * n).\n");
		return -1;
	}
	ao.user_samples = attr->numPerFrm;
	min = (unsigned)attr->samplerate / 100 * 4;
	if ((unsigned)attr->numPerFrm < min) attr->numPerFrm = min;	/* the caller sees this */
	ao.attr = *attr;
	return 0;
}

int IMP_AO_GetPubAttr(int dev, IMPAudioIOAttr *attr)
{
	CHECK_DEV(dev, "ao");
	CHECK_PTR(attr);
	*attr = ao.attr;
	attr->numPerFrm = ao.user_samples;
	return 0;
}

int IMP_AO_Enable(int dev)
{
	INFO("AO Enable: %d\n", dev);
	CHECK_DEV(dev, "audio");
	if (ao.enabled) {
		ERR("Audio Device is already enabled.\n");
		return 0;
	}
	if (dsp_ao_open(&ao.dsp, &ao.attr)) goto fail;
	ao.enabled = 1;
	if (pthread_create(&ao.thread, 0, _ao_play_thread, 0)) {
		ERR("start audio device thread error\n");
		ao.enabled = 0;
		dsp_ao_close(&ao.dsp);
		goto fail;
	}
	g_audio_dev_info.ao = 1;
	return 0;
fail:
	/* fix: after an error the device counted as enabled */
	ERR("__ao_dev_init failed.\n");
	return -1;
}

int IMP_AO_Disable(int dev)
{
	INFO("AO Disable: %d\n", dev);
	CHECK_DEV(dev, "ao");
	if (!ao.enabled) {
		ERR("ao Device is already Disabled.\n");
		return 0;
	}
	/* fix: the flag was cleared without the lock, a wakeup could be lost */
	pthread_mutex_lock(&ao.lock);
	ao.enabled = 0;
	pthread_cond_signal(&ao.work);
	pthread_mutex_unlock(&ao.lock);
	pthread_join(ao.thread, 0);
	dsp_ao_close(&ao.dsp);
	audioProcess_release(&g_audio_dev_info.ao, &g_audio_dev_info.ai);
	return 0;
}

/* ---- channel ---- */

#if GEN2
static int impdbg_ao_dev_info(void *arg)
{
	char *s;
	int n;

	if (!arg) return -1;
	s = impdbg_text(arg);
	n = sprintf(s,
#if GEN3
		"\tDEV(ID:%d)\nAudioOutAttr:\n\tSamplerate:%5d\n\tbitwidth: %5d\n\tsoundmode: %5d\n"
		"\tfrmNum: %5d\n\tnumPerFrm:%5d\n\tchnCnt:%5d\n",
#else
		"\tDEV(ID:%d)\nAudioOutAttr:\n\tSamplerate:%5d\n\tbitwidth  :%5d\n\tsoundmode :%5d\n"
		"\tfrmNum    :%5d\n\tnumPerFrm :%5d\n\tchnCnt    :%5d\n",
#endif
		0, ao.attr.samplerate, ao.attr.bitwidth, ao.attr.soundmode,
		ao.attr.frmNum, ao.attr.numPerFrm, ao.attr.chnCnt);
	n += sprintf(s + n, GEN3 ?
		"ChannalAttr:\n\tminVol:%5d\n\tmaxVol:%5d\n\tsetVol:%5d\n\tGain:%5d\n" :
		"ChannalAttr:\n\tminVol:%5d\n\tmaxVol:%5d\n\tsetVol:%5d\n\tGain  :%5d\n",
		ao.minvol, ao.maxvol, ao.setvol, ao.gain);
	impdbg_done(arg, n);
	return 0;
}

static int impdbg_ao_get_frm(void *arg)
{
	return pcm_dump_cmd(&dump, arg);
}

int IMP_AO_IMPDBG_Init(void)
{
	return func_init() +
		dsys_func_share_mem_register(5, 0, GEN3 ? "impdbg_ao_dev_info" :
			"mpdbg_ao_dev_info", impdbg_ao_dev_info) +
		dsys_func_share_mem_register(5, 1, "impdbg_ao_get_frm", impdbg_ao_get_frm);
}
#endif

static char *_ao_alloc_buf(int size)
{
	char *p;

	if (size < 1) {
		ERR("fun:%s,parameter size is smaller than zero.\n", __func__);
		return 0;
	}
	p = calloc(1, size);
	if (!p) ERR("fun:%s,malloc buf failed\n", __func__);
	return p;
}

int IMP_AO_EnableChn(int dev, int chn)
{
	int size;

	INFO("AO Ch Enable: %d:%d\n", dev, chn);
	CHECK_DEV(dev, "ao");
	if (!ao.enabled) {
		ERRLN("Ao device is no enabled.\n");
		return 0;
	}
	CHECK_CHN(chn);
	/* a sender of the channel before this one may still be at work */
	pthread_mutex_lock(&ao.send_lock);
	/* fix: a second call lost the buffers of the first */
	if (ao.chn_enabled) goto done;

	size = 2 * ao.attr.numPerFrm;
	free(ao.cache);		/* when a DisableChn is not through yet */
	ao.cache = _ao_alloc_buf(size);
	if (!ao.cache) {
		pthread_mutex_unlock(&ao.send_lock);
		ERR("line:%d,ao play alloc buf failed.\n", __LINE__);
		return -1;
	}
	ao.cache_ptr = ao.cache;
	ao.cache_size = ao.cache_left = size;
	ao.hpf_cutoff = 0;
#if GEN2
	if (IMP_AO_IMPDBG_Init()) puts("ao impdbg init fail!!!");
#endif

	pthread_mutex_lock(&ao.lock);
	ao.abuf = audio_buf_alloc(ao.attr.frmNum, size, sizeof(struct ao_info));
	if (!ao.abuf) {
		pthread_mutex_unlock(&ao.lock);
		ERR("ao_buf alloc error\n");
		ERR("_ao_chn_enable failed\n");
		/* fix: the lock stayed held, the next call hung, and the cache was lost */
		free(ao.cache);
		ao.cache = 0;
		pthread_mutex_unlock(&ao.send_lock);
		return -1;
	}
	ao.total = ao.free = ao.attr.frmNum;
	ao.busy = 0;
	ao.setvol = 60;
	ao.vol = ao.unmuted_vol = 1.0;
	ao.paused_ack = 0;
	ao.waiting = ao.cache_en = 1;
	ao.chn_enabled = 1;
	pthread_cond_signal(&ao.work);
	pthread_mutex_unlock(&ao.lock);
done:
	pthread_mutex_unlock(&ao.send_lock);
	INFO("EXIT AO Ch Enable: %d:%d\n", dev, chn);
	return 0;
}

/* Wait, with the lock held, for an answer of the thread. */
static int wait_ack(int *flag, int ms)
{
	struct timespec t = deadline(ms);
	int ok;

	while (!*flag && pthread_cond_timedwait(&ao.ack, &ao.lock, &t) != ETIMEDOUT);
	ok = *flag;
	*flag = 0;
	return ok;
}

int IMP_AO_DisableChn(int dev, int chn)
{
	struct audio_buf *abuf;

	INFO("AO Ch Disable: %d:%d\n", dev, chn);
	CHECK(dev, chn);
	pthread_mutex_lock(&ao.lock);
	ao.chn_enabled = 0;
	/* fix: an old mark of the idle thread made this not wait at all */
	ao.disabled_ack = 0;
	pthread_cond_signal(&ao.work);
	wait_ack(&ao.disabled_ack, 2000);

	/*
	 * fix: the buffers were freed twice by a second call, under a sender
	 * that waits or fills one, and while the thread was still writing one
	 */
	abuf = ao.abuf;
	ao.abuf = 0;
	retire(abuf);
	pthread_cond_broadcast(&ao.emptybuf);
	pthread_cond_broadcast(&ao.drained);
	pthread_mutex_unlock(&ao.lock);

	pthread_mutex_lock(&ao.send_lock);
	if (!ao.chn_enabled) {
		free(ao.cache);
		ao.cache = 0;
	}
	pthread_mutex_unlock(&ao.send_lock);
	INFO("EXIT AO Ch Disable: %d:%d\n", dev, chn);
	return 0;
}

int IMP_AO_PauseChn(int dev, int chn)
{
	int ok;

	CHECK(dev, chn);
	pthread_mutex_lock(&ao.lock);
	ao.paused = 1;
	pthread_cond_signal(&ao.work);
	ok = wait_ack(&ao.paused_ack, 3000);
	pthread_mutex_unlock(&ao.lock);
	if (!ok) puts("warn: wait pause_complete too long time");
	return 0;
}

int IMP_AO_ResumeChn(int dev, int chn)
{
	CHECK(dev, chn);
	pthread_mutex_lock(&ao.lock);
	ao.paused = 0;
	pthread_cond_signal(&ao.work);
	pthread_mutex_unlock(&ao.lock);
	return 0;
}

int IMP_AO_ClearChnBuf(int dev, int chn)
{
	CHECK(dev, chn);
	pthread_mutex_lock(&ao.lock);
	audio_buf_clear(ao.abuf);
	/* fix: a buffer being written is still busy; the count went below 0 */
	ao.busy = ao.writing;
	ao.free = ao.total - ao.busy;
	if (dsp_ao_clear(&ao.dsp)) ERR("ao dev clear buf error!!.\n");
	pthread_mutex_unlock(&ao.lock);
	return 0;
}

int IMP_AO_QueryChnStat(int dev, int chn, IMPAudioOChnState *status)
{
	CHECK(dev, chn);
	CHECK_PTR(status);
	pthread_mutex_lock(&ao.lock);
	status->chnTotalNum = ao.total;
	status->chnFreeNum = ao.free;
	status->chnBusyNum = ao.busy;
	pthread_mutex_unlock(&ao.lock);
	return 0;
}

int IMP_AO_CacheSwitch(int dev, int chn, int cache_en)
{
	INFO("AO Ch Enable: %d:%d\n", dev, chn);
	CHECK_DEV(dev, "ao");
	if (!ao.enabled) {
		ERRLN("Ao device is no enabled.\n");
		return 0;
	}
	CHECK_CHN(chn);
	ao.cache_en = cache_en;
	return 0;
}

/* ---- frames ---- */

/*
 * 0 when there is none and block is NOBLOCK, or when the channel goes away.
 * Else the buffers stay until give_buf().
 */
static struct audio_node *_ao_get_emptybuf(IMPBlock block)
{
	struct audio_node *n = 0;

	pthread_mutex_lock(&ao.lock);
	while (ao.abuf && !(n = audio_buf_get_node(ao.abuf, ABUF_FREE)) && !block) {
		if (wait_5s(&ao.emptybuf, &ao.lock) == ETIMEDOUT)
			WARN("Audio Out Send Wait timeout\n");
	}
	if (n) ao.filling = ao.abuf;
	pthread_mutex_unlock(&ao.lock);
	return n;
}

/* Copy the cache with the volume applied. */
static struct ao_info *fill(struct audio_node *n)
{
	struct ao_info *info = audio_buf_node_get_info(n);
	double vol;

	info->buf = audio_buf_node_get_data(n);
	info->len = ao.cache_size;
	pthread_mutex_lock(&ao.vol_lock);
	vol = ao.vol;
	pthread_mutex_unlock(&ao.vol_lock);
	_audio_set_volume(ao.cache, info->buf, info->len, 16, vol);
	return info;
}

/* With ao.lock held: the buffer goes to the thread, or back if there is nothing in it. */
static void give_buf(struct audio_node *n, int full)
{
	struct audio_buf *abuf = ao.filling;

	ao.filling = 0;
	if (abuf != ao.abuf) {
		/* fix: the channel was disabled meanwhile, and perhaps enabled again */
		retire(abuf);
		return;
	}
	audio_buf_put_node(abuf, n, full ? ABUF_FULL : ABUF_FREE);
	if (!full) return;
	ao.free--;
	ao.busy++;
	pthread_cond_signal(&ao.work);
}

/* With ao.send_lock held: len fills the cache or more. */
static int send_cache(const char *buf, int len, IMPBlock block)
{
	struct audio_node *n = _ao_get_emptybuf(block);
	struct ao_info *info;
	int r = 0;

	if (!n) return -1;
	memcpy(ao.cache_ptr, buf, ao.cache_left);
	pcm_dump_write(&dump, ao.cache, ao.cache_size, 0);

	pthread_mutex_lock(&ao.hpf_lock);
	if (ao.hpf_on)
		r = hpf_filter(&hpf, hpf_api.process, ao.cache, ao.cache_size, "_ao_HPF_Filter");
	pthread_mutex_unlock(&ao.hpf_lock);
	if (r) {
		ERR("_ao_Hpf_Filter error.\n");
		goto fail;
	}
	pthread_mutex_lock(&ao.agc_lock);
	if (ao.agc_on && agc.handle)
		r = agc_run(&agc, ao.cache, ao.cache_size, "_ao_Agc_Process");
	pthread_mutex_unlock(&ao.agc_lock);
	if (r) {
		ERR("IngenicAgc_Process error.\n");
		goto fail;
	}

	info = fill(n);
	buf += ao.cache_left;
	len -= ao.cache_left;
	memcpy(ao.cache, buf, len);
	ao.cache_ptr = ao.cache + len;
	ao.cache_left = ao.cache_size - len;

	pthread_mutex_lock(&ao.lock);
	pcm_dump_write(&dump, info->buf, info->len, 1);
	pcm_dump_next(&dump);
	give_buf(n, 1);
	pthread_mutex_unlock(&ao.lock);
	return 0;
fail:
	/* fix: the buffer was lost and the lock of the effect stayed held */
	pthread_mutex_lock(&ao.lock);
	give_buf(n, 0);
	pthread_mutex_unlock(&ao.lock);
	return -1;
}

int IMP_AO_SendFrame(int dev, int chn, IMPAudioFrame *data, IMPBlock block)
{
	int r = 0;

	CHECK_PTR(data);
	CHECK_DEV(dev, "ao");
	CHECK_CHN(chn);
	DEV_ENABLED();
	if (!ao.chn_enabled) {
		ERR("%s %d Ao Channel is no enabled.\n", __func__, __LINE__);
		return -1;
	}
	if (data->len <= 0) return 0;
	if (data->len > 2 * ao.user_samples) {
		ERR("ao frame size is too big, max size is %d\n", 2 * ao.user_samples);
		return -1;
	}
	CHECK_PTR(data->virAddr);
	/* fix: two senders mixed up the cache */
	pthread_mutex_lock(&ao.send_lock);
	if (!ao.cache || data->len > ao.cache_size) {
		/* fix: the attributes were changed to longer frames meanwhile */
		r = -1;
	} else if (data->len < ao.cache_left) {
		memcpy(ao.cache_ptr, data->virAddr, data->len);
		ao.cache_ptr += data->len;
		ao.cache_left -= data->len;
	} else {
		r = send_cache((char *)data->virAddr, data->len, block);
	}
	pthread_mutex_unlock(&ao.send_lock);
	return r;
}

/*
 * Queue what is in the cache, filled up with silence, and wait until all is
 * written. The cache keeps its contents: the next SendFrame goes on filling
 * it, so its start is played again. That is how the original does it.
 */
int IMP_AO_FlushChnBuf(int dev, int chn)
{
	struct audio_node *n;
	int r;

	CHECK(dev, chn);
	/* fix: without a channel there is no cache and no queue */
	if (!ao.chn_enabled) {
		ERR("%s %d Ao Channel is no enabled.\n", __func__, __LINE__);
		return -1;
	}
	pthread_mutex_lock(&ao.send_lock);
	if (!ao.cache) {
		pthread_mutex_unlock(&ao.send_lock);
		return -1;
	}
	if (ao.cache_left > 0) memset(ao.cache_ptr, 0, ao.cache_left);
	n = _ao_get_emptybuf(BLOCK);
	if (n) fill(n);

	pthread_mutex_lock(&ao.lock);
	ao.waiting = 0;
	/* fix: nothing was queued but counted when there was no buffer */
	if (n) give_buf(n, 1);
	pthread_mutex_unlock(&ao.send_lock);
	if (ao.busy && ao.abuf) {
		if (wait_5s(&ao.drained, &ao.lock) == ETIMEDOUT)
			WARN(OSS3 ? "_ao_sync_wait timeout\n" : "_ao_flush_wait timeout\n");
	}
	pthread_mutex_unlock(&ao.lock);
	r = dsp_ao_sync(&ao.dsp);
	if (r) ERR(OSS3 ? "ao dev sync chn buf error!!.\n" : "ao dev flushchn buf error!!.\n");
	return r;
}

/* ---- gain control ---- */

static void agc_free(void)
{
	if (!agc.handle) return;
	agc.api.free(agc.handle);
	agc.handle = 0;
	audioProcess_unref();
}

static void _set_aoAgcEnableFlag(void)
{
	if (ao.enabled) ao.agc_on = 1;
	else ERRLN("Ao device is no enabled.\n");
}

static void _reset_aoAgcEnableFlag(void)
{
	if (!ao.enabled) ERRLN("Ao device is no enabled.\n");
	ao.agc_on = 0;
}

int IMP_AO_EnableAgc(IMPAudioIOAttr *attr, IMPAudioAgcConfig config)
{
	struct agc_config cfg = { config.TargetLevelDbfs, config.CompressionGaindB, 1 };

	INFO("AO Enable AGC\n");
	INFO("AO AGC ENABLE: targetLevelDbfs = %d, compressionGaindB = %d, limiterEnable = %d\n",
		cfg.target_level_dbfs, cfg.compression_gain_db, 1);
	CHECK_PTR(attr);
	/* fix: a sender could run the old handle while it was replaced */
	pthread_mutex_lock(&ao.agc_lock);
	if (init_audioProcess_library("libaudioProcess.so")) {
		ERR("fun:%s,init audioProcess library failed\n", __func__);
		goto fail;
	}
	if (load_agc(&agc.api)) {
		ERR("line:%d get fun address failed\n", __LINE__);
		goto fail;
	}
	/* fix: a second call lost the handle of the first */
	agc_free();
	agc.handle = agc.api.create();
	if (!agc.handle) {
		ERR("fun:%s,agc create error.\n", __func__);
		goto fail;
	}
	audioProcess_ref();
	agc.samples = effect_samples(attr->samplerate);
	if (!agc.samples) {
		ERR("WebRtcAgc do not supoort samplerate: %d\n", attr->samplerate);
		goto fail;
	}
	if (agc.api.set_config(agc.handle, 0, 255, agc_mode, attr->samplerate, cfg)) {
		ERR("fun:%s agc set config error\n", __func__);
		goto fail;
	}
	_set_aoAgcEnableFlag();
	pthread_mutex_unlock(&ao.agc_lock);
	return 0;
fail:
	/* fix: the handle was lost */
	ao.agc_on = 0;
	agc_free();
	pthread_mutex_unlock(&ao.agc_lock);
	return -1;
}

int IMP_AO_DisableAgc(void)
{
	INFO("AO AGC DISABLE\n");
	pthread_mutex_lock(&ao.agc_lock);
	if (agc.handle) {
		_reset_aoAgcEnableFlag();
		agc_free();
	} else {
		WARN("AO AGC NOT ENABLED\n");
	}
	pthread_mutex_unlock(&ao.agc_lock);
	return 0;
}

/* ---- high-pass filter ---- */

static void _set_aoHpfEnableFlag(void)
{
	if (ao.enabled) ao.hpf_on = 1;
	else ERRLN("Ao device is no enabled.\n");
}

static void _reset_aoHpfEnableFlag(void)
{
	if (!ao.enabled) ERRLN("Ao device is no enabled.\n");
	ao.hpf_on = 0;
}

#if GEN2
static void _set_aoHpfCutoffFrequency(int cutoff)
{
	if (ao.enabled) ao.hpf_cutoff = cutoff;
	else ERRLN("Ao device is no enabled.\n");
}

int IMP_AO_SetHpfCoFrequency(int cutoff)
{
	_set_aoHpfCutoffFrequency(cutoff);
	return 0;
}
#endif

int IMP_AO_EnableHpf(IMPAudioIOAttr *attr)
{
	char version[32];

	INFO("AO HPF ENABLE\n");
	CHECK_PTR(attr);
	if (ao.hpf_cutoff < 0 || ao.hpf_cutoff > attr->samplerate) {
		ERR("HPF cut-off frequency is illegal.\n");
		return -1;
	}
	if (init_audioProcess_library("libaudioProcess.so")) {
		ERR("fun:%s,init audioProcess library failed\n", __func__);
		return -1;
	}
	pthread_mutex_lock(&ao.hpf_lock);
	if (load_hpf(&hpf_api)) {
		ERR("line:%d get fun address failed\n", __LINE__);
		pthread_mutex_unlock(&ao.hpf_lock);
		return -1;
	}
	Hpf_Version(version, sizeof version);
	INFO("HPF version is: %s\n", version);
	hpf_setup(&hpf, hpf_api.create, attr->samplerate, ao.hpf_cutoff, hpf_coef);
	_set_aoHpfEnableFlag();
	pthread_mutex_unlock(&ao.hpf_lock);
	return 0;
}

int IMP_AO_DisableHpf(void)
{
	INFO("AO HPF DISABLE\n");
	pthread_mutex_lock(&ao.hpf_lock);
	_reset_aoHpfEnableFlag();
	pthread_mutex_unlock(&ao.hpf_lock);
	return 0;
}

/* ---- volume and gain ---- */

static int soft(void *(*fn)(void *), const char *who)
{
	pthread_t t;

	if (pthread_create(&t, 0, fn, 0)) {
		ERR("[ERROR] %s: pthread_create Ao Play failed\n", who);
#ifdef CHIP_T21
		return -1;
	}
	pthread_join(t, 0);
#else
		/* fix: detached a thread that does not exist */
		return 0;
	}
	pthread_detach(t);
#endif
	return 0;
}

/* Fade out and in, 3 steps every 150 ms, in the background. */
int IMP_AO_Soft_Mute(int dev, int chn)
{
	CHECK_DEV(dev, "audio");
	DEV_ENABLED();
	CHECK_CHN(chn);
	return soft(_ao_play_mute_thread, __func__);
}

int IMP_AO_Soft_UNMute(int dev, int chn)
{
	CHECK(dev, chn);
#ifdef CHIP_T21
	set_factor(ao.setvol);
	return 0;
#else
	return soft(_ao_play_unmute_thread, __func__);
#endif
}

int IMP_AO_SetVolMute(int dev, int chn, int mute)
{
	CHECK(dev, chn);
	if ((unsigned)mute > 1) {
		ERR("Invalid AO Mute Value.\n");
		return -1;
	}
	pthread_mutex_lock(&ao.vol_lock);
	ao.vol = mute ? 0 : ao.unmuted_vol;
	ao.mute = mute;
	pthread_mutex_unlock(&ao.vol_lock);
	return 0;
}

int IMP_AO_SetVol(int dev, int chn, int vol)
{
	CHECK(dev, chn);
	INFO("AO Set Vol: %d\n", vol);
	vol = clampi(vol, -30, 120);
	pthread_mutex_lock(&ao.vol_lock);
	ao.minvol = -30;
	ao.maxvol = 120;
	ao.vol = ao.unmuted_vol = volume_factor(vol);
	ao.setvol = vol;
	pthread_mutex_unlock(&ao.vol_lock);
	return 0;
}

int IMP_AO_GetVol(int dev, int chn, int *vol)
{
	CHECK(dev, chn);
	CHECK_PTR(vol);
	*vol = ao.setvol;
	INFO("AO Get Vol: %d\n", *vol);
	return 0;
}

int IMP_AO_SetGain(int dev, int chn, int gain)
{
	CHECK(dev, chn);
	INFO("AO Get Gain: %d\n", gain);
	gain = clampi(gain, 0, 31);
	if (dsp_ao_set_gain(&ao.dsp, gain)) ERR("Set ao Play Gain Error.\n");
	ao.gain = gain;
	return 0;
}

int IMP_AO_GetGain(int dev, int chn, int *gain)
{
	CHECK(dev, chn);
	CHECK_PTR(gain);
	*gain = ao.gain;
	INFO("AO Get Gain: %d\n", *gain);
	return 0;
}

#if HAVE_DGAIN
int IMP_AO_SetDigitalGain(int dev, int chn, int gain)
{
	CHECK(dev, chn);
	INFO("AO Set Digital Gain: %d\n", gain);
	gain = clampi(gain, 0, 255);
	if (dsp_ao_set_dgain(&ao.dsp, gain)) ERR("err: __ai_dev_set_dgain\n");
	ao.dgain = gain;
	return 0;
}

int IMP_AO_GetDigitalGain(int dev, int chn, int *gain)
{
	CHECK(dev, chn);
	CHECK_PTR(gain);
	*gain = ao.dgain;
	INFO("AO Get Gain: %d\n", *gain);
	return 0;
}
#endif

#if GEN3
static void algo_agc(const char *who)
{
	IMPAudioAgcConfig cfg = { 3, 1 };
	char s[64];
	int on = profile_on("AGC_AO", "AGC_enable");

	if (on < 0) {
		ERR("%s: cannot find the value of AGC_AO:AGC_enable\n", who);
		return;
	}
	if (!on) {
		ERR("%s: AGC_AO  is disable\n", who);
		return;
	}
	agc_mode = 2;
	if (profile_get("AGC_AO", "set_mode", s, sizeof s) < 0)
		ERR("%s: cannot find the value of AGC_AO:set_mode,use  default kAdaptiveDigital\n", who);
	else if (!strcmp(s, "kAdaptiveAnalog"))
		agc_mode = 1;
	else if (!strcmp(s, "kFixedDigital"))
		agc_mode = 3;
	else if (strcmp(s, "kAdaptiveDigital"))
		ERR("%s: select AGC_AO:level (kFixedDigital/kAdaptiveAnalog/kAdaptiveAnalog).use defualt kAdaptiveDigital \n", who);
	if (profile_get("AGC_AO", "set_target_level_dbfs", s, sizeof s) < 0)
		ERR("%s: cannot find the value of AGC_AO:set_target_level_dbfs, use default 3\n", who);
	else
		cfg.TargetLevelDbfs = atoi(s);
	if (profile_get("AGC_AO", "set_compression_gain_db", s, sizeof s) < 0)
		ERR("%s: cannot find the value of AGC_AO:set_compression_gain_db, use default 1\n", who);
	else
		cfg.CompressionGaindB = atoi(s);
	if (IMP_AO_EnableAgc(&ao.attr, cfg)) ERR("%s: enable agc is fail \n", who);
}

static void algo_hpf(const char *who)
{
	char s[64];
	int on = profile_on("HP_AO", "HP_enable");

	if (on < 0) {
		ERR("%s: cannot find the value of HP_AO:HP_enable\n", who);
		return;
	}
	if (!on) {
		ERR("%s: HP_AO is disbale\n", who);
		return;
	}
	if (profile_get("HP_AO", "cofrequency", s, sizeof s) < 0) {
		ERR("%s: cannot find the value of HP_AO:cofrequency, use default 400\n", who);
		ao.hpf_cutoff = 400;
	} else {
		ao.hpf_cutoff = atoi(s);
	}
	if (IMP_AO_EnableHpf(&ao.attr)) ERR("%s: enable hpf is fail \n", who);
}

/* Enable the effects as the profile says. */
int IMP_AO_EnableAlgo(int dev, int chn)
{
	CHECK_DEV(dev, "ao");
	CHECK_CHN(chn);
	algo_agc(__func__);
	algo_hpf(__func__);
	return 0;
}

int IMP_AO_DisableAlgo(int dev, int chn)
{
	CHECK_DEV(dev, "ao");
	CHECK_CHN(chn);
	if (ao.agc_on) IMP_AO_DisableAgc();
	if (ao.hpf_on) IMP_AO_DisableHpf();
	return 0;
}
#endif

int _ao_get_buf_size(void)
{
	return 2 * ao.attr.numPerFrm;
}
