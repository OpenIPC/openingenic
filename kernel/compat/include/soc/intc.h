/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __SOC_INTC_H__
#define __SOC_INTC_H__

/*
 * The vendor kernel has fixed interrupt numbers, a new one gives them out at run time. IRQ_INTC_BASE + n stands for
 * input n of the chip's interrupt controller. It is far above any real number. platform_get_irq(), request_irq(),
 * free_irq(), enable_irq() and so on turn it into the real one, see ingenic_irq() in compat.h.
 */
#define INTC_NR_IRQS	64
#define IRQ_INTC_BASE	0x10000
#define IRQ_INTC_END	(IRQ_INTC_BASE + INTC_NR_IRQS - 1)
#define INTC_IRQ_BASE	IRQ_INTC_BASE
#define TCU_NR_IRQS	8

#endif
