/* SPDX-License-Identifier: MIT */
/*
 * The digital microphone array: up to 4 microphones, interleaved. It works
 * like ai.c without the effects other than echo cancelling, which goes over
 * one of the microphones and puts its result behind the raw samples.
 */
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include "abuf.h"
#include "audio_common.h"
#include "audio_process.h"
#include "deps.h"
#include "dsp.h"
#include "imp_dmic.h"
#include "profile.h"

#if HAVE_DMIC

#define TAG "dmic"

struct dmic_data {
	struct audio_node *node;
	int64_t ts;
	int len;		/* of the raw samples */
	int16_t pcm[];
};

static struct dmic {
	int enabled, running;
	struct dsp dsp;
	pthread_t thread;
	int need_aec, aec_id;
	IMPDmicAttr attr;
	pthread_mutex_t lock;		/* flags and hand-shake */
	pthread_cond_t cond;

	int chn_enabled, depth;
	int nodes, samples, mics;	/* of the buffers in use */
	int minvol, maxvol, setvol, gain;
	double vol;
	struct audio_buf *abuf;
	pthread_mutex_t chn_lock;	/* the queues */
	pthread_cond_t ready;
	int stopped, ref_stopped;
	pthread_cond_t stopped_cond, ref_stopped_cond;

	int ref_on, aec_on;
	int16_t *ref_buf;		/* one mono frame for each node */
	void *aec;
	pthread_mutex_t aec_lock;
} dmic = {
	.dsp.fd = -1,
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.chn_lock = PTHREAD_MUTEX_INITIALIZER,
	.aec_lock = PTHREAD_MUTEX_INITIALIZER,
	.cond = PTHREAD_COND_INITIALIZER,
	.ready = PTHREAD_COND_INITIALIZER,
	.stopped_cond = PTHREAD_COND_INITIALIZER,
	.ref_stopped_cond = PTHREAD_COND_INITIALIZER,
};

static struct aec_api aec_api;

/* fix: negative numbers and NULL pointers passed all checks */
#define FAIL(fmt) do { ERR(fmt, __func__); return -1; } while (0)
#define CHECK_DEV(n, text) do { if (n) FAIL(text); } while (0)
#define CHECK_CHN(n, text) do { if (n) FAIL(text); } while (0)
#define CHECK_PTR(p) do { if (!(p)) FAIL("fun:%s,parameters is invalid.\n"); } while (0)
#define DEV_ENABLED() do { if (!dmic.enabled) \
	FAIL("fun:%s, dmic device is no enabled.\n"); } while (0)
#define CHN_ENABLED() do { if (!dmic.chn_enabled) \
	FAIL("fun:%s, dmic channel is no enabled.\n"); } while (0)

/* The checks of most calls on a running channel. */
#define CHECK(dev, chn) do { \
	CHECK_DEV(dev, "fun:%s, Invalid dmic device ID.\n"); \
	CHECK_CHN(chn, "fun:%s, Invalid dmic channel ID.\n"); \
	DEV_ENABLED(); CHN_ENABLED(); } while (0)
/* The same with the second set of texts. */
#define CHECK2(dev, chn) do { \
	CHECK_DEV(dev, "fun:%s,Invalid dmic device ID.\n"); \
	CHECK_CHN(chn, "fun:%s,Invalid dmic channel ID.\n"); \
	DEV_ENABLED(); CHN_ENABLED(); } while (0)

/* ---- record thread ---- */

static void _dmic_thread_wait(void)
{
	if (wait_5s(&dmic.cond, &dmic.lock) == ETIMEDOUT)
		printf("info:(%s,%d), dmic_thread_wait timeout!!!.\n", __func__, __LINE__);
}

/* Wait until the channel is enabled. Returns 0 when the device goes away. */
static int wait_work(void)
{
	int run;

	pthread_mutex_lock(&dmic.lock);
	while (dmic.enabled && !dmic.chn_enabled) {
		dmic.stopped = 1;
		pthread_cond_signal(&dmic.stopped_cond);
		_dmic_thread_wait();
	}
	if (dmic.chn_enabled && !dmic.ref_on) {
		dmic.ref_stopped = 1;
		pthread_cond_signal(&dmic.ref_stopped_cond);
	}
	run = dmic.enabled;
	pthread_mutex_unlock(&dmic.lock);
	return run;
}

static void run_aec(struct dmic_data *a, int16_t *ref)
{
	int16_t *out = a->pcm + dmic.samples * dmic.mics;
	struct aec_io io = { ref, out, out, 2 * dmic.samples };
	int i;

	pthread_mutex_lock(&dmic.aec_lock);
	for (i = 0; i < dmic.samples; i++)
		out[i] = a->pcm[i * dmic.mics + dmic.aec_id];
	if (dmic.aec_on && aec_api.process(dmic.aec, &io))
		ERR("dmic aec process error.\n");
	pthread_mutex_unlock(&dmic.aec_lock);
}

static int record(const char *who)
{
	struct audio_node *n;
	struct dmic_data *a;
	int16_t *ref = 0;
	int64_t ts = 0;
	int len = 2 * dmic.samples * dmic.mics;

	pthread_mutex_lock(&dmic.chn_lock);
	n = audio_buf_get_node(dmic.abuf, ABUF_FREE);
	/* the application is late: drop its oldest frame */
	if (!n) n = audio_buf_get_node(dmic.abuf, ABUF_FULL);
	if (n && (dmic.ref_on || dmic.aec_on) && dmic.ref_buf)
		ref = dmic.ref_buf + dmic.samples * audio_buf_node_index(n);
	pthread_mutex_unlock(&dmic.chn_lock);
	if (!n) {
		printf("error:(%s,%d),dmic thread cat not get full buf.\n", who, __LINE__);
		return -1;
	}
	a = audio_buf_node_get_data(n);

	if (!ref && (dmic.ref_on || dmic.aec_on)) {
		ERR("dmic ref enabled but ref buf is NULL.\n");
		len = -1;
	} else {
		len = dsp_dmic_read(&dmic.dsp, a->pcm, ref, len, &ts);
	}
	if (len < 0) {
		printf("error:(%s,%d),_dmic_dev_read ret = %d.\n", who, __LINE__, len);
		return -1;
	}
	if (GEN3 && !ts) {	/* the driver had nothing */
		pthread_mutex_lock(&dmic.chn_lock);
		audio_buf_put_node(dmic.abuf, n, ABUF_FREE);
		pthread_mutex_unlock(&dmic.chn_lock);
		return 0;
	}
	a->ts = GEN3 ? ts - timestamp_base - 20000 : IMP_System_GetTimeStamp();
	a->node = n;
	a->len = len;
	if (dmic.aec_on && ref) run_aec(a, ref);
	_audio_set_volume(a->pcm, a->pcm, a->len, 16, dmic.vol);

	pthread_mutex_lock(&dmic.chn_lock);
	audio_buf_put_node(dmic.abuf, n, ABUF_FULL);
	pthread_cond_signal(&dmic.ready);
	pthread_mutex_unlock(&dmic.chn_lock);
	return 0;
}

static void *_dmic_record_thread(void *arg)
{
#if OSS3
	prctl(PR_SET_NAME, __func__);
#endif
	while (wait_work() && !record(__func__));
	INFO("dmic record thread exit.\n");

	/* fix: a thread that ended after an error was waited for for ever */
	pthread_mutex_lock(&dmic.lock);
	dmic.running = 0;
	pthread_cond_broadcast(&dmic.stopped_cond);
	pthread_cond_broadcast(&dmic.ref_stopped_cond);
	pthread_mutex_unlock(&dmic.lock);
	return 0;
}

/* Wait, with dmic.lock held, until the thread has seen a cleared flag. */
static int disable_wait(int *stopped, pthread_cond_t *cond, void (*late)(void))
{
	int r;

	*stopped = 0;
	r = wait_thread(cond, &dmic.lock, &dmic.running, stopped, late);
	*stopped = 0;
	return r;
}
static void late(void) { WARN("dmic_chn_disable_wait timeout\n"); }
static void ref_late(void) { WARN("dmic_chn_disable_ref_wait timeout\n"); }

/* ---- device ---- */

/* Which microphone the echo canceller takes, and if there is to be one. */
int IMP_DMIC_SetUserInfo(int dev, int aec_id, int need_aec)
{
	CHECK_DEV(dev, "fun:%s, Invalid dmic device ID.\n");
	if ((unsigned)aec_id > 3)
		FAIL("fun:%s, Invalid aecDmicId: the range of aecDmicId is 0 to 3.\n");
	dmic.need_aec = !!need_aec;
	dmic.aec_id = aec_id;
	return 0;
}

int IMP_DMIC_SetPubAttr(int dev, IMPDmicAttr *attr)
{
	if (dev) {
		INFO("fun:%s, Invalid Dmic device ID.\n", __func__);
		return -1;
	}
	CHECK_PTR(attr);
	/* fix: a count below 1 and a rate of 0 were let through or trapped */
	if (attr->chnCnt > MAX_DMIC || DMIC_MICS(attr->chnCnt) < 1)
		FAIL("fun:%s,set dmic pub attr error, Invalid Chn cnt.\n");
	if (!attr->samplerate || (unsigned)attr->numPerFrm * 1000 / attr->samplerate % 10)
		FAIL("fun:%s,dmic samples(numPerFrm) must be an integer number of 10ms (10ms * n).\n");
	dmic.attr = *attr;
	return 0;
}

int IMP_DMIC_GetPubAttr(int dev, IMPDmicAttr *attr)
{
	CHECK_DEV(dev, "fun:%s, Invalid dmic device ID.\n");
	CHECK_PTR(attr);
	*attr = dmic.attr;
	return 0;
}

int IMP_DMIC_Enable(int dev)
{
	int r;

	INFO("DMIC Enable:%d.\n", dev);
	if (dev) {
		ERR("Invalid dmic device ID.\n");
		return -1;
	}
	if (dmic.enabled) {
		ERR("fun:%s,dmic device is already enabled.\n", __func__);
		return 0;
	}
	if (dmic.attr.soundmode != DMIC_SOUND_MODE_MONO)
		FAIL("fun:%s,sound mode error, only support AUDIO_SOUND_MODE_MONO\n");
	if (dmic.attr.bitwidth != DMIC_BIT_WIDTH_16) {
		/* fix: the text has two %s and there was one argument */
		ERR("fun:%s, fun:%s,dmic in bit width error, onlysupport AUDIO_BIT_WIDTH_16.\n",
			__func__, __func__);
		return -1;
	}
	r = dsp_dmic_open(&dmic.dsp, &dmic.attr);
	if (r) {
		ERR("fun:%s,__dmic_dev_init error.\n", __func__);
		return r;
	}
	dmic.enabled = dmic.running = 1;
	r = pthread_create(&dmic.thread, 0, _dmic_record_thread, 0);
	if (r) {
		ERR("fun:%s, record thread create error %s.\n", __func__, strerror(errno));
		/* fix: the device stayed enabled without a thread */
		dmic.enabled = dmic.running = 0;
		dsp_dmic_close(&dmic.dsp);
	}
	return r;
}

int IMP_DMIC_Disable(int dev)
{
	INFO("DMIC Disable:%d.\n", dev);
	CHECK_DEV(dev, "fun:%s,Invalid dmic device ID.\n");
	if (!dmic.enabled) {
		ERR("fun:%s,dmic device is already Disabled.\n", __func__);
		return 0;
	}
	pthread_mutex_lock(&dmic.lock);
	dmic.enabled = 0;
	pthread_cond_signal(&dmic.cond);
	pthread_mutex_unlock(&dmic.lock);
	pthread_join(dmic.thread, 0);
	dsp_dmic_close(&dmic.dsp);
	return 0;
}

/* ---- channel ---- */

int IMP_DMIC_SetChnParam(int dev, int chn, IMPDmicChnParam *param)
{
	CHECK_DEV(dev, "fun:%s, Invalid dmic device ID.\n");
	CHECK_CHN(chn, "fun:%s, Invalid dmic channel ID.\n");
	CHECK_PTR(param);
	if (param->usrFrmDepth < 2 || param->usrFrmDepth > dmic.attr.frmNum)
		FAIL("error:(%s),dmic channel usrFrmDepth.\n");
	dmic.depth = param->usrFrmDepth;
	return 0;
}

int IMP_DMIC_GetChnParam(int dev, int chn, IMPDmicChnParam *param)
{
	CHECK_DEV(dev, "fun:%s,Invalid dmic device ID.\n");
	CHECK_CHN(chn, "fun:%s,Invalid dmic chnnel ID.\n");
	CHECK_PTR(param);
	if (!dmic.enabled) FAIL("error:fun:%s,dmic device is no enabled.\n");
	param->usrFrmDepth = dmic.depth;
	return 0;
}

int IMP_DMIC_EnableChn(int dev, int chn)
{
	int size;

	ERR("DMIC Enable Chn:%d-%d.\n", dev, chn);
	CHECK_DEV(dev, "fun:%s, Invalid dmic device Id.\n");
	/* fix: channel 1 was accepted, which lies behind the array */
	CHECK_CHN(chn, "fun:%s, Invalid dmic channel.\n");
	DEV_ENABLED();
	if (dmic.chn_enabled) {
		ERR("fun:%s,dmic channel is already enabled.\n", __func__);
		return 0;
	}
	if (dmic.depth < 2 || dmic.depth > dmic.attr.frmNum)
		FAIL("fun:%s,The channel prameter are not set.\n");

	pthread_mutex_lock(&dmic.chn_lock);
	/*
	 * fix: there is always room for the output of the echo canceller, it
	 * ran over the end when need_aec was not set
	 */
	size = 2 * (DMIC_MICS(dmic.attr.chnCnt) + 1) * dmic.attr.numPerFrm + 24;
	dmic.abuf = audio_buf_alloc(dmic.depth, size, 0);
	if (!dmic.abuf) {
		/* fix: the lock stayed held */
		pthread_mutex_unlock(&dmic.chn_lock);
		FAIL("error:(%s),dmic buf alloc failed.\n");
	}
	/* fix: later changes of the attributes must not resize live buffers */
	dmic.nodes = dmic.depth;
	dmic.samples = dmic.attr.numPerFrm;
	dmic.mics = DMIC_MICS(dmic.attr.chnCnt);
	if (dmic.ref_buf) {
		free(dmic.ref_buf);
		dmic.ref_buf = calloc(dmic.nodes, 2 * dmic.samples);
	}
	pthread_mutex_unlock(&dmic.chn_lock);
	dmic.setvol = 60;
	dmic.vol = 1.0;

	pthread_mutex_lock(&dmic.lock);
	dmic.chn_enabled = 1;
	pthread_cond_signal(&dmic.cond);
	pthread_mutex_unlock(&dmic.lock);
	ERR("EXIT DMIC Enable Chn:%d-%d.\n", dev, chn);
	return 0;
}

int IMP_DMIC_DisableChn(int dev, int chn)
{
	INFO("DMIC Disable Chn.\n");
	CHECK_DEV(dev, "fun:%s, Invalid dmic device Id.\n");
	CHECK_CHN(chn, "fun:%s,Invalid dmic device Id.\n");
	DEV_ENABLED();
	if (!dmic.chn_enabled) FAIL("fun:%s, dmic device is already enable.\n");

	pthread_mutex_lock(&dmic.lock);
	dmic.chn_enabled = 0;
	if (!dmic.running) ERR("disable chn dmic thread has exit!.\n");
	if (disable_wait(&dmic.stopped, &dmic.stopped_cond, late)) {
		dmic.chn_enabled = 1;
		pthread_mutex_unlock(&dmic.lock);
		FAIL("fun:%s, the driver blocks, dmic channel stays on.\n");
	}
	pthread_mutex_unlock(&dmic.lock);

	/* fix: a reader that waits for a frame went on with freed buffers */
	pthread_mutex_lock(&dmic.chn_lock);
	audio_buf_free(dmic.abuf);
	dmic.abuf = 0;
	pthread_cond_broadcast(&dmic.ready);
	pthread_mutex_unlock(&dmic.chn_lock);
	ERR("EXIT DMIC Disable Chn.\n");
	return 0;
}

/* ---- frames ---- */

/* With chn_lock held; -1 when the channel was disabled meanwhile. */
static int _dmic_polling_frame_wait(void)
{
	/* fix: waited on the condition without holding the lock */
	while (dmic.abuf && !audio_buf_try_get_node(dmic.abuf, ABUF_FULL))
		if (wait_5s(&dmic.ready, &dmic.chn_lock) == ETIMEDOUT)
			WARN("fun:%s,polling frame wait timeout.\n", __func__);
	return dmic.abuf ? 0 : -1;
}

static struct dmic_data *next_data(IMPBlock block)
{
	struct audio_node *n = 0;

	pthread_mutex_lock(&dmic.chn_lock);
	while (dmic.abuf && !(n = audio_buf_get_node(dmic.abuf, ABUF_FULL)))
		if (block || _dmic_polling_frame_wait()) break;
	pthread_mutex_unlock(&dmic.chn_lock);
	return n ? audio_buf_node_get_data(n) : 0;
}

static void give(IMPDmicFrame *f, void *pcm, int64_t ts, int len)
{
	f->bitwidth = dmic.attr.bitwidth;
	f->soundmode = dmic.attr.soundmode;
	f->virAddr = pcm;
	f->timeStamp = ts;
	f->len = len;
}

int IMP_DMIC_GetFrame(int dev, int chn, IMPDmicChnFrame *frm, IMPBlock block)
{
	struct dmic_data *a;

	CHECK(dev, chn);
	if (!frm) {
		ERR("fun:%s,prameter is invalid.\n", "_dmic_get_frame");
		return -1;
	}
	if (!(a = next_data(block))) return -1;
	give(&frm->rawFrame, a->pcm, a->ts, a->len);
	frm->rawFrame.phyAddr = frm->rawFrame.seq = 0;
	if (dmic.aec_on) {
		give(&frm->aecFrame, a->pcm + dmic.samples * dmic.mics, a->ts, a->len / dmic.mics);
		frm->aecFrame.phyAddr = frm->aecFrame.seq = 0;
	}
	return 0;
}

/* The reference comes without a time stamp. */
int IMP_DMIC_GetFrameAndRef(int dev, int chn, IMPDmicChnFrame *frm, IMPDmicFrame *ref, IMPBlock block)
{
	struct dmic_data *a;

	INFO("DMIC_GetFrameAndRef\n");
	CHECK(dev, chn);
	if (!frm || !ref) {
		ERR("fun:%s,parameters is invalid.\n", "_dmic_get_frameAndref");
		return -1;
	}
	/* fix: without reference buffers the address was wild */
	if (!dmic.ref_buf) {
		ERR("dmic ref enabled but ref buf is NULL.\n");
		return -1;
	}
	/* fix: without data and NOBLOCK the result was not set */
	if (!(a = next_data(block))) return -1;
	give(&frm->rawFrame, a->pcm, a->ts, a->len);
	frm->rawFrame.phyAddr = frm->rawFrame.seq = 0;
	give(ref, dmic.ref_buf + dmic.samples * audio_buf_node_index(a->node), 0, a->len / dmic.mics);
	return 0;
}

int IMP_DMIC_PollingFrame(int dev, int chn, unsigned int timeout_ms)
{
	int r;

	CHECK_DEV(dev, "fun:%s, Invalid dmic device ID.\n");
	CHECK_CHN(chn, "fun:%s, Invalid dmic channel.\n");
	DEV_ENABLED();
	CHN_ENABLED();
	pthread_mutex_lock(&dmic.chn_lock);
	r = _dmic_polling_frame_wait();
	pthread_mutex_unlock(&dmic.chn_lock);
	return r;
}

int IMP_DMIC_ReleaseFrame(int dev, int chn, IMPDmicChnFrame *frm)
{
	CHECK_DEV(dev, "fun:%s, Invalid dmic device ID.\n");
	CHECK_CHN(chn, "fun:%s, Invalid dmic channel.\n");
	DEV_ENABLED();
	CHN_ENABLED();
	if (!frm) {
		ERR("fun:%s, parameter is empty.\n", "_dmic_release_frame");
		return -1;
	}
	pthread_mutex_lock(&dmic.chn_lock);
	/* fix: a frame released twice, or not from here, broke the queues */
	if (dmic.abuf)
		audio_buf_give_back(dmic.abuf,
			(char *)frm->rawFrame.virAddr - offsetof(struct dmic_data, pcm));
	pthread_mutex_unlock(&dmic.chn_lock);
	return 0;
}

/* ---- reference frames and echo cancelling ---- */

static int _dmic_ref_enable(void)
{
	int offset = 0;
	int r = dsp_dmic_enable_aec(&dmic.dsp, &offset);

	if (r) {
		puts(OSS3 ? "err: __dmic_dev_enable_aec" : "err: __ai_dev_enable_aec");
		return r;
	}
	if (OSS3) printf("dmic aec offset = %d\n", offset);
	pthread_mutex_lock(&dmic.chn_lock);
	/* still there when the driver blocked at the last disable */
	if (!dmic.ref_buf) dmic.ref_buf = calloc(dmic.nodes, 2 * dmic.samples);
	pthread_mutex_unlock(&dmic.chn_lock);
	if (dmic.ref_buf) return 0;
	ERR("error:(%s,%d),dmic ref malloc error.\n", __func__, __LINE__);
	dsp_dmic_disable_aec(&dmic.dsp);
	return -1;
}

static int _dmic_ref_disable(void)
{
	int r = dsp_dmic_disable_aec(&dmic.dsp);

	if (r) puts("error:dmic dev disable.");
	return r;
}

static int ref_free(void)
{
	int on = dmic.ref_on;

	pthread_mutex_lock(&dmic.lock);
	if (!dmic.running)
		ERR("fun:%s,disable ref dmic thread has exit!.\n", "_dmic_chn_disable_ref_wait");
	dmic.ref_on = 0;
	if (disable_wait(&dmic.ref_stopped, &dmic.ref_stopped_cond, ref_late)) {
		dmic.ref_on = on;
		pthread_mutex_unlock(&dmic.lock);
		FAIL("fun:%s, the driver blocks, dmic reference stays on.\n");
	}
	pthread_mutex_lock(&dmic.chn_lock);
	free(dmic.ref_buf);
	dmic.ref_buf = 0;
	pthread_mutex_unlock(&dmic.chn_lock);
	pthread_mutex_unlock(&dmic.lock);
	return 0;
}

int IMP_DMIC_EnableAecRefFrame(int dev, int chn, int aodev, int aochn)
{
	INFO("DMIC_EnableAecRefFrame.\n");
	CHECK(dev, chn);
	if (dmic.aec_on) {
		ERR("error:(%s,%d),internal AEC has enabled. . AEC and Ref can not enable both.\n",
			__func__, __LINE__);
		return -1;
	}
	/* fix: a second call lost the buffers of the first */
	if (dmic.ref_on) return 0;
	if (_dmic_ref_enable()) {
		ERR("error:(%s,%d),dmic_ref_enable error.\n", __func__, __LINE__);
		return -1;
	}
	dmic.ref_on = 1;
	return 0;
}

int IMP_DMIC_DisableAecRefFrame(int dev, int chn, int aodev, int aochn)
{
	INFO("DMIC_DisableAecRefFrame.\n");
	CHECK(dev, chn);
	if (!dmic.ref_on) FAIL("fun:%s, dmic ref is not enaled.\n");
	if (_dmic_ref_disable()) {
		ERR("%s,%d, _dmic_ref disable error.\n", __func__, __LINE__);
		return -1;
	}
	return ref_free();
}

int IMP_DMIC_EnableAec(int dev, int chn, int aodev, int aochn)
{
	CHECK2(dev, chn);
	if (dmic.ref_on) {
		ERR("error:(%s,%d),dmic ref has enabled. . AEC and Ref can not enable both.\n",
			__func__, __LINE__);
		return 0;
	}
	/* fix: a second call lost the handle and the buffers of the first */
	if (dmic.aec_on) return 0;
	if (init_audioProcess_library("libaudioProcess.so"))
		FAIL("fun:%s,init audioProcess library failed\n");
	if (load_aec(&aec_api)) {
		ERR("error:(%s,%d), get fun address failed.\n", __func__, __LINE__);
		return -1;
	}
	pthread_mutex_lock(&dmic.aec_lock);
	dmic.aec = aec_api.create(dmic.attr.samplerate, GEN3 ? pathbuff : 0);
	if (!dmic.aec) {
		ERR("fun:%s,aec create error.\n", __func__);
		pthread_mutex_unlock(&dmic.aec_lock);
		return -1;
	}
	if (_dmic_ref_enable()) {
		ERR("error:(%s,%d), dmic ref enable error.\n", __func__, __LINE__);
		/* fix: the lock stayed held and the handle was lost */
		aec_api.free(dmic.aec);
		dmic.aec = 0;
		pthread_mutex_unlock(&dmic.aec_lock);
		return -1;
	}
	if (OSS3) INFO("DMIC AEC Enable.\n");
	audioProcess_ref();
	dmic.aec_on = 1;
	pthread_mutex_unlock(&dmic.aec_lock);
	return 0;
}

int IMP_DMIC_DisableAec(int dev, int chn)
{
	CHECK2(dev, chn);
	INFO("DMIC AEC Disable.\n");
	pthread_mutex_lock(&dmic.aec_lock);
	if (!dmic.aec_on) {
		ERR("error:(%s,%d),dmic aec is not enabled.\n", __func__, __LINE__);
		pthread_mutex_unlock(&dmic.aec_lock);
		return -1;
	}
	dmic.aec_on = 0;
	if (aec_api.free(dmic.aec))
		ERR("erro:(%s,%d),aec free error.\n", __func__, __LINE__);
	dmic.aec = 0;
	pthread_mutex_unlock(&dmic.aec_lock);
	audioProcess_unref();
	if (_dmic_ref_disable()) {
		ERR("error:(%s,%d),_dmic_ref_disable error.\n", __func__, __LINE__);
		return -1;
	}
	/* fix: the reference buffers were lost */
	return ref_free();
}

/* ---- volume and gain ---- */

#define CHECK_ID(dev, chn) do { \
	CHECK_DEV(dev, "fun:%s, Invalid dmic device ID.\n"); \
	CHECK_CHN(chn, "fun:%s, Invalid dmic channel.\n"); } while (0)

int IMP_DMIC_SetVol(int dev, int chn, int vol)
{
	CHECK_ID(dev, chn);
	INFO("DMIC Set Vol:%d.\n", vol);
	vol = clampi(vol, -30, 120);
	dmic.minvol = -30;
	dmic.maxvol = 120;
	dmic.vol = volume_factor(vol);
	dmic.setvol = vol;
	return 0;
}

int IMP_DMIC_GetVol(int dev, int chn, int *vol)
{
	CHECK_ID(dev, chn);
	if (!vol) FAIL("fun:%s, dmicVol is NULL.\n");
	*vol = dmic.setvol;
	INFO("DMIC Get Vol:%d.\n", *vol);
	return 0;
}

int IMP_DMIC_SetGain(int dev, int chn, int gain)
{
	CHECK_ID(dev, chn);
	INFO("DMIC Set Gain:%d.\n", gain);
	gain = clampi(gain, 0, 31);
	if (dsp_dmic_set_gain(&dmic.dsp, gain) < 0)
		FAIL("fun:%s, set dmic gain error.\n");
	dmic.gain = gain;
	return 0;
}

int IMP_DMIC_GetGain(int dev, int chn, int *gain)
{
	CHECK_ID(dev, chn);
	if (!gain) FAIL("fun:%s, dmicGain is NULL.\n");
	*gain = dmic.gain;
	INFO("DMIC Get Gain:%d.\n", *gain);
	return 0;
}

#endif
