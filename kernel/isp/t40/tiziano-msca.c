/*
 * The T40 ISP's scaler (MSCA) and its overlays.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/kernel.h>
#include <linux/string.h>
#include <txx-funcs.h>
#include "tiziano-core.h"
#include "tiziano-msca.h"

#define MSCA_BLOCK(dev)		(0x16 + (dev))
#define MSCA_BASE(dev)		(MSCA_BLOCK(dev) << 12)

#define MSCA_CH_ENABLE		0x008
#define MSCA_START		0x00c
#define MSCA_UPDATE		0x010	/* 0 while registers are written, then 1 */
#define MSCA_MASK_ENABLE	0x014
#define MSCA_OSD_ENABLE		0x018
#define MSCA_SCALE_DOWN		0x028	/* a bit per channel for the width, one for the height */
#define MSCA_FORMAT		0x02c	/* mirror, flip, large widths */
#define MSCA_OSD_FORMAT		0x060
#define MSCA_OSD_ORDER		0x064
#define MSCA_FCROP_POS		0x080	/* the part of the picture that any channel needs */
#define MSCA_FCROP_SIZE		0x084
#define MSCA_CH_FCROP_POS(ch)	(0x0a0 + (ch) * 8)	/* a channel's part of that */
#define MSCA_CH_FCROP_SIZE(ch)	(0x0a4 + (ch) * 8)

/* per channel */
#define MSCA_CH(ch)		(0x100 + (ch) * 0x100)
#define MSCA_CH_OUT_SIZE	0x00
#define MSCA_CH_STEP		0x04
#define MSCA_CH_CROP_POS	0x28
#define MSCA_CH_CROP_SIZE	0x2c
#define MSCA_CH_MASK(i)		(0x38 + (i) * 0xc)
#define MSCA_CH_OUT		0x68
#define MSCA_CH_Y_ADDR		0x6c
#define MSCA_CH_Y_ADDR_DONE	0x74
#define MSCA_CH_Y_STATE		0x7c
#define MSCA_CH_Y_STRIDE	0x80
#define MSCA_CH_UV_ADDR		0x84
#define MSCA_CH_UV_ADDR_DONE	0x8c
#define MSCA_CH_UV_STRIDE	0x98
#define MSCA_CH_FILTER_W	0xc0	/* two registers */
#define MSCA_CH_FILTER_H	0xc8

#define MSCA_LINE(ch, i)	(0x400 + (ch) * 0x100 + (i) * 0x10)
#define MSCA_OSD(ch, i)		(0x600 + (ch) * 0x80 + (i) * 0x10)

/*
 * Registers of the overlays are written between two pictures by a DMA from a memory
 * with pairs of a value and its address.
 */
#define MSCA_SHD_CTRL		0x50320
#define MSCA_SHD_DATA		0x50324
#define MSCA_SHD_DMA		0x50420
#define MSCA_SHD_DMA_BUSY	0x100

#define MSCA_STRIDE_MAX		3840

#define MSCA_OSD_CH_NUM		2	/* the last channel has no OSD */

/* both devices' pictures in one output, tisp_mscaler.joint_mode */
#define MSCA_JOINT_NONE		0
#define MSCA_JOINT_WIDE_MAX	2	/* 1 and 2: side by side */
#define MSCA_JOINT_HIGH_MAX	4	/* 3 and 4: one above the other */


int Tzn_Msca_CpuWrite(int block, int reg, u32 value)
{
	return system_reg_write((block << 12) + reg, value);
}

u32 Tzn_Msca_CpuRead(int block, int reg)
{
	return system_reg_read((block << 12) + reg);
}

int Tzn_Msca_Shd_CpuWrite(int block, int reg, u32 value)
{
	system_reg_write(MSCA_SHD_DATA, value);

	return system_reg_write(MSCA_SHD_DATA, (block << 12) + reg);
}

/* all channels give the whole picture */
int Tzn_Msca_init_cfg(int dev, u16 width, u16 height, struct tisp_mscaler *m)
{
	struct tisp_msca_channel *c;

	BUILD_BUG_ON(offsetof(struct tisp_mscaler, slock) != 0x728);

	memset(m, 0, sizeof(*m));
	m->width = width;
	m->height = height;
	for (c = m->ch; c < m->ch + TISP_CHANNEL_NUM; c++) {
		c->fcrop_width = width;
		c->fcrop_height = height;
		c->width = width;
		c->height = height;
		c->crop_width = width;
		c->crop_height = height;
	}
	private_spin_lock_init(&m->slock);

	Tzn_Msca_CpuWrite(MSCA_BLOCK(dev), MSCA_FCROP_POS, 0);
	Tzn_Msca_CpuWrite(MSCA_BLOCK(dev), MSCA_FCROP_SIZE, width << 16 | height);
	Tzn_Msca_CpuWrite(MSCA_BLOCK(dev), MSCA_START, 1);

	return 0;
}

/* ---- channels ---- */

static void msca_check_fcrop(struct tisp_mscaler *m)
{
	struct tisp_msca_channel *c;
	int ch;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		c = &m->ch[ch];
		if (c->fcrop_x + c->fcrop_width > m->width) {
			isp_printf(ISP_ERROR_LEVEL, "[Tzn Msca Err] : set channle[%d] fcrop out range fcrop_x %d fcrop_w %d but img_width %d\n",
				   ch, c->fcrop_x, c->fcrop_width, m->width);
			c->fcrop_width = m->width - c->fcrop_x;
		}
		if (c->fcrop_y + c->fcrop_height > m->height) {
			isp_printf(ISP_ERROR_LEVEL, "[Tzn Msca Err] : set channle[%d] fcrop out range fcrop_y %d fcrop_h %d but img_height %d\n",
				   ch, c->fcrop_y, c->fcrop_height, m->height);
			c->fcrop_height = m->height - c->fcrop_y;
		}
	}
}

/* the smallest part of the picture that has all enabled channels' parts; the whole if none is */
static void msca_write_fcrop(int block, const struct tisp_mscaler *m)
{
	u16 left = 0xffff, top = 0xffff, right = 0, bottom = 0;
	const struct tisp_msca_channel *c = m->ch;
	u32 size;
	int ch;

	if (!c[0].enable && !c[1].enable && !c[2].enable) {
		left = 0;
		top = 0;
		size = m->width << 16 | m->height;
	} else {
		for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
			if (!c[ch].enable)
				continue;
			left = min(left, c[ch].fcrop_x);
			top = min(top, c[ch].fcrop_y);
			/* channel 0 is compared by channel 1's size */
			if (c[ch].fcrop_x + c[ch ? ch : 1].fcrop_width > right)
				right = c[ch].fcrop_x + c[ch].fcrop_width;
			if (c[ch].fcrop_y + c[ch ? ch : 1].fcrop_height > bottom)
				bottom = c[ch].fcrop_y + c[ch].fcrop_height;
		}
		size = (u16)(right - left) << 16 | (u16)(bottom - top);
	}
	Tzn_Msca_CpuWrite(block, MSCA_FCROP_POS, left << 16 | top);
	Tzn_Msca_CpuWrite(block, MSCA_FCROP_SIZE, size);

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		if (c[ch].enable == 1) {
			Tzn_Msca_CpuWrite(block, MSCA_CH_FCROP_POS(ch),
					  (c[ch].fcrop_x - left) << 16 | (c[ch].fcrop_y - top));
			Tzn_Msca_CpuWrite(block, MSCA_CH_FCROP_SIZE(ch),
					  c[ch].fcrop_width << 16 | c[ch].fcrop_height);
		} else {
			Tzn_Msca_CpuWrite(block, MSCA_CH_FCROP_POS(ch), 0);
			Tzn_Msca_CpuWrite(block, MSCA_CH_FCROP_SIZE(ch), size);
		}
	}
}

/* the mean of the neighbours if the channel is smaller than its source, else the pixel itself */
static bool msca_write_filter(int block, int reg, u16 out, u16 in)
{
	bool down = out < in;

	Tzn_Msca_CpuWrite(block, reg, down ? 0x40080 : 0x200);
	Tzn_Msca_CpuWrite(block, reg + 4, down ? 0x40080 : 0);

	return down;
}

/* source / output with 9 fraction bits, a bit less where the hardware can't have the value */
static u16 msca_step(u16 in, u16 out)
{
	u16 step = (in << 9) / out;

	return (step & 0xff) || step == 0x200 ? step : step - 1;
}

static u32 msca_stride(int dev, int ch, const struct tisp_mscaler *m)
{
	u32 stride = ALIGN(m->ch[ch].crop_width, 8), second;

	if (dev >= 2 || ch != 0 || m->joint_mode == MSCA_JOINT_NONE)
		return stride;

	/* both pipes write into one picture */
	stride = ALIGN(mscaler_s0.ch[0].crop_width, 8);
	second = ALIGN(mscaler_s1.ch[0].crop_width, 8);
	if (m->joint_mode <= MSCA_JOINT_WIDE_MAX)
		stride += second;
	else if (m->joint_mode <= MSCA_JOINT_HIGH_MAX)
		stride = max(stride, second);
	if (stride > MSCA_STRIDE_MAX)
		isp_printf(ISP_ERROR_LEVEL, " [%s:%d] : Image width cannot exceed 3840!",
			   __func__, __LINE__);
	if (dev == 1) {
		Tzn_Msca_CpuWrite(MSCA_BLOCK(0), MSCA_CH(0) + MSCA_CH_Y_STRIDE, stride);
		Tzn_Msca_CpuWrite(MSCA_BLOCK(0), MSCA_CH(0) + MSCA_CH_UV_STRIDE, stride);
	}

	return stride;
}

static void msca_write_channel(int dev, int ch, struct tisp_mscaler *m)
{
	struct tisp_msca_channel *c = &m->ch[ch];
	int block = MSCA_BLOCK(dev), reg = MSCA_CH(ch);
	u32 stride;

	Tzn_Msca_CpuWrite(block, reg + MSCA_CH_OUT_SIZE, c->width << 16 | c->height);
	Tzn_Msca_CpuWrite(block, reg + MSCA_CH_STEP,
			  msca_step(c->fcrop_width, c->width) << 16 |
			  msca_step(c->fcrop_height, c->height));
	Tzn_Msca_CpuWrite(block, reg + MSCA_CH_OUT, c->uv_swap << 6 | c->format);

	stride = msca_stride(dev, ch, m);
	Tzn_Msca_CpuWrite(block, reg + MSCA_CH_Y_STRIDE, stride);
	Tzn_Msca_CpuWrite(block, reg + MSCA_CH_UV_STRIDE, stride);

	if (c->crop_x + c->crop_width > c->width) {
		isp_printf(ISP_ERROR_LEVEL, "[Tzn Msca Err] : [channel %d] set crop out range crop_x %d crop_w %d but rsz_size_w %d\n",
			   ch, c->crop_x, c->crop_width, c->width);
		c->crop_width = c->width - c->crop_x;
	}
	if (c->crop_y + c->crop_height > c->height) {
		isp_printf(ISP_ERROR_LEVEL, "[Tzn Msca Err] : [channel %d] set crop out range crop_y %d crop_h %d but rsz_size_h %d\n",
			   ch, c->crop_y, c->crop_height, c->height);
		/* crop_x, not crop_y */
		c->crop_height = c->height - c->crop_x;
	}
	Tzn_Msca_CpuWrite(block, reg + MSCA_CH_CROP_POS, c->crop_x << 16 | c->crop_y);
	Tzn_Msca_CpuWrite(block, reg + MSCA_CH_CROP_SIZE, c->crop_width << 16 | c->crop_height);
}

/* writes all channels' settings; sizes that don't fit are corrected in *m */
int Tzn_Msca_cfg_load(u8 dev, struct tisp_mscaler *m)
{
	struct tisp_msca_channel *c = m->ch;
	int block = MSCA_BLOCK(dev);
	u32 down = 0;
	int ch;

	Tzn_Msca_CpuWrite(block, MSCA_UPDATE, 0);

	msca_check_fcrop(m);
	msca_write_fcrop(block, m);

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		if (msca_write_filter(block, MSCA_CH(ch) + MSCA_CH_FILTER_W,
				      c[ch].width, c[ch].fcrop_width))
			down |= 1 << ch;
		if (msca_write_filter(block, MSCA_CH(ch) + MSCA_CH_FILTER_H,
				      c[ch].height, c[ch].fcrop_height))
			down |= 1 << (ch + 3);
	}
	Tzn_Msca_CpuWrite(block, MSCA_SCALE_DOWN, down);

	Tzn_Msca_CpuWrite(block, MSCA_FORMAT, 0x7000 |
			  c[0].mirror | c[1].mirror << 1 | c[2].mirror << 2 |
			  c[0].flip << 4 | c[1].flip << 5 | c[2].flip << 6 |
			  (c[0].width > 3840) << 8 | (c[1].width > 1280) << 9 |
			  (c[2].width > 640) << 10);
	Tzn_Msca_CpuWrite(block, MSCA_OSD_ORDER,
			  c[0].osd_order | c[1].osd_order << 4 | c[2].osd_order << 8);

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++)
		msca_write_channel(dev, ch, m);

	Tzn_Msca_CpuWrite(block, MSCA_UPDATE, 1);
	Tzn_Msca_CpuWrite(block, MSCA_CH_ENABLE,
			  c[0].enable | c[1].enable << 1 | c[2].enable << 2);

	return 0;
}

/* ---- overlays ---- */

int Tzn_Msca_Shd_Sta(void)
{
	return system_reg_read(MSCA_SHD_DMA) & MSCA_SHD_DMA_BUSY;
}

/*
 * Takes the lock and opens the memory for a new list.  Returns false, without the
 * lock, if the DMA is still busy with the last one.
 */
static bool msca_shd_begin(struct tisp_mscaler *m, unsigned long *flags)
{
	__private_spin_lock_irqsave(&m->slock, flags);
	if (Tzn_Msca_Shd_Sta()) {
		private_spin_unlock_irqrestore(&m->slock, *flags);
		isp_printf(ISP_WARNING_LEVEL,
			   "[Tzn Msca Err] : SHD dma is busy, write reg value is err\n");
		return false;
	}
	system_reg_write(MSCA_SHD_CTRL, 0x101);

	return true;
}

/* starts the DMA for "count" pairs; "len" is the length that the memory is told */
static void msca_shd_end(struct tisp_mscaler *m, unsigned long flags, u32 count, u32 len)
{
	system_reg_write(MSCA_SHD_CTRL, len << 16 | 0x102);
	system_reg_write(MSCA_SHD_DMA, (count - 1) << 24 | 1);
	private_spin_unlock_irqrestore(&m->slock, flags);
}

void Tzn_Msca_Shd_mask(u8 dev, struct tisp_mscaler *m)
{
	int block = MSCA_BLOCK(dev), reg, ch, i;
	const struct tisp_msca_mask *mask;
	unsigned long flags = 0;
	u32 enable = 0, any;

	if (!msca_shd_begin(m, &flags))
		return;

	for (ch = 0; ch < TISP_CHANNEL_NUM; ch++) {
		any = 0;
		for (i = 0; i < MSCA_MASK_NUM; i++) {
			mask = &m->ch[ch].mask[i];
			reg = MSCA_CH(ch) + MSCA_CH_MASK(i);
			Tzn_Msca_Shd_CpuWrite(block, reg, mask->left << 16 | mask->top);
			Tzn_Msca_Shd_CpuWrite(block, reg + 8, mask->colour);
			Tzn_Msca_Shd_CpuWrite(block, reg + 4, mask->enable ?
					      mask->width << 16 | mask->height : 0);
			any |= mask->enable;
		}
		enable |= any << ch;
	}
	Tzn_Msca_Shd_CpuWrite(block, MSCA_MASK_ENABLE, enable);

	msca_shd_end(m, flags, TISP_CHANNEL_NUM * MSCA_MASK_NUM * 3 + 1,
		     TISP_CHANNEL_NUM * MSCA_MASK_NUM * 3 + 1);
}

void Tzn_Msca_Shd_osd(u8 dev, struct tisp_mscaler *m)
{
	const struct tisp_msca_channel *c = m->ch;
	int block = MSCA_BLOCK(dev), reg, ch, i;
	const struct tisp_msca_osd *osd;
	unsigned long flags = 0;
	u32 enable = 0;

	if (!msca_shd_begin(m, &flags))
		return;

	for (ch = 0; ch < MSCA_OSD_CH_NUM; ch++) {
		for (i = 0; i < MSCA_OSD_NUM; i++) {
			osd = &c[ch].osd[i];
			if (osd->addr & 7)
				isp_printf(ISP_WARNING_LEVEL, "[%s][%d]  fidx = %d ##################pData:%#x is not 8 align####################\n",
					   __func__, __LINE__, i, osd->addr);
			if (osd->addr < 0x100000 && osd->enable == 1)
				isp_printf(ISP_WARNING_LEVEL, "[%s][%d]@@@@@@@@@@@@@@@@@@pData:%#x addr is < 1M chidx = %d fidx = %d@@@@@@@@@@@@@@@@@@@@@@@@@@\n",
					   __func__, __LINE__, osd->addr, ch, i);
			reg = MSCA_OSD(ch, i);
			Tzn_Msca_Shd_CpuWrite(block, reg, osd->left << 16 | osd->top);
			Tzn_Msca_Shd_CpuWrite(block, reg + 0x4, osd->width << 16 | osd->height);
			Tzn_Msca_Shd_CpuWrite(block, reg + 0x8, osd->addr);
			Tzn_Msca_Shd_CpuWrite(block, reg + 0xc, osd->stride);
			enable |= osd->enable << (ch * MSCA_OSD_NUM + i);
		}
	}
	Tzn_Msca_Shd_CpuWrite(block, MSCA_OSD_FORMAT, 0x70 |
			      c[0].osd_type | c[1].osd_type << 1 |
			      c[0].osd_pixel_alpha_disable << 8 |
			      c[1].osd_pixel_alpha_disable << 9);
	Tzn_Msca_Shd_CpuWrite(block, MSCA_OSD_ENABLE, enable);

	msca_shd_end(m, flags, MSCA_OSD_CH_NUM * MSCA_OSD_NUM * 4 + 2, 0);
}

/*
 * A line from (x0, y0) to (x1, y1): horizontal and vertical ones are frames of no
 * width or height; the others are given by the box around, the direction and the
 * slope, below 1.  Returns false if there is no such line.
 */
static bool msca_line_regs(const struct tisp_msca_draw *l, int ch, int i,
			   u32 *pos, u32 *size, u32 *ctrl)
{
	enum { DOWN = 0, UP = 1, STEEP_DOWN = 2, STEEP_UP = 3 };
	bool swapped = l->x1 < l->x0;
	u16 x = swapped ? l->x1 : l->x0;
	u16 y = swapped ? l->y1 : l->y0;
	s16 dx = swapped ? l->x0 - l->x1 : l->x1 - l->x0;
	s16 dy = swapped ? l->y0 - l->y1 : l->y1 - l->y0;
	u32 dir = DOWN;
	u16 slope = 0;

	*pos = x << 16 | y;
	*ctrl = l->alpha << 8 | l->enable;

	if (!dx || !dy) {
		dy = abs(dy);
		*size = (dx ? : l->width) << 16 | (dy ? : l->width);
		return true;
	}

	if (l->enable) {
		/* only the first ones can be inclined */
		if (i >= 8) {
			isp_printf(ISP_WARNING_LEVEL,
				   "[Tzn Msca Warn] : channel %d line %d not use line\n", ch, i);
			return false;
		}
		if (dy < 0) {
			dy = -dy;
			dir = UP;
		}
		if (dx < dy) {
			dir |= STEEP_DOWN;
			slope = (dx << 8) / dy;
		} else {
			slope = (dy << 8) / dx;
		}
	}
	*size = dx << 16 | dy;
	*ctrl |= 0x20 | (dir << 9 | slope) << 16;

	return true;
}

void Tzn_Msca_Shd_line_chx(u8 dev, struct tisp_mscaler *m, int ch)
{
	int block = MSCA_BLOCK(dev), reg, i;
	const struct tisp_msca_draw *l;
	unsigned long flags = 0;
	u32 pos, size, ctrl;

	if (!msca_shd_begin(m, &flags))
		return;

	for (i = 0; i < MSCA_DRAW_NUM; i++) {
		l = &m->ch[ch].draw[i];
		switch (l->type) {
		case TISP_DRAW_FRAME:
		case TISP_DRAW_CORNERS:
			pos = l->x0 << 16 | l->y0;
			size = l->x1 << 16 | l->y1;
			ctrl = l->alpha << 8 | l->enable;
			if (l->type == TISP_DRAW_CORNERS)
				ctrl |= l->corner << 16 | 0x10;
			break;
		case TISP_DRAW_LINE:
			if (!msca_line_regs(l, ch, i, &pos, &size, &ctrl))
				continue;
			break;
		default:
			isp_printf(ISP_WARNING_LEVEL,
				   "[Tzn Msca Warn] : This type is not supported!\n");
			continue;
		}
		reg = MSCA_LINE(ch, i);
		Tzn_Msca_Shd_CpuWrite(block, reg, pos);
		Tzn_Msca_Shd_CpuWrite(block, reg + 0x4, size);
		Tzn_Msca_Shd_CpuWrite(block, reg + 0x8,
				      l->width << 24 | (l->colour & 0xffffff));
		Tzn_Msca_Shd_CpuWrite(block, reg + 0xc, ctrl);
	}

	/* the full count, even if some were left out */
	msca_shd_end(m, flags, MSCA_DRAW_NUM * 4, MSCA_DRAW_NUM * 4);
}

/* ---- buffers ---- */

int Tzn_Msca_addr_fifo_write(u8 dev, u8 ch, u32 y, u32 uv)
{
	Tzn_Msca_CpuWrite(MSCA_BLOCK(dev), MSCA_CH(ch) + MSCA_CH_Y_ADDR, y);
	Tzn_Msca_CpuWrite(MSCA_BLOCK(dev), MSCA_CH(ch) + MSCA_CH_UV_ADDR, uv);

	return 0;
}

/* the buffer that was finished last */
void Tzn_Msca_addr_fifo_read(u8 dev, u8 ch, u32 *y, u32 *uv)
{
	*y = Tzn_Msca_CpuRead(MSCA_BLOCK(dev), MSCA_CH(ch) + MSCA_CH_Y_ADDR_DONE) & ~7;
	*uv = Tzn_Msca_CpuRead(MSCA_BLOCK(dev), MSCA_CH(ch) + MSCA_CH_UV_ADDR_DONE) & ~7;
}

int Tzn_Msca_addr_fifo_have_read(u8 dev, u8 ch)
{
	u32 state = Tzn_Msca_CpuRead(MSCA_BLOCK(dev), MSCA_CH(ch) + MSCA_CH_Y_STATE);

	return (state & 0xf00) != 0;
}
