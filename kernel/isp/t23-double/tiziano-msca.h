/*
 * The T23 ISP's scaler (MSCA): three output channels from one picture, each
 * cropped, scaled and cropped again.  Coloured masks per channel, pictures (OSD)
 * and lines over all channels.
 *
 * Each sensor has three channels of its own.  Where both sensors' channels are
 * numbered together, "channel" goes from 0 to 5; "ch" is a channel of one sensor.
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
#define MSCA_LINE_CFG_NUM	6	/* a sensor's own */
#define MSCA_OSD_NUM	8

/* the sizes of a channel */
struct tisp_msca_channel {
	u8 enable;
	u8 reserved0[3];
	u16 width;		/* scaler's output */
	u16 height;
	u16 crop_x;		/* the part of the scaler's output that is written */
	u16 crop_y;
	u16 crop_width;
	u16 crop_height;
	u16 reserved1[4];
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

/* a channel's settings, as they are written before each picture */
struct tisp_msca_ch_cfg {
	u16 height;		/* scaler's output */
	u16 width;
	u8 mirror;
	u8 flip;
	u8 reserved0[4];
	u16 fcrop_x;		/* the part of the picture that is scaled */
	u16 fcrop_y;
	u16 fcrop_width;
	u16 fcrop_height;
	u16 crop_enable;
	u16 crop_x;		/* the part of the scaler's output that is written */
	u16 crop_y;
	u16 crop_width;
	u16 crop_height;
	struct tisp_msca_mask mask[MSCA_MASK_NUM];
	/* over all channels: only channel 0's are used */
	struct tisp_msca_line line[MSCA_LINE_CFG_NUM];
	struct tisp_msca_osd osd[MSCA_OSD_NUM];
	u8 osd_format;
	u8 osd_order;
	u8 osd_pixel_alpha_disable;
	u8 reserved1[13];
};

/* a sensor's settings */
struct tisp_msca_cfg {
	u16 width[TISP_CHANNEL_NUM];	/* of the channel without a crop */
	u16 height[TISP_CHANNEL_NUM];
	u8 reserved0;
	u8 index;		/* of what the tuning tool sets: a line or a picture */
	u8 enable[TISP_CHANNEL_NUM];
	struct tisp_msca_ch_cfg ch[TISP_CHANNEL_NUM];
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

/* the user's settings, once more: nothing sets the overlays here */
struct tisp_mscaler {
	u32 reserved;
	struct {
		u8 enable;
		u8 reserved0[5];
		u8 mirror;
		u8 flip;
		u8 reserved1[600];
	} ch[TISP_CHANNEL_NUM];
	struct tisp_msca_omi omi;
};

extern struct tisp_msca_channel msca[TISP_SENSORS][TISP_CHANNEL_NUM];
extern struct tisp_mscaler mscaler[TISP_SENSORS];

/* the sensor's settings are there: from tisp_msca_init() to tisp_msca_deinit() */
bool tisp_msca_is_ready(int vi);
/* the settings, NULL if they are not there or there is no such sensor */
struct tisp_msca_cfg *tisp_msca_get_cfg(int vi);

void tisp_msca_normalized(int n, int unused, s16 *coef);
void tisp_sin(u32 step, u32 n, s16 *out);
int tisp_msca_para_calc(int vi, u8 ch);
void tisp_msca_init_chx_cfg(int vi, u8 ch);
void tisp_msca_ch_curve_write(int vi, u16 *count);
void tisp_msca_ch_curve_write_ctrl(int vi);
void tisp_msca_scaling_algorithm(int vi);
int tisp_msca_write_reg(int vi);
void tisp_msca_curve_calc(int vi, u8 ch);
void tisp_msca_chx_cfg_load(int vi, u8 ch);
int tisp_msca_params_refresh(u8 vi);
int tisp_msca_init(int vi, u16 width, u16 height);
void tisp_msca_deinit(u8 vi);
void tisp_msca_params_update(int vi);
void tisp_msca_set_all_reg_cfg(u8 vi);
void tisp_msca_crop_api(u8 vi, u8 ch, const struct tisp_msca_channel *par);
void tisp_msca_addr_fifo_write(u8 ch, u32 y, u32 uv);
void tisp_msca_addr_fifo_read(u8 ch, u32 *y, u32 *uv);
void tisp_msca_ir_init(void);
void tisp_msca_addr_ir_fifo_read(void);
void tisp_msca_addr_ir_fifo_write(void);

/* for the driver's frame channels, channel 0 to 5 */
void tisp_msca_chx_en(u8 channel, u8 enable);
void tisp_msca_channel_start(int channel);
int tisp_msca_channel_attr_set(int channel, const struct tisp_channel_attr *attr);

int tisp_msca_api_set_osd(int vi, u16 *count, struct tisp_msca_omi *omi);
int tisp_msca_api_set_mask(int vi, u16 *count, struct tisp_msca_omi *omi);
int tisp_msca_api_set_line(int vi, u16 *count, struct tisp_msca_omi *omi);
int tisp_msca_set_omi_api(int vi, struct tisp_mscaler *m);
int tisp_msca_api_set_mirr_flip(int vi, const struct tisp_mscaler *m);
/* write the settings */
void tisp_msca_api_set_func_mirr_flip(u8 vi);
void tisp_msca_api_set_func_mask(u8 vi);
void tisp_msca_api_set_func_line(u8 vi);
void tisp_msca_api_set_func_osd(u8 vi);
void tisp_msca_api_set_all_reg_cfg(u8 vi);
/* the settings in the user's form; 0 or an error, which the original never gave */
struct tisp_autozoom;
void tisp_msca_api_get_crop_info(u8 vi, struct tisp_autozoom *zoom);
int tisp_msca_api_get_mask_out_cfg(u8 vi, struct tisp_mask_block *mask);
int tisp_msca_api_set_mask_out_cfg(u8 vi, const struct tisp_mask_block *mask);
int tisp_msca_api_get_line_out_cfg(u8 vi, struct tisp_draw_block *draw);
int tisp_msca_api_set_line_out_cfg(u8 vi, const struct tisp_draw_block *draw);
void tisp_msca_api_get_osd_out_cfg(void);
int tisp_msca_api_set_osd_out_cfg(u8 vi, const struct tisp_osd_block *block);
void tisp_msca_api_set_osd_out_attribute_cfg(u8 vi, const struct tisp_osd_attr *attr);

#endif /* __TIZIANO_MSCA_H__ */
