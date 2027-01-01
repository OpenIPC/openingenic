/* SPDX-License-Identifier: GPL-2.0 */
/* What the ISP driver of T31 needs on a new kernel in addition to compat.h */
#ifndef __COMPAT_T31_H__
#define __COMPAT_T31_H__

#include <linux/version.h>

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 0, 0)

#define tx_isp_i2c_client_bound(client)	((client)->driver != NULL)
#define tx_isp_i2c_client_owner(client)	((client)->driver->driver.owner)
#define fallthrough			do { } while (0)
#define tx_isp_fw_thread_prio(task)	do { } while (0)

#else

#include <linux/i2c.h>
#include <linux/sched.h>
#include <linux/videodev2.h>
#include <media/v4l2-ioctl.h>

#define tx_isp_i2c_client_bound(client)	((client)->dev.driver != NULL)
#define tx_isp_i2c_client_owner(client)	((client)->dev.driver->owner)
/* the scheduler lets a woken thread wait longer than 3.10 did, and the events of the tuning were lost */
#define tx_isp_fw_thread_prio(task)	sched_set_fifo_low(task)

/* struct v4l2_buffer as user space has it: the kernel's own has 64-bit times now.  Its ioctl numbers follow the size. */
#define v4l2_buffer v4l2_buffer_time32

/* the vendor kernel has it in videodev2.h */
#ifndef VIDIOC_DEFAULT_CMD_LISTEN_BUF
#define VIDIOC_DEFAULT_CMD_LISTEN_BUF	_IOR('V', BASE_VIDIOC_PRIVATE - 1, int)
#endif

#endif
#endif
