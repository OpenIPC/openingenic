/*
 * Rate control inside the picture, done by the encoder core.
 *
 * The core compares the bits spent so far with a plan every few LCUs and changes the QP by a rule
 * table: the further off and the more difficult the next blocks, the bigger the change. Software only
 * prepares: the size a picture of each type should get, the rule tables (one buffer per type), and the
 * size and bit budget of the units the core decides about. Used in low-latency mode, and to keep
 * pictures below pMaxPictureSize in the others.
 *
 * SPDX-License-Identifier: MIT
 */
#include "rc_int.h"

static bool one_kind_of_picture(const AL_TGopParam *gop)
{
	return gop->eMode == AL_GOP_MODE_LOW_DELAY_P || gop->uGopLength < 2;
}

/* Outside low-latency mode the hardware only keeps pictures below a limit. */
static bool size_limited(const AL_TRCParam *p, int type)
{
	return p->eRCMode != AL_RC_LOW_LATENCY && p->pMaxPictureSize[type];
}

/* Bits for a picture: 95 % of the average; with I pictures 85 %, and what that saves in a GOP for the I picture. */
int GetTargetSize(const AL_TRCParam *p, const AL_TGopParam *gop, int type)
{
	uint32_t average = muldiv(p->uClkRatio, p->uTargetBitRate, p->uFrameRate * 1000), size, cpb, len = gop->uGopLength;

	if (!RC_T31 && size_limited(p, type))
		return muldiv(p->pMaxPictureSize[type], 95, 100);

	if (one_kind_of_picture(gop))
		return muldiv(average, 95, 100);
	if (type != AL_SLICE_I)
		return muldiv(average, 85, 100);
	if (RC_T41 && len > p->uFrameRate)	/* what one second saves is enough */
		len = p->uFrameRate;
	size = average + muldiv((len - 1) * 15, average, 100);
	cpb = muldiv(p->uTargetBitRate, p->uCPBSize, TICKS);
	return muldiv(size < cpb ? size : cpb, 95, 100);
}

struct rule_row { uint8_t bound; int8_t dqp[4]; };

/* Changes in the order the core counts: bits above plan (percent of the target size, falling) ... */
static const struct rule_row by_size[] = {
	{ 150, { 6, 7, 9, 12 } }, { 130, { 4, 5, 6, 8 } }, { 120, { 3, 4, 5, 6 } }, { 110, { 2, 2, 3, 4 } },
	{ 105, { 1, 1, 2, 3 } }, { 100, { 1, 1, 1, 2 } }, { 95, { 0, 0, 0, 0 } }, { 90, { -1, -1, -1, -1 } },
	{ 80, { -1, -1, -2, -3 } }, { 70, { -2, -2, -3, -4 } }, { 50, { -3, -4, -5, -6 } },
};
static const struct hwrc_rule by_size_last = { 1, { -4, -5, -6, -8 } };

/* ... and two tables by ratio, as fixed-point numbers with 20 fractional bits: here in 1/1000 */
struct ratio_row { uint16_t bound; int8_t dqp[4]; };
static const struct ratio_row by_ratio1[] = {
	{ 3000, { 4, 5, 6, 8 } }, { 2800, { 3, 4, 5, 6 } }, { 2600, { 2, 3, 4, 5 } }, { 2400, { 1, 2, 3, 4 } },
	{ 2200, { 1, 1, 2, 3 } }, { 2000, { 1, 1, 1, 2 } }, { 1800, { 1, 1, 1, 1 } },
};
static const struct ratio_row by_ratio2[] = {
	{ 1875, { 8, 10, 14, 19 } }, { 1800, { 6, 8, 10, 14 } }, { 1725, { 4, 5, 7, 10 } }, { 1650, { 3, 4, 5, 7 } },
	{ 1575, { 2, 3, 4, 5 } }, { 1500, { 1, 1, 2, 3 } },
};
#define N(a) (int)(sizeof(a) / sizeof *(a))

static void set_ratios(struct hwrc_tables *t, int column, const struct ratio_row *row, int n, bool on)
{
	int i;

	for (i = 0; i < n; i++) {
		t->rule[i][column].bound = on ? ((uint32_t)row[i].bound << 20) / 1000 : 0;
		memcpy(t->rule[i][column].dqp, row[i].dqp, 4);
	}
}

/* Fill the buffer of one picture type, for every core. */
#if RC_T41
void PreprocessHwRateCtrl(const AL_TRCParam *p, const AL_TGopParam *gop, uint8_t cores, int unused, int type, struct hwrc_tables *t)
#else
void PreprocessHwRateCtrl(const AL_TRCParam *p, const AL_TGopParam *gop, uint8_t cores, int type, struct hwrc_tables *t)
#endif
{
	bool ratios = !size_limited(p, type);
	uint32_t size = GetTargetSize(p, gop, type);
	int i;

	if (RC_T31 && !ratios)
		size = p->pMaxPictureSize[type] * 95 / 100;

	memset(t->rule, 0, sizeof t->rule);
	for (i = 0; i < N(by_size); i++) {
		t->rule[i][0].bound = muldiv(size, by_size[i].bound, 100);
		memcpy(t->rule[i][0].dqp, by_size[i].dqp, 4);
	}
	t->rule[i][0] = by_size_last;
	set_ratios(t, 1, by_ratio1, N(by_ratio1), ratios);
	set_ratios(t, 2, by_ratio2, N(by_ratio2), ratios);

	memset(t->qp_scale, 0, sizeof t->qp_scale);
	memcpy(t->qp_scale, rc_qp_scale, sizeof rc_qp_scale);
	memset(t->status, 0, sizeof t->status);

	for (i = 1; i < cores; i++) {
		memcpy(t[i].rule, t->rule, sizeof t->rule);
		memcpy(t[i].qp_scale, t->qp_scale, sizeof t->qp_scale);
		memset(t[i].status, 0, sizeof t->status);
	}
#if RC_T41				/* the buffers are cached there */
	for (i = 0; i < cores || !i; i++) {
		Rtos_FlushCacheMemory(t[i].rule, sizeof t->rule);
		Rtos_FlushCacheMemory(t[i].qp_scale, sizeof t->qp_scale);
		Rtos_FlushCacheMemory(t[i].status, sizeof t->status);
	}
#endif
}

/*
 * Units of one core. The core's row of `core_lcus` LCUs is cut into equal units of 5 to 32 LCUs (from 2 on
 * T41 if they are 64 pixels wide), the shortest that need no more than 64 units in a row and 1023 in the
 * picture; else one unit is a row.
 */
void InitHwRateCtrl(struct hwrc_param hw[2], const AL_TRCParam *p, const AL_TGopParam *gop, int width, int height,
		    uint8_t log2_lcu, int clk_per_lcu, int core_lcus)
{
	uint32_t round = (1 << log2_lcu) - 1, n = core_lcus, unit = n, len, shortest = RC_T41 && log2_lcu == 6 ? 2 : 5;
	int w = (int)(width + round) >> log2_lcu, h = (int)(height + round) >> log2_lcu, i;

	if (!n)
		return;
	for (len = n < 33 ? n - 1 : 32; (int)len >= (int)shortest; len--)
		if (n % len == 0 && h * n / len < 1024 && n / len < 65)
			unit = len;

	for (i = 0; i < 2; i++) {
		hw[i].enable = 1;
		hw[i].zero = 0;
		hw[i].unit_scale = 2 << 20;
		hw[i].unit_lcus = unit;
		hw[i].units = (uint8_t)(n / unit);
		hw[i].units_total = (uint8_t)(n / unit) * h;
		/* T41 has limits by type, but takes those of B pictures for the first */
		int min_qp = rcp_min_qp(p)[RC_T41 ? i : 0];

		hw[i].min_qp = min_qp;
		hw[i].max_qp = rcp_max_qp(p)[RC_T41 ? i : 0];
		hw[i].first_qp = min_qp < 16 ? 16 : min_qp;
		hw[i].initial_qp = p->iInitialQP;
		hw[i].one = 1;
		hw[i].clk_slope = (uint32_t)(w * 4) / unit + 1;
		hw[i].clk_offset = (uint32_t)(clk_per_lcu * 2 - 400) / 15;
		hw[i].lcu_width = w;
		hw[i].lcu_height = h;
	}
	UpdateHwRateCtrlParam(hw, p, gop);
}

/* Budgets of the units, again after a change of rate or GOP. */
void UpdateHwRateCtrlParam(struct hwrc_param hw[2], const AL_TRCParam *p, const AL_TGopParam *gop)
{
	uint32_t unit = hw[0].unit_lcus, row = unit * hw[0].units, w = hw[0].lcu_width, h = hw[0].lcu_height;
	int i;

	for (i = 0; i < 2; i++) {
		uint32_t size = GetTargetSize(p, gop, i == 0 || one_kind_of_picture(gop) ? AL_SLICE_I : AL_SLICE_P);
		uint32_t core_size = muldiv(row, size, w);	/* of the core's part of the picture */

		hw[i].bits_per_unit = row && h ? unit * core_size / (row * h) : 0;
		hw[i].margin = hw[i].bits_per_unit >> 4;
		hw[i].clk_per_unit = w && h && p->uFrameRate ? unit * p->uMaxBitRate / (w * h * p->uFrameRate) : 0;
	}
}
