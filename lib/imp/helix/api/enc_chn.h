/*
 * One encoder channel.  A picture passes: group thread (enc_feed.c) -> h264e or h265e -> stream thread
 * (enc_stream.c) -> slot -> client.  JPEG is coded in the group thread itself.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_CHN_H
#define ENC_CHN_H
#include <time.h>
#include "enc_int.h"
#include "h264e.h"
#ifdef CHIP_T30
#include "h265e.h"
#endif
#include "video_common.h"

#define TAG "Encoder"
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define ALIGN16(x) (((x) + 15) & ~15u)
enum { NR_ENC_CHN = 6, NR_IN_GROUP = 2, NR_PACKS = 10 };
#ifdef CHIP_T23
enum { FRAME_DIRECT = 3 };
#define IS_DIRECT(f) ((f)->type == FRAME_DIRECT)
#else
#define IS_DIRECT(f) 0
#endif

struct enc_group { int id, nr; struct enc_channel *chn[NR_IN_GROUP]; };
struct encoder { struct device *device; struct enc_group group[NR_GROUPS]; };	/* device.priv */

/* a finished picture */
struct enc_slot {
	uint32_t buffer;		/* h264e has a pointer to this */
	uint32_t seq, nr_packs;
	IMPEncoderPack pack[NR_PACKS];
	int ref_type;
	uint32_t locked;		/* address of the frame source's frame, back when the picture is done */
	int direct;
	enum { SLOT_FREE, SLOT_CODING, SLOT_READY, SLOT_CLIENT } state;
	struct enc_slot *next;
};
struct enc_queue { struct enc_slot *first, *last; };

#ifndef T10_T20
#define HAS_FD 1		/* IMP_Encoder_GetFd() */
#else
#define HAS_FD 0
#endif

/* T10, T20: the noise map for the encoder is made here, from the picture and the last one */
struct enc_ncu {
	int bank;			/* 1.., 0: there is no memory for this channel */
	int on;				/* IMP_Encoder_EnableAllNCUDenoise() */
	int has_last;
	uint8_t *map, *last, *still;	/* map: size / 2 bytes, last: the last picture's luma, still: STILL_SIZE bytes for the filter */
	uint32_t map_paddr, out_paddr, size;
};

struct enc_config { int max_streams, fisheye; };	/* set before the channel is created */

struct enc_channel {
	int index;
	/* under chn_lock */
	enum { CHN_FREE, CHN_BUSY, CHN_LIVE, CHN_CLOSING } state;
	int users;			/* calls and pictures under way */
	struct enc_config cfg;
	/* stream buffers of the last channel with this number, used again if they are large enough */
	void *buffer;
	uint32_t buffer_size;

	/* from here on cleared by IMP_Encoder_CreateChn() */
	struct enc_group *group;
	int registered, receiving;
	void *h264, *h265, *jpeg;	/* one of them */
	pthread_t stream_thread;
	uint32_t max_hskip;

	/* lock */
	pthread_mutex_t lock;
	pthread_cond_t coded;		/* encoded changed */
	uint64_t frames_in;		/* given to the encoder */
	uint64_t encoded;		/* came out */
	uint64_t released;		/* slots back from the client */
	IMPEncoderCHNAttr attr;		/* in use */
	IMPEncoderFrmRate in_rate;
	IMPEncoderFrmRate set_rate;	/* wanted, applied with the next picture */
	uint32_t set_gop;
	uint64_t fps_mask;		/* one bit per input picture: encode it */
	unsigned fps_len;
	int request_idr;
	int wait_idr;			/* direct mode, after a picture with errors */
	IMPEncoderCHNStat stat;
	struct enc_slot *slots;		/* cfg.max_streams of them */
	struct enc_queue free, filled;

	/* stream_lock */
	pthread_mutex_t stream_lock;
	pthread_cond_t stream_cond;
	unsigned stops;			/* clients that wait give up when this changes */
	int ready;			/* slots in filled */
	int eventfd;			/* counts them for the client */
	sem_t poll;			/* IMP_Encoder_PollingStream(), has its own count */

	pthread_mutex_t stop_lock;

	/* group thread only */
	struct h264e_picture pic;
#ifdef CHIP_T30
	struct h265e_picture pic265;
#endif
	struct ijpege_picture jpic;
	uint64_t number;		/* of the next picture */
	struct video_container *user_data;	/* queues 0 free, 1 filled */

	/* feed_lock: one picture used several times (attrFrmUsed) */
	pthread_mutex_t feed_lock;
	unsigned repeats;		/* left for this one */
	struct frame *again;		/* repeated or the scaled picture */
	struct frame repeated;
	uint32_t repeat_lock;		/* its frame is locked under this address */

	/* scaling in software: group thread only */
	int resize_in_place;		/* IMP_Encoder_SetChnResizeMode() */
	resize_fn *resize;
	struct frame *resize_frame;
	uint16_t *resize_tmp;
	uint32_t resize_buf;

#ifdef T10_T20
	struct enc_ncu ncu;		/* feed_lock */
	/* attrDemask: lock */
	int last_qp;			/* of the last picture */
	int demask_qp, demask_left;	/* of the one before, pictures left with attrFrmUsed on */
	int demask_sharpness;
#endif
#ifdef CHIP_T23
	int direct_mode;		/* 1 one sensor, 2 two; 0 frames in memory */
	uint32_t direct_lines;		/* of the ISP's ring */
	int direct_frame, direct_skipped;
#endif
};
#define RESIZED(c) ((c)->resize_frame || (c)->resize_tmp || (c)->resize_buf)

#define LOG_DROP(...) IMP_LOG(2, __VA_ARGS__)
#define JPEG(c) ((c)->attr.encAttr.enType == PT_JPEG)
#ifdef CHIP_T30
#define H265(c) ((c)->attr.encAttr.enType == PT_H265)
#else
#define H265(c) 0
#endif

#if defined CHIP_T21 || defined CHIP_T23
void _get_encoder_max_resolution(uint32_t *width, uint32_t *height);
#endif
#pragma GCC visibility push(hidden)
/* one of the two encoders for video, with the settings that both have */
#ifdef CHIP_T30
#define VIDEO_SET(c, what, v) (H265(c) ? h265e_set_param((c)->h265, what, v) : h264e_set_param((c)->h264, what, v))
#define VIDEO_GET(c, what, v) (H265(c) ? h265e_get_param((c)->h265, what, v) : h264e_get_param((c)->h264, what, v))
#else
#define VIDEO_SET(c, what, v) h264e_set_param((c)->h264, what, v)
#define VIDEO_GET(c, what, v) h264e_get_param((c)->h264, what, v)
#endif

/* encoder.c */
extern pthread_mutex_t chn_lock;	/* states and users of all channels, channels of the groups */
extern int enc_two_sensors;		/* channel 0 is in direct mode 2 */
struct encoder *enc_device(void);
void chn_hold(struct enc_channel *);	/* with chn_lock */
void chn_put(struct enc_channel *);
/* NULL and a message if there is no such channel.  text: for a wrong number, one %d */
struct enc_channel *chn_get(int n, const char *text, const char *func, int line);
/*
 * For the settings: 1 and the channel in *c; 0 if there is none with this number: nothing to do and no error, as the
 * original has it; -1 and a message if the number is wrong.  text without %s, or with a first %s for the function.
 */
int chn_find(int n, struct enc_channel **c, const char *text, const char *func, int line);
int enc_no_pointer(const void *, const char *func, int line);

/* enc_feed.c */
int enc_group_update(struct group *, struct frame *);
void enc_end_repeat(struct enc_channel *);
int enc_module_busy(const struct group *);

/* enc_stream.c */
void *enc_stream_thread(void *chn);
void enc_queue_put(struct enc_queue *, struct enc_slot *);
struct enc_slot *enc_slot_take(struct enc_channel *);
void enc_slot_give(struct enc_channel *, struct enc_slot *);
void enc_deliver(struct enc_channel *, struct enc_slot *, int bytes);
int enc_get_stream(struct enc_channel *, IMPEncoderStream *, int now);
int enc_release_stream(struct enc_channel *, const IMPEncoderPack *);
int enc_stop(struct enc_channel *);

#ifdef T10_T20
/* enc_ncu.c */
void ncu_memory_init(void);
void ncu_memory_exit(void);
void ncu_open(struct enc_channel *);
void ncu_close(struct enc_channel *);
void ncu_filter(struct enc_channel *, const struct frame *);
#endif
#pragma GCC visibility pop

#define GET(n) chn_get(n, "Invalid Channel Num: %d\n", __func__, __LINE__)
#define NEED(p) do { if (enc_no_pointer(p, __func__, __LINE__)) return -1; } while (0)
#endif
