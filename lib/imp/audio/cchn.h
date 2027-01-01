/* SPDX-License-Identifier: MIT */
/* The queue of an encoder or decoder channel, common to aenc.c and adec.c. */
#ifndef CCHN_H
#define CCHN_H

#include <pthread.h>
#include "abuf.h"
#include "imp_audio.h"

#define NUM_CODEC_CHN 6
/* Codec numbers: the payload types below PT_MAX are built in, then come registered ones. */
#define NUM_CODEC 11

struct cdata {
	int pad;
	int len;		/* bytes used in buf */
	unsigned char buf[];
};

struct cchn {
	int enabled;
	int codec;
	int size;		/* room in each buffer */
	struct audio_buf *abuf;
	pthread_mutex_t lock;
};

int cchn_open(struct cchn *c, int num, int size);
void cchn_close(struct cchn *c);
/* A buffer to fill; waits for one. NULL when the channel is closed. */
struct audio_node *cchn_take(struct cchn *c);
void cchn_put(struct cchn *c, struct audio_node *n, enum abuf_queue q);
/* 0 when there is a full buffer, -1 after the timeout. */
int cchn_poll(struct cchn *c, unsigned timeout_ms);
int cchn_get(struct cchn *c, IMPAudioStream *s, IMPBlock block);
void cchn_release(struct cchn *c, IMPAudioStream *s);
void cchn_clear(struct cchn *c);

/* Bytes that one 40 ms frame of the microphone or the speaker has. */
int _ai_get_buf_size(void);
int _ao_get_buf_size(void);

#endif
