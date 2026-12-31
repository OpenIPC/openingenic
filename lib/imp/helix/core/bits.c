/* SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com> */
/* SPDX-License-Identifier: MIT */
/* Bit writer and CABAC coder, after BitStreamLite.c and Cabac.c of vcu-ctrl-sw. */
#include "bits.h"
#include "cabac_tab.h"

static const uint8_t next_lps[64] = {
	0, 0, 1, 2, 2, 4, 4, 5, 6, 7, 8, 9, 9, 11, 11, 12,
	13, 13, 15, 15, 16, 16, 18, 18, 19, 19, 21, 21, 22, 22, 23, 24,
	24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30, 31, 32, 32, 33,
	33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63
};

static void put_bit(struct bits *b, unsigned bit)
{
	if (b->n < b->max) {
		uint8_t *p = b->buf + b->n / 8, mask = 0x80 >> b->n % 8;

		if (b->n % 8 == 0)
			*p = 0;
		if (bit)
			*p |= mask;
	}
	b->n++;
}

void put_u(struct bits *b, unsigned nr, uint32_t v)
{
	while (nr--)
		put_bit(b, v >> nr & 1);
}

void put_ue(struct bits *b, uint32_t v)
{
	unsigned len = 31 - __builtin_clz(v + 1);

	put_u(b, len, 0);
	put_u(b, len + 1, v + 1);
}

void put_se(struct bits *b, int32_t v)
{
	put_ue(b, v > 0 ? 2 * v - 1 : -2 * v);
}

void put_align(struct bits *b, unsigned bit)
{
	while (b->n % 8)
		put_bit(b, bit);
}

void put_trailing(struct bits *b)
{
	put_bit(b, 1);
	put_align(b, 0);
}

static void cabac_put(struct bits *b, struct cabac *c, unsigned bit)
{
	if (c->first)
		c->first = 0;
	else
		put_bit(b, bit);
	for (; c->outstanding; c->outstanding--)
		put_bit(b, !bit);
}

static void renorm(struct bits *b, struct cabac *c)
{
	while (c->range < 0x100) {
		if (c->low >= 0x100 && c->low < 0x200) {
			c->outstanding++;
			c->low -= 0x100;
		} else {
			cabac_put(b, c, c->low >> 9);
			c->low &= 0x1ff;
		}
		c->low <<= 1;
		c->range <<= 1;
	}
}

void cabac_start(struct cabac *c)
{
	*c = (struct cabac){ .range = 0x1fe, .first = 1 };
}

void cabac_bin(struct bits *b, struct cabac *c, uint8_t *state, uint8_t *mps, unsigned bin)
{
	unsigned lps = h264_range_lps[*state][c->range >> 6 & 3];

	c->range -= lps;
	if (bin == *mps) {
		if (*state < 62)
			++*state;
	} else {
		c->low += c->range;
		c->range = lps;
		if (!*state)
			*mps = !*mps;
		*state = next_lps[*state];
	}
	renorm(b, c);
}

void cabac_terminate(struct bits *b, struct cabac *c, unsigned bin)
{
	c->range -= 2;
	if (bin) {
		c->low += c->range;
		c->range = 2;
	}
	renorm(b, c);
	if (bin) {
		cabac_put(b, c, c->low >> 9 & 1);
		put_u(b, 2, (c->low >> 7 & 3) | 1);	/* its last bit is the rbsp_stop_one_bit */
		put_align(b, 0);
	}
}
