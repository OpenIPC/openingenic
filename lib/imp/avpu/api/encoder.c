/*
 * IMP_Encoder_*: channels, groups and their settings.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "enc_chn.h"
#include "enc_frame.h"
#include "video_common.h"

void c_reduce_fraction(uint32_t *num, uint32_t *den);

#define TISP_VIDIOC_GET_DIRECT 0xc004543f

static struct encoder *enc;
static struct enc_channel chn[NR_ENC_CHN] = { [0 ... NR_ENC_CHN - 1] = { .cfg.share_chn = -1 } };
pthread_mutex_t chn_lock = PTHREAD_MUTEX_INITIALIZER;

/* ---------------------------------------------------------------- finding channels */
/* Every call holds its channel; IMP_Encoder_DestroyChn() waits until it is the only one. */
void chn_hold(struct enc_channel *c) { c->users++; }

void chn_put(struct enc_channel *c)
{
	pthread_mutex_lock(&chn_lock);
	c->users--;
	pthread_mutex_unlock(&chn_lock);
}

static void put(void *c) { chn_put(c); }

static struct enc_channel *chn_get(int n, const char *text, const char *func, int line)
{
	struct enc_channel *c = NULL;

	if (n < 0 || n >= NR_ENC_CHN) {
		if (text)
			imp_log_fun(6, IMP_Log_Get_Option(), 2, TAG, __FILE__, line, func, text, n);
		else
			imp_log_fun(6, IMP_Log_Get_Option(), 2, TAG, __FILE__, line, func, "%s(%d):Invalid Channel Num:%d\n", func, line, n);
		return NULL;
	}
	pthread_mutex_lock(&chn_lock);
	if (chn[n].state == CHN_LIVE) {
		c = &chn[n];
		chn_hold(c);
	}
	pthread_mutex_unlock(&chn_lock);
	if (!c)
		imp_log_fun(6, IMP_Log_Get_Option(), 2, TAG, __FILE__, line, func, "%s: Encoder Channel%d hasn't been created\n", func, n);
	return c;
}
/* why it returned NULL */
static int no_chn(int n) { return n < 0 || n >= NR_ENC_CHN ? E_CHN : E_NOCHN; }

struct enc_channel *enc_chn_get(int n, const char *func) { return chn_get(n, NULL, func, __LINE__); }
#define GET(n) chn_get(n, "Invalid Channel Num: %d\n", __func__, __LINE__)
#define GETL(n) chn_get(n, NULL, __func__, __LINE__)
#define GET_(n) chn_get(n, "Invalid Channel Num:%d\n", __func__, __LINE__)

/* settings that must come before the channel: NULL and a message when it is too late */
static struct enc_config *config(int n, const char *text, const char *func)
{
	if (n < 0 || n >= NR_ENC_CHN) {
		imp_log_fun(6, IMP_Log_Get_Option(), 2, TAG, __FILE__, __LINE__, func, "Invalid Channel Num: %d\n", n);
		return NULL;
	}
	if (text && chn[n].state != CHN_FREE) {
		imp_log_fun(6, IMP_Log_Get_Option(), 2, TAG, __FILE__, __LINE__, func, text, n);
		return NULL;
	}
	return &chn[n].cfg;
}

static int no_pointer(const void *p, const char *func)
{
	if (p)
		return 0;
	imp_log_fun(6, IMP_Log_Get_Option(), 2, TAG, __FILE__, __LINE__, func, "%s: argument is NULL\n", func);
	return -1;
}
#define NEED(p) do { if (no_pointer(p, __func__)) return E_NULL; } while (0)

/* ---------------------------------------------------------------- device and groups */
#ifdef CHIP_T41
#define INIT_UNDO() ivpu_free()
#else
#define INIT_UNDO() (void)0
#endif

int EncoderInit(void)
{
	struct device *d;

#ifdef CHIP_T41
	if (ivpu_alloc() < 0) {
		LOGE(TAG, "alloc_encoder failed\n");
		return E(0x8000);
	}
#endif
	d = alloc_device("Encoder", sizeof *enc);
	if (!d) {
		LOGE(TAG, "alloc_encoder failed\n");
		INIT_UNDO();
		return -1;
	}
	d->nr_groups = NR_ENC_GROUPS;
	d->id = DEV_ID_ENC;
	enc = (struct encoder *)d->priv;
	enc->device = d;
	if (AL_Codec_Create() < 0) {
		LOGE(TAG, "encoder_init failed\n");
		free_device(d);
		enc = NULL;
		INIT_UNDO();
		return -1;
	}
	return 0;
}

int EncoderExit(void)
{
	int i;

	if (!enc)
		return 0;
	/* the codec below them goes */
	for (i = NR_ENC_CHN - 1; i >= 0; i--)
		if (chn[i].state == CHN_LIVE)
			IMP_Encoder_DestroyChn(i);
	AL_Codec_Destroy();
	free_device(enc->device);
	enc = NULL;
	INIT_UNDO();
	return 0;
}

int IMP_Encoder_CreateGroup(int n)
{
	struct device *d;
	struct group *g;
	char name[40];

	if (n < 0 || n >= NR_ENC_GROUPS) {
		LOGE(TAG, "Invalid group num%d\n", n);
		return E_ARG;
	}
	if (!enc) {
		LOGE(TAG, "Invalid Encoder\n");
		return E_NOCHN;
	}
	d = enc->device;
	if (d->group[n]) {	/* the original forgot the old one with its thread */
		LOGE(TAG, "This Encoder Group(%d) has already been created\n", n);
		return -1;
	}
	sprintf(name, "%s-%d", d->name, n);
	g = create_group(DEV_ID_ENC, n, name, enc_group_update);
	if (!g)
		return -1;
	g->device = d;
	g->nr_outputs = 1;
	enc->group[n].id = n;
	d->group[n] = g;
	return 0;
}

int IMP_Encoder_DestroyGroup(int n)
{
	struct enc_group *g;
	int used, i;

	if (n < 0 || n >= NR_ENC_GROUPS) {
		LOGE(TAG, "Invalid group num%d\n", n);
		return E_ARG;
	}
	if (!enc) {
		LOGE(TAG, "Encoder is not found\n");
		return E_NOCHN;
	}
	g = &enc->group[n];
	pthread_mutex_lock(&chn_lock);
	for (used = i = 0; i < GROUP_CHNS; i++)
		used |= g->chn[i] != NULL;
	pthread_mutex_unlock(&chn_lock);
	if (ENC_T31 && used) {
		LOGE(TAG, "Group-%d have other register channel\n", n);
		return -1;
	}
	if (!enc->device->group[n]) {
		LOGE(TAG, "Group-%d is not created\n", n);
		return E_NOCHN;
	}
	destroy_group(enc->device->group[n], DEV_ID_ENC);
	enc->device->group[n] = NULL;
	return 0;
}

int IMP_Encoder_RegisterChn(int grp, int n)
{
	struct enc_channel *c;
	struct enc_group *g;
	int i = GROUP_CHNS;

	if (grp < 0 || grp >= NR_ENC_GROUPS) {
		LOGE(TAG, "Invalid Encoder Group Num: %d\n", grp);
		return E_CHN;
	}
	c = GET(n);
	if (!c)
		return no_chn(n);
#ifdef CHIP_T41
	if (c->attr.bEnableIvdc && (!DIRECT(c) || grp)) {
		LOGE(TAG, "%s: IVDC Encoder Channel%d should register Group0\n", __func__, n);
		chn_put(c);
		return E(0x80);
	}
#endif
	g = &enc->group[grp];
	pthread_mutex_lock(&chn_lock);
	if (!c->registered)
		for (i = 0; i < GROUP_CHNS && g->chn[i]; i++)
			;
	if (i < GROUP_CHNS) {
		g->chn[i] = c;
		g->nr++;
		c->group = g;
		c->registered = 1;
	}
	pthread_mutex_unlock(&chn_lock);
	/* the original reported success, and lost the channel or encoded pictures twice */
	if (i == GROUP_CHNS)
		LOGE(TAG, "Channel%d is registered already or Group-%d is full\n", n, grp);
	chn_put(c);
	return i < GROUP_CHNS ? 0 : -1;
}

static void unregister(struct enc_channel *c)
{
	int i;

	pthread_mutex_lock(&chn_lock);
	if (c->registered) {
		for (i = 0; i < GROUP_CHNS; i++)
			if (c->group->chn[i] == c)
				c->group->chn[i] = NULL;
		c->group->nr--;
		c->registered = 0;
	}
	pthread_mutex_unlock(&chn_lock);
}

int IMP_Encoder_UnRegisterChn(int n)
{
	struct enc_channel *c = GET(n);

	if (!c)
		return no_chn(n);
	unregister(c);
	chn_put(c);
	return 0;
}

/* ---------------------------------------------------------------- settings of a new channel */
#ifdef CHIP_T41
enum { MIN_QP = 18, MAX_QP = 45 };
struct fix_qp { int16_t initial, min, max; };	/* IMPEncoderAttrFixQP */
#else
enum { MIN_QP = 15, MAX_QP = 48 };
#endif

int IMP_Encoder_SetDefaultParam(IMPEncoderChnAttr *a, IMPEncoderProfile profile, IMPEncoderRcMode mode, uint16_t w, uint16_t h,
				uint32_t num, uint32_t den, uint32_t gop, int same, int qp, uint32_t rate)
{
	unsigned type = (unsigned)profile >> 24;
	IMPEncoderAttrRcMode *rc;
#ifdef CHIP_T41
	struct fix_qp fix;
#endif

	NEED(a);
	if (type > IMP_ENC_TYPE_JPEG) {
		LOGE(TAG, "unsupported encode type:%d, we only support avc, hevc and jpeg type\n", type);
		return E_ARG;
	}
	if (!den) {
		LOGE(TAG, "invalid parameters:frmRateNum = %d, frmRateDen = %d\n", num, den);
		return E_NOTSUP;
	}
	if (type == IMP_ENC_TYPE_JPEG)
		mode = IMP_ENC_RC_MODE_FIXQP;
	if ((unsigned)mode > IMP_ENC_RC_MODE_CAPPED_QUALITY) {
		LOGE(TAG, "unsupported rcmode:%d, we only support fixqp, cbr, vbr, capped vbr, capped quality\n", mode);
		return E_ARG;
	}
	memset(a, 0, sizeof *a);
	a->encAttr.eProfile = profile;
#ifdef CHIP_T41
	a->encAttr.encVputype = IMP_ENC_TPYE_AVPU;
#endif
	a->encAttr.uLevel = type == IMP_ENC_TYPE_AVC ? 51 : type == IMP_ENC_TYPE_HEVC ? 50 : 0;
	a->encAttr.uTier = type == IMP_ENC_TYPE_HEVC;
	a->encAttr.uWidth = w;
	a->encAttr.uHeight = h;
	a->encAttr.ePicFormat = IMP_ENC_PIC_FORMAT_420_8BITS;
	a->encAttr.eEncOptions = IMP_ENC_OPT_RDO_COST_MODE | IMP_ENC_OPT_COMPRESS | IMP_ENC_OPT_ENABLE_AUTO_QP;
#ifdef CHIP_T40
	a->encAttr.eEncOptions |= IMP_ENC_OPT_L2_CACHE;
#endif
#ifdef CHIP_T41
	if (type != IMP_ENC_TYPE_JPEG)
		a->encAttr.eEncOptions |= IMP_ENC_OPT_MMA;
	a->encAttr.eEncTools = IMP_ENC_TOOL_LF_X_TILE | IMP_ENC_TOOL_LF_X_SLICE | IMP_ENC_TOOL_LF;
#else
	a->encAttr.eEncTools = IMP_ENC_TOOL_TRANSFO_SKIP | IMP_ENC_TOOL_LF_X_TILE | IMP_ENC_TOOL_LF_X_SLICE | IMP_ENC_TOOL_LF;
#endif

	rc = &a->rcAttr.attrRcMode;
	rc->rcMode = mode;
	switch (mode) {
	case IMP_ENC_RC_MODE_FIXQP:
		rc->attrFixQp.iInitialQP = qp;
#ifdef CHIP_T41
		fix = type == IMP_ENC_TYPE_JPEG ? (struct fix_qp) { qp, 1, 100 } : (struct fix_qp) { qp, MIN_QP, MAX_QP };
		if (type > IMP_ENC_TYPE_HEVC && type != IMP_ENC_TYPE_JPEG)
			fix.min = fix.max = 0;
		memcpy(&rc->attrFixQp, &fix, sizeof fix);
#endif
		break;
	case IMP_ENC_RC_MODE_CBR:
		rc->attrCbr = (IMPEncoderAttrCbr) { rate, qp, MIN_QP, MAX_QP, -1, -1, IMP_ENC_RC_SCN_CHG_RES, rate * 2 };
		break;
	case IMP_ENC_RC_MODE_CAPPED_VBR:
	case IMP_ENC_RC_MODE_CAPPED_QUALITY:
		rc->attrCappedVbr.uMaxPSNR = 42;
		/* fall through */
	case IMP_ENC_RC_MODE_VBR:
		rc->attrVbr = (IMPEncoderAttrVbr) { rate, rate * 4 / 3, qp, MIN_QP, MAX_QP, -1, -1, IMP_ENC_RC_SCN_CHG_RES, rate * 2 };
		break;
	default:
		break;
	}
	a->rcAttr.outFrmRate.frmRateNum = num;
	a->rcAttr.outFrmRate.frmRateDen = den;
	a->gopAttr.uGopCtrlMode = IMP_ENC_GOP_CTRL_MODE_DEFAULT;
	a->gopAttr.uGopLength = gop;
	a->gopAttr.uMaxSameSenceCnt = same > 0 ? same : 1;
	return 0;
}

int IMP_Encoder_SetMaxStreamCnt(int n, int count)
{
	struct enc_config *c = config(n, "Max StreamCnt must be set before channel created, encChn=%d\n", __func__);

	if (!c)
		return n < 0 || n >= NR_ENC_CHN ? E_CHN : E_EXIST;
	c->max_streams = count;
	return 0;
}

int IMP_Encoder_GetMaxStreamCnt(int n, int *count)
{
	struct enc_config *c = config(n, NULL, __func__);

	NEED(count);
	if (!c)
		return n < 0 || n >= NR_ENC_CHN ? E_CHN : E_EXIST;
	*count = c->max_streams;
	return 0;
}

int IMP_Encoder_SetStreamBufSize(int n, uint32_t size)
{
	struct enc_config *c = config(n, "Max StreamCnt must be set before channel created, encChn=%d\n", __func__);

	if (!c)
		return n < 0 || n >= NR_ENC_CHN ? E_CHN : E_EXIST;
	c->stream_size = size;
	return 0;
}

int IMP_Encoder_GetStreamBufSize(int n, uint32_t *size)
{
	struct enc_config *c = config(n, NULL, __func__);

	NEED(size);
	if (!c)
		return n < 0 || n >= NR_ENC_CHN ? E_CHN : E_EXIST;
	*size = c->stream_size;
	return 0;
}

#ifndef CHIP_T41
int IMP_Encoder_SetFisheyeEnableStatus(int n, int enable)
{
	struct enc_config *c = config(n, "fisheye enabled status must be set before channel created, encChn=%d\n", __func__);

	if (!c)
		return n < 0 || n >= NR_ENC_CHN ? E_CHN : E_EXIST;
	c->fisheye = !!enable;
	return 0;
}

int IMP_Encoder_GetFisheyeEnableStatus(int n, int *enable)
{
	struct enc_config *c = config(n, NULL, __func__);

	NEED(enable);
	if (!c)
		return n < 0 || n >= NR_ENC_CHN ? E_CHN : E_EXIST;
	*enable = c->fisheye;
	return 0;
}
#endif

#if ENC_T31
int IMP_Encoder_SetChnEntropyMode(int n, IMPEncoderEntropyMode mode)
{
	struct enc_config *c = config(n, "This channel has already been created\n", __func__);

	if (!c)
		return n < 0 || n >= NR_ENC_CHN ? E_CHN : E_EXIST;
	c->entropy = mode;
	return 0;
}
#endif

int IMP_Encoder_SetbufshareChn(int n, int share)
{
	if (n < 0 || n >= NR_ENC_CHN) {
		LOGE(TAG, "encChn Channel Num: %d\n", n);
		return E_CHN;
	}
	if (share >= NR_ENC_CHN) {
		LOGE(TAG, "Invalid share Channel Num: %d\n", n);
		return E_CHN;
	}
	chn[n].cfg.share_chn = share;	/* read by IMP_Encoder_CreateChn(); negative: none */
	LOGD(TAG, "%s: encChn:%d, shareChn:%d\n", __func__, n, share);
	return 0;
}

/* ---------------------------------------------------------------- creating */
uint32_t *enc_max_picture(IMPEncoderAttrRcMode *rc)
{
	switch (rc->rcMode) {
	case IMP_ENC_RC_MODE_CBR:
		return &rc->attrCbr.uMaxPictureSize;
	case IMP_ENC_RC_MODE_VBR:
	case IMP_ENC_RC_MODE_CAPPED_VBR:
	case IMP_ENC_RC_MODE_CAPPED_QUALITY:
		return &rc->attrVbr.uMaxPictureSize;
	default:
		return NULL;
	}
}

static void set_qp_range(struct al_rc *rc, int min, int max)
{
	int i;

	for (i = 0; i < AL_QPS; i++) {
		rc->min_qp[i] = min;
		rc->max_qp[i] = max;
	}
}

/* -1: unknown mode */
static int fill_rc(struct al_rc *rc, const IMPEncoderAttrRcMode *a)
{
	const IMPEncoderAttrVbr *v = &a->attrVbr;	/* the capped modes begin the same */
#ifdef CHIP_T41
	struct fix_qp fix;
#endif

	switch (a->rcMode) {
	case IMP_ENC_RC_MODE_FIXQP:
		rc->mode = a->rcMode;
		rc->init_qp = a->attrFixQp.iInitialQP;
#ifdef CHIP_T41
		memcpy(&fix, &a->attrFixQp, sizeof fix);
		set_qp_range(rc, fix.min, fix.max);
#endif
		return 0;
	case IMP_ENC_RC_MODE_CBR:
		rc->target = rc->max = a->attrCbr.uTargetBitRate * 1000;
		rc->init_qp = a->attrCbr.iInitialQP;
		set_qp_range(rc, a->attrCbr.iMinQP, a->attrCbr.iMaxQP);
		rc->ip_delta = a->attrCbr.iIPDelta;
		rc->pb_delta = a->attrCbr.iPBDelta;
		rc->options = a->attrCbr.eRcOptions;
		rc->max_size[2] = a->attrCbr.uMaxPictureSize * 1000;
		break;
	case IMP_ENC_RC_MODE_CAPPED_VBR:
	case IMP_ENC_RC_MODE_CAPPED_QUALITY:
		rc->max_psnr = a->attrCappedVbr.uMaxPSNR * 100;
		/* fall through */
	case IMP_ENC_RC_MODE_VBR:
		rc->target = v->uTargetBitRate * 1000;
		rc->max = v->uMaxBitRate * 1000;
		rc->init_qp = v->iInitialQP;
		set_qp_range(rc, v->iMinQP, v->iMaxQP);
		rc->ip_delta = v->iIPDelta;
		rc->pb_delta = v->iPBDelta;
		rc->options = v->eRcOptions;
		rc->max_size[2] = v->uMaxPictureSize * 1000;
		break;
	default:
		LOGE(TAG, "RC Mode %d not support yet\n", a->rcMode);
		return -1;
	}
	rc->mode = a->rcMode;
	return 0;
}

static int fill_param(struct enc_channel *c, struct codec_param *p)
{
	const IMPEncoderEncAttr *a = &c->attr.encAttr;
	const IMPEncoderGopAttr *g = &c->attr.gopAttr;
	IMPEncoderFrmRate *out = &c->attr.rcAttr.outFrmRate;
	struct al_settings *s = &p->set;

	AL_Codec_Encode_SetDefaultParam(p);
	p->channel = c->index;
	p->streams = c->cfg.max_streams;
	p->stream_size = c->cfg.stream_size;
	s->width = s->src_width = a->uWidth;
	s->height = s->src_height = a->uHeight;
	s->profile = a->eProfile;
	s->level = a->uLevel;
	s->tier = a->uTier;
	s->pic_format = a->ePicFormat;
	s->options = a->eEncOptions;
	s->tools = a->eEncTools;
#ifdef CHIP_T41
	p->direct = c->direct;
	if (s->options & IMP_ENC_OPT_MMA)
		s->mv_range = 16;
#else
	s->fisheye = c->cfg.fisheye;
#endif
	if (c->provider) {
		p->share = 1;
		p->stream_mngr = c->provider->stream_mngr;
		p->stream_ctx = c->provider->stream_ctx;
	}
#if ENC_T31
	if (s->profile < IMP_ENC_PROFILE_AVC_HIGH)
		s->scaling_list = 0;
	if (c->cfg.entropy == IMP_ENC_ENTROPY_MODE_CAVLC)
		s->entropy = 0;
	else if (c->cfg.entropy == IMP_ENC_ENTROPY_MODE_CABAC)
		s->entropy = 1;
#endif
	if (fill_rc(&s->rc, &c->attr.rcAttr.attrRcMode) < 0) {
		LOGE(TAG, "channel_encoder_set_rc_param failed\n");
		return -1;
	}
	if (!out->frmRateNum || !out->frmRateDen) {	/* an assertion in the original */
		LOGE(TAG, "outFrmRate %u/%u\n", out->frmRateNum, out->frmRateDen);
		return -1;
	}
	c_reduce_fraction(&out->frmRateNum, &out->frmRateDen);
	s->rc.fps = out->frmRateNum;
	s->rc.clk = out->frmRateDen * 1000;
	c->set_rate.frmRateNum = s->rc.fps;
	c->set_rate.frmRateDen = s->rc.clk / 1000;
	s->gop.mode = g->uGopCtrlMode == IMP_ENC_GOP_CTRL_MODE_SMARTP ? 2 : g->uGopCtrlMode;
	s->gop.length = g->uGopLength;
	s->gop.idr_freq = (g->uMaxSameSenceCnt ? g->uMaxSameSenceCnt : 1) * g->uGopLength;
	s->gop.lt = g->bEnableLT;
	s->gop.lt_freq = g->uFreqLT;
	s->gop.ltrc = g->bLTRC;
	s->gop.nr_b = 0;
	c->set_gop = *g;
	c->max_i_size = s->rc.max_size[2];
	return 0;
}

static void codec_put(struct codec_ref *r)
{
	int last;

	if (!r)
		return;
	pthread_mutex_lock(&chn_lock);
	last = !--r->users;
	pthread_mutex_unlock(&chn_lock);
	if (last) {
		AL_Codec_Encode_Destroy(r->codec);
		free(r);
	}
}

static int alloc_slots(struct enc_channel *c)
{
	c->slots = calloc(c->nr_slots, sizeof *c->slots);
	if (c->slots)
		return 0;
	LOGE(TAG, "malloc enc_chn->frame_streams enc_chn->index=%d failed\n", c->index);
	return -1;
}

#ifdef CHIP_T41
static int alloc_copies(struct enc_channel *c, size_t size)
{
	c->copy_size = size;
	c->copies = malloc(c->nr_slots * size);
	if (c->copies)
		return 0;
	LOGE(TAG, "Channel buffer alloc failed(%s)\n", strerror(errno));
	return -1;
}

static int open_ivpu(struct enc_channel *c)
{
	IMPEncoderEncAttr *a = &c->attr.encAttr;

	/* nothing else counts for this core, and IMP_Encoder_GetChnAttr() shows it */
	c->attr.gopAttr = (IMPEncoderGopAttr) { 0 };
	c->attr.rcAttr.attrRcMode = (IMPEncoderAttrRcMode) { 0 };
	a->uLevel = a->uTier = 0;
	a->ePicFormat = a->eEncOptions = a->eEncTools = 0;
	a->crop = (IMPEncoderCropCfg) { 0 };
	if (!a->bufSize)
		a->bufSize = a->uWidth * a->uHeight * 3 / 2 / 2 + 0x1080;
	c->cfg.stream_size = a->bufSize;
	/*
	 * The JPEG encoder writes first and tells the size then, up to that of its own buffer.  The original gives it
	 * bufSize bytes.  Memory that no picture reaches costs nothing.
	 */
	if (alloc_slots(c) < 0 || alloc_copies(c, (ivpu_size > a->bufSize ? ivpu_size : a->bufSize) + IVPU_HEADERS) < 0)
		return -1;
	LOGI(TAG, "encChn=%d,srcStreamCnt=%u,enc_chn->stream_frame_size=%u\n", c->index, c->cfg.max_streams, c->cfg.stream_size);
	return ivpu_open(c);
}
#define OPEN_IVPU open_ivpu
#define CLOSE_IVPU ivpu_close

/* the way of the pictures, and what this chip cannot do; 0 or the error for the caller */
static int open_t41(struct enc_channel *c)
{
	const IMPEncoderEncAttr *a = &c->attr.encAttr;
	unsigned align = JPEG(c) || a->eProfile >> 24 == IMP_ENC_TYPE_AVC ? 16 : 32, pad;

	if (a->encVputype != IMP_ENC_TPYE_AVPU && !IS_IVPU(c)) {	/* a channel without encoder in the original */
		LOGE(TAG, "encVputype %d\n", a->encVputype);
		return -1;
	}
	if (!IS_IVPU(c) && JPEG(c) && a->eEncOptions & IMP_ENC_OPT_MMA) {
		LOGE(TAG, "Jpeg channel not support IMP_ENC_OPT_MMA\n");
		return -1;
	}
	if (!c->attr.bEnableIvdc)
		return 0;
	c->direct_fd = open("/dev/misc-ivdc", O_RDONLY | O_CLOEXEC);
	if (c->direct_fd < 0) {
		LOGE(TAG, "open misc-ivdc failed\n");
		return E(0x2000);
	}
	if (ioctl(c->direct_fd, TISP_VIDIOC_GET_DIRECT, &c->direct) < 0) {
		LOGE(TAG, "%s(%d): TISP_VIDIOC_GET_DIRECT failed\n", __func__, __LINE__);
		return E(0x2000);
	}
	if (c->direct && !IS_IVPU(c)) {
		/* lines the ISP adds below the picture, for luma and chroma */
		pad = -a->uHeight & (align - 1);
		write_reg_32(0x132000c0, !!pad << 15 | !!pad << 7 | pad | pad / 2 << 8);
		write_reg_32(0x13200008, 0x24);
	}
	return 0;
}
#else
#define alloc_copies(c, size) 0
#define OPEN_IVPU(c) -1
#define CLOSE_IVPU(c) (void)0
#endif

static int open_codec(struct enc_channel *c)
{
	struct codec_param p;
	int nr, size, i;

	if (fill_param(c, &p) < 0)
		return -1;
	c->codec = calloc(1, sizeof *c->codec);
	if (!c->codec)
		return -1;
	c->codec->users = 1;
	if (AL_Codec_Encode_Create(&c->codec->codec, &p) < 0) {
		LOGE(TAG, "Codec_Encode_Create failed\n");
		free(c->codec);
		c->codec = NULL;
		return -1;
	}
	if (!JPEG(c)) {
		c->codec->stream_mngr = p.stream_mngr;
		c->codec->stream_ctx = p.stream_ctx;
	}
	AL_Codec_Encode_GetSrcFrameCntAndSize(c->codec->codec, &nr, &size);
	LOGI(TAG, "encChn=%d,srcFrameCnt=%u,srcFrameSize=%u\n", c->index, nr, size);
	c->frames = calloc(nr, sizeof *c->frames);
	if (!c->frames || !Fifo_Init(&c->free_frames, nr)) {
		LOGE(TAG, "calloc srcFrameArray failed\n");
		return -1;
	}
	for (i = 0; i < nr; i++)
		Fifo_Queue(&c->free_frames, &c->frames[i], AL_FOREVER);

	if (alloc_slots(c) < 0)
		return -1;
	AL_Codec_Encode_GetSrcStreamCntAndSize(c->codec->codec, &nr, &size);
	c->cfg.stream_size = size;
	LOGI(TAG, "encChn=%d,srcStreamCnt=%u,enc_chn->stream_frame_size=%u\n", c->index, nr, size);
	c->max_bits = (uint32_t)size * 8 * 0.8;
	return IS_SHARED(c) ? alloc_copies(c, size) : 0;
}

static int start_threads(struct enc_channel *c)
{
	if (pthread_create(&c->release_thread, NULL, enc_release_thread, c)) {
		LOGE(TAG, "pthread_create release_frame_thread failed\n");
		c->release_thread = 0;
		return -1;
	}
	if (pthread_create(&c->stream_thread, NULL, enc_stream_thread, c)) {
		LOGE(TAG, "pthread_create update_frmstrm failed\n");
		c->stream_thread = 0;
		return -1;
	}
	return 0;
}

/* undoes as much of IMP_Encoder_CreateChn() as was done; no user is left */
static void chn_close(struct enc_channel *c)
{
	if (IS_IVPU(c))
		CLOSE_IVPU(c);
	if (c->stream_thread) {
		AL_Codec_Encode_Commit_FilledFifo(c->codec->codec);
		pthread_join(c->stream_thread, NULL);
		/* pictures the core still has */
		if (c->encoded != c->frames_in && codec_nr_b(c->codec->codec))
			AL_Codec_Encode_Process(c->codec->codec, NULL);	/* no P picture will follow the B pictures */
		while (c->encoded != c->frames_in)
			if (enc_finish_one(c) < 0)
				usleep(1000);
	}
	if (c->release_thread) {
		pthread_mutex_lock(&c->release_lock);
		c->release_stop = 1;
		pthread_mutex_unlock(&c->release_lock);
		sem_post(&c->release_sem);
		pthread_join(c->release_thread, NULL);
	}
	if (c->slots)
		enc_release_all(c);
	codec_put(c->codec);
	codec_put(c->provider);
	if (c->free_frames.lock)
		Fifo_Deinit(&c->free_frames);
	free(c->frames);
	free(c->slots);
#ifdef CHIP_T41
	if (IS_SHARED(c))
		avpu_put();
	free(c->copies);
	if (c->direct_fd >= 0)
		close(c->direct_fd);
#endif
	free(c->resize_frame);
	free(c->resize_tmp);
	video_vbm_free(c->resize_buf);
	if (c->eventfd >= 0)
		close(c->eventfd);
	pthread_mutex_destroy(&c->release_lock);
	pthread_cond_destroy(&c->ended);
	sem_destroy(&c->release_sem);
	pthread_mutex_destroy(&c->lock);
	pthread_cond_destroy(&c->coded);
	sem_destroy(&c->space);
	pthread_mutex_destroy(&c->stream_lock);
	pthread_cond_destroy(&c->stream_cond);
	sem_destroy(&c->poll);
	pthread_mutex_destroy(&c->stop_lock);
}

static void set_state(struct enc_channel *c, int state)
{
	pthread_mutex_lock(&chn_lock);
	c->state = state;
	pthread_mutex_unlock(&chn_lock);
}

/* a floor for the largest picture, in kbit: 1000 for 1280x720 */
static uint32_t min_picture(uint32_t pixels)
{
	float v = pixels > 1280 * 720 ? log10f(pixels / 921600.0) + 1.0f : 1.0f / (log10f(921600.0f / pixels) + 1.0f);

	return v * 1000.0f;
}

int IMP_Encoder_CreateChn(int n, const IMPEncoderChnAttr *attr)
{
	struct enc_channel *c;
	pthread_condattr_t monotonic;
	int busy, share, r = E_CREATE;
	uint32_t *size, min;

	if (n < 0 || n >= NR_ENC_CHN) {
		LOGE(TAG, "Invalid Channel Num: %d\n", n);
		return E_CHN;
	}
	if (!attr) {
		LOGE(TAG, "Channel Attr is NULL\n");
		return E_NULL;
	}
	c = &chn[n];
	pthread_mutex_lock(&chn_lock);
	busy = c->state != CHN_FREE;
	if (!busy)
		c->state = CHN_BUSY;
	pthread_mutex_unlock(&chn_lock);
	if (busy) {
#ifdef CHIP_T40
		LOGE(TAG, "This channel(%d) has already been created\n", n);
#else
		LOGE(TAG, "This channel has already been created\n");
#endif
		return E_EXIST;
	}
#if ENC_T31
	busy = get_cpu_id();
	if ((busy == 0x15 || busy == 0x16) && attr->encAttr.eProfile == IMP_ENC_PROFILE_HEVC_MAIN) {
		LOGE(TAG, "The SOC_T31_ZC/SOC_T31_LC not support HEVC!!!\n");
		puts("The SOC_T31_ZC/SOC_T31_LC not support HEVC!!!");
		set_state(c, CHN_FREE);
		return -1;
	}
#endif
	memset(&c->group, 0, sizeof *c - offsetof(struct enc_channel, group));
	c->index = n;
	c->eventfd = -1;
	c->attr = *attr;
#ifdef CHIP_T41
	c->shared = !IS_IVPU(c) && avpu_take();
	c->direct_fd = -1;
#endif
	c->request_idr = 1;
	c->stat.work_done = 1;
	pthread_mutex_init(&c->release_lock, NULL);
	pthread_condattr_init(&monotonic);
	pthread_condattr_setclock(&monotonic, CLOCK_MONOTONIC);
	pthread_cond_init(&c->ended, &monotonic);
	sem_init(&c->release_sem, 0, 0);
	pthread_mutex_init(&c->lock, NULL);
	pthread_cond_init(&c->coded, &monotonic);
	pthread_mutex_init(&c->stream_lock, NULL);
	pthread_cond_init(&c->stream_cond, NULL);
	sem_init(&c->poll, 0, 0);
	pthread_mutex_init(&c->stop_lock, NULL);

	if (c->cfg.max_streams < 1)
		c->cfg.max_streams = JPEG(c) || IS_SHARED(c) ? 1 : 2;
	c->nr_slots = c->cfg.max_streams;
	if (c->attr.gopAttr.uGopCtrlMode == IMP_ENC_GOP_CTRL_MODE_PYRAMIDAL && !JPEG(c))
		c->nr_slots += B_SLOTS;
	sem_init(&c->space, 0, c->nr_slots);
	if (IS_SHARED(c) && c->nr_slots != c->cfg.max_streams) {
		/* a B picture waits with the only buffer for a P picture that needs it, too */
		LOGE(TAG, "enc[%d]: no pyramidal GOP with one stream buffer for all channels\n", n);
		goto fail;
	}
	size = enc_max_picture(&c->attr.rcAttr.attrRcMode);
	min = min_picture(attr->encAttr.uWidth * attr->encAttr.uHeight);
	if (!ENC_T41 && size && *size < min)
		*size = min;

	share = c->cfg.share_chn;
	if (IS_IVPU(c)) {
		;	/* has buffers of its own */
	} else if (JPEG(c) && share < 0) {
		LOGW(TAG, "Jpeg channel will not share buff\n");
	} else if (JPEG(c)) {
		pthread_mutex_lock(&chn_lock);
		if (chn[share].state == CHN_LIVE && chn[share].codec->stream_mngr) {
			c->provider = chn[share].codec;
			c->provider->users++;
		}
		pthread_mutex_unlock(&chn_lock);
		if (!c->provider) {
			LOGE(TAG, "Jpeg channel need create after channel 0\n");
			goto fail;
		}
	}
#ifdef CHIP_T41
	r = open_t41(c);
	if (r < 0)
		goto fail;
	r = E_CREATE;
#endif
	c->eventfd = eventfd(0, EFD_CLOEXEC | EFD_SEMAPHORE);
	if (c->eventfd < 0) {
		LOGE(TAG, "Channel%d create device file handler failed\n", n);
		goto fail;
	}
	if (IS_IVPU(c))
		r = OPEN_IVPU(c);
	else if (open_codec(c) == 0 && start_threads(c) == 0)
		r = 0;
	if (r < 0) {
		LOGE(TAG, "Channel%d encoder init failed\n", n);
		goto fail;
	}
	set_state(c, CHN_LIVE);
	return 0;
fail:
	chn_close(c);
	set_state(c, CHN_FREE);
	return r;
}

int IMP_Encoder_DestroyChn(int n)
{
	struct enc_channel *c = GET(n);
	int again;

	if (!c)
		return no_chn(n);
	if (c->receiving)
		enc_stop(c);
	unregister(c);

	pthread_mutex_lock(&chn_lock);
	again = c->state != CHN_LIVE;	/* another thread is faster */
	c->state = CHN_CLOSING;
	c->users--;
	while (!again && c->users) {
		/* clients in GetStream have been woken by the stop, those in PollingStream not */
		pthread_mutex_unlock(&chn_lock);
		sem_post(&c->poll);
		usleep(1000);
		pthread_mutex_lock(&chn_lock);
	}
	pthread_mutex_unlock(&chn_lock);
	if (again)
		return -1;
	chn_close(c);
	pthread_mutex_lock(&chn_lock);
	c->cfg = (struct enc_config) { .share_chn = -1 };
	c->state = CHN_FREE;
	pthread_mutex_unlock(&chn_lock);
	return 0;
}

/* ---------------------------------------------------------------- running */
int IMP_Encoder_StartRecvPic(int n)
{
	struct enc_channel *c = GET(n);

	if (!c)
		return no_chn(n);
#ifdef CHIP_T41
	if (DIRECT(c) && !n) {
		write_reg_32(0x13200078, 0x1000000);
		write_reg_32(0x13200078, 0x1000000);
	}
#endif
	pthread_mutex_lock(&c->lock);
	c->request_idr = 1;
	pthread_mutex_unlock(&c->lock);
	pthread_mutex_lock(&c->stream_lock);
	c->receiving = 1;
	pthread_mutex_unlock(&c->stream_lock);
	chn_put(c);
	return 0;
}

int IMP_Encoder_StopRecvPic(int n)
{
	struct enc_channel *c = GET(n);
	int r;

	if (!c)
		return no_chn(n);
	pthread_cleanup_push(put, c);
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &n);
	r = enc_stop(c);
	pthread_setcancelstate(n, NULL);
	pthread_cleanup_pop(1);
	return r;
}

int IMP_Encoder_Query(int n, IMPEncoderChnStat *stat)
{
	struct enc_channel *c;

	NEED(stat);
	c = GET(n);
	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	c->stat.registered = c->registered;
	*stat = c->stat;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

/* always waits, with block == 0 too, as the original */
int IMP_Encoder_GetStream(int n, IMPEncoderStream *stream, bool block)
{
	struct enc_channel *c;
	int r;

	NEED(stream);
	c = GET(n);
	if (!c)
		return no_chn(n);
	pthread_cleanup_push(put, c);
	r = enc_get_stream(c, stream, 0);
	pthread_cleanup_pop(1);
	return r;
}

int IMP_Encoder_ReleaseStream(int n, IMPEncoderStream *stream)
{
	struct enc_channel *c;
	int i, r = -1;

	NEED(stream);
	c = GET(n);
	if (!c)
		return no_chn(n);
	for (i = 0; i < c->nr_slots; i++)
		if (stream->pack == c->slots[i].pack)
			r = enc_release_slot(c, &c->slots[i]);
	if (r < 0)
		LOGE(TAG, "Encoder Channel%d: this stream is not with the client\n", n);
	chn_put(c);
	return r;
}

/* time 0: for ever */
static int poll_stream(struct enc_channel *c, uint32_t ms)
{
	struct timespec32 t = { ms / 1000, ms % 1000 * 1000000 };
	int r = ms ? video_sem_timedwait(&c->poll, &t) : sem_wait(&c->poll);

	return c->state == CHN_LIVE ? r : -1;
}

int IMP_Encoder_PollingStream(int n, uint32_t ms)
{
	struct enc_channel *c = GET(n);
	int r = -1;

	if (!c)
		return no_chn(n);
	pthread_cleanup_push(put, c);
	if (c->registered)
		r = poll_stream(c, ms);
	else
		LOGE(TAG, "%s: Encoder Channel%d hasn't been registed\n", __func__, n), r = E_UNREG;
	pthread_cleanup_pop(1);
	return r;
}

int IMP_Encoder_GetFd(int n)
{
	struct enc_channel *c = GET(n);
	int fd;

	if (!c)
		return no_chn(n);
	fd = c->eventfd;
	chn_put(c);
	return fd;
}

int IMP_Encoder_RequestIDR(int n)
{
	struct enc_channel *c = GET(n);

	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	c->request_idr = 1;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

int IMP_Encoder_FlushStream(int n)
{
	struct enc_channel *c = GET(n);
	int left, state;

	if (!c)
		return no_chn(n);
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &state);
	pthread_mutex_lock(&c->lock);
	c->request_idr = 1;
	left = c->stat.leftStreamFrames;
	pthread_mutex_unlock(&c->lock);
	while (left-- > 0) {
		IMPEncoderStream st;

		if (poll_stream(c, 1000) == 0 && enc_get_stream(c, &st, 1) == 0)
			enc_release_slot(c, container_of(st.pack, struct enc_slot, pack));
	}
	pthread_setcancelstate(state, NULL);
	chn_put(c);
	return 0;
}

/* ---------------------------------------------------------------- settings of a running channel */
int IMP_Encoder_GetChnAttr(int n, IMPEncoderChnAttr *attr)
{
	struct enc_channel *c = GET(n);

	if (!c)
		return no_chn(n);
	if (attr) {
		pthread_mutex_lock(&c->lock);
		*attr = c->attr;
		pthread_mutex_unlock(&c->lock);
	} else {
		LOGE(TAG, "attr is NULL\n");
	}
	chn_put(c);
	return attr ? 0 : E_NULL;
}

int IMP_Encoder_GetChnEncType(int n, IMPEncoderEncType *type)
{
	struct enc_channel *c;

	NEED(type);
	c = GET_(n);
	if (!c)
		return no_chn(n);
	*type = (unsigned)c->attr.encAttr.eProfile >> 24;
	chn_put(c);
	return 0;
}

int IMP_Encoder_GetChnAttrRcMode(int n, IMPEncoderAttrRcMode *rc)
{
	struct enc_channel *c;

	NEED(rc);
	c = GET_(n);
	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	*rc = c->attr.rcAttr.attrRcMode;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

#ifdef CHIP_T41
int IMP_Encoder_SetChnQpBounds(int, int min, int max);

/* Only rates and QP limits change, and only within the mode of the channel; both with the next picture. */
int IMP_Encoder_SetChnAttrRcMode(int n, const IMPEncoderAttrRcMode *a)
{
	struct enc_channel *c;
	const IMPEncoderAttrVbr *v = &a->attrVbr, *old;
	int cbr = a && a->rcMode == IMP_ENC_RC_MODE_CBR, bits, qp;

	NEED(a);
	c = GET(n);
	if (!c)
		return no_chn(n);
	if (IS_IVPU(c)) {
		chn_put(c);
		return E_ARG;
	}
	pthread_mutex_lock(&c->lock);
	old = &c->attr.rcAttr.attrRcMode.attrVbr;
	bits = v->uTargetBitRate != old->uTargetBitRate || (!cbr && v->uMaxBitRate != old->uMaxBitRate);
	qp = 0;
	if (cbr) {
		const IMPEncoderAttrCbr *b = &a->attrCbr, *o = &c->attr.rcAttr.attrRcMode.attrCbr;

		qp = b->iMinQP != o->iMinQP || b->iMaxQP != o->iMaxQP;
	} else {
		qp = v->iMinQP != old->iMinQP || v->iMaxQP != old->iMaxQP;
	}
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	if (!enc_max_picture((IMPEncoderAttrRcMode *)a))	/* a fixed QP does not change here */
		return 0;
	if (bits)
		IMP_Encoder_SetChnBitRate(n, v->uTargetBitRate * 1000, cbr ? 0 : v->uMaxBitRate * 1000);
	if (qp)
		IMP_Encoder_SetChnQpBounds(n, cbr ? a->attrCbr.iMinQP : v->iMinQP, cbr ? a->attrCbr.iMaxQP : v->iMaxQP);
	return 0;
}
#else
int IMP_Encoder_SetChnAttrRcMode(int n, const IMPEncoderAttrRcMode *a)
{
	struct enc_channel *c;
	struct al_rc rc;
	uint32_t *size;
	int r = -1;

	NEED(a);
	c = GET(n);
	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	memset(&rc, 0, sizeof rc);
	AL_Codec_Encode_GetRcParam(c->codec->codec, &rc);
	if (fill_rc(&rc, a) < 0) {
		LOGE(TAG, "encoder_set_rc_param faied\n");
		goto out;
	}
	if (rc.target > c->max_bits)
		rc.target = c->max_bits;
	if (rc.max > c->max_bits)
		rc.max = c->max_bits;
	rc.max_size[2] = c->max_i_size;		/* the buffers were made for it */
	if (AL_Codec_Encode_SetRcParam(c->codec->codec, &rc) < 0) {
		LOGE(TAG, "Codec_Encode_SetRcParam faied\n");	/* the original left the channel locked */
		goto out;
	}
	c->attr.rcAttr.attrRcMode = *a;
	size = enc_max_picture(&c->attr.rcAttr.attrRcMode);
	if (size)
		*size = c->max_i_size / 1000;
	r = 0;
out:
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return r;
}
#endif

int IMP_Encoder_SetChnBitRate(int n, int target, int max)
{
	struct enc_channel *c = GETL(n);

	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	c->set_target = target;
	c->set_max = c->attr.rcAttr.attrRcMode.rcMode == IMP_ENC_RC_MODE_CBR ? target : max;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

int IMP_Encoder_GetChnFrmRate(int n, IMPEncoderFrmRate *rate)
{
	struct enc_channel *c;
#ifndef CHIP_T41
	uint16_t fps = 0, clk = 0;
#endif

	NEED(rate);
	c = GET_(n);
	if (!c)
		return no_chn(n);
#ifdef CHIP_T41
	pthread_mutex_lock(&c->lock);
	*rate = c->attr.rcAttr.outFrmRate;
	pthread_mutex_unlock(&c->lock);
#else
	AL_Codec_Encode_GetFrameRate(c->codec->codec, &fps, &clk);
	rate->frmRateNum = fps;
	rate->frmRateDen = clk / 1000;
#endif
	chn_put(c);
	return 0;
}

int IMP_Encoder_SetChnFrmRate(int n, const IMPEncoderFrmRate *rate)
{
	struct enc_channel *c;
	IMPEncoderFrmRate r;

	NEED(rate);
	r = *rate;
	if (n >= 0 && n < NR_ENC_CHN && (!r.frmRateNum || !r.frmRateDen)) {
		LOGE(TAG, "Invalid Param fps: pstFps->frmRateNum=%u, pstFps->frmRateDen=%u\n", r.frmRateNum, r.frmRateDen);
		return E_NULL;
	}
	c = GET_(n);
	if (!c)
		return no_chn(n);
	c_reduce_fraction(&r.frmRateNum, &r.frmRateDen);
	pthread_mutex_lock(&c->lock);
	c->set_rate = r;
	pthread_mutex_unlock(&c->lock);
	LOGD(TAG, "%s:encChn=%d, enc_chn->setFrmRate.frmRateNum=%u, enc_chn->setFrmRate.frmRateDen=%u\n", __func__, n, r.frmRateNum, r.frmRateDen);
	chn_put(c);
	return 0;
}

int IMP_Encoder_GetChnGopAttr(int n, IMPEncoderGopAttr *gop)
{
	struct enc_channel *c;

	NEED(gop);
	c = GET_(n);
	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	*gop = c->attr.gopAttr;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

int IMP_Encoder_SetChnGopAttr(int n, const IMPEncoderGopAttr *gop)
{
	struct enc_channel *c;

	NEED(gop);
	c = GET(n);
	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	c->set_gop = *gop;
	pthread_mutex_unlock(&c->lock);
	LOGD(TAG, "%s:encChn=%d, enc_chn->setGopAttr.uGopLength=%u\n", __func__, n, gop->uGopLength);
	chn_put(c);
	return 0;
}

int IMP_Encoder_SetChnGopLength(int n, int length)
{
	struct enc_channel *c = GET_(n);

	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	c->set_gop.uGopLength = length;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

void enc_note_qp_bounds(IMPEncoderAttrRcMode *rc, int min, int max)
{
	if (rc->rcMode == IMP_ENC_RC_MODE_CBR) {
		rc->attrCbr.iMinQP = min;
		rc->attrCbr.iMaxQP = max;
	} else {
		rc->attrVbr.iMinQP = min;
		rc->attrVbr.iMaxQP = max;
	}
}

#if ENC_T31
/* the three QP calls do nothing with a fixed QP, as the original */
static IMPEncoderAttrRcMode *rc_lock(struct enc_channel *c)
{
	IMPEncoderAttrRcMode *rc = &c->attr.rcAttr.attrRcMode;

	pthread_mutex_lock(&c->lock);
	return rc->rcMode == IMP_ENC_RC_MODE_FIXQP ? NULL : rc;
}

int IMP_Encoder_SetChnQp(int n, int qp)
{
	struct enc_channel *c = GETL(n);
	int r = 0;

	if (!c)
		return no_chn(n);
	if (rc_lock(c))
		r = AL_Codec_Encode_SetQp(c->codec->codec, qp);
	pthread_mutex_unlock(&c->lock);
	if (r < 0)
		LOGE(TAG, "%s(%d):Encoder Channel%d Codec_Encode_SetQp failed\n", __func__, __LINE__, n);
	chn_put(c);
	return r < 0 ? -1 : 0;
}

int IMP_Encoder_SetChnQpBounds(int n, int min, int max)
{
	struct enc_channel *c = GETL(n);
	IMPEncoderAttrRcMode *rc;
	int r = 0;

	if (!c)
		return no_chn(n);
	rc = rc_lock(c);
	if (rc)
		r = AL_Codec_Encode_SetQpBounds(c->codec->codec, min, max);
	if (rc && r >= 0)
		enc_note_qp_bounds(rc, min, max);
	pthread_mutex_unlock(&c->lock);
	if (r < 0)
		LOGE(TAG, "%s(%d):Encoder Channel%d Codec_Encode_SetQpBounds failed\n", __func__, __LINE__, n);
	chn_put(c);
	return r < 0 ? -1 : 0;
}

int IMP_Encoder_SetChnQpIPDelta(int n, int delta)
{
	struct enc_channel *c = GETL(n);
	IMPEncoderAttrRcMode *rc;
	int r = 0;

	if (!c)
		return no_chn(n);
	rc = rc_lock(c);
	if (rc)
		r = AL_Codec_Encode_SetQpIPDelta(c->codec->codec, delta);
	if (rc && r >= 0) {
		if (rc->rcMode == IMP_ENC_RC_MODE_CBR)
			rc->attrCbr.iIPDelta = delta;
		else
			rc->attrVbr.iIPDelta = delta;
	}
	pthread_mutex_unlock(&c->lock);
	if (r < 0)
		LOGE(TAG, "%s(%d):Encoder Channel%d Codec_Encode_SetQpIPDelta failed\n", __func__, __LINE__, n);
	chn_put(c);
	return r < 0 ? -1 : 0;
}

#else
/* with the next picture, see apply_qp_bounds() */
int IMP_Encoder_SetChnQpBounds(int n, int min, int max)
{
	struct enc_channel *c = GETL(n);

	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	c->set_min_qp = min;
	c->set_max_qp = max;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

#ifdef CHIP_T41
int IMP_Encoder_SetChnQpBoundsPerFrame(int n, int min_i, int max_i, int min_p, int max_p)
{
	struct enc_channel *c = GETL(n);

	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	c->set_qp.min_i = min_i;
	c->set_qp.max_i = max_i;
	c->set_qp.min_p = min_p;
	c->set_qp.max_p = max_p;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

/* kbit; with the next picture, and only if both are there */
int IMP_Encoder_SetChnMaxPictureSize(int n, uint32_t i, uint32_t p)
{
	struct enc_channel *c = GET(n);

	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	c->set_size_i = i * 1000;
	c->set_size_p = p * 1000;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

int IMP_Encoder_SetAvpuJpegQp(int n, int qp)
{
	struct enc_channel *c;
	int r = 0;

	if (n >= 0 && n < NR_ENC_CHN && (unsigned)qp > 100) {
		LOGE(TAG, "Invalid Jpeg Qp:%d\n", qp);
		return E_ARG;
	}
	c = GET_(n);
	if (!c)
		return no_chn(n);
	if (!IS_IVPU(c) && JPEG(c) && c->attr.rcAttr.attrRcMode.rcMode == IMP_ENC_RC_MODE_FIXQP) {
		c->jpeg_qp = qp;
	} else {
		LOGE(TAG, "IMP_Encoder_SetAvpuJpegQp use to AVPU_JPEG\n");
		r = E_ARG;
	}
	chn_put(c);
	return r;
}

/* ---------------------------------------------------------------- one stream buffer for all channels */
struct imp_alloc alloc_avpu;
sem_t avpu_sem;
uint32_t avpu_vaddr, avpu_size = 0x23b700;
uint8_t avpu_enable, avpu_flag;		/* wanted, there: always the same, exported by the original */

static int avpu_users;

/* 1: there is such a buffer, and it stays until avpu_put() */
int avpu_take(void)
{
	int on;

	pthread_mutex_lock(&chn_lock);
	on = avpu_enable;
	avpu_users += on;
	pthread_mutex_unlock(&chn_lock);
	return on;
}

void avpu_put(void)
{
	pthread_mutex_lock(&chn_lock);
	avpu_users--;
	pthread_mutex_unlock(&chn_lock);
}

/* before the channels are created; size 0: the default */
int IMP_Encoder_SetAvpuBsShare(bool on, uint32_t size)
{
	int users;

	if (!on && !avpu_enable) {
		LOGW(TAG, "avpu shared bitstream buffer has not created.\n");
		return 0;
	}
	if (on && avpu_enable) {
		LOGW(TAG, "avpu shared bitstream buffer has been created.(avpu %p)-(size %d)\n", (void *)(uintptr_t)avpu_vaddr, avpu_size);
		return 0;
	}
	if (!on) {
		/* the original takes the buffer away from under them */
		pthread_mutex_lock(&chn_lock);
		users = avpu_users;
		if (!users)
			avpu_enable = avpu_flag = 0;
		pthread_mutex_unlock(&chn_lock);
		if (users) {
			LOGE(TAG, "avpu shared bitstream buffer: %d channels use it\n", users);
			return E_NOTSUP;
		}
		sem_destroy(&avpu_sem);
		IMP_Free(&alloc_avpu, alloc_avpu.vaddr);
		return 0;
	}
	if (size)
		avpu_size = size;
	memset(&alloc_avpu, 0, sizeof alloc_avpu);
	if (IMP_Alloc(&alloc_avpu, avpu_size, "avpuBs") < 0) {
		LOGE(TAG, "avpu shared bitstream buffer alloc failed\n");
		return E_NOMEM;
	}
	sem_init(&avpu_sem, 0, 1);
	avpu_vaddr = alloc_avpu.vaddr;
	avpu_enable = avpu_flag = 1;
	LOGI(TAG, "avpu shared bitstream buffer:%p (%d)\n", (void *)(uintptr_t)avpu_vaddr, avpu_size);
	return 0;
}
#else
/* The encoder keeps the two pointers and reads them for each picture that carries the message. */
int IMP_Encoder_SetChnSeiAttr(int n, IMPEncoderSeiAttr *a)
{
	struct enc_channel *c;
	int r;

	NEED(a);
	c = GET_(n);
	if (!c)
		return no_chn(n);
	if (a->SeiMode != IMP_ENC_SEI_MODE_NONE && (!a->uuid || !a->userData)) {
		LOGE(TAG, "%s:%d The SEI is OPEN,but the uuid or userData is NULL\n", __func__, n);
		chn_put(c);
		return -1;
	}
	if (a->SeiMode != IMP_ENC_SEI_MODE_NONE && a->userDataSize > 128) {
		LOGD(TAG, "%s:%d Too large!!The Sei Size will be adjust to 128\n", __func__, n);
		a->userDataSize = 128;
	}
	pthread_mutex_lock(&c->lock);
	r = AL_Codec_Encode_SetSei(c->codec->codec, a->SeiMode != IMP_ENC_SEI_MODE_NONE ? AL_SEI_USER : 0, a->uuid, a->userData, a->userDataSize, a->SeiMode == IMP_ENC_SEI_MODE_ALL);
	pthread_mutex_unlock(&c->lock);
	if (r < 0)
		LOGE(TAG, "%s(%d):Encoder Channel%d Codec_Encode_SetSei failed\n", __func__, __LINE__, n);
	chn_put(c);
	return r < 0 ? -1 : 0;
}

int IMP_Encoder_GetChnSeiAttr(int n, IMPEncoderSeiAttr *a)
{
	struct enc_channel *c;
	struct al_sei sei = { 0 };
	uint32_t flags = 0;
	int r;

	NEED(a);
	c = GET_(n);
	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	r = AL_Codec_Encode_GetSei(c->codec->codec, &flags, &sei);
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	if (r < 0) {
		LOGE(TAG, "%s(%d):Encoder Channel%d Codec_Encode_GetSei failed\n", __func__, __LINE__, n);
		return -1;
	}
	a->SeiMode = !flags ? IMP_ENC_SEI_MODE_NONE : sei.always ? IMP_ENC_SEI_MODE_ALL : IMP_ENC_SEI_MODE_INTRA;
	a->uuid = sei.uuid;
	a->userData = sei.data;
	a->userDataSize = sei.size;
	return 0;
}
#endif
#endif

/* release the source picture after num/den of the usual coding time */
int IMP_Encoder_SetFrameRelease(int n, int num, int den)
{
	struct enc_channel *c = GET_(n);

	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->release_lock);
	c->release_num = num;
	c->release_den = den;
	pthread_mutex_unlock(&c->release_lock);
	chn_put(c);
	return 0;
}

int IMP_Encoder_SetChnResizeMode(int n, int in_place)
{
	struct enc_channel *c = GET(n);

	if (!c)
		return no_chn(n);
	c->resize_in_place = !!in_place;
	LOGD(TAG, "%s:%d %d\n", __func__, n, in_place);
	chn_put(c);
	return 0;
}

#if ENC_T31
/* ---------------------------------------------------------------- statistics */
int IMP_Encoder_GetChnEvalInfo(int n, void *info)
{
	struct enc_channel *c;

	NEED(info);
	c = GET_(n);
	if (!c)
		return no_chn(n);
	pthread_mutex_lock(&c->lock);
	memcpy(info, c->eval, JPEG(c) ? sizeof(IMPEncoderJpegInfo) : sizeof c->eval);
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

/* the client calls it for each stream; every `frames` calls *rate becomes the kbit/s since the last time */
int IMP_Encoder_GetChnAveBitrate(int n, IMPEncoderStream *stream, int frames, double *rate)
{
	static struct { uint64_t since; uint32_t bytes; int frames, running; } a[NR_ENC_CHN];
	uint64_t now;
	int i;

	if (n < 0 || n >= NR_ENC_CHN) {
		LOGE(TAG, "Invalid Channel Num:%d\n", n);
		return -1;
	}
	if (!stream) {
		LOGE(TAG, "The API must used after IMP_Encoder_GetStream\n");
		return -1;
	}
	NEED(rate);
	for (i = 0; i < stream->packCount; i++)
		a[n].bytes += stream->pack[i].length;
	if (!a[n].running) {
		a[n].since = system_gettime(0) / 1000;
		a[n].running = 1;
	}
	if (++a[n].frames != frames)
		return 0;
	now = system_gettime(0) / 1000;
	*rate = a[n].bytes * 8.0 / (int64_t)(now - a[n].since);
	a[n].since = now;
	a[n].bytes = 0;
	a[n].frames = 0;
	return 0;
}
#endif
