/*
 * T23 VIC: takes the sensor's data from the CSI or the parallel port and
 * passes it to the ISP core, or to memory by its own DMA.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/err.h>
#include <linux/mm.h>
#include <linux/uaccess.h>
#include "include/tx-isp-debug.h"
#include "tx-isp-videobuf.h"
#include "tx-isp-vic.h"
#include "tiziano-core.h"
#include "tiziano-filters.h"

static struct tx_isp_vic_device *sd_to_vic(struct tx_isp_subdev *sd)
{
	struct tx_isp_vic_device *vsd = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	return IS_ERR_OR_NULL(vsd) ? NULL : vsd;
}

static unsigned int vic_resolution(struct tx_isp_vic_device *vsd)
{
	return (vsd->vin.mbus.width << 16) | vsd->vin.mbus.height;
}

/* bytes of a raw frame in memory */
static unsigned int vic_resolution_size(struct tx_isp_vic_device *vsd)
{
	return vsd->vin.mbus.width * vsd->vin.mbus.height * 2;
}

/* interrupt operations: the sources stay as they are, only the line is gated */
static void tx_vic_enable_irq(struct tx_isp_vic_device *vsd)
{
	struct tx_isp_irq_device *irq_dev = &vsd->sd.irqdev;
	unsigned long flags = 0;

	private_spin_lock_irqsave(&vsd->slock, flags);
	if (vsd->irq_state == 0) {
		vsd->irq_state = 1;
		if (irq_dev->enable_irq)
			irq_dev->enable_irq(irq_dev);
	}
	private_spin_unlock_irqrestore(&vsd->slock, flags);
}

static void tx_vic_disable_irq(struct tx_isp_vic_device *vsd)
{
	struct tx_isp_irq_device *irq_dev = &vsd->sd.irqdev;
	unsigned long flags = 0;
	bool off = false;

	private_spin_lock_irqsave(&vsd->slock, flags);
	if (vsd->irq_state) {
		vsd->irq_state = 0;
		off = true;
		if (irq_dev->disable_irq)
			irq_dev->disable_irq(irq_dev);
	}
	private_spin_unlock_irqrestore(&vsd->slock, flags);
	if (off)
		synchronize_irq(irq_dev->irq);	/* the thread may still run; was waited for under the lock */
}

static unsigned int vic_csi_fmt_bits(enum tx_sensor_csi_fmt fmt)
{
	switch (fmt) {
	case TX_SENSOR_RAW8:
		return 8;
	case TX_SENSOR_RAW10:
		return 10;
	case TX_SENSOR_RAW12:
		return 12;
	case TX_SENSOR_YUV422:
		return 16;
	default:
		return 0;
	}
}

static int vic_start_mipi(struct tx_isp_vic_device *vsd)
{
	struct tx_isp_mipi_bus *mipi = &vsd->vin.attr->mipi;
	struct vic_mipi_sensor_ctl *sc = &mipi->mipi_sc;
	unsigned int value;

	if (mipi->mode == SENSOR_MIPI_SONY_MODE) {
		ISP_WARNING("sensor type is SONY_MIPI!\n");
		tx_isp_vic_writel(vsd, VIC_DB_CFG, DB_CFG_MIPI_SONY);
		tx_isp_vic_writel(vsd, VIC_FIFO_LEVEL, 0x100010);
	} else {
		ISP_INFO("sensor type is OTHER_MIPI!\n");
		tx_isp_vic_writel(vsd, VIC_FIFO_LEVEL, 0xa000a);
	}

	/* a line in 32-bit words */
	value = vic_csi_fmt_bits(sc->sensor_csi_fmt) * mipi->image_twidth;
	tx_isp_vic_writel(vsd, MIPI_ALL_WIDTH_4BYTE, DIV_ROUND_UP(value, 32));

	tx_isp_vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_MIPI);
	tx_isp_vic_writel(vsd, VIC_IDI_TYPE, sc->sensor_csi_fmt);
	tx_isp_vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd));

	value = sc->hcrop_diff_en << 25 | sc->mipi_vcomp_en << 24 |
		sc->mipi_hcomp_en << 23 | sc->line_sync_mode << 22 |
		sc->work_start_flag << 20 | sc->data_type_en << 18 |
		sc->data_type_value << 12 | sc->del_start << 8 |
		sc->sensor_frame_mode << 4 | sc->sensor_fid_mode << 2 |
		sc->sensor_mode;
	tx_isp_vic_writel(vsd, MIPI_SENSOR_CTRL, value);

	tx_isp_vic_writel(vsd, MIPI_HCROP_CH0, mipi->image_twidth << 16 | sc->mipi_crop_start0x);
	tx_isp_vic_writel(vsd, MIPI_HCROP_CH1, sc->mipi_crop_start1x);
	tx_isp_vic_writel(vsd, MIPI_HCROP_CH2, sc->mipi_crop_start2x);
	tx_isp_vic_writel(vsd, MIPI_HCROP_CH3, sc->mipi_crop_start3x);

	switch (sc->sensor_frame_mode) {
	case TX_SENSOR_DEFAULT_FRAME_MODE:
		value = 0x4440;
		break;
	case TX_SENSOR_WDR_2_FRAME_MODE:
		value = 0x4140;
		break;
	case TX_SENSOR_WDR_3_FRAME_MODE:
		value = 0x4240;
		break;
	default:
		value = 0;
		ISP_ERROR("Can not support this frame mode!!!\n");
		break;
	}
	if (value) {
		tx_isp_vic_writel(vsd, VIC_WDR_CTRL1, value);
		tx_isp_vic_writel(vsd, VIC_WDR_CTRL0, value);
	}
	tx_isp_vic_writel(vsd, VIC_WDR_CTRL2, 0x10);

	tx_isp_vic_writel(vsd, VIC_CONTROL, REG_ENABLE);
	tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_RESET);
	tx_isp_vic_writel(vsd, VIC_FRAME_MODE, sc->sensor_frame_mode << 4 | sc->sensor_mode);
	while (tx_isp_vic_readl(vsd, VIC_CONTROL))
		;
	tx_isp_vic_writel(vsd, MIPI_VCROP_DEL01, sc->mipi_crop_start1y << 16 | sc->mipi_crop_start0y);
	tx_isp_vic_writel(vsd, MIPI_VCROP_DEL23, sc->mipi_crop_start3y << 16 | sc->mipi_crop_start2y);
	tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_START);
	return 0;
}

static void vic_start_bt(struct tx_isp_vic_device *vsd)
{
	tx_isp_vic_writel(vsd, VIC_CONTROL, REG_ENABLE);
	ISP_INFO("VIC_CTRL : %08x\n", tx_isp_vic_readl(vsd, VIC_CONTROL));
	tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_START);
}

static int vic_start_bt1120(struct tx_isp_vic_device *vsd)
{
	ISP_INFO("sensor type is BT1120!\n");
	tx_isp_vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_BT1120);
	if (vsd->vin.attr->bt1120.gpio != SENSOR_BT_8BIT) {
		ISP_INFO("not support the gpio mode!\n");
		return -1;
	}
	tx_isp_vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd));
	tx_isp_vic_writel(vsd, VIC_DB_CFG, DB_CFG_BT1120);
	tx_isp_vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING, vsd->vin.mbus.width << 1);
	tx_isp_vic_writel(vsd, VIC_FIFO_LEVEL, 0x100010);
	tx_isp_vic_writel(vsd, VIC_WDR_CTRL1, 0x4440);
	vic_start_bt(vsd);
	return 0;
}

static int vic_start_bt656(struct tx_isp_vic_device *vsd)
{
	ISP_INFO("sensor type is BT656!\n");
	tx_isp_vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_BT656);
	if (vsd->vin.attr->bt656bus.gpio != SENSOR_BT_8BIT) {
		ISP_INFO("not support the gpio mode!\n");
		return -1;
	}
	tx_isp_vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd));
	tx_isp_vic_writel(vsd, VIC_DB_CFG, DB_CFG_BT656);
	tx_isp_vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING, vsd->vin.mbus.width << 1);
	tx_isp_vic_writel(vsd, VIC_FIFO_LEVEL, 0x100010);
	tx_isp_vic_writel(vsd, VIC_WDR_CTRL1, 0x4440);
	tx_isp_vic_writel(vsd, VIC_BT656_CTRL0, 0x200);
	tx_isp_vic_writel(vsd, VIC_BT656_CTRL1, 0x200);
	vic_start_bt(vsd);
	return 0;
}

static int vic_start_bt601(struct tx_isp_vic_device *vsd)
{
	unsigned int cfg;

	ISP_INFO("sensor type is BT601!\n");
	tx_isp_vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_BT601);
	switch (vsd->vin.attr->bt601bus.gpio) {
	case SENSOR_BT_8BIT:
		cfg = DB_CFG_BT601_8BIT;
		break;
	case SENSOR_BT_16BIT:
		cfg = DB_CFG_BT601_16BIT;
		break;
	default:
		ISP_INFO("not support the gpio mode!\n");
		return -1;
	}
	tx_isp_vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd));
	tx_isp_vic_writel(vsd, VIC_DB_CFG, cfg);
	tx_isp_vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING, vsd->vin.mbus.width << 1 | 0x100000);
	tx_isp_vic_writel(vsd, VIC_INPUT_VSYNC_BLANKING, 0x30);
	tx_isp_vic_writel(vsd, VIC_BT601_TIMING0, 0x1b8);
	tx_isp_vic_writel(vsd, VIC_BT601_TIMING1, 0x1402d0);
	tx_isp_vic_writel(vsd, VIC_BT601_TIMING2, 0x50014);
	tx_isp_vic_writel(vsd, VIC_BT601_TIMING3, 0x2d00014);
	tx_isp_vic_writel(vsd, VIC_FRAME_MODE, 0);
	tx_isp_vic_writel(vsd, VIC_FIFO_LEVEL, 0x100010);
	tx_isp_vic_writel(vsd, VIC_WDR_CTRL1, 0x4440);
	vic_start_bt(vsd);
	return 0;
}

/* the VIC_DB_CFG data type, or -1 */
static int vic_dvp_data_type(struct tx_isp_vic_device *vsd)
{
	struct tx_isp_dvp_bus *dvp = &vsd->vin.attr->dvp;
	int sony = dvp->mode == SENSOR_DVP_SONY_MODE ? DVP_SONY_MODE : 0;

	switch (vsd->vin.mbus.code) {
	case V4L2_MBUS_FMT_SBGGR8_1X8:
	case V4L2_MBUS_FMT_SGBRG8_1X8:
	case V4L2_MBUS_FMT_SGRBG8_1X8:
	case V4L2_MBUS_FMT_SRGGB8_1X8:
	case V4L2_MBUS_FMT_SRGIB8_1X8 ... V4L2_MBUS_FMT_SIGGB8_1X8:
		if (dvp->gpio == DVP_PA_LOW_8BIT)
			return DVP_RAW8;
		if (dvp->gpio == DVP_PA_HIGH_8BIT)
			return DVP_RAW8 | DVP_RAW_ALIG;
		ISP_WARNING("%s[%d] VIC failed to config DVP mode!(8bits-sensor)\n", __func__, __LINE__);
		return -1;
	case V4L2_MBUS_FMT_SBGGR10_1X10:
	case V4L2_MBUS_FMT_SGBRG10_1X10:
	case V4L2_MBUS_FMT_SGRBG10_1X10:
	case V4L2_MBUS_FMT_SRGGB10_1X10:
	case V4L2_MBUS_FMT_SRGIB10_1X10 ... V4L2_MBUS_FMT_SIGGB10_1X10:
		if (dvp->gpio == DVP_PA_LOW_10BIT)
			return DVP_RAW10 | sony;
		if (dvp->gpio == DVP_PA_HIGH_10BIT)
			return DVP_RAW10 | DVP_RAW_ALIG | sony;
		ISP_WARNING("%s[%d] VIC failed to config DVP %smode!(10bits-sensor)\n",
			    __func__, __LINE__, sony ? "SONY " : "");
		return -1;
	case V4L2_MBUS_FMT_SBGGR12_1X12:
	case V4L2_MBUS_FMT_SGBRG12_1X12:
	case V4L2_MBUS_FMT_SGRBG12_1X12:
	case V4L2_MBUS_FMT_SRGGB12_1X12:
	case V4L2_MBUS_FMT_SRGIB12_1X12 ... V4L2_MBUS_FMT_SIGGB12_1X12:
		return DVP_RAW12 | sony;
	case V4L2_MBUS_FMT_RGB565_2X8_LE:
		return DVP_RGB565_16BIT;
	case V4L2_MBUS_FMT_BGR565_2X8_LE:
		return DVP_BRG565_16BIT;
	case V4L2_MBUS_FMT_UYVY8_1_5X8:
	case V4L2_MBUS_FMT_VYUY8_1_5X8:
	case V4L2_MBUS_FMT_YUYV8_1_5X8:
	case V4L2_MBUS_FMT_YVYU8_1_5X8:
	case V4L2_MBUS_FMT_YUYV8_1X16:
		return DVP_YUV422_8BIT;
	default:
		ISP_WARNING("%s[%d] VIC do not support this format %d\n",
			    __func__, __LINE__, vsd->vin.mbus.code);
		return -1;
	}
}

static int vic_start_dvp(struct tx_isp_vic_device *vsd)
{
	struct tx_isp_dvp_bus *dvp = &vsd->vin.attr->dvp;
	unsigned int cfg;
	int type;

	tx_isp_vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_DVP);

	/* a bad format is reported, and the port still started, as raw8 */
	type = vic_dvp_data_type(vsd);
	cfg = type < 0 ? DVP_RAW8 : type;
	if (dvp->polar.hsync_polar == DVP_POLARITY_LOW)
		cfg |= HSYN_POLAR;
	if (dvp->polar.vsync_polar == DVP_POLARITY_LOW)
		cfg |= VSYN_POLAR;
	cfg |= dvp->dvp_hcomp_en << DVP_HCOMP_EN;

	if (dvp->blanking.vblanking)
		tx_isp_vic_writel(vsd, VIC_INPUT_VSYNC_BLANKING, dvp->blanking.vblanking);
	tx_isp_vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING,
			  (dvp->blanking.hblanking << 16) + vsd->vin.mbus.width);
	tx_isp_vic_writel(vsd, VIC_DB_CFG, cfg);
	tx_isp_vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd));

	tx_isp_vic_writel(vsd, VIC_CONTROL, REG_ENABLE);
	tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_RESET);
	while (tx_isp_vic_readl(vsd, VIC_CONTROL))
		;
	tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_START);
	tx_isp_vic_writel(vsd, VIC_FIFO_LEVEL, 0x100010);
	tx_isp_vic_writel(vsd, VIC_WDR_CTRL1, 0x4210);
	tx_isp_vic_writel(vsd, VIC_WDR_CTRL2, 0x10);
	tx_isp_vic_writel(vsd, VIC_WDR_CTRL3, 0);
	return type < 0 ? -1 : 0;
}

/* the sensors take turns on the one MIPI port; PA07 drives the switch */
static void vic_start_sensor_switch(struct tx_isp_vic_device *vsd)
{
	struct tx_isp_sensor_fsync_attr *fsync = &vsd->vin.attr->fsync_attr;
	struct clk *clk = private_clk_get(vsd->sd.module.dev, "cgu_isp");
	int rate = 0;

	if (IS_ERR(clk)) {	/* was not checked */
		ISP_ERROR("%s[%d] no clock\n", __func__, __LINE__);
	} else {
		rate = private_clk_get_rate(clk);
		private_clk_put(clk);
	}
	private_jzgpio_set_func(GPIO_PORT_A, GPIO_FUNC_0, VIC_SWITCH_PIN);
	tx_isp_vic_writel(vsd, VIC_SWITCH_CTRL, VIC_SWITCH_CTRL_ON);
	/* so "sdelay" is in us, not in ns as its comment says */
	tx_isp_vic_writel(vsd, VIC_SWITCH_DELAY, rate / 1000000 * fsync->sdelay);
	ISP_INFO("[%s %d] %d\n", __func__, __LINE__, fsync->sdelay);
	tx_isp_vic_writel(vsd, VIC_SENSOR_SWITCH, VIC_SENSOR_SWITCH_ON);
	tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_START);
}

static int tx_isp_vic_start(struct tx_isp_vic_device *vsd)
{
	bool dvp = false;
	int ret;

	if (IS_ERR_OR_NULL(vsd->vin.attr)) {
		ISP_ERROR("%s[%d] no sensor\n", __func__, __LINE__);
		return -EINVAL;
	}

	switch (vsd->vin.attr->dbus_type) {
	case TX_SENSOR_DATA_INTERFACE_MIPI:
		ret = vic_start_mipi(vsd);
		break;
	case TX_SENSOR_DATA_INTERFACE_DVP:
		ret = vic_start_dvp(vsd);
		dvp = true;
		break;
	case TX_SENSOR_DATA_INTERFACE_BT601:
		ret = vic_start_bt601(vsd);
		break;
	case TX_SENSOR_DATA_INTERFACE_BT656:
		ret = vic_start_bt656(vsd);
		break;
	case TX_SENSOR_DATA_INTERFACE_BT1120:
		ret = vic_start_bt1120(vsd);
		break;
	default:
		ISP_WARNING("%s[%d] do not support this interface\n", __func__, __LINE__);
		return -1;
	}
	if (ret && !dvp)	/* a DVP port runs also after a bad format */
		return ret;

	ISP_INFO("%s:%d::%s mode\n", __func__, __LINE__,
		 vsd->vin.attr->data_type == TX_SENSOR_DATA_TYPE_LINEAR ? "linear" : "wdr");
	vic_start_sensor_switch(vsd);
	vsd->started = true;
	return ret;
}

/*
 * The raw pipe: a frame channel gets the sensor's frames as they are, without
 * the ISP core.  A buffer waits on queue_head until one of the DMA's banks is
 * free, then the bank carries it on busy_head until the DMA has filled it.
 */
static struct vic_pipo_buffer *pop_buffer_fifo(struct list_head *head)
{
	struct vic_pipo_buffer *buf;

	if (list_empty(head))
		return NULL;
	buf = list_first_entry(head, struct vic_pipo_buffer, entry);
	list_del(&buf->entry);
	return buf;
}

static void vic_pipo_fill_bank(struct tx_isp_vic_device *vsd)
{
	struct vic_pipo_buffer *buf = pop_buffer_fifo(&vsd->queue_head);
	struct vic_pipo_buffer *bank = pop_buffer_fifo(&vsd->free_head);

	bank->addr = buf->addr;
	list_add_tail(&bank->entry, &vsd->busy_head);
	vsd->busy_count++;
	tx_isp_vic_writel(vsd, VIC_DMA_Y_BUF(bank->bank_id), bank->addr);
}

static int ispvic_frame_channel_qbuf(struct tx_isp_subdev *sd, struct vic_pipo_buffer *buf)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	unsigned long flags = 0;

	if (!vsd)
		return -EINVAL;

	private_spin_lock_irqsave(&vsd->buf_lock, flags);
	list_add_tail(&buf->entry, &vsd->queue_head);
	if (list_empty(&vsd->free_head))
		ISP_INFO("bank no free\n");
	else
		vic_pipo_fill_bank(vsd);
	private_spin_unlock_irqrestore(&vsd->buf_lock, flags);
	return 0;
}

/* no buffers, and all banks free; the DMA begins with bank 0 after a reset */
static void vic_pipo_empty(struct tx_isp_vic_device *vsd)
{
	int i;

	INIT_LIST_HEAD(&vsd->queue_head);
	INIT_LIST_HEAD(&vsd->free_head);
	INIT_LIST_HEAD(&vsd->busy_head);
	vsd->busy_count = 0;
	for (i = 0; i < VIC_DMA_BANKS; i++) {
		vsd->pipo_buf[i].bank_id = i;
		list_add_tail(&vsd->pipo_buf[i].entry, &vsd->free_head);
	}
}

static int ispvic_frame_channel_clearbuf(struct tx_isp_subdev *sd)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	unsigned long flags = 0;

	if (!vsd)
		return -EINVAL;

	private_spin_lock_irqsave(&vsd->buf_lock, flags);
	/*
	 * The original left the banks that were not filled on busy_head: a stream
	 * started again without S_FMT had the DMA write to these cancelled buffers.
	 */
	vic_pipo_empty(vsd);
	vsd->pipo_stream = 0;
	vsd->pipo = 0;
	private_spin_unlock_irqrestore(&vsd->buf_lock, flags);
	return 0;
}

static int ispvic_frame_channel_s_stream(struct tx_isp_subdev *sd, int enable)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	unsigned long flags = 0;

	if (!vsd) {
		ISP_ERROR("%s[%d]: invalid parameter\n", __func__, __LINE__);
		return -EINVAL;
	}

	ISP_INFO("%s[%d]: %s\n", __func__, __LINE__, enable ? "streamon" : "streamoff");
	if (enable == vsd->pipo_stream)
		return 0;

	private_spin_lock_irqsave(&vsd->buf_lock, flags);
	if (enable) {
		tx_isp_vic_writel(vsd, VIC_DMA_RESET, 1);
		tx_isp_vic_writel(vsd, VIC_DMA_RESOLUTION, vic_resolution(vsd));
		tx_isp_vic_writel(vsd, VIC_DMA_Y_STRID, vsd->vin.mbus.width << 1);
		tx_isp_vic_writel(vsd, VIC_DMA_UV_STRID, vsd->vin.mbus.width << 1);
		tx_isp_vic_writel(vsd, VIC_DMA_CTRL, VIC_DMA_EN |
				  VIC_DMA_BUF_NUM(min_t(unsigned int, vsd->busy_count, VIC_DMA_BANKS)));
		vsd->pipo_stream = 1;
	} else {
		tx_isp_vic_writel(vsd, VIC_DMA_CTRL, 0);
		vsd->pipo_stream = 0;
	}
	private_spin_unlock_irqrestore(&vsd->buf_lock, flags);
	return 0;
}

static int tx_isp_subdev_pipo(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	struct vic_raw_pipe *pipe = arg;
	unsigned long flags = 0;
	int i;

	if (!vsd)
		return -EINVAL;

	/* the interrupt uses all of this as soon as pipo is set */
	private_spin_lock_irqsave(&vsd->buf_lock, flags);
	vsd->raw_pipe = pipe;
	if (!pipe) {
		vsd->pipo = 0;
		private_spin_unlock_irqrestore(&vsd->buf_lock, flags);
		return 0;
	}

	vic_pipo_empty(vsd);
	pipe->qbuf = ispvic_frame_channel_qbuf;
	pipe->clearbuf = ispvic_frame_channel_clearbuf;
	pipe->s_stream = ispvic_frame_channel_s_stream;
	pipe->sd = sd;
	for (i = 0; i < VIC_DMA_BANKS; i++)
		tx_isp_vic_writel(vsd, VIC_DMA_Y_BUF(i), 0);
	vsd->pipo = 1;
	private_spin_unlock_irqrestore(&vsd->buf_lock, flags);
	return 0;
}

/* hand the oldest bank's buffer back to the channel */
static struct vic_pipo_buffer *vic_pipo_done(struct tx_isp_vic_device *vsd)
{
	struct vic_pipo_buffer *bank = pop_buffer_fifo(&vsd->busy_head);

	if (!bank)
		return NULL;
	vsd->busy_count--;
	vsd->raw_pipe->dqbuf(vsd->raw_pipe->priv, bank);
	list_add_tail(&bank->entry, &vsd->free_head);
	return bank;
}

static void vic_pipo_irq(struct tx_isp_vic_device *vsd)
{
	unsigned int addr, i, num;
	struct vic_pipo_buffer *bank;

	if (!vsd->pipo_stream)
		return;

	addr = tx_isp_vic_readl(vsd, VIC_DMA_DONE_ADDR);
	bank = vic_pipo_done(vsd);
	if (!bank) {
		ISP_WARNING("busy_buf null; busy_buf_count= %d\n", vsd->busy_count);
	} else if (bank->addr != addr) {
		/* interrupts were lost: catch up to the bank that is done */
		num = vsd->busy_count;
		for (i = 0; i < num; i++) {
			bank = vic_pipo_done(vsd);
			if (!bank) {
				ISP_WARNING("line = %d, i=%d ;num = %d;busy_buf_count %d\n",
					    __LINE__, i, num, vsd->busy_count);
				continue;
			}
			ISP_WARNING("line : %d; bank_addr:0x%x; addr:0x%x\n", __LINE__, addr, bank->addr);
			if (bank->addr == addr)
				break;
		}
		if (i == num) {
			ISP_ERROR("function: %s ; vic dma addrrss error!!!\n", __func__);
			ISP_ERROR("VIC_ADDR_DMA_CONTROL : 0x%x\n", tx_isp_vic_readl(vsd, VIC_DMA_CTRL));
		}
	}

	if (!list_empty(&vsd->free_head) && !list_empty(&vsd->queue_head))
		vic_pipo_fill_bank(vsd);
}

/* at the frame end, tell the DMA how many of its banks it may still fill */
static void vic_pipo_frame_done(struct tx_isp_vic_device *vsd)
{
	unsigned int cur = tx_isp_vic_readl(vsd, VIC_DMA_DONE_ADDR);
	unsigned int all = 0, after = 0, value;
	struct vic_pipo_buffer *bank;
	bool found = false;

	list_for_each_entry(bank, &vsd->busy_head, entry) {
		if (found)
			after++;
		if (bank->addr == cur)
			found = true;
		all++;
	}
	value = tx_isp_vic_readl(vsd, VIC_DMA_CTRL) & ~VIC_DMA_BUF_NUM_MASK;
	tx_isp_vic_writel(vsd, VIC_DMA_CTRL, value | VIC_DMA_BUF_NUM(found ? after : all));
}

/* TX_ISP_EVENT_GPIO_INIT's pins change once, at a frame end */
static void vic_switch_gpio(struct tx_isp_vic_device *vsd)
{
	struct isp_set_gpio_attr gpio;
	unsigned long flags = 0;
	int i, ret, set;

	private_spin_lock_irqsave(&vsd->buf_lock, flags);
	set = vsd->gpio_switch_state;
	if (set)
		gpio = vsd->gpio;
	vsd->gpio_switch_state = 0;
	private_spin_unlock_irqrestore(&vsd->buf_lock, flags);
	if (!set)
		return;

	for (i = 0; i < ARRAY_SIZE(gpio.gpio_num) && gpio.gpio_num[i] != 0xff; i++) {
		ret = private_gpio_direction_output(gpio.gpio_num[i], gpio.gpio_sta[i]);
		if (ret < 0) {
			ISP_WARNING("%s[%d] SET ERR GPIO(%d),STATE(%d),%d\n", __func__, __LINE__,
				    gpio.gpio_num[i], gpio.gpio_sta[i], ret);
			break;
		}
	}
}

static void vic_framedone_irq(struct tx_isp_vic_device *vsd)
{
	if (vsd->pipo) {
		if (!vsd->pipo_stream)
			return;
		vic_pipo_frame_done(vsd);
	}
	vic_switch_gpio(vsd);
}

/*
 * "snapraw": the DMA goes round its five banks, each a frame past the last.
 * Channel 1 is the short exposure in WDR, with banks of its own.
 */
static void vic_snap_irq(struct tx_isp_vic_device *vsd, int ch)
{
	unsigned int bank0 = ch ? VIC_DMA_UV_BUF(0) : VIC_DMA_Y_BUF(0);
	unsigned int addr, value;

	ISP_WARNING("Info[VIC_MDAM_IRQ] : channel[%d] frame done\n", ch);
	if (vsd->snap_left[ch]) {
		addr = tx_isp_vic_readl(vsd, bank0 + vsd->snap_bank[ch] * 4) + vsd->snap_step;
		vsd->snap_bank[ch] = (vsd->snap_bank[ch] + 1) % VIC_DMA_BANKS;
		tx_isp_vic_writel(vsd, bank0 + vsd->snap_bank[ch] * 4, addr);
		vsd->snap_left[ch]--;
		/* the DMA counts its frames down, from VIC_DMA_MAX_NUM at most */
		if (ch == 0 && vsd->snap_left[ch] >= VIC_DMA_MAX_NUM - 1) {
			value = tx_isp_vic_readl(vsd, VIC_DMA_CTRL) & ~VIC_DMA_BUF_NUM_MASK;
			tx_isp_vic_writel(vsd, VIC_DMA_CTRL, value |
					  VIC_DMA_BUF_NUM(min_t(unsigned int, vsd->snap_left[ch], VIC_DMA_MAX_NUM)));
		}
	}
	if (!vsd->snap_left[0] && !vsd->snap_left[1])
		private_complete(&vsd->snap_comp);
}

static void vic_mdma_irq(struct tx_isp_vic_device *vsd, int ch)
{
	if (vsd->pipo)
		vic_pipo_irq(vsd);
	else
		vic_snap_irq(vsd, ch);
}

/* the counters of /proc/jz/isp/isp-w02; "other" is the last one */
static const struct {
	unsigned char bit;
	unsigned char counter;
	const char *name;
} vic_errors[] = {
	{  9, 11, "frame asfifo ovf!!!!!" },
	{ 11, 12, "hor err ch1 !!!!!" },
	{ 12, 12, "hor err ch2 !!!!!" },
	{ 13, 12, "hor err ch3 !!!!!" },
	{ 14,  1, "ver err ch0 !!!!!" },
	{ 15, 12, "ver err ch1 !!!!!" },
	{ 16, 12, "ver err ch2 !!!!!" },
	{ 17, 12, "ver err ch3 !!!!!" },
	{ 18,  2, "hvf err !!!!!" },
	{ 19,  3, "dvp hcomp err!!!!" },
	{ 20,  4, "dma syfifo ovf!!!" },
	{ 21,  5, "control limit err!!!" },
	{ 22,  6, "image syfifo ovf !!!" },
	{ 23,  7, "mipi fid asfifo ovf!!!" },
	{ 24,  8, "mipi ch0 hcomp err !!!" },
	{ 25, 12, "mipi ch1 hcomp err !!!" },
	{ 26, 12, "mipi ch2 hcomp err !!!" },
	{ 27, 12, "mipi ch3 hcomp err !!!" },
	{ 28,  9, "mipi ch0 vcomp err !!!" },
	{ 29, 12, "mipi ch1 vcomp err !!!" },
	{ 30, 12, "mipi ch2 vcomp err !!!" },
	{ 31, 12, "mipi ch3 vcomp err !!!" },
};

static void vic_restart(struct tx_isp_vic_device *vsd)
{
	unsigned int value;

	tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_RESET);
	while ((value = tx_isp_vic_readl(vsd, VIC_CONTROL)))
		ISP_WARNING("addr ctl is 0x%x\n", value);
	tx_isp_vic_writel(vsd, MIPI_VCROP_DEL01, tx_isp_vic_readl(vsd, MIPI_VCROP_DEL01));
	tx_isp_vic_writel(vsd, MIPI_VCROP_DEL23, tx_isp_vic_readl(vsd, MIPI_VCROP_DEL23));
	tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_START);
}

static irqreturn_t isp_vic_interrupt_service_routine(struct tx_isp_subdev *sd, u32 status, bool *handled)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	unsigned int mask, mask2, pending, pending2;
	int i;

	if (!vsd)
		return IRQ_HANDLED;

	mask = tx_isp_vic_readl(vsd, VIC_INT_MASK);
	mask2 = tx_isp_vic_readl(vsd, VIC_INT_MASK2);
	pending = tx_isp_vic_readl(vsd, VIC_INT_STA) & ~mask;
	pending2 = tx_isp_vic_readl(vsd, VIC_INT_STA2) & ~mask2;
	tx_isp_vic_writel(vsd, VIC_INT_CLR, pending);
	tx_isp_vic_writel(vsd, VIC_INT_CLR2, pending2);

	if (!vsd->started)
		return IRQ_HANDLED;

	if (pending & VIC_INT_FRAME_DONE) {
		vsd->vic_frd_c++;
		vic_framedone_irq(vsd);
	}

	if (pending & VIC_INT_HOR_ERR_CH0)
		vsd->vic_err[0]++;	/* no message with two sensors */
	for (i = 0; i < ARRAY_SIZE(vic_errors); i++) {
		if (pending & (1U << vic_errors[i].bit)) {
			vsd->vic_err[vic_errors[i].counter]++;
			ISP_WARNING("Err [VIC_INT] : %s\n", vic_errors[i].name);
		}
	}

	if (pending2 & VIC_INT2_DMA_CH0) {
		ISP_WARNING("Info[VIC_INT] : dma ch0 frame done\n");
		vic_mdma_irq(vsd, 0);
	}
	if (pending2 & VIC_INT2_DMA_CH1) {
		ISP_WARNING("Info[VIC_INT] : dma ch1 frame done\n");
		vic_mdma_irq(vsd, 1);
	}
	if (pending2 & VIC_INT2_ARB_OVF)
		ISP_WARNING("Err [VIC_INT] : dma arb trans done ovf!!!\n");
	if (pending2 & VIC_INT2_CHID_OVF) {
		vsd->vic_err[10]++;
		ISP_WARNING("Err [VIC_INT] : dma chid ovf  !!!\n");
	}

	/* looked at again: the raw pipe's callback ran in between */
	if ((pending & VIC_INT_RESTART) && ACCESS_ONCE(vsd->started))
		vic_restart(vsd);

	return IRQ_HANDLED;
}

/* gpiolib keeps the label's pointer, so it cannot be on the stack */
static const char * const vic_gpio_names[] = {
	"vic_done_gpio0", "vic_done_gpio1", "vic_done_gpio2", "vic_done_gpio3", "vic_done_gpio4",
	"vic_done_gpio5", "vic_done_gpio6", "vic_done_gpio7", "vic_done_gpio8", "vic_done_gpio9",
};

static int vic_gpio_init(struct isp_set_gpio_attr *gpio)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(gpio->gpio_num) && gpio->gpio_num[i] != 0xff; i++) {
		if (gpio->free) {
			private_gpio_free(gpio->gpio_num[i]);
			continue;
		}
		/* a pin that is already requested is left as it is */
		if (private_gpio_request(gpio->gpio_num[i], vic_gpio_names[i]))
			continue;
		if (private_gpio_direction_output(gpio->gpio_num[i], gpio->gpio_sta[i]) < 0)
			return -1;
	}
	return 0;
}

static int vic_sensor_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	unsigned long flags = 0;

	if (!vsd)
		return 0;

	switch (cmd) {
	case TX_ISP_EVENT_SENSOR_PREPARE_CHANGE:
		tx_isp_vic_writel(vsd, VIC_CONTROL, GLB_SAFE_RST);
		break;
	case TX_ISP_EVENT_SENSOR_FINISH_CHANGE:
	case TX_ISP_EVENT_SENSOR_WDR:
		return tx_isp_vic_start(vsd);
	case TX_ISP_EVENT_SENSOR_WDR_STOP:
		tx_isp_vic_writel(vsd, VIC_CONTROL, 0);
		tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_RESET);
		break;
	case TX_ISP_EVENT_GPIO_INIT:
		return vic_gpio_init(arg);
	case TX_ISP_EVENT_SET_GPIO_STATE:
		/* the frame end's interrupt takes both */
		private_spin_lock_irqsave(&vsd->buf_lock, flags);
		memcpy(&vsd->gpio, arg, sizeof(vsd->gpio));
		vsd->gpio_switch_state = 1;
		private_spin_unlock_irqrestore(&vsd->buf_lock, flags);
		break;
	default:
		break;
	}
	return 0;
}

static int vic_sensor_ops_sync_sensor_attr(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);

	if (!vsd) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	if (arg && !((struct tx_isp_video_in *)arg)->attr)
		return 0;	/* the second sensor goes, see vin_forget_sensor() */
	if (arg)
		memcpy(&vsd->vin, arg, sizeof(struct tx_isp_video_in));
	else
		memset(&vsd->vin, 0, sizeof(struct tx_isp_video_in));
	return 0;
}

static int vic_core_ops_init(struct tx_isp_subdev *sd, int on)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);

	if (!vsd) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}

	if (on) {
		if (vsd->state == TX_ISP_MODULE_INIT)
			return 0;
		tx_vic_enable_irq(vsd);
		vsd->state = TX_ISP_MODULE_INIT;
	} else {
		if (vsd->state == TX_ISP_MODULE_DEINIT)
			return 0;
		tx_vic_disable_irq(vsd);
		vsd->state = TX_ISP_MODULE_DEINIT;
	}
	return 0;
}

static int vic_core_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	int ret = 0;

	switch (cmd) {
	case TX_ISP_EVENT_SYNC_SENSOR_ATTR:
		ret = tx_isp_subdev_call(sd, sensor, sync_sensor_attr, arg);
		break;
	case TX_ISP_EVENT_SUBDEV_INIT:
		ret = tx_isp_subdev_call(sd, core, init, *(int *)arg);
		break;
	case TX_ISP_EVENT_FRAME_CHAN_CREATE_PRIVATE_PIPO:
		ret = tx_isp_subdev_pipo(sd, arg);
		break;
	default:
		break;
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static int vic_core_s_stream(struct tx_isp_subdev *sd, int enable)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	int ret = 0;

	if (!vsd)
		return -EINVAL;

	if (enable) {
		if (vsd->state == TX_ISP_MODULE_RUNNING)
			return 0;
		tx_vic_disable_irq(vsd);
		ret = tx_isp_vic_start(vsd);
		/*
		 * The original was "running" also when nothing was started, and the
		 * next try did nothing.  A DVP port runs also after a bad format.
		 */
		if (!ret || (!IS_ERR_OR_NULL(vsd->vin.attr) &&
			     vsd->vin.attr->dbus_type == TX_SENSOR_DATA_INTERFACE_DVP))
			vsd->state = TX_ISP_MODULE_RUNNING;
		tx_vic_enable_irq(vsd);
	} else if (vsd->state == TX_ISP_MODULE_RUNNING) {
		vsd->state = TX_ISP_MODULE_INIT;
		/* or a capture that still waits would get the next stream's frame, in memory the program may have freed */
		if (!vsd->pipo && (vsd->snap_left[0] || vsd->snap_left[1]))
			tx_isp_vic_writel(vsd, VIC_DMA_CTRL, 0);
	}
	return ret;
}

static struct tx_isp_subdev_core_ops vic_core_ops = {
	.init = vic_core_ops_init,
	.ioctl = vic_core_ops_ioctl,
	.interrupt_service_routine = isp_vic_interrupt_service_routine,
};

static struct tx_isp_subdev_video_ops vic_video_ops = {
	.s_stream = vic_core_s_stream,
};

static struct tx_isp_subdev_sensor_ops vic_sensor_ops = {
	.sync_sensor_attr = vic_sensor_ops_sync_sensor_attr,
	.ioctl = vic_sensor_ops_ioctl,
};

static int tx_isp_vic_activate_subdev(struct tx_isp_subdev *sd)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);

	if (!vsd)
		return -EINVAL;

	private_mutex_lock(&vsd->mlock);
	if (vsd->state == TX_ISP_MODULE_SLAKE)
		vsd->state = TX_ISP_MODULE_ACTIVATE;
	private_mutex_unlock(&vsd->mlock);
	return 0;
}

static int tx_isp_vic_slake_subdev(struct tx_isp_subdev *sd)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);

	if (!vsd)
		return -EINVAL;

	if (vsd->state == TX_ISP_MODULE_RUNNING)
		vic_core_s_stream(sd, 0);
	if (vsd->state == TX_ISP_MODULE_INIT)
		vic_core_ops_init(sd, 0);

	private_mutex_lock(&vsd->mlock);
	if (vsd->state == TX_ISP_MODULE_ACTIVATE)
		vsd->state = TX_ISP_MODULE_SLAKE;
	private_mutex_unlock(&vsd->mlock);
	return 0;
}

static struct tx_isp_subdev_internal_ops vic_subdev_internal_ops = {
	.activate_module = tx_isp_vic_activate_subdev,
	.slake_module = tx_isp_vic_slake_subdev,
};

static struct tx_isp_subdev_ops vic_subdev_ops = {
	.core = &vic_core_ops,
	.video = &vic_video_ops,
	.sensor = &vic_sensor_ops,
	.internal = &vic_subdev_internal_ops,
};

/* write @num frames to @addr on; @dual: each with its short exposure after it */
static void vic_mdma_enable(struct tx_isp_vic_device *vsd, bool dual, unsigned int num,
			    unsigned int addr, enum tx_sensor_csi_fmt fmt)
{
	bool yuv = fmt == TX_SENSOR_YUV422;
	unsigned int stride = vsd->vin.mbus.width * (yuv ? 1 : 2);
	unsigned int size = stride * vsd->vin.mbus.height;
	int i;

	vsd->snap_step = yuv ? size * 3 / 2 : dual ? size * 2 : size;
	vsd->snap_bank[0] = VIC_DMA_BANKS - 1;
	vsd->snap_bank[1] = VIC_DMA_BANKS - 1;
	vsd->snap_left[0] = num;
	vsd->snap_left[1] = dual ? num : 0;

	tx_isp_vic_writel(vsd, VIC_DMA_RESET, 1);
	tx_isp_vic_writel(vsd, VIC_DMA_RESOLUTION, vic_resolution(vsd));
	tx_isp_vic_writel(vsd, VIC_DMA_Y_STRID, stride);
	tx_isp_vic_writel(vsd, VIC_DMA_UV_STRID, stride);
	for (i = 0; i < VIC_DMA_BANKS; i++) {
		tx_isp_vic_writel(vsd, VIC_DMA_Y_BUF(i), addr + vsd->snap_step * i);
		if (dual || yuv)
			tx_isp_vic_writel(vsd, VIC_DMA_UV_BUF(i), addr + size + vsd->snap_step * i);
		if (yuv)
			tx_isp_vic_writel(vsd, VIC_DMA_NV12_UV_BUF(i), addr + size + vsd->snap_step * i);
	}

	tx_isp_vic_writel(vsd, VIC_DMA_CTRL, VIC_DMA_EN | fmt |
			  VIC_DMA_BUF_NUM(min_t(unsigned int, num, VIC_DMA_MAX_NUM)));
}

static char vic_dir_buf[64] = "/tmp";	/* where the snapshots go */

static int vic_save_file(struct tx_isp_vic_device *vsd, int index, const char *suffix, size_t size)
{
	mm_segment_t old_fs;
	struct file *fd;
	char name[sizeof(vic_dir_buf) + 32];
	ssize_t ret;

	snprintf(name, sizeof(name), "%s/snap%d.%s", vic_dir_buf, index, suffix);
	fd = filp_open(name, O_CREAT | O_WRONLY | O_TRUNC, 0766);
	if (IS_ERR(fd)) {
		ISP_WARNING("Failed to open %s\n", name);
		return PTR_ERR(fd);
	}
	old_fs = get_fs();
	set_fs(KERNEL_DS);
	ret = vfs_write(fd, vsd->snap_vaddr + size * index, size, &fd->f_pos);
	set_fs(old_fs);
	filp_close(fd, NULL);
	if (ret != size) {
		ISP_WARNING("Failed to write %s\n", name);
		return ret < 0 ? ret : -ENOSPC;
	}
	return 0;
}

static bool vic_dma_ended(struct tx_isp_vic_device *vsd)
{
	return ACCESS_ONCE(vsd->vic_frd_c) - vsd->snap_stop >= 2;
}

/*
 * Stop a capture that timed out.  The frame on its way still goes to memory:
 * two frame ends later, at any frame rate, it cannot.  False if the sensor
 * did not get there in 5 s.
 */
static bool vic_mdma_stop(struct tx_isp_vic_device *vsd)
{
	int i;

	tx_isp_vic_writel(vsd, VIC_DMA_CTRL, 0);
	vsd->snap_stop = ACCESS_ONCE(vsd->vic_frd_c);
	for (i = 0; i < 500 && !vic_dma_ended(vsd); i++)
		msleep(10);
	return vic_dma_ended(vsd);
}

/*
 * Save @num of the sensor's frames as snapN.raw.  "saveraw" is for a
 * camera with no ISP memory to spare: it turns the temporal denoise off and
 * uses its reference buffer.  libimp allocates that one as
 * TX_ISP_GET_BUF's answer says, some 2.25 bytes a pixel, or 1.5 with
 * isp_memopt: room for one linear frame at 2 bytes, or for none.
 */
static int vic_snap(struct tx_isp_vic_device *vsd, unsigned int num, bool borrow)
{
	unsigned int width = vsd->vin.mbus.width, height = vsd->vin.mbus.height;
	unsigned int size, total, top = 0, mdns0 = 0, mdns1 = 0;
	enum tx_sensor_csi_fmt fmt;
	bool yuv, dual, ended = true;
	long left;
	/* once: a stop by another process may set it to NULL meanwhile */
	const struct tx_isp_sensor_attribute *attr = ACCESS_ONCE(vsd->vin.attr);
	int ret = 0, i;

	if (vsd->state != TX_ISP_MODULE_RUNNING || IS_ERR_OR_NULL(attr)) {
		ISP_WARNING("The sensor is not streaming!\n");
		return -EAGAIN;
	}
	/* the interrupt serves either the raw pipe or this */
	if (vsd->pipo) {
		ISP_WARNING("The node is busy!\n");
		return -EBUSY;
	}
	if (vsd->snap_paddr) {
		/* left by a timeout, as the DMA could still write to it */
		if (!vic_dma_ended(vsd)) {
			ISP_WARNING("The node is busy!\n");
			return -EBUSY;
		}
		isp_free_buffer(vsd->snap_paddr);
		vsd->snap_paddr = 0;
	}
	if (width > VIC_DMA_OUTPUT_MAX_WIDTH) {
		ISP_WARNING("Can't output the width(%d)!\n", width);
		return -EINVAL;
	}

	fmt = attr->dbus_type == TX_SENSOR_DATA_INTERFACE_MIPI ?
		attr->mipi.mipi_sc.sensor_csi_fmt : TX_SENSOR_RAW8;
	yuv = fmt == TX_SENSOR_YUV422;
	dual = !yuv && attr->data_type != TX_SENSOR_DATA_TYPE_LINEAR;
	size = (yuv ? width * 3 / 2 : width * 2) * height;
	/* the interrupt moves only the Y banks on */
	if (num > UINT_MAX / size / 2 || (yuv && num > VIC_DMA_BANKS))
		return -EINVAL;
	if (borrow && (num != 1 || dual || isp_memopt)) {
		ISP_WARNING("saveraw: the denoise buffer holds one linear frame, and none with isp_memopt!\n");
		return -EINVAL;
	}
	/* in WDR each frame is followed by its short exposure */
	total = size * num * (dual ? 2 : 1);
	ISP_WARNING("width is %d, height is %d, imagesize is %d\n, %s num is %d, buf size is %d\n",
		    width, height, size, borrow ? "save" : "snap", num, total);

	if (borrow) {
		vsd->snap_paddr = system_reg_read(ISP_MDNS_BUF_ADDR);
		if (!vsd->snap_paddr)
			return -ENOMEM;
		mdns0 = system_reg_read(ISP_MDNS_CTRL0);
		mdns1 = system_reg_read(ISP_MDNS_CTRL1);
		top = system_reg_read(ISP_TOP_CTRL);
		system_reg_write(ISP_MDNS_CTRL0, mdns0 & 0x11110111);
		system_reg_write(ISP_MDNS_CTRL1, 0);
		system_reg_write(ISP_TOP_CTRL, top | 1);
		msleep(10);
	} else {
		vsd->snap_paddr = isp_malloc_buffer(total);
		if (!vsd->snap_paddr) {
			ISP_WARNING("No %d bytes of ISP memory, see ispmem in the kernel's command line!\n", total);
			return -ENOMEM;
		}
	}
	vsd->snap_vaddr = paddr2vaddr(vsd->snap_paddr);

	private_dma_cache_sync(NULL, vsd->snap_vaddr, total, DMA_FROM_DEVICE);
	INIT_COMPLETION(vsd->snap_comp);
	vic_mdma_enable(vsd, dual, num, vsd->snap_paddr, yuv ? TX_SENSOR_YUV422 : 0);
	left = wait_for_completion_interruptible_timeout(&vsd->snap_comp, (num + 5) * HZ);
	if (left <= 0) {
		ended = vic_mdma_stop(vsd);
		ISP_WARNING("snapraw timeout!\n");
		ret = left ? -EINTR : -ETIMEDOUT;
	} else {
		/* off, or the next capture could go on from this one's last bank */
		tx_isp_vic_writel(vsd, VIC_DMA_CTRL, 0);
		private_dma_cache_sync(NULL, vsd->snap_vaddr, total, DMA_FROM_DEVICE);
		for (i = 0; i < num && !ret; i++)
			ret = vic_save_file(vsd, i, yuv ? "nv12" : "raw", size);
	}

	if (borrow) {
		system_reg_write(ISP_MDNS_CTRL0, mdns0);
		system_reg_write(ISP_MDNS_CTRL1, mdns1);
		system_reg_write(ISP_TOP_CTRL, top | 1);
		vsd->snap_paddr = 0;
	} else if (ended) {
		isp_free_buffer(vsd->snap_paddr);
		vsd->snap_paddr = 0;
	}
	return ret;
}

/* "dir PATH": the directory for the snapshots */
static int vic_set_dir(char *arg)
{
	arg = strim(arg);
	if (strlen(arg) >= sizeof(vic_dir_buf)) {
		ISP_WARNING("The directory name cannot exceed %zu characters !!!\n", sizeof(vic_dir_buf) - 1);
		return -EINVAL;
	}
	strcpy(vic_dir_buf, arg);
	ISP_INFO("snapraw dir set to [%s]\n", vic_dir_buf);
	return 0;
}

#define VIC_CMD_BUF_SIZE 96
static ssize_t isp_vic_cmd_set(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct seq_file *m = file->private_data;
	struct tx_isp_module *module = m->private;
	struct tx_isp_vic_device *vsd = IS_ERR_OR_NULL(module) ? NULL : sd_to_vic(module_to_subdev(module));
	char buf[VIC_CMD_BUF_SIZE];
	size_t len = min(count, sizeof(buf) - 1);
	unsigned int num;
	bool save;
	int ret = 0;

	if (!vsd) {
		ISP_ERROR("Can't ops the node!\n");
		return -ENODEV;
	}
	if (copy_from_user(buf, buffer, len))
		return -EFAULT;
	buf[len] = '\0';

	save = !strncmp(buf, "saveraw", sizeof("saveraw") - 1);
	if (save || !strncmp(buf, "snapraw", sizeof("snapraw") - 1)) {
		num = len > sizeof("snapraw") ? simple_strtoul(buf + sizeof("snapraw"), NULL, 0) : 1;
		private_mutex_lock(&vsd->snap_mlock);
		ret = vic_snap(vsd, num ? num : 1, save);
		private_mutex_unlock(&vsd->snap_mlock);
	} else if (!strncmp(buf, "dir ", sizeof("dir ") - 1)) {
		private_mutex_lock(&vsd->snap_mlock);
		ret = vic_set_dir(buf + sizeof("dir ") - 1);
		private_mutex_unlock(&vsd->snap_mlock);
	} else if (!strncmp(buf, "help", sizeof("help") - 1)) {
		ISP_WARNING("help:\n");
		ISP_WARNING("\t cmd:\n");
		ISP_WARNING("\t\t snapraw [num]: save num raw pictures as snapN.raw; set ispmem first\n");
		ISP_WARNING("\t\t saveraw [num]: the same without ispmem, in the denoise buffer\n");
		ISP_WARNING("\t\t dir path: where to save them, /tmp at first\n");
		ISP_WARNING("\t\t \"echo snapraw 1 > /proc/jz/isp/isp-w02\"\n");
	}
	return ret ? ret : count;
}

/*
 * The same for a program: it asks for a frame's size (VIC_IOC_GET_PAR), says
 * where the frame shall go, maps that, and gives commands (VIC_IOC_CMD).
 */
#define VIC_IOC_MAGIC		'v'
#define VIC_IOC_MAXNR		50
#define VIC_IOC_GET_PAR		_IO(VIC_IOC_MAGIC, 0)
#define VIC_IOC_CMD		_IO(VIC_IOC_MAGIC, 1)

/* vic_save_par.mem_mode */
enum {
	VIC_MEM_KMALLOC,
	VIC_MEM_ISPMEM,
	VIC_MEM_MDNS,			/* the denoise buffer */
};

/* vic_save_par.cmd */
enum {
	VIC_CMD_NONE,
	VIC_CMD_MDNS_SHARE,		/* stop the denoise's use of its buffer */
	VIC_CMD_FREE,
	VIC_CMD_SAVE,			/* one frame */
};

struct vic_save_par {
	unsigned int paddr;
	unsigned int reserved0;
	unsigned int size;
	unsigned char reserved1[14];
	unsigned char mem_mode;		/* for the next mmap() */
	unsigned char map_mode;		/* of the last one */
	unsigned char reserved2[2];
	unsigned char mapped;
	unsigned char reserved3[5];
	unsigned int cmd;
};

/* under save_mlock; the program's values of paddr, map_mode and mapped are not used */
static struct vic_save_par vic_save_par;
static void *vic_save_vaddr;
static struct file *vic_save_owner;	/* who mapped it: others only read the counters */
static DEFINE_MUTEX(save_mlock);

static void vic_save_free(bool mdns_off)
{
	struct vic_save_par *par = &vic_save_par;

	switch (par->map_mode) {
	case VIC_MEM_KMALLOC:
		kfree(vic_save_vaddr);
		vic_save_vaddr = NULL;
		par->paddr = 0;
		break;
	case VIC_MEM_ISPMEM:
		if (par->paddr)
			isp_free_buffer(par->paddr);
		par->paddr = 0;
		break;
	case VIC_MEM_MDNS:
		if (mdns_off)
			tisp_api_mdns_share_mem_en(0);
		break;
	default:
		break;
	}
	par->mapped = 0;
	vic_save_owner = NULL;
}

static int vic_save_frame(struct tx_isp_vic_device *vsd)
{
	struct vic_save_par *par = &vic_save_par;
	int ret;

	if (!par->mapped || vsd->pipo || vsd->state != TX_ISP_MODULE_RUNNING ||
	    vic_resolution_size(vsd) > par->size)
		return -EBUSY;
	printk("mdns paddr is 0x%08x \n", par->paddr);
	private_mutex_lock(&vsd->snap_mlock);
	if (vsd->snap_paddr) {
		private_mutex_unlock(&vsd->snap_mlock);
		return -EBUSY;
	}
	INIT_COMPLETION(vsd->snap_comp);
	vic_mdma_enable(vsd, false, 1, par->paddr, TX_SENSOR_RAW8);
	ret = private_wait_for_completion_interruptible(&vsd->snap_comp);
	if (ret < 0)
		vic_mdma_stop(vsd);	/* the memory can go away now */
	else
		/* off, or the next frame could go to the next bank, past the memory */
		tx_isp_vic_writel(vsd, VIC_DMA_CTRL, 0);
	private_mutex_unlock(&vsd->snap_mlock);
	return 0;
}

static int tisp_vic_cmd_process(struct tx_isp_vic_device *vsd)
{
	struct vic_save_par *par = &vic_save_par;
	int ret = 0;
	int i;

	switch (par->cmd) {
	case VIC_CMD_NONE:
		break;
	case VIC_CMD_MDNS_SHARE:
		tisp_api_mdns_share_mem_en(1);
		for (i = 0; i < 40; i++)
			udelay(1000);
		break;
	case VIC_CMD_FREE:
		vic_save_free(true);
		break;
	case VIC_CMD_SAVE:
		ret = vic_save_frame(vsd);
		break;
	default:
		ISP_WARNING("[%s, %d]: vic cmd error !!!\n", __func__, __LINE__);
		return -1;
	}
	par->cmd = VIC_CMD_NONE;
	return ret;
}

static long tisp_vic_ctrl_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct seq_file *m = file->private_data;
	struct tx_isp_module *module = m->private;
	struct tx_isp_vic_device *vsd = IS_ERR_OR_NULL(module) ? NULL : sd_to_vic(module_to_subdev(module));
	struct vic_save_par par;
	long ret;

	BUILD_BUG_ON(sizeof(struct vic_save_par) != 40);
	if (!vsd)
		return -ENODEV;
	if (_IOC_TYPE(cmd) != VIC_IOC_MAGIC) {
		ISP_WARNING("_IOC_TYPE error !!! cmd is %d\n", cmd);
		return -EINVAL;
	}
	if (_IOC_NR(cmd) > VIC_IOC_MAXNR) {
		ISP_WARNING("_IOC_NR error !!! cmd is %d\n", cmd);
		return -EINVAL;
	}

	switch (cmd) {
	case VIC_IOC_GET_PAR:
		private_mutex_lock(&save_mlock);
		if (!vic_save_par.mapped)
			vic_save_par.size = vic_resolution_size(vsd);
		par = vic_save_par;
		private_mutex_unlock(&save_mlock);
		if (copy_to_user((void __user *)arg, &par, sizeof(par)))
			break;
		return 0;
	case VIC_IOC_CMD:
		if (copy_from_user(&par, (void __user *)arg, sizeof(par)))
			break;
		printk("mem mode is %d, vic cmd is %d \n", par.mem_mode, par.cmd);
		private_mutex_lock(&save_mlock);
		vic_save_par.mem_mode = par.mem_mode;
		vic_save_par.cmd = par.cmd;
		ret = tisp_vic_cmd_process(vsd);
		private_mutex_unlock(&save_mlock);
		return ret;
	default:
		return -EINVAL;
	}
	ISP_ERROR("get ioctl par copy_to_user error!!!\n");
	return -EFAULT;
}

static int vic_save_alloc(struct vic_save_par *par)
{
	switch (par->mem_mode) {
	case VIC_MEM_KMALLOC:
		vic_save_vaddr = private_kmalloc(PAGE_ALIGN(par->size), GFP_KERNEL);
		par->paddr = vic_save_vaddr ? virt_to_phys(vic_save_vaddr) : 0;
		break;
	case VIC_MEM_ISPMEM:
		par->paddr = isp_malloc_buffer(par->size);
		ISP_WARNING("[%s, %d]: ispmem paddr is  0x%08x\n", __func__, __LINE__, par->paddr);
		break;
	case VIC_MEM_MDNS:
		tisp_api_mdns_share_mem(&par->paddr);
		break;
	default:
		return -EINVAL;
	}
	if (!par->paddr) {
		ISP_WARNING("not enough mem space for vic dma~~~\n");
		return -EFAULT;
	}
	par->map_mode = par->mem_mode;
	return 0;
}

static int tisp_vic_mmap(struct file *file, struct vm_area_struct *vma)
{
	unsigned long size = vma->vm_end - vma->vm_start;
	struct vic_save_par *par = &vic_save_par;
	int ret;

	private_mutex_lock(&save_mlock);
	if (!par->size || size > PAGE_ALIGN(par->size)) {
		ret = -EINVAL;
		goto out;
	}
	vic_save_free(false);
	ret = vic_save_alloc(par);
	if (ret)
		goto out;
	if (remap_pfn_range(vma, vma->vm_start, par->paddr >> PAGE_SHIFT, size, vma->vm_page_prot)) {
		ISP_ERROR("Failed to remap PTE for shared memory\n");
		vic_save_free(false);
		ret = -EFAULT;
		goto out;
	}
	par->mapped = 1;
	vic_save_owner = file;
out:
	private_mutex_unlock(&save_mlock);
	return ret;
}

static int tisp_vic_ctrl_release(struct inode *inode, struct file *file)
{
	private_mutex_lock(&save_mlock);
	if (vic_save_owner == file)
		vic_save_free(true);
	private_mutex_unlock(&save_mlock);
	return private_single_release(inode, file);
}

/* the frames, the sum of the errors, and each error's count */
static int isp_vic_frd_show(struct seq_file *m, void *v)
{
	struct tx_isp_module *module = m->private;
	struct tx_isp_vic_device *vsd = IS_ERR_OR_NULL(module) ? NULL : sd_to_vic(module_to_subdev(module));
	unsigned int sum = 0;
	unsigned int *err;
	int i, len;

	if (!vsd) {
		ISP_ERROR("The parameter is invalid!\n");
		return 0;
	}
	BUILD_BUG_ON(VIC_ERR_NUM != 13);
	err = vsd->vic_err;
	for (i = 0; i < VIC_ERR_NUM; i++)
		sum += err[i];
	len = seq_printf(m, " %d, %d\n", vsd->vic_frd_c, sum);
	return len + seq_printf(m, "%d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d\n",
				err[0], err[1], err[2], err[3], err[4], err[5], err[6],
				err[7], err[8], err[9], err[10], err[11], err[12]);
}

static int dump_isp_vic_frd_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, isp_vic_frd_show, PDE_DATA(inode), 1024);
}

static struct file_operations isp_vic_frd_fops = {
	.read = private_seq_read,
	.open = dump_isp_vic_frd_open,
	.llseek = private_seq_lseek,
	.release = tisp_vic_ctrl_release,
	.write = isp_vic_cmd_set,
	.unlocked_ioctl = tisp_vic_ctrl_ioctl,
	.mmap = tisp_vic_mmap,
};

static int tx_isp_vic_probe(struct platform_device *pdev)
{
	struct tx_isp_device_descriptor *desc = pdev->dev.platform_data;
	struct tx_isp_vic_device *vsd;
	struct tx_isp_subdev *sd;

	vsd = kzalloc(sizeof(*vsd), GFP_KERNEL);
	if (!vsd) {
		ISP_ERROR("Failed to allocate vic device\n");
		return -ENOMEM;
	}

	/* the interrupt can come as soon as the subdev is there */
	private_spin_lock_init(&vsd->slock);
	private_spin_lock_init(&vsd->buf_lock);
	private_mutex_init(&vsd->mlock);
	private_mutex_init(&vsd->snap_mlock);
	private_init_completion(&vsd->snap_comp);
	INIT_LIST_HEAD(&vsd->queue_head);
	INIT_LIST_HEAD(&vsd->free_head);
	INIT_LIST_HEAD(&vsd->busy_head);
	vsd->state = TX_ISP_MODULE_SLAKE;

	sd = &vsd->sd;
	if (tx_isp_subdev_init(pdev, sd, &vic_subdev_ops)) {
		ISP_ERROR("Failed to init isp module(%d.%d)\n", desc->parentid, desc->unitid);
		kfree(vsd);
		return -ENOMEM;
	}
	private_platform_set_drvdata(pdev, &sd->module);
	tx_isp_set_subdev_debugops(sd, &isp_vic_frd_fops);
	tx_isp_set_subdevdata(sd, vsd);
	return 0;
}

static int __exit tx_isp_vic_remove(struct platform_device *pdev)
{
	struct tx_isp_module *module = private_platform_get_drvdata(pdev);
	struct tx_isp_subdev *sd = IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);

	private_platform_set_drvdata(pdev, NULL);
	tx_isp_subdev_deinit(sd);
	kfree(vsd);
	return 0;
}

struct platform_driver tx_isp_vic_driver = {
	.probe = tx_isp_vic_probe,
	.remove = __exit_p(tx_isp_vic_remove),
	.driver = {
		.name = TX_ISP_VIC_NAME,
		.owner = THIS_MODULE,
	},
};
