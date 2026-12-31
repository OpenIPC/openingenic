/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "helix_hdr.h"
#include "helix_list.h"
#include "vpu.h"

#define WORK_SIZE	0x5000
#ifdef H264E_T20
enum { CSP_LOW = 0, CSP_T420 = 3 };
#else
enum { CSP_LOW = 1, CSP_T420 = 6 };
#endif
#define RAW_NV12	8
#ifdef H264E_T20
#define RAW_T420	0
#else
#define RAW_T420	12
#endif
#ifdef CHIP_T23
#define CHIP_LAST	5
#elif defined CHIP_T30
#define CHIP_LAST	3
#else
#define CHIP_LAST	4
#endif
#define TAIL_SIZE	2

struct jpeg_enc {
	struct ijpege_param par;
	struct vpu vpu;
	uint32_t work;			/* the list */
	uint32_t quant_words[256];
	uint8_t *own;			/* T21: stream */
	int own_size;
	struct ijpege_nal nal;

	pthread_mutex_t lock;
	struct ijpege_ql want;
	int enabled;			/* the client's table, for the last picture */
};

static void __attribute__((format(printf, 3, 4))) jlog(const struct jpeg_enc *h, int level, const char *fmt, ...)
{
	enc_log_fn *log = h ? (enc_log_fn *)h->par.log : enc_log_default;
	va_list ap;

	if (!log || (h && level > h->par.log_level))
		return;
	va_start(ap, fmt);
	log(h ? h->par.name : "ijpege", level, fmt, ap);
	va_end(ap);
}

void ijpege_param_default(struct ijpege_param *p)
{
	*p = (struct ijpege_param) {
		.chip = 1, .r0c = 1, .r10 = 1, .r18 = -1,
		.width = 1280, .height = 720, .csp = H264E_CSP_NV12,
		.log = enc_log_default, .name = "ijpege", .log_level = LOG_INFO,
	};
}

static int check(const struct jpeg_enc *h)
{
	const struct ijpege_param *p = &h->par;

	if ((unsigned)p->chip > CHIP_LAST) {
		jlog(h, LOG_ERROR, "unsupported soc:%d\n", p->chip);
		return -1;
	}
	if (p->width < 256 || p->width % 16 || p->height < 16 || p->height % 2) {
		jlog(h, LOG_ERROR, "invalid width x height (%dx%d)\n", p->width, p->height);
		return -1;
	}
	if (p->csp != H264E_CSP_NV12 && p->csp != CSP_T420) {
		jlog(h, LOG_ERROR, "invalid final encode color space:%d (only support NV12 or T420)\n", p->csp);
		return -1;
	}
	if (!p->malloc || !p->free || !p->virt_to_phys || !p->phys_to_virt) {
		jlog(h, LOG_ERROR, "invalidate memory manage func\n");
		return -1;
	}
	return 0;
}

static uint32_t work_malloc(const struct ijpege_param *p)
{
#ifndef CHIP_T23
	return p->malloc(WORK_SIZE, 0x100);
#else
	return p->malloc(p->chn, WORK_SIZE, 0x100);
#endif
}

static void work_free(const struct ijpege_param *p, uint32_t vaddr)
{
#ifndef CHIP_T23
	p->free(vaddr);
#else
	p->free(p->chn, vaddr);
#endif
}

void *ijpege_init(struct ijpege_param *p)
{
	struct jpeg_enc *h = calloc(1, sizeof *h);

	if (!h) {
		jlog(NULL, LOG_ERROR, "malloc ijpege_t var h failed:%s\n", strerror(errno));
		return NULL;
	}
	h->par = *p;
	if (check(h)) {
		jlog(NULL, LOG_ERROR, "ijpege_validate_parameters failed\n");
		goto fail_check;
	}
#ifndef CHIP_T23
	h->own_size = p->width * ((p->height + 15) & ~15) * 3 / 2;
	h->own = malloc(h->own_size);
	if (!h->own) {
		jlog(NULL, LOG_ERROR, "memalign p_bitstream failed\n");
		goto fail_check;
	}
#endif
	if (vpu_open(&h->vpu, VPU_JPEG))
		goto fail_open;
	h->work = work_malloc(p);
	if (!h->work) {
		jlog(NULL, LOG_ERROR, "malloc buf_base size:%d failed\n", WORK_SIZE);
		goto fail_memory;
	}
	if (pthread_mutex_init(&h->lock, NULL)) {
		jlog(h, LOG_ERROR, "pthread_mutex_init failed\n");
		goto fail_lock;
	}
#ifdef CHIP_T30
	memcpy(h->want.table, jpeg_quant_table[0], sizeof h->want.table);	/* the table a client reads before it gave one */
#endif
	return h;

fail_lock:
	work_free(p, h->work);
fail_memory:
	vpu_close(&h->vpu);
fail_open:
	jlog(h, LOG_ERROR, "hwicodec_init failed\n");
	jlog(NULL, LOG_ERROR, "icodec_init failed\n");
	free(h->own);
fail_check:
	free(h);
	return NULL;
}

void ijpege_deinit(void *enc)
{
	struct jpeg_enc *h = enc;

	if (!h)
		return;
	pthread_mutex_destroy(&h->lock);
	work_free(&h->par, h->work);
	vpu_close(&h->vpu);
	free(h->own);
	free(h);
}

static int check_picture(const struct jpeg_enc *h, const struct ijpege_picture *in)
{
	const struct ijpege_param *p = &h->par;
	unsigned w = p->width, lines = (p->height + 15) & ~15;

	if (in->csp < CSP_LOW || in->csp > CSP_T420 || in->csp != p->csp)
#ifdef H264E_OLD
		jlog(h, LOG_ERROR, "Invalid input colorspace\n");
#else
		jlog(h, LOG_ERROR, "%s(%d):Invalid input colorspace:%d\n", "ijpege_update_fenc", in->csp < CSP_LOW || in->csp > CSP_T420 ? 15 : 20, in->csp);
#endif
	else if ((unsigned)in->stride[0] < w || (unsigned)in->stride[1] < w / 2)
		jlog(h, LOG_ERROR, "invalidate input picture stride\n");
	else if (in->csp != CSP_T420 && ((unsigned)in->height[0] < lines || (unsigned)in->height[1] < lines / 2))
		jlog(h, LOG_ERROR, "invalidate input picture lines\n");
	else if ((unsigned)in->quality >= sizeof jpeg_quant_table / sizeof *jpeg_quant_table)
		/* The original reads behind its tables. */
		jlog(h, LOG_ERROR, "invalid quality:%d\n", in->quality);
	else
		return 0;
	jlog(h, LOG_ERROR, "ijpege_update_fenc failed\n");
	return -1;
}

static int run(struct jpeg_enc *h, const struct ijpege_picture *in)
{
	const struct ijpege_param *p = &h->par;
	int direct = vpu_direct(in->plane[0]);
	uint32_t luma = direct ? in->plane[0] : p->virt_to_phys(in->plane[0]);
	uint32_t chroma = direct ? in->plane[1] : p->virt_to_phys(in->plane[1]);
	/* The lines of the picture lie w bytes apart, whatever its strides say. */
	uint32_t w = p->width;
	struct jpeg_picture pic = {
		.quant = h->quant_words,
		.stream = vpu_stream_phys(),
		.format = p->csp == CSP_T420 ? RAW_T420 : RAW_NV12,
		.raw_y = luma, .raw_c = chroma,
		.tile_y = luma, .tile_c = chroma,
		.stride_y = direct ? 0x1000 : w, .stride_c = direct ? 0x1000 : w,
		.mcu_w = w / 16, .mcu_h = (p->height + 15) / 16,
#ifdef CHIP_T23
		.width = w, .height = w,	/* both are the width in the original */
#endif
	};

	pic.last_mcu = pic.mcu_w * pic.mcu_h - 1;
	jpeg_list((uint32_t *)(uintptr_t)h->work, &pic);
	return vpu_run(&h->vpu, p->virt_to_phys(h->work), direct);
}

/* The original never gives T10's unit a client's table, but names it in the header: the colours are wrong. */
static int fixed_quant(const struct jpeg_enc *h)
{
#ifdef H264E_T20
	return h->par.chip == 1;
#else
	(void)h;
	return 0;
#endif
}

int ijpege_encode(void *enc, struct ijpege_nal **nal, int *nr, struct ijpege_picture *in, struct ijpege_picture *out)
{
	struct jpeg_enc *h = enc;
	struct ijpege_ql table;
#ifdef H264E_T20
	uint32_t upper[128];
#endif
	const uint8_t *quant;
	uint8_t *buf;
	int size, len, head;

	(void)out;
	if (!h || !nal || !nr || !in) {
		jlog(h, LOG_ERROR, "%s is NULL\n", !h ? "h" : !nal ? "pp_nal" : !nr ? "pi_nal" : "pic_in");
		return -1;
	}
	*nal = NULL;
	*nr = 0;
	if (check_picture(h, in))
		return -1;
#ifndef CHIP_T23
	buf = h->own;
	size = h->own_size;
#else
	buf = (uint8_t *)(uintptr_t)*in->stream;
	size = in->stream_size;
#endif

	/* One look at the table: the original may write one to the header and give the unit another. */
	pthread_mutex_lock(&h->lock);
	table = h->want;
	h->enabled = table.enable;
	pthread_mutex_unlock(&h->lock);
	if (fixed_quant(h))
		table.enable = 0;
	quant = table.enable ? table.table : jpeg_quant_table[in->quality];
#ifdef H264E_T20
	if (table.enable) {	/* here it has 256 bytes */
		jpeg_quant_words(h->quant_words, table.table + 128);
		memcpy(upper, h->quant_words, sizeof upper);
	}
#endif
	jpeg_quant_words(h->quant_words, quant);
#ifdef H264E_T20
	if (table.enable)
		memcpy(h->quant_words + 128, upper, sizeof upper);
#endif

	head = jpeg_write_header(buf, size, h->par.width, h->par.height, quant);
	if (!head) {
		jlog(h, LOG_ERROR, "Error: i_bitstream size %d is too small to fill the jpeg bitstream %d\n", size, 0);
		return -1;
	}
	if (run(h, in)) {
		jlog(h, LOG_ERROR, "ijpege_icodec_enc failed\n");
		return -1;
	}
	len = h->vpu.node.length;
	if (len < 0 || len >= size - head - TAIL_SIZE - 1 || vpu_stream_length(len) < (size_t)len) {
		vpu_done();
		jlog(h, LOG_ERROR, "Error: i_bitstream size %d is too small to fill the jpeg bitstream %d\n", size, len);
		return -1;
	}
	memcpy(buf + head, vpu_stream(), len);
	vpu_done();
	len += head;
	len += jpeg_write_tail(buf + len, TAIL_SIZE);
	h->nal = (struct ijpege_nal) { .length = len, .vaddr = (uint32_t)(uintptr_t)buf };
	*nal = &h->nal;
	*nr = 1;
	return 0;
}

int ijpege_set_param(void *enc, int what, const struct ijpege_ql *q)
{
	struct jpeg_enc *h = enc;

	if (what) {
		jlog(h, LOG_ERROR, "error param id\n");
		return -1;
	}
	if (q->enable && fixed_quant(h))
		jlog(h, LOG_WARNING, "T10 codes with the table of the quality, not with an own one\n");
	pthread_mutex_lock(&h->lock);
	h->want = *q;
	pthread_mutex_unlock(&h->lock);
	return 0;
}

int ijpege_get_param(void *enc, int what, struct ijpege_ql *q)
{
	struct jpeg_enc *h = enc;

	if (what) {
		jlog(h, LOG_ERROR, "error param id\n");
		return -1;
	}
	pthread_mutex_lock(&h->lock);
	*q = h->want;
#ifndef CHIP_T30
	q->enable = h->enabled;		/* of the last picture */
#endif
	pthread_mutex_unlock(&h->lock);
	return 0;
}
