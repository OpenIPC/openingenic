/*
 * The timer channel (TCU) as the sample motor drivers use it: one interrupt per period, 24 MHz clock divided by 64.
 * Kernel 3.10 has the jz_tcu driver, kernel 4.4 the ingenic-tcu driver with the channels in the device tree.
 *
 * This software is licensed under the terms of the GNU General Public
 * License version 2, as published by the Free Software Foundation, and
 * may be copied, distributed, and modified under those terms.
 */
#ifndef __MOTOR_TCU_H__
#define __MOTOR_TCU_H__

#include <linux/version.h>
#include <linux/platform_device.h>
#include <linux/mfd/core.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
#include <linux/of.h>
#include <linux/mfd/ingenic-tcu.h>
#define motor_tcu_chn	ingenic_tcu_chn
#else
#include <linux/mfd/jz_tcu.h>
#define motor_tcu_chn	jz_tcu_chn
#endif

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../compat/misc_tcu.h"
#endif

#define MOTOR_TCU_RATE	(24000000 / 64)

/* The channel that belongs to the platform device, NULL if there is none. */
static inline struct motor_tcu_chn *motor_tcu_get(struct platform_device *pdev)
{
	const struct mfd_cell *cell = mfd_get_cell(pdev);

	return cell ? (void *)cell->platform_data : NULL;
}

static inline void motor_tcu_set_period(struct motor_tcu_chn *tcu, unsigned int period)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
	ingenic_tcu_set_period(tcu->cib.id, period);
#else
	jz_tcu_set_period(tcu, period);
#endif
}

static inline void motor_tcu_clear_count(struct motor_tcu_chn *tcu)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
	tcu_set_counter(tcu->cib.id, 0);
#else
	jz_tcu_set_count(tcu, 0);
#endif
}

/* Set the channel up and give it its clock.  It does not count yet. */
static inline void motor_tcu_setup(struct motor_tcu_chn *tcu, unsigned int period)
{
	tcu->irq_type = FULL_IRQ_MODE;
	tcu->clk_src = TCU_CLKSRC_EXT;
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
	tcu->is_pwm = 0;
	tcu->cib.func = TRACKBALL_FUNC;
	tcu->clk_div = TCU_PRESCALE_64;
	ingenic_tcu_config(tcu);
	motor_tcu_set_period(tcu, period);
#else
	tcu->prescale = TCU_PRESCALE_64;
	jz_tcu_config_chn(tcu);
	motor_tcu_set_period(tcu, period);
	jz_tcu_start_counter(tcu);
#endif
}

static inline int motor_tcu_irq(struct platform_device *pdev, struct motor_tcu_chn *tcu)
{
	int irq;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
	ingenic_tcu_channel_to_virq(tcu);
	irq = tcu->virq[0];
#else
	irq = platform_get_irq(pdev, 0);
#endif
	if (irq == 0)
		irq = -ENXIO;
	return irq;
}

static inline void motor_tcu_enable(struct motor_tcu_chn *tcu)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
	ingenic_tcu_counter_begin(tcu);
#else
	jz_tcu_enable_counter(tcu);
#endif
}

static inline void motor_tcu_disable(struct motor_tcu_chn *tcu)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
	ingenic_tcu_counter_stop(tcu);
#else
	jz_tcu_disable_counter(tcu);
#endif
}

/* The opposite of motor_tcu_setup(). */
static inline void motor_tcu_shutdown(struct motor_tcu_chn *tcu)
{
	motor_tcu_disable(tcu);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
	tcu_stop_counter(tcu->cib.id);
#else
	jz_tcu_stop_counter(tcu);
#endif
}

#endif /* __MOTOR_TCU_H__ */
