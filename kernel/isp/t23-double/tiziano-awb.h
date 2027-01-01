/*
 * T23 auto white balance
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
	const u32 *cluster;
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
	const u32 *cluster;
};

/* the zones' mean colours for the user */
struct tisp_awb_zone {
	u8 r[AWB_ZONES];
	u8 g[AWB_ZONES];
	u8 b[AWB_ZONES];
};

struct tisp_awb_cluster {
	u32 enable;
	u32 moving_en;
	u32 moving_th;
	u32 param[7];
};

/* gain corrections, 1024 is none: R and B for high, medium and low colour temperature */
struct tisp_awb_ct_trend {
	u32 trend[6];
};

/* what an algorithm in user space wants */
struct tisp_awb_algo_attr {
	u32 reserved0[2];
	u32 change;
	u32 rgain;
	u32 bgain;
};

/* Without a stream the values of a sensor don't exist: the functions do nothing then. */
int tisp_awb_init(u8 vi, u32 height, u32 width, u8 single);	/* single: no other sensor */
int tisp_awb_deinit(u8 vi);
int tisp_awb_set_all_reg_cfg(u8 vi);
int tiziano_awb_dn_params_refresh(u8 vi);
void tiziano_awb_dump(void);
int tisp_awb_ev_update(u8 vi, u64 ev);

int tisp_g_wb_mode(int vi, struct tisp_wb_attr *attr);
int tisp_s_wb_mode(int vi, struct tisp_wb_attr attr);
int tiziano_s_wb_algo(int vi, u32 mode);
void tisp_awb_set_frz(int vi, u32 freeze);
void tisp_awb_get_frz(int vi, u8 *freeze);
void tisp_awb_get_ct(int vi, u32 *ct);
void tisp_awb_set_ct(int vi, const u32 *ct);
void tiziano_s_awb_start(int vi, u32 rgain, u32 bgain);
int tiziano_g_awb_start(int vi, u32 *gain);
int tisp_awb_get_zone(int vi, struct tisp_awb_zone *zone);
int tisp_awb_set_cluster_awb_params(int vi, struct tisp_awb_cluster cluster);
int tisp_awb_get_cluster_awb_params(int vi, struct tisp_awb_cluster *cluster);
int tisp_awb_set_ct_trend(int vi, struct tisp_awb_ct_trend trend);
int tisp_awb_get_ct_trend(int vi, struct tisp_awb_ct_trend *trend);

void tisp_awb_algo_init(u32 en);
void tisp_awb_algo_handle(const struct tisp_awb_algo_attr *attr);

#endif /* __TIZIANO_AWB_H__ */
