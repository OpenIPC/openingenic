/*
 * T41 ISP driver
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/delay.h>
#include <linux/mm.h>

#include "tx-isp-csi.h"
#include <txx-funcs.h>
#include "../../compat/isp-clk.h"

void dump_csi_reg(struct tx_isp_csi_device *csd)
{
	ISP_PRINT(ISP_INFO_LEVEL,"****>>>>> dump csi reg <<<<<******\n");
	ISP_PRINT(ISP_INFO_LEVEL,"**********VERSION =%08x\n", csi_core_read(csd, VERSION));
	ISP_PRINT(ISP_INFO_LEVEL,"**********N_LANES =%08x\n", csi_core_read(csd, N_LANES));
	ISP_PRINT(ISP_INFO_LEVEL,"**********PHY_SHUTDOWNZ = %08x\n", csi_core_read(csd, PHY_SHUTDOWNZ));
	ISP_PRINT(ISP_INFO_LEVEL,"**********DPHY_RSTZ = %08x\n", csi_core_read(csd, DPHY_RSTZ));
	ISP_PRINT(ISP_INFO_LEVEL,"**********CSI2_RESETN =%08x\n", csi_core_read(csd, CSI2_RESETN));
	ISP_PRINT(ISP_INFO_LEVEL,"**********PHY_STATE = %08x\n", csi_core_read(csd, PHY_STATE));
	ISP_PRINT(ISP_INFO_LEVEL,"**********DATA_IDS_1 = %08x\n", csi_core_read(csd, DATA_IDS_1));
	ISP_PRINT(ISP_INFO_LEVEL,"**********DATA_IDS_2 = %08x\n", csi_core_read(csd, DATA_IDS_2));
	ISP_PRINT(ISP_INFO_LEVEL,"**********ERR1 = %08x\n", csi_core_read(csd, ERR1));
	ISP_PRINT(ISP_INFO_LEVEL,"**********ERR2 = %08x\n", csi_core_read(csd, ERR2));
	ISP_PRINT(ISP_INFO_LEVEL,"**********MASK1 =%08x\n", csi_core_read(csd, MASK1));
	ISP_PRINT(ISP_INFO_LEVEL,"**********MASK2 =%08x\n", csi_core_read(csd, MASK2));
	ISP_PRINT(ISP_INFO_LEVEL,"**********PHY_TST_CTRL0 = %08x\n", csi_core_read(csd, PHY_TST_CTRL0));
	ISP_PRINT(ISP_INFO_LEVEL,"**********PHY_TST_CTRL1 = %08x\n", csi_core_read(csd, PHY_TST_CTRL1));
}
static struct tx_isp_csi_device *dump_csd;
void check_csi_error(void) {

	unsigned int temp1, temp2;
	while(1){
		dump_csi_reg(dump_csd);
		temp1 = csi_core_read(dump_csd, ERR1);
		temp2 = csi_core_read(dump_csd, ERR2);
		if(temp1 != 0)
			ISP_PRINT(ISP_INFO_LEVEL,"error-------- 1:0x%08x\n", temp1);
		if(temp2 != 0)
			ISP_PRINT(ISP_INFO_LEVEL,"error-------- 2:0x%08x\n", temp2);
	}
}

static struct tx_isp_csi_device *sd_to_csd(struct tx_isp_subdev *sd)
{
	struct tx_isp_csi_device *csd = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);

	return IS_ERR_OR_NULL(csd) ? NULL : csd;
}

static void csi_set_state(struct tx_isp_csi_device *csd, int vinum, int state)
{
	unsigned long flags = 0;

	private_spin_lock_irqsave(&csd->slock, flags);
	csd->state[vinum] = state;
	private_spin_unlock_irqrestore(&csd->slock, flags);
}

static void csi_get(struct tx_isp_csi_device *csd)
{
	unsigned long flags = 0;

	private_spin_lock_irqsave(&csd->slock, flags);
	csd->users++;
	private_spin_unlock_irqrestore(&csd->slock, flags);
}

static void csi_phy_write_lanes(struct tx_isp_csi_device *csd, unsigned int reg, unsigned int value)
{
	int i;

	for (i = 0; i < PHY_LANE_NUM; i++)
		csi_phy_write(csd, reg + i * PHY_LANE_SIZE, value);
}

static void mipi_phy_start(struct tx_isp_csi_device *csd, struct tx_isp_mipi_bus *mipi)
{
	int settle;

	csi_core_write(csd, PHY_SHUTDOWNZ, 0xffffffff);
	csi_core_write(csd, DPHY_RSTZ, 0xffffffff);
	csi_core_write(csd, CSI2_RESETN, 0xffffffff);
	private_mdelay(1);
	if (csd->users == 0) {
		csi_core_write(csd, DPHY_RSTZ, 0);
		private_msleep(1);
		csi_core_write(csd, N_LANES, mipi->lans - 1);
		csi_core_write(csd, MIPI_RX_CTRL, 3);
		csi_core_write(csd, MASK1, 0xffffffff);
		csi_core_write(csd, MASK2, 0xffffffff);
		csi_core_write(csd, DPHY_RSTZ, 1);
		csi_get(csd);
	}
	private_mdelay(1);

	csi_phy_write(csd, PHY_CRTL0, 0x7d);
	csi_phy_write_lanes(csd, CK_LANE_CONFIG, 0x3f);
	if (mipi->settle_time_apative_en)
		return;
	/* the lane clock is in MHz */
	settle = 115 * (int)mipi->clk / 2000 + 4;
	if (settle < 0 || settle > 255)
		settle = 255;
	ISP_INFO("csi settle_time = 0x%x\n", settle);
	csi_phy_write_lanes(csd, CK_LANE_SETTLE_TIME, settle);
}

/* the parallel port shares the PHY's pins */
static void dvp_phy_start(struct tx_isp_csi_device *csd)
{
	if (csd->users == 0) {
		csi_core_write(csd, DPHY_RSTZ, 0);
		private_msleep(1);
		csi_core_write(csd, DPHY_RSTZ, 1);
		csi_get(csd);
	}
	csi_phy_write(csd, PHY_CRTL0, 0x7d);
	csi_phy_write(csd, PHY_MODE, PHY_MODE_DVP);
}

static void lvds_phy_start(struct tx_isp_csi_device *csd)
{
	const unsigned int settle = 0x2d;

	csi_core_write(csd, PHY_SHUTDOWNZ, 0xffffffff);
	csi_core_write(csd, DPHY_RSTZ, 0xffffffff);
	csi_core_write(csd, CSI2_RESETN, 0xffffffff);
	private_msleep(1);
	csi_core_write(csd, DPHY_RSTZ, 0);
	csi_core_write(csd, N_LANES, 1);
	csi_core_write(csd, MIPI_RX_CTRL, 3);
	csi_core_write(csd, MASK1, 0xffffffff);
	csi_core_write(csd, MASK2, 0xffffffff);
	csi_core_write(csd, DPHY_RSTZ, 1);
	private_msleep(1);
	private_msleep(1);

	csi_phy_write(csd, PHY_CRTL0, 0x7d);
	csi_phy_write_lanes(csd, CK_LANE_CONFIG, 0x3f);
	csi_phy_write_lanes(csd, CK_LANE_SETTLE_TIME, settle);
	csi_phy_write(csd, PHY_CRTL1, 0x3e);
	csi_phy_write(csd, PHY_MODE, PHY_MODE_LVDS);
	csi_phy_write(csd, PHY_LVDS_LANES, 0xf);
	ISP_INFO("[%s %d] csi settle_time = 0x%x\n", __func__, __LINE__, settle);
	private_msleep(10);
}

static int mipi_phy_stream_on(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_csi_device *csd = sd_to_csd(sd);
	struct tx_isp_sensor_attribute *attr;

	if (!csd)
		return -EINVAL;
	if (csd->state[init->vinum] < TX_ISP_MODULE_ACTIVATE || !init->enable)
		return 0;

	attr = csd->vin[init->vinum].attr;
	/* no sensor, or one that is gone */
	if (!attr)
		return 0;
	switch (attr->dbus_type) {
	case TX_SENSOR_DATA_INTERFACE_MIPI:
		mipi_phy_start(csd, &attr->mipi);
		break;
	case TX_SENSOR_DATA_INTERFACE_DVP:
		dvp_phy_start(csd);
		break;
	case TX_SENSOR_DATA_INTERFACE_LVDS:
		lvds_phy_start(csd);
		break;
	default:
		ISP_WARNING("The sensor dbus_type is %d\n", attr->dbus_type);
		break;
	}
	return 0;
}

static int csi_phy_start(struct tx_isp_csi_device *csd, int vinum)
{
	struct tx_isp_initarg init = { .enable = 1, .vinum = vinum };
	int i;

	if ((unsigned int)vinum >= CSINUM)
		return -EINVAL;

	csd->mipi_num = 0;
	for (i = 0; i < CSINUM; i++)
		if (csd->vin[i].attr && csd->vin[i].attr->dbus_type == TX_SENSOR_DATA_INTERFACE_MIPI)
			csd->mipi_num++;

	mipi_phy_stream_on(&csd->sd, &init);
	csi_set_state(csd, vinum, TX_ISP_MODULE_RUNNING);
	return 0;
}

static int csi_sensor_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	struct tx_isp_csi_device *csd = IS_ERR_OR_NULL(sd) ? NULL : sd_to_csi_device(sd);

	if(IS_ERR_OR_NULL(csd))
		return 0;

	switch(cmd){
	case TX_ISP_EVENT_SENSOR_WDR:
		csi_phy_start(csd, ((struct tx_isp_initarg *)arg)->vinum);
		break;
	default:
		break;
	}
	return 0;
}

static void csi_clks_ops(struct tx_isp_subdev *sd, int on)
{
	struct clk **clks = sd->clks;
	int i;

	if (IS_ERR_OR_NULL(clks))
		return;

	if (on) {
		for (i = 0; i < sd->clk_num; i++)
			private_clk_prepare_enable(clks[i]);
	} else {
		for (i = sd->clk_num - 1; i >= 0; i--)
			private_clk_disable_unprepare(clks[i]);
	}
}

/* the hardware is set up when the stream starts, see csi_phy_start() */
static int csi_core_ops_init(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_csi_device *csd = IS_ERR_OR_NULL(sd) ? NULL : sd_to_csi_device(sd);
	unsigned long flags = 0;

	if (IS_ERR_OR_NULL(csd)) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	if ((unsigned int)init->vinum >= CSINUM)
		return -EINVAL;

	private_spin_lock_irqsave(&csd->slock, flags);
	if (init->enable) {
		csd->state[init->vinum] = TX_ISP_MODULE_INIT;
	} else if (csd->users) {
		csi_core_write(csd, PHY_SHUTDOWNZ, 0);
		csi_core_write(csd, DPHY_RSTZ, 0);
		csi_core_write(csd, CSI2_RESETN, 0);
		csd->state[init->vinum] = TX_ISP_MODULE_DEINIT;
		csd->users--;
	}
	private_spin_unlock_irqrestore(&csd->slock, flags);
	return 0;
}

static int csi_sensor_ops_sync_sensor_attr(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_csi_device *csd = IS_ERR_OR_NULL(sd) ? NULL : sd_to_csi_device(sd);
	if(IS_ERR_OR_NULL(csd)){
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	if (arg) {
		struct tx_isp_video_in *vin = arg;

		if (vin->info->sensor_id >= CSINUM)
			return -EINVAL;
		memcpy(&csd->vin[vin->info->sensor_id], vin, sizeof(*vin));
	} else {
		memset(csd->vin, 0, sizeof(csd->vin));
	}
	return 0;
}

static int csi_video_s_stream(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_csi_device *csd = IS_ERR_OR_NULL(sd) ? NULL : sd_to_csi_device(sd);

	if(IS_ERR_OR_NULL(csd)){
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	if ((unsigned int)init->vinum >= CSINUM)
		return -EINVAL;
	if (init->enable)
		return csi_phy_start(csd, init->vinum);
	csi_set_state(csd, init->vinum, TX_ISP_MODULE_INIT);
	return 0;
}

static int tx_isp_csi_activate_subdev(struct tx_isp_subdev *sd)
{
	struct tx_isp_csi_device *csd = sd_to_csd(sd);
	unsigned long flags = 0;
	int i;

	if (!csd)
		return -EINVAL;

	private_spin_lock_irqsave(&csd->slock, flags);
	for (i = 0; i < CSINUM; i++)
		if (csd->state[i] == TX_ISP_MODULE_SLAKE)
			csd->state[i] = TX_ISP_MODULE_ACTIVATE;
	private_spin_unlock_irqrestore(&csd->slock, flags);

	/* outside of the spinlock, since it may sleep */
	csi_clks_ops(sd, 1);
	return 0;
}

static int tx_isp_csi_slake_subdev(struct tx_isp_subdev *sd)
{
	struct tx_isp_csi_device *csd = sd_to_csd(sd);
	struct tx_isp_initarg init = { .enable = 0 };
	unsigned long flags = 0;
	int i;

	if (!csd)
		return -EINVAL;

	for (i = 0; i < CSINUM; i++) {
		init.vinum = i;
		if (csd->state[i] == TX_ISP_MODULE_RUNNING)
			csi_video_s_stream(sd, &init);
		if (csd->state[i] == TX_ISP_MODULE_INIT)
			csi_core_ops_init(sd, &init);
		private_spin_lock_irqsave(&csd->slock, flags);
		if (csd->state[i] == TX_ISP_MODULE_ACTIVATE)
			csd->state[i] = TX_ISP_MODULE_SLAKE;
		private_spin_unlock_irqrestore(&csd->slock, flags);
	}
	csi_clks_ops(sd, 0);
	return 0;
}

static int tx_isp_csi_suspend_module(struct tx_isp_subdev *sd)
{
	if (!sd_to_csd(sd))
		return -EINVAL;
	ISP_INFO("[%s %d] Enter the suspend ... \n", __func__, __LINE__);
	return 0;
}

/* the PHY lost its settings */
static int tx_isp_csi_resume_module(struct tx_isp_subdev *sd)
{
	struct tx_isp_csi_device *csd = sd_to_csd(sd);
	struct tx_isp_initarg init = { .enable = 1, .vinum = 0 };

	if (!csd)
		return -EINVAL;
	ISP_INFO("[%s %d] Enter the resume ... \n", __func__, __LINE__);
	csd->users--;
	mipi_phy_stream_on(sd, &init);
	return 0;
}

static struct tx_isp_subdev_internal_ops csi_subdev_internal_ops ={
	.activate_module = tx_isp_csi_activate_subdev,
	.slake_module = tx_isp_csi_slake_subdev,
	.suspend_module = tx_isp_csi_suspend_module,
	.resume_module = tx_isp_csi_resume_module,
};

static struct tx_isp_subdev_core_ops csi_core_ops = {
	.init = csi_core_ops_init,
};

static struct tx_isp_subdev_video_ops csi_video_ops = {
	.s_stream = csi_video_s_stream,
};

static struct tx_isp_subdev_sensor_ops csi_sensor_ops = {
	.sync_sensor_attr = csi_sensor_ops_sync_sensor_attr,
	.ioctl = csi_sensor_ops_ioctl,
};

static struct tx_isp_subdev_ops csi_subdev_ops = {
	.core = &csi_core_ops,
	.video = &csi_video_ops,
	.sensor = &csi_sensor_ops,
	.internal = &csi_subdev_internal_ops,
};

/* a length returned here makes seq_file drop the text: the node is always empty */
static int isp_csi_show(struct seq_file *m, void *v)
{
	struct tx_isp_module *module = m->private;
	struct tx_isp_csi_device *csd = sd_to_csd(IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module));
	unsigned int err1, err2;
	struct clk *clk;
	int len = 0;

	if (!csd) {
		ISP_ERROR("The parameter is invalid!\n");
		return 0;
	}
	clk = isp_clk_hold("csi");
	err1 = csi_core_read(csd, ERR1);
	err2 = csi_core_read(csd, ERR2);
	if (err1 != 0) {
		seq_printf(m, "0x0020 is  0x%08x\n", err1);
		len += m->count;
	}
	if (err2 != 0) {
		seq_printf(m, "0x0024 is  0x%08x\n", err2);
		len += m->count;
	}
	if (err1 != 0 || err2 != 0) {
		seq_printf(m, "0x0014 is  0x%08x\n", csi_core_read(csd, PHY_STATE));
		len += m->count;
	}
	isp_clk_release(clk);
	return len;
}

static char csi_cmd_buf[32];

/* "reset": start the PHY again */
static ssize_t isp_csi_cmd_set(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct seq_file *m = file->private_data;
	struct tx_isp_module *module = m->private;
	struct tx_isp_csi_device *csd = sd_to_csd(IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module));
	ssize_t ret = count;
	char *buf = csi_cmd_buf;
	struct clk *clk;

	if (!csd) {
		seq_printf(m, "Can't ops the node!\n");
		return m->count;
	}
	if (count > sizeof(csi_cmd_buf)) {
		buf = private_kmalloc(count + 1, GFP_KERNEL);
		if (!buf)
			return -ENOMEM;
	}
	if (private_copy_from_user(buf, buffer, count)) {
		ret = -EFAULT;
	} else if (!strncmp(buf, "reset", 5)) {
		printk("mipi reset start ...\n");
		clk = isp_clk_hold("csi");
		tx_isp_stream_lock();
		csi_set_state(csd, 0, TX_ISP_MODULE_INIT);
		csi_phy_start(csd, 0);
		tx_isp_stream_unlock();
		isp_clk_release(clk);
		printk("mipi reset end ...\n");
	}
	if (buf != csi_cmd_buf)
		private_kfree(buf);
	return ret;
}

static int dump_isp_csi_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, isp_csi_show, PDE_DATA(inode), 1024);
}

static struct file_operations isp_csi_fops ={
	.read = private_seq_read,
	.open = dump_isp_csi_open,
	.llseek = private_seq_lseek,
	.release = private_single_release,
	.write = isp_csi_cmd_set,
};

static int tx_isp_csi_probe(struct platform_device *pdev)
{
	struct tx_isp_csi_device *csd = NULL;
	struct tx_isp_subdev *sd = NULL;
	struct tx_isp_device_descriptor *desc = NULL;
	struct resource *res = NULL;
	int i, ret = ISP_SUCCESS;

	csd = (struct tx_isp_csi_device *)private_kmalloc(sizeof(*csd), GFP_KERNEL);
	if(!csd){
		ISP_ERROR("Failed to allocate csi device\n");
		ret = -ENOMEM;
		goto exit;
	}
	memset(csd, 0, sizeof(*csd));

	desc = pdev->dev.platform_data;
	sd = &csd->sd;
	ret = tx_isp_subdev_init(pdev, sd, &csi_subdev_ops);
	if(ret){
		ISP_ERROR("Failed to init isp module(%d.%d)\n", desc->parentid, desc->unitid);
		ret = -ENOMEM;
		goto failed_to_ispmodule;
	}

	res = private_request_mem_region(MIPI_PHY_IOBASE,
					 0x1000, "mipi-phy");
	if (!res) {
		ISP_ERROR("%s[%d] Not enough memory for resources\n", __func__,__LINE__);
		ret = -EBUSY;
		goto failed_req;
	}

	csd->phy_base = private_ioremap(res->start, res->end - res->start + 1);
	if (!csd->phy_base) {
		ISP_ERROR("%s[%d] Unable to ioremap registers\n", __func__,__LINE__);
		ret = -ENXIO;
		goto failed_ioremap;
	}
	csd->phy_res = res;
	tx_isp_set_subdev_debugops(sd, &isp_csi_fops);
	private_spin_lock_init(&csd->slock);
	private_mutex_init(&csd->mlock);
	private_platform_set_drvdata(pdev, &sd->module);
	for (i = 0; i < CSINUM; i++)
		csd->state[i] = TX_ISP_MODULE_SLAKE;
	tx_isp_set_subdevdata(sd, csd);

	dump_csd = csd;
	return ISP_SUCCESS;
failed_ioremap:
	private_release_mem_region(res->start, res->end - res->start + 1);
failed_req:
	tx_isp_subdev_deinit(sd);
failed_to_ispmodule:
	private_kfree(csd);
exit:
	return ret;
}

static int __exit tx_isp_csi_remove(struct platform_device *pdev)
{
	struct tx_isp_module *module = private_platform_get_drvdata(pdev);
	struct tx_isp_subdev *sd = IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
	struct tx_isp_csi_device *csd = IS_ERR_OR_NULL(sd) ? NULL : sd_to_csi_device(sd);
	struct resource *res = csd->phy_res;
	struct clk *clk;

	dump_csd = NULL;
	clk = isp_clk_hold("csi");
	csi_core_write(csd, CSI2_RESETN, 0);
	csi_core_write(csd, CSI2_RESETN, 1);
	isp_clk_release(clk);
	private_platform_set_drvdata(pdev, NULL);

	private_iounmap(csd->phy_base);
	private_release_mem_region(res->start, res->end - res->start + 1);
	tx_isp_subdev_deinit(sd);
	private_kfree(csd);
	return 0;
}

struct platform_driver tx_isp_csi_driver = {
	.probe = tx_isp_csi_probe,
	.remove = __exit_p(tx_isp_csi_remove),
	.driver = {
		.name = TX_ISP_CSI_NAME,
		.owner = THIS_MODULE,
	},
};
