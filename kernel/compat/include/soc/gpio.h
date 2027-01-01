/* SPDX-License-Identifier: GPL-2.0 */
/* Pin functions by port and bit mask, as in the vendor kernel: some modules set pins that way at run time. */
#ifndef __SOC_GPIO_H__
#define __SOC_GPIO_H__

#include <linux/bits.h>
#include <linux/gpio.h>
#include <linux/io.h>

#define GPIO_PA(n)	(0 * 32 + (n))
#define GPIO_PB(n)	(1 * 32 + (n))
#define GPIO_PC(n)	(2 * 32 + (n))
#define GPIO_PD(n)	(3 * 32 + (n))
#define GPIO_PE(n)	(4 * 32 + (n))
#define GPIO_PF(n)	(5 * 32 + (n))

#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
#define INGENIC_GPIO_FUNC	0x10	/* the value sets the function; without it only the pull resistor */
#else
#define INGENIC_GPIO_FUNC	0
#endif

/* bits 3 to 0 are interrupt, mask, pattern 1 and pattern 0 */
enum gpio_function {
	GPIO_FUNC_0	= INGENIC_GPIO_FUNC + 0x0,
	GPIO_FUNC_1	= INGENIC_GPIO_FUNC + 0x1,
	GPIO_FUNC_2	= INGENIC_GPIO_FUNC + 0x2,
	GPIO_FUNC_3	= INGENIC_GPIO_FUNC + 0x3,
	GPIO_OUTPUT0	= INGENIC_GPIO_FUNC + 0x4,
	GPIO_OUTPUT1	= INGENIC_GPIO_FUNC + 0x5,
	GPIO_INPUT	= INGENIC_GPIO_FUNC + 0x6,
	GPIO_INT_LO	= INGENIC_GPIO_FUNC + 0x8,
	GPIO_INT_HI	= INGENIC_GPIO_FUNC + 0x9,
	GPIO_INT_FE	= INGENIC_GPIO_FUNC + 0xa,
	GPIO_INT_RE	= INGENIC_GPIO_FUNC + 0xb,
#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
	GPIO_PULL_HIZ	= 0x80,
	GPIO_PULL_UP	= 0xa0,
	GPIO_PULL_DOWN	= 0xc0,
#elif defined(CONFIG_SOC_T10) || defined(CONFIG_SOC_T20)
	GPIO_INPUT_PULL	= 0x16,
#else
	GPIO_PULL_HIZ	= 0x80,
	GPIO_PULL_UP	= 0x90,
	GPIO_PULL_DOWN	= 0xa0,
#endif
};

enum gpio_port {
	GPIO_PORT_A, GPIO_PORT_B, GPIO_PORT_C, GPIO_PORT_D, GPIO_PORT_E, GPIO_PORT_F,
	GPIO_NR_PORTS,
};

#if defined(CONFIG_SOC_T10) || defined(CONFIG_SOC_T20)
#define INGENIC_GPIO_STRIDE	0x100
#else
#define INGENIC_GPIO_STRIDE	0x1000
#endif

static inline void __iomem *ingenic_gpio_reg(int port, unsigned int reg)
{
	return (void __iomem *)CKSEG1ADDR(0x10010000 + port * INGENIC_GPIO_STRIDE + reg);
}

/* every register has a write-one-to-set copy at +4 and a write-one-to-clear copy at +8 */
static inline void ingenic_gpio_bits(int port, unsigned int reg, unsigned long pins, bool set)
{
	writel(pins, ingenic_gpio_reg(port, reg + (set ? 4 : 8)));
}

enum ingenic_pull { INGENIC_PULL_NONE, INGENIC_PULL_UP, INGENIC_PULL_DOWN };

static inline void ingenic_gpio_pull(int port, unsigned long pins, enum ingenic_pull pull)
{
#if defined(CONFIG_SOC_T10) || defined(CONFIG_SOC_T20)
	ingenic_gpio_bits(port, 0x60, pins, pull == INGENIC_PULL_NONE);
#elif defined(CONFIG_SOC_T21) || defined(CONFIG_SOC_T30)
	/* two bits a pin: 1 up, 2 down */
	int i;

	for (i = 0; i < 32; i++) {
		unsigned int reg = i < 16 ? 0x110 : 0x120, shift = i % 16 * 2;

		if (!(pins & BIT(i)))
			continue;
		ingenic_gpio_bits(port, reg, 3 << shift, false);
		if (pull != INGENIC_PULL_NONE)
			ingenic_gpio_bits(port, reg, pull << shift, true);
	}
#else
	ingenic_gpio_bits(port, 0x110, pins, pull == INGENIC_PULL_UP);
	ingenic_gpio_bits(port, 0x120, pins, pull == INGENIC_PULL_DOWN);
#endif
}

static inline int jzgpio_set_func(enum gpio_port port, enum gpio_function func, unsigned long pins)
{
	if (port >= GPIO_NR_PORTS)
		return -EINVAL;

#if defined(CONFIG_SOC_T10) || defined(CONFIG_SOC_T20)
	/* here the vendor kernel always sets the resistor too: bit 4 turns it off */
	ingenic_gpio_pull(port, pins, func & 0x10 ? INGENIC_PULL_NONE : INGENIC_PULL_UP);
#else
	if (func & 0x80) {
		ingenic_gpio_pull(port, pins, func == GPIO_PULL_UP ? INGENIC_PULL_UP :
				  func == GPIO_PULL_DOWN ? INGENIC_PULL_DOWN : INGENIC_PULL_NONE);
		return 0;
	}
#endif
	ingenic_gpio_bits(port, 0x10, pins, func & 0x8);
	ingenic_gpio_bits(port, 0x20, pins, func & 0x4);
	ingenic_gpio_bits(port, 0x30, pins, func & 0x2);
	ingenic_gpio_bits(port, 0x40, pins, func & 0x1);
	return 0;
}

static inline int jz_gpio_set_func(int gpio, enum gpio_function func)
{
	return jzgpio_set_func(gpio / 32, func, BIT(gpio % 32));
}

static inline int jzgpio_ctrl_pull(enum gpio_port port, int enable_pull, unsigned long pins)
{
	if (port >= GPIO_NR_PORTS)
		return -EINVAL;
	/* to turn it on is not done on these chips in the vendor kernel either: it does not say which one */
#if defined(CONFIG_SOC_T10) || defined(CONFIG_SOC_T20)
	ingenic_gpio_bits(port, 0x60, pins, enable_pull);
#else
	if (!enable_pull)
		ingenic_gpio_pull(port, pins, INGENIC_PULL_NONE);
#endif
	return 0;
}

#endif
