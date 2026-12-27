// SPDX-License-Identifier: MIT
/* H.265 parameter sets and slice headers: ITU-T H.265, 7.3 and Annex E */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "bits.h"
#include "frame.h"
#include "h265.h"

#define EXTENDED_SAR	255

static const uint8_t h265_default_intra[64] = {
	16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 16, 17, 16, 17, 18,
	17, 18, 18, 17, 18, 21, 19, 20, 21, 20, 19, 21, 24, 22, 22, 24,
	24, 22, 22, 24, 25, 25, 27, 30, 27, 25, 25, 29, 31, 35, 35, 31,
	29, 36, 41, 44, 41, 36, 47, 54, 54, 47, 65, 70, 65, 88, 88, 115,
};

static const uint8_t h265_default_inter[64] = {
	16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 18,
	18, 18, 18, 18, 18, 20, 20, 20, 20, 20, 20, 20, 24, 24, 24, 24,
	24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 28, 28, 28, 28, 28,
	28, 33, 33, 33, 33, 33, 41, 41, 41, 41, 54, 54, 54, 71, 71, 91,
};

unsigned int h265_scan_pos(unsigned int size, unsigned int i)
{
	unsigned int x = 0, y = 0;

	while (i--) {
		if (y && x + 1 < size) {
			x++;
			y--;
		} else {
			unsigned int next = x + y + 1;

			y = MIN(next, size - 1);
			x = next - y;
		}
	}

	return y << 3 | x;
}

static void h265_default_list(struct h265_scaling *s, unsigned int size,
			      unsigned int matrix)
{
	if (size == 0)
		memset(s->coef[0][matrix], 16, 64);
	else
		memcpy(s->coef[size][matrix], matrix < 3 ?
		       h265_default_intra : h265_default_inter, 64);
	if (size > 1)
		s->dc[size - 2][matrix] = 16;
}

static void h265_default_scaling(struct h265_scaling *s)
{
	unsigned int size, matrix;

	for (size = 0; size < 4; size++)
		for (matrix = 0; matrix < 6; matrix++)
			h265_default_list(s, size, matrix);
}

static void h265_parse_scaling(struct bits *b, struct h265_scaling *s)
{
	unsigned int size, matrix, i, step, delta, num;

	h265_default_scaling(s);
	for (size = 0; size < 4; size++) {
		step = size == 3 ? 3 : 1;
		num = size ? 64 : 16;
		for (matrix = 0; matrix < 6; matrix += step) {
			int next = 8;

			if (!bits_flag(b)) {
				delta = bits_ue_max(b, matrix / step) * step;
				if (!delta) {
					h265_default_list(s, size, matrix);
					continue;
				}
				memcpy(s->coef[size][matrix],
				       s->coef[size][matrix - delta], 64);
				if (size > 1)
					s->dc[size - 2][matrix] =
						s->dc[size - 2][matrix - delta];
				continue;
			}
			if (size > 1) {
				next = bits_se_range(b, -7, 247) + 8;
				s->dc[size - 2][matrix] = next;
			}
			for (i = 0; i < num; i++) {
				next = (next + bits_se_range(b, -128, 127) +
					256) % 256;
				/* 0 is not allowed */
				if (!next)
					b->bad = true;
				s->coef[size][matrix][i] = next;
			}
			if (b->bad)
				return;
		}
	}
}

/* general_profile_idc */
static unsigned int h265_parse_profile(struct bits *b, unsigned int sub_layers)
{
	uint8_t present[8] = { 0 };
	unsigned int i, profile;

	bits_skip(b, 3);
	profile = bits_get(b, 5);
	bits_skip(b, 80 + 8);
	for (i = 0; i < sub_layers; i++)
		present[i] = bits_get(b, 2);
	if (sub_layers)
		bits_skip(b, 2 * (8 - sub_layers));
	for (i = 0; i < sub_layers; i++) {
		if (present[i] & 2)
			bits_skip(b, 88);
		if (present[i] & 1)
			bits_skip(b, 8);
	}

	return profile;
}

static bool h265_add_ref(struct h265_rps *rps, int32_t delta, bool used)
{
	unsigned int n = rps->num_neg + rps->num_pos;

	if (n == H265_MAX_REFS || delta < -32768 || delta > 32767 || !delta)
		return false;
	rps->delta_poc[n] = delta;
	if (used)
		rps->used |= 1 << n;
	if (delta < 0)
		rps->num_neg++;
	else
		rps->num_pos++;

	return true;
}

/* 7.4.8: the set `ref` moved by delta, less what `keep` leaves out */
static bool h265_inter_rps(struct h265_rps *rps, const struct h265_rps *ref,
			   int32_t delta, uint32_t used, uint32_t keep)
{
	int num = ref->num_neg + ref->num_pos, i;
	int32_t d;

	for (i = num - 1; i >= ref->num_neg; i--) {
		d = ref->delta_poc[i] + delta;
		if (d < 0 && keep >> i & 1 && !h265_add_ref(rps, d, used >> i & 1))
			return false;
	}
	if (delta < 0 && keep >> num & 1 &&
	    !h265_add_ref(rps, delta, used >> num & 1))
		return false;
	for (i = 0; i < ref->num_neg; i++) {
		d = ref->delta_poc[i] + delta;
		if (d < 0 && keep >> i & 1 && !h265_add_ref(rps, d, used >> i & 1))
			return false;
	}
	for (i = ref->num_neg - 1; i >= 0; i--) {
		d = ref->delta_poc[i] + delta;
		if (d > 0 && keep >> i & 1 && !h265_add_ref(rps, d, used >> i & 1))
			return false;
	}
	if (delta > 0 && keep >> num & 1 &&
	    !h265_add_ref(rps, delta, used >> num & 1))
		return false;
	for (i = ref->num_neg; i < num; i++) {
		d = ref->delta_poc[i] + delta;
		if (d > 0 && keep >> i & 1 && !h265_add_ref(rps, d, used >> i & 1))
			return false;
	}

	return true;
}

/* idx == sps->num_rps: the one in a slice header */
static void h265_parse_rps(struct bits *b, const struct h265_sps *sps,
			   unsigned int idx, struct h265_rps *rps)
{
	unsigned int num_neg, num_pos, i;
	int32_t delta;

	memset(rps, 0, sizeof(*rps));
	if (idx && bits_flag(b)) {
		const struct h265_rps *ref;
		uint32_t used = 0, keep = 0;
		unsigned int back = 1;
		bool sign;

		if (idx == sps->num_rps)
			back = bits_ue_max(b, idx - 1) + 1;
		ref = &sps->rps[idx - back];
		sign = bits_flag(b);
		delta = bits_ue_max(b, 32767) + 1;
		if (sign)
			delta = -delta;
		for (i = 0; i <= (unsigned int)ref->num_neg + ref->num_pos; i++) {
			if (bits_flag(b)) {
				used |= 1u << i;
				keep |= 1u << i;
			} else if (bits_flag(b)) {
				keep |= 1u << i;
			}
		}
		if (b->bad || !h265_inter_rps(rps, ref, delta, used, keep))
			b->bad = true;
		return;
	}

	num_neg = bits_ue_max(b, H265_MAX_REFS);
	num_pos = bits_ue_max(b, H265_MAX_REFS - num_neg);
	for (i = 0, delta = 0; i < num_neg && !b->bad; i++) {
		delta -= bits_ue_max(b, 32767) + 1;
		if (!h265_add_ref(rps, delta, bits_flag(b)))
			b->bad = true;
	}
	for (i = 0, delta = 0; i < num_pos && !b->bad; i++) {
		delta += bits_ue_max(b, 32767) + 1;
		if (!h265_add_ref(rps, delta, bits_flag(b)))
			b->bad = true;
	}
}

static void h265_parse_vui(struct bits *b, struct h265_sps *sps)
{
	unsigned int matrix;

	if (bits_flag(b) && bits_get(b, 8) == EXTENDED_SAR)
		bits_skip(b, 32);
	if (bits_flag(b))
		bits_skip(b, 1);
	if (bits_flag(b)) {
		bits_skip(b, 3);
		sps->full_range = bits_flag(b);
		if (bits_flag(b)) {
			bits_skip(b, 16);
			matrix = bits_get(b, 8);
			sps->bt601 = matrix >= 4 && matrix <= 6;
		}
	}
}

int h265_parse_sps(struct h265_params *params, const uint8_t *nal, size_t len)
{
	unsigned int sub_layers, id, i, latency;
	uint32_t crop[4] = { 0 };
	struct h265_sps *sps;
	int ret = -EBADMSG;
	struct bits b;

	if (len < 3)
		return -EBADMSG;
	sps = calloc(1, sizeof(*sps));
	if (!sps)
		return -ENOMEM;
	bits_init(&b, nal + 2, len - 2);
	bits_skip(&b, 4);
	sub_layers = bits_get(&b, 3);
	if (sub_layers > 6)
		goto err;
	bits_skip(&b, 1);
	/* Main, Main 10 and Main Still Picture; the others have more tools */
	if (h265_parse_profile(&b, sub_layers) > 3)
		goto unsupported;
	id = bits_ue_max(&b, H265_MAX_SPS - 1);
	if (bits_ue_max(&b, 3) != 1)
		goto unsupported;
	sps->width = bits_ue_max(&b, 16384);
	sps->height = bits_ue_max(&b, 16384);
	if (bits_flag(&b))
		for (i = 0; i < 4; i++)
			crop[i] = 2 * bits_ue_max(&b, 8192);
	if (bits_ue_max(&b, 8) | bits_ue_max(&b, 8))
		goto unsupported;
	sps->log2_max_poc_lsb = bits_ue_max(&b, 12) + 4;
	i = bits_flag(&b) ? 0 : sub_layers;
	for (; i <= sub_layers; i++) {
		sps->dpb_size = bits_ue_max(&b, 15) + 1;
		sps->num_reorder = bits_ue_max(&b, sps->dpb_size - 1);
		latency = bits_ue(&b);
		sps->max_latency = latency ?
				   sps->num_reorder + MIN(latency, 65536) - 1 : 0;
	}
	sps->log2_min_cb = bits_ue_max(&b, 3) + 3;
	sps->log2_ctb = sps->log2_min_cb + bits_ue_max(&b, 3);
	sps->log2_min_tb = bits_ue_max(&b, 3) + 2;
	sps->log2_max_tb = sps->log2_min_tb + bits_ue_max(&b, 3);
	sps->max_depth_inter = bits_ue_max(&b, 4);
	sps->max_depth_intra = bits_ue_max(&b, 4);
	if (b.bad || !sps->width || !sps->height || sps->log2_ctb < 4 ||
	    sps->log2_ctb > 6 || sps->log2_min_tb >= sps->log2_min_cb ||
	    sps->log2_max_tb > MIN(sps->log2_ctb, 5) ||
	    (sps->width | sps->height) & ((1 << sps->log2_min_cb) - 1) ||
	    crop[0] + crop[1] >= sps->width || crop[2] + crop[3] >= sps->height)
		goto err;
	sps->crop_x = crop[0];
	sps->crop_y = crop[2];
	sps->crop_width = sps->width - crop[0] - crop[1];
	sps->crop_height = sps->height - crop[2] - crop[3];

	sps->scaling_enabled = bits_flag(&b);
	if (sps->scaling_enabled) {
		h265_default_scaling(&sps->scaling);
		if (bits_flag(&b))
			h265_parse_scaling(&b, &sps->scaling);
	}
	sps->amp = bits_flag(&b);
	sps->sao = bits_flag(&b);
	sps->pcm = bits_flag(&b);
	if (sps->pcm) {
		sps->pcm_bits_y = bits_get(&b, 4) + 1;
		sps->pcm_bits_c = bits_get(&b, 4) + 1;
		sps->log2_min_pcm = bits_ue_max(&b, 2) + 3;
		sps->log2_max_pcm = sps->log2_min_pcm + bits_ue_max(&b, 2);
		sps->pcm_loop_filter_disabled = bits_flag(&b);
		if (sps->pcm_bits_y > 8 || sps->pcm_bits_c > 8 ||
		    sps->log2_max_pcm > MIN(sps->log2_ctb, 5))
			goto err;
	}
	sps->num_rps = bits_ue_max(&b, H265_MAX_RPS);
	for (i = 0; i < sps->num_rps && !b.bad; i++)
		h265_parse_rps(&b, sps, i, &sps->rps[i]);
	sps->long_term_present = bits_flag(&b);
	if (sps->long_term_present) {
		sps->num_long_term = bits_ue_max(&b, 32);
		for (i = 0; i < sps->num_long_term; i++) {
			sps->lt_poc_lsb[i] = bits_get(&b, sps->log2_max_poc_lsb);
			sps->lt_used |= (uint32_t)bits_flag(&b) << i;
		}
	}
	sps->temporal_mvp = bits_flag(&b);
	sps->strong_intra = bits_flag(&b);
	if (b.bad)
		goto err;
	/* what is wrong in the VUI does not matter to the decoding */
	if (bits_flag(&b))
		h265_parse_vui(&b, sps);

	free(params->sps[id]);
	params->sps[id] = sps;

	return 0;

unsupported:
	if (!b.bad)
		ret = -EOPNOTSUPP;
err:
	free(sps);
	return ret;
}

int h265_parse_pps(struct h265_params *params, const uint8_t *nal, size_t len)
{
	struct h265_pps *pps;
	unsigned int id, i;
	int ret = -EBADMSG;
	struct bits b;

	if (len < 3)
		return -EBADMSG;
	pps = calloc(1, sizeof(*pps));
	if (!pps)
		return -ENOMEM;
	bits_init(&b, nal + 2, len - 2);
	id = bits_ue_max(&b, H265_MAX_PPS - 1);
	pps->sps_id = bits_ue_max(&b, H265_MAX_SPS - 1);
	pps->dependent_slices = bits_flag(&b);
	pps->output_flag_present = bits_flag(&b);
	pps->extra_slice_header_bits = bits_get(&b, 3);
	pps->sign_hiding = bits_flag(&b);
	pps->cabac_init_present = bits_flag(&b);
	pps->num_ref_idx[0] = bits_ue_max(&b, 14) + 1;
	pps->num_ref_idx[1] = bits_ue_max(&b, 14) + 1;
	pps->init_qp = bits_se_range(&b, -26, 25) + 26;
	pps->constrained_intra = bits_flag(&b);
	pps->transform_skip = bits_flag(&b);
	pps->cu_qp_delta = bits_flag(&b);
	if (pps->cu_qp_delta)
		pps->cu_qp_delta_depth = bits_ue_max(&b, 3);
	pps->cb_qp_offset = bits_se_range(&b, -12, 12);
	pps->cr_qp_offset = bits_se_range(&b, -12, 12);
	pps->slice_chroma_qp = bits_flag(&b);
	pps->weighted_pred = bits_flag(&b);
	pps->weighted_bipred = bits_flag(&b);
	pps->transquant_bypass = bits_flag(&b);
	pps->tiles = bits_flag(&b);
	pps->entropy_sync = bits_flag(&b);
	pps->num_cols = pps->num_rows = 1;
	pps->uniform = true;
	pps->loop_filter_across_tiles = true;
	if (pps->tiles) {
		pps->num_cols = bits_ue_max(&b, H265_MAX_TILE_COLS - 1) + 1;
		pps->num_rows = bits_ue_max(&b, H265_MAX_TILE_ROWS - 1) + 1;
		pps->uniform = bits_flag(&b);
		if (!pps->uniform) {
			for (i = 0; i + 1 < pps->num_cols; i++)
				pps->col_width[i] = bits_ue_max(&b, 1023) + 1;
			for (i = 0; i + 1 < pps->num_rows; i++)
				pps->row_height[i] = bits_ue_max(&b, 1023) + 1;
		}
		pps->loop_filter_across_tiles = bits_flag(&b);
	}
	pps->loop_filter_across_slices = bits_flag(&b);
	pps->deblocking_control = bits_flag(&b);
	if (pps->deblocking_control) {
		pps->deblocking_override = bits_flag(&b);
		pps->deblocking_disabled = bits_flag(&b);
		if (!pps->deblocking_disabled) {
			pps->beta_offset_div2 = bits_se_range(&b, -6, 6);
			pps->tc_offset_div2 = bits_se_range(&b, -6, 6);
		}
	}
	pps->scaling_present = bits_flag(&b);
	if (pps->scaling_present)
		h265_parse_scaling(&b, &pps->scaling);
	pps->lists_modification = bits_flag(&b);
	pps->log2_parallel_merge = bits_ue_max(&b, 4) + 2;
	pps->slice_header_extension = bits_flag(&b);
	if (b.bad)
		goto err;
	/* the range, multilayer, 3D and screen content extensions */
	if (bits_flag(&b) && bits_get(&b, 4)) {
		ret = -EOPNOTSUPP;
		goto err;
	}

	free(params->pps[id]);
	params->pps[id] = pps;

	return 0;

err:
	free(pps);
	return ret;
}

bool h265_tile_sizes(const struct h265_sps *sps, const struct h265_pps *pps,
		     uint16_t cols[H265_MAX_TILE_COLS],
		     uint16_t rows[H265_MAX_TILE_ROWS])
{
	unsigned int size[2] = {
		ALIGN(sps->width, 1u << sps->log2_ctb) >> sps->log2_ctb,
		ALIGN(sps->height, 1u << sps->log2_ctb) >> sps->log2_ctb,
	};
	const uint16_t *coded[2] = { pps->col_width, pps->row_height };
	unsigned int num[2] = { pps->num_cols, pps->num_rows };
	uint16_t *out[2] = { cols, rows };
	unsigned int i, k, used;

	for (k = 0; k < 2; k++) {
		if (num[k] > size[k])
			return false;
		used = 0;
		for (i = 0; i < num[k]; i++) {
			if (i + 1 == num[k])
				out[k][i] = size[k] - used;
			else if (pps->uniform)
				out[k][i] = (i + 1) * size[k] / num[k] -
					    i * size[k] / num[k];
			else
				out[k][i] = coded[k][i];
			used += out[k][i];
			if (used > size[k] || !out[k][i])
				return false;
		}
	}

	return true;
}

static unsigned int h265_ceil_log2(unsigned int n)
{
	unsigned int bits = 0;

	while ((1u << bits) < n)
		bits++;

	return bits;
}

static void h265_parse_long_term(struct bits *b, const struct h265_sps *sps,
				 struct h265_slice *slice)
{
	unsigned int in_sps = 0, num, i;
	unsigned int room = H265_MAX_REFS - slice->rps.num_neg -
			    slice->rps.num_pos;
	uint32_t delta_msb = 0;

	if (sps->num_long_term)
		in_sps = bits_ue_max(b, MIN(sps->num_long_term, room));
	num = in_sps + bits_ue_max(b, room - in_sps);
	for (i = 0; i < num && !b->bad; i++) {
		if (i < in_sps) {
			unsigned int idx = bits_get(b,
					h265_ceil_log2(sps->num_long_term));

			if (idx >= sps->num_long_term) {
				b->bad = true;
				return;
			}
			slice->lt[i].poc = sps->lt_poc_lsb[idx];
			slice->lt[i].used = sps->lt_used >> idx & 1;
		} else {
			slice->lt[i].poc = bits_get(b, sps->log2_max_poc_lsb);
			slice->lt[i].used = bits_flag(b);
		}
		if (i == 0 || i == in_sps)
			delta_msb = 0;
		slice->lt[i].has_msb = bits_flag(b);
		if (slice->lt[i].has_msb)
			delta_msb += bits_ue(b);
		/* relative to the picture's own, which the decoder knows */
		if (slice->lt[i].has_msb)
			slice->lt[i].poc -= slice->poc_lsb +
				(delta_msb << sps->log2_max_poc_lsb);
	}
	slice->num_long_term = num;
}

int h265_parse_slice(const struct h265_params *params, const uint8_t *nal,
		     size_t len, struct h265_slice *slice)
{
	const struct h265_pps *pps;
	const struct h265_sps *sps;
	unsigned int start, idx;
	struct bits b;

	memset(slice, 0, sizeof(*slice));
	if (len < 3)
		return -EBADMSG;
	slice->nal_type = nal[0] >> 1 & 0x3f;
	slice->temporal_id = (nal[1] & 7) - 1;
	bits_init(&b, nal + 2, len - 2);
	slice->first = bits_flag(&b);
	if (h265_is_irap(slice->nal_type))
		bits_skip(&b, 1);
	slice->pps_id = bits_ue_max(&b, H265_MAX_PPS - 1);
	pps = b.bad ? NULL : params->pps[slice->pps_id];
	sps = pps ? params->sps[pps->sps_id] : NULL;
	if (!sps || !(nal[1] & 7))
		return -EBADMSG;
	if (!slice->first)
		return 0;

	bits_skip(&b, pps->extra_slice_header_bits);
	slice->type = bits_ue_max(&b, 2);
	if (h265_is_irap(slice->nal_type) && slice->type != 2)
		return -EBADMSG;
	start = b.count;
	slice->output = !pps->output_flag_present || bits_flag(&b);
	if (!h265_is_idr(slice->nal_type)) {
		slice->poc_lsb = bits_get(&b, sps->log2_max_poc_lsb);
		if (!bits_flag(&b)) {
			h265_parse_rps(&b, sps, sps->num_rps, &slice->rps);
		} else {
			idx = bits_get(&b, h265_ceil_log2(sps->num_rps));
			if (idx >= sps->num_rps)
				return -EBADMSG;
			slice->rps = sps->rps[idx];
		}
		if (sps->long_term_present)
			h265_parse_long_term(&b, sps, slice);
	}
	slice->skip_bits = b.count - start;

	return b.bad ? -EBADMSG : 0;
}
