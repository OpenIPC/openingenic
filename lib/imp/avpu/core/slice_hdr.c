// SPDX-License-Identifier: MIT
/*
 * Slice headers of AVC and HEVC. The core writes the slice data, the CPU puts the header in front of it.
 *
 * SPDX-License-Identifier: MIT
 */
#include <assert.h>
#include <string.h>
#include "enc_core.h"

#define NAL_AVC_SLICE		1
#define NAL_AVC_IDR		5
#define NAL_AVC_PREFIX		14
#define NAL_HEVC_TSA_N		2
#define NAL_HEVC_IDR		19	/* W_RADL */
#define NAL_HEVC_IDR_N_LP	20

#define MAX_ENTRY_POINT		606
#define MAX_CORE		16
#define MAX_REORDER		32	/* AL_TRefReorder.uCmd */
#define NUM_RPS			5	/* A, B and three to keep */

#define BITS(v, pos, n)		(((v) >> (pos)) & ((1u << (n)) - 1))

/* stored as "number", 0 and 1 both mean one reference */
static uint8_t ref_minus1(uint32_t n)
{
	return n ? n - 1 : 0;
}

static bool is_idr(const AL_TEncRequest *req)
{
	return req->tPicInfo.uFlags & AL_PICT_INFO_IS_IDR;
}

/* ---- what T41 keeps elsewhere */
static uint8_t pps_id(const AL_TEncChanSliceView *ch, const AL_TEncRequest *req)
{
#if ENC_T41
	return ch->bPpsIdZero ? 0 : req->tEncInfo.uPpsId;
#else
	return ch->uPpsId;
#endif
}

static uint8_t cabac_init_idc(const AL_TEncChanParam *cp, const AL_TSliceParam *sp)
{
#if ENC_T41
	return cp->uCabacInitIdc;
#else
	return sp->uCabacInitIdc;
#endif
}

static uint8_t num_refs(const AL_TEncRequest *req)
{
#if ENC_T41
	return req->uNumRef;
#else
	return req->tRefInfo.uNumRefTotal;
#endif
}

static uint32_t idr_pic_id(const AL_TEncRequest *req)
{
#if ENC_T41
	return req->uIdrPicId;
#else
	return req->tRefInfo.uIdrPicId;
#endif
}

/* AVC: remove the old long-term picture */
static bool drop_long_term(const AL_TRefInfo *ri)
{
#if ENC_T41
	return ri->uUnk8c;
#else
	return ri->uUnk84;
#endif
}

static bool long_start_code(const AL_TEncChanParam *cp, bool first_slice, bool avc_prefix)
{
#if ENC_T41
	if (cp->eStartCodeBytesAligned == 1 || cp->eStartCodeBytesAligned == 2)
		return cp->eStartCodeBytesAligned == 2;
	return first_slice;
#else
	return first_slice || avc_prefix;
#endif
}

/* PPS holds the number of L0 in 7:4 and of L1 in 11:8 */
static bool num_ref_differs(const AL_TEncChanParam *cp, const AL_TSliceParam *sp)
{
	if (sp->uNumRefIdxL0Minus1 != ref_minus1(BITS(cp->uPpsParam, 4, 4)))
		return true;
	return sp->uNumRefIdxL1Minus1 != ref_minus1(BITS(cp->uPpsParam, 8, 4)) && sp->eType == AL_SLICE_B;
}

/* the three pictures behind A and B that later pictures need */
static const AL_TRefPic *kept_ref(const AL_TRefInfo *ri, int i)
{
	return (const AL_TRefPic *)ri->uUnk3c + i;
}

/* Writes a NAL unit that ends in front of end: start code, header, payload with emulation prevention. */
static int flush_nal(uint8_t *end, int codec, int nut, int temporal_id, int layer, const uint8_t *data, int size,
		     int ref_idc, bool long_code)
{
	const uint8_t *src = data + size - 1;
	uint8_t *dst = end - 1;

	while (size > 2) {
		if (!src[-2] && !src[-1] && *src <= 3) {
			*dst-- = src[0];
			*dst-- = 3;
			*dst-- = src[-1];
			*dst-- = src[-2];
			src -= 3;
			size -= 3;
		} else {
			*dst-- = *src--;
			size--;
		}
	}
	while (size-- > 0)
		*dst-- = *src--;

	if (codec == AL_CODEC_HEVC) {
		*dst-- = layer << 3 | (temporal_id + 1);
		*dst-- = (layer >> 5 & 1) | nut << 1;
	} else {
		*dst-- = (ref_idc & 3) << 5 | (nut & 0x1f);
	}
	*dst-- = 1;
	*dst-- = 0;
	*dst-- = 0;
	if (long_code)
		*dst-- = 0;
	return end - 1 - dst;
}

/* T41: the stream buffer is cached; the core has written behind the end, in the same line */
static void invalidate_last(uint8_t *end)
{
#if ENC_T41
	Rtos_InvalidateCacheMemory(end - 1, 1);
#endif
}

static void flush_written(uint8_t *end, uint32_t size)
{
#if ENC_T41
	Rtos_FlushCacheMemory(end - size, size);
#endif
}

/* ---- HEVC ---- */
typedef struct {
	int poc[NUM_RPS];
	bool used[NUM_RPS];
	int num;
} rps_side;

static void rps_add(rps_side *s, int poc, bool used)
{
	int i;

	for (i = 0; i < s->num; i++)
		if (s->poc[i] == poc)
			return;
	s->poc[i] = poc;
	s->used[i] = used;
	s->num++;
}

static void rps_sort_down(rps_side *s)
{
	int i, j;

	for (i = 1; i < s->num; i++) {
		int poc = s->poc[i];
		bool used = s->used[i];

		for (j = i; j > 0 && s->poc[j - 1] < poc; j--) {
			s->poc[j] = s->poc[j - 1];
			s->used[j] = s->used[j - 1];
		}
		s->poc[j] = poc;
		s->used[j] = used;
	}
}

static void hevc_short_term_rps(AL_TBitStreamLite *bs, const AL_TEncRequest *req)
{
	const AL_TRefInfo *ri = &req->tRefInfo;
	int cur = req->tPicInfo.iPOC, prev, i;
	rps_side before = { .num = 0 }, after = { .num = 0 };

	for (i = 0; i < NUM_RPS; i++) {
		const AL_TRefPic *r = i < 2 ? &ri->tRef[i] : kept_ref(ri, i - 2);

		if (r->eMode == AL_REF_SHORT_TERM && r->iPOC != cur)
			rps_add(r->iPOC < cur ? &before : &after, r->iPOC, i < 2);
	}
	rps_sort_down(&before);

	AL_BitStreamLite_PutUE(bs, before.num);
	AL_BitStreamLite_PutUE(bs, after.num);
	for (i = 0, prev = cur; i < before.num; prev = before.poc[i++]) {
		AL_BitStreamLite_PutUE(bs, prev - before.poc[i] - 1);
		AL_BitStreamLite_PutBit(bs, before.used[i]);
	}
	for (i = 0, prev = cur; i < after.num; prev = after.poc[i++]) {
		AL_BitStreamLite_PutUE(bs, after.poc[i] - prev - 1);
		AL_BitStreamLite_PutBit(bs, after.used[i]);
	}
}

/* one long-term picture at most */
static void hevc_long_term_rps(AL_TBitStreamLite *bs, const AL_TEncRequest *req, int poc_bits)
{
	const AL_TRefInfo *ri = &req->tRefInfo;
	int i;

	for (i = 0; i < NUM_RPS; i++) {
		const AL_TRefPic *r = i < 2 ? &ri->tRef[i] : kept_ref(ri, i - 2);

		if (r->eMode != AL_REF_LONG_TERM)
			continue;
		AL_BitStreamLite_PutUE(bs, 1);			/* num_long_term_pics */
		AL_BitStreamLite_PutU(bs, poc_bits, BITS(r->iPOC, 0, poc_bits));
		AL_BitStreamLite_PutBit(bs, i < 2);		/* used_by_curr_pic_lt_flag */
		AL_BitStreamLite_PutBit(bs, 0);			/* delta_poc_msb_present_flag */
		return;
	}
	AL_BitStreamLite_PutUE(bs, 0);
}

static void hevc_list_entries(AL_TBitStreamLite *bs, const AL_TRefReorder *r, int bits, int num)
{
	int i;

	AL_BitStreamLite_PutBit(bs, r->bReorder);
	for (i = 0; r->bReorder && i < num; i++)
		AL_BitStreamLite_PutBits(bs, bits, (uint8_t)r->uCmd[2 * i]);	/* every second place */
}

static uint8_t colocated_ref_idx(const AL_TSliceParam *sp)
{
#if ENC_T41
	return sp->uUnk94;
#else
	return sp->uUnk9c;
#endif
}

static void hevc_inter_params(AL_TBitStreamLite *bs, const AL_TEncChanSliceView *ch, const AL_TEncRequest *req,
			      const AL_TSliceParam *sp, bool tmvp)
{
	const AL_TRefInfo *ri = &req->tRefInfo;
	uint32_t pps = ch->tParam.uPpsParam;
	uint8_t type = sp->eType;
	bool override = num_ref_differs(&ch->tParam, sp);
	/* L0 of a P slice, whatever the reference info says */
	bool from_l0 = sp->eType == AL_SLICE_P || sp->uColocatedFromL0;

	AL_BitStreamLite_PutBit(bs, override);
	if (override) {
		AL_BitStreamLite_PutUE(bs, sp->uNumRefIdxL0Minus1);
		if (type == AL_SLICE_B)
			AL_BitStreamLite_PutUE(bs, sp->uNumRefIdxL1Minus1);
	}
	if ((pps & AL_PPS_ENABLE_REORDERING) && num_refs(req) > 1) {
		int bits = ceil_log2(num_refs(req));

		hevc_list_entries(bs, &ri->tReorder[0], bits, sp->uNumRefIdxL0Minus1 + 1);
		if (type == AL_SLICE_B)
			hevc_list_entries(bs, &ri->tReorder[1], bits, sp->uNumRefIdxL1Minus1 + 1);
	}
	if (type == AL_SLICE_B)
		AL_BitStreamLite_PutBit(bs, 0);			/* mvd_l1_zero_flag */
	if (pps & AL_PPS_CABAC_INIT_PRES_FLAG)
		AL_BitStreamLite_PutBit(bs, cabac_init_idc(&ch->tParam, sp));
	if (tmvp) {
		if (type == AL_SLICE_B)
			AL_BitStreamLite_PutBit(bs, from_l0);
		if (from_l0 ? sp->uNumRefIdxL0Minus1 : sp->uNumRefIdxL1Minus1)
			AL_BitStreamLite_PutUE(bs, colocated_ref_idx(sp));
	}
	AL_BitStreamLite_PutUE(bs, (uint8_t)(5 - sp->uMaxNumMergeCand));
}

static void hevc_chroma_offsets(AL_TBitStreamLite *bs, const AL_TEncChanParam *cp, const AL_TSliceParam *sp)
{
#if ENC_T41
	int cb = cp->iCbSliceQpOffset, cr = cp->iCrSliceQpOffset;
#else
	int cb = sp->iCbSliceQpOffset, cr = sp->iCrSliceQpOffset;
#endif
#if ENC_T31
	/* the PPS announces the offsets when one of the two is set */
	bool present = cb || cr;
#else
	bool present = cp->uPpsParam & AL_PPS_SLICE_CHROMA_QP_OFFSET;
#endif

	if (present) {
		AL_BitStreamLite_PutSE(bs, cb);
		AL_BitStreamLite_PutSE(bs, cr);
	}
}

static bool lf_offsets_differ(const AL_TEncChanSliceView *ch, const AL_TSliceParam *sp)
{
#if ENC_T41
	return ch->iPpsBetaOffset != sp->iBetaOffset || ch->iPpsTcOffset != sp->iTcOffset;
#else
	return ch->tParam.iBetaOffset != sp->iBetaOffset || ch->tParam.iTcOffset != sp->iTcOffset;
#endif
}

static int hevc_slice_qp(const AL_TSliceParam *sp)
{
#if ENC_T41
	return sp->iSliceQP > 51 ? 51 : sp->iSliceQP;
#else
	return sp->iSliceQP;
#endif
}

/* sample adaptive offset is new on T41; tells whether the slice has any */
static bool hevc_sao(AL_TBitStreamLite *bs, const AL_TEncChanParam *cp, const AL_TSliceParam *sp)
{
#if ENC_T41
	if (cp->eEncTools & AL_OPT_SAO) {
		AL_BitStreamLite_PutBit(bs, sp->bSaoChroma);	/* slice_sao_luma_flag */
		if (BITS(cp->ePicFormat, 8, 4))
			AL_BitStreamLite_PutBit(bs, sp->bSaoLuma);
	}
	return sp->bSaoLuma || sp->bSaoChroma;
#else
	return false;
#endif
}

static void hevc_first_part(AL_TBitStreamLite *bs, const AL_TEncChanSliceView *ch, const AL_TEncRequest *req,
			    const AL_TSliceParam *sp)
{
	const AL_TEncChanParam *cp = &ch->tParam;
	uint32_t sps = cp->uSpsParam;
	int poc_bits = (sps & AL_SPS_LOG2_MAX_POC_MASK) + 1, rps_bits = BITS(sps, 8, 6);
	bool idr = sp->uNut == NAL_HEVC_IDR || sp->uNut == NAL_HEVC_IDR_N_LP;
#if ENC_T41
	bool tmvp = sp->bTemporalMvp && req->tPicInfo.eType != 6;
#else
	bool tmvp = sp->bUnk23 && req->tPicInfo.eType != 6;
#endif
	bool sao;
	uint8_t rps_idx = req->tPicInfo.uGopPos;

	AL_BitStreamLite_PutUE(bs, (uint8_t)sp->eType);
	if (!idr || cp->iLayerID > 0)
		AL_BitStreamLite_PutU(bs, poc_bits, BITS(req->tPicInfo.iPOC, 0, poc_bits));
	if (!idr) {
		bool from_sps = rps_idx != 0xff;

		AL_BitStreamLite_PutBit(bs, from_sps);
		if (!from_sps) {
			if (rps_bits)
				AL_BitStreamLite_PutBit(bs, 0);	/* inter_ref_pic_set_prediction_flag */
			hevc_short_term_rps(bs, req);
		} else if (rps_bits) {
			AL_BitStreamLite_PutU(bs, rps_bits, rps_idx);
		}
		if (BITS(sps, 14, 6))
			hevc_long_term_rps(bs, req, poc_bits);
		if (sps & AL_SPS_TEMPORAL_MVP_EN_FLAG)
			AL_BitStreamLite_PutBit(bs, tmvp);
	}
	if (cp->iLayerID > 0)
		AL_BitStreamLite_PutU(bs, 1, 0);		/* inter_layer_pred_enabled_flag */
	sao = hevc_sao(bs, cp, sp);
	if ((uint8_t)sp->eType != AL_SLICE_I)
		hevc_inter_params(bs, ch, req, sp, tmvp);

	AL_BitStreamLite_PutSE(bs, (int8_t)(hevc_slice_qp(sp) - req->tEncInfo.iPpsQP));
	hevc_chroma_offsets(bs, cp, sp);
	if (cp->uPpsParam & AL_PPS_OVERRIDE_LF) {
		bool override = !!(cp->uPpsParam & AL_PPS_DISABLE_LF) != sp->bDisableLF ||
				lf_offsets_differ(ch, sp);

		AL_BitStreamLite_PutBit(bs, override);
		if (override) {
			AL_BitStreamLite_PutBit(bs, sp->bDisableLF);
			if (!sp->bDisableLF) {
				AL_BitStreamLite_PutSE(bs, sp->iBetaOffset);
				AL_BitStreamLite_PutSE(bs, sp->iTcOffset);
			}
		}
	}
	if ((cp->eEncTools & AL_OPT_LF_X_SLICE) && (sao || !sp->bDisableLF))
		AL_BitStreamLite_PutBit(bs, 1);
}

/* the tiles of a skipped picture but the last */
static int skipped_tiles(const AL_TSkippedPicture *skip, uint16_t slice, const uint32_t **size)
{
#if ENC_T41
	/* the original starts behind the tiles of the slice before, not behind those of all earlier slices */
	*size = skip->uTileSizes + (slice ? skip->tSkippedSlice[slice - 1].uNumTiles : 0);
	return (uint16_t)(skip->tSkippedSlice[slice].uNumTiles - 1);
#else
	*size = skip->uTileSizes;
	return (uint16_t)(skip->iNumTiles - 1);
#endif
}

/* sizes of the substreams in the slice but the last; returns their number */
static int hevc_entry_points(uint32_t size[MAX_ENTRY_POINT], const AL_TEncChanSliceView *ch,
			     const AL_TEncRequest *req, const AL_TSliceParam *sp, const AL_TPicBufAddrs *addrs,
			     const AL_TEncSliceStatus *tiles, uint16_t slice)
{
	uint32_t tools = ch->tParam.eEncTools;
	int cores = ch->tParam.uNumCore, num, i;

	if (req->tPicInfo.eType == AL_SLICE_SKIP) {
		const uint32_t *skipped;

		assert(!(tools & AL_OPT_WPP));
		num = skipped_tiles(&ch->tSkip, slice, &skipped);
		assert(num <= MAX_ENTRY_POINT);
		for (i = 0; i < num; i++)
			size[i] = skipped[i];
	} else if (sp->uSliceSize) {
		num = 0;
	} else if (tools & AL_OPT_WPP) {
		const uint32_t *rows = (const uint32_t *)addrs->pWPP_v;
		uint32_t first[MAX_CORE];

		num = (uint16_t)(sp->uLastLCU / sp->uLcuWidth - sp->uFirstLCU / sp->uLcuWidth);
		assert(cores <= MAX_CORE && num <= MAX_ENTRY_POINT);
		for (i = 0; i < cores; i++)
			first[i] = GetWPPOrSliceSizeOffset(ch, sp, i, slice) / 4;
		for (i = 0; i < num; i++)
			size[i] = rows[first[i % cores] + i / cores];
	} else {
		num = tools & AL_OPT_TILE ? cores - 1 : 0;
		for (i = 0; i < num; i++)
			size[i] = tiles[i].uNumBytes;
	}
	return num;
}

static void hevc_put_entry_points(AL_TBitStreamLite *bs, const uint32_t *size, int num)
{
	uint32_t max = 0;
	int i, bits = 1;

	AL_BitStreamLite_PutUE(bs, num);
	if (!num)
		return;
	for (i = 0; i < num; i++)
		if (size[i] - 1 > max)
			max = size[i] - 1;
	while (max >>= 1)
		bits++;
	AL_BitStreamLite_PutUE(bs, bits - 1);
	for (i = 0; i < num; i++)
		AL_BitStreamLite_PutU(bs, bits, size[i] - 1);
}

static int hevc_nut(const AL_TPictureInfo *pic)
{
	int nut = pic->uFlags & AL_PICT_INFO_IS_REF ? 1 : 0;	/* TRAIL_N, TRAIL_R */

	if (pic->uFlags & AL_PICT_INFO_IS_IDR)
		return NAL_HEVC_IDR;
	return pic->uTempId ? nut + NAL_HEVC_TSA_N : nut;
}

uint32_t GenerateHevcSliceHeader(const AL_TEncChanSliceView *ch, const AL_TEncRequest *req, AL_TSliceParam *sp,
				 const AL_TPicBufAddrs *addrs, const AL_TEncSliceStatus *tiles, int offset,
				 uint16_t slice)
{
	const AL_TEncChanParam *cp = &ch->tParam;
	AL_TBitStreamLite *bs = ch->pBS;
	uint32_t size[MAX_ENTRY_POINT];
	uint8_t *end = (uint8_t *)addrs->pStream->pVirt + offset;
	int ctb = 1 << cp->uMaxCuSize, num;
	uint32_t written;
	bool dependent = sp->uFirstLCU && (req->tEncInfo.eEncOptions & AL_OPT_DEPENDENT_SLICES);

	sp->uNut = hevc_nut(&req->tPicInfo);
	assert(cp->uNumCore != 0);
	assert(cabac_init_idc(cp, sp) <= 1);
#if ENC_T41
	assert(!cp->bUseUniformSliceType);
#endif

	num = hevc_entry_points(size, ch, req, sp, addrs, tiles, slice);
	AL_BitStreamLite_Reset(bs);
	AL_BitStreamLite_PutBit(bs, sp->uFirstLCU == 0);
	if (sp->uNut >= 16 && sp->uNut <= 23)
		AL_BitStreamLite_PutBit(bs, 0);			/* no_output_of_prior_pics_flag */
	AL_BitStreamLite_PutUE(bs, pps_id(ch, req));
	if (sp->uFirstLCU) {
		int lcus = (cp->uEncWidth + ctb - 1) / ctb * ((cp->uEncHeight + ctb - 1) / ctb);

		if (cp->uPpsParam & AL_PPS_SLICE_SEG_EN_FLAG)
			AL_BitStreamLite_PutBit(bs, dependent);
		AL_BitStreamLite_PutU(bs, ceil_log2(lcus), sp->uFirstLCU);
	}
	if (!dependent)
		hevc_first_part(bs, ch, req, sp);
	if (cp->eEncTools & (AL_OPT_WPP | AL_OPT_TILE))
		hevc_put_entry_points(bs, size, num);
	AL_BitStreamLite_PutU(bs, 1, 1);
	AL_BitStreamLite_AlignWithBits(bs, 0);

	invalidate_last(end);
	written = flush_nal(end, AL_CODEC_HEVC, sp->uNut, req->tPicInfo.uTempId, (uint8_t)cp->iLayerID,
			    AL_BitStreamLite_GetData(bs), (AL_BitStreamLite_GetBitsCount(bs) + 7) / 8, 0,
			    long_start_code(cp, sp->uFirstLCU == 0, false));
	flush_written(end, written);
	return written;
}

/* ---- AVC ---- */
static void avc_reorder(AL_TBitStreamLite *bs, const AL_TRefReorder *r)
{
	int i;

	AL_BitStreamLite_PutU(bs, 1, r->bReorder);
	/* pairs of modification_of_pic_nums_idc and value; the original does not stop without a final 3 */
	for (i = 0; r->bReorder && i < MAX_REORDER; i += 2) {
		AL_BitStreamLite_PutUE(bs, r->uCmd[i]);
		if (r->uCmd[i] == 3)
			break;
		AL_BitStreamLite_PutUE(bs, r->uCmd[i + 1]);
	}
}

static void avc_ref_marking(AL_TBitStreamLite *bs, const AL_TEncRequest *req)
{
	const AL_TRefInfo *ri = &req->tRefInfo;
	bool to_long_term = req->tPicInfo.eMarking == 1;
	bool unmark = ri->uMMCO != 0xffffffff;

	if (is_idr(req)) {
		AL_BitStreamLite_PutU(bs, 1, 0);		/* no_output_of_prior_pics_flag */
		AL_BitStreamLite_PutU(bs, 1, to_long_term);
		return;
	}
	if (!to_long_term && !unmark && !drop_long_term(ri)) {
		AL_BitStreamLite_PutU(bs, 1, 0);
		return;
	}
	AL_BitStreamLite_PutU(bs, 1, 1);
	if (unmark) {
		AL_BitStreamLite_PutUE(bs, 1);
		AL_BitStreamLite_PutUE(bs, req->tPicInfo.iFrameNum - ri->uMMCO - 1);
	}
	if (to_long_term || drop_long_term(ri)) {
		AL_BitStreamLite_PutUE(bs, 4);			/* one long-term index */
		AL_BitStreamLite_PutUE(bs, 1);
		if (drop_long_term(ri)) {
			AL_BitStreamLite_PutUE(bs, 2);
			AL_BitStreamLite_PutUE(bs, 0);
		}
		if (to_long_term) {
			AL_BitStreamLite_PutUE(bs, 6);
			AL_BitStreamLite_PutUE(bs, 0);
		}
	}
	AL_BitStreamLite_PutUE(bs, 0);
}

static int avc_disable_lf_idc(uint32_t tools, const AL_TSliceParam *sp)
{
	if (!(tools & AL_OPT_LF) || sp->bDisableLF)
		return 1;
	return tools & AL_OPT_LF_X_SLICE ? 0 : 2;
}

static void avc_header(AL_TBitStreamLite *bs, const AL_TEncChanSliceView *ch, const AL_TEncRequest *req,
		       const AL_TSliceParam *sp)
{
	static const uint8_t slice_type[] = { [AL_SLICE_B] = 1, [AL_SLICE_P] = 0, [AL_SLICE_I] = 2 };
	const AL_TEncChanParam *cp = &ch->tParam;
	const AL_TPictureInfo *pic = &req->tPicInfo;
	int num_bits = BITS(cp->uSpsParam, 4, 4), poc_bits = (cp->uSpsParam & AL_SPS_LOG2_MAX_POC_MASK) + 1;
	uint8_t type = sp->eType;
	bool override = num_ref_differs(cp, sp), direct_spatial = false, uniform = false;

#if ENC_T41
	direct_spatial = sp->bSpatialDirect;
	uniform = cp->bUseUniformSliceType;
#endif
	assert(type < 3);
	AL_BitStreamLite_PutUE(bs, sp->uFirstLCU);
	AL_BitStreamLite_PutUE(bs, slice_type[type] + (uniform ? 5 : 0));
	AL_BitStreamLite_PutUE(bs, pps_id(ch, req));
	if (is_idr(req)) {
		AL_BitStreamLite_PutU(bs, num_bits, 0);
		AL_BitStreamLite_PutUE(bs, idr_pic_id(req));
	} else {
		AL_BitStreamLite_PutU(bs, num_bits, BITS(pic->iFrameNum, 0, num_bits));
	}
	AL_BitStreamLite_PutU(bs, poc_bits, BITS(pic->iPOC, 0, poc_bits));

	if (type == AL_SLICE_B)
		AL_BitStreamLite_PutU(bs, 1, direct_spatial);
	if (type != AL_SLICE_I) {
		AL_BitStreamLite_PutU(bs, 1, override);
		if (override) {
			AL_BitStreamLite_PutUE(bs, sp->uNumRefIdxL0Minus1);
			if (type == AL_SLICE_B)
				AL_BitStreamLite_PutUE(bs, sp->uNumRefIdxL1Minus1);
		}
		avc_reorder(bs, &req->tRefInfo.tReorder[0]);
		if (type == AL_SLICE_B)
			avc_reorder(bs, &req->tRefInfo.tReorder[1]);
	}
	if (pic->uFlags & AL_PICT_INFO_IS_REF)
		avc_ref_marking(bs, req);
	if (cp->eEntropyMode && type != AL_SLICE_I)
		AL_BitStreamLite_PutUE(bs, cabac_init_idc(cp, sp));
	AL_BitStreamLite_PutSE(bs, sp->iSliceQP - req->tEncInfo.iPpsQP);
	if (cp->uPpsParam & AL_PPS_DBF_OVR_EN_FLAG) {
		int idc = avc_disable_lf_idc(cp->eEncTools, sp);

		AL_BitStreamLite_PutUE(bs, idc);
		if (idc != 1) {
			AL_BitStreamLite_PutSE(bs, sp->iTcOffset);
			AL_BitStreamLite_PutSE(bs, sp->iBetaOffset);
		}
	}
	if (cp->eEntropyMode)
		AL_BitStreamLite_AlignWithBits(bs, 1);
}

/* prefix NAL unit of 14496-10 annex G: the temporal layer */
static void avc_svc_prefix(AL_TBitStreamLite *bs, const AL_TPictureInfo *pic)
{
	AL_BitStreamLite_PutU(bs, 1, 1);			/* svc_extension_flag */
	AL_BitStreamLite_PutU(bs, 1, pic->uFlags & AL_PICT_INFO_IS_IDR);
	AL_BitStreamLite_PutU(bs, 6, 0);			/* priority_id */
	AL_BitStreamLite_PutU(bs, 1, 1);			/* no_inter_layer_pred_flag */
	AL_BitStreamLite_PutU(bs, 7, 0);			/* dependency_id, quality_id */
	AL_BitStreamLite_PutU(bs, 3, pic->uTempId);
	AL_BitStreamLite_PutU(bs, 2, 0);			/* use_ref_base_pic_flag, discardable_flag */
	AL_BitStreamLite_PutU(bs, 1, 1);			/* output_flag */
	AL_BitStreamLite_PutU(bs, 2, 3);
}

static bool has_svc_prefix(const AL_TGopParam *gop)
{
#if ENC_T41
	if (!gop->bWriteAvcHdrSvcExt)
		return false;
#endif
	return gop->eMode & 4;
}

uint32_t GenerateAvcSliceHeader(const AL_TEncChanSliceView *ch, const AL_TEncRequest *req, AL_TSliceParam *sp,
				const AL_TPicBufAddrs *addrs, int offset, bool count_rest)
{
	const AL_TEncChanParam *cp = &ch->tParam;
	const AL_TPictureInfo *pic = &req->tPicInfo;
	AL_TBitStreamLite *bs = ch->pBS;
	uint8_t *end = (uint8_t *)addrs->pStream->pVirt + offset;
	bool first = sp->uFirstLCU == 0;
	int bits, bytes, rest = 0;
	uint8_t size;

	sp->uNut = is_idr(req) ? NAL_AVC_IDR : NAL_AVC_SLICE;
	AL_BitStreamLite_Reset(bs);
	avc_header(bs, ch, req, sp);

	/* the core goes on in the middle of a byte: give it the last bits */
	bits = AL_BitStreamLite_GetBitsCount(bs);
	bytes = (bits + 7) / 8;
	sp->uUnkF8 = 0;
	if (!cp->eEntropyMode) {
		sp->uUnkF8 = bits < 24 ? bits : 16 + bits % 8;
		rest = (sp->uUnkF8 + 7) / 8;
	}
	if (!count_rest) {
		bytes -= rest;
		rest = 0;
	}
	if (pic->eType == AL_SLICE_SKIP && !cp->eEntropyMode) {
		AL_AVC_GenerateSkippedPictureCavlc(bs, sp->uLcuWidth * sp->uLcuHeight);
		bytes = (AL_BitStreamLite_GetBitsCount(bs) + 7) / 8;
	}

	invalidate_last(end + rest);
	size = flush_nal(end + rest, AL_CODEC_AVC, sp->uNut, 0, 0, AL_BitStreamLite_GetData(bs), bytes,
			 pic->uFlags & AL_PICT_INFO_IS_REF ? 1 : 0,
			 long_start_code(cp, first, false)) - rest;
	sp->uUnk100 = 0;
	if (sp->uUnkF8)
		sp->uUnk100 = ((uint32_t)end[-1] << 24 | end[0] << 16 | end[1] << 8 | end[2]) >> (8 - bits % 8);

	if (has_svc_prefix(&cp->tGopParam)) {
		AL_BitStreamLite_Reset(bs);
		avc_svc_prefix(bs, pic);
		size += flush_nal(end - size, AL_CODEC_AVC, NAL_AVC_PREFIX, 0, 0, AL_BitStreamLite_GetData(bs), 3, 0,
				  long_start_code(cp, first, true));
	}
	flush_written(end + rest, size + rest);
	return size;
}
