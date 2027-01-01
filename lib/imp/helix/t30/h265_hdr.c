/* SPDX-License-Identifier: MIT */
/* Parameter sets and slice headers of H.265 for T30: ITU-T H.265 7.3, annexes A and E. */
#include <string.h>

#include "bits.h"
#include "h265_hdr.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* what the unit is set to, as in the register list */
#define MIN_CB_LOG2	3
#define CTB_LOG2	6
#define MIN_TB_LOG2	2
#define MAX_TB_LOG2	5

static size_t bytes(const struct bits *b)
{
	return bits_overflow(b) ? 0 : b->n / 8;
}

/* profile_tier_level() of one layer */
static void put_profile(struct bits *b, const struct h265_seq *s)
{
	uint32_t compatible = 1u << (31 - s->profile);

	/* a still picture is also a Main one, and Main fits Main 10 */
	if (s->profile == 3)
		compatible |= 1u << 30;
	compatible |= 1u << 29;

	put_u(b, 2, 0);			/* general_profile_space */
	put_u(b, 1, s->high_tier);
	put_u(b, 5, s->profile);
	put_u(b, 32, compatible);
	put_u(b, 1, 1);			/* general_progressive_source_flag */
	put_u(b, 2, 0);			/* interlaced, non_packed */
	put_u(b, 1, 1);			/* general_frame_only_constraint_flag */
	put_u(b, 32, 0);		/* 43 reserved bits and one more */
	put_u(b, 12, 0);
	put_u(b, 8, s->level);
}

static void put_dpb(struct bits *b, const struct h265_seq *s)
{
	put_u(b, 1, 1);			/* sub_layer_ordering_info_present_flag */
	put_ue(b, s->refs);		/* sps_max_dec_pic_buffering_minus1 */
	put_ue(b, 0);			/* no reordering */
	put_ue(b, 1);			/* max_latency_increase_plus1 */
}

size_t h265_write_vps(uint8_t *buf, size_t size, const struct h265_seq *s)
{
	struct bits b;

	bits_init(&b, buf, size);
	put_u(&b, 4, 0);		/* vps_video_parameter_set_id */
	put_u(&b, 2, 3);		/* base layer is here, and is the only one */
	put_u(&b, 6, 0);		/* vps_max_layers_minus1 */
	put_u(&b, 3, 0);		/* vps_max_sub_layers_minus1 */
	put_u(&b, 1, 1);		/* vps_temporal_id_nesting_flag */
	put_u(&b, 16, 0xffff);
	put_profile(&b, s);
	put_dpb(&b, s);
	put_u(&b, 6, 0);		/* vps_max_layer_id */
	put_ue(&b, 0);			/* vps_num_layer_sets_minus1 */
	put_u(&b, 1, 0);		/* vps_timing_info_present_flag */
	put_u(&b, 1, 0);		/* vps_extension_flag */
	put_trailing(&b);
	return bytes(&b);
}

static void put_vui(struct bits *b, const struct h265_seq *s)
{
	const int *d = s->display;
	bool window = d[0] || d[1] || d[2] || d[3];
	int i;

	put_u(b, 4, 0);			/* aspect ratio, overscan, video signal, chroma position */
	put_u(b, 3, 0);			/* neutral chroma, fields */
	put_u(b, 1, window);		/* default_display_window_flag */
	for (i = 0; window && i < 4; i++)
		put_ue(b, d[i]);
	put_u(b, 1, 1);			/* vui_timing_info_present_flag */
	put_u(b, 32, s->num_units);
	put_u(b, 32, s->time_scale);
	put_u(b, 2, 0);			/* vui_poc_proportional_to_timing_flag, HRD */
	put_u(b, 1, 0);			/* bitstream_restriction_flag */
}

size_t h265_write_sps(uint8_t *buf, size_t size, const struct h265_seq *s)
{
	struct bits b;

	bits_init(&b, buf, size);
	put_u(&b, 4, 0);		/* sps_video_parameter_set_id */
	put_u(&b, 3, 0);		/* sps_max_sub_layers_minus1 */
	put_u(&b, 1, 1);		/* sps_temporal_id_nesting_flag */
	put_profile(&b, s);
	put_ue(&b, 0);			/* sps_seq_parameter_set_id */
	put_ue(&b, 1);			/* 4:2:0 */
	put_ue(&b, s->width);
	put_ue(&b, s->height);
	put_u(&b, 1, 0);		/* conformance_window_flag */
	put_ue(&b, 0);			/* 8 bits luma and chroma */
	put_ue(&b, 0);
	put_ue(&b, H265_POC_BITS - 4);
	put_dpb(&b, s);
	put_ue(&b, MIN_CB_LOG2 - 3);
	put_ue(&b, CTB_LOG2 - MIN_CB_LOG2);
	put_ue(&b, MIN_TB_LOG2 - 2);
	put_ue(&b, MAX_TB_LOG2 - MIN_TB_LOG2);
	put_ue(&b, 0);			/* max_transform_hierarchy_depth_inter */
	put_ue(&b, 0);			/* and _intra */
	put_u(&b, 1, 0);		/* scaling_list_enabled_flag */
	put_u(&b, 1, 0);		/* amp_enabled_flag */
	put_u(&b, 1, s->sao);
	put_u(&b, 1, 0);		/* pcm_enabled_flag */
	put_ue(&b, 0);			/* num_short_term_ref_pic_sets */
	put_u(&b, 1, 0);		/* long_term_ref_pics_present_flag */
	put_u(&b, 1, 0);		/* sps_temporal_mvp_enabled_flag */
	put_u(&b, 1, 0);		/* strong_intra_smoothing_enabled_flag */
	put_u(&b, 1, 1);		/* vui_parameters_present_flag */
	put_vui(&b, s);
	put_u(&b, 1, 0);		/* sps_extension_present_flag */
	put_trailing(&b);
	return bytes(&b);
}

size_t h265_write_pps(uint8_t *buf, size_t size, const struct h265_pic_set *p)
{
	struct bits b;

	bits_init(&b, buf, size);
	put_ue(&b, 0);			/* pps_pic_parameter_set_id */
	put_ue(&b, 0);			/* pps_seq_parameter_set_id */
	put_u(&b, 2, 0);		/* dependent slices, output_flag_present_flag */
	put_u(&b, 3, 0);		/* num_extra_slice_header_bits */
	put_u(&b, 2, 0);		/* sign hiding, cabac_init_present_flag */
	put_ue(&b, 0);			/* one reference picture */
	put_ue(&b, 0);
	put_se(&b, 0);			/* init_qp_minus26 */
	put_u(&b, 2, 0);		/* constrained intra prediction, transform skip */
	put_u(&b, 1, 1);		/* cu_qp_delta_enabled_flag */
	put_ue(&b, p->qp_depth);
	put_se(&b, p->cb_qp_offset);
	put_se(&b, p->cr_qp_offset);
	put_u(&b, 1, 0);		/* pps_slice_chroma_qp_offsets_present_flag */
	put_u(&b, 2, 0);		/* weighted prediction */
	put_u(&b, 1, 0);		/* transquant_bypass_enabled_flag */
	put_u(&b, 2, 0);		/* tiles, wavefronts */
	put_u(&b, 1, 1);		/* pps_loop_filter_across_slices_enabled_flag */
	put_u(&b, 1, 0);		/* deblocking_filter_control_present_flag */
	put_u(&b, 1, 0);		/* pps_scaling_list_data_present_flag */
	put_u(&b, 1, 0);		/* lists_modification_present_flag */
	put_ue(&b, 0);			/* log2_parallel_merge_level_minus2 */
	put_u(&b, 2, 0);		/* slice header extension, pps_extension */
	put_trailing(&b);
	return bytes(&b);
}

/* st_ref_pic_set() of the slice's own */
static void put_ref_set(struct bits *b, const struct h265_slice_head *h)
{
	unsigned before = 0;
	int i;

	put_u(b, 1, 0);			/* short_term_ref_pic_set_sps_flag */
	put_ue(b, h->nr_refs);
	put_ue(b, 0);
	for (i = 0; i < h->nr_refs; i++) {
		put_ue(b, h->ref[i] - before - 1);
		put_u(b, 1, h->used[i]);
		before = h->ref[i];
	}
}

size_t h265_write_slice(uint8_t *buf, size_t size, const struct h265_seq *s, const struct h265_slice_head *h)
{
	struct bits b;

	bits_init(&b, buf, size);
	put_u(&b, 1, 1);		/* first_slice_segment_in_pic_flag */
	if (h->idr)
		put_u(&b, 1, 0);	/* no_output_of_prior_pics_flag */
	put_ue(&b, 0);			/* slice_pic_parameter_set_id */
	put_ue(&b, h->intra ? 2 : 1);
	if (!h->idr) {
		put_u(&b, H265_POC_BITS, h->poc & ((1 << H265_POC_BITS) - 1));
		put_ref_set(&b, h);
	}
	if (s->sao) {
		put_u(&b, 1, h->sao_luma);
		put_u(&b, 1, h->sao_chroma);
	}
	if (!h->intra) {
		put_u(&b, 1, 0);	/* num_ref_idx_active_override_flag */
		put_ue(&b, 5 - h->merge_cand);
	}
	put_se(&b, h->qp - 26);
	/* 7.3.6.1 has it if the PPS allows it and SAO or deblocking is on: the PPS does, and deblocking always is. */
	put_u(&b, 1, 1);		/* slice_loop_filter_across_slices_enabled_flag */
	put_u(&b, 1, 1);		/* byte_alignment() */
	put_align(&b, 0);
	return bytes(&b);
}

static void put_ff_coded(struct bits *b, size_t v)
{
	for (; v >= 255; v -= 255)
		put_u(b, 8, 255);
	put_u(b, 8, v);
}

size_t h265_write_user_data(uint8_t *buf, size_t size, const void *data, size_t len)
{
	/* the original's: who reads the data back may look for it */
	static const uint8_t uuid[16] = {
		0x2c, 0xa2, 0xde, 0x09, 0xb5, 0x17, 0x47, 0xdb, 0xbb, 0x55, 0xa4, 0xfe, 0x7f, 0xc2, 0xfc, 0x4e
	};
	struct bits b;
	size_t head;

	bits_init(&b, buf, size);
	put_ff_coded(&b, 5);		/* user_data_unregistered */
	put_ff_coded(&b, sizeof uuid + len);
	head = b.n / 8;
	if (bits_overflow(&b) || size - head <= sizeof uuid + len)
		return 0;
	memcpy(buf + head, uuid, sizeof uuid);
	head += sizeof uuid;
	memcpy(buf + head, data, len);
	buf[head + len] = 0x80;		/* rbsp_trailing_bits() */
	return head + len + 1;
}

struct nal {
	uint8_t *p, *end;
	int zeros;
	bool full;
};

static void put_rbsp(struct nal *n, const uint8_t *rbsp, size_t len)
{
	for (; len--; rbsp++) {
		if (n->end - n->p < 2) {
			n->full = true;
			return;
		}
		if (n->zeros == 2 && *rbsp <= 3) {
			*n->p++ = 3;	/* emulation_prevention_three_byte */
			n->zeros = 0;
		}
		n->zeros = *rbsp ? 0 : n->zeros + 1;
		*n->p++ = *rbsp;
	}
}

size_t h265_write_nal(uint8_t *buf, size_t size, int type, const uint8_t *head, size_t head_len, const uint8_t *data, size_t len)
{
	const uint8_t start[] = { 0, 0, 0, 1, type << 1, 1 };	/* layer 0, temporal id 0 */
	struct nal n = { .p = buf + sizeof start, .end = buf + size };

	if (size < sizeof start)
		return 0;
	memcpy(buf, start, sizeof start);
	put_rbsp(&n, head, head_len);
	put_rbsp(&n, data, len);
	if (n.zeros) {			/* 7.4.1.1: a unit does not end with 0 */
		if (n.p == n.end)
			return 0;
		*n.p++ = 3;
	}
	return n.full ? 0 : n.p - buf;
}

/* Tables A.8 and A.9; the high tier begins with level 4 */
static const struct {
	uint8_t idc;
	uint32_t size, rate;		/* MaxLumaPs, MaxLumaSr */
	uint32_t kbit, main_kbit;	/* MaxBR of the highest tier and of the main tier */
} levels[] = {
	{ 30, 36864, 552960, 128, 128 },
	{ 60, 122880, 3686400, 1500, 1500 },
	{ 63, 245760, 7372800, 3000, 3000 },
	{ 90, 552960, 16588800, 6000, 6000 },
	{ 93, 983040, 33177600, 10000, 10000 },
	{ 120, 2228224, 66846720, 30000, 12000 },
	{ 123, 2228224, 133693440, 50000, 20000 },
	{ 150, 8912896, 267386880, 100000, 25000 },
	{ 153, 8912896, 534773760, 160000, 40000 },
	{ 156, 8912896, 1069547520, 240000, 60000 },
	{ 180, 35651584, 1069547520, 240000, 60000 },
	{ 183, 35651584, 2139095040, 480000, 120000 },
	{ 186, 35651584, 4278190080, 800000, 240000 },
};

int h265_level(unsigned width, unsigned height, uint32_t fps_num, uint32_t fps_den, uint32_t kbit)
{
	uint64_t size = (uint64_t)width * height, rate = fps_den ? size * fps_num / fps_den : 0;
	size_t i;

	for (i = 0; i < ARRAY_LEN(levels); i++)
		if (size <= levels[i].size && rate <= levels[i].rate && kbit <= levels[i].kbit &&
		    (uint64_t)width * width <= 8ull * levels[i].size && (uint64_t)height * height <= 8ull * levels[i].size)
			return levels[i].idc;
	return 0;
}

bool h265_high_tier(int level, uint32_t kbit)
{
	size_t i;

	for (i = 0; i < ARRAY_LEN(levels); i++)
		if (levels[i].idc == level)
			return kbit > levels[i].main_kbit;
	return false;
}
