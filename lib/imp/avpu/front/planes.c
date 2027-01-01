// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* T41: which planes a picture consists of; checks of the QP table of a picture */
#include "enc_front.h"

#if ENC_T41
bool AL_Plane_IsPixelPlane(AL_EPlaneId id)
{
	return id <= AL_PLANE_YUV;
}

bool AL_Plane_IsMapPlane(AL_EPlaneId id)
{
	return id != AL_PLANE_MAX_ENUM && !AL_Plane_IsPixelPlane(id);
}

/* order: AL_C_ORDER_* */
int AL_Plane_GetBufferPixelPlanes(uint32_t order, AL_EPlaneId *planes)
{
	int n = 0;

	if (order == AL_C_ORDER_PACKED) {
		planes[n++] = AL_PLANE_YUV;
		return n;
	}
	planes[n++] = AL_PLANE_Y;
	if (order == AL_C_ORDER_SEMIPLANAR) {
		planes[n++] = AL_PLANE_UV;
	} else if (order != AL_C_ORDER_NONE) {
		planes[n++] = AL_PLANE_U;
		planes[n++] = AL_PLANE_V;
	}
	return n;
}

int AL_Plane_GetBufferPlanes(uint32_t order, bool compressed, AL_EPlaneId *planes)
{
	int n = AL_Plane_GetBufferPixelPlanes(order, planes);

	if (!compressed)
		return n;
	planes[n++] = AL_PLANE_MAP_Y;
	if (order == AL_C_ORDER_SEMIPLANAR) {
		planes[n++] = AL_PLANE_MAP_UV;
	} else if (order != AL_C_ORDER_NONE) {
		planes[n++] = AL_PLANE_MAP_U;
		planes[n++] = AL_PLANE_MAP_V;
	}
	return n;
}

bool AL_Plane_Exists(uint32_t order, bool compressed, AL_EPlaneId id)
{
	if (AL_Plane_IsMapPlane(id) && !compressed)
		return false;
	switch (id) {
	case AL_PLANE_Y:
	case AL_PLANE_MAP_Y:
		return true;
	case AL_PLANE_U:
	case AL_PLANE_V:
	case AL_PLANE_MAP_U:
	case AL_PLANE_MAP_V:
		return order == AL_C_ORDER_U_V || order == AL_C_ORDER_V_U;
	case AL_PLANE_UV:
	case AL_PLANE_MAP_UV:
		return order == AL_C_ORDER_SEMIPLANAR;
	case AL_PLANE_YUV:
		return order == AL_C_ORDER_PACKED && !compressed;
	default:
		return false;
	}
}

/* ---- QP tables ----
 * Every coding tree block has a byte, or a quad tree of them down to blocks of 16: the QP in 6 bits,
 * "only intra", "only motion vector 0".  Depth 2 puts a header of 4 bytes in front of the tree: the
 * QP of the block in 8 bits, the two flags, the smallest and the largest block. */
#define QP_SEGMENTS_SIZE	0x10

typedef struct {
	int iTableDepth;
	int iMaxDepth;
	bool bRelative;
	int iMinQP, iMaxQP;
	int iMaxMinBlk, iMaxMaxBlk;
	bool bAllowIntra, bAllowMV0;
} qp_rules;

static int qp_lcu_size(uint8_t log2_ctb, int depth)
{
	static const int size[] = { 4, 8, 32 };

	switch (depth) {
	case 0: return 1;
	case 1: return 8;
	case 2: return size[log2_ctb - 4];
	default:
		assert(0 && "Invalid QP Size");
		return 0;
	}
}

/* enough for any depth; granularity: blocks that share an entry, in one direction */
uint32_t AL_QPTable_GetFlexibleSize(AL_TDimension dim, uint32_t codec, uint8_t log2_ctb, uint8_t granularity)
{
	int block = granularity << log2_ctb;

	(void)codec;
	return QP_SEGMENTS_SIZE +
	       round_up(GetBlkNumber(dim.iWidth, dim.iHeight, block, block) * qp_lcu_size(log2_ctb, 2), 128);
}

static AL_ERR check_quad(const uint8_t *p, int depth, int quad, qp_rules r)
{
	bool deeper = depth < r.iMaxDepth;
	bool intra, mv0;
	int qp, i;
	AL_ERR err;

	if (depth == 0 && r.iTableDepth == 2) {
		int min_blk = p[2] & 7, max_blk = (p[2] >> 4) & 7;

		qp = r.bRelative ? (int8_t)p[0] : p[0];
		intra = p[1] & 1;
		mv0 = p[1] & 2;
		if (qp < r.iMinQP || qp > r.iMaxQP)
			return AL_ERR_QPLOAD_QP_VALUE;
		if (min_blk > r.iMaxMinBlk || max_blk > r.iMaxMaxBlk || (max_blk && min_blk > max_blk))
			return AL_ERR_QPLOAD_CU_SIZE;
		if (deeper && !r.bRelative) {	/* the tree is relative to the header */
			r.iMaxQP -= r.iMinQP;
			r.iMinQP = -r.iMaxQP;
			r.bRelative = true;
		}
		p += 4;
	} else {
		qp = p[0] & 0x3f;
		if (r.bRelative && qp >= 0x20)
			qp -= 0x40;
		intra = p[0] & 0x40;
		mv0 = p[0] & 0x80;
		if (qp < r.iMinQP || qp > r.iMaxQP)
			return AL_ERR_QPLOAD_QP_VALUE;
		/* the four of a quad stand together, behind them their quads */
		p += depth ? 4 + quad * 3 : 1;
	}
	r.bAllowMV0 &= !intra;
	r.bAllowIntra &= !mv0;
	if (!r.bAllowIntra && !r.bAllowMV0)
		return AL_ERR_QPLOAD_FORCE_FLAGS;
	for (i = 0; deeper && i < 4; i++) {
		err = check_quad(p + i, depth + 1, i, r);
		if (err)
			return err;
	}
	return AL_SUCCESS;
}

AL_ERR AL_QPTable_CheckValidity(const uint8_t *table, AL_TDimension dim, uint32_t codec, int depth,
				uint8_t log2_ctb, bool dis_intra, bool relative)
{
	int lcus = GetBlkNumber(dim.iWidth, dim.iHeight, 1 << log2_ctb, 1 << log2_ctb);
	qp_rules r;
	AL_ERR err;
	int size;

	if (codec == AL_CODEC_AVC && depth == 1)
		depth = 0;
	size = qp_lcu_size(log2_ctb, depth);
	r = (qp_rules){
		.iTableDepth = depth,
		.iMaxDepth = MIN(log2_ctb - 4, depth),
		.bRelative = relative,
		.iMaxMinBlk = MIN(4, log2_ctb - 1),
		.iMaxMaxBlk = log2_ctb - 1,
		.bAllowIntra = !dis_intra,
		.bAllowMV0 = true,
	};
	AL_ParamConstraints_GetQPBounds(codec, &r.iMinQP, &r.iMaxQP);
	if (relative) {
		r.iMaxQP -= r.iMinQP;
		r.iMinQP = -r.iMaxQP;
	}
	for (table += QP_SEGMENTS_SIZE; lcus > 0; lcus--, table += size) {
		err = check_quad(table, 0, 0, r);
		if (err)
			return err;
	}
	return AL_SUCCESS;
}
#endif
