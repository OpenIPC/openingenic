/* SPDX-License-Identifier: GPL-2.0 */
/* Interrupt inputs of the T21, from the vendor kernel. See ingenic_irq() in compat.h. */
#ifndef __SOC_IRQ_H__
#define __SOC_IRQ_H__

#include <soc/intc.h>

#define IRQ_AIC0         (IRQ_INTC_BASE + 1)
#define IRQ_SYS_OST      (IRQ_INTC_BASE + 3)
#define IRQ_RISCV        (IRQ_INTC_BASE + 4)
#define IRQ_IPU          (IRQ_INTC_BASE + 6)
#define IRQ_SFC          (IRQ_INTC_BASE + 7)
#define IRQ_SSI1         (IRQ_INTC_BASE + 8)
#define IRQ_SSI0         (IRQ_INTC_BASE + 9)
#define IRQ_PDMA         (IRQ_INTC_BASE + 10)
#define IRQ_GPIO2        (IRQ_INTC_BASE + 15)
#define IRQ_GPIO1        (IRQ_INTC_BASE + 16)
#define IRQ_GPIO0        (IRQ_INTC_BASE + 17)
#define IRQ_SADC         (IRQ_INTC_BASE + 18)
#define IRQ_MSCALER      (IRQ_INTC_BASE + 19)
#define IRQ_LDC          (IRQ_INTC_BASE + 20)
#define IRQ_OTG          (IRQ_INTC_BASE + 21)
#define IRQ_HASH         (IRQ_INTC_BASE + 22)
#define IRQ_AES          (IRQ_INTC_BASE + 23)
#define IRQ_TCU2         (IRQ_INTC_BASE + 25)
#define IRQ_TCU1         (IRQ_INTC_BASE + 26)
#define IRQ_TCU0         (IRQ_INTC_BASE + 27)
#define IRQ_ISP          (IRQ_INTC_BASE + 29)
#define IRQ_VIC          (IRQ_INTC_BASE + 30)
#define IRQ_LCDC         (IRQ_INTC_BASE + 31)
#define IRQ_RTC          (IRQ_INTC_BASE + 32)
#define IRQ_NCU          (IRQ_INTC_BASE + 33)
#define IRQ_DTRNG        (IRQ_INTC_BASE + 34)
#define IRQ_MSC1         (IRQ_INTC_BASE + 36)
#define IRQ_MSC0         (IRQ_INTC_BASE + 37)
#define IRQ_HARB2        (IRQ_INTC_BASE + 44)
#define IRQ_CPM          (IRQ_INTC_BASE + 47)
#define IRQ_UART2        (IRQ_INTC_BASE + 49)
#define IRQ_UART1        (IRQ_INTC_BASE + 50)
#define IRQ_UART0        (IRQ_INTC_BASE + 51)
#define IRQ_DDR          (IRQ_INTC_BASE + 52)
#define IRQ_EFUSE        (IRQ_INTC_BASE + 54)
#define IRQ_GMAC         (IRQ_INTC_BASE + 55)
#define IRQ_I2C1         (IRQ_INTC_BASE + 59)
#define IRQ_I2C0         (IRQ_INTC_BASE + 60)
#define IRQ_PDMAM        (IRQ_INTC_BASE + 61)
#define IRQ_HELIX0       (IRQ_INTC_BASE + 62)

#endif
