/* SPDX-License-Identifier: MIT */
#ifndef A1_BITS_H
#define A1_BITS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Reads a NAL unit past its emulation prevention bytes. Past the end it
 * gives zeros and sets `bad`.
 */
struct bits {
	const uint8_t *p, *end;
	unsigned int bit;	/* used of *p */
	unsigned int zeros;	/* bytes in front of p */
	uint32_t count;		/* bits read, without emulation prevention */
	bool bad;
};

void bits_init(struct bits *b, const uint8_t *data, size_t size);
uint32_t bits_get(struct bits *b, unsigned int n);
uint32_t bits_ue(struct bits *b);
int32_t bits_se(struct bits *b);
/* ue(v), which is bad above max */
uint32_t bits_ue_max(struct bits *b, uint32_t max);
/* se(v), which is bad outside of min..max */
int32_t bits_se_range(struct bits *b, int32_t min, int32_t max);
/* more_rbsp_data() */
bool bits_more(const struct bits *b);

static inline bool bits_flag(struct bits *b)
{
	return bits_get(b, 1);
}

static inline void bits_skip(struct bits *b, unsigned int n)
{
	for (; n > 32; n -= 32)
		bits_get(b, 32);
	bits_get(b, n);
}

/*
 * The next NAL unit at or after *pos, without its start code and trailing
 * zeros. False at the end.
 */
bool nal_next(const uint8_t *data, size_t size, size_t *pos,
	      const uint8_t **nal, size_t *len);

#endif
