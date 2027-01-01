/* SPDX-License-Identifier: MIT */
/* Audio encoding: G.711, G.726 and ADPCM, and encoders the application registers. */
#include "cchn.h"
#include "codec.h"
#include "deps.h"

#define TAG "aenc"

#define INIT { .lock = PTHREAD_MUTEX_INITIALIZER }
static struct cchn chn[NUM_CODEC_CHN] = { INIT, INIT, INIT, INIT, INIT, INIT };

/* The state is one for all channels. */
static struct g726_state g726;
static int g726_ready;
static struct adpcm_state adpcm;

static int g711a_frm(void *enc, IMPAudioFrame *data, unsigned char *out, int *len)
{
	*len = g711a_encode(out, (int16_t *)data->virAddr, data->len / 2);
	return 0;
}

static int g711u_frm(void *enc, IMPAudioFrame *data, unsigned char *out, int *len)
{
	*len = g711u_encode(out, (int16_t *)data->virAddr, data->len / 2);
	return 0;
}

static int g726_frm(void *enc, IMPAudioFrame *data, unsigned char *out, int *len)
{
	if (!g726_ready) {
		g726_init(&g726, OSS3 ? 32000 : 16000);
		g726_ready = 1;
	}
	*len = g726_encode(&g726, out, (int16_t *)data->virAddr, data->len / 2);
	return 0;
}

static int adpcm_frm(void *enc, IMPAudioFrame *data, unsigned char *out, int *len)
{
	*len = adpcm_coder((int16_t *)data->virAddr, out, data->len / 2, &adpcm);
	return 0;
}

static struct encoder {
	int registered;
	IMPAudioEncEncoder e;
} encoder[NUM_CODEC] = {
	[PT_G711A] = { 1, { PT_G711A, 4096, "PT_G711A", 0, g711a_frm, 0 } },
	[PT_G711U] = { 1, { PT_G711U, 4096, "PT_G711U", 0, g711u_frm, 0 } },
	[PT_G726] = { 1, { PT_G726, 4096, "PT_G726", 0, g726_frm, 0 } },
	[PT_ADPCM] = { 1, { PT_ADPCM, 4096, "PT_ADPCM", 0, adpcm_frm, 0 } },
};

/* Most bytes that a built-in encoder makes of len bytes. */
static int encoded_size(int codec, int len)
{
	switch (codec) {
	case PT_G711A: case PT_G711U: return len / 2;
	case PT_G726: return len / (OSS3 ? 4 : 8) + 1;	/* 32 or 16 kbit/s */
	case PT_ADPCM: return len / 4 + 1;
	}
	return 0;
}

/* fix: negative numbers and NULL pointers passed all checks */
#define CHECK_CHN(n) do { if ((unsigned)(n) >= NUM_CODEC_CHN) { \
	ERR("Invalid Audio Enc Channel.\n"); return -1; } } while (0)
#define CHN_ENABLED(n) do { if (!chn[n].enabled) { \
	ERR("AeChn is not enabled.\n"); return -1; } } while (0)
#define CHECK_PTR(p) do { if (!(p)) { \
	ERR("Error, empty data or transmit failed, exit !\n"); return -1; } } while (0)

int IMP_AENC_CreateChn(int n, IMPAudioEncChnAttr *attr)
{
	struct cchn *c = chn + n;
	int size;

	CHECK_CHN(n);
	CHECK_PTR(attr);
	if (c->enabled) {
		ERR("AeChn is already enabled.\n");
		return -1;
	}
	c->codec = attr->type;
	size = _ai_get_buf_size();
	if (size < 1) {
		ERR("ai_buf size error %d\n", size);
		size = 800;
	}
	if (cchn_open(c, attr->bufSize, size)) {
		ERR("aenc_buf alloc error\n");
		return -1;
	}
	/* fix: a number outside of the table was not checked */
	if ((unsigned)c->codec >= NUM_CODEC || !encoder[c->codec].registered) {
		ERR("encoder [%d] is not register\n", c->codec);
		/* fix: the buffers were kept, with the size of this call */
		cchn_close(c);
		return -1;
	}
	if (encoder[c->codec].e.openEncoder) encoder[c->codec].e.openEncoder(0, 0);
	c->enabled = 1;
	return 0;
}

int IMP_AENC_DestroyChn(int n)
{
	struct cchn *c = chn + n;

	CHECK_CHN(n);
	/* fix: closed the encoder of a channel that was not open */
	if (c->enabled && encoder[c->codec].e.closeEncoder)
		encoder[c->codec].e.closeEncoder(0);
	cchn_close(c);
	return 0;
}

int IMP_AENC_SendFrame(int n, IMPAudioFrame *frm)
{
	struct cchn *c = chn + n;
	struct audio_node *node;
	struct cdata *d;

	CHECK_CHN(n);
	CHN_ENABLED(n);
	CHECK_PTR(frm);
	/* fix: a long frame was encoded over the end of the buffer */
	if (frm->len < 0 || encoded_size(c->codec, frm->len) > c->size) {
		ERR("aenc frame size is too big, len is %d\n", frm->len);
		return -1;
	}
	if (!(node = cchn_take(c))) return -1;
	d = audio_buf_node_get_data(node);
	d->len = c->size;
	if (encoder[c->codec].e.encoderFrm)
		encoder[c->codec].e.encoderFrm(0, frm, d->buf, &d->len);
	cchn_put(c, node, ABUF_FULL);
	return 0;
}

int IMP_AENC_PollingStream(int n, unsigned int timeout_ms)
{
	CHECK_CHN(n);
	CHN_ENABLED(n);
	if (!cchn_poll(chn + n, timeout_ms)) return 0;
	ERR("%s %d aenc polling timeout.\n", __func__, __LINE__);
	return -1;
}

int IMP_AENC_GetStream(int n, IMPAudioStream *stream, IMPBlock block)
{
	CHECK_CHN(n);
	CHN_ENABLED(n);
	CHECK_PTR(stream);
	return cchn_get(chn + n, stream, block);
}

int IMP_AENC_ReleaseStream(int n, IMPAudioStream *stream)
{
	CHECK_CHN(n);
	CHN_ENABLED(n);
	CHECK_PTR(stream);
	cchn_release(chn + n, stream);
	return 0;
}

int IMP_AENC_RegisterEncoder(int *handle, IMPAudioEncEncoder *e)
{
	int i;

	CHECK_PTR(handle && e);
	for (i = PT_MAX; i < NUM_CODEC; i++) {
		if (encoder[i].registered) continue;
		encoder[i].e = *e;
		encoder[i].registered = 1;
		*handle = i;
		return 0;
	}
	ERR("You have reached the maximum amount of registration.\n");
	return -1;
}

int IMP_AENC_UnRegisterEncoder(int *handle)
{
	/* fix: one number too many was accepted */
	if (!handle || *handle < PT_MAX || *handle >= NUM_CODEC) {
		ERR("Invalid handle\n");
		return -1;
	}
	encoder[*handle].registered = 0;
	return 0;
}
