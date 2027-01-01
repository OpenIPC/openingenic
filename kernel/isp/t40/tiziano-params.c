/*
 * The T40 ISP firmware's tuning interface: a tuning tool reads and writes the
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
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include <txx-funcs.h>
#include "tiziano-modules.h"

#define TISP_DEV_NAME		"tisp"

/* the physical address of the ISP's registers */
#define TISP_REG_BASE		0x13300000
#define TISP_REG_SIZE		0x00100000

/* The ioctls' argument: a request for one module, and its parameters. */
struct tisp_par {
	u32 id;
	u32 len;
	u32 arg;
	u32 dev;
	u8 data[0x5000];
};

enum tisp_par_id {
	TISP_PAR_TOP		= 0,
	TISP_PAR_BLC		= 1,
	TISP_PAR_LSC		= 2,
	TISP_PAR_WDR		= 3,
	TISP_PAR_DPC		= 4,
	TISP_PAR_GIB		= 5,
	TISP_PAR_ADR		= 6,
	TISP_PAR_DMSC		= 7,
	TISP_PAR_CCM		= 8,
	TISP_PAR_GAMMA		= 9,
	TISP_PAR_DEFOG		= 10,
	TISP_PAR_LCE		= 11,
	TISP_PAR_MDNS		= 12,
	TISP_PAR_YDNS		= 13,
	TISP_PAR_CDNS		= 14,
	TISP_PAR_BCSH		= 15,
	TISP_PAR_CLM		= 16,
	TISP_PAR_YSP		= 17,
	TISP_PAR_SDNS		= 18,
	TISP_PAR_AF		= 19,
	TISP_PAR_HLDC		= 20,
	TISP_PAR_AE		= 21,
	TISP_PAR_AWB		= 22,
	TISP_PAR_TSTP		= 23,
	TISP_PAR_REG		= 24,
	TISP_PAR_DATA_INFO	= 25,
	TISP_PAR_NUM
};

/* statistics: tisp_par.arg for TISP_PAR_DATA_INFO */
#define TISP_DATA_AE		0
#define TISP_DATA_AWB		1
#define TISP_DATA_AF		2
#define TISP_DATA_AE_SIZE	0x078e
#define TISP_DATA_AWB_SIZE	0x0a8c
#define TISP_DATA_AF_SIZE	0x1518

#define TISP_IOC_MAGIC		't'
#define TISP_IOC_MAXNR		50
#define TISP_IOC_GET_PAR	_IO(TISP_IOC_MAGIC, 0)
#define TISP_IOC_SET_PAR	_IO(TISP_IOC_MAGIC, 1)
#define TISP_IOC_GET_DPC	_IO(TISP_IOC_MAGIC, 2)
#define TISP_IOC_GET_AE		_IO(TISP_IOC_MAGIC, 4)
#define TISP_IOC_SET_AE		_IO(TISP_IOC_MAGIC, 5)
#define TISP_IOC_SET_AE_MINMAX	_IO(TISP_IOC_MAGIC, 6)
#define TISP_IOC_GET_AWB	_IO(TISP_IOC_MAGIC, 7)
#define TISP_IOC_SET_AWB	_IO(TISP_IOC_MAGIC, 8)

typedef int (*tisp_array_get)(int dev, void *buf, u32 *size);
typedef int (*tisp_array_set)(int dev, const void *buf);

struct tisp_poll_value tispPollValue;
wait_queue_head_t dumpQueue;

unsigned int isp_tunning_poll(struct file *filp, poll_table *wait)
{
	poll_wait(filp, &dumpQueue, wait);
	return tispPollValue.changed ? POLLIN : 0;
}

ssize_t isp_tunning_read(struct file *filp, char __user *buf, size_t count, loff_t *off)
{
	size_t size = min(count, sizeof(tispPollValue));

	if ((filp->f_flags & O_NONBLOCK) || !tispPollValue.changed)
		return -EAGAIN;
	/* what followed the value in memory was copied, too */
	if (copy_to_user(buf, &tispPollValue, size) || clear_user(buf + size, count - size))
		return -EFAULT;
	tispPollValue.changed = 0;

	return count;
}

int tisp_main_day_night_mode_ctl(int mode)
{
	return tisp_day_or_night_s_ctrl(TISP_MAIN, mode);
}

/* the sensors */
int tisp_top_param_array_get(void *buf, u32 *size)
{
	memcpy(buf, &tisp_par_info, sizeof(tisp_par_info));
	*size = sizeof(tisp_par_info);

	return 0;
}

int tisp_get_ae_info(struct tisp_par *par)
{
	const struct tisp_ae_ctrls *ctrls = par->dev ? &tisp_ae_sec_ctrls : &tisp_ae_main_ctrls;

	par->len = sizeof(*ctrls);
	memcpy(par->data, ctrls, sizeof(*ctrls));

	return 0;
}

int tisp_set_ae_info(struct tisp_par *par)
{
	const struct tisp_ae_ctrls *ctrls = (const struct tisp_ae_ctrls *)par->data;

	par->len = sizeof(*ctrls);
	if (par->dev)
		tisp_ae_sec_manual_set(*ctrls);
	else
		tisp_ae_main_manual_set(*ctrls);

	return 0;
}

int tisp_set_ae_minmax(struct tisp_par *par)
{
	const struct tisp_ae_ctrls *ctrls = (const struct tisp_ae_ctrls *)par->data;

	par->len = sizeof(*ctrls);
	if (par->dev)
		tisp_ae_sec_min_max_set(*ctrls);
	else
		tisp_ae_main_min_max_set(*ctrls);

	return 0;
}

int tisp_get_awb_info(struct tisp_par *par)
{
	struct tisp_wb_mode mode;

	tisp_awb_get_mode(par->dev, &mode);
	par->len = sizeof(mode);
	memcpy(par->data, &mode, sizeof(mode));

	return 0;
}

int tisp_set_awb_info(struct tisp_par *par)
{
	struct tisp_wb_mode mode;

	par->len = sizeof(mode);
	memcpy(&mode, par->data, sizeof(mode));
	tisp_awb_set_mode(par->dev, &mode);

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

/* a register's physical address, then its value */
int tisp_reg_map_get(u32 addr, struct tisp_par *par, u32 *size)
{
	u32 reg = addr - TISP_REG_BASE;
	u32 value;

	if (!tisp_reg_valid(reg))
		return -EINVAL;
	value = system_reg_read(reg);
	ISP_INFO("regValue is 0x%x\n", value);
	memcpy(par->data, &addr, sizeof(addr));
	memcpy(par->data + 4, &value, sizeof(value));
	*size = 8;

	return 0;
}

/* -EPERM: a block is switched whose module was not started, or was stopped */
int tisp_reg_map_set(int dev, struct tisp_par *par)
{
	u32 addr, value, changed, reg;

	memcpy(&addr, par->data, sizeof(addr));
	memcpy(&value, par->data + 4, sizeof(value));
	reg = addr - TISP_REG_BASE;
	if (!tisp_reg_valid(reg))
		return -EINVAL;

	/* some blocks have to know when they are switched */
	if (reg == ISP_TOP_BYPASS(dev)) {
		changed = value ^ system_reg_read(reg);
		if (changed & TOP_BYPASS_MDNS) {
			tisp_mdns_start(dev);
			system_reg_write(reg, value);
			tisp_mdns_reg_trig(dev);
			return 0;
		}
		if (changed & TOP_BYPASS_LCE) {
			if (value & TOP_BYPASS_LCE) {
				if (!tisp_has(dev, TOP_BYPASS_LCE))
					return -EPERM;
				tisp_lce_clear_stat_ram(dev);
				tisp_lce_top_change_state(dev);
			}
		} else if (changed & TOP_BYPASS_ADR) {
			if (!tisp_has(dev, TOP_BYPASS_LCE))
				return -EPERM;
			tisp_lce_top_change_state(dev);
		}
	}
	system_reg_write(reg, value);

	return 0;
}

int tisp_data_info_get(int dev, int type, void *buf, u32 *size)
{
	switch (type) {
	case TISP_DATA_AE:
		tisp_g_ae_statis_attr(dev, buf);
		*size = TISP_DATA_AE_SIZE;
		break;
	case TISP_DATA_AWB:
		tisp_g_awb_statis_attr(dev, buf);
		*size = TISP_DATA_AWB_SIZE;
		break;
	case TISP_DATA_AF:
		/* the tool got a piece of the stack instead */
		tisp_g_af_statis_attr(dev, buf);
		*size = TISP_DATA_AF_SIZE;
		break;
	}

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
	[TISP_PAR_HLDC] = PAR_FUNCS(hldc),
	[TISP_PAR_AE] = { NULL, tisp_ae_param_array_set },
	[TISP_PAR_AWB] = PAR_FUNCS(awb),
	[TISP_PAR_TSTP] = PAR_FUNCS(tstp),
};

static void tisp_get_par_process(struct tisp_par *par)
{
	switch (par->id) {
	case TISP_PAR_TOP:
		tisp_top_param_array_get(par->data, &par->len);
		break;
	case TISP_PAR_AE:
		tisp_ae_param_array_get(par->dev, par->arg, par->data, &par->len);
		break;
	case TISP_PAR_REG:
		tisp_reg_map_get(par->arg, par, &par->len);
		break;
	case TISP_PAR_DATA_INFO:
		tisp_data_info_get(par->dev, par->arg, par->data, &par->len);
		break;
	default:
		if (par->id < TISP_PAR_NUM && par_funcs[par->id].get)
			par_funcs[par->id].get(par->dev, par->data, &par->len);
		else
			ISP_ERROR("[ %s:%d ] Have no this ID(%d)\n", __func__, __LINE__, par->id);
		break;
	}
}

static int tisp_set_par_process(struct tisp_par *par)
{
	switch (par->id) {
	case TISP_PAR_LSC:
		tisp_lsc_param_array_set(par->dev, par->arg, par->data);
		break;
	case TISP_PAR_REG:
		if (tisp_reg_map_set(par->dev, par) == -EPERM)	/* others don't tell */
			return -EPERM;
		break;
	default:
		if (par->id < TISP_PAR_NUM && par_funcs[par->id].set)
			par_funcs[par->id].set(par->dev, par->data);
		else
			ISP_ERROR("[ %s:%d ] Have no this ID(%d)\n", __func__, __LINE__, par->id);
		break;
	}
	return 0;
}

/*
 * What the firmware must have for a request, see tisp_hold().  Without it the
 * request returns -EPERM; the original uses null pointers and freed memory.
 */
static u32 tisp_par_need(unsigned int cmd, const struct tisp_par *par)
{
	static const u32 need[TISP_PAR_NUM] = {
		[TISP_PAR_BLC] = TOP_BYPASS_BLC,
		[TISP_PAR_LSC] = TOP_BYPASS_LSC,
		[TISP_PAR_WDR] = TOP_BYPASS_WDR,
		[TISP_PAR_DPC] = TOP_BYPASS_DPC,
		[TISP_PAR_GIB] = TOP_BYPASS_GIB,
		[TISP_PAR_ADR] = TOP_BYPASS_ADR,
		[TISP_PAR_DMSC] = TOP_BYPASS_DMSC,
		[TISP_PAR_CCM] = TOP_BYPASS_CCM,
		[TISP_PAR_GAMMA] = TOP_BYPASS_GAMMA,
		[TISP_PAR_DEFOG] = TOP_BYPASS_DEFOG,
		[TISP_PAR_LCE] = TOP_BYPASS_LCE,
		[TISP_PAR_MDNS] = TOP_BYPASS_MDNS,
		[TISP_PAR_YDNS] = TOP_BYPASS_YDNS,
		[TISP_PAR_CDNS] = TOP_BYPASS_CDNS,
		[TISP_PAR_BCSH] = TOP_BYPASS_BCSH,
		[TISP_PAR_CLM] = TOP_BYPASS_CLM,
		[TISP_PAR_YSP] = TOP_BYPASS_YSP,
		[TISP_PAR_SDNS] = TOP_BYPASS_SDNS,
		[TISP_PAR_AF] = TISP_NEED_AF,
		[TISP_PAR_HLDC] = TOP_BYPASS_HLDC,
		[TISP_PAR_AE] = TISP_NEED_AE,
		[TISP_PAR_AWB] = TOP_BYPASS_AWB,
		[TISP_PAR_TSTP] = TISP_NEED_FW,
	};

	switch (cmd) {
	case TISP_IOC_GET_PAR:
		if (par->id == TISP_PAR_DATA_INFO && par->arg == TISP_DATA_AE)
			return TISP_NEED_AE | TISP_NEED_TUNING;
		if (par->id == TISP_PAR_DATA_INFO && par->arg == TISP_DATA_AWB)
			return TOP_BYPASS_AWB;
		/* fall through */
	case TISP_IOC_SET_PAR:
		return par->id < TISP_PAR_NUM ? need[par->id] : 0;
	case TISP_IOC_SET_AE:
	case TISP_IOC_SET_AE_MINMAX:
		return TISP_NEED_AE;
	case TISP_IOC_GET_AWB:
	case TISP_IOC_SET_AWB:
		return TOP_BYPASS_AWB;
	}
	return 0;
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
	/* it is an index for some modules */
	if (par->dev >= TISP_PIPE_NUM) {
		ISP_ERROR("[ %s:%d ] Have no this device(%d)\n", __func__, __LINE__, par->dev);
		par->dev = 0;
		return -EINVAL;
	}

	/* also against a stop on another CPU meanwhile */
	if (tisp_hold(par->dev, tisp_par_need(cmd, par)))
		return -EPERM;
	switch (cmd) {
	case TISP_IOC_SET_PAR:
		ret = tisp_set_par_process(par);
		break;
	case TISP_IOC_GET_DPC:
		ISP_ERROR("tisp ioc get dpc \n");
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
	/* the next two are about the last request's device */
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
	tisp_life_unlock();
	if (ret || (cmd != TISP_IOC_GET_PAR && cmd != TISP_IOC_GET_AE && cmd != TISP_IOC_GET_AWB))
		return ret;
	if (!copy_to_user(argp, par, sizeof(*par)))
		return 0;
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
	.read = isp_tunning_read,
	.poll = isp_tunning_poll,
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
	/* first: nobody may open the node before */
	tispPollValue.changed = 0;
	init_waitqueue_head(&dumpQueue);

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
