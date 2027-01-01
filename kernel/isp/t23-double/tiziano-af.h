/*
 * T23 autofocus statistics. "vi" is the sensor's index.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_AF_H__
#define __TIZIANO_AF_H__

#include <linux/types.h>

/* a filter's eight values, as the user sees them */
struct tisp_af_ldg {
	u8 v0, v1;
	u16 v2;
	u8 v3, v4, v5;
	u16 v6;
	u8 v7;
};

/* the autofocus settings and results in the driver's interface to the user, 88 bytes */
struct tisp_af_attr {
	u32 fv;			/* the results, >> metrics_shift */
	u32 fv_alt;
	u32 fv_first;
	u32 fv_second;
	u8 enable;
	u8 metrics_shift;
	u16 delta;		/* weights of the horizontal and of the vertical part */
	u16 theta;
	u16 hilight_th;
	u16 alpha_iir0;		/* weights of the IIR against the FIR filters */
	u16 alpha_iir1;
	u8 vstart;
	u8 hstart;
	u8 cols;
	u8 rows;
	u8 frame_num;
	u8 sw[4];
	struct tisp_af_ldg fir0;
	struct tisp_af_ldg fir1;
	struct tisp_af_ldg iir0;
	struct tisp_af_ldg iir1;
};

/* everything that the focus value is made of */
struct af_static_param {
	u32 *zone;
	u32 *fird0;
	u32 *fird1;
	u32 *iird0;
	u32 *iird1;
	u32 *y_sum;
	u32 *high_luma_cnt;
	u32 *weight;
	u32 *fv;
	u32 *fv_wmean;
	u32 *tilt;
	u32 *pointpos;
	u32 width;		/* of the image */
	u32 height;
};

int tisp_af_init(u8 vi, u32 height, u32 width, u8 sensor_num);
void tisp_af_deinit(u8 vi);
int tiziano_af_dn_params_refresh(u8 vi);
void tisp_af_all_reg_cfg(u8 vi);
void tiziano_af_dump(void);
int tisp_af_get_metric(int vi, u32 *fv);
int tisp_af_get_attr(int vi, struct tisp_af_attr *attr);
int tisp_af_set_attr(u8 vi, struct tisp_af_attr attr);
int tisp_af_get_zone(int vi, void *buf);

#endif /* __TIZIANO_AF_H__ */
