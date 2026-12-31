/* SPDX-License-Identifier: MIT */
#ifndef CODEC_H
#define CODEC_H

#include <stdint.h>

/* G.711: one byte for each sample. Encoders return bytes, decoders bytes of PCM. */
int g711a_encode(uint8_t *out, const int16_t *in, int samples);
int g711u_encode(uint8_t *out, const int16_t *in, int samples);
int g711a_decode(int16_t *out, const uint8_t *in, int bytes);
int g711u_decode(int16_t *out, const uint8_t *in, int bytes);

/* G.726 at 16, 24, 32 or 40 kbit/s, codes packed from the high bit down. */
struct g726_float {
	uint8_t neg, exp, mant;	/* 1, 4 and 6 bits */
};

struct g726_state {
	int rate, bits;
	int yl;			/* slow scale factor, 1/64 of yu's unit */
	int16_t yu, dms, dml, ap;
	int16_t a[2], b[6];	/* predictor coefficients */
	int16_t pk[2];		/* signs of the last two partial signals */
	struct g726_float dq[6], sr[2];
	int td;			/* a partial band signal (tone) was detected */
	unsigned bitbuf;
	int bitcnt;
};

struct g726_state *g726_init(struct g726_state *s, int rate); /* NULL: bad rate */
int g726_encode(struct g726_state *s, uint8_t *out, const int16_t *in, int samples);
int g726_decode(struct g726_state *s, int16_t *out, const uint8_t *in, int bytes);

/* IMA/DVI ADPCM, 4 bits for each sample, first sample in the high nibble. */
struct adpcm_state {
	int16_t val;
	int8_t index;
};

int adpcm_coder(const int16_t *in, uint8_t *out, int samples, struct adpcm_state *s);
int adpcm_decoder(const uint8_t *in, int16_t *out, int samples, struct adpcm_state *s);

#endif
