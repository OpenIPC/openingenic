// SPDX-License-Identifier: MIT
/*
 * The VC8000D's registers.
 *
 * The fields are those of the vendor's register table for this generation of
 * the core, with the post-processor where a core with ID 0x8001 has it. The
 * values are those that Ingenic's own library submits for the same streams.
 * Nothing here has run on an A1 yet.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cabac.h"
#include "dec.h"

#define ID_LOW_PP		0x8001
#define ID_HIGH_PP		0x9001

/* register, lowest bit, width */
#define F(reg, shift, bits)	((reg) << 16 | (shift) << 8 | (bits))

#define TABLE_SWAP		F(2, 12, 4)
#define CLOCK_GATE		F(2, 10, 1)
#define TILED_REFS		F(2, 7, 1)		/* H.264 */
#define MODE			F(3, 27, 5)
/* the High 10 pipeline, for 8 bits as well */
#define MODE_H264		15
#define MODE_H265		12
#define TOP_FIELD		F(3, 19, 1)
#define FILTER_DISABLE		F(3, 14, 1)
#define WRITE_MVS		F(3, 12, 1)
#define ORDER_COUNTS		F(3, 9, 1)
#define COMPRESSION_BYPASS	F(3, 8, 1)
/* no name is known, always set for H.264 */
#define H264_LIST		F(3, 6, 1)
#define BUFFER_EMPTY_IRQ	F(3, 2, 1)
#define PIC_WIDTH		F(4, 19, 13)
#define PIC_HEIGHT		F(4, 6, 13)
#define NUM_REFS		F(4, 0, 5)
#define START_BIT		F(5, 25, 7)
#define SCALING_LISTS		F(5, 24, 1)
#define CB_QP_OFFSET		F(5, 19, 5)
#define CR_QP_OFFSET		F(5, 14, 5)
#define SIGN_HIDING		F(5, 12, 1)
#define TEMPORAL_MVP		F(5, 11, 1)
#define CU_QP_DELTA_DEPTH	F(5, 5, 6)
#define CU_QP_DELTA		F(5, 4, 1)
#define STREAM_LEN		F(6, 0, 32)
#define CABAC			F(7, 31, 1)		/* H.264 */
#define CABAC_INIT_PRESENT	F(7, 31, 1)
#define DIRECT_8X8		F(7, 29, 1)
#define WEIGHTED_PRED		F(7, 28, 1)
#define WEIGHTED_BIPRED		F(7, 26, 2)
#define FILTER_SLICES		F(7, 25, 1)
#define FILTER_TILES		F(7, 24, 1)
#define AMP			F(7, 23, 1)
#define SAO			F(7, 22, 1)
#define PCM_FILTER_DISABLE	F(7, 21, 1)
#define SLICE_CHROMA_QP		F(7, 20, 1)
#define DEPENDENT_SLICES	F(7, 19, 1)
#define FILTER_OVERRIDE		F(7, 18, 1)
#define STRONG_INTRA		F(7, 17, 1)
#define BETA_OFFSET		F(7, 12, 5)
#define TC_OFFSET		F(7, 7, 5)
#define SLICE_EXTENSION		F(7, 6, 1)
#define SLICE_EXTRA_BITS	F(7, 3, 3)
#define FRAME_NUM_BITS		F(7, 16, 5)		/* H.264 */
#define FRAME_NUM		F(7, 0, 16)
#define CONSTRAINED_INTRA	F(8, 31, 1)
#define FILTER_CONTROL		F(8, 30, 1)
#define REDUNDANT_COUNT		F(8, 29, 1)
#define TRANSFORM_8X8		F(8, 28, 1)
#define MARKING_BITS		F(8, 17, 11)
#define IDR			F(8, 16, 1)
#define PCM_BITS_Y		F(8, 12, 4)
#define PCM_BITS_C		F(8, 8, 4)
#define REFS_L1			F(9, 19, 5)
#define REFS_L0			F(9, 14, 5)
#define SLICE_SKIP_BITS		F(9, 0, 14)
#define PPS_ID			F(9, 24, 8)		/* H.264 */
#define ORDER_COUNT_BITS	F(9, 0, 8)
#define TILE_COLS		F(10, 17, 7)
#define TILE_ROWS		F(10, 12, 5)
#define TILES			F(10, 1, 1)
#define ENTROPY_SYNC		F(10, 0, 1)
#define IDR_PIC_ID		F(12, 16, 16)
#define MIN_CB			F(12, 13, 3)
#define MAX_CB			F(12, 10, 3)
#define MIN_PCM			F(12, 7, 3)
#define MAX_PCM			F(12, 4, 3)
#define PCM			F(12, 3, 1)
#define TRANSFORM_SKIP		F(12, 2, 1)
#define TRANSQUANT_BYPASS	F(12, 1, 1)
#define LISTS_MODIFICATION	F(12, 0, 1)
#define START_CODES		F(13, 31, 1)
#define INIT_QP			F(13, 24, 7)
#define MIN_TB			F(13, 13, 3)
#define MAX_TB			F(13, 10, 3)
#define DEPTH_INTRA		F(13, 7, 3)
#define DEPTH_INTER		F(13, 4, 3)
#define PARALLEL_MERGE		F(13, 0, 4)
/* three entries of both lists in each register; H.264: of the B lists */
#define LIST_ENTRY(list, i)	F(14 + (i) / 3, (i) % 3 * 10 + (list) * 5, 5)
#define PARTIAL_CTB_X		F(20, 31, 1)
#define PARTIAL_CTB_Y		F(20, 30, 1)
#define PIC_WIDTH_4X4		F(20, 16, 12)
#define PIC_HEIGHT_4X4		F(20, 0, 12)
#define REF_NUMBER(i)		F(30 + (i) / 2, (i) % 2 * 16, 16)
#define H264_LONG_TERM(i)	F(38, 31 - (i), 1)
#define H265_LONG_TERM(i)	F(38, 15 - (i), 1)
#define REF_VALID(i)		F(39, 31 - (i), 1)
#define POC_DIFF(i)		F(46 + (i) / 4, 24 - (i) % 4 * 8, 8)
/* the luma filter: 1, -5, 20 */
#define FILTER_TAP(i)		F(49, 22 - (i) * 10, 10)
#define PREFETCH_THRESHOLD	F(55, 0, 16)
#define BUS_WIDTH		F(58, 8, 3)
#define BUS_WIDTH_128		2
#define MAX_BURST		F(58, 0, 8)

/* H.264: the initial P list */
#define FIRST_ENTRY(i)		F((i) < 4 ? 47 : (i) < 10 ? 10 : 11, \
				  ((i) < 4 ? (i) + 2 : ((i) - 4) % 6) * 5, 5)

/* the low halves of 64-bit addresses */
#define ADDR_OUT_LUMA		65
#define ADDR_REF_LUMA(i)	(67 + (i) * 2)
/* H.264: in an address, by the order counts of the two fields */
#define REF_TOP_IS_CLOSER	1
#define ADDR_OUT_CHROMA		99
#define ADDR_REF_CHROMA(i)	(101 + (i) * 2)
#define ADDR_OUT_MV		133
#define ADDR_REF_MV(i)		(135 + (i) * 2)
#define ADDR_TILE_SIZES		167
#define ADDR_STREAM		169
#define ADDR_SCALING		171
#define ADDR_H264_TABLES	175
#define ADDR_TILE_FILTER	179
#define ADDR_TILE_SAO		181
#define ADDR_TILE_BSD		183
#define ADDR_OUT_LUMA_TABLE	190
#define ADDR_REF_LUMA_TABLE(i)	(192 + (i) * 2)
#define ADDR_OUT_CHROMA_TABLE	224
#define ADDR_REF_CHROMA_TABLE(i) (226 + (i) * 2)

#define STREAM_BUFFER_LEN	F(258, 0, 32)
#define MAX_READS		F(265, 18, 10)
#define MAX_WRITES		F(265, 8, 10)
#define LUMA_STRIDE		F(314, 16, 16)
#define CHROMA_STRIDE		F(314, 0, 16)
/* bit 31 has them count instead of the core's own limits */
#define TIMEOUT_TOTAL		318
#define TIMEOUT			319
#define TIMEOUT_CYCLES		(1u << 31 | 0x5000000)

#define PP_ENABLE		F(320, 0, 1)
#define PP_IN_FORMAT		F(322, 27, 5)
#define PP_IN_TILED		1
#define PP_OUT_FORMAT		F(322, 18, 5)
#define PP_OUT_NV12		0
#define ADDR_PP_LUMA		326
#define ADDR_PP_CHROMA		328
#define PP_LUMA_STRIDE		F(329, 16, 16)
#define PP_CHROMA_STRIDE	F(329, 0, 16)
/* in steps of two pixels */
#define PP_IN_WIDTH		F(331, 16, 16)
#define PP_IN_HEIGHT		F(331, 0, 16)
#define PP_OUT_WIDTH		F(332, 16, 16)
#define PP_OUT_HEIGHT		F(332, 0, 16)
#define PP_RATIO_X		F(394, 24, 8)
#define PP_RATIO_Y		F(394, 16, 8)

/* H.264's tables, in bytes from their start */
#define H264_POCS		3680
#define H264_POC		3808
#define H264_SCALING		3824

static void put(uint32_t *regs, uint32_t field, uint32_t val)
{
	unsigned int shift = field >> 8 & 0xff, bits = field & 0xff;
	uint32_t mask = bits == 32 ? ~0u : (1u << bits) - 1;
	uint32_t *reg = &regs[field >> 16];

	*reg = (*reg & ~(mask << shift)) | (val & mask) << shift;
}

int vc_check_id(int vc, bool any)
{
	static bool logged;
	uint32_t id;
	int ret = dev_vc_id(vc, &id);

	if (ret)
		return ret;
	if (!__atomic_exchange_n(&logged, true, __ATOMIC_RELAXED))
		fprintf(stderr, "a1media: decoder core %#010x\n", id);
	if (id >> 16 == ID_LOW_PP)
		return 0;
	if (id >> 16 == ID_HIGH_PP) {
		fprintf(stderr, "a1media: core %#010x has its post-processor "
			"at other registers, which is not supported\n", id);
		return -EOPNOTSUPP;
	}
	fprintf(stderr, "a1media: decoder core %#010x is not known%s\n", id,
		any ? ", using it as asked" : "");

	return any ? 0 : -EOPNOTSUPP;
}

/* room for the core's progress words in front of the motion vectors */
#define MV_GAP			128

void vc_layout_h264(struct layout *l, uint32_t width, uint32_t height)
{
	uint32_t mbs = width / 16 * (height / 16), luma;

	l->stride = width * 4;
	luma = l->stride * (height / 4);
	l->chroma = ALIGN(luma, 128);
	l->mv = ALIGN(l->chroma + luma / 2, 128) + MV_GAP;
	l->size = l->mv + mbs * 80;
}

void vc_layout_h265(struct layout *l, uint32_t width, uint32_t height)
{
	uint32_t luma = ALIGN(width, 64) * ALIGN(height, 64);

	l->stride = ALIGN(width * 4, 64);
	l->chroma = luma;
	l->mv = luma + luma / 2 + MV_GAP;
	l->luma_table = l->mv + luma / 16;
	l->chroma_table = l->luma_table + luma / 64;
	l->size = l->chroma_table + luma / 64;
}

static void vc_setup_common(struct a1_dec *dec, const struct job *job)
{
	const struct layout *l = &dec->layout;
	uint32_t *r = dec->regs;
	unsigned int i;

	memset(dec->regs, 0, sizeof(dec->regs));
	r[1] = 1;
	put(r, CLOCK_GATE, 1);
	put(r, COMPRESSION_BYPASS, 1);
	put(r, START_CODES, 1);
	put(r, PREFETCH_THRESHOLD, 1);
	put(r, BUS_WIDTH, BUS_WIDTH_128);
	put(r, MAX_BURST, 16);
	put(r, MAX_READS, 64);
	put(r, MAX_WRITES, 64);
	r[TIMEOUT] = TIMEOUT_CYCLES;
	r[TIMEOUT_TOTAL] = TIMEOUT_CYCLES;

	r[ADDR_STREAM] = job->stream;
	put(r, STREAM_BUFFER_LEN, job->stream_size);
	put(r, STREAM_LEN, job->stream_len);

	put(r, LUMA_STRIDE, l->stride);
	put(r, CHROMA_STRIDE, l->stride);
	r[ADDR_OUT_LUMA] = job->surface;
	r[ADDR_OUT_CHROMA] = job->surface + l->chroma;
	r[ADDR_OUT_MV] = job->surface + l->mv;
	/* a stray index has to find a picture too */
	for (i = 0; i < DPB_MAX; i++) {
		uint32_t surface = i < job->num_refs ? job->refs[i].surface :
						       job->surface;

		r[ADDR_REF_LUMA(i)] = surface;
		r[ADDR_REF_CHROMA(i)] = surface + l->chroma;
		r[ADDR_REF_MV(i)] = surface + l->mv;
	}

	put(r, PP_ENABLE, 1);
	put(r, PP_IN_FORMAT, PP_IN_TILED);
	put(r, PP_OUT_FORMAT, PP_OUT_NV12);
	r[ADDR_PP_LUMA] = job->out;
	r[ADDR_PP_CHROMA] = job->out + job->out_stride * job->out_height;
	put(r, PP_LUMA_STRIDE, job->out_stride);
	put(r, PP_CHROMA_STRIDE, job->out_stride);
	put(r, PP_IN_WIDTH, job->out_width / 2);
	put(r, PP_IN_HEIGHT, job->out_height / 2);
	put(r, PP_OUT_WIDTH, job->out_width);
	put(r, PP_OUT_HEIGHT, job->out_height);
	put(r, PP_RATIO_X, 1);
	put(r, PP_RATIO_Y, 1);
}

/* ---- H.264 ---- */

static void put_le32(uint8_t *p, uint32_t val)
{
	p[0] = val;
	p[1] = val >> 8;
	p[2] = val >> 16;
	p[3] = val >> 24;
}

static void vc_write_cabac(uint8_t *p)
{
	unsigned int set, i;

	for (set = 0; set < 4; set++) {
		const int8_t (*c)[2] = h264_cabac_init[set];

		for (i = 0; i < H264_CABAC_CONTEXTS; i += 2, p += 4)
			put_le32(p, (uint32_t)(uint8_t)c[i][0] << 24 |
				    (uint8_t)c[i][1] << 16 |
				    (uint8_t)c[i + 1][0] << 8 |
				    (uint8_t)c[i + 1][1]);
	}
}

/* line by line, from the zig-zag order of the stream */
static uint8_t *vc_write_list(uint8_t *p, const uint8_t *list, unsigned int dim)
{
	unsigned int i, x = 0, y = 0;

	for (i = 0; i < dim * dim; i++) {
		p[(y * dim + x) ^ 3] = list[i];
		if ((x + y) & 1) {
			if (y == dim - 1)
				x++;
			else if (!x)
				y++;
			else
				x--, y++;
		} else {
			if (x == dim - 1)
				y++;
			else if (!y)
				x++;
			else
				x++, y--;
		}
	}

	return p + dim * dim;
}

/* true if there are scaling lists */
static bool vc_write_h264_tables(struct a1_dec *dec, const struct job *job,
				 const struct h264_pps *pps)
{
	uint8_t *p = dec->tables.map, list4[6][16], list8[2][64];
	bool scaling;
	unsigned int i;

	scaling = h264_scaling_lists(&dec->h264_sps, pps, list4, list8);
	dev_sync(dec->tables.fd, true, DEV_WRITE);
	vc_write_cabac(p);
	memset(p + H264_POCS, 0, TABLES_SIZE - H264_POCS);
	for (i = 0; i < job->num_refs; i++) {
		put_le32(p + H264_POCS + i * 8, job->refs[i].poc_top);
		put_le32(p + H264_POCS + i * 8 + 4, job->refs[i].poc_bottom);
	}
	put_le32(p + H264_POC, job->poc);
	if (scaling) {
		p += H264_SCALING;
		for (i = 0; i < 6; i++)
			p = vc_write_list(p, list4[i], 4);
		for (i = 0; i < 2; i++)
			p = vc_write_list(p, list8[i], 8);
	}
	dev_sync(dec->tables.fd, false, DEV_WRITE);

	return scaling;
}

static bool vc_top_is_closer(const struct job *job, unsigned int i)
{
	int64_t top = (int64_t)job->refs[i].poc_top - job->poc_top;
	int64_t bottom = (int64_t)job->refs[i].poc_bottom - job->poc_top;

	return llabs(top) < llabs(bottom);
}

static void vc_setup_h264_refs(uint32_t *r, const struct job *job)
{
	unsigned int i;

	for (i = 0; i < DPB_MAX; i++) {
		bool listed = i < job->num_init_b;

		put(r, FIRST_ENTRY(i), i);
		put(r, LIST_ENTRY(0, i), listed ? job->init_b[0][i] : i);
		put(r, LIST_ENTRY(1, i), listed ? job->init_b[1][i] : i);
	}
	for (i = 0; i < job->num_refs; i++) {
		put(r, REF_NUMBER(i), job->refs[i].number);
		put(r, REF_VALID(i), 1);
		put(r, H264_LONG_TERM(i), job->refs[i].long_term);
		if (vc_top_is_closer(job, i)) {
			r[ADDR_REF_LUMA(i)] |= REF_TOP_IS_CLOSER;
			r[ADDR_REF_CHROMA(i)] |= REF_TOP_IS_CLOSER;
		}
	}
}

void vc_setup_h264(struct a1_dec *dec, const struct job *job)
{
	const struct h264_slice *slice = &dec->h264_slice;
	const struct h264_pps *pps = &dec->h264.pps[slice->pps_id];
	const struct h264_sps *sps = &dec->h264_sps;
	uint32_t *r = dec->regs;

	vc_setup_common(dec, job);
	put(r, MODE, MODE_H264);
	put(r, TABLE_SWAP, 3);
	put(r, BUFFER_EMPTY_IRQ, 1);
	put(r, TILED_REFS, 1);
	put(r, H264_LIST, 1);
	put(r, ORDER_COUNTS, 1);
	put(r, TOP_FIELD, 1);
	put(r, WRITE_MVS, !!slice->ref_idc);
	put(r, FILTER_TAP(0), 1);
	put(r, FILTER_TAP(1), -5);
	put(r, FILTER_TAP(2), 20);

	/* the pipeline is H.265's and takes a macroblock for four 8x8 ones */
	put(r, MIN_CB, 3);
	put(r, MAX_CB, 4);
	put(r, PIC_WIDTH, sps->width_mbs * 2);
	put(r, PIC_HEIGHT, sps->height_mbs * 2);
	put(r, PIC_WIDTH_4X4, sps->width_mbs * 4);
	put(r, PIC_HEIGHT_4X4, sps->height_mbs * 4);
	put(r, NUM_REFS, MAX(sps->max_num_ref_frames, 1));
	put(r, FRAME_NUM_BITS, sps->log2_max_frame_num);
	put(r, DIRECT_8X8, sps->direct_8x8);

	put(r, PPS_ID, slice->pps_id);
	put(r, CABAC, pps->cabac);
	put(r, REFS_L0, pps->num_ref_idx[0]);
	put(r, REFS_L1, pps->num_ref_idx[1]);
	put(r, WEIGHTED_PRED, pps->weighted_pred);
	put(r, WEIGHTED_BIPRED, pps->weighted_bipred_idc);
	put(r, INIT_QP, pps->init_qp);
	put(r, CB_QP_OFFSET, pps->cb_qp_offset);
	put(r, CR_QP_OFFSET, pps->cr_qp_offset);
	put(r, FILTER_CONTROL, pps->deblocking_control);
	put(r, CONSTRAINED_INTRA, pps->constrained_intra);
	put(r, REDUNDANT_COUNT, pps->redundant_pic_cnt_present);
	put(r, TRANSFORM_8X8, pps->transform_8x8);

	put(r, FRAME_NUM, slice->frame_num);
	put(r, IDR, slice->nal_type == H264_NAL_IDR);
	put(r, IDR_PIC_ID, slice->idr_pic_id);
	put(r, ORDER_COUNT_BITS, slice->poc_bits);
	put(r, MARKING_BITS, slice->marking_bits);

	vc_setup_h264_refs(r, job);
	put(r, SCALING_LISTS, vc_write_h264_tables(dec, job, pps));
	r[ADDR_H264_TABLES] = job->tables;
}

/* ---- H.265 ---- */

/* The DC values, then each matrix column by column */
static void vc_write_scaling(uint8_t *p, const struct h265_scaling *s)
{
	unsigned int size, matrix, i, k, dim;

	memset(p, 0, 16);
	for (i = 0; i < 6; i++)
		p[i] = s->dc[0][i];
	p[6] = s->dc[1][0];
	p[7] = s->dc[1][3];
	p += 16;
	for (size = 0; size < 4; size++) {
		dim = size ? 8 : 4;
		for (matrix = 0; matrix < 6; matrix += size == 3 ? 3 : 1) {
			for (i = 0; i < dim * dim; i++) {
				k = h265_scan_pos(dim, i);
				p[(k & 7) * dim + (k >> 3)] =
					s->coef[size][matrix][i];
			}
			p += dim * dim;
		}
	}
}

/* bytes for each line of the edge between two tile columns */
#define EDGE_FILTER		8
#define EDGE_BSD		4
#define EDGE_SAO		48

static uint32_t vc_edge_lines(uint32_t height, unsigned int cols)
{
	return ALIGN(height, 64) * (cols - 1);
}

uint32_t vc_edges_size(uint32_t height, unsigned int cols)
{
	return vc_edge_lines(height, cols) *
	       (EDGE_FILTER + EDGE_BSD + EDGE_SAO);
}

static void vc_write_tiles(struct a1_dec *dec, const struct h265_pps *pps)
{
	uint16_t cols[H265_MAX_TILE_COLS], rows[H265_MAX_TILE_ROWS];
	uint8_t *p = dec->tables.map;
	unsigned int x, y;

	h265_tile_sizes(&dec->h265_sps, pps, cols, rows);
	for (y = 0; y < pps->num_rows; y++) {
		for (x = 0; x < pps->num_cols; x++) {
			*p++ = cols[x];
			*p++ = cols[x] >> 8;
			*p++ = rows[y];
			*p++ = rows[y] >> 8;
		}
	}
}

static void vc_setup_lists(uint32_t *r, const struct job *job)
{
	unsigned int before = job->num_before, after = job->num_after;
	unsigned int i, k;

	for (i = 0; i < DPB_MAX && job->num_refs; i++) {
		k = i % job->num_refs;
		put(r, LIST_ENTRY(0, i), k);
		if (k < after)
			k += before;
		else if (k < after + before)
			k -= after;
		put(r, LIST_ENTRY(1, i), k);
	}
}

void vc_setup_h265(struct a1_dec *dec, const struct job *job,
		   const struct h265_pps *pps)
{
	const struct h265_sps *sps = &dec->h265_sps;
	const struct h265_slice *slice = &dec->h265_slice;
	uint32_t ctb = 1 << sps->log2_ctb;
	const struct layout *l = &dec->layout;
	uint32_t *r = dec->regs;
	unsigned int i;

	vc_setup_common(dec, job);
	put(r, MODE, MODE_H265);
	put(r, BUFFER_EMPTY_IRQ, 1);
	put(r, WRITE_MVS, 1);
	put(r, IDR, h265_is_irap(slice->nal_type));
	put(r, SLICE_SKIP_BITS, slice->skip_bits);

	put(r, PIC_WIDTH, sps->width >> sps->log2_min_cb);
	put(r, PIC_HEIGHT, sps->height >> sps->log2_min_cb);
	put(r, PIC_WIDTH_4X4, sps->width / 4);
	put(r, PIC_HEIGHT_4X4, sps->height / 4);
	put(r, PARTIAL_CTB_X, !!(sps->width & (ctb - 1)));
	put(r, PARTIAL_CTB_Y, !!(sps->height & (ctb - 1)));
	put(r, MIN_CB, sps->log2_min_cb);
	put(r, MAX_CB, sps->log2_ctb);
	put(r, MIN_TB, sps->log2_min_tb);
	put(r, MAX_TB, sps->log2_max_tb);
	put(r, DEPTH_INTER, sps->max_depth_inter);
	put(r, DEPTH_INTRA, sps->max_depth_intra);
	put(r, AMP, sps->amp);
	put(r, SAO, sps->sao);
	put(r, STRONG_INTRA, sps->strong_intra);
	put(r, TEMPORAL_MVP, sps->temporal_mvp && !h265_is_idr(slice->nal_type));
	put(r, PCM, sps->pcm);
	put(r, PCM_BITS_Y, sps->pcm_bits_y);
	put(r, PCM_BITS_C, sps->pcm_bits_c);
	put(r, MIN_PCM, sps->log2_min_pcm);
	put(r, MAX_PCM, sps->log2_max_pcm);
	put(r, PCM_FILTER_DISABLE, sps->pcm_loop_filter_disabled);

	put(r, SIGN_HIDING, pps->sign_hiding);
	put(r, CU_QP_DELTA, pps->cu_qp_delta);
	put(r, CU_QP_DELTA_DEPTH, pps->cu_qp_delta_depth);
	put(r, INIT_QP, pps->init_qp);
	put(r, CB_QP_OFFSET, pps->cb_qp_offset);
	put(r, CR_QP_OFFSET, pps->cr_qp_offset);
	put(r, SLICE_CHROMA_QP, pps->slice_chroma_qp);
	put(r, WEIGHTED_PRED, pps->weighted_pred);
	put(r, WEIGHTED_BIPRED, pps->weighted_bipred);
	put(r, TRANSQUANT_BYPASS, pps->transquant_bypass);
	put(r, TRANSFORM_SKIP, pps->transform_skip);
	put(r, CONSTRAINED_INTRA, pps->constrained_intra);
	put(r, CABAC_INIT_PRESENT, pps->cabac_init_present);
	put(r, LISTS_MODIFICATION, pps->lists_modification);
	put(r, PARALLEL_MERGE, pps->log2_parallel_merge);
	put(r, DEPENDENT_SLICES, pps->dependent_slices);
	put(r, SLICE_EXTENSION, pps->slice_header_extension);
	put(r, SLICE_EXTRA_BITS, pps->extra_slice_header_bits);
	put(r, REFS_L0, pps->num_ref_idx[0]);
	put(r, REFS_L1, pps->num_ref_idx[1]);
	put(r, FILTER_SLICES, pps->loop_filter_across_slices);
	put(r, FILTER_TILES, pps->tiles && pps->loop_filter_across_tiles);
	put(r, FILTER_CONTROL, pps->deblocking_control);
	put(r, FILTER_OVERRIDE, pps->deblocking_override);
	put(r, FILTER_DISABLE, pps->deblocking_disabled);
	put(r, BETA_OFFSET, pps->beta_offset_div2);
	put(r, TC_OFFSET, pps->tc_offset_div2);
	put(r, TILES, pps->tiles);
	put(r, ENTROPY_SYNC, pps->entropy_sync);
	put(r, TILE_COLS, pps->num_cols);
	put(r, TILE_ROWS, pps->num_rows);

	/* 0 references hang the core */
	put(r, NUM_REFS, MAX(job->num_refs, 1));
	/* the current picture is the entry after the references */
	for (i = 0; i < DPB_MAX; i++) {
		if (i < job->num_refs) {
			put(r, POC_DIFF(i),
			    (uint32_t)job->poc - (uint32_t)job->refs[i].poc);
			put(r, H265_LONG_TERM(i), job->refs[i].long_term);
		} else {
			put(r, POC_DIFF(i), i == job->num_refs ? 0 : job->poc);
		}
	}
	vc_setup_lists(r, job);

	dev_sync(dec->tables.fd, true, DEV_WRITE);
	vc_write_tiles(dec, pps);
	put(r, SCALING_LISTS, sps->scaling_enabled);
	if (sps->scaling_enabled)
		vc_write_scaling(dec->tables.map + TABLES_SCALING,
				 pps->scaling_present ? &pps->scaling :
							&sps->scaling);
	dev_sync(dec->tables.fd, false, DEV_WRITE);

	if (pps->num_cols > 1) {
		uint32_t lines = vc_edge_lines(sps->height, pps->num_cols);

		r[ADDR_TILE_FILTER] = job->edges;
		r[ADDR_TILE_BSD] = job->edges + lines * EDGE_FILTER;
		r[ADDR_TILE_SAO] = job->edges + lines * (EDGE_FILTER + EDGE_BSD);
	}
	r[ADDR_TILE_SIZES] = job->tables;
	r[ADDR_SCALING] = job->tables + TABLES_SCALING;
	r[ADDR_OUT_LUMA_TABLE] = job->surface + l->luma_table;
	r[ADDR_OUT_CHROMA_TABLE] = job->surface + l->chroma_table;
	for (i = 0; i < DPB_MAX; i++) {
		uint32_t surface = i < job->num_refs ? job->refs[i].surface :
						       job->surface;

		r[ADDR_REF_LUMA_TABLE(i)] = surface + l->luma_table;
		r[ADDR_REF_CHROMA_TABLE(i)] = surface + l->chroma_table;
	}
}
