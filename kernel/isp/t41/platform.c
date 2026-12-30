/*
 * Platform device support for the T41's ISP.
 *
 * Copyright 2017, <xianghui.shen@ingenic.com>
 *
 * This file is licensed under the terms of the GNU General Public
 * License version 2.  This program is licensed "as is" without any
 * warranty of any kind, whether express or implied.
 */

#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/platform_device.h>
#include <linux/version.h>
#include <soc/base.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 0, 0)
#include <dt-bindings/interrupt-controller/t41-irq.h>
#define ISP_IRQ(n)	(IRQ_INTC_BASE + (n))
#else
#include <soc/irq.h>
#define ISP_IRQ(n)	(n)		/* IRQ_INTC_BASE is in them */
#endif

#include "include/txx-isp.h"

/* the VIC is in the ISP block's own address range */
#define VIC_IOBASE	(ISP_IOBASE + 0x80000)

static u64 tx_isp_module_dma_mask = ~(u64)0;

static void tx_isp_release_device(struct device *dev)
{
}

/* the widget is the controller of all sensors */
struct tx_isp_widget_descriptor tx_isp_widget_vin = {
	.type = TX_ISP_TYPE_WIDGET,
	.subtype = TX_ISP_SUBTYPE_INPUT_TERMINAL,
	.parentid = TX_ISP_SUBDEV_ID(0),
	.unitid = TX_ISP_WIDGET_ID(2),
	.clks_num = 0,
};

struct platform_device tx_isp_vin_platform_device = {
	.name = TX_ISP_VIN_NAME,
	.id = -1,
	.dev = {
		.dma_mask = &tx_isp_module_dma_mask,
		.coherent_dma_mask = 0xffffffff,
		.platform_data = &tx_isp_widget_vin,
		.release = tx_isp_release_device,
	},
	.num_resources = 0,
};

/* the MIPI receiver; its PHY is mapped by the driver */
static struct resource tx_isp_csi_resource[] = {
	[0] = {
		.name = TX_ISP_DEV_NAME,
		.start = MIPI_CSI_IOBASE,
		.end = MIPI_CSI_IOBASE + 0x1000 - 1,
		.flags = IORESOURCE_MEM,
	},
};

/* the clocks have other names, and other parents, in the 3.10 kernel */
static struct tx_isp_device_clk isp_csi_clk_info[] = {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 0, 0)
	{"div_ahb0", DUMMY_CLOCK_RATE},
	{"gate_csi", DUMMY_CLOCK_RATE},
#else
	{"csi", DUMMY_CLOCK_RATE},
#endif
};

struct tx_isp_widget_descriptor tx_isp_widget_csi = {
	.type = TX_ISP_TYPE_WIDGET,
	.subtype = TX_ISP_SUBTYPE_SELECTOR_UNIT,
	.parentid = TX_ISP_SUBDEV_ID(0),
	.unitid = TX_ISP_WIDGET_ID(0),
	.clks_num = ARRAY_SIZE(isp_csi_clk_info),
	.clks = isp_csi_clk_info,
};

struct platform_device tx_isp_csi_platform_device = {
	.name = TX_ISP_CSI_NAME,
	.id = -1,
	.dev = {
		.dma_mask = &tx_isp_module_dma_mask,
		.coherent_dma_mask = 0xffffffff,
		.platform_data = &tx_isp_widget_csi,
		.release = tx_isp_release_device,
	},
	.num_resources = ARRAY_SIZE(tx_isp_csi_resource),
	.resource = tx_isp_csi_resource,
};

/* It's a process unit that connects several interfaces of sensor */
static struct resource tx_isp_vic_resource[] = {
	[0] = {
		.name = TX_ISP_DEV_NAME,
		.start = VIC_IOBASE,
		.end = VIC_IOBASE + 0x10000 - 1,
		.flags = IORESOURCE_MEM,
	},
	[1] = {
		.name = TX_ISP_IRQ_ID,
		.start = ISP_IRQ(IRQ_S0_VIC),
		.end = ISP_IRQ(IRQ_S0_VIC),
		.flags = IORESOURCE_IRQ,
	},
};

struct tx_isp_widget_descriptor tx_isp_widget_vic = {
	.type = TX_ISP_TYPE_WIDGET,
	.subtype = TX_ISP_SUBTYPE_CONTROLLER,
	.parentid = TX_ISP_SUBDEV_ID(0),
	.unitid = TX_ISP_WIDGET_ID(1),
	.clks_num = 0,
};

struct platform_device tx_isp_vic_platform_device = {
	.name = TX_ISP_VIC_NAME,
	.id = -1,
	.dev = {
		.dma_mask = &tx_isp_module_dma_mask,
		.coherent_dma_mask = 0xffffffff,
		.platform_data = &tx_isp_widget_vic,
		.release = tx_isp_release_device,
	},
	.num_resources = ARRAY_SIZE(tx_isp_vic_resource),
	.resource = tx_isp_vic_resource,
};

/* It's the first process unit */
static struct resource tx_isp_core_resource[] = {
	[0] = {
		.name = TX_ISP_DEV_NAME,
		.start = ISP_IOBASE,
		.end = ISP_IOBASE + 0x10000 - 1,
		.flags = IORESOURCE_MEM,
	},
	[1] = {
		.name = TX_ISP_IRQ_ID,
		.start = ISP_IRQ(IRQ_ISP),
		.end = ISP_IRQ(IRQ_ISP),
		.flags = IORESOURCE_IRQ,
	},
};

static struct tx_isp_device_clk isp_core_clk_info[] = {
	/* the module parameters isp_clk, isp_clks and isp_clka override the last three */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 0, 0)
	{"gate_ahb0", DUMMY_CLOCK_RATE},
	{"gate_isp", DUMMY_CLOCK_RATE},
	{"div_ispm", 285000000},
	{"div_isps", 550000000},
	{"div_ispa", 600000000},
#else
	{"isp", DUMMY_CLOCK_RATE},
	{"cgu_ispm", 285000000},
	{"cgu_isps", 550000000},
	{"cgu_ispa", 600000000},
#endif
};

struct tx_isp_pad_descriptor tx_isp_core_pads[] = {
	[0 ... 6] = {
		.type = TX_ISP_PADTYPE_OUTPUT,
		.links_type = TX_ISP_PADLINK_DDR | TX_ISP_PADLINK_LFB,
	},
	[7] = {
		.type = TX_ISP_PADTYPE_UNDEFINE,
	},
};

struct tx_isp_subdev_descriptor tx_isp_subdev_ispcore = {
	.type = TX_ISP_TYPE_SUBDEV,
	.subtype = TX_ISP_SUBTYPE_PROCESSING_UNIT,
	.parentid = TX_ISP_HEADER_ID(0),
	.unitid = TX_ISP_SUBDEV_ID(0),
	.clks_num = ARRAY_SIZE(isp_core_clk_info),
	.clks = isp_core_clk_info,
	.pads_num = ARRAY_SIZE(tx_isp_core_pads),
	.pads = tx_isp_core_pads,
};

struct platform_device tx_isp_core_platform_device = {
	.name = TX_ISP_CORE_NAME,
	.id = -1,
	.dev = {
		.dma_mask = &tx_isp_module_dma_mask,
		.coherent_dma_mask = 0xffffffff,
		.platform_data = &tx_isp_subdev_ispcore,
		.release = tx_isp_release_device,
	},
	.num_resources = ARRAY_SIZE(tx_isp_core_resource),
	.resource = tx_isp_core_resource,
};

/* passes channel 0's picture to the video encoder without a frame in memory */
static struct resource tx_isp_ivdc_resource[] = {
	[0] = {
		.name = TX_ISP_DEV_NAME,
		.start = IVDC_IOBASE,
		.end = IVDC_IOBASE + 0x10000 - 1,
		.flags = IORESOURCE_MEM,
	},
	[1] = {
		.name = TX_ISP_IRQ_ID,
		.start = ISP_IRQ(IRQ_IVDC),
		.end = ISP_IRQ(IRQ_IVDC),
		.flags = IORESOURCE_IRQ,
	},
};

static struct tx_isp_device_clk isp_ivdc_clk_info[] = {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 0, 0)
	{"div_ahb0", DUMMY_CLOCK_RATE},
	{"gate_ivdc", DUMMY_CLOCK_RATE},
	{"div_ispa", DUMMY_CLOCK_RATE},
#else
	{"ahb0", DUMMY_CLOCK_RATE},
	{"ivdc", DUMMY_CLOCK_RATE},
	{"cgu_ispa", DUMMY_CLOCK_RATE},
#endif
};

struct tx_isp_pad_descriptor tx_isp_ivdc_pads[] = {
	{
		.type = TX_ISP_PADTYPE_INPUT,
		.links_type = TX_ISP_PADLINK_DDR,
	},
	{
		.type = TX_ISP_PADTYPE_OUTPUT,
		.links_type = TX_ISP_PADLINK_DDR,
	},
};

struct tx_isp_subdev_descriptor tx_isp_subdev_ivdc = {
	.type = TX_ISP_TYPE_SUBDEV,
	.subtype = TX_ISP_SUBTYPE_PROCESSING_UNIT,
	.parentid = TX_ISP_HEADER_ID(0),
	.unitid = TX_ISP_SUBDEV_ID(1),
	.clks_num = ARRAY_SIZE(isp_ivdc_clk_info),
	.clks = isp_ivdc_clk_info,
	.pads_num = ARRAY_SIZE(tx_isp_ivdc_pads),
	.pads = tx_isp_ivdc_pads,
};

struct platform_device tx_isp_ivdc_platform_device = {
	.name = TX_ISP_IVDC_NAME,
	.id = -1,
	.dev = {
		.dma_mask = &tx_isp_module_dma_mask,
		.coherent_dma_mask = 0xffffffff,
		.platform_data = &tx_isp_subdev_ivdc,
		.release = tx_isp_release_device,
	},
	.num_resources = ARRAY_SIZE(tx_isp_ivdc_resource),
	.resource = tx_isp_ivdc_resource,
};

/* the lens distortion corrector: described, but there is no driver for it here */
static void tx_isp_release_ldc_device(struct device *dev)
{
}

static struct resource tx_isp_ldc_resource[] = {
	[0] = {
		.name = TX_ISP_DEV_NAME,
		.start = LDC_IOBASE,
		.end = LDC_IOBASE + 0x10000 - 1,
		.flags = IORESOURCE_MEM,
	},
	[1] = {
		.name = TX_ISP_IRQ_ID,
		.start = ISP_IRQ(IRQ_LDC),
		.end = ISP_IRQ(IRQ_LDC),
		.flags = IORESOURCE_IRQ,
	},
};

static struct tx_isp_device_clk isp_ldc_clk_info[] = {
	{"div_ldc", 400000000},
	{"div_ahb0", DUMMY_CLOCK_RATE},
	{"gate_ldc", DUMMY_CLOCK_RATE},
};

/* an input and an output for each channel */
struct tx_isp_pad_descriptor tx_isp_ldc_pads[] = {
	{
		.type = TX_ISP_PADTYPE_INPUT,
		.links_type = TX_ISP_PADLINK_DDR,
	},
	{
		.type = TX_ISP_PADTYPE_OUTPUT,
		.links_type = TX_ISP_PADLINK_DDR,
	},
	{
		.type = TX_ISP_PADTYPE_INPUT,
		.links_type = TX_ISP_PADLINK_DDR,
	},
	{
		.type = TX_ISP_PADTYPE_OUTPUT,
		.links_type = TX_ISP_PADLINK_DDR,
	},
	{
		.type = TX_ISP_PADTYPE_INPUT,
		.links_type = TX_ISP_PADLINK_DDR,
	},
	{
		.type = TX_ISP_PADTYPE_OUTPUT,
		.links_type = TX_ISP_PADLINK_DDR,
	},
};

struct tx_isp_subdev_descriptor tx_isp_subdev_ldc = {
	.type = TX_ISP_TYPE_SUBDEV,
	.subtype = TX_ISP_SUBTYPE_PROCESSING_UNIT,
	.parentid = TX_ISP_HEADER_ID(0),
	.unitid = TX_ISP_SUBDEV_ID(2),
	.clks_num = ARRAY_SIZE(isp_ldc_clk_info),
	.clks = isp_ldc_clk_info,
	.pads_num = ARRAY_SIZE(tx_isp_ldc_pads),
	.pads = tx_isp_ldc_pads,
};

struct platform_device tx_isp_ldc_platform_device = {
	.name = TX_ISP_LDC_NAME,
	.id = -1,
	.dev = {
		.dma_mask = &tx_isp_module_dma_mask,
		.coherent_dma_mask = 0xffffffff,
		.platform_data = &tx_isp_subdev_ldc,
		.release = tx_isp_release_ldc_device,
	},
	.num_resources = ARRAY_SIZE(tx_isp_ldc_resource),
	.resource = tx_isp_ldc_resource,
};

struct tx_isp_pad_descriptor tx_isp_fs_pads[] = {
	[0 ... 6] = {
		.type = TX_ISP_PADTYPE_OUTPUT,
		.links_type = TX_ISP_PADLINK_DDR,
	},
};

struct tx_isp_subdev_descriptor tx_isp_subdev_framesource = {
	.type = TX_ISP_TYPE_SUBDEV,
	.subtype = TX_ISP_SUBTYPE_OUTPUT_TERMINAL,
	.parentid = TX_ISP_HEADER_ID(0),
	.unitid = TX_ISP_SUBDEV_ID(3),
	.clks_num = 0,
	.pads_num = ARRAY_SIZE(tx_isp_fs_pads),
	.pads = tx_isp_fs_pads,
};

struct platform_device tx_isp_fs_platform_device = {
	.name = TX_ISP_FS_NAME,
	.id = -1,
	.dev = {
		.dma_mask = &tx_isp_module_dma_mask,
		.coherent_dma_mask = 0xffffffff,
		.platform_data = &tx_isp_subdev_framesource,
		.release = tx_isp_release_device,
	},
	.num_resources = 0,
};

struct platform_device *tx_isp_devices[] = {
	/* isp core and its widgets */
	&tx_isp_core_platform_device,
	&tx_isp_vic_platform_device,
	&tx_isp_csi_platform_device,
	&tx_isp_vin_platform_device,
	&tx_isp_ivdc_platform_device,
	/* framesource module and its widgets */
	&tx_isp_fs_platform_device,
};

/* It's the root device */
struct tx_isp_device_descriptor tx_video_device = {
	.type = TX_ISP_TYPE_HEADER,
	.subtype = TX_ISP_SUBTYPE_CONTROLLER,
	.parentid = -1,
	.unitid = -1,
	.entity_num = ARRAY_SIZE(tx_isp_devices),
	.entities = tx_isp_devices,
};

struct platform_device tx_isp_platform_device = {
	.name = "tx-isp",
	.id = -1,
	.dev = {
		.dma_mask = &tx_isp_module_dma_mask,
		.coherent_dma_mask = 0xffffffff,
		.platform_data = &tx_video_device,
		.release = tx_isp_release_device,
	},
	.num_resources = 0,
};
