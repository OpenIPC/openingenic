// SPDX-License-Identifier: GPL-2.0
#include <linux/init.h>
#include <linux/module.h>

#include "mpsys.h"

static int __init mpsys_init(void)
{
	int ret = mpsys_utils_init();

	if (ret)
		return ret;
	ret = mpsys_data_init();
	if (ret)
		mpsys_utils_exit();
	return ret;
}

static void __exit mpsys_exit(void)
{
	mpsys_data_exit();
	mpsys_utils_exit();
}

module_init(mpsys_init);
module_exit(mpsys_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NNA memory and lock, and messages between processes, for T40 and T41");
