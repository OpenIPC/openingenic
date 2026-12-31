/* SPDX-License-Identifier: MIT */
#ifndef DECODER_H
#define DECODER_H
#include <pthread.h>
#include <stddef.h>
#include <semaphore.h>
#include "imp_int.h"

/* imp_decoder.h and the frame of these chips; imp_int.h has T31's frame, so the names differ */
typedef struct {
	int type;			/* TYPE_JPEG */
	uint32_t max_width, max_height;
	int format;
	uint32_t nr_keep;		/* streams and frames under way */
	uint32_t rate_num, rate_den;	/* pictures per second */
} IMPDecoderCHNAttr;

typedef struct {
	int len;
	uint8_t *data;
	int64_t timestamp;
} IMPDecoderStream;

struct dec_frame {			/* IMPFrameInfo */
	int index, pool;
	uint32_t width, height;
	int format;
	uint32_t size, paddr, vaddr;
#ifdef CHIP_T23
	uint32_t r20[2];
#endif
	int64_t timestamp;
};
_Static_assert(offsetof(struct dec_frame, timestamp) == sizeof(struct dec_frame) - 8, "no gap at the end");

enum { TYPE_JPEG = 0 };
enum { FMT_YUV420P = 0, FMT_NV12 = 10, FMT_NV21 = 11 };

int DecoderInit(void);
int DecoderExit(void);
int IMP_Decoder_CreateChn(int chn, const IMPDecoderCHNAttr *);
int IMP_Decoder_DestroyChn(int chn);
int IMP_Decoder_StartRecvPic(int chn);
int IMP_Decoder_StopRecvPic(int chn);
int IMP_Decoder_SendStreamTimeout(int chn, IMPDecoderStream *, uint32_t ms);
int IMP_Decoder_PollingFrame(int chn, uint32_t ms);
int IMP_Decoder_GetFrame(int chn, struct dec_frame **);
int IMP_Decoder_ReleaseFrame(int chn, struct dec_frame *);

/* ------------------------------ other parts ------------------------------ */
struct timespec32 { int32_t sec, nsec; };	/* the library's interface, whatever the C library uses */
int video_sem_timedwait(sem_t *, const struct timespec32 *relative);
int get_cpu_id(void);

#ifdef CHIP_T23
uint32_t video_vbm_malloc(int enc_chn, int size, int align);	/* -1: from no encoder channel's pool */
void video_vbm_free(int enc_chn, uint32_t vaddr);
#define VBM_MALLOC(size, align) video_vbm_malloc(-1, size, align)
#define VBM_FREE(vaddr) video_vbm_free(-1, vaddr)
#else
uint32_t video_vbm_malloc(int size, int align);
void video_vbm_free(uint32_t vaddr);
#define VBM_MALLOC(size, align) video_vbm_malloc(size, align)
#define VBM_FREE(vaddr) video_vbm_free(vaddr)
#endif
uint32_t video_vbm_virt_to_phys(uint32_t);

/* EncoderInit() allocates one stream buffer for all users of the video unit, and bsbufsem guards it */
#if defined CHIP_T10 || defined CHIP_T20
#define ALLOC_ADDR 0x60
#else
#define ALLOC_ADDR 0x80
#endif
struct stream_buffer { char name[ALLOC_ADDR]; uint32_t vaddr, paddr, size; };
extern struct stream_buffer alloc_vpu_bs;
extern sem_t bsbufsem;
#endif
