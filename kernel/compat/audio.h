/* SPDX-License-Identifier: GPL-2.0 */
/*
 * What only the sound drivers in kernel/audio need to build for both a vendor kernel (3.10, 4.4) and a new one; the
 * rest is in compat.h. For a vendor kernel each name here is just the call that the driver always made.
 */
#ifndef __COMPAT_AUDIO_H__
#define __COMPAT_AUDIO_H__

#include <linux/version.h>

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 0, 0)

#define AUDIO_NEW_KERNEL	0

#define audio_lock_order(lock, index)	do { } while (0)

#define AUDIO_DMA_STATE
#define audio_dma_alloc(dev, size, paddr)	dma_alloc_noncoherent(dev, size, paddr, GFP_KERNEL | GFP_DMA)
#define audio_dma_free(dev, size, vaddr, paddr)	dmam_free_noncoherent(dev, size, vaddr, paddr)
#define audio_dma_free_coherent(dev, size, vaddr, paddr)	dma_free_coherent(dev, size, vaddr, paddr)
#define audio_dma_request(pipe, dev, mask, filter)	dma_request_channel(mask, filter, (void*)(pipe))
#define audio_dma_config(pipe)	dmaengine_slave_config((pipe)->dma_chan, &(pipe)->dma_config)
/* 3.10 only, 4.4 has no last argument */
#define audio_dma_prep_cyclic(pipe, bytes, flags) \
	(pipe)->dma_chan->device->device_prep_dma_cyclic((pipe)->dma_chan, (pipe)->paddr, bytes, bytes, \
			(pipe)->dma_config.direction, flags, NULL)
#define audio_dma_submit(pipe, desc, bytes)	dmaengine_submit(desc)
#define audio_dma_pos(pipe, chan) \
	(chan)->device->get_current_trans_addr(chan, NULL, NULL, (pipe)->dma_config.direction)

#define audio_hrtimer_init(timer, fn) \
	do { \
		hrtimer_init(timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL); \
		(timer)->function = fn; \
	} while (0)

#define audio_copy_from_user(to, from, n)	copy_from_user(to, from, n)
#define audio_copy_to_user(to, from, n)		copy_to_user(to, from, n)
#define audio_copy_to_node(to, from, n)		copy_to_user(to, from, n)
#define audio_clear_user(to, n)			memset(to, 0, n)

#define audio_use_node(pdev, what)	do { } while (0)
#define audio_board_init()	0
#define audio_board_exit()	do { } while (0)
#define audio_register_dsp(fops, minor)	register_sound_special(fops, minor)
#define audio_unregister_dsp(minor)	unregister_sound_special(minor)

#else

#include <linux/dma-mapping.h>
#include <linux/dmaengine.h>
#include <linux/hrtimer.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/uaccess.h>

#define AUDIO_NEW_KERNEL	1

/* tells the lock checks of the kernel that these mutexes may be held together */
#define audio_lock_order(lock, index)	lockdep_set_subclass(lock, index)

#if defined(CONFIG_SOC_T23)
#define AUDIO_SOC "t23"
#elif defined(CONFIG_SOC_T40)
#define AUDIO_SOC "t40"
#elif defined(CONFIG_SOC_T41)
#define AUDIO_SOC "t41"
#else
/* as in the config of the vendor kernels */
#define CONFIG_JZ_INTERNAL_CODEC_V12 1
#if defined(CONFIG_SOC_T10)
#define AUDIO_SOC "t10"
#elif defined(CONFIG_SOC_T20)
#define AUDIO_SOC "t20"
#elif defined(CONFIG_SOC_T21)
#define AUDIO_SOC "t21"
#elif defined(CONFIG_SOC_T30)
#define AUDIO_SOC "t30"
#elif defined(CONFIG_SOC_T31)
#define AUDIO_SOC "t31"
#endif
#endif

/* A member of the pipe: the DMA framework wants to know more than the vendor's driver did */
struct audio_dma_state {
	dma_cookie_t cookie;
	unsigned int bytes;
};
#define AUDIO_DMA_STATE		struct audio_dma_state dma_state;

/* GFP_DMA is refused now, and the chips have no such zone */
#define audio_dma_alloc(dev, size, paddr)	dma_alloc_noncoherent(dev, size, paddr, GFP_KERNEL)
#define audio_dma_free(dev, size, vaddr, paddr)	dma_free_noncoherent(dev, size, vaddr, paddr)
#define audio_dma_free_coherent(dev, size, vaddr, paddr)	dma_free_noncoherent(dev, size, vaddr, paddr)

/* The data register of the echo reference, AICLR */
#define AUDIO_LOOP_REG		0x38

/* The device tree says which request line it is */
static inline struct dma_chan *audio_dma_chan(struct device *dev, const struct dma_slave_config *config)
{
	const char *name = "rx";
	struct dma_chan *chan;

	if (config->direction == DMA_MEM_TO_DEV)
		name = "tx";
	else if ((config->src_addr & 0xfff) == AUDIO_LOOP_REG)
		name = "loop";
	chan = dma_request_chan(dev, name);
	if (!IS_ERR(chan))
		return chan;
	dev_err(dev, "no DMA channel \"%s\": %ld\n", name, PTR_ERR(chan));
	return NULL;
}
#define audio_dma_request(pipe, dev, mask, filter)	((void)(filter), audio_dma_chan(dev, &(pipe)->dma_config))

/* The vendor's driver takes maxburst as bytes, this one as a number of words */
static inline int audio_dma_slave_config(struct dma_chan *chan, const struct dma_slave_config *config)
{
	struct dma_slave_config c = *config;

	if (c.src_addr_width)
		c.src_maxburst /= c.src_addr_width;
	if (c.dst_addr_width)
		c.dst_maxburst /= c.dst_addr_width;
	return dmaengine_slave_config(chan, &c);
}
#define audio_dma_config(pipe)	audio_dma_slave_config((pipe)->dma_chan, &(pipe)->dma_config)

#define audio_dma_prep_cyclic(pipe, bytes, flags) \
	dmaengine_prep_dma_cyclic((pipe)->dma_chan, (pipe)->paddr, bytes, bytes, (pipe)->dma_config.direction, flags)
#define audio_dma_submit(pipe, desc, _bytes) \
	do { \
		(pipe)->dma_state.cookie = dmaengine_submit(desc); \
		(pipe)->dma_state.bytes = (_bytes); \
	} while (0)

/* The address that the DMA is at now; the start of the buffer as long as it does not run */
static inline dma_addr_t audio_dma_addr(struct dma_chan *chan, dma_addr_t start, const struct audio_dma_state *s)
{
	struct dma_tx_state state = { };
	unsigned int left;

	dmaengine_tx_status(chan, s->cookie, &state);
	left = state.residue;
	if (!left || left > s->bytes)
		return start;
	return start + s->bytes - left;
}
#define audio_dma_pos(pipe, chan)	audio_dma_addr(chan, (pipe)->paddr, &(pipe)->dma_state)

#define devm_ioremap_nocache	devm_ioremap

#define audio_hrtimer_init(timer, fn)	hrtimer_setup(timer, fn, CLOCK_MONOTONIC, HRTIMER_MODE_REL)

/* A bad pointer is not an error for these drivers, and that stays so */
static inline void audio_copy_from_user(void *to, const void __user *from, unsigned long n)
{
	if (copy_from_user(to, from, n))
		pr_debug("audio: bad user pointer\n");
}

static inline void audio_copy_to_user(void __user *to, const void *from, unsigned long n)
{
	if (copy_to_user(to, from, n))
		pr_debug("audio: bad user pointer\n");
}

static inline void audio_clear_user(void __user *to, unsigned long n)
{
	if (clear_user(to, n))
		pr_debug("audio: bad user pointer\n");
}

/* The buffer of a task is kernel memory, where copy_to_user() refuses to write now */
#define audio_copy_to_node(to, from, n)	memcpy(to, from, n)

/*
 * The module makes its platform devices itself. With the node of the block they get its DMA channels, interrupt and
 * clocks. The device that the kernel makes of the same node stays without a driver.
 */
static inline void audio_use_node(struct platform_device *pdev, const char *what)
{
	struct device_node *np;
	char name[32];

	snprintf(name, sizeof(name), "ingenic,%s-%s", AUDIO_SOC, what);
	np = of_find_compatible_node(NULL, NULL, name);
	if (np && !of_device_is_available(np)) {
		of_node_put(np);
		np = NULL;
	}
	if (!np)
		pr_err("audio: the device tree has no %s\n", name);
	pdev->dev.of_node = np;
	dev_set_of_node_reused(&pdev->dev);
}

/* oss2: what is in the kernel itself on the old chips, see audio/t31/oss2/board/platform.c */
struct file_operations;
int audio_board_init(void);
void audio_board_exit(void);
int audio_register_dsp(const struct file_operations *fops, int minor);
void audio_unregister_dsp(int minor);

#endif
#endif
