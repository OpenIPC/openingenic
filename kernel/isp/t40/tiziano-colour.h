/*
 * Tone, colour and geometry modules of the T40 ISP: the tone curve (lce), defog,
 * colour correction (ccm), the hue and saturation tables (clm), the RGB to YUV
 * conversion (csc), lens distortion correction (hldc), the RGB histogram (gsm)
 * and the test picture (tstp).
 *
 * "dev" is the sensor's number: 0 is the main pipe, 1 the second one.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_COLOUR_H__
#define __TIZIANO_COLOUR_H__

#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/types.h>
#include <txx-funcs.h>
#include "tiziano-modules.h"
#include "tiziano-table.h"

/*
 * y at x on the line from (x0, y0) to (x1, y1), for x and y in any order; the
 * distances are unsigned.
 */
static inline s32 tisp_line_at(u32 x, u32 x0, u32 x1, s32 y0, s32 y1)
{
	u32 dx = tiz_absdiff(x1, x0), d = tiz_absdiff(x, x0);

	if (!dx)
		return y0;

	return y1 < y0 ? y0 - (y0 - y1) * d / dx : y0 + (y1 - y0) * d / dx;
}

/* ---- lce ---- */

extern u32 wdr_lce_para[TISP_PIPE_NUM];	/* set by wdr */

/* ---- csc ---- */

enum tisp_csc_version {
	TISP_CSC_BT601_FULL,
	TISP_CSC_BT601_CLIP,
	TISP_CSC_BT709_FULL,
	TISP_CSC_BT709_CLIP,
};

/* ---- gsm ---- */

#define GSM_HIST_NUM	256
#define GSM_BIN_NUM	5

/*
 * What struct tisp_hist_bins is here: a histogram and its shares, of 65535, in
 * five parts between the nodes
 */
struct tisp_gsm_hist {
	u32 hist[GSM_HIST_NUM];
	u32 bin[GSM_BIN_NUM];
	u8 node[GSM_BIN_NUM - 1];
	u8 zone_hor;
	u8 zone_ver;
	u8 reserved[2];
};

/* ---- tstp ---- */

int tisp_tstp_mark1_func(int dev, u16 enable, u16 colour, u32 x_num, const u16 *x,
			 u32 y_num, const u16 *y);
int tisp_tstp_mark2_func(int dev, u16 enable, u16 colour, u16 pos0, u16 pos1, u16 pos2, u16 pos3);

#endif /* __TIZIANO_COLOUR_H__ */
