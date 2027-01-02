/*
 * T40 ISP driver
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
	ISP_PRINT(ISP_INFO_LEVEL,"**********VERSION =%08x\n", csi_core_read(csd, 0, VERSION));
	ISP_PRINT(ISP_INFO_LEVEL,"**********N_LANES =%08x\n", csi_core_read(csd, 0, N_LANES));
	ISP_PRINT(ISP_INFO_LEVEL,"**********PHY_SHUTDOWNZ = %08x\n", csi_core_read(csd, 0, PHY_SHUTDOWNZ));
	ISP_PRINT(ISP_INFO_LEVEL,"**********DPHY_RSTZ = %08x\n", csi_core_read(csd, 0, DPHY_RSTZ));
	ISP_PRINT(ISP_INFO_LEVEL,"**********CSI2_RESETN =%08x\n", csi_core_read(csd, 0, CSI2_RESETN));
	ISP_PRINT(ISP_INFO_LEVEL,"**********PHY_STATE = %08x\n", csi_core_read(csd, 0, PHY_STATE));
	ISP_PRINT(ISP_INFO_LEVEL,"**********DATA_IDS_1 = %08x\n", csi_core_read(csd, 0, DATA_IDS_1));
	ISP_PRINT(ISP_INFO_LEVEL,"**********DATA_IDS_2 = %08x\n", csi_core_read(csd, 0, DATA_IDS_2));
	ISP_PRINT(ISP_INFO_LEVEL,"**********ERR1 = %08x\n", csi_core_read(csd, 0, ERR1));
	ISP_PRINT(ISP_INFO_LEVEL,"**********ERR2 = %08x\n", csi_core_read(csd, 0, ERR2));
	ISP_PRINT(ISP_INFO_LEVEL,"**********MASK1 =%08x\n", csi_core_read(csd, 0, MASK1));
	ISP_PRINT(ISP_INFO_LEVEL,"**********MASK2 =%08x\n", csi_core_read(csd, 0, MASK2));
	ISP_PRINT(ISP_INFO_LEVEL,"**********PHY_TST_CTRL0 = %08x\n", csi_core_read(csd, 0, PHY_TST_CTRL0));
}
static struct tx_isp_csi_device *dump_csd;
void check_csi_error(void) {

	unsigned int temp1, temp2;
	while(1){
		dump_csi_reg(dump_csd);
		temp1 = csi_core_read(dump_csd, 0, ERR1);
		temp2 = csi_core_read(dump_csd, 0, ERR2);
		if(temp1 != 0)
			ISP_PRINT(ISP_INFO_LEVEL,"error-------- 1:0x%08x\n", temp1);
		if(temp2 != 0)
			ISP_PRINT(ISP_INFO_LEVEL,"error-------- 2:0x%08x\n", temp2);
	}
}

static struct tx_isp_sensor_attribute *csi_attr(struct tx_isp_csi_device *csd, unsigned int vinum)
{
	return vinum < CSI_VIN_NUM ? csd->vin[vinum].attr : NULL;
}

static bool csi_attr_is_mipi(struct tx_isp_sensor_attribute *attr)
{
	return attr && attr->dbus_type == TX_SENSOR_DATA_INTERFACE_MIPI;
}

static int csi_state(struct tx_isp_csi_device *csd, unsigned int vinum)
{
	return vinum < CSI_VIN_NUM ? csd->state[vinum] : TX_ISP_MODULE_UNDEFINE;
}

static void csi_set_state(struct tx_isp_csi_device *csd, unsigned int vinum, int state)
{
	unsigned long flags = 0;

	if (vinum >= CSI_VIN_NUM)
		return;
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

/* The settle time for the lane clock (MHz) that the sensor's driver gives. */
static unsigned int settle_time_cal(int clk)
{
	static const struct {
		unsigned short from;	/* up to the next one's */
		unsigned char time;
	} range[] = {
		{   80, 0x02 }, {  110, 0x03 }, {  150, 0x06 }, {  300, 0x08 },
		{  400, 0x0b }, {  500, 0x0e }, {  600, 0x10 }, {  700, 0x12 },
		{  800, 0x16 }, { 1000, 0x1e }, { 1200, 0x23 }, { 1400, 0x2d },
		{ 1600, 0x32 }, { 1800, 0x37 }, { 2000, 0x3c }, { 2200, 0x41 },
	};
	int i;

	if (clk < 80 || clk >= 2400)
		return 0x46;
	for (i = ARRAY_SIZE(range) - 1; clk < range[i].from; i--)
		;
	return range[i].time;
}

/* the PHY's lanes: how they are used, and their settle times */
static void csi_phy_lanes(struct tx_isp_csi_device *csd, struct tx_isp_sensor_attribute *attr, unsigned int config)
{
	unsigned int settle = 0;
	int i;

	for (i = 0; i < 6; i++)
		csi_phy_write(csd, CK_LANE_CONFIG + i * PHY_LANE_SIZE, config);

	if (!attr->mipi.settle_time_apative_en)
		settle = settle_time_cal(attr->mipi.clk);
	for (i = 0; i < 5; i++)
		csi_phy_write(csd, CK_LANE_SETTLE_TIME + i * PHY_LANE_SIZE, settle);
	private_msleep(10);
}

/* one MIPI sensor: up to four lanes on core 0, or two on core 1 */
static void csi_phy_start_single(struct tx_isp_csi_device *csd, struct tx_isp_sensor_attribute *attr)
{
	unsigned int index;

	if (!attr)
		return;
	if (attr->dbus_type != TX_SENSOR_DATA_INTERFACE_MIPI) {
		if (attr->dbus_type != TX_SENSOR_DATA_INTERFACE_DVP)
			ISP_WARNING("The sensor dbus_type is %d\n", attr->dbus_type);
		return;
	}
	index = attr->mipi.index;
	if (index >= CSI_CORE_NUM)
		return;

	if (csd->users == 0) {
		csi_core_write(csd, 0, DPHY_RSTZ, 0);
		private_msleep(1);
		csi_core_write(csd, 0, DPHY_RSTZ, 1);
		csi_get(csd);
	}
	csi_core_write(csd, index, N_LANES, attr->mipi.lans - 1);
	csi_core_write(csd, index, MIPI_RX_CTRL, attr->mipi.lans == 4 ? 0xf : 3);
	csi_core_write(csd, index, PHY_SHUTDOWNZ, 0);
	private_msleep(1);
	csi_core_write(csd, index, CSI2_RESETN, 0);
	private_msleep(1);
	csi_core_write(csd, index, CSI2_RESETN, 1);
	private_msleep(1);
	csi_core_write(csd, index, MASK1, 0xffffffff);
	csi_core_write(csd, index, MASK2, 0xffffffff);
	private_msleep(1);

	csi_phy_write(csd, PHY_CRTL0, 0x7d);
	csi_core_write(csd, 0, CSI_PHY_SPLIT, index == 1);
	csi_phy_write(csd, PHY_CRTL1, index == 1 ? 0x5f : 0x1f);
	csi_phy_lanes(csd, attr, index == 0 ? 0x3f : 0xf);
}

/* two MIPI sensors: two lanes on each core, both set up with the first that starts */
static void csi_phy_start_both(struct tx_isp_csi_device *csd, struct tx_isp_sensor_attribute *attr)
{
	struct tx_isp_sensor_attribute *first = csd->vin[0].attr;
	struct tx_isp_sensor_attribute *second = csd->vin[csi_attr_is_mipi(csd->vin[1].attr) ? 1 : 2].attr;
	int i;

	if (csd->users || !first || !second || !attr)
		return;

	csi_core_write(csd, 0, DPHY_RSTZ, 0);
	private_msleep(1);
	csi_core_write(csd, 0, DPHY_RSTZ, 1);
	csi_core_write(csd, 0, N_LANES, first->mipi.lans - 1);
	csi_core_write(csd, 1, N_LANES, second->mipi.lans - 1);
	for (i = 0; i < CSI_CORE_NUM; i++)
		csi_core_write(csd, i, MIPI_RX_CTRL, 3);
	for (i = 0; i < CSI_CORE_NUM; i++) {
		csi_core_write(csd, i, PHY_SHUTDOWNZ, 0);
		private_msleep(1);
	}
	for (i = 0; i < CSI_CORE_NUM; i++) {
		csi_core_write(csd, i, CSI2_RESETN, 0);
		private_msleep(1);
	}
	for (i = 0; i < CSI_CORE_NUM; i++) {
		csi_core_write(csd, i, CSI2_RESETN, 1);
		private_msleep(1);
	}
	for (i = 0; i < CSI_CORE_NUM; i++)
		csi_core_write(csd, i, MASK1, 0xffffffff);
	for (i = 0; i < CSI_CORE_NUM; i++)
		csi_core_write(csd, i, MASK2, 0xffffffff);
	private_msleep(1);

	csi_phy_write(csd, PHY_CRTL0, 0x7d);
	csi_core_write(csd, 0, CSI_PHY_SPLIT, 1);
	csi_phy_write(csd, PHY_CRTL1, 0x5f);
	csi_phy_lanes(csd, attr, 0xf);
	csi_get(csd);
}

static int csi_phy_start(struct tx_isp_csi_device *csd, unsigned int vinum)
{
	int i, mipi_num = 0, index1_num = 0;

	for (i = 0; i < CSI_VIN_NUM; i++) {
		if (csi_attr_is_mipi(csd->vin[i].attr)) {
			mipi_num++;
			if (csd->vin[i].attr->mipi.index == 1)
				index1_num++;
		}
	}
	csd->mipi_num = mipi_num;
	if (mipi_num > 2 || index1_num > 1)
		ISP_ERROR("[ %s:%d ] Can not support more than 2(%d) mipi sensor Or Index(%d) set Error\n ",
			  __func__, __LINE__, mipi_num, index1_num);

	if (csi_state(csd, vinum) >= TX_ISP_MODULE_ACTIVATE) {
		if (mipi_num == 1)
			csi_phy_start_single(csd, csi_attr(csd, vinum));
		else if (mipi_num == 2)
			csi_phy_start_both(csd, csi_attr(csd, vinum));
	}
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
	case TX_ISP_EVENT_DUAL_MODE:
		memcpy(&csd->dual, arg, sizeof(csd->dual));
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
	int i, cores;

	if (IS_ERR_OR_NULL(csd)) {
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}
	if ((unsigned int)init->vinum >= CSI_VIN_NUM)
		return -EINVAL;

	private_spin_lock_irqsave(&csd->slock, flags);
	if (init->enable) {
		csd->state[init->vinum] = TX_ISP_MODULE_INIT;
	} else if (csd->users) {
		cores = csd->mipi_num == 1 || csd->mipi_num == 2 ? csd->mipi_num : 0;
		for (i = 0; i < cores; i++)
			csi_core_write(csd, i, PHY_SHUTDOWNZ, 0);
		for (i = 0; i < cores; i++)
			csi_core_write(csd, i, DPHY_RSTZ, 0);
		for (i = 0; i < cores; i++)
			csi_core_write(csd, i, CSI2_RESETN, 0);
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

		if (vin->info->sensor_id >= CSI_VIN_NUM)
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
	int ret = ISP_SUCCESS;

	if(IS_ERR_OR_NULL(csd)){
		ISP_ERROR("The parameter is invalid!\n");
		return -EINVAL;
	}

	if (csi_attr_is_mipi(csi_attr(csd, init->vinum))) {
		if (init->enable)
			ret = csi_phy_start(csd, init->vinum);
		else
			csi_set_state(csd, init->vinum, TX_ISP_MODULE_INIT);
	}
	return ret;
}

static int tx_isp_csi_activate_subdev(struct tx_isp_subdev *sd)
{
	struct tx_isp_csi_device *csd = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	unsigned long flags = 0;
	int i;

	if(IS_ERR_OR_NULL(csd))
		return -EINVAL;

	private_spin_lock_irqsave(&csd->slock, flags);
	for (i = 0; i < CSI_CORE_NUM; i++)
		if (csd->state[i] == TX_ISP_MODULE_SLAKE)
			csd->state[i] = TX_ISP_MODULE_ACTIVATE;
	private_spin_unlock_irqrestore(&csd->slock, flags);

	/* outside of the spinlock, since it may sleep */
	csi_clks_ops(sd, 1);
	return 0;
}

static int tx_isp_csi_slake_subdev(struct tx_isp_subdev *sd)
{
	struct tx_isp_csi_device *csd = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	struct tx_isp_initarg init = { .enable = 0 };
	unsigned long flags = 0;
	int i;

	if(IS_ERR_OR_NULL(csd))
		return -EINVAL;

	for (i = 0; i < CSI_CORE_NUM; i++) {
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

static struct tx_isp_subdev_internal_ops csi_subdev_internal_ops ={
	.activate_module = tx_isp_csi_activate_subdev,
	.slake_module = tx_isp_csi_slake_subdev,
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

static int isp_csi_show(struct seq_file *m, void *v)
{
	struct tx_isp_module *module = (void *)(m->private);
	struct tx_isp_subdev *sd = IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
	struct tx_isp_csi_device *csd = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdevdata(sd);
	unsigned int err1, err2;
	struct clk *clk;
	int len = 0;

	if(IS_ERR_OR_NULL(csd)){
		ISP_ERROR("The parameter is invalid!\n");
		return 0;
	}
	clk = isp_clk_hold("csi");
	err1 = csi_core_read(csd, 0, ERR1);
	err2 = csi_core_read(csd, 0, ERR2);
	if (err1 != 0) {
		seq_printf(m ,"0x0020 is  0x%08x\n", err1);
		len += m->count;
	}
	if (err2 != 0) {
		seq_printf(m ,"0x0024 is  0x%08x\n", err2);
		len += m->count;
	}
	if ((err1 != 0) || (err2 != 0)) {
		seq_printf(m ,"0x0014 is  0x%08x\n", csi_core_read(csd, 0, PHY_STATE));
		len += m->count;
	}
	isp_clk_release(clk);
	return len;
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
};

static int tx_isp_csi_probe(struct platform_device *pdev)
{
	struct tx_isp_csi_device *csd = NULL;
	struct tx_isp_subdev *sd = NULL;
	struct tx_isp_device_descriptor *desc = NULL;
	struct resource *res = NULL;
	int i, ret = ISP_SUCCESS;

	BUILD_BUG_ON_LAYOUT(offsetof(struct tx_isp_csi_device, dual) != 0x24c);
	csd = (struct tx_isp_csi_device *)private_kmalloc(sizeof(*csd), GFP_KERNEL);
	if(!csd){
		ISP_ERROR("Failed to allocate csi device\n");
		ret = -ENOMEM;
		goto exit;
	}

	memset(csd, 0, sizeof(*csd));
	private_mutex_init(&csd->mlock);
	private_spin_lock_init(&csd->slock);
	csd->dual.sensor_num = 1;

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
	private_platform_set_drvdata(pdev, &sd->module);
	tx_isp_set_subdevdata(sd, csd);
	for (i = 0; i < CSI_CORE_NUM; i++)
		csd->state[i] = TX_ISP_MODULE_SLAKE;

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
	int i;

	dump_csd = NULL;
	clk = isp_clk_hold("csi");
	for (i = 0; i < CSI_CORE_NUM; i++) {
		csi_core_write(csd, i, CSI2_RESETN, 0);
		csi_core_write(csd, i, CSI2_RESETN, 1);
	}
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
