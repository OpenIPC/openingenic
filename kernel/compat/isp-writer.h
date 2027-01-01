/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The start-up table of the Apical core leaves the addresses of some other board in the banks of its DMA writers, 0 for
 * CbCr. STREAMON turned the writer on and left it to the next frame interrupt to put a buffer there. When that one is
 * late, or comes before the channel is marked as running, a whole picture goes to address 0 and the kernel stops without
 * a word. With ISP_BANKS_FIRST the writer starts only after a bank has a buffer. The vendor kernels have the same fault,
 * and keep their code for now.
 */
#ifndef __COMPAT_ISP_WRITER_H__
#define __COMPAT_ISP_WRITER_H__

#include <linux/version.h>

#define ISP_BANKS_FIRST (LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0))

#endif
