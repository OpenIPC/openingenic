/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The modules are written for the vendor kernels 3.10 and 4.4. This file lets the same source build for a new one. The
 * compiler reads it before each file, and only when the kernel is new, see compat/Kbuild. So it never touches a build
 * for a vendor kernel.
 *
 * A name that changed its meaning is replaced with a plain macro ("#define clk_enable ingenic_clk_enable"): then it
 * works in calls, in tables of functions, and for a structure member of the same name. All the kernel headers that
 * declare such a name have to be included here, before the macro.
 */
#ifndef __INGENIC_COMPAT_H__
#define __INGENIC_COMPAT_H__

#ifndef __ASSEMBLY__

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/namei.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/i2c.h>
#ifdef CONFIG_INGENIC_CAMERA
#include <linux/ingenic-camera.h>
#endif
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/irqdomain.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/timekeeping.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>
#include <linux/vmalloc.h>

#include "v4l2-mbus.h"

/* printk is a macro now; the ISP drivers take the address of the function to check a table */
int (printk)(const char *fmt, ...) __asm__("_printk");

/* ---- interrupts ---- */

/* turns IRQ_INTC_BASE + n of soc/intc.h, input n of the chip's interrupt controller, into an interrupt number */
#include <soc/intc.h>

static inline unsigned int ingenic_hwirq(unsigned int hwirq)
{
	static const char * const intc[] = { "ingenic,jz4780-intc", "ingenic,a1-intc" };
	struct irq_domain *domain = NULL;
	struct device_node *np;
	int i;

	for (i = 0; i < ARRAY_SIZE(intc) && !domain; i++) {
		np = of_find_compatible_node(NULL, NULL, intc[i]);
		if (np)
			domain = irq_find_host(np);
		of_node_put(np);
	}
	return domain ? irq_create_mapping(domain, hwirq) : 0;
}

static inline unsigned int ingenic_irq(unsigned int irq)
{
	return irq >= IRQ_INTC_BASE && irq <= IRQ_INTC_END ? ingenic_hwirq(irq - IRQ_INTC_BASE) : irq;
}

static inline int ingenic_platform_get_irq(struct platform_device *pdev, unsigned int num)
{
	int irq = platform_get_irq_optional(pdev, num);

	if (irq < IRQ_INTC_BASE)
		return irq;
	return ingenic_irq(irq) ?: -ENXIO;
}
#define platform_get_irq ingenic_platform_get_irq

static inline int ingenic_request_threaded_irq(unsigned int irq, irq_handler_t handler, irq_handler_t thread_fn,
					       unsigned long flags, const char *name, void *dev)
{
	return request_threaded_irq(ingenic_irq(irq), handler, thread_fn, flags, name, dev);
}
#define request_threaded_irq ingenic_request_threaded_irq

static inline int ingenic_request_irq(unsigned int irq, irq_handler_t handler, unsigned long flags, const char *name,
				      void *dev)
{
	return request_irq(ingenic_irq(irq), handler, flags, name, dev);
}
#define request_irq ingenic_request_irq

static inline int ingenic_devm_request_irq(struct device *dev, unsigned int irq, irq_handler_t handler,
					   unsigned long flags, const char *name, void *dev_id)
{
	return devm_request_irq(dev, ingenic_irq(irq), handler, flags, name, dev_id);
}
#define devm_request_irq ingenic_devm_request_irq

static inline void ingenic_devm_free_irq(struct device *dev, unsigned int irq, void *dev_id)
{
	devm_free_irq(dev, ingenic_irq(irq), dev_id);
}
#define devm_free_irq ingenic_devm_free_irq

static inline void ingenic_free_irq(unsigned int irq, void *dev)
{
	free_irq(ingenic_irq(irq), dev);
}
#define free_irq ingenic_free_irq

static inline void ingenic_enable_irq(unsigned int irq)
{
	enable_irq(ingenic_irq(irq));
}
#define enable_irq ingenic_enable_irq

static inline void ingenic_disable_irq(unsigned int irq)
{
	disable_irq(ingenic_irq(irq));
}
#define disable_irq ingenic_disable_irq

static inline void ingenic_disable_irq_nosync(unsigned int irq)
{
	disable_irq_nosync(ingenic_irq(irq));
}
#define disable_irq_nosync ingenic_disable_irq_nosync

#define IRQF_DISABLED 0

/* ---- clocks ---- */

/* the vendor's clk_enable() needs no clk_prepare() before it */
static inline int ingenic_clk_enable(struct clk *clk)
{
	return clk_prepare_enable(clk);
}
#define clk_enable ingenic_clk_enable

static inline void ingenic_clk_disable(struct clk *clk)
{
	clk_disable_unprepare(clk);
}
#define clk_disable ingenic_clk_disable

static inline int clk_is_enabled(struct clk *clk)
{
	return __clk_is_enabled(clk);
}

/*
 * The vendor kernels for T40 and T41 have one clock each for the gate, the divider and the parent switch of a block:
 * gate_isp, div_isp, mux_isp. Here these are one clock, isp. Some have another name in "cgu_".
 */
static inline const char *ingenic_clk_name(const char *id)
{
#if defined(CONFIG_SOC_T40) || defined(CONFIG_SOC_T41)
	static const char * const prefix[] = { "gate_", "div_", "mux_", "cgu_", "ce_" };
	static const char * const other[][2] = { { "ispm", "isp" }, { "cim", "cim0" } };
	size_t n;
	int i;

	for (i = 0; id && i < ARRAY_SIZE(prefix); i++) {
		n = strlen(prefix[i]);
		if (strncmp(id, prefix[i], n))
			continue;
		id += n;
		for (i = 0; i < ARRAY_SIZE(other); i++)
			if (!strcmp(id, other[i][0]))
				return other[i][1];
		return id;
	}
#endif
	return id;
}

static inline struct clk *ingenic_clk_get(struct device *dev, const char *id)
{
	struct clk *clk = clk_get(dev, id);

	return clk == ERR_PTR(-ENOENT) ? clk_get(dev, ingenic_clk_name(id)) : clk;
}
#define clk_get ingenic_clk_get

static inline struct clk *ingenic_devm_clk_get(struct device *dev, const char *id)
{
	struct clk *clk = devm_clk_get(dev, id);

	return clk == ERR_PTR(-ENOENT) ? devm_clk_get(dev, ingenic_clk_name(id)) : clk;
}
#define devm_clk_get ingenic_devm_clk_get

/* ---- drivers: probe with the id, remove with a result ---- */

struct ingenic_i2c_driver {
	int (*probe)(struct i2c_client *client, const struct i2c_device_id *id);
	int (*remove)(struct i2c_client *client);
	void (*shutdown)(struct i2c_client *client);
	struct device_driver driver;
	const struct i2c_device_id *id_table;
	struct i2c_driver real;
};

static inline struct ingenic_i2c_driver *ingenic_to_i2c_driver(struct i2c_client *client)
{
	return container_of(to_i2c_driver(client->dev.driver), struct ingenic_i2c_driver, real);
}

static inline int ingenic_i2c_probe(struct i2c_client *client)
{
	struct ingenic_i2c_driver *drv = ingenic_to_i2c_driver(client);

	return drv->probe(client, i2c_client_get_device_id(client));
}

static inline void ingenic_i2c_remove(struct i2c_client *client)
{
	struct ingenic_i2c_driver *drv = ingenic_to_i2c_driver(client);

	if (drv->remove)
		drv->remove(client);
}

static inline int ingenic_i2c_register_driver(struct module *owner, struct ingenic_i2c_driver *drv)
{
	drv->real = (struct i2c_driver) {
		.probe = ingenic_i2c_probe,
		.remove = ingenic_i2c_remove,
		.shutdown = drv->shutdown,
		.driver = drv->driver,
		.id_table = drv->id_table,
	};
	return i2c_register_driver(owner, &drv->real);
}

static inline void ingenic_i2c_del_driver(struct ingenic_i2c_driver *drv)
{
	i2c_del_driver(&drv->real);
}

static inline struct i2c_client *ingenic_i2c_new_device(struct i2c_adapter *adap, struct i2c_board_info const *info)
{
	struct i2c_client *client = i2c_new_client_device(adap, info);

	return IS_ERR(client) ? NULL : client;
}

#define i2c_driver ingenic_i2c_driver
#define i2c_register_driver ingenic_i2c_register_driver
#define i2c_del_driver ingenic_i2c_del_driver
#define i2c_new_device ingenic_i2c_new_device

struct ingenic_platform_driver {
	int (*probe)(struct platform_device *pdev);
	int (*remove)(struct platform_device *pdev);
	void (*shutdown)(struct platform_device *pdev);
	int (*suspend)(struct platform_device *pdev, pm_message_t state);
	int (*resume)(struct platform_device *pdev);
	struct device_driver driver;
	const struct platform_device_id *id_table;
	struct platform_driver real;
};

static inline void ingenic_platform_remove(struct platform_device *pdev)
{
	struct ingenic_platform_driver *drv = container_of(to_platform_driver(pdev->dev.driver),
							   struct ingenic_platform_driver, real);

	if (drv->remove)
		drv->remove(pdev);
}

static inline int ingenic_platform_driver_register(struct ingenic_platform_driver *drv)
{
	drv->real = (struct platform_driver) {
		.probe = drv->probe,
		.remove = ingenic_platform_remove,
		.shutdown = drv->shutdown,
		.suspend = drv->suspend,
		.resume = drv->resume,
		.driver = drv->driver,
		.id_table = drv->id_table,
	};
	return platform_driver_register(&drv->real);
}

static inline void ingenic_platform_driver_unregister(struct ingenic_platform_driver *drv)
{
	platform_driver_unregister(&drv->real);
}

#define platform_driver ingenic_platform_driver
#undef platform_driver_register
#define platform_driver_register ingenic_platform_driver_register
#define platform_driver_unregister ingenic_platform_driver_unregister

static inline int ingenic_dev_set_drvdata(struct device *dev, void *data)
{
	dev_set_drvdata(dev, data);
	return 0;
}
#define dev_set_drvdata ingenic_dev_set_drvdata

static inline int ingenic_misc_deregister(struct miscdevice *misc)
{
	misc_deregister(misc);
	return 0;
}
#define misc_deregister ingenic_misc_deregister

/* the owner is no longer passed */
#define ingenic_class_create_1(name)		class_create(name)
#define ingenic_class_create_2(owner, name)	class_create(name)
#define class_create(...) CONCATENATE(ingenic_class_create_, COUNT_ARGS(__VA_ARGS__))(__VA_ARGS__)

/* ---- /proc ---- */

/*
 * /proc has its own structure for the operations. Nothing tells when the entry goes, so they are made once for each
 * file_operations and kept in the module; only a file with more than eight of them allocates, and that stays.
 */
static inline const struct proc_ops *ingenic_proc_ops(const struct file_operations *fops)
{
	static struct ingenic_proc_ops {
		const struct file_operations *fops;
		struct proc_ops ops;
	} known[8];
	struct ingenic_proc_ops *p;

	for (p = known; p < known + ARRAY_SIZE(known) && p->fops; p++)
		if (p->fops == fops)
			return &p->ops;
	if (p == known + ARRAY_SIZE(known)) {
		p = kzalloc(sizeof(*p), GFP_KERNEL);
		if (!p)
			return NULL;
	}
	p->fops = fops;
	p->ops.proc_open = fops->open;
	p->ops.proc_read = fops->read;
	p->ops.proc_write = fops->write;
	p->ops.proc_lseek = fops->llseek ?: default_llseek;
	p->ops.proc_release = fops->release;
	p->ops.proc_poll = fops->poll;
	p->ops.proc_ioctl = fops->unlocked_ioctl;
	p->ops.proc_mmap = fops->mmap;
	return &p->ops;
}

static inline struct proc_dir_entry *ingenic_proc_create_data(const char *name, umode_t mode,
							      struct proc_dir_entry *parent,
							      const struct file_operations *fops, void *data)
{
	const struct proc_ops *ops = ingenic_proc_ops(fops);

	return ops ? proc_create_data(name, mode, parent, ops, data) : NULL;
}

static inline struct proc_dir_entry *ingenic_proc_create(const char *name, umode_t mode, struct proc_dir_entry *parent,
							 const struct file_operations *fops)
{
	return ingenic_proc_create_data(name, mode, parent, fops, NULL);
}
#define proc_create_data ingenic_proc_create_data
#undef proc_create
#define proc_create ingenic_proc_create
#define PDE_DATA pde_data

static inline __printf(2, 3) int ingenic_seq_printf(struct seq_file *m, const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	seq_vprintf(m, fmt, args);
	va_end(args);
	return 0;
}
#define seq_printf ingenic_seq_printf

/* ---- memory ---- */

#define ioremap_nocache ioremap
#define kzfree kfree_sensitive
#define phys_t phys_addr_t

#ifndef ACCESS_ONCE
#define ACCESS_ONCE(x) (*(volatile typeof(x) *)&(x))
#endif

/* cached memory, synced by hand with dma_cache_sync(); the kernel picks the zone itself and refuses GFP_DMA */
static inline void *ingenic_dma_alloc_noncoherent(struct device *dev, size_t size, dma_addr_t *handle, gfp_t gfp)
{
	return dma_alloc_noncoherent(dev, size, handle, DMA_BIDIRECTIONAL, gfp & ~GFP_DMA);
}
#define dma_alloc_noncoherent ingenic_dma_alloc_noncoherent

static inline void ingenic_dma_free_noncoherent(struct device *dev, size_t size, void *vaddr, dma_addr_t handle)
{
	dma_free_noncoherent(dev, size, vaddr, handle, DMA_BIDIRECTIONAL);
}
#define dma_free_noncoherent ingenic_dma_free_noncoherent

/*
 * The callers often pass no device, and the memory may be one that Linux does not manage (rmem=). A kernel with the
 * camera interfaces knows how to sync that; in another kernel it has to be below 512 MB.
 */
static inline void ingenic_dma_sync_single_for_device(struct device *dev, dma_addr_t addr, size_t size,
						      enum dma_data_direction dir)
{
	static struct device none;

#ifdef CONFIG_INGENIC_CAMERA
	if (!dev) {
		ingenic_phys_cache_sync(addr, size, dir);
		return;
	}
#endif
	dma_sync_single_for_device(dev ?: &none, addr, size, dir);
}
#undef dma_sync_single_for_device
#define dma_sync_single_for_device ingenic_dma_sync_single_for_device

/* takes an address in KSEG0, with or without a device */
static inline void dma_cache_sync(struct device *dev, void *vaddr, size_t size, enum dma_data_direction dir)
{
	dma_sync_single_for_device(dev, virt_to_phys(vaddr), size, dir);
}

/* ---- /proc/jz ---- */

/*
 * The directory belongs to the kernel. If that has not made it, the first module that needs it does, and it stays. A
 * path that has the directory in it finds the entry, so nobody has to keep the pointer.
 */
static inline struct proc_dir_entry *ingenic_proc_mkdir(const char *name, struct proc_dir_entry *parent)
{
	struct path path;

	if (!parent && !strncmp(name, "jz/", 3)) {
		if (kern_path("/proc/jz", LOOKUP_FOLLOW, &path) == 0)
			path_put(&path);
		else
			proc_mkdir("jz", NULL);
	}
	return proc_mkdir(name, parent);
}
#define proc_mkdir ingenic_proc_mkdir

/* ---- files in the kernel ---- */

/*
 * set_fs() is gone. With it a module read a file into its own memory; kernel_read() does that now. copy_from_user()
 * and copy_to_user() with kernel memory do not work any more.
 */
typedef int mm_segment_t;
#define KERNEL_DS 0
#define USER_DS 1

static inline mm_segment_t get_fs(void)
{
	return USER_DS;
}

static inline void set_fs(mm_segment_t fs)
{
}

static inline ssize_t ingenic_vfs_read(struct file *file, char __user *buf, size_t count, loff_t *pos)
{
	return kernel_read(file, (void __force *)buf, count, pos);
}
#define vfs_read ingenic_vfs_read

static inline ssize_t ingenic_vfs_write(struct file *file, const char __user *buf, size_t count, loff_t *pos)
{
	return kernel_write(file, (const void __force *)buf, count, pos);
}
#define vfs_write ingenic_vfs_write

/* ---- strings, time, GPIO ---- */

static inline size_t ingenic_strlcpy(char *dst, const char *src, size_t size)
{
	if (size)
		strscpy(dst, src, size);
	return strlen(src);
}
#define strlcpy ingenic_strlcpy

static inline char *ingenic_strncpy(char *dst, const char *src, size_t size)
{
	size_t n = strnlen(src, size);

	memcpy(dst, src, n);
	memset(dst + n, 0, size - n);
	return dst;
}
#define strncpy ingenic_strncpy

#define INIT_COMPLETION(x) reinit_completion(&(x))
#define f_dentry f_path.dentry

/* the 32-bit structures, as user space knows them from the vendor kernels */
struct timeval {
	long tv_sec;
	long tv_usec;
};

struct timespec {
	long tv_sec;
	long tv_nsec;
};

static inline void getnstimeofday(struct timespec *ts)
{
	struct timespec64 t;

	ktime_get_real_ts64(&t);
	ts->tv_sec = t.tv_sec;
	ts->tv_nsec = t.tv_nsec;
}

static inline void do_gettimeofday(struct timeval *tv)
{
	struct timespec ts;

	getnstimeofday(&ts);
	tv->tv_sec = ts.tv_sec;
	tv->tv_usec = ts.tv_nsec / NSEC_PER_USEC;
}

static inline void getrawmonotonic(struct timespec *ts)
{
	struct timespec64 t;

	ktime_get_raw_ts64(&t);
	ts->tv_sec = t.tv_sec;
	ts->tv_nsec = t.tv_nsec;
}

static inline int gpio_set_debounce(unsigned int gpio, unsigned int debounce)
{
	return gpiod_set_debounce(gpio_to_desc(gpio), debounce);
}

static inline int gpio_export(unsigned int gpio, bool direction_may_change)
{
	return gpiod_export(gpio_to_desc(gpio), direction_may_change);
}

static inline void gpio_unexport(unsigned int gpio)
{
	gpiod_unexport(gpio_to_desc(gpio));
}

#endif /* __ASSEMBLY__ */
#endif
