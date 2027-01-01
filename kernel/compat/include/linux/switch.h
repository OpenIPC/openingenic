/* SPDX-License-Identifier: GPL-2.0 */
/* The "switch" class is from Android and is not in new kernels. The modules only have the structure as a member. */
#ifndef __LINUX_SWITCH_H__
#define __LINUX_SWITCH_H__

struct switch_dev {
	const char *name;
	struct device *dev;
	int state;
};

#endif
