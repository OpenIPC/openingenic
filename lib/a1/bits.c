// SPDX-License-Identifier: MIT
#include "bits.h"

void bits_init(struct bits *b, const uint8_t *data, size_t size)
{
	*b = (struct bits) { .p = data, .end = data + size };
}

static void bits_next_byte(struct bits *b)
{
	b->zeros = *b->p ? 0 : b->zeros + 1;
	b->p++;
	b->bit = 0;
	if (b->zeros >= 2 && b->p < b->end && *b->p == 3) {
		b->p++;
		b->zeros = 0;
	}
}

uint32_t bits_get(struct bits *b, unsigned int n)
{
	uint32_t val = 0;
	unsigned int take;

	while (n) {
		if (b->p >= b->end) {
			b->bad = true;
			return 0;
		}
		take = 8 - b->bit < n ? 8 - b->bit : n;
		val = val << take | ((*b->p >> (8 - b->bit - take)) &
				     ((1u << take) - 1));
		b->bit += take;
		b->count += take;
		n -= take;
		if (b->bit == 8)
			bits_next_byte(b);
	}

	return val;
}

uint32_t bits_ue(struct bits *b)
{
	unsigned int zeros = 0;

	while (!bits_get(b, 1)) {
		if (b->bad || ++zeros > 31) {
			b->bad = true;
			return 0;
		}
	}

	return (1u << zeros) - 1 + bits_get(b, zeros);
}

int32_t bits_se(struct bits *b)
{
	uint32_t k = bits_ue(b);

	return k & 1 ? (int32_t)(k / 2 + 1) : -(int32_t)(k / 2);
}

uint32_t bits_ue_max(struct bits *b, uint32_t max)
{
	uint32_t val = bits_ue(b);

	if (val > max) {
		b->bad = true;
		return 0;
	}

	return val;
}

int32_t bits_se_range(struct bits *b, int32_t min, int32_t max)
{
	int32_t val = bits_se(b);

	if (val < min || val > max) {
		b->bad = true;
		return 0;
	}

	return val;
}

bool bits_more(const struct bits *b)
{
	const uint8_t *last = b->end;
	unsigned int stop;

	while (last > b->p && !last[-1])
		last--;
	if (last == b->p)
		return false;
	last--;
	for (stop = 7; !(*last >> (7 - stop) & 1); stop--)
		;

	return b->p < last || b->bit < stop;
}

static size_t start_code(const uint8_t *data, size_t size, size_t pos)
{
	for (; pos + 3 <= size; pos++)
		if (!data[pos] && !data[pos + 1] && data[pos + 2] == 1)
			return pos;

	return size;
}

bool nal_next(const uint8_t *data, size_t size, size_t *pos,
	      const uint8_t **nal, size_t *len)
{
	size_t start, end;

	for (;;) {
		start = start_code(data, size, *pos);
		if (start == size) {
			*pos = size;
			return false;
		}
		start += 3;
		end = start_code(data, size, start);
		*pos = end;
		while (end > start && !data[end - 1])
			end--;
		if (end > start)
			break;
	}
	*nal = data + start;
	*len = end - start;

	return true;
}
