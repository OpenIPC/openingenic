/* SPDX-License-Identifier: MIT */
/* IMA/DVI ADPCM. */
#include "codec.h"

static const int8_t index_step[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static const int16_t step_table[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37,
	41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173,
	190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
	724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
	2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
	6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
	16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

/* One step of the decoder; the coder runs it to follow the decoder's state. */
static void apply(int *val, int *index, int code)
{
	int step = step_table[*index], diff = step >> 3;

	if (code & 4) diff += step;
	if (code & 2) diff += step >> 1;
	if (code & 1) diff += step >> 2;
	*val += code & 8 ? -diff : diff;
	if (*val > 32767) *val = 32767;
	if (*val < -32768) *val = -32768;
	*index += index_step[code & 7];
	if (*index < 0) *index = 0;
	if (*index > 88) *index = 88;
}

int adpcm_coder(const int16_t *in, uint8_t *out, int samples, struct adpcm_state *s)
{
	int val = s->val, index = s->index;
	uint8_t *start = out;
	int i, code, diff, step;

	for (i = 0; i < samples; i++) {
		step = step_table[index];
		diff = in[i] - val;
		code = 0;
		if (diff < 0) {
			code = 8;
			diff = -diff;
		}
		if (diff >= step) {
			code |= 4;
			diff -= step;
		}
		if (diff >= step >> 1) {
			code |= 2;
			diff -= step >> 1;
		}
		if (diff >= step >> 2) code |= 1;
		apply(&val, &index, code);
		if (i & 1) *out++ |= code;
		else *out = code << 4;
	}
	s->val = val;
	s->index = index;
	return out - start + (samples > 0 && (samples & 1));
}

int adpcm_decoder(const uint8_t *in, int16_t *out, int samples, struct adpcm_state *s)
{
	int val = s->val, index = s->index, i;

	for (i = 0; i < samples; i++) {
		apply(&val, &index, i & 1 ? in[i/2] & 15 : in[i/2] >> 4);
		out[i] = val;
	}
	s->val = val;
	s->index = index;
	return i;
}
