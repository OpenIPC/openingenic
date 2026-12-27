// SPDX-License-Identifier: MIT
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "stream.h"

#define BUFFER_MIN	(256 << 10)
#define BUFFER_MAX	(8 << 20)

int stream_open(struct stream *s, const char *name)
{
	const char *ext = strrchr(name, '.');

	memset(s, 0, sizeof(*s));
	s->fd = -1;
	if (!ext)
		return -EINVAL;
	if (strstr(ext, "264") || !strcmp(ext, ".avc"))
		s->codec = A1_H264;
	else if (strstr(ext, "265") || !strcmp(ext, ".hevc"))
		s->codec = A1_H265;
	else
		return -EINVAL;
	s->name = name;
	s->fd = open(name, O_RDONLY | O_CLOEXEC);
	if (s->fd < 0)
		return -errno;

	return 0;
}

void stream_close(struct stream *s)
{
	if (s->fd >= 0)
		close(s->fd);
	free(s->buf);
	s->fd = -1;
	s->buf = NULL;
}

int stream_rewind(struct stream *s)
{
	s->start = 0;
	s->end = 0;
	s->eof = false;

	return lseek(s->fd, 0, SEEK_SET) < 0 ? -errno : 0;
}

static int stream_fill(struct stream *s)
{
	ssize_t got;

	if (s->start) {
		memmove(s->buf, s->buf + s->start, s->end - s->start);
		s->end -= s->start;
		s->start = 0;
	}
	if (s->end == s->size) {
		size_t size = s->size ? s->size * 2 : BUFFER_MIN;
		uint8_t *buf;

		if (size > BUFFER_MAX)
			return -EFBIG;
		buf = realloc(s->buf, size);
		if (!buf)
			return -ENOMEM;
		s->buf = buf;
		s->size = size;
	}
	got = read(s->fd, s->buf + s->end, s->size - s->end);
	if (got < 0)
		return errno == EINTR ? 0 : -errno;
	s->end += got;
	s->eof = !got;

	return 0;
}

ssize_t stream_next(struct stream *s, const uint8_t **au)
{
	size_t len = 0;
	int ret;

	while (1) {
		if (s->end > s->start)
			len = a1_au_length(s->codec, s->buf + s->start,
					   s->end - s->start, s->eof);
		if (len || s->eof)
			break;
		ret = stream_fill(s);
		if (ret)
			return ret;
	}
	*au = s->buf + s->start;
	s->start += len;

	return len;
}
