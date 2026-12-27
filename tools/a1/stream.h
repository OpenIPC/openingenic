/* SPDX-License-Identifier: MIT */
#ifndef A1_STREAM_H
#define A1_STREAM_H

#include "a1media.h"

/* a file of H.264 or H.265 byte stream, one access unit after another */
struct stream {
	const char *name;
	enum a1_codec codec;
	int fd;
	uint8_t *buf;
	size_t size, start, end;
	bool eof;
};

/* the codec comes from the name: .264, .h264, .avc or .265, .h265, .hevc */
int stream_open(struct stream *s, const char *name);
void stream_close(struct stream *s);
int stream_rewind(struct stream *s);
/* its length, 0 at the end; valid until the next call */
ssize_t stream_next(struct stream *s, const uint8_t **au);

#endif
