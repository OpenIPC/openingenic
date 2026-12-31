/* SPDX-License-Identifier: MIT */
/*
 * The JPEG decoder of the video unit, /dev/soc_vpu.  The driver takes a list of register writes and answers when the
 * picture is done; the unit writes it as macroblocks, which are put in order here.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "decoder.h"
#include "jpegd.h"

#define DEV "/dev/soc_vpu"

enum { NODE_MDELAY = 2, NODE_UNIT = 4, NODE_CODEC = 5, NODE_PHASE = 6, NODE_LEN = 8, NODE_LIST = 9, NODE_THREAD = 10 };
#ifdef CHIP_T23
#define NODE_WORDS 15			/* the last one is the encoder's frame type */
#else
#define NODE_WORDS 14
#endif
#define VPU_IOCTL(nr) _IOC(_IOC_READ | _IOC_WRITE, 'c', nr, NODE_WORDS * 4)
#define VPU_REQUEST VPU_IOCTL(0)
#define VPU_RELEASE VPU_IOCTL(1)
#define VPU_RUN VPU_IOCTL(2)
#define CODEC_JPEG_DECODE 0x10001
#define PHASE_CLOSE 2

/* which video unit the driver shall take */
#if defined CHIP_T10 || defined CHIP_T20
#define UNIT 0xffffffff			/* any */
#elif defined CHIP_T23
#define UNIT 0
#else
#define UNIT 0x2000001
#endif

enum {
	REG_SCH = 0xc0000, REG_CTRL = 0xe0000, REG_INFO = 0xe0004, REG_BITS = 0xe0008, REG_STREAM = 0xe000c, REG_LUMA = 0xe0010,
	REG_CHROMA = 0xe0014, REG_NR_MBS = 0xe0028, REG_RESTART = 0xe002c, REG_COMP = 0xe0030,
	RAM_OFFSET = 0xe1200, RAM_MIN_CODE = 0xe1300, RAM_QUANT = 0xe1400, RAM_SYMBOL = 0xe1800,
};
#define LIST_SIZE 0x5000

void jpegd_error(const char *module, const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "%s[%s]: ", module, "error");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}
#define ERR(...) jpegd_error("ijpegd", __VA_ARGS__)
#define HW_ERR(...) jpegd_error("hwicodec", __VA_ARGS__)

/* ------------------------------ the picture ------------------------------ */
/*
 * Macroblocks follow each other: 256 bytes of luma; for chroma 8 lines of 8 bytes U, 8 bytes V.  A row of them has
 * (width + 15) / 16; of the last column and the last row only what belongs to the picture is copied.
 * The original leaves out the last row and column and takes the width as the length of a row, so 1920x1080 lacks 8 lines
 * and widths that are no multiple of 16 come out skewed.  The picture has width * height * 3 / 2 bytes, so of an odd
 * height the last chroma line is left out, and of an odd width the last V.
 */
static void copy_picture(uint8_t *out, const uint8_t *luma, const uint8_t *chroma, int width, int height)
{
	uint8_t *uv = out + width * height;
	int columns = ALIGN_UP(width, 16) / 16, x, y, i;

	for (y = 0; y < height; y++) {
		const uint8_t *s = luma + y / 16 * columns * 256 + y % 16 * 16;

		for (x = 0; x + 16 <= width; x += 16, s += 256)
			memcpy(out + x, s, 16);
		memcpy(out + x, s, width - x);
		out += width;
	}
	for (y = 0; y < height / 2; y++) {
		const uint8_t *s = chroma + y / 8 * columns * 128 + y % 8 * 16;

		for (x = 0; x + 16 <= width; x += 16, s += 128)
			for (i = 0; i < 8; i++) {
				uv[x + i * 2] = s[i];
				uv[x + i * 2 + 1] = s[i + 8];
			}
		for (i = 0; x + i < width; i++)
			uv[x + i] = s[i / 2 + i % 2 * 8];
		uv += width;
	}
}

/* ------------------------------ registers ------------------------------ */
static uint32_t *put(uint32_t *p, uint32_t reg, uint32_t value)
{
	p[0] = value;
	p[1] = 1u << 31 | reg;
	return p + 2;
}

static uint32_t *put_table(uint32_t *p, uint32_t reg, const uint32_t *v, int n)
{
	for (; n--; reg += 4)
		p = put(p, reg, *v++);
	return p;
}

/* 16 numbers of 1, 2 ... 7, 8, 8 ... bits, the first one on top */
static uint32_t *put_min_codes(uint32_t *p, uint32_t reg, const uint32_t *c)
{
	uint64_t top = 0;
	uint32_t v[4] = { 0 };
	int i;

	for (i = 0; i < 8; i++)
		top = top << (i + 1) | (c[i] & ((2u << i) - 1));
	for (i = 8; i < 16; i++)
		v[i < 12] = v[i < 12] << 8 | (c[i] & 0xff);
	v[2] = top;
	v[3] = top >> 32;
	return put_table(p, reg, v, 4);
}

static void make_list(struct jpegd *d)
{
	const struct jpeg_tables *t = &d->tables;
	uint32_t *p = d->list;
	int i;

	p = put(p, REG_SCH, 0);
	p = put(p, REG_INFO, 1);
	for (i = 0; i < 4; i++)
		p = put_min_codes(p, RAM_MIN_CODE + i * 16, t->min_code[i]);
	p = put_table(p, RAM_OFFSET, t->offset[0], 64);
	p = put_table(p, RAM_SYMBOL, t->symbol, 336);
	p = put_table(p, RAM_QUANT, t->quant[0], 256);
	p = put(p, REG_BITS, 0);
	p = put(p, REG_STREAM, video_vbm_virt_to_phys(ALIGN_UP(alloc_vpu_bs.vaddr, 256)));
	p = put(p, REG_LUMA, video_vbm_virt_to_phys(d->luma));
	p = put(p, REG_CHROMA, video_vbm_virt_to_phys(d->chroma));
	p = put(p, REG_NR_MBS, t->nr_mbs);
	p = put(p, REG_RESTART, t->restart);
	p = put_table(p, REG_COMP, t->comp, 4);
	p = put(p, REG_INFO, 0xa0009 | (t->head & 4) | (t->head & 3) << 4);
	p = put(p, REG_CTRL, 7);
	p[-1] |= 1u << 30;		/* the last one */
}

/* ------------------------------ */
static int unit_open(struct jpegd *d, int width, int height)
{
	uint32_t *n = d->node;
	int w = ALIGN_UP(width, 16), h = ALIGN_UP(height, 16), luma, spare, size;

	d->fd = open(DEV, O_RDWR | O_DSYNC | O_CLOEXEC);
	if (d->fd < 0) {
		HW_ERR("open %s failed\n", DEV);
		return -1;
	}
	n[NODE_MDELAY] = 20000;
	n[NODE_CODEC] = CODEC_JPEG_DECODE;
	n[NODE_THREAD] = -1;
	if (ioctl(d->fd, VPU_REQUEST, n) < 0) {
		HW_ERR("request channel failed\n");
		goto close;
	}
	/* The original also reserves room for a stream between the picture and the list and never uses it. */
	luma = ALIGN_UP(w * (h + 16) + 0x500, 256);
	spare = ALIGN_UP(w * h + 256, 256);
	size = luma * 3 / 2 + 32 + spare + LIST_SIZE;	/* the list needs much less */
	d->mem = VBM_MALLOC(size, 256);
	if (!d->mem) {
		HW_ERR("malloc buf_base size:%d failed\n", size);
		HW_ERR("init bpool failed\n");
		goto release;
	}
	d->luma = d->mem;
	d->chroma = d->mem + luma;
	d->list = (uint32_t *)(uintptr_t)(d->mem + ALIGN_UP(luma * 3 / 2, 256) + spare);
	d->max_mbs = w * h / 256;
	d->size = w * h * 3 / 2;
	n[NODE_LIST] = video_vbm_virt_to_phys((uintptr_t)d->list);
	return 0;
release:
	n[NODE_PHASE] = PHASE_CLOSE;
	ioctl(d->fd, VPU_RELEASE, n);
close:
	close(d->fd);
	return -1;
}

static void unit_close(struct jpegd *d)
{
	VBM_FREE(d->mem);
	d->node[NODE_PHASE] = PHASE_CLOSE;
	ioctl(d->fd, VPU_RELEASE, d->node);
	close(d->fd);
}

struct jpegd *jpegd_open(int csp, int width, int height)
{
	struct jpegd *d = calloc(1, sizeof *d);

	if (!d) {
		ERR("malloc ijpegd_t var h failed:%s\n", strerror(errno));
		return NULL;
	}
	if (csp != CSP_NV12) {
		ERR("invalid final decode color space:%d (only support NV12 or T420)\n", csp);
		goto invalid;
	}
	if (width < 256 || height < 16) {
		ERR("too small width=%d,height=%d\n", width, height);
		goto invalid;
	}
	if (unit_open(d, width, height) < 0) {
		HW_ERR("init failed\n");
		ERR("hwicodec_init failed\n");
		ERR("icodec_init failed\n");
		goto free;
	}
	if (!alloc_vpu_bs.vaddr) {	/* no EncoderInit() before */
		ERR("vbinfo.vb.bs checkout failed\n");
		ERR("vbinfo_check failed\n");
		ERR("icodec_get_vbinfo failed\n");
		unit_close(d);
		goto free;
	}
	return d;
invalid:
	ERR("ijpegd_validate_parameters failed\n");
free:
	free(d);
	return NULL;
}

void jpegd_close(struct jpegd *d)
{
	unit_close(d);
	free(d);
}

int jpegd_decode(struct jpegd *d, const uint8_t *in, int len, uint8_t *out, uint32_t *width, uint32_t *height)
{
	uint32_t stream = ALIGN_UP(alloc_vpu_bs.vaddr, 256), room = alloc_vpu_bs.vaddr + alloc_vpu_bs.size - stream;

	if (!len) {
		ERR("%s is NULL\n", "pnal_in->i_payload");
		return -1;
	}
	/* after EncoderExit(), which the original's IMP_System_Exit() calls first; the size stays as it was */
	if (!alloc_vpu_bs.vaddr) {
		ERR("vbinfo.vb.bs checkout failed\n");
		return -1;
	}
	if (jpegd_read_header(d, in, len, (uint8_t *)(uintptr_t)stream, room) < 0) {
		ERR("broken or unknown JPEG stream of %d bytes\n", len);
		return -1;
	}
	/* 65535x65535 does not fit an int */
	if ((int64_t)d->width * d->height * 3 / 2 > d->size) {
		ERR("pic_out->size=%d, h->dst_w*h->dst_h*3/2=%lld failed\n", d->size, (long long)d->width * d->height * 3 / 2);
		return -1;
	}
	/* small enough, but of another shape: the unit would write behind its picture */
	if (d->tables.nr_mbs >= d->max_mbs) {
		ERR("%dx%d needs more macroblocks than the channel has\n", d->width, d->height);
		return -1;
	}
	*width = d->width;
	*height = d->height;
	make_list(d);
	d->node[NODE_UNIT] = UNIT;
	if (ioctl(d->fd, VPU_RUN, d->node) < 0) {
		HW_ERR("vpu channel run failed\n");
		ERR("ijpegd_icodec_dec failed\n");
		return -1;
	}
	copy_picture(out, (uint8_t *)(uintptr_t)d->luma, (uint8_t *)(uintptr_t)d->chroma, d->width, d->height);
	return 0;
}
