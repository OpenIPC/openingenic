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

#include <tx-isp-common.h>
#include "tx-isp-interrupt.h"
#include "tx-isp-debug.h"
#include "tx-isp-videobuf.h"
#include "tx-isp-core.h"
#include "tiziano-modules.h"

#define TX_ISP_DRIVER_VERSION "H20221206a"

#define TISP_EXPOSURE_ONE	1024		/* 1.0, .10 */
#define TISP_AE_ALGO_VERSION	0x336ac

/* registers of the ISP core */
#define ISP_WDR_BUF_ADDR	0x2004
#define ISP_WDR_BUF_STRIDE	0x2008
#define ISP_WDR_BUF_LINES	0x200c
#define ISP_AE_DGAIN_WDR	0x1000
#define ISP_AE_DGAIN_WDR_SHORT	0x100c
#define ISP_AE_DGAIN		0x1030
/* buffers of the temporal noise reduction: an address and a stride each */
#define ISP_MDNS_Y_ADDR		0x7820
#define ISP_MDNS_Y_STRIDE	0x7824
#define ISP_MDNS_UV_ADDR	0x7828
#define ISP_MDNS_UV_STRIDE	0x782c
#define ISP_MDNS_STA0_ADDR	0x7830
#define ISP_MDNS_STA0_STRIDE	0x7834
#define ISP_MDNS_STA_CFG0	0x7838
#define ISP_MDNS_STA_CFG1	0x783c
#define ISP_MDNS_STA1_ADDR	0x7840
#define ISP_MDNS_STA1_STRIDE	0x7844
#define ISP_MDNS_STA2_ADDR	0x7848
#define ISP_MDNS_STA2_STRIDE	0x784c
#define ISP_MDNS_STA3_ADDR	0x7850
#define ISP_MDNS_STA3_STRIDE	0x7854
#define ISP_MDNS_REF_Y_ADDR	0x7858
#define ISP_MDNS_REF_Y_STRIDE	0x785c
#define ISP_MDNS_REF_UV_ADDR	0x7860
#define ISP_MDNS_REF_UV_STRIDE	0x7864
#define ISP_MDNS_REF_STA_ADDR	0x7868
#define ISP_MDNS_REF_STA_STRIDE	0x786c

/* The structures below are the ones libimp's custom AE and AWB pass. */
struct tisp_ae_algo_func {
	unsigned int version;
	unsigned int reserved0[2];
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
	unsigned int reserved3[4];
};

struct tisp_ae_algo_info {
	unsigned int version;
	unsigned int id;
	unsigned int zone[TISP_ZONE_NUM];
	unsigned int hist[256];
	unsigned char hist_nodes[4];
	unsigned short hist_5bin[5];
	unsigned char zone_hor;
	unsigned char zone_ver;
	unsigned int reserved;
	unsigned int integration_time;
	unsigned int again;
	unsigned int dgain;
	unsigned int isp_dgain;
	unsigned int integration_time_short;
	unsigned int again_short;
	unsigned int dgain_short;
	unsigned int isp_dgain_short;
	unsigned int wdr_en;
	unsigned int total_width;
	unsigned int total_height;
	unsigned int fps;
	unsigned int width;
	unsigned int height;
} __attribute__((packed));

struct tisp_ae_algo_result {
	unsigned int version;
	unsigned int id;
	unsigned int change;
	unsigned int value[11];
};

struct tisp_awb_algo_info {
	unsigned int version;
	unsigned int id;
	unsigned int rgain;
	unsigned int bgain;
	unsigned int stat[4];
	unsigned char zone[3][TISP_ZONE_NUM];
} __attribute__((packed));

struct tisp_awb_algo_result {
	unsigned int version;
	unsigned int id;
	unsigned int change;
	unsigned int rgain;
	unsigned int bgain;
	unsigned int reserved;
};

struct tisp_algo_deinit {
	unsigned int version;
	unsigned int id;
};

#define TISP_FRAME_DROP_CHANNELS 3

int tx_isp_init(void);
void tx_isp_exit(void);
int tx_isp_module_init(struct platform_device *pdev, struct tx_isp_module *module);
void tx_isp_module_deinit(struct tx_isp_module *module);
int tx_isp_create_graph_and_nodes(struct tx_isp_device* ispdev);

extern struct platform_device tx_isp_platform_device;

/* a module parameter (tx-isp-debug.c); the tuning code reads it as well */
int isp_memopt = 0;

/*
 * The custom AE and AWB: tisp_ae0_process() and JZ_Isp_Awb()
 * complete these when the statistics of a frame are ready.
 */
DECLARE_COMPLETION(ae_algo_comp);
DECLARE_COMPLETION(awb_algo_comp);
struct tisp_awb_algo_info *awb_info_mine = NULL;
static struct tisp_ae_algo_info *ae_info_mine = NULL;
static struct tisp_ae_statis *ae_statis_mine = NULL;
/* the three pointers above, between the ioctls */
static DEFINE_MUTEX(algo_mlock);

DEFINE_MUTEX(tx_isp_sensor_lock);

static int wdr_switch = 0;

static struct tx_isp_device* globe_ispdev = NULL;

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
		.src = {TX_ISP_CORE_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.dst = {TX_ISP_FS_NAME, TX_ISP_PADTYPE_OUTPUT, 0},
		.flag = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_FS,
	},
};

static const struct tx_isp_link_configs configs[] = {
	{link1, ARRAY_SIZE(link1)},
	{link2, ARRAY_SIZE(link2)},
};

static const int configs_num = ARRAY_SIZE(configs);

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
	/*printk("## %s %d name = %s index = %d type = 0x%08x ##\n", __func__, __LINE__, desc->name, desc->index, desc->type);*/
	if(submod){
		subdev = module_to_subdev(submod);
		if(desc->type == TX_ISP_PADTYPE_INPUT && desc->index < subdev->num_inpads)
			pad = &(subdev->inpads[desc->index]);
		else if(desc->type == TX_ISP_PADTYPE_OUTPUT && desc->index < subdev->num_outpads)
			pad = &(subdev->outpads[desc->index]);
		else
			ISP_ERROR("Can't find the matched pad!\n");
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
#if 0
	if(link->source->state == TX_ISP_PADSTATE_STREAM || link->sink->state == TX_ISP_PADSTATE_STREAM){
		ISP_ERROR("Please stop active links firstly! %d\n", __LINE__);
		return -EPERM;
	}
#endif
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
	/*struct tx_isp_subdev_link *link = NULL;*/
	/*struct tx_isp_subdev_link *backlink = NULL;*/

	/* check links_type of pads  */
	if(!((local->links_type & remote->links_type) & flag)){
		ISP_ERROR("The link type is mismatch!\n");
		return -EPERM;
	}

	/* check state of pads */
	if(local->state == TX_ISP_PADSTATE_STREAM || remote->state == TX_ISP_PADSTATE_STREAM){
		ISP_ERROR("Please stop active links firstly! %d\n", __LINE__);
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
	int ret = 0;
	struct tx_isp_device *ispdev = module_to_ispdev(module);
	struct tx_isp_subdev_pad *src = NULL;
	struct tx_isp_subdev_pad *dst = NULL;
	struct tx_isp_link_config *config = NULL;
	int index = 0;
	int length = 0;
	int link;
	if (private_copy_from_user(&link, (void __user *)arg, sizeof(link))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}

	if(link < 0 || link >= configs_num){
		ISP_ERROR("link(%d) is invalid!\n", link);
		return -EINVAL;
	}

	/*printk("## %s %d link = %d ##\n", __func__, __LINE__, link);*/
	if(ispdev->active_link == link)
		return 0;

	config = configs[link].config;
	length = configs[link].length;

	for(index = 0; index < length; index++){
		src = find_subdev_link_pad(module, &(config[index].src));
		dst = find_subdev_link_pad(module, &(config[index].dst));
		if(src && dst){
			ret = subdev_video_setup_link(src, dst, config[index].flag);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}
	ispdev->active_link = link;

	return 0;
exit:
	return ret;
}

static int tx_isp_video_link_destroy(struct tx_isp_module *module, unsigned long arg)
{
	int ret = 0;
	struct tx_isp_device *ispdev = module_to_ispdev(module);
	struct tx_isp_subdev_pad *src = NULL;
	struct tx_isp_subdev_pad *dst = NULL;
	struct tx_isp_link_config *config = NULL;
	int index = 0;
	int length = 0;

	if(ispdev->active_link < 0)
		return 0;

	/*printk("## %s %d link = %d ##\n", __func__, __LINE__, ispdev->active_link);*/
	config = configs[ispdev->active_link].config;
	length = configs[ispdev->active_link].length;
	for(index = 0; index < length; index++){
		src = find_subdev_link_pad(module, &(config[index].src));
		dst = find_subdev_link_pad(module, &(config[index].dst));
		if(src && dst){
			ret = subdev_video_destroy_link(&src->link);
			ret = subdev_video_destroy_link(&dst->link);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}
	ispdev->active_link = -1;
	return 0;
exit:
	return ret;
}


static int tx_isp_sensor_enum_input(struct tx_isp_module *module, unsigned long arg)
{
	int ret = 0;
	struct tx_isp_subdev *subdev = NULL;
	int index = 0;
	struct v4l2_input input;
	if (private_copy_from_user(&input, (void __user *)arg, sizeof(input))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}

	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			ret = tx_isp_subdev_call(subdev, sensor, ioctl, TX_ISP_EVENT_SENSOR_ENUM_INPUT, &input);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}

	if (private_copy_to_user((void __user *)arg, &input, sizeof(input))) {
		ISP_ERROR("[%s][%d] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
exit:
	return ret;
}

static int tx_isp_sensor_get_input(struct tx_isp_module *module, unsigned long arg)
{
	int ret = 0;
	struct tx_isp_subdev *subdev = NULL;
	int index = 0;
	int input = -1;

	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			ret = tx_isp_subdev_call(subdev, sensor, ioctl, TX_ISP_EVENT_SENSOR_GET_INPUT, &input);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}

	if (private_copy_to_user((void __user *)arg, &input, sizeof(input))) {
		ISP_ERROR("[%s][%d] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
exit:
	return ret;
}

static int tx_isp_sensor_set_input(struct tx_isp_module *module, unsigned long arg)
{
	int ret = 0;
	struct tx_isp_subdev *subdev = NULL;
	int index = 0;
	int input;
	if (private_copy_from_user(&input, (void __user *)arg, sizeof(input))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}

	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			ret = tx_isp_subdev_call(subdev, sensor, ioctl, TX_ISP_EVENT_SENSOR_SET_INPUT, &input);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}

	/* return the resolution of sensor output to api */
	if (private_copy_to_user((void __user *)arg, &input, sizeof(input))) {
		ISP_ERROR("[%s][%d] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
exit:
	return ret;
}

static int tx_isp_sensor_register_sensor(struct tx_isp_module *module, unsigned long arg)
{
	int ret = 0;
	struct tx_isp_subdev *subdev = NULL;
	int index = 0;
	struct tx_isp_sensor_register_info info;
	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}

	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			ret = tx_isp_subdev_call(subdev, sensor, ioctl, TX_ISP_EVENT_SENSOR_REGISTER, &info);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}

	return 0;
exit:
	return ret;
}

static int tx_isp_sensor_release_sensor(struct tx_isp_module *module, unsigned long arg)
{
	int ret = 0;
	struct tx_isp_subdev *subdev = NULL;
	int index = 0;
	struct tx_isp_sensor_register_info info;
	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}

	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			ret = tx_isp_subdev_call(subdev, sensor, ioctl, TX_ISP_EVENT_SENSOR_RELEASE, &info);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}

	return 0;
exit:
	return ret;
}

static int tx_isp_video_s_stream(struct tx_isp_module *module, unsigned long enable)
{
	int ret = 0;
	struct tx_isp_subdev *subdev = NULL;
	int index = 0;

	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			ret = tx_isp_subdev_call(subdev, video, s_stream, enable);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}

	return 0;
exit:
	for(; index > 0; index--){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			tx_isp_subdev_call(subdev, video, s_stream, !enable);
		}
	}
	return ret;
}

static int tx_isp_video_link_stream(struct tx_isp_module *module, unsigned long enable)
{
	int ret = 0;
	struct tx_isp_subdev *subdev = NULL;
	int index = 0;

	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			ret = tx_isp_subdev_call(subdev, video, link_stream, enable);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}

	return 0;
exit:
	for(; index > 0; index--){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			tx_isp_subdev_call(subdev, video, link_stream, !enable);
		}
	}
	return ret;
}

static int tx_isp_sensor_s_register(struct tx_isp_module *module, unsigned long arg)
{
	int ret = 0;
	struct tx_isp_subdev *subdev = NULL;
	struct tx_isp_dbg_register dbg;
	struct v4l2_dbg_register reg;
	int index = 0;

	memset(&dbg, 0, sizeof(dbg));
	if (private_copy_from_user(&reg, (void __user *)arg, sizeof(reg))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}

	dbg.name = reg.match.name;
	dbg.reg = reg.reg;
	dbg.val = reg.val;
	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			ret = tx_isp_subdev_call(subdev, sensor, ioctl, TX_ISP_EVENT_SENSOR_S_REGISTER, &dbg);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}

	return 0;
exit:
	return ret;
}

static int tx_isp_sensor_g_register(struct tx_isp_module *module, unsigned long arg)
{
	int ret = 0;
	struct tx_isp_subdev *subdev = NULL;
	struct tx_isp_dbg_register dbg;
	struct v4l2_dbg_register reg;
	int index = 0;

	memset(&dbg, 0, sizeof(dbg));
	if (private_copy_from_user(&reg, (void __user *)arg, sizeof(reg))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}

	dbg.name = reg.match.name;
	dbg.reg = reg.reg;
	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		if(module->submods[index]){
			subdev = module_to_subdev(module->submods[index]);
			ret = tx_isp_subdev_call(subdev, sensor, ioctl, TX_ISP_EVENT_SENSOR_G_REGISTER, &dbg);
			if(ret && ret != -ENOIOCTLCMD)
				goto exit;
		}
	}

	reg.val = dbg.val;
	reg.size = dbg.size;
	if (private_copy_to_user((void __user *)arg, &reg, sizeof(reg))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
exit:
	return ret;
}


/* the core's device, or NULL when there is no core */
static struct tx_isp_core_device* tx_isp_get_core_device(struct tx_isp_module *module)
{
	if(module->submods[0] == NULL)
		return NULL;
	return tx_isp_get_subdevdata(module_to_subdev(module->submods[0]));
}

/*
 * The buffers of the temporal noise reduction, laid out one after the other
 * in the memory libimp gives: Y, UV and four banks of statistics, then a
 * second set at half the width. With isp_memopt there is one bank, and no
 * second set. tx_isp_get_buf() returns the size of all of it.
 */
static int tx_isp_set_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct isp_buf_info buf;
	unsigned int size = 0;
	unsigned int stride = 0;
	unsigned int height = 0;
	unsigned int bank = 0;

	if(!core)
		return -ENODEV;
	if (private_copy_from_user(&buf, (void __user *)arg, sizeof(buf))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}

	/* Y */
	stride = ((core->vin.mbus.width + 7) / 8) * 8;
	height = core->vin.mbus.height;
	size = stride * height;
	system_reg_write(ISP_MDNS_Y_ADDR, buf.paddr);
	system_reg_write(ISP_MDNS_Y_STRIDE, stride);
	if(buf.size < size){
		ISP_WARNING("%s,%d: buf size too small\n", __func__, __LINE__);
		return -EFAULT;
	}

	/* UV */
	stride = ((core->vin.mbus.width + 7) / 8) * 8;
	height = core->vin.mbus.height;
	system_reg_write(ISP_MDNS_UV_ADDR, buf.paddr + size);
	system_reg_write(ISP_MDNS_UV_STRIDE, stride);
	size += (stride * height) >> 1;
	if(buf.size < size){
		ISP_WARNING("%s,%d: buf size too small\n", __func__, __LINE__);
		return -EFAULT;
	}

	/* the statistics */
	stride = ((((core->vin.mbus.width + 31) >> 5) + 7) / 8) * 8;
	height = ((core->vin.mbus.height + 15) >> 4) + 1;
	bank = stride * height;
	system_reg_write(ISP_MDNS_STA0_ADDR, buf.paddr + size);
	system_reg_write(ISP_MDNS_STA0_STRIDE, stride);
	if(!isp_memopt){
		system_reg_write(ISP_MDNS_STA1_ADDR, buf.paddr + size + bank);
		system_reg_write(ISP_MDNS_STA1_STRIDE, stride);
		system_reg_write(ISP_MDNS_STA2_ADDR, buf.paddr + size + bank * 2);
		system_reg_write(ISP_MDNS_STA2_STRIDE, stride);
		system_reg_write(ISP_MDNS_STA3_ADDR, buf.paddr + size + bank * 3);
		system_reg_write(ISP_MDNS_STA3_STRIDE, stride);
		bank = bank * 4;
	}else{
		system_reg_write(ISP_MDNS_STA1_ADDR, buf.paddr + size);
		system_reg_write(ISP_MDNS_STA1_STRIDE, 0);
		system_reg_write(ISP_MDNS_STA2_ADDR, buf.paddr + size);
		system_reg_write(ISP_MDNS_STA2_STRIDE, 0);
		system_reg_write(ISP_MDNS_STA3_ADDR, buf.paddr + size);
		system_reg_write(ISP_MDNS_STA3_STRIDE, 0);
	}
	system_reg_write(ISP_MDNS_STA_CFG0, 0);
	system_reg_write(ISP_MDNS_STA_CFG1, 1);
	size += bank;
	if(buf.size < size){
		ISP_WARNING("%s,%d: buf size too small\n", __func__, __LINE__);
		return -EFAULT;
	}

	if(!isp_memopt){
		stride = (((core->vin.mbus.width >> 1) + 7) / 8) * 8;
		height = core->vin.mbus.height;
		system_reg_write(ISP_MDNS_REF_Y_ADDR, buf.paddr + size);
		system_reg_write(ISP_MDNS_REF_Y_STRIDE, stride);
		size += stride * height;
		if(buf.size < size){
			ISP_WARNING("%s,%d: buf size too small\n", __func__, __LINE__);
			return -EFAULT;
		}

		stride = (((core->vin.mbus.width >> 1) + 7) / 8) * 8;
		height = core->vin.mbus.height;
		system_reg_write(ISP_MDNS_REF_UV_ADDR, buf.paddr + size);
		system_reg_write(ISP_MDNS_REF_UV_STRIDE, stride);
		size += (stride * height) >> 1;
		if(buf.size < size){
			ISP_WARNING("%s,%d: buf size too small\n", __func__, __LINE__);
			return -EFAULT;
		}

		stride = (((core->vin.mbus.width >> 5) + 7) / 8) * 8;
		height = core->vin.mbus.height;
		system_reg_write(ISP_MDNS_REF_STA_ADDR, buf.paddr + size);
		system_reg_write(ISP_MDNS_REF_STA_STRIDE, stride);
		size += (stride * height) >> 5;
	}else{
		system_reg_write(ISP_MDNS_REF_Y_ADDR, buf.paddr);
		system_reg_write(ISP_MDNS_REF_Y_STRIDE, 0);
		system_reg_write(ISP_MDNS_REF_UV_ADDR, buf.paddr);
		system_reg_write(ISP_MDNS_REF_UV_STRIDE, 0);
		system_reg_write(ISP_MDNS_REF_STA_ADDR, buf.paddr);
		system_reg_write(ISP_MDNS_REF_STA_STRIDE, 0);
	}
	if(buf.size < size){
		ISP_WARNING("%s,%d: buf size too small\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static int tx_isp_get_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct isp_buf_info buf;
	unsigned int width = 0;
	unsigned int height = 0;
	unsigned int size = 0;
	unsigned int len = 0;

	if(!core)
		return -ENODEV;
	width = core->vin.mbus.width;
	height = core->vin.mbus.height;

	len = (((width + 7) / 8) * 8) * height;
	size = len + (len >> 1);
	len = ((((width + 31) >> 5) + 7) >> 3) * ((((height + 15) >> 4) + 1) << 3);
	if(!isp_memopt){
		size += len * 4;
		len = ((((width >> 1) + 7) / 8) * 8) * height;
		size += len + (len >> 1);
		len = ((((width >> 5) + 7) / 8) * 8) * height;
		size += len >> 5;
	}else{
		size += len;
	}

	buf.paddr = 0;
	buf.size = size;
	if (private_copy_to_user((void __user *)arg, &buf, sizeof(buf))) {
		ISP_ERROR("[%s][%d] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static int tx_isp_wdr_set_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_sensor_attribute *attr = NULL;
	struct isp_buf_info buf;
	unsigned int size = 0;
	unsigned int lines = 0;

	if(!core)
		return -ENODEV;
	if (private_copy_from_user(&buf, (void __user *)arg, sizeof(buf))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	ISP_INFO("%s:%d::tsize is %d, buf info size is %d, paddr is 0x%x\n",
			__func__, __LINE__, size, buf.size, buf.paddr);

	attr = core->vin.attr;
	if(attr == NULL)
		return -EPERM;
	if(attr->data_type == TX_SENSOR_DATA_TYPE_WDR_FS){
		lines = core->vin.vi_max_height;
		size = (lines * core->vin.vi_max_width) << 1;
	}else if(attr->data_type == TX_SENSOR_DATA_TYPE_WDR_DOL){
		if(core->vin.vi_max_width == 0)
			return -EPERM;
		size = attr->wdr_cache;
		lines = size / (core->vin.vi_max_width << 1);
	}else{
		ISP_ERROR("Not the wdr mode, do not need to alloc buf!!!\n");
		return -EPERM;
	}
	ISP_INFO("%s:%d::tsize is %d, buf info size is %d, paddr is 0x%x\n",
			__func__, __LINE__, size, buf.size, buf.paddr);
	if(buf.size < size){
		ISP_INFO("%s,%d: buf size too small\n", __func__, __LINE__);
		core->wdr_en = 0;
		tisp_s_wdr_en(0);
		return -EFAULT;
	}

	system_reg_write(ISP_WDR_BUF_ADDR, buf.paddr);
	system_reg_write(ISP_WDR_BUF_STRIDE, core->vin.vi_max_width << 1);
	system_reg_write(ISP_WDR_BUF_LINES, lines);
	return 0;
}

static int tx_isp_wdr_get_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_sensor_attribute *attr = NULL;
	struct isp_buf_info buf;

	if(!core)
		return -ENODEV;
	buf.paddr = 0;
	buf.size = 0;

	attr = core->vin.attr;
	if(attr == NULL)
		return -EPERM;
	if(attr->data_type == TX_SENSOR_DATA_TYPE_WDR_FS)
		buf.size = (core->vin.vi_max_width * core->vin.vi_max_height) << 1;
	else if(attr->data_type == TX_SENSOR_DATA_TYPE_WDR_DOL)
		buf.size = attr->wdr_cache;
	else
		ISP_WARNING("Not the wdr mode, do not need to alloc buf!!!\n");
	ISP_INFO("%s:%d::tsize is %d\n", __func__, __LINE__, buf.size);

	if (private_copy_to_user((void __user *)arg, &buf, sizeof(buf))) {
		ISP_ERROR("[%s][%d] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static int tx_isp_set_gpio_init(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_subdev *sd = NULL;
	struct isp_set_gpio_attr attr;

	if (private_copy_from_user(&attr, (void __user *)arg, sizeof(attr))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if(module->submods[0])
		sd = module_to_subdev(module->submods[0]);
	return tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_GPIO_INIT, &attr);
}

static int tx_isp_set_gpio_sta(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_subdev *sd = NULL;
	struct isp_set_gpio_attr attr;

	if (private_copy_from_user(&attr, (void __user *)arg, sizeof(attr))) {
		ISP_ERROR("[%s][%d] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if(module->submods[0])
		sd = module_to_subdev(module->submods[0]);
	return tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_SET_GPIO_STATE, &attr);
}

/* The first call after insmod sets the state only: the core starts in it. */
static void tx_isp_wdr_switch(struct tx_isp_subdev *sd, struct tx_isp_sensor_attribute *attr, int enable)
{
	if(wdr_switch){
		tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_SENSOR_WDR_STOP, &enable);
		tisp_s_wdr_en(enable);
		tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_SENSOR_WDR, &enable);
		if(attr){
			attr->integration_time = 0;
			attr->integration_time_short = 0;
			attr->again = 0;
			attr->again_short = 0;
			attr->dgain = 0;
		}
	}
	wdr_switch = 1;
}

static int tx_isp_wdr_enable(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);

	if(!core)
		return -ENODEV;
	if(core->wdr_en == 1)
		return 0;
	core->wdr_en = 1;
	tx_isp_wdr_switch(module_to_subdev(module->submods[0]), core->vin.attr, 1);
	return 0;
}

static int tx_isp_wdr_disable(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);

	if(!core)
		return -ENODEV;
	if(core->wdr_en == 0)
		return 0;
	core->wdr_en = 0;
	tx_isp_wdr_switch(module_to_subdev(module->submods[0]), core->vin.attr, 0);
	return 0;
}

/* wait for the statistics of the next frame */
static int tx_isp_get_ae_algo_handle(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tisp_ae_ctrls attr;
	int ret = 0;

	if(!core || !core->vin.attr || !ae_info_mine)
		return -EPERM;
	private_wait_for_completion_interruptible(&ae_algo_comp);

	private_mutex_lock(&tx_isp_sensor_lock);
	private_mutex_lock(&algo_mlock);
	if(!ae_info_mine || !core->vin.attr){	/* closed meanwhile */
		ret = -EPERM;
		goto exit;
	}
	memset(ae_info_mine->zone, 0, sizeof(*ae_info_mine) - offsetof(struct tisp_ae_algo_info, zone));
	tisp_g_ae_zone(ae_info_mine->zone);
	tisp_g_ae_hist(ae_statis_mine);
	memcpy(ae_info_mine->hist, ae_statis_mine->hist, sizeof(ae_info_mine->hist));
	ae_info_mine->hist_nodes[0] = ae_statis_mine->hist_nodes[0];
	ae_info_mine->hist_nodes[1] = ae_statis_mine->hist_nodes[1];
	ae_info_mine->hist_nodes[2] = ae_statis_mine->hist_nodes[2];
	ae_info_mine->hist_nodes[3] = ae_statis_mine->hist_nodes[3];
	ae_info_mine->hist_5bin[0] = ae_statis_mine->hist_5bin[0];
	ae_info_mine->hist_5bin[1] = ae_statis_mine->hist_5bin[1];
	ae_info_mine->hist_5bin[2] = ae_statis_mine->hist_5bin[2];
	ae_info_mine->hist_5bin[3] = ae_statis_mine->hist_5bin[3];
	ae_info_mine->hist_5bin[4] = ae_statis_mine->hist_5bin[4];
	ae_info_mine->zone_hor = ae_statis_mine->zone_hor;
	ae_info_mine->zone_ver = ae_statis_mine->zone_ver;

	tisp_get_ae_attr(&attr);
	ae_info_mine->integration_time = attr.integration_time;
	ae_info_mine->again = attr.again;
	ae_info_mine->dgain = attr.dgain;
	ae_info_mine->isp_dgain = attr.isp_dgain;
	ae_info_mine->integration_time_short = attr.integration_time_short;
	ae_info_mine->again_short = attr.again_short;
	ae_info_mine->dgain_short = attr.dgain_short;
	ae_info_mine->isp_dgain_short = attr.isp_dgain_short;
	ae_info_mine->wdr_en = core->wdr_en;
	ae_info_mine->total_width = core->vin.attr->total_width;
	ae_info_mine->total_height = core->vin.attr->total_height;
	ae_info_mine->fps = core->vin.fps;
	ae_info_mine->width = core->vin.vi_max_width;
	ae_info_mine->height = core->vin.vi_max_height;

	if (private_copy_to_user((void __user *)arg, ae_info_mine, sizeof(*ae_info_mine))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		ret = -EFAULT;
	}
exit:
	private_mutex_unlock(&algo_mlock);
	private_mutex_unlock(&tx_isp_sensor_lock);
	return ret;
}

static int tx_isp_set_ae_algo_handle(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tisp_ae_algo_result result;

	if (private_copy_from_user(&result, (void __user *)arg, sizeof(result))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if(result.change == 1){
		/* it asks the sensor's functions */
		if(!core || !core->vin.attr ||
		   tisp_ae_algo_handle((struct tisp_ae_algo_attr *)&result))
			return -EPERM;
	}
	return 0;
}

static int tx_isp_set_ae_algo_open(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_sensor_attribute *attr = NULL;
	struct tisp_ae_algo_func *func = NULL;
	int ret = 0;

	if(!core || !core->vin.attr)
		return -EPERM;
	func = (struct tisp_ae_algo_func *)private_kmalloc(sizeof(*func), GFP_KERNEL);
	if(!func)
		return -ENOMEM;
	if (private_copy_from_user(func, (void __user *)arg, sizeof(*func))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		ret = -EFAULT;
		goto exit;
	}
	if(func->version != TISP_AE_ALGO_VERSION){
		ISP_ERROR("[ %s:%d ] Ae Algo Function register version error\n", __func__, __LINE__);
		ret = -EPERM;
		goto exit;
	}

	/* all of it is ready before the interrupt thread may complete */
	private_mutex_lock(&algo_mlock);
	if(!ae_info_mine)
		ae_info_mine = (struct tisp_ae_algo_info *)private_kmalloc(sizeof(*ae_info_mine), GFP_KERNEL);
	if(!ae_statis_mine)
		ae_statis_mine = (struct tisp_ae_statis *)private_kmalloc(sizeof(*ae_statis_mine), GFP_KERNEL);
	if(!ae_info_mine || !ae_statis_mine){
		private_kfree(ae_info_mine);
		private_kfree(ae_statis_mine);
		ae_info_mine = NULL;
		ae_statis_mine = NULL;
		private_mutex_unlock(&algo_mlock);
		ret = -ENOMEM;
		goto exit;
	}
	memset(ae_info_mine, 0, sizeof(*ae_info_mine));
	INIT_COMPLETION(ae_algo_comp);
	private_mutex_unlock(&algo_mlock);

	tisp_ae_algo_init(1, (struct tisp_ae_algo_init *)func);

	attr = core->vin.attr;
	func->fps = core->vin.fps;
	func->integration_time = attr->integration_time;
	func->again = private_math_exp2(attr->again, 16, 10);
	func->dgain = TISP_EXPOSURE_ONE;
	func->integration_time_short = attr->integration_time_short;
	func->again_short = private_math_exp2(attr->again_short, 16, 10);
	func->dgain_short = TISP_EXPOSURE_ONE;
	if(core->wdr_en == 0){
		func->isp_dgain = system_reg_read(ISP_AE_DGAIN) & 0xffff;
	}else{
		func->isp_dgain = system_reg_read(ISP_AE_DGAIN_WDR) & 0xffff;
		func->isp_dgain_short = system_reg_read(ISP_AE_DGAIN_WDR_SHORT) & 0xffff;
	}

	if (private_copy_to_user((void __user *)arg, func, sizeof(*func))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		ret = -EFAULT;
	}
exit:
	private_kfree(func);
	return ret;
}

static int tx_isp_set_ae_algo_close(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_algo_deinit deinit;

	if (private_copy_from_user(&deinit, (void __user *)arg, sizeof(deinit))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	tisp_ae_algo_deinit();
	tisp_ae_algo_init(0, NULL);

	private_mutex_lock(&algo_mlock);
	private_kfree(ae_info_mine);
	private_kfree(ae_statis_mine);
	ae_info_mine = NULL;
	ae_statis_mine = NULL;
	private_mutex_unlock(&algo_mlock);
	return 0;
}

static int tx_isp_get_awb_algo_handle(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_wb_attr attr;
	int ret = 0;

	if(!awb_info_mine)
		return -EPERM;
	private_wait_for_completion_interruptible(&awb_algo_comp);

	private_mutex_lock(&algo_mlock);
	if(!awb_info_mine){	/* closed meanwhile */
		ret = -EPERM;
		goto exit;
	}
	memset(&awb_info_mine->rgain, 0, sizeof(*awb_info_mine) - offsetof(struct tisp_awb_algo_info, rgain));
	tisp_g_wb_zone(awb_info_mine->zone);
	tisp_g_wb_attr(&attr);
	awb_info_mine->stat[0] = attr.stat[0];
	awb_info_mine->stat[1] = attr.stat[1];
	awb_info_mine->stat[2] = attr.stat[2];
	awb_info_mine->stat[3] = attr.stat[3];
	awb_info_mine->rgain = attr.rgain;
	awb_info_mine->bgain = attr.bgain;

	if (private_copy_to_user((void __user *)arg, awb_info_mine, sizeof(*awb_info_mine))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		ret = -EFAULT;
	}
exit:
	private_mutex_unlock(&algo_mlock);
	return ret;
}

static int tx_isp_set_awb_algo_handle(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_awb_algo_result result;

	if (private_copy_from_user(&result, (void __user *)arg, sizeof(result))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if(result.change == 1)
		tisp_awb_algo_handle((struct tisp_awb_algo_attr *)&result);
	return 0;
}

static int tx_isp_set_awb_algo_open(struct tx_isp_module *module, unsigned long arg)
{
	private_mutex_lock(&algo_mlock);
	if(!awb_info_mine)
		awb_info_mine = (struct tisp_awb_algo_info *)private_kmalloc(sizeof(*awb_info_mine), GFP_KERNEL);
	if(!awb_info_mine){
		private_mutex_unlock(&algo_mlock);
		return -ENOMEM;
	}
	memset(awb_info_mine, 0, sizeof(*awb_info_mine));
	INIT_COMPLETION(awb_algo_comp);
	private_mutex_unlock(&algo_mlock);

	tisp_awb_algo_init(1);
	return 0;
}

static int tx_isp_set_awb_algo_close(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_algo_deinit deinit;

	if (private_copy_from_user(&deinit, (void __user *)arg, sizeof(deinit))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	tisp_awb_algo_deinit();
	tisp_awb_algo_init(0);

	private_mutex_lock(&algo_mlock);
	private_kfree(awb_info_mine);
	awb_info_mine = NULL;
	private_mutex_unlock(&algo_mlock);
	return 0;
}

/* the file with the tuning parameters, which the core loads */
static int tx_isp_set_default_bin_path(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	char path[sizeof(core->bin_path)];

	if(!core)
		return -ENODEV;
	if (private_copy_from_user(path, (void __user *)arg, sizeof(path))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	path[sizeof(path) - 1] = '\0';
	memcpy(core->bin_path, path, sizeof(path));
	return 0;
}

static int tx_isp_get_default_bin_path(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	char path[sizeof(core->bin_path)];

	if(!core)
		return -ENODEV;
	memset(path, 0, sizeof(path));
	snprintf(path, sizeof(path), "%s", core->bin_path);
	if (private_copy_to_user((void __user *)arg, path, sizeof(path))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static int tx_isp_set_frame_drop(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_frame_drop drop[TISP_FRAME_DROP_CHANNELS];
	int ret = 0;
	int index = 0;

	if (private_copy_from_user(drop, (void __user *)arg, sizeof(drop))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	/* only the last channel's result counts */
	for(index = 0; index < TISP_FRAME_DROP_CHANNELS; index++)
		ret = tisp_set_frame_drop(index, &drop[index]);
	return ret;
}

static int tx_isp_get_frame_drop(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_frame_drop drop[TISP_FRAME_DROP_CHANNELS];
	int ret = 0;
	int index = 0;

	memset(drop, 0, sizeof(drop));
	for(index = 0; index < TISP_FRAME_DROP_CHANNELS; index++)
		ret = tisp_get_frame_drop(index, &drop[index]);
	if (private_copy_to_user((void __user *)arg, drop, sizeof(drop))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return ret;
}

/* the commands that use the active sensor; two more lock it after their wait */
static bool tx_isp_ioctl_needs_sensor(unsigned int cmd)
{
	switch(cmd){
		case VIDIOC_S_INPUT:
		case VIDIOC_RELEASE_SENSOR:
		case VIDIOC_STREAMON:
		case VIDIOC_STREAMOFF:
		case VIDIOC_DBG_S_REGISTER:
		case VIDIOC_DBG_G_REGISTER:
		case VIDIOC_SET_WDR_BUF_INFO:
		case VIDIOC_GET_WDR_BUF_INFO:
		case VIDIOC_ISP_WDR_ENABLE:
		case VIDIOC_ISP_WDR_DISABLE:
		case TISP_VIDIOC_SET_AE_ALGO_HANDLE:
		case TISP_VIDIOC_SET_AE_ALGO_OPEN:
			return true;
	}
	return false;
}

static long tx_isp_unlocked_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct miscdevice *dev = filp->private_data;
	struct tx_isp_module *module = miscdev_to_module(dev);
	bool lock = tx_isp_ioctl_needs_sensor(cmd);
	int ret = 0;

	if(lock)
		private_mutex_lock(&tx_isp_sensor_lock);
	switch(cmd){
		case VIDIOC_ENUMINPUT:
			ret = tx_isp_sensor_enum_input(module, arg);
			break;
		case VIDIOC_G_INPUT:
			ret = tx_isp_sensor_get_input(module, arg);
			break;
		case VIDIOC_S_INPUT:
			ret = tx_isp_sensor_set_input(module, arg);
			break;
		case VIDIOC_REGISTER_SENSOR:
			ret = tx_isp_sensor_register_sensor(module, arg);
			break;
		case VIDIOC_RELEASE_SENSOR:
			ret = tx_isp_sensor_release_sensor(module, arg);
			break;
		case VIDIOC_STREAMON:
			ret = tx_isp_video_s_stream(module, 1);
			break;
		case VIDIOC_STREAMOFF:
			ret = tx_isp_video_s_stream(module, 0);
			break;
		case VIDIOC_CREATE_SUBDEV_LINKS:
			ret = tx_isp_video_link_setup(module, arg);
			break;
		case VIDIOC_DESTROY_SUBDEV_LINKS:
			ret = tx_isp_video_link_destroy(module, arg);
			break;
		case VIDIOC_LINKS_STREAMON:
			ret = tx_isp_video_link_stream(module, 1);
			break;
		case VIDIOC_LINKS_STREAMOFF:
			ret = tx_isp_video_link_stream(module, 0);
			break;
		case VIDIOC_DBG_S_REGISTER:
			ret = tx_isp_sensor_s_register(module, arg);
			break;
		case VIDIOC_DBG_G_REGISTER:
			ret = tx_isp_sensor_g_register(module, arg);
			break;
		case VIDIOC_SET_BUF_INFO:
			ret = tx_isp_set_buf(module, arg);
			break;
		case VIDIOC_GET_BUF_INFO:
			ret = tx_isp_get_buf(module, arg);
			break;
		case VIDIOC_SET_WDR_BUF_INFO:
			ret = tx_isp_wdr_set_buf(module, arg);
			break;
		case VIDIOC_GET_WDR_BUF_INFO:
			ret = tx_isp_wdr_get_buf(module, arg);
			break;
		case VIDIOC_SET_GPIO_INIT:
			ret = tx_isp_set_gpio_init(module, arg);
			break;
		case VIDIOC_SET_GPIO_STA:
			ret = tx_isp_set_gpio_sta(module, arg);
			break;
		case VIDIOC_ISP_WDR_ENABLE:
			ret = tx_isp_wdr_enable(module, arg);
			break;
		case VIDIOC_ISP_WDR_DISABLE:
			ret = tx_isp_wdr_disable(module, arg);
			break;
		case TISP_VIDIOC_GET_AE_ALGO_HANDLE:
			ret = tx_isp_get_ae_algo_handle(module, arg);
			break;
		case TISP_VIDIOC_SET_AE_ALGO_HANDLE:
			ret = tx_isp_set_ae_algo_handle(module, arg);
			break;
		case TISP_VIDIOC_SET_AE_ALGO_OPEN:
			ret = tx_isp_set_ae_algo_open(module, arg);
			break;
		case TISP_VIDIOC_SET_AE_ALGO_CLOSE:
			ret = tx_isp_set_ae_algo_close(module, arg);
			break;
		case TISP_VIDIOC_GET_AWB_ALGO_HANDLE:
			ret = tx_isp_get_awb_algo_handle(module, arg);
			break;
		case TISP_VIDIOC_SET_AWB_ALGO_HANDLE:
			ret = tx_isp_set_awb_algo_handle(module, arg);
			break;
		case TISP_VIDIOC_SET_AWB_ALGO_OPEN:
			ret = tx_isp_set_awb_algo_open(module, arg);
			break;
		case TISP_VIDIOC_SET_AWB_ALGO_CLOSE:
			ret = tx_isp_set_awb_algo_close(module, arg);
			break;
		case VIDIOC_SET_DEFAULT_BIN_PATH:
			ret = tx_isp_set_default_bin_path(module, arg);
			break;
		case VIDIOC_GET_DEFAULT_BIN_PATH:
			ret = tx_isp_get_default_bin_path(module, arg);
			break;
		case TISP_VIDIOC_SET_FRAME_DROP:
			ret = tx_isp_set_frame_drop(module, arg);
			break;
		case TISP_VIDIOC_GET_FRAME_DROP:
			ret = tx_isp_get_frame_drop(module, arg);
			break;
		default:
			break;
	}
	if(lock)
		private_mutex_unlock(&tx_isp_sensor_lock);
	return ret;
}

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

	/*printk("## %s %d ##\n",__func__,__LINE__);	*/
	ispdev->active_link = -1;
	for(index = 0; index < TX_ISP_ENTITY_ENUM_MAX_DEPTH; index++){
		submod = module->submods[index];
		if(submod){
			subdev = module_to_subdev(submod);
			ret = tx_isp_subdev_call(subdev, internal, activate_module);
			if(ret && ret != -ENOIOCTLCMD)
				break;
	/*printk("## %s %d name = %s ret = %d ops = %p ##\n",__func__,__LINE__, submod->name, ret, subdev->ops);	*/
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

	if(!ret && ispdev->active_link >= 0)
		tx_isp_video_link_destroy(module, 0);

exit:
	private_mutex_unlock(&ispdev->mlock);
	return ret;
}

int tx_isp_send_event_to_remote(struct tx_isp_subdev_pad *pad, unsigned int cmd, void *data)
{
	int ret = 0;
	if(pad && pad->link.sink && pad->link.sink->event)
		ret = pad->link.sink->event(pad->link.sink, cmd, data);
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
extern struct platform_driver tx_isp_vic_driver;
extern struct platform_driver tx_isp_core_driver;
extern struct platform_driver tx_isp_fs_driver;

static struct platform_driver * const isp_drivers[] = {
	&tx_isp_vin_driver,
	&tx_isp_csi_driver,
	&tx_isp_vic_driver,
	&tx_isp_core_driver,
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
	/*printk("%s %d\n", __func__, __LINE__);*/
	if(desc->entity_num > TX_ISP_PLATFORM_MAX_NUM)
	{
		ISP_ERROR("The number of platform device is too much!\n");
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
					ISP_ERROR("Failed to register isp device(%d)\n", dev_index);
					pform[dev_index].dev = NULL;
					goto error;
				}
				if(drv->probe){
					/*
					 * The original goes on, and calls remove() for
					 * a driver that has cleaned up already.
					 */
					ret = drv->probe(dev);
					if(ret){
						ISP_ERROR("Failed to probe isp device(%d)\n", dev_index);
						goto error;
					}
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
		ISP_ERROR("%s the parameters are invalid!\n", __func__);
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
		ISP_ERROR("%s[%d] Failed to allocate core's clks\n",__func__,__LINE__);
		ret = -ENOMEM;
		goto exit;
	}
	memset(clks, 0, sizeof(*clks) * num);
	for (i = 0; i < num; i++) {
		clks[i] = private_clk_get(sd->module.dev, info[i].name);
		if (IS_ERR(clks[i])) {
			ISP_ERROR("Failed to get %s clock %ld\n", info[i].name, PTR_ERR(clks[i]));
			ret = PTR_ERR(clks[i]);
			goto failed_to_get_clk;
		}
		if(info[i].rate != DUMMY_CLOCK_RATE) {
			ret = private_clk_set_rate(clks[i], info[i].rate);
			if(ret){
				ISP_ERROR("Failed to set %s clock rate(%ld)\n", info[i].name, info[i].rate);
				goto failed_to_get_clk;
			}
		}
	}
	sd->clks = clks;
	return 0;
failed_to_get_clk:
	while(--i >= 0){
		private_clk_put(clks[i]);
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
	for (i = 0; i < sd->clk_num; i++)
		private_clk_put(clks[i]);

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
		ISP_ERROR("Failed to init %s's clks!\n", sd->module.name);
		return ret;
	}
	/* init pads */
	for(index = 0; index < desc->pads_num; index++){
		if(desc->pads[index].type == TX_ISP_PADTYPE_OUTPUT)
			sd->num_outpads++;
		else
			sd->num_inpads++;
	}

	/*printk("## %s %d pads = %d inpads = %d, outpads = %d ##\n",__func__,__LINE__, desc->pads_num, sd->num_inpads, sd->num_outpads);*/
	if(sd->num_outpads){
		outpads = (struct tx_isp_subdev_pad *)private_kmalloc(sizeof(*outpads) * sd->num_outpads, GFP_KERNEL);
		if(!outpads){
			ISP_ERROR("Failed to malloc %s's outpads\n",sd->module.name);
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
			ISP_ERROR("Failed to malloc %s's inpads\n",sd->module.name);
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

int tx_isp_subdev_init(struct platform_device *pdev, struct tx_isp_subdev *sd, struct tx_isp_subdev_ops *ops)
{
	int ret = 0;
	struct resource *res = NULL;
	int index = 0;
	struct tx_isp_device_descriptor *desc = NULL;
	if(!pdev || !sd){
		ISP_ERROR("%s the parameters are invalid!\n", __func__);
		return -EINVAL;
	}
	/* subdev ops */
	sd->ops = ops;

	/*printk("## %s %d ##\n",__func__,__LINE__);*/
	ret = tx_isp_module_init(pdev, &sd->module);
	if(ret){
		ISP_ERROR("Failed to init isp module(%s)\n", pdev->name);
		ret = -ENOMEM;
		goto exit;
	}

	desc = pdev->dev.platform_data;
	if(desc == NULL)
		goto done;

	/* init interrupt */
	ret = tx_isp_request_irq(pdev, &sd->irqdev);
	if(ret){
		ISP_ERROR("Failed to request irq!\n");
		goto failed_irq;
	}

	/**/
	for(index = 0; index < pdev->num_resources; index++){
		res = private_platform_get_resource(pdev, IORESOURCE_MEM, index);
		if(res && !strcmp(res->name, TX_ISP_DEV_NAME))
			break;
		else
			res = NULL;
	}
	if(res){
		res = private_request_mem_region(res->start,
				res->end - res->start + 1, dev_name(&pdev->dev));
		if (!res) {
			ISP_ERROR("%s[%d] Not enough memory for resources\n", __func__,__LINE__);
			ret = -EBUSY;
			goto failed_req;
		}

		sd->base = private_ioremap(res->start, res->end - res->start + 1);
		if (!sd->base) {
			ISP_ERROR("%s[%d] Unable to ioremap registers\n", __func__,__LINE__);
			ret = -ENXIO;
			goto err_ioremap;
		}
	}
	sd->res = res;

	/* init subdev */
	if(desc->type == TX_ISP_TYPE_SUBDEV){
		ret = tx_isp_subdev_device_init(sd, (void*)desc);
	}else if(desc->type == TX_ISP_TYPE_WIDGET){
		ret = tx_isp_subdev_widget_init(sd, (void*)desc);
	}else{
		ISP_INFO("It's header!\n");
	}
	if(ret){
		ISP_ERROR("[%d] Failed to init subdev!\n", __LINE__);
		goto failed_init;
	}
done:
	return 0;
failed_init:
	if(sd->base)
		private_iounmap(sd->base);
err_ioremap:
	if(res)
		private_release_mem_region(res->start, res->end - res->start + 1);
failed_req:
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
	/* only if it is there: the original took it out twice, or unregistered */
	if(module->ops && module->miscdev.fops)
		private_misc_deregister(&module->miscdev);

	isp_subdev_release_clks(sd);
	if(sd->outpads)
		private_kfree(sd->outpads);
	if(sd->inpads)
		private_kfree(sd->inpads);
	if(sd->base){
		private_iounmap(sd->base);
	}
	if(sd->res){
		private_release_mem_region(sd->res->start, sd->res->end - sd->res->start + 1);
		sd->res = NULL;
	}
	if(sd->irqdev.irq){
		tx_isp_free_irq(&sd->irqdev);
	}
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

	/*printk("%s %d\n", __func__, __LINE__);*/
	/* First, find subdevs */
	for(index = 0; index < ispdev->pdev_num; index++){
		module = private_platform_get_drvdata(pdevs[index].dev);
		/*printk("%s %d module = %p\n", __func__, __LINE__,module);*/
		if(IS_ERR_OR_NULL(module)){
			ISP_WARNING("Can't find the module(%d) driver!\n", index);
			continue;
		}
		if(module->desc.type == TX_ISP_TYPE_SUBDEV){
			header->submods[TX_ISP_GET_ID(module->desc.unitid)] = module;
		}
	}
	/*printk("%s %d\n", __func__, __LINE__);*/
	/* Second, find widgets */
	for(index = 0; index < ispdev->pdev_num; index++){
		module = private_platform_get_drvdata(pdevs[index].dev);
		if(IS_ERR_OR_NULL(module))
			continue;
		if(module->desc.type == TX_ISP_TYPE_WIDGET){
			/*printk("%s %d  subdev %d, widget %d\n", __func__, __LINE__, TX_ISP_GET_ID(module->desc.parentid), TX_ISP_GET_ID(module->desc.unitid));*/
			submodule = header->submods[TX_ISP_GET_ID(module->desc.parentid)];
			if(submodule == NULL){
				ISP_ERROR("the module(%d.%d) doesn't have parent!\n",module->desc.parentid, module->desc.unitid);
				ret = -EINVAL;
				break;
			}
			submodule->submods[TX_ISP_GET_ID(module->desc.unitid)] = module;
		}
	}

	/*printk("%s %d\n", __func__, __LINE__);*/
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
				ISP_ERROR("Failed to register tx-isp miscdev(%d.%d)!\n", module->desc.parentid, module->desc.unitid);
				module->miscdev.fops = NULL;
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
	.owner = THIS_MODULE,	/* no rmmod while it is open */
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

	/*ISP_INFO("@@@@@@@@@@@@@@@@@@@@ tx-isp-probe @@@@@@@@@@@@@@@@@@@@@@@@@@\n");*/
	ispdev = (struct tx_isp_device*)private_kmalloc(sizeof(*ispdev), GFP_KERNEL);
	if (!ispdev) {
		ISP_ERROR("Failed to allocate camera device\n");
		ret = -ENOMEM;
		goto exit;
	}

	memset(ispdev, 0, sizeof(*ispdev));

	/* see struct tx_isp_core_device above */
	BUILD_BUG_ON(offsetof(struct tx_isp_core_device, vin) != 236);
	BUILD_BUG_ON(offsetof(struct tx_isp_core_device, vin.attr) != 288);
	/* libimp's structures and the ones of the AE and AWB code */
	BUILD_BUG_ON(sizeof(struct tisp_ae_algo_func) != sizeof(struct tisp_ae_algo_init));
	BUILD_BUG_ON(sizeof(struct tisp_ae_algo_result) < sizeof(struct tisp_ae_algo_attr));
	BUILD_BUG_ON(sizeof(struct tisp_awb_algo_result) < sizeof(struct tisp_awb_algo_attr));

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
		ISP_ERROR("Failed to init isp module(%d.%d)\n", desc->parentid, desc->unitid);
		ret = -ENOMEM;
		goto failed_to_ispmodule;
	}

	tx_isp_set_module_nodeops(&ispdev->module, &tx_isp_fops);
	/*tx_isp_set_module_debugops(&ispdev->module, &tx_isp_debug_fops);*/
	module = &ispdev->module;

	module->miscdev.minor = MISC_DYNAMIC_MINOR;
	module->miscdev.name = "tx-isp";
	module->miscdev.fops = &tx_isp_fops;
	ret = private_misc_register(&module->miscdev);
	if (ret < 0) {
		ret = -ENOENT;
		ISP_ERROR("Failed to register tx-isp miscdev!\n");
		goto failed_misc_register;
	}

	ispdev->proc = private_jz_proc_mkdir("isp");
	if (!ispdev->proc) {
		ret = -ENOENT;
		ISP_ERROR("Failed to create debug directory of tx-isp!\n");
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
	/*isp_debug_init();*/
	ispdev->version = TX_ISP_DRIVER_VERSION;
	ISP_WARNING("@@@@ tx-isp-probe ok(version %s), compiler date=%s @@@@@\n", ispdev->version, __DATE__);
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

	/*printk("%s %d\n", __func__, __LINE__);*/

	private_misc_deregister(&module->miscdev);
	private_proc_remove(ispdev->proc);
	tx_isp_unregister_platforms(ispdev->pdevs);
	globe_ispdev = NULL;
	private_platform_set_drvdata(pdev, NULL);
	/*isp_debug_deinit();*/

	private_kfree(ispdev);

	return 0;
}

#ifdef CONFIG_PM
static int tx_isp_suspend(struct device *dev)
{
//	tx_isp_device_t* ispdev = dev_get_drvdata(dev);

//	isp_dev_call(ispdev->isp, suspend, NULL);

	return 0;
}

static int tx_isp_resume(struct device *dev)
{
//	tx_isp_device_t* ispdev = dev_get_drvdata(dev);

//	isp_dev_call(ispdev->isp, resume, NULL);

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
	ret = private_driver_get_interface();
	if(ret){
		ISP_WARNING("Failed to insmod isp driver!\n");
		return ret;
	}
	ret = private_platform_device_register(&tx_isp_platform_device);
	if(ret){
		ISP_WARNING("Failed to insmod isp driver!!!\n");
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
