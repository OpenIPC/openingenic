/*
 * T21 VIC: takes the sensor's data from the parallel port and passes it to
 * the ISP core, or to memory by its own DMA.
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
#include <linux/uaccess.h>
#include "include/tx-isp-debug.h"
#include "tx-isp-videobuf.h"
#include "tx-isp-vic.h"
#include "tiziano-core.h"

struct tx_isp_irq_device *test_addr;
unsigned int vic_frame_id;		/* the frames so far, for the ISP core */

static struct tx_isp_vic_device *dump_vsd;

/* errors: all of them, the vertical ones without a clock, and the first ones in detail */
#define VIC_ERR_LOG_NUM		1000
static unsigned int err_all;
static unsigned int async_vf;
static struct {
	unsigned int frame;
	unsigned int status;
} vic_err_log[VIC_ERR_LOG_NUM];

static struct tx_isp_vic_device *sd_to_vic(struct tx_isp_subdev *sd)
{
	struct tx_isp_vic_device *vsd = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	return IS_ERR_OR_NULL(vsd) ? NULL : vsd;
}

static unsigned int vic_resolution(struct tx_isp_vic_device *vsd)
{
	return (vsd->vin.mbus.width << 16) | vsd->vin.mbus.height;
}

static const unsigned short vic_dump_regs[] = {
	0x10, 0x0c, 0x14, 0x04, 0x18, 0x50, 0x00, 0x94, 0x98, 0x90, 0x9c, 0x3c, 0x40, 0x44,
	0x54, 0x58, 0x5c, 0x60, 0x64, 0x68, 0x6c, 0x70, 0x74, 0x04, 0x08, 0xdc, 0xb0,
};

void dump_vic_reg(struct tx_isp_vic_device *vsd)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(vic_dump_regs); i++)
		ISP_INFO("0x%x :0x%08x\n", vic_dump_regs[i], tx_isp_vic_readl(vsd, vic_dump_regs[i]));
}

void check_vic_error(void)
{
	dump_vic_reg(dump_vsd);
}

/* interrupt operations: the sources stay as they are, only the line is gated */
void tx_vic_enable_irq(void)
{
	struct tx_isp_vic_device *vsd = dump_vsd;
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

void tx_vic_disable_irq(void)
{
	struct tx_isp_vic_device *vsd = dump_vsd;
	struct tx_isp_irq_device *irq_dev = &vsd->sd.irqdev;
	unsigned long flags = 0;
	bool off = false;

	private_spin_lock_irqsave(&vsd->slock, flags);
	if (vsd->irq_state) {
		vsd->irq_state = 0;
		off = true;
		if (irq_dev->disable_irq) {
			ISP_INFO("%s, %d: irq = %d\n", __func__, __LINE__, irq_dev->irq);
			irq_dev->disable_irq(irq_dev);
		}
	}
	private_spin_unlock_irqrestore(&vsd->slock, flags);
	if (off)
		synchronize_irq(irq_dev->irq);	/* the thread may still run; was waited for under the lock */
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

static int tx_isp_vic_start(struct tx_isp_vic_device *vsd)
{
	struct tx_isp_sensor_attribute *attr = vsd->vin.attr;
	struct tx_isp_dvp_bus *dvp;
	unsigned int hsync, cfg;
	int type;

	if (IS_ERR_OR_NULL(attr)) {
		ISP_ERROR("%s[%d] no sensor\n", __func__, __LINE__);
		return -EINVAL;
	}
	switch (attr->dbus_type) {
	case TX_SENSOR_DATA_INTERFACE_DVP:
		break;
	case TX_SENSOR_DATA_INTERFACE_MIPI:
		ISP_WARNING("%s[%d] do not support mipi interface\n", __func__, __LINE__);
		return -1;
	default:
		ISP_WARNING("%s[%d] do not support this interface\n", __func__, __LINE__);
		return -1;
	}
	dvp = &attr->dvp;
	tx_isp_vic_writel(vsd, VIC_INTF_TYPE, INTF_TYPE_DVP);

	/* a bad format is reported, and the port still started, as raw8 */
	type = vic_dvp_data_type(vsd);
	cfg = type < 0 ? DVP_RAW8 : type;
	if (dvp->polar.hsync_polar == DVP_POLARITY_LOW)
		cfg |= HSYN_POLAR;
	if (dvp->polar.vsync_polar == DVP_POLARITY_LOW)
		cfg |= VSYN_POLAR;
	tx_isp_vic_writel(vsd, VIC_DB_CFG, cfg);

	hsync = (dvp->blanking.hblanking << 16) + vsd->vin.mbus.width;
	if (dvp->blanking.hblanking)
		tx_isp_vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING, hsync);
	if (dvp->blanking.vblanking)
		tx_isp_vic_writel(vsd, VIC_INPUT_VSYNC_BLANKING, dvp->blanking.vblanking);
	tx_isp_vic_writel(vsd, VIC_INPUT_HSYNC_BLANKING, hsync);
	tx_isp_vic_writel(vsd, VIC_RESOLUTION, vic_resolution(vsd));
	tx_isp_vic_writel(vsd, VIC_AB_VALUE, 33);
	tx_isp_vic_writel(vsd, VIC_FRM_ECC, attr->dvp.frame_ecc == 1 ? 0 : 3);

	tx_isp_vic_writel(vsd, VIC_CONTROL, REG_ENABLE);
	tx_isp_vic_writel(vsd, VIC_CONTROL, VIC_START);
	tx_isp_vic_writel(vsd, VIC_FIFO_LEVEL, 0x10000);
	return type < 0 ? -1 : 0;
}

static irqreturn_t isp_vic_interrupt_service_routine(struct tx_isp_subdev *sd, u32 status, bool *handled)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);
	unsigned int pending;

	if (!vsd)
		return IRQ_HANDLED;

	pending = ~tx_isp_vic_readl(vsd, VIC_INT_MASK) & tx_isp_vic_readl(vsd, VIC_INT_STA);
	tx_isp_vic_writel(vsd, VIC_INT_CLR, pending);

	if (pending & VIC_INT_ERRORS) {
		if (err_all < VIC_ERR_LOG_NUM) {
			vic_err_log[err_all].frame = vsd->vic_frd_c;
			vic_err_log[err_all].status = pending;
		}
		err_all++;
		ISP_ERROR("## VIC ERROR status = 0x%08x\n", pending);
	}
	if (pending & VIC_INT_ASYNC_VF)
		async_vf++;
	if (pending & VIC_INT_RESTART) {
		vsd->vic_restart_c++;
		tx_isp_vic_writel(vsd, VIC_CONTROL, tx_isp_vic_readl(vsd, VIC_CONTROL) | VIC_RESET);
		ISP_WARNING("## VIC ERROR status = 0x%08x,%d\n", pending, vsd->vic_frd_c);
	}
	if (pending & VIC_INT_DMA_DONE) {
		tx_isp_vic_writel(vsd, VIC_DMA_CTRL, 0);
		private_complete(&vsd->snap_comp);
	}
	if (pending & VIC_INT_FRAME_DONE)
		vsd->vic_frd_c++;
	vic_frame_id = vsd->vic_frd_c;

	return IRQ_HANDLED;
}

static int vic_sensor_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);

	if (!vsd)
		return 0;

	switch (cmd) {
	case TX_ISP_EVENT_SENSOR_PREPARE_CHANGE:
		tx_isp_vic_writel(vsd, VIC_CONTROL, GLB_SAFE_RST);
		return 0;
	case TX_ISP_EVENT_SENSOR_FINISH_CHANGE:
		return tx_isp_vic_start(vsd);
	default:
		return 0;
	}
}

static int vic_sensor_ops_sync_sensor_attr(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);

	if (!vsd) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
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
		tx_vic_enable_irq();
		vsd->state = TX_ISP_MODULE_INIT;
	} else {
		if (vsd->state == TX_ISP_MODULE_DEINIT)
			return 0;
		tx_vic_disable_irq();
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
		ret = tx_isp_vic_start(vsd);
		/*
		 * The original was "running" also when nothing was started, and the
		 * next try did nothing.  A DVP port runs also after a bad format.
		 */
		if (!ret || (!IS_ERR_OR_NULL(vsd->vin.attr) &&
			     vsd->vin.attr->dbus_type == TX_SENSOR_DATA_INTERFACE_DVP))
			vsd->state = TX_ISP_MODULE_RUNNING;
	} else if (vsd->state == TX_ISP_MODULE_RUNNING) {
		vsd->state = TX_ISP_MODULE_INIT;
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

static int vic_save_file(struct tx_isp_vic_device *vsd, size_t size)
{
	mm_segment_t old_fs;
	struct file *fd;
	ssize_t ret;

	fd = filp_open("/tmp/snap.raw", O_CREAT | O_WRONLY | O_TRUNC, 0766);
	if (IS_ERR(fd)) {
		ISP_WARNING("Failed to open /tmp/snap.raw\n");
		return PTR_ERR(fd);
	}
	old_fs = get_fs();
	set_fs(KERNEL_DS);
	ret = vfs_write(fd, vsd->snap_vaddr, size, &fd->f_pos);
	set_fs(old_fs);
	filp_close(fd, NULL);
	if (ret != size) {
		ISP_WARNING("Failed to write /tmp/snap.raw\n");
		return ret < 0 ? ret : -ENOSPC;
	}
	return 0;
}

/*
 * Save one of the sensor's frames as /tmp/snap.raw.  "saveraw" is for a
 * camera with no ISP memory to spare: it stops the output channels for a
 * moment and uses channel 0's first frame buffer.
 */
static int vic_snap(struct tx_isp_vic_device *vsd, bool borrow)
{
	unsigned int width = vsd->vin.mbus.width, height = vsd->vin.mbus.height;
	unsigned int size = width * 2 * height;
	unsigned int channels = 0;
	long left;
	int ret;

	if (borrow && (msca_ch_nrvbs < 2 || msca_ch_buf_gone)) {
		ISP_WARNING("nrvbs < 2, channel0 framesource memory no enough!!!!!!!!!\n");
		return -ENOMEM;
	}
	ISP_WARNING("width is %d, height is %d, imagesize is %d\n", width, height, size);
	if (width > VIC_DMA_OUTPUT_MAX_WIDTH) {
		ISP_WARNING("Can't output the width(%d)!\n", width);
		return -EINVAL;
	}
	vsd->snap_paddr = borrow ? msca_ch_buf_addr : isp_malloc_buffer(size);
	if (!vsd->snap_paddr)
		return -ENOMEM;
	vsd->snap_vaddr = paddr2vaddr(vsd->snap_paddr);
	if (borrow) {
		channels = system_reg_read(ISP_MSCA_CH_EN);
		system_reg_write(ISP_MSCA_CH_EN, 0);
		msleep(10);
	}

	dma_cache_sync(NULL, vsd->snap_vaddr, size, DMA_FROM_DEVICE);
	INIT_COMPLETION(vsd->snap_comp);
	tx_isp_vic_writel(vsd, VIC_DMA_RESET, 1);
	tx_isp_vic_writel(vsd, VIC_DMA_RESOLUTION, vic_resolution(vsd));
	tx_isp_vic_writel(vsd, VIC_DMA_Y_STRID, width * 2);
	tx_isp_vic_writel(vsd, VIC_DMA_Y_BUF, vsd->snap_paddr);
	tx_isp_vic_writel(vsd, VIC_DMA_CTRL, VIC_DMA_EN);

	/* without a sensor there is no interrupt: do not wait for ever */
	left = wait_for_completion_interruptible_timeout(&vsd->snap_comp, 5 * HZ);
	if (left <= 0) {
		tx_isp_vic_writel(vsd, VIC_DMA_CTRL, 0);
		msleep(100);		/* the frame on its way still goes to memory */
		ISP_WARNING("snapraw timeout!\n");
		ret = left ? -EINTR : -ETIMEDOUT;
	} else {
		dma_cache_sync(NULL, vsd->snap_vaddr, size, DMA_FROM_DEVICE);
		ret = vic_save_file(vsd, size);
	}

	if (borrow)
		system_reg_write(ISP_MSCA_CH_EN, channels);
	else
		isp_free_buffer(vsd->snap_paddr);
	vsd->snap_paddr = 0;
	return ret;
}

static const char * const vic_cmd_help[] = {
	"help:\n",
	"\t cmd:\n",
	"\t  1. snapraw\n",
	"\t\t\t use cmd \" snapraw\" you should set ispmem first!!!!!\n",
	"\t\t\t please use this cmd: \n\t\"echo snapraw > /proc/jz/isp/isp-w02\"\n",
	"\t  2. saveraw\n",
	"\t\t\t please use this cmd: \n\t\"echo saveraw > /proc/jz/isp/isp-w02\"\n",
};

static ssize_t isp_vic_cmd_set(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct seq_file *m = file->private_data;
	struct tx_isp_module *module = m->private;
	struct tx_isp_vic_device *vsd = IS_ERR_OR_NULL(module) ? NULL : sd_to_vic(module_to_subdev(module));
	char buf[8] = "";		/* only the first word counts */
	bool save;
	int ret, i;

	ISP_INFO("count is %d\n", count);
	if (!vsd) {
		ISP_ERROR("Can't ops the node!\n");
		return -ENODEV;
	}
	if (private_copy_from_user(buf, buffer, min(count, sizeof(buf) - 1)))
		return -EFAULT;

	save = !strcmp(buf, "saveraw");
	if (save || !strcmp(buf, "snapraw")) {
		private_mutex_lock(&vsd->snap_mlock);
		if (save)
			private_mutex_lock(&msca_ch_mlock);	/* a stop waits for the frame */
		ret = vic_snap(vsd, save);
		if (save)
			private_mutex_unlock(&msca_ch_mlock);
		private_mutex_unlock(&vsd->snap_mlock);
		if (ret)
			return ret;
	} else if (!strncmp(buf, "help", 4)) {
		for (i = 0; i < ARRAY_SIZE(vic_cmd_help); i++)
			ISP_WARNING("%s", vic_cmd_help[i]);
	}
	return count;
}

/* the frames, the restarts, the errors, those of the vertical sync, and the first errors */
static int isp_vic_frd_show(struct seq_file *m, void *v)
{
	struct tx_isp_module *module = m->private;
	struct tx_isp_vic_device *vsd = IS_ERR_OR_NULL(module) ? NULL : sd_to_vic(module_to_subdev(module));
	int len = 0;
	int i;

	if (!vsd) {
		ISP_ERROR("The parameter is invalid!\n");
		return 0;
	}
	len += private_seq_printf(m, " %d\n", vsd->vic_frd_c);
	len += private_seq_printf(m, " %d\n", vsd->vic_restart_c);
	len += private_seq_printf(m, " %d\n", err_all);
	len += private_seq_printf(m, " %d\n", async_vf);
	for (i = 0; i < err_all && i < VIC_ERR_LOG_NUM; i++)
		len += private_seq_printf(m, "frame id: %d, status is 0x%x \n",
					  vic_err_log[i].frame, vic_err_log[i].status);
	return len;
}

static int dump_isp_vic_frd_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, isp_vic_frd_show, PDE_DATA(inode), 1024);
}

static struct file_operations isp_vic_frd_fops = {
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
	vsd->state = TX_ISP_MODULE_SLAKE;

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
	test_addr = &sd->irqdev;
	return 0;
}

static int __txx_remove tx_isp_vic_remove(struct platform_device *pdev)
{
	struct tx_isp_module *module = private_platform_get_drvdata(pdev);
	struct tx_isp_subdev *sd = IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
	struct tx_isp_vic_device *vsd = sd_to_vic(sd);

	private_platform_set_drvdata(pdev, NULL);
	if (!vsd)
		return 0;
	tx_isp_subdev_deinit(sd);
	dump_vsd = NULL;
	test_addr = NULL;
	private_kfree(vsd);
	return 0;
}

struct platform_driver tx_isp_vic_driver = {
	.probe = tx_isp_vic_probe,
	.remove = txx_remove_p(tx_isp_vic_remove),
	.driver = {
		.name = TX_ISP_VIC_NAME,
		.owner = THIS_MODULE,
	},
};
