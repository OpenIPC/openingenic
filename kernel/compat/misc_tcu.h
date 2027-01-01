/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The timer channels (TCU) as the vendor kernels offer them to drivers, for a new kernel. Include it after
 * linux/mfd/jz_tcu.h if the driver uses that one. If not, this brings the other interface, that of kernel 4.4.
 */
#ifndef __INGENIC_COMPAT_MISC_TCU_H__
#define __INGENIC_COMPAT_MISC_TCU_H__

#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/ioport.h>
#include <linux/mfd/core.h>
#include "misc.h"
#ifndef __JZ_TCU_H__
/* by its path: the kernel has a header of the same name now, for something else */
#include "include/linux/mfd/ingenic-tcu.h"
#endif

/*
 * The vendor kernel has a device for each channel, tcu_chn0 to tcu_chn7. A new kernel has none: the clocks and the
 * interrupts of the channels belong to the clock and the interrupt driver, and the PWM driver takes a channel when a
 * PWM is requested. So platform_driver_register() of a driver for such a channel makes the device here, and
 * platform_driver_unregister() takes it away again.
 */
static struct ingenic_tcu_device {
	struct platform_device *pdev;
	struct irq_domain *domain;
	struct resource *mem;
	struct clk *clk;
	void __iomem *base;
#ifdef __JZ_TCU_H__
	struct jz_tcu tcu;
	struct jz_tcu_chn chn;
#else
	struct ingenic_tcu_chn chn;
#endif
} ingenic_tcu[8];

#ifdef __JZ_TCU_H__
#define INGENIC_TCU_NAME "tcu_chn%d"

/* the pin of each PWM, as the board files of the vendor kernel have it */
static const int ingenic_pwm_gpio[8] = {
#if defined(CONFIG_SOC_T21)
	GPIO_PC(17), GPIO_PC(18), GPIO_PC(11), GPIO_PC(12), GPIO_PC(13), GPIO_PC(14), GPIO_PC(15), GPIO_PC(16),
#elif defined(CONFIG_SOC_T30)
	GPIO_PB(17), GPIO_PB(18), GPIO_PC(8), GPIO_PC(9), GPIO_PC(25), GPIO_PC(26), GPIO_PC(27), GPIO_PC(28),
#elif defined(CONFIG_SOC_T23) || defined(CONFIG_SOC_T31)
	GPIO_PB(17), GPIO_PB(18), GPIO_PB(27), GPIO_PB(28), GPIO_PC(17), GPIO_PC(18), GPIO_PC(19), GPIO_PC(20),
#else
	GPIO_PB(17), GPIO_PB(18), GPIO_PC(8), GPIO_PC(9), -1, -1, -1, -1,
#endif
};
#else
#define INGENIC_TCU_NAME "ingenic,tcu_chn%d"
#endif

/* offsets in the TCU */
#define INGENIC_TCU_TER		0x10
#define INGENIC_TCU_TESR	0x14
#define INGENIC_TCU_TECR	0x18
#define INGENIC_TCU_TSSR	0x2c
#define INGENIC_TCU_TFCR	0x28
#define INGENIC_TCU_TSCR	0x3c
#define INGENIC_TCU_TDFR(n)	(0x40 + (n) * 0x10)
#define INGENIC_TCU_TDHR(n)	(0x44 + (n) * 0x10)
#define INGENIC_TCU_TCNT(n)	(0x48 + (n) * 0x10)
#define INGENIC_TCU_TCSR(n)	(0x4c + (n) * 0x10)
#define INGENIC_TCU_TSTR	0xf0

/* bits of TCSR */
#define INGENIC_TCSR_EXT	BIT(2)
#define INGENIC_TCSR_PRESCALE	3
#define INGENIC_TCSR_PWM_IN	BIT(6)
#define INGENIC_TCSR_PWM_EN	BIT(7)
#define INGENIC_TCSR_PWM_HIGH	BIT(8)
#define INGENIC_TCSR_PWM_SD	BIT(9)
#define INGENIC_TCSR_CNT_CLRZ	BIT(10)
#define INGENIC_TCSR_BYPASS	BIT(11)

static inline u32 ingenic_tcu_read(int id, unsigned int reg)
{
	return readl(ingenic_tcu[id].base + reg);
}

static inline void ingenic_tcu_write(int id, unsigned int reg, u32 value)
{
	writel(value, ingenic_tcu[id].base + reg);
}

/* mode 2, channels 1 and 2, stops a little later */
static inline void ingenic_tcu_stop_counting(int id)
{
	int timeout = 5000;

	ingenic_tcu_write(id, INGENIC_TCU_TECR, BIT(id));
	if (id == 1 || id == 2)
		while (ingenic_tcu_read(id, INGENIC_TCU_TSTR) & BIT(id) && --timeout)
			cpu_relax();
}

/* the channel a driver is for, from its name or from one of its tables; -1: it is for something else */
static inline int ingenic_tcu_driver_id(const struct ingenic_platform_driver *drv)
{
	const char *names[] = {
		drv->driver.name,
		drv->id_table ? drv->id_table->name : NULL,
		drv->driver.of_match_table ? drv->driver.of_match_table->compatible : NULL,
	};
	const char *name;
	int i, id;

	for (i = 0; i < ARRAY_SIZE(names); i++) {
		name = names[i] ? strstr(names[i], "tcu_chn") : NULL;
		if (name && sscanf(name, "tcu_chn%d", &id) == 1 && id >= 0 && id < ARRAY_SIZE(ingenic_tcu))
			return id;
	}
	return -1;
}

static inline void ingenic_tcu_device_del(int id)
{
	struct ingenic_tcu_device *t = &ingenic_tcu[id];

	if (t->pdev)
		platform_device_unregister(t->pdev);
	t->pdev = NULL;
	if (!IS_ERR_OR_NULL(t->clk)) {
		/* back to what the clock driver knows: 24 MHz, not divided */
		ingenic_tcu_stop_counting(id);
		ingenic_tcu_write(id, INGENIC_TCU_TCSR(id), INGENIC_TCSR_EXT);
		clk_rate_exclusive_put(t->clk);
		clk_disable_unprepare(t->clk);
		clk_put(t->clk);
	}
	t->clk = NULL;
	if (t->base)
		iounmap(t->base);
	t->base = NULL;
	if (t->mem)
		release_mem_region(t->mem->start, resource_size(t->mem));
	t->mem = NULL;
}

static inline int ingenic_tcu_device_add(int id, const char *driver)
{
	struct ingenic_tcu_device *t = &ingenic_tcu[id];
	struct mfd_cell cell = { .id = id };
	struct of_phandle_args args;
	struct resource res, irq;
	struct device_node *np;
	char name[24];
	int ret;

	np = of_find_compatible_node(NULL, NULL, "ingenic,x1000-tcu");
	if (!np || of_address_to_resource(np, 0, &res)) {
		pr_err("%s: there is no timer block in the device tree\n", driver);
		of_node_put(np);
		return -ENODEV;
	}
	t->domain = irq_find_host(np);
	t->base = ioremap(res.start, resource_size(&res));
	args = (struct of_phandle_args) { .np = np, .args_count = 1, .args = { id } };
	t->clk = of_clk_get_from_provider(&args);
	of_node_put(np);
	if (!t->domain || !t->base || IS_ERR(t->clk)) {
		pr_err("%s: no clock or no interrupt for timer channel %d\n", driver, id);
		ret = -ENODEV;
		goto error_clk;
	}

	ret = -EBUSY;
	t->mem = __request_region(&iomem_resource, res.start + INGENIC_TCU_TDFR(id), 0x10, driver, 0);	/* without the message of misc.h */
	if (!t->mem) {
		pr_err("%s: another module has timer channel %d\n", driver, id);
		goto error_clk;
	}

	if (__clk_is_enabled(t->clk)) {
		pr_err("%s: the kernel has timer channel %d, most likely for PWM %d\n", driver, id, id);
		goto error_clk;
	}
	ret = clk_prepare_enable(t->clk);
	if (ret)
		goto error_clk;
	/* now the PWM driver gets an error when it wants to set the channel */
	clk_rate_exclusive_get(t->clk);

	ret = irq_create_mapping(t->domain, id);
	if (!ret) {
		ret = -ENXIO;
		goto error;
	}
	irq = DEFINE_RES_IRQ(ret);

#ifdef __JZ_TCU_H__
	spin_lock_init(&t->tcu.lock);
	t->tcu.iomem = t->base;
	t->chn = (struct jz_tcu_chn) {
		.index = id,
		.reg_base = INGENIC_TCU_TDFR(id),
		.tcu_mode = id == 1 || id == 2 ? TCU_MODE_2 : TCU_MODE_1,
		.gpio = ingenic_pwm_gpio[id],
		.tcu = &t->tcu,
	};
#else
	t->chn = (struct ingenic_tcu_chn) {
		.cib = { .id = id, .mode = id == 1 || id == 2 ? TCU_MODE2 : TCU_MODE1, .func = PWM_FUNC },
	};
#endif

	snprintf(name, sizeof(name), INGENIC_TCU_NAME, id);
	cell.name = name;
	cell.platform_data = &t->chn;
	ret = -ENOMEM;
	t->pdev = platform_device_alloc(name, id);
	if (!t->pdev)
		goto error;
	t->pdev->mfd_cell = kmemdup(&cell, sizeof(cell), GFP_KERNEL);
	if (!t->pdev->mfd_cell)
		goto error_pdev;
	t->pdev->mfd_cell->name = t->pdev->name;
	ret = platform_device_add_resources(t->pdev, &irq, 1);
	if (!ret)
		ret = device_set_driver_override(&t->pdev->dev, driver);
	if (!ret)
		ret = platform_device_add(t->pdev);
	if (!ret)
		return 0;

error_pdev:
	platform_device_put(t->pdev);
	t->pdev = NULL;
	goto error;
error_clk:
	if (!IS_ERR(t->clk))
		clk_put(t->clk);
	t->clk = NULL;
error:
	ingenic_tcu_device_del(id);
	return ret;
}

static inline void ingenic_tcu_driver_unregister(struct ingenic_platform_driver *drv)
{
	int id = ingenic_tcu_driver_id(drv);

	ingenic_platform_driver_unregister(drv);
	if (id >= 0)
		ingenic_tcu_device_del(id);
}
#undef platform_driver_unregister
#define platform_driver_unregister ingenic_tcu_driver_unregister

static inline int ingenic_tcu_driver_register(struct ingenic_platform_driver *drv)
{
	int id = ingenic_tcu_driver_id(drv);
	int ret;

	if (id >= 0) {
		ret = ingenic_tcu_device_add(id, drv->driver.name);
		if (ret)
			return ret;
	}
	ret = ingenic_platform_driver_register(drv);
	if (ret && id >= 0)
		ingenic_tcu_device_del(id);
	return ret;
}
#undef platform_driver_register
#define platform_driver_register ingenic_tcu_driver_register

/* Everything but the interrupt mask: that is the work of enable_irq() and disable_irq() now. */
static inline void ingenic_tcu_set_up(int id, int clk_src, int prescale, bool high, bool graceful, bool pwm,
				      bool bypass, bool pwm_in)
{
	ingenic_tcu_write(id, INGENIC_TCU_TFCR, BIT(id) | BIT(id + 16));
#ifdef CONFIG_SOC_T41
	/* this timer is another one: no PWM, always the external clock, and the gate has to be set up */
	ingenic_tcu_write(id, INGENIC_TCU_TCSR(id), INGENIC_TCSR_EXT | prescale << INGENIC_TCSR_PRESCALE |
			  BIT(11) | (prescale ? BIT(14) : 0) | BIT(16));
#else
	ingenic_tcu_write(id, INGENIC_TCU_TCSR(id), clk_src | prescale << INGENIC_TCSR_PRESCALE |
			  (high ? INGENIC_TCSR_PWM_HIGH : 0) | (graceful ? INGENIC_TCSR_PWM_SD : 0) |
			  (pwm ? INGENIC_TCSR_PWM_EN : 0) | (bypass ? INGENIC_TCSR_BYPASS : 0) |
			  (pwm_in ? INGENIC_TCSR_PWM_IN : 0));
#endif
}

#ifdef __JZ_TCU_H__

void jz_tcu_config_chn(struct jz_tcu_chn *chn)
{
	ingenic_tcu_set_up(chn->index, chn->clk_src, chn->prescale, chn->init_level,
			   chn->tcu_mode == TCU_MODE_1 && chn->shutdown_mode, chn->is_pwm, chn->pwm_bapass_mode,
			   chn->pwm_in);
}

#else

void tcu_start_counter(int id)
{
	ingenic_tcu_write(id, INGENIC_TCU_TSCR, BIT(id));
}

void tcu_stop_counter(int id)
{
	ingenic_tcu_write(id, INGENIC_TCU_TSSR, BIT(id));
}

void tcu_set_counter(int id, unsigned int val)
{
	ingenic_tcu_write(id, INGENIC_TCU_TCNT(id), val);
}

int tcu_get_counter(int id)
{
	return ingenic_tcu_read(id, INGENIC_TCU_TCNT(id));
}

void tcu_enable_counter(int id)
{
	ingenic_tcu_write(id, INGENIC_TCU_TESR, BIT(id));
}

void tcu_disable_counter(int id)
{
	ingenic_tcu_stop_counting(id);
}

void ingenic_tcu_set_period(int id, uint16_t period)
{
	ingenic_tcu_write(id, INGENIC_TCU_TDFR(id), period);
}

void ingenic_tcu_set_duty(int id, uint16_t duty)
{
	ingenic_tcu_write(id, INGENIC_TCU_TDHR(id), duty);
}

int ingenic_tcu_config(struct ingenic_tcu_chn *chn)
{
	int id = chn->cib.id;

	if (chn->cib.func != (chn->is_pwm ? PWM_FUNC : TRACKBALL_FUNC))
		return -1;
	tcu_start_counter(id);
	ingenic_tcu_set_up(id, chn->clk_src, chn->clk_div, chn->init_level,
			   chn->cib.mode == TCU_MODE1 && chn->shutdown_mode, chn->is_pwm, chn->pwm_bapass_mode,
			   chn->pwm_in_en);
	ingenic_tcu_set_period(id, chn->full_num);
	ingenic_tcu_set_duty(id, chn->half_num);
#ifndef CONFIG_SOC_T41
	if (chn->cib.mode == TCU_MODE2)
		ingenic_tcu_write(id, INGENIC_TCU_TCSR(id), ingenic_tcu_read(id, INGENIC_TCU_TCSR(id)) | INGENIC_TCSR_CNT_CLRZ);
#endif
	tcu_set_counter(id, 0);
	return 0;
}

int ingenic_tcu_counter_begin(struct ingenic_tcu_chn *chn)
{
	int id = chn->cib.id;

	if (chn->is_pwm && !IS_ENABLED(CONFIG_SOC_T41))
		ingenic_tcu_write(id, INGENIC_TCU_TCSR(id), ingenic_tcu_read(id, INGENIC_TCU_TCSR(id)) | INGENIC_TCSR_PWM_EN);
	tcu_enable_counter(id);
	return 0;
}

void ingenic_tcu_counter_stop(struct ingenic_tcu_chn *chn)
{
	int id = chn->cib.id;

	if (chn->is_pwm && !IS_ENABLED(CONFIG_SOC_T41))
		ingenic_tcu_write(id, INGENIC_TCU_TCSR(id), ingenic_tcu_read(id, INGENIC_TCU_TCSR(id)) & ~INGENIC_TCSR_PWM_EN);
	tcu_disable_counter(id);
}

void ingenic_tcu_channel_to_virq(struct ingenic_tcu_chn *chn)
{
	if (chn->irq_type & FULL_IRQ_MODE)
		chn->virq[0] = irq_create_mapping(ingenic_tcu[chn->cib.id].domain, chn->cib.id);
	if (chn->irq_type & HALF_IRQ_MODE)
		chn->virq[1] = irq_create_mapping(ingenic_tcu[chn->cib.id].domain, chn->cib.id + 16);
}

#endif

#endif
