/* SPDX-License-Identifier: MIT */
/* JPEG headers (ITU-T T.81 annex B) and the quantiser memory of the JPEG core. */
#include <string.h>

#include "helix_hdr.h"
#include "jpeg_tab.h"

enum { SOF0 = 0xc0, DHT = 0xc4, SOI = 0xd8, EOI = 0xd9, SOS = 0xda, DQT = 0xdb };

static uint8_t *marker(uint8_t *p, unsigned code, unsigned len)
{
	*p++ = 0xff;
	*p++ = code;
	if (len) {
		*p++ = len >> 8;
		*p++ = len;
	}
	return p;
}

static uint8_t *copy(uint8_t *p, const void *from, size_t len)
{
	memcpy(p, from, len);
	return p + len;
}

static uint8_t *huffman(uint8_t *p, unsigned class_id, const struct jpeg_huffman *t)
{
	unsigned codes = 0;
	int i;

	for (i = 0; i < 16; i++)
		codes += t->bits[i];
	p = marker(p, DHT, 2 + 1 + 16 + codes);
	*p++ = class_id;
	p = copy(p, t->bits, 16);
	return copy(p, t->val, codes);
}

size_t jpeg_write_header(uint8_t *buf, size_t size, unsigned width, unsigned height, const uint8_t quant[128])
{
	const uint8_t frame[] = {
		8, height >> 8, height, width >> 8, width,
		3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1,	/* component, sampling factors, quantiser */
	};
	static const uint8_t scan[] = { 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0 };
	uint8_t *p = buf;
	int i;

	if (size < JPEG_HEADER_SIZE)
		return 0;
	p = marker(p, SOI, 0);
	for (i = 0; i < 2; i++) {
		p = marker(p, DQT, 2 + 1 + 64);
		*p++ = i;
		p = copy(p, quant + 64 * i, 64);
	}
	p = copy(marker(p, SOF0, 2 + sizeof(frame)), frame, sizeof(frame));
	for (i = 0; i < 2; i++) {
		p = huffman(p, i, &jpeg_huff_dc[i]);
		p = huffman(p, 0x10 | i, &jpeg_huff_ac[i]);
	}
	p = copy(marker(p, SOS, 2 + sizeof(scan)), scan, sizeof(scan));
	return p - buf;
}

size_t jpeg_write_tail(uint8_t *buf, size_t size)
{
	if (size < 2)
		return 0;
	marker(buf, EOI, 0);
	return 2;
}

/* The core computes (c * m + (1 << (10 + shift))) >> (11 + shift); is that c / q rounded, for all it can meet? */
static bool exact(unsigned m, unsigned shift, unsigned q)
{
	unsigned c;

	for (c = 0; c < 1024; c++) {
		int err = 2 * (int)(((c * m + (1u << (10 + shift))) >> (11 + shift)) * q) - 2 * (int)c;

		if (err > (int)q || err < -(int)q)
			return false;
	}
	return true;
}

static uint32_t quant_word(unsigned q)
{
	unsigned shift = 0, m;

	if (q < 2)
		return q;	/* 2048 does not fit; the original has 1 here, what the core makes of it is not known */
	for (;; shift++) {
		m = ((4096u << shift) + q) / (2 * q);
		if (m >= 128 && exact(m, shift, q))
			return shift << 11 | m;
	}
}

void jpeg_quant_words(uint32_t word[256], const uint8_t quant[128])
{
	int i, j;

	memset(word, 0, 256 * sizeof(*word));
	for (i = 0; i < 128; i++) {
		for (j = i - 1; j >= 0 && quant[j] != quant[i]; j--)
			;
		word[i] = j < 0 ? quant_word(quant[i]) : word[j];
	}
}
