/*
 * T40 ISP driver
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/irq.h>
#include <tx-isp-common.h>
#include "tx-isp-interrupt.h"

static void tx_isp_enable_irq(struct tx_isp_irq_device *irq_dev, int index)
{
	private_enable_irq(irq_dev->irq[index]);
}

static void tx_isp_disable_irq(struct tx_isp_irq_device *irq_dev, int index)
{
	private_disable_irq(irq_dev->irq[index]);
}

static irqreturn_t isp_irq_handle(int this_irq, void *dev)
{
	struct tx_isp_irq_device *irqdev = dev;
	struct tx_isp_subdev *sd = irqdev_to_subdev(irqdev);
	struct tx_isp_module *module = &sd->module;
	struct tx_isp_module *submodule = NULL;
	int index = 0;
	irqreturn_t ret = IRQ_HANDLED;
	irqreturn_t retval = IRQ_HANDLED;

	/* call irq server of this module */
	ret = tx_isp_subdev_call(sd, core, interrupt_service_routine, this_irq, NULL);
	if(ret == IRQ_WAKE_THREAD)
		retval = IRQ_WAKE_THREAD;

	/* call irq server of subdev */
	while(index < TX_ISP_ENTITY_ENUM_MAX_DEPTH){
		if(module->submods[index]){
			submodule = module->submods[index];
			ret = tx_isp_subdev_call(module_to_subdev(submodule), core,
					interrupt_service_routine, this_irq, NULL);
			if(ret == IRQ_WAKE_THREAD)
				retval = IRQ_WAKE_THREAD;
		}
		index++;
	}
	return retval;
}

static irqreturn_t isp_irq_thread_handle(int this_irq, void *dev)
{
	struct tx_isp_irq_device *irqdev = dev;
	struct tx_isp_subdev *sd = irqdev_to_subdev(irqdev);
	struct tx_isp_module *module = &sd->module;
	struct tx_isp_module *submodule = NULL;
	int index = 0;
	/* call irq server of this module */
	tx_isp_subdev_call(sd, core, interrupt_service_thread, NULL);

	/* call irq server of subdev */
	while(index < TX_ISP_ENTITY_ENUM_MAX_DEPTH){
		if(module->submods[index]){
			submodule = module->submods[index];
			tx_isp_subdev_call(module_to_subdev(submodule), core,
					interrupt_service_thread, NULL);
		}
		index++;
	}
	return IRQ_HANDLED;
}

/* the device may have several interrupts, all with the same handler */
int tx_isp_request_irq(struct platform_device *pdev, struct tx_isp_irq_device *irqdev)
{
	int i, irq, ret;

	if(!pdev || !irqdev){
		ISP_ERROR("%s[%d] the parameters are invalid!\n",__func__,__LINE__);
		return -EINVAL;
	}

	for (i = 0; i < ARRAY_SIZE(irqdev->irq); i++) {
		irq = private_platform_get_irq(pdev, i);
		if (irq < 0)
			break;

		/*
		 * Off until the stream starts: the unit may still have an interrupt of
		 * the time before the module was unloaded, and no handler can clear it
		 * before the probe is through.  That was a loop for ever.
		 */
		irq_set_status_flags(irq, IRQ_NOAUTOEN);
		private_spin_lock_init(&irqdev->slock[i]);
		irqdev->enable_irq = tx_isp_enable_irq;
		irqdev->disable_irq = tx_isp_disable_irq;
		ret = private_request_threaded_irq(irq, isp_irq_handle, isp_irq_thread_handle,
						   IRQF_ONESHOT, pdev->name, irqdev);
		irq_clear_status_flags(irq, IRQ_NOAUTOEN);	/* not for the next user of the line */
		if (ret) {
			ISP_ERROR("%s[%d] Failed to request irq(%d).\n", __func__,__LINE__, irq);
			irqdev->irq[i] = 0;
			irqdev->irq_num = i;
			tx_isp_free_irq(irqdev);
			return -EINTR;
		}
		irqdev->irq[i] = irq;
		irqdev->irq_enabled[i] = 0;
	}
	irqdev->irq_num = i;
	return 0;
}

/* those that are disabled now, too: their handler goes away with the module */
void tx_isp_free_irq(struct tx_isp_irq_device *irqdev)
{
	int i;

	if (!irqdev)
		return;
	for (i = 0; i < irqdev->irq_num; i++) {
		if (irqdev->irq[i])
			private_free_irq(irqdev->irq[i], irqdev);
		irqdev->irq[i] = 0;
		irqdev->irq_enabled[i] = 0;
	}
}
