/* SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com> */
/* SPDX-License-Identifier: MIT */
/* Bit writer and CABAC coder, after lib_bitstream of vcu-ctrl-sw. */
#ifndef BITS_H
#define BITS_H

#include <stdbool.h>
#include <stdint.h>

struct bits {
	uint8_t *buf;
	unsigned n, max;	/* bits; n also counts what did not fit */
};

static inline void bits_init(struct bits *b, void *buf, unsigned bytes)
{
	*b = (struct bits){ buf, 0, bytes * 8 };
}
static inline bool bits_overflow(const struct bits *b) { return b->n > b->max; }

void put_u(struct bits *, unsigned nr, uint32_t);
void put_ue(struct bits *, uint32_t);
void put_se(struct bits *, int32_t);
void put_align(struct bits *, unsigned bit);
void put_trailing(struct bits *);	/* rbsp_trailing_bits() */

struct cabac {
	unsigned low, range, outstanding, first;
};

void cabac_start(struct cabac *);
void cabac_bin(struct bits *, struct cabac *, uint8_t *state, uint8_t *mps, unsigned bin);
void cabac_terminate(struct bits *, struct cabac *, unsigned bin);	/* bin 1 also ends the slice data */

#endif /* BITS_H */
