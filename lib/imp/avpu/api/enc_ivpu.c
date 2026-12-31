/*
 * T41 has a second core, which makes JPEG only: a channel with encVputype IMP_ENC_TPYE_IVPU goes to the
 * library's own JPEG encoder (ijpege_*) in place of the codec.  A picture is coded in the thread that
 * brings it, one that comes straight from the ISP in the channel's own.
 *
 * SPDX-License-Identifier: MIT
 */
#include "enc_int.h"
#ifdef CHIP_T41
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "enc_chn.h"
#include "enc_frame.h"
#include "video_common.h"

/* ---------------------------------------------------------------- the JPEG encoder */
struct ijpege_param {
	int r00, r04, r08, r0c, r10;
	int width, height;		/* 14 */
	int csp;			/* 1c 4: NV12 */
	int r20[4];
	uint32_t (*alloc)(int size, int align);	/* 30 */
	void (*free)(uint32_t vaddr);
	uint32_t (*to_phys)(uint32_t);
	uint32_t (*to_virt)(uint32_t);
	int r40;
};
SIZE(struct ijpege_param, 0x44); AT(struct ijpege_param, width, 0x14); AT(struct ijpege_param, alloc, 0x30);
struct ijpege_picture {
	uint32_t type, r04;
	int csp, planes;		/* 08 */
	int stride[4], lines[4];	/* 10 */
	uint32_t r30[4];
	uint32_t plane[4];		/* 40 */
	uint32_t r50[8];
};
SIZE(struct ijpege_picture, 0x70); AT(struct ijpege_picture, plane, 0x40);
struct ijpege_nal { uint32_t size; uint8_t *data; };
struct ijpege_ql { uint8_t user, r01[7]; uint8_t table[128]; };
struct ijpege {
	uint8_t r000[0x84];
	uint8_t *core;			/* 084 what goes to /dev/soc_vpu */
	uint8_t r088[0x230];
	uint8_t *out;			/* 2b8 */
};
AT(struct ijpege, core, 0x84); AT(struct ijpege, out, 0x2b8);
enum { CORE_SOURCE = 0x3130, FROM_ISP = 3 };
void ijpege_param_default(struct ijpege_param *);
struct ijpege *ijpege_init(const struct ijpege_param *);
void ijpege_deinit(struct ijpege *);
int ijpege_encode(struct ijpege *, struct ijpege_nal **, int *nr, const struct ijpege_picture *, struct ijpege_picture *out);
int ijpege_set_param(struct ijpege *, int what, const struct ijpege_ql *);
int ijpege_get_param(struct ijpege *, int what, struct ijpege_ql *);

/* ---------------------------------------------------------------- its memory, one piece for all channels */
struct imp_alloc alloc_ivpu;
sem_t ivpu_sem;			/* the core: taken and given by the JPEG encoder */
uint32_t ivpu_size = 0x1fa400;
uint8_t ivpu_flag;		/* it exists */

int ivpu_alloc(void)
{
	memset(&alloc_ivpu, 0, sizeof alloc_ivpu);
	if (IMP_Alloc(&alloc_ivpu, ivpu_size, "ivpuBs") < 0) {
		LOGE(TAG, "alloc ivpuBs(%d) error\n", ivpu_size);
		return -1;
	}
	sem_init(&ivpu_sem, 0, 1);
	LOGD(TAG, "IMP_Alloc ivpu %p (%d)\n", (void *)(uintptr_t)alloc_ivpu.vaddr, ivpu_size);
	ivpu_flag = 1;
	return 0;
}

void ivpu_free(void)
{
	ivpu_flag = 0;
	sem_destroy(&ivpu_sem);
	IMP_Free(&alloc_ivpu, alloc_ivpu.vaddr);
}

int IMP_Encoder_SetIvpuBsSize(uint32_t size)
{
	if (!size) {
		LOGE(TAG, "avpuBsSize error\n");
		return E_ARG;
	}
	if (ivpu_flag) {
		LOGE(TAG, "you must call it before IMP_System_Init\n");
		return E_NOTSUP;
	}
	ivpu_size = size;
	return 0;
}

/* ---------------------------------------------------------------- a channel */
struct ivpu {
	struct ijpege *jpeg;
	struct ijpege_picture pic;
	pthread_t thread;
	sem_t work;			/* pictures from the ISP */
	int stop;
};

static struct ijpege *open_jpeg(int width, int height, struct ijpege_picture *pic)
{
	struct ijpege_param p;

	ijpege_param_default(&p);
	p.r00 = 1;
	p.r04 = 0;
	p.r08 = 1;
	p.width = width;
	p.height = height;
	p.csp = 4;
	p.alloc = video_vbm_malloc;
	p.free = video_vbm_free;
	p.to_phys = video_vbm_virt_to_phys;
	p.to_virt = video_vbm_phys_to_virt;
	memset(pic, 0, sizeof *pic);
	pic->csp = p.csp;
	pic->planes = 2;
	pic->stride[0] = pic->stride[1] = (width + 15) & ~15;
	pic->lines[0] = (height + 15) & ~15;
	pic->lines[1] = pic->lines[0] / 2;
	return ijpege_init(&p);
}

/* 0, or -1 when the core did not deliver */
static int encode(struct enc_channel *c, struct enc_slot *s, int64_t timestamp)
{
	uint8_t *out = c->copies + (s - c->slots) * c->copy_size;
	struct ijpege_picture rec;
	struct ijpege_nal *nal = NULL;
	int nr, ok;

	c->ivpu->jpeg->out = out;
	ijpege_encode(c->ivpu->jpeg, &nal, &nr, &c->ivpu->pic, &rec);
	ok = nal && nal->size <= c->cfg.stream_size;
	if (nal && !ok)
		LOGE(TAG, "Stream size=%d is out of encoder buffer size=%d", nal->size, c->cfg.stream_size);
	memset(s, 0, offsetof(struct enc_slot, state));
	if (ok) {
		s->vaddr = (uintptr_t)out;
		s->size = nal->size;
		s->nr_packs = 1;
		s->pack[0].length = nal->size;
		s->pack[0].timestamp = timestamp;
		s->pack[0].frameEnd = 1;
	}
	return ok ? 0 : -1;
}

static void finish(struct enc_channel *c, struct enc_slot *s, int ok)
{
	if (ok) {
		enc_deliver(c, s, s->size);
		pthread_mutex_lock(&c->lock);
		c->stat.leftStreamFrames = c->ready;	/* here with this one */
		pthread_mutex_unlock(&c->lock);
	} else {
		enc_slot_free(c, s);
	}
	pthread_mutex_lock(&c->lock);
	c->seq += !ok;
	c->encoded++;
	c->stat.work_done = 1;
	pthread_cond_broadcast(&c->coded);
	pthread_mutex_unlock(&c->lock);
}

static struct enc_slot *begin(struct enc_channel *c)
{
	struct enc_slot *s = enc_slot_take(c);

	if (!s) {
		LOG_DROP("get_empty_framestream_noblock(%d) failed\n", c->index);
		return NULL;
	}
	pthread_mutex_lock(&c->lock);
	c->frames_in++;
	c->stat.work_done = 0;
	pthread_mutex_unlock(&c->lock);
	return s;
}

static void *direct_thread(void *arg)
{
	struct enc_channel *c = arg;
	struct enc_slot *s;
	uint32_t status;
	int ok;

	for (;;) {
		while (sem_wait(&c->ivpu->work) < 0)
			;
		if (c->ivpu->stop)
			return NULL;
		s = begin(c);
		if (!s)
			continue;
		ok = encode(c, s, 0) == 0;
		status = 0;
		read_reg_32(0x13200094, &status);
		if (status & 0xc0000000) {
			LOGD(TAG, "v1 frame%d is bad\n", c->seq);
			ok = 0;
		}
		finish(c, s, ok);
	}
}

/* 0 or the error for the caller, as open_t41() */
int ivpu_open(struct enc_channel *c)
{
	const IMPEncoderEncAttr *a = &c->attr.encAttr;
	struct ivpu *v;

	if (!JPEG(c)) {
		LOGE(TAG, "Channel init: Unknow payload type %d\n", (unsigned)a->eProfile >> 24);
		return -1;
	}
	v = c->ivpu = calloc(1, sizeof *c->ivpu);
	if (!v)
		return -1;
	sem_init(&v->work, 0, 0);
	v->jpeg = open_jpeg(c->attr.bEnableIvdc && DIRECT(c) ? (a->uWidth + 31) & ~31 : a->uWidth, a->uHeight, &v->pic);
	if (!v->jpeg) {
		LOGE(TAG, "JPEG Encoder open failed\n");
		return E(0x8000);
	}
	if (pthread_create(&v->thread, NULL, direct_thread, c)) {
		LOGE(TAG, "pthread_create jpeg_frame_thread failed\n");
		v->thread = 0;
		return -1;
	}
	return 0;
}

void ivpu_close(struct enc_channel *c)
{
	struct ivpu *v = c->ivpu;

	if (!v)
		return;
	if (v->thread) {
		v->stop = 1;
		sem_post(&v->work);
		pthread_join(v->thread, NULL);
	}
	if (v->jpeg)
		ijpege_deinit(v->jpeg);
	sem_destroy(&v->work);
	free(v);
}

static int is_busy(void)
{
	uint32_t status = 0;

	read_reg_32(0x133000a4, &status);
	return status & 1;
}

int ivpu_feed(struct enc_channel *c, struct group *g, struct chip_frame *f)
{
	const IMPEncoderFrmRate *out = &c->attr.rcAttr.outFrmRate;
	struct ivpu *v = c->ivpu;
	struct enc_slot *s;
	int empty, full;

	if (out->frmRateNum && out->frmRateDen && !enc_is_wanted(c, f)) {
		LOG_DROP("[%s]encoder_get_fps_mask is zero\n", g->module->name);
		return 0;
	}
	if (is_busy()) {
		LOGE(TAG, "Chn %d Radix_Jpeg is working!\n", c->index);
		printf("Chn %d Radix_Jpeg is working!\n", c->index);
		return -1;
	}
	if (IS_DIRECT(f)) {
		*(uint32_t *)(v->jpeg->core + CORE_SOURCE) = FROM_ISP;
		v->pic.plane[0] = f->direct_paddr;
		v->pic.plane[1] = f->direct_paddr | 0x1000000;
		sem_post(&v->work);
		return 0;
	}
	v->pic.plane[0] = f->vaddr;
	v->pic.plane[1] = f->vaddr + ((f->width + 31) & ~31) * ((f->height + 15) & ~15);
	s = begin(c);
	if (!s)
		return -1;
	finish(c, s, encode(c, s, f->timestamp) == 0);
	sem_getvalue(&g->module->empty, &empty);
	sem_getvalue(&g->module->full, &full);
	pthread_mutex_lock(&c->lock);
	c->stat.leftPics = QUEUE_LEN - empty > full ? QUEUE_LEN - empty : full;
	pthread_mutex_unlock(&c->lock);
	return 0;
}

/* ---------------------------------------------------------------- without a channel */
int IMP_Encoder_InputJpege(uint8_t *src, uint8_t *dst, int width, int height, int q, int *length)
{
	struct ijpege_picture pic, rec;
	struct ijpege_nal *nal = NULL;
	struct ijpege *j;
	int nr;

	if (width % 32 || height % 8) {
		printf("width=%d must be multiples of 32 and height=%d must be multiples of 8\n", width, height);
		LOGE(TAG, "%s: width=%d must be multiples of 32 and height=%d must be multiples of 8\n", __func__, width, height);
		return -1;
	}
	j = open_jpeg(width, height, &pic);
	if (!j) {
		LOGE(TAG, "JPEG Encoder open failed\n");
		return E(0x8000);
	}
	pic.type = 0x4000000;
	pic.plane[0] = (uintptr_t)src;
	pic.plane[1] = (uintptr_t)src + width * height;
	j->out = dst;
	while (is_busy()) {
		LOGD(TAG, "Jpeg is working!\n");
		usleep(10000);
	}
	ijpege_encode(j, &nal, &nr, &pic, &rec);
	if (nal)
		*length = nal->size;
	ijpege_deinit(j);
	return nal ? 0 : -1;
}

/* ---------------------------------------------------------------- quantisation tables */
/* The original takes the pointer of a channel that is not there or belongs to the other core. */
static struct enc_channel *jpeg_get(int n, const char *what)
{
	struct enc_channel *c = enc_chn_get(n, what);

	if (c && c->ivpu)
		return c;
	if (c) {
		chn_put(c);
		LOGE(TAG, "%s: Encoder Channel%d is not one of the JPEG core\n", what, n);
	}
	return NULL;
}

static int check_ql(int n, const void *ql)
{
	if (n < 0 || n >= NR_ENC_CHN) {
		LOGE(TAG, "Invalid Channel Num:%d\n", n);
		return E_CHN;
	}
	if (!ql) {
		LOGE(TAG, "pstJpegeQl is null\n");
		return E_NULL;
	}
	return 0;
}

int IMP_Encoder_SetJpegeQl(int n, const IMPEncoderJpegeQl *ql)
{
	struct enc_channel *c;
	struct ijpege_ql p = { 0 };
	int r = check_ql(n, ql);

	if (r)
		return r;
	c = jpeg_get(n, __func__);
	if (!c)
		return E_NOTSUP;
	p.user = ql->user_ql_en;
	memcpy(p.table, ql->qmem_table, sizeof p.table);
	r = ijpege_set_param(c->ivpu->jpeg, 0, &p);
	if (r)
		LOGE(TAG, "ijpege set ql param failed, encchn:%d\n", n);
	chn_put(c);
	return r ? E_NOTSUP : 0;
}

int IMP_Encoder_GetJpegeQl(int n, IMPEncoderJpegeQl *ql)
{
	struct enc_channel *c;
	struct ijpege_ql p = { 0 };
	int r = check_ql(n, ql);

	if (r)
		return r;
	memset(ql, 0, sizeof *ql);
	c = jpeg_get(n, __func__);
	if (!c)
		return E_NOTSUP;
	r = ijpege_get_param(c->ivpu->jpeg, 0, &p);
	if (r) {
		LOGE(TAG, "ijpege get ql param failed, encchn:%d\n", n);
	} else {
		ql->user_ql_en = p.user;
		memcpy(ql->qmem_table, p.table, sizeof p.table);
	}
	chn_put(c);
	return r ? E_NOTSUP : 0;
}
#endif
