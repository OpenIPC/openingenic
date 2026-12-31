/*
 * One encoder channel.  A picture passes: group thread (enc_feed.c) -> codec -> update thread
 * (enc_stream.c) -> slot -> client.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_CHN_H
#define ENC_CHN_H
#include <time.h>
#include "enc_int.h"
#include "al.h"
#include "bufpool.h"
#include "codec.h"

/* what the calls return: only T41 tells the errors apart */
#ifdef CHIP_T41
#define E(code) ((int)(0x80040000 | (code)))
enum { E_CHN = E(1), E_ARG = E(2), E_EXIST = E(4), E_NOCHN = E(8), E_NULL = E(0x10), E_UNREG = E(0x20), E_NOTSUP = E(0x40), E_NOMEM = E(0x100), E_CREATE = E(0x8008) };
#else
enum { E_CHN = -1, E_ARG = -1, E_EXIST = -1, E_NOCHN = -1, E_NULL = -1, E_UNREG = -1, E_NOTSUP = -1, E_NOMEM = -1, E_CREATE = -1 };
#endif

#define TAG "Encoder"
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
enum { NR_PACKS = 10 };
/*
 * GOP mode 4: three B pictures have a slot while they wait for the P picture behind them, which needs one, and so
 * does the frame that pushes them out.  With fewer the ring is full for ever.
 */
enum { B_SLOTS = 5 };

/* a finished picture; bytes: T31 */
struct enc_slot {
	uint32_t vaddr, size, seq;
	uint8_t bytes;			/* low byte of the coded size as the core counts */
	struct al_buffer *stream, *src;
	uint32_t nr_packs;
	IMPEncoderPack pack[NR_PACKS];
	int is_vi;			/* T41: P picture on the long term reference */
	enum { SLOT_FREE, SLOT_CODING, SLOT_READY, SLOT_CLIENT, SLOT_RELEASED } state;
};

/* a JPEG channel that shares the stream buffers of another one keeps that one's codec alive */
struct codec_ref { struct codec *codec; int users; void *stream_mngr, *stream_ctx; };

struct enc_config {			/* set before the channel is created */
	int max_streams;
	uint32_t stream_size;		/* while it exists: the size in use */
	int fisheye, entropy;
	int share_chn;
};

typedef void resize_fn(const uint8_t *src, uint8_t *dst, int w, int h, int dw, int dh, int crop, int offset, int cw, int ch, int threads, uint16_t *tmp);

struct enc_channel {
	int index;
	/* under chn_lock */
	enum { CHN_FREE, CHN_BUSY, CHN_LIVE, CHN_CLOSING } state;
	int users;			/* calls and pictures under way */
	struct enc_config cfg;

	/* from here on cleared by IMP_Encoder_CreateChn() */
	struct enc_group *group;
	int registered, receiving;
	struct codec_ref *codec, *provider;

	struct enc_frame *frames;
	int nr_frames;
	struct al_fifo free_frames;
	pthread_t stream_thread, release_thread;

	/* releasing the source picture early: release_lock */
	pthread_mutex_t release_lock;
	pthread_cond_t ended;
	sem_t release_sem;
	int release_num, release_den;	/* fraction of the coding time */
	struct enc_frame *release_frame;
	unsigned release_serial;
	int release_stop;
	uint64_t start_time, end_time, coding_time, estimate;

	/* lock */
	pthread_mutex_t lock;
	pthread_cond_t coded;		/* encoded changed */
	unsigned frames_in, encoded, released;
	unsigned serial, seq;
	IMPEncoderChnAttr attr;		/* in use */
	IMPEncoderFrmRate in_rate;
	IMPEncoderFrmRate set_rate;	/* wanted, applied with the next picture */
	IMPEncoderGopAttr set_gop;
	uint32_t set_target, set_max;	/* bit/s */
	int16_t set_min_qp, set_max_qp;	/* T40, T41 */
#ifdef CHIP_T41
	struct { int16_t min_i, max_i, min_p, max_p; } set_qp;
	uint32_t set_size_i, set_size_p;	/* bits */
	int jpeg_qp;			/* IMP_Encoder_SetAvpuJpegQp() */
	int direct, direct_fd;		/* mode of /dev/misc-ivdc, 0: pictures come through memory */
	int direct_bad;			/* wait for an I picture */
	uint8_t *copies;		/* the streams, when the codec has no buffers to hand out */
	size_t copy_size;		/* of each */
	int shared;			/* IMP_Encoder_SetAvpuBsShare() was on when the channel was created */
	struct ivpu *ivpu;		/* the second core, enc_ivpu.c */
#endif
	uint64_t fps_mask;		/* one bit per input picture: encode it */
	unsigned fps_len;
	uint32_t max_bits, max_i_size;
	int request_idr;
	int is_day;
	int lt_count, idr_count;	/* SmartP: pictures since a long term reference, since the IDR */
	IMPEncoderChnStat stat;
	uint32_t eval[9];		/* IMP_Encoder_GetChnEvalInfo() */
	struct enc_slot *slots;		/* ring */
	int nr_slots;			/* cfg.max_streams, with B pictures more */
	unsigned slot_in, slot_out;
	sem_t space;

	/* stream_lock */
	pthread_mutex_t stream_lock;
	pthread_cond_t stream_cond;
	int ready;			/* slots in SLOT_READY */
	int eventfd;			/* counts them for the client */
	sem_t poll;			/* IMP_Encoder_PollingStream(), has its own count */

	pthread_mutex_t stop_lock;

	/* scaling in software: group thread only */
	int resize_in_place;		/* IMP_Encoder_SetChnResizeMode() */
	resize_fn *resize;
	struct chip_frame *resize_frame;
	uint16_t *resize_tmp;
	uint32_t resize_buf;
};

#define LOG_DROP(...) IMP_LOG(2, TAG, __VA_ARGS__)
#ifdef CHIP_T41
#define IS_IVPU(c) ((c)->attr.encAttr.encVputype == IMP_ENC_TPYE_IVPU)
#define IS_SHARED(c) ((c)->shared)
#define DIRECT(c) ((c)->direct)
#else
#define IS_IVPU(c) 0
#define IS_SHARED(c) 0
#define DIRECT(c) 0
#endif
#define JPEG(c) ((c)->attr.encAttr.eProfile == IMP_ENC_PROFILE_JPEG)

#pragma GCC visibility push(hidden)
/* encoder.c */
extern pthread_mutex_t chn_lock;	/* states and users of all channels, channels of the groups */
void chn_hold(struct enc_channel *);	/* with chn_lock */
void chn_put(struct enc_channel *);
struct enc_channel *enc_chn_get(int n, const char *func);	/* held; NULL: does not exist */
uint32_t *enc_max_picture(IMPEncoderAttrRcMode *);	/* NULL: this mode has none */
void enc_note_qp_bounds(IMPEncoderAttrRcMode *, int min, int max);

/* enc_feed.c */
int enc_group_update(struct group *, struct vbm_frame *);
void *enc_release_thread(void *chn);
void enc_release_frame(struct enc_channel *, struct enc_frame *, int end);
void enc_wait_release(struct enc_channel *, struct enc_frame *);
void in_ms(struct timespec *, int ms);	/* CLOCK_MONOTONIC, for the conditions of a channel */

int enc_is_wanted(struct enc_channel *, const struct chip_frame *);

/* enc_ivpu.c, T41 */
int ivpu_open(struct enc_channel *);
void ivpu_close(struct enc_channel *);
int ivpu_feed(struct enc_channel *, struct group *, struct chip_frame *);
int ivpu_alloc(void);
void ivpu_free(void);
enum { IVPU_HEADERS = 4096 };	/* more than the headers of a JPEG */

/* T41: users of the common stream buffer */
int avpu_take(void);
void avpu_put(void);

/* enc_stream.c */
void *enc_stream_thread(void *chn);
int enc_finish_one(struct enc_channel *);
struct enc_slot *enc_slot_take(struct enc_channel *);
void enc_slot_undo(struct enc_channel *, struct enc_slot *);
void enc_deliver(struct enc_channel *, struct enc_slot *, int bytes);
void enc_slot_free(struct enc_channel *, struct enc_slot *);
int enc_get_stream(struct enc_channel *, IMPEncoderStream *, int force);
int enc_release_slot(struct enc_channel *, struct enc_slot *);
void enc_release_all(struct enc_channel *);
int enc_stop(struct enc_channel *);

/* codec.c */
void codec_use_long_term(struct codec *);
int codec_nr_b(struct codec *);
#pragma GCC visibility pop
#endif
