/*
 * T21 autofocus statistics
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_AF_H__
#define __TIZIANO_AF_H__

#include <linux/types.h>

/* the autofocus settings and results in the driver's interface to the user */
struct tisp_af_attr {
	u32 fv;			/* the results, >> metrics_shift */
	u32 fv_alt;
	u8 enable;
	u8 metrics_shift;
	u16 delta;		/* weights of the horizontal and of the vertical part */
	u16 theta;
	u16 hilight_th;
	u16 alpha_iir0;		/* weight of the first IIR against the first FIR filter */
	u8 vstart;
	u8 hstart;
	u8 cols;
	u8 rows;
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

int tiziano_af_init(u32 height, u32 width);
int tiziano_af_dn_params_refresh(void);
void tiziano_af_dump(void);
int tisp_af_get_metric(u32 *fv);
int tisp_af_get_attr(struct tisp_af_attr *attr);
int tisp_af_set_attr(struct tisp_af_attr attr);
int tisp_af_param_array_get(int id, void *buf, int *size);
int tisp_af_param_array_set(int id, void *buf, int *size);

#endif /* __TIZIANO_AF_H__ */
