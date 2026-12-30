/*
 * The T40 ISP's scalers (MSCA): three output channels per device, each cropped,
 * scaled and cropped again, with coloured masks, lines and pictures (OSD) over
 * them.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TIZIANO_MSCA_H__
#define __TIZIANO_MSCA_H__

#include <linux/spinlock.h>
#include <linux/types.h>
#include "tiziano-core.h"

#define MSCA_MASK_NUM	4	/* all three per channel */
#define MSCA_DRAW_NUM	16
#define MSCA_OSD_NUM	8

struct tisp_msca_mask {
	u8 enable;
	u16 left;
	u16 top;
	u16 width;
	u16 height;
	u32 colour;
};

enum tisp_draw_type {
	TISP_DRAW_LINE		= 0,
	TISP_DRAW_CORNERS	= 1,
	TISP_DRAW_FRAME		= 2,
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
	u32 addr;		/* physical, or the picture's own memory (kmalloc) */
	u16 stride;
	u8 enable;
	u8 foreign;		/* the memory isn't ours to free */
};

struct tisp_msca_channel {
	u8 enable;
	u16 height;		/* the scaler's output */
	u16 width;
	u8 mirror;
	u8 flip;
	u8 format;		/* of the output */
	u8 uv_swap;
	u16 fcrop_enable;	/* the part of the picture that is scaled */
	u16 fcrop_x;
	u16 fcrop_y;
	u16 fcrop_width;
	u16 fcrop_height;
	u16 crop_x;		/* the part of the scaler's output that is written */
	u16 crop_y;
	u16 crop_width;
	u16 crop_height;
	struct tisp_msca_mask mask[MSCA_MASK_NUM];
	struct tisp_msca_draw draw[MSCA_DRAW_NUM];
	struct tisp_msca_osd osd[MSCA_OSD_NUM];
	u8 osd_type;
	u8 osd_order;		/* of the colours */
	u8 osd_pixel_alpha_disable;
} __aligned(4);

/* a device's scalers */
struct tisp_mscaler {
	u16 width;		/* the input */
	u16 height;
	u32 joint_mode;		/* see struct tisp_dual_info */
	struct tisp_msca_channel ch[TISP_CHANNEL_NUM];
	spinlock_t slock;
};

extern struct tisp_mscaler mscaler_s0;	/* device 0's */
extern struct tisp_mscaler mscaler_s1;

/* "block" is 0x16 for device 0's registers, 0x17 for device 1's */
int Tzn_Msca_CpuWrite(int block, int reg, u32 value);
u32 Tzn_Msca_CpuRead(int block, int reg);
int Tzn_Msca_Shd_CpuWrite(int block, int reg, u32 value);

/* start values; the settings to the hardware */
int Tzn_Msca_init_cfg(int dev, u16 width, u16 height, struct tisp_mscaler *m);
int Tzn_Msca_cfg_load(u8 dev, struct tisp_mscaler *m);

/* output buffers of a channel */
int Tzn_Msca_addr_fifo_write(u8 dev, u8 channel, u32 y, u32 uv);
void Tzn_Msca_addr_fifo_read(u8 dev, u8 channel, u32 *y, u32 *uv);
int Tzn_Msca_addr_fifo_have_read(u8 dev, u8 channel);

/* What lies over the pictures is written by a DMA engine; not 0 while it is busy. */
int Tzn_Msca_Shd_Sta(void);
void Tzn_Msca_Shd_mask(u8 dev, struct tisp_mscaler *m);
void Tzn_Msca_Shd_osd(u8 dev, struct tisp_mscaler *m);
void Tzn_Msca_Shd_line_chx(u8 dev, struct tisp_mscaler *m, int channel);

#endif /* __TIZIANO_MSCA_H__ */
