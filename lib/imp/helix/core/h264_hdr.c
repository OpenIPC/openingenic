/* SPDX-License-Identifier: MIT */
/* Parameter sets, SEI, slice headers and NAL units: ITU-T H.264 7.3, 7.4.1, annexes A, B and E. */
#include <string.h>

#include "bits.h"
#include "helix_hdr.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define EXTENDED_SAR 255

/* Table A-1 */
static const struct level {
	uint8_t level;
	uint16_t mv;			/* MaxVmvR */
	uint32_t rate, size, dpb;	/* MaxMBPS, MaxFS, MaxDpbMbs */
} levels[] = {
	{ 10, 64, 1485, 99, 396 },		{ 11, 128, 3000, 396, 900 },
	{ 12, 128, 6000, 396, 2376 },		{ 13, 128, 11880, 396, 2376 },
	{ 20, 128, 11880, 396, 2376 },		{ 21, 256, 19800, 792, 4752 },
	{ 22, 256, 20250, 1620, 8100 },		{ 30, 256, 40500, 1620, 8100 },
	{ 31, 512, 108000, 3600, 18000 },	{ 32, 512, 216000, 5120, 20480 },
	{ 40, 512, 245760, 8192, 32768 },	{ 41, 512, 245760, 8192, 32768 },
	{ 42, 512, 522240, 8704, 34816 },	{ 50, 512, 589824, 22080, 110400 },
	{ 51, 512, 983040, 36864, 184320 },	{ 52, 512, 2073600, 36864, 184320 },
	{ 9, 64, 1485, 99, 396 },		/* 1b; behind 10, so never chosen */
};

static const struct level *find_level(int level)
{
	static const struct level none;
	size_t i;

	for (i = 0; i < ARRAY_LEN(levels); i++)
		if (levels[i].level == level)
			return &levels[i];
	return &none;
}

unsigned h264_level_mv(int level)
{
	return find_level(level)->mv;
}

bool h264_level_fits(int level, const struct h264_level_use *u, h264_warn_fn *warn, void *arg)
{
	const struct level *l = find_level(level);
	unsigned w = (u->width + 15) / 16, h = (u->height + 15) / 16, mbs = w * h;
	uint32_t rate = u->fps_den ? (uint64_t)mbs * u->fps_num / u->fps_den : 0;
	bool size = mbs > l->size || w * w > 8 * l->size || h * h > 8 * l->size;
	bool dpb = mbs * u->refs > l->dpb, mv = u->mv_range > l->mv, speed = rate > l->rate;

	if (warn && size)
		warn(arg, "frame MB size (%ux%u) > level limit (%u)\n", w, h, l->size);
	if (warn && dpb)
		warn(arg, "DPB size (%u frames, %u mbs) > level limit (%u frames, %u mbs)\n", u->refs, mbs * u->refs, l->dpb / mbs, l->dpb);
	if (warn && mv)
		warn(arg, "MV range (%d) > level limit (%u)\n", u->mv_range, l->mv);
	if (warn && speed)
		warn(arg, "MB rate (%u) > level limit (%u)\n", rate, l->rate);
	return !size && !dpb && !mv && !speed;
}

int h264_level(const struct h264_level_use *use)
{
	size_t i;

	for (i = 0; i < ARRAY_LEN(levels); i++)
		if (h264_level_fits(levels[i].level, use, NULL, NULL))
			return levels[i].level;
	return 0;
}

static size_t bytes(const struct bits *b)
{
	return bits_overflow(b) ? 0 : b->n / 8;
}

static void put_sample_aspect(struct bits *b, unsigned w, unsigned h)
{
	static const uint8_t table[][2] = {	/* E-1, from aspect_ratio_idc 1 */
		{ 1, 1 }, { 12, 11 }, { 10, 11 }, { 16, 11 }, { 40, 33 }, { 24, 11 }, { 20, 11 }, { 32, 11 },
		{ 80, 33 }, { 18, 11 }, { 15, 11 }, { 64, 33 }, { 160, 99 }, { 4, 3 }, { 3, 2 }, { 2, 1 },
	};
	size_t i;

	put_u(b, 1, w && h);
	if (!w || !h)
		return;
	for (i = 0; i < ARRAY_LEN(table); i++)
		if (w == table[i][0] && h == table[i][1]) {
			put_u(b, 8, i + 1);
			return;
		}
	put_u(b, 8, EXTENDED_SAR);
	put_u(b, 16, w & 0xffff);
	put_u(b, 16, h & 0xffff);
}

static int known(int v, int max)
{
	return v < 0 || v > max ? 2 : v;
}

static void put_video_signal(struct bits *b, const struct h264_seq *s)
{
	int format = known(s->video_format, 5) == s->video_format ? s->video_format : 5;
	int primaries = known(s->primaries, 9), transfer = known(s->transfer, 15), matrix = known(s->matrix, 10);
	bool colours = primaries != 2 || transfer != 2 || matrix != 2, full = s->full_range == 1;

	put_u(b, 1, format != 5 || full || colours);
	if (format == 5 && !full && !colours)
		return;
	put_u(b, 3, format);
	put_u(b, 1, full);
	put_u(b, 1, colours);
	if (colours) {
		put_u(b, 8, primaries);
		put_u(b, 8, transfer);
		put_u(b, 8, matrix);
	}
}

static void put_vui(struct bits *b, const struct h264_seq *s)
{
	bool overscan = s->overscan == 1 || s->overscan == 2, chroma = s->chroma_loc > 0 && s->chroma_loc <= 5;
	bool timing = s->num_units && s->time_scale;

	put_sample_aspect(b, s->sar_width, s->sar_height);
	put_u(b, 1, overscan);
	if (overscan)
		put_u(b, 1, s->overscan == 2);
	put_video_signal(b, s);
	put_u(b, 1, chroma);
	if (chroma) {
		put_ue(b, s->chroma_loc);	/* top field */
		put_ue(b, s->chroma_loc);
	}
	put_u(b, 1, timing);
	if (timing) {
		put_u(b, 32, s->num_units);
		put_u(b, 32, s->time_scale * 2);	/* counts fields */
		put_u(b, 1, 1);		/* fixed_frame_rate_flag */
	}
	put_u(b, 2, 0);		/* no HRD parameters, NAL and VCL */
	put_u(b, 1, 0);		/* pic_struct_present_flag */
	put_u(b, 1, 0);		/* bitstream_restriction_flag */
}

size_t h264_write_sps(uint8_t *buf, size_t size, const struct h264_seq *s)
{
	unsigned mb_width = (s->width + 15) / 16, mb_height = (s->height + 15) / 16;
	unsigned right = s->crop_right + mb_width * 16 - s->width, bottom = s->crop_bottom + mb_height * 16 - s->height;
	bool crop = s->crop_left || s->crop_top || right || bottom;
	struct bits b;

	bits_init(&b, buf, size);
	put_u(&b, 8, s->profile);
	put_u(&b, 1, s->profile == 66);		/* constraint_set0_flag */
	put_u(&b, 1, s->profile <= 77);
	put_u(&b, 6, 0);
	put_u(&b, 8, s->level);
	put_ue(&b, s->id);
	if (s->profile >= 100) {
		put_ue(&b, 1);		/* 4:2:0 */
		put_ue(&b, 0);		/* 8 bits luma, */
		put_ue(&b, 0);		/* chroma */
		put_u(&b, 1, s->bypass);	/* qpprime_y_zero_transform_bypass_flag */
		put_u(&b, 1, 0);	/* the scaling lists are in the picture parameter set */
	}
	put_ue(&b, H264_FRAME_NUM_BITS - 4);
	put_ue(&b, 2);			/* pic_order_cnt_type: output in the order of coding */
	put_ue(&b, s->refs);
	put_u(&b, 1, 1);		/* gaps_in_frame_num_value_allowed_flag */
	put_ue(&b, mb_width - 1);
	put_ue(&b, mb_height - 1);
	put_u(&b, 1, 1);		/* frame_mbs_only_flag */
	put_u(&b, 1, 1);		/* direct_8x8_inference_flag */
	put_u(&b, 1, crop);
	if (crop) {			/* in chroma samples */
		put_ue(&b, s->crop_left / 2);
		put_ue(&b, right / 2);
		put_ue(&b, s->crop_top / 2);
		put_ue(&b, bottom / 2);
	}
	put_u(&b, 1, 1);		/* vui_parameters_present_flag */
	put_vui(&b, s);
	put_trailing(&b);
	return bytes(&b);
}

/*
 * The quantiser of the hardware weights the 4x4 coefficients alike and the 8x8 ones by the default lists of
 * table 7-4, each entry raised by 10.  In zigzag order, runs of equal entries as { value, how many }.
 */
static const uint8_t list8_intra[][2] = {
	{ 16, 1 }, { 20, 2 }, { 23, 1 }, { 21, 1 }, { 23, 1 }, { 26, 4 }, { 28, 5 }, { 33, 6 }, { 35, 7 }, { 37, 8 },
	{ 39, 7 }, { 41, 6 }, { 43, 5 }, { 46, 4 }, { 48, 3 }, { 50, 2 }, { 52, 1 }, { 0 }
};
static const uint8_t list8_inter[][2] = {
	{ 19, 1 }, { 23, 2 }, { 25, 1 }, { 23, 1 }, { 25, 1 }, { 27, 4 }, { 29, 5 }, { 31, 6 }, { 32, 7 }, { 34, 8 },
	{ 35, 7 }, { 37, 6 }, { 38, 5 }, { 40, 4 }, { 42, 3 }, { 43, 2 }, { 45, 1 }, { 0 }
};

static void put_scaling_list(struct bits *b, const uint8_t (*run)[2])
{
	int last = 8, i;

	put_u(b, 1, 1);		/* pic_scaling_list_present_flag */
	for (; run[0][1]; run++)
		for (i = 0; i < run[0][1]; i++) {
			put_se(b, run[0][0] - last);
			last = run[0][0];
		}
}

static void put_flat_list(struct bits *b)
{
	put_u(b, 1, 1);
	put_se(b, 16 - 8);
	put_se(b, 0 - 16);	/* a next scale of 0: the rest is as the last */
}

size_t h264_write_pps(uint8_t *buf, size_t size, const struct h264_pic_set *p)
{
	struct bits b;

	bits_init(&b, buf, size);
	put_ue(&b, p->id);
	put_ue(&b, p->id);		/* seq_parameter_set_id */
	put_u(&b, 1, p->cabac);
	put_u(&b, 1, 0);		/* bottom_field_pic_order_in_frame_present_flag */
	put_ue(&b, 0);			/* one slice group */
	put_ue(&b, p->refs - 1);	/* num_ref_idx_l0_default_active_minus1 */
	put_ue(&b, 0);
	put_u(&b, 1, p->weighted);
	put_u(&b, 2, 0);		/* weighted_bipred_idc */
	put_se(&b, p->init_qp - 26);
	put_se(&b, 0);			/* pic_init_qs */
	put_se(&b, p->chroma_qp_offset);
	put_u(&b, 1, 1);		/* deblocking_filter_control_present_flag */
	put_u(&b, 1, 0);		/* constrained_intra_pred_flag */
	put_u(&b, 1, 0);		/* redundant_pic_cnt_present_flag */
	if (p->flat && !p->transform8) {	/* the rest may be left out, 7.3.2.2 */
		put_trailing(&b);
		return bytes(&b);
	}
	put_u(&b, 1, p->transform8);
	put_u(&b, 1, !p->flat);		/* pic_scaling_matrix_present_flag */
	if (!p->flat) {
		put_flat_list(&b);
		put_u(&b, 2, 0);	/* Cb and Cr as Y */
		put_flat_list(&b);
		put_u(&b, 2, 0);
		if (p->transform8) {
			put_scaling_list(&b, list8_intra);
			put_scaling_list(&b, list8_inter);
		}
	}
	put_se(&b, p->chroma_qp_offset);	/* of Cr */
	put_trailing(&b);
	return bytes(&b);
}

static void put_ff_coded(struct bits *b, size_t v)
{
	for (; v >= 255; v -= 255)
		put_u(b, 8, 255);
	put_u(b, 8, v);
}

size_t h264_write_sei(uint8_t *buf, size_t size, unsigned type, const void *payload, size_t len)
{
	struct bits b;
	size_t head;

	bits_init(&b, buf, size);
	put_ff_coded(&b, type);
	put_ff_coded(&b, len);
	head = b.n / 8;
	if (bits_overflow(&b) || size - head <= len)
		return 0;
	memcpy(buf + head, payload, len);
	buf[head + len] = 0x80;		/* rbsp_trailing_bits() */
	return head + len + 1;
}

/* The long-term picture has LongTermPicNum 0 and is the only one. */
static void put_list_modification(struct bits *b, const struct h264_slice_head *s)
{
	put_u(b, 1, s->from_long);
	if (s->from_long) {
		put_ue(b, 2);
		put_ue(b, 0);
		put_ue(b, 3);
	}
}

static void put_ref_marking(struct bits *b, const struct h264_slice_head *s)
{
	if (s->idr) {
		put_u(b, 1, 0);		/* no_output_of_prior_pics_flag */
		put_u(b, 1, s->long_term);
		return;
	}
	put_u(b, 1, s->to_long);	/* adaptive_ref_pic_marking_mode_flag */
	if (s->to_long) {
		put_ue(b, 1);		/* the picture before is no longer used */
		put_ue(b, 0);
		put_ue(b, 6);		/* this one becomes LongTermFrameIdx 0 */
		put_ue(b, 0);
		put_ue(b, 0);
	}
}

size_t h264_write_slice(uint8_t *buf, size_t size, const struct h264_slice_head *s)
{
	struct bits b;

	bits_init(&b, buf, size);
	put_ue(&b, 0);			/* first_mb_in_slice */
	put_ue(&b, s->type);
	put_ue(&b, s->set_id);
	put_u(&b, H264_FRAME_NUM_BITS, s->frame_num & ((1 << H264_FRAME_NUM_BITS) - 1));
	if (s->idr)
		put_ue(&b, s->idr_id);
	if (s->type == H264_P) {
		put_u(&b, 1, s->set_refs != s->refs);	/* num_ref_idx_active_override_flag */
		if (s->set_refs != s->refs)
			put_ue(&b, s->refs - 1);
		put_list_modification(&b, s);
		if (s->weighted) {
			put_ue(&b, 0);	/* denominators */
			put_ue(&b, 0);
			put_u(&b, 2 * s->refs, 0);	/* and no weights */
		}
	}
	if (s->ref)
		put_ref_marking(&b, s);
	if (s->cabac && s->type != H264_I)
		put_ue(&b, s->cabac_model);
	put_se(&b, s->qp_delta);
	put_ue(&b, !s->deblock);	/* disable_deblocking_filter_idc */
	if (s->deblock) {
		put_se(&b, s->alpha);
		put_se(&b, s->beta);
	}
	if (s->cabac)
		put_align(&b, 1);	/* cabac_alignment_one_bit */
	return bytes(&b);
}

/* Appends RBSP bytes; *zeros of them came just before.  NULL: they do not fit. */
static uint8_t *put_rbsp(uint8_t *p, const uint8_t *end, int *zeros, const uint8_t *rbsp, size_t len)
{
	const uint8_t *stop = rbsp + len;
	int z = *zeros;

	for (; rbsp < stop; rbsp++) {
		if (z == 2 && *rbsp <= 3) {
			if (p == end)
				return NULL;
			*p++ = 3;	/* emulation_prevention_three_byte */
			z = 0;
		}
		if (p == end)
			return NULL;
		z = *rbsp ? 0 : z + 1;
		*p++ = *rbsp;
	}
	*zeros = z;
	return p;
}

size_t h264_write_slice_nal(uint8_t *buf, size_t size, enum h264_framing framing, int ref_idc, int type,
	const uint8_t *head, size_t head_len, const uint8_t *data, size_t len)
{
	uint8_t *p, *end = buf + size;
	int zeros = 0;
	uint32_t start;

	if (size < 5)
		return 0;
	p = put_rbsp(buf + 5, end, &zeros, head, head_len);
	if (p)
		p = put_rbsp(p, end, &zeros, data, len);
	if (!p)
		return 0;
	start = framing == H264_START ? 1 : p - buf - 4;
	buf[0] = start >> 24;
	buf[1] = start >> 16;
	buf[2] = start >> 8;
	buf[3] = start;
	buf[4] = ref_idc << 5 | type;
	return p - buf;
}

size_t h264_write_nal(uint8_t *buf, size_t size, enum h264_framing framing, int ref_idc, int type, const uint8_t *rbsp, size_t len)
{
	return h264_write_slice_nal(buf, size, framing, ref_idc, type, rbsp, len, NULL, 0);
}
