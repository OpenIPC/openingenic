// SPDX-License-Identifier: MIT
/* T30: the registers of the NCU's filter for a gain of the sensor. */
#ifdef CHIP_T30
#include <stddef.h>

#include "../include/imp/imp_log.h"

#include "ncu.h"

#define DEBUG(...) \
	imp_log_fun(IMP_LOG_LEVEL_DEBUG, IMP_Log_Get_Option(), IMP_LOG_OUT_SERVER, "NCUFUNC", \
		    __FILE__, __LINE__, "ncu_func_par_download", __VA_ARGS__)

/* the first of the nine gains that is not below this one, NCU_GAINS if none */
static int find_gain(const int32_t *gain, int now)
{
	int i;

	for (i = 0; i < NCU_GAINS && now > gain[i]; i++)
		;
	return i;
}

static int32_t step(const int32_t *curve, int i)
{
	return curve[i < NCU_GAINS ? i : NCU_GAINS - 1];
}

static int32_t line(const int32_t *curve, const int32_t *gain, int i, int now)
{
	double part, diff;
	int32_t a, b;

	/* outside of the nine; the original divides 0 by 0 here when two gains are equal */
	if (i == 0 || i == NCU_GAINS)
		return step(curve, i);
	a = curve[i - 1];
	b = curve[i];
	part = (int32_t)((uint32_t)gain[i] - gain[i - 1]);
	/*
	 * Where the values fall the original goes from the lower one to the
	 * higher one, too. The files are made for that, so it stays.
	 */
	if (b < a) {
		diff = (int32_t)((uint32_t)a - b);
		a = b;
	} else {
		diff = (int32_t)((uint32_t)b - a);
	}
	return diff / part * (int32_t)((uint32_t)now - gain[i - 1]) + a;
}

static uint32_t bits(int32_t value, int width, int shift)
{
	return ((uint32_t)value & ((1u << width) - 1)) << shift;
}

static uint32_t blocks(int size, int block)
{
	return size / block + (size % block != 0);
}

/* registers that are always 0 */
static void clear(uint32_t from, uint32_t to)
{
	for (; from <= to; from += 4)
		ncu_write(from, 0);
}

uint32_t ncu_filter_top(const struct ncu_filter *f, uint32_t old)
{
	return bits(old, 8, 0) | (f->top << 8 & 0xffff35ff) | bits(f->top_9, 1, 9) |
	       bits(f->top_11, 1, 11) | bits(f->top_11, 1, 14) | bits(f->top_11, 1, 15);
}

static void log_values(const int32_t *v)
{
#define SHOW(name, value) DEBUG("%-39s= %d \n", #name, value);
#include "ncu_show.h"
#undef SHOW
}

int ncu_filter_write(const struct ncu_filter *f, int gain, int width, int height)
{
	int i = find_gain(f->gain, gain);
	int32_t v[NCU_CURVES];
	int k, block, uv_block;
	uint32_t top;

	for (k = 0; k < NCU_CURVES; k++)
		v[k] = k == BLOCK || k == Y_SE_10 ? step(f->curve[k], i) :
						    line(f->curve[k], f->gain, i, gain);
	block = v[BLOCK];
	uv_block = block / 2;
	/* the original divides by them */
	if (!uv_block)
		return -1;

	top = ncu_filter_top(f, ncu_read(NCU_TOP));
	ncu_write(NCU_UPDATE, NCU_UPDATE_OFF);
	if (f->flags & NCU_SET_TOP)
		ncu_write(NCU_TOP, top);
	if (f->flags & NCU_START)
		ncu_write(NCU_CTRL, 2);
	if (f->flags & NCU_LOG_GAIN)
		DEBUG("@@@ INFO : gain = %d(0x%x)\n", gain, gain);
	if (f->flags & NCU_LOG_VALUES) {
		DEBUG("@@@@NCU DRIVER :# CTRL_FLAGS = 0x%x\n", f->flags);
		DEBUG("@@@@NCU DRIVER :# TOP_FUNCS  = 0x%x\n", top);
		log_values(v);
	}

	/* brightness: spatial filter over the last picture, over this one, both together */
	clear(0x180, 0x1b0);
	ncu_write(0x1d0, bits(v[Y_BLUR_WINDOW], 2, 0) | 0x200 | bits(v[Y_SE_10], 1, 10));
	ncu_write(0x1d4, bits(v[Y_BDV_X], 9, 0) | bits(v[Y_BDV_X], 9, 10) | 0x1ff << 20);
	ncu_write(0x1d8, 0x1ff << 10 | 0x1ff);
	ncu_write(0x1dc, bits(v[Y_BDV_Y1], 9, 16) | bits(v[Y_BDV_Y0], 9, 0));
	ncu_write(0x1e0, bits(v[Y_BDV_Y1], 9, 16) | bits(v[Y_BDV_Y1], 9, 0));
	clear(0x1e4, 0x1e8);
	ncu_write(0x1ec, bits(v[Y_SE_A], 6, 0) | bits(v[Y_SE_B], 6, 8) |
			 bits(v[Y_SE_C], 6, 16) | bits(v[Y_SE_D], 6, 24));
	ncu_write(0x1f0, bits(v[Y_SE_E], 6, 0));
	clear(0x1f4, 0x1f8);
	ncu_write(0x1fc, 0xffff);
	ncu_write(0x200, 0x147f);
	ncu_write(0x204, bits(v[Y_BDV_Y1], 9, 0));
	ncu_write(0x208, bits(v[Y_CORNER_ADJ], 6, 24) | bits(v[Y_CORNER_ADJ], 6, 16) |
			 bits(v[Y_CORNER_LENGTH], 10, 0));
	ncu_write(0x220, bits(v[Y_FUSION_MODE], 2, 29) | bits(v[Y_MV_THRES], 9, 20) |
			 bits(v[Y_M_BLUR], 9, 10) | bits(v[Y_S_BLUR], 9, 0));
	clear(0x224, 0x250);
	ncu_write(0x254, bits(v[Y_S_SUPPRESS_SLOPE], 3, 24) | bits(v[Y_S_SUPPRESS], 8, 16) |
			 bits(v[Y_S_SUPPRESS_SLOPE], 3, 8) | bits(v[Y_S_SUPPRESS], 8, 0));
	clear(0x258, 0x284);
	ncu_write(0x288, bits(v[Y_M_SUPPRESS_SLOPE], 3, 24) | bits(v[Y_M_SUPPRESS], 8, 16) |
			 bits(v[Y_M_SUPPRESS_SLOPE], 3, 8) | bits(v[Y_M_SUPPRESS], 8, 0));

	/* brightness: statistics */
	ncu_write(0x2a0, bits(v[Y_PSN_LIMIT], 9, 20) | bits(v[Y_PSN_12], 8, 12) |
			 bits(v[Y_STA_9], 1, 9) | bits(v[Y_STA_8], 1, 8) | bits(v[PSN_LOW], 5, 0));
	ncu_write(0x2a4, bits(v[Y_BDV_Y1], 9, 16) | bits(v[Y_PSN_LIMIT], 9, 0));
	ncu_write(0x2a8, bits(v[Y_BLUR_WINDOW], 2, 0));
	ncu_write(0x2ac, bits(block / 16, 8, 16) | bits(block / 16, 8, 0));
	ncu_write(0x2c4, bits(blocks(width, block), 8, 16) | bits(blocks(height, block), 10, 0));
	ncu_write(0x2b0, bits(v[Y_STA_2B0], 9, 0));
	ncu_write(0x2b4, bits(v[STA_DIFF], 9, 16) | bits(v[STA_DIFF], 9, 0));
	ncu_write(0x2b8, v[STA_MV_NUM]);
	ncu_write(0x2c0, bits(block % 16, 4, 8) | bits(block % 16, 4, 0));
	ncu_write(0x2bc, 0xff);
	ncu_write(0x2d0, bits(v[Y_BI_X0], 8, 0));
	ncu_write(0x2d4, 0x10);
	clear(0x2d8, 0x2dc);

	/* colour: the same */
	clear(0x300, 0x32c);
	ncu_write(0x340, bits(v[UV_BDV_Y1], 9, 16) | 1);
	ncu_write(0x344, 0xff << 16 | 0xff);
	ncu_write(0x348, bits(v[UV_BDV_X], 9, 16) | bits(v[UV_BDV_X], 9, 0));
	ncu_write(0x34c, 0x1ff << 16 | 0x1ff);
	ncu_write(0x350, bits(v[UV_BDV_Y1], 9, 16) | bits(v[UV_BDV_Y0], 9, 0));
	ncu_write(0x354, bits(v[UV_BDV_Y1], 9, 0));
	clear(0x358, 0x35c);
	ncu_write(0x360, bits(v[UV_SE_A], 6, 0) | bits(v[UV_SE_B], 6, 8) |
			 bits(v[UV_SE_C], 6, 16) | bits(v[UV_SE_D], 6, 24));
	ncu_write(0x364, bits(v[UV_SE_E], 6, 0));
	clear(0x368, 0x36c);
	ncu_write(0x370, bits(v[UV_CORNER_ADJ], 6, 24) | bits(v[UV_CORNER_ADJ], 6, 16) |
			 bits(v[UV_CORNER_LENGTH], 10, 0));
	ncu_write(0x390, bits(v[UV_MV_THRES], 9, 0));
	clear(0x394, 0x3a8);
	ncu_write(0x3ac, bits(v[UV_S_BLUR], 9, 0));
	ncu_write(0x3b0, 0xff << 16 | 0xff);
	clear(0x3b4, 0x3c8);
	ncu_write(0x3cc, bits(v[UV_M_BLUR], 9, 0));
	ncu_write(0x3d0, 0xff << 16 | 0xff);
	ncu_write(0x3e0, bits(v[UV_PSN_LIMIT], 9, 20) | bits(v[UV_PSN_12], 8, 12) |
			 bits(v[PSN_LOW], 5, 4) | bits(v[UV_STA_1], 1, 1) | bits(v[UV_STA_0], 1, 0));
	ncu_write(0x3e4, bits(v[UV_BDV_Y1], 9, 16) | bits(v[UV_PSN_LIMIT], 9, 0));
	ncu_write(0x3e8, bits(uv_block / 16, 8, 16) | bits(uv_block / 16, 8, 0));
	ncu_write(0x3ec, bits(v[UV_STA_3EC], 9, 0));
	ncu_write(0x3f0, bits(v[STA_DIFF], 9, 16) | bits(v[STA_DIFF], 9, 0));
	ncu_write(0x3f4, bits(v[STA_MV_NUM] / 2, 21, 0));
	ncu_write(0x3fc, bits(uv_block % 16, 4, 8) | bits(uv_block % 16, 4, 0));
	ncu_write(0x400, bits(blocks(width / 2, uv_block), 8, 16) |
			 bits(blocks(height / 2, uv_block), 10, 0));
	ncu_write(0x3f8, bits(v[FALSE_COLOR_SLOPE], 2, 16) | 0x80 << 8 | bits(v[FALSE_COLOR], 8, 0));
	ncu_write(NCU_UPDATE, NCU_UPDATE_ON);
	return 0;
}
#endif
