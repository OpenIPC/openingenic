/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __TX_ISP_PLATFORM_H__
#define __TX_ISP_PLATFORM_H__

#include <linux/version.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
int tx_isp_platform_init(void);
void tx_isp_platform_exit(void);
#else
#define tx_isp_platform_init()	0
#define tx_isp_platform_exit()
#endif

#endif /* __TX_ISP_PLATFORM_H__ */
