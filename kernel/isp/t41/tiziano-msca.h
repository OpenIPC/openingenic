/*
 * The T41 ISP's scalers (MSCA): three output channels, each cropped, scaled and
 * cropped again, with coloured masks, lines and pictures (OSD) over them.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_MSCA_H__
#define __TIZIANO_MSCA_H__

#include <linux/types.h>
#include "tiziano-core.h"

#define MSCA_CHANNEL_NUM	3
#define MSCA_MASK_NUM		4	/* per channel */
#define MSCA_DRAW_NUM		20	/* these are common to all channels */
#define MSCA_OSD_NUM		8

/* what a channel's scaler does */
struct tisp_msca_par {
	u8 enable;
	u16 width __aligned(4);	/* the scaler's output */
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

enum tisp_draw_type {
	TISP_DRAW_FRAME		= 0,
	TISP_DRAW_CORNERS	= 1,
	TISP_DRAW_LINE		= 2,
};

struct tisp_msca_draw {
	u8 type;
	u8 enable __aligned(4);
	u16 x0;
	u16 y0;
	u16 x1;			/* of a frame: the width */
	u16 y1;			/* the height */
	u32 colour;
	u8 width;		/* of the line */
	u8 alpha;
	u16 corner;		/* length of the corners' lines */
};

struct tisp_msca_osd {
	u16 left;
	u16 top;
	u16 width;
	u16 height;
	u32 addr;		/* physical */
	u16 stride;
	u8 enable;
};

/* what lies over the pictures; a DMA engine writes what changed */
struct tisp_msca_overlay {
	struct tisp_msca_mask mask[MSCA_CHANNEL_NUM][MSCA_MASK_NUM];
	struct tisp_msca_draw draw[MSCA_DRAW_NUM];
	struct tisp_msca_osd osd[MSCA_OSD_NUM];
	u8 osd_type;
	u8 osd_order;		/* of the colours */
	u8 osd_pixel_alpha_disable;
	u32 osd_changed;	/* a bit for each */
	u32 mask_changed;	/* channel * MSCA_MASK_NUM + mask */
	u32 draw_changed;
};

#define MSCA_FLIP_NUM		6

struct tisp_msca_channel {
	u8 enable;
	u16 height;
	u16 width;
	u8 flip[MSCA_FLIP_NUM];	/* mirror and flip bits, see tisp_msca_set_mirr_flip() */
	u8 reserved[600];
} __aligned(4);

struct tisp_mscaler {
	u16 width;		/* the input */
	u16 height;
	struct tisp_msca_channel ch[MSCA_CHANNEL_NUM];
	struct tisp_msca_overlay overlay;
};

extern int isp_nv12_wbit;		/* the alignment of a line in memory */
extern struct tisp_msca_par msca[MSCA_CHANNEL_NUM];
extern struct tisp_mscaler mscaler;

int tisp_msca_init(int dev, u16 width, u16 height);
int tisp_msca_deinit(int dev);
int tisp_msca_param_array_get(int dev, void *buf, u32 *size);
int tisp_msca_param_array_set(int dev, const void *buf);
void tisp_msca_params_update(int dev);

/* "par" stays in use after the call */
void tisp_msca_chx_cfg_load(int dev, u8 channel, struct tisp_msca_par *par);
/* new cropping for all channels */
void tisp_msca_crop_api(int dev, struct tisp_msca_par *par);
int tisp_msca_set_mirr_flip(int dev, const struct tisp_mscaler *m);
/* what changed in m->overlay to the hardware; nothing while the DMA engine is busy */
int tisp_msca_set_omi_api(int dev, struct tisp_mscaler *m);

/* output buffers of a channel, physical addresses */
void tisp_msca_addr_fifo_write(int channel, u32 y, u32 uv);
void tisp_msca_addr_fifo_read(int channel, u32 *y, u32 *uv);

/* the infrared pixels' own output */
void tisp_msca_ir_init(u32 mode, int num, u32 stride);
void tisp_msca_addr_ir_fifo_write(u32 addr);
void tisp_msca_addr_ir_fifo_read(u32 *addr);
int tisp_irsca_para_calc(int dev);
int tisp_irsca_write_reg(int dev);
void tisp_irsca_remove(void);

/* the steps of the above */
int tisp_msca_pm_get_regsize(int dev, u32 *num);
int tisp_msca_pm_suspend(int dev, u32 **buf);
int tisp_msca_pm_resume(int dev);
int tisp_msca_para_calc(int dev, u8 channel, const struct tisp_msca_par *par);
void tisp_sin(u32 ratio, u32 num, s16 *out);
void tisp_msca_normalized(u32 phases, u32 num, s16 *curve);
void tisp_msca_curve_calc(int dev, int channel);
void tisp_msca_init_chx_cfg(int dev, u8 channel, struct tisp_msca_par *par);
void tisp_msca_scaling_algorithm(int dev);
int tisp_msca_write_reg(int dev);
void tisp_msca_ram_write(u32 reg, u32 value);
/* these add the number of registers written to *num */
void tisp_msca_ch_curve_write(int dev, u16 *num);
void tisp_msca_ch_curve_write_ctrl(int dev);
int tisp_msca_set_osd(u16 *num, struct tisp_msca_overlay *o);
int tisp_msca_set_line(u16 *num, struct tisp_msca_overlay *o);
int tisp_msca_set_mask(u16 *num, struct tisp_msca_overlay *o);

#endif /* __TIZIANO_MSCA_H__ */
