/* SPDX-License-Identifier: MIT
 * Motion detection by the sum of absolute differences of 8x8 blocks.
 *
 * Differences from the reference frame that are below a threshold count as 0;
 * then every pixel gets the smallest difference among itself and its eight
 * neighbours, and each block yields the sum of its 64 pixels modulo 256. */
/* needs _GNU_SOURCE */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ivs.h"
#include "vec.h"

#define TAG "BASEIMPIVSMOVE"
#define NRESULT 6

struct base_move {
	IMP_IVS_BaseMoveParam param;
	int w, h, threshold;
	size_t size;
	uint8_t *frame, *buf;		/* the newest frame, and nbuf older ones */
	uint8_t *scratch, *line[3], *diff;	/* lines */
	uint16_t *sum;			/* of V_ADDED pixels each, over up to eight lines */
	int nbuf, new, old;
	int seen;
	int skip, period, ahead;	/* see update() */
	int valid;
	int wr, rd;
	IMP_IVS_BaseMoveOutput result[NRESULT];
};

static const uint8_t thresholds[] = { 30, 20, 15, 10 };

/* Of every pixel of line y the smallest difference in x-1..x+1.  Whole blocks
 * of VEC are processed, there is room for the excess. */
static void line(const struct base_move *m, uint8_t *row, const uint8_t *a, const uint8_t *b, int y)
{
	int w = m->w, n = ROUND(w);
	uint8_t *d = m->diff;

	v_far(d, a+y*w, b+y*w, n, m->threshold);
	d[-1] = d[0];
	d[w] = d[w-1];
	v_min3(row, d-1, d, d+1, n);
}

static void sad(struct base_move *m, uint8_t *out, const uint8_t *a, const uint8_t *b)
{
	int w = m->w, h = m->h, n = ROUND(w), x, y;
	uint8_t **l = m->line;
	uint16_t *sum = m->sum;

	line(m, l[0], a, b, 0);
	for (y=0; y<h; y++) {
		const uint8_t *q = l[y%3], *p = y ? l[(y-1)%3] : q, *r = q;
		if (y+1 < h) line(m, l[(y+1)%3], a, b, y+1), r = l[(y+1)%3];
		if (!(y&7)) memset(sum, 0, n/V_ADDED*sizeof *sum);
		v_min3_add(sum, p, q, r, n);
		if ((y&7) == 7) for (x=0; x<w; x+=8) {
			const uint16_t *s = sum+x/V_ADDED;
			int k = s[0]+s[1]+s[2]+s[3];
			if (V_ADDED == 1) k += s[4]+s[5]+s[6]+s[7];
			*out++ = k;
		}
	}
}

static uint8_t *frame(struct base_move *m, int i) { return m->buf + i*m->size; }

static int compare(struct base_move *m, uint8_t *out)
{
	if (m->w%8 || m->h%8) {
		printf("sad: invalid parameter error: src.width MOD 8 or src.height MOD 8 is not equal to 0\n");
		return 0;
	}
	sad(m, out, frame(m, m->new), frame(m, m->old));
	return 1;
}

#if defined(T10) || defined(T20)
/* Compare each frame to the one referenceNum before it, then pass over
 * skipFrameCnt frames.  Returns 1 if there is no result. */
static int update(struct base_move *m, uint8_t *out)
{
	int ret = 1;

	if (m->seen < m->nbuf-1) {
		memcpy(frame(m, m->seen), m->frame, m->size);
		m->new = ++m->seen;
		return 0;
	}
	m->old %= m->nbuf;
	m->new %= m->nbuf;
	if (m->seen < m->skip) {
		m->seen++;
	} else {
		memcpy(frame(m, m->new), m->frame, m->size);
		if (m->seen < m->skip+m->nbuf-1) {
			m->seen++;
		} else {
			m->valid = compare(m, out);
			m->skip = m->param.skipFrameCnt;
			m->seen = m->nbuf-1;
			ret = 0;
		}
	}
	m->old++;
	m->new++;
	return ret;
}

static int plan(struct base_move *m)
{
	const IMP_IVS_BaseMoveParam *p = &m->param;
	/* the original does not check this and writes to missing buffers */
	if (p->referenceNum < 1 || p->referenceNum > 1024) return -1;
	m->nbuf = p->referenceNum+1;
	m->skip = p->skipFrameCnt;
	return 0;
}
#else
/* Every period'th frame is compared to the one referenceNum before it.  Only
 * frames that serve as reference later are kept; the first of them comes after
 * ahead frames, so that the first comparison falls on a multiple of period. */
static int update(struct base_move *m, uint8_t *out)
{
	int n = m->seen, ref = m->param.referenceNum;

	if (n >= m->ahead) {
		int store = (n+ref) % m->period == 0;
		int check = n % m->period == 0 && n >= m->ahead+ref;
		m->valid = 0;
		if (store || check) memcpy(frame(m, m->new), m->frame, m->size);
		if (check) m->valid = compare(m, out);
		if (store) {
			m->new = (m->new+1) % m->nbuf;
			if (m->new == m->old) m->old = (m->new+1) % m->nbuf;
		}
	}
	m->seen++;
	return 0;
}

static int plan(struct base_move *m)
{
	const IMP_IVS_BaseMoveParam *p = &m->param;
	int ref = p->referenceNum, k = p->skipFrameCnt+1;
	if (k < 1 || ref < 1) {
		LOG(LOG_ERROR, TAG, "skipFrameCnt or referenceNum out of range\n");
		return -1;
	}
	m->period = k;
	m->nbuf = k < ref ? ref/k + (ref%k>0) + 1 : 2;
	m->ahead = (k - ref%k) % k;
	return 0;
}
#endif

static struct base_move *create(const IMP_IVS_BaseMoveParam *p)
{
	struct base_move *m = calloc(1, sizeof *m);
	int w = p->frameInfo.width, h = p->frameInfo.height, i, margin;

	if (!m) {
		LOG(LOG_ERROR, TAG, "calloc ivs move failed\n");
		return 0;
	}
	m->param = *p;
	if (plan(m)) goto fail;
	if (p->sadMode) {
		LOG(LOG_ERROR, TAG, "sad mode error\n");
		goto fail;
	}
	if (w < 1 || h < 1 || w > INT_MAX/h/(m->nbuf+2)) {
		LOG(LOG_ERROR, TAG, "bad frame size\n");
		goto fail;
	}
	m->w = w;
	m->h = h;
	m->size = (size_t)w*h;
	m->threshold = p->sense >= 0 && p->sense < 4 ? thresholds[p->sense] : 0;
	/* zeroed, since until the first referenceNum frames have come old may
	 * be a buffer that was never written */
	m->buf = calloc(1, (m->nbuf+1)*m->size + VEC);
	margin = ROUND(w)+2*VEC;
	m->scratch = malloc(6*margin + VEC);
	m->result->data = calloc(NRESULT, m->size/64+1);
	if (!m->buf || !m->scratch || !m->result->data) {
		LOG(LOG_ERROR, TAG, "malloc bufs error\n");
		free(m->buf);
		free(m->scratch);
		free(m->result->data);
		goto fail;
	}
	m->frame = frame(m, m->nbuf);
	for (i=0; i<3; i++) m->line[i] = (uint8_t *)ROUND((uintptr_t)m->scratch)+VEC + i*margin;
	m->diff = m->line[2]+margin;
	m->sum = (void *)(m->diff+margin);
	for (i=1; i<NRESULT; i++) m->result[i].data = m->result->data + i*(m->size/64+1);
	return m;
fail:
	free(m);
	return 0;
}

static struct base_move *get(IMPIVSInterface *inf, const char *func)
{
	struct base_move *m = inf ? inf->priv : 0;
	if (!m) LOG(LOG_ERROR, TAG, "%s:gmove is NULL !\n", func);
	return m;
}

static int BaseMoveInit(IMPIVSInterface *inf)
{
	if (!inf || !inf->param) {
		LOG(LOG_ERROR, TAG, "%s:param is NULL!\n", __func__);
		return -1;
	}
	inf->priv = create(inf->param);
	return inf->priv ? 0 : -1;
}

static void BaseMoveExit(IMPIVSInterface *inf)
{
	struct base_move *m = get(inf, __func__);
	if (!m) return;
	free(m->result->data);
	free(m->scratch);
	free(m->buf);
	free(m);
	inf->priv = 0;
}

static int BaseMovePreprocessSync(IMPIVSInterface *inf, IMPFrameInfo *f)
{
	struct base_move *m = get(inf, __func__);
	size_t n = (size_t)f->width*f->height;
	if (!m) return -1;
	/* the original trusts the size of the frame */
	memcpy(m->frame, (void *)(uintptr_t)f->virAddr, n < m->size ? n : m->size);
	return 1;
}

static int BaseMoveProcessAsync(IMPIVSInterface *inf, IMPFrameInfo *f)
{
	struct base_move *m = get(inf, __func__);
	IMP_IVS_BaseMoveOutput *r;
	int ret;

	if (!m) return -1;
	mxu_unlock();
	r = m->result+m->wr;
	IMP_IVS_ReleaseData((void *)(uintptr_t)f->virAddr);
	ret = update(m, r->data);
	r->ret = m->valid;
	r->datalen = (m->w/8)*(m->h/8);
#if !defined(T10) && !defined(T20)
	r->timeStamp = f->timeStamp;
#endif
	if (!ret) m->wr = (m->wr+1)%NRESULT;
	return ret;
}

static int BaseMoveGetResult(IMPIVSInterface *inf, void **result)
{
	struct base_move *m = get(inf, __func__);
	IMP_IVS_BaseMoveOutput *r;

	if (!m) return -1;
	*result = r = m->result+m->rd;
	m->rd = (m->rd+1)%NRESULT;
	return 0;
}

static int BaseMoveReleaseResult(IMPIVSInterface *inf, void *result)
{
	return 0;
}

static int BaseMoveGetParam(IMPIVSInterface *inf, void *param)
{
	struct base_move *m = get(inf, __func__);
	if (!m) return -1;
	*(IMP_IVS_BaseMoveParam *)param = m->param;
	return 0;
}

/* Only the sensitivity changes, and BaseMoveGetParam still tells the old one. */
static int BaseMoveSetParam(IMPIVSInterface *inf, void *param)
{
	struct base_move *m = get(inf, __func__);
	const IMP_IVS_BaseMoveParam *p = param;

	if (!m) return -1;
	if (!p) {
		LOG(LOG_ERROR, TAG, "param is NULL\n");
		return -1;
	}
	if (p->sense < 0 || p->sense > 3) {
		LOG(LOG_ERROR, TAG, "sense value error, %d\n", p->sense);
		return -1;
	}
	/* the original stores the bad mode; from then on it reports success
	 * with stale data */
	if (p->sadMode) {
		LOG(LOG_ERROR, TAG, "sad mode error %d\n", p->sadMode);
		return -1;
	}
	m->threshold = thresholds[p->sense];
	return 0;
}

static int BaseMoveFlushFrame(IMPIVSInterface *inf)
{
	return get(inf, __func__) ? 0 : -1;
}

IMPIVSInterface *IMP_IVS_CreateBaseMoveInterface(IMP_IVS_BaseMoveParam *param)
{
	struct { IMPIVSInterface inf; IMP_IVS_BaseMoveParam param; } *p = calloc(1, sizeof *p);

	if (!p) {
		LOG(LOG_ERROR, TAG, "calloc baseMoveInterface is NULL!\n");
		return 0;
	}
	p->param = *param;
	p->inf = (IMPIVSInterface){
		.param = &p->param,
		.paramSize = sizeof p->param,
		.pixfmt = PIX_FMT_NV12,
		.init = BaseMoveInit,
		.exit = BaseMoveExit,
		.preProcessSync = BaseMovePreprocessSync,
		.processAsync = BaseMoveProcessAsync,
		.getResult = BaseMoveGetResult,
		.releaseResult = BaseMoveReleaseResult,
		.getParam = BaseMoveGetParam,
		.setParam = BaseMoveSetParam,
		.flushFrame = BaseMoveFlushFrame,
	};
	return &p->inf;
}

void IMP_IVS_DestroyBaseMoveInterface(IMPIVSInterface *inf)
{
	free(inf);
}
