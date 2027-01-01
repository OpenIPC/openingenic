/* SPDX-License-Identifier: MIT */
/*
 * Audio input. A thread for each device reads frames into the buffers of the
 * channel, runs the enabled effects and the volume, and queues them; the
 * application takes frames out with GetFrame and gives them back.
 *
 * Locks: dev->lock guards the enable flags and the hand-shake with the
 * thread, chn->lock the queues and the split state, and each effect has its
 * own lock that the thread holds while the effect runs.
 */
#include <errno.h>
#include <stddef.h>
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

#define TAG "ai"
#define NUM_DEV 2
#define NUM_CHN 1
#define MIC 1			/* the device that NS, AGC and HPF belong to */

/* Head of each buffer; the frame address given out points at pcm. */
struct ai_data {
	struct audio_node *node;
	int64_t ts;
	int len;
	int16_t pcm[];
};

/*
 * Frames shorter than 40 ms are cut out of 40 ms ones: the first part is
 * given out in place, the rest is copied to buf and given out from there.
 */
struct split {
	int step;		/* bytes of a user frame */
	char *buf, *ptr;
	int left;
};

enum { FROM_BUF, FROM_NODE, FROM_BOTH };	/* where the last cut came from */

struct ai_chn {
	int enabled;
	int depth, aec_chn, rev;
	int nodes, node_len;	/* of the buffers in use */
	int minvol, maxvol, setvol, mute;
	double vol, unmuted_vol;
	int gain, alc_gain, dgain;

	IMPAudioFrame frame;
	struct audio_buf *abuf;
	pthread_mutex_t lock;
	pthread_cond_t ready;
	int waiters;

	int stopped, ref_stopped;	/* the thread has seen the flag */
	pthread_cond_t stopped_cond, ref_stopped_cond;

	int ref_on;		/* reference frames go to the application */
	int16_t *ref_buf;	/* one frame for each node */

	int split_from;
	struct split mic, ref;
	struct ai_data *held;

	pthread_mutex_t aec_lock, ns_lock, agc_lock, hpf_lock, hs_lock;
	void *aec;
	int16_t *aec_buf;	/* one side of a stereo frame */
	int aec_on, ns_on, agc_on, hpf_on, hs_on;
	int hpf_cutoff;
};

struct ai_dev {
	int id;
	int enabled, running;
	struct dsp dsp;
	pthread_t thread;
	IMPAudioIOAttr attr;
	int user_samples;	/* numPerFrm as the application set it */
	int is_split;
	struct ai_chn chn;
	pthread_mutex_t lock;
	pthread_cond_t cond;
};

#define MTX PTHREAD_MUTEX_INITIALIZER
#define CND PTHREAD_COND_INITIALIZER
#define DEV_INIT(n) { .id = n, .dsp.fd = -1, .lock = MTX, .cond = CND, .chn = { \
	.lock = MTX, .ready = CND, .stopped_cond = CND, .ref_stopped_cond = CND, \
	.aec_lock = MTX, .ns_lock = MTX, .agc_lock = MTX, .hpf_lock = MTX, .hs_lock = MTX } }

static struct ai_dev ai_dev[NUM_DEV] = { DEV_INIT(0), DEV_INIT(1) };

static struct aec_api aec_api;
static struct ns {
	struct ns_api api;
	void *handle;
	int samples;
	float *in, *out;
} ns;
static struct agc agc;
static struct hpf_api hpf_api;
static struct hpf hpf;
static int16_t hpf_coef[5];
static int agc_mode = GEN3 ? 0 : 2;	/* 0: as it is */

static struct pcm_dump dump = { "ai_source_record.pcm", "ai_target_record.pcm" };

/* fix: negative numbers and NULL pointers passed all checks */
#define CHECK_DEV(n) do { if ((unsigned)(n) >= NUM_DEV) { \
	ERR("Invalid ai device ID.\n"); return -1; } } while (0)
#define CHECK_CHN(n) do { if ((unsigned)(n) >= NUM_CHN) { \
	ERR("Invalid ai channel.\n"); return -1; } } while (0)
#define CHECK_PTR(p) do { if (!(p)) { \
	ERR("fun:%s,parameters is invalid.\n", __func__); return -1; } } while (0)
#define DEV_ENABLED(d, name) do { if (!(d)->enabled) { \
	ERRLN(name " device is no enabled.\n"); return -1; } } while (0)
#define CHN_ENABLED(c, name) do { if (!(c)->enabled) { \
	ERR("%s %d " name " Channel is no enabled.\n", __func__, __LINE__); return -1; } } while (0)

/* ---- record thread ---- */

static void ai_wait(struct ai_dev *d)
{
	wait_5s(&d->cond, &d->lock);
}

static void post(pthread_cond_t *c, int *flag)
{
	*flag = 1;
	pthread_cond_signal(c);
}

/* Wait until a channel is enabled. Returns 0 when the device goes away. */
static int wait_work(struct ai_dev *d)
{
	struct ai_chn *c = &d->chn;
	int run;

	pthread_mutex_lock(&d->lock);
	while (d->enabled && !c->enabled) {
		post(&c->stopped_cond, &c->stopped);
		ai_wait(d);
	}
	if (c->enabled && !(c->ref_on && c->aec_on))
		post(&c->ref_stopped_cond, &c->ref_stopped);
	run = d->enabled;
	pthread_mutex_unlock(&d->lock);
	return run;
}

static int run_ns(void *buf, int len)
{
	int16_t *p = buf;
	int num = len / (2 * ns.samples), i;

	if (!num) return -1;
	for (; num; num--, p += ns.samples) {
		for (i = 0; i < ns.samples; i++) ns.in[i] = p[i];
		memset(ns.out, 0, ns.samples * sizeof *ns.out);
		ns.api.process(ns.handle, &ns.in, 1, &ns.out);
		for (i = 0; i < ns.samples; i++) p[i] = (int)ns.out[i];
	}
	return 0;
}

static void run_aec(struct ai_dev *d, struct ai_data *a, void *ref)
{
	struct ai_chn *c = &d->chn;
	int16_t *mic = a->pcm;
	int stereo = d->dsp.channels == 2, n = a->len / 4, i;
	struct aec_io io;

	pthread_mutex_lock(&c->aec_lock);
	/* fix: the echo canceller can be gone since the frame was started */
	if (!c->aec_on) goto out;
	if (stereo) {
		mic = c->aec_buf;
		for (i = 0; i < n; i++) mic[i] = a->pcm[2*i + c->aec_chn];
	}
	io.ref = ref;
	io.in = io.out = mic;
	io.len = a->len / d->dsp.channels;
	if (aec_api.process(c->aec, &io)) ERR("ai aec process error.\n");
	if (stereo)
		for (i = 0; i < n; i++) a->pcm[2*i + c->aec_chn] = mic[i];
out:
	pthread_mutex_unlock(&c->aec_lock);
}

#if GEN3
static struct hs_api hs_api;
static void *hs;

/* Howling suppression, only of use while the speaker is on. */
static void run_hs(struct ai_chn *c, struct ai_data *a)
{
	pthread_mutex_lock(&c->hs_lock);
	if (c->hs_on && g_audio_dev_info.ao &&
	    hs_api.process(hs, a->pcm, a->pcm, a->len))
		ERR("ai hs process error.\n");
	pthread_mutex_unlock(&c->hs_lock);
}
#else
#define run_hs(c, a) ((void)0)
#endif

static int run_effects(struct ai_chn *c, struct ai_data *a)
{
	int r = 0;

	pthread_mutex_lock(&c->ns_lock);
	if (c->ns_on) r = run_ns(a->pcm, a->len);
	pthread_mutex_unlock(&c->ns_lock);
	if (r) {
		ERR("_ai_Ns_Process error.\n");
		return r;
	}

	pthread_mutex_lock(&c->agc_lock);
	if (c->agc_on) r = agc_run(&agc, a->pcm, a->len, "_ai_Agc_Process");
	pthread_mutex_unlock(&c->agc_lock);
	if (r) {
		ERR(OSS3 ? "_ai_Agc_Process error.\n" : "_ai_Agc_Process ai error.\n");
		return r;
	}

	pthread_mutex_lock(&c->hpf_lock);
	if (c->hpf_on) r = hpf_filter(&hpf, hpf_api.process, a->pcm, a->len, "_ai_HPF_Filter");
	pthread_mutex_unlock(&c->hpf_lock);
	if (r) ERR("_ai_HPF_Filter error.\n");
	return r;
}

/* Read and process one frame: -1 when there is none, -2 when an effect failed. */
static int record(struct ai_dev *d)
{
	struct ai_chn *c = &d->chn;
	struct audio_node *n;
	struct ai_data *a;
	int16_t *ref = 0;
	int64_t ts = 0;
	int len;

	pthread_mutex_lock(&c->lock);
	n = audio_buf_get_node(c->abuf, ABUF_FREE);
	/* the application is late: drop its oldest frame */
	if (!n) n = audio_buf_get_node(c->abuf, ABUF_FULL);
	if (n && (c->ref_on || c->aec_on) && c->ref_buf)
		ref = c->ref_buf + d->chn.node_len / d->dsp.channels / 2 * audio_buf_node_index(n);
	pthread_mutex_unlock(&c->lock);
	if (!n) {
		puts("err: ai thread can not get full buf");
		return -1;
	}
	a = audio_buf_node_get_data(n);

	if (!ref && (c->ref_on || c->aec_on)) {
		ERR("ai ref enabled but ref buf is NULL\n");
		len = -1;
	} else {
		len = dsp_ai_read(&d->dsp, a->pcm, ref, c->node_len, &ts);
	}
	if (len < 0) {
		printf("err: __ai_dev_read  ret= %d\n", len);
		return -1;
	}
	if (GEN3) {
		if (!ts) {
			pthread_mutex_lock(&c->lock);
			audio_buf_put_node(c->abuf, n, ABUF_FREE);
			pthread_mutex_unlock(&c->lock);
			return 0;
		}
		ts -= timestamp_base + 20000;
	} else {
		ts = IMP_System_GetTimeStamp();
	}
	a->ts = ts;
	a->node = n;
	a->len = len;
	pcm_dump_write(&dump, a->pcm, len, 0);

	if (c->aec_on && ref) run_aec(d, a, ref);
	else if (run_effects(c, a)) return -2;
	run_hs(c, a);
	_audio_set_volume(a->pcm, a->pcm, a->len, 16, c->vol);

	pthread_mutex_lock(&c->lock);
	audio_buf_put_node(c->abuf, n, ABUF_FULL);
	pcm_dump_write(&dump, a->pcm, a->len, 1);
	pcm_dump_next(&dump);
	pthread_cond_signal(&c->ready);
	pthread_mutex_unlock(&c->lock);
	return 0;
}

static void *_ai_record_thread(void *arg)
{
	struct ai_dev *d = arg;
	char name[64];
	int r = 0;

	sprintf(name, "ai-%s", __func__);
	prctl(PR_SET_NAME, name);
	while (wait_work(d) && !(r = record(d)));
	if (r != -2) {
		dump.frames = 0;
		INFO("ai record thread exit\n");
	}

	/* fix: a thread that ended after an error was waited for for ever */
	pthread_mutex_lock(&d->lock);
	d->running = 0;
	pthread_cond_broadcast(&d->chn.stopped_cond);
	pthread_cond_broadcast(&d->chn.ref_stopped_cond);
	pthread_mutex_unlock(&d->lock);
	return 0;
}

static void late(void) { WARN("_ai_chn_disable_wait timeout\n"); }

/*
 * Wait, with dev->lock held, until the thread has let go of the channel.
 * After -1 the channel is still on and nothing of it may be freed.
 */
static int _ai_chn_disable_wait(struct ai_dev *d)
{
	struct ai_chn *c = &d->chn;
	int r;

	c->enabled = 0;
	c->stopped = 0;
	r = wait_thread(&c->stopped_cond, &d->lock, &d->running, &c->stopped, late);
	if (r) c->enabled = 1;
	if (!d->running) ERR("disalbe chn ai thread has exit!\n");
	c->stopped = 0;
	return r;
}

/* The same for the reference buffers. */
static int ref_disable_wait(struct ai_dev *d)
{
	struct ai_chn *c = &d->chn;
	int r, on = c->ref_on;

	c->ref_on = 0;
	c->ref_stopped = 0;
	r = wait_thread(&c->ref_stopped_cond, &d->lock, &d->running, &c->ref_stopped, late);
	if (r) c->ref_on = on;
	if (!d->running) ERR("disable ref ai thread has exit!\n");
	c->ref_stopped = 0;
	return r;
}

/* ---- device ---- */

#ifdef CHIP_T30
/* The original's name. Its other command, misc_save_record, is left out. */
static int dbg_ao_info(void *arg)
{
	IMPAudioIOAttr *a = &ai_dev[MIC].attr;

	if (!arg) return -1;	/* fix: was not checked */
	impdbg_done(arg, sprintf(impdbg_text(arg),
		"Samplerate: %d\nBitWidth: %d\nSoundMode: %d\nFrameNum:%d\nNumPerFrame: %d\nChannelCount: %d\n",
		a->samplerate, a->bitwidth, a->soundmode, a->frmNum, a->numPerFrm, a->chnCnt));
	return 0;
}
#endif

int IMP_AI_SetPubAttr(int dev, IMPAudioIOAttr *attr)
{
	struct ai_dev *d = ai_dev + dev;
	int min;

	CHECK_DEV(dev);
	CHECK_PTR(attr);
	if (attr->chnCnt > (OSS3 ? 2 : 1)) {
		ERR("set ai pub attr error, invalid chnCnt.\n");
		return -1;
	}
#if OSS3
	if (attr->soundmode == AUDIO_SOUND_MODE_STEREO && attr->chnCnt != 2) {
		ERR("Stereo mode, analog mic chnCnt = 2.\n");
		return -1;
	}
	if (attr->soundmode != AUDIO_SOUND_MODE_STEREO && attr->chnCnt != 1) {
		ERR("Mono mode, analog mic chnCnt = 1.\n");
		return -1;
	}
#endif
	/* fix: a rate of 0 trapped */
	if (!attr->samplerate || (unsigned)attr->numPerFrm * 1000 / attr->samplerate % 10) {
		ERR("ai samples(numPerFrm) must be an integer number of 10ms (10ms * n).\n");
		return -1;
	}
	d->user_samples = attr->numPerFrm;
	min = (unsigned)attr->samplerate / 100 * 4;
	d->is_split = (unsigned)attr->numPerFrm < min;
	if (d->is_split) attr->numPerFrm = min;	/* the caller sees this */
	d->attr = *attr;
#ifdef CHIP_T30
	dsys_func_share_mem_register(4, 0, "audio_info", dbg_ao_info);
#endif
	return 0;
}

int IMP_AI_GetPubAttr(int dev, IMPAudioIOAttr *attr)
{
	CHECK_DEV(dev);
	CHECK_PTR(attr);
	*attr = ai_dev[dev].attr;
	attr->numPerFrm = ai_dev[dev].user_samples;
	return 0;
}

int IMP_AI_Enable(int dev)
{
	struct ai_dev *d = ai_dev + dev;
	int r;

	INFO("AI Enable: %d\n", dev);
	CHECK_DEV(dev);
	if (d->enabled) {
		ERR("ai device is already enabled.\n");
		return 0;
	}
	if (!OSS3 && d->attr.soundmode != AUDIO_SOUND_MODE_MONO) {
		ERR("ai sound mode error, only support AUDIO_SOUND_MODE_MONO\n");
		return -1;
	}
	if (d->attr.bitwidth != AUDIO_BIT_WIDTH_16) {
		ERR("ai in bit width error, only support AUDIO_BIT_WIDTH_16\n");
		return -1;
	}
	r = dsp_ai_open(&d->dsp, &d->attr);
	if (r) {
		ERR("__ai_dev_init error %s\n", strerror(errno));
		return r;
	}
	d->enabled = d->running = 1;
	g_audio_dev_info.ai = 1;
	r = pthread_create(&d->thread, 0, _ai_record_thread, d);
	if (r) {
		ERR("ai record thread create error %s\n", strerror(errno));
		/* fix: the device stayed enabled without a thread */
		d->enabled = d->running = 0;
		g_audio_dev_info.ai = ai_dev[!dev].enabled;
		dsp_ai_close(&d->dsp);
	}
	return r;
}

int IMP_AI_Disable(int dev)
{
	struct ai_dev *d = ai_dev + dev;

	INFO("AI Disable: %d\n", dev);
	CHECK_DEV(dev);
	if (!d->enabled) {
		ERR("ai device is already Disabled.\n");
		return 0;
	}
	pthread_mutex_lock(&d->lock);
	d->enabled = 0;
	pthread_cond_signal(&d->cond);
	pthread_mutex_unlock(&d->lock);
	pthread_join(d->thread, 0);
	dsp_ai_close(&d->dsp);
	audioProcess_release(&g_audio_dev_info.ai, &g_audio_dev_info.ao);
	return 0;
}

/* ---- channel ---- */

/* Room for the rest of one frame and all of the next. */
static char *_ai_alloc_tmpbuf(struct ai_dev *d, struct split *s)
{
	int n = (unsigned)d->attr.samplerate / 100;
	int k = n ? d->user_samples / n : 0;

	if (k < 1 || k > 3) {
		ERR("fun:%s,error case.\n", "_ai_set_tmpbuf_size");
		ERR("line:%d,ai set tmpbuf size failed\n", __LINE__);
		return 0;
	}
	/* fix: a length that is no multiple of 10 ms needs more than the multiple */
	s->buf = calloc(1, 2 * d->user_samples + d->chn.node_len);
	if (!s->buf) {
		ERR("fun:%s,malloc buf failed\n", __func__);
		ERR("line:%d,ai record alloc buf failed.\n", __LINE__);
		return 0;
	}
	s->ptr = s->buf;
	s->left = 0;
	s->step = 2 * d->user_samples;
	return s->buf;
}

static void split_free(struct split *s)
{
	free(s->buf);
	memset(s, 0, sizeof *s);
}

#if GEN2
static int impdbg_ai_dev_info(void *arg)
{
	struct ai_dev *d = ai_dev + MIC;
	char *s;
	int n;

	if (!arg) return -1;
	s = impdbg_text(arg);
	n = sprintf(s,
#if GEN3
		"\tDEV(ID:%d)\nAudioIoAttr:\n\tSamplerate:%5d\n\tbitwidth:%5d\n\tsoundmode:%5d\n"
		"\tfrmNum:%5d\n\tnumPerFrm:%5d\n\tchnCnt:%5d\n",
#else
		"\tDEV(ID:%d)\nAudioIoAttr:\n\tSamplerate:%5d\n\tbitwidth  :%5d\n\tsoundmode :%5d\n"
		"\tfrmNum    :%5d\n\tnumPerFrm :%5d\n\tchnCnt    :%5d\n",
#endif
		MIC, d->attr.samplerate, d->attr.bitwidth, d->attr.soundmode,
		d->attr.frmNum, d->attr.numPerFrm, d->attr.chnCnt);
	n += sprintf(s + n, "ChannalAttr:\n\tminVol:%5d\n\tmaxVol:%5d\n\tsetVol:%5d\n\tGain  :%5d\n",
		d->chn.minvol, d->chn.maxvol, d->chn.setvol, d->chn.gain);
	impdbg_done(arg, n);
	return 0;
}

static int impdbg_ai_get_frm(void *arg)
{
	return pcm_dump_cmd(&dump, arg);
}

int IMP_AI_IMPDBG_Init(void)
{
	return func_init() +
		dsys_func_share_mem_register(4, 0, GEN3 ? "impdbg_ai_dev_info" :
			"mpdbg_ai_dev_info", impdbg_ai_dev_info) +
		dsys_func_share_mem_register(4, 1, "impdbg_ai_get_frm", impdbg_ai_get_frm);
}
#endif

int IMP_AI_EnableChn(int dev, int chn)
{
	struct ai_dev *d = ai_dev + dev;
	struct ai_chn *c = &d->chn;
	int len, size;

	INFO("AI Enable Chn: %d-%d\n", dev, chn);
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	if (!d->enabled) {
		ERRLN("ai device is no enabled.\n");
		return 0;
	}
	if (c->enabled) {
		ERRLN("ai channel is already enabled.\n");
		return 0;
	}
	if (c->depth < 2 || c->depth > d->attr.frmNum) {
		ERR("The channel parameters are not set.\n");
		return -1;
	}
	len = 2 * d->attr.numPerFrm * d->dsp.channels;
	size = len + 24;

	pthread_mutex_lock(&c->lock);
	c->abuf = audio_buf_alloc(c->depth, size, 0);
	if (!c->abuf) {
		ERR("audio_buf_alloc depth = %d, size = %d\n", c->depth, size);
		goto fail;
	}
	/* fix: later changes of the attributes must not resize live buffers */
	c->nodes = c->depth;
	c->node_len = len;
	split_free(&c->mic);
	if (d->is_split && !_ai_alloc_tmpbuf(d, &c->mic)) goto fail;
	/* the reference stays on when the channel goes; ref_buf is 0 after an error here */
	if (c->ref_buf || c->ref_on || c->aec_on) {
		/* fix: the reference buffers had the size of the last enable */
		free(c->ref_buf);
		c->ref_buf = calloc(c->nodes, len / d->dsp.channels);
		if (!c->ref_buf) goto fail;
	}
	pthread_mutex_unlock(&c->lock);

	c->setvol = 60;
	c->vol = c->unmuted_vol = 1.0;
#if GEN2
	if (IMP_AI_IMPDBG_Init()) puts("ai impdbg init fail!!!");
#endif

	pthread_mutex_lock(&d->lock);
	c->hpf_cutoff = 0;
#ifdef CHIP_T31
	c->agc_on = 0;
#endif
	c->enabled = 1;
	pthread_cond_signal(&d->cond);
	pthread_mutex_unlock(&d->lock);
	INFO("EXIT AI Enable Chn: %d-%d\n", dev, chn);
	return 0;
fail:
	/* fix: the buffers were lost */
	if (c->abuf) audio_buf_free(c->abuf);
	c->abuf = 0;
	pthread_mutex_unlock(&c->lock);
	return -1;
}

int IMP_AI_DisableChn(int dev, int chn)
{
	struct ai_dev *d = ai_dev + dev;
	struct ai_chn *c = &d->chn;

	INFO("AI Disable Chn: %d-%d\n", dev, chn);
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	DEV_ENABLED(d, "ai");
	if (!c->enabled) {
		ERRLN("ai channel is already disabled.\n");
		return 0;
	}
	pthread_mutex_lock(&d->lock);
	if (_ai_chn_disable_wait(d)) {
		pthread_mutex_unlock(&d->lock);
		ERRLN("the driver blocks, ai channel stays on.\n");
		return -1;
	}
	pthread_mutex_unlock(&d->lock);

	/* fix: a reader that waits for a frame went on with freed buffers */
	pthread_mutex_lock(&c->lock);
	audio_buf_free(c->abuf);
	c->abuf = 0;
	c->held = 0;
	c->split_from = FROM_BUF;
	split_free(&c->mic);
	pthread_cond_broadcast(&c->ready);
	pthread_mutex_unlock(&c->lock);
	INFO("EXIT AI Disable Chn: %d-%d\n", dev, chn);
	return 0;
}

int IMP_AI_SetChnParam(int dev, int chn, IMPAudioIChnParam *param)
{
	struct ai_dev *d = ai_dev + dev;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	CHECK_PTR(param);
#if OSS3
	if ((unsigned)param->aecChn > 1) {
		ERR("Invalid track channel,only left and right track\n");
		return -1;
	}
#endif
	DEV_ENABLED(d, "ai");
	if (param->usrFrmDepth < 2 || param->usrFrmDepth > d->attr.frmNum) {
		ERR("Invalid ai channel usrFrmDepth.\n");
		return -1;
	}
	d->chn.depth = param->usrFrmDepth;
#if OSS3
	d->chn.aec_chn = param->aecChn;
#endif
	return 0;
}

int IMP_AI_GetChnParam(int dev, int chn, IMPAudioIChnParam *param)
{
	struct ai_dev *d = ai_dev + dev;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	CHECK_PTR(param);
	DEV_ENABLED(d, "ai");
	param->usrFrmDepth = d->chn.depth;
	return 0;
}

/* ---- frames ---- */

/*
 * Wait for a full buffer, with chn->lock held. Returns -1 when the channel
 * was disabled meanwhile.
 */
static int _ai_polling_frame_wait(struct ai_chn *c)
{
	while (c->abuf && !audio_buf_try_get_node(c->abuf, ABUF_FULL))
		if (wait_5s(&c->ready, &c->lock) == ETIMEDOUT)
			WARN("%s timeout\n", __func__);
	return c->abuf ? 0 : -1;
}

static struct ai_data *next_data(struct ai_chn *c, IMPBlock block)
{
	struct audio_node *n;

	if (!c->abuf) return 0;
	while (!(n = audio_buf_get_node(c->abuf, ABUF_FULL)))
		if (block || _ai_polling_frame_wait(c)) return 0;
	return audio_buf_node_get_data(n);
}

static char *ref_of(struct ai_dev *d, struct ai_data *a)
{
	return (char *)d->chn.ref_buf +
		d->chn.node_len / d->dsp.channels * audio_buf_node_index(a->node);
}

/* Cut the next user frame out of s, which holds enough. */
static void *cut(struct split *s)
{
	void *p = s->ptr;

	s->ptr += s->step;
	s->left -= s->step;
	return p;
}

/* Give out the head of a new frame, keep the rest, which starts at skip. */
static void *cut_first(struct split *s, char *pcm, int len, int skip)
{
	s->ptr = s->buf;
	s->left = len - s->step;
	memcpy(s->buf, pcm + skip, s->left);
	return pcm;
}

/* Join what is left with a new frame. */
static void *cut_joined(struct split *s, char *pcm, int len)
{
	memmove(s->buf, s->ptr, s->left);
	memcpy(s->buf + s->left, pcm, len);
	s->ptr = s->buf;
	s->left += len;
	return cut(s);
}

static void give(IMPAudioFrame *f, struct ai_dev *d, void *pcm, int64_t ts, int len)
{
	f->bitwidth = d->attr.bitwidth;
	f->soundmode = d->attr.soundmode;
	f->virAddr = pcm;
	f->timeStamp = ts;
	f->len = len;
}

/*
 * The time of a cut frame is counted on from the first one ever, one user
 * frame each. last belongs to the calling function, as GetFrame and
 * GetFrameAndRef count on their own. Old libraries (not GEN2) give 0.
 */
static int get_split(struct ai_dev *d, IMPAudioFrame *frm, IMPAudioFrame *ref,
	IMPBlock block, int64_t *last)
{
	struct ai_chn *c = &d->chn;
	int ms = GEN2 ? (unsigned)d->attr.samplerate / 1000 : 0;
	struct ai_data *a = 0;
	void *pcm, *rpcm = 0;

	if (c->mic.left < c->mic.step) {
		if (!(a = next_data(c, block))) return -1;
		if (GEN2 && !*last) *last = a->ts;
	}
	if (ms) *last += (unsigned)d->user_samples / ms * 1000;
	if (!a) {
		c->split_from = FROM_BUF;
		pcm = cut(&c->mic);
		if (ref) rpcm = cut(&c->ref);
	} else if (!c->mic.left) {
		c->split_from = FROM_NODE;
		pcm = cut_first(&c->mic, (char *)a->pcm, a->len, c->mic.step);
		/*
		 * Known defect of the original, kept: the rest of the reference
		 * is taken from its start, not from behind the first cut.
		 */
		if (ref) rpcm = cut_first(&c->ref, ref_of(d, a), a->len / d->dsp.channels, 0);
	} else {
		c->split_from = FROM_BOTH;
		c->held = a;
		pcm = cut_joined(&c->mic, (char *)a->pcm, a->len);
		if (ref) rpcm = cut_joined(&c->ref, ref_of(d, a), a->len / d->dsp.channels);
	}
	give(&c->frame, d, pcm, *last, c->mic.step);
	*frm = c->frame;
	if (ref) give(ref, d, rpcm, *last, c->ref.step);
	return 0;
}

static int get_frame(struct ai_dev *d, IMPAudioFrame *frm, IMPAudioFrame *ref,
	IMPBlock block, int64_t *last)
{
	struct ai_chn *c = &d->chn;
	struct ai_data *a;
	int r = 0;

	pthread_mutex_lock(&c->lock);
	/*
	 * fix: without reference buffers the address was wild, and cut frames
	 * were waited for without end
	 */
	if (ref && (!c->ref_buf || (c->mic.buf && !c->ref.buf))) {
		ERR("ai ref enabled but ref buf is NULL\n");
		r = -1;
	} else if (c->mic.buf) {
		r = get_split(d, frm, ref, block, last);
	} else if ((a = next_data(c, block))) {
		int64_t ts = GEN2 || !ref ? a->ts : 0;

		give(&c->frame, d, a->pcm, ts, a->len);
		*frm = c->frame;
		if (ref) give(ref, d, ref_of(d, a), ts, a->len);
	} else {
		r = -1;
	}
	pthread_mutex_unlock(&c->lock);
	return r;
}

int IMP_AI_PollingFrame(int dev, int chn, unsigned int timeout_ms)
{
	struct ai_dev *d = ai_dev + dev;
	int r;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	DEV_ENABLED(d, "ai");
	CHN_ENABLED(&d->chn, "ai");
	pthread_mutex_lock(&d->chn.lock);
	r = _ai_polling_frame_wait(&d->chn);
	pthread_mutex_unlock(&d->chn.lock);
	return r;
}

int IMP_AI_GetFrame(int dev, int chn, IMPAudioFrame *frm, IMPBlock block)
{
	static int64_t last;
	struct ai_dev *d = ai_dev + dev;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	DEV_ENABLED(d, "ai");
	CHN_ENABLED(&d->chn, "ai");
	if (!frm) {
		ERR("fun:%s,parameters is invalid.\n", "_default_way_get_frame");
		return -1;
	}
	return get_frame(d, frm, 0, block, &last);
}

int IMP_AI_GetFrameAndRef(int dev, int chn, IMPAudioFrame *frm, IMPAudioFrame *ref, IMPBlock block)
{
	static int64_t last;
	struct ai_dev *d = ai_dev + dev;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	DEV_ENABLED(d, "ai");
	CHN_ENABLED(&d->chn, "ai");
	if (!frm || !ref) {
		ERR("fun:%s,parameters is invalid.\n", "_default_way_get_frameAndref");
		return -1;
	}
	return get_frame(d, frm, ref, block, &last);
}

int IMP_AI_ReleaseFrame(int dev, int chn, IMPAudioFrame *frm)
{
	struct ai_dev *d = ai_dev + dev;
	struct ai_chn *c = &d->chn;
	const char *pcm = 0;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	DEV_ENABLED(d, "aio");
	CHN_ENABLED(c, "ai");
	if (!frm) {
		ERR("fun:%s,parameters is invalid.\n", "_default_way_release_frame");
		return -1;
	}
	pthread_mutex_lock(&c->lock);
	if (!c->mic.buf || c->split_from == FROM_NODE) pcm = (char *)frm->virAddr;
	else if (c->split_from == FROM_BOTH && c->held) pcm = (char *)c->held->pcm;
	/* fix: a frame released twice, or not from here, broke the queues */
	if (pcm && c->abuf)
		audio_buf_give_back(c->abuf, pcm - offsetof(struct ai_data, pcm));
	c->held = 0;
	c->frame.virAddr = 0;
	c->frame.timeStamp = 0;
	c->frame.len = 0;
	c->frame.seq++;
	pthread_mutex_unlock(&c->lock);
	return 0;
}

/* ---- reference frames and echo cancelling ---- */

static int _ai_ref_enable(struct ai_dev *d)
{
	struct ai_chn *c = &d->chn;
	int offset = 0;
	int r = dsp_ai_enable_aec(&d->dsp, &offset);

	if (r) {
		puts("err: __ai_dev_enable_aec");
		return r;
	}
	pthread_mutex_lock(&c->lock);
	if (!c->ref_buf) c->ref_buf = calloc(c->nodes, c->node_len / d->dsp.channels);
	pthread_mutex_unlock(&c->lock);
	if (!c->ref_buf) {
		ERR("%s %d Ai ref buf malloc error.\n", __func__, __LINE__);
		return -1;
	}
	return 0;
}

static int _ai_ref_disable(struct ai_dev *d)
{
	int r = dsp_ai_disable_aec(&d->dsp);

	if (r) puts("err: __ai_dev_disable_aec");
	return r;
}

/* Switch the reference off and free its buffers. */
static int ref_stop(struct ai_dev *d, const char *who)
{
	struct ai_chn *c = &d->chn;

	pthread_mutex_lock(&d->lock);
	if (_ai_ref_disable(d)) {
		pthread_mutex_unlock(&d->lock);
		ERR("%s %d _ai_ref_disable error\n", who, __LINE__);
		return -1;
	}
	if (ref_disable_wait(d)) {
		pthread_mutex_unlock(&d->lock);
		ERRLN("the driver blocks, reference stays on.\n");
		return -1;
	}
	pthread_mutex_lock(&c->lock);
	free(c->ref_buf);
	c->ref_buf = 0;
	pthread_mutex_unlock(&c->lock);
	pthread_mutex_unlock(&d->lock);
	return 0;
}

int IMP_AI_EnableAecRefFrame(int dev, int chn, int aodev, int aochn)
{
	struct ai_dev *d = ai_dev + dev;
	struct ai_chn *c = &d->chn;

	INFO("AI_EnableAecRefFrame:audioDevId = %d,aiChn = %d,audioAoDevId = %d,aoChn = %d\n",
		dev, chn, dev, aochn);
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	DEV_ENABLED(d, "Ai");
	CHN_ENABLED(c, "Ai");
	if (c->aec_on) {
		ERR("%s %d Internal AEC has enabled. . AEC and Ref can not enable both.\n",
			__func__, __LINE__);
		return -1;
	}
	/* fix: a second call lost the buffers of the first */
	if (c->ref_on) return 0;
	if (_ai_ref_enable(d)) {
		ERR("%s %d _ai_ref_enable error\n", __func__, __LINE__);
		return -1;
	}
	pthread_mutex_lock(&c->lock);
	if (c->mic.buf && !_ai_alloc_tmpbuf(d, &c->ref)) {
		/* fix: the reference stayed on in the kernel, its buffer was lost */
		free(c->ref_buf);
		c->ref_buf = 0;
		pthread_mutex_unlock(&c->lock);
		_ai_ref_disable(d);
		return -1;
	}
	pthread_mutex_unlock(&c->lock);
	c->ref_on = 1;
	return 0;
}

int IMP_AI_DisableAecRefFrame(int dev, int chn, int aodev, int aochn)
{
	struct ai_dev *d = ai_dev + dev;
	struct ai_chn *c = &d->chn;

	INFO("AI_DisableAecRefFrame:audioDevId = %d,aiChn = %d,audioAoDevId = %d,aoChn = %d\n",
		dev, chn, dev, aochn);
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	DEV_ENABLED(d, "Ai");
	CHN_ENABLED(c, "Ai");
	if (!c->ref_on) {
		INFO("%s %d ai Ref is not enabled.\n", __func__, __LINE__);
		return 0;
	}
	if (ref_stop(d, __func__)) return -1;
	pthread_mutex_lock(&c->lock);
	split_free(&c->ref);
	pthread_mutex_unlock(&c->lock);
	return 0;
}

#if HAVE_INIPATH
int IMP_AI_Set_WebrtcProfileIni_Path(char *path)
{
	if (!path) {
		ERR("Invalid path set,The default path will be used.\n");
		return 0;
	}
	if (access(path, F_OK)) {
		ERR("Invalid path set.\n");
		return -1;
	}
	/* fix: a long path ran over the end */
	if (strlen(path) + sizeof "/webrtc_profile.ini" > sizeof pathbuff) {
		ERR("Invalid path set.\n");
		return -1;
	}
	sprintf(pathbuff, "%s/%s", path, "webrtc_profile.ini");
	return 0;
}
#endif

int IMP_AI_EnableAec(int dev, int chn, int aodev, int aochn)
{
	struct ai_dev *d = ai_dev + dev;
	struct ai_chn *c = &d->chn;

	INFO("AI_EnableAec:AiDevId = %d,aiChn = %d,AoDevId = %d,aoChn = %d\n",
		dev, chn, aodev, aochn);
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	DEV_ENABLED(d, "Ai");
	CHN_ENABLED(c, "Ai");
	INFO("AI AEC ENABLE\n");
	if (c->ref_on) {
		INFO("%s %d ai Ref has enabled. AEC and Ref can not enable both.\n", __func__, __LINE__);
		return 0;
	}
	/* fix: a second call lost the handle and the buffers of the first */
	if (c->aec_on) return 0;
	if (init_audioProcess_library("libaudioProcess.so")) {
		ERR("fun:%s,init audioProcess library failed\n", __func__);
		return -1;
	}
	if (load_aec(&aec_api)) {
		ERR("line:%d get fun address failed\n", __LINE__);
		return -1;
	}
	pthread_mutex_lock(&c->aec_lock);
	c->aec = aec_api.create(d->attr.samplerate, HAVE_INIPATH ? pathbuff : 0);
	if (!c->aec) {
		ERR("fun:%s,aec creat error.\n", __func__);
		pthread_mutex_unlock(&c->aec_lock);
		return -1;
	}
	if (_ai_ref_enable(d)) {
		ERR("%s %d _ai_ref_enable error\n", __func__, __LINE__);
		goto fail;
	}
	if (OSS3 && !(c->aec_buf = malloc(c->node_len))) {
		ERR("%s %d aec buf malloc error\n", __func__, __LINE__);
		_ai_ref_disable(d);
		goto fail;
	}
	audioProcess_ref();
	c->aec_on = 1;
	pthread_mutex_unlock(&c->aec_lock);
	return 0;
fail:
	/* fix: the lock stayed held, handle and buffers were lost */
	pthread_mutex_lock(&c->lock);
	free(c->ref_buf);
	c->ref_buf = 0;
	pthread_mutex_unlock(&c->lock);
	aec_api.free(c->aec);
	c->aec = 0;
	pthread_mutex_unlock(&c->aec_lock);
	return -1;
}

int IMP_AI_DisableAec(int dev, int chn)
{
	struct ai_dev *d = ai_dev + dev;
	struct ai_chn *c = &d->chn;
	int r;

	INFO("AI_DisableAec:AiDevId = %d,aiChn = %d\n", dev, chn);
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	DEV_ENABLED(d, "Ai");
	CHN_ENABLED(c, "Ai");
	INFO("AI AEC DISABLE\n");
	pthread_mutex_lock(&c->aec_lock);
	if (!c->aec_on) {
		INFO("%s %d ai AEC is not enabled. \n", __func__, __LINE__);
		pthread_mutex_unlock(&c->aec_lock);
		return 0;
	}
	c->aec_on = 0;
	r = aec_api.free(c->aec);
	c->aec = 0;
	free(c->aec_buf);
	c->aec_buf = 0;
	pthread_mutex_unlock(&c->aec_lock);
	audioProcess_unref();
	if (r) ERR("fun:%s,aec free error.\n", __func__);
	/* fix: after such an error the reference stayed on */
	if (ref_stop(d, __func__)) return -1;
	return r ? -1 : 0;
}

/* ---- noise suppression ---- */

static void ns_free(void)
{
	if (!ns.handle) return;
	ns.api.free(ns.handle);
	free(ns.in);
	free(ns.out);
	ns.in = ns.out = 0;
	ns.handle = 0;
	audioProcess_unref();
}

static void _set_aiNsEnableFlag(struct ai_dev *d)
{
	if (d->enabled) d->chn.ns_on = 1;
	else ERRLN("Ai device is no enabled.\n");
}

static void _reset_aiNsEnableFlag(struct ai_dev *d)
{
	if (!d->enabled) ERRLN("Ai device is no enabled.\n");
	d->chn.ns_on = 0;
}

int IMP_AI_EnableNs(IMPAudioIOAttr *attr, int mode)
{
	struct ai_dev *d = ai_dev + MIC;
	struct ai_chn *c = &d->chn;

	if ((unsigned)mode > 3) {
		WARN("mode too big, should be 0 <= mode <= 3. use default mode 3.\n");
		mode = 3;
	}
	INFO("AI NS ENABLE: mode = %d\n", mode);
	CHECK_PTR(attr);
	if (c->ns_on) {
		ERR("AI NS already enable\n");
		return 0;
	}
	/* fix: most errors left the lock held, and the handle was lost */
	pthread_mutex_lock(&c->ns_lock);
	if (init_audioProcess_library("libaudioProcess.so")) {
		ERR("fun:%s,init audioProcess library failed\n", __func__);
		goto fail;
	}
	if (load_ns(&ns.api)) {
		ERR("line:%d get fun address failed\n", __LINE__);
		goto fail;
	}
	ns_free();
	ns.handle = ns.api.create();
	if (!ns.handle) {
		ERR("fun:%s create ns handle failed\n", __func__);
		goto fail;
	}
	audioProcess_ref();
	ns.samples = effect_samples(attr->samplerate);
	if (!ns.samples) {
		ERR("NS do not supoort samplerate: %d\n", attr->samplerate);
		goto fail;
	}
	if (ns.api.set_config(ns.handle, attr->samplerate, mode)) {
		ERR("fun:%s ns set config failed\n", __func__);
		goto fail;
	}
	if (!(ns.in = calloc(ns.samples, sizeof *ns.in))) {
		ERR("Ns_sp_malloc error.\n");
		goto fail;
	}
	if (!(ns.out = calloc(ns.samples, sizeof *ns.out))) {
		ERR("Ns_out_malloc error.\n");
		goto fail;
	}
	_set_aiNsEnableFlag(d);
	pthread_mutex_unlock(&c->ns_lock);
	return 0;
fail:
	ns_free();
	pthread_mutex_unlock(&c->ns_lock);
	return -1;
}

int IMP_AI_DisableNs(void)
{
	struct ai_dev *d = ai_dev + MIC;
	struct ai_chn *c = &d->chn;

	INFO("AI NS DISABLE\n");
	pthread_mutex_lock(&c->ns_lock);
	/* fix: a second call used the handle again */
	if (ns.handle) {
		_reset_aiNsEnableFlag(d);
		ns_free();
	} else {
		WARN("AI NS is not enabled\n");
	}
	pthread_mutex_unlock(&c->ns_lock);
	return 0;
}

/* ---- gain control ---- */

static void agc_free(void)
{
	if (!agc.handle) return;
	agc.api.free(agc.handle);
	agc.handle = 0;
	audioProcess_unref();
}

#ifdef CHIP_T31
static int _get_aiAgcEnableFlag(struct ai_dev *d)
{
	if (d->enabled) return d->chn.agc_on;
	ERRLN("Ai device is no enabled.\n");
	return -1;
}

/* 1 adaptive analog, 2 adaptive digital, 3 fixed digital; before EnableAgc. */
int IMP_AI_SetAgcMode(int mode)
{
	int r = _get_aiAgcEnableFlag(ai_dev + MIC);

	if (r) {
		ERR("Set agcmode error, ret = %d\n", r);
		return -1;
	}
	agc_mode = mode >= 1 && mode <= 3 ? mode : 2;
	return 0;
}
#endif

static void _set_aiAgcEnableFlag(struct ai_dev *d)
{
	if (d->enabled) d->chn.agc_on = 1;
	else ERRLN("Ai device is no enabled.\n");
}

static void _reset_aiAgcEnableFlag(struct ai_dev *d)
{
	if (!d->enabled) ERRLN("Ai device is no enabled.\n");
	d->chn.agc_on = 0;
}

int IMP_AI_EnableAgc(IMPAudioIOAttr *attr, IMPAudioAgcConfig config)
{
	struct ai_dev *d = ai_dev + MIC;
	struct ai_chn *c = &d->chn;
	struct agc_config cfg = { config.TargetLevelDbfs, config.CompressionGaindB, 1 };

	INFO("AI AGC ENABLE: targetLevelDbfs = %d, compressionGaindB = %d, limiterEnable =%d\n",
		cfg.target_level_dbfs, cfg.compression_gain_db, 1);
	CHECK_PTR(attr);
	/* fix: the thread could run the old handle while it was replaced */
	pthread_mutex_lock(&c->agc_lock);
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
		ERR("fun:%s,agc creat error.\n", __func__);
		goto fail;
	}
	audioProcess_ref();
	agc.samples = effect_samples(attr->samplerate);
	if (!agc.samples) {
		ERR("Agc do not supoort samplerate: %d\n", attr->samplerate);
		goto fail;
	}
	if (agc.api.set_config(agc.handle, 0, 255, agc_mode, attr->samplerate, cfg)) {
		ERR("fun:%s,agc set config error.\n", __func__);
		goto fail;
	}
	_set_aiAgcEnableFlag(d);
	pthread_mutex_unlock(&c->agc_lock);
	return 0;
fail:
	/* fix: the handle was lost */
	c->agc_on = 0;
	agc_free();
	pthread_mutex_unlock(&c->agc_lock);
	return -1;
}

int IMP_AI_DisableAgc(void)
{
	struct ai_dev *d = ai_dev + MIC;
	struct ai_chn *c = &d->chn;

	INFO("AI AGC DISABLE\n");
	pthread_mutex_lock(&c->agc_lock);
#if OSS3
	agc_free();
	_reset_aiAgcEnableFlag(d);
#else
	_reset_aiAgcEnableFlag(d);
	/* fix: without a handle this called a NULL function */
	agc_free();
#endif
	pthread_mutex_unlock(&c->agc_lock);
	return 0;
}

/* ---- high-pass filter ---- */

static void _set_aiHpfEnableFlag(struct ai_dev *d)
{
	if (d->enabled) d->chn.hpf_on = 1;
	else ERRLN("Ai device is no enabled.\n");
}

static void _reset_aiHpfEnableFlag(struct ai_dev *d)
{
	if (!d->enabled) ERRLN("Ai device is no enabled.\n");
	d->chn.hpf_on = 0;
}

#if GEN2
static void _set_aiHpfCutoffFrequency(struct ai_dev *d, int cutoff)
{
	if (d->enabled) d->chn.hpf_cutoff = cutoff;
	else ERRLN("Ai device is no enabled.\n");
}

int IMP_AI_SetHpfCoFrequency(int cutoff)
{
	_set_aiHpfCutoffFrequency(ai_dev + MIC, cutoff);
	return 0;
}
#endif

int IMP_AI_EnableHpf(IMPAudioIOAttr *attr)
{
	struct ai_dev *d = ai_dev + MIC;
	struct ai_chn *c = &d->chn;
	char version[32];

	INFO("AI HPF Enable\n");
	CHECK_PTR(attr);
	if (c->hpf_cutoff < 0 || c->hpf_cutoff > attr->samplerate) {
		ERR("HPF cut-off frequency is illegal.\n");
		return -1;
	}
	if (init_audioProcess_library("libaudioProcess.so")) {
		ERR("fun:%s,init audioProcess library failed\n", __func__);
		return -1;
	}
	pthread_mutex_lock(&c->hpf_lock);
	if (load_hpf(&hpf_api)) {
		ERR("line:%d get fun address failed\n", __LINE__);
		pthread_mutex_unlock(&c->hpf_lock);
		return -1;
	}
	Hpf_Version(version, sizeof version);
	INFO("HPF version is: %s\n", version);
	hpf_setup(&hpf, hpf_api.create, attr->samplerate, c->hpf_cutoff, hpf_coef);
	_set_aiHpfEnableFlag(d);
	pthread_mutex_unlock(&c->hpf_lock);
	return 0;
}

int IMP_AI_DisableHpf(void)
{
	struct ai_dev *d = ai_dev + MIC;

	INFO("AI HPF DISABLE\n");
	pthread_mutex_lock(&d->chn.hpf_lock);
	_reset_aiHpfEnableFlag(d);
	pthread_mutex_unlock(&d->chn.hpf_lock);
	return 0;
}

/* ---- volume and gain ---- */

int IMP_AI_SetVolMute(int dev, int chn, int mute)
{
	struct ai_chn *c = &ai_dev[dev].chn;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	if ((unsigned)mute > 1) {
		ERR("Invalid AI Mute Value.\n");
		return -1;
	}
	c->vol = mute ? 0 : c->unmuted_vol;
	c->mute = mute;
	return 0;
}

int IMP_AI_SetVol(int dev, int chn, int vol)
{
	struct ai_chn *c = &ai_dev[dev].chn;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	INFO("AI Set Vol: %d\n", vol);
	vol = clampi(vol, -30, 120);
	c->minvol = -30;
	c->maxvol = 120;
	c->mute = 0;
	c->vol = c->unmuted_vol = volume_factor(vol);
	c->setvol = vol;
	return 0;
}

int IMP_AI_GetVol(int dev, int chn, int *vol)
{
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	if (!vol) {
		ERR("vol is NULL.\n");
		return -1;
	}
	*vol = ai_dev[dev].chn.setvol;
	INFO("AI Get Vol: %d\n", *vol);
	return 0;
}

int IMP_AI_SetGain(int dev, int chn, int gain)
{
	struct ai_dev *d = ai_dev + dev;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	INFO("AI Set Gain: %d\n", gain);
	gain = clampi(gain, 0, 31);
	if (dsp_ai_set_gain(&d->dsp, gain)) ERR("err: __ai_dev_set_gain\n");
	d->chn.gain = gain;
	return 0;
}

int IMP_AI_GetGain(int dev, int chn, int *gain)
{
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	CHECK_PTR(gain);
	*gain = ai_dev[dev].chn.gain;
	INFO("AI Get Gain: %d\n", *gain);
	return 0;
}

#if HAVE_ALC
/* The driver has no gain of its own for this: it sets the same one as SetGain. */
int IMP_AI_SetAlcGain(int dev, int chn, int gain)
{
	struct ai_dev *d = ai_dev + dev;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	INFO("AI Set Pga Gain: %d\n", gain);
	gain = clampi(gain, 0, 7);
	if (dsp_ai_set_gain(&d->dsp, gain)) ERR("err: __ai_dev_set_pga_gain\n");
	d->chn.alc_gain = gain;
	return 0;
}

int IMP_AI_GetAlcGain(int dev, int chn, int *gain)
{
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	CHECK_PTR(gain);
	*gain = ai_dev[dev].chn.alc_gain;
	INFO("AI Get Pga Gain: %d\n", *gain);
	return 0;
}
#endif

#if HAVE_DGAIN
int IMP_AI_SetDigitalGain(int dev, int chn, int gain)
{
	struct ai_dev *d = ai_dev + dev;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	INFO("AI Set Digital Gain: %d\n", gain);
	gain = clampi(gain, 0, 255);
	if (dsp_ai_set_dgain(&d->dsp, gain)) ERR("err: __ai_dev_set_dgain\n");
	d->chn.dgain = gain;
	return 0;
}

int IMP_AI_GetDigitalGain(int dev, int chn, int *gain)
{
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	CHECK_PTR(gain);
	*gain = ai_dev[dev].chn.dgain;
	INFO("AI Get Gain: %d\n", *gain);
	return 0;
}
#endif

#if GEN3
int IMP_AI_EnableHs(void)
{
	struct ai_chn *c = &ai_dev[MIC].chn;

	INFO("AI HS ENABLE\n");
	if (c->hs_on) {
		ERR("AI HS already enable\n");
		return 0;
	}
	pthread_mutex_lock(&c->hs_lock);
	if (init_audioProcess_library("libaudioProcess.so"))
		ERR("fun:%s,init audioProcess library failed\n", __func__);
	else if (load_hs(&hs_api))
		ERR("%s: get fun address failed\n", __func__);
	else if (!(hs = hs_api.create()))
		ERR("%s, hs creat error!\n", __func__);
	else {
		audioProcess_ref();
		c->hs_on = 1;
	}
	/* fix: after an error the lock stayed held */
	pthread_mutex_unlock(&c->hs_lock);
	return c->hs_on ? 0 : -1;
}

int IMP_AI_DisableHs(void)
{
	struct ai_chn *c = &ai_dev[MIC].chn;

	INFO("AI HS DISABLE.\n");
	pthread_mutex_lock(&c->hs_lock);
	if (hs) {
		hs_api.free(hs);
		hs = 0;
		c->hs_on = 0;
		audioProcess_unref();
	} else {
		WARN("AI HS is not enabled\n");
	}
	pthread_mutex_unlock(&c->hs_lock);
	return 0;
}

static void algo_ns(struct ai_dev *d, const char *who)
{
	static const char *const level[] = { "kLow", "kModerate", "kHigh", "kVeryHigh" };
	char s[64];
	int i, on = profile_on("NS_AI", "NS_enable");

	if (on < 0) {
		ERR("%s: cannot find the value of NS_AI:SN_enable\n", who);
		return;
	}
	if (!on) {
		ERR("%s: NS_AI is disable\n", who);
		return;
	}
	if (profile_get("NS_AI", "set_level", s, sizeof s) < 0) {
		ERR("%s: cannot find the value of NS_AI:set_level,use defualt kHigh\n", who);
		i = 2;
	} else {
		for (i = 0; i < 4 && strcmp(s, level[i]); i++);
		if (i == 4) {
			ERR("%s: select NS_AI:level (KLow/kModerate/kHigh/kVeryHigh),use default kHigh \n", who);
			i = 2;
		}
	}
	if (IMP_AI_EnableNs(&d->attr, i)) ERR("%s: enable ns is fail \n", who);
}

static void algo_agc(struct ai_dev *d, const char *who)
{
	IMPAudioAgcConfig cfg = { 3, 1 };
	char s[64];
	int on = profile_on("AGC_AI", "AGC_enable");

	if (on < 0) {
		ERR("%s: cannot find the value of AGC_AI:AGC_enable\n", who);
		return;
	}
	if (!on) {
		ERR("%s: AGC_AI is disable\n", who);
		return;
	}
	agc_mode = 2;
	if (profile_get("AGC_AI", "set_mode", s, sizeof s) < 0)
		ERR("%s: cannot find the value of AGC_AI:set_mode,use default kAdaptiveDigital\n", who);
	else if (!strcmp(s, "kAdaptiveAnalog"))
		agc_mode = 1;
	else if (!strcmp(s, "kFixedDigital"))
		agc_mode = 3;
	else if (strcmp(s, "kAdaptiveDigital"))
		ERR("%s: select AGC_AI:level (kFixedDigital/kAdaptiveAnalog/kAdaptiveAnalog).use defualt kAdaptiveDigital \n", who);
	if (profile_get("AGC_AI", "set_target_level_dbfs", s, sizeof s) < 0)
		ERR("%s: cannot find the value of AGC_AI:set_target_level_dbfs, use default 3\n", who);
	else
		cfg.TargetLevelDbfs = atoi(s);
	if (profile_get("AGC_AI", "set_compression_gain_db", s, sizeof s) < 0)
		ERR("%s: cannot find the value of AGC_AI:set_compression_gain_db, use default 1\n", who);
	else
		cfg.CompressionGaindB = atoi(s);
	if (IMP_AI_EnableAgc(&d->attr, cfg)) ERR("%s: enable agc is fail \n", who);
}

static void algo_hpf(struct ai_dev *d, const char *who)
{
	char s[64];
	int on = profile_on("HP_AI", "HP_enable");

	if (on < 0) {
		ERR("%s: cannot find the value of HP_AI:HP_enable\n", who);
		return;
	}
	if (!on) {
		ERR("%s: HP_AI is disbale\n", who);
		return;
	}
	if (profile_get("HP_AI", "cofrequency", s, sizeof s) < 0) {
		ERR("%s: cannot find the value of HP_AI:cofrequency, use default 400\n", who);
		d->chn.hpf_cutoff = 400;
	} else {
		d->chn.hpf_cutoff = atoi(s);
	}
	if (IMP_AI_EnableHpf(&d->attr)) ERR("%s: enable hpf is fail \n", who);
}

/* Enable the effects as the profile says. */
int IMP_AI_EnableAlgo(int dev, int chn)
{
	CHECK_DEV(dev);
	CHECK_CHN(chn);
	algo_ns(ai_dev + dev, __func__);
	algo_agc(ai_dev + dev, __func__);
	algo_hpf(ai_dev + dev, __func__);
	return 0;
}

int IMP_AI_DisableAlgo(int dev, int chn)
{
	struct ai_chn *c = &ai_dev[dev].chn;

	CHECK_DEV(dev);
	CHECK_CHN(chn);
	if (c->ns_on) IMP_AI_DisableNs();
	if (c->agc_on) IMP_AI_DisableAgc();
	if (c->hpf_on) IMP_AI_DisableHpf();
	return 0;
}
#endif

int _ai_get_buf_size(void)
{
	return 2 * ai_dev[MIC].attr.numPerFrm;
}
