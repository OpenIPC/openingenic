/*
 * T41 VIC: takes the sensors' data from the CSI or the parallel port and
 * passes it to the ISP core, or to memory by its own DMA.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/err.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <txx-funcs.h>
#include "tx-isp-videobuf.h"
#include "tx-isp-frame-channel.h"
#include "tx-isp-vic.h"
#include "tx-isp-core.h"
#include "tiziano-core.h"
#include "tiziano-api.h"

#define vic_readl(vsd, reg)		tx_isp_sd_readl(&(vsd)->sd, reg)
#define vic_writel(vsd, reg, value)	tx_isp_sd_writel(&(vsd)->sd, reg, value)

static struct tx_isp_vic_device *dump_vsd;

static struct tx_isp_vic_device *sd_to_vic(struct tx_isp_subdev *sd)
{
	struct tx_isp_vic_device *vsd = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	return IS_ERR_OR_NULL(vsd) ? NULL : vsd;
}

static struct tx_isp_subdev *seq_to_subdev(struct seq_file *m)
{
	struct tx_isp_module *module = m->private;

	return IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
}

static unsigned int vic_resolution(struct tx_isp_vic_device *vsd, int vinum)
{
	return (vsd->vin[vinum].mbus.width << 16) | vsd->vin[vinum].mbus.height;
}

/* interrupt operations */
void tx_vic_enable_irq(int vic)
{
	struct tx_isp_vic_device *vsd = dump_vsd;
	struct tx_isp_irq_device *irq_dev;
	unsigned long flags = 0;

	if (IS_ERR_OR_NULL(vsd))
		return;
	irq_dev = &vsd->sd.irqdev;

	private_spin_lock_irqsave(&irq_dev->slock[vic], flags);
	if (irq_dev->enable_irq && !irq_dev->irq_enabled[vic]) {
		irq_dev->enable_irq(irq_dev, vic);
		vic_writel(vsd, vic * VIC_REG_STEP + VIC_INT_MASK, 0);
		vic_writel(vsd, vic * VIC_REG_STEP + VIC_INT_MASK2, 0);
		irq_dev->irq_enabled[vic] = 1;
	}
	private_spin_unlock_irqrestore(&irq_dev->slock[vic], flags);
}

void tx_vic_disable_irq(int vic)
{
	struct tx_isp_vic_device *vsd = dump_vsd;
	struct tx_isp_irq_device *irq_dev;
	unsigned long flags = 0;

	if (IS_ERR_OR_NULL(vsd))
		return;
	irq_dev = &vsd->sd.irqdev;

	private_spin_lock_irqsave(&irq_dev->slock[vic], flags);
	if (irq_dev->disable_irq && irq_dev->irq_enabled[vic]) {
		irq_dev->disable_irq(irq_dev, vic);
		irq_dev->irq_enabled[vic] = 0;
	}
	private_spin_unlock_irqrestore(&irq_dev->slock[vic], flags);
}

static void vic_set_mux(struct tx_isp_vic_device *vsd, unsigned int input)
{
	vic_writel(vsd, VIC_INPUT_MUX, vsd->mux | input);
	vic_writel(vsd, VIC_INPUT_MUX2, vsd->mux | input);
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

static int vic_start_mipi(struct tx_isp_vic_device *vsd, int vinum)
{
	struct tx_isp_mipi_bus *mipi = &vsd->vin[vinum].attr->mipi;
	struct vic_mipi_sensor_ctl *sc = &mipi->mipi_sc;
	unsigned int value;

	if (mipi->mode == SENSOR_MIPI_SONY_MODE)
		vic_writel(vsd, VIC_DB_CFG, DB_CFG_MIPI_SONY);
	else
		ISP_INFO("[ %s:%d ] sensor type is OTHER_MIPI!\n", __func__, __LINE__);
	vic_writel(vsd, VIC_FIFO_LEVEL, 0xa000a);

	/* a line in 32-bit words */
	value = vic_csi_fmt_bits(sc->sensor_csi_fmt) * mipi->image_twidth;
	vic_writel(vsd, MIPI_ALL_WIDTH_4BYTE, value / 32 + (value % 32 ? 1 : 0));

	vic_set_mux(vsd, INPUT_MUX_MIPI);
	vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_MIPI);
	vic_writel(vsd, VIC_IDI_TYPE, sc->sensor_csi_fmt);
	vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd, vinum));

	value = sc->hcrop_diff_en << 25 | sc->mipi_vcomp_en << 24 |
		sc->mipi_hcomp_en << 23 | sc->line_sync_mode << 22 |
		sc->work_start_flag << 20 | sc->data_type_en << 18 |
		sc->data_type_value << 12 | sc->del_start << 8 |
		sc->sensor_frame_mode << 4 | sc->sensor_fid_mode << 2 |
		sc->sensor_mode;
	vic_writel(vsd, MIPI_SENSOR_CTRL, value);

	vic_writel(vsd, MIPI_HCROP_CH0, mipi->image_twidth << 16 | sc->mipi_crop_start0x);
	vic_writel(vsd, MIPI_HCROP_CH1, sc->mipi_crop_start1x);
	vic_writel(vsd, MIPI_HCROP_CH2, sc->mipi_crop_start2x);
	vic_writel(vsd, MIPI_HCROP_CH3, sc->mipi_crop_start3x);

	switch (sc->sensor_frame_mode) {
	case TX_SENSOR_DEFAULT_FRAME_MODE:
		vic_writel(vsd, VIC_WDR_CTRL1, 0x4440);
		vic_writel(vsd, VIC_WDR_CTRL0, 0x4404);
		break;
	case TX_SENSOR_WDR_2_FRAME_MODE:
		vic_writel(vsd, VIC_WDR_CTRL1, 0x4410);
		vic_writel(vsd, VIC_WDR_CTRL0, 0x4410);
		break;
	case TX_SENSOR_WDR_3_FRAME_MODE:
		vic_writel(vsd, VIC_WDR_CTRL1, 0x4420);
		vic_writel(vsd, VIC_WDR_CTRL0, 0x4420);
		break;
	default:
		ISP_ERROR("[ %s:%d ] Can not support this frame mode!!!\n", __func__, __LINE__);
		break;
	}
	vic_writel(vsd, VIC_WDR_CTRL2, 0x10);

	vic_writel(vsd, VIC_CONTROL, REG_ENABLE);
	vic_writel(vsd, VIC_CONTROL, VIC_RESET);
	vic_writel(vsd, VIC_FRAME_MODE, sc->sensor_frame_mode << 4 | sc->sensor_mode);

	vic_writel(vsd, MIPI_VCROP_DEL01, sc->mipi_crop_start1y << 16 | sc->mipi_crop_start0y);
	vic_writel(vsd, MIPI_VCROP_DEL23, sc->mipi_crop_start3y << 16 | sc->mipi_crop_start2y);
	vic_writel(vsd, VIC_CONTROL, VIC_START);
	return 0;
}

static void vic_start_bt(struct tx_isp_vic_device *vsd)
{
	vic_writel(vsd, VIC_CONTROL, REG_ENABLE);
	ISP_INFO("[ %s:%d ] VIC_CTRL : %08x\n", __func__, __LINE__,
		 vic_readl(vsd, VIC_CONTROL));
	vic_writel(vsd, VIC_CONTROL, VIC_START);
}

static int vic_start_bt1120(struct tx_isp_vic_device *vsd, int vinum)
{
	ISP_INFO("[ %s:%d ] sensor type is BT1120!\n", __func__, __LINE__);
	vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_BT1120);
	if (vsd->vin[vinum].attr->bt1120.gpio != SENSOR_BT_8BIT) {
		ISP_INFO("[ %s:%d ] not support the gpio mode!\n", __func__, __LINE__);
		return -1;
	}
	vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd, vinum));
	vic_writel(vsd, VIC_DB_CFG, DB_CFG_BT1120);
	vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING, vsd->vin[vinum].mbus.width << 1);
	vic_writel(vsd, VIC_FIFO_LEVEL, 0x100010);
	vic_writel(vsd, VIC_WDR_CTRL1, 0x4404);
	vic_start_bt(vsd);
	return 0;
}

static int vic_start_bt656(struct tx_isp_vic_device *vsd, int vinum)
{
	ISP_INFO("[ %s:%d ] sensor type is BT656!\n", __func__, __LINE__);
	vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_BT656);
	if (vsd->vin[vinum].attr->bt656bus.gpio != SENSOR_BT_8BIT) {
		ISP_INFO("[ %s:%d ] not support the gpio mode!\n", __func__, __LINE__);
		return -1;
	}
	vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd, vinum));
	vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_BT656);
	vic_writel(vsd, VIC_DB_CFG, DB_CFG_BT656);
	vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING, vsd->vin[vinum].mbus.width << 1);
	vic_writel(vsd, VIC_FIFO_LEVEL, 0x100010);
	vic_writel(vsd, VIC_WDR_CTRL1, 0x4404);
	vic_writel(vsd, VIC_BT656_CTRL0, 0x200);
	vic_writel(vsd, VIC_BT656_CTRL1, 0x200);
	vic_start_bt(vsd);
	return 0;
}

static int vic_start_bt601(struct tx_isp_vic_device *vsd, int vinum)
{
	unsigned int cfg;

	ISP_INFO("[ %s:%d ] sensor type is BT601!\n", __func__, __LINE__);
	vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_BT601);
	switch (vsd->vin[vinum].attr->bt601bus.gpio) {
	case SENSOR_BT_8BIT:
		cfg = DB_CFG_BT601_8BIT;
		break;
	case SENSOR_BT_16BIT:
		cfg = DB_CFG_BT601_16BIT;
		break;
	default:
		ISP_INFO("[ %s:%d ] not support the gpio mode!\n", __func__, __LINE__);
		return -1;
	}
	vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd, vinum));
	vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_BT601);
	vic_writel(vsd, VIC_DB_CFG, cfg);
	vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING, vsd->vin[vinum].mbus.width << 1 | 0x100000);
	vic_writel(vsd, VIC_INPUT_VSYNC_BLANKING, 0x30);
	vic_writel(vsd, VIC_BT601_TIMING0, 0x1b8);
	vic_writel(vsd, VIC_BT601_TIMING1, 0x1402d0);
	vic_writel(vsd, VIC_BT601_TIMING2, 0x50014);
	vic_writel(vsd, VIC_BT601_TIMING3, 0x2d00014);
	vic_writel(vsd, VIC_FRAME_MODE, 0);
	vic_writel(vsd, VIC_FIFO_LEVEL, 0x100010);
	vic_writel(vsd, VIC_WDR_CTRL1, 0x4404);
	vic_start_bt(vsd);
	return 0;
}

/* the VIC_DB_CFG data type, or -1 */
static int vic_dvp_data_type(struct tx_isp_vic_device *vsd, int vinum)
{
	struct tx_isp_dvp_bus *dvp = &vsd->vin[vinum].attr->dvp;
	int sony = dvp->mode == SENSOR_DVP_SONY_MODE ? DVP_SONY_MODE : 0;

	switch (vsd->vin[vinum].mbus.code) {
	case TISP_VI_FMT_SBGGR8_1X8 ... TISP_VI_FMT_SRGGB8_1X8:
	case TISP_VI_FMT_SRGIB8_1X8 ... TISP_VI_FMT_SIGGB8_1X8:
		if (dvp->gpio == DVP_PA_LOW_8BIT)
			return DVP_RAW8;
		if (dvp->gpio == DVP_PA_HIGH_8BIT)
			return DVP_RAW8 | DVP_RAW_ALIG;
		ISP_WARNING("[ %s:%d ] VIC failed to config DVP mode!(8bits-sensor)\n", __func__, __LINE__);
		return -1;
	case TISP_VI_FMT_SBGGR10_1X10 ... TISP_VI_FMT_SRGGB10_1X10:
	case TISP_VI_FMT_SRGIB10_1X10 ... TISP_VI_FMT_SIGGB10_1X10:
		if (dvp->gpio == DVP_PA_LOW_10BIT)
			return DVP_RAW10 | sony;
		if (dvp->gpio == DVP_PA_HIGH_10BIT)
			return DVP_RAW10 | DVP_RAW_ALIG | sony;
		ISP_WARNING("[ %s:%d ] VIC failed to config DVP %smode!(10bits-sensor)\n",
			    __func__, __LINE__, sony ? "SONY " : "");
		return -1;
	case TISP_VI_FMT_SBGGR12_1X12 ... TISP_VI_FMT_SRGGB12_1X12:
	case TISP_VI_FMT_SRGIB12_1X12 ... TISP_VI_FMT_SIGGB12_1X12:
		return DVP_RAW12 | sony;
	case TISP_VI_FMT_UYVY8_2X8 ... TISP_VI_FMT_YVYU8_2X8:
		return DVP_YUV422_8BIT;
	default:
		ISP_WARNING("[ %s:%d ] VIC do not support this format %d\n",
			    __func__, __LINE__, vsd->vin[vinum].mbus.code);
		return -1;
	}
}

static int vic_start_dvp(struct tx_isp_vic_device *vsd, int vinum)
{
	struct tx_isp_dvp_bus *dvp = &vsd->vin[vinum].attr->dvp;
	struct tisp_mbus_framefmt *mbus = &vsd->vin[vinum].mbus;
	unsigned int cfg;
	int type;

	ISP_INFO("%s:%d, vic dvp interface\n", __func__, __LINE__);
	vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_DVP);
	vic_set_mux(vsd, INPUT_MUX_PARALLEL);

	/* a bad format is reported, and the port still started, as raw8 */
	type = vic_dvp_data_type(vsd, vinum);
	cfg = type < 0 ? DVP_RAW8 : type;
	if (dvp->polar.hsync_polar == DVP_POLARITY_LOW)
		cfg |= HSYN_POLAR;
	if (dvp->polar.vsync_polar == DVP_POLARITY_LOW)
		cfg |= VSYN_POLAR;

	if (dvp->blanking.hblanking)
		vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING,
				  (dvp->blanking.hblanking << 16) + mbus->width);
	if (dvp->blanking.vblanking)
		vic_writel(vsd, VIC_INPUT_VSYNC_BLANKING, dvp->blanking.vblanking);
	vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING, (dvp->blanking.hblanking << 16) + mbus->width);
	vic_writel(vsd, VIC_DB_CFG, dvp->dvp_hcomp_en << DVP_HCOMP_EN | cfg);
	vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd, vinum));

	vic_writel(vsd, VIC_CONTROL, REG_ENABLE);
	vic_writel(vsd, VIC_CONTROL, VIC_RESET);
	vic_writel(vsd, VIC_CONTROL, VIC_START);
	vic_writel(vsd, VIC_FIFO_LEVEL, 0x100010);
	vic_writel(vsd, VIC_WDR_CTRL1, 0x4210);
	vic_writel(vsd, VIC_WDR_CTRL2, 0x10);
	vic_writel(vsd, VIC_WDR_CTRL3, 0);
	return type < 0 ? -1 : 0;
}

static int tx_isp_vic_start(struct tx_isp_vic_device *vsd, int vinum)
{
	struct tx_isp_sensor_attribute *attr = vsd->vin[vinum].attr;
	int ret;

	/* a sensor that was not registered, or is gone */
	if (IS_ERR_OR_NULL(attr)) {
		ISP_ERROR("%s[%d] no sensor\n", __func__, __LINE__);
		return -EINVAL;
	}

	switch (attr->dbus_type) {
	case TX_SENSOR_DATA_INTERFACE_MIPI:
		ret = vic_start_mipi(vsd, vinum);
		break;
	case TX_SENSOR_DATA_INTERFACE_DVP:
		ret = vic_start_dvp(vsd, vinum);
		break;
	case TX_SENSOR_DATA_INTERFACE_BT601:
		ret = vic_start_bt601(vsd, vinum);
		if (ret)
			return ret;
		break;
	case TX_SENSOR_DATA_INTERFACE_BT656:
		ret = vic_start_bt656(vsd, vinum);
		if (ret)
			return ret;
		break;
	case TX_SENSOR_DATA_INTERFACE_BT1120:
		ret = vic_start_bt1120(vsd, vinum);
		if (ret)
			return ret;
		break;
	case TX_SENSOR_DATA_INTERFACE_LVDS:
		ret = 0;
		break;
	default:
		ISP_WARNING("[ %s:%d ] do not support this interface\n", __func__, __LINE__);
		return -1;
	}

	if (attr->data_type == TX_SENSOR_DATA_TYPE_LINEAR)
		ISP_INFO("[ %s:%d ] linear mode\n", __func__, __LINE__);
	return ret;
}

/*
 * A frame channel gets the sensor's frames as they are, without the ISP core.
 * A buffer waits on queue_head until one of the DMA's banks is free, then the
 * bank carries it on busy_head until the DMA has filled it.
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

static struct vic_dma_chan *vic_pad_to_dma(struct tx_isp_vic_device *vsd, struct tx_isp_subdev_pad *pad)
{
	if (vsd->dma[0].valid && pad->index == vsd->dma[0].pad_index)
		return &vsd->dma[0];
	return &vsd->dma[1];
}

/*
 * A bank for the oldest buffer; both lists have one. The original's interrupt
 * kept the chroma address of the bank's last buffer.
 */
static struct vic_pipo_buffer *vic_dma_fill_bank(struct tx_isp_vic_device *vsd, struct vic_dma_chan *dma)
{
	const struct tisp_mbus_framefmt *mbus = &vsd->vin[0].mbus;
	struct vic_pipo_buffer *next = pop_buffer_fifo(&dma->queue_head);
	struct vic_pipo_buffer *bank = pop_buffer_fifo(&dma->free_head);

	bank->addr = next->addr;
	bank->uv_addr = bank->addr + ALIGN(mbus->height, 16) * mbus->width;
	return bank;
}

static void vic_dma_set_bank(struct tx_isp_vic_device *vsd, struct vic_dma_chan *dma,
			     unsigned int id, unsigned int addr, unsigned int uv_addr)
{
	if (dma->index == 0) {
		vic_writel(vsd, VIC_DMA_Y_BUF(id), addr);
		vic_writel(vsd, VIC_DMA_UV_BUF(id), uv_addr);
	} else {
		vic_writel(vsd, VIC_DMA_CH1_Y_BUF(id), addr);
		vic_writel(vsd, VIC_DMA_CH1_UV_BUF(id), uv_addr);
	}
}

/* which virtual channel a DMA channel takes, 4: none */
static unsigned int vic_dma_route(unsigned int value, unsigned int ch, unsigned int vc)
{
	return (value & ~(0xf << (ch * 4))) | vc << (ch * 4);
}

static int vic_frame_channel_get_fmt(void *handle, void *data)
{
	struct tx_isp_subdev_pad *pad = handle;
	struct frame_image_format *fmt = data;
	struct frame_image_format sync = *fmt;
	int index = pad->index;
	struct {
		int *index;
		struct frame_image_format *fmt;
	} arg = { &index, &sync };

	if (dump_vsd)
		tx_isp_call_subdev_notify(&dump_vsd->sd, TX_ISP_EVENT_SYNC_FRAME_FORMAT, &arg);
	fmt->crop_enable = false;
	fmt->scaler_enable = false;
	fmt->pix.width = sync.pix.width;
	fmt->pix.height = sync.pix.height;
	fmt->pix.sizeimage = sync.pix.sizeimage;
	return 0;
}

/* no buffers, and all banks free, in the order that the DMA takes them after a reset */
static void vic_dma_empty(struct tx_isp_vic_device *vsd, struct vic_dma_chan *dma)
{
	struct vic_pipo_buffer *bank = vsd->dma_buf[dma->index];
	int i;

	INIT_LIST_HEAD(&dma->queue_head);
	INIT_LIST_HEAD(&dma->busy_head);
	INIT_LIST_HEAD(&dma->free_head);
	for (i = 0; i < VIC_DMA_BANKS; i++) {
		bank[i].bank_id = i;
		list_add_tail(&bank[i].entry, &dma->free_head);
	}
}

static int vic_frame_channel_set_fmt(void *handle, void *data)
{
	struct tx_isp_vic_device *vsd = dump_vsd;
	struct tx_isp_subdev_pad *pad = handle;
	struct frame_image_format *fmt = data;
	struct vic_dma_chan *dma;
	unsigned long flags = 0;
	int i;

	if (IS_ERR_OR_NULL(vsd))
		return -EINVAL;

	dma = vic_pad_to_dma(vsd, pad);
	private_spin_lock_irqsave(&dma->slock, flags);
	/* the original lost the queued buffers, and set the running DMA's addresses to 0 */
	if (dma->stream) {
		private_spin_unlock_irqrestore(&dma->slock, flags);
		return -EBUSY;
	}
	dma->pixelformat = fmt->pix.pixelformat;
	dma->pad = pad;
	vic_dma_empty(vsd, dma);
	for (i = 0; i < VIC_DMA_BANKS; i++)
		vic_dma_set_bank(vsd, dma, i, 0, 0);
	vic_writel(vsd, VIC_WDR_CTRL1,
		   vic_dma_route(vic_readl(vsd, VIC_WDR_CTRL1), dma->index, dma->vc_index));
	private_spin_unlock_irqrestore(&dma->slock, flags);
	return 0;
}

static int vic_frame_channel_streamon(void *handle)
{
	struct tx_isp_vic_device *vsd = dump_vsd;
	bool used[4] = { false };
	unsigned int fmt, stride, route;
	struct vic_dma_chan *dma;
	unsigned long flags = 0, dma_flags = 0;
	int i;

	if (IS_ERR_OR_NULL(vsd))
		return -EINVAL;

	dma = vic_pad_to_dma(vsd, handle);
	stride = vsd->vin[0].mbus.width;
	switch (dma->pixelformat) {
	case TISP_VO_FMT_YUV_SEMIPLANAR_420:
		fmt = 7;
		break;
	case TISP_VO_FMT_YVU_SEMIPLANAR_420:
		fmt = 6;
		break;
	case TISP_VO_FMT_RAW8_1X8:
		fmt = 1;
		break;
	case TISP_VO_FMT_RAW16_1X16:
		fmt = 0;
		stride <<= 1;
		break;
	default:
		ISP_ERROR("[error] [ %s:%d ] not support this format\n", __func__, __LINE__);
		return -1;
	}

	private_spin_lock_irqsave(&dma->slock, flags);
	if (dma->stream) {
		private_spin_unlock_irqrestore(&dma->slock, flags);
		return 0;
	}
	private_spin_lock_irqsave(&vsd->slock, dma_flags);
	vic_writel(vsd, VIC_DMA_RESET, 1);
	vic_writel(vsd, VIC_DMA_RESOLUTION, vic_resolution(vsd, 0));
	vic_writel(vsd, VIC_DMA_Y_STRID, stride);
	vic_writel(vsd, VIC_DMA_UV_STRID, stride);
	vic_writel(vsd, VIC_DMA_CTRL, VIC_DMA_EN | fmt);
	if (dma->streamon) {
		/* the DMA's channels without a user take nothing */
		route = vic_readl(vsd, VIC_WDR_CTRL1);
		for (i = 0; i < VIC_DMA_CHANS; i++)
			if (vsd->dma[i].pad)
				used[vsd->dma[i].index] = true;
		for (i = 0; i < ARRAY_SIZE(used); i++)
			if (!used[i])
				route = vic_dma_route(route, i, 4);
		vic_writel(vsd, VIC_WDR_CTRL1, route);
		for (i = 0; i < dma->busy_count; i++)
			vic_writel(vsd, VIC_DMA_BUF_ADD, 1);
		dma->busy_count = -1;	/* as it always was, see vic_dma_chan_irq() */
	}
	dma->stream = 1;
	private_spin_unlock_irqrestore(&vsd->slock, dma_flags);
	private_spin_unlock_irqrestore(&dma->slock, flags);
	return 0;
}

static int vic_frame_channel_streamoff(void *handle)
{
	struct tx_isp_vic_device *vsd = dump_vsd;
	struct vic_dma_chan *dma;
	unsigned long flags = 0, dma_flags = 0;

	if (IS_ERR_OR_NULL(vsd))
		return -EINVAL;
	dma = vic_pad_to_dma(vsd, handle);
	private_spin_lock_irqsave(&dma->slock, flags);
	private_spin_lock_irqsave(&vsd->slock, dma_flags);
	/* oddity: this stops the other DMA channel, too */
	vic_writel(vsd, VIC_DMA_CTRL, 0);
	dma->stream = 0;
	private_spin_unlock_irqrestore(&vsd->slock, dma_flags);
	private_spin_unlock_irqrestore(&dma->slock, flags);
	return 0;
}

static int vic_frame_channel_qbuf(void *handle, void *data)
{
	struct tx_isp_vic_device *vsd = dump_vsd;
	struct vic_pipo_buffer *buf = data, *bank;
	struct vic_dma_chan *dma;
	unsigned long flags = 0;

	if (IS_ERR_OR_NULL(vsd) || IS_ERR_OR_NULL(buf))
		return -EINVAL;

	dma = vic_pad_to_dma(vsd, handle);

	private_spin_lock_irqsave(&dma->slock, flags);
	list_add_tail(&buf->entry, &dma->queue_head);
	if (list_empty(&dma->free_head)) {
		ISP_INFO("bank no free\n");
	} else if (list_empty(&dma->queue_head)) {
		ISP_INFO("qbuffer null\n");
	} else {
		bank = vic_dma_fill_bank(vsd, dma);
		vic_dma_set_bank(vsd, dma, bank->bank_id, bank->addr, bank->uv_addr);
		if (dma->streamon)
			vic_writel(vsd, VIC_DMA_BUF_ADD, 1);
		list_add_tail(&bank->entry, &dma->busy_head);
		dma->busy_count++;
		container_of(data, struct frame_channel_video_buffer, buf)->vb.qcnt++;
	}
	private_spin_unlock_irqrestore(&dma->slock, flags);
	return 0;
}

static int vic_frame_channel_reqbufs(void *handle, void *data)
{
	return 0;
}

/*
 * The DMA forgets its buffers, as at the start of a stream; with dma->slock.
 * Control and reset are for both channels: not while the other one streams, or
 * "snapraw" has the DMA.
 */
static void vic_dma_stop(struct tx_isp_vic_device *vsd, struct vic_dma_chan *dma)
{
	unsigned long flags = 0;
	int i;

	private_spin_lock_irqsave(&vsd->slock, flags);
	dma->stream = 0;
	for (i = 0; i < VIC_DMA_CHANS; i++)
		if (vsd->dma[i].stream)
			break;
	if (i == VIC_DMA_CHANS && !ACCESS_ONCE(vic_mdma_bypass_onoff)) {
		vic_writel(vsd, VIC_DMA_CTRL, 0);
		vic_writel(vsd, VIC_DMA_RESET, 1);
	}
	private_spin_unlock_irqrestore(&vsd->slock, flags);
}

/* The channel's buffers may be freed or queued again after this. It can sleep. */
static int vic_frame_channel_freebufs(void *handle, void *data)
{
	struct tx_isp_vic_device *vsd = dump_vsd;
	struct vic_dma_chan *dma;
	unsigned long flags = 0;

	if (IS_ERR_OR_NULL(vsd))
		return -EINVAL;
	dma = vic_pad_to_dma(vsd, handle);
	/* the lists are there since the format was set */
	if (IS_ERR_OR_NULL(dma->pad))
		return -EINVAL;

	private_spin_lock_irqsave(&dma->slock, flags);
	/* the interrupt on the other CPU may have buffers in its hands */
	while (vsd->giving[dma - vsd->dma]) {
		private_spin_unlock_irqrestore(&dma->slock, flags);
		private_msleep(1);
		private_spin_lock_irqsave(&dma->slock, flags);
	}
	/* it is off already, unless frames were missing; the original let it run */
	if (dma->stream || !list_empty(&dma->busy_head))
		vic_dma_stop(vsd, dma);
	/*
	 * The original left the unfinished banks on busy_head, and the others in
	 * the order they were done. The next stream resets the DMA, which then
	 * begins with bank 0: without a new format it wrote to cancelled buffers.
	 */
	vic_dma_empty(vsd, dma);
	dma->busy_count = 0;
	private_spin_unlock_irqrestore(&dma->slock, flags);
	return 0;
}

static const struct tx_isp_internal_input vic_dma_input = {
	.get_fmt = vic_frame_channel_get_fmt,
	.set_fmt = vic_frame_channel_set_fmt,
	.streamon = vic_frame_channel_streamon,
	.streamoff = vic_frame_channel_streamoff,
	.qbuf = vic_frame_channel_qbuf,
	.reqbufs = vic_frame_channel_reqbufs,
	.freebufs = vic_frame_channel_freebufs,
};

/* the oldest bank is done: it is free again, *@done keeps what it carried */
static bool vic_dma_bank_done(struct vic_dma_chan *dma, struct vic_pipo_buffer *done)
{
	struct vic_pipo_buffer *bank = pop_buffer_fifo(&dma->busy_head);

	if (!bank)
		return false;
	dma->busy_count--;
	*done = *bank;
	list_add_tail(&bank->entry, &dma->free_head);
	return true;
}

/*
 * dma->slock guards the channel's lists, count and bank registers against the
 * other CPU's calls. It is not held while the frame channel gets its buffers:
 * that takes its own lock, and the two are never held together. Every bank is
 * on a list whenever the lock is free, so the calls find all of them; the copies
 * in the interrupt's hands are counted in giving, which freebufs waits for.
 * vsd->slock, for what both channels use, is taken inside dma->slock.
 */
static void vic_dma_chan_irq(struct tx_isp_vic_device *vsd, struct vic_dma_chan *dma, int ch)
{
	struct vic_pipo_buffer done[VIC_DMA_BANKS], *bank;
	unsigned long flags = 0;
	unsigned int addr;
	bool lost = false;
	int i, num, count = 0;

	private_spin_lock_irqsave(&dma->slock, flags);
	if (!dma->stream)
		goto unlock;

	addr = vic_readl(vsd, dma->index ? VIC_DMA_CH1_DONE_ADDR : VIC_DMA_DONE_ADDR);
	if (!vic_dma_bank_done(dma, &done[0])) {
		ISP_INFO("busy_buf null; busy_buf_count= %d\n", dma->busy_count);
		goto unlock;
	}
	count = 1;

	/* if interrupts were lost, catch up to the bank that is done */
	num = dma->busy_count;
	for (i = 0; done[count - 1].addr != addr; i++) {
		/* the count can differ from the list's length, see streamon */
		if (i == num || list_empty(&dma->busy_head)) {
			lost = true;
			break;
		}
		vic_dma_bank_done(dma, &done[count++]);
	}
	vsd->giving[ch]++;
	private_spin_unlock_irqrestore(&dma->slock, flags);

	for (i = 0; i < count; i++) {
		if (i)
			ISP_WARNING("[%s %d]; bank_addr:0x%x; buf_addr:0x%x\n", __func__, __LINE__,
				    addr, done[i].addr);
		tx_isp_send_event_to_remote(dma->pad, TX_ISP_EVENT_FRAME_CHAN_DQUEUE_BUFFER, &done[i]);
	}
	if (lost) {
		for (i = count - 1; i < num; i++)	/* the count says more than there are */
			ISP_WARNING("[%s %d], i=%d ;num = %d;busy_buf_count %d\n",
				    __func__, __LINE__, i, num, dma->busy_count);
		ISP_ERROR("[%s,%d] ; vic dma addrrss error, ch:%d !!!\n", __func__, __LINE__, ch);
		ISP_ERROR("VIC_ADDR_DMA_CONFIGURE(0) : 0x%x\n", vic_readl(vsd, VIC_DMA_CTRL));
	}

	/* the lists as they are now: buffers may have come, the stream may be off */
	private_spin_lock_irqsave(&dma->slock, flags);
	if (!lost && !list_empty(&dma->free_head) && !list_empty(&dma->queue_head)) {
		bank = vic_dma_fill_bank(vsd, dma);
		list_add_tail(&bank->entry, &dma->busy_head);
		dma->busy_count++;
		vic_dma_set_bank(vsd, dma, bank->bank_id, bank->addr, bank->uv_addr);
		vic_writel(vsd, VIC_DMA_BUF_ADD, 1);
	}
	vsd->giving[ch]--;
unlock:
	private_spin_unlock_irqrestore(&dma->slock, flags);
}

/* "snapraw": the frames to go and the bank the DMA writes, by channel */
int vic_mdma_ch0_set_buff_index;
int vic_mdma_ch1_set_buff_index;
int vic_mdma_ch0_sub_get_num;
int vic_mdma_ch1_sub_get_num;
int vic_mdma_bypass_onoff;

/* the DMA goes round its five banks, each a frame past the last */
static void vic_snap_next_bank(struct tx_isp_vic_device *vsd, int *bank, unsigned int size)
{
	unsigned int addr = vic_readl(vsd, VIC_DMA_Y_BUF(*bank));

	*bank = (*bank + 1U) % VIC_DMA_BANKS;
	vic_writel(vsd, VIC_DMA_Y_BUF(*bank), addr + size);
}

static void vic_snap_irq(struct tx_isp_vic_device *vsd, int vinum, int ch)
{
	struct tisp_mbus_framefmt *mbus = &vsd->vin[vinum].mbus;
	unsigned int size = mbus->width * mbus->height * 2;
	unsigned int value;

	if (!vic_mdma_bypass_onoff)
		return;

	if (ch == 0) {
		if (vic_mdma_ch0_sub_get_num) {
			vic_snap_next_bank(vsd, &vic_mdma_ch0_set_buff_index, size);
			vic_mdma_ch0_sub_get_num--;
			/* the DMA counts its frames down, from VIC_DMA_MAX_NUM at most */
			if (vic_mdma_ch0_sub_get_num == VIC_DMA_MAX_NUM - 1) {
				value = vic_readl(vsd, VIC_DMA_CTRL) & ~VIC_DMA_BUF_NUM_MASK;
				vic_writel(vsd, VIC_DMA_CTRL,
						  value | VIC_DMA_BUF_NUM(VIC_DMA_MAX_NUM - 1));
			}
		}
	} else if (ch == 1 && vic_mdma_ch1_sub_get_num) {
		/* channel 1's own banks are not used, these are channel 0's */
		vic_snap_next_bank(vsd, &vic_mdma_ch1_set_buff_index, size);
		vic_mdma_ch1_sub_get_num--;
	}

	if (!vic_mdma_ch0_sub_get_num && !vic_mdma_ch1_sub_get_num) {
		ISP_WARNING("Info[VIC0_MDAM_IRQ] : channel[%d] frame done\n", ch);
		private_complete(&vsd->snap_comp);
	}
}

static void vic_mdma_irq_function(struct tx_isp_vic_device *vsd, int vinum, int ch)
{
	if (vsd->dma[ch].pad)
		vic_dma_chan_irq(vsd, &vsd->dma[ch], ch);
	else
		vic_snap_irq(vsd, vinum, ch);
}

/* the counters of /proc/jz/isp/isp-w02 */
static unsigned int vic_err[VIC_ERR_NUM];

/* from VIC_INT_ERR_SHIFT on */
static const struct {
	unsigned int index;
	const char *msg;
} vic_int_errs[] = {
	{ VIC_ERR_FRAME_ASFIFO, "frame asfifo ovf!!!!!" },
	{ VIC_ERR_HOR_CH0, NULL },
	{ VIC_ERR_OTHER, "hor err ch1 !!!!!" },
	{ VIC_ERR_OTHER, "hor err ch2 !!!!!" },
	{ VIC_ERR_OTHER, "hor err ch3 !!!!!" },
	{ VIC_ERR_VER_CH0, "ver err ch0 !!!!!" },
	{ VIC_ERR_OTHER, "ver err ch1 !!!!!" },
	{ VIC_ERR_OTHER, "ver err ch2 !!!!!" },
	{ VIC_ERR_OTHER, "ver err ch3 !!!!!" },
	{ VIC_ERR_HVF, "hvf err !!!!!" },
	{ VIC_ERR_DVP_HCOMP, "dvp hcomp err!!!!" },
	{ VIC_ERR_DMA_SYFIFO, "dma syfifo ovf!!!" },
	{ VIC_ERR_CONTROL_LIMIT, "control limit err!!!" },
	{ VIC_ERR_IMAGE_SYFIFO, "image syfifo ovf !!!" },
	{ VIC_ERR_MIPI_FID_ASFIFO, "mipi fid asfifo ovf!!!" },
	{ VIC_ERR_MIPI_CH0_HCOMP, "mipi ch0 hcomp err !!!" },
	{ VIC_ERR_OTHER, "mipi ch1 hcomp err !!!" },
	{ VIC_ERR_OTHER, "mipi ch2 hcomp err !!!" },
	{ VIC_ERR_OTHER, "mipi ch3 hcomp err !!!" },
	{ VIC_ERR_MIPI_CH0_VCOMP, "mipi ch0 vcomp err !!!" },
	{ VIC_ERR_OTHER, "mipi ch1 vcomp err !!!" },
	{ VIC_ERR_OTHER, "mipi ch2 vcomp err !!!" },
	{ VIC_ERR_OTHER, "mipi ch3 vcomp err !!!" },
};

static void vic_error_irq(struct tx_isp_vic_device *vsd, unsigned int pending)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(vic_int_errs); i++) {
		if (!(pending & (1U << (VIC_INT_ERR_SHIFT + i))))
			continue;
		vic_err[vic_int_errs[i].index]++;
		if (vic_int_errs[i].msg)
			ISP_WARNING("Err [VIC_INT] : %s\n", vic_int_errs[i].msg);
		else
			ISP_WARNING("Err [VIC_INT] : hor err ch0 !!!!! 0x3a8 = 0x%08x\n",
				    vic_readl(vsd, VIC_HOR_ERR_INFO));
	}
	ISP_WARNING("Err [VIC_INT] : reset start !!!\n");
	vic_writel(vsd, VIC_CONTROL, VIC_START | VIC_RESET);
}

static irqreturn_t isp_vic_interrupt_service_routine(struct tx_isp_subdev *sd, u32 irq, bool *handled)
{
	struct tx_isp_vic_device *vsd;
	unsigned int pending, pending2;

	if (sd->irqdev.irq[0] != irq)
		return IRQ_NONE;
	vsd = sd_to_vic(sd);
	if (!vsd)
		return IRQ_HANDLED;

	pending = ~vic_readl(vsd, VIC_INT_MASK) & vic_readl(vsd, VIC_INT_STA);
	pending2 = ~vic_readl(vsd, VIC_INT_MASK2) & vic_readl(vsd, VIC_INT_STA2);
	vic_writel(vsd, VIC_INT_CLR, pending);
	vic_writel(vsd, VIC_INT_CLR2, pending2);

	if (pending & VIC_INT_FRAME_DONE) {
		vsd->frame_done++;
		if (globe_wait_attr.vic_completion == 1)
			private_complete(&globe_wait_attr.comp);
	}
	/* the parameters that change with the frame are set at its start */
	if (pending & VIC_INT_FRAME_START)
		schedule_work(&main_fs_work);
	if (pending & VIC_INT_FRAME_DONE_CH1)
		vsd->frame_done_ch1++;
	if (pending & VIC_INT_FRAME_DONE_CH2)
		vsd->frame_done_ch2++;
	if (pending & VIC_INT_FRAME_DONE_CH3)
		vsd->frame_done_ch3++;
	if (pending >> VIC_INT_ERR_SHIFT)
		vic_error_irq(vsd, pending);

	if (pending2 & VIC_INT2_DMA_CH0) {
		vsd->dma_done[0]++;
		vic_mdma_irq_function(vsd, 0, 0);
	}
	if (pending2 & VIC_INT2_DMA_CH1) {
		vsd->dma_done[1]++;
		vic_mdma_irq_function(vsd, 0, 1);
	}
	if (pending2 & VIC_INT2_ARB_OVF)
		ISP_WARNING("Err [VIC_INT] : dma arb trans done ovf!!!\n");
	if (pending2 & VIC_INT2_CHID_OVF) {
		vic_err[VIC_ERR_DMA_CHID]++;
		ISP_WARNING("Err [VIC_INT] : dma chid ovf  !!!\n");
	}
	return IRQ_HANDLED;
}

static int vic_sensor_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	struct tx_isp_initarg *init = arg;

	if (!vsd)
		return 0;

	switch (cmd) {
	case TX_ISP_EVENT_SENSOR_WDR:
		return init->vinum < VICNUM ? tx_isp_vic_start(vsd, init->vinum) : -EINVAL;
	case TX_ISP_EVENT_SENSOR_PREPARE_CHANGE:
		vic_writel(vsd, VIC_CONTROL, GLB_SAFE_RST);
		break;
	case TX_ISP_EVENT_SENSOR_FINISH_CHANGE:
		return tx_isp_vic_start(vsd, 0);
	case TX_ISP_EVENT_SENSOR_WDR_STOP:
		if (init->vinum >= VICNUM)
			break;
		vic_writel(vsd, init->vinum * VIC_REG_STEP + VIC_CONTROL, 0);
		vic_writel(vsd, init->vinum * VIC_REG_STEP + VIC_CONTROL, VIC_RESET);
		break;
	case TX_ISP_EVENT_BYPASS_MODE:
		vsd->bypass[0] = init->enable;
		break;
	default:
		break;
	}
	return 0;
}

static int vic_sensor_ops_sync_sensor_attr(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	struct tx_isp_video_in *vin = arg;
	int vinum;

	if (!vsd) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	if (vin) {
		vinum = vin->info->sensor_id;
		if (vinum >= VICNUM) {
			ISP_ERROR("The parameter is invalid!\n");
			return -EINVAL;
		}
		vsd->vin[vinum] = *vin;
		vsd->vin_valid[vinum] = 1;
	} else {
		memset(vsd->vin, 0, sizeof(vsd->vin));
	}
	return 0;
}

static int vic_core_ops_init(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_vic_device *vsd;

	if (IS_ERR_OR_NULL(sd)) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	if ((unsigned int)init->vinum >= VICNUM)	/* was not checked */
		return -EINVAL;
	vsd = tx_isp_get_subdevdata(sd);
	vsd->state[init->vinum] = init->enable ? TX_ISP_MODULE_INIT : TX_ISP_MODULE_DEINIT;
	return 0;
}

/* which of the core's channels take the VIC's frames; arg: an entry for each frame channel */
static int vic_set_internal_input(struct tx_isp_vic_device *vsd, struct tx_isp_internal_input_attr *attr)
{
	struct vic_dma_chan *dma;
	int i, ch;

	for (i = 0; i < VIC_INPUT_ATTRS; i++, attr++) {
		if (attr->ch < TX_ISP_INTERNAL_CHANNEL_VIC_DMA0 || attr->ch >= TX_ISP_INTERNAL_CHANNEL_VIC_BUTT)
			continue;
		ch = attr->ch - TX_ISP_INTERNAL_CHANNEL_VIC_DMA0;
		dma = &vsd->dma[ch];
		dma->vc_index = attr->vdma.vc_index;
		dma->index = ch;
		dma->pad_index = i;
		dma->streamon = attr->vdma.streamon;
		dma->valid = 1;
		ISP_INFO("[%s %d] chx:%d stream:%d\n", __func__, __LINE__, ch, attr->vdma.streamon);
	}
	return 0;
}

static int vic_get_internal_input(struct tx_isp_vic_device *vsd, struct tx_isp_internal_input_attr *attr)
{
	int i;

	for (i = 0; i < VIC_INPUT_ATTRS; i++, attr++)
		if (attr->ch >= TX_ISP_INTERNAL_CHANNEL_VIC_DMA0 && attr->ch < TX_ISP_INTERNAL_CHANNEL_VIC_BUTT)
			attr->vdma.vc_index = vsd->dma[attr->ch - TX_ISP_INTERNAL_CHANNEL_VIC_DMA0].vc_index;
	return 0;
}

static int vic_core_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	int ret = 0;

	switch (cmd) {
	case TX_ISP_EVENT_SYNC_SENSOR_ATTR:
		ret = tx_isp_subdev_call(sd, sensor, sync_sensor_attr, arg);
		break;
	case TX_ISP_EVENT_SUBDEV_INIT:
		ret = tx_isp_subdev_call(sd, core, init, arg);
		break;
	case TX_ISP_EVENT_ADD_INTERNAL_INPUT:
		/* arg: the core's table of all inputs */
		if (vsd)
			memcpy((struct tx_isp_internal_input *)arg + TX_ISP_INTERNAL_CHANNEL_VIC_DMA0,
			       vsd->input, sizeof(vsd->input));
		break;
	case TX_ISP_EVENT_SET_INTERNAL_INPUT:
		if (vsd)
			ret = vic_set_internal_input(vsd, arg);
		break;
	case TX_ISP_EVENT_GET_INTERNAL_INPUT:
		if (vsd)
			ret = vic_get_internal_input(vsd, arg);
		break;
	default:
		break;
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static int vic_core_s_stream(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	struct tx_isp_sensor_attribute *attr;
	int *state;
	int ret = 0;

	if (!vsd || (unsigned int)init->vinum >= VICNUM)	/* the number was not checked */
		return -EINVAL;

	state = &vsd->state[init->vinum];
	if (init->enable) {
		if (*state == TX_ISP_MODULE_RUNNING)
			return 0;
		tx_vic_enable_irq(0);
		ret = tx_isp_vic_start(vsd, init->vinum);
		attr = vsd->vin[init->vinum].attr;
		/*
		 * It counted as running when nothing was started, too, and the next
		 * try did nothing.  A DVP port runs also after a bad format.
		 */
		if (ret && (IS_ERR_OR_NULL(attr) ||
			    attr->dbus_type != TX_SENSOR_DATA_INTERFACE_DVP)) {
			tx_vic_disable_irq(0);
			return ret;
		}
		*state = TX_ISP_MODULE_RUNNING;
	} else if (*state == TX_ISP_MODULE_RUNNING) {
		tx_vic_disable_irq(0);
		*state = TX_ISP_MODULE_INIT;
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
	int i;

	if (!vsd)
		return -EINVAL;

	private_mutex_lock(&vsd->mlock);
	for (i = 0; i < VICNUM; i++)
		if (vsd->state[i] == TX_ISP_MODULE_SLAKE)
			vsd->state[i] = TX_ISP_MODULE_ACTIVATE;
	private_mutex_unlock(&vsd->mlock);
	return 0;
}

static int tx_isp_vic_slake_subdev(struct tx_isp_subdev *sd)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	struct tx_isp_initarg init;
	int i;

	if (!vsd)
		return -EINVAL;

	for (i = 0; i < VICNUM; i++) {
		init.enable = 0;
		init.vinum = i;
		if (vsd->state[i] == TX_ISP_MODULE_RUNNING)
			vic_core_s_stream(sd, &init);
		if (vsd->state[i] == TX_ISP_MODULE_INIT)
			vic_core_ops_init(sd, &init);

		private_mutex_lock(&vsd->mlock);
		if (vsd->state[i] == TX_ISP_MODULE_ACTIVATE)
			vsd->state[i] = TX_ISP_MODULE_SLAKE;
		private_mutex_unlock(&vsd->mlock);
	}
	return 0;
}

static int tx_isp_vic_suspend_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_initarg init = { .enable = 0, .vinum = 0 };

	if (!sd_to_vic(sd))
		return -EINVAL;
	vic_core_s_stream(sd, &init);
	ISP_INFO("[%s %d] Enter the suspend ... \n", __func__, __LINE__);
	return 0;
}

static int tx_isp_vic_resume_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_initarg init = { .enable = 1, .vinum = 0 };

	if (!sd_to_vic(sd))
		return -EINVAL;
	vic_core_s_stream(sd, &init);
	ISP_INFO("[%s %d] Enter the resume ... \n", __func__, __LINE__);
	return 0;
}

static struct tx_isp_subdev_internal_ops vic_subdev_internal_ops = {
	.activate_module = tx_isp_vic_activate_subdev,
	.slake_module = tx_isp_vic_slake_subdev,
	.suspend_module = tx_isp_vic_suspend_module,
	.resume_module = tx_isp_vic_resume_module,
};

static struct tx_isp_subdev_ops vic_subdev_ops = {
	.core = &vic_core_ops,
	.video = &vic_video_ops,
	.sensor = &vic_sensor_ops,
	.internal = &vic_subdev_internal_ops,
};

/*
 * Write @num frames to @addr on; @dual: each with its short exposure after it.
 * A bank is one frame past the last, or two with @dual; channel 1's always two.
 */
static void vic_mdma_enable(struct tx_isp_vic_device *vsd, int vinum, bool dual,
			    unsigned int num, unsigned int addr, unsigned char fmt)
{
	unsigned int stride = vsd->vin[vinum].mbus.width * (fmt == VIC_DMA_FMT_NV12 ? 1 : 2);
	unsigned int size = stride * vsd->vin[vinum].mbus.height;
	int i;

	vic_mdma_ch0_set_buff_index = VIC_DMA_BANKS - 1;
	vic_mdma_ch1_set_buff_index = VIC_DMA_BANKS - 1;
	vic_mdma_bypass_onoff = 1;
	vic_mdma_ch0_sub_get_num = num;
	if (dual)
		vic_mdma_ch1_sub_get_num = num;

	vic_writel(vsd, VIC_DMA_RESET, 1);
	vic_writel(vsd, VIC_DMA_RESOLUTION, vic_resolution(vsd, vinum));
	vic_writel(vsd, VIC_DMA_Y_STRID, stride);
	vic_writel(vsd, VIC_DMA_UV_STRID, stride);
	for (i = 0; i < VIC_DMA_BANKS; i++)
		vic_writel(vsd, VIC_DMA_Y_BUF(i), addr + size * (dual ? 2 * i : i));
	for (i = 0; i < VIC_DMA_BANKS; i++)
		vic_writel(vsd, VIC_DMA_CH1_Y_BUF(i), addr + size * (2 * i + 1));
	if (fmt == VIC_DMA_FMT_NV12)
		for (i = 0; i < VIC_DMA_BANKS; i++)
			vic_writel(vsd, VIC_DMA_UV_BUF(i), addr + size * (2 * i + 1));

	vic_writel(vsd, VIC_DMA_CTRL, VIC_DMA_EN |
		   VIC_DMA_BUF_NUM(min_t(unsigned int, num, VIC_DMA_MAX_NUM)) | fmt);
}

/* where "snapraw" puts the frames */
enum {
	SNAPRAW_KMALLOC,
	SNAPRAW_ISPMEM,
	SNAPRAW_MDNS,		/* the temporal denoise's buffer */
	SNAPRAW_MODE_NUM,
};

static unsigned int snapraw_mode = SNAPRAW_MDNS;

static char vic_dir_buf[64] = "/tmp";

static void vic_snap_free(struct tx_isp_vic_device *vsd)
{
	if (!vsd->snap_paddr)
		return;
	if (snapraw_mode == SNAPRAW_KMALLOC)
		private_kfree(vsd->snap_vaddr);
	else if (snapraw_mode == SNAPRAW_ISPMEM)
		isp_free_buffer(vsd->snap_paddr);
	vsd->snap_paddr = 0;
	vsd->snap_vaddr = NULL;
}

static void vic_save_file(struct tx_isp_vic_device *vsd, int index, const char *type,
			  size_t offset, size_t size)
{
	struct file *fd;
	mm_segment_t old_fs;
	char name[64];

	snprintf(name, sizeof(name), "%s/snap%d.%s", vic_dir_buf, index, type);
	fd = private_filp_open(name, O_CREAT | O_WRONLY | O_TRUNC, 0766);
	if (IS_ERR(fd)) {
		ISP_WARNING("Failed to open %s\n", name);
		return;
	}
	old_fs = private_get_fs();
	private_set_fs(KERNEL_DS);
	/* more than the cache holds: all of it */
	dma_cache_sync(NULL, vsd->snap_vaddr, 0x100000, DMA_BIDIRECTIONAL);
	private_vfs_write(fd, vsd->snap_vaddr + offset, size, &fd->f_pos);
	private_filp_close(fd, NULL);
	private_set_fs(old_fs);
}

/* a DMA that was given up must not write to memory that is free again */
static void vic_snap_stop(struct tx_isp_vic_device *vsd)
{
	unsigned int start = ACCESS_ONCE(vsd->frame_done);
	int i;

	vic_mdma_bypass_onoff = 0;
	vic_writel(vsd, VIC_DMA_CTRL, 0);
	for (i = 0; i < 50 && ACCESS_ONCE(vsd->frame_done) - start < 2; i++)
		msleep(10);
}

/* returns 0 if there is memory for the frames */
static int vic_snap_alloc(struct tx_isp_vic_device *vsd, struct seq_file *m, unsigned int total)
{
	int ret = 0;

	switch (snapraw_mode) {
	case SNAPRAW_KMALLOC:
		vsd->snap_vaddr = private_kmalloc(total, GFP_KERNEL);
		/* without memory there is nothing to do */
		vsd->snap_paddr = vsd->snap_vaddr ? virt_to_phys(vsd->snap_vaddr) : 0;
		ISP_INFO("Enter mode 0!!!\n");
		break;
	case SNAPRAW_ISPMEM:
		vsd->snap_paddr = isp_malloc_buffer(total);
		vsd->snap_vaddr = phys_to_virt(vsd->snap_paddr);
		ISP_INFO("Enter mode 1!!!\n");
		break;
	case SNAPRAW_MDNS:
		ret = tisp_mdns_addr_alloc(0, &vsd->snap_vaddr, &vsd->snap_paddr);
		if (ret)
			ISP_WARNING("Enter mode 2. snapraw error !!!\n");
		else
			ISP_INFO("Enter mode 2!!!\n");
		break;
	default:
		private_seq_printf(m, "snapraw mode error!\n");
		ret = -1;
		break;
	}
	return ret;
}

/*
 * Save @num of the sensor's frames, in WDR each with its short exposure.
 * Returns 0, or 1 if the write() ends at once with *result.
 */
static int vic_snapraw(struct tx_isp_vic_device *vsd, struct seq_file *m, unsigned int vinum,
		       unsigned int num, int *result)
{
	struct tisp_mbus_framefmt *mbus = &vsd->vin[0].mbus;
	struct tx_isp_sensor_attribute *attr;
	unsigned int size, stride, total, i;
	bool yuv, linear, dol;
	int pass;

	if (vinum >= VICNUM) {
		ISP_ERROR("[ %s:%d ] vinum %d is wrong!!!\n", __func__, __LINE__, vinum);
		*result = -1;
		return 1;
	}
	/* the sensor may go away while the frames are saved */
	tx_isp_stream_lock();
	attr = vsd->vin[0].attr;
	if (IS_ERR_OR_NULL(attr)) {
		tx_isp_stream_unlock();
		private_seq_printf(m, "The sensor is not registered!\n");
		*result = -EINVAL;
		return 1;
	}

	yuv = attr->mipi.mipi_sc.sensor_csi_fmt == TX_SENSOR_YUV422;
	linear = attr->data_type == TX_SENSOR_DATA_TYPE_LINEAR;
	/* DOL: the exposures one after the other, the second pass is for the long one */
	dol = attr->data_type == TX_SENSOR_DATA_TYPE_WDR_DOL;
	tx_isp_stream_unlock();
	stride = yuv ? mbus->width * 3 / 2 : mbus->width * 2;
	size = stride * mbus->height;
	if (!linear)
		num <<= 1;
	total = size * num;
	ISP_INFO("vinum is %d, width is %d, height is %d, imagesize is %d\n, snap num is %d, buf size is %d",
		 vinum, mbus->width, mbus->height, size, num, total);

	*result = 0;
	if (mbus->width > VIC_DMA_OUTPUT_MAX_WIDTH) {
		private_seq_printf(m, "Can't output the width(%d)!\n", mbus->width);
		return 1;
	}
	if (vsd->snap_paddr) {
		private_seq_printf(m, "The node is busy!\n");
		return 1;
	}
	if (size && num > INT_MAX / size) {
		*result = -ENOMEM;
		return 1;
	}
	*result = vic_snap_alloc(vsd, m, total);
	if (*result)
		return 1;
	/* the reserved memory is for one frame */
	if (snapraw_mode != SNAPRAW_KMALLOC)
		num = 1;

	ISP_INFO("func is %s,line is %d,snap paddr is 0x%x,imagesize is %d,width is %d,hegiht is %d\n",
		 __func__, __LINE__, vsd->snap_paddr, size, mbus->width, mbus->height);
	if (vsd->snap_paddr)
		dma_sync_single_for_device(NULL, vsd->snap_paddr, size * num, DMA_FROM_DEVICE);

	for (pass = vsd->snap_paddr ? (dol ? 1 : 0) : -1; pass >= 0; pass--) {
		if (dol)
			vic_writel(vsd, VIC_WDR_CTRL1, pass ? 0x4440 : 0x4441);
		vic_mdma_enable(vsd, 0, !yuv && !linear,
				num, vsd->snap_paddr, yuv ? VIC_DMA_FMT_NV12 : 0);
		/* what there is after this time is saved, whole or not */
		if (!private_wait_for_completion_timeout(&vsd->snap_comp, 20))
			vic_snap_stop(vsd);
		vic_mdma_bypass_onoff = 0;
		for (i = 0; i < num; i++)
			vic_save_file(vsd, yuv ? i : pass + i, yuv ? "nv12" : "raw", size * i, size);
	}
	if (snapraw_mode == SNAPRAW_MDNS) {
		if (dol)
			vic_writel(vsd, VIC_WDR_CTRL1, 0x4410);
		tisp_mdns_addr_free(0);
	}
	return 0;
}

static const char * const vic_help[] = {
	"\n\n",
	"help:\n",
	"\t cmd:\n",
	"\t\t snapraw\n",
	"\t\t\t use cmd \" snapraw\" you should set ispmem first!!!!!\n",
	"\t\t\t please use this cmd: \n\t\"echo snapraw savenum > /proc/jz/isp/isp-w02\"\n",
	"\t\t\t \"snapraw\"  is cmd; \n",
	"\t\t\t \"savenum\" is the num of you save raw picture.\n ",
	"\t\t saveraw\n",
	"\t\t\t please use this cmd: \n\t\"echo saveraw savenum > /proc/jz/isp/isp-w02\"\n",
	"\t\t\t \"saveraw\"  is cmd; \n",
	"\t\t\t \"savenum\" is the num of you save raw picture.\n ",
	"\n\n",
};

#define VIC_CMD_BUF_SIZE 32
static char vic_cmd_buf[VIC_CMD_BUF_SIZE];

static ssize_t isp_vic_cmd_set(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct seq_file *m = file->private_data;
	struct tx_isp_vic_device *vsd = sd_to_vic(seq_to_subdev(m));
	unsigned int vinum, num;
	char *buf = vic_cmd_buf;
	int ret = count, result, i;
	char *end = NULL;

	if (!vsd) {
		seq_printf(m, "Can't ops the node!\n");
		return m->count;
	}

	private_mutex_lock(&vsd->snap_mlock);
	/* with room for the end of the string */
	if (count >= VIC_CMD_BUF_SIZE) {
		buf = count < PAGE_SIZE ? private_kmalloc(count + 1, GFP_KERNEL) : NULL;
		if (!buf) {
			private_mutex_unlock(&vsd->snap_mlock);
			return -ENOMEM;
		}
	}
	if (private_copy_from_user(buf, buffer, count)) {
		ret = -EFAULT;
		goto out;
	}
	buf[count] = '\0';

	if (!strncmp(buf, "snapraw", sizeof("snapraw") - 1)) {
		vinum = 0;
		num = 0;
		if (count > sizeof("snapraw")) {
			vinum = simple_strtoull(buf + sizeof("snapraw"), &end, 0);
			if (*end)
				num = simple_strtoull(end + 1, NULL, 0);
		}
		if (vic_snapraw(vsd, m, vinum, num ? num : 1, &result)) {
			ret = result;
			goto out;
		}
	} else if (!strncmp(buf, "mode", sizeof("mode") - 1)) {
		snapraw_mode = count > sizeof("mode") ? simple_strtoull(buf + sizeof("mode"), NULL, 0) : 0;
		if (snapraw_mode >= SNAPRAW_MODE_NUM) {
			ISP_WARNING("Can not support this snapraw mode!!!");
			ret = -1;
			goto out;
		}
		ISP_INFO("snapraw mode set to %d\n", snapraw_mode);
	} else if (!strncmp(buf, "dir", sizeof("dir") - 1)) {
		if (count >= sizeof(vic_dir_buf) + sizeof("dir")) {
			ISP_WARNING("The directory name cannot exceed %d characters !!!\n",
				    (int)sizeof(vic_dir_buf));
			ret = -1;
			goto out;
		}
		memset(vic_dir_buf, 0, sizeof(vic_dir_buf));
		/* without the end of the line */
		if (count > sizeof("dir"))
			memcpy(vic_dir_buf, buf + sizeof("dir"), count - sizeof("dir") - 1);
		ISP_INFO("snapraw dir set to [%s]\n", vic_dir_buf);
	} else if (!strncmp(buf, "help", sizeof("help") - 1)) {
		for (i = 0; i < ARRAY_SIZE(vic_help); i++)
			ISP_WARNING("%s", vic_help[i]);
	}
	vic_snap_free(vsd);
out:
	if (buf != vic_cmd_buf)
		private_kfree(buf);
	private_mutex_unlock(&vsd->snap_mlock);
	return ret;
}

/* the input, the frames and DMA frames, and each error's count */
static int isp_vic_frd_show(struct seq_file *m, void *v)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(seq_to_subdev(m));
	int i;

	if (!vsd) {
		ISP_ERROR("The parameter is invalid!\n");
		return 0;
	}
	vsd->err_sum = 0;
	for (i = 0; i < VIC_ERR_NUM; i++)
		vsd->err_sum += vic_err[i];
	private_seq_printf(m, "vic index: %d  vic mux: 0x%x\n", vsd->vinum[0], vsd->mux);
	private_seq_printf(m, "(%d, %d, %d, %d), (%d, %d)\n", vsd->frame_done, vsd->frame_done_ch1,
			   vsd->frame_done_ch2, vsd->frame_done_ch3, vsd->dma_done[0], vsd->dma_done[1]);
	private_seq_printf(m, "%d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d\n", vsd->err_sum,
			   vic_err[0], vic_err[1], vic_err[2], vic_err[3], vic_err[4], vic_err[5],
			   vic_err[6], vic_err[7], vic_err[8], vic_err[9], vic_err[10], vic_err[11],
			   vic_err[12]);
	return 0;
}

static int dump_isp_vic_frd_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, isp_vic_frd_show, PDE_DATA(inode), 1024);
}

static struct file_operations isp_vic_frd_fops = {
	.owner = THIS_MODULE,
	.read = private_seq_read,
	.open = dump_isp_vic_frd_open,
	.llseek = private_seq_lseek,
	.release = private_single_release,
	.write = isp_vic_cmd_set,
};

static int tx_isp_vic_probe(struct platform_device *pdev)
{
	struct tx_isp_device_descriptor *desc = pdev->dev.platform_data;
	struct tx_isp_vic_device *vsd;
	struct tx_isp_subdev *sd;
	int i;

	vsd = private_kmalloc(sizeof(*vsd), GFP_KERNEL);
	if (!vsd) {
		ISP_ERROR("Failed to allocate vic device\n");
		return -1;
	}
	memset(vsd, 0, sizeof(*vsd));

	/* the interrupt can come as soon as the subdev is there */
	private_spin_lock_init(&vsd->slock);
	private_mutex_init(&vsd->mlock);
	private_mutex_init(&vsd->snap_mlock);
	private_init_completion(&vsd->snap_comp);
	for (i = 0; i < VICNUM; i++) {
		vsd->state[i] = TX_ISP_MODULE_SLAKE;
		vsd->vinum[i] = 4;
	}
	for (i = 0; i < VIC_DMA_CHANS; i++) {
		private_spin_lock_init(&vsd->dma[i].slock);
		vsd->input[i] = vic_dma_input;
	}

	sd = &vsd->sd;
	if (tx_isp_subdev_init(pdev, sd, &vic_subdev_ops)) {
		ISP_ERROR("Failed to init isp module(%d.%d)\n", desc->parentid, desc->unitid);
		private_kfree(vsd);
		return -ENOMEM;
	}
	private_platform_set_drvdata(pdev, &sd->module);
	tx_isp_set_subdev_debugops(sd, &isp_vic_frd_fops);
	tx_isp_set_subdevdata(sd, vsd);
	dump_vsd = vsd;
	return 0;
}

static int __exit tx_isp_vic_remove(struct platform_device *pdev)
{
	struct tx_isp_module *module = private_platform_get_drvdata(pdev);
	struct tx_isp_subdev *sd = IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);

	private_platform_set_drvdata(pdev, NULL);
	tx_isp_subdev_deinit(sd);
	dump_vsd = NULL;
	private_kfree(vsd);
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
