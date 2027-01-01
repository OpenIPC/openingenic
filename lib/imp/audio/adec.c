/* SPDX-License-Identifier: MIT */
/* Audio decoding: the counterpart of aenc.c. */
#include "cchn.h"
#include "codec.h"
#include "deps.h"

#define TAG "adec"

#define INIT { .lock = PTHREAD_MUTEX_INITIALIZER }
static struct cchn chn[NUM_CODEC_CHN] = { INIT, INIT, INIT, INIT, INIT, INIT };

/* The state is one for all channels. */
static struct g726_state g726;
static int g726_ready;
static struct adpcm_state adpcm;

static int g711a_frm(void *dec, unsigned char *in, int inlen, unsigned short *out, int *len, int *chns)
{
	*len = g711a_decode((int16_t *)out, in, inlen);
	return 0;
}

static int g711u_frm(void *dec, unsigned char *in, int inlen, unsigned short *out, int *len, int *chns)
{
	*len = g711u_decode((int16_t *)out, in, inlen);
	return 0;
}

static int g726_frm(void *dec, unsigned char *in, int inlen, unsigned short *out, int *len, int *chns)
{
	if (!g726_ready) {
		g726_init(&g726, OSS3 ? 32000 : 16000);
		g726_ready = 1;
	}
	*len = 2 * g726_decode(&g726, (int16_t *)out, in, inlen);
	return 0;
}

static int adpcm_frm(void *dec, unsigned char *in, int inlen, unsigned short *out, int *len, int *chns)
{
	*len = 2 * adpcm_decoder(in, (int16_t *)out, 2 * inlen, &adpcm);
	return 0;
}

static struct decoder {
	int registered;
	IMPAudioDecDecoder d;
} decoder[NUM_CODEC] = {
	[PT_G711A] = { 1, { PT_G711A, "PT_G711A", 0, g711a_frm, 0, 0 } },
	[PT_G711U] = { 1, { PT_G711U, "PT_G711U", 0, g711u_frm, 0, 0 } },
	[PT_G726] = { 1, { PT_G726, "PT_G726", 0, g726_frm, 0, 0 } },
	[PT_ADPCM] = { 1, { PT_ADPCM, "PT_ADPCM", 0, adpcm_frm, 0, 0 } },
};

/* Bytes of PCM that a built-in decoder makes of each byte. */
static int expansion(int codec)
{
	switch (codec) {
	case PT_G711A: case PT_G711U: return 2;
	case PT_G726: return OSS3 ? 4 : 8;	/* 32 or 16 kbit/s */
	case PT_ADPCM: return 4;
	}
	return 0;
}

/* fix: negative numbers and NULL pointers passed all checks */
#define CHECK_CHN(n) do { if ((unsigned)(n) >= NUM_CODEC_CHN) { \
	ERR("Invalid Audio Enc Channel.\n"); return -1; } } while (0)
#define CHN_ENABLED(n) do { if (!chn[n].enabled) { \
	ERR("AdChn is not enabled.\n"); return -1; } } while (0)
#define CHECK_PTR(p) do { if (!(p)) { \
	ERR("Error, empty data or transmit failed, exit !\n"); return -1; } } while (0)

int IMP_ADEC_CreateChn(int n, IMPAudioDecChnAttr *attr)
{
	struct cchn *c = chn + n;
	int size;

	if ((unsigned)n >= NUM_CODEC_CHN) {
		ERR("Invalid Audio Denc Channel.\n");
		return -1;
	}
	CHECK_PTR(attr);
	if (c->enabled) {
		ERR("AeChn is already enabled.\n");
		return -1;
	}
	c->codec = attr->type;
	size = _ao_get_buf_size();
	if (size < 1) {
		ERR("ao_buf size error %d\n", size);
		size = 800;
	}
	if (cchn_open(c, attr->bufSize, size)) {
		ERR("adec_buf alloc error\n");
		return -1;
	}
	/* fix: a number outside of the table was not checked */
	if ((unsigned)c->codec >= NUM_CODEC || !decoder[c->codec].registered) {
		ERR("encoder [%d] is not register\n", c->codec);
		/* fix: the buffers were kept, with the size of this call */
		cchn_close(c);
		return -1;
	}
	if (decoder[c->codec].d.openDecoder) decoder[c->codec].d.openDecoder(0, 0);
	c->enabled = 1;
	return 0;
}

/* The decoder's close function is never called; the original does not either. */
int IMP_ADEC_DestroyChn(int n)
{
	CHECK_CHN(n);
	cchn_close(chn + n);
	return 0;
}

/* Always waits for a buffer, whatever block says. */
int IMP_ADEC_SendStream(int n, IMPAudioStream *stream, IMPBlock block)
{
	struct cchn *c = chn + n;
	struct audio_node *node;
	struct cdata *d;

	CHECK_CHN(n);
	CHN_ENABLED(n);
	CHECK_PTR(stream);
	/* fix: a long stream was decoded over the end of the buffer */
	if (stream->len < 0 || (expansion(c->codec) && stream->len > c->size / expansion(c->codec))) {
		ERR("adec stream size is too big, len is %d\n", stream->len);
		return -1;
	}
	if (!(node = cchn_take(c))) return -1;
	d = audio_buf_node_get_data(node);
	d->len = c->size;
	if (decoder[c->codec].d.decodeFrm)
		decoder[c->codec].d.decodeFrm(0, stream->stream, stream->len,
			(unsigned short *)d->buf, &d->len, 0);
	cchn_put(c, node, ABUF_FULL);
	return 0;
}

int IMP_ADEC_PollingStream(int n, unsigned int timeout_ms)
{
	CHECK_CHN(n);
	CHN_ENABLED(n);
	if (!cchn_poll(chn + n, timeout_ms)) return 0;
	ERR("%s %d Audio DEC polling timeout.\n", __func__, __LINE__);
	return -1;
}

int IMP_ADEC_GetStream(int n, IMPAudioStream *stream, IMPBlock block)
{
	CHECK_CHN(n);
	CHN_ENABLED(n);
	CHECK_PTR(stream);
	return cchn_get(chn + n, stream, block);
}

int IMP_ADEC_ReleaseStream(int n, IMPAudioStream *stream)
{
	CHECK_CHN(n);
	CHN_ENABLED(n);
	CHECK_PTR(stream);
	cchn_release(chn + n, stream);
	return 0;
}

int IMP_ADEC_ClearChnBuf(int n)
{
	CHECK_CHN(n);
	CHN_ENABLED(n);
	cchn_clear(chn + n);
	return 0;
}

int IMP_ADEC_RegisterDecoder(int *handle, IMPAudioDecDecoder *d)
{
	int i;

	CHECK_PTR(handle && d);
	for (i = PT_MAX; i < NUM_CODEC; i++) {
		if (decoder[i].registered) continue;
		decoder[i].d = *d;
		decoder[i].registered = 1;
		*handle = i;
		return 0;
	}
	ERR("You have reached the maximum amount of registration.\n");
	return -1;
}

int IMP_ADEC_UnRegisterDecoder(int *handle)
{
	/* fix: one number too many was accepted */
	if (!handle || *handle < PT_MAX || *handle >= NUM_CODEC) {
		ERR("Invalid handle\n");
		return -1;
	}
	decoder[*handle].registered = 0;
	return 0;
}
