/*
 * Platform device support for the T40's ISP.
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
#include <soc/base.h>
#include <dt-bindings/interrupt-controller/mips-irq.h>
#include <dt-bindings/interrupt-controller/t40-irq.h>

#include "include/txx-isp.h"

/* the VICs are in the ISP block's own address range */
#define VIC_IOBASE	(ISP_IOBASE + 0x80000)

#define ISP_IRQ(n)	(IRQ_INTC_BASE + (n))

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

/* the MIPI receivers, and their PHYs */
static struct resource tx_isp_csi_resource[] = {
	[0] = {
		.name = TX_ISP_DEV_NAME,
		.start = MIPI_RX_4L_IOBASE,
		.end = MIPI_RX_4L_IOBASE + 0x1000 - 1,
		.flags = IORESOURCE_MEM,
	},
	[1] = {
		.name = TX_ISP_DEV_NAME,
		.start = MIPI_CSI_IOBASE,
		.end = MIPI_CSI_IOBASE + 0x1000 - 1,
		.flags = IORESOURCE_MEM,
	},
};

static struct tx_isp_device_clk isp_csi_clk_info[] = {
	{"div_ahb0", DUMMY_CLOCK_RATE},
	{"gate_csi", DUMMY_CLOCK_RATE},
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
	[2] = {
		.name = TX_ISP_IRQ_ID,
		.start = ISP_IRQ(IRQ_S1_VIC),
		.end = ISP_IRQ(IRQ_S1_VIC),
		.flags = IORESOURCE_IRQ,
	},
	[3] = {
		.name = TX_ISP_IRQ_ID,
		.start = ISP_IRQ(IRQ_S2_VIC),
		.end = ISP_IRQ(IRQ_S2_VIC),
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
	{"gate_ahb0", DUMMY_CLOCK_RATE},
	{"gate_isp", DUMMY_CLOCK_RATE},
	{"div_isp", 200000000},	/* the module parameter isp_clk overrides it */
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
	.unitid = TX_ISP_SUBDEV_ID(4),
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
