/*
 * IMP_Encoder_*: settings of a running channel.  Most go to the H.264 encoder at once; frame rate and GOP wait for the
 * next picture.  A channel that does not exist, is a JPEG one or has no such setting accepts them and does nothing; on
 * T10 and T20 that is an error.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>
#include "enc_chn.h"

#ifndef CHIP_T23
enum { STREAM_HEAD = 0x1080 };
#else
enum { STREAM_HEAD = 0x2080 };
#endif

#define WRONG "Invalid Channel Num:%d\n"
#define WRONG_ "%s:Invalid Channel Num:%d\n"
#define FIND(n, c, text) chn_find(n, &c, text, __func__, __LINE__)

/* the answer of a channel that has no such setting */
static int no_use(const char *func, int line)
{
#ifdef T10_T20
	/* the original did not ask everywhere, and went through a NULL pointer */
	LOG_AT(6, func, line, "%s:It is meaningless for JPEG Encoder\n", func);
	return -1;
#endif
	return 0;
}
#define NO_USE no_use(__func__, __LINE__)

/* return from the caller unless there is a channel for H.264 or H.265, or one for H.264 */
#define ONLY(n, c, text, wrong_kind) do { \
	int found_ = FIND(n, c, text); \
	if (found_ < 0) \
		return -1; \
	if (!found_ || (wrong_kind)) { \
		if (found_) \
			chn_put(c); \
		return NO_USE; \
	} \
} while (0)
#define VIDEO(n, c, text) ONLY(n, c, text, JPEG(c))
#define H264(n, c, text) ONLY(n, c, text, JPEG(c) || H265(c))

/* gives the channel back and tells about an error */
static int done(struct enc_channel *c, int r, const char *func, int line, const char *text)
{
	char text265[96];

	if (r && H265(c) && !strncmp(text, "i264e", 5)) {
		snprintf(text265, sizeof text265, "i265e%s", text + 5);
		text = text265;
	}
	if (r)
		LOG_AT(6, func, line, text, c->index);
	chn_put(c);
	return r ? -1 : 0;
}
#define DONE(c, r, text) done(c, r, __func__, __LINE__, text)

/* h265e has fewer settings */
static int has(const struct enc_channel *c, int what)
{
	return !JPEG(c) && !(H265(c) && (what == H264E_RC_TRIGGER || what == H264E_MBRC));
}

static int leave(struct enc_channel *c, const char *func, int line)
{
	chn_put(c);
	return no_use(func, line);
}

static int set(int n, int what, const void *value, const char *wrong, const char *func, int line, const char *text)
{
	struct enc_channel *c;
	int r = chn_find(n, &c, wrong, func, line);

	if (r <= 0)
		return r ? r : no_use(func, line);
	if (!has(c, what))
		return leave(c, func, line);
	return done(c, VIDEO_SET(c, what, value), func, line, text);
}
#define SET(n, what, value, wrong, text) set(n, what, value, wrong, __func__, __LINE__, text)

/* value keeps what it has if there is nothing to read */
static int get(int n, int what, void *value, const char *wrong, const char *func, int line, const char *text)
{
	struct enc_channel *c;
	int r = chn_find(n, &c, wrong, func, line);

	if (r <= 0)
		return r ? r : no_use(func, line);
	if (!has(c, what))
		return leave(c, func, line);
	return done(c, VIDEO_GET(c, what, value), func, line, text);
}
#define RETRIEVE(n, what, value, wrong, text) get(n, what, value, wrong, __func__, __LINE__, text)

/* ---------------------------------------------------------------- what the channel is */
int IMP_Encoder_GetChnAttr(int n, IMPEncoderCHNAttr *attr)
{
	struct enc_channel *c = GET(n);

	if (!c)
		return -1;
	if (attr) {
		pthread_mutex_lock(&c->lock);
		*attr = c->attr;
		pthread_mutex_unlock(&c->lock);
	} else {
		LOGE(TAG, "attr is NULL\n");
	}
	chn_put(c);
	return attr ? 0 : -1;
}

#ifndef T10_T20
int IMP_Encoder_GetChnEncType(int n, IMPPayloadType *type)
{
	struct enc_channel *c;
	int r;

	NEED(type);
	r = FIND(n, c, WRONG);
	if (r < 0)
		return -1;
	*type = r ? c->attr.encAttr.enType : PT_JPEG;
	if (r)
		chn_put(c);
	return 0;
}
#endif

/* ---------------------------------------------------------------- rate control */
#define NO_RC_MODE "rcMode error only support fixqp and cbr, vbr and smart encchn:%d\n"
#define NO_RC_MODE_ "rcMode  only support fixqp,cbr,vbr,smart, encchn:%d\n"

#ifdef CHIP_T30
static int set_rc_h265(struct enc_channel *c, const IMPEncoderAttrRcMode *a)
{
	const IMPEncoderAttrH265CBR *cbr = &a->attrH265Cbr;
	const IMPEncoderAttrH265VBR *vbr = &a->attrH265Vbr;
	struct h265e_rc rc = { a->rcMode };
	int r;

	switch (a->rcMode) {
	case ENC_RC_MODE_FIXQP:
		rc.qp = a->attrH265FixQp.qp;
		break;
	case ENC_RC_MODE_CBR:
		rc = (struct h265e_rc) { a->rcMode, 0, cbr->maxQp, cbr->minQp, cbr->staticTime, cbr->outBitRate, cbr->iBiasLvl, 0, 0,
			cbr->frmQPStep, cbr->gopQPStep, cbr->flucLvl };
		break;
	case ENC_RC_MODE_VBR:
	case ENC_RC_MODE_SMART:
		rc = (struct h265e_rc) { a->rcMode, 0, vbr->maxQp, vbr->minQp, vbr->staticTime, vbr->maxBitRate, vbr->iBiasLvl,
			vbr->changePos, vbr->qualityLvl, vbr->frmQPStep, vbr->gopQPStep, vbr->flucLvl };
		break;
	default:
		return DONE(c, -1, NO_RC_MODE);
	}
	r = h265e_set_param(c->h265, H264E_RC, &rc);
	if (!r) {
		pthread_mutex_lock(&c->lock);
		c->attr.rcAttr.attrRcMode = *a;
		pthread_mutex_unlock(&c->lock);
	}
	return DONE(c, r, "i264e set rc param failed, encchn:%d\n");
}

static int get_rc_h265(struct enc_channel *c, IMPEncoderAttrRcMode *a)
{
	struct h265e_rc rc = { 0 };
	int r = h265e_get_param(c->h265, H264E_RC, &rc);

	if (r)
		return DONE(c, r, "i264e set rc param failed, encchn:%d\n");
	a->rcMode = rc.mode;
	switch (rc.mode) {
	case ENC_RC_MODE_FIXQP:
		a->attrH265FixQp.qp = rc.qp;
		break;
	case ENC_RC_MODE_CBR:
		a->attrH265Cbr = (IMPEncoderAttrH265CBR) { rc.max_qp, rc.min_qp, rc.static_time, rc.bitrate, rc.bias, rc.frm_qp_step, rc.gop_qp_step, rc.fluc_level };
		break;
	case ENC_RC_MODE_VBR:
	case ENC_RC_MODE_SMART:
		a->attrH265Vbr = (IMPEncoderAttrH265VBR) { rc.max_qp, rc.min_qp, rc.static_time, rc.bitrate, rc.bias, rc.change_pos, rc.quality,
			rc.frm_qp_step, rc.gop_qp_step, rc.fluc_level };
		break;
	default:
		r = -1;
	}
	return DONE(c, r, NO_RC_MODE_);
}
#else
#define set_rc_h265(c, a) 0
#define get_rc_h265(c, a) 0
#endif

int IMP_Encoder_SetChnAttrRcMode(int n, const IMPEncoderAttrRcMode *a)
{
	const IMPEncoderAttrH264CBR *cbr;
	const IMPEncoderAttrH264VBR *vbr;
	struct h264e_rc rc = { 0 };
	struct enc_channel *c;
	int r;

	NEED(a);
	VIDEO(n, c, "Invalid Channel Num: %d\n");
	if (H265(c))
		return set_rc_h265(c, a);
	cbr = &a->attrH264Cbr;
	vbr = &a->attrH264Vbr;
	rc.mode = a->rcMode;
	switch (a->rcMode) {
	case ENC_RC_MODE_FIXQP:
		rc.qp = a->attrH264FixQp.qp;
		break;
	case ENC_RC_MODE_CBR:
		rc.max_qp = cbr->maxQp;
		rc.min_qp = cbr->minQp;
		rc.bitrate = cbr->outBitRate;
		rc.bias = cbr->iBiasLvl;
		rc.frm_qp_step = cbr->frmQPStep;
		rc.gop_qp_step = cbr->gopQPStep;
		rc.adaptive = cbr->adaptiveMode;
		rc.gop_relation = cbr->gopRelation;
		break;
	case ENC_RC_MODE_VBR:
	case ENC_RC_MODE_SMART:
		rc.max_qp = vbr->maxQp;
		rc.min_qp = vbr->minQp;
		rc.static_time = vbr->staticTime;
		rc.max_bitrate = vbr->maxBitRate;
		rc.bias = vbr->iBiasLvl;
		rc.change_pos = vbr->changePos;
		rc.quality = vbr->qualityLvl;
		rc.frm_qp_step = vbr->frmQPStep;
		rc.gop_qp_step = vbr->gopQPStep;
		rc.gop_relation = vbr->gopRelation;
		break;
	default:
		return DONE(c, -1, NO_RC_MODE);
	}
	r = h264e_set_param(c->h264, H264E_RC, &rc);
	if (!r) {
		pthread_mutex_lock(&c->lock);
		c->attr.rcAttr.attrRcMode = *a;
		pthread_mutex_unlock(&c->lock);
	}
	return DONE(c, r, "i264e set rc param failed, encchn:%d\n");
}

int IMP_Encoder_GetChnAttrRcMode(int n, IMPEncoderAttrRcMode *a)
{
	IMPEncoderAttrH264CBR *cbr;
	IMPEncoderAttrH264VBR *vbr;
	struct h264e_rc rc = { 0 };
	struct enc_channel *c;
	int r;

	NEED(a);
	VIDEO(n, c, WRONG);
	if (H265(c))
		return get_rc_h265(c, a);
	cbr = &a->attrH264Cbr;
	vbr = &a->attrH264Vbr;
	r = h264e_get_param(c->h264, H264E_RC, &rc);
	if (r)
		return DONE(c, r, "i264e set rc param failed, encchn:%d\n");
	a->rcMode = rc.mode;
	switch (rc.mode) {
	case ENC_RC_MODE_FIXQP:
		a->attrH264FixQp.qp = rc.qp;
		break;
	case ENC_RC_MODE_CBR:
		cbr->maxQp = rc.max_qp;
		cbr->minQp = rc.min_qp;
		cbr->outBitRate = rc.bitrate;
		cbr->iBiasLvl = rc.bias;
		cbr->frmQPStep = rc.frm_qp_step;
		cbr->gopQPStep = rc.gop_qp_step;
		cbr->adaptiveMode = rc.adaptive;
		cbr->gopRelation = rc.gop_relation;
		break;
	case ENC_RC_MODE_VBR:
	case ENC_RC_MODE_SMART:
		vbr->maxQp = rc.max_qp;
		vbr->minQp = rc.min_qp;
		vbr->staticTime = rc.static_time;
		vbr->maxBitRate = rc.max_bitrate;
		vbr->iBiasLvl = rc.bias;
		vbr->changePos = rc.change_pos;
		vbr->qualityLvl = rc.quality;
		vbr->frmQPStep = rc.frm_qp_step;
		vbr->gopQPStep = rc.gop_qp_step;
		vbr->gopRelation = rc.gop_relation;
		break;
	default:
		r = -1;
	}
	return DONE(c, r, NO_RC_MODE_);
}

int IMP_Encoder_SetChnRcTrigLevel(int n, int a, int b)
{
	int v[2] = { a, b };

	return SET(n, H264E_RC_TRIGGER, v, WRONG, "i264e set rc trigger param failed, encchn:%d\n");
}

int IMP_Encoder_SetMbRC(int n, int enable)
{
	int v = !!enable;

	return SET(n, H264E_MBRC, &v, WRONG_, v ? "i264e open mb ratecontrol failed, encchn:%d\n" : "i264e close mb ratecontrol failed, encchn:%d\n");
}

int IMP_Encoder_GetMbRC(int n, int *enable)
{
	struct enc_channel *c;
	int v = 0, r;

	NEED(enable);
	r = FIND(n, c, WRONG_);
	if (r < 0)
		return -1;
	if (!r || JPEG(c)) {
		LOGE(TAG, "%s:unsupport to set mb ratecontrol channel:%d\n", __func__, n);
		if (r)
			chn_put(c);
		return -1;
	}
	r = H265(c) ? 0 : h264e_get_param(c->h264, H264E_MBRC, &v);
	if (!r)
		*enable = !!v;
	return DONE(c, r, "i264e get mb ratecontrol param failed, encchn:%d\n");
}

int IMP_Encoder_SetSuperFrameCfg(int n, const IMPEncoderSuperFrmCfg *a)
{
	struct h264e_super s;
	struct enc_channel *c;
	uint32_t limit = -1;

	NEED(a);
	VIDEO(n, c, WRONG);
#ifndef T10_T20
	limit = (c->attr.encAttr.bufSize - STREAM_HEAD) * 8;
#endif
	s = (struct h264e_super) { a->superFrmMode, a->superIFrmBitsThr < limit ? a->superIFrmBitsThr : limit,
		a->superPFrmBitsThr, a->superBFrmBitsThr, a->rcPriority };
	return DONE(c, VIDEO_SET(c, H264E_SUPER_FRAME, &s), "i264e set super frame param failed, encchn:%d\n");
}

int IMP_Encoder_GetSuperFrameCfg(int n, IMPEncoderSuperFrmCfg *a)
{
	NEED(a);
	return RETRIEVE(n, H264E_SUPER_FRAME, a, WRONG, "i264e get super frame param failed, encchn:%d\n");
}
_Static_assert(sizeof(IMPEncoderSuperFrmCfg) == sizeof(struct h264e_super), "the same words");

#ifndef T10_T20
int IMP_Encoder_SetQpgMode(int n, const IMPEncoderQpgMode *mode)
{
	NEED(mode);
	return SET(n, H264E_QPG, mode, WRONG, "i264e set qpgmode  param failed, encchn:%d\n");
}

int IMP_Encoder_GetQpgMode(int n, IMPEncoderQpgMode *mode)
{
	NEED(mode);
	return RETRIEVE(n, H264E_QPG, mode, WRONG, "i264e get qpgmode param failed, encchn:%d\n");
}
#endif

#ifdef CHIP_T30
int IMP_Encoder_SetRencFirstFrameMult(int n, int mult) { return SET(n, H264E_RENC_MULT, &mult, WRONG, "i264e set renc multiplier param failed, encchn:%d\n"); }

int IMP_Encoder_GetRencFirstFrameMult(int n, int *mult)
{
	NEED(mult);
	return RETRIEVE(n, H264E_RENC_MULT, mult, WRONG, "i264e get renc multiplier param failed, encchn:%d\n");
}
#endif

/* ---------------------------------------------------------------- frame rate and GOP */
int IMP_Encoder_SetChnFrmRate(int n, const IMPEncoderFrmRate *fps)
{
	IMPEncoderFrmRate f;
	struct enc_channel *c;
	int r;

	NEED(fps);
	r = FIND(n, c, WRONG);
	if (r < 0)
		return -1;
	f = *fps;
	if (!f.frmRateNum || !f.frmRateDen) {
		LOGE(TAG, "Invalid Param fps: pstFps->frmRateNum=%u, pstFps->frmRateDen=%u\n", f.frmRateNum, f.frmRateDen);
		if (r)
			chn_put(c);
		return -1;
	}
	if (!r)
		return 0;
	c_reduce_fraction(&f.frmRateNum, &f.frmRateDen);
	pthread_mutex_lock(&c->lock);
	c->set_rate = f;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

int IMP_Encoder_GetChnFrmRate(int n, IMPEncoderFrmRate *fps)
{
	struct h264e_fps f = { 0 };
	struct enc_channel *c;
	int r;

	NEED(fps);
	VIDEO(n, c, WRONG);
	r = VIDEO_GET(c, H264E_FPS, H265(c) ? (void *)&f.num : &f);	/* H.265: without the first word */
	if (!r)
		*fps = (IMPEncoderFrmRate) { f.num, f.den };
	return DONE(c, r, "i264e get fps param failed, encchn:%d\n");
}

int IMP_Encoder_SetGOPSize(int n, const IMPEncoderGOPSizeCfg *gop)
{
	struct enc_channel *c;
	int r;

	NEED(gop);
	r = FIND(n, c, WRONG);
	if (r < 0)
		return -1;
	if (gop->gopsize <= 0)
		LOGE(TAG, "Invalid Param fps:%d\n", gop->gopsize);
	if (r) {
		pthread_mutex_lock(&c->lock);
		if (gop->gopsize > 0)
			c->set_gop = gop->gopsize;
		pthread_mutex_unlock(&c->lock);
		chn_put(c);
	}
	return gop->gopsize > 0 ? 0 : -1;
}

int IMP_Encoder_GetGOPSize(int n, IMPEncoderGOPSizeCfg *gop)
{
	NEED(gop);
	return RETRIEVE(n, H264E_GOP, &gop->gopsize, WRONG, "i264e get gop param failed, encchn:%d\n");
}

int IMP_Encoder_SetChnFrmUsedMode(int n, const IMPEncoderAttrFrmUsed *a)
{
	struct enc_channel *c;
	int r;

	NEED(a);
	r = FIND(n, c, WRONG_);
	if (r <= 0)
		return r;
	pthread_mutex_lock(&c->lock);
	c->attr.rcAttr.attrFrmUsed = *a;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

int IMP_Encoder_GetChnFrmUsedMode(int n, IMPEncoderAttrFrmUsed *a)
{
	struct enc_channel *c;
	int r;

	NEED(a);
	r = FIND(n, c, WRONG_);
	if (r < 0)
		return -1;
	memset(a, 0, sizeof *a);
	if (!r)
		return 0;
	pthread_mutex_lock(&c->lock);
	*a = c->attr.rcAttr.attrFrmUsed;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}

#ifdef T10_T20
int IMP_Encoder_SetChnDemask(int n, const IMPEncoderAttrDemask *a)
{
	struct enc_channel *c;
	int r, off;

	NEED(a);
	r = FIND(n, c, WRONG);
	if (r <= 0)
		return r;
	pthread_mutex_lock(&c->lock);
	off = c->attr.rcAttr.attrDemask.enable && !a->enable;
	if (!c->attr.rcAttr.attrDemask.enable && a->enable)
		c->demask_sharpness = 128;
	c->attr.rcAttr.attrDemask = *a;
	pthread_mutex_unlock(&c->lock);
	if (off)
		IMP_ISP_Tuning_SetSharpness_internal(128, 0);
	chn_put(c);
	return 0;
}

int IMP_Encoder_GetChnDemask(int n, IMPEncoderAttrDemask *a)
{
	struct enc_channel *c;
	int r;

	NEED(a);
	r = FIND(n, c, WRONG);
	if (r < 0)
		return -1;
	memset(a, 0, sizeof *a);
	if (!r)
		return 0;
	pthread_mutex_lock(&c->lock);
	*a = c->attr.rcAttr.attrDemask;
	pthread_mutex_unlock(&c->lock);
	chn_put(c);
	return 0;
}
#endif

/* ---------------------------------------------------------------- the picture */
int IMP_Encoder_SetChnColor2Grey(int n, const IMPEncoderColor2GreyCfg *a)
{
	int v;

	NEED(a);
	v = a->enable;
	return SET(n, H264E_GREY, &v, "Invalid Channel Num: %d\n", "i264e set c2g param failed, chn num: %d \n");
}

int IMP_Encoder_GetChnColor2Grey(int n, IMPEncoderColor2GreyCfg *a)
{
	struct enc_channel *c;
	int v = 0, r;

	NEED(a);
	VIDEO(n, c, "Invalid Channel Num: %d\n");
	r = VIDEO_GET(c, H264E_GREY, &v);
	if (!r)
		a->enable = v;
	return DONE(c, r, "i264e set c2g param failed, chn num: %d\n");
}

#ifdef CHIP_T30
static int is_h265(int n)
{
	struct enc_channel *c;
	int r = n >= 0 && n < NR_ENC_CHN && chn_find(n, &c, WRONG, __func__, __LINE__) > 0;

	if (r) {
		r = H265(c);
		chn_put(c);
	}
	return r;
}
_Static_assert(sizeof(struct h265e_crop) == 16 && offsetof(IMPEncoderCropCfg, x) == 4, "the same words");
#else
#define is_h265(n) 0
#endif

int IMP_Encoder_SetChnCrop(int n, const IMPEncoderCropCfg *a)
{
	struct h264e_crop v;

	NEED(a);
	if (n >= 0 && n < NR_ENC_CHN && ((a->x | a->y | a->w | a->h) & 15)) {
		LOGE(TAG, "Invalid Param x:%d,y:%d,w:%d,h:%d\n", a->x, a->y, a->w, a->h);
		return -1;
	}
	if (is_h265(n))
		return SET(n, H264E_CROP, &a->x, "Invalid Channel Num: %d\n", "i264e set cut param failed, encChn:%d\n");
	v = (struct h264e_crop) { a->enable, a->x / 16, a->w / 16, a->y / 16, a->h / 16 };
	return SET(n, H264E_CROP, &v, "Invalid Channel Num: %d\n", "i264e set cut param failed, encChn:%d \n");
}

int IMP_Encoder_GetChnCrop(int n, IMPEncoderCropCfg *a)
{
	struct h264e_crop v = { 0 };
	int r;

	NEED(a);
	if (is_h265(n)) {
		memset(a, 0, sizeof *a);	/* it does not tell whether it crops */
		return RETRIEVE(n, H264E_CROP, &a->x, "Invalid Channel Num: %d\n", "i264e get cut param failed, encChn:%d \n");
	}
	r = RETRIEVE(n, H264E_CROP, &v, "Invalid Channel Num: %d\n", "i264e get cut param failed, encChn:%d \n");
	if (n >= 0 && n < NR_ENC_CHN)
		*a = (IMPEncoderCropCfg) { !!v.enable, v.x * 16, v.y * 16, v.w * 16, v.h * 16 };
	return r;
}

int IMP_Encoder_SetChnROI(int n, const IMPEncoderROICfg *a)
{
	struct h264e_roi v;
	const IMPPoint *p, *q;

	if (!a || a->u32Index > 7) {	/* the original wrote behind the table of eight */
		LOGE(TAG, "Invalid Param roicfg\n");
		return -1;
	}
	p = &a->rect.p0;
	q = &a->rect.p1;
	v = (struct h264e_roi) {
		a->u32Index, a->bEnable, a->bRelatedQp, a->s32Qp,
		(p->x < q->x ? p->x : q->x) / 16, (p->x < q->x ? q->x : p->x) / 16,
		(p->y < q->y ? p->y : q->y) / 16, (p->y < q->y ? q->y : p->y) / 16, 0
	};
	return SET(n, H264E_ROI, &v, WRONG, "i264e set roi param failed, encchn:%d\n");
}

int IMP_Encoder_GetChnROI(int n, IMPEncoderROICfg *a)
{
	struct h264e_roi v = { 0 };
	struct enc_channel *c;
	int r;

	if (!a || a->u32Index > 7) {
		LOGE(TAG, "Invalid Param roicfg\n");
		return -1;
	}
	v.index = a->u32Index;		/* the original cleared it first and always returned region 0 */
	if (n >= 0 && n < NR_ENC_CHN)
		memset(a, 0, sizeof *a);
	VIDEO(n, c, WRONG);
	r = VIDEO_GET(c, H264E_ROI, &v);
	if (!r)
		*a = (IMPEncoderROICfg) { v.index, !!v.enable, !!v.relative, v.qp, { { v.x0 * 16, v.y0 * 16 }, { v.x1 * 16, v.y1 * 16 } } };
	return DONE(c, r, "i264e get roi param failed,encchn:%d\n");
}

int IMP_Encoder_SetChnDenoise(int n, const IMPEncoderAttrDenoise *a)
{
	struct h264e_denoise v;
	IMPEncoderAttrDenoise *own;
	struct enc_channel *c;
	int r;

	NEED(a);
	H264(n, c, WRONG_);
	own = &c->attr.rcAttr.attrDenoise;
	/* it stays off if the channel was created without */
	v = (struct h264e_denoise) { own->enable ? a->dnType : 0, a->dnIQp, a->dnPQp };
	r = h264e_set_param(c->h264, H264E_DENOISE, &v);
	if (!r) {
		pthread_mutex_lock(&c->lock);
		*own = (IMPEncoderAttrDenoise) { own->enable, v.type, v.i_qp, v.p_qp };
		pthread_mutex_unlock(&c->lock);
	}
	return DONE(c, r, "i264e set denoise param failed, encchn:%d\n");
}

int IMP_Encoder_GetChnDenoise(int n, IMPEncoderAttrDenoise *a)
{
	struct h264e_denoise v = { 0 };
	struct enc_channel *c;
	int r;

	NEED(a);
	H264(n, c, WRONG_);
	r = h264e_get_param(c->h264, H264E_DENOISE, &v);
	if (!r)
		*a = (IMPEncoderAttrDenoise) { c->attr.rcAttr.attrDenoise.enable, v.type, v.i_qp, v.p_qp };
	return DONE(c, r, "i264e get gop param failed, encchn:%d\n");
}

#ifndef T10_T20	/* enc_ncu.c */
int IMP_Encoder_EnableAllNCUDenoise(void)
{
	LOG_DROP("%s:only T20 soc supported\n", __func__);
	return -1;
}

int IMP_Encoder_DisableAllNCUDenoise(void)
{
	LOG_DROP("%s:only T20 soc supported\n", __func__);
	return -1;
}
#endif

int IMP_Encoder_SetChnResizeMode(int n, int in_place)
{
	struct enc_channel *c;
	int r = FIND(n, c, "Invalid Channel Num: %d\n");

	if (r <= 0)
		return r;
	/* after the first scaled picture it would mix both kinds of buffer */
	if (!c->resize_buf)
		c->resize_in_place = !!in_place;
	chn_put(c);
	return 0;
}

/*
 * A second picture below each one.  In the original this cannot be switched on: it must be set before the channel is
 * created, but is taken only by a channel that exists, which then gets no pictures any more.  We refuse it.
 */
int IMP_Encoder_SetPadFrameAttr(int n, int enable, const void *attr)
{
	struct enc_channel *c;
	int r = FIND(n, c, WRONG_);

	if (r <= 0)
		return r;
	r = enable && !JPEG(c);
	return DONE(c, r, "pad frames are not supported, encchn:%d\n");
}

int IMP_Encoder_PadFrame(int n, void *frame, void *priv, int (*release)(void *, void *))
{
	LOGE(TAG, "%s:This Chn is not enable the padFrame function: %d\n", __func__, n);
	if (release)
		release(frame, priv);
	return -1;
}

/* ---------------------------------------------------------------- references and transform */
_Static_assert(sizeof(IMPEncoderAttrHSkip) == sizeof(struct h264e_hskip), "the same words");

int IMP_Encoder_SetChnHSkip(int n, const IMPEncoderAttrHSkip *a)
{
	struct enc_channel *c;
	int r = 0;

	NEED(a);
	r = FIND(n, c, WRONG_);
	if (r <= 0)
		return r ? r : NO_USE;
	if (JPEG(c) && NO_USE) {
		chn_put(c);
		return -1;
	}
	r = 0;
	if (!JPEG(c)) {
		if (a->skipType > c->max_hskip) {
			LOGE(TAG, "%s:unsupport the set skipType=%d for over %d to channel %d\n", __func__, a->skipType, c->max_hskip, n);
			chn_put(c);
			return -1;
		}
		r = VIDEO_SET(c, H264E_HSKIP, a);
	}
	if (!r) {
		pthread_mutex_lock(&c->lock);
		c->attr.rcAttr.attrHSkip.hSkipAttr = *a;
		pthread_mutex_unlock(&c->lock);
	}
	return DONE(c, r, "i264e set reference skip param failed, encchn:%d\n");
}

int IMP_Encoder_GetChnHSkip(int n, IMPEncoderAttrHSkip *a)
{
	struct h264e_hskip v = { 0 };
	int r;

	NEED(a);
	r = RETRIEVE(n, H264E_HSKIP, &v, WRONG_, "i264e set reference skip param failed, encchn:%d\n");
	if (!r)
		memcpy(a, &v, sizeof *a);
	return r;
}

#ifdef T10_T20
#define OLD_FLAG(v) 1		/* the original answers so once it was set, on or off */
#else
#define OLD_FLAG(v) (v)
#endif
int IMP_Encoder_SetChnHSkipBlackEnhance(int n, int enable)
{
	struct enc_channel *c;
	int v = !!enable, r;

	VIDEO(n, c, WRONG_);
	r = VIDEO_SET(c, H264E_BLACK_ENHANCE, &v);
	if (!r) {
		pthread_mutex_lock(&c->lock);
		c->attr.rcAttr.attrHSkip.hSkipAttr.bBlackEnhance = OLD_FLAG(v);
		pthread_mutex_unlock(&c->lock);
	}
	return DONE(c, r, "i264e set hskip black enhance param failed, encchn:%d\n");
}

int IMP_Encoder_SetChangeRef(int n, int enable)
{
	struct enc_channel *c;
	int v = !!enable, r = FIND(n, c, WRONG_);

	if (r < 0)
		return -1;
	if (!r || JPEG(c)) {
		LOGE(TAG, "%s:unsupport to set change ref channel:%d\n", __func__, n);
		if (r)
			chn_put(c);
		return -1;
	}
	return DONE(c, H265(c) ? 0 : h264e_set_param(c->h264, H264E_CHANGE_REF, &v),
		    v ? "i264e open change ref failed, encchn:%d\n" : "i264e close change ref failed, encchn:%d\n");
}

#ifdef T10_T20
int IMP_Encoder_GetChangeRef(int n, int *enable)
{
	int v = 0, r;

	NEED(enable);
	r = RETRIEVE(n, H264E_CHANGE_REF, &v, WRONG_, "i264e get change ref param failed, encchn:%d\n");
	if (!r)
		*enable = !!v;
	return r;
}
#else
/* The original can tell it for JPEG only, where it is always off. */
int IMP_Encoder_GetChangeRef(int n, int *enable)
{
	struct enc_channel *c;
	int r, video;

	NEED(enable);
	r = FIND(n, c, WRONG_);
	if (r < 0)
		return -1;
	video = r && !JPEG(c);
	if (video)
		LOGE(TAG, "%s:unsupport to change ref channel:%d\n", __func__, n);
	else
		*enable = 0;
	if (r)
		chn_put(c);
	return video ? -1 : 0;
}
#endif

int IMP_Encoder_SetH264TransCfg(int n, const IMPEncoderH264TransCfg *a)
{
	struct enc_channel *c;

	NEED(a);
	H264(n, c, WRONG);
	return DONE(c, h264e_set_param(c->h264, H264E_TRANSFORM, &a->chroma_qp_index_offset), "i264e set transform param failed, encchn:%d\n");
}

int IMP_Encoder_GetH264TransCfg(int n, IMPEncoderH264TransCfg *a)
{
	struct enc_channel *c;

#ifdef T10_T20
	int unused = 0;		/* the original always answers so, whatever was set */

	NEED(a);
	if (n >= 0 && n < NR_ENC_CHN) {
		memset(a, 0, sizeof *a);
		((int *)a)[0] = ((int *)a)[1] = 1;
	}
	H264(n, c, WRONG);
	return DONE(c, h264e_get_param(c->h264, H264E_TRANSFORM, &unused), "i264e get transform param failed, encchn:%d\n");
#else
	NEED(a);
	if (n >= 0 && n < NR_ENC_CHN)
		a->chroma_qp_index_offset = 0;
	H264(n, c, WRONG);
	return DONE(c, h264e_get_param(c->h264, H264E_TRANSFORM, &a->chroma_qp_index_offset), "i264e get transform param failed, encchn:%d\n");
#endif
}

#ifdef CHIP_T30
#define H265_ONLY(n, c) ONLY(n, c, WRONG, !H265(c))
int IMP_Encoder_SetH265TransCfg(int n, const IMPEncoderH265TransCfg *a)
{
	struct h265e_transform v;
	struct enc_channel *c;

	NEED(a);
	H265_ONLY(n, c);
	v = (struct h265e_transform) { a->chroma_cb_qp_offset, a->chroma_cr_qp_offset };
	return DONE(c, h265e_set_param(c->h265, H264E_TRANSFORM, &v), "i265e set transform param failed, encchn:%d\n");
}

int IMP_Encoder_GetH265TransCfg(int n, IMPEncoderH265TransCfg *a)
{
	struct h265e_transform v = { 0 };
	struct enc_channel *c;
	int r;

	NEED(a);
	if (n >= 0 && n < NR_ENC_CHN)
		memset(a, 0, sizeof *a);
	H265_ONLY(n, c);
	r = h265e_get_param(c->h265, H264E_TRANSFORM, &v);
	if (!r)
		*a = (IMPEncoderH265TransCfg) { v.cr_qp_offset, v.cb_qp_offset };
	return DONE(c, r, "i265e get transform param failed, encchn:%d\n");
}
#elif !defined T10_T20
/* These chips have no H.265. */
static int no_h265(int n, const void *a, const char *func, int line)
{
	if (n >= 0 && n < NR_ENC_CHN)
		return enc_no_pointer(a, func, line);
	LOG_AT(6, func, line, WRONG, n);
	return -1;
}

int IMP_Encoder_SetH265TransCfg(int n, const IMPEncoderH265TransCfg *a) { return no_h265(n, a, __func__, __LINE__); }

int IMP_Encoder_GetH265TransCfg(int n, IMPEncoderH265TransCfg *a)
{
	int r = no_h265(n, a, __func__, __LINE__);

	if (!r)
		memset(a, 0, sizeof *a);
	return r;
}
#endif

/* ---------------------------------------------------------------- JPEG */
int IMP_Encoder_SetJpegeQl(int n, const IMPEncoderJpegeQl *a)
{
	struct ijpege_ql v;
	struct enc_channel *c;
	int r;

	NEED(a);
	r = FIND(n, c, WRONG);
	if (r < 0)
		return -1;
	if (!r || !JPEG(c)) {		/* the original went through a NULL pointer */
		LOGE(TAG, "ijpege set ql param failed, encchn:%d\n", n);
		if (r)
			chn_put(c);
		return -1;
	}
	v.enable = a->user_ql_en;
	memcpy(v.table, a->qmem_table, sizeof v.table);
	return DONE(c, ijpege_set_param(c->jpeg, 0, &v), "ijpege set ql param failed, encchn:%d\n");
}

int IMP_Encoder_GetJpegeQl(int n, IMPEncoderJpegeQl *a)
{
	struct ijpege_ql v = { 0 };
	struct enc_channel *c;
	int r;

	NEED(a);
	r = FIND(n, c, WRONG);
	if (r < 0)
		return -1;
	memset(a, 0, sizeof *a);
	if (!r || !JPEG(c)) {
		LOGE(TAG, "ijpege get ql param failed, encchn:%d\n", n);
		if (r)
			chn_put(c);
		return -1;
	}
	r = ijpege_get_param(c->jpeg, 0, &v);
	if (!r) {
		a->user_ql_en = v.enable;
		memcpy(a->qmem_table, v.table, sizeof v.table);
	}
	return DONE(c, r, "ijpege get ql param failed, encchn:%d\n");
}

/* ---------------------------------------------------------------- user data */
/*
 * An SEI message for the next picture: size, UUID, bytes; for H.265 the UUID is up to the caller.  At most two wait.
 * T10 and T20 do not count the UUID, so the last 16 bytes are lost; readers of their streams know no other form.
 */
int IMP_Encoder_InsertUserData(int n, void *data, uint32_t size)
{
	static const uint32_t uuid[4] = { 0x3dba3ed7, 0x804ca6e6, 0x0b647993, 0x66b8f242 };
	struct video_container *u;
	struct enc_channel *c;
	struct video_list *l = NULL;
	struct video_elem *e;
	uint32_t *w;
	int r = -1;

	c = chn_get(n, "Invalid Channel Num:%d\n", __func__, __LINE__);
	if (!c)
		return -1;
	u = c->user_data;
	if (JPEG(c)) {
		LOGE(TAG, "%s(%d):Encoder Channel%d isn't H264 channel\n", __func__, __LINE__, n);
		goto out;
	}
	if (!data || !size) {
		LOGE(TAG, "%s(%d):Channel Num=%d, invalid userData=%p, userDataLen=%d\n", __func__, __LINE__, n, data, size);
		goto out;
	}
	if (!u) {
		LOGE(TAG, "%s(%d):Encoder Channel%d hasn't be create to be insertUserData Channel\n", __func__, __LINE__, n);
		goto out;
	}
	imp_video_pop_queue(&u->queue[0].lock, &u->queue[0].list, &l);
	if (!l) {
		LOGW(TAG, "%s(%d):Channel Num=%d han't empty cache userData buf to accept the userData, please wait seconds\n", __func__, __LINE__, n);
		goto out;
	}
	e = (struct video_elem *)l;
	if (size > e->size - 20) {
		LOGW(TAG, "%s(%d):Channel Num=%d userDataLen(%u)>(elem->dataSize(%d) - 16)\n", __func__, __LINE__, n, size, (int)e->size);
	} else {
		w = e->data;
		int own = H265(c) ? 0 : sizeof uuid;

#ifdef T10_T20
		w[0] = size;
#else
		w[0] = size + own;
#endif
		memcpy(w + 1, uuid, own);
		memcpy((char *)(w + 1) + own, data, size);
		r = 0;
	}
	r = r ? -1 : 0;
	imp_video_push_queue_tail(&u->queue[!r].lock, &u->queue[!r].list, l);
out:
	chn_put(c);
	return r;
}
