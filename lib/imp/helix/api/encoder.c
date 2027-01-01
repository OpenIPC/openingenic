/*
 * IMP_Encoder_*: groups, channels and the client's calls.  The settings of a running channel are in enc_set.c.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "enc_chn.h"

struct imp_alloc alloc_vpu_bs;
sem_t bsbufsem;
int enc_two_sensors;
#if defined CHIP_T21 || defined CHIP_T23
static uint32_t max_width, max_height;	/* of all channels ever asked for */
#endif

static struct encoder *enc;
static struct enc_channel chn[NR_ENC_CHN];
static int vpu_buffer_size;		/* IMP_Encoder_SetPoolSize() */
#if defined CHIP_T30 || defined T10_T20
enum { PROFILE_OTHER = 0x4d, POLL_STOPPED = 0 };	/* 1: IMP_Encoder_PollingStream() waits for a channel that is stopped */
#else
enum { PROFILE_OTHER = -1, POLL_STOPPED = 1 };
#endif
#ifndef CHIP_T30
#define open_h265 open_h264
#endif
pthread_mutex_t chn_lock = PTHREAD_MUTEX_INITIALIZER;

struct encoder *enc_device(void) { return enc; }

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

static struct enc_channel *hold_live(int n)
{
	struct enc_channel *c = NULL;

	pthread_mutex_lock(&chn_lock);
	if (chn[n].state == CHN_LIVE) {
		c = &chn[n];
		chn_hold(c);
	}
	pthread_mutex_unlock(&chn_lock);
	return c;
}

struct enc_channel *chn_get(int n, const char *text, const char *func, int line)
{
	struct enc_channel *c;

	if (n < 0 || n >= NR_ENC_CHN) {
		LOG_AT(6, func, line, text, n);
		return NULL;
	}
	c = hold_live(n);
	if (!c)
		LOG_AT(6, func, line, "Encoder Channel%d hasn't been created\n", n);
	return c;
}

int chn_find(int n, struct enc_channel **c, const char *text, const char *func, int line)
{
	if (n < 0 || n >= NR_ENC_CHN) {
		if (strstr(text, "%s"))
			LOG_AT(6, func, line, text, func, n);
		else
			LOG_AT(6, func, line, text, n);
		return -1;
	}
	*c = hold_live(n);
	return !!*c;
}

int enc_no_pointer(const void *p, const char *func, int line)
{
	if (p)
		return 0;
	LOG_AT(6, func, line, "%s: argument is NULL\n", func);
	return -1;
}

/* settings that must come before the channel: NULL and a message when it is too late */
static struct enc_config *config(int n, const char *text, const char *func, int line)
{
	if (n < 0 || n >= NR_ENC_CHN) {
		LOG_AT(6, func, line, "Invalid Channel Num: %d\n", n);
		return NULL;
	}
	if (text && chn[n].state != CHN_FREE) {
		LOG_AT(6, func, line, text, n);
		return NULL;
	}
	return &chn[n].cfg;
}

/* ---------------------------------------------------------------- device and groups */
static int default_vpu_buffer(void)
{
#ifdef CHIP_T21
	return 0x1fa400;
#elif defined T10_T20
	int cpu = get_cpu_id();

	return cpu >= 0 && cpu <= 2 ? 0x12c000 : 0x1fa400;
#else
	switch (get_cpu_id()) {		/* the numbers of the older chips are in the original too */
	case 0 ... 2: return 0x96000;
	case 3: case 4: case 6: case 7: return 0xfd200;
	case 5: return 0x1c2000;
	case 8 ... 11: return 0x258000;
	default: return 0x1fa400;
	}
#endif
}

int EncoderInit(void)
{
	int size = vpu_buffer_size ? vpu_buffer_size : default_vpu_buffer();
	struct device *d;

	LOGI(TAG, "IMP Alloc BS Buf size:%d\n", size);
	memset(&alloc_vpu_bs, 0, sizeof alloc_vpu_bs);
	if (IMP_Alloc(&alloc_vpu_bs, size, "vpuBs") < 0) {
		LOGE(TAG, "IMP_Alloc(%d) failed\n", size);
		return -1;
	}
	sem_init(&bsbufsem, 0, 1);
	d = alloc_device("Encoder", sizeof *enc);
	if (!d) {
		LOGE(TAG, "alloc_device() error\n");
		IMP_Free(&alloc_vpu_bs, alloc_vpu_bs.vaddr);
		sem_destroy(&bsbufsem);
		return -1;
	}
	d->nr_groups = NR_GROUPS;
	d->id = DEV_ID_ENC;
	enc = (struct encoder *)d->priv;
	enc->device = d;
#ifdef T10_T20
	ncu_memory_init();
#endif
	return 0;
}

int EncoderExit(void)
{
	int i;

	if (!enc)
		return 0;
	/* the original cleared the channels at the next start, with their threads and memory */
	for (i = NR_ENC_CHN - 1; i >= 0; i--)
		if (chn[i].state == CHN_LIVE)
			IMP_Encoder_DestroyChn(i);
#ifdef T10_T20
	ncu_memory_exit();
#endif
	free_device(enc->device);
	enc = NULL;
	IMP_Free(&alloc_vpu_bs, alloc_vpu_bs.vaddr);
	sem_destroy(&bsbufsem);
	return 0;
}

int IMP_Encoder_SetPoolSize(int size)
{
	LOGI(TAG, "IMP_Encoder_SetPoolSize:%d\n", size);
	if (size <= 0)
		return -1;
	vpu_buffer_size = size;
	return 0;
}

int IMP_Encoder_CreateGroup(int n)
{
	struct device *d;
	struct group *g;
	char name[40];

	if (n < 0 || n >= NR_GROUPS) {
		LOGE(TAG, "Invalid group num%d\n", n);
		return -1;
	}
	if (!enc) {
		LOGE(TAG, "Invalid Encoder\n");
		return -1;
	}
	d = enc->device;
	if (d->group[n]) {	/* the original forgot the old one with its thread */
		LOGE(TAG, "Group-%d is already created\n", n);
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
	if (n < 0 || n >= NR_GROUPS) {
		LOGE(TAG, "Invalid group num%d\n", n);
		return -1;
	}
	if (!enc) {
		LOGE(TAG, "Encoder is not found\n");
		return -1;
	}
	if (!enc->device->group[n]) {
		LOGE(TAG, "Group-%d is not created\n", n);
		return -1;
	}
	destroy_group(enc->device->group[n], DEV_ID_ENC);
	enc->device->group[n] = NULL;
	return 0;
}

#ifdef CHIP_T23
/* The ISP must be in direct mode for such a channel.  In mode 1 only group 0 gets pictures without memory, in mode 2 group 0 those of the first sensor and group 1 the others. */
static int may_register(const struct enc_channel *c, int grp)
{
	if (!c->attr.bEnableIvdc)
		return 1;
	if (c->direct_mode == 1)
		return !grp;
	return c->direct_mode == 2 && grp < 2 && (c->index & ~2) == grp;
}
#else
#define may_register(c, grp) 1
#endif

int IMP_Encoder_RegisterChn(int grp, int n)
{
	struct enc_channel *c;
	struct enc_group *g;
	int i = NR_IN_GROUP;

	if (grp < 0 || grp >= NR_GROUPS) {
		LOGE(TAG, "Invalid Encoder Group Num: %d\n", grp);
		return -1;
	}
	c = GET(n);
	if (!c)
		return -1;
	if (!may_register(c, grp)) {
		LOGE(TAG, "%s: Please check IVDC Encoder Channel and Encoder Group\n", __func__);
		chn_put(c);
		return -1;
	}
	pthread_mutex_lock(&chn_lock);
	g = &enc->group[grp];
	if (!c->registered)
		for (i = 0; i < NR_IN_GROUP && g->chn[i]; i++)
			;
	if (i < NR_IN_GROUP) {
		g->chn[i] = c;
		g->nr++;
		c->group = g;
		c->registered = 1;
	}
	pthread_mutex_unlock(&chn_lock);
	/* the original reported success, and the channel got no pictures or each of them twice */
	if (i == NR_IN_GROUP)
		LOGE(TAG, "Channel%d is registered already or Group-%d is full\n", n, grp);
	chn_put(c);
	return i < NR_IN_GROUP ? 0 : -1;
}

static void unregister(struct enc_channel *c)
{
	int i;

	pthread_mutex_lock(&chn_lock);
	if (c->registered) {
		for (i = 0; i < NR_IN_GROUP; i++)
			if (c->group->chn[i] == c)
				c->group->chn[i] = NULL;
		c->group->nr--;
		c->registered = 0;
	}
	pthread_mutex_unlock(&chn_lock);
}

int IMP_Encoder_UnRegisterChn(int n)
{
	struct enc_channel *c;
	int r = chn_find(n, &c, "Invalid Channel Num: %d\n", __func__, __LINE__);

	if (r > 0) {
		unregister(c);
		chn_put(c);
	}
	return r < 0 ? -1 : 0;
}

/* ---------------------------------------------------------------- before the channel */
int IMP_Encoder_SetMaxStreamCnt(int n, int count)
{
	struct enc_config *c = config(n, "Max StreamCnt must be set before channel created, encChn=%d\n", __func__, __LINE__);

	if (!c)
		return -1;
	c->max_streams = count;
	return 0;
}

int IMP_Encoder_GetMaxStreamCnt(int n, int *count)
{
	struct enc_config *c = config(n, NULL, __func__, __LINE__);

	NEED(count);
	if (!c)
		return -1;
	*count = c->max_streams;
	return 0;
}

int IMP_Encoder_SetFisheyeEnableStatus(int n, int enable)
{
	struct enc_config *c = config(n, "fisheye enabled status must be set before channel created, encChn=%d\n", __func__, __LINE__);

	if (!c)
		return -1;
	c->fisheye = !!enable;
	return 0;
}

int IMP_Encoder_GetFisheyeEnableStatus(int n, int *enable)
{
	struct enc_config *c = config(n, NULL, __func__, __LINE__);

	NEED(enable);
	if (!c)
		return -1;
	*enable = c->fisheye;
	return 0;
}

#ifdef CHIP_T23
/* Without effect, as in the original: allowed only before the channel is created, and that sets it to 1. */
int IMP_Encoder_SetRdBufShare(int n, int share)
{
	return config(n, "Max StreamCnt must be set before channel created, encChn=%d\n", __func__, __LINE__) ? 0 : -1;
}
#endif

/* ---------------------------------------------------------------- creating a channel */
/* how the encoder numbers the chips */
static int chip_class(const char *func)
{
#if defined CHIP_T30
	int cpu = get_cpu_id(), ok = cpu >= 6 && cpu <= 11, class = 3;
#elif defined T10_T20
	int cpu = get_cpu_id(), ok = cpu >= 0 && cpu <= 5, class = cpu <= 2 ? 1 : 2;
#elif defined CHIP_T21
	int cpu = get_cpu_id(), ok = cpu >= 11 && cpu <= 14, class = 4;
#else
	int cpu = get_cpu_id(), ok = cpu == 15, class = 5;
#endif

	if (ok)
		return class;
	LOG_AT(6, func, __LINE__, "soc type (%d) not support yet\n", cpu);
	return -1;
}

#ifndef CHIP_T23
enum { STREAM_HEAD = 0x1080, DEFAULT_STREAMS = 3 };
static void set_buffer_size(struct enc_channel *c)
{
	IMPEncoderAttr *a = &c->attr.encAttr;
#ifdef T10_T20
	int share = 1;
#else
	int share = JPEG(c) || (a->picWidth <= 800 && a->picHeight <= 600) ? 2 : 3;
#endif

	/* an own value is taken as it is */
	if (!a->bufSize)
		a->bufSize = a->picWidth * a->picHeight * 3 / 2 / share + STREAM_HEAD;
}
#else
enum { STREAM_HEAD = 0x2080, DEFAULT_STREAMS = 2 };
/* The channel's own value is not used: the reference shares the buffer, and the stream must fit into what is left. */
static void set_buffer_size(struct enc_channel *c)
{
	IMPEncoderAttr *a = &c->attr.encAttr;
	float ratio = JPEG(c) || (a->picWidth <= 1920 && a->picHeight <= 1088) ? 2.0f : 2.5f;

	a->bufSize = (uint32_t)((float)a->picWidth * (float)a->picHeight * 3.0f * 0.5f / ratio + 8192.0f + 128.0f);
}
#endif

static int make_slots(struct enc_channel *c)
{
	int i, nr = c->cfg.max_streams;
	uint32_t one = c->attr.encAttr.bufSize, size = nr * one;

	c->slots = calloc(nr, sizeof *c->slots);
	if (!c->slots) {
		LOGE(TAG, "malloc enc_chn->frame_streams enc_chn->index=%d, failed\n", c->index);
		return -1;
	}
	if (c->buffer && c->buffer_size < size) {
		LOGD(TAG, "channel-%d buffer=%d need=%d \n", c->index, c->buffer_size, size);
		free(c->buffer);
		c->buffer = NULL;
	}
	if (c->buffer) {
		LOGD(TAG, "channel-%d used previous stream buffer\n", c->index);
	} else {
		c->buffer = malloc(size);
		if (!c->buffer) {
			LOGE(TAG, "Channel buffer alloc failed(%s)\n", strerror(errno));
			return -1;
		}
		c->buffer_size = size;
		LOGD(TAG, "channel-%d bufSize(%d) x nr_stream_buffer(%d) = buffer malloc size=%d addr=%p\n", c->index, one, nr, size, c->buffer);
	}
	for (i = 0; i < nr; i++) {
		c->slots[i].buffer = (uintptr_t)c->buffer + i * one;
		enc_queue_put(&c->free, &c->slots[i]);
	}
	return 0;
}

static int fill_rc(struct h264e_param *p, const IMPEncoderAttrRcMode *a)
{
	const IMPEncoderAttrH264CBR *cbr = &a->attrH264Cbr;
	const IMPEncoderAttrH264VBR *vbr = &a->attrH264Vbr;

	p->rc_mode = a->rcMode;
	switch (a->rcMode) {
	case ENC_RC_MODE_FIXQP:
		p->qp = a->attrH264FixQp.qp;
		return 0;
	case ENC_RC_MODE_CBR:
		p->min_qp = cbr->minQp;
		p->max_qp = cbr->maxQp;
		p->bitrate = cbr->outBitRate;
		p->bias = cbr->iBiasLvl;
		p->frm_qp_step = cbr->frmQPStep;
		p->gop_qp_step = cbr->gopQPStep;
		p->adaptive = cbr->adaptiveMode;
		p->gop_relation = cbr->gopRelation;
		return 0;
	case ENC_RC_MODE_VBR:
	case ENC_RC_MODE_SMART:
		p->min_qp = vbr->minQp;
		p->max_qp = vbr->maxQp;
		p->static_time = vbr->staticTime;
		p->max_bitrate = vbr->maxBitRate;
		p->bias = vbr->iBiasLvl;
		p->change_pos = vbr->changePos;
		p->quality = vbr->qualityLvl;
		p->frm_qp_step = vbr->frmQPStep;
		p->gop_qp_step = vbr->gopQPStep;
		p->gop_relation = vbr->gopRelation;
		return 0;
	}
	LOGE(TAG, "H264 RC Mode %d not support yet\n", a->rcMode);
	return -1;
}

static int clip(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

/* What H.264 and H.265 have in common; the attributes get what is used in fact. */
static uint32_t choose_max_hskip(IMPEncoderAttrInitHSkip *skip, uint32_t max)
{
	if (skip->hSkipAttr.skipType >= IMP_Encoder_STYPE_N4X || skip->maxHSkipType >= IMP_Encoder_STYPE_N4X)
		max = skip->maxHSkipType = IMP_Encoder_STYPE_H1M_TRUE;
#ifndef CHIP_T23
	else
		max = skip->maxHSkipType = IMP_Encoder_STYPE_N2X;
#endif
	return max;
}

static void adjust_rate(IMPEncoderRcAttr *rc)
{
	IMPEncoderFrmRate *fps = &rc->outFrmRate;
	uint32_t unit;

	c_reduce_fraction(&fps->frmRateNum, &fps->frmRateDen);
	if (!fps->frmRateNum || !fps->frmRateDen)
		*fps = (IMPEncoderFrmRate) { 25, 1 };
	/* a GOP takes full seconds */
#ifdef T10_T20
	unit = fps->frmRateNum * fps->frmRateDen;
	if (rc->maxGop % unit)
		rc->maxGop = (rc->maxGop / unit + 1) * unit;
#else
	unit = fps->frmRateNum;
	if (rc->maxGop * fps->frmRateDen % unit)
		rc->maxGop = (rc->maxGop / unit + 1) * unit;
#endif
}

static int make_user_data(struct enc_channel *c)
{
	IMPEncoderUserDataCfg *u = &c->attr.encAttr.userData;

	if (!u->maxUserDataCnt)
		return 0;
	u->maxUserDataCnt = clip(u->maxUserDataCnt, 1, 2);
	u->maxUserDataSize = clip(u->maxUserDataSize, 16, 0x414);
	c->user_data = imp_video_container_init(u->maxUserDataCnt, u->maxUserDataSize + 20);
	return c->user_data ? 0 : -1;
}

static int start_stream_thread(struct enc_channel *c)
{
	c->set_rate = c->attr.rcAttr.outFrmRate;
	c->set_gop = c->attr.rcAttr.maxGop;
	if (!pthread_create(&c->stream_thread, NULL, enc_stream_thread, c))
		return 0;
	LOGE(TAG, "pthread_create update_frmstrm failed\n");
	return -1;
}

static int open_h264(struct enc_channel *c)
{
	IMPEncoderAttr *a = &c->attr.encAttr;
	IMPEncoderRcAttr *rc = &c->attr.rcAttr;
	struct h264e_param p;

	h264e_param_default(&p);
	p.chip = chip_class("channel_i264e_encoder_init");
	if (p.chip < 0)
		return -1;
#ifdef CHIP_T23
	p.chn = c->index;
	p.shared_ref = 1;
#endif
	p.r008 = 0;
	p.r00c = 1;
	p.r014 = 1;
	p.r018 = 0;
	p.r020 = p.chip == 2;
	p.r024 = -1;
	p.threads = 1;
	p.width = a->picWidth;
	p.height = a->picHeight;
	p.csp = H264E_CSP_NV12;
	p.profile = a->profile == 0 ? 0x42 : a->profile == 1 ? 0x4d : a->profile == 2 ? 100 : PROFILE_OTHER;
	memcpy(&p.hskip, &rc->attrHSkip.hSkipAttr, sizeof p.hskip);
	c->max_hskip = p.max_hskip = choose_max_hskip(&rc->attrHSkip, p.max_hskip);
	if (!rc->attrDenoise.enable)
		rc->attrDenoise.dnType = 0;
	p.denoise = rc->attrDenoise.enable;
	p.dn_type = rc->attrDenoise.dnType;
	p.dn_i_qp = rc->attrDenoise.dnIQp;
	p.dn_p_qp = rc->attrDenoise.dnPQp;
	p.malloc = video_vbm_malloc;
	p.free = video_vbm_free;
	p.virt_to_phys = video_vbm_virt_to_phys;
	p.phys_to_virt = video_vbm_phys_to_virt;
	p.pad = 0;
	p.pad_vaddr = p.pad_paddr = 0;
	p.fisheye = c->cfg.fisheye;
	if (fill_rc(&p, &rc->attrRcMode) < 0)
		return -1;

	adjust_rate(rc);
	p.fps_num = rc->outFrmRate.frmRateNum;
	p.fps_den = rc->outFrmRate.frmRateDen;
	p.gop = rc->maxGop;
#ifndef T10_T20
	p.max_i_bits = (a->bufSize - STREAM_HEAD) * 8;
#endif
	if (make_user_data(c) < 0)
		return -1;
	c->h264 = h264e_init(&p);
	if (!c->h264) {
		LOGE(TAG, "Encoder open error\n");
		return -1;
	}
	c->pic.csp = p.csp;
	c->pic.planes = 2;
	c->pic.stride[0] = c->pic.stride[1] = ALIGN16(p.width);
	c->pic.height[0] = ALIGN16(p.height);
	c->pic.height[1] = c->pic.height[0] / 2;
#ifdef T10_T20
	c->last_qp = p.qp;
	ncu_open(c);
#endif
	if (start_stream_thread(c) < 0) {
		h264e_deinit(c->h264);
		c->h264 = NULL;
		return -1;
	}
	return 0;
}

#ifdef CHIP_T30
static int fill_rc_h265(struct h265e_param *p, const IMPEncoderAttrRcMode *a)
{
	const IMPEncoderAttrH265CBR *cbr = &a->attrH265Cbr;
	const IMPEncoderAttrH265VBR *vbr = &a->attrH265Vbr;

	p->rc_mode = a->rcMode;
	switch (a->rcMode) {
	case ENC_RC_MODE_FIXQP:
		p->qp = a->attrH265FixQp.qp;
		return 0;
	case ENC_RC_MODE_CBR:
		p->max_qp = cbr->maxQp;
		p->min_qp = cbr->minQp;
		p->static_time = cbr->staticTime;
		p->bitrate = cbr->outBitRate;
		p->bias = cbr->iBiasLvl;
		p->frm_qp_step = cbr->frmQPStep;
		p->gop_qp_step = cbr->gopQPStep;
		p->fluc_level = cbr->flucLvl;
		return 0;
	case ENC_RC_MODE_VBR:
	case ENC_RC_MODE_SMART:
		p->max_qp = vbr->maxQp;
		p->min_qp = vbr->minQp;
		p->static_time = vbr->staticTime;
		p->bitrate = vbr->maxBitRate;
		p->bias = vbr->iBiasLvl;
		p->change_pos = vbr->changePos;
		p->quality = vbr->qualityLvl;
		p->frm_qp_step = vbr->frmQPStep;
		p->gop_qp_step = vbr->gopQPStep;
		p->fluc_level = vbr->flucLvl;
		return 0;
	}
	LOGE(TAG, "H265 RC Mode %d not support yet\n", a->rcMode);
	return -1;
}

static int open_h265(struct enc_channel *c)
{
	IMPEncoderAttr *a = &c->attr.encAttr;
	IMPEncoderRcAttr *rc = &c->attr.rcAttr;
	struct h265e_param p;

	h265e_param_default(&p);
	p.chip = chip_class("channel_i265e_encoder_init");
	if (p.chip < 0)
		return -1;
	p.r004 = 1;
	p.fisheye = !!c->cfg.fisheye;
	p.r008 = 1;
	p.r00c = 1;
	p.csp = H264E_CSP_NV12;
	p.width = p.coded_width = a->picWidth;
	p.height = p.coded_height = a->picHeight;
	p.malloc = video_vbm_malloc;
	p.free = video_vbm_free;
	p.virt_to_phys = video_vbm_virt_to_phys;
	p.phys_to_virt = video_vbm_phys_to_virt;
	if (fill_rc_h265(&p, &rc->attrRcMode) < 0)
		return -1;
	adjust_rate(rc);
	p.fps_num = rc->outFrmRate.frmRateNum;
	p.fps_den = rc->outFrmRate.frmRateDen;
	p.gop = rc->maxGop;
	memcpy(&p.hskip, &rc->attrHSkip.hSkipAttr, sizeof p.hskip);
	p.max_hskip = choose_max_hskip(&rc->attrHSkip, 0);
	/* h265e has only these two and ends the program with an assertion for another one */
	c->max_hskip = IMP_Encoder_STYPE_N2X;
	if (rc->attrHSkip.hSkipAttr.skipType > c->max_hskip) {
		LOGE(TAG, "%s:unsupport the set skipType=%d for over %d to channel %d\n", "channel_i265e_encoder_init", rc->attrHSkip.hSkipAttr.skipType, c->max_hskip, c->index);
		return -1;
	}
	p.max_i_bits = (a->bufSize - STREAM_HEAD) * 8;
	if (make_user_data(c) < 0)
		return -1;
	c->h265 = h265e_init(&p);
	if (!c->h265) {
		LOGE(TAG, "Encoder open error\n");
		return -1;
	}
	c->pic265.csp = p.csp;
	c->pic265.planes = 2;
	c->pic265.stride[0] = c->pic265.stride[1] = ALIGN16(p.width);
	c->pic265.height[0] = ALIGN16(p.height);
	c->pic265.height[1] = c->pic265.height[0] / 2;
	if (start_stream_thread(c) < 0) {
		h265e_deinit(c->h265);
		c->h265 = NULL;
		return -1;
	}
	return 0;
}
#endif

static int open_jpeg(struct enc_channel *c)
{
	const IMPEncoderAttr *a = &c->attr.encAttr;
	struct ijpege_param p;

	ijpege_param_default(&p);
	p.chip = chip_class("channel_jpege_encoder_init");
	if (p.chip < 0)
		return -1;
	p.width = a->picWidth;
#ifdef CHIP_T23
	p.chn = c->index;
	if (c->attr.bEnableIvdc && c->direct_mode)
		p.width = ALIGN16(p.width);
#endif
	p.r08 = 0;
	p.r0c = 1;
#ifdef CHIP_T23
	p.r14 = 1;
#endif
	p.height = a->picHeight;
	p.csp = H264E_CSP_NV12;
	p.malloc = video_vbm_malloc;
	p.free = video_vbm_free;
	p.virt_to_phys = video_vbm_virt_to_phys;
	p.phys_to_virt = video_vbm_phys_to_virt;
	c->jpeg = ijpege_init(&p);
	if (!c->jpeg) {
		LOGE(TAG, "JPEG Encoder open failed\n");
		return -1;
	}
	c->jpic.quality = a->profile;
	c->jpic.csp = p.csp;
	c->jpic.planes = 2;
	c->jpic.stride[0] = c->jpic.stride[1] = ALIGN16(p.width);
	c->jpic.height[0] = ALIGN16(p.height);
	c->jpic.height[1] = c->jpic.height[0] / 2;
	return 0;
}

#ifdef CHIP_T23
/* Does the ISP hand its lines to the encoder without memory between? */
static int ask_direct_mode(struct enc_channel *c)
{
	const char *what = NULL;
	int fd = open("/dev/misc-ivdc", O_RDONLY), mode = 0, line = __LINE__;
	uint32_t lines = 0;

	if (fd < 0) {
		LOGE(TAG, "open misc-ivdc failed\n");
		return -1;
	}
	if (ioctl(fd, 0xc004543f, &mode) < 0)
		what = "%s(%d): TISP_VIDIOC_GET_DIRECT failed\n";
	else if (ioctl(fd, 0xc0045442, &lines) < 0)
		what = "%s(%d): TISP_VIDIOC_MEM_LINE failed\n";
	close(fd);	/* the original kept it, and closed descriptor 0 at the end if the mode was 0 */
	if (what) {
		LOGE(TAG, what, __func__, line);
		return -1;
	}
	c->direct_mode = mode;
	c->direct_lines = lines;
	return 0;
}
#endif

/* takes down what IMP_Encoder_CreateChn() has built, as far as it came */
static void chn_close(struct enc_channel *c)
{
	if (c->h264) {
		pthread_cancel(c->stream_thread);
		pthread_join(c->stream_thread, NULL);
		h264e_deinit(c->h264);
		c->h264 = NULL;
	}
#ifdef CHIP_T30
	if (c->h265) {
		pthread_cancel(c->stream_thread);
		pthread_join(c->stream_thread, NULL);
		h265e_deinit(c->h265);
		c->h265 = NULL;
	}
#endif
	if (c->jpeg)
		ijpege_deinit(c->jpeg);
	c->jpeg = NULL;
	imp_video_container_deinit(c->user_data);
	c->user_data = NULL;
	free(c->slots);
	c->slots = NULL;
	free(c->resize_frame);
	c->resize_frame = NULL;
	free(c->resize_tmp);
	c->resize_tmp = NULL;
	if (c->resize_buf)
#ifndef CHIP_T23
		video_vbm_free(c->resize_buf);
#else
		video_vbm_free(c->index, c->resize_buf);
	if (c->direct_mode == 2 && !c->index)
		enc_two_sensors = 0;
#endif
	c->resize_buf = 0;
#ifdef T10_T20
	ncu_close(c);
#endif
	if (c->eventfd >= 0)
		close(c->eventfd);
	c->eventfd = -1;
	pthread_mutex_destroy(&c->lock);
	pthread_cond_destroy(&c->coded);
	pthread_mutex_destroy(&c->stream_lock);
	pthread_cond_destroy(&c->stream_cond);
	sem_destroy(&c->poll);
	pthread_mutex_destroy(&c->stop_lock);
	pthread_mutex_destroy(&c->feed_lock);
	/* the stream buffers stay for the next channel with this number */
}

static void set_state(struct enc_channel *c, int state)
{
	pthread_mutex_lock(&chn_lock);
	c->state = state;
	pthread_mutex_unlock(&chn_lock);
}

#if defined CHIP_T21 || defined CHIP_T23
/* for IMP_ISP_AddSensor() */
void _get_encoder_max_resolution(uint32_t *width, uint32_t *height)
{
	pthread_mutex_lock(&chn_lock);
	*width = max_width;
	*height = max_height;
	pthread_mutex_unlock(&chn_lock);
}
#endif

int IMP_Encoder_CreateChn(int n, const IMPEncoderCHNAttr *attr)
{
	pthread_condattr_t monotonic;
	struct enc_channel *c;
	int taken;

	if (n < 0 || n >= NR_ENC_CHN) {
		LOGE(TAG, "Invalid Channel Num: %d\n", n);
		return -1;
	}
	if (!attr) {
		LOGE(TAG, "Channel Attr is NULL\n");
		return -1;
	}
	c = &chn[n];
	pthread_mutex_lock(&chn_lock);
	taken = c->state != CHN_FREE;
	if (!taken)
		c->state = CHN_BUSY;
	pthread_mutex_unlock(&chn_lock);
	if (taken) {
		LOGE(TAG, "This channel has already been created\n");
		return -1;
	}
#ifdef CHIP_T21
	unsigned w = 0, h = 0;

	if (get_cpu_id() == 11 && (get_sensor_resolution(&w, &h), w > 1280 || h > 960) &&
	    (attr->encAttr.picWidth > 1280 || attr->encAttr.picHeight > 960)) {
		LOGE(TAG, "Error: width/height is too large!!!! frame->width = %d, frame->height = %d\n", attr->encAttr.picWidth, attr->encAttr.picHeight);
		set_state(c, CHN_FREE);
		return -1;
	}
#endif
#if defined CHIP_T21 || defined CHIP_T23
	pthread_mutex_lock(&chn_lock);
	if (max_width < attr->encAttr.picWidth)
		max_width = attr->encAttr.picWidth;
	if (max_height < attr->encAttr.picHeight)
		max_height = attr->encAttr.picHeight;
	pthread_mutex_unlock(&chn_lock);
#endif
	memset(&c->group, 0, sizeof *c - offsetof(struct enc_channel, group));
	c->index = n;
	c->eventfd = -1;
	c->attr = *attr;
	c->request_idr = 1;
	c->stat.work_done = 1;
	pthread_mutex_init(&c->lock, NULL);
	pthread_condattr_init(&monotonic);
	pthread_condattr_setclock(&monotonic, CLOCK_MONOTONIC);
	pthread_cond_init(&c->coded, &monotonic);
	pthread_mutex_init(&c->stream_lock, NULL);
	pthread_cond_init(&c->stream_cond, NULL);
	sem_init(&c->poll, 0, 0);
	pthread_mutex_init(&c->stop_lock, NULL);
	pthread_mutex_init(&c->feed_lock, NULL);

	if (attr->encAttr.enType != PT_H264 && !JPEG(c) && !H265(c)) {
		LOG_AT(6, "channel_encoder_init", __LINE__, "Channel init: Unknow payload type %d\n", attr->encAttr.enType);
		goto fail;
	}
#ifdef CHIP_T23
	if (attr->bEnableIvdc) {
		if (ask_direct_mode(c) < 0)
			goto fail;
		if (c->direct_mode == 2 && !n)
			enc_two_sensors = 1;
	}
#endif
	if (c->cfg.max_streams < 1)
		c->cfg.max_streams = JPEG(c) ? 1 : DEFAULT_STREAMS;
	set_buffer_size(c);
	if (make_slots(c) < 0) {
		LOGE(TAG, "Channel%d stream buffer init failed\n", n);
		goto fail;
	}
	/* the stream thread is started last and needs this */
	if (HAS_FD)
		c->eventfd = eventfd(0, EFD_CLOEXEC | EFD_SEMAPHORE);
	if (HAS_FD && c->eventfd < 0) {
		LOGE(TAG, "Channel%d create device file handler failed\n", n);
		goto fail;	/* the original returned 0 */
	}
	if ((JPEG(c) ? open_jpeg(c) : H265(c) ? open_h265(c) : open_h264(c)) < 0) {
		LOGE(TAG, "Channel%d encoder init failed\n", n);
		goto fail;
	}
	set_state(c, CHN_LIVE);
	return 0;
fail:
	chn_close(c);
	c->cfg = (struct enc_config) { 0 };
	set_state(c, CHN_FREE);
	return -1;
}

int IMP_Encoder_DestroyChn(int n)
{
	struct enc_channel *c;
	int again, r = chn_find(n, &c, "Invalid Channel Num: %d\n", __func__, __LINE__);

	if (r <= 0)
		return r;
	if (c->receiving)
		enc_stop(c);
	unregister(c);

	pthread_mutex_lock(&chn_lock);
	again = c->state != CHN_LIVE;	/* another thread is faster */
	c->state = CHN_CLOSING;
	c->users--;
	while (!again && c->users) {
		/* wake the clients in GetStream and PollingStream */
		pthread_mutex_unlock(&chn_lock);
		sem_post(&c->poll);
		pthread_mutex_lock(&c->stream_lock);
		pthread_cond_broadcast(&c->stream_cond);
		pthread_mutex_unlock(&c->stream_lock);
		usleep(1000);
		pthread_mutex_lock(&chn_lock);
	}
	pthread_mutex_unlock(&chn_lock);
	if (again)
		return -1;
	enc_end_repeat(c);
	chn_close(c);
	pthread_mutex_lock(&chn_lock);
	c->cfg = (struct enc_config) { 0 };
	c->state = CHN_FREE;
	pthread_mutex_unlock(&chn_lock);
	return 0;
}

/* ---------------------------------------------------------------- running */
int IMP_Encoder_StartRecvPic(int n)
{
	struct enc_channel *c = GET(n);

	if (!c)
		return -1;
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
		return -1;
	pthread_cleanup_push(put, c);
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &n);
	r = enc_stop(c);
	pthread_setcancelstate(n, NULL);
	pthread_cleanup_pop(1);
	return r;
}

int IMP_Encoder_Query(int n, IMPEncoderCHNStat *stat)
{
	struct enc_channel *c;
	int r;

	NEED(stat);
	r = chn_find(n, &c, "Invalid Channel Num: %d\n", __func__, __LINE__);
	if (r < 0)
		return -1;
	memset(stat, 0, sizeof *stat);
	if (!r)
		return 0;
	pthread_mutex_lock(&c->lock);
	c->stat.registered = c->registered;
	*stat = c->stat;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

#ifdef T10_T20
#define DONT_WAIT(block) !(block)
#else
#define DONT_WAIT(block) 0	/* waits with block == 0 too, as the original */
#endif
int IMP_Encoder_GetStream(int n, IMPEncoderStream *stream, bool block)
{
	struct enc_channel *c;
	int r;

	NEED(stream);
	c = GET(n);
	if (!c)
		return -1;
	pthread_cleanup_push(put, c);
	r = enc_get_stream(c, stream, DONT_WAIT(block));
	pthread_cleanup_pop(1);
	return r;
}

int IMP_Encoder_ReleaseStream(int n, IMPEncoderStream *stream)
{
	struct enc_channel *c;
	int r;

	NEED(stream);
	c = GET(n);
	if (!c)
		return -1;
	r = enc_release_stream(c, stream->pack);
	if (r < 0)
		LOGE(TAG, "encstrm_to_frmstrm failed\n");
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
		return -1;
	pthread_cleanup_push(put, c);
	if (c->registered && (POLL_STOPPED || c->receiving))
		r = poll_stream(c, ms);
	pthread_cleanup_pop(1);
	return r;
}

#if HAS_FD
int IMP_Encoder_GetFd(int n)
{
	struct enc_channel *c = GET(n);
	int fd;

	if (!c)
		return -1;
	fd = c->eventfd;
	chn_put(c);
	return fd;
}
#endif

int IMP_Encoder_RequestIDR(int n)
{
	struct enc_channel *c = GET(n);

	if (!c)
		return -1;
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
		return -1;
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &state);
	pthread_mutex_lock(&c->lock);
	c->request_idr = 1;
#ifdef T10_T20
	left = c->stat.leftPics;	/* so streams may stay */
#else
	left = c->stat.leftStreamFrames;
#endif
	pthread_mutex_unlock(&c->lock);
	while (left-- > 0) {
		IMPEncoderStream st;

		if (poll_stream(c, 1000) == 0 && enc_get_stream(c, &st, 1) == 0)
			enc_release_stream(c, st.pack);
	}
	pthread_setcancelstate(state, NULL);
	chn_put(c);
	return 0;
}
