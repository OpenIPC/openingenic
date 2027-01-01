/*
 * T21 auto white balance
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_AWB_H__
#define __TIZIANO_AWB_H__

#include <linux/types.h>
#include "tiziano-core.h"

#define AWB_MAX_NODES	15
#define AWB_ZONES	(AWB_MAX_NODES * AWB_MAX_NODES)

/* what the white point and its colour temperature are made of */
struct awb_ct_param {
	const u32 *light_src;	/* known white points, pairs of R/G and B/G */
	u32 light_num;
	const u32 *ct_th;	/* the colour temperatures expected: full weight between [0] and [2], */
				/* less down to [1] and up to [3] */
	const u32 *ct_para;	/* [0]: use ct_th, [1]: the weight outside, 256 is 1.0 */
	const u32 *weight;	/* of a zone's colour, on the mesh of rg_pos and bg_pos */
	u32 cols;
	u32 rows;
	const u32 *rg_pos;
	const u32 *bg_pos;
	const u32 *ct_mesh;	/* 10^6 / colour temperature, on the same mesh */
	const u32 *zone_weight;
	const u32 *dis_tw;	/* [0]: drop zones far from the mean, over [1], and weaken those over [2] */
	u32 *ct;		/* the result */
	const u32 *light_lut;	/* a zone's weight by its squared distance to a known white point */
	const u32 *pointpos;
};

struct awb_fpga_param {
	const u32 *r;
	const u32 *g;
	const u32 *b;
	const u32 *cnt;
	const u32 *cof;
	u32 *mf_para;
	const u32 *parameter;
	u32 pixel_cnt_th;
	const u32 *wb_static;
	const u32 *pointpos;
};

int tiziano_awb_init(u32 height, u32 width);
int tiziano_awb_dn_params_refresh(void);
void tiziano_awb_dump(void);
int tisp_awb_ev_update(u64 ev);

int tisp_g_wb_mode(struct tisp_wb_attr *attr);
int tisp_s_wb_mode(struct tisp_wb_attr attr);
void tisp_awb_set_frz(u32 freeze);
void tisp_awb_get_frz(u8 *freeze);
#endif /* __TIZIANO_AWB_H__ */
