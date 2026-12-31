/* SPDX-License-Identifier: MIT */
#include "bits.h"
#include "h264_cabac.h"
#include "helix_hdr.h"

#define CTX_SKIP_P 11	/* mb_skip_flag, no neighbour that is not skipped */

static int clip3(int lo, int hi, int v) { return v < lo ? lo : v > hi ? hi : v; }

static int start_state(const int8_t mn[2], int qp)
{
	return clip3(1, 126, (mn[0] * clip3(0, 51, qp) >> 4) + mn[1]);
}

void h264_cabac_states(uint8_t state[H264_NR_CTX], int slice_type, int qp, int model)
{
	const int8_t (*mn)[2] = h264_ctx_mn[slice_type == H264_I ? 0 : 1 + model];
	int i;

	for (i = 0; i < H264_NR_CTX; i++)
		state[i] = start_state(mn[i], qp);
}

size_t h264_write_skipped(uint8_t *buf, size_t size, unsigned mbs, int qp, int model)
{
	int pre = start_state(h264_ctx_mn[1 + model][CTX_SKIP_P], qp);
	uint8_t mps = pre > 63, state = mps ? pre - 64 : 63 - pre;
	struct cabac c;
	struct bits b;

	bits_init(&b, buf, size);
	cabac_start(&c);
	while (mbs--) {
		cabac_bin(&b, &c, &state, &mps, 1);
		cabac_terminate(&b, &c, !mbs);
	}
	if (bits_overflow(&b) || !b.n)
		return 0;
	return b.n / 8;
}
