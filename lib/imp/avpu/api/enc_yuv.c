/*
 * T41: encoding pictures of the application without channel, group and binding.
 *
 * SPDX-License-Identifier: MIT
 */
#include "enc_int.h"
#ifdef CHIP_T41
#include <stdlib.h>
#include <string.h>
#include "enc_chn.h"
#include "enc_frame.h"
#include "video_common.h"

struct yuv {
	struct codec_param par;
	struct codec *codec;
	int shared;			/* the stream buffer is that of all channels; the original writes into their pictures */
};

void *IMP_Encoder_VbmAlloc(uint32_t size, uint32_t align) { return (void *)(uintptr_t)video_vbm_malloc(size, align); }
void IMP_Encoder_VbmFree(void *vaddr) { video_vbm_free((uintptr_t)vaddr); }
intptr_t IMP_Encoder_VbmV2P(intptr_t vaddr) { return video_vbm_virt_to_phys(vaddr); }
intptr_t IMP_Encoder_VbmP2V(intptr_t paddr) { return video_vbm_phys_to_virt(paddr); }

/* IMPFrameInfo of this chip, passed by value */
struct frame_info {
	int index, pool_idx;
	uint32_t width, height, pixfmt, size, paddr, vaddr, direct_paddr;	/* 08 */
	void *pool;
	int64_t timestamp;		/* 28 */
};
SIZE(struct frame_info, 0x30);

/* in: maxBitrate becomes the target for JPEG and CBR */
int IMP_Encoder_YuvInit(void **h, int width, int height, IMPEncoderYuvIn *in)
{
	int jpeg = in->type == IMP_ENC_TYPE_JPEG, i;
	struct al_settings *s;
	struct yuv *y;

	if (width % 16 || height % 8) {
		LOGE(TAG, "width=%d must be multiples of 16 and height=%d must be multiples of 8\n", width, height);
		return -1;
	}
	y = calloc(1, sizeof *y);
	if (!y) {
		LOGE(TAG, "malloc handle failed\n");
		return -1;
	}
	AL_Codec_Encode_SetDefaultParam(&y->par);
	y->par.height_align = 16;
	s = &y->par.set;
	s->width = s->src_width = width;
	s->height = s->src_height = height;
	s->profile = in->type == IMP_ENC_TYPE_AVC ? IMP_ENC_PROFILE_AVC_MAIN : in->type == IMP_ENC_TYPE_HEVC ? IMP_ENC_PROFILE_HEVC_MAIN : IMP_ENC_PROFILE_JPEG;
	s->level = 60;
	s->tier = 0;
	if (jpeg || in->mode == IMP_ENC_RC_MODE_CBR)
		in->maxBitrate = in->targetBitrate;
	s->rc.mode = in->mode;
	s->rc.fps = in->frameRate;
	s->rc.target = in->targetBitrate * 1000;
	s->rc.max = in->maxBitrate * 1000;
	s->rc.init_qp = in->initQp;
	for (i = 0; i < AL_QPS; i++) {
		s->rc.min_qp[i] = jpeg ? in->initQp : in->minQp;
		s->rc.max_qp[i] = jpeg ? in->initQp : in->maxQp;
	}
	s->rc.max_size[2] = in->maxPictureSize * 1000;
	s->gop.length = s->gop.idr_freq = in->gopLength;
	s->scaling_list = 0;
	y->shared = avpu_take();
	if (AL_Codec_Encode_Create(&y->codec, &y->par) < 0) {
		LOGE(TAG, "AL_Codec_Encode_Create failed\n");
		if (y->shared)
			avpu_put();
		free(y);
		return -1;
	}
	*h = y;
	return 0;
}

static int encode(struct yuv *y, struct enc_frame *f, IMPEncoderYuvOut *out)
{
	struct al_buffer *stream = NULL, *src = NULL;
	const struct al_stream_meta *m;
	int i;

	if (AL_Codec_Encode_Process(y->codec, f) < 0) {
		LOGE(TAG, "AL_Codec_Encode_Process failed\n");
		return -1;
	}
	if (AL_Codec_Encode_GetStream(y->codec, &stream, &src) < 0) {
		LOGE(TAG, "AL_Codec_Encode_GetStream failed\n");
		return -1;
	}
	m = AL_Buffer_GetMetaData(stream, AL_META_STREAM);
	out->outLen = 0;
	for (i = 0; !f->error && i < m->nr; i++) {
		memcpy((uint8_t *)out->outAddr + out->outLen, AL_Buffer_GetData(stream) + m->section[i].offset, m->section[i].length);
		out->outLen += m->section[i].length;
	}
	AL_Codec_Encode_ReleaseStream(y->codec, stream, src);
	return f->error ? -1 : 0;
}

int IMP_Encoder_YuvEncode(void *h, struct frame_info frame, IMPEncoderYuvOut *out)
{
	struct yuv *y = h;
	struct enc_frame f;
	int count, size, r;

	if (!y) {
		LOGE(TAG, "encode handle is null\n");
		return -1;
	}
	memset(&f, 0, sizeof f);
	AL_Codec_Encode_GetSrcFrameCntAndSize(y->codec, &count, &size);
	f.f.width = y->par.set.width;
	f.f.height = y->par.set.height;
	f.f.fourcc = 0x3231564e;		/* NV12 */
	f.f.size = size;
	f.f.paddr = frame.paddr;
	f.f.vaddr = frame.vaddr;
	while (y->shared && sem_wait(&avpu_sem) < 0)
		;
	r = encode(y, &f, out);
	if (y->shared)
		sem_post(&avpu_sem);
	return r;
}

int IMP_Encoder_YuvExit(void *h)
{
	struct yuv *y = h;

	if (!y) {
		LOGE(TAG, "deinit handle is null\n");
		return -1;
	}
	AL_Codec_Encode_Destroy(y->codec);
	if (y->shared)
		avpu_put();
	free(y);
	return 0;
}
#endif
