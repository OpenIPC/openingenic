/*
 * The seam between the channels (encoder.c) and the encoder library's glue (codec.c).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ENC_CODEC_H
#define ENC_CODEC_H
#include "al.h"

struct codec;

struct codec_param {
	int channel;			/* 000 for IMP_Encoder_GetPool() */
#ifdef CHIP_T41
	int direct;			/* 004 pictures come from the ISP without memory */
#endif
	struct al_settings set;		/* 004; T41 008 */
	int streams;			/* 758 */
	uint32_t stream_size;		/* 75c 0: computed */
	uint8_t r760, r761[3];
	uint32_t fourcc;		/* 764 */
	uint8_t src_ext, stream_ext;	/* 768 pictures stay in the frame source's memory */
	uint8_t r76a[2];
	int height_align;		/* 76c */
#ifdef CHIP_T41
	uint8_t pic_type, r771[8];
	uint8_t share, r789[2];
#else
	uint8_t pic_type, r771[0x17];	/* 770 */
	uint8_t share, r789[3];		/* 788 JPEG: use the streams of another channel */
#endif
	void *stream_mngr;		/* 78c out: of this channel, in: of the other one */
	void *stream_ctx;		/* 790 */
};
#ifdef CHIP_T41
SIZE(struct codec_param, 0x9c8); AT(struct codec_param, streams, 0x99c); AT(struct codec_param, src_ext, 0x9ac);
AT(struct codec_param, height_align, 0x9b0); AT(struct codec_param, share, 0x9bd); AT(struct codec_param, stream_ctx, 0x9c4);
#else
#define PARAM_AT(field, off) AT(struct codec_param, field, (off) - 0x754 + sizeof(struct al_settings))
SIZE(struct codec_param, 0x40 + sizeof(struct al_settings)); PARAM_AT(streams, 0x758); PARAM_AT(src_ext, 0x768);
PARAM_AT(height_align, 0x76c); PARAM_AT(share, 0x788); PARAM_AT(stream_ctx, 0x790);
#endif

int AL_Codec_Create(void);
void AL_Codec_Destroy(void);
int AL_Codec_Encode_SetDefaultParam(struct codec_param *);
int AL_Codec_Encode_Create(struct codec **, struct codec_param *);
void AL_Codec_Encode_Destroy(struct codec *);
struct enc_frame;
int AL_Codec_Encode_Process(struct codec *, struct enc_frame *);
int AL_Codec_Encode_Commit_FilledFifo(struct codec *);
int AL_Codec_Encode_GetStream(struct codec *, struct al_buffer **stream, struct al_buffer **src);
int AL_Codec_Encode_ReleaseStream(struct codec *, struct al_buffer *stream, struct al_buffer *src);
int AL_Codec_Encode_GetSrcFrameCntAndSize(struct codec *, int *count, int *size);
int AL_Codec_Encode_GetSrcStreamCntAndSize(struct codec *, int *count, int *size);
int AL_Codec_Encode_GetRcParam(struct codec *, struct al_rc *);
int AL_Codec_Encode_SetRcParam(struct codec *, struct al_rc *);
int AL_Codec_Encode_GetFrameRate(struct codec *, uint16_t *fps, uint16_t *clk);
int AL_Codec_Encode_SetFrameRate(struct codec *, uint16_t fps, uint16_t clk);
int AL_Codec_Encode_SetQp(struct codec *, int qp);
int AL_Codec_Encode_SetQpBounds(struct codec *, int min, int max);
int AL_Codec_Encode_SetQpIPDelta(struct codec *, int delta);
int AL_Codec_Encode_SetBitRate(struct codec *, uint32_t target, uint32_t max);
int AL_Codec_Encode_RestartGop(struct codec *);
int AL_Codec_Encode_GetGopParam(struct codec *, struct al_gop *);
int AL_Codec_Encode_SetGopParam(struct codec *, struct al_gop *);
int AL_Codec_Encode_SetGopLength(struct codec *, uint16_t);
/* T40 */
int AL_Codec_Encode_SetSei(struct codec *, uint32_t flags, uint8_t *uuid, uint8_t *data, int size, int always);
int AL_Codec_Encode_GetSei(struct codec *, uint32_t *flags, struct al_sei *);
/* T41 */
int AL_Codec_Encode_SetQpBoundsPerFrameType(struct codec *, int min_i, int max_i, int min_p, int max_p);
int AL_Codec_Encode_SetMaxPictureSize(struct codec *, uint32_t i, uint32_t p);
void AL_Encoder_EndEncodingCallBack(void *codec, struct al_buffer *stream, struct al_buffer *src);
void *AL_Get_StreamMngrCtx(struct al_encoder *);
void *AL_Get_StreampCtx(struct al_encoder *);
int AL_Set_StreamMngrCtx(struct al_encoder *, const struct codec_param *);
int AL_Set_StreampCtx(struct al_encoder *, const struct codec_param *);
#endif
