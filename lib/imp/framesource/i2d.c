/* SPDX-License-Identifier: MIT
 * Frame source of T40 and T41: the 2D unit (/dev/i2d) turns or mirrors each picture into a frame of a
 * second pool.  The ISP's frame goes back at once; the turned one goes on in its place. */
#include "framesource.h"
#ifdef T4X
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define ALIGN_TO(x, a) (((x) + (a) - 1) / (a) * (a))

static int quarter_turn(const IMPFSI2DAttr *a) { return a->rotate_enable && (a->rotate_angle == 90 || a->rotate_angle == 270); }

int i2d_open(struct fs_state *s)
{
	for (int i = 0; (s->i2d_fd = open("/dev/i2d", O_RDWR | O_CLOEXEC, 0)) < 0; i++) {
		if (i == 256) {
			ERR("Failed to open i2d:%s\n", strerror(errno));
			return -1;
		}
		puts("open i2d err,wait......");
		usleep(10000);
	}
	return 0;
}

/* nobody uses the frame any more */
static int i2d_release_frame(struct vbm_frame *f, void *priv)
{
	struct fs_chn *c = &fs->chn[f->pool];
	struct fs_state *s = &fs_state[f->pool];
	struct frame_list *l = &c->i2d_free;
	struct frame_node *n;

	pthread_mutex_lock(&l->lock);
	if ((n = s->i2d_spare)) {
		s->i2d_spare = n->next;
		*n = (struct frame_node){ l, l->last, NULL, f };
		if (l->last) l->last->next = n;
		else l->first = n;
		l->last = n;
		if (!++c->i2d_count[0]) c->i2d_count[1]++;
		pthread_cond_signal(&s->i2d_ready);
	}
	pthread_mutex_unlock(&l->lock);
	return 0;
}

static int no_get(struct vbm_frame *f, void *priv) { return -1; }

int i2d_create(struct fs_chn *c, struct fs_state *s, const struct vbm_format *v)
{
	struct vbm_ops ops = { no_get, i2d_release_frame };
	struct vbm_format turned = *v;

	if (quarter_turn(&s->i2d)) {
		turned.width = v->height;
		turned.height = v->width;
	}
	s->i2d_fmt = c->attr.a.pixFmt;
	return VBMCreateI2dPool(c->index, &turned, &ops, fs);
}

static void free_nodes(struct frame_node *n)
{
	while (n) {
		struct frame_node *next = n->next;

		free(n);
		n = next;
	}
}

/* Turned pictures may still be with the encoder or the application: wait for them as long as
 * VBMFlushFrame() does for the ISP's frames.  The original takes them away. */
void i2d_flush(struct fs_chn *c, struct fs_state *s)
{
	struct frame_list *l = &c->i2d_free;
	int used = 1;

	for (int i = 0; used && i < 1000; i++) {
		pthread_mutex_lock(&l->lock);
		used = s->i2d_spare != NULL;
		pthread_mutex_unlock(&l->lock);
		if (used) usleep(10000);
	}
	if (used) LOGW(TAG, "[chn%d] frames of the 2D unit are still in use\n", c->index);
}

void i2d_destroy(struct fs_chn *c, struct fs_state *s)
{
	struct frame_list *l = &c->i2d_free;

	VBMDestroyI2dPool(c->index);
	pthread_mutex_lock(&l->lock);
	free_nodes(l->first);
	free_nodes(s->i2d_spare);
	l->first = l->last = s->i2d_spare = NULL;
	pthread_mutex_unlock(&l->lock);
}

/* The pool has pictures of one shape: what changes it has to wait until the channel is enabled again. */
void i2d_change(struct fs_state *s, const IMPFSI2DAttr *a)
{
	int old = s->i2d.i2d_enable == 1 && quarter_turn(&s->i2d), new = a->i2d_enable == 1 && quarter_turn(a);

	if (s->i2d_pool && old == new) s->i2d = *a;
}

/* a free frame of the second pool, or NULL after two seconds */
static struct vbm_frame *take_frame(struct fs_chn *c, struct fs_state *s)
{
	struct frame_list *l = &c->i2d_free;
	struct vbm_frame *f = NULL;
	struct frame_node *n;
	int r = 0;

	pthread_mutex_lock(&l->lock);
	if (!l->first) {
		struct timespec end = fs_deadline(2);

		LOGW(TAG, "[%s][%d]i2d dst is not ready ,wait some time\n", "i2d_framesource_group_dataupdate_left", __LINE__);
		while (!l->first && !r) r = pthread_cond_timedwait(&s->i2d_ready, &l->lock, &end);
	}
	if ((n = l->first)) {
		l->first = n->next;
		if (n->next) n->next->prev = NULL;
		else l->last = NULL;
		f = n->frame;
		n->next = s->i2d_spare;
		s->i2d_spare = n;
	}
	pthread_mutex_unlock(&l->lock);
	return f;
}

static void give_back(struct vbm_frame *f)
{
	VBMLockFrame(f);
	VBMUnLockFrame(f);
}

static void copy_info(struct fs_frame *d, const struct fs_frame *f)
{
	d->timestamp = f->timestamp;
#ifdef CHIP_T41
	memcpy(d->fps, f->fps, offsetof(struct fs_frame, priv) - offsetof(struct fs_frame, fps));
	memcpy(&d->type, &f->type, sizeof *d - offsetof(struct fs_frame, type));
#endif
}

#ifdef CHIP_T41
static void set_strides(const struct fs_chn *c, const struct fs_frame *f, const struct vbm_frame *dst, struct i2d_arg *arg)
{
	int w = 32, h = 16;

	if (c->align.enable) {			/* 0 when the application asked for something unknown */
		if (f->width_align) w = f->width_align;
		if (f->height_align) h = f->height_align;
	}
	arg->src_stride[0] = arg->src_stride[1] = ALIGN_TO(f->width, w);
	arg->dst_stride[0] = arg->dst_stride[1] = ALIGN_TO(dst->width, w);
	arg->height_align = h;
}
#endif

/* Turns *f and puts the result in its place.  Negative: there is none, *f went back to the ISP. */
int i2d_run(struct fs_chn *c, struct fs_state *s, struct vbm_frame **f)
{
	struct vbm_frame *src = *f, *dst = NULL;
	struct i2d_arg arg;
	IMPFSI2DAttr a;

	pthread_mutex_lock(&s->lock);
	a = s->i2d;
	pthread_mutex_unlock(&s->lock);
	if (a.i2d_enable != 1) return 0;
	if (src->width & 7 || src->height & 7) {
		ERR("[%s][%d]param err, for encode's requirement I2D need frame w/h 8 align,(%d,%d)\n", "i2d_framesource_group_dataupdate_left", __LINE__, src->width, src->height);
		goto err;
	}
	if (!(dst = take_frame(c, s))) goto err;

	copy_info(own(dst), own(src));
	arg = (struct i2d_arg){ .width = src->width, .height = src->height, .pixfmt = s->i2d_fmt,
		.rotate = a.rotate_enable, .angle = a.rotate_enable ? a.rotate_angle : 0,
		.flip = a.flip_enable, .mirror = a.mirr_enable, .src = src->paddr, .dst = dst->paddr };
#ifdef CHIP_T41
	set_strides(c, own(src), dst, &arg);
#endif
	if (ioctl(s->i2d_fd, I2D_RUN, &arg) < 0) {	/* the original closes the file, and no picture comes any more */
		ERR("i2d ioctl test error\n");
		goto err;
	}
	give_back(src);
	*f = dst;
	return 0;
err:
	ERR("i2d_del error\n");
	if (dst) give_back(dst);
	give_back(src);
	return -1;
}
#endif
