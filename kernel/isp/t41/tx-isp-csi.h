/*
 * T41 ISP driver
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __TX_ISP_CSI_H__
#define __TX_ISP_CSI_H__

#include <tx-isp-common.h>
#include <linux/proc_fs.h>

#include "tx-isp-vic.h"

/* csi host regs, base addr should be defined in board cfg */
#define VERSION				0x00
#define N_LANES				0x04
#define PHY_SHUTDOWNZ		0x08
#define DPHY_RSTZ			0x0C
#define CSI2_RESETN			0x10
#define PHY_STATE			0x14
#define DATA_IDS_1			0x18
#define DATA_IDS_2			0x1C
#define ERR1				0x20
#define ERR2				0x24
#define MASK1				0x28
#define MASK2				0x2C
#define PHY_TST_CTRL0       0x30
#define PHY_TST_CTRL1       0x34
#define MIPI_RX_CTRL        0x100

/* phy regs */
#define PHY_CRTL0                0x400
#define PHY_CRTL1                0x480
#define CK_LANE_CONFIG           0x528
#define CK_LANE_SETTLE_TIME      0x560
#define PHY_LANE_SIZE            0x080	/* from a lane's registers to the next one's */
#define PHY_LANE_NUM             3	/* the clock's and two of data */
#define PHY_MODE                 0x94c
#define PHY_MODE_DVP             1
#define PHY_MODE_LVDS            4
#define PHY_LVDS_LANES           0x980

struct tx_isp_csi_device {
	struct tx_isp_subdev sd;
	struct tx_isp_video_in vin[CSINUM];	/* by sensor_id */
	int state[CSINUM];
	struct mutex mlock;
	spinlock_t slock;
	struct resource *phy_res;
	void __iomem *phy_base;
	void * pdata;
	unsigned int lans;
	int users;			/* times that the PHY was started */
	int mipi_num;			/* MIPI sensors */
	int reserved;
};

#define csi_core_write(csi, addr, value) \
	__raw_writel((value), (csi)->sd.base[0] + (addr))
#define csi_core_read(csi, addr) \
	__raw_readl((csi)->sd.base[0] + (addr))

#define csi_phy_write(csi, addr, value) __raw_writel((value), (csi)->phy_base + (addr))
#define csi_phy_read(csi, addr) __raw_readl((csi)->phy_base + (addr))

#define sd_to_csi_device(sd) (container_of(sd, struct tx_isp_csi_device, sd))
void dump_csi_reg(struct tx_isp_csi_device *csd);
void check_csi_error(void);

extern struct platform_driver tx_isp_csi_driver;

#endif /* __TX_ISP_CSI_H__  */
