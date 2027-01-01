/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The ISP drivers ask for their interrupt first and set up what the handler uses after that, then switch the interrupt
 * off until the stream starts. One that is pending when the module loads finds a NULL pointer. The newer kernel can
 * give the interrupt switched off from the start; the vendor kernels keep their way.
 */
#ifndef __COMPAT_ISP_IRQ_H__
#define __COMPAT_ISP_IRQ_H__

#include <linux/interrupt.h>

#ifdef IRQF_NO_AUTOEN
#define ISP_IRQF_OFF IRQF_NO_AUTOEN
#else
#define ISP_IRQF_OFF 0
#endif

#endif
