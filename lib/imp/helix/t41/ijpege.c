/* SPDX-License-Identifier: MIT */
/*
 * JPEG with T41's second core.  The unit is a relative of the one in T10 to T30: headers, tables and the
 * register list come from vpu-old.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "helix_hdr.h"
#include "helix_list.h"
#include "ijpege.h"
#include "imp_int.h"

/* of avpu/api: the unit's stream buffer, one for all, and who may use it */
extern struct imp_alloc alloc_ivpu;
extern sem_t ivpu_sem;

#define DEVICE		"/dev/soc_vpu"
#define VPU_REQUEST	_IOWR('c', 0, struct ijpege_node)
#define VPU_RELEASE	_IOWR('c', 1, struct ijpege_node)
#define VPU_RUN		_IOWR('c', 2, struct ijpege_node)

enum { CODEC_JPEG = 0x10000, UNIT_ANY = -1, PHASE_RELEASE = 2 };
enum { LOG_ERROR, LOG_WARNING, LOG_INFO };

#define LIST_SIZE	0x5000
#define RAW_NV12	8
#define ISP_STRIDE	0x1000		/* of the ISP's line buffer */
#define TAIL_SIZE	2
#define NR_TABLES	(sizeof(jpeg_quant_table) / sizeof(*jpeg_quant_table))

struct ijpege_priv {
	int fd;
	uint32_t list;
	struct ijpege_nal nal;
	pthread_mutex_t lock;
	struct ijpege_ql ql;
};

static void log_default(const char *name, int level, const char *fmt, va_list ap)
{
	static const char *const text[] = { "error", "warning", "info", "debug" };

	fprintf(stderr, "%s[%s]: ", name, level >= 0 && level < 4 ? text[level] : "unknown");
	vfprintf(stderr, fmt, ap);
}

/* h may be NULL */
static void __attribute__((format(printf, 2, 3))) jlog(const struct ijpege *h, const char *fmt, ...)
{
	va_list ap;

	if (h && (h->par.log_level < LOG_ERROR || !h->par.log))
		return;
	va_start(ap, fmt);
	if (h)
		h->par.log(h->par.name, LOG_ERROR, fmt, ap);
	else
		log_default("ijpege", LOG_ERROR, fmt, ap);
	va_end(ap);
}

static void __attribute__((format(printf, 1, 2))) vlog(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	log_default("hwicodec", LOG_ERROR, fmt, ap);
	va_end(ap);
}

/* ---- the unit */

static int core_open(struct ijpege *h)
{
	struct ijpege_node *node = &h->core->node;
	struct ijpege_priv *v = h->priv;

	v->fd = open(DEVICE, O_RDWR | O_DSYNC | O_CLOEXEC);
	if (v->fd < 0) {
		vlog("open %s failed\n", DEVICE);
		return -1;
	}
	node->wait = 20000;
	node->codec = CODEC_JPEG;
	node->thread = -1;
	if (ioctl(v->fd, VPU_REQUEST, node) < 0) {
		vlog("request channel failed\n");
		close(v->fd);
		return -1;
	}
	v->list = h->par.alloc(LIST_SIZE, 0x100);
	if (!v->list) {
		vlog("malloc buf_base size:%d failed\n", LIST_SIZE);
		vlog("init bpool failed\n");
		node->phase = PHASE_RELEASE;
		ioctl(v->fd, VPU_RELEASE, node);
		close(v->fd);
		return -1;
	}
	node->list = h->par.to_phys(v->list);
	return 0;
}

static void core_close(struct ijpege *h)
{
	h->par.free(h->priv->list);
	h->core->node.phase = PHASE_RELEASE;
	ioctl(h->priv->fd, VPU_RELEASE, &h->core->node);
	close(h->priv->fd);
}

/* 0: the stream is in alloc_ivpu, ours until ivpu_sem is given back */
static int core_run(struct ijpege *h, const struct ijpege_picture *pic, const uint8_t *quant)
{
	const struct ijpege_param *p = &h->par;
	struct ijpege_node *node = &h->core->node;
	uint32_t words[256];
	struct jpeg_picture j = {
		.quant = words,
		.stream = alloc_ivpu.paddr,
		.mcu_w = p->width / 16, .mcu_h = (p->height + 15) / 16,
		.width = p->width, .height = p->height,
	};

	jpeg_quant_words(words, quant);
	j.last_mcu = j.mcu_w * j.mcu_h - 1;
	if (p->csp == IJPEGE_T420) {
		j.format = JPEG_FMT_TILED;
		j.tile_y = p->to_phys(pic->plane[0]);
		j.tile_c = p->to_phys(pic->plane[1]);
	} else {
		bool isp = pic->plane[0] >> 31;

		j.format = RAW_NV12;
		j.raw_y = isp ? pic->plane[0] : p->to_phys(pic->plane[0]);
		j.raw_c = isp ? pic->plane[1] : p->to_phys(pic->plane[1]);
		j.stride_y = isp ? ISP_STRIDE : p->exact_stride ? p->width : (p->width + 31) & ~31;
		j.stride_c = j.stride_y;
		/* The original leaves the caller's 3 there, and the driver takes every later picture for one from the ISP. */
		if (!isp)
			node->source = 0;
	}
	jpeg_list((uint32_t *)(uintptr_t)h->priv->list, &j);

	node->unit = UNIT_ANY;
	while (sem_wait(&ivpu_sem) < 0 && errno == EINTR)
		;
	if (ioctl(h->priv->fd, VPU_RUN, node) < 0) {
		/* The original keeps the semaphore, and every later picture waits for ever. */
		sem_post(&ivpu_sem);
		vlog("vpu channel run failed\n");
		return -1;
	}
	return 0;
}

/* ---- an encoder */

void ijpege_param_default(struct ijpege_param *p)
{
	*p = (struct ijpege_param) {
		.r08 = 1, .no_copy = 1, .device = -1,
		.width = 1280, .height = 720, .csp = IJPEGE_NV12,
		.log = log_default, .name = "ijpege", .log_level = LOG_INFO,
	};
}

static int check(const struct ijpege *h)
{
	const struct ijpege_param *p = &h->par;

	if (p->width < 64 || p->width % 16 || p->height < 32 || p->height % 2) {
		jlog(h, "invalid width x height (%dx%d)\n", p->width, p->height);
		return -1;
	}
	if (p->csp != IJPEGE_NV12 && p->csp != IJPEGE_T420) {
		jlog(h, "invalid final encode color space:%d (only support NV12 or T420)\n", p->csp);
		return -1;
	}
	if (!p->alloc || !p->free || !p->to_phys || !p->to_virt) {
		jlog(h, "invalidate memory manage func\n");
		return -1;
	}
	/* The original calls through a null pointer for the first, and reads behind its tables for the last. */
	if ((unsigned)p->chip > 1 || p->mapped || !p->no_copy || (unsigned)p->quality >= NR_TABLES) {
		jlog(h, "unsupported: chip %d, mapped %d, no_copy %d, quality %d\n", p->chip, p->mapped, p->no_copy, p->quality);
		return -1;
	}
	return 0;
}

struct ijpege *ijpege_init(const struct ijpege_param *p)
{
	struct ijpege *h;

	if (!p)
		return NULL;
	h = calloc(1, sizeof(*h));
	if (h) {
		h->core = calloc(1, sizeof(*h->core));
		h->priv = calloc(1, sizeof(*h->priv));
	}
	if (!h || !h->core || !h->priv) {
		jlog(NULL, "malloc ijpege_t var h failed:%s\n", strerror(errno));
		goto fail;
	}
	h->par = *p;
	if (check(h)) {
		jlog(NULL, "ijpege_validate_parameters failed\n");
		goto fail;
	}
	if (p->device > 0) {
		vlog("i_devid:%d is invalidate\n", p->device);
		vlog("validate_parameters failed\n");
		goto fail_core;
	}
	if (core_open(h)) {
		vlog("init failed\n");
		goto fail_core;
	}
	pthread_mutex_init(&h->priv->lock, NULL);
	memcpy(h->priv->ql.table, jpeg_quant_table[p->quality], sizeof(h->priv->ql.table));
	return h;

fail_core:
	jlog(h, "hwicodec_init failed\n");
	jlog(NULL, "icodec_init failed\n");
fail:
	if (h) {
		free(h->core);
		free(h->priv);
	}
	free(h);
	return NULL;
}

void ijpege_deinit(struct ijpege *h)
{
	if (!h)
		return;
	core_close(h);
	pthread_mutex_destroy(&h->priv->lock);
	free(h->core);
	free(h->priv);
	free(h);
}

static int check_picture(const struct ijpege *h, const struct ijpege_picture *pic)
{
	const struct ijpege_param *p = &h->par;
	unsigned w = p->width, lines = (p->height + 15) & ~15;

	if (pic->csp != p->csp)
		jlog(h, "Invalid input colorspace\n");
	else if (pic->stride[0] < w || pic->stride[1] < w / 2)
		jlog(h, "invalidate input picture stride\n");
	else if (p->csp != IJPEGE_T420 && (pic->lines[0] < lines || pic->lines[1] < lines / 2))
		jlog(h, "invalidate input picture lines\n");
	else
		return 0;
	jlog(h, "ijpege_update_fenc failed\n");
	return -1;
}

int ijpege_encode(struct ijpege *h, struct ijpege_nal **nal, int *nr, const struct ijpege_picture *pic, struct ijpege_picture *rec)
{
	uint8_t quant[sizeof(h->priv->ql.table)];
	struct ijpege_priv *v;
	uint32_t len;
	uint8_t *p;

	if (!h || !nal || !nr || !pic || !h->out) {
		jlog(h, "%s is NULL\n", !h ? "h" : !nal ? "pp_nal" : !nr ? "pi_nal" : !pic ? "pic_in" : "out");
		return -1;
	}
	if (check_picture(h, pic))
		return -1;
	*nal = NULL;
	*nr = 0;

	v = h->priv;
	pthread_mutex_lock(&v->lock);
	memcpy(quant, v->ql.user ? v->ql.table : jpeg_quant_table[h->par.quality], sizeof(quant));
	pthread_mutex_unlock(&v->lock);

	p = h->out + jpeg_write_header(h->out, IJPEGE_HEADERS, h->par.width, h->par.height, quant);
	if (core_run(h, pic, quant)) {
		jlog(h, "ijpege_icodec_enc failed\n");
		return -1;
	}
	len = h->core->node.length;
	if (len > alloc_ivpu.size) {
		/* The original copies what lies behind the buffer, and over the end of the caller's. */
		sem_post(&ivpu_sem);
		jlog(h, "stream of %u bytes, the buffer has %u\n", len, alloc_ivpu.size);
		return -1;
	}
	memcpy(p, (const void *)(uintptr_t)alloc_ivpu.vaddr, len);
	sem_post(&ivpu_sem);
	p += len;
	p += jpeg_write_tail(p, TAIL_SIZE);

	v->nal.size = p - h->out;
	v->nal.data = h->out;
	*nal = &v->nal;
	*nr = 1;
	return 0;
}

/* ---- the quantiser table */

static int check_ql(const struct ijpege *h, int what, const struct ijpege_ql *ql)
{
	if (what)
		jlog(h, "error param id\n");
	return h && ql && !what ? 0 : -1;
}

int ijpege_set_param(struct ijpege *h, int what, const struct ijpege_ql *ql)
{
	if (check_ql(h, what, ql))
		return -1;
	pthread_mutex_lock(&h->priv->lock);
	h->priv->ql = *ql;
	pthread_mutex_unlock(&h->priv->lock);
	return 0;
}

int ijpege_get_param(struct ijpege *h, int what, struct ijpege_ql *ql)
{
	if (check_ql(h, what, ql))
		return -1;
	pthread_mutex_lock(&h->priv->lock);
	ql->user = h->priv->ql.user;
	memcpy(ql->table, h->priv->ql.table, sizeof(ql->table));
	pthread_mutex_unlock(&h->priv->lock);
	return 0;
}
