/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Video Class definitions of Tomahawk series SoC.
 *
 * Copyright 2017, <xianghui.shen@ingenic.com>
 *
 * This program is licensed "as is" without any
 * warranty of any kind, whether express or implied.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/version.h>
#include <linux/types.h>
#include <linux/bug.h>
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/completion.h>
#include <linux/stringify.h>

#include <tx-isp-common.h>
#include "tx-isp-interrupt.h"
#include <txx-funcs.h>
#include "tx-isp-videobuf.h"
#include "tx-isp-core.h"
#include "tx-isp-frame-channel.h"
#include "tx-isp-vic.h"
#include "tx-isp-ivdc.h"
#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-api.h"
#include "tiziano-modules.h"

#define TX_ISP_DRIVER_VERSION "H20230630a"

/*
 * Room for the custom AE and AWB.  There is one sensor, but the AE completes
 * the entry of its device number, which can be 1 as well.
 */
#define TISP_ALGO_COMP_NUM	2
#define TISP_ALGO_VERSION	0x336ac

/* registers of the ISP core */
#define ISP_BUF_ENABLE		0x102c
#define ISP_BUF_ADDR(n)		(0x1030 + (n) * 4)
#define ISP_BUF_SIZE(n)		(0x1040 + (n) * 4)
#define ISP_AE_DGAIN_WDR	0x2024
#define ISP_AE_DGAIN_WDR_SHORT	0x2030
#define ISP_AE_DGAIN		0x8000
#define ISP_MDNS_ADDR(n, plane)	(0xf040 + (n) * 0x800 + (plane) * 8)
#define ISP_MDNS_STRIDE(n, plane) (0xf044 + (n) * 0x800 + (plane) * 8)
#define ISP_MDNS_SIZE(n, plane)	(0xf070 + (n) * 0x800 + (plane) * 4)
/* The structures below are the ones of the library's custom AE. */
struct tisp_ae_algo_func {
	unsigned int version;
	unsigned int vinum;
	unsigned int reserved0;
	unsigned int integration_time;
	unsigned int again;
	unsigned int dgain;
	unsigned int isp_dgain;
	unsigned int reserved1[8];
	unsigned int integration_time_short;
	unsigned int again_short;
	unsigned int dgain_short;
	unsigned int isp_dgain_short;
	unsigned int reserved2[8];
	unsigned int fps;
	unsigned int reserved3[6];
};

struct tisp_ae_algo_info {
	unsigned int version;
	unsigned int vinum;
	unsigned char statis[0x792];
	struct tisp_expr_values now;
	struct tisp_expr_values now_short;
	unsigned int wdr_en;
	unsigned int total_width;
	unsigned int total_height;
	unsigned int fps;
	unsigned int width;
	unsigned int height;
} __attribute__((packed));

struct tisp_ae_algo_result {
	unsigned int version;
	unsigned int vinum;
	unsigned int change;
	unsigned int value[11];
};

struct tisp_algo_deinit {
	unsigned int version;
	unsigned int vinum;
};

struct tx_isp_frame_drop {
	int vinum;
	struct tisp_frame_drop channel[TISP_CHANNEL_NUM];
};

struct tx_isp_wdr_open {
	unsigned int vinum;
	unsigned int mode;		/* enum tx_sensor_data_type, not linear */
};

int tx_isp_init(void);
void tx_isp_exit(void);
int tx_isp_module_init(struct platform_device *pdev, struct tx_isp_module *module);
void tx_isp_module_deinit(struct tx_isp_module *module);
int tx_isp_create_graph_and_nodes(struct tx_isp_device* ispdev);

extern struct platform_device tx_isp_platform_device;

/* the statistics of a frame are ready: from the interrupt threads of the AE and the AWB */
struct completion ae_algo_comp[TISP_ALGO_COMP_NUM] = {
	COMPLETION_INITIALIZER(ae_algo_comp[0]),
	COMPLETION_INITIALIZER(ae_algo_comp[1]),
};
struct completion awb_algo_comp[TISP_ALGO_COMP_NUM] = {
	COMPLETION_INITIALIZER(awb_algo_comp[0]),
	COMPLETION_INITIALIZER(awb_algo_comp[1]),
};
/* what the application gets of them; there while the custom AE is open */
struct tisp_ae_algo_info *ae_info_mine[TISP_ALGO_COMP_NUM];
/* the open file that the custom AE came from: it ends with it, see tx_isp_release() */
static struct file *ae_algo_file[ISPCORENUM];
static DEFINE_MUTEX(algo_mlock);	/* the pointers above, between the ioctls */

/* the VIC completes it at the end of a frame, when the application asked for that */
struct vicdonecb_wait_attr globe_wait_attr;

static struct tx_isp_device* globe_ispdev = NULL;

/* two stops at once ended the same thread twice; a sensor went away in use */
static DEFINE_MUTEX(stream_mlock);

void tx_isp_stream_lock(void)
{
	private_mutex_lock(&stream_mlock);
}

void tx_isp_stream_unlock(void)
{
	private_mutex_unlock(&stream_mlock);
}

/* bits of the reset register: the request, the acknowledge below, the reset above */
static int private_cpm_reset(unsigned int addr, unsigned int bit)
{
	int timeout = 500;
	unsigned int value = 0;
	value = *(volatile unsigned int*)(addr);
	value |= 1<<(bit-1);
	*(volatile unsigned int*)(addr) = value;
	while(timeout && ((*(volatile unsigned int*)(addr)) & (1<<(bit-2))) == 0){
		private_msleep(2);
		timeout--;
	}
	if(timeout == 0)
		return -1;

	value = *(volatile unsigned int*)(addr);
	value &= ~(1<<(bit-1));
	value |= 1<<bit;
	*(volatile unsigned int*)(addr) = value;

	value = *(volatile unsigned int*)(addr);
	value &= ~(1<<bit);
	*(volatile unsigned int*)(addr) = value;
	return 0;
}

int private_reset_tx_isp_module(enum tx_isp_subdev_id id)
{
	unsigned int addr = 0;
	unsigned int bit = 0;
	switch(id){
		case TX_ISP_CORE_SUBDEV_ID:
			addr = 0xb00000c4;
			bit = 22;
			break;
		default:
			break;
	}
	if(addr){
		return private_cpm_reset(addr, bit);
	}
	return 0;
}

int tx_isp_reg_set(struct tx_isp_subdev *sd, unsigned int reg, int start, int end, int val)
{
	int ret = 0;
	int i = 0, mask = 0;
	unsigned int oldv = 0;
	unsigned int new = 0;
	for (i = 0;  i < (end - start + 1); i++) {
		mask += (1 << (start + i));
	}

	oldv = tx_isp_sd_readl(sd, reg);
	new = oldv & (~mask);
	new |= val << start;
	tx_isp_sd_writel(sd, reg, new);

	return ret;
}

static struct tx_isp_link_config link1[] = {
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 1},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 1},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 2},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 2},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
};

static struct tx_isp_link_config link2[] = {
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 3},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 3},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 4},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 4},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 5},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 5},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
};

static struct tx_isp_link_config link3[] = {
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 6},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 6},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
};

/* the first channel goes to the encoder without a buffer */
static struct tx_isp_link_config link_ivdc[] = {
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.dst = {TX_ISP_IVDC_NAME, TX_ISP_PADTYPE_INPUT, 0},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_IVDC_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 1},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 1},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 2},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 2},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
};

/* through the lens distortion correction */
static struct tx_isp_link_config link_ldc[] = {
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.dst = {TX_ISP_LDC_NAME, TX_ISP_PADTYPE_INPUT, 0},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_LDC_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 1},
		.dst = {TX_ISP_LDC_NAME, TX_ISP_PADTYPE_INPUT, 1},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_LDC_NAME, TX_ISP_PADTYPE_OUTPUT, 1},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 1},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 2},
		.dst = {TX_ISP_LDC_NAME, TX_ISP_PADTYPE_INPUT, 2},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
	{
		.src = {TX_ISP_LDC_NAME, TX_ISP_PADTYPE_OUTPUT, 2},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 2},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
};

#define TX_ISP_LINK_IVDC	3	/* of these */

static const struct tx_isp_link_configs configs[] = {
	{link1, ARRAY_SIZE(link1)},
	{link2, ARRAY_SIZE(link2)},
	{link3, ARRAY_SIZE(link3)},
	{link_ivdc, ARRAY_SIZE(link_ivdc)},
	{link_ldc, ARRAY_SIZE(link_ldc)},
};

static struct tx_isp_subdev_pad* find_subdev_link_pad(struct tx_isp_module *module, struct link_pad_description *desc)
{
	int index = 0;
	struct tx_isp_module *submod = NULL;
	struct tx_isp_subdev_pad* pad = NULL;
	struct tx_isp_subdev *subdev = NULL;

	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			submod = module->submods[index];
			if(strcmp(submod->name, desc->name) == 0)
				break;
			else
				submod = NULL;
		}
	}
	if(submod){
		subdev = module_to_subdev(submod);
		if(desc->type == TX_ISP_PADTYPE_INPUT && desc->index < subdev->num_inpads)
			pad = &(subdev->inpads[desc->index]);
		else if(desc->type == TX_ISP_PADTYPE_OUTPUT && desc->index < subdev->num_outpads)
			pad = &(subdev->outpads[desc->index]);
		else
			ISP_ERROR("[ %s:%d ] Can't find the matched pad!\n", __func__, __LINE__);
	}
	return pad;
}


static int subdev_video_destroy_link(struct tx_isp_subdev_link *link)
{
	struct tx_isp_subdev_pad *source = NULL;	/* Source pad */
	struct tx_isp_subdev_pad *sink = NULL;		/* Sink pad  */
	struct tx_isp_subdev_link *backlink = NULL;
	if(link->flag == TX_ISP_LINKFLAG_DYNAMIC)
		return 0;
	source = link->source;
	sink = link->sink;
	backlink = link->reverse;

	link->source = NULL;
	link->sink = NULL;
	link->reverse = NULL;
	link->flag = TX_ISP_LINKFLAG_DYNAMIC;
	source->state = TX_ISP_PADSTATE_FREE;

	if(backlink){
		backlink->source = NULL;
		backlink->sink = NULL;
		backlink->reverse = NULL;
		backlink->flag = TX_ISP_LINKFLAG_DYNAMIC;
	}
	if(sink)
		sink->state = TX_ISP_PADSTATE_FREE;
	return 0;
}

static int subdev_video_setup_link(struct tx_isp_subdev_pad *local, struct tx_isp_subdev_pad *remote, unsigned int flag)
{
	int ret = 0;

	/* check links_type of pads  */
	if(!((local->links_type & remote->links_type) & flag)){
		ISP_ERROR("[ %s:%d ] The link type is mismatch!\n", __func__, __LINE__);
		return -EPERM;
	}

	/* check state of pads */
	if(local->state == TX_ISP_PADSTATE_STREAM || remote->state == TX_ISP_PADSTATE_STREAM){
		ISP_ERROR("[ %s:%d ] Please stop active links firstly!\n", __func__, __LINE__);
		return -EPERM;
	}

	if(local->state == TX_ISP_PADSTATE_LINKED){
		if(local->link.sink != remote){
			ret = subdev_video_destroy_link(&local->link);
			if(ret)
				return ret;
		}
	}

	if(remote->state == TX_ISP_PADSTATE_LINKED){
		if(remote->link.sink != local){
			ret = subdev_video_destroy_link(&remote->link);
			if(ret)
				return ret;
		}
	}

	local->link.source = local;
	local->link.sink = remote;
	local->link.reverse = &remote->link;
	local->link.flag = flag | TX_ISP_LINKFLAG_ENABLED;
	local->state = TX_ISP_PADSTATE_LINKED;

	remote->link.source = remote;
	remote->link.sink = local;
	remote->link.reverse = &local->link;
	remote->link.flag = flag | TX_ISP_LINKFLAG_ENABLED;
	remote->state = TX_ISP_PADSTATE_LINKED;

	return 0;
}

static int tx_isp_video_link_setup(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_device *ispdev = module_to_ispdev(module);
	struct tx_isp_subdev_pad *src, *dst;
	struct tx_isp_link_config *config;
	struct tx_isp_initarg init;
	unsigned int link;
	int i, ret;

	if (private_copy_from_user(&init, (void __user *)arg, sizeof(init))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	link = direct_mode ? TX_ISP_LINK_IVDC : init.vinum;
	if (link >= ARRAY_SIZE(configs)) {
		ISP_ERROR("[ %s:%d ] link(%d) is invalid!\n", __func__, __LINE__, link);
		return -EINVAL;
	}
	if (ispdev->active_link[link])
		return 0;

	config = configs[link].config;
	for (i = 0; i < configs[link].length; i++) {
		src = find_subdev_link_pad(module, &config[i].src);
		dst = find_subdev_link_pad(module, &config[i].dst);
		if (src && dst) {
			ret = subdev_video_setup_link(src, dst, config[i].flag);
			if (ret && ret != -ENOIOCTLCMD)
				return ret;
		}
	}
	ispdev->active_link[link] = 1;
	return 0;
}

static int tx_isp_video_link_destroy(struct tx_isp_module *module, unsigned int link)
{
	struct tx_isp_device *ispdev = module_to_ispdev(module);
	struct tx_isp_subdev_pad *src, *dst;
	struct tx_isp_link_config *config;
	int i, ret;

	if (link >= ARRAY_SIZE(configs))
		return -EINVAL;
	if (ispdev->active_link[link] <= 0)
		return 0;

	config = configs[link].config;
	for (i = 0; i < configs[link].length; i++) {
		src = find_subdev_link_pad(module, &config[i].src);
		dst = find_subdev_link_pad(module, &config[i].dst);
		if (src && dst) {
			subdev_video_destroy_link(&src->link);
			ret = subdev_video_destroy_link(&dst->link);
			if (ret && ret != -ENOIOCTLCMD)
				return ret;
		}
	}
	ispdev->active_link[link] = 0;
	return 0;
}

/* pass an event to all subdevices, until one fails */
static int tx_isp_sensor_event(struct tx_isp_module *module, unsigned int event, void *arg)
{
	int i, ret;

	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		if (!module->submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(module->submods[i]), sensor, ioctl, event, arg);
		if (ret && ret != -ENOIOCTLCMD)
			return ret;
	}
	return 0;
}

static int tx_isp_sensor_enum_input(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_input input;
	int ret;

	if (private_copy_from_user(&input, (void __user *)arg, sizeof(input))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	ret = tx_isp_sensor_event(module, TX_ISP_EVENT_SENSOR_ENUM_INPUT, &input);
	if (ret)
		return ret;
	if (private_copy_to_user((void __user *)arg, &input, sizeof(input))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

/* input.vinum returns the sensor's number */
static int tx_isp_sensor_get_input(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_initarg input;
	int ret;

	if (private_copy_from_user(&input, (void __user *)arg, sizeof(input))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	ret = tx_isp_sensor_event(module, TX_ISP_EVENT_SENSOR_GET_INPUT, &input);
	if (ret)
		return ret;
	if (private_copy_to_user((void __user *)arg, &input, sizeof(input))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

/* input.vinum returns the size of the sensor's picture, see subdev_sensor_ops_set_input() */
static int tx_isp_sensor_set_input(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_initarg input;
	int ret;

	if (private_copy_from_user(&input, (void __user *)arg, sizeof(input))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	ret = tx_isp_sensor_event(module, TX_ISP_EVENT_SENSOR_SET_INPUT, &input);
	if (ret)
		return ret;
	if (private_copy_to_user((void __user *)arg, &input, sizeof(input))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static int tx_isp_sensor_register_sensor(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_sensor_register_info info;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return tx_isp_sensor_event(module, TX_ISP_EVENT_SENSOR_REGISTER, &info);
}

static int tx_isp_sensor_release_sensor(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_sensor_register_info info;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return tx_isp_sensor_event(module, TX_ISP_EVENT_SENSOR_RELEASE, &info);
}

static int tx_isp_sensor_s_register(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_dbg_register reg;

	if (private_copy_from_user(&reg, (void __user *)arg, sizeof(reg))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return tx_isp_sensor_event(module, TX_ISP_EVENT_SENSOR_S_REGISTER, &reg);
}

static int tx_isp_sensor_g_register(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_dbg_register reg;
	int ret;

	if (private_copy_from_user(&reg, (void __user *)arg, sizeof(reg))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	ret = tx_isp_sensor_event(module, TX_ISP_EVENT_SENSOR_G_REGISTER, &reg);
	if (ret)
		return ret;
	if (private_copy_to_user((void __user *)arg, &reg, sizeof(reg))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

/* the start of the first subdevice isn't undone after another one's error */
static int tx_isp_video_s_stream(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_initarg init;
	int i, ret;

	if (private_copy_from_user(&init, (void __user *)arg, sizeof(init))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		if (!module->submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(module->submods[i]), video, s_stream, &init);
		if (ret && ret != -ENOIOCTLCMD)
			goto exit;
	}
	return 0;
exit:
	ISP_ERROR("s_stream error\n");
	init.enable = 0;
	for (; i > 0; i--)
		if (module->submods[i])
			tx_isp_subdev_call(module_to_subdev(module->submods[i]), video, s_stream, &init);
	return ret;
}

static int tx_isp_video_link_stream(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_initarg init;
	int i, ret;

	if (private_copy_from_user(&init, (void __user *)arg, sizeof(init))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		if (!module->submods[i])
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(module->submods[i]), video, link_stream, &init);
		if (ret && ret != -ENOIOCTLCMD)
			goto exit;
	}
	return 0;
exit:
	init.enable = !init.enable;
	for (; i > 0; i--)
		if (module->submods[i])
			tx_isp_subdev_call(module_to_subdev(module->submods[i]), video, link_stream, &init);
	return ret;
}

/* the core's device, or NULL when there is no core */
static struct tx_isp_core_device* tx_isp_get_core_device(struct tx_isp_module *module)
{
	if(module->submods[0] == NULL)
		return NULL;
	return tx_isp_get_subdevdata(module_to_subdev(module->submods[0]));
}

static int tx_isp_driver_version(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_version info = {
		.cpu = "T41",
		.version = "20230620a",
	};

	if (private_copy_to_user((void __user *)arg, &info, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static struct tx_isp_subdev *tx_isp_core_subdev(struct tx_isp_module *module)
{
	return module->submods[0] ? module_to_subdev(module->submods[0]) : NULL;
}

/*
 * The buffers of the temporal noise reduction, one block of memory.  Luma's
 * planes have a header each; the last two are left out or halved by isp_memopt.
 */
#define MDNS_PLANE_NUM	5

struct mdns_plane {
	unsigned int stride;
	unsigned int size;
};

static int mdns_planes(struct tx_isp_core_device *core, unsigned int vinum, struct mdns_plane *plane)
{
	unsigned int width = core->vin[vinum].mbus.width;
	unsigned int height = core->vin[vinum].mbus.height;
	unsigned int opt = (get_isp_memopt() >> (vinum * 4)) & 0xf;
	unsigned int size;

	plane[0].stride = ALIGN(width, 16);
	size = plane[0].stride * height;
	plane[0].size = ALIGN((size >> 5) + size, 1024);

	plane[1].stride = ALIGN(width, 32);
	size = plane[1].stride * height;
	plane[1].size = ALIGN((size >> 1) + (size >> 7), 1024);

	plane[2].stride = ALIGN((((width + 7) >> 3) + 1) >> 1, 8);
	plane[2].size = ALIGN((plane[2].stride * height) >> 3, 1024);

	switch (opt) {
	case 1:
		plane[3].stride = ALIGN(width >> 1, 32);
		plane[3].size = ALIGN((plane[3].stride * height) >> 1, 1024);
		return 4;
	case 2:
		plane[3].stride = plane[2].stride;
		plane[3].size = 0;
		return 4;
	default:
		plane[3].stride = ALIGN(width, 32);
		plane[3].size = ALIGN((plane[3].stride * height) >> 1, 1024);
		plane[4].stride = ((width + 31) >> 5) * 16;
		plane[4].size = ALIGN((plane[4].stride * height) >> 2, 1024);
		return 5;
	}
}

static int tx_isp_set_mdns_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct mdns_plane plane[MDNS_PLANE_NUM];
	struct isp_buf_info info;
	unsigned int offset = 0;
	int i, num;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core || info.vinum >= ISPCORENUM)
		return 0;

	num = mdns_planes(core, info.vinum, plane);
	for (i = 0; i < num; i++) {
		if (i < 2)
			system_reg_write(ISP_MDNS_SIZE(info.vinum, i), plane[i].size >> 8);
		system_reg_write(ISP_MDNS_ADDR(info.vinum, i), info.paddr + offset);
		system_reg_write(ISP_MDNS_STRIDE(info.vinum, i), plane[i].stride);
		offset += plane[i].size;
		if (info.size < offset) {
			ISP_WARNING("[ %s:%d ] buf size too small\n", __func__, __LINE__);
			return -EFAULT;
		}
	}
	return 0;
}

static int tx_isp_get_mdns_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct mdns_plane plane[MDNS_PLANE_NUM];
	struct isp_buf_info info;
	int i, num;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	info.paddr = 0;
	info.size = 0;
	if (core && info.vinum < ISPCORENUM) {
		num = mdns_planes(core, info.vinum, plane);
		for (i = 0; i < num; i++)
			info.size += plane[i].size;
	}
	if (private_copy_to_user((void __user *)arg, &info, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static unsigned int raw_bits(struct tx_isp_video_in *vin)
{
	return vin->mbus.code >= TISP_VI_FMT_SBGGR12_1X12 && vin->mbus.code <= TISP_VI_FMT_SRGGB12_1X12 ? 12 : 10;
}

/*
 * Bytes for the frames that wait for the WDR: the whole picture, or no more
 * than the lines between the two exposures.  0: the sensor isn't in a WDR mode.
 */
static unsigned int wdr_buf_size(struct tx_isp_core_device *core, struct tx_isp_video_in *vin, unsigned int bits)
{
	unsigned int cache;

	if (vin->attr->data_type)
		core->wdr_mode = vin->attr->data_type;
	switch (core->wdr_mode) {
	case TX_SENSOR_DATA_TYPE_WDR_FS:
		return vin->vi_max_width * vin->vi_max_height * 4;
	case TX_SENSOR_DATA_TYPE_WDR_DOL:
		cache = vin->attr->wdr_cache;
		return ((cache >> 1) * bits >> 3) + (cache >> 6);
	default:
		return 0;
	}
}

static bool wdr_mode_known(struct tx_isp_core_device *core)
{
	return core->wdr_mode == TX_SENSOR_DATA_TYPE_WDR_FS || core->wdr_mode == TX_SENSOR_DATA_TYPE_WDR_DOL;
}

static int tx_isp_wdr_set_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_initarg init;
	struct isp_buf_info info;
	unsigned int size;
	int i;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core || info.vinum >= ISPCORENUM || !core->vin[info.vinum].attr)
		return -EINVAL;
	/* 10 bits for a 12 bit sensor too, unlike tx_isp_wdr_get_buf() */
	size = wdr_buf_size(core, &core->vin[info.vinum], 10);
	if (!wdr_mode_known(core)) {
		ISP_ERROR("[ %s:%d ] Not the wdr mode, do not need to alloc buf!!!\n", __func__, __LINE__);
		return -1;
	}

	if (info.size < size) {
		ISP_INFO("[ %s:%d ] buf size too small\n", __func__, __LINE__);
		core->wdr_en[info.vinum] = 0;
		init.enable = 0;
		init.vinum = info.vinum;
		tx_isp_subdev_call(tx_isp_core_subdev(module), core, ioctl, TX_ISP_EVENT_S_WDR_MODE, &init);
		return -EFAULT;
	}
	for (i = 0; i < 2; i++) {
		system_reg_write(ISP_BUF_ADDR(i), info.paddr);
		system_reg_write(ISP_BUF_SIZE(i), size);
	}
	system_reg_write(ISP_BUF_ENABLE, 0);
	return 0;
}

static int tx_isp_wdr_get_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_video_in *vin;
	struct isp_buf_info info;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core || info.vinum >= ISPCORENUM || !core->vin[info.vinum].attr)
		return -EINVAL;
	vin = &core->vin[info.vinum];
	info.paddr = 0;
	info.size = wdr_buf_size(core, vin, raw_bits(vin));
	if (!wdr_mode_known(core))
		ISP_WARNING("[ %s:%d ] Not the wdr mode, do not need to alloc buf!!!\n", __func__, __LINE__);
	if (private_copy_to_user((void __user *)arg, &info, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

/* before the stream: which WDR the sensor will have */
static int tx_isp_wdr_open(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_wdr_open wdr;

	memset(&wdr, 0, sizeof(wdr));
	if (private_copy_from_user(&wdr, (void __user *)arg, sizeof(wdr)) || !wdr.mode) {
		ISP_ERROR("[ %s:%d ] vinum is %d, copy from user error\n", __func__, __LINE__, wdr.vinum & 0xff);
		return -EFAULT;
	}
	if (!core)
		return -EINVAL;
	core->wdr_mode = wdr.mode;
	return 0;
}

/* change the sensor's mode, also while it streams */
static int tx_isp_wdr_switch(struct tx_isp_module *module, unsigned long arg, int enable)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_subdev *sd = tx_isp_core_subdev(module);
	struct tx_isp_sensor_attribute *attr;
	struct tx_isp_initarg init;
	unsigned int vinum = 0;

	if (private_copy_from_user(&vinum, (void __user *)arg, sizeof(vinum))) {
		ISP_ERROR("[ %s:%d ] vinum is %d, copy from user error\n", __func__, __LINE__, vinum);
		return -EFAULT;
	}
	if (!core || vinum >= ISPCORENUM)
		return -EINVAL;
	if (enable ? core->wdr_en[vinum] == 1 : core->wdr_en[vinum] == 0)
		return 0;

	if (enable)
		ISP_INFO("[ %s:%d ] Vinum is %d, WDR EN is %d##\n", __func__, __LINE__, vinum, 1);
	core->wdr_en[vinum] = enable;
	if (!core->wdr_mode)
		return 0;

	init.enable = enable;
	init.vinum = vinum;
	tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_SENSOR_WDR_STOP, &init);
	tx_isp_subdev_call(sd, core, ioctl, TX_ISP_EVENT_S_WDR_MODE, &init);
	tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_SENSOR_WDR, &init);
	attr = core->vin[vinum].attr;
	if (attr) {
		attr->integration_time = 0;
		attr->integration_time_short = 0;
		attr->again = 0;
		attr->again_short = 0;
		attr->dgain = 0;
	}
	return 0;
}

/* tell the core and the VIC where the frame channels' pictures come from */
static int tx_isp_bind_inputs(struct tx_isp_module *module, struct tx_isp_internal_input_attr *attr)
{
	struct tx_isp_subdev *sd = tx_isp_core_subdev(module);
	int ret;

	ret = tx_isp_subdev_call(sd, core, ioctl, TX_ISP_EVENT_ADD_INTERNAL_INPUT, NULL);
	/* the application gets the sum of the two results */
	return ret + tx_isp_subdev_call(sd, core, ioctl, TX_ISP_EVENT_SET_INTERNAL_INPUT, attr);
}

/* the first frame channel gets the sensor's picture as it is, from the VIC */
static int tx_isp_bypass_all(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_internal_input_attr attr[TISP_CHANNEL_NUM];
	struct tx_isp_initarg init;
	int i;

	if (private_copy_from_user(&init, (void __user *)arg, sizeof(init))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core)
		return -ENODEV;
	for (i = 0; i < TISP_CHANNEL_NUM; i++)
		attr[i] = core->chans[i].attr;
	if (init.enable) {
		attr[0].ch = TX_ISP_INTERNAL_CHANNEL_VIC_DMA0;
		attr[0].vdma.vc_index = 0;
		attr[0].vdma.streamon = 1;
	} else {
		attr[0].ch = TX_ISP_INTERNAL_CHANNEL_ISP_DMA0;
	}
	return tx_isp_bind_inputs(module, attr);
}

static int tx_isp_set_internal_channel_attr(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_internal_channel_attr user[TISP_CHANNEL_NUM];
	struct tx_isp_internal_input_attr attr[TISP_CHANNEL_NUM];
	int i, last = -1;

	if (private_copy_from_user(user, (void __user *)arg, sizeof(user))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (user[0].type == user[1].type || user[0].type == user[2].type || user[1].type == user[2].type) {
		ISP_ERROR("[ %s:%d ] An internal channel cannot be bound more than once !!!\n", __func__, __LINE__);
		return -EFAULT;
	}
	memset(attr, 0, sizeof(attr));
	for (i = 0; i < TISP_CHANNEL_NUM; i++) {
		if ((unsigned int)user[i].type >= TX_ISP_INTERNAL_CHANNEL_VIC_BUTT) {
			ISP_WARNING("[ %s:%d ] The channel type exceeds the upper limit !!!\n", __func__, __LINE__);
			return -EINVAL;
		}
		attr[i].ch = user[i].type;
		attr[i].vdma.vc_index = user[i].vc_index;
		if (user[i].type >= TX_ISP_INTERNAL_CHANNEL_VIC_DMA0)
			last = i;
	}
	/* the VIC starts with the last one of its channels */
	if (last >= 0)
		attr[last].vdma.streamon = 1;
	return tx_isp_bind_inputs(module, attr);
}

static int tx_isp_get_internal_channel_attr(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_internal_channel_attr user[TISP_CHANNEL_NUM];
	struct tx_isp_internal_input_attr attr[TISP_CHANNEL_NUM];
	int i, ch, ret;

	if (!core)
		return -ENODEV;
	memset(attr, 0, sizeof(attr));
	memset(user, 0, sizeof(user));
	for (i = 0; i < TISP_CHANNEL_NUM; i++) {
		for (ch = 0; ch < TX_ISP_INTERNAL_CHANNEL_VIC_BUTT; ch++)
			if (core->chans[i].input == &core->inputs[ch])
				break;
		attr[i].ch = ch;
	}
	ret = tx_isp_subdev_call(tx_isp_core_subdev(module), core, ioctl, TX_ISP_EVENT_GET_INTERNAL_INPUT, attr);
	for (i = 0; i < TISP_CHANNEL_NUM; i++) {
		user[i].type = attr[i].ch;
		user[i].vc_index = attr[i].vdma.vc_index;
	}
	if (private_copy_to_user((void __user *)arg, user, sizeof(user))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return ret;
}

/* the application wants to wait for the end of the VIC's frames, or no longer */
static int tx_isp_set_vicdone_cbfunc_attr(unsigned long arg)
{
	int enable = 0;

	if (private_copy_from_user(&enable, (void __user *)arg, sizeof(enable))) {
		ISP_ERROR("[ %s:%d ] Failed to copy to user\n", __func__, __LINE__);
		return -ENOMEM;
	}
	if (enable)
		private_init_completion(&globe_wait_attr.comp);
	globe_wait_attr.vic_completion = !!enable;
	return 0;
}

static int tx_isp_get_vicdone_cbfunc_attr(unsigned long arg)
{
	int ret;

	ret = private_wait_for_completion_interruptible(&globe_wait_attr.comp);
	if (ret >= 0)
		ret = 1;
	if (private_copy_to_user((void __user *)arg, &ret, sizeof(ret))) {
		ISP_ERROR("[ %s:%d ] Failed to copy to user\n", __func__, __LINE__);
		return -ENOMEM;
	}
	return 0;
}

/* wait for the next statistics; the application calls this in a loop */
static int tx_isp_get_ae_algo_handle(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tisp_ae_algo_info *info;
	struct tisp_ae_exprinfo expr;
	struct tx_isp_video_in *vin;
	const int vinum = 0;
	int ret = 0;

	private_wait_for_completion_interruptible(&ae_algo_comp[vinum]);

	tx_isp_stream_lock();
	private_mutex_lock(&algo_mlock);
	info = ae_info_mine[vinum];
	if (!info || !core || !core->vin[vinum].attr) {
		ret = -EPERM;
		goto exit;
	}
	vin = &core->vin[vinum];
	memset(info->statis, 0, sizeof(*info) - offsetof(struct tisp_ae_algo_info, statis));
	tisp_g_ae_statis_attr(vinum, info->statis);
	tisp_g_ae_exprinfo_attr(vinum, &expr);
	info->now = expr.expr.now;
	info->now_short = expr.expr_short.now;
	info->wdr_en = core->wdr_en[vinum];
	info->total_width = vin->attr->total_width;
	info->total_height = vin->attr->total_height;
	info->fps = vin->fps;
	info->width = vin->vi_max_width;
	info->height = vin->vi_max_height;

	if (private_copy_to_user((void __user *)arg, info, sizeof(*info))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		ret = -EFAULT;
	}
exit:
	private_mutex_unlock(&algo_mlock);
	tx_isp_stream_unlock();
	return ret;
}

static int tx_isp_set_ae_algo_handle(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_ae_algo_result result;

	if (private_copy_from_user(&result, (void __user *)arg, sizeof(result))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (result.vinum >= ISPCORENUM)
		return 0;
	/* the ISP may be off, or be turned off meanwhile: was not checked */
	if (!tisp_state_lock(result.vinum))
		return -EINVAL;
	tisp_ae_algo_handle(result.vinum, (struct tisp_ae_algo_attr *)&result);
	tisp_state_unlock();
	return 0;
}

static int tx_isp_set_ae_algo_open(struct tx_isp_module *module, struct file *file, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_sensor_attribute *attr;
	struct tisp_ae_algo_func func;
	struct tisp_ae_algo_info *info;
	unsigned int vinum;

	if (private_copy_from_user(&func, (void __user *)arg, sizeof(func))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (func.version != TISP_ALGO_VERSION) {
		ISP_ERROR("[ %s:%d ] Ae Algo Function register version error\n", __func__, __LINE__);
		return -EPERM;
	}
	vinum = func.vinum;
	if (!core || vinum >= ISPCORENUM || !core->vin[vinum].attr)
		return -EINVAL;

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	memset(info, 0, sizeof(*info));

	if (!tisp_state_lock(vinum)) {
		private_kfree(info);
		return -EINVAL;
	}
	/* before the interrupt thread may complete it; a program may still wait for it */
	ae_algo_comp[vinum].done = 0;
	tisp_ae_algo_init(vinum, 1, (struct tisp_ae_algo_init *)&func);
	tisp_state_unlock();

	private_mutex_lock(&algo_mlock);
	private_kfree(ae_info_mine[vinum]);
	ae_info_mine[vinum] = info;
	private_mutex_unlock(&algo_mlock);
	ae_algo_file[vinum] = file;

	attr = core->vin[vinum].attr;
	func.fps = core->vin[vinum].fps;
	func.integration_time = attr->integration_time;
	func.again = tisp_math_exp2(attr->again, 16, 10);
	func.dgain = tisp_math_exp2(attr->dgain, 16, 10);
	func.integration_time_short = attr->integration_time_short;
	func.again_short = tisp_math_exp2(attr->again_short, 16, 10);
	func.dgain_short = tisp_math_exp2(attr->dgain_short, 16, 10);
	if (core->wdr_en[vinum] == 0) {
		func.isp_dgain = system_reg_read(ISP_AE_DGAIN) & 0xffff;
	} else {
		func.isp_dgain = system_reg_read(ISP_AE_DGAIN_WDR) & 0xffff;
		func.isp_dgain_short = system_reg_read(ISP_AE_DGAIN_WDR_SHORT) & 0xffff;
	}

	if (private_copy_to_user((void __user *)arg, &func, sizeof(func))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

/* the ISP's own AE goes on */
static void tx_isp_ae_algo_stop(unsigned int vinum)
{
	tisp_ae_algo_deinit(vinum);
	if (tisp_state_lock(vinum)) {
		tisp_ae_algo_init(vinum, 0, NULL);
		tisp_state_unlock();
	}

	private_mutex_lock(&algo_mlock);
	/* no more statistics: who waits for them gets an error, until the next start */
	if (ae_info_mine[vinum])
		complete_all(&ae_algo_comp[vinum]);
	private_kfree(ae_info_mine[vinum]);
	ae_info_mine[vinum] = NULL;
	private_mutex_unlock(&algo_mlock);
	ae_algo_file[vinum] = NULL;
}

static int tx_isp_set_ae_algo_close(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_algo_deinit deinit;

	if (private_copy_from_user(&deinit, (void __user *)arg, sizeof(deinit))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (deinit.vinum >= ISPCORENUM)
		return -EINVAL;
	tx_isp_ae_algo_stop(deinit.vinum);
	return 0;
}

/* the file with the tuning parameters, which the core loads */
static int tx_isp_set_default_bin_path(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct isp_core_bin_path path;

	if (private_copy_from_user(&path, (void __user *)arg, sizeof(path))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (path.vinum >= ISPCORENUM) {
		ISP_ERROR("[ %s:%d ] vinum exceeds upper limit!!!\n", __func__, __LINE__);
		return 0;
	}
	path.path[sizeof(path.path) - 1] = '\0';
	if (core)
		core->bin_path[path.vinum] = path;
	return 0;
}

static int tx_isp_get_default_bin_path(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct isp_core_bin_path path;

	if (private_copy_from_user(&path, (void __user *)arg, sizeof(path))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (path.vinum >= ISPCORENUM) {
		ISP_ERROR("[ %s:%d ] vinum exceeds upper limit!!!\n", __func__, __LINE__);
		return 0;
	}
	if (core)
		strcpy(path.path, core->bin_path[path.vinum].path);
	if (private_copy_to_user((void __user *)arg, &path, sizeof(path))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static int tx_isp_set_frame_drop(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_frame_drop drop;
	int i, ret = 0;

	if (private_copy_from_user(&drop, (void __user *)arg, sizeof(drop))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	for (i = 0; i < TISP_CHANNEL_NUM; i++)
		ret = tisp_set_frame_drop(drop.vinum, i, &drop.channel[i]);
	return ret;
}

static int tx_isp_get_frame_drop(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_frame_drop drop;
	int i, ret = 0;

	if (private_copy_from_user(&drop, (void __user *)arg, sizeof(drop))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	for (i = 0; i < TISP_CHANNEL_NUM; i++)
		ret = tisp_get_frame_drop(drop.vinum, i, &drop.channel[i]);
	if (private_copy_to_user((void __user *)arg, &drop, sizeof(drop))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return ret;
}

/* change to the parameters for the time of the day, after ten frames */
static int tx_isp_start_night_mode(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	unsigned int vinum = 0;

	if (private_copy_from_user(&vinum, (void __user *)arg, sizeof(vinum))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core || vinum >= ISPCORENUM)
		return -EINVAL;
	core->isp_daynight_switch[vinum] = 10;
	return 0;
}

static long tx_isp_do_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct miscdevice *dev = filp->private_data;
	struct tx_isp_module *module = miscdev_to_module(dev);
	struct tx_isp_initarg init;

	switch (cmd) {
	case TISP_VIDIOC_ENUMINPUT:
		return tx_isp_sensor_enum_input(module, arg);
	case TISP_VIDIOC_G_INPUT:
		return tx_isp_sensor_get_input(module, arg);
	case TISP_VIDIOC_S_INPUT:
		return tx_isp_sensor_set_input(module, arg);
	case TISP_VIDIOC_REGISTER_SENSOR:
		return tx_isp_sensor_register_sensor(module, arg);
	case TISP_VIDIOC_RELEASE_SENSOR:
		return tx_isp_sensor_release_sensor(module, arg);
	case TISP_VIDIOC_STREAMON:
	case TISP_VIDIOC_STREAMOFF:
		return tx_isp_video_s_stream(module, arg);
	case TISP_VIDIOC_CREATE_SUBDEV_LINKS:
		return tx_isp_video_link_setup(module, arg);
	case TISP_VIDIOC_DESTROY_SUBDEV_LINKS:
		if (private_copy_from_user(&init, (void __user *)arg, sizeof(init))) {
			ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
			return -EFAULT;
		}
		return tx_isp_video_link_destroy(module, direct_mode ? TX_ISP_LINK_IVDC : init.vinum);
	case TISP_VIDIOC_LINKS_STREAMON:
	case TISP_VIDIOC_LINKS_STREAMOFF:
		return tx_isp_video_link_stream(module, arg);
	case TISP_VIDIOC_DRIVER_VERSION:
		return tx_isp_driver_version(module, arg);
	case TISP_VIDIOC_SET_SENSOR_REGISTER:
		return tx_isp_sensor_s_register(module, arg);
	case TISP_VIDIOC_GET_SENSOR_REGISTER:
		return tx_isp_sensor_g_register(module, arg);
	case TISP_VIDIOC_SET_MDNS_BUF_INFO:
		return tx_isp_set_mdns_buf(module, arg);
	case TISP_VIDIOC_GET_MDNS_BUF_INFO:
		return tx_isp_get_mdns_buf(module, arg);
	case TISP_VIDIOC_SET_WDR_BUF_INFO:
		return tx_isp_wdr_set_buf(module, arg);
	case TISP_VIDIOC_GET_WDR_BUF_INFO:
		return tx_isp_wdr_get_buf(module, arg);
	case TISP_VIDIOC_ISP_WDR_ENABLE:
		return tx_isp_wdr_switch(module, arg, 1);
	case TISP_VIDIOC_ISP_WDR_DISABLE:
		return tx_isp_wdr_switch(module, arg, 0);
	case TISP_VIDIOC_SET_ISP_WDR_OPEN:
		return tx_isp_wdr_open(module, arg);
	case TISP_VIDIOC_BYPASS_SENSOR:
		return tx_isp_bypass_all(module, arg);
	case TISP_VIDIOC_GET_AE_ALGO_HANDLE:
		return tx_isp_get_ae_algo_handle(module, arg);
	case TISP_VIDIOC_SET_AE_ALGO_HANDLE:
		return tx_isp_set_ae_algo_handle(module, arg);
	case TISP_VIDIOC_SET_AE_ALGO_OPEN:
		return tx_isp_set_ae_algo_open(module, filp, arg);
	case TISP_VIDIOC_SET_AE_ALGO_CLOSE:
		return tx_isp_set_ae_algo_close(module, arg);
	case TISP_VIDIOC_SET_DEFAULT_BIN_PATH:
		return tx_isp_set_default_bin_path(module, arg);
	case TISP_VIDIOC_GET_DEFAULT_BIN_PATH:
		return tx_isp_get_default_bin_path(module, arg);
	case TISP_VIDIOC_SET_FRAME_DROP:
		return tx_isp_set_frame_drop(module, arg);
	case TISP_VIDIOC_GET_FRAME_DROP:
		return tx_isp_get_frame_drop(module, arg);
	case TISP_VIDIOC_START_NIGHT_MODE:
		return tx_isp_start_night_mode(module, arg);
	case TISP_VIDIOC_SET_CHANNEL_ATTR:
		return tx_isp_set_internal_channel_attr(module, arg);
	case TISP_VIDIOC_GET_CHANNEL_ATTR:
		return tx_isp_get_internal_channel_attr(module, arg);
	case TISP_VIDIOC_SET_VIC_DONE_CB:
		return tx_isp_set_vicdone_cbfunc_attr(arg);
	case TISP_VIDIOC_GET_VIC_DONE_CB:
		return tx_isp_get_vicdone_cbfunc_attr(arg);
	default:
		return 0;
	}
}

static long tx_isp_unlocked_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	/* these wait for the ISP; the first takes the lock after that */
	bool waits = cmd == TISP_VIDIOC_GET_AE_ALGO_HANDLE || cmd == TISP_VIDIOC_GET_VIC_DONE_CB;
	long ret;

	if (waits)
		return tx_isp_do_ioctl(filp, cmd, arg);
	tx_isp_stream_lock();
	ret = tx_isp_do_ioctl(filp, cmd, arg);
	tx_isp_stream_unlock();
	return ret;
}

static int tx_isp_notify(struct tx_isp_module *this, unsigned int notification, void *data);

static int tx_isp_open(struct inode *inode, struct file *file)
{
	struct miscdevice *dev = file->private_data;
	struct tx_isp_module *module = miscdev_to_module(dev);
	struct tx_isp_device *ispdev = module_to_ispdev(module);
	struct tx_isp_module *submod = NULL;
	struct tx_isp_subdev *subdev = NULL;
	int index = 0;
	int ret = 0;

	private_mutex_lock(&ispdev->mlock);
	if(ispdev->refcnt){
		ispdev->refcnt++;
		goto exit;
	}

	memset(ispdev->active_link, 0, sizeof(ispdev->active_link));
	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		submod = module->submods[index];
		if(submod){
			subdev = module_to_subdev(submod);
			ret = tx_isp_subdev_call(subdev, internal, activate_module);
			if(ret && ret != -ENOIOCTLCMD)
				break;
		}
	}
	if(ret == -ENOIOCTLCMD)
		ret = 0;
	if(!ret)
		ispdev->refcnt = 1;
exit:
	private_mutex_unlock(&ispdev->mlock);
	return ret;
}

static int tx_isp_release(struct inode *inode, struct file *file)
{
	struct miscdevice *dev = file->private_data;
	struct tx_isp_module *module = miscdev_to_module(dev);
	struct tx_isp_device *ispdev = module_to_ispdev(module);
	struct tx_isp_module *submod = NULL;
	struct tx_isp_subdev *subdev = NULL;
	int ret = 0;
	int index = 0;
	int none = 0;

	/*
	 * misc_open() calls tx_isp_open() with the misc devices' mutex held, and
	 * nodes come and go with that mutex, too. So the order is stream_mlock,
	 * the misc devices' mutex, mlock: no node may go with mlock held.
	 */
	tx_isp_stream_lock();
	/* a program that was killed did not close its custom AE */
	for (index = 0; index < ISPCORENUM; index++)
		if (ae_algo_file[index] == file)
			tx_isp_ae_algo_stop(index);
	private_mutex_lock(&ispdev->mlock);
	if(--ispdev->refcnt)
		goto exit;

	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		submod = module->submods[index];
		if(submod){
			subdev = module_to_subdev(submod);
			ret = tx_isp_subdev_call(subdev, internal, slake_module);
			if(ret && ret != -ENOIOCTLCMD)
				break;
		}
	}
	ret = ret == -ENOIOCTLCMD ? 0 : ret;

	if(!ret){
		for(index = 0; index < ARRAY_SIZE(configs); index++)
			tx_isp_video_link_destroy(module, index);
	}
	private_mutex_unlock(&ispdev->mlock);
	tx_isp_notify(module, TX_ISP_EVENT_CREATE_FRAME_CHAN_INODE, &none);
	tx_isp_stream_unlock();
	return ret;

exit:
	private_mutex_unlock(&ispdev->mlock);
	tx_isp_stream_unlock();
	return ret;
}

int tx_isp_send_event_to_remote(struct tx_isp_subdev_pad *pad, unsigned int cmd, void *data)
{
	/* read once: the link may be taken away meanwhile */
	struct tx_isp_subdev_pad *sink = pad ? ACCESS_ONCE(pad->link.sink) : NULL;
	int ret = 0;
	if(sink && sink->event)
		ret = sink->event(sink, cmd, data);
	else
		ret = -ENOIOCTLCMD;
	return ret;
}

static int tx_isp_notify(struct tx_isp_module *this, unsigned int notification, void *data)
{
	int ret = 0;
	struct tx_isp_module *module = NULL;
	struct tx_isp_module *submod = NULL;
	struct tx_isp_subdev *subdev = NULL;
	int index = 0;

	if(globe_ispdev == NULL)
		return -ENODEV;
	module = &globe_ispdev->module;
	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		submod = module->submods[index];
		if(submod){
			subdev = module_to_subdev(submod);
			if(NOTIFICATION_TYPE_OPS(notification) == NOTIFICATION_TYPE_CORE_OPS)
				ret = tx_isp_subdev_call(subdev, core, ioctl, notification, data);
			else if(NOTIFICATION_TYPE_OPS(notification) == NOTIFICATION_TYPE_SENSOR_OPS)
				ret = tx_isp_subdev_call(subdev, sensor, ioctl, notification, data);
			else
				ret = 0;
			if(ret && ret != -ENOIOCTLCMD)
				break;
		}

	}
	if(ret == -ENOIOCTLCMD)
		return 0;
	return ret;
}

extern struct platform_driver tx_isp_vin_driver;
extern struct platform_driver tx_isp_csi_driver;
extern struct platform_driver tx_isp_core_driver;
extern struct platform_driver tx_isp_ivdc_driver;
extern struct platform_driver tx_isp_fs_driver;

static struct platform_driver * const isp_drivers[] = {
	&tx_isp_vin_driver,
	&tx_isp_csi_driver,
	&tx_isp_vic_driver,
	&tx_isp_core_driver,
	&tx_isp_ivdc_driver,
	&tx_isp_fs_driver,
};

static const unsigned int drivers_num = ARRAY_SIZE(isp_drivers);

static void tx_isp_unregister_platforms(struct tx_isp_platform *pform)
{
	int index = 0;

	for(index = 0; index < TX_ISP_PLATFORM_MAX_NUM; index++){
		if(pform[index].drv){
			pform[index].drv->remove(pform[index].dev);
		}
		if(pform[index].dev){
			private_platform_device_unregister(pform[index].dev);
		}
	}
	return;
}


static int tx_isp_match_and_register_platforms(struct tx_isp_device_descriptor *desc, struct tx_isp_platform *pform)
{
	struct platform_device *dev;
	struct platform_driver *drv;
	int dev_index, drv_index;
	int ret = 0;
	if(desc == NULL)
		return -EINVAL;
	if(desc->entity_num > TX_ISP_PLATFORM_MAX_NUM)
	{
		ISP_ERROR("[ %s:%d ] The number of platform device is too much!\n", __func__, __LINE__);
		return -EINVAL;
	}
	for(dev_index = 0; dev_index < desc->entity_num; dev_index++){
		dev = desc->entities[dev_index];
		pform[dev_index].dev = dev;
		for(drv_index = 0; drv_index < drivers_num; drv_index++){
			drv = isp_drivers[drv_index];
			if(strcmp(dev->name, drv->driver.name) == 0){
				ret = private_platform_device_register(dev);
				if(ret){
					ISP_ERROR("[ %s:%d ] Failed to register isp device(%d)\n", __func__, __LINE__, dev_index);
					pform[dev_index].dev = NULL;
					goto error;
				}
				/*
				 * The others go on without it, as they always did, see
				 * tx_isp_create_graph_and_nodes(). But its remove was
				 * called, and what it had freed was used.
				 */
				if(drv->probe && drv->probe(dev)){
					ISP_ERROR("[ %s:%d ] Failed to probe isp device(%d)\n", __func__, __LINE__, dev_index);
					private_platform_set_drvdata(dev, NULL);
					break;
				}
				pform[dev_index].drv = drv;
				break;
			}
		}
	}

	return 0;
error:
	tx_isp_unregister_platforms(pform);
	return ret;
}

int tx_isp_module_init(struct platform_device *pdev, struct tx_isp_module *module)
{
	int ret = 0;
	struct tx_isp_descriptor *desc = NULL;
	if(!module){
		ISP_ERROR("[ %s:%d ] the parameters are invalid!\n", __func__, __LINE__);
		return -EINVAL;
	}
	desc = pdev ? pdev->dev.platform_data : NULL;
	if(desc)
		module->desc = *desc;
	module->parent = NULL;
	memset(module->submods, 0, sizeof(module->submods));
	module->name = pdev->name;
	module->ops = NULL;
	module->debug_ops = NULL;
	module->dev = &(pdev->dev);
	module->notify = tx_isp_notify;

	return ret;
}

void tx_isp_module_deinit(struct tx_isp_module *module)
{
	if(module)
		memset(module, 0, sizeof(*module));
}

static int isp_subdev_init_clks(struct tx_isp_subdev *sd, struct tx_isp_device_clk *info)
{
	struct clk **clks = NULL;
	unsigned int num = sd->clk_num;
	int ret = 0;
	int i;

	if(!sd->clk_num){
		sd->clks = NULL;
		return 0;
	}

	clks = (struct clk **)private_kmalloc(sizeof(*clks) * num, GFP_KERNEL);
	if(!clks){
		ISP_ERROR("[ %s:%d ] Failed to allocate core's clks\n", __func__, __LINE__);
		ret = -ENOMEM;
		goto exit;
	}
	memset(clks, 0, sizeof(*clks) * num);
	for (i = 0; i < num; i++) {
		clks[i] = private_devm_clk_get(sd->module.dev, info[i].name);
		if (IS_ERR(clks[i])) {
			ISP_ERROR("[ %s:%d ] i %d Failed to get %s clock %ld\n", __func__, __LINE__, i, info[i].name, PTR_ERR(clks[i]));
			ret = PTR_ERR(clks[i]);
			goto failed_to_get_clk;
		}
		if(info[i].rate != DUMMY_CLOCK_RATE) {
			ret = private_clk_set_rate(clks[i], info[i].rate);
			if(ret){
				ISP_ERROR("[ %s:%d ] Failed to set %s clock rate(%ld)\n", __func__, __LINE__, info[i].name, info[i].rate);
				goto failed_to_get_clk;
			}
		}
	}
	sd->clks = clks;
	return 0;
failed_to_get_clk:
	while(--i >= 0){
		private_devm_clk_put(sd->module.dev, clks[i]);
	}
	private_kfree(clks);
exit:
	return ret;
}

static int isp_subdev_release_clks(struct tx_isp_subdev *sd)
{
	struct clk **clks = sd->clks;
	int i = 0;

	if(clks == NULL)
		return 0;
	for (i = sd->clk_num - 1; i >= 0; i--)
		private_devm_clk_put(sd->module.dev, clks[i]);

	private_kfree(clks);
	sd->clks = NULL;
	return 0;
}

static int tx_isp_subdev_device_init(struct tx_isp_subdev *sd, struct tx_isp_subdev_descriptor *desc)
{
	int ret = 0;
	int index = 0;
	int count = 0;
	struct tx_isp_subdev_pad *outpads = NULL;
	struct tx_isp_subdev_pad *inpads = NULL;

	/* init clks */
	sd->clk_num = desc->clks_num;
	ret = isp_subdev_init_clks(sd, desc->clks);
	if(ret){
		ISP_ERROR("[ %s:%d ] Failed to init %s's clks!\n", __func__, __LINE__, sd->module.name);
		return ret;
	}
	/* init pads */
	for(index = 0; index < desc->pads_num; index++){
		if(desc->pads[index].type == TX_ISP_PADTYPE_OUTPUT)
			sd->num_outpads++;
		else
			sd->num_inpads++;
	}

	if(sd->num_outpads){
		outpads = (struct tx_isp_subdev_pad *)private_kmalloc(sizeof(*outpads) * sd->num_outpads, GFP_KERNEL);
		if(!outpads){
			ISP_ERROR("[ %s:%d ] Failed to malloc %s's outpads\n", __func__, __LINE__,sd->module.name);
			ret = -ENOMEM;
			goto failed_outpads;
		}
		memset(outpads, 0, sizeof(*outpads) * sd->num_outpads);

		count = 0;
		for(index = 0; index < desc->pads_num; index++){
			if(desc->pads[index].type == TX_ISP_PADTYPE_OUTPUT){
				outpads[count].sd = sd;
				outpads[count].index = count;
				outpads[count].type = desc->pads[index].type;
				outpads[count].links_type = desc->pads[index].links_type;
				outpads[count].state = TX_ISP_PADSTATE_FREE;
				outpads[count].link.flag = TX_ISP_LINKFLAG_DYNAMIC;
				count++;
			}
		}
	}
	if(sd->num_inpads){
		inpads = (struct tx_isp_subdev_pad *)private_kmalloc(sizeof(*inpads) * sd->num_inpads, GFP_KERNEL);
		if(!inpads){
			ISP_ERROR("[ %s:%d ] Failed to malloc %s's inpads\n", __func__, __LINE__,sd->module.name);
			ret = -ENOMEM;
			goto failed_inpads;
		}
		memset(inpads, 0, sizeof(*inpads) * sd->num_inpads);

		count = 0;
		for(index = 0; index < desc->pads_num; index++){
			if(desc->pads[index].type == TX_ISP_PADTYPE_INPUT){
				inpads[count].sd = sd;
				inpads[count].index = count;
				inpads[count].type = desc->pads[index].type;
				inpads[count].links_type = desc->pads[index].links_type;
				inpads[count].state = TX_ISP_PADSTATE_FREE;
				inpads[count].link.flag = TX_ISP_LINKFLAG_DYNAMIC;
				count++;
			}
		}
	}
	sd->outpads = outpads;
	sd->inpads = inpads;

	return 0;
failed_inpads:
	private_kfree(outpads);
failed_outpads:
	isp_subdev_release_clks(sd);
	return ret;
}

static inline int tx_isp_subdev_widget_init(struct tx_isp_subdev *sd, struct tx_isp_widget_descriptor *desc)
{
	/* init clks */
	sd->clk_num = desc->clks_num;
	return isp_subdev_init_clks(sd, desc->clks);
}

static void tx_isp_subdev_unmap(struct tx_isp_subdev *sd)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(sd->base); i++) {
		if (sd->base[i])
			private_iounmap(sd->base[i]);
		sd->base[i] = NULL;
	}
	for (i = 0; i < ARRAY_SIZE(sd->res); i++) {
		if (sd->res[i])
			private_release_mem_region(sd->res[i]->start, sd->res[i]->end - sd->res[i]->start + 1);
		sd->res[i] = NULL;
	}
}

int tx_isp_subdev_init(struct platform_device *pdev, struct tx_isp_subdev *sd, struct tx_isp_subdev_ops *ops)
{
	int ret = 0;
	struct resource *res = NULL;
	int index = 0;
	struct tx_isp_device_descriptor *desc = NULL;
	if(!pdev || !sd){
		ISP_ERROR("[ %s:%d ] the parameters are invalid!\n", __func__, __LINE__);
		return -EINVAL;
	}
	/* subdev ops */
	sd->ops = ops;

	ret = tx_isp_module_init(pdev, &sd->module);
	if(ret){
		ISP_ERROR("[ %s:%d ] Failed to init isp module(%s)\n", __func__, __LINE__, pdev->name);
		ret = -ENOMEM;
		goto exit;
	}

	desc = pdev->dev.platform_data;
	if(desc == NULL)
		goto done;

	/* init interrupt */
	ret = tx_isp_request_irq(pdev, &sd->irqdev);
	if(ret){
		ISP_ERROR("[ %s:%d ] Failed to request irq!\n", __func__, __LINE__);
		goto failed_irq;
	}

	/* the registers, up to three areas */
	for(index = 0; index < min_t(int, pdev->num_resources, ARRAY_SIZE(sd->base)); index++){
		res = private_platform_get_resource(pdev, IORESOURCE_MEM, index);
		if(!res || strcmp(res->name, TX_ISP_DEV_NAME))
			continue;
		sd->res[index] = private_request_mem_region(res->start,
				res->end - res->start + 1, dev_name(&pdev->dev));
		if (!sd->res[index]) {
			ISP_ERROR("[ %s:%d ] Not enough memory for resources\n", __func__, __LINE__);
			ret = -EBUSY;
			goto failed_req;
		}

		sd->base[index] = private_ioremap(res->start, res->end - res->start + 1);
		if (!sd->base[index]) {
			ISP_ERROR("[ %s:%d ] Unable to ioremap registers\n", __func__, __LINE__);
			ret = -ENXIO;
			goto failed_req;
		}
	}

	/* init subdev */
	if(desc->type == TX_ISP_TYPE_SUBDEV){
		ret = tx_isp_subdev_device_init(sd, (void*)desc);
	}else if(desc->type == TX_ISP_TYPE_WIDGET){
		ret = tx_isp_subdev_widget_init(sd, (void*)desc);
	}else{
		ISP_INFO("[ %s:%d ] It's header!\n", __func__, __LINE__);
	}
	if(ret){
		ISP_ERROR("[ %s:%d ] Failed to init subdev!\n", __func__, __LINE__);
		goto failed_req;
	}
done:
	return 0;
failed_req:
	tx_isp_subdev_unmap(sd);
	tx_isp_free_irq(&sd->irqdev);
failed_irq:
	tx_isp_module_deinit(&sd->module);
exit:
	return ret;
}
EXPORT_SYMBOL(tx_isp_subdev_init);

void tx_isp_subdev_deinit(struct tx_isp_subdev *sd)
{
	struct tx_isp_module *module = &sd->module;
	/* only if there is a node: this was called without one after an error */
	if(module->ops && module->miscdev.fops)
		private_misc_deregister(&module->miscdev);

	isp_subdev_release_clks(sd);
	if(sd->outpads)
		private_kfree(sd->outpads);
	if(sd->inpads)
		private_kfree(sd->inpads);
	tx_isp_subdev_unmap(sd);
	tx_isp_free_irq(&sd->irqdev);
	tx_isp_module_deinit(&sd->module);
	sd->ops = NULL;
}
EXPORT_SYMBOL(tx_isp_subdev_deinit);

int tx_isp_create_graph_and_nodes(struct tx_isp_device* ispdev)
{
	int ret = 0;
	int index = 0;
	struct tx_isp_platform *pdevs = ispdev->pdevs;
	struct tx_isp_module *module = NULL;
	struct tx_isp_module *submodule = NULL;
	struct tx_isp_module *header = &ispdev->module;

	/* First, find subdevs */
	for(index = 0; index < ispdev->pdev_num; index++){
		module = private_platform_get_drvdata(pdevs[index].dev);
		if(IS_ERR_OR_NULL(module)){
			ISP_WARNING("[ %s:%d ] Can't find the module(%d) driver!\n", __func__, __LINE__, index);
			continue;
		}
		if(module->desc.type == TX_ISP_TYPE_SUBDEV){
			header->submods[TX_ISP_GET_ID(module->desc.unitid)] = module;
		}
	}
	/* Second, find widgets */
	for(index = 0; index < ispdev->pdev_num; index++){
		module = private_platform_get_drvdata(pdevs[index].dev);
		if(IS_ERR_OR_NULL(module))
			continue;
		if(module->desc.type == TX_ISP_TYPE_WIDGET){
			submodule = header->submods[TX_ISP_GET_ID(module->desc.parentid)];
			if(submodule == NULL){
				ISP_ERROR("[ %s:%d ] the module(%d.%d) doesn't have parent!\n", __func__, __LINE__,module->desc.parentid, module->desc.unitid);
				ret = -EINVAL;
				break;
			}
			submodule->submods[TX_ISP_GET_ID(module->desc.unitid)] = module;
		}
	}

	/* Thrid, create misc device and debug node */
	for(index = 0; index < ispdev->pdev_num; index++){
		module = private_platform_get_drvdata(pdevs[index].dev);
		if(IS_ERR_OR_NULL(module))
			continue;
		if(module->ops){
			module->miscdev.minor = MISC_DYNAMIC_MINOR;
			module->miscdev.name = module->name;
			module->miscdev.fops = module->ops;
			ret = private_misc_register(&module->miscdev);
			if (ret < 0) {
				ret = -ENOENT;
				module->miscdev.fops = NULL;
				ISP_ERROR("[ %s:%d ] Failed to register tx-isp miscdev(%d.%d)!\n", __func__, __LINE__, module->desc.parentid, module->desc.unitid);
				goto failed_misc_register;
			}
		}
		if(module->debug_ops){
			private_proc_create_data(module->name, S_IRUGO, ispdev->proc, module->debug_ops, (void *)module);
		}
	}
	return 0;
failed_misc_register:
	while(--index >= 0){
		module = private_platform_get_drvdata(pdevs[index].dev);
		if(IS_ERR_OR_NULL(module))
			continue;
		if(module->ops){
			private_misc_deregister(&module->miscdev);
			module->miscdev.fops = NULL;
		}
	}
	return ret;
}

static struct file_operations tx_isp_fops = {
	.owner = THIS_MODULE,	/* rmmod while it is open: -EBUSY; was not set */
	.open = tx_isp_open,
	.release = tx_isp_release,
	.unlocked_ioctl = tx_isp_unlocked_ioctl,
};

static int tx_isp_probe(struct platform_device *pdev)
{
	struct tx_isp_device* ispdev = NULL;
	struct tx_isp_device_descriptor *desc = NULL;
	struct tx_isp_module *module = NULL;
	int ret = ISP_SUCCESS;

	ispdev = (struct tx_isp_device*)private_kmalloc(sizeof(*ispdev), GFP_KERNEL);
	if (!ispdev) {
		ISP_ERROR("[ %s:%d ] Failed to allocate camera device\n", __func__, __LINE__);
		ret = -ENOMEM;
		goto exit;
	}

	memset(ispdev, 0, sizeof(*ispdev));

	/*
	 * The sensors' drivers and the library have these layouts too; the
	 * kernels differ in the size of the module's miscdevice.
	 */
	BUILD_BUG_ON_LAYOUT(sizeof(struct tx_isp_subdev) - sizeof(struct miscdevice) != 0xec);
	BUILD_BUG_ON(sizeof(struct tx_isp_video_in) != 0x60);
	BUILD_BUG_ON(sizeof(struct isp_core_output_channel) != 0xe8);
	BUILD_BUG_ON(sizeof(struct tisp_ae_algo_func) != 0x88);
	BUILD_BUG_ON(sizeof(struct tisp_ae_algo_info) != 0x7d2);

	/* register subdev */
	desc = pdev->dev.platform_data;
	ret = tx_isp_match_and_register_platforms(desc, ispdev->pdevs);
	if(ret){
		goto failed_to_match;
	}
	ispdev->pdev_num = desc->entity_num;

	/* init self */
	private_spin_lock_init(&ispdev->slock);
	private_mutex_init(&ispdev->mlock);
	ret = tx_isp_module_init(pdev, &ispdev->module);
	if(ret){
		ISP_ERROR("[ %s:%d ] Failed to init isp module(%d.%d)\n", __func__, __LINE__, desc->parentid, desc->unitid);
		ret = -ENOMEM;
		goto failed_to_ispmodule;
	}

	tx_isp_set_module_nodeops(&ispdev->module, &tx_isp_fops);
	module = &ispdev->module;

	module->miscdev.minor = MISC_DYNAMIC_MINOR;
	module->miscdev.name = "tx-isp";
	module->miscdev.fops = &tx_isp_fops;
	ret = private_misc_register(&module->miscdev);
	if (ret < 0) {
		ret = -ENOENT;
		ISP_ERROR("[ %s:%d ] Failed to register tx-isp miscdev!\n", __func__, __LINE__);
		goto failed_misc_register;
	}

	ispdev->proc = private_jz_proc_mkdir("isp");
	if (!ispdev->proc) {
		ret = -ENOENT;
		ISP_ERROR("[ %s:%d ] Failed to create debug directory of tx-isp!\n", __func__, __LINE__);
		goto failed_to_proc;
	}
	private_platform_set_drvdata(pdev, ispdev);
	globe_ispdev = ispdev;

	/* create the topology graph of isp modules */
	ret = tx_isp_create_graph_and_nodes(ispdev);
	if(ret){
		goto failed_to_nodes;
	}

	isp_mem_init();
	ispdev->version = TX_ISP_DRIVER_VERSION;
	ISP_WARNING("@@@@ tx-isp-probe ok (version %s) @@@@\n", ispdev->version);
	return 0;

failed_to_nodes:
	globe_ispdev = NULL;
	private_platform_set_drvdata(pdev, NULL);
	private_proc_remove(ispdev->proc);
failed_to_proc:
	private_misc_deregister(&module->miscdev);
failed_misc_register:
	tx_isp_module_deinit(&ispdev->module);
failed_to_ispmodule:
	tx_isp_unregister_platforms(ispdev->pdevs);
failed_to_match:
	private_kfree(ispdev);
exit:
	return ret;

}

static int __exit tx_isp_remove(struct platform_device *pdev)
{
	struct tx_isp_device* ispdev = private_platform_get_drvdata(pdev);
	struct tx_isp_module *module = &ispdev->module;


	private_misc_deregister(&module->miscdev);
	private_proc_remove(ispdev->proc);
	tx_isp_unregister_platforms(ispdev->pdevs);
	globe_ispdev = NULL;
	private_platform_set_drvdata(pdev, NULL);

	private_kfree(ispdev);

	return 0;
}

#ifdef CONFIG_PM
static int tx_isp_suspend(struct device *dev)
{
	struct tx_isp_device *ispdev = private_platform_get_drvdata(to_platform_device(dev));
	struct tx_isp_module *submod;
	int i, ret;

	ISP_INFO("[%s %d] Enter the suspend ... \n", __func__, __LINE__);
	for (i = 0; i < TX_ISP_ENTITY_ENUM_MAX_DEPTH; i++) {
		submod = ispdev->module.submods[i];
		if (!submod)
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(submod), internal, suspend_module);
		if (ret && ret != -ENOIOCTLCMD)
			return ret;
	}
	return 0;
}

static int tx_isp_resume(struct device *dev)
{
	struct tx_isp_device *ispdev = private_platform_get_drvdata(to_platform_device(dev));
	struct tx_isp_module *submod;
	int i, ret;

	ISP_INFO("[%s %d] Enter the resume ... \n", __func__, __LINE__);
	for (i = TX_ISP_ENTITY_ENUM_MAX_DEPTH - 1; i >= 0; i--) {
		submod = ispdev->module.submods[i];
		if (!submod)
			continue;
		ret = tx_isp_subdev_call(module_to_subdev(submod), internal, resume_module);
		if (ret && ret != -ENOIOCTLCMD)
			return ret;
	}
	return 0;
}

static struct dev_pm_ops tx_isp_pm_ops = {
	.suspend = tx_isp_suspend,
	.resume = tx_isp_resume,
};
#endif

static struct platform_driver tx_isp_driver = {
	.probe = tx_isp_probe,
	.remove = __exit_p(tx_isp_remove),
	.driver = {
		.name = "tx-isp",
		.owner = THIS_MODULE,
#ifdef CONFIG_PM
		.pm = &tx_isp_pm_ops,
#endif
	},
};

int tx_isp_init(void)
{
	int ret = 0;
	ret = private_platform_device_register(&tx_isp_platform_device);
	if(ret){
		ISP_WARNING("[ %s:%d ] Failed to insmod isp driver!!!\n", __func__, __LINE__);
		return ret;
	}

	ret = private_platform_driver_register(&tx_isp_driver);
	if(ret){
		private_platform_device_unregister(&tx_isp_platform_device);
	}
	return ret;
}
EXPORT_SYMBOL(tx_isp_init);

void tx_isp_exit(void)
{
	private_platform_driver_unregister(&tx_isp_driver);
	private_platform_device_unregister(&tx_isp_platform_device);
}
EXPORT_SYMBOL(tx_isp_exit);
