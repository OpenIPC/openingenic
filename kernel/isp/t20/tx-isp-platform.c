// SPDX-License-Identifier: GPL-2.0
/*
 * The platform devices of the ISP. In the vendor kernel the board code has them; a new kernel does not know them, so the
 * module brings them along. The names, the order and the clocks are the vendor's.
 */
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <soc/base.h>
#include <soc/irq.h>
#include <mach/tx_isp.h>

#include "tx-isp-platform.h"

#ifdef CONFIG_SOC_T10
#define ISP_CLK_RATE	45000000
#else
#define ISP_CLK_RATE	85000000
#endif

static u64 tx_isp_dma_mask = DMA_BIT_MASK(32);

static struct tx_isp_subdev_clk_info csi_clks[] = {
	{ "csi", DUMMY_CLOCK_RATE },
};

static struct tx_isp_subdev_clk_info core_clks[] = {
	{ "cgu_isp", ISP_CLK_RATE },
	{ "isp", DUMMY_CLOCK_RATE },
};

static struct tx_isp_subdev_platform_data csi_data = {
	.grp_id = TX_ISP_CSI_GRP_IDX,
	.clks = csi_clks,
	.clk_num = ARRAY_SIZE(csi_clks),
};

static struct tx_isp_subdev_platform_data vic_data = {
	.grp_id = TX_ISP_VIC_GRP_IDX,
};

static struct tx_isp_subdev_platform_data core_data = {
	.grp_id = TX_ISP_CORE_GRP_IDX,
	.clks = core_clks,
	.clk_num = ARRAY_SIZE(core_clks),
};

static struct tx_isp_subdev_platform_data video_in_data = {
	.grp_id = TX_ISP_VIDEO_IN_GRP_IDX,
};

static const struct resource csi_res[] = {
	DEFINE_RES_MEM(MIPI_CSI_IOBASE, 0x1000),
};

static const struct resource vic_res[] = {
	DEFINE_RES_MEM(ISP_VIC_IOBASE, 0x10000),
};

static const struct resource core_res[] = {
	DEFINE_RES_MEM(ISP_CORE_IOBASE, 0x80000),
};

static const struct resource isp_res[] = {
	DEFINE_RES_MEM(ISP_IRQ_IOBASE, 0x10000),
	DEFINE_RES_IRQ(IRQ_ISP),
};

/* the last one is the driver's own, its probe looks for the others */
static const struct {
	const char *name;
	const struct resource *res;
	unsigned int num_res;
	struct tx_isp_subdev_platform_data *data;
} devs[] = {
	{ TX_ISP_CSI_NAME, csi_res, ARRAY_SIZE(csi_res), &csi_data },
	{ TX_ISP_VIC_NAME, vic_res, ARRAY_SIZE(vic_res), &vic_data },
	{ TX_ISP_CORE_NAME, core_res, ARRAY_SIZE(core_res), &core_data },
	{ "tx-isp", isp_res, ARRAY_SIZE(isp_res), &video_in_data },
};

static struct platform_device *pdevs[ARRAY_SIZE(devs)];

void tx_isp_platform_exit(void)
{
	int i;

	for (i = ARRAY_SIZE(pdevs) - 1; i >= 0; i--) {
		platform_device_unregister(pdevs[i]);
		pdevs[i] = NULL;
	}
}

static struct platform_device *tx_isp_platform_add(int i)
{
	struct platform_device *pdev = platform_device_alloc(devs[i].name, PLATFORM_DEVID_NONE);
	int ret;

	if (!pdev)
		return ERR_PTR(-ENOMEM);

	pdev->dev.dma_mask = &tx_isp_dma_mask;
	pdev->dev.coherent_dma_mask = DMA_BIT_MASK(32);
	ret = platform_device_add_resources(pdev, devs[i].res, devs[i].num_res);
	if (!ret)
		ret = platform_device_add_data(pdev, devs[i].data, sizeof(*devs[i].data));
	if (!ret)
		ret = platform_device_add(pdev);
	if (ret) {
		platform_device_put(pdev);
		return ERR_PTR(ret);
	}
	return pdev;
}

int tx_isp_platform_init(void)
{
	struct platform_device *pdev;
	int i;

	for (i = 0; i < ARRAY_SIZE(devs); i++) {
		pdev = tx_isp_platform_add(i);
		if (IS_ERR(pdev)) {
			tx_isp_platform_exit();
			return PTR_ERR(pdev);
		}
		pdevs[i] = pdev;
	}
	return 0;
}
