/*
 * The T41 ISP firmware's tuning interface: a tuning tool reads and writes the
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

#include <txx-funcs.h>
#include "tiziano-modules.h"
#include "tiziano-ae.h"
#include "tiziano-af.h"
#include "tiziano-awb.h"
#include "tiziano-colour.h"
#include "tiziano-lens.h"
#include "tiziano-msca.h"
#include "tiziano-tone.h"
#include "tiziano-update.h"
#include "tiziano-wdr.h"

#define TISP_DEV_NAME		"tisp"

/* the physical address of the ISP's registers */
#define TISP_REG_BASE		0x13300000
#define TISP_REG_SIZE		0x00100000

/* The ioctls' argument: a request for one module, and its parameters. */
struct tisp_par {
	u32 id;
	u32 len;
	u32 arg;
	u8 data[0x5000];
};

enum tisp_par_id {
	TISP_PAR_TOP		= 0,
	TISP_PAR_BLC		= 1,
	TISP_PAR_LSC		= 2,
	TISP_PAR_WDR		= 3,
	TISP_PAR_TMO		= 4,
	TISP_PAR_DPC		= 5,
	TISP_PAR_GIB		= 6,
	TISP_PAR_ADR		= 7,
	TISP_PAR_DMSC		= 8,
	TISP_PAR_CCM		= 9,
	TISP_PAR_GAMMA		= 10,
	TISP_PAR_DEFOG		= 11,
	TISP_PAR_LCE		= 12,
	TISP_PAR_MDNS		= 13,
	TISP_PAR_YDNS		= 14,
	TISP_PAR_CDNS		= 15,
	TISP_PAR_BCSH		= 16,
	TISP_PAR_CLM		= 17,
	TISP_PAR_YSP		= 18,
	TISP_PAR_SDNS		= 19,
	TISP_PAR_AF		= 20,
	TISP_PAR_HLDC		= 21,
	TISP_PAR_AE		= 22,
	TISP_PAR_AWB		= 23,
	TISP_PAR_TSTP		= 24,
	TISP_PAR_MSCA		= 25,
	TISP_PAR_REG		= 26,	/* a register, by its physical address */
	TISP_PAR_TEST		= 28,
	TISP_PAR_COMMON		= 29,	/* the sensor and the state of the firmware */
	TISP_PAR_NUM
};

/* what TISP_PAR_COMMON gives */
struct tisp_common_par {
	char path[64];		/* the tuning file */
	char sensor[16];
	char soc[16];
	char soc_name[64];
	u32 width;		/* 0xa0 */
	u32 height;
	u32 bayer;
	u32 wdr_en;
	u8 day_night;		/* 0xb0 */
	u8 reserved0[3];
	u32 version;
	u32 fps;
	u32 ivdc_mode;
	u32 reserved1[4];
};
struct tisp_common_par st_tisp_com_par;

/* the size of the AE requests' data, which this chip's AE does not use */
#define TISP_AE_INFO_SIZE	0xa4

#define TISP_IOC_MAGIC		't'
#define TISP_IOC_MAXNR		50
#define TISP_IOC_GET_PAR	_IO(TISP_IOC_MAGIC, 0)
#define TISP_IOC_SET_PAR	_IO(TISP_IOC_MAGIC, 1)
#define TISP_IOC_GET_VERSION	_IO(TISP_IOC_MAGIC, 2)
#define TISP_IOC_GET_ISP_VERSION _IO(TISP_IOC_MAGIC, 3)
#define TISP_IOC_GET_AE		_IO(TISP_IOC_MAGIC, 4)
#define TISP_IOC_SET_AE		_IO(TISP_IOC_MAGIC, 5)
#define TISP_IOC_SET_AE_MINMAX	_IO(TISP_IOC_MAGIC, 6)
#define TISP_IOC_GET_AWB	_IO(TISP_IOC_MAGIC, 7)
#define TISP_IOC_SET_AWB	_IO(TISP_IOC_MAGIC, 8)

typedef int (*tisp_array_get)(int dev, void *buf, u32 *size);
typedef int (*tisp_array_set)(int dev, const void *buf);

void tisp_common_path_set(const char *path)
{
	strlcpy(st_tisp_com_par.path, path, sizeof(st_tisp_com_par.path));
}

int tisp_comn_param_array_get(void *buf, u32 *size)
{
	const struct tisp_sensor_info *sensor = &tisp_par_info.sensor[TISP_MAIN];
	struct tisp_common_par *par = &st_tisp_com_par;

	BUILD_BUG_ON(sizeof(*par) != 0xd0);
	memcpy(par->sensor, sensor->name, sizeof(par->sensor));
	snprintf(par->soc, sizeof(par->soc), "t41");
	snprintf(par->soc_name, sizeof(par->soc_name), "t41");
	par->width = sensor->width;
	par->height = sensor->height;
	par->bayer = sensor->bayer;
	par->wdr_en = sensor->wdr_en;
	*(u32 *)&par->day_night = sensor->day_night;
	par->version = 0x3e050;
	par->fps = sensor->fps;
	par->ivdc_mode = sensor->ivdc_mode;
	memset(par->reserved1, 0, sizeof(par->reserved1));
	memcpy(buf, par, sizeof(*par));
	*size = sizeof(*par);

	return 0;
}

/* the sensor's "day_night" has changed */
static void tisp_par_day_night(int dev)
{
	int mode = tisp_par_info.sensor[dev].day_night;

	tisp_day_or_night_s_ctrl(dev, mode);
	system_reg_write(ISP_CSC_UV_RANGE(TISP_MAIN), mode ? CSC_UV_GREY : CSC_UV_COLOUR);
	system_reg_write(ISP_CSC_TRIG(TISP_MAIN), 0xffffffff);
}

int tisp_comn_param_array_set(int dev, const void *buf)
{
	struct tisp_sensor_info *sensor = &tisp_par_info.sensor[dev];

	memcpy(&st_tisp_com_par, buf, sizeof(st_tisp_com_par));
	if (st_tisp_com_par.day_night != sensor->day_night) {
		sensor->day_night = st_tisp_com_par.day_night;
		tisp_par_day_night(dev);
	}

	return 0;
}

/* the sensors */
int tisp_top_param_array_get(void *buf, u32 *size)
{
	memcpy(buf, &tisp_par_info, sizeof(tisp_par_info));
	*size = sizeof(tisp_par_info);

	return 0;
}

int tisp_top_param_array_set(int dev, const void *buf)
{
	u8 day_night = tisp_par_info.sensor[dev].day_night;

	memcpy(&tisp_par_info, buf, sizeof(tisp_par_info));
	if (tisp_par_info.sensor[dev].day_night != day_night)
		tisp_par_day_night(dev);

	return 0;
}

/* the lens correction's parts; there is only one here */
int tisp_ldc_param_array_set(int dev, int part, const void *buf)
{
	return part ? -1 : tisp_hldc_param_array_set(dev, buf);
}

/* the AE has no such settings; the tool gets back what it sent last */
int tisp_get_ae_info(struct tisp_par *par)
{
	par->len = TISP_AE_INFO_SIZE;

	return 0;
}

int tisp_set_ae_info(struct tisp_par *par)
{
	const u32 *value = (const u32 *)par->data;
	int i;

	par->len = TISP_AE_INFO_SIZE;
	for (i = 0; i < TISP_AE_INFO_SIZE / 4; i++)
		ISP_INFO("####ae manual %d is %d\n", i, value[i]);

	return 0;
}

int tisp_set_ae_minmax(struct tisp_par *par)
{
	par->len = TISP_AE_INFO_SIZE;

	return 0;
}

int tisp_get_awb_info(struct tisp_par *par)
{
	struct tisp_wb_mode mode;

	tisp_awb_get_mode(TISP_MAIN, &mode);
	par->len = sizeof(mode);
	memcpy(par->data, &mode, sizeof(mode));

	return 0;
}

int tisp_set_awb_info(struct tisp_par *par)
{
	struct tisp_wb_mode mode;

	par->len = sizeof(mode);
	memcpy(&mode, par->data, sizeof(mode));
	tisp_awb_set_mode(TISP_MAIN, &mode);

	return 0;
}

/* the tool could reach all of the kernel's memory */
static bool tisp_reg_valid(u32 reg)
{
	if (reg < TISP_REG_SIZE && !(reg & 3))
		return true;
	ISP_ERROR("[ %s:%d ] no such register 0x%x\n", __func__, __LINE__, reg);
	return false;
}

/*
 * A register's physical address, then its value.  The two top bits of
 * ISP_TOP_BYPASS stand for the output range's conversion.
 */
int tisp_reg_map_get(u32 addr, struct tisp_par *par, u32 *size)
{
	u32 reg = addr - TISP_REG_BASE;
	const u8 *bypass;
	u32 value;

	if (!tisp_reg_valid(reg))
		return -EINVAL;
	value = system_reg_read(reg);
	if (reg == ISP_TOP_BYPASS_MAIN) {
		bypass = tparamsP[TISP_MAIN]->top.bypass;
		value &= ~TOP_BYPASS_UNUSED;
		if (bypass[TISP_TOP_CSCCR_DEFAULT])
			value |= 1u << TISP_TOP_CSCCR_DEFAULT;
		if (bypass[TISP_TOP_CSCCR_STRETCH])
			value |= 1u << TISP_TOP_CSCCR_STRETCH;
	}
	memcpy(par->data, &addr, sizeof(addr));
	memcpy(par->data + 4, &value, sizeof(value));
	*size = 8;

	return 0;
}

static void tisp_top_bypass_set(u32 value)
{
	u8 *bypass = tparamsP[TISP_MAIN]->top.bypass;
	u32 changed = value ^ top_bypass_global[TISP_MAIN];

	/* some blocks have to know when they are switched */
	if (changed & TOP_BYPASS_MDNS) {
		tisp_mdns_start(TISP_MAIN);
		system_reg_write(ISP_TOP_BYPASS_MAIN, value);
		tisp_mdns_reg_trig(TISP_MAIN);
	} else {
		if (changed & (TOP_BYPASS_LCE | TOP_BYPASS_ADR))
			tisp_lce_top_change_state(TISP_MAIN);
		system_reg_write(ISP_TOP_BYPASS_MAIN, value);
	}
	top_bypass_global[TISP_MAIN] = value;
	tisp_bypass_update(TISP_MAIN);

	bypass[TISP_TOP_CSCCR_DEFAULT] = value >> TISP_TOP_CSCCR_DEFAULT & 1;
	bypass[TISP_TOP_CSCCR_STRETCH] = value >> TISP_TOP_CSCCR_STRETCH & 1;
	tisp_csccr_mode_update(TISP_MAIN);
}

int tisp_reg_map_set(struct tisp_par *par)
{
	u32 addr, value, reg;

	memcpy(&addr, par->data, sizeof(addr));
	memcpy(&value, par->data + 4, sizeof(value));
	reg = addr - TISP_REG_BASE;
	if (!tisp_reg_valid(reg))
		return -EINVAL;
	if (reg == ISP_TOP_BYPASS_MAIN)
		tisp_top_bypass_set(value);
	else
		system_reg_write(reg, value);

	return 0;
}

/* the modules that have nothing but their arrays */
#define PAR_FUNCS(name) { tisp_##name##_param_array_get, tisp_##name##_param_array_set }
static const struct {
	tisp_array_get get;
	tisp_array_set set;
} par_funcs[TISP_PAR_NUM] = {
	[TISP_PAR_BLC] = PAR_FUNCS(blc),
	[TISP_PAR_LSC] = { tisp_lsc_param_array_get, NULL },
	[TISP_PAR_WDR] = PAR_FUNCS(wdr),
	[TISP_PAR_TMO] = PAR_FUNCS(tmo),
	[TISP_PAR_DPC] = PAR_FUNCS(dpc),
	[TISP_PAR_GIB] = PAR_FUNCS(gib),
	[TISP_PAR_ADR] = PAR_FUNCS(adr),
	[TISP_PAR_DMSC] = PAR_FUNCS(dmsc),
	[TISP_PAR_CCM] = PAR_FUNCS(ccm),
	[TISP_PAR_GAMMA] = PAR_FUNCS(gamma),
	[TISP_PAR_DEFOG] = PAR_FUNCS(defog),
	[TISP_PAR_LCE] = PAR_FUNCS(lce),
	[TISP_PAR_MDNS] = PAR_FUNCS(mdns),
	[TISP_PAR_YDNS] = PAR_FUNCS(ydns),
	[TISP_PAR_CDNS] = PAR_FUNCS(cdns),
	[TISP_PAR_BCSH] = PAR_FUNCS(bcsh),
	[TISP_PAR_CLM] = PAR_FUNCS(clm),
	[TISP_PAR_YSP] = PAR_FUNCS(ysp),
	[TISP_PAR_SDNS] = PAR_FUNCS(sdns),
	[TISP_PAR_AF] = PAR_FUNCS(af),
	[TISP_PAR_HLDC] = { tisp_hldc_param_array_get, NULL },
	[TISP_PAR_AE] = PAR_FUNCS(ae),
	[TISP_PAR_AWB] = PAR_FUNCS(awb),
	[TISP_PAR_TSTP] = PAR_FUNCS(tstp),
	[TISP_PAR_MSCA] = PAR_FUNCS(msca),
};

static void tisp_get_par_process(struct tisp_par *par)
{
	u32 id = par->id;
	int ret = 0;

	switch (id) {
	case TISP_PAR_TOP:
		ret = tisp_top_param_array_get(par->data, &par->len);
		break;
	case TISP_PAR_REG:
		ret = tisp_reg_map_get(par->arg, par, &par->len);
		break;
	case TISP_PAR_TEST:
		par->len = 4;
		ISP_INFO("this is test mode!!!");
		break;
	case TISP_PAR_COMMON:
		ret = tisp_comn_param_array_get(par->data, &par->len);
		break;
	default:
		if (id >= TISP_PAR_NUM || !par_funcs[id].get) {
			ISP_ERROR("[ %s:%d ] Have no this ID(%d)\n", __func__, __LINE__, id);
			return;
		}
		ret = par_funcs[id].get(TISP_MAIN, par->data, &par->len);
		break;
	}
	if (ret < 0)
		ISP_ERROR("[ %s:%d ] ID(%d) get par error!!!\n", __func__, __LINE__, id);
}

static void tisp_set_par_process(struct tisp_par *par)
{
	u32 id = par->id;
	int ret = 0;

	switch (id) {
	case TISP_PAR_TOP:
		ret = tisp_top_param_array_set(TISP_MAIN, par->data);
		break;
	case TISP_PAR_LSC:
		ret = tisp_lsc_param_array_set(TISP_MAIN, par->arg, par->data);
		break;
	case TISP_PAR_HLDC:
		ret = tisp_ldc_param_array_set(TISP_MAIN, par->arg, par->data);
		break;
	case TISP_PAR_REG:
		ret = tisp_reg_map_set(par);
		break;
	case TISP_PAR_TEST:
		ISP_INFO("this is test mode!!!");
		break;
	case TISP_PAR_COMMON:
		ret = tisp_comn_param_array_set(TISP_MAIN, par->data);
		break;
	default:
		if (id >= TISP_PAR_NUM || !par_funcs[id].set) {
			ISP_ERROR("[ %s:%d ] Have no this ID(%d)\n", __func__, __LINE__, id);
			return;
		}
		ret = par_funcs[id].set(TISP_MAIN, par->data);
		break;
	}
	if (ret < 0)
		ISP_ERROR("[ %s:%d ] set ID( %d )  par error!!!\n", __func__, __LINE__, id);
}

static void tisp_put_version(struct tisp_par *par, const char *version)
{
	par->len = strlen(version) + 1;
	memcpy(par->data, version, par->len);
}

static long tisp_code_tuning_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	struct tisp_par *par = filp->private_data;
	int ret = 0;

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
	case TISP_IOC_GET_VERSION:
	case TISP_IOC_GET_ISP_VERSION:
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

	/* a file that is still open when the device stops used memory that was freed */
	if (!tisp_state_lock(TISP_MAIN))
		return -EIO;
	switch (cmd) {
	case TISP_IOC_SET_PAR:
		tisp_set_par_process(par);
		break;
	case TISP_IOC_SET_AE:
		tisp_set_ae_info(par);
		break;
	case TISP_IOC_SET_AE_MINMAX:
		tisp_set_ae_minmax(par);
		break;
	case TISP_IOC_SET_AWB:
		tisp_set_awb_info(par);
		break;
	case TISP_IOC_GET_PAR:
		tisp_get_par_process(par);
		break;
	case TISP_IOC_GET_VERSION:
		tisp_put_version(par, "V-20230516");
		break;
	case TISP_IOC_GET_ISP_VERSION:
		tisp_put_version(par, "V-ISP-20230516");
		break;
	case TISP_IOC_GET_AE:
		tisp_get_ae_info(par);
		break;
	case TISP_IOC_GET_AWB:
		tisp_get_awb_info(par);
		break;
	default:
		ret = -EINVAL;
		break;
	}
	tisp_state_unlock();
	if (ret || cmd == TISP_IOC_SET_PAR || cmd == TISP_IOC_SET_AE ||
	    cmd == TISP_IOC_SET_AE_MINMAX || cmd == TISP_IOC_SET_AWB ||
	    !copy_to_user(argp, par, sizeof(*par)))
		return ret;
err_get:
	ISP_ERROR("get ioctl par copy_to_user error!!!\n");
	return -EFAULT;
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
static bool node_made;		/* both functions can be called twice in a row */

int tisp_code_create_tuning_node(void)
{
	dev_t dev;

	if (node_made)
		return 0;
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
	node_made = true;

	return 0;
}

void tisp_code_destroy_tuning_node(void)
{
	dev_t dev = MKDEV(major, 0);

	if (!node_made)
		return;
	node_made = false;
	cdev_del(&tisp_cdev);
	device_destroy(cls, dev);
	class_destroy(cls);
	unregister_chrdev_region(dev, 1);
	major = 0;
}
