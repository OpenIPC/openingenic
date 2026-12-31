/* JPEG: channel, quantiser and Huffman tables (ITU-T T.81 annex K); the slice code writes the headers
 *
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include "enc_ctx.h"

/* ---- tables in EP1 ----
 * quantisers of luma and chroma in zigzag order, their reciprocals in raster order, then per
 * component DC and AC: lengths and codes. */
static const uint8_t quant[2][64] = {
	{
		16, 11, 10, 16,  24,  40,  51,  61, 12, 12, 14, 19,  26,  58,  60,  55,
		14, 13, 16, 24,  40,  57,  69,  56, 14, 17, 22, 29,  51,  87,  80,  62,
		18, 22, 37, 56,  68, 109, 103,  77, 24, 35, 55, 64,  81, 104, 113,  92,
		49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99,
	}, {
		17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
		24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
		99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
		99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
	},
};

struct huffman {
	uint8_t bits[16];	/* number of codes of length 1 to 16 */
	uint8_t val[162];
};

static const struct huffman dc_table[2] = {
	{ { 0, 1, 5, 1, 1, 1, 1, 1, 1 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 } },
	{ { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 } },
};

static const struct huffman ac_table[2] = {
	{
		{ 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125 }, {
			0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51,
			0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1,
			0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18,
			0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39,
			0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57,
			0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
			0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92,
			0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
			0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
			0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8,
			0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2,
			0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
		},
	}, {
		{ 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 119 }, {
			0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07,
			0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09,
			0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25,
			0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38,
			0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56,
			0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74,
			0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
			0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
			0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
			0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6,
			0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2,
			0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
		},
	},
};

#if ENC_T41
/* the scheduler applies the quality; mode not 0: the tables are the application's */
void JpegTables_InitQuant(AL_TEncChanParam *ch, const AL_TEncSettings *s)
{
	if (!s->eJpegQuantTableMode)
		Rtos_Memcpy(ch->uQuantTable, quant, sizeof(quant));
}
#else
static const uint8_t zigzag[64] = {
	 0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
	12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/* quality: 1 to 100 */
void JpegTables_InitQuant(int quality, bool chroma, TBufferEP *ep1)
{
	int i, c, num = chroma ? 2 : 1, scale;
	uint8_t *q = ep1->tMD.pVirtualAddr;
	uint16_t *recip = (uint16_t *)(q + num * 64);

	quality = MAX(quality, 1);	/* the original divides by 0 */
	scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
	for (c = 0; c < num; c++, q += 64, recip += 64) {
		for (i = 0; i < 64; i++) {
			int v = (quant[c][zigzag[i]] * scale + 50) / 100;

			q[i] = MAX(MIN(v, 255), 1);
			recip[zigzag[i]] = (0x10000 + q[i] / 2) / q[i] - 1;
		}
	}
}
#endif

/* 16 numbers of codes, the hardware takes them as big endian words */
static uint32_t *put_bits(uint32_t *p, const struct huffman *h)
{
	int i;

	for (i = 0; i < 16; i += 4)
		*p++ = h->bits[i] << 24 | h->bits[i + 1] << 16 | h->bits[i + 2] << 8 | h->bits[i + 3];
	return p;
}

/* a word per symbol: length - 1, code, next symbol of the list */
static uint32_t *put_codes(uint32_t *p, const struct huffman *h, bool ac)
{
	int len, n, i = 0, num = ac ? 162 : 12;
	uint32_t code = 0;

	for (len = 1; len <= 16; len++, code <<= 1) {
		for (n = 0; n < h->bits[len - 1]; n++, i++, code++) {
			int run = h->val[i] >> 4, size = h->val[i] & 15, pos = h->val[i];

			if (ac)		/* by size, then run; ZRL and end of block last */
				pos = size ? (size - 1) * 16 + run : run ? 160 : 161;
			p[pos] = (len - 1) << 24 | code << 8 | (i + 1 < num ? h->val[i + 1] : 0xff);
		}
	}
	return p + num;
}

static void put_huffman(const struct huffman *dc_table, const struct huffman *ac_table, bool chroma,
			bool lossless, TBufferEP *ep1)
{
	int c, num = chroma ? 2 : 1;
	uint32_t *p = (uint32_t *)ep1->tMD.pVirtualAddr;

	if (!lossless)
		p += num * (64 + 128) / 4;
	*p++ = ac_table[0].val[0] | dc_table[0].val[0] << 8 | ac_table[1].val[0] << 16 | dc_table[1].val[0] << 24;
	*p++ = 0;
	for (c = 0; c < num; c++) {
		if (!lossless)
			p = put_bits(p, &ac_table[c]);
		p = put_bits(p, &dc_table[c]);
	}
	for (c = 0; c < num; c++) {
		if (!lossless)
			p = put_codes(p, &ac_table[c], true);
		p = put_codes(p, &dc_table[c], false);
		if (lossless && c == 0) {
			Rtos_Memset(p, 0, 6 * 4);
			p += 6;
		}
	}
	Rtos_Memset(p, 0, 22 * 4);
}

#if ENC_T41
/* The original has tables for 12 bits, too.  Nothing can ask for them, and their symbols go past the
 * end of what the hardware reads. */
void JpegTables_InitHuffman(const AL_TEncSettings *s, TBufferEP *ep1)
{
	const AL_TEncChanParam *ch = &s->tChParam[0];
	const AL_TJpegHuffman *h = &s->tHuffman;
	bool chroma = AL_GET_CHROMA_MODE(ch->ePicFormat) != AL_CHROMA_4_0_0;
	bool lossless = ch->eProfile == AL_PROFILE_JPEG_LOSSLESS;
	struct huffman dc[2] = { 0 }, ac[2];
	int c;

	if (!s->eHuffmanMode) {
		put_huffman(dc_table, ac_table, chroma, lossless, ep1);
		return;
	}
	for (c = 0; c < 2; c++) {
		memcpy(dc[c].bits, h->uDcBits[c], sizeof(dc[c].bits));
		memcpy(dc[c].val, h->uDcVal[c], sizeof(h->uDcVal[c]));
		memcpy(ac[c].bits, h->uAcBits[c], sizeof(ac[c].bits));
		memcpy(ac[c].val, h->uAcVal[c], sizeof(ac[c].val));
	}
	put_huffman(dc, ac, chroma, lossless, ep1);
}
#else
void JpegTables_InitHuffman(bool chroma, bool lossless, TBufferEP *ep1)
{
	put_huffman(dc_table, ac_table, chroma, lossless, ep1);
}
#endif

/* ---- encoder ---- */
#if ENC_T41
static void configure_channel(AL_TEncCtx *ctx, AL_TEncChanParam *ch, const AL_TEncSettings *s)
{
	(void)ctx;
	ch->eEncOptions &= ~AL_OPT_CUSTOM_LDA;
	JpegTables_InitQuant(ch, s);
}
#else
static void configure_channel(AL_TEncCtx *ctx, AL_TEncChanParam *ch, const AL_TEncSettings *s)
{
	(void)ctx;
	(void)s;
	ch->eEncOptions &= ~AL_OPT_CUSTOM_LDA;
#if ENC_T31
	static const uint8_t density[][2] = { { 16, 9 }, { 1, 1 }, { 4, 3 }, { 16, 9 }, { 1, 1 } };

	assert(s->eAspectRatio < ARRAY_LEN(density));	/* the original stops at 1:1, too */
	ch->X_Density = density[s->eAspectRatio][0];
	ch->Y_Density = density[s->eAspectRatio][1];
#endif
}
#endif

static void generate_nals(AL_TEncCtx *ctx, int layer, bool vps)
{
	(void)ctx;
	(void)layer;
	(void)vps;
}

static void preprocess_ep1(AL_TEncCtx *ctx, TBufferEP *ep1)
{
#if !ENC_T41
	const AL_TEncChanParam *ch = &ctx->pSettings->tChParam[0];
	bool chroma = AL_GET_CHROMA_MODE(ch->ePicFormat) != AL_CHROMA_4_0_0;
#endif

	ep1->uFlags = 0;
	AL_CleanupMemory(ep1->tMD.pVirtualAddr, ep1->tMD.uSize);
#if ENC_T41
	JpegTables_InitHuffman(ctx->pSettings, ep1);
#else
	if (!ch->LossLess)
		JpegTables_InitQuant(ch->tRCParam.iInitialQP, chroma, ep1);
	JpegTables_InitHuffman(chroma, ch->LossLess, ep1);
#endif
	ep1->uFlags |= EP1_HAS_SCALING;
}

static void update_hls_and_write_sections(AL_TEncCtx *ctx, AL_TEncPicStatus *st, const AL_HLSInfo *hls,
					  AL_TBuffer *stream, int layer)
{
	AL_TStreamMetaData *meta = (AL_TStreamMetaData *)AL_Buffer_GetMetaData(stream, AL_META_TYPE_STREAM);
	const AL_TStreamPart *part =
		(const AL_TStreamPart *)(AL_Buffer_GetData(stream) + st->uStreamPartOffset);
	int id;

	(void)ctx;
	(void)hls;
	(void)layer;
	id = AL_StreamMetaData_AddSection(meta, part->uOffset, part->uSize, part->iUnk08, part->iUnk0c, 0);
	assert(id >= 0);
	id = AL_StreamMetaData_AddSection(meta, 0, 0, -1, -1, AL_SECTION_END_FRAME_FLAG);
	assert(id >= 0);
	(void)id;
}

void AL_CreateJpegEncoder(AL_TEncoderFuncs *e)
{
	e->preprocessEp1 = preprocess_ep1;
	e->configureChannel = configure_channel;
	e->generateNals = generate_nals;
	e->updateHlsAndWriteSections = update_hls_and_write_sections;
}
