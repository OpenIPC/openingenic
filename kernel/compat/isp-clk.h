/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The vendor kernels leave the clocks of the ISP as the boot loader had them, on, until the first stream has ended. The
 * newer kernel stops a clock nobody uses. These two are for the registers the drivers use outside a stream: at probe,
 * at remove and in /proc. The vendor kernels get no code from them.
 */
#ifndef __COMPAT_ISP_CLK_H__
#define __COMPAT_ISP_CLK_H__

#include <linux/version.h>
#include <linux/err.h>
#include <linux/clk.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
static inline struct clk *isp_clk_hold(const char *name)
{
	struct clk *clk = clk_get(NULL, name);

	if (IS_ERR(clk))
		return NULL;
	if (clk_enable(clk)) {
		clk_put(clk);
		return NULL;
	}
	return clk;
}

static inline void isp_clk_release(struct clk *clk)
{
	if (clk) {
		clk_disable(clk);
		clk_put(clk);
	}
}
#else
static inline struct clk *isp_clk_hold(const char *name)
{
	return NULL;
}

static inline void isp_clk_release(struct clk *clk)
{
}
#endif

#endif /* __COMPAT_ISP_CLK_H__ */
