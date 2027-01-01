// SPDX-License-Identifier: MIT
/* Lambdas (rate against distortion) at the start of EP1, limits of the automatic QP at the start of EP2 */
#include "sched.h"

enum { NUM_QP = 52, NUM_COL = 4, GOLDEN_COL = 3 };

/* by slice type and QP; the fourth column of EP1 repeats that of the P slices */
static const uint8_t default_lambda[2][3][NUM_QP] = {
	[AL_CODEC_AVC] = {
		[AL_SLICE_B] = {
			1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 6, 6,
			7, 8, 9, 10, 11, 13, 14, 16, 18, 20, 23, 25, 29, 32, 36, 40, 45, 51, 57, 64, 72, 81,
			91,
		},
		[AL_SLICE_P] = {
			1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 5,
			5, 6, 6, 7, 8, 9, 10, 11, 13, 14, 15, 17, 19, 21, 24, 27, 30, 33, 37, 42, 47, 53, 59,
		},
		[AL_SLICE_I] = {
			1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 5, 5,
			6, 6, 7, 8, 9, 10, 11, 12, 14, 15, 17, 19, 21, 24, 27, 30, 34, 38, 42, 48, 53, 60, 67,
		},
	},
	[AL_CODEC_HEVC] = {
		[AL_SLICE_B] = {
			1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 4, 4, 4, 5, 6, 7,
			7, 9, 10, 11, 13, 15, 17, 19, 21, 24, 26, 29, 33, 37, 42, 47, 52, 58, 66, 74, 83, 93,
			104,
		},
		[AL_SLICE_P] = {
			1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 5,
			5, 6, 6, 7, 8, 9, 10, 11, 12, 14, 15, 17, 19, 21, 24, 27, 30, 33, 37, 42, 47, 53, 59,
		},
		[AL_SLICE_I] = {
			1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 5, 5,
			6, 6, 7, 8, 9, 10, 11, 12, 14, 15, 17, 19, 21, 24, 27, 30, 34, 38, 42, 48, 53, 60, 67,
		},
	},
};

/* T41: 16 bits per entry, two columns: that of the slice type and the golden one */
#if ENC_T41
static void put_columns(uint8_t *ep1, int qp, int lambda, int golden)
{
	uint16_t *out = (uint16_t *)ep1 + qp * 2;

	out[0] = lambda;
	out[1] = golden;
}

static void copy_default(uint32_t codec, AL_ESliceType type, uint8_t *ep1)
{
	const uint8_t (*table)[NUM_QP] = default_lambda[codec == AL_CODEC_HEVC];
	int qp;

	if (codec > AL_CODEC_HEVC || (int)type > GOLDEN_COL)
		return;
	for (qp = 0; qp < NUM_QP; qp++)
		put_columns(ep1, qp, table[(int)type == GOLDEN_COL ? AL_SLICE_P : type][qp] << 8, table[AL_SLICE_P][qp] << 8);
}
#else
static void copy_default(uint32_t codec, uint8_t *ep1)
{
	int qp, col;

	if (codec > AL_CODEC_HEVC)
		return;
	for (qp = 0; qp < NUM_QP; qp++)
		for (col = 0; col < NUM_COL; col++)
			ep1[qp * NUM_COL + col] = default_lambda[codec][col == GOLDEN_COL ? AL_SLICE_P : col][qp];
}
#endif

static int clip(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* 16 * 2^(qp / 3) */
static uint32_t square_step(int qp)
{
	static const uint32_t mantissa[3] = { 0x400000, 0x50a28a, 0x6597fa };
	int shift = 18 - qp / 3;

	return (mantissa[qp % 3] + (1u << (shift - 1))) >> shift;
}

#if ENC_T41
/* rounded down, 1..0xfffe */
static uint16_t int_sqrt(uint32_t v)
{
	uint32_t r = 0, bit;

	for (bit = 0x8000; bit; bit >>= 1)
		if ((r | bit) < 0xffff && (r | bit) * (r | bit) <= v)
			r |= bit;
	return r ? r : 1;
}

static void compute(uint8_t *ep1, int weight, bool golden)
{
	int qp;

	for (qp = 0; qp < NUM_QP; qp++) {
		int scale = golden ? 0x1000 : clip((qp - 12) * 4096 / 6, 0x2000, 0x400a);
		uint32_t step = square_step(qp);

		put_columns(ep1, qp, int_sqrt((weight * scale >> 12) * step), int_sqrt((90 * scale >> 12) * step));
	}
}
#else
/* rounded down, 1..254 */
static uint8_t int_sqrt(uint32_t v)
{
	uint32_t r = 1;

	while (r < 254 && (r + 1) * (r + 1) <= v)
		r++;
	return r;
}

static void compute(uint8_t *col, int weight, bool golden)
{
	int qp;

	for (qp = 0; qp < NUM_QP; qp++) {
		int w = weight;

		if (!golden)
			w = w * clip((qp - 12) * 4096 / 6, 0x2000, 0x400a) / 4096;
		col[qp * NUM_COL] = int_sqrt((uint32_t)w * square_step(qp) >> 16);
	}
}
#endif

static int factor(const AL_TEncChanParam *p, AL_ESliceType type, uint8_t temp_id)
{
	switch (type) {
	case AL_SLICE_I:
		return p->LdaFactors[0];
	case AL_SLICE_P:
		return p->LdaFactors[1];
	case AL_SLICE_B:
		return p->LdaFactors[temp_id ? temp_id + 1 : 2];
	default:
		return p->LdaFactors[2];
	}
}

void fill_lambdas(uint32_t mode, const uint8_t *loaded, AL_ESliceType type, uint8_t temp_id,
		  const AL_TEncChanParam *p, uint8_t *ep1, bool golden)
{
	const AL_TGopParam *gop = &p->tGopParam;
	int w = factor(p, type, temp_id), qp;

	switch (mode) {
	case AL_DEFAULT_LDA:
#if ENC_T41
		copy_default(AL_GET_CODEC(p->eProfile), type, ep1);
#else
		copy_default(AL_GET_CODEC(p->eProfile), ep1);
#endif
		break;
	case AL_LOAD_LDA:
		for (qp = 0; loaded && qp < NUM_QP; qp++) {
			int lambda = clip(loaded[qp * NUM_COL + type] * w / 256, 1, 255);

#if ENC_T41
			put_columns(ep1, qp, lambda << 8, loaded[qp * NUM_COL + GOLDEN_COL] << 8);
#else
			ep1[qp * NUM_COL + type] = lambda;
#endif
		}
		break;
	case AL_DYNAMIC_LDA:
		if (type == AL_SLICE_I)
			w = w * (gop->eMode & GOP_FLAG_LOW_DELAY ? 0xccc : 0x1000 - 205 * gop->uNumB) / 4096;
		else if (type == AL_SLICE_B && gop->eMode & AL_GOP_MODE_DEFAULT)
			w *= 2;
#if ENC_T41
		compute(ep1, w, golden);
#else
		if ((int)type < GOLDEN_COL)
			compute(ep1 + type, w, golden);
		if (type != AL_SLICE_I)
			compute(ep1 + GOLDEN_COL, 90, golden);
#endif
		break;
	}
}

struct auto_qp {
	uint16_t bound[6];
	int8_t dqp[6];
	uint8_t min_qp, max_qp;
};

static const struct auto_qp auto_start = { { 2500, 1000, 256, 5000, 7000, 9000 }, { 1, 3, 10, 1, 2, 3 }, 0, 0 };

#if ENC_T41
/*
 * Six bounds for the complexity of an LCU, the change of the QP beyond each, limits of the QP.
 * Adaptive mode puts the bounds around the mean complexity of the picture before: the higher the QP, the wider.
 */
void fill_auto_qp(uint8_t *ep2, uint8_t min_qp, uint8_t max_qp, bool preset, int cplx, int num_lcu, int log2_lcu,
		  int qp)
{
	static const uint8_t width[NUM_QP] = {
		1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
		3, 3, 3, 3, 3, 4, 4, 4, 5, 5, 6, 7, 9, 12, 16, 21, 27, 34,
	};
	struct auto_qp *a = (struct auto_qp *)ep2;

	*a = auto_start;
	if (!preset) {
		int c = cplx / (num_lcu * (log2_lcu - 1)), w = width[clip(qp, 0, NUM_QP - 1)];
		int half = c >> 1, quarter = c >> 2, eighth = c >> 3, small = c >> 5;

		a->bound[0] = clip((half + quarter + (c >> 4) + (c >> 6) - c) * w + c, 0, 0xffff);
		a->bound[1] = clip((half + eighth + (c >> 4) - c) * w + c, 0, 0xffff);
		a->bound[2] = clip((2 * quarter + eighth - small - c) * w + c, 0, 0xffff);
		a->bound[3] = clip(c - small * w, 0, 0xfffe);
		a->bound[4] = clip((eighth + small) * w + c, 0, 0xfffe);
		a->bound[5] = clip((quarter + eighth) * w + c, 0, 0xfffe);
	}
	a->min_qp = min_qp;
	a->max_qp = max_qp;
}
#else
/*
 * Six bounds for the complexity of an LCU, the change of the QP beyond each, limits of the QP.
 * Adaptive mode wants bounds around the mean complexity of the picture before, but the library has always taken it
 * from the status of the new request, where it is 0; so all bounds are.
 */
void fill_auto_qp(uint8_t *ep2, uint8_t min_qp, uint8_t max_qp, bool preset)
{
	struct auto_qp *a = (struct auto_qp *)ep2;
	static const struct auto_qp adaptive = { { 0 }, { 1, 2, 3, 1, 2, 3 }, 0, 0 };

	*a = preset ? auto_start : adaptive;
	a->min_qp = min_qp;
	a->max_qp = max_qp;
}
#endif
