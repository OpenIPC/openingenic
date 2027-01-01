/* SPDX-License-Identifier: GPL-2.0 */
/* Interrupt inputs of the T40, from the vendor kernel: IRQ_INTC_BASE + n is the number for the C code. */
#ifndef __T40_IRQ_H__
#define __T40_IRQ_H__

#include <soc/intc.h>

#define IRQ_AIC0         1
#define IRQ_SYS_LEP      2
#define IRQ_MIPI_DSI     3
#define IRQ_MIPI_RX_4L   4
#define IRQ_MIPI_RX_2L   5
#define IRQ_IPU          6
#define IRQ_SFC          7
#define IRQ_SSI1         8
#define IRQ_SSI0         9
#define IRQ_PDMA         10
#define IRQ_SSISLV       11
#define IRQ_DMIC         12
#define IRQ_GPIO3        14
#define IRQ_GPIO2        15
#define IRQ_GPIO1        16
#define IRQ_GPIO0        17
#define IRQ_SADC         18
#define IRQ_LCD          20
#define IRQ_OTG          21
#define IRQ_HASH         22
#define IRQ_AES          23
#define IRQ_RSA          24
#define IRQ_TCU2         25
#define IRQ_TCU1         26
#define IRQ_TCU0         27
#define IRQ_S2_VIC       28
#define IRQ_S1_VIC       29
#define IRQ_S0_VIC       30
#define IRQ_ISP          31
#define IRQ_DTRNG        34
#define IRQ_MSC1         36
#define IRQ_MSC0         37
#define IRQ_BSCALER1     39
#define IRQ_BSCALER0     40
#define IRQ_DDR_DWU      41
#define IRQ_DRAW_BOX     42
#define IRQ_VO           43
#define IRQ_HARB2        44
#define IRQ_I2D          45
#define IRQ_CPM          47
#define IRQ_UART3        48
#define IRQ_UART2        49
#define IRQ_UART1        50
#define IRQ_UART0        51
#define IRQ_DDR          52
#define IRQ_MON          53
#define IRQ_EFUSE        54
#define IRQ_GMAC0        55
#define IRQ_I2C3         57
#define IRQ_I2C2         58
#define IRQ_I2C1         59
#define IRQ_I2C0         60
#define IRQ_PDMAM        61
#define IRQ_EL150        62
#define IRQ_RADIX        63

#endif
