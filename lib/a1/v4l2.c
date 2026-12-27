// SPDX-License-Identifier: MIT
/* The scaler and the JPEG encoder: V4L2 memory-to-memory devices */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <linux/videodev2.h>

#include "dev.h"
#include "frame.h"

#define MAX_NODES	32
#define TIMEOUT_MS	2000

enum { SRC, DST };

struct m2m {
	int fd;
	bool streaming;
	/* of an input frame */
	uint32_t bytes;
};

static const uint32_t m2m_types[] = {
	V4L2_BUF_TYPE_VIDEO_OUTPUT, V4L2_BUF_TYPE_VIDEO_CAPTURE,
};

static int m2m_ioctl(struct m2m *m, unsigned long request, void *arg)
{
	int ret;

	do
		ret = ioctl(m->fd, request, arg);
	while (ret < 0 && errno == EINTR);

	return ret < 0 ? -errno : 0;
}

static int m2m_open(struct m2m *m, const char *driver)
{
	struct v4l2_capability cap;
	char path[32];
	int i;

	for (i = 0; i < MAX_NODES; i++) {
		snprintf(path, sizeof(path), "/dev/video%d", i);
		m->fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		if (m->fd < 0)
			continue;
		if (!m2m_ioctl(m, VIDIOC_QUERYCAP, &cap) &&
		    !strcmp((char *)cap.driver, driver))
			return 0;
		close(m->fd);
	}

	return -ENODEV;
}

static int m2m_stream(struct m2m *m, bool on)
{
	unsigned int i;
	int ret = 0, type;

	if (m->streaming == on)
		return 0;
	for (i = 0; i < 2 && !ret; i++) {
		type = m2m_types[i];
		ret = m2m_ioctl(m, on ? VIDIOC_STREAMON : VIDIOC_STREAMOFF,
				&type);
	}
	m->streaming = on;

	return ret;
}

static int m2m_buffers(struct m2m *m, int dir, uint32_t memory,
		       unsigned int count)
{
	struct v4l2_requestbuffers req = {
		.count = count, .type = m2m_types[dir], .memory = memory,
	};

	return m2m_ioctl(m, VIDIOC_REQBUFS, &req);
}

static int m2m_set_format(struct m2m *m, int dir, struct v4l2_pix_format *pix)
{
	struct v4l2_format f = { .type = m2m_types[dir], .fmt.pix = *pix };
	int ret = m2m_ioctl(m, VIDIOC_S_FMT, &f);

	if (ret)
		return ret;
	if (pix->width && (f.fmt.pix.width != pix->width ||
			   f.fmt.pix.height != pix->height ||
			   f.fmt.pix.pixelformat != pix->pixelformat ||
			   f.fmt.pix.bytesperline != pix->bytesperline))
		return -EINVAL;
	*pix = f.fmt.pix;
	if (dir == SRC)
		m->bytes = pix->sizeimage;

	return 0;
}

static void m2m_frame_format(const struct a1_frame *frame,
			     struct v4l2_pix_format *pix)
{
	*pix = (struct v4l2_pix_format) {
		.width = ALIGN(frame->x + frame->width, 2),
		.height = frame->lines,
		.pixelformat = frame->format == A1_NV12 ? V4L2_PIX_FMT_NV12 :
							  V4L2_PIX_FMT_XBGR32,
		.bytesperline = frame->stride,
		.priv = V4L2_PIX_FMT_PRIV_MAGIC,
		.colorspace = V4L2_COLORSPACE_REC709,
		.ycbcr_enc = frame->flags & A1_FRAME_BT601 ?
			     V4L2_YCBCR_ENC_601 : V4L2_YCBCR_ENC_709,
		.quantization = frame->flags & A1_FRAME_FULL_RANGE ||
				frame->format == A1_XRGB8888 ?
				V4L2_QUANTIZATION_FULL_RANGE :
				V4L2_QUANTIZATION_LIM_RANGE,
	};
}

static int m2m_queue(struct m2m *m, int dir, const struct a1_frame *frame)
{
	struct v4l2_buffer buf = {
		.type = m2m_types[dir], .memory = V4L2_MEMORY_DMABUF,
		.field = V4L2_FIELD_NONE,
	};

	if (frame) {
		buf.m.fd = frame->fd;
		buf.length = frame->size;
		buf.bytesused = dir == SRC ? m->bytes : 0;
	} else {
		buf.memory = V4L2_MEMORY_MMAP;
	}

	return m2m_ioctl(m, VIDIOC_QBUF, &buf);
}

/* bytes written, or a negative errno */
static int m2m_dequeue(struct m2m *m, int dir, uint32_t memory)
{
	struct v4l2_buffer buf = { .type = m2m_types[dir], .memory = memory };
	int ret = m2m_ioctl(m, VIDIOC_DQBUF, &buf);

	if (ret)
		return ret;

	return buf.flags & V4L2_BUF_FLAG_ERROR ? -EIO : (int)buf.bytesused;
}

/* one buffer in, one out; on failure the queues are emptied */
static int m2m_run(struct m2m *m, const struct a1_frame *in,
		   const struct a1_frame *out)
{
	uint32_t memory = out ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP;
	struct pollfd p = { .fd = m->fd, .events = POLLIN };
	int ret, src;

	ret = m2m_queue(m, SRC, in);
	if (!ret)
		ret = m2m_queue(m, DST, out);
	if (!ret)
		ret = m2m_stream(m, true);
	if (ret)
		goto err;
	do
		ret = poll(&p, 1, TIMEOUT_MS);
	while (ret < 0 && errno == EINTR);
	if (ret <= 0) {
		ret = ret ? -errno : -ETIMEDOUT;
		goto err;
	}
	ret = m2m_dequeue(m, DST, memory);
	src = m2m_dequeue(m, SRC, V4L2_MEMORY_DMABUF);
	if (ret >= 0 && src >= 0)
		return ret;
	ret = ret < 0 ? ret : src;

err:
	m->streaming = true;
	m2m_stream(m, false);
	return ret;
}

/* ---- scaler ---- */

struct a1_scaler {
	struct m2m m2m;
	enum a1_format format;
	uint32_t width, height;
	struct frame_pool *pool;
	/* the input it is set up for */
	struct a1_frame in;
	bool ready;
};

int a1_scaler_open(struct a1_scaler **out, enum a1_format format,
		   uint32_t width, uint32_t height, unsigned int frames)
{
	struct a1_scaler *s;
	int ret;

	if (format > A1_XRGB8888 || width < FRAME_MIN || height < FRAME_MIN ||
	    width > FRAME_MAX || height > FRAME_MAX || !frames ||
	    (format == A1_NV12 && (width | height) & 1))
		return -EINVAL;
	s = calloc(1, sizeof(*s));
	if (!s)
		return -ENOMEM;
	s->format = format;
	s->width = width;
	s->height = height;
	s->pool = pool_create(frames);
	if (!s->pool) {
		free(s);
		return -ENOMEM;
	}
	ret = m2m_open(&s->m2m, "scaler-a1");
	if (ret) {
		pool_destroy(s->pool);
		free(s);
		return ret;
	}
	*out = s;

	return 0;
}

void a1_scaler_close(struct a1_scaler *s)
{
	if (!s)
		return;
	close(s->m2m.fd);
	pool_destroy(s->pool);
	free(s);
}

static int scaler_setup(struct a1_scaler *s, const struct a1_frame *in,
			const struct a1_frame *out)
{
	struct v4l2_selection sel = {
		.type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
		.target = V4L2_SEL_TGT_CROP,
		.r = { in->x, in->y, in->width, in->height },
	};
	struct v4l2_pix_format pix;
	int ret;

	s->ready = false;
	m2m_stream(&s->m2m, false);
	m2m_buffers(&s->m2m, SRC, V4L2_MEMORY_DMABUF, 0);
	m2m_buffers(&s->m2m, DST, V4L2_MEMORY_DMABUF, 0);

	m2m_frame_format(in, &pix);
	ret = m2m_set_format(&s->m2m, SRC, &pix);
	if (ret)
		return ret;
	ret = m2m_ioctl(&s->m2m, VIDIOC_S_SELECTION, &sel);
	if (ret)
		return ret;
	if (sel.r.left != (int)in->x || sel.r.top != (int)in->y ||
	    sel.r.width != in->width || sel.r.height != in->height)
		return -EINVAL;
	m2m_frame_format(out, &pix);
	ret = m2m_set_format(&s->m2m, DST, &pix);
	if (!ret)
		ret = m2m_buffers(&s->m2m, SRC, V4L2_MEMORY_DMABUF, 1);
	if (!ret)
		ret = m2m_buffers(&s->m2m, DST, V4L2_MEMORY_DMABUF, 1);
	if (ret)
		return ret;
	s->in = *in;
	s->ready = true;

	return 0;
}

int a1_scaler_run(struct a1_scaler *s, const struct a1_frame *in,
		  struct a1_frame **out)
{
	uint32_t colors = A1_FRAME_BT601 | A1_FRAME_FULL_RANGE;
	struct frame *frame;
	int ret;

	if (s->format == A1_NV12 && in->format != A1_NV12)
		return -EINVAL;
	ret = pool_get(s->pool, s->format, s->width, s->height, &frame);
	if (ret)
		return ret;
	if (!s->ready || in->format != s->in.format ||
	    in->width != s->in.width || in->height != s->in.height ||
	    in->x != s->in.x || in->y != s->in.y ||
	    in->stride != s->in.stride || in->lines != s->in.lines ||
	    (in->flags ^ s->in.flags) & colors)
		ret = scaler_setup(s, in, &frame->pub);
	if (!ret)
		ret = m2m_run(&s->m2m, in, &frame->pub);
	if (ret < 0) {
		a1_frame_put(&frame->pub);
		return ret;
	}
	frame->pub.pts = in->pts;
	frame->pub.flags = s->format == A1_NV12 ? in->flags :
			   (in->flags & ~colors) | A1_FRAME_FULL_RANGE;
	*out = &frame->pub;

	return 0;
}

/* ---- JPEG ---- */

struct a1_jpeg {
	struct m2m m2m;
	uint32_t width, height, stride;
	struct a1_frame *copy;
	void *map;
	size_t map_size;
	bool ready;
};

int a1_jpeg_open(struct a1_jpeg **out)
{
	struct a1_jpeg *j = calloc(1, sizeof(*j));
	int ret;

	if (!j)
		return -ENOMEM;
	ret = m2m_open(&j->m2m, "jpeg-a1");
	if (ret) {
		free(j);
		return ret;
	}
	*out = j;

	return 0;
}

static void jpeg_release(struct a1_jpeg *j)
{
	j->ready = false;
	if (j->map)
		munmap(j->map, j->map_size);
	j->map = NULL;
	m2m_stream(&j->m2m, false);
	m2m_buffers(&j->m2m, SRC, V4L2_MEMORY_DMABUF, 0);
	m2m_buffers(&j->m2m, DST, V4L2_MEMORY_MMAP, 0);
}

void a1_jpeg_close(struct a1_jpeg *j)
{
	if (!j)
		return;
	jpeg_release(j);
	close(j->m2m.fd);
	a1_frame_put(j->copy);
	free(j);
}

static int jpeg_setup(struct a1_jpeg *j, const struct a1_frame *frame)
{
	struct v4l2_buffer buf = {
		.type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
		.memory = V4L2_MEMORY_MMAP,
	};
	struct v4l2_pix_format pix;
	void *map;
	int ret;

	jpeg_release(j);
	m2m_frame_format(frame, &pix);
	pix.width = frame->width;
	pix.height = frame->height;
	pix.colorspace = V4L2_COLORSPACE_JPEG;
	ret = m2m_set_format(&j->m2m, SRC, &pix);
	if (ret)
		return ret;
	pix = (struct v4l2_pix_format) {
		.pixelformat = V4L2_PIX_FMT_JPEG,
		.sizeimage = frame->width * frame->height * 3 / 2 + 4096,
	};
	ret = m2m_set_format(&j->m2m, DST, &pix);
	if (!ret)
		ret = m2m_buffers(&j->m2m, SRC, V4L2_MEMORY_DMABUF, 1);
	if (!ret)
		ret = m2m_buffers(&j->m2m, DST, V4L2_MEMORY_MMAP, 1);
	if (!ret)
		ret = m2m_ioctl(&j->m2m, VIDIOC_QUERYBUF, &buf);
	if (ret)
		return ret;
	map = mmap(NULL, buf.length, PROT_READ, MAP_SHARED, j->m2m.fd,
		   buf.m.offset);
	if (map == MAP_FAILED)
		return -errno;
	j->map = map;
	j->map_size = buf.length;
	j->width = frame->width;
	j->height = frame->height;
	j->stride = frame->stride;
	j->ready = true;

	return 0;
}

static int jpeg_copy(struct a1_jpeg *j, struct a1_frame *in)
{
	bool full = in->flags & A1_FRAME_FULL_RANGE;
	uint8_t lut[2][256], *src[2], *dst;
	unsigned int i, x, y;
	int v, ret;

	if (!j->copy || j->copy->width != in->width ||
	    j->copy->height != in->height) {
		a1_frame_put(j->copy);
		j->copy = NULL;
		ret = a1_frame_alloc(&j->copy, A1_NV12, in->width, in->height);
		if (ret)
			return ret;
	}
	for (i = 0; i < 256; i++) {
		v = (((int)i - 16) * 255 + 109) / 219;
		lut[0][i] = full ? (int)i : MAX(0, MIN(255, v));
		v = (((int)i - 128) * 255 + 128 * 224 + 112) / 224;
		lut[1][i] = full ? (int)i : MAX(0, MIN(255, v));
	}
	ret = a1_frame_map(in, false, src);
	if (ret)
		return ret;
	dst = mmap(NULL, j->copy->size, PROT_WRITE, MAP_SHARED, j->copy->fd, 0);
	if (dst == MAP_FAILED) {
		ret = -errno;
		a1_frame_unmap(in);
		return ret;
	}
	dev_sync(j->copy->fd, true, DEV_WRITE);
	for (i = 0; i < 2; i++) {
		uint8_t *to = dst + i * j->copy->stride * j->copy->lines;

		for (y = 0; y < in->height >> i; y++) {
			for (x = 0; x < in->width; x++)
				to[x] = lut[i][src[i][x]];
			/* the last macroblock repeats the edge */
			for (; x < ALIGN(in->width, 16); x++)
				to[x] = to[x - 1 - i];
			src[i] += in->stride;
			to += j->copy->stride;
		}
	}
	dev_sync(j->copy->fd, false, DEV_WRITE);
	munmap(dst, j->copy->size);
	a1_frame_unmap(in);

	return 0;
}

int a1_jpeg_encode(struct a1_jpeg *j, struct a1_frame *frame,
		   int quality, const void **data, size_t *size)
{
	struct v4l2_control ctrl = {
		.id = V4L2_CID_JPEG_COMPRESSION_QUALITY, .value = quality,
	};
	int ret;

	if (frame->format != A1_NV12 || (frame->width | frame->height) & 1 ||
	    quality < 1 || quality > 100)
		return -EINVAL;
	if (frame->x || frame->y || frame->lines != frame->height ||
	    !(frame->flags & A1_FRAME_FULL_RANGE)) {
		ret = jpeg_copy(j, frame);
		if (ret)
			return ret;
		frame = j->copy;
	}
	if (!j->ready || frame->width != j->width ||
	    frame->height != j->height || frame->stride != j->stride) {
		ret = jpeg_setup(j, frame);
		if (ret) {
			jpeg_release(j);
			return ret;
		}
	}
	ret = m2m_ioctl(&j->m2m, VIDIOC_S_CTRL, &ctrl);
	if (!ret)
		ret = m2m_run(&j->m2m, frame, NULL);
	if (ret < 0)
		return ret;
	*data = j->map;
	*size = ret;

	return 0;
}
