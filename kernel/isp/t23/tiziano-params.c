/*
 * The T23 ISP firmware's tuning interface: a tuning tool reads and writes the
 * parameters of the running firmware over the /dev/tisp character device, one
 * module at a time.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "include/tx-isp-debug.h"
#include "tiziano-modules.h"
#include "tx-isp-core.h"

#define TISP_DEV_NAME		"tisp"

/* the physical address of the ISP core's registers */
#define TISP_REG_BASE		0x13300000

/* The ioctls' argument: a request for one module, and its parameters. */
struct tisp_par {
	u32 id;
	u32 len;
	u32 arg;
	u8 reserved[15];
	u8 data[20481];
} __packed;

enum tisp_par_id {
	TISP_PAR_TOP		= 1,
	TISP_PAR_LSC		= 3,
	TISP_PAR_DPC		= 6,
	TISP_PAR_GIB		= 7,
	TISP_PAR_ADR		= 8,
	TISP_PAR_DMSC		= 9,
	TISP_PAR_CCM		= 10,
	TISP_PAR_GAMMA		= 11,
	TISP_PAR_DEFOG		= 12,
	TISP_PAR_MDNS		= 14,
	TISP_PAR_YDNS		= 15,
	TISP_PAR_BCSH		= 17,
	TISP_PAR_CLM		= 18,
	TISP_PAR_SHARPEN	= 19,
	TISP_PAR_SDNS		= 20,
	TISP_PAR_HLDC		= 21,
	TISP_PAR_AE		= 22,
	TISP_PAR_AWB		= 23,
	TISP_PAR_AF		= 24,
	TISP_PAR_MSCA		= 26,
	TISP_PAR_AE_INFO	= 27,
	TISP_PAR_REG		= 28,
	TISP_PAR_AWB_INFO	= 30,
	TISP_PAR_TEST		= 36,
	TISP_PAR_COMMON		= 37,
	TISP_PAR_CSCCR		= 41,
	TISP_PAR_NUM
};

#define TISP_IOC_MAGIC		't'
#define TISP_IOC_MAXNR		50
#define TISP_IOC_GET_PAR	_IO(TISP_IOC_MAGIC, 0)
#define TISP_IOC_SET_PAR	_IO(TISP_IOC_MAGIC, 1)
#define TISP_IOC_VERSION	_IO(TISP_IOC_MAGIC, 2)
#define TISP_IOC_SOC_VERSION	_IO(TISP_IOC_MAGIC, 3)
#define TISP_IOC_GET_AE		_IO(TISP_IOC_MAGIC, 4)
#define TISP_IOC_SET_AE		_IO(TISP_IOC_MAGIC, 5)
#define TISP_IOC_SET_AE_MINMAX	_IO(TISP_IOC_MAGIC, 6)
#define TISP_IOC_GET_AWB	_IO(TISP_IOC_MAGIC, 7)
#define TISP_IOC_SET_AWB	_IO(TISP_IOC_MAGIC, 8)

struct tisp_common_par st_tisp_com_par;

/* the blocks that are bypassed, a word for each */
int tisp_top_param_array_get(void *buf, int *size)
{
	u32 bypass = system_reg_read(ISP_TOP_BYPASS);
	u32 value[32];
	int i;

	for (i = 0; i < ARRAY_SIZE(value); i++)
		value[i] = bypass >> i & 1;
	memcpy(buf, value, sizeof(value));
	*size = sizeof(value);

	return 0;
}

int tisp_top_param_array_set(int dev, void *buf)
{
	u32 bypass = 0;		/* was not initialised */
	u32 value[32];
	int i;

	memcpy(value, buf, sizeof(value));
	for (i = 0; i < ARRAY_SIZE(value); i++)
		bypass |= value[i] << i;
	system_reg_write(ISP_TOP_BYPASS, bypass);

	return 0;
}

int tisp_comn_param_array_get(void *buf, int *size)
{
	struct tisp_common_par *par = &st_tisp_com_par;
	const struct tisp_sensor_info *sensor = &tisp_par_info.sensor[0];

	memcpy(par->sensor, sensor->name, sizeof(par->sensor));
	snprintf(par->soc, sizeof(par->soc), "t23");
	par->width = sensor->width;
	par->height = sensor->height;
	par->bayer = sensor->bayer;
	par->day_night = sensor->day_night;
	par->reserved1 = 0;
	par->reserved0 = 1;
	par->reserved3 = 0x2b0a0;
	memcpy(buf, par, sizeof(*par));
	*size = sizeof(*par);

	return 0;
}

int tisp_comn_param_array_set(int dev, void *buf)
{
	struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];

	memcpy(&st_tisp_com_par, buf, sizeof(st_tisp_com_par));
	if (st_tisp_com_par.day_night != sensor->day_night) {
		sensor->day_night = st_tisp_com_par.day_night;
		tisp_day_or_night_s_ctrl(dev, sensor->day_night);
		system_reg_write(0x6030, sensor->day_night ? 0xff008080 : 0xff00ff00);
		system_reg_write(0x6000, 0xffffffff);
	}

	return 0;
}

int tisp_get_ae_info(struct tisp_par *par)
{
	par->len = sizeof(tisp_ae_ctrls);
	memcpy(par->data, &tisp_ae_ctrls, sizeof(tisp_ae_ctrls));

	return 0;
}

int tisp_set_ae_info(struct tisp_par *par)
{
	par->len = sizeof(tisp_ae_ctrls);
	memcpy(&tisp_ae_ctrls, par->data, sizeof(tisp_ae_ctrls));

	return 0;
}

/* the limits can't be set */
int tisp_set_ae_minmax(struct tisp_par *par)
{
	par->len = sizeof(tisp_ae_ctrls);

	return 0;
}

int tisp_get_awb_info(struct tisp_par *par)
{
	struct tisp_wb_attr attr;

	tisp_g_wb_mode(&attr);
	par->len = sizeof(attr);
	memcpy(par->data, &attr, sizeof(attr));

	return 0;
}

int tisp_set_awb_info(struct tisp_par *par)
{
	struct tisp_wb_attr attr;

	par->len = sizeof(attr);
	memcpy(&attr, par->data, sizeof(attr));
	tisp_s_wb_mode(attr);

	return 0;
}

/* a register's physical address, then its value */
int tisp_reg_map_get(u32 addr, struct tisp_par *par, int *size)
{
	u32 value = system_reg_read(addr - TISP_REG_BASE);

	memcpy(par->data, &addr, sizeof(addr));
	memcpy(par->data + 4, &value, sizeof(value));
	*size = 8;

	return 0;
}

int tisp_reg_map_set(struct tisp_par *par)
{
	u32 addr, value;

	memcpy(&addr, par->data, sizeof(addr));
	memcpy(&value, par->data + 4, sizeof(value));
	system_reg_write(addr - TISP_REG_BASE, value);

	return 0;
}

/* the modules that have nothing but their arrays */
#define PAR_FUNCS(name) { tisp_##name##_param_array_get, tisp_##name##_param_array_set }
static const struct {
	tisp_array_get get;
	tisp_array_set set;
} par_funcs[TISP_PAR_NUM] = {
	[TISP_PAR_LSC] = { tisp_lsc_param_array_get, NULL },
	[TISP_PAR_DPC] = PAR_FUNCS(dpc),
	[TISP_PAR_GIB] = PAR_FUNCS(gib),
	[TISP_PAR_ADR] = PAR_FUNCS(adr),
	[TISP_PAR_DMSC] = PAR_FUNCS(dmsc),
	[TISP_PAR_CCM] = PAR_FUNCS(ccm),
	[TISP_PAR_GAMMA] = PAR_FUNCS(gamma),
	[TISP_PAR_DEFOG] = PAR_FUNCS(defog),
	[TISP_PAR_MDNS] = PAR_FUNCS(mdns),
	[TISP_PAR_YDNS] = PAR_FUNCS(ydns),
	[TISP_PAR_BCSH] = PAR_FUNCS(bcsh),
	[TISP_PAR_CLM] = PAR_FUNCS(clm),
	[TISP_PAR_SHARPEN] = PAR_FUNCS(sharpen),
	[TISP_PAR_SDNS] = PAR_FUNCS(sdns),
	[TISP_PAR_HLDC] = PAR_FUNCS(hldc),
	[TISP_PAR_AE] = PAR_FUNCS(ae),
	[TISP_PAR_AWB] = PAR_FUNCS(awb),
	[TISP_PAR_AF] = PAR_FUNCS(af),
	[TISP_PAR_MSCA] = PAR_FUNCS(msca),
	[TISP_PAR_CSCCR] = PAR_FUNCS(csccr),
};

/* ids of blocks that other chips have are ignored */
static void tisp_par_unknown(const char *func, u32 id)
{
	switch (id) {
	case 2:
	case 4:
	case 5:
	case 13:
	case 16:
	case 25:
		break;
	default:
		ISP_ERROR("[ %s:%d ] Have no this ID(%d)\n", func, __LINE__, id);
		break;
	}
}

static void tisp_get_par_process(struct tisp_par *par)
{
	int size = par->len;

	switch (par->id) {
	case TISP_PAR_TOP:
		tisp_top_param_array_get(par->data, &size);
		break;
	case TISP_PAR_COMMON:
		tisp_comn_param_array_get(par->data, &size);
		break;
	case TISP_PAR_AE_INFO:
		tisp_get_ae_info(par);
		return;
	case TISP_PAR_AWB_INFO:
		tisp_get_awb_info(par);
		return;
	case TISP_PAR_REG:
		tisp_reg_map_get(par->arg, par, &size);
		break;
	case TISP_PAR_TEST:
		size = 4;
		ISP_INFO("this is test mode!!!");
		break;
	default:
		if (par->id < TISP_PAR_NUM && par_funcs[par->id].get)
			par_funcs[par->id].get(0, par->data, &size);
		else
			tisp_par_unknown(__func__, par->id);
		break;
	}
	par->len = size;
}

static void tisp_set_par_process(struct tisp_par *par)
{
	switch (par->id) {
	case TISP_PAR_TOP:
		tisp_top_param_array_set(0, par->data);
		break;
	case TISP_PAR_COMMON:
		tisp_comn_param_array_set(0, par->data);
		break;
	case TISP_PAR_LSC:
		tisp_lsc_param_array_set(0, par->data, par->arg & 0xffff);
		break;
	case TISP_PAR_AE_INFO:
		tisp_set_ae_info(par);
		break;
	case TISP_PAR_AWB_INFO:
		tisp_set_awb_info(par);
		break;
	case TISP_PAR_REG:
		tisp_reg_map_set(par);
		break;
	case TISP_PAR_TEST:
		ISP_INFO("this is test mode!!!");
		break;
	default:
		if (par->id < TISP_PAR_NUM && par_funcs[par->id].set)
			par_funcs[par->id].set(0, par->data);
		else
			tisp_par_unknown(__func__, par->id);
		break;
	}
}

static void tisp_put_version(struct tisp_par *par, const char *version)
{
	par->len = strlen(version) + 1;
	memcpy(par->data, version, par->len);
}

static long tisp_code_tuning_cmd(struct file *filp, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	struct tisp_par *par = filp->private_data;

	if (_IOC_TYPE(cmd) != TISP_IOC_MAGIC) {
		ISP_ERROR("_IOC_TYPE error !!! cmd is %d\n", cmd);
		return -EINVAL;
	}
	if (_IOC_NR(cmd) > TISP_IOC_MAXNR) {
		ISP_ERROR("_IOC_NR error !!! cmd is %d\n", cmd);
		return -EINVAL;
	}

	switch (cmd) {
	case TISP_IOC_GET_PAR:
	case TISP_IOC_SET_PAR:
	case TISP_IOC_VERSION:
	case TISP_IOC_SOC_VERSION:
		if (copy_from_user(par, argp, sizeof(*par)))
			goto err_get;
		break;
	case TISP_IOC_SET_AE:
	case TISP_IOC_SET_AE_MINMAX:
	case TISP_IOC_SET_AWB:
		if (copy_from_user(par, argp, sizeof(*par))) {
			ISP_ERROR("%s:%d:set ioctl par copy_to_user error!!!\n", __func__, __LINE__);
			return -EFAULT;
		}
		break;
	}

	switch (cmd) {
	case TISP_IOC_SET_PAR:
		tisp_set_par_process(par);
		return 0;
	case TISP_IOC_SET_AE:
		tisp_set_ae_info(par);
		return 0;
	case TISP_IOC_SET_AE_MINMAX:
		tisp_set_ae_minmax(par);
		return 0;
	case TISP_IOC_SET_AWB:
		tisp_set_awb_info(par);
		return 0;
	case TISP_IOC_GET_PAR:
		tisp_get_par_process(par);
		break;
	case TISP_IOC_VERSION:
		tisp_put_version(par, "V-20230921");
		break;
	case TISP_IOC_SOC_VERSION:
		tisp_put_version(par, "V-ISP-20230921");
		break;
	case TISP_IOC_GET_AE:
		/* gives the last request back; TISP_PAR_AE_INFO reads the settings */
		break;
	case TISP_IOC_GET_AWB:
		tisp_get_awb_info(par);
		break;
	default:
		return -EINVAL;
	}
	if (!copy_to_user(argp, par, sizeof(*par)))
		return 0;
err_get:
	ISP_ERROR("get ioctl par copy_to_user error!!!\n");
	return -EFAULT;
}

/* The node goes away with a stop, but not for those who have it open. */
static long tisp_code_tuning_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	long ret;

	tx_isp_entry_lock();
	ret = tisp_is_started() ? tisp_code_tuning_cmd(filp, cmd, arg) : -ENODEV;
	tx_isp_entry_unlock();
	return ret;
}

/*
 * Each open file has its own buffer. (It was one for all: a second open leaked
 * the first one's, and closing either left the other without.)
 */
static int tisp_code_tuning_open(struct inode *inode, struct file *filp)
{
	struct tisp_par *par = private_kmalloc(sizeof(*par), GFP_KERNEL);

	if (!par)
		return -ENOMEM;
	memset(par, 0, sizeof(*par));
	filp->private_data = par;

	return 0;
}

static int tisp_code_tuning_release(struct inode *inode, struct file *filp)
{
	ISP_INFO("func is %s, lined is %d\n", __func__, __LINE__);
	private_kfree(filp->private_data);
	filp->private_data = NULL;

	return 0;
}

struct file_operations tisp_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = tisp_code_tuning_ioctl,
	.open = tisp_code_tuning_open,
	.release = tisp_code_tuning_release,
};

static int major;
static struct cdev tisp_cdev;
static struct class *cls;

int tisp_code_create_tuning_node(void)
{
	dev_t dev;

	if (major) {
		dev = MKDEV(major, 0);
		register_chrdev_region(dev, 1, TISP_DEV_NAME);
	} else {
		alloc_chrdev_region(&dev, 0, 1, TISP_DEV_NAME);
		major = MAJOR(dev);
	}
	cdev_init(&tisp_cdev, &tisp_fops);
	cdev_add(&tisp_cdev, dev, 1);
	cls = class_create(THIS_MODULE, TISP_DEV_NAME);
	device_create(cls, NULL, MKDEV(major, 0), NULL, TISP_DEV_NAME);

	return 0;
}

void tisp_code_destroy_tuning_node(void)
{
	dev_t dev = MKDEV(major, 0);

	if (cls) {
		cdev_del(&tisp_cdev);
		device_destroy(cls, dev);
		class_destroy(cls);
		cls = NULL;
	}
	unregister_chrdev_region(dev, 1);
}
