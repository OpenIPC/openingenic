/*
 * T40 VIC: takes the sensors' data from the CSI or the parallel port and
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

static bool vic_sensor_on_csi(struct tx_isp_vic_device *vsd, int vinum, int csi)
{
	struct tx_isp_sensor_attribute *attr = vsd->vin[vinum].attr;

	return attr->dbus_type == TX_SENSOR_DATA_INTERFACE_MIPI && attr->mipi.index == csi;
}

/*
 * The VIC that serves a sensor.  CSI 1 can only go to VIC 1, so a sensor there
 * changes places with the other one; the core still gets the main sensor on its
 * first input (mux 0) and the others on the second one (mux 2).
 */
static int tx_isp_vic_index_cal(struct tx_isp_vic_device *vsd, int vinum)
{
	unsigned int mux[VICNUM] = { 0 };
	int csi1_num = 0;
	int vic, i;

	for (i = 0; i < VICNUM; i++)
		if (vsd->vin_valid[i] == 1 && vsd->vin[i].attr && vic_sensor_on_csi(vsd, i, 1))
			csi1_num++;
	if (csi1_num > 1)
		ISP_ERROR("[ %s:%d ] Sensor data interface Error\n ", __func__, __LINE__);

	switch (vsd->dual.sensor_num) {
	case 1:
		vic = csi1_num ? 1 : 0;
		mux[vic] = vinum == vic ? 0 : 2;
		break;
	case 2:
		if (csi1_num)
			vic = vic_sensor_on_csi(vsd, vinum, 1) ? 1 : 0;
		else
			vic = vsd->vin[vinum].attr->dbus_type == TX_SENSOR_DATA_INTERFACE_MIPI ? 0 : 1;
		mux[vic] = vinum == vic ? 0 : 2;
		break;
	case 3:
		if (vic_sensor_on_csi(vsd, vinum, 0)) {
			vic = 0;
			mux[vic] = vinum == 0 ? 0 : 2;
		} else {
			vic = vinum;
		}
		break;
	default:
		ISP_ERROR("[ %s:%d ] Can not support this sensor num!!!\n", __func__, __LINE__);
		vic = 0;
		break;
	}

	vsd->vinum[vic] = vinum;
	vsd->mux[vic] = mux[vic];
	return vic;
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
		tx_isp_vic_writel(vsd, vic, VIC_INT_MASK, 0);
		tx_isp_vic_writel(vsd, vic, VIC_INT_MASK2, 0);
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

/* which input the VIC takes; a lone sensor's goes to both VICs of the core */
static void vic_set_mux(struct tx_isp_vic_device *vsd, int vic, unsigned int input)
{
	tx_isp_vic_writel(vsd, vic, VIC_INPUT_MUX, vsd->mux[vic] | input);
	if (vsd->dual.sensor_num == 1)
		tx_isp_vic_writel(vsd, vic ? 0 : 1, VIC_INPUT_MUX, vsd->mux[vic] | input);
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

static int vic_start_mipi(struct tx_isp_vic_device *vsd, int vinum, int vic)
{
	struct tx_isp_sensor_attribute *attr = vsd->vin[vinum].attr;
	struct tx_isp_mipi_bus *mipi = &attr->mipi;
	struct vic_mipi_sensor_ctl *sc = &mipi->mipi_sc;
	unsigned int value, rate;

	ISP_INFO("[ %s:%d ] Now enter into mipi!\n", __func__, __LINE__);
	if (mipi->mode == SENSOR_MIPI_SONY_MODE) {
		ISP_WARNING("[ %s:%d ] sensor type is SONY_MIPI!\n", __func__, __LINE__);
		tx_isp_vic_writel(vsd, vic, VIC_DB_CFG, DB_CFG_MIPI_SONY);
		tx_isp_vic_writel(vsd, vic, VIC_FRAME_MODE, 0x100010);
	} else {
		ISP_INFO("[ %s:%d ] sensor type is OTHER_MIPI!\n", __func__, __LINE__);
		tx_isp_vic_writel(vsd, vic, VIC_FIFO_LEVEL, 0xa000a);
	}

	/* a line in 32-bit words */
	value = vic_csi_fmt_bits(sc->sensor_csi_fmt) * mipi->image_twidth;
	tx_isp_vic_writel(vsd, vic, MIPI_ALL_WIDTH_4BYTE, value / 32 + (value % 32 ? 1 : 0));

	vic_set_mux(vsd, vic, INPUT_MUX_MIPI);
	tx_isp_vic_writel(vsd, vic, VIC_INTF_TYPE, INTF_TYPE_MIPI);
	tx_isp_vic_writel(vsd, vic, VIC_IDI_TYPE, sc->sensor_csi_fmt);
	tx_isp_vic_writel(vsd, vic, VIC_RESOLUTION, vic_resolution(vsd, vinum));

	value = sc->hcrop_diff_en << 25 | sc->mipi_vcomp_en << 24 |
		sc->mipi_hcomp_en << 23 | sc->line_sync_mode << 22 |
		sc->work_start_flag << 20 | sc->data_type_en << 18 |
		sc->data_type_value << 12 | sc->del_start << 8 |
		sc->sensor_frame_mode << 4 | sc->sensor_fid_mode << 2 |
		sc->sensor_mode;
	tx_isp_vic_writel(vsd, vic, MIPI_SENSOR_CTRL, value);

	tx_isp_vic_writel(vsd, vic, MIPI_HCROP_CH0, mipi->image_twidth << 16 | sc->mipi_crop_start0x);
	tx_isp_vic_writel(vsd, vic, MIPI_HCROP_CH1, sc->mipi_crop_start1x);
	tx_isp_vic_writel(vsd, vic, MIPI_HCROP_CH2, sc->mipi_crop_start2x);
	tx_isp_vic_writel(vsd, vic, MIPI_HCROP_CH3, sc->mipi_crop_start3x);

	switch (sc->sensor_frame_mode) {
	case TX_SENSOR_DEFAULT_FRAME_MODE:
		tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL1, 0x4440);
		tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL0, 0x4404);
		break;
	case TX_SENSOR_WDR_2_FRAME_MODE:
		tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL1, 0x4410);
		tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL0, 0x4410);
		break;
	case TX_SENSOR_WDR_3_FRAME_MODE:
		tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL1, 0x4420);
		tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL0, 0x4420);
		break;
	default:
		ISP_ERROR("[ %s:%d ] Can not support this frame mode!!!\n", __func__, __LINE__);
		break;
	}
	tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL2, 0x10);

	tx_isp_vic_writel(vsd, vic, VIC_CONTROL, REG_ENABLE);
	tx_isp_vic_writel(vsd, vic, VIC_CONTROL, VIC_RESET);
	tx_isp_vic_writel(vsd, vic, VIC_FRAME_MODE, sc->sensor_frame_mode << 4 | sc->sensor_mode);

	/* the sensor is a slave: the VIC gives it the frame sync */
	if (attr->sensor_fsync_mode == TX_SENSOR_FSYNC_SLAVE_MODE) {
		rate = private_clk_get_rate(private_devm_clk_get(vsd->sd.module.dev, "div_isp"));
		tx_isp_vic_writel(vsd, vic, VIC_FSYNC_PERIOD, (int)rate / 8000);
		tx_isp_vic_writel(vsd, vic, VIC_FSYNC_HIGH, (int)rate / 8000 / 2);
		tx_isp_vic_writel(vsd, vic, VIC_FSYNC_EN, 1);
	}

	tx_isp_vic_writel(vsd, vic, MIPI_VCROP_DEL01, sc->mipi_crop_start1y << 16 | sc->mipi_crop_start0y);
	tx_isp_vic_writel(vsd, vic, MIPI_VCROP_DEL23, sc->mipi_crop_start3y << 16 | sc->mipi_crop_start2y);
	tx_isp_vic_writel(vsd, vic, VIC_CONTROL, VIC_START);
	return 0;
}

static void vic_start_bt(struct tx_isp_vic_device *vsd, int vic)
{
	tx_isp_vic_writel(vsd, vic, VIC_CONTROL, REG_ENABLE);
	ISP_INFO("[ %s:%d ] VIC_CTRL : %08x\n", __func__, __LINE__,
		 tx_isp_vic_readl(vsd, vic, VIC_CONTROL));
	tx_isp_vic_writel(vsd, vic, VIC_CONTROL, VIC_START);
}

static int vic_start_bt1120(struct tx_isp_vic_device *vsd, int vinum, int vic)
{
	ISP_INFO("[ %s:%d ] sensor type is BT1120!\n", __func__, __LINE__);
	tx_isp_vic_writel(vsd, vic, VIC_INTF_TYPE, INTF_TYPE_BT1120);
	if (vsd->vin[vinum].attr->bt1120.gpio != SENSOR_BT_8BIT) {
		ISP_INFO("[ %s:%d ] not support the gpio mode!\n", __func__, __LINE__);
		return -1;
	}
	tx_isp_vic_writel(vsd, vic, VIC_RESOLUTION, vic_resolution(vsd, vinum));
	tx_isp_vic_writel(vsd, vic, VIC_DB_CFG, DB_CFG_BT1120);
	tx_isp_vic_writel(vsd, vic, VIC_INPUT_HSYNC_BLANKING, vsd->vin[vinum].mbus.width << 1);
	tx_isp_vic_writel(vsd, vic, VIC_FIFO_LEVEL, 0x100010);
	tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL1, 0x4404);
	vic_start_bt(vsd, vic);
	return 0;
}

static int vic_start_bt656(struct tx_isp_vic_device *vsd, int vinum, int vic)
{
	ISP_INFO("[ %s:%d ] sensor type is BT656!\n", __func__, __LINE__);
	tx_isp_vic_writel(vsd, vic, VIC_INTF_TYPE, INTF_TYPE_BT656);
	if (vsd->vin[vinum].attr->bt656bus.gpio != SENSOR_BT_8BIT) {
		ISP_INFO("[ %s:%d ] not support the gpio mode!\n", __func__, __LINE__);
		return -1;
	}
	tx_isp_vic_writel(vsd, vic, VIC_INPUT_MUX, vsd->mux[vic] | INPUT_MUX_PARALLEL);
	tx_isp_vic_writel(vsd, vic, VIC_RESOLUTION, vic_resolution(vsd, vinum));
	tx_isp_vic_writel(vsd, vic, VIC_INTF_TYPE, INTF_TYPE_BT656);
	tx_isp_vic_writel(vsd, vic, VIC_DB_CFG, DB_CFG_BT656);
	tx_isp_vic_writel(vsd, vic, VIC_INPUT_HSYNC_BLANKING, vsd->vin[vinum].mbus.width << 1);
	tx_isp_vic_writel(vsd, vic, VIC_FIFO_LEVEL, 0x100010);
	tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL1, 0x4440);
	tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL0, 0x4404);
	/* these two are VIC 0's, whichever it is */
	tx_isp_vic_writel(vsd, 0, VIC_BT656_CTRL0, 0x200);
	tx_isp_vic_writel(vsd, 0, VIC_BT656_CTRL1, 0x200);
	vic_start_bt(vsd, vic);
	return 0;
}

static int vic_start_bt601(struct tx_isp_vic_device *vsd, int vinum, int vic)
{
	unsigned int cfg;

	ISP_INFO("[ %s:%d ] sensor type is BT601!\n", __func__, __LINE__);
	tx_isp_vic_writel(vsd, vic, VIC_INTF_TYPE, INTF_TYPE_BT601);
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
	tx_isp_vic_writel(vsd, vic, VIC_RESOLUTION, vic_resolution(vsd, vinum));
	tx_isp_vic_writel(vsd, vic, VIC_INTF_TYPE, INTF_TYPE_BT601);
	tx_isp_vic_writel(vsd, vic, VIC_DB_CFG, cfg);
	tx_isp_vic_writel(vsd, vic, VIC_INPUT_HSYNC_BLANKING, vsd->vin[vinum].mbus.width << 1 | 0x100000);
	tx_isp_vic_writel(vsd, vic, VIC_INPUT_VSYNC_BLANKING, 0x30);
	tx_isp_vic_writel(vsd, vic, VIC_BT601_TIMING0, 0x1b8);
	tx_isp_vic_writel(vsd, vic, VIC_BT601_TIMING1, 0x1402d0);
	tx_isp_vic_writel(vsd, vic, VIC_BT601_TIMING2, 0x50014);
	tx_isp_vic_writel(vsd, vic, VIC_BT601_TIMING3, 0x2d00014);
	tx_isp_vic_writel(vsd, vic, VIC_FRAME_MODE, 0);
	tx_isp_vic_writel(vsd, vic, VIC_FIFO_LEVEL, 0x100010);
	tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL1, 0x4404);
	vic_start_bt(vsd, vic);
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

static int vic_start_dvp(struct tx_isp_vic_device *vsd, int vinum, int vic)
{
	struct tx_isp_dvp_bus *dvp = &vsd->vin[vinum].attr->dvp;
	struct tisp_mbus_framefmt *mbus = &vsd->vin[vinum].mbus;
	unsigned int cfg, width;
	int type;

	ISP_INFO("%s:%d, vic dvp interface\n", __func__, __LINE__);
	tx_isp_vic_writel(vsd, vic, VIC_INTF_TYPE, INTF_TYPE_DVP);
	vic_set_mux(vsd, vic, INPUT_MUX_PARALLEL);

	/* a bad format is reported, and the port still started, as raw8 */
	type = vic_dvp_data_type(vsd, vinum);
	cfg = type < 0 ? DVP_RAW8 : type;
	if (dvp->polar.hsync_polar == DVP_POLARITY_LOW)
		cfg |= HSYN_POLAR;
	if (dvp->polar.vsync_polar == DVP_POLARITY_LOW)
		cfg |= VSYN_POLAR;

	if (dvp->blanking.hblanking)
		tx_isp_vic_writel(vsd, vic, VIC_INPUT_HSYNC_BLANKING,
				  (dvp->blanking.hblanking << 16) + mbus->width);
	if (dvp->blanking.vblanking)
		tx_isp_vic_writel(vsd, vic, VIC_INPUT_VSYNC_BLANKING, dvp->blanking.vblanking);
	/* two bytes a pixel in the 0x5000 and 0x5100 formats */
	width = mbus->width;
	if (mbus->code >= TISP_VI_FMT_UYVY8_1X16 && mbus->code < TISP_VI_FMT_SBGGR8_1X8)
		width <<= 1;
	tx_isp_vic_writel(vsd, vic, VIC_INPUT_HSYNC_BLANKING, (dvp->blanking.hblanking << 16) + width);
	tx_isp_vic_writel(vsd, vic, VIC_DB_CFG, dvp->dvp_hcomp_en << DVP_HCOMP_EN | cfg);
	tx_isp_vic_writel(vsd, vic, VIC_RESOLUTION, vic_resolution(vsd, vinum));

	tx_isp_vic_writel(vsd, vic, VIC_CONTROL, REG_ENABLE);
	tx_isp_vic_writel(vsd, vic, VIC_CONTROL, VIC_RESET);
	tx_isp_vic_writel(vsd, vic, VIC_CONTROL, VIC_START);
	tx_isp_vic_writel(vsd, vic, VIC_FIFO_LEVEL, 0x100010);
	tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL1, 0x4210);
	tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL2, 0x10);
	tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL3, 0);
	tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL0, 0x4404);
	return type < 0 ? -1 : 0;
}

static int tx_isp_vic_start(struct tx_isp_vic_device *vsd, int vinum)
{
	struct tx_isp_sensor_attribute *attr = vsd->vin[vinum].attr;
	int vic, ret;

	/* a sensor that was not registered, or is gone */
	if (IS_ERR_OR_NULL(attr)) {
		ISP_ERROR("%s[%d] no sensor\n", __func__, __LINE__);
		return -EINVAL;
	}

	vic = tx_isp_vic_index_cal(vsd, vinum);
	ISP_INFO("%s:%d###vic index %d, vinum is %d, dbus type %d\n", __func__, __LINE__,
		 vic, vinum, attr->dbus_type);

	switch (attr->dbus_type) {
	case TX_SENSOR_DATA_INTERFACE_MIPI:
		ret = vic_start_mipi(vsd, vinum, vic);
		break;
	case TX_SENSOR_DATA_INTERFACE_DVP:
		ret = vic_start_dvp(vsd, vinum, vic);
		break;
	case TX_SENSOR_DATA_INTERFACE_BT601:
		ret = vic_start_bt601(vsd, vinum, vic);
		break;
	case TX_SENSOR_DATA_INTERFACE_BT656:
		ret = vic_start_bt656(vsd, vinum, vic);
		break;
	case TX_SENSOR_DATA_INTERFACE_BT1120:
		ret = vic_start_bt1120(vsd, vinum, vic);
		break;
	default:
		ISP_WARNING("[ %s:%d ] do not support this interface\n", __func__, __LINE__);
		return -1;
	}

	ISP_INFO("[ %s:%d ] %s mode\n", __func__, __LINE__,
		 attr->data_type == TX_SENSOR_DATA_TYPE_LINEAR ? "linear" : "wdr");
	return ret;
}

/*
 * The raw pipe: a frame channel gets the sensor's frames as they are, without
 * the ISP core.  A buffer waits on queue_head until one of the DMA's banks is
 * free, then the bank carries it on busy_head until the DMA has filled it.
 *
 * pipo->lock guards the lists, stream and busy_count, and the DMA registers
 * that go with them, against the interrupt on the other CPU.  It is taken alone:
 * the frame channel calls the functions here without its slock, and
 * priv_dqbuf(), which takes that one, is called without pipo->lock.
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

/* gives the first waiting buffer to a free bank, if there are both; with pipo->lock */
static bool vic_pipo_fill_bank(struct tx_isp_vic_device *vsd, int vic, int vinum)
{
	struct tisp_mbus_framefmt *mbus = &vsd->vin[vinum].mbus;
	struct vic_pipo *pipo = &vsd->pipo[vinum];
	struct vic_pipo_buffer *next, *bank;

	if (list_empty(&pipo->free_head) || list_empty(&pipo->queue_head))
		return false;
	next = pop_buffer_fifo(&pipo->queue_head);
	bank = pop_buffer_fifo(&pipo->free_head);
	bank->addr = next->addr;
	/*
	 * The original's interrupt kept the bank's UV address of the buffer
	 * before: with more buffers than banks the DMA wrote to a wrong one,
	 * which could be freed.
	 */
	bank->uv_addr = next->addr + ALIGN(mbus->height, 16) * mbus->width;
	tx_isp_vic_writel(vsd, vic, VIC_DMA_Y_BUF(bank->bank_id), bank->addr);
	tx_isp_vic_writel(vsd, vic, VIC_DMA_UV_BUF(bank->bank_id), bank->uv_addr);
	tx_isp_vic_writel(vsd, vic, VIC_DMA_BUF_ADD, 1);
	list_add_tail(&bank->entry, &pipo->busy_head);
	pipo->busy_count++;
	return true;
}

int ispvic_frame_channel_qbuf(void *handle, int vinum, void *buffer)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(handle);
	struct vic_pipo_buffer *buf = buffer;
	struct vic_pipo *pipo;
	unsigned long flags = 0;
	int vic;

	if (!vsd || IS_ERR_OR_NULL(buf))
		return -EINVAL;

	vic = tx_isp_vic_index_cal(vsd, vinum);
	pipo = &vsd->pipo[vinum];

	private_spin_lock_irqsave(&pipo->lock, flags);
	list_add_tail(&buf->entry, &pipo->queue_head);
	if (vic_pipo_fill_bank(vsd, vic, vinum))
		container_of(buffer, struct frame_channel_video_buffer, buf)->vb.qcnt++;
	else
		ISP_INFO("bank no free\n");
	private_spin_unlock_irqrestore(&pipo->lock, flags);
	return 0;
}

/* the DMA forgets its buffers, as at the start of a stream; with pipo->lock */
static void vic_pipo_stop_dma(struct tx_isp_vic_device *vsd, int vinum)
{
	int vic;

	/* not tx_isp_vic_index_cal(): the sensor may be gone */
	for (vic = 0; vic < VICNUM; vic++) {
		if (vsd->vinum[vic] != vinum)
			continue;
		tx_isp_vic_writel(vsd, vic, VIC_DMA_CTRL, 0);
		tx_isp_vic_writel(vsd, vic, VIC_DMA_RESET, 1);
	}
}

/* no buffers, and all banks free; the DMA begins with bank 0 after a reset; with pipo->lock */
static void vic_pipo_empty(struct tx_isp_vic_device *vsd, int vinum)
{
	struct vic_pipo *pipo = &vsd->pipo[vinum];
	int i;

	INIT_LIST_HEAD(&pipo->queue_head);
	INIT_LIST_HEAD(&pipo->busy_head);
	INIT_LIST_HEAD(&pipo->free_head);
	/* the original kept it in S_FMT: the next start gave the DMA banks without a buffer */
	pipo->busy_count = 0;
	for (i = 0; i < VIC_DMA_BANKS; i++) {
		vsd->pipo_buf[vinum][i].bank_id = i;
		list_add_tail(&vsd->pipo_buf[vinum][i].entry, &pipo->free_head);
	}
}

/*
 * The channel's buffers may be freed after this.  The original left the banks
 * that the DMA had not filled on busy_head, and only set the count to 0: the next
 * stream began with their old addresses.  It did not stop a running DMA, either.
 * The free banks are in order again, as after S_FMT; the original left them as the
 * last stream had used them.  The interrupt adds none later: it frees its banks
 * with the lock, when it takes them from busy_head.
 */
int ispvic_frame_channel_clearbuf(void *handle, int vinum, void *buffer)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(handle);
	struct vic_pipo *pipo;
	unsigned long flags = 0;

	if (!vsd)
		return -EINVAL;

	pipo = &vsd->pipo[vinum];
	private_spin_lock_irqsave(&pipo->lock, flags);
	/* the interrupt on the other CPU may have buffers in its hands */
	while (vsd->giving[vinum]) {
		private_spin_unlock_irqrestore(&pipo->lock, flags);
		private_msleep(1);
		private_spin_lock_irqsave(&pipo->lock, flags);
	}
	/* it is off already after a stream's end, unless frames were missing */
	if (pipo->stream || !list_empty(&pipo->busy_head))
		vic_pipo_stop_dma(vsd, vinum);
	vic_pipo_empty(vsd, vinum);
	pipo->stream = 0;
	private_spin_unlock_irqrestore(&pipo->lock, flags);
	return 0;
}

int ispvic_frame_channel_s_stream(void *handle, int vinum, int enable)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(handle);
	unsigned int fmt, stride, count;
	struct vic_pipo *pipo;
	unsigned long flags = 0;
	int vic;

	if (!vsd)
		return -EINVAL;

	vic = tx_isp_vic_index_cal(vsd, vinum);
	stride = vsd->vin[vinum].mbus.width;
	switch (vsd->raw_pipe[vinum]->sensor_pixelformat) {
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

	pipo = &vsd->pipo[vinum];
	private_spin_lock_irqsave(&pipo->lock, flags);
	if (pipo->stream == enable) {
		private_spin_unlock_irqrestore(&pipo->lock, flags);
		return 0;
	}
	if (enable) {
		count = pipo->busy_count;
		tx_isp_vic_writel(vsd, vic, VIC_DMA_RESET, 1);
		tx_isp_vic_writel(vsd, vic, VIC_DMA_RESOLUTION, vic_resolution(vsd, vinum));
		tx_isp_vic_writel(vsd, vic, VIC_DMA_Y_STRID, stride);
		tx_isp_vic_writel(vsd, vic, VIC_DMA_UV_STRID, stride);
		tx_isp_vic_writel(vsd, vic, VIC_DMA_CTRL, VIC_DMA_EN | fmt);
		while (count--)
			tx_isp_vic_writel(vsd, vic, VIC_DMA_BUF_ADD, 1);
		pipo->stream = 1;
	} else {
		tx_isp_vic_writel(vsd, vic, VIC_DMA_CTRL, 0);
		pipo->stream = 0;
	}
	private_spin_unlock_irqrestore(&pipo->lock, flags);
	return 0;
}

int tx_isp_subdev_pipo(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	struct priv_pipe *pipe = arg;
	struct vic_pipo *pipo;
	unsigned long flags = 0;
	int vinum, vic, i;

	if (!vsd || IS_ERR_OR_NULL(pipe))
		return -EINVAL;

	vinum = pipe->sensor_index;
	vic = tx_isp_vic_index_cal(vsd, vinum);
	pipo = &vsd->pipo[vinum];
	/* the lock is from probe: the interrupt may have it now */
	private_spin_lock_irqsave(&pipo->lock, flags);
	vsd->raw_pipe[vinum] = pipe;
	vic_pipo_empty(vsd, vinum);

	pipe->priv_qbuf = ispvic_frame_channel_qbuf;
	pipe->priv_clearbuf = ispvic_frame_channel_clearbuf;
	pipe->priv_s_stream = ispvic_frame_channel_s_stream;
	pipe->priv_vic = sd;

	for (i = 0; i < VIC_DMA_BANKS; i++) {
		tx_isp_vic_writel(vsd, vic, VIC_DMA_Y_BUF(i), 0);
		tx_isp_vic_writel(vsd, vic, VIC_DMA_UV_BUF(i), 0);
	}
	private_spin_unlock_irqrestore(&pipo->lock, flags);

	/* nothing goes to the core any more */
	if (vsd->dual.sensor_num == 1 || vsd->bypass[0] == vsd->bypass[1])
		tx_isp_vic_writel(vsd, vic, VIC_WDR_CTRL0, 0x4444);
	return 0;
}

/*
 * Takes the banks up to the one the DMA has done, with the lock held: they are
 * free again, copies of them go to @done.  Returns their number; *found is false
 * if none has the address.
 */
static int vic_pipo_take_done(struct vic_pipo *pipo, unsigned int addr,
			      struct vic_pipo_buffer done[VIC_DMA_BANKS], bool *found)
{
	struct vic_pipo_buffer *bank;
	unsigned int num = 0;
	int n = 0;

	*found = false;
	while (n < VIC_DMA_BANKS && (bank = pop_buffer_fifo(&pipo->busy_head))) {
		pipo->busy_count--;
		if (n == 0)
			num = pipo->busy_count;
		done[n] = *bank;
		list_add_tail(&bank->entry, &pipo->free_head);
		*found = done[n++].addr == addr;
		/* more than one: interrupts were lost */
		if (*found || n > num)
			break;
	}
	return n;
}

static void vic_pipo_irq(struct tx_isp_vic_device *vsd, int vic, int vinum)
{
	struct priv_pipe *pipe = vsd->raw_pipe[vinum];
	struct vic_pipo *pipo = &vsd->pipo[vinum];
	struct vic_pipo_buffer done[VIC_DMA_BANKS];
	unsigned long flags = 0;
	unsigned int addr;
	bool found;
	int i, n;

	private_spin_lock_irqsave(&pipo->lock, flags);
	if (!pipo->stream) {
		private_spin_unlock_irqrestore(&pipo->lock, flags);
		return;
	}
	addr = tx_isp_vic_readl(vsd, vic, VIC_DMA_DONE_ADDR);
	n = vic_pipo_take_done(pipo, addr, done, &found);
	if (n)
		vsd->giving[vinum]++;
	private_spin_unlock_irqrestore(&pipo->lock, flags);
	if (!n)
		return;

	/* the channel takes its own lock, and may queue a buffer meanwhile */
	for (i = 0; i < n; i++) {
		pipe->priv_dqbuf(pipe->priv_core, vinum, &done[i]);
		if (i)
			ISP_WARNING("[%s %d]; bank_addr:0x%x; buf_addr:0x%x\n",
				    __func__, __LINE__, addr, done[i].addr);
	}
	if (!found)
		ISP_ERROR("[%s,%d] ; vic dma addrrss error!!!\n", __func__, __LINE__);

	private_spin_lock_irqsave(&pipo->lock, flags);
	/* also if the stream was stopped now: s_stream gives the DMA all busy banks */
	if (found)
		vic_pipo_fill_bank(vsd, vic, vinum);
	vsd->giving[vinum]--;
	private_spin_unlock_irqrestore(&pipo->lock, flags);
}

/* "snapraw": the frames to go and the bank the DMA writes, by channel */
int vic_mdma_ch0_set_buff_index;
int vic_mdma_ch1_set_buff_index;
int vic_mdma_ch0_sub_get_num;
int vic_mdma_ch1_sub_get_num;
int vic_mdma_bypass_onoff;

/* the DMA goes round its five banks, each a frame past the last */
static void vic_snap_next_bank(struct tx_isp_vic_device *vsd, int vic, int *bank, unsigned int size)
{
	unsigned int addr = tx_isp_vic_readl(vsd, vic, VIC_DMA_Y_BUF(*bank));

	*bank = (*bank + 1U) % VIC_DMA_BANKS;
	tx_isp_vic_writel(vsd, vic, VIC_DMA_Y_BUF(*bank), addr + size);
}

static void vic_snap_irq(struct tx_isp_vic_device *vsd, int vic, int vinum, int ch)
{
	struct tisp_mbus_framefmt *mbus = &vsd->vin[vinum].mbus;
	unsigned int size = mbus->width * mbus->height * 2;
	unsigned int value;

	if (!vic_mdma_bypass_onoff)
		return;

	if (ch == 0) {
		if (vic_mdma_ch0_sub_get_num) {
			vic_snap_next_bank(vsd, vic, &vic_mdma_ch0_set_buff_index, size);
			vic_mdma_ch0_sub_get_num--;
			/* the DMA counts its frames down, from VIC_DMA_MAX_NUM at most */
			if (vic_mdma_ch0_sub_get_num == VIC_DMA_MAX_NUM - 1) {
				value = tx_isp_vic_readl(vsd, vic, VIC_DMA_CTRL) & ~VIC_DMA_BUF_NUM_MASK;
				tx_isp_vic_writel(vsd, vic, VIC_DMA_CTRL,
						  value | VIC_DMA_BUF_NUM(VIC_DMA_MAX_NUM - 1));
			}
		}
	} else if (vic_mdma_ch1_sub_get_num) {
		/* channel 1's own banks are not used, these are channel 0's */
		vic_snap_next_bank(vsd, vic, &vic_mdma_ch1_set_buff_index, size);
		vic_mdma_ch1_sub_get_num--;
	}

	if (!vic_mdma_ch0_sub_get_num && !vic_mdma_ch1_sub_get_num) {
		ISP_WARNING("Info[VIC%d_MDAM_IRQ] : channel[%d] frame done\n", vic, ch);
		private_complete(&vsd->snap_comp);
	}
}

static void vic_mdma_irq(struct tx_isp_vic_device *vsd, int vic, int ch)
{
	int vinum = vsd->vinum[vic];

	/* 4 until a sensor uses this VIC */
	if (vinum >= VICNUM)
		return;
	if (vsd->bypass[vic])
		vic_pipo_irq(vsd, vic, vinum);
	else
		vic_snap_irq(vsd, vic, vinum, ch);
}

/* the counters of /proc/jz/isp/isp-w02 */
static unsigned int vic_err[VICNUM][VIC_ERR_NUM];

/* the parameters that change with the frame are set at its start */
static void vic_frame_start(struct tx_isp_vic_device *vsd, int vic)
{
	switch (vsd->vinum[vic]) {
	case 0:
		schedule_work(&main_fs_work);
		break;
	case 1:
		schedule_work(&sec_fs_work);
		break;
	default:
		ISP_INFO("no work!!!\n");
		break;
	}
}

static irqreturn_t isp_vic_interrupt_service_routine(struct tx_isp_subdev *sd, u32 irq, bool *handled)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	unsigned int mask, mask2, pending, pending2;
	unsigned long flags = 0;
	int vic, i;

	if (!vsd)
		return IRQ_HANDLED;

	/* the third VIC gets whatever is not of the first two */
	for (vic = 0; vic < VICNUM - 1; vic++)
		if (sd->irqdev.irq[vic] == irq)
			break;

	/*
	 * That is the core's interrupt, too, which calls this for its submodule:
	 * with the VIC's own on the other CPU, both took the same frame.  Now an
	 * event is for the one that clears it.
	 */
	private_spin_lock_irqsave(&vsd->slock, flags);
	mask = tx_isp_vic_readl(vsd, vic, VIC_INT_MASK);
	pending = tx_isp_vic_readl(vsd, vic, VIC_INT_STA) & ~mask;
	mask2 = tx_isp_vic_readl(vsd, vic, VIC_INT_MASK2);
	pending2 = tx_isp_vic_readl(vsd, vic, VIC_INT_STA2) & ~mask2;
	tx_isp_vic_writel(vsd, vic, VIC_INT_CLR, pending);
	tx_isp_vic_writel(vsd, vic, VIC_INT_CLR2, pending2);
	if (pending & VIC_INT_FRAME_DONE)
		vsd->vic_frd_c[vic]++;
	if (pending2 & VIC_INT2_DMA_CH0)
		vsd->vic_mdma_c[vic]++;
	for (i = 0; i < VIC_ERR_INT; i++)
		if (pending & (1U << (VIC_INT_ERR_SHIFT + i)))
			vic_err[vic][i]++;
	if (pending2 & VIC_INT2_ARB_OVF)
		vic_err[vic][VIC_ERR_ARB_OVF]++;
	if (pending2 & VIC_INT2_CHID_OVF)
		vic_err[vic][VIC_ERR_CHID_OVF]++;
	private_spin_unlock_irqrestore(&vsd->slock, flags);

	/* the core has no third pipe */
	if ((pending & VIC_INT_FRAME_START) && vic != 2)
		vic_frame_start(vsd, vic);

	if (pending >> VIC_INT_ERR_SHIFT)
		tx_isp_vic_writel(vsd, vic, VIC_CONTROL, VIC_START | VIC_RESET);

	if (pending2 & VIC_INT2_DMA_CH0)
		vic_mdma_irq(vsd, vic, 0);
	if (pending2 & VIC_INT2_DMA_CH1)
		vic_mdma_irq(vsd, vic, 1);
	if (pending2 & VIC_INT2_ARB_OVF)
		ISP_WARNING("Err [VIC_INT] : dma arb trans done ovf!!!\n");
	if (pending2 & VIC_INT2_CHID_OVF)
		ISP_WARNING("Err [VIC_INT] : dma chid ovf  !!!\n");
	return IRQ_HANDLED;
}

void dump_vic_reg(struct tx_isp_vic_device *vsd)
{
	int i;

	for (i = 0; i < VIC_REG_DUMP_END; i += 4)
		ISP_WARNING("[ %s:%d ] register is 0x%x, value is 0x%x\n", __func__, __LINE__,
			    i, tx_isp_vic_readl(vsd, 0, i));
}

/* for a debugger: it does not return */
void check_vic_error(void)
{
	while (1)
		dump_vic_reg(dump_vsd);
}

/* one frame to the memory that a program asked for */
int ispvic_frame_get_raw(struct tx_isp_vic_device *vsd, struct vic_raw_request *req)
{
	unsigned int stride, size, fmt;
	int vic = req->vinum;		/* only right while the sensor is on the VIC of its number */
	struct tisp_mbus_framefmt *mbus;

	if (vic >= VICNUM)
		return -1;
	mbus = &vsd->vin[vic].mbus;
	if (mbus->height != req->height || mbus->width != req->width) {
		ISP_WARNING("raw resolusion set err, set raw (%d, %d), sensor (%d, %d)\n",
			    req->width, req->height, mbus->width, mbus->height);
		return -1;
	}

	switch (req->bits) {
	case 8:
		stride = req->width;
		fmt = 1;
		break;
	case 16:
		stride = req->width * 2;
		fmt = 0;
		break;
	default:
		stride = 0;
		fmt = 0;
		break;
	}
	size = stride * req->height;

	vsd->snap_paddr = req->paddr;
	dma_sync_single_for_device(NULL, req->paddr, size, DMA_FROM_DEVICE);
	if (!vsd->snap_paddr)
		return 0;

	tx_isp_vic_writel(vsd, vic, VIC_DMA_RESET, 1);
	vic_mdma_ch0_sub_get_num = 1;
	vic_mdma_bypass_onoff = 1;
	tx_isp_vic_writel(vsd, vic, VIC_DMA_RESOLUTION, vic_resolution(vsd, vic));
	tx_isp_vic_writel(vsd, vic, VIC_DMA_Y_STRID, stride);
	tx_isp_vic_writel(vsd, vic, VIC_DMA_UV_STRID, stride);
	tx_isp_vic_writel(vsd, vic, VIC_DMA_Y_BUF(0), vsd->snap_paddr);
	tx_isp_vic_writel(vsd, vic, VIC_DMA_CTRL, VIC_DMA_EN | fmt |
			  VIC_DMA_BUF_NUM(vic_mdma_ch0_sub_get_num));
	if (!private_wait_for_completion_timeout(&vsd->snap_comp, 300)) {
		ISP_WARNING("Failed Get Raw, timeout !!!\n");
		return -1;
	}
	return 0;
}

static int vic_sensor_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	struct tx_isp_initarg *init = arg;

	if (!vsd)
		return 0;

	switch (cmd) {
	case TX_ISP_EVENT_SENSOR_WDR:
		return tx_isp_vic_start(vsd, init->vinum);
	case TX_ISP_EVENT_SENSOR_PREPARE_CHANGE:
		tx_isp_vic_writel(vsd, 0, VIC_CONTROL, GLB_SAFE_RST);
		break;
	case TX_ISP_EVENT_SENSOR_FINISH_CHANGE:
		tx_isp_vic_start(vsd, 0);
		return tx_isp_vic_start(vsd, 1);
	case TX_ISP_EVENT_SENSOR_WDR_STOP:
		tx_isp_vic_writel(vsd, init->vinum, VIC_CONTROL, 0);
		tx_isp_vic_writel(vsd, init->vinum, VIC_CONTROL, VIC_RESET);
		break;
	case TX_ISP_EVENT_DUAL_MODE:
		memcpy(&vsd->dual, arg, sizeof(vsd->dual));
		break;
	case TX_ISP_EVENT_BYPASS_MODE:
		vsd->bypass[tx_isp_vic_index_cal(vsd, init->vinum)] = init->enable;
		break;
	case TX_ISP_EVENT_GET_RAW:
		return ispvic_frame_get_raw(vsd, arg);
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
	int other;

	if (IS_ERR_OR_NULL(sd)) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	vsd = tx_isp_get_subdevdata(sd);

	if (init->enable) {
		vsd->state[init->vinum] = TX_ISP_MODULE_INIT;
		return 0;
	}
	/* the sensor on the VIC of this number decides; there may be none */
	other = vsd->vinum[init->vinum];
	if (other >= VICNUM || vsd->state[other] != TX_ISP_MODULE_DEINIT)
		vsd->state[init->vinum] = TX_ISP_MODULE_DEINIT;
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
		ret = tx_isp_subdev_call(sd, core, init, arg);
		break;
	case TX_ISP_EVENT_FRAME_CHAN_CREATE_PRIVATE_PIPO:
		ret = tx_isp_subdev_pipo(sd, arg);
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

	if (!vsd)
		return -EINVAL;

	state = &vsd->state[init->vinum];
	if (init->enable) {
		if (*state == TX_ISP_MODULE_RUNNING)
			return 0;
		tx_vic_enable_irq(tx_isp_vic_index_cal(dump_vsd, init->vinum));
		ret = tx_isp_vic_start(vsd, init->vinum);
		attr = vsd->vin[init->vinum].attr;
		/*
		 * It was "running" all the same, and the next start did nothing.  A
		 * DVP port does run: vic_start_dvp() starts it even with a bad format.
		 */
		if (ret && (IS_ERR_OR_NULL(attr) || attr->dbus_type != TX_SENSOR_DATA_INTERFACE_DVP)) {
			tx_vic_disable_irq(tx_isp_vic_index_cal(dump_vsd, init->vinum));
			return ret;
		}
		*state = TX_ISP_MODULE_RUNNING;
	} else if (*state == TX_ISP_MODULE_RUNNING) {
		tx_vic_disable_irq(tx_isp_vic_index_cal(dump_vsd, init->vinum));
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

/*
 * Write @num frames to @addr on; @dual: each with its short exposure after it.
 * A bank is one frame past the last, or two with @dual; channel 1's always two.
 */
static void vic_mdma_start(struct tx_isp_vic_device *vsd, int vinum, int vic, bool dual,
			   unsigned int num, unsigned int addr)
{
	unsigned int stride = vsd->vin[vinum].mbus.width * 2;
	unsigned int size = stride * vsd->vin[vinum].mbus.height;
	int i;

	vic_mdma_ch0_set_buff_index = VIC_DMA_BANKS - 1;
	vic_mdma_ch1_set_buff_index = VIC_DMA_BANKS - 1;
	vic_mdma_ch0_sub_get_num = num;
	if (dual)
		vic_mdma_ch1_sub_get_num = num;

	tx_isp_vic_writel(vsd, vic, VIC_DMA_RESET, 1);
	tx_isp_vic_writel(vsd, vic, VIC_DMA_RESOLUTION, vic_resolution(vsd, vinum));
	tx_isp_vic_writel(vsd, vic, VIC_DMA_Y_STRID, stride);
	tx_isp_vic_writel(vsd, vic, VIC_DMA_UV_STRID, stride);
	for (i = 0; i < VIC_DMA_BANKS; i++)
		tx_isp_vic_writel(vsd, vic, VIC_DMA_Y_BUF(i), addr + size * (dual ? 2 * i : i));
	for (i = 0; i < VIC_DMA_BANKS; i++)
		tx_isp_vic_writel(vsd, vic, VIC_DMA_CH1_BUF(i), addr + size * (2 * i + 1));

	tx_isp_vic_writel(vsd, vic, VIC_DMA_CTRL, VIC_DMA_EN |
			  VIC_DMA_BUF_NUM(min_t(unsigned int, num, VIC_DMA_MAX_NUM)));
}

void vic_mdma_enable(struct tx_isp_vic_device *vsd, int vinum, int fmt, bool dual,
		     unsigned int num, unsigned int addr)
{
	int vic = tx_isp_vic_index_cal(vsd, vinum);

	vic_mdma_bypass_onoff = 1;
	vic_mdma_start(vsd, vinum, vic, dual, num, addr);
}

/* the same for the second sensor, on the second VIC */
void vic_mdma_sec_enable(struct tx_isp_vic_device *vsd, int fmt, bool dual,
			 unsigned int num, unsigned int addr)
{
	vic_mdma_start(vsd, 1, 1, dual, num, addr);
}

/* where "snapraw" puts the frames */
enum {
	SNAPRAW_KMALLOC,
	SNAPRAW_ISPMEM,
	SNAPRAW_MDNS,		/* the temporal denoise's buffer, while that is off */
	SNAPRAW_MODE_NUM,
};

static unsigned int snapraw_mode = SNAPRAW_MDNS;

#define ISP_MDNS_REG(vinum)		(((vinum) + 0x1e) * 0x800)
#define ISP_MDNS_BUF_ADDR		0x40
#define TISP_MODULE_MDNS		(1 << 13)

static void vic_mdns_bypass(int vinum, bool bypass)
{
	u32 ctrl;

	tisp_g_module_control(vinum, &ctrl);
	if (bypass)
		ctrl |= TISP_MODULE_MDNS;
	else
		ctrl &= ~TISP_MODULE_MDNS;
	tisp_s_module_control(vinum, ctrl);
}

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

static void vic_save_file(struct tx_isp_vic_device *vsd, int index, size_t offset, size_t size)
{
	struct file *fd;
	mm_segment_t old_fs;
	char name[64];

	snprintf(name, sizeof(name), "/tmp/snap%d.%s", index, "raw");
	fd = private_filp_open(name, O_CREAT | O_WRONLY | O_TRUNC, 0766);
	if (IS_ERR(fd)) {
		ISP_WARNING("Failed to open %s\n", name);
		return;
	}
	old_fs = private_get_fs();
	private_set_fs(KERNEL_DS);
	private_vfs_write(fd, vsd->snap_vaddr + offset, size, &fd->f_pos);
	private_filp_close(fd, NULL);
	private_set_fs(old_fs);
}

/*
 * A signal does not end the wait at once: the process tries again, 600 times.
 * True if the frames came.
 */
static bool vic_snap_wait(struct tx_isp_vic_device *vsd)
{
	int i;

	for (i = 0; i < 600; i++)
		if (private_wait_for_completion_interruptible(&vsd->snap_comp) >= 0)
			return true;
	return false;
}

/* a DMA that was given up must not write to memory that is free again */
static void vic_snap_stop(struct tx_isp_vic_device *vsd, int vinum)
{
	int vic = tx_isp_vic_index_cal(vsd, vinum);
	unsigned int start = ACCESS_ONCE(vsd->vic_frd_c[vic]);
	int i;

	vic_mdma_bypass_onoff = 0;
	tx_isp_vic_writel(vsd, vic, VIC_DMA_CTRL, 0);
	for (i = 0; i < 50 && ACCESS_ONCE(vsd->vic_frd_c[vic]) - start < 2; i++)
		msleep(10);
}

/* save @num of a sensor's frames; returns 0, or what the write() returns at once */
static int vic_snapraw(struct tx_isp_vic_device *vsd, struct seq_file *m, unsigned int vinum,
		       unsigned int num, int *result)
{
	struct tisp_mbus_framefmt *mbus;
	unsigned int size, total, fps, i;
	bool wdr;

	if (vinum >= VICNUM) {
		ISP_ERROR("[ %s:%d ] vinum %d is wrong!!!\n", __func__, __LINE__, vinum);
		*result = -1;
		return -1;
	}
	if (IS_ERR_OR_NULL(vsd->vin[vinum].attr)) {
		private_seq_printf(m, "The sensor is not registered!\n");
		*result = -EINVAL;
		return -1;
	}

	mbus = &vsd->vin[vinum].mbus;
	wdr = vsd->vin[vinum].attr->data_type != TX_SENSOR_DATA_TYPE_LINEAR;
	size = mbus->width * mbus->height * 2;
	/* in WDR each frame is followed by its short exposure */
	if (wdr && snapraw_mode != SNAPRAW_MDNS)
		num <<= 1;
	total = size * num;
	ISP_INFO("vinum is %d, width is %d, height is %d, imagesize is %d\n, snap num is %d, buf size is %d\n",
		 vinum, mbus->width, mbus->height, size, num, total);

	*result = 0;
	if (mbus->width > VIC_DMA_OUTPUT_MAX_WIDTH) {
		private_seq_printf(m, "Can't output the width(%d)!\n", mbus->width);
		return -1;
	}
	if (vsd->snap_paddr) {
		private_seq_printf(m, "The node is busy!\n");
		return -1;
	}

	if (snapraw_mode >= SNAPRAW_MODE_NUM) {
		private_seq_printf(m, "snapraw mode error!\n");
		*result = -1;
		return -1;
	}

	*result = -ENOMEM;
	if (!size || num > INT_MAX / size)
		return -1;
	switch (snapraw_mode) {
	case SNAPRAW_KMALLOC:
		vsd->snap_vaddr = private_kmalloc(total, GFP_KERNEL);
		if (!vsd->snap_vaddr)
			return -1;
		vsd->snap_paddr = virt_to_phys(vsd->snap_vaddr);
		break;
	case SNAPRAW_ISPMEM:
		vsd->snap_paddr = isp_malloc_buffer(total);
		if (!vsd->snap_paddr)
			return -1;
		vsd->snap_vaddr = paddr2vaddr(vsd->snap_paddr);
		break;
	default:
		/* it holds one frame */
		vsd->snap_paddr = system_reg_read(ISP_MDNS_REG(vinum) + ISP_MDNS_BUF_ADDR);
		if (!vsd->snap_paddr)
			return -1;
		vsd->snap_vaddr = paddr2vaddr(vsd->snap_paddr);
		vic_mdns_bypass(vinum, true);
		/* until the frame that still uses it is over */
		fps = vsd->vin[vinum].fps;
		if (fps >> 16)
			mdelay((fps & 0xffff) * 1000 / (fps >> 16) + 1);
		num = 1;
		total = size;
		break;
	}

	memset(vsd->snap_vaddr, 0, total);
	dma_sync_single_for_device(NULL, vsd->snap_paddr, total, DMA_FROM_DEVICE);
	ISP_INFO("func is %s,line is %d,snap paddr is 0x%x,imagesize is %d,width is %d,hegiht is %d,size is %d, addr is 0x%x,0x%p\n",
		 __func__, __LINE__, vsd->snap_paddr, size, mbus->width, mbus->height, total,
		 vsd->snap_paddr, vsd->snap_vaddr);

	vic_mdma_enable(vsd, vinum, 0, wdr, num, vsd->snap_paddr);
	if (!vic_snap_wait(vsd)) {
		vic_snap_stop(vsd, vinum);
		if (snapraw_mode == SNAPRAW_MDNS)
			vic_mdns_bypass(vinum, false);
		private_seq_printf(m, "snapraw timeout!\n");
		return 0;
	}
	vic_mdma_bypass_onoff = 0;
	for (i = 0; i < num; i++)
		vic_save_file(vsd, i, size * i, size);
	if (snapraw_mode == SNAPRAW_MDNS) {
		if (wdr)
			vic_save_file(vsd, 1, 0, size);
		vic_mdns_bypass(vinum, false);
	}
	return 0;
}

static const char * const vic_help[] = {
	"\n",
	"help:\n",
	"\t cmd:\n",
	"\t\t snapraw\n",
	"\t\t\t use cmd \" snapraw\"\n",
	"\t\t\t please use this cmd: \n\t\"echo snapraw sensornum savenum > /proc/jz/isp/isp-w02\"\n",
	"\t\t\t \"snapraw\"  is cmd; \n",
	"\t\t\t \"sensornum\" is the num of sensor.\n ",
	"\t\t\t \"savenum\" is the num of you save raw picture.\n ",
	"\n",
};

#define VIC_CMD_BUF_SIZE 32
static char vic_cmd_buf[VIC_CMD_BUF_SIZE];

static ssize_t isp_vic_cmd_set(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct seq_file *m = file->private_data;
	struct tx_isp_vic_device *vsd = sd_to_vic(seq_to_subdev(m));
	unsigned int vinum, num, mode;
	char *buf = vic_cmd_buf;
	int ret = count, result, i;
	char *end = NULL;

	if (!vsd) {
		private_seq_printf(m, "Can't ops the node!\n");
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
		mode = count > sizeof("mode") ? simple_strtoull(buf + sizeof("mode"), NULL, 0) : 0;
		/* a wrong mode stays: snapraw refuses it until there is a right one */
		snapraw_mode = mode;
		if (mode >= SNAPRAW_MODE_NUM) {
			ISP_WARNING("Can not support this snapraw mode!!!");
			ret = -1;
			goto out;
		}
		ISP_INFO("snapraw mode set to %d\n", snapraw_mode);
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

/* the VICs' sensors and inputs, their frames and DMA frames, and each error's count */
static int isp_vic_frd_show(struct seq_file *m, void *v)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(seq_to_subdev(m));
	int i, j;

	if (!vsd) {
		ISP_ERROR("The parameter is invalid!\n");
		return 0;
	}
	private_seq_printf(m, "vic index: %d, %d, %d  vic mux: 0x%x, 0x%x, 0x%x\n",
			   vsd->vinum[0], vsd->vinum[1], vsd->vinum[2],
			   vsd->mux[0], vsd->mux[1], vsd->mux[2]);
	private_seq_printf(m, " %d, %d, %d,    %d, %d, %d\n",
			   vsd->vic_frd_c[0], vsd->vic_frd_c[1], vsd->vic_frd_c[2],
			   vsd->vic_mdma_c[0], vsd->vic_mdma_c[1], vsd->vic_mdma_c[2]);
	/* the two DMA overflows are counted, but not shown */
	for (i = 0; i < VICNUM; i++)
		for (j = 0; j < VIC_ERR_INT; j++)
			private_seq_printf(m, "%d%s", vic_err[i][j], j < VIC_ERR_INT - 1 ? ", " : "\n");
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
		vsd->vinum[i] = 4;		/* no sensor */
		private_spin_lock_init(&vsd->pipo[i].lock);
	}
	vsd->dual.sensor_num = 1;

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
