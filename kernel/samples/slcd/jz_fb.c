/*
 * kernel/drivers/video/jz_fb_v14/jz_fb.c
 *
 * Copyright (c) 2016 Ingenic Semiconductor Co., Ltd.
 *              http://www.ingenic.com/
 *
 * Core file for Ingenic Display Controller driver
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/clk.h>
#include <linux/console.h>
#include <linux/mutex.h>
#include <linux/fs.h>
#include <linux/ioctl.h>
#include <linux/mm.h>
#include <linux/fb.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/jiffies.h>
#include <linux/platform_device.h>
#include <linux/io.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/proc_fs.h>
#include "include/jzfb.h"
#include "jz_fb.h"
#include "regs.h"
#include <linux/version.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#define FBINFO_DEFAULT 0
#define JZFB_READ_WRITE .fb_read = jzfb_read, .fb_write = jzfb_write,

static inline void jzfb_vma_io(struct vm_area_struct *vma)
{
	vm_flags_set(vma, VM_IO);
}

static inline void jzfb_ref(struct fb_info *fb)
{
	refcount_inc(&fb->count);
}

static inline bool jzfb_unref(struct fb_info *fb)
{
	return refcount_dec_and_test(&fb->count);
}

static inline int jzfb_unregister(struct fb_info *fb)
{
	unregister_framebuffer(fb);
	return 0;
}

static inline int jzfb_lock_info(struct fb_info *fb)
{
	lock_fb_info(fb);
	return 1;
}
#define lock_fb_info jzfb_lock_info

/* the kernel did these two by itself before */
static ssize_t jzfb_read(struct fb_info *fb, char __user *buf, size_t count, loff_t *pos)
{
	return simple_read_from_buffer(buf, count, pos, (void __force *)fb->screen_base, fb->fix.smem_len);
}

static ssize_t jzfb_write(struct fb_info *fb, const char __user *buf, size_t count, loff_t *pos)
{
	if (count && *pos >= fb->fix.smem_len)
		return -ENOSPC;
	return simple_write_to_buffer((void __force *)fb->screen_base, fb->fix.smem_len, pos, buf, count);
}
#else
#define JZFB_READ_WRITE

static inline void jzfb_vma_io(struct vm_area_struct *vma)
{
	vma->vm_flags |= VM_IO;
}

static inline void jzfb_ref(struct fb_info *fb)
{
	atomic_inc(&fb->count);
}

static inline bool jzfb_unref(struct fb_info *fb)
{
	return atomic_dec_and_test(&fb->count);
}

static inline int jzfb_unregister(struct fb_info *fb)
{
	return unregister_framebuffer(fb);
}
#endif

/* #define CONFIG_SLCDC_USE_TE */

/* The default of the kernel's Kconfig */
#ifndef CONFIG_FB_VSYNC_SKIP
#define CONFIG_FB_VSYNC_SKIP 9
#endif

/* A frame takes about 17 ms */
#define FRAME_TIMEOUT	msecs_to_jiffies(200)

static const struct fb_fix_screeninfo jzfb_fix = {
	.id = "jzfb",
	.type = FB_TYPE_PACKED_PIXELS,
	.visual = FB_VISUAL_TRUECOLOR,
	.xpanstep = 0,
	.ypanstep = 1,
	.ywrapstep = 0,
	.accel = FB_ACCEL_NONE,
};

static void
jzfb_videomode_to_var(struct fb_var_screeninfo *var,
		      const struct fb_videomode *mode, int lcd_type)
{
	var->xres = mode->xres;
	var->yres = mode->yres;
	var->xres_virtual = mode->xres;
	var->yres_virtual = mode->yres * NUM_FRAME_BUFFERS;
	var->xoffset = 0;
	var->yoffset = 0;
	var->left_margin = mode->left_margin;
	var->right_margin = mode->right_margin;
	var->upper_margin = mode->upper_margin;
	var->lower_margin = mode->lower_margin;
	var->hsync_len = mode->hsync_len;
	var->vsync_len = mode->vsync_len;
	var->sync = mode->sync;
	var->vmode = mode->vmode & FB_VMODE_MASK;
	if (lcd_type == LCD_TYPE_SLCD) {
		uint64_t pixclk =
			KHZ2PICOS((var->xres + var->left_margin +
				   var->hsync_len) * (var->yres +
						      var->upper_margin +
						      var->lower_margin +
						      var->vsync_len) * 60 / 1000);
		var->pixclock =
			(mode->pixclock < pixclk) ? pixclk : mode->pixclock;
	} else {
		var->pixclock = mode->pixclock;
	}
}

static int jzfb_get_controller_bpp(struct jzfb *jzfb)
{
	switch (jzfb->pdata->bpp) {
	case 18:
	case 24:
		return 32;
	case 15:
		return 16;
	default:
		return jzfb->pdata->bpp;
	}
}

static struct fb_videomode *jzfb_get_mode(struct fb_var_screeninfo *var,
					  struct fb_info *info)
{
	size_t i;
	struct jzfb *jzfb = info->par;
	struct fb_videomode *mode = jzfb->pdata->modes;

	for (i = 0; i < jzfb->pdata->num_modes; ++i, ++mode) {
		if (mode->flag & FB_MODE_IS_VGA) {
			if (mode->xres == var->xres &&
			    mode->yres == var->yres
			    && mode->pixclock == var->pixclock)
				return mode;
		} else {
			if (mode->xres == var->xres && mode->yres == var->yres
			    && mode->vmode == var->vmode
			    && mode->right_margin == var->right_margin) {
				if (jzfb->pdata->lcd_type == LCD_TYPE_SLCD ||
				    mode->pixclock == var->pixclock)
					return mode;
			}
		}
	}

	return NULL;
}

static void jzfb_prepare_dma_desc(struct fb_info *info)
{
	int i;
	struct jzfb *jzfb = info->par;
	struct fb_videomode *mode = info->mode;

	for (i = 0; i < MAX_DESC_NUM; i++) {
#ifdef CONFIG_SLCDC_USE_TE
		if (i >= (MAX_DESC_NUM - 1))
			jzfb->framedesc[i]->NextDesAddr = jzfb->framedesc_phys[0];
		else
			jzfb->framedesc[i]->NextDesAddr = jzfb->framedesc_phys[i + 1];
#else	/* CONFIG_SLCDC_USE_TE */
		jzfb->framedesc[i]->NextDesAddr = jzfb->framedesc_phys[i];
#endif	/* CONFIG_SLCDC_USE_TE */
		jzfb->framedesc[i]->BufferAddr_RGB_Y = jzfb->vidmem_rgb_y_phys[i];
		jzfb->framedesc[i]->Stride_RGB_Y = mode->xres;
		jzfb->framedesc[i]->ChainCfg = 0x1;
		jzfb->framedesc[i]->InterruptCtrl = reg_read(jzfb, LCDC_TINY_INTC);
		jzfb->framedesc[i]->BufferAddr_UV = jzfb->vidmem_uv_phys[i];
		jzfb->framedesc[i]->Stride_UV = mode->xres;
	}
	reg_write(jzfb, LCDC_TINY_CHAIN_ADDR, jzfb->framedesc_phys[0]);
}

static int jzfb_check_var(struct fb_var_screeninfo *var, struct fb_info *info)
{
	struct jzfb *jzfb = info->par;
	struct fb_videomode *mode;

	/*
	 * Some window managers ask for modes the panel doesn't have and give
	 * up when this fails.  They get the panel's own mode instead.
	 */
	mode = jzfb_get_mode(var, info);
	if (!mode)
		mode = jzfb->pdata->modes;
	if (var->bits_per_pixel != jzfb->pdata->bpp)
		var->bits_per_pixel = jzfb_get_controller_bpp(jzfb);

	jzfb_videomode_to_var(var, mode, jzfb->pdata->lcd_type);

	switch (jzfb->pdata->bpp) {
	case 16:
		var->red.offset = 11;
		var->red.length = 5;
		var->green.offset = 5;
		var->green.length = 6;
		var->blue.offset = 0;
		var->blue.length = 5;
		break;
	case 17 ... 32:
		if (jzfb->fmt_order == FORMAT_X8B8G8R8) {
			var->red.offset = 0;
			var->green.offset = 8;
			var->blue.offset = 16;
		} else {
			/* default: FORMAT_X8R8G8B8 */
			var->red.offset = 16;
			var->green.offset = 8;
			var->blue.offset = 0;
		}

		var->transp.offset = 24;
		var->transp.length = 8;
		var->red.length = 8;
		var->green.length = 8;
		var->blue.length = 8;
		var->bits_per_pixel = 32;
		break;
	default:
		dev_err(jzfb->dev, "Not support for %d bpp\n",
			jzfb->pdata->bpp);
		break;
	}

	return 0;
}

static int wait_busy(struct jzfb *jzfb)
{
	int count = 10000;

	while (reg_read(jzfb, LCDC_SLCD_ST) & SLCD_ST_BUSY) {
		if (!count--) {
			dev_err(jzfb->dev, "SLCDC stays busy\n");
			return -ETIMEDOUT;
		}
		udelay(10);
	}

	return 0;
}

static int slcd_send_mcu_command_data(struct jzfb *jzfb, unsigned long data, unsigned int flag)
{
	int ret = wait_busy(jzfb);

	if (!ret)
		reg_write(jzfb, LCDC_SLCD_CMD, flag | data);
	return ret;
}

/* Tell the panel that pixels follow: command 0x2c, "write memory" */
static int slcd_send_write_memory(struct jzfb *jzfb)
{
	int ret = slcd_send_mcu_command_data(jzfb, 0x2c, FLAG_CMD);

	return ret ? ret : wait_busy(jzfb);
}

/* Send the panel its init table.  Called with the lock held. */
static int jzfb_slcd_mcu_init(struct jzfb *jzfb)
{
	struct jzfb_smart_config *smart = &jzfb->pdata->smart_config;
	size_t i;
	int ret;

	if (!smart->length_data_table || !smart->data_table)
		return 0;

	/*
	 *set cmd_width and data_width
	 * */
	reg_write(jzfb, LCDC_SLCD_PANEL_CFG,
		  reg_read(jzfb, LCDC_SLCD_PANEL_CFG) & ~(SLCD_FMT_EN));

	for (i = 0; i < smart->length_data_table; i++) {
		uint32_t value = smart->data_table[i].value;

		ret = 0;
		switch (smart->data_table[i].type) {
		case SMART_CONFIG_DATA:
			ret = slcd_send_mcu_command_data(jzfb, value, FLAG_PAR);
			break;
		case SMART_CONFIG_CMD:
			ret = slcd_send_mcu_command_data(jzfb, value, FLAG_CMD);
			break;
		case SMART_CONFIG_UDELAY:
			if (value >= 1000)
				usleep_range(value, value + 1000);
			else
				udelay(value);
			break;
		default:
			dev_err(jzfb->dev, "Unknow SLCD data type\n");
			break;
		}
		if (ret)
			return ret;
	}

	return wait_busy(jzfb);
}

/* Called with the lock held */
static void __jzfb_enable(struct jzfb *jzfb)
{
	if (!jzfb->is_lcd_en) {
		reg_write(jzfb, LCDC_TINY_CTRL, CHAIN_START);
		if (jzfb->pdata->lcd_type != LCD_TYPE_SLCD)
			reg_write(jzfb, LCDC_TINY_CTRL, TFT_START);
	}
	if (jzfb->pdata->lcd_type == LCD_TYPE_SLCD) {
		/* when CHAINcfg is sigle mode, CHAIN_START must be setted */
		reg_write(jzfb, LCDC_TINY_CTRL, CHAIN_START);

		reg_write(jzfb, LCDC_TINY_CTRL, SLCD_START);
	}

	if (!jzfb->is_lcd_en) {
		jzfb->is_lcd_en = 1;
		jzfb->is_frm_end = 0;
	}
}

static void jzfb_enable(struct fb_info *info)
{
	struct jzfb *jzfb = info->par;

	mutex_lock(&jzfb->lock);
	__jzfb_enable(jzfb);
	mutex_unlock(&jzfb->lock);
}

static int jzfb_disable(struct fb_info *info)
{
	struct jzfb *jzfb = info->par;
	unsigned long timeout;
	int wait = 0;
	int ret = 0;

	mutex_lock(&jzfb->lock);
	if (!jzfb->is_lcd_en)
		goto out;

	/* forget stops nobody has waited for */
	INIT_COMPLETION(jzfb->stopped);

	if (!(reg_read(jzfb, LCDC_TINY_INTC) & FRM_END)) {
		timeout = jiffies + FRAME_TIMEOUT;
		while (!(reg_read(jzfb, LCDC_TINY_ST) & FRM_END)) {
			if (time_after(jiffies, timeout)) {
				dev_err(jzfb->dev, "no frame end\n");
				break;
			}
			usleep_range(100, 200);
		}
		reg_write(jzfb, LCDC_TINY_CTRL, QCK_STOP);
		reg_write(jzfb, LCDC_TINY_CSR, FRM_END);
		wait = 1;
	} else if ((reg_read(jzfb, LCDC_DISP_COMMON) & DISP_COM_SLCD)
		   && !(reg_read(jzfb, LCDC_SLCD_PANEL_CFG) & SLCD_CONTINUA_MODE)
		   && jzfb->is_frm_end) {
		reg_write(jzfb, LCDC_TINY_CTRL, QCK_STOP);
		wait = 1;
	}

	if (wait && !wait_for_completion_timeout(&jzfb->stopped, FRAME_TIMEOUT)) {
		dev_err(jzfb->dev, "the controller doesn't stop\n");
		ret = -ETIMEDOUT;
	}

	jzfb->is_lcd_en = 0;
out:
	mutex_unlock(&jzfb->lock);
	return ret;
}

/* Global configuration: format of the frame in memory */
static uint32_t jzfb_glb_cfg(struct jzfb *jzfb, int nv12)
{
	uint32_t cfg;

	if (nv12)
		return LCD_GLB_FORMAT_NV12 | DMA_SEL_NV12;

	cfg = LCD_GLB_COLOR_RGB | DMA_SEL_RGB;
	switch (jzfb->pdata->bpp) {
	case 15:
		cfg |= LCD_GLB_FORMAT_555;
		break;
	case 16:
		cfg |= LCD_GLB_FORMAT_565;
		break;
	case 24:
		cfg |= LCD_GLB_FORMAT_888;
		break;
	default:
		dev_err(jzfb->dev, "please check out your bpp config\n");
		break;
	}
	/*cfg |= CLKGATE_CLS;*/
	/* cfg |= BURST_LEN; */

	return cfg;
}

/* Called with the lock held */
static int jzfb_tft_set_par(struct fb_info *info)
{
	struct jzfb *jzfb = info->par;
	struct jzfb_platform_data *pdata = jzfb->pdata;
	struct fb_videomode *mode = info->mode;
	uint32_t hds, vds;
	uint32_t hde, vde;
	uint32_t hps, vps;
	uint32_t hpe, vpe;
	uint32_t tft_cfg = 0;

	hps = mode->hsync_len;
	hpe = mode->hsync_len + mode->left_margin + mode->xres + mode->right_margin;
	vps = mode->vsync_len;
	vpe = mode->vsync_len + mode->upper_margin + mode->yres + mode->lower_margin;

	hds = mode->hsync_len + mode->left_margin;
	hde = hds + mode->xres;
	vds = mode->vsync_len + mode->upper_margin;
	vde = vds + mode->yres;

	if (jzfb->fmt_order == FORMAT_X8B8G8R8)
		tft_cfg |= TFT_LCD_COLOR_EVEN_BGR | TFT_LCD_COLOR_ODD_BGR;
	else
		tft_cfg |= TFT_LCD_COLOR_EVEN_RGB | TFT_LCD_COLOR_ODD_RGB;

	if (pdata->lcd_type == LCD_TYPE_GENERIC_24_BIT)
		tft_cfg |= TFT_LCD_MODE_24_BIT;
	else if (pdata->lcd_type == LCD_TYPE_8BIT_SERIAL)
		tft_cfg |= TFT_LCD_MODE_8_BIT_RGB;
	else
		return -EINVAL;

	jzfb_prepare_dma_desc(info);

	reg_write(jzfb, LCDC_TFT_TIMING_HSYNC, (hps << 16) | hpe);
	reg_write(jzfb, LCDC_TFT_TIMING_VSYNC, (vps << 16) | vpe);
	reg_write(jzfb, LCDC_TFT_TIMING_HDE, (hds << 16) | hde);
	reg_write(jzfb, LCDC_TFT_TIMING_VDE, (vds << 16) | vde);
	reg_write(jzfb, LCDC_TFT_TRAN_CFG, tft_cfg);

	reg_write(jzfb, LCDC_TINY_GLB_CFG, jzfb_glb_cfg(jzfb, 0));

	return 0;
}

/* Called with the lock held */
static int jzfb_slcd_set_par(struct fb_info *info)
{
	struct jzfb *jzfb = info->par;
	struct jzfb_platform_data *pdata = jzfb->pdata;
	struct fb_videomode *mode = info->mode;
	uint32_t smart_cfg = 0;
	int ret;

	switch (pdata->smart_config.bus_width) {
	case 8:
		smart_cfg |= SMART_LCD_CWIDTH_8_BIT;
		smart_cfg |= SMART_LCD_DWIDTH_8_BIT;
		break;
	case 9:
		smart_cfg |= SMART_LCD_CWIDTH_9_BIT;
		smart_cfg |= SMART_LCD_DWIDTH_9_BIT;
		break;
	case 16:
		smart_cfg |= SMART_LCD_CWIDTH_16_BIT;
		smart_cfg |= SMART_LCD_DWIDTH_16_BIT;
		break;
	case 18:
		smart_cfg |= SMART_LCD_CWIDTH_18_BIT;
		smart_cfg |= SMART_LCD_DWIDTH_18_BIT;
		break;
	case 24:
		smart_cfg |= SMART_LCD_CWIDTH_24_BIT;
		smart_cfg |= SMART_LCD_DWIDTH_24_BIT;
		break;
	default:
		dev_err(jzfb->dev, "please check out your bus width config\n");
		break;
	}

	if (pdata->smart_config.clkply_active_rising)
		smart_cfg |= SLCD_CLK_PLY;
	if (pdata->smart_config.rsply_cmd_high)
		smart_cfg |= SLCD_DC_MD;
	if (pdata->smart_config.csply_active_high)
		smart_cfg |= (1 << 11);

	smart_cfg |= SLCD_CS_DP;
	smart_cfg |= SLCD_RDY_DP;
	/* debug WR active status  */
	smart_cfg |= SLCD_WR_DP;
	smart_cfg &= ~SLCD_SWITCH_WAIT_TE;
	smart_cfg |= SLCD_CONTINUA_MODE;

	switch (pdata->bpp) {
	case 16:
		smart_cfg |= SMART_LCD_FORMAT_565;
		break;
	case 18:
		smart_cfg |= SMART_LCD_FORMAT_666;
		break;
	case 24:
		smart_cfg |= SMART_LCD_FORMAT_888;
		break;
	default:
		dev_err(jzfb->dev, "please check out your bpp config\n");
		break;
	}
	if (pdata->smart_config.cfg_6800_md)
		smart_cfg |= SLCD_DBI_TYPE_6800;
	else
		smart_cfg |= SLCD_DBI_TYPE_8080;

	jzfb_prepare_dma_desc(info);

	reg_write(jzfb, LCDC_SLCD_PANEL_CFG, smart_cfg);
	reg_write(jzfb, LCDC_SLCD_FRM_SIZE, mode->yres << 16 | mode->xres);
	reg_write(jzfb, LCDC_SLCD_WR_DUTY, 0);
	reg_write(jzfb, LCDC_SLCD_TIMING, 0);
	reg_write(jzfb, LCDC_SLCD_SLOW_TIME, 0);

	reg_write(jzfb, LCDC_TINY_GLB_CFG, jzfb_glb_cfg(jzfb, 0));
	ret = jzfb_slcd_mcu_init(jzfb);
	if (ret)
		return ret;

#ifdef CONFIG_SLCDC_USE_TE
	smart_cfg &= ~SLCD_TE_ANTI_JIT;
	smart_cfg |= SLCD_TE_MD;
	smart_cfg |= SLCD_SWITCH_WAIT_TE;
	reg_write(jzfb, LCDC_SLCD_PANEL_CFG, smart_cfg);
#endif

	return 0;
}

static int jzfb_set_par(struct fb_info *info)
{
	struct jzfb *jzfb = info->par;
	struct fb_videomode *mode;
	int ret;

	mode = jzfb_get_mode(&info->var, info);
	if (mode == NULL) {
		dev_err(jzfb->dev, "%s get video mode failed\n", __func__);
		return -EINVAL;
	}

	mutex_lock(&jzfb->lock);
	info->mode = mode;

	reg_write(jzfb, LCDC_TINY_CSR, 0xe);	//mask of LCDC_TINY_CSR

	/* reg_write(jzfb, LCDC_TINY_INTC, FRM_END | DMA_END | GEN_STOPM | QCK_STOPM); */
	reg_write(jzfb, LCDC_TINY_INTC, DMA_END);
	reg_write(jzfb, LCDC_TINY_INTC, FRM_END);
	reg_write(jzfb, LCDC_TINY_INTC, QCK_STOPM);
	/* reg_write(jzfb, LCDC_TINY_INTC, GEN_STOPM | QCK_STOPM); */
	if (jzfb->pdata->lcd_type == LCD_TYPE_SLCD) {
		reg_write(jzfb, LCDC_DISP_COMMON, DISP_COM_SLCD);
		ret = jzfb_slcd_set_par(info);
	} else {
		reg_write(jzfb, LCDC_DISP_COMMON, DISP_COM_TFT);
		ret = jzfb_tft_set_par(info);
	}
	mutex_unlock(&jzfb->lock);

	return ret;
}

static int jzfb_blank(int blank_mode, struct fb_info *info)
{
	return 0;
}

static void jzfb_free_devmem(struct jzfb *jzfb)
{
	size_t off;
	int i;

	if (jzfb->vidmem[0]) {
		for (off = 0; off < jzfb->vidmem_size; off += PAGE_SIZE)
			ClearPageReserved(pfn_to_page(PFN_DOWN(jzfb->vidmem_rgb_y_phys[0] + off)));
		dma_free_coherent(jzfb->dev, jzfb->vidmem_size,
				  jzfb->vidmem[0], jzfb->vidmem_rgb_y_phys[0]);
		jzfb->vidmem[0] = NULL;
	}
	for (i = 0; i < MAX_DESC_NUM; i++) {
		if (!jzfb->framedesc[i])
			continue;
		dma_free_coherent(jzfb->dev, sizeof(struct jzfb_framedesc),
				  jzfb->framedesc[i], jzfb->framedesc_phys[i]);
		jzfb->framedesc[i] = NULL;
	}
}

static int jzfb_alloc_devmem(struct jzfb *jzfb)
{
	struct fb_videomode *mode = jzfb->pdata->modes;
	unsigned int framesize;
	size_t off;
	int i;

	for (i = 0; i < MAX_DESC_NUM; i++) {
		jzfb->framedesc[i] = dma_alloc_coherent(jzfb->dev,
							sizeof(struct jzfb_framedesc),
							&jzfb->framedesc_phys[i], GFP_KERNEL);
		if (!jzfb->framedesc[i])
			goto err;
	}

	framesize = ALIGN(mode->xres, PIXEL_ALIGN) * mode->yres;
	framesize *= jzfb_get_controller_bpp(jzfb) >> 3;
	jzfb->vidmem_size = PAGE_ALIGN(framesize * NUM_FRAME_BUFFERS);

	jzfb->vidmem[0] = dma_alloc_coherent(jzfb->dev, jzfb->vidmem_size,
					     &jzfb->vidmem_rgb_y_phys[0], GFP_KERNEL);
	if (!jzfb->vidmem[0])
		goto err;

	/* vidmem[0] is an uncached address, so the pages come from the physical one */
	for (off = 0; off < jzfb->vidmem_size; off += PAGE_SIZE)
		SetPageReserved(pfn_to_page(PFN_DOWN(jzfb->vidmem_rgb_y_phys[0] + off)));

	for (i = 1; i < NUM_FRAME_BUFFERS; i++) {
		jzfb->vidmem_rgb_y_phys[i] = jzfb->vidmem_rgb_y_phys[i - 1] + framesize;
		jzfb->vidmem[i] = jzfb->vidmem[i - 1] + framesize;
	}
	for (i = 0; i < NUM_FRAME_BUFFERS; i++)
		jzfb->vidmem_uv_phys[i] = jzfb->vidmem_rgb_y_phys[i] + mode->xres * mode->yres;

	return 0;

err:
	jzfb_free_devmem(jzfb);
	return -ENOMEM;
}

static int jzfb_pan_display(struct fb_var_screeninfo *var, struct fb_info *info)
{
	struct jzfb *jzfb = info->par;
	unsigned int yres = info->var.yres;	/* var comes from user space */
	unsigned int next_frm;
	int ret = 0;

	if (var->xoffset != info->var.xoffset) {
		dev_err(jzfb->dev, "No support for X panning for now\n");
		return -EINVAL;
	}

	if (yres == 720 || yres == 1080) {	/* work around for HDMI device */
		switch (var->yoffset) {
		case 1440:
		case (1080 * 2):
			next_frm = 2;
			break;
		case 720:
		case (1080 * 1):
			next_frm = 1;
			break;
		default:
			next_frm = 0;
			break;
		}
	} else
		next_frm = var->yoffset / yres;

	if (next_frm >= NUM_FRAME_BUFFERS)
		return -EINVAL;

	mutex_lock(&jzfb->lock);
	jzfb->pan_display_count++;
	jzfb->current_buffer = next_frm;

	if (jzfb->pdata->lcd_type != LCD_TYPE_INTERLACED_TV) {
		jzfb->framedesc[0]->BufferAddr_RGB_Y = jzfb->vidmem_rgb_y_phys[next_frm];
		jzfb->framedesc[0]->BufferAddr_UV = jzfb->vidmem_uv_phys[next_frm];
	}
	if (jzfb->pdata->lcd_type == LCD_TYPE_SLCD) {
		/* smart tft spec code here */
		if (!jzfb->is_lcd_en)
			ret = -EINVAL;
		else
			ret = slcd_send_write_memory(jzfb);
		if (!ret)
			__jzfb_enable(jzfb);
	}
	mutex_unlock(&jzfb->lock);

	return ret;
}

static int jzfb_set_frmdesc(struct jzfb *jzfb, struct jzfb_frm_desc *frm_cfg)
{
	unsigned int max_stride = ALIGN(jzfb->fb->mode->xres, PIXEL_ALIGN);

	/* with a longer line the controller reads behind the frame buffer */
	if (frm_cfg->stride_rgb_y > max_stride || frm_cfg->stride_uv > max_stride)
		return -EINVAL;

	mutex_lock(&jzfb->lock);
	jzfb->framedesc[0]->Stride_RGB_Y = frm_cfg->stride_rgb_y;
	jzfb->framedesc[0]->Stride_UV = frm_cfg->stride_uv;
	jzfb->framedesc[0]->ChainCfg = frm_cfg->chain_cfg;
	jzfb->framedesc[0]->InterruptCtrl = frm_cfg->int_frm_end ? FRM_END : 0;

	reg_write(jzfb, LCDC_TINY_GLB_CFG, jzfb_glb_cfg(jzfb, frm_cfg->select_nv12));
	mutex_unlock(&jzfb->lock);

	return 0;
}

static int jzfb_ioctl(struct fb_info *info, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	struct jzfb *jzfb = info->par;

	switch (cmd) {
	case JZFB_SET_FRAME_CONFIG:
	{
		struct jzfb_frm_desc frm_cfg;

		if (copy_from_user(&frm_cfg, argp, sizeof(frm_cfg)))
			return -EFAULT;
		return jzfb_set_frmdesc(jzfb, &frm_cfg);
	}
	case JZFB_ENABLE:
		jzfb_enable(info);
		break;
	case JZFB_GET_MODE:
	{
		struct fb_videomode mode = *info->mode;

		mode.name = NULL;	/* a kernel address */
		if (copy_to_user(argp, &mode, sizeof(mode)))
			return -EFAULT;
		break;
	}
	case JZFB_DISABLE:
		return jzfb_disable(info);
	default:
		return -ENOTTY;
	}
	return 0;
}

static int jzfb_mmap(struct fb_info *info, struct vm_area_struct *vma)
{
	unsigned long size = vma->vm_end - vma->vm_start;
	unsigned long pages = PAGE_ALIGN(info->fix.smem_len) >> PAGE_SHIFT;

	/* frame buffer memory; in pages, so that a large offset can't wrap */
	if (vma->vm_pgoff >= pages || (size >> PAGE_SHIFT) > pages - vma->vm_pgoff)
		return -EINVAL;

	vma->vm_pgoff += info->fix.smem_start >> PAGE_SHIFT;
	jzfb_vma_io(vma);

	pgprot_val(vma->vm_page_prot) &= ~_CACHE_MASK;
	/* Write-Acceleration */
	pgprot_val(vma->vm_page_prot) |= _CACHE_CACHABLE_WA;

	if (io_remap_pfn_range(vma, vma->vm_start, vma->vm_pgoff,
			       size, vma->vm_page_prot))
		return -EAGAIN;

	return 0;
}

static irqreturn_t jzfb_irq_handler(int irq, void *data)
{
	struct jzfb *jzfb = (struct jzfb *)data;
	unsigned int status = reg_read(jzfb, LCDC_TINY_INT_FLAG);
	unsigned int mask = reg_read(jzfb, LCDC_TINY_INTC);
	unsigned int flag = status & mask;

	if (flag & FRM_END) {
		if (!jzfb->is_lcd_en)
			reg_write(jzfb, LCDC_TINY_CTRL, QCK_STOP);
		else
			jzfb->is_frm_end = 1;
		reg_write(jzfb, LCDC_TINY_CSR, FRM_END);
	}

	if (flag & DMA_END)
		reg_write(jzfb, LCDC_TINY_CSR, DMA_END);

	if (flag & TFT_UNDER)
		reg_write(jzfb, LCDC_TINY_CSR, TFT_UNDER);

	if (flag & GEN_STOPM)
		reg_write(jzfb, LCDC_TINY_CSR, GEN_STOPM);

	if (flag & QCK_STOPM) {
		reg_write(jzfb, LCDC_TINY_CSR, QCK_STOPM);
		complete(&jzfb->stopped);
	}

	return IRQ_HANDLED;
}

static inline uint32_t convert_color_to_hw(unsigned val, struct fb_bitfield *bf)
{
	return (((val << bf->length) + 0x7FFF - val) >> 16) << bf->offset;
}

static int jzfb_setcolreg(unsigned regno, unsigned red, unsigned green,
			  unsigned blue, unsigned transp, struct fb_info *fb)
{
	if (regno >= 16)
		return -EINVAL;

	((uint32_t *)(fb->pseudo_palette))[regno] =
		convert_color_to_hw(red, &fb->var.red) |
		convert_color_to_hw(green, &fb->var.green) |
		convert_color_to_hw(blue, &fb->var.blue) |
		convert_color_to_hw(transp, &fb->var.transp);

	return 0;
}

/* The last user of the frame buffer is gone: nothing has it open or mapped */
static void jzfb_destroy(struct fb_info *info)
{
	struct jzfb *jzfb = info->par;
	struct device *dev = jzfb->dev;

	jzfb_free_devmem(jzfb);
	framebuffer_release(info);
	put_device(dev);
}

static struct fb_ops jzfb_ops = {
	.owner = THIS_MODULE,
	JZFB_READ_WRITE
	.fb_check_var = jzfb_check_var,
	.fb_set_par = jzfb_set_par,
	.fb_setcolreg = jzfb_setcolreg,
	.fb_blank = jzfb_blank,
	.fb_pan_display = jzfb_pan_display,
	.fb_fillrect = cfb_fillrect,
	.fb_copyarea = cfb_copyarea,
	.fb_imageblit = cfb_imageblit,
	.fb_ioctl = jzfb_ioctl,
	.fb_mmap = jzfb_mmap,
	.fb_destroy = jzfb_destroy,
};

static void jzfb_display_color_bar(struct fb_info *info, unsigned int color_mode)
{
	struct jzfb *jzfb = info->par;
	struct fb_videomode *mode = jzfb->pdata->modes;
	unsigned short *p16 = jzfb->vidmem[0];
	unsigned int *p32 = jzfb->vidmem[0];
	int pad = ALIGN(mode->xres, PIXEL_ALIGN) - mode->xres;
	int bpp = jzfb_get_controller_bpp(jzfb);
	int w = mode->xres;
	int h = mode->yres;
	int i, j;

	for (i = 0; i < h; i++) {
		for (j = 0; j < w; j++) {
			unsigned short c16;
			unsigned int c32;

			switch (((color_mode ? i : j) / 10) % 4) {
			case 0:
				c16 = 0xF800;
				c32 = 0x00FF0000;
				break;
			case 1:
				c16 = 0x07E0;
				c32 = 0x0000FF00;
				break;
			case 2:
				c16 = 0x001F;
				c32 = 0x000000FF;
				break;
			default:
				c16 = 0xFFFF;
				c32 = 0xFFFFFFFF;
				break;
			}
			if (bpp == 32)
				*p32++ = c32;
			else
				*p16++ = c16;
		}
		p32 += pad;
		p16 += pad;
	}
}

#define DUMP_REG(reg) \
	dev_info(jzfb->dev, "%-24s%08lx\n", #reg, reg_read(jzfb, reg))
#define DUMP_DES(field) \
	dev_info(jzfb->dev, "%-24s%08lx\n", field, reg_read(jzfb, LCDC_TINY_DES_READ))

static void dump_lcdc_registers(struct jzfb *jzfb)
{
	mutex_lock(&jzfb->lock);
	DUMP_REG(LCDC_TINY_CHAIN_ADDR);
	DUMP_REG(LCDC_TINY_GLB_CFG);
	DUMP_REG(LCDC_TINY_CSC_MULT_YRV);
	DUMP_REG(LCDC_TINY_CSC_MULT_GUGV);
	DUMP_REG(LCDC_TINY_CSC_MULT_BU);
	DUMP_REG(LCDC_TINY_CSC_SUB_YUV);
	DUMP_REG(LCDC_TINY_CTRL);
	DUMP_REG(LCDC_TINY_ST);
	DUMP_REG(LCDC_TINY_CSR);
	DUMP_REG(LCDC_TINY_INTC);
	DUMP_REG(LCDC_TINY_INT_FLAG);
	DUMP_REG(LCDC_TINY_CHAIN_SITE);
	DUMP_REG(LCDC_TINY_DMA_SITE);
	DUMP_REG(LCDC_DISP_COMMON);

	DUMP_REG(LCDC_TFT_TIMING_HSYNC);
	DUMP_REG(LCDC_TFT_TIMING_VSYNC);
	DUMP_REG(LCDC_TFT_TIMING_HDE);
	DUMP_REG(LCDC_TFT_TIMING_VDE);
	DUMP_REG(LCDC_TFT_TRAN_CFG);
	DUMP_REG(LCDC_TFT_ST);

	DUMP_REG(LCDC_SLCD_PANEL_CFG);
	DUMP_REG(LCDC_SLCD_WR_DUTY);
	DUMP_REG(LCDC_SLCD_TIMING);
	DUMP_REG(LCDC_SLCD_FRM_SIZE);
	DUMP_REG(LCDC_SLCD_SLOW_TIME);
	DUMP_REG(LCDC_SLCD_CMD);
	DUMP_REG(LCDC_SLCD_ST);

	/* each read gives the next word of the frame descriptor */
	reg_write(jzfb, LCDC_TINY_CTRL, DES_CNT_RST);
	DUMP_DES("NextDesAddr");
	DUMP_DES("BufferAddr_RGB_Y");
	DUMP_DES("Stride_RGB_Y");
	DUMP_DES("ChainCfg");
	DUMP_DES("InterruptCtrl");
	DUMP_DES("BufferAddr_UV");
	DUMP_DES("Stride_UV");
	mutex_unlock(&jzfb->lock);
}

static ssize_t
dump_lcd(struct device *dev, struct device_attribute *attr, char *buf)
{
	dump_lcdc_registers(dev_get_drvdata(dev));
	return 0;
}

static ssize_t
dump_h_color_bar(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);

	jzfb_display_color_bar(jzfb->fb, 1);
	return 0;
}

static ssize_t
dump_v_color_bar(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);

	jzfb_display_color_bar(jzfb->fb, 0);
	return 0;
}

static ssize_t
vsync_skip_r(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);

	return sprintf(buf, "%d\n", jzfb->vsync_skip_ratio);
}

static int vsync_skip_set(struct jzfb *jzfb, int vsync_skip)
{
	unsigned int map_wide10 = 0;
	int rate, i, p, n;
	int fake_float_1k;

	if (vsync_skip < 0 || vsync_skip > 9)
		return -EINVAL;

	rate = vsync_skip + 1;
	fake_float_1k = 10000 / rate;	/* 10.0 / rate */

	p = 1;
	n = (fake_float_1k * p + 500) / 1000;	/* +0.5 to int */

	for (i = 1; i <= 10; i++) {
		map_wide10 = map_wide10 << 1;
		if (i == n) {
			map_wide10++;
			p++;
			n = (fake_float_1k * p + 500) / 1000;
		}
	}
	mutex_lock(&jzfb->lock);
	jzfb->vsync_skip_map = map_wide10;
	jzfb->vsync_skip_ratio = rate - 1;	/* 0 ~ 9 */
	mutex_unlock(&jzfb->lock);

	return 0;
}

static ssize_t
vsync_skip_w(struct device *dev, struct device_attribute *attr,
	     const char *buf, size_t count)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);
	int ret;

	if ((count != 1) && (count != 2))
		return -EINVAL;

	ret = vsync_skip_set(jzfb, *buf - '0');

	return ret ? ret : count;
}

static ssize_t fps_show(struct device *dev,
			struct device_attribute *attr, char *buf)
{
	return sprintf(buf,
		       "Example: echo NUM > show_fps\n"
		       "NUM = 0: close fps statistics\n"
		       "NUM = 1: print recently fps\n"
		       "NUM = 2: print interval between last and this pan_display\n"
		       "NUM = 3: print pan_display count\n");
}

static ssize_t fps_store(struct device *dev,
			 struct device_attribute *attr, const char *buf, size_t n)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);
	int num;
	int ret = kstrtoint(buf, 0, &num);

	if (ret)
		return ret;
	if (num < 0 || num > 3)
		return -EINVAL;

	/* 1 and 2 are only stored: the SDK has their code switched off */
	jzfb->show_fps = num;
	if (num == 3)
		dev_info(dev, "Pan display count=%u\n", jzfb->pan_display_count);
	return n;
}

static ssize_t debug_enable(struct device *dev,
			    struct device_attribute *attr, char *buf)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);

	jzfb_enable(jzfb->fb);
	return 0;
}

static ssize_t debug_disable(struct device *dev,
			     struct device_attribute *attr, char *buf)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);

	return jzfb_disable(jzfb->fb);
}

static ssize_t test_jzfb_chain_start(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);

	if (reg_read(jzfb, LCDC_TINY_ST) & WORKING)
		return -EBUSY;
	reg_write(jzfb, LCDC_TINY_CTRL, CHAIN_START);
	return 0;
}

static ssize_t test_jzfb_tft_start(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	reg_write(dev_get_drvdata(dev), LCDC_TINY_CTRL, TFT_START);
	return 0;
}

static ssize_t test_jzfb_slcd_start(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);
	int ret;

	mutex_lock(&jzfb->lock);
	ret = slcd_send_write_memory(jzfb);
	if (!ret)
		reg_write(jzfb, LCDC_TINY_CTRL, SLCD_START);
	mutex_unlock(&jzfb->lock);
	return ret;
}

static ssize_t test_jzfb_qck_stop(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	reg_write(dev_get_drvdata(dev), LCDC_TINY_CTRL, QCK_STOP);
	return 0;
}

static ssize_t test_jzfb_gen_stop(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);

	reg_write(jzfb, LCDC_TINY_CSR, 0x67);
	dump_lcdc_registers(jzfb);
	reg_write(jzfb, LCDC_TINY_CTRL, GEN_STOP);
	return 0;
}

/**********************lcd_debug***************************/
static DEVICE_ATTR(dump_lcd, S_IRUGO|S_IWUSR, dump_lcd, NULL);
static DEVICE_ATTR(dump_h_color_bar, S_IRUGO|S_IWUSR, dump_h_color_bar, NULL);
static DEVICE_ATTR(dump_v_color_bar, S_IRUGO|S_IWUSR, dump_v_color_bar, NULL);
static DEVICE_ATTR(vsync_skip, S_IRUGO|S_IWUSR, vsync_skip_r, vsync_skip_w);
static DEVICE_ATTR(show_fps, S_IRUGO|S_IWUSR, fps_show, fps_store);
static DEVICE_ATTR(enable, S_IRUGO|S_IWUSR, debug_enable, NULL);
static DEVICE_ATTR(disable, S_IRUGO|S_IWUSR, debug_disable, NULL);
static DEVICE_ATTR(test_jzfb_chain_start, S_IRUGO|S_IWUSR, test_jzfb_chain_start, NULL);
static DEVICE_ATTR(test_jzfb_tft_start, S_IRUGO|S_IWUSR, test_jzfb_tft_start, NULL);
static DEVICE_ATTR(test_jzfb_slcd_start, S_IRUGO|S_IWUSR, test_jzfb_slcd_start, NULL);
static DEVICE_ATTR(test_jzfb_qck_stop, S_IRUGO|S_IWUSR, test_jzfb_qck_stop, NULL);
static DEVICE_ATTR(test_jzfb_gen_stop, S_IRUGO|S_IWUSR, test_jzfb_gen_stop, NULL);

static struct attribute *lcd_debug_attrs[] = {
	&dev_attr_dump_lcd.attr,
	&dev_attr_dump_h_color_bar.attr,
	&dev_attr_dump_v_color_bar.attr,
	&dev_attr_vsync_skip.attr,
	&dev_attr_show_fps.attr,
	&dev_attr_enable.attr,
	&dev_attr_disable.attr,
	&dev_attr_test_jzfb_chain_start.attr,
	&dev_attr_test_jzfb_tft_start.attr,
	&dev_attr_test_jzfb_slcd_start.attr,
	&dev_attr_test_jzfb_qck_stop.attr,
	&dev_attr_test_jzfb_gen_stop.attr,
	NULL,
};

static struct attribute_group lcd_debug_attr_group = {
	.name	= "debug",
	.attrs	= lcd_debug_attrs,
};

static void test_pattern(struct jzfb *jzfb)
{
	jzfb_display_color_bar(jzfb->fb, 1);

	mutex_lock(&jzfb->lock);
	reg_write(jzfb, LCDC_SLCD_PANEL_CFG,
		  reg_read(jzfb, LCDC_SLCD_PANEL_CFG) | SLCD_FMT_EN);
	__jzfb_enable(jzfb);
	mutex_unlock(&jzfb->lock);
}

static int refresh_pixclock_auto_adapt(struct fb_info *info)
{
	struct jzfb *jzfb = info->par;
	struct jzfb_platform_data *pdata = jzfb->pdata;
	struct fb_videomode *mode = pdata->modes;
	uint16_t hds, vds;
	uint16_t hde, vde;
	uint16_t ht, vt;
	unsigned long rate;

	hds = mode->hsync_len + mode->left_margin;
	hde = hds + mode->xres;
	ht = hde + mode->right_margin;

	vds = mode->vsync_len + mode->upper_margin;
	vde = vds + mode->yres;
	vt = vde + mode->lower_margin;

	if (mode->refresh) {
		if (pdata->lcd_type == LCD_TYPE_8BIT_SERIAL)
			rate = mode->refresh * (vt + 2 * mode->xres) * ht;
		else
			rate = mode->refresh * vt * ht;
		mode->pixclock = KHZ2PICOS(rate / 1000);
	} else if (mode->pixclock) {
		rate = PICOS2KHZ(mode->pixclock) * 1000;
		mode->refresh = rate / vt / ht;
	} else {
		dev_err(jzfb->dev, "the panel has neither refresh rate nor pixel clock\n");
		return -EINVAL;
	}

	return 0;
}

static ssize_t slcd_proc_read(struct file *filp, char __user *buff, size_t len, loff_t *offset)
{
	struct jzfb *jzfb = PDE_DATA(file_inode(filp));
	ssize_t ret;

	mutex_lock(&jzfb->proc_lock);
	ret = simple_read_from_buffer(buff, len, offset, jzfb->proc_buf,
				      strlen(jzfb->proc_buf));
	mutex_unlock(&jzfb->proc_lock);

	return ret;
}

/* "1" shows the test pattern */
static ssize_t slcd_proc_write(struct file *filp, const char __user *buff, size_t len, loff_t *offset)
{
	struct jzfb *jzfb = PDE_DATA(file_inode(filp));
	char text[SLCD_PROC_BUF];

	len = min_t(size_t, len, sizeof(text) - 1);
	if (copy_from_user(text, buff, len))
		return -EFAULT;
	text[len] = '\0';

	mutex_lock(&jzfb->proc_lock);
	strcpy(jzfb->proc_buf, text);
	mutex_unlock(&jzfb->proc_lock);

	if (simple_strtoul(text, NULL, 0) == 1)
		test_pattern(jzfb);

	return len;
}

static const struct file_operations slcd_devices_fileops = {
	.owner		= THIS_MODULE,
	.read		= slcd_proc_read,
	.write		= slcd_proc_write,
};

static int jzfb_get_clks(struct jzfb *jzfb)
{
	/*  Must be turned on lcd/cgu_lpc/ahb1 3 clk  */
	jzfb->clk = clk_get(jzfb->dev, "lcd");
	if (IS_ERR(jzfb->clk)) {
		dev_err(jzfb->dev, "Failed to get the lcd clock\n");
		return PTR_ERR(jzfb->clk);
	}
	jzfb->pclk = clk_get(jzfb->dev, "cgu_lpc");
	if (IS_ERR(jzfb->pclk)) {
		dev_err(jzfb->dev, "Failed to get the cgu_lpc clock\n");
		clk_put(jzfb->clk);
		return PTR_ERR(jzfb->pclk);
	}
	/* T23 has no clock of this name */
	jzfb->ahb = clk_get(jzfb->dev, "ahb1");
	if (IS_ERR(jzfb->ahb))
		jzfb->ahb = NULL;

	return 0;
}

static void jzfb_put_clks(struct jzfb *jzfb)
{
	if (jzfb->ahb)
		clk_put(jzfb->ahb);
	clk_put(jzfb->pclk);
	clk_put(jzfb->clk);
}

static int jzfb_enable_clks(struct jzfb *jzfb)
{
	int ret;

	ret = clk_enable(jzfb->clk);
	if (ret)
		return ret;
	ret = clk_enable(jzfb->pclk);
	if (ret)
		goto err_pclk;
	if (jzfb->ahb) {
		ret = clk_enable(jzfb->ahb);
		if (ret)
			goto err_ahb;
	}
	return 0;

err_ahb:
	clk_disable(jzfb->pclk);
err_pclk:
	clk_disable(jzfb->clk);
	return ret;
}

static void jzfb_disable_clks(struct jzfb *jzfb)
{
	if (jzfb->ahb)
		clk_disable(jzfb->ahb);
	clk_disable(jzfb->pclk);
	clk_disable(jzfb->clk);
}

static int jzfb_probe(struct platform_device *pdev)
{
	struct jzfb_platform_data *pdata = pdev->dev.platform_data;
	struct fb_info *fb;
	struct jzfb *jzfb;
	struct resource *mem;
	unsigned long rate;
	int ret;

	if (!pdata || !pdata->modes || !pdata->num_modes) {
		dev_err(&pdev->dev, "Missing platform data\n");
		return -ENXIO;
	}

	mem = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!mem) {
		dev_err(&pdev->dev, "Failed to get register memory resource\n");
		return -ENXIO;
	}

	mem = request_mem_region(mem->start, resource_size(mem), pdev->name);
	if (!mem) {
		dev_err(&pdev->dev,
			"Failed to request register memory region\n");
		return -EBUSY;
	}

	fb = framebuffer_alloc(sizeof(struct jzfb), &pdev->dev);
	if (!fb) {
		dev_err(&pdev->dev, "Failed to allocate framebuffer device\n");
		ret = -ENOMEM;
		goto err_release_mem_region;
	}

	fb->fbops = &jzfb_ops;
	fb->flags = FBINFO_DEFAULT;

	jzfb = fb->par;
	jzfb->fb = fb;
	jzfb->dev = &pdev->dev;
	jzfb->pdata = pdata;
	jzfb->mem = mem;

	mutex_init(&jzfb->lock);
	mutex_init(&jzfb->suspend_lock);
	mutex_init(&jzfb->proc_lock);
	init_completion(&jzfb->stopped);

	ret = jzfb_get_clks(jzfb);
	if (ret)
		goto err_framebuffer_release;

	/* Don't read or write lcdc registers until here. */

	jzfb->base = ioremap(mem->start, resource_size(mem));
	if (!jzfb->base) {
		dev_err(&pdev->dev,
			"Failed to ioremap register memory region\n");
		ret = -ENOMEM;
		goto err_put_clk;
	}

	ret = refresh_pixclock_auto_adapt(fb);
	if (ret)
		goto err_iounmap;

	platform_set_drvdata(pdev, jzfb);

	jzfb_videomode_to_var(&fb->var, pdata->modes, pdata->lcd_type);
	fb->var.width = pdata->width;
	fb->var.height = pdata->height;
	fb->var.bits_per_pixel = pdata->bpp;
	fb->mode = pdata->modes;

	/* pixclock at 30M ~ 5M HZ ,if pixclock is too large will have BUG*/
	rate = PICOS2KHZ(fb->var.pixclock) * 1000 * 5;
	ret = clk_set_rate(jzfb->pclk, rate);
	if (ret || rate != clk_get_rate(jzfb->pclk))
		dev_warn(&pdev->dev, "pixel clock: %lu wanted, %lu set\n",
			 rate, clk_get_rate(jzfb->pclk));

	/* Enable lcd/cgu_lpc/ahb1 clk */
	ret = jzfb_enable_clks(jzfb);
	if (ret) {
		dev_err(&pdev->dev, "Failed to enable the clocks: %d\n", ret);
		goto err_iounmap;
	}

	/* Android generic FrameBuffer format is A8B8G8R8(B3B2B1B0), so we set A8B8G8R8 as default.
	 *
	 * If set rgb order as A8B8G8R8, both SLCD cmd_buffer and data_buffer bytes sequence changed.
	 * so remain slcd format X8R8G8B8, until fix this problem.(<lgwang@ingenic.cn>, 2014-06-20)
	 */
#ifdef CONFIG_ANDROID
	if (pdata->lcd_type != LCD_TYPE_SLCD)
		jzfb->fmt_order = FORMAT_X8B8G8R8;
	else
#endif
		jzfb->fmt_order = FORMAT_X8R8G8B8;

	jzfb_check_var(&fb->var, fb);

	ret = jzfb_alloc_devmem(jzfb);
	if (ret) {
		dev_err(&pdev->dev, "Failed to allocate video memory\n");
		goto err_disable_clk;
	}
	fb->fix = jzfb_fix;
	fb->fix.line_length = fb->var.bits_per_pixel * ALIGN(fb->var.xres,
							     PIXEL_ALIGN) >> 3;
	fb->fix.mmio_start = mem->start;
	fb->fix.mmio_len = resource_size(mem);
	fb->fix.smem_start = jzfb->vidmem_rgb_y_phys[0];
	fb->fix.smem_len = jzfb->vidmem_size;
	fb->screen_base = jzfb->vidmem[0];
	fb->pseudo_palette = jzfb->pseudo_palette;

	ret = platform_get_irq(pdev, 0);
	if (ret < 0) {
		dev_err(&pdev->dev, "Failed to get the interrupt\n");
		goto err_free_devmem;
	}
	jzfb->irq = ret;
	snprintf(jzfb->irq_name, sizeof(jzfb->irq_name), "lcdc%d", pdev->id);
	ret = request_irq(jzfb->irq, jzfb_irq_handler, IRQF_DISABLED,
			  jzfb->irq_name, jzfb);
	if (ret) {
		dev_err(&pdev->dev, "request irq failed\n");
		goto err_free_devmem;
	}

	vsync_skip_set(jzfb, CONFIG_FB_VSYNC_SKIP);

	ret = jzfb_set_par(fb);
	if (ret) {
		dev_err(&pdev->dev, "Failed to set up the panel: %d\n", ret);
		goto err_free_irq;
	}
	test_pattern(jzfb);

	ret = sysfs_create_group(&pdev->dev.kobj, &lcd_debug_attr_group);
	if (ret) {
		dev_err(&pdev->dev, "device create sysfs group failed\n");
		goto err_stop;
	}

	ret = -ENOMEM;
	jzfb->proc_dir = proc_mkdir("slcd", NULL);
	if (!jzfb->proc_dir)
		goto err_remove_sysfs;
	if (!proc_create_data("slcd", 0, jzfb->proc_dir, &slcd_devices_fileops, jzfb))
		goto err_remove_proc_dir;

	fb_videomode_to_modelist(pdata->modes, pdata->num_modes, &fb->modelist);
	ret = register_framebuffer(fb);
	if (ret) {
		dev_err(&pdev->dev, "Failed to register framebuffer: %d\n",
			ret);
		goto err_remove_proc;
	}

	get_device(&pdev->dev);	/* until jzfb_destroy() */
	return 0;

err_remove_proc:
	fb_destroy_modelist(&fb->modelist);
	remove_proc_entry("slcd", jzfb->proc_dir);
err_remove_proc_dir:
	remove_proc_entry("slcd", NULL);
err_remove_sysfs:
	sysfs_remove_group(&pdev->dev.kobj, &lcd_debug_attr_group);
err_stop:
	jzfb_disable(fb);
err_free_irq:
	free_irq(jzfb->irq, jzfb);
err_free_devmem:
	/* the clocks go first, so that nothing reads this memory any more */
	jzfb_disable_clks(jzfb);
	jzfb_free_devmem(jzfb);
	goto err_iounmap;
err_disable_clk:
	jzfb_disable_clks(jzfb);
err_iounmap:
	iounmap(jzfb->base);
err_put_clk:
	jzfb_put_clks(jzfb);
err_framebuffer_release:
	platform_set_drvdata(pdev, NULL);
	framebuffer_release(fb);
err_release_mem_region:
	release_mem_region(mem->start, resource_size(mem));
	return ret;
}

static int jzfb_remove(struct platform_device *pdev)
{
	struct jzfb *jzfb = platform_get_drvdata(pdev);
	struct fb_info *fb = jzfb->fb;
	struct resource *mem = jzfb->mem;
	int ret;

	/* unregister_framebuffer() drops a reference; keep fb until the end */
	jzfb_ref(fb);
	ret = jzfb_unregister(fb);
	if (ret) {
		/* a console still uses it, so everything has to stay */
		dev_err(&pdev->dev, "the frame buffer is in use\n");
		jzfb_unref(fb);
		return ret;
	}

	remove_proc_entry("slcd", jzfb->proc_dir);
	remove_proc_entry("slcd", NULL);
	sysfs_remove_group(&pdev->dev.kobj, &lcd_debug_attr_group);

	jzfb_disable(fb);
	free_irq(jzfb->irq, jzfb);
	jzfb_disable_clks(jzfb);
	jzfb_put_clks(jzfb);
	iounmap(jzfb->base);
	release_mem_region(mem->start, resource_size(mem));
	platform_set_drvdata(pdev, NULL);

	/* whoever still has /dev/fb open or mapped keeps the memory */
	if (jzfb_unref(fb))
		jzfb_destroy(fb);

	return 0;
}

static void jzfb_shutdown(struct platform_device *pdev)
{
	struct jzfb *jzfb = platform_get_drvdata(pdev);
	int is_fb_blank;

	mutex_lock(&jzfb->suspend_lock);
	is_fb_blank = (jzfb->is_suspend != 1);
	jzfb->is_suspend = 1;
	mutex_unlock(&jzfb->suspend_lock);
	if (is_fb_blank && lock_fb_info(jzfb->fb)) {
		console_lock();
		fb_blank(jzfb->fb, FB_BLANK_POWERDOWN);
		console_unlock();
		unlock_fb_info(jzfb->fb);
	}
}

#ifdef CONFIG_PM
static int jzfb_suspend(struct device *dev)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);

	mutex_lock(&jzfb->suspend_lock);
	jzfb->is_suspend = 1;
	mutex_unlock(&jzfb->suspend_lock);

	return 0;
}

static int jzfb_resume(struct device *dev)
{
	struct jzfb *jzfb = dev_get_drvdata(dev);

	mutex_lock(&jzfb->suspend_lock);
	jzfb->is_suspend = 0;
	mutex_unlock(&jzfb->suspend_lock);

	return 0;
}

static const struct dev_pm_ops jzfb_pm_ops = {
	.suspend = jzfb_suspend,
	.resume = jzfb_resume,
};
#endif

static struct platform_driver jzfb_driver = {
	.probe = jzfb_probe,
	.remove = jzfb_remove,
	.shutdown = jzfb_shutdown,
	.driver = {
		.name = "jz-fb",
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,	/* an open file must not lose its device */
#ifdef CONFIG_PM
		.pm = &jzfb_pm_ops,
#endif
	},
};

static int __init jzfb_init(void)
{
	return platform_driver_register(&jzfb_driver);
}

static void __exit jzfb_cleanup(void)
{
	platform_driver_unregister(&jzfb_driver);
}

#ifdef CONFIG_EARLY_INIT_RUN
rootfs_initcall(jzfb_init);
#else
module_init(jzfb_init);
#endif

module_exit(jzfb_cleanup);

MODULE_DESCRIPTION("JZ LCD Controller driver");
MODULE_AUTHOR("Sean Tang <ctang@ingenic.cn>");
MODULE_LICENSE("GPL");
