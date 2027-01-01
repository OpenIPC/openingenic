#ifndef __JZ_FB_V14_H__
#define __JZ_FB_V14_H__

#include <linux/fb.h>
#include <linux/io.h>
#include <linux/mutex.h>
#include <linux/completion.h>

#define NUM_FRAME_BUFFERS 3
#define PIXEL_ALIGN 4
#define MAX_DESC_NUM 3

/* Frame descriptor, read by the controller's DMA */
struct jzfb_framedesc {
	unsigned int NextDesAddr;
	unsigned int BufferAddr_RGB_Y;
	unsigned int Stride_RGB_Y;
	unsigned int ChainCfg;
	unsigned int InterruptCtrl;
	unsigned int BufferAddr_UV;
	unsigned int Stride_UV;
};

/* Argument of JZFB_SET_FRAME_CONFIG */
struct jzfb_frm_desc {
	unsigned int stride_rgb_y;
	unsigned int chain_cfg;
	unsigned int int_frm_end;
	unsigned int stride_uv;
	unsigned int select_nv12;
};

enum jzfb_format_order {
	FORMAT_X8R8G8B8 = 1,
	FORMAT_X8B8G8R8,
};

#define SLCD_PROC_BUF	128

struct jzfb {
	int is_lcd_en;		/* 0, disable  1, enable */
	int is_frm_end;		/* 1, frame end */
	int irq;		/* lcdc interrupt num */
	char irq_name[16];

	struct fb_info *fb;
	struct device *dev;
	struct jzfb_platform_data *pdata;
	void __iomem *base;
	struct resource *mem;

	size_t vidmem_size;
	void *vidmem[NUM_FRAME_BUFFERS];
	dma_addr_t vidmem_rgb_y_phys[NUM_FRAME_BUFFERS];
	dma_addr_t vidmem_uv_phys[NUM_FRAME_BUFFERS];

	int current_buffer;
	/* dma descriptor base address */
	struct jzfb_framedesc *framedesc[MAX_DESC_NUM];
	dma_addr_t framedesc_phys[MAX_DESC_NUM];

	struct completion stopped;	/* quick stop has finished */
	unsigned int vsync_skip_map;	/* 10 bits width */
	int vsync_skip_ratio;

	struct mutex lock;		/* registers and state */
	struct mutex suspend_lock;

	enum jzfb_format_order fmt_order;	/* frame buffer pixel format order */

	struct clk *clk;
	struct clk *pclk;
	struct clk *ahb;

	int is_suspend;
	int show_fps;
	unsigned int pan_display_count;
	unsigned int pseudo_palette[16];

	struct proc_dir_entry *proc_dir;
	struct mutex proc_lock;
	char proc_buf[SLCD_PROC_BUF];	/* last text written to /proc/slcd/slcd */
};

static inline unsigned long reg_read(struct jzfb *jzfb, int offset)
{
	return readl(jzfb->base + offset);
}

static inline void reg_write(struct jzfb *jzfb, int offset, unsigned long val)
{
	writel(val, jzfb->base + offset);
}

/*
 * The numbers are those of the SDK. JZFB_SET_FRAME_CONFIG takes a struct jzfb_frm_desc, whatever size its number says. The
 * three that are marked are not there, the ioctl returns -ENOTTY.
 */
#define JZFB_SET_FRAME_CONFIG		_IOWR('F', 0x600, struct jzfb_framedesc **)

#define JZFB_GET_FRAME_CONFIG		_IOR('F', 0x610, struct jzfb_framedesc **)	/* not there */
#define JZFB_GET_MODE				_IOR('F', 0x611, struct fb_videomode)
#define JZFB_GET_FRM_END			_IOR('F', 0x613, struct jzfb_framedesc)	/* not there */

#define JZFB_ENABLE					_IOW('F', 0x620, int)
#define JZFB_DISABLE				_IOW('F', 0x621, int)
#define JZFB_SLCD_NEXT_FRM			_IOW('F', 0x623, int)	/* not there */

#endif /* __JZ_FB_V14_H__ */
