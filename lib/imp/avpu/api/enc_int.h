/*
 * What the encoder needs from the rest of the library, by chip: T31 (also without any -DCHIP_xxx), T40, T41.
 * T31: imp_int.h with a channel object and codec prototypes of its own.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_INT_H
#define ENC_INT_H
#include <string.h>

#ifdef CHIP_T40
#define ENC_T40 1
#else
#define ENC_T40 0
#endif
#ifdef CHIP_T41
#define ENC_T41 1
#define IS_DIRECT(f) ((f)->type == 3)	/* from the ISP into the encoder without memory */
#else
#define ENC_T41 0
#define IS_DIRECT(f) 0
#endif
#define ENC_T31 (!ENC_T40 && !ENC_T41)

/* the public structures that are not as on T31, and the calls that take them */
#if defined CHIP_T40 || defined CHIP_T41
#define IMPEncoderStream t31_stream
#define IMPEncoderEncAttr t31_enc
#define IMPEncoderGopAttr t31_gop
#define IMPEncoderChnAttr t31_attr
#define IMP_Encoder_GetStream t31_get
#define IMP_Encoder_ReleaseStream t31_release
#define IMP_Encoder_CreateChn t31_create
#define IMP_Encoder_SetDefaultParam t31_default
#include "../../base/core.h"
#include "../../base/frame.h"
#undef IMPEncoderStream
#undef IMPEncoderEncAttr
#undef IMPEncoderGopAttr
#undef IMPEncoderChnAttr
#undef IMP_Encoder_GetStream
#undef IMP_Encoder_ReleaseStream
#undef IMP_Encoder_CreateChn
#undef IMP_Encoder_SetDefaultParam
#include "imp_enc4x.h"
#else
#define AL_Codec_Create old_create
#define AL_Codec_Encode_SetDefaultParam old_default
#define AL_Codec_Encode_Create old_open
#define AL_Codec_Encode_Destroy old_close
#define AL_Codec_Encode_GetSrcFrameCntAndSize old_frames
#define AL_Codec_Encode_GetSrcStreamCntAndSize old_streams
#define enc_group old_group
#define enc_channel old_channel
#define encoder old_encoder
#include "imp_int.h"
#undef AL_Codec_Create
#undef AL_Codec_Encode_SetDefaultParam
#undef AL_Codec_Encode_Create
#undef AL_Codec_Encode_Destroy
#undef AL_Codec_Encode_GetSrcFrameCntAndSize
#undef AL_Codec_Encode_GetSrcStreamCntAndSize
#undef enc_group
#undef enc_channel
#undef encoder
#define chip_frame vbm_frame
#endif

#if ENC_T31
enum { GROUP_CHNS = 3 };
#define FRAME_FPS(f) (f)->r2c		/* numerator, denominator */
#define IS_ROTATED(f) ((f)->rotated == 1)
#else
enum { NR_ENC_CHN = 8, GROUP_CHNS = 2 };
#define FRAME_FPS(f) (f)->r30
#define IS_ROTATED(f) 0
#endif

struct enc_channel;
struct enc_group { int id; int nr; struct enc_channel *chn[GROUP_CHNS]; };
enum { NR_ENC_GROUPS = ENC_T41 ? 6 : NR_GROUPS };
struct encoder { struct device *device; struct enc_group group[NR_ENC_GROUPS]; };	/* device.priv */
SIZE(struct encoder, ENC_T31 ? 0x7c : ENC_T41 ? 0x64 : 0x74);
int IMP_Encoder_GetPool(int chn);
#ifdef CHIP_T41
/* the stream buffer all channels of the core share, IMP_Encoder_SetAvpuBsShare(); exported by the original, too */
extern struct imp_alloc alloc_avpu;
extern uint8_t avpu_enable;
extern uint32_t avpu_size, ivpu_size;
extern sem_t avpu_sem;	/* one picture at a time */
#endif
#endif
