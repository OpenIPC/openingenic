// SPDX-License-Identifier: MIT
/* H.264 parameter sets and slice headers: ITU-T H.264, 7.3 and Annex E */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "bits.h"
#include "frame.h"
#include "h264.h"

#define EXTENDED_SAR	255

static bool h264_has_chroma_format(unsigned int profile)
{
	static const uint8_t profiles[] = {
		100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135,
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(profiles); i++)
		if (profiles[i] == profile)
			return true;

	return false;
}

/* Table A-1 */
static uint32_t h264_max_dpb_mbs(unsigned int level, bool level_1b)
{
	static const struct {
		uint8_t level;
		uint32_t mbs;
	} table[] = {
		{ 10, 396 }, { 11, 900 }, { 20, 2376 }, { 21, 4752 },
		{ 30, 8100 }, { 31, 18000 }, { 32, 20480 }, { 41, 32768 },
		{ 42, 34816 }, { 50, 110400 }, { 52, 184320 },
	};
	unsigned int i;

	if (level == 11 && level_1b)
		return 396;
	for (i = 0; i < ARRAY_SIZE(table); i++)
		if (level <= table[i].level)
			return table[i].mbs;

	return 696320;
}

/* Tables 7-3 and 7-4 */
static const uint8_t h264_default4[2][16] = {
	{ 6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42 },
	{ 10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34 },
};

static const uint8_t h264_default8[2][64] = {
	{
		6, 10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23,
		23, 23, 23, 23, 23, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27,
		27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31, 31, 31, 31, 31,
		31, 33, 33, 33, 33, 33, 36, 36, 36, 36, 38, 38, 38, 40, 40, 42,
	}, {
		9, 13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21,
		21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22, 22, 24, 24, 24, 24,
		24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27,
		27, 28, 28, 28, 28, 28, 30, 30, 30, 30, 32, 32, 32, 33, 33, 35,
	},
};

/* 7.3.2.1.1.1; true if the default list is to be used */
static bool h264_parse_scaling_list(struct bits *b, uint8_t *list,
				    unsigned int size)
{
	int last = 8, next = 8;
	unsigned int i;

	for (i = 0; i < size && !b->bad; i++) {
		if (next) {
			next = (last + bits_se_range(b, -128, 127) + 256) % 256;
			if (!i && !next)
				return true;
		}
		if (next)
			last = next;
		list[i] = last;
	}

	return false;
}

static void h264_parse_scaling(struct bits *b, struct h264_scaling *s,
			       unsigned int lists)
{
	unsigned int i;

	s->present = true;
	for (i = 0; i < lists; i++) {
		if (!bits_flag(b))
			continue;
		s->coded |= 1 << i;
		if (h264_parse_scaling_list(b, i < 6 ? s->list4[i] :
						       s->list8[i - 6],
					    i < 6 ? 16 : 64))
			s->use_default |= 1 << i;
	}
}

/* fill in what is not coded: the first of a kind from `base4` and `base8` */
static void h264_fall_back(const struct h264_scaling *s,
			   const uint8_t (*base4)[16],
			   const uint8_t (*base8)[64],
			   uint8_t list4[6][16], uint8_t list8[2][64])
{
	unsigned int i;

	for (i = 0; i < 6; i++) {
		if (s->use_default >> i & 1)
			memcpy(list4[i], h264_default4[i / 3], 16);
		else if (s->coded >> i & 1)
			memcpy(list4[i], s->list4[i], 16);
		else
			memcpy(list4[i], i % 3 ? list4[i - 1] : base4[i / 3],
			       16);
	}
	for (i = 0; i < 2; i++) {
		if (s->use_default >> (6 + i) & 1)
			memcpy(list8[i], h264_default8[i], 64);
		else if (s->coded >> (6 + i) & 1)
			memcpy(list8[i], s->list8[i], 64);
		else
			memcpy(list8[i], base8[i], 64);
	}
}

/* Table 7-2 */
bool h264_scaling_lists(const struct h264_sps *sps, const struct h264_pps *pps,
			uint8_t list4[6][16], uint8_t list8[2][64])
{
	uint8_t base4[2][16], base8[2][64];

	if (!sps->scaling.present && !pps->scaling.present)
		return false;
	memcpy(base4, h264_default4, sizeof(base4));
	memcpy(base8, h264_default8, sizeof(base8));
	if (sps->scaling.present) {
		h264_fall_back(&sps->scaling, base4, base8, list4, list8);
		memcpy(base4[0], list4[0], 16);
		memcpy(base4[1], list4[3], 16);
		memcpy(base8, list8, sizeof(base8));
	}
	if (pps->scaling.present)
		h264_fall_back(&pps->scaling, base4, base8, list4, list8);

	return true;
}

static void h264_skip_hrd(struct bits *b)
{
	unsigned int i, count = bits_ue_max(b, 31) + 1;

	bits_skip(b, 8);
	for (i = 0; i < count && !b->bad; i++) {
		bits_ue(b);
		bits_ue(b);
		bits_skip(b, 1);
	}
	bits_skip(b, 20);
}

static void h264_parse_vui(struct bits *b, struct h264_sps *sps)
{
	unsigned int matrix;
	bool nal_hrd, vcl_hrd;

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
	if (bits_flag(b)) {
		bits_ue(b);
		bits_ue(b);
	}
	if (bits_flag(b))
		bits_skip(b, 65);
	nal_hrd = bits_flag(b);
	if (nal_hrd)
		h264_skip_hrd(b);
	vcl_hrd = bits_flag(b);
	if (vcl_hrd)
		h264_skip_hrd(b);
	if (nal_hrd || vcl_hrd)
		bits_skip(b, 1);
	bits_skip(b, 1);
	if (bits_flag(b)) {
		unsigned int reorder, buffering;

		bits_skip(b, 1);
		bits_ue(b);
		bits_ue(b);
		bits_ue(b);
		bits_ue(b);
		reorder = bits_ue(b);
		buffering = bits_ue(b);
		if (!b->bad && reorder <= buffering && buffering <= 16) {
			sps->dpb_size = MAX(buffering, 1);
			sps->num_reorder = reorder;
		}
	}
}

int h264_parse_sps(struct h264_params *params, const uint8_t *nal, size_t len)
{
	uint32_t profile, constraints, level, id, crop[4] = { 0 };
	struct h264_sps sps, *stored;
	uint32_t width, height, i;
	struct bits b;

	memset(&sps, 0, sizeof(sps));
	bits_init(&b, nal + 1, len - 1);
	profile = bits_get(&b, 8);
	constraints = bits_get(&b, 8);
	level = bits_get(&b, 8);
	id = bits_ue_max(&b, H264_MAX_SPS - 1);
	if (h264_has_chroma_format(profile)) {
		if (bits_ue_max(&b, 3) != 1)
			return b.bad ? -EBADMSG : -EOPNOTSUPP;
		if (bits_ue_max(&b, 6) | bits_ue_max(&b, 6))
			return b.bad ? -EBADMSG : -EOPNOTSUPP;
		bits_skip(&b, 1);
		if (bits_flag(&b))
			h264_parse_scaling(&b, &sps.scaling, 8);
	}
	sps.log2_max_frame_num = bits_ue_max(&b, 12) + 4;
	sps.poc_type = bits_ue_max(&b, 2);
	if (sps.poc_type == 0) {
		sps.log2_max_poc_lsb = bits_ue_max(&b, 12) + 4;
	} else if (sps.poc_type == 1) {
		sps.delta_pic_order_always_zero = bits_flag(&b);
		sps.offset_for_non_ref_pic = bits_se(&b);
		sps.offset_for_top_to_bottom = bits_se(&b);
		sps.num_ref_frames_in_cycle = bits_ue_max(&b, 255);
		for (i = 0; i < sps.num_ref_frames_in_cycle; i++)
			sps.offset_for_ref_frame[i] = bits_se(&b);
	}
	sps.max_num_ref_frames = bits_ue_max(&b, 16);
	sps.gaps_allowed = bits_flag(&b);
	width = bits_ue_max(&b, 1023) + 1;
	height = bits_ue_max(&b, 1023) + 1;
	if (!bits_flag(&b))
		return b.bad ? -EBADMSG : -EOPNOTSUPP;
	sps.direct_8x8 = bits_flag(&b);
	if (bits_flag(&b))
		for (i = 0; i < 4; i++)
			crop[i] = 2 * bits_ue_max(&b, 16383);
	if (b.bad || crop[0] + crop[1] >= width * 16 ||
	    crop[2] + crop[3] >= height * 16)
		return -EBADMSG;

	sps.width_mbs = width;
	sps.height_mbs = height;
	sps.x = crop[0];
	sps.y = crop[2];
	sps.width = width * 16 - crop[0] - crop[1];
	sps.height = height * 16 - crop[2] - crop[3];
	sps.dpb_size = MIN(h264_max_dpb_mbs(level, constraints & 0x10) /
			   (width * height), 16);
	sps.dpb_size = MAX(sps.dpb_size, 1);
	sps.num_reorder = sps.dpb_size;
	if (constraints & 0x10 && (profile == 44 || profile == 86 ||
				   profile == 100 || profile == 110 ||
				   profile == 122 || profile == 244))
		sps.num_reorder = 0;
	/* what is wrong in the VUI does not matter to the decoding */
	if (bits_flag(&b))
		h264_parse_vui(&b, &sps);
	sps.dpb_size = MAX(sps.dpb_size, sps.max_num_ref_frames);

	stored = params->sps[id];
	if (!stored)
		stored = params->sps[id] = malloc(sizeof(sps));
	if (!stored)
		return -ENOMEM;
	memcpy(stored, &sps, sizeof(sps));

	return 0;
}

int h264_parse_pps(struct h264_params *params, const uint8_t *nal, size_t len)
{
	struct h264_pps pps;
	struct bits b;
	uint32_t id;

	memset(&pps, 0, sizeof(pps));
	bits_init(&b, nal + 1, len - 1);
	id = bits_ue_max(&b, H264_MAX_PPS - 1);
	pps.sps_id = bits_ue_max(&b, H264_MAX_SPS - 1);
	pps.cabac = bits_flag(&b);
	pps.pic_order_present = bits_flag(&b);
	if (bits_ue_max(&b, 7))
		return b.bad ? -EBADMSG : -EOPNOTSUPP;
	pps.num_ref_idx[0] = bits_ue_max(&b, 31) + 1;
	pps.num_ref_idx[1] = bits_ue_max(&b, 31) + 1;
	pps.weighted_pred = bits_flag(&b);
	pps.weighted_bipred_idc = bits_get(&b, 2);
	pps.init_qp = 26 + bits_se_range(&b, -26, 25);
	bits_se_range(&b, -26, 25);
	pps.cb_qp_offset = bits_se_range(&b, -12, 12);
	pps.cr_qp_offset = pps.cb_qp_offset;
	pps.deblocking_control = bits_flag(&b);
	pps.constrained_intra = bits_flag(&b);
	pps.redundant_pic_cnt_present = bits_flag(&b);
	if (!b.bad && bits_more(&b)) {
		pps.transform_8x8 = bits_flag(&b);
		if (bits_flag(&b))
			h264_parse_scaling(&b, &pps.scaling,
					   pps.transform_8x8 ? 8 : 6);
		pps.cr_qp_offset = bits_se_range(&b, -12, 12);
	}
	if (b.bad || pps.weighted_bipred_idc > 2)
		return -EBADMSG;
	pps.valid = true;
	params->pps[id] = pps;

	return 0;
}

static void h264_skip_ref_modification(struct bits *b)
{
	unsigned int i, idc;

	if (!bits_flag(b))
		return;
	for (i = 0; i <= 33; i++) {
		idc = bits_ue_max(b, 3);
		if (b->bad || idc == 3)
			return;
		bits_ue(b);
	}
	b->bad = true;
}

static void h264_skip_weights(struct bits *b, const uint8_t num[2],
			      unsigned int lists)
{
	unsigned int i, k;

	bits_ue_max(b, 7);
	bits_ue_max(b, 7);
	for (k = 0; k < lists; k++) {
		for (i = 0; i < num[k] && !b->bad; i++) {
			if (bits_flag(b)) {
				bits_se(b);
				bits_se(b);
			}
			if (bits_flag(b)) {
				bits_se(b);
				bits_se(b);
				bits_se(b);
				bits_se(b);
			}
		}
	}
}

static void h264_parse_marking(struct bits *b, struct h264_slice *slice)
{
	struct h264_mmco *m;

	if (slice->nal_type == H264_NAL_IDR) {
		bits_skip(b, 1);
		slice->long_term_reference = bits_flag(b);
		return;
	}
	slice->adaptive_marking = bits_flag(b);
	if (!slice->adaptive_marking)
		return;
	for (;;) {
		uint32_t op = bits_ue_max(b, 6);

		if (b->bad || !op)
			return;
		if (slice->num_mmco == H264_MAX_MMCO) {
			b->bad = true;
			return;
		}
		m = &slice->mmco[slice->num_mmco++];
		m->op = op;
		if (op == 1 || op == 2 || op == 3)
			m->pic_num = bits_ue_max(b, 65535);
		if (op == 3 || op == 6)
			m->long_idx = bits_ue_max(b, 15);
		if (op == 4)
			m->long_idx = bits_ue_max(b, 16);
	}
}

int h264_parse_slice(const struct h264_params *params, const uint8_t *nal,
		     size_t len, struct h264_slice *slice)
{
	const struct h264_pps *pps;
	const struct h264_sps *sps;
	uint8_t num_ref[2];
	struct bits b;
	uint32_t type, start;

	memset(slice, 0, sizeof(*slice));
	slice->nal_type = nal[0] & 0x1f;
	slice->ref_idc = nal[0] >> 5 & 3;
	bits_init(&b, nal + 1, len - 1);
	slice->first_mb = bits_ue_max(&b, 1024 * 1024 - 1);
	type = bits_ue_max(&b, 9) % 5;
	slice->pps_id = bits_ue_max(&b, H264_MAX_PPS - 1);
	if (b.bad)
		return -EBADMSG;
	if (type > 2)
		return -EOPNOTSUPP;
	slice->type = type;
	pps = &params->pps[slice->pps_id];
	sps = pps->valid ? params->sps[pps->sps_id] : NULL;
	if (!sps || slice->first_mb >= sps->width_mbs * sps->height_mbs)
		return -EBADMSG;

	slice->frame_num = bits_get(&b, sps->log2_max_frame_num);
	if (slice->nal_type == H264_NAL_IDR) {
		slice->idr_pic_id = bits_ue_max(&b, 65535);
		if (!slice->ref_idc || slice->frame_num || type != 2)
			return -EBADMSG;
	}
	start = b.count;
	if (sps->poc_type == 0) {
		slice->poc_lsb = bits_get(&b, sps->log2_max_poc_lsb);
		if (pps->pic_order_present)
			slice->delta_poc_bottom = bits_se(&b);
	} else if (sps->poc_type == 1 && !sps->delta_pic_order_always_zero) {
		slice->delta_poc[0] = bits_se(&b);
		if (pps->pic_order_present)
			slice->delta_poc[1] = bits_se(&b);
	}
	slice->poc_bits = b.count - start;
	if (pps->redundant_pic_cnt_present)
		slice->redundant_pic_cnt = bits_ue_max(&b, 127);
	memcpy(num_ref, pps->num_ref_idx, sizeof(num_ref));
	if (type == 1)
		bits_skip(&b, 1);
	if (type != 2 && bits_flag(&b)) {
		num_ref[0] = bits_ue_max(&b, 31) + 1;
		if (type == 1)
			num_ref[1] = bits_ue_max(&b, 31) + 1;
	}
	if (type != 2)
		h264_skip_ref_modification(&b);
	if (type == 1)
		h264_skip_ref_modification(&b);
	if ((pps->weighted_pred && type == 0) ||
	    (pps->weighted_bipred_idc == 1 && type == 1))
		h264_skip_weights(&b, num_ref, type + 1);
	if (slice->ref_idc) {
		start = b.count;
		h264_parse_marking(&b, slice);
		slice->marking_bits = b.count - start;
	}

	return b.bad ? -EBADMSG : 0;
}

bool h264_new_picture(const struct h264_slice *prev,
		      const struct h264_slice *slice)
{
	return !slice->first_mb ||
	       prev->frame_num != slice->frame_num ||
	       prev->pps_id != slice->pps_id ||
	       !prev->ref_idc != !slice->ref_idc ||
	       prev->nal_type != slice->nal_type ||
	       prev->idr_pic_id != slice->idr_pic_id ||
	       prev->poc_lsb != slice->poc_lsb ||
	       prev->delta_poc_bottom != slice->delta_poc_bottom ||
	       prev->delta_poc[0] != slice->delta_poc[0] ||
	       prev->delta_poc[1] != slice->delta_poc[1];
}
