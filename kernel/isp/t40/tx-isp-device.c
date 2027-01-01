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
#include "tiziano-core.h"
#include "tiziano-math.h"
#include "tiziano-api.h"
#include "tiziano-modules.h"

#define TX_ISP_DRIVER_VERSION "H20220606a"

#define ISP_VIN_NUM		3
#define TISP_ALGO_NUM		2		/* sensors with a custom AE and AWB */
#define TISP_ALGO_VERSION	0x336ac

/* registers of the ISP core */
#define ISP_DUAL_SELECT		0x1018
#define ISP_BUF_LINE(n)		(0x101c + (n) * 4)	/* how far the reader is behind, 256 bytes */
#define ISP_BUF_ENABLE		0x102c
#define ISP_BUF_ADDR(n)		(0x1030 + (n) * 4)
#define ISP_BUF_SIZE(n)		(0x1040 + (n) * 4)
#define ISP_DUAL_CTRL		0x1060
#define ISP_AE_DGAIN_WDR(n)	(0x2024 + (n) * 0x80)
#define ISP_AE_DGAIN_WDR_SHORT(n) (0x2030 + (n) * 0x80)
#define ISP_AE_DGAIN(n)		(0x8000 + (n) * 0x80)
#define ISP_MDNS_ADDR(n, plane)	(0xf040 + (n) * 0x800 + (plane) * 8)
#define ISP_MDNS_STRIDE(n, plane) (0xf044 + (n) * 0x800 + (plane) * 8)
#define ISP_MDNS_SIZE(n, plane)	(0xf070 + (n) * 0x800 + (plane) * 4)
#define ISP_TOP_CTRL		0x40060		/* from the subdevice's base */

/* The structures below are the ones of the library's custom AE and AWB. */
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

struct tisp_awb_algo_func {
	unsigned int version;
	unsigned int vinum;
	unsigned int reserved[5];
};

struct tisp_awb_algo_info {
	unsigned int version;
	unsigned int vinum;
	struct tisp_wb_gain gain;		/* in use */
	struct tisp_wb_gain global;
	struct tisp_wb_gain weighted;
	unsigned char zone[TISP_ZONE_NUM * 12];
};

struct tisp_awb_algo_result {
	unsigned int version;
	unsigned int vinum;
	unsigned int change;
	unsigned int rgain;
	unsigned int bgain;
	unsigned int reserved;
};

struct tisp_algo_deinit {
	unsigned int version;
	unsigned int vinum;
};

struct tx_isp_frame_drop {
	int vinum;
	struct tisp_frame_drop channel[TISP_CHANNEL_NUM];
};

/* the custom AE and AWB, in the AE's and the AWB's code */

int tx_isp_init(void);
void tx_isp_exit(void);
int tx_isp_module_init(struct platform_device *pdev, struct tx_isp_module *module);
void tx_isp_module_deinit(struct tx_isp_module *module);
int tx_isp_create_graph_and_nodes(struct tx_isp_device* ispdev);

extern struct platform_device tx_isp_platform_device;

/*
 * The custom AE and AWB, by sensor: their interrupt threads complete these when
 * the statistics of a frame are ready.
 */
struct completion ae_algo_comp[TISP_ALGO_NUM] = {
	COMPLETION_INITIALIZER(ae_algo_comp[0]),
	COMPLETION_INITIALIZER(ae_algo_comp[1]),
};
struct completion awb_algo_comp[TISP_ALGO_NUM] = {
	COMPLETION_INITIALIZER(awb_algo_comp[0]),
	COMPLETION_INITIALIZER(awb_algo_comp[1]),
};
/* what the application gets of them; there while the custom AE or AWB is open */
struct tisp_ae_algo_info *ae_info_mine[TISP_ALGO_NUM];
struct tisp_awb_algo_info *awb_info_mine[TISP_ALGO_NUM];
static DEFINE_MUTEX(algo_mlock);	/* the pointers above, between the ioctls; before tisp_hold() */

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

/* the channels of the first, the second and the third sensor */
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

static const struct tx_isp_link_configs configs[] = {
	{link1, ARRAY_SIZE(link1)},
	{link2, ARRAY_SIZE(link2)},
	{link3, ARRAY_SIZE(link3)},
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
	link = init.vinum;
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
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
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
		.cpu = "T40",
		.version = "20220601a",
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
	if (!core || info.vinum >= 2)
		return 0;

	num = mdns_planes(core, info.vinum, plane);
	for (i = 0; i < num; i++) {
		if (i < 2)
			system_reg_write(ISP_MDNS_SIZE(info.vinum, i), plane[i].size >> 8);
		system_reg_write(ISP_MDNS_ADDR(info.vinum, i), info.paddr + offset);
		system_reg_write(ISP_MDNS_STRIDE(info.vinum, i), plane[i].stride);
		offset += plane[i].size;
		if (i == 4)
			ISP_INFO("[ %s:%d ] size is %d,%d,0x%p\n", __func__, __LINE__, offset, info.size, (void *)info.paddr);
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
	if (core && info.vinum < 2) {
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

/* bytes for the sensor's picture */
static unsigned int raw_size(struct tx_isp_video_in *vin)
{
	unsigned int pixels = vin->vi_max_width * vin->vi_max_height;

	return (pixels * raw_bits(vin) >> 3) + (pixels >> 5);
}

/* the buffer for one of the sensor's two WDR frames, or -1 */
static int wdr_buf_size(struct tx_isp_core_device *core, unsigned int vinum, unsigned int *size)
{
	struct tx_isp_video_in *vin = &core->vin[vinum];
	unsigned int pixels;

	if (!vin->attr)
		return -1;
	switch (vin->attr->data_type) {
	case TX_SENSOR_DATA_TYPE_WDR_FS:
		break;
	case TX_SENSOR_DATA_TYPE_WDR_DOL:
		if (core->dual.mode == 4 || (core->dual.mode == 3 && vinum == 0))
			break;
		/* no more than the lines between the two exposures */
		pixels = vin->attr->wdr_cache >> 1;
		*size = (pixels * raw_bits(vin) >> 3) + (pixels >> 5);
		return 0;
	default:
		return -1;
	}
	*size = raw_size(vin);
	return 0;
}

static int tx_isp_wdr_set_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct isp_buf_info info;
	unsigned int size;
	int ret;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core || info.vinum >= 2)
		return 0;
	tisp_life_lock();		/* for the sensor's attributes */
	ret = wdr_buf_size(core, info.vinum, &size);
	tisp_life_unlock();
	if (ret) {
		ISP_ERROR("[ %s:%d ] Not the wdr mode, do not need to alloc buf!!!\n", __func__, __LINE__);
		return -1;
	}

	ISP_INFO("[ %s:%d ] isp %d tsize is %d,%d, paddr is 0x%p\n", __func__, __LINE__, info.vinum, size, info.size, (void *)info.paddr);
	if (info.size < size) {
		ISP_INFO("[ %s:%d ] buf size too small\n", __func__, __LINE__);
		core->wdr_en[info.vinum] = 0;
		if (!tisp_hold(info.vinum, TISP_NEED_FW)) {	/* was not checked */
			tisp_s_wdr_en(info.vinum, 0);
			tisp_life_unlock();
		}
		return -EFAULT;
	}
	system_reg_write(ISP_BUF_ADDR(info.vinum * 2), info.paddr);
	system_reg_write(ISP_BUF_SIZE(info.vinum * 2), size);
	system_reg_write(ISP_BUF_ENABLE, 0);
	core->wdr_en[info.vinum] = 1;
	return 0;
}

static int tx_isp_wdr_get_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct isp_buf_info info;
	int ret;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	info.paddr = 0;
	info.size = 0;
	tisp_life_lock();		/* for the sensor's attributes */
	if (core && info.vinum < 2 && !core->vin[info.vinum].attr) {	/* was not checked */
		tisp_life_unlock();
		return -EPERM;
	}
	ret = core && info.vinum < 2 ? wdr_buf_size(core, info.vinum, &info.size) : 0;
	tisp_life_unlock();
	if (ret)
		ISP_WARNING("[ %s:%d ] Not the wdr mode, do not need to alloc buf!!!\n", __func__, __LINE__);
	if (private_copy_to_user((void __user *)arg, &info, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

/* two sensors share the ISP: the one whose turn it isn't waits in memory, in two buffers */
static unsigned int dual_buf_size(struct tx_isp_core_device *core, unsigned int vinum)
{
	struct tx_isp_video_in *vin = &core->vin[vinum];

	return ALIGN(raw_size(vin), 8) * 2;
}

static unsigned int dual_buf_lines(unsigned int size)
{
	return (size >> 9) - 10;
}

static int tx_isp_dualsensor_set_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct isp_buf_info info;
	unsigned int size0, size1;
	int i;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core)
		return 0;

	switch (core->dual.mode) {
	case 0:
	case 1:
		return 0;
	case 2:
		if (info.size) {
			ISP_ERROR("[ %s:%d ] Buf size Error( %d:%d )!!!\n", __func__, __LINE__, 0, info.size);
			return -1;
		}
		system_reg_write(ISP_DUAL_SELECT, 0);
		return 0;
	case 3:
		size0 = dual_buf_size(core, 0);
		if (size0 != info.size) {
			ISP_ERROR("[ %s:%d ] Buf size Error( %d:%d )!!!\n", __func__, __LINE__, size0, info.size);
			return -1;
		}
		for (i = 1; i <= 3; i += 2) {
			system_reg_write(ISP_BUF_ADDR(i), info.paddr);
			system_reg_write(ISP_BUF_SIZE(i), size0);
			system_reg_write(ISP_BUF_LINE(i), dual_buf_lines(size0));
		}
		for (i = 0; i < 4; i++)
			system_reg_write(ISP_BUF_LINE(i), 0x3000);
		return 0;
	case 4:
		size0 = dual_buf_size(core, 0);
		system_reg_write(ISP_BUF_ADDR(1), info.paddr);
		system_reg_write(ISP_BUF_SIZE(1), size0);
		system_reg_write(ISP_BUF_LINE(1), dual_buf_lines(size0));
		system_reg_write(ISP_DUAL_CTRL + 0xc, core->vin[0].vi_max_width * core->vin[0].vi_max_height * 9 >> 11);
		system_reg_write(ISP_DUAL_CTRL + 0x10, 0);
		system_reg_write(ISP_BUF_ADDR(3), info.paddr + size0);
		size1 = dual_buf_size(core, 1);
		ISP_INFO("[ %s:%d ]  tsize is %d,%d, paddr is 0x%p\n", __func__, __LINE__, size0 + size1, info.size, (void *)info.paddr);
		if (size0 + size1 != info.size) {
			ISP_ERROR("[ %s:%d ] Buf size Error( %d:%d )!!!\n", __func__, __LINE__, size0 + size1, info.size);
			return -1;
		}
		system_reg_write(ISP_BUF_SIZE(3), size1);
		system_reg_write(ISP_BUF_LINE(3), dual_buf_lines(size1));
		system_reg_write(ISP_DUAL_CTRL + 0x14, 0);
		system_reg_write(ISP_DUAL_CTRL + 0x18, core->vin[1].vi_max_width * core->vin[1].vi_max_height * 9 >> 11);
		system_reg_write(ISP_DUAL_CTRL, 1);
		system_reg_write(ISP_DUAL_CTRL + 4, 0x60);
		system_reg_write(ISP_DUAL_CTRL + 8, 0x60);
		return 0;
	default:
		ISP_WARNING("[ %s:%d ] Not the dual sensor mode, do not need to alloc buf!!!\n", __func__, __LINE__);
		return 0;
	}
}

static int tx_isp_dualsensor_get_buf(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct isp_buf_info info;

	if (private_copy_from_user(&info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	info.paddr = 0;
	info.size = 0;
	if (core) {
		switch (core->dual.mode) {
		case 0:
		case 1:
		case 2:
			break;
		case 3:
			info.size = dual_buf_size(core, 0);
			break;
		case 4:
			info.size = dual_buf_size(core, 0) + dual_buf_size(core, 1);
			break;
		default:
			ISP_WARNING("[ %s:%d ] Not the dual sensor mode, do not need to alloc buf!!!\n", __func__, __LINE__);
			break;
		}
	}
	if (private_copy_to_user((void __user *)arg, &info, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

/* change a sensor's mode, also while it streams: the ISP is stopped meanwhile */
static int tx_isp_wdr_switch(struct tx_isp_module *module, unsigned long arg, int enable)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_subdev *sd = tx_isp_core_subdev(module);
	struct tx_isp_sensor_attribute *attr;
	struct tx_isp_initarg init;
	unsigned int ctrl, vinum = 0;

	if (private_copy_from_user(&vinum, (void __user *)arg, sizeof(vinum))) {
		ISP_ERROR("[ %s:%d ] vinum is %d, copy from user error\n", __func__, __LINE__, vinum);
		return -EFAULT;
	}
	if (!core || vinum >= ISP_VIN_NUM)
		return -EINVAL;
	if (enable ? core->wdr_en[vinum] == 1 : core->wdr_en[vinum] == 0)
		return 0;

	/* also the switch itself needs the firmware, and that is not checked in the original */
	if (core->wdr_changed) {
		if (tisp_hold(vinum, TISP_NEED_FW))
			return -EPERM;
		tisp_life_unlock();	/* the sensor's driver calls the core's */
	}
	if (enable)
		ISP_INFO("[ %s:%d ] Vinum is %d, WDR EN is %d##\n", __func__, __LINE__, vinum, 1);
	core->wdr_en[vinum] = enable;
	init.enable = enable;
	init.vinum = vinum;
	if (core->wdr_changed) {
		ctrl = tx_isp_sd_readl(sd, ISP_TOP_CTRL);
		tx_isp_sd_writel(sd, ISP_TOP_CTRL, 0);
		tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_SENSOR_WDR_STOP, &init);
		if (!tisp_hold(vinum, TISP_NEED_FW)) {
			tisp_s_wdr_en(vinum, enable);
			tisp_life_unlock();
		}
		tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_SENSOR_WDR, &init);
		tisp_life_lock();
		attr = core->vin[vinum].attr;
		if (attr) {
			attr->integration_time = 0;
			attr->integration_time_short = 0;
			attr->again = 0;
			attr->again_short = 0;
			attr->dgain = 0;
		}
		tisp_life_unlock();
		tx_isp_sd_writel(sd, ISP_TOP_CTRL, ctrl);
	}
	/* the first time is before the stream */
	core->wdr_changed = true;
	return 0;
}

static int tx_isp_dualsensor_mode(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_dual_mode mode;

	if (private_copy_from_user(&mode, (void __user *)arg, sizeof(mode))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core)
		return 0;
	core->dual = mode;
	tx_isp_call_subdev_notify(tx_isp_core_subdev(module), TX_ISP_EVENT_DUAL_MODE, &mode);
	return 0;
}

static int tx_isp_dualsensor_select(struct tx_isp_module *module, unsigned long arg)
{
	unsigned int vinum = 0;

	if (private_copy_from_user(&vinum, (void __user *)arg, sizeof(vinum))) {
		ISP_ERROR("[ %s:%d ] vinum is %d, copy from user error\n", __func__, __LINE__, vinum);
		return -EFAULT;
	}
	system_reg_write(ISP_DUAL_SELECT, vinum != 0);
	return 0;
}

static int tx_isp_bypass_all(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tx_isp_initarg init;

	if (private_copy_from_user(&init, (void __user *)arg, sizeof(init))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core || (unsigned int)init.vinum >= ISP_VIN_NUM)
		return -EINVAL;
	core->bypass[init.vinum] = init.enable;
	tx_isp_call_subdev_notify(tx_isp_core_subdev(module), TX_ISP_EVENT_BYPASS_MODE, &init);
	return 0;
}

/* wait for the next statistics; the application calls this in a loop */
static int tx_isp_get_ae_algo_handle(struct tx_isp_module *module, unsigned long arg, int vinum)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tisp_ae_algo_info *info;
	struct tisp_ae_exprinfo expr;
	struct tx_isp_video_in *vin;
	int ret = 0;

	private_wait_for_completion_interruptible(&ae_algo_comp[vinum]);

	private_mutex_lock(&algo_mlock);
	info = ae_info_mine[vinum];
	/* the firmware may have stopped since: was not checked */
	if (!info || !core || tisp_hold(vinum, TISP_NEED_AE | TISP_NEED_TUNING)) {
		ret = -EPERM;
		goto exit;
	}
	if (!core->vin[vinum].attr) {
		tisp_life_unlock();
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
	tisp_life_unlock();

	if (private_copy_to_user((void __user *)arg, info, sizeof(*info))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		ret = -EFAULT;
	}
exit:
	private_mutex_unlock(&algo_mlock);
	return ret;
}

static int tx_isp_set_ae_algo_handle(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	struct tisp_ae_algo_result result;
	int ret = 0;

	if (private_copy_from_user(&result, (void __user *)arg, sizeof(result))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (result.change == 1) {
		if (result.vinum >= TISP_ALGO_NUM)
			return -EINVAL;
		/* it calls the sensor's functions: was not checked */
		if (tisp_hold(result.vinum, TISP_NEED_FW))
			return -EPERM;
		if (core && core->vin[result.vinum].attr)
			tisp_ae_algo_handle(result.vinum, (void *)&result);
		else
			ret = -EPERM;
		tisp_life_unlock();
	}
	return ret;
}

static int tx_isp_set_ae_algo_open(struct tx_isp_module *module, unsigned long arg)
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
	if (!core || vinum >= TISP_ALGO_NUM)
		return -EINVAL;

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	memset(info, 0, sizeof(*info));
	private_mutex_lock(&algo_mlock);
	tisp_life_lock();
	attr = core->vin[vinum].attr;	/* there from S_INPUT on, until the sensor is stopped */
	if (!attr) {
		tisp_life_unlock();
		private_mutex_unlock(&algo_mlock);
		private_kfree(info);
		return -EINVAL;
	}
	private_kfree(ae_info_mine[vinum]);
	ae_info_mine[vinum] = info;

	/* before the interrupt thread may complete it */
	private_init_completion(&ae_algo_comp[vinum]);
	tisp_ae_algo_init(vinum, 1, (void *)&func);

	func.fps = core->vin[vinum].fps;
	func.integration_time = attr->integration_time;
	func.again = tisp_math_exp2(attr->again, 16, 10);
	func.dgain = tisp_math_exp2(attr->dgain, 16, 10);
	func.integration_time_short = attr->integration_time_short;
	func.again_short = tisp_math_exp2(attr->again_short, 16, 10);
	func.dgain_short = tisp_math_exp2(attr->dgain_short, 16, 10);
	if (core->wdr_en[vinum] == 0) {
		func.isp_dgain = system_reg_read(ISP_AE_DGAIN(vinum)) & 0xffff;
	} else {
		func.isp_dgain = system_reg_read(ISP_AE_DGAIN_WDR(vinum)) & 0xffff;
		func.isp_dgain_short = system_reg_read(ISP_AE_DGAIN_WDR_SHORT(vinum)) & 0xffff;
	}
	tisp_life_unlock();
	private_mutex_unlock(&algo_mlock);

	if (private_copy_to_user((void __user *)arg, &func, sizeof(func))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static int tx_isp_set_ae_algo_close(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_algo_deinit deinit;

	if (private_copy_from_user(&deinit, (void __user *)arg, sizeof(deinit))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (deinit.vinum >= TISP_ALGO_NUM)
		return -EINVAL;
	tisp_ae_algo_deinit(deinit.vinum);
	tisp_ae_algo_init(deinit.vinum, 0, (void *)NULL);

	private_mutex_lock(&algo_mlock);
	private_kfree(ae_info_mine[deinit.vinum]);
	ae_info_mine[deinit.vinum] = NULL;
	private_mutex_unlock(&algo_mlock);
	return 0;
}

static int tx_isp_get_awb_algo_handle(struct tx_isp_module *module, unsigned long arg, int vinum)
{
	struct tisp_wb_global_statis statis;
	struct tisp_awb_algo_info *info;
	struct tisp_wb_attr attr;
	int ret = 0;

	private_wait_for_completion_interruptible(&awb_algo_comp[vinum]);

	private_mutex_lock(&algo_mlock);
	info = awb_info_mine[vinum];
	/* the firmware may have stopped since: was not checked */
	if (!info || tisp_hold(vinum, TOP_BYPASS_AWB | TISP_NEED_TUNING)) {
		ret = -EPERM;
		goto exit;
	}
	memset(&info->gain, 0, sizeof(*info) - offsetof(struct tisp_awb_algo_info, gain));
	tisp_g_awb_attr(vinum, &attr);
	info->gain = attr.gain;
	tisp_g_awb_global_statis_attr(vinum, &statis);
	info->global = statis.global;
	info->weighted = statis.weighted;
	tisp_g_awb_statis_attr(vinum, info->zone);
	tisp_life_unlock();

	if (private_copy_to_user((void __user *)arg, info, sizeof(*info))) {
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
	if (result.change == 1) {
		if (result.vinum >= TISP_ALGO_NUM)
			return -EINVAL;
		if (tisp_hold(result.vinum, TOP_BYPASS_AWB | TISP_NEED_TUNING))	/* was not checked */
			return -EPERM;
		tisp_awb_algo_handle(result.vinum, (void *)&result);
		tisp_life_unlock();
	}
	return 0;
}

static int tx_isp_set_awb_algo_open(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_awb_algo_func func;
	struct tisp_awb_algo_info *info;

	if (private_copy_from_user(&func, (void __user *)arg, sizeof(func))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (func.version != TISP_ALGO_VERSION) {
		ISP_ERROR("[ %s:%d ] Awb Algo Function register version error\n", __func__, __LINE__);
		return -EPERM;
	}
	if (func.vinum >= TISP_ALGO_NUM)
		return -EINVAL;

	info = private_kmalloc(sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;
	memset(info, 0, sizeof(*info));
	private_mutex_lock(&algo_mlock);
	if (tisp_hold(func.vinum, TOP_BYPASS_AWB)) {	/* was not checked */
		private_mutex_unlock(&algo_mlock);
		private_kfree(info);
		return -EPERM;
	}
	private_kfree(awb_info_mine[func.vinum]);
	awb_info_mine[func.vinum] = info;

	private_init_completion(&awb_algo_comp[func.vinum]);
	tisp_awb_algo_init(func.vinum, 1, (void *)&func);
	tisp_life_unlock();
	private_mutex_unlock(&algo_mlock);

	if (private_copy_to_user((void __user *)arg, &func, sizeof(func))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return 0;
}

static int tx_isp_set_awb_algo_close(struct tx_isp_module *module, unsigned long arg)
{
	struct tisp_algo_deinit deinit;

	if (private_copy_from_user(&deinit, (void __user *)arg, sizeof(deinit))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (deinit.vinum >= TISP_ALGO_NUM)
		return -EINVAL;
	tisp_awb_algo_deinit(deinit.vinum);
	tisp_awb_algo_init(deinit.vinum, 0, (void *)NULL);

	private_mutex_lock(&algo_mlock);
	private_kfree(awb_info_mine[deinit.vinum]);
	awb_info_mine[deinit.vinum] = NULL;
	private_mutex_unlock(&algo_mlock);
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
	if (path.vinum >= 2) {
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
	if (path.vinum >= 2) {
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
		ret = tisp_set_frame_drop(drop.vinum & 0xff, i, &drop.channel[i]);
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
		ret = tisp_get_frame_drop(drop.vinum & 0xff, i, &drop.channel[i]);
	if (private_copy_to_user((void __user *)arg, &drop, sizeof(drop))) {
		ISP_ERROR("[ %s:%d ] copy to user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return ret;
}

/* begin with the night's parameters, after ten frames */
static int tx_isp_start_night_mode(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_core_device *core = tx_isp_get_core_device(module);
	unsigned int vinum = 0;

	if (private_copy_from_user(&vinum, (void __user *)arg, sizeof(vinum))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (!core || vinum >= ISP_VIN_NUM)
		return -EINVAL;
	core->isp_daynight_switch[vinum] = 10;
	return 0;
}

static int tx_isp_get_raw(struct tx_isp_module *module, unsigned long arg)
{
	unsigned int info[6];	/* see the VIC's ioctl */

	if (private_copy_from_user(info, (void __user *)arg, sizeof(info))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	return tx_isp_call_subdev_notify(tx_isp_core_subdev(module), TX_ISP_EVENT_GET_RAW, info);
}

static struct tx_isp_frame_sources *tx_isp_get_frame_sources(struct tx_isp_module *module)
{
	return module->submods[4] ? tx_isp_get_subdevdata(module_to_subdev(module->submods[4])) : NULL;
}

static int tx_isp_set_pre_dqtime(struct tx_isp_module *module, unsigned long arg)
{
	struct tx_isp_frame_sources *fs = tx_isp_get_frame_sources(module);
	int time;

	if (private_copy_from_user(&time, (void __user *)arg, sizeof(time))) {
		ISP_ERROR("[ %s:%d ] copy from user error\n", __func__, __LINE__);
		return -EFAULT;
	}
	if (fs)
		fs->pre_dequeue_time = time;
	return 0;
}

static long tx_isp_unlocked_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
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
		return tx_isp_video_link_destroy(module, init.vinum);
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
	case TISP_VIDIOC_SET_DUALSENSOR_MODE:
		return tx_isp_dualsensor_mode(module, arg);
	case TISP_VIDIOC_SET_DUALSENSOR_BUF_INFO:
		return tx_isp_dualsensor_set_buf(module, arg);
	case TISP_VIDIOC_GET_DUALSENSOR_BUF_INFO:
		return tx_isp_dualsensor_get_buf(module, arg);
	case TISP_VIDIOC_BYPASS_SENSOR:
		return tx_isp_bypass_all(module, arg);
	case TISP_VIDIOC_SET_DUALSENSOR_SELECT:
		return tx_isp_dualsensor_select(module, arg);
	case TISP_VIDIOC_GET_AE_ALGO_HANDLE:
		return tx_isp_get_ae_algo_handle(module, arg, 0);
	case TISP_VIDIOC_GET_AE_ALGO_HANDLE_SEC:
		return tx_isp_get_ae_algo_handle(module, arg, 1);
	case TISP_VIDIOC_SET_AE_ALGO_HANDLE:
		return tx_isp_set_ae_algo_handle(module, arg);
	case TISP_VIDIOC_SET_AE_ALGO_OPEN:
		return tx_isp_set_ae_algo_open(module, arg);
	case TISP_VIDIOC_SET_AE_ALGO_CLOSE:
		return tx_isp_set_ae_algo_close(module, arg);
	case TISP_VIDIOC_GET_AWB_ALGO_HANDLE:
		return tx_isp_get_awb_algo_handle(module, arg, 0);
	case TISP_VIDIOC_GET_AWB_ALGO_HANDLE_SEC:
		return tx_isp_get_awb_algo_handle(module, arg, 1);
	case TISP_VIDIOC_SET_AWB_ALGO_HANDLE:
		return tx_isp_set_awb_algo_handle(module, arg);
	case TISP_VIDIOC_SET_AWB_ALGO_OPEN:
		return tx_isp_set_awb_algo_open(module, arg);
	case TISP_VIDIOC_SET_AWB_ALGO_CLOSE:
		return tx_isp_set_awb_algo_close(module, arg);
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
	case TISP_VIDIOC_GET_RAW:
		return tx_isp_get_raw(module, arg);
	case TISP_VIDIOC_SET_PRE_DQTIME:
		return tx_isp_set_pre_dqtime(module, arg);
	default:
		return 0;
	}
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
	struct tx_isp_core_device *core;
	struct tx_isp_frame_sources *fs;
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

	if(!ret){
		for(index = 0; index < ARRAY_SIZE(configs); index++)
			tx_isp_video_link_destroy(module, index);
	}

	/* the next one begins with a single sensor */
	core = tx_isp_get_core_device(module);
	if(core){
		core->dual.sensor_num = 1;
		core->dual.mode = 0;
		core->dual.reserved[3] = 0;
		tx_isp_call_module_notify(module, TX_ISP_EVENT_DUAL_MODE, &core->dual);
	}
	private_mutex_unlock(&ispdev->mlock);
	fs = tx_isp_get_frame_sources(module);
	if(fs)
		fs_remove_nodes(fs);	/* not with the mutex */
	return ret;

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
				 * As before the others go on without a device whose
				 * probe failed, but there is nothing to remove: its
				 * remove went through a null pointer.
				 */
				if(drv->probe && drv->probe(dev))
					ISP_ERROR("[ %s:%d ] Failed to probe isp device(%d)\n", __func__, __LINE__, dev_index);
				else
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
	/* only if there is a node: after an error it was removed without or twice */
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
	.owner = THIS_MODULE,		/* was missing: rmmod with an open file */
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

	/* the sensors' drivers and the library have these layouts too */
	BUILD_BUG_ON_LAYOUT(sizeof(struct tx_isp_subdev) != 0x114);
	BUILD_BUG_ON(sizeof(struct tx_isp_video_in) != 0x58);
	BUILD_BUG_ON(sizeof(struct tisp_ae_algo_func) != 0x88);
	BUILD_BUG_ON(sizeof(struct tisp_ae_algo_info) != 0x7d2);
	BUILD_BUG_ON(sizeof(struct tisp_awb_algo_info) != 0xaac);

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
	ISP_WARNING("@@@@ tx-isp-probe ok (version %s) @@@@@\n", ispdev->version);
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
	return 0;
}

static int tx_isp_resume(struct device *dev)
{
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
