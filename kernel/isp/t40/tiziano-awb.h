/*
 * T40 auto white balance: what is not in tiziano-modules.h.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_AWB_H__
#define __TIZIANO_AWB_H__

#include <linux/completion.h>
#include <linux/types.h>

/* an algorithm in user space instead of the driver's: what it gets to know ... */
struct tisp_awb_algo_info {
	u32 reserved0[2];
	u32 enable;
	u32 start_h;
	u32 start_v;
	u8 node_h;		/* number of zones */
	u8 node_v;
	u8 reserved1[2];
	u32 change;
};

/* ... and what it wants */
struct tisp_awb_algo_result {
	u32 reserved[2];
	u32 change;
	u32 rgain;
	u32 bgain;
	u32 ct;
};

/* the ioctl that waits for a device's statistics, in the ISP device driver */
extern struct completion awb_algo_comp[2];

void tisp_awb_algo_init(int dev, int enable, struct tisp_awb_algo_info *info);
void tisp_awb_algo_handle(int dev, const struct tisp_awb_algo_result *result);

/* AE's part: the mean brightness of its zones and the digital gain that it is for */
void tisp_ae_main_mean_update(u32 *mean, u32 *dgain);
void tisp_ae_sec_mean_update(u32 *mean, u32 *dgain);

/* AE is told of a face: the hardware takes the colour of the skin's area */
int tisp_awb_main_face_pos(int enable, u32 x0, u32 x1, u32 y0, u16 y1);
int tisp_awb_sec_face_pos(int enable, u32 x0, u32 x1, u32 y0, u16 y1);

#endif /* __TIZIANO_AWB_H__ */
