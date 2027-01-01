/* SPDX-License-Identifier: MIT
 * Motion detection in up to 52 rectangles.
 *
 * Of every frame the luma plane is reduced to half its width and height by
 * taking every second pixel, and compared to the one three frames earlier.  A
 * pixel has moved if it and its eight neighbours differ by more than 20.  A
 * rectangle has moved if it holds more such pixels than its sensitivity allows. */
/* needs _GNU_SOURCE */
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "ivs.h"
#include "vec.h"

#define TAG "IMPIVSMOVE"
#define NBUF 4
#define NRESULT 6
#define MAXROI IMP_IVS_MOVE_MAX_ROI_CNT
#define DIFFERENT 20

struct roi { int x0, y0, x1, y1, limit; };

struct move {
	pthread_mutex_t lock;	/* setParam() against processAsync(), missing in the original */
	IMP_IVS_MoveParam param;
	int w, h;			/* of the reduced picture */
	uint8_t *frame, *buf[NBUF];	/* reduced pictures: the newest one, and the kept ones */
	uint8_t *mask;			/* scratch line, with a margin on both sides */
	uint8_t *row[3];		/* which pixels differ with both neighbours, for three lines */
	uint8_t *moved_px;
	int *sum;			/* of moved pixels left of every 16th column */
	int seen, skip, new, old;
	int nresult;			/* rectangles that the user asked for */
	int nroi, x0, y0, x1, y1;	/* and those in use, with their bounds */
	struct roi roi[MAXROI];
	int moved[MAXROI];
	int wr, rd;
	IMP_IVS_MoveOutput result[NRESULT];
};

static int clip(int x, int lo, int hi) { return x<lo ? lo : x>hi ? hi : x; }
static int min(int a, int b) { return a<b ? a : b; }
static int max(int a, int b) { return a>b ? a : b; }

static const int limits[] = { 1365, 455, 151, 50, 16, 8, 4, 2, 1 };
#define NLIMIT (int)(sizeof limits / sizeof *limits)

static void set_rois(struct move *m, const IMPRect *r, int n)
{
	int i, w = m->param.frameInfo.width, h = m->param.frameInfo.height;

	m->x0 = m->y0 = INT_MAX;
	m->x1 = m->y1 = -1;
	for (i=0; i<n; i++) {
		struct roi *a = m->roi+i;
		a->x0 = clip(r[i].p0.x, 0, w-1)/2;
		a->y0 = clip(r[i].p0.y, 0, h-1)/2;
		/* an odd size has a last column that the reduced picture lacks */
		a->x1 = min(clip(r[i].p1.x, 0, w-1)/2, m->w-1);
		a->y1 = min(clip(r[i].p1.y, 0, h-1)/2, m->h-1);
		m->x0 = min(m->x0, a->x0);
		m->y0 = min(m->y0, a->y0);
		m->x1 = max(m->x1, a->x1);
		m->y1 = max(m->y1, a->y1);
	}
	m->nroi = n;
}

/* d = every second pixel of every second line of a frame of size bytes; the
 * original trusts the size of the frame */
static void reduce(uint8_t *d, const uint8_t *s, int w, int h, size_t size)
{
	int x, n = w&-VEC;
	size_t line = 4*w;
	for (; h && size >= line/2; h--, s+=line, d+=w, size -= size<line ? size : line) {
		if (n) v_even(d, s, n);
		for (x=n; x<w; x++) d[x] = s[2*x];
	}
}

/* Below, lines of w bytes are processed in whole blocks of VEC, so there must be
 * room behind the last line. */

/* row[x] = 1 where line y differs at x-1, x and x+1; columns from x0-1 on */
static void line(const struct move *m, uint8_t *row, const uint8_t *a, const uint8_t *b, int y)
{
	int w = m->w, x = m->x0 & -VEC, n = ROUND(m->x1+1 - x);
	uint8_t *mask = m->mask;

	a += y*w;
	b += y*w;
	v_differ(mask+x, a+x, b+x, n, DIFFERENT);
	mask[x-1] = abs(a[max(x-1, 0)] - b[max(x-1, 0)]) > DIFFERENT;
	if (x+n < w) mask[x+n] = abs(a[x+n]-b[x+n]) > DIFFERENT;
	else mask[w] = mask[w-1];
	v_min3(row+x, mask+x-1, mask+x, mask+x+1, n);
}

/* moved pixels left of column x */
static int left_of(const struct move *m, int x)
{
	const uint8_t *p = m->moved_px + (x&-16);
	int n = m->sum[x>>4];
	for (x&=15; x; x--) n += *p++;
	return n;
}

static void detect(struct move *m, const uint8_t *a, const uint8_t *b)
{
	int count[MAXROI] = { 0 }, i, y, last = -1;
	int x0 = m->x0 & -VEC, n = ROUND(m->x1+1 - x0), end = x0+n;
	/* The original starts reading at line y0 where it should start at the
	 * one above.  It then compares lines y..y+2 instead of y-1..y+1, and at
	 * the bottom reads the line behind the picture; that is not done here. */
	int shift = m->y0 > 0;
	uint8_t **row = m->row;

	for (y=m->y0; y<=m->y1; y++) {
		int s[3];
		for (i=0; i<3; i++) {
			s[i] = min(clip(y+i-1, 0, m->h-1)+shift, m->h-1);
			if (s[i] > last) line(m, row[s[i]%3], a, b, last = s[i]);
		}
		v_min3(m->moved_px+x0, row[s[0]%3]+x0, row[s[1]%3]+x0, row[s[2]%3]+x0, n);
		m->sum[x0>>4] = 0;
		v_sum(m->sum+(x0>>4), m->moved_px+x0, n);
		if (!m->sum[end>>4]) continue;
		for (i=0; i<m->nroi; i++) {
			const struct roi *o = m->roi+i;
			if (y >= o->y0 && y <= o->y1 && o->x0 <= o->x1)
				count[i] += left_of(m, o->x1+1) - left_of(m, o->x0);
		}
	}
	for (i=0; i<m->nroi; i++) m->moved[i] = count[i] > m->roi[i].limit;
}

/* 0 if there is a result, 1 if the frame was only stored or skipped */
static int update(struct move *m, IMP_IVS_MoveOutput *out)
{
	int ret = 1;

	if (m->seen < NBUF-1) {
		memcpy(m->buf[m->seen], m->frame, m->w*m->h);
		m->new = ++m->seen;
		memset(out, 0, m->nresult*sizeof *out->retRoi);
		return 0;
	}
	m->old %= NBUF;
	m->new %= NBUF;
	if (m->seen < m->skip) {
		m->seen++;
	} else {
		memcpy(m->buf[m->new], m->frame, m->w*m->h);
		if (m->seen < m->skip+NBUF-1) {
			m->seen++;
		} else {
			detect(m, m->buf[m->new], m->buf[m->old]);
			m->skip = m->param.skipFrameCnt;
			m->seen = NBUF-1;
			memcpy(out, m->moved, m->nresult*sizeof *out->retRoi);
			ret = 0;
		}
	}
	m->old++;
	m->new++;
	return ret;
}

static struct move *create(const IMP_IVS_MoveParam *p)
{
	int w = (int)p->frameInfo.width/2, h = (int)p->frameInfo.height/2, i;
	int n = clip(p->roiRectCnt, 0, MAXROI);
	struct move *m;
	uint8_t *q;
	size_t size, margin;

	if (!n) {
		LOG(LOG_ERROR, TAG, "Bad paramter of roi!! Please set it bigger than 0!\n");
		return 0;
	}
	if (w < 1 || h < 1 || w > INT_MAX/16/h) {
		LOG(LOG_ERROR, TAG, "bad frame size\n");
		return 0;
	}
	size = ROUND((size_t)w*h)+VEC;
	margin = ROUND(w)+2*VEC;
	m = calloc(1, sizeof *m + margin/16*sizeof *m->sum + (1+NBUF)*size + 5*margin + 2*VEC);
	if (!m) {
		LOG(LOG_ERROR, TAG, "calloc ivs move failed\n");
		return 0;
	}
	pthread_mutex_init(&m->lock, 0);
	m->param = *p;
	m->w = w;
	m->h = h;
	m->sum = (int *)(m+1);
	q = (uint8_t *)ROUND((uintptr_t)(m->sum + margin/16));
	m->frame = q;
	q += size;
	for (i=0; i<NBUF; i++, q+=size) m->buf[i] = q;
	q += VEC;
	m->mask = q;
	m->moved_px = q += margin;
	for (i=0; i<3; i++) m->row[i] = q += margin;
	m->skip = p->skipFrameCnt;
	m->nresult = n;
	set_rois(m, p->roiRect, n);
	for (i=0; i<n; i++) {
		m->roi[i].limit = limits[clip(p->sense[i], 0, 4)];
		LOG(LOG_DEBUG, TAG, "move->param.sense[%d]=%d\n", i, p->sense[i]);
	}
	return m;
}

static struct move *get(IMPIVSInterface *inf, const char *func)
{
	struct move *m = inf ? inf->priv : 0;
	if (!m) LOG(LOG_ERROR, TAG, "%s:gmove is NULL !\n", func);
	return m;
}

static int MoveInit(IMPIVSInterface *inf)
{
	if (!inf || !inf->param) {
		LOG(LOG_ERROR, TAG, "%s:param is NULL!\n", __func__);
		return -1;
	}
	inf->priv = create(inf->param);
	return inf->priv ? 0 : -1;
}

static void MoveExit(IMPIVSInterface *inf)
{
	struct move *m = get(inf, __func__);
	if (!m) return;
	pthread_mutex_destroy(&m->lock);
	free(m);
	inf->priv = 0;
}

static int MovePreprocessSync(IMPIVSInterface *inf, IMPFrameInfo *f)
{
	struct move *m = get(inf, __func__);
	if (!m) return -1;
	mxu_unlock();
	reduce(m->frame, (void *)(uintptr_t)f->virAddr, m->w, m->h, (size_t)f->width*f->height);
	return 1;
}

static int MoveProcessAsync(IMPIVSInterface *inf, IMPFrameInfo *f)
{
	struct move *m = get(inf, __func__);
	int skipped;
	if (!m) return -1;
	mxu_unlock();
	IMP_IVS_ReleaseData((void *)(uintptr_t)f->virAddr);
	pthread_mutex_lock(&m->lock);
	skipped = update(m, m->result+m->wr);
	pthread_mutex_unlock(&m->lock);
	if (skipped) return 1;
	m->wr = (m->wr+1)%NRESULT;
	return 0;
}

static int MoveGetResult(IMPIVSInterface *inf, void **result)
{
	struct move *m = get(inf, __func__);
	if (!m) return -1;
	*result = m->result+m->rd;
	m->rd = (m->rd+1)%NRESULT;
	return 0;
}

static int MoveReleaseResult(IMPIVSInterface *inf, void *result)
{
	return 0;
}

static int MoveGetParam(IMPIVSInterface *inf, void *param)
{
	struct move *m = get(inf, __func__);
	if (!m) return -1;
	*(IMP_IVS_MoveParam *)param = m->param;
	return 0;
}

/* takes the rectangles and their sensitivity (here up to 8), nothing else */
static int MoveSetParam(IMPIVSInterface *inf, void *param)
{
	struct move *m = get(inf, __func__);
	const IMP_IVS_MoveParam *p = param;
	int i, n;

	if (!m) return -1;
	if (!p) {
		LOG(LOG_ERROR, TAG, "param is NULL\n");
		return -1;
	}
	n = clip(p->roiRectCnt, 0, MAXROI);
	/* The original finds this out after it has thrown the old rectangles
	 * away, and crashes at the next frame. */
	for (i=0; i<n; i++) if (p->sense[i] < 0 || p->sense[i] >= NLIMIT) {
		LOG(LOG_ERROR, TAG, "have none of this sense, the support range is 0-4\n");
		return -1;
	}
	pthread_mutex_lock(&m->lock);
	m->nresult = n;
	/* a wrong number leaves the rectangles as they were */
	if (n && n == p->roiRectCnt) {
		set_rois(m, p->roiRect, n);
		m->param.roiRectCnt = n;
		memcpy(m->param.roiRect, p->roiRect, sizeof p->roiRect);
	}
	for (i=0; i<n; i++) m->roi[i].limit = limits[p->sense[i]];
	memcpy(m->param.sense, p->sense, sizeof p->sense);
	pthread_mutex_unlock(&m->lock);
	return 0;
}

static int MoveFlushFrame(IMPIVSInterface *inf)
{
	return get(inf, __func__) ? 0 : -1;
}

IMPIVSInterface *IMP_IVS_CreateMoveInterface(IMP_IVS_MoveParam *param)
{
	struct { IMPIVSInterface inf; IMP_IVS_MoveParam param; } *p = calloc(1, sizeof *p);

	if (!p) {
		LOG(LOG_ERROR, TAG, "calloc moveInterface is NULL!\n");
		return 0;
	}
	p->param = *param;
	p->inf = (IMPIVSInterface){
		.param = &p->param,
		.paramSize = sizeof p->param,
		.pixfmt = PIX_FMT_NV12,
		.init = MoveInit,
		.exit = MoveExit,
		.preProcessSync = MovePreprocessSync,
		.processAsync = MoveProcessAsync,
		.getResult = MoveGetResult,
		.releaseResult = MoveReleaseResult,
		.getParam = MoveGetParam,
		.setParam = MoveSetParam,
		.flushFrame = MoveFlushFrame,
	};
	return &p->inf;
}

void IMP_IVS_DestroyMoveInterface(IMPIVSInterface *inf)
{
	free(inf);
}
