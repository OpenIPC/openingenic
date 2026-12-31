/*
 * One picture on its way through the encoder: the source frame and what the encoder library reads and
 * writes behind it.  The scheduler finds it through al_buffer.user of the source picture.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_FRAME_H
#define ENC_FRAME_H
#include "enc_int.h"

struct enc_channel;
struct enc_slot;

struct enc_frame {
	struct chip_frame f;		/* 000; the rest as on T31, T40 has it at a8, T41 at b8 */
	void *stat_base;		/* 428 T31: the scheduler writes the statistics 0x160 behind this */
	void (*wait_avail)(struct enc_frame *, int lines);	/* 42c before a CTU line is started */
	void (*set_release)(struct enc_channel *, struct enc_frame *);	/* 430 the core starts */
	void (*release)(struct enc_channel *, struct enc_frame *, int end);	/* 434 the core has finished */
#ifdef CHIP_T41
	void (*direct_start)(struct enc_frame *);	/* c8 pictures from the ISP: the core starts */
	void (*direct_run)(struct enc_frame *);
#endif
	struct enc_frame *self;		/* 438; T41 d0 */
	struct enc_channel *chn;	/* 43c */
	int is_day;			/* 440 */
	sem_t *release_sem;		/* 444 */
	pthread_mutex_t *release_lock;	/* 448 */
	int released;			/* 44c */
#ifdef CHIP_T41
	int jpeg_qp;			/* e8 0: as the channel was created */
#endif
	uint8_t use_lt, r451[3];	/* 450 T31; T41 ec */
	/* ours alone from here on */
	int error;			/* the encoder failed on this picture */
	unsigned serial;		/* counts the uses, for the release timer */
	int locked;			/* a reference on the frame of the pool is held */
	int ended;			/* the core has called release() */
	struct enc_slot *slot;
#if ENC_T31
	union enc_stat {
		IMPEncoderStreamInfo pic;
		IMPEncoderJpegInfo jpeg;
		uint32_t word[10];
	} stat;
#endif
};
enum { STAT_OFFSET = 0x160 };
#define FRAME_AT(field, off) AT(struct enc_frame, field, (off) - 0x428 + sizeof(struct chip_frame))
FRAME_AT(stat_base, 0x428); FRAME_AT(release, 0x434);
#ifdef CHIP_T41
AT(struct enc_frame, direct_start, 0xc8); AT(struct enc_frame, chn, 0xd4); AT(struct enc_frame, release_sem, 0xdc); AT(struct enc_frame, jpeg_qp, 0xe8); AT(struct enc_frame, use_lt, 0xec);
#else
FRAME_AT(chn, 0x43c); FRAME_AT(release_sem, 0x444); FRAME_AT(use_lt, 0x450);
#endif

/* places of the times in the frame, us of Rtos_GetTime() */
#if ENC_T31
SIZE(struct vbm_frame, 0x428);
enum { T_ARRIVED = 0x3fc, T_START = 0x408, T_END = 0x410, T_CODED = 0x418, T_TAKEN = 0x420 };
#else
enum { T_ARRIVED = 0x80, T_START = 0x88, T_END = 0x90, T_CODED = 0x98, T_TAKEN = 0xa0 };
#endif
static inline void set_frame_time(struct chip_frame *f, int off, uint64_t t) { memcpy((char *)f + off, &t, sizeof t); }
static inline uint64_t frame_time(const struct chip_frame *f, int off) { uint64_t t; memcpy(&t, (const char *)f + off, sizeof t); return t; }
#endif
