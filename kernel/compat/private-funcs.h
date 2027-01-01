/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The vendor kernels for T21, T23, T30 and T31 give the ISP driver a table of kernel functions,
 * get_driver_common_interfaces(). Here the module makes the table itself, where it asks for it. The structure is in the
 * txx-funcs.h of each ISP driver.
 */
#ifndef __COMPAT_PRIVATE_FUNCS_H__
#define __COMPAT_PRIVATE_FUNCS_H__

#include <linux/completion.h>
#include <linux/kmod.h>
#include <linux/kthread.h>
#include <linux/mutex.h>
#include <linux/net.h>
#include <linux/netlink.h>
#include <linux/sched/clock.h>
#include <linux/wait.h>
#include <net/net_namespace.h>
#include <net/netlink.h>
#include <jz_proc.h>

static inline struct resource *ingenic_pf_request_mem_region(resource_size_t start, resource_size_t n, const char *name)
{
	return request_mem_region(start, n, name);
}

static inline void ingenic_pf_release_mem_region(resource_size_t start, resource_size_t n)
{
	release_mem_region(start, n);
}

static inline void __iomem *ingenic_pf_ioremap(phys_addr_t offset, unsigned long size)
{
	return ioremap(offset, size);
}

static inline void ingenic_pf_spin_lock_irqsave(spinlock_t *lock, unsigned long *flags)
{
	spin_lock_irqsave(lock, *flags);
}

static inline void ingenic_pf_spin_lock_init(spinlock_t *lock)
{
	spin_lock_init(lock);
}

static inline void ingenic_pf_raw_mutex_init(struct mutex *lock, const char *name, struct lock_class_key *key)
{
	mutex_init(lock);
}

static inline __printf(2, 3) int ingenic_pf_request_module(bool wait, const char *fmt, ...)
{
	struct va_format vaf;
	va_list args;
	int ret;

	va_start(args, fmt);
	vaf.fmt = fmt;
	vaf.va = &args;
	ret = request_module("%pV", &vaf);
	va_end(args);
	return ret;
}

static inline int ingenic_pf_wait_event_interruptible(wait_queue_head_t *q, int (*state)(void *), void *data)
{
	return wait_event_interruptible(*q, state(data));
}

static inline void ingenic_pf_wake_up_all(wait_queue_head_t *q)
{
	wake_up_all(q);
}

static inline void ingenic_pf_wake_up(wait_queue_head_t *q)
{
	wake_up(q);
}

static inline void ingenic_pf_init_waitqueue_head(wait_queue_head_t *q)
{
	init_waitqueue_head(q);
}

static inline void ingenic_pf_init_completion(struct completion *x)
{
	init_completion(x);
}

static inline struct task_struct *ingenic_pf_kthread_run(int (*fn)(void *data), void *data, const char name[])
{
	return kthread_run(fn, data, "%s", name);
}

static inline void *ingenic_pf_kmalloc(size_t s, gfp_t gfp)
{
	return kmalloc(s, gfp);
}

static inline void ingenic_pf_kfree(void *p)
{
	kfree(p);
}

static inline long ingenic_pf_copy_from_user(void *to, const void __user *from, long size)
{
	return copy_from_user(to, from, size);
}

static inline long ingenic_pf_copy_to_user(void __user *to, const void *from, long size)
{
	return copy_to_user(to, from, size);
}

static inline struct sock *ingenic_pf_netlink_kernel_create(struct net *net, int unit, struct netlink_kernel_cfg *cfg)
{
	return netlink_kernel_create(net, unit, cfg);
}

static inline struct net *ingenic_pf_get_init_net(void)
{
	return &init_net;
}

static inline void ingenic_pf_mutex_init(struct mutex *lock)
{
	mutex_init(lock);
}

static inline int ingenic_pf_request_module_s(bool wait, const char *fmt, char *s)
{
	return request_module(fmt, s);
}

/* "ispmem=" of the vendor's command line; the modules fall back to rmem= */
static inline void ingenic_pf_get_isp_priv_mem(unsigned int *phyaddr, unsigned int *size)
{
	*phyaddr = 0;
	*size = 0;
}

/* T21, T23, T30 and T31 name the members in their own ways: P is the prefix of the first half, Q of the second */
#define INGENIC_PF_COMMON(P, Q)								\
	.flags_0 = (unsigned int)printk,						\
	.P##platform_driver_register = platform_driver_register,			\
	.P##platform_driver_unregister = platform_driver_unregister,			\
	.P##platform_set_drvdata = platform_set_drvdata,				\
	.P##platform_get_drvdata = platform_get_drvdata,				\
	.P##platform_device_register = platform_device_register,			\
	.P##platform_device_unregister = platform_device_unregister,			\
	.P##platform_get_resource = platform_get_resource,				\
	.P##dev_set_drvdata = dev_set_drvdata,						\
	.P##dev_get_drvdata = dev_get_drvdata,						\
	.P##platform_get_irq = platform_get_irq,					\
	.P##iounmap = iounmap,								\
	.P##request_threaded_irq = request_threaded_irq,				\
	.P##enable_irq = enable_irq,							\
	.P##disable_irq = disable_irq,							\
	.P##free_irq = free_irq,							\
	.P##spin_unlock_irqrestore = spin_unlock_irqrestore,				\
	.P##mutex_lock = mutex_lock,							\
	.P##mutex_unlock = mutex_unlock,						\
	.P##clk_get = clk_get,								\
	.P##clk_enable = clk_enable,							\
	.P##clk_is_enabled = clk_is_enabled,						\
	.P##clk_disable = clk_disable,							\
	.P##clk_get_rate = clk_get_rate,						\
	.P##clk_put = clk_put,								\
	.P##clk_set_rate = clk_set_rate,						\
	.P##i2c_get_adapter = i2c_get_adapter,						\
	.P##i2c_put_adapter = i2c_put_adapter,						\
	.P##i2c_transfer = i2c_transfer,						\
	.P##i2c_register_driver = i2c_register_driver,					\
	.P##i2c_del_driver = i2c_del_driver,						\
	.P##i2c_new_device = i2c_new_device,						\
	.P##i2c_get_clientdata = i2c_get_clientdata,					\
	.P##i2c_set_clientdata = i2c_set_clientdata,					\
	.P##i2c_unregister_device = i2c_unregister_device,				\
	.P##gpio_request = gpio_request,						\
	.P##gpio_free = gpio_free,							\
	.P##gpio_direction_output = gpio_direction_output,				\
	.P##gpio_direction_input = gpio_direction_input,				\
	.P##gpio_set_debounce = gpio_set_debounce,					\
	.P##jzgpio_set_func = jzgpio_set_func,						\
	.P##jzgpio_ctrl_pull = jzgpio_ctrl_pull,					\
	.P##msleep = msleep,								\
	.P##capable = capable,								\
	.P##sched_clock = sched_clock,							\
	.P##try_module_get = try_module_get,						\
	.P##module_put = module_put,							\
	.Q##init_completion = ingenic_pf_init_completion,				\
	.Q##complete = complete,							\
	.Q##wait_for_completion_interruptible = wait_for_completion_interruptible,	\
	.Q##misc_register = misc_register,						\
	.Q##misc_deregister = misc_deregister,						\
	.Q##proc_create_data = proc_create_data,					\
	.Q##seq_read = seq_read,							\
	.Q##seq_lseek = seq_lseek,							\
	.Q##single_release = single_release,						\
	.Q##single_open_size = single_open_size,					\
	.Q##jz_proc_mkdir = jz_proc_mkdir,						\
	.get_isp_priv_mem = ingenic_pf_get_isp_priv_mem,				\
	.flags_1 = (unsigned int)printk

/* R is tx_ on T30 */
#define INGENIC_PF_LOCK(R)								\
	.R##request_mem_region = ingenic_pf_request_mem_region,				\
	.R##release_mem_region = ingenic_pf_release_mem_region,				\
	.R##ioremap = ingenic_pf_ioremap,						\
	.R##spin_lock_irqsave = ingenic_pf_spin_lock_irqsave,				\
	.R##spin_lock_init = ingenic_pf_spin_lock_init

/* only in the tables of T23 and T31 */
#define INGENIC_PF_MORE									\
	.priv_raw_mutex_init = ingenic_pf_raw_mutex_init,				\
	.priv_request_module = ingenic_pf_request_module,				\
	.priv_wait_event_interruptible = ingenic_pf_wait_event_interruptible,		\
	.priv_wake_up_all = ingenic_pf_wake_up_all,					\
	.priv_wake_up = ingenic_pf_wake_up,						\
	.priv_init_waitqueue_head = ingenic_pf_init_waitqueue_head,			\
	.priv_wait_for_completion_timeout = wait_for_completion_timeout,		\
	.priv_proc_remove = proc_remove,						\
	.priv_seq_printf = seq_printf,							\
	.priv_simple_strtoull = simple_strtoull,					\
	.priv_kthread_should_stop = kthread_should_stop,				\
	.priv_kthread_run = ingenic_pf_kthread_run,					\
	.priv_kthread_stop = kthread_stop,						\
	.priv_kmalloc = ingenic_pf_kmalloc,						\
	.priv_kfree = ingenic_pf_kfree,							\
	.priv_copy_from_user = ingenic_pf_copy_from_user,				\
	.priv_copy_to_user = ingenic_pf_copy_to_user,					\
	.priv_nlmsg_new = nlmsg_new,							\
	.priv_nlmsg_put = nlmsg_put,							\
	.priv_netlink_unicast = netlink_unicast,					\
	.priv_netlink_kernel_create = ingenic_pf_netlink_kernel_create,			\
	.priv_sock_release = sock_release,						\
	.priv_filp_open = filp_open,							\
	.priv_filp_close = filp_close,							\
	.priv_vfs_read = vfs_read,							\
	.priv_vfs_write = vfs_write,							\
	.priv_vfs_llseek = vfs_llseek,							\
	.priv_get_fs = get_fs,								\
	.priv_set_fs = set_fs,								\
	.priv_dma_cache_sync = dma_cache_sync,						\
	.priv_getrawmonotonic = getrawmonotonic,					\
	.priv_get_init_net = ingenic_pf_get_init_net

/* only in the tables of T21 and T30 */
#define INGENIC_PF_TX									\
	.tx_mutex_init = ingenic_pf_mutex_init,						\
	.tx_request_module = ingenic_pf_request_module_s

#if defined(CONFIG_SOC_T21)
#define INGENIC_PF_TABLE	INGENIC_PF_COMMON(priv_, priv_), INGENIC_PF_LOCK(priv_), INGENIC_PF_TX
#elif defined(CONFIG_SOC_T30)
#define INGENIC_PF_TABLE	INGENIC_PF_COMMON(, ), INGENIC_PF_LOCK(tx_), INGENIC_PF_TX
#elif defined(CONFIG_SOC_T23) || defined(CONFIG_SOC_T31)
#define INGENIC_PF_TABLE	INGENIC_PF_COMMON(, priv_), INGENIC_PF_LOCK(priv_), INGENIC_PF_MORE
#endif

#define get_driver_common_interfaces()	({						\
	static struct jz_driver_common_interfaces __table = { INGENIC_PF_TABLE };	\
	(void *)&__table; })

#endif
