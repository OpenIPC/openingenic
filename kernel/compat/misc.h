/* SPDX-License-Identifier: GPL-2.0 */
/* What the drivers in misc/ and samples/ need on a new kernel, besides compat.h. For timer channels see misc_tcu.h. */
#ifndef __INGENIC_COMPAT_MISC_H__
#define __INGENIC_COMPAT_MISC_H__

#include <linux/dmaengine.h>
#include <linux/gpio.h>
#include <linux/hardirq.h>
#include <linux/ioport.h>
#include <linux/of_address.h>
#include <linux/of_dma.h>
#include <linux/sched/clock.h>
#include <linux/spi/spi.h>
#include <linux/timer.h>
#include <soc/gpio.h>

/* ---- GPIO ---- */

/*
 * gpio_direction_output() sleeps now, and the motor drivers call it from the timer interrupt. There the registers are
 * written directly, which is all that the vendor kernel does, too.
 */
static inline int ingenic_gpio_direction_output(unsigned int gpio, int value)
{
	if (!gpio_is_valid(gpio))
		return -EINVAL;
	if (in_interrupt() || irqs_disabled())
		return jz_gpio_set_func(gpio, value ? GPIO_OUTPUT1 : GPIO_OUTPUT0);
	return gpio_direction_output(gpio, value);
}
#define gpio_direction_output ingenic_gpio_direction_output

static inline void ingenic_gpio_free(void *gpio)
{
	gpio_free((unsigned long)gpio);
}

static inline int devm_gpio_request(struct device *dev, unsigned int gpio, const char *label)
{
	int ret = gpio_request(gpio, label);

	return ret ?: devm_add_action_or_reset(dev, ingenic_gpio_free, (void *)(unsigned long)gpio);
}

struct gpio {
	unsigned int gpio;
	unsigned long flags;
	const char *label;
};

static inline void gpio_free_array(const struct gpio *array, size_t num)
{
	while (num--)
		gpio_free(array[num].gpio);
}

static inline int gpio_request_array(const struct gpio *array, size_t num)
{
	size_t i;
	int ret;

	for (i = 0; i < num; i++) {
		ret = gpio_request_one(array[i].gpio, array[i].flags, array[i].label);
		if (ret) {
			gpio_free_array(array, i);
			return ret;
		}
	}
	return 0;
}

/* ---- kernel timers ---- */

/* INGENIC_TIMER(f, struct s, t) makes the function f(unsigned long) usable for the timer t of a struct s */
#define INGENIC_TIMER(fn, type, member)						\
static void fn##_timer_list(struct timer_list *t)				\
{										\
	fn((unsigned long)container_of(t, type, member));			\
}
#define setup_timer(timer, fn, data) timer_setup(timer, fn##_timer_list, 0)
#define del_timer_sync timer_delete_sync

/* ---- register blocks ---- */

/* the kernel has its own drivers for some of the blocks: say so when one of them is in the way */
static inline struct resource *ingenic_request_mem_region(resource_size_t start, resource_size_t size, const char *name)
{
	struct resource *res = request_mem_region(start, size, name);

	if (!res)
		pr_err("%s: the registers at %pa belong to another driver, most likely the kernel's own: see /proc/iomem\n",
		       name, &start);
	return res;
}
#undef request_mem_region
#define request_mem_region ingenic_request_mem_region

/* ---- DMA ---- */

/* these chips have no memory that DMA cannot reach, and the kernel refuses GFP_DMA here */
static inline void *ingenic_misc_dma_alloc(struct device *dev, size_t size, dma_addr_t *handle, gfp_t gfp)
{
	return ingenic_dma_alloc_noncoherent(dev, size, handle, gfp & ~GFP_DMA);
}
#undef dma_alloc_noncoherent
#define dma_alloc_noncoherent ingenic_misc_dma_alloc

/*
 * A channel for a request number of the chip. The DMA driver only takes the number from a device tree node, so this is
 * one, just for the time of the call.
 */
static inline struct dma_chan *ingenic_dma_request_channel(u32 request)
{
	static const char * const pdma[] = { "ingenic,x1830-dma", "ingenic,a1-dma" };
	struct device_node *dma = NULL, *np;
	struct dma_chan *chan;
	struct property dmas, names;
	__be32 args[4];
	u32 cells = 0;
	int i;

	for (i = 0; i < ARRAY_SIZE(pdma) && !dma; i++)
		dma = of_find_compatible_node(NULL, NULL, pdma[i]);
	if (!dma || of_property_read_u32(dma, "#dma-cells", &cells) || cells < 2 || cells > 3) {
		of_node_put(dma);
		return NULL;
	}

	args[0] = cpu_to_be32(dma->phandle);
	args[1] = args[2] = cpu_to_be32(request);
	args[cells] = cpu_to_be32(-1);	/* any channel */
	dmas = (struct property) { .name = "dmas", .value = args, .length = (cells + 1) * 4, .next = &names };
	names = (struct property) { .name = "dma-names", .value = "dma", .length = sizeof("dma") };
	np = kzalloc(sizeof(*np), GFP_KERNEL);
	if (!np) {
		of_node_put(dma);
		return NULL;
	}
	np->full_name = "ingenic-dma-request";
	np->properties = &dmas;

	chan = of_dma_request_slave_channel(np, "dma");
	kfree(np);
	of_node_put(dma);
	return IS_ERR(chan) ? NULL : chan;
}

/* ---- SPI ---- */

/*
 * The vendor kernels number the SPI controllers as the chip does: 0 is SSI0. A new kernel gives out the numbers as the
 * drivers come, so look for the address. The result needs spi_master_put().
 */
#define spi_master spi_controller
#define spi_master_put spi_controller_put

static inline struct spi_controller *spi_busnum_to_master(unsigned int bus)
{
	static const char * const ssi[] = { "ingenic,x1000-spi", "ingenic,a1-spi" };
	struct spi_controller *ctlr = NULL;
	struct device_node *np;
	struct resource res;
	int i;

	for (i = 0; i < ARRAY_SIZE(ssi) && !ctlr; i++)
		for_each_compatible_node(np, NULL, ssi[i])
			if (!ctlr && !of_address_to_resource(np, 0, &res) && res.start == 0x10043000 + bus * 0x1000)
				ctlr = of_find_spi_controller_by_node(np);
	return ctlr;
}

#endif
