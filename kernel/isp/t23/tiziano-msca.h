/*
 * The T23 ISP's scaler (MSCA): three output channels from one picture, each
 * cropped, scaled and cropped again.  Coloured masks per channel, pictures (OSD)
 * and lines over all channels.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_MSCA_H__
#define __TIZIANO_MSCA_H__

#include <linux/types.h>
#include "tiziano-core.h"

#define MSCA_MASK_NUM	4	/* per channel */
#define MSCA_LINE_NUM	20
#define MSCA_OSD_NUM	8

/* the sizes of a channel */
struct tisp_msca_channel {
	u8 enable;
	u8 reserved0[3];
	u16 width;		/* scaler's output */
	u16 height;
	u16 fcrop_x;		/* the part of the picture that is scaled */
	u16 fcrop_y;
	u16 fcrop_width;
	u16 fcrop_height;
	u16 crop_x;		/* the part of the scaler's output that is written */
	u16 crop_y;
	u16 crop_width;
	u16 crop_height;
};

struct tisp_msca_mask {
	u8 enable;
	u16 left;
	u16 top;
	u16 width;
	u16 height;
	u32 colour;
};

struct tisp_msca_line {
	u8 type;		/* enum tisp_draw_type */
	u8 reserved0[3];
	u8 enable;
	u16 x0;
	u16 y0;
	u16 x1;			/* of a frame: the width */
	u16 y1;			/* the height */
	u32 colour;
	u8 alpha;
	u8 width;
	u16 corner;
};

struct tisp_msca_osd {
	u16 left;
	u16 top;
	u16 width;
	u16 height;
	u32 paddr;
	u16 stride;
	u8 enable;
};

/* what lies over the pictures; "changed" has a bit for each that is to be written */
struct tisp_msca_omi {
	struct tisp_msca_mask mask[TISP_CHANNEL_NUM][MSCA_MASK_NUM];
	struct tisp_msca_line line[MSCA_LINE_NUM];
	struct tisp_msca_osd osd[MSCA_OSD_NUM];
	u8 osd_format;
	u8 osd_order;
	u8 osd_pixel_alpha_disable;
	u8 osd_changed;
	u8 mask_changed;
	u8 line_changed;
	u8 reserved[2];
};

/* the user's settings */
struct tisp_mscaler {
	u16 width[TISP_CHANNEL_NUM];
	u16 height[TISP_CHANNEL_NUM];
	struct {
		u8 enable;
		u8 reserved0[5];
		u8 mirror;
		u8 flip;
		u8 reserved1[600];
	} ch[TISP_CHANNEL_NUM];
	struct tisp_msca_omi omi;
};

extern struct tisp_msca_channel msca[TISP_CHANNEL_NUM];
extern struct tisp_mscaler mscaler;

void tisp_msca_normalized(int n, int unused, s16 *coef);
void tisp_sin(u32 step, u32 n, s16 *out);
int tisp_msca_para_calc(int dev, u8 ch, const struct tisp_msca_channel *par);
void tisp_msca_init_chx_cfg(int dev, u8 ch, struct tisp_msca_channel *par);
void tisp_msca_ch_curve_write(int dev, u16 *count);
void tisp_msca_ch_curve_write_ctrl(int dev);
void tisp_msca_scaling_algorithm(int dev);
int tisp_msca_write_reg(int dev);
void tisp_msca_curve_calc(int dev, u8 ch);
void tisp_msca_chx_cfg_load(int dev, u8 ch, struct tisp_msca_channel *par);
int tisp_msca_params_refresh(void);
int tisp_msca_init(int dev, u16 width, u16 height);
void tisp_msca_deinit(void);
void tisp_msca_params_update(int dev);
void tisp_msca_crop_api(int dev, u8 ch, struct tisp_msca_channel *par);
void tisp_msca_addr_fifo_write(u8 ch, u32 y, u32 uv);
void tisp_msca_addr_fifo_read(u8 ch, u32 *y, u32 *uv);
void tisp_msca_ir_init(void);
void tisp_msca_addr_ir_fifo_read(void);
void tisp_msca_addr_ir_fifo_write(void);
int tisp_msca_api_set_osd(int dev, u16 *count, struct tisp_msca_omi *omi);
int tisp_msca_api_set_mask(int dev, u16 *count, struct tisp_msca_omi *omi);
int tisp_msca_api_set_line(int dev, u16 *count, struct tisp_msca_omi *omi);
int tisp_msca_set_omi_api(int dev, struct tisp_mscaler *m);
int tisp_msca_api_set_mirr_flip(int dev, const struct tisp_mscaler *m);
void tisp_msca_api_get_fcrop(int dev, struct tisp_fcrop *crop);
void tisp_msca_api_set_fcrop(int dev, u8 enable, u16 top, u16 left, u16 width, u16 height);

#endif /* __TIZIANO_MSCA_H__ */
