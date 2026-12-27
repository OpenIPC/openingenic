// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Ingenic A1 video decoder: a VeriSilicon VC8000D behind its command unit
 *
 * Copyright (c) 2026 OpenIPC
 */

#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/dma-buf.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/semaphore.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "codec.h"
#include "hantrodec.h"

#define VCMD_ID				0x00
#define VCMD_ID_MAGIC			0x4342
#define VCMD_STATE			0x3c
#define VCMD_STATE_MASK			GENMASK(2, 0)
#define VCMD_CONTROL			0x40
#define VCMD_START			BIT(0)
#define VCMD_RESET_ALL			BIT(1)
#define VCMD_BUS_CLK_ON			BIT(5)
#define VCMD_IRQ_STATUS			0x44
#define VCMD_IRQ_EN			0x48
#define VCMD_IRQ_END			BIT(0)
#define VCMD_IRQ_BUSERR			BIT(1)
#define VCMD_IRQ_TIMEOUT		BIT(2)
#define VCMD_IRQ_CMDERR			BIT(3)
#define VCMD_IRQ_ERROR			(VCMD_IRQ_BUSERR | VCMD_IRQ_TIMEOUT | \
					 VCMD_IRQ_CMDERR)
#define VCMD_TIMEOUT			0x4c
#define VCMD_TIMEOUT_EN			BIT(31)
#define VCMD_TIMEOUT_CYCLES		500000000
#define VCMD_LIST			0x50
#define VCMD_LIST_MSB			0x54
#define VCMD_LIST_LEN			0x58
#define VCMD_BUS			0x5c
#define VCMD_BUS_BURST_16		(0x10 << 16)
#define VCMD_READY			0x60
#define VCMD_EXT_IRQ_GATE		0x64

#define CMD_WREG(reg, n)		(0x01U << 27 | (n) << 16 | (reg))
#define CMD_END				(0x02U << 27)
#define CMD_STALL(irqs)			(0x09U << 27 | (irqs))
#define CMD_RREG(reg, n)		(0x16U << 27 | (n) << 16 | (reg))
#define CMD_IRQ_VCD			BIT(8)

#define CORE_BASE			0x1000
#define CORE_REGS			768
#define CORE_ID				0
#define CORE_CONTROL			1
#define CORE_ENABLE			BIT(0)
#define CORE_IRQ_DISABLE		BIT(4)
#define CORE_ABORT			BIT(5)
#define CORE_BUILD_ID			309

#define VDEC_WAIT			msecs_to_jiffies(2000)
#define CODEC_WAIT			msecs_to_jiffies(3000)

struct vdec {
	struct miscdevice misc;
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	int irq;
	u32 id;
	u32 build_id;

	u32 *list;
	dma_addr_t list_dma;
	u32 *result;
	dma_addr_t result_dma;

	/* the open file that has the core */
	struct vdec_file *owner;
	struct mutex lock;
	wait_queue_head_t free;

	struct completion done;
	u32 irq_status;
	unsigned int regs;
	bool busy;
	/* the clock is on, and the JPEG engine has to wait */
	bool running;
	bool broken;
};

struct vdec_file {
	struct vdec *vdec;
	struct list_head bufs;
	/* the runs and the buffers of this file */
	struct mutex lock;
};

struct vdec_buf {
	struct list_head node;
	struct dma_buf *dmabuf;
	struct dma_buf_attachment *attach;
	struct sg_table *sgt;
};

#define VDEC_LIST_SIZE	((CORE_REGS + 16) * sizeof(u32))
#define VDEC_RESULT_SIZE	(CORE_REGS * sizeof(u32))

/* first come, first served, and an interrupt can give it back */
static DEFINE_SEMAPHORE(codec_free, 1);

int a1_codec_claim(void)
{
	return down_timeout(&codec_free, CODEC_WAIT) ? -EBUSY : 0;
}
EXPORT_SYMBOL_GPL(a1_codec_claim);

void a1_codec_release(void)
{
	up(&codec_free);
}
EXPORT_SYMBOL_GPL(a1_codec_release);

static u32 vdec_core_read(struct vdec *vdec, unsigned int reg)
{
	return readl(vdec->base + CORE_BASE + reg * 4);
}

static int vdec_start(struct vdec *vdec)
{
	int ret = a1_codec_claim();

	if (ret)
		return ret;
	ret = clk_enable(vdec->clk);
	if (ret) {
		a1_codec_release();
		return ret;
	}
	vdec->running = true;

	return 0;
}

static void vdec_stop(struct vdec *vdec)
{
	/* what was written has to arrive first */
	readl(vdec->base + VCMD_IRQ_STATUS);
	vdec->running = false;
	clk_disable(vdec->clk);
	a1_codec_release();
}

static irqreturn_t vdec_irq(int irq, void *data)
{
	struct vdec *vdec = data;
	u32 status;

	if (!vdec->running)
		return IRQ_NONE;
	status = readl(vdec->base + VCMD_IRQ_STATUS);
	if (!status)
		return IRQ_NONE;

	writel(status, vdec->base + VCMD_IRQ_STATUS);
	if (status & (VCMD_IRQ_END | VCMD_IRQ_ERROR)) {
		vdec->irq_status = status;
		/* after an error the core is still to be reset */
		if (!(status & VCMD_IRQ_ERROR))
			vdec_stop(vdec);
		complete(&vdec->done);
	}

	return IRQ_HANDLED;
}

static void vdec_reset(struct vdec *vdec)
{
	void __iomem *control = vdec->base + CORE_BASE + CORE_CONTROL * 4;
	u32 val;

	writel(0, vdec->base + VCMD_IRQ_EN);
	writel(VCMD_RESET_ALL, vdec->base + VCMD_CONTROL);
	if (readl_poll_timeout(vdec->base + VCMD_STATE, val,
			       !(val & VCMD_STATE_MASK), 10, 10000))
		dev_err(vdec->dev, "the command unit did not reset\n");
	writel(0, vdec->base + VCMD_CONTROL);
	writel(~0, vdec->base + VCMD_IRQ_STATUS);

	val = readl(control);
	if (val & CORE_ENABLE) {
		writel(val | CORE_ABORT | CORE_IRQ_DISABLE, control);
		if (readl_poll_timeout(control, val, !(val & CORE_ENABLE),
				       10, 100000)) {
			dev_err(vdec->dev, "the core did not stop\n");
			vdec->broken = true;
		}
	}
	writel(0, control);
}

/* true if the run had come to its end after all */
static bool vdec_abort(struct vdec *vdec)
{
	bool running;

	disable_irq(vdec->irq);
	running = vdec->running;
	if (running) {
		vdec_reset(vdec);
		vdec_stop(vdec);
	}
	enable_irq(vdec->irq);
	vdec->busy = false;

	return !running;
}

/* vdec->list + 2 holds swreg2 on */
static void vdec_run(struct vdec *vdec, unsigned int regs, u32 control)
{
	unsigned int n = regs - 2;
	u32 *cmd = vdec->list;

	cmd[0] = CMD_WREG(CORE_BASE + 2 * 4, n);
	cmd += ALIGN(n + 1, 2);

	*cmd++ = CMD_WREG(CORE_BASE + CORE_CONTROL * 4, 1);
	*cmd++ = control;
	*cmd++ = CMD_STALL(CMD_IRQ_VCD);
	*cmd++ = 0;
	*cmd++ = CMD_RREG(CORE_BASE, regs);
	*cmd++ = lower_32_bits(vdec->result_dma);
	*cmd++ = 0;
	*cmd++ = 0;
	/* the core holds its interrupt until swreg1 is cleared */
	*cmd++ = CMD_WREG(CORE_BASE + CORE_CONTROL * 4, 1);
	*cmd++ = 0;
	*cmd++ = CMD_END;
	*cmd++ = 0;

	writel(VCMD_BUS_CLK_ON, vdec->base + VCMD_CONTROL);
	writel(readl(vdec->base + VCMD_IRQ_STATUS), vdec->base + VCMD_IRQ_STATUS);
	writel(VCMD_IRQ_END | VCMD_IRQ_ERROR, vdec->base + VCMD_IRQ_EN);
	writel(VCMD_TIMEOUT_EN | VCMD_TIMEOUT_CYCLES, vdec->base + VCMD_TIMEOUT);
	writel(lower_32_bits(vdec->list_dma), vdec->base + VCMD_LIST);
	writel(0, vdec->base + VCMD_LIST_MSB);
	writel((cmd - vdec->list) / 2, vdec->base + VCMD_LIST_LEN);
	writel(VCMD_BUS_BURST_16, vdec->base + VCMD_BUS);
	writel(1, vdec->base + VCMD_READY);
	writel(~0, vdec->base + VCMD_EXT_IRQ_GATE);
	writel(VCMD_START, vdec->base + VCMD_CONTROL);
}

static int vdec_push(struct vdec_file *file, struct core_desc __user *arg)
{
	struct vdec *vdec = file->vdec;
	struct core_desc desc;
	unsigned int regs;
	u32 control;
	int ret;

	if (copy_from_user(&desc, arg, sizeof(desc)))
		return -EFAULT;
	regs = desc.size / sizeof(u32);
	if (desc.id || desc.type || desc.size % sizeof(u32) || regs < 4 ||
	    regs > CORE_REGS)
		return -EINVAL;
	if (vdec->owner != file)
		return -EPERM;
	if (vdec->busy)
		return -EBUSY;
	if (vdec->broken)
		return -EIO;

	if (get_user(control, desc.regs + CORE_CONTROL) ||
	    copy_from_user(vdec->list + 1, desc.regs + 2,
			   (regs - 2) * sizeof(u32)))
		return -EFAULT;
	if (!(control & CORE_ENABLE))
		return -EINVAL;

	reinit_completion(&vdec->done);
	vdec->irq_status = 0;
	vdec->regs = regs;
	ret = vdec_start(vdec);
	if (ret)
		return ret;
	vdec->busy = true;
	vdec_run(vdec, regs, control);

	return 0;
}

static int vdec_wait(struct vdec_file *file, struct core_desc __user *arg)
{
	struct vdec *vdec = file->vdec;
	struct core_desc desc;
	long ret;

	if (copy_from_user(&desc, arg, sizeof(desc)))
		return -EFAULT;
	if (desc.id || desc.type)
		return -EINVAL;
	if (vdec->owner != file)
		return -EPERM;
	if (!vdec->busy || desc.size > vdec->regs * sizeof(u32))
		return -EINVAL;

	ret = wait_for_completion_interruptible_timeout(&vdec->done, VDEC_WAIT);
	if (ret < 0)
		return ret;
	if ((!ret || vdec->irq_status & VCMD_IRQ_ERROR) && !vdec_abort(vdec)) {
		dev_err_ratelimited(vdec->dev, "%s, status %#x\n",
				    ret ? "command error" : "no answer",
				    vdec->irq_status);
		return ret ? -EIO : -ETIMEDOUT;
	}

	vdec->busy = false;
	if (copy_to_user(desc.regs, vdec->result, desc.size))
		return -EFAULT;

	return 0;
}

static int vdec_reserve(struct vdec_file *file)
{
	struct vdec *vdec = file->vdec;
	int ret;

	mutex_lock(&vdec->lock);
	while (vdec->owner) {
		if (vdec->owner == file) {
			mutex_unlock(&vdec->lock);
			return -EBUSY;
		}
		mutex_unlock(&vdec->lock);
		ret = wait_event_interruptible(vdec->free,
					       !READ_ONCE(vdec->owner));
		if (ret)
			return ret;
		mutex_lock(&vdec->lock);
	}
	vdec->owner = file;
	mutex_unlock(&vdec->lock);

	return 0;
}

static int vdec_release_core(struct vdec_file *file)
{
	struct vdec *vdec = file->vdec;

	mutex_lock(&vdec->lock);
	if (vdec->owner != file) {
		mutex_unlock(&vdec->lock);
		return -EPERM;
	}
	if (vdec->busy)
		vdec_abort(vdec);
	WRITE_ONCE(vdec->owner, NULL);
	mutex_unlock(&vdec->lock);
	wake_up(&vdec->free);

	return 0;
}

static void vdec_buf_free(struct vdec_buf *buf)
{
	dma_buf_unmap_attachment_unlocked(buf->attach, buf->sgt,
					  DMA_BIDIRECTIONAL);
	dma_buf_detach(buf->dmabuf, buf->attach);
	dma_buf_put(buf->dmabuf);
	kfree(buf);
}

static int vdec_dmabuf_map(struct vdec_file *file,
			   struct hantrodec_dmabuf __user *arg)
{
	struct hantrodec_dmabuf req;
	struct vdec_buf *buf;
	int ret;

	if (copy_from_user(&req, arg, sizeof(req)))
		return -EFAULT;

	buf = kzalloc(sizeof(*buf), GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	buf->dmabuf = dma_buf_get(req.fd);
	if (IS_ERR(buf->dmabuf)) {
		ret = PTR_ERR(buf->dmabuf);
		goto err_free;
	}
	buf->attach = dma_buf_attach(buf->dmabuf, file->vdec->dev);
	if (IS_ERR(buf->attach)) {
		ret = PTR_ERR(buf->attach);
		goto err_put;
	}
	buf->sgt = dma_buf_map_attachment_unlocked(buf->attach,
						   DMA_BIDIRECTIONAL);
	if (IS_ERR(buf->sgt)) {
		ret = PTR_ERR(buf->sgt);
		goto err_detach;
	}
	if (buf->sgt->nents != 1) {
		ret = -EINVAL;
		goto err_unmap;
	}

	req.addr = sg_dma_address(buf->sgt->sgl);
	req.size = sg_dma_len(buf->sgt->sgl);
	if (copy_to_user(arg, &req, sizeof(req))) {
		ret = -EFAULT;
		goto err_unmap;
	}

	list_add(&buf->node, &file->bufs);

	return 0;

err_unmap:
	dma_buf_unmap_attachment_unlocked(buf->attach, buf->sgt,
					  DMA_BIDIRECTIONAL);
err_detach:
	dma_buf_detach(buf->dmabuf, buf->attach);
err_put:
	dma_buf_put(buf->dmabuf);
err_free:
	kfree(buf);
	return ret;
}

static int vdec_dmabuf_unmap(struct vdec_file *file,
			     struct hantrodec_dmabuf __user *arg)
{
	struct vdec *vdec = file->vdec;
	struct hantrodec_dmabuf req;
	struct vdec_buf *buf;

	if (copy_from_user(&req, arg, sizeof(req)))
		return -EFAULT;
	if (vdec->owner == file && vdec->busy)
		return -EBUSY;

	list_for_each_entry(buf, &file->bufs, node) {
		if (sg_dma_address(buf->sgt->sgl) != req.addr)
			continue;
		list_del(&buf->node);
		vdec_buf_free(buf);
		return 0;
	}

	return -ENOENT;
}

static int vdec_get_id(struct vdec *vdec, struct core_param __user *arg)
{
	struct core_param param;

	if (copy_from_user(&param, arg, sizeof(param)))
		return -EFAULT;
	if (param.slice || param.id || param.type)
		return -EINVAL;
	param.size = CORE_REGS * sizeof(u32);
	param.asic_id = vdec->id;

	return copy_to_user(arg, &param, sizeof(param)) ? -EFAULT : 0;
}

static int vdec_get_size(struct regsize_desc __user *arg)
{
	struct regsize_desc desc;

	if (copy_from_user(&desc, arg, sizeof(desc)))
		return -EFAULT;
	desc.size = desc.slice || desc.id || desc.type ? 0 :
						 CORE_REGS * sizeof(u32);

	return copy_to_user(arg, &desc, sizeof(desc)) ? -EFAULT : 0;
}

static long vdec_file_ioctl(struct vdec_file *file, unsigned int cmd,
			    void __user *user)
{
	switch (cmd) {
	case HANTRODEC_IOCT_DEC_RELEASE:
		return vdec_release_core(file);
	case HANTRODEC_IOCS_DEC_PUSH_REG:
		return vdec_push(file, user);
	case HANTRODEC_IOCX_DEC_WAIT:
		return vdec_wait(file, user);
	case HANTRODEC_IOCX_DMABUF_MAP:
		return vdec_dmabuf_map(file, user);
	case HANTRODEC_IOCT_DMABUF_UNMAP:
		return vdec_dmabuf_unmap(file, user);
	default:
		return -ENOTTY;
	}
}

static long vdec_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct vdec_file *file = filp->private_data;
	struct vdec *vdec = file->vdec;
	void __user *user = (void __user *)arg;
	long ret;

	switch (cmd) {
	case HANTRODEC_IOC_MC_CORES:
		return put_user(1, (unsigned int __user *)user);
	case HANTRODEC_IOCGHWIOSIZE:
		return vdec_get_size(user);
	case HANTRODEC_IOX_ASIC_ID:
		return vdec_get_id(vdec, user);
	case HANTRODEC_IOX_ASIC_BUILD_ID:
		return put_user(vdec->build_id, (u32 __user *)user);
	case HANTRODEC_IOCH_DEC_RESERVE:
		return vdec_reserve(file);
	}

	if (mutex_lock_interruptible(&file->lock))
		return -ERESTARTSYS;
	ret = vdec_file_ioctl(file, cmd, user);
	mutex_unlock(&file->lock);

	return ret;
}

static int vdec_open(struct inode *inode, struct file *filp)
{
	struct vdec *vdec = container_of(filp->private_data, struct vdec, misc);
	struct vdec_file *file;

	file = kzalloc(sizeof(*file), GFP_KERNEL);
	if (!file)
		return -ENOMEM;
	file->vdec = vdec;
	INIT_LIST_HEAD(&file->bufs);
	mutex_init(&file->lock);

	filp->private_data = file;

	return 0;
}

static int vdec_close(struct inode *inode, struct file *filp)
{
	struct vdec_file *file = filp->private_data;
	struct vdec_buf *buf, *tmp;

	vdec_release_core(file);
	list_for_each_entry_safe(buf, tmp, &file->bufs, node)
		vdec_buf_free(buf);
	kfree(file);

	return 0;
}

static const struct file_operations vdec_fops = {
	.owner = THIS_MODULE,
	.open = vdec_open,
	.release = vdec_close,
	.unlocked_ioctl = vdec_ioctl,
};

static int vdec_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct vdec *vdec;
	u32 vcmd;
	int ret;

	vdec = devm_kzalloc(dev, sizeof(*vdec), GFP_KERNEL);
	if (!vdec)
		return -ENOMEM;
	vdec->dev = dev;
	mutex_init(&vdec->lock);
	init_waitqueue_head(&vdec->free);
	init_completion(&vdec->done);

	vdec->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(vdec->base))
		return PTR_ERR(vdec->base);
	vdec->clk = devm_clk_get_prepared(dev, NULL);
	if (IS_ERR(vdec->clk))
		return dev_err_probe(dev, PTR_ERR(vdec->clk), "no clock\n");
	vdec->irq = platform_get_irq(pdev, 0);
	if (vdec->irq < 0)
		return vdec->irq;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	dma_set_max_seg_size(dev, UINT_MAX);
	vdec->list = dmam_alloc_coherent(dev, VDEC_LIST_SIZE, &vdec->list_dma,
					 GFP_KERNEL);
	vdec->result = dmam_alloc_coherent(dev, VDEC_RESULT_SIZE,
					   &vdec->result_dma, GFP_KERNEL);
	if (!vdec->list || !vdec->result)
		return -ENOMEM;

	ret = vdec_start(vdec);
	if (ret)
		return ret;
	vcmd = readl(vdec->base + VCMD_ID);
	vdec->id = vdec_core_read(vdec, CORE_ID);
	vdec->build_id = vdec_core_read(vdec, CORE_BUILD_ID);
	if (vcmd >> 16 == VCMD_ID_MAGIC)
		vdec_reset(vdec);
	vdec_stop(vdec);
	if (vcmd >> 16 != VCMD_ID_MAGIC)
		return dev_err_probe(dev, -ENODEV,
				     "unknown command unit %#x\n", vcmd);
	ret = devm_request_irq(dev, vdec->irq, vdec_irq, 0, dev_name(dev),
			       vdec);
	if (ret)
		return ret;

	vdec->misc.minor = MISC_DYNAMIC_MINOR;
	vdec->misc.name = "hantrodec";
	vdec->misc.fops = &vdec_fops;
	vdec->misc.parent = dev;
	ret = misc_register(&vdec->misc);
	if (ret)
		return ret;
	platform_set_drvdata(pdev, vdec);

	dev_info(dev, "decoder %#x, command unit %#x\n", vdec->id, vcmd);

	return 0;
}

static void vdec_remove(struct platform_device *pdev)
{
	struct vdec *vdec = platform_get_drvdata(pdev);

	misc_deregister(&vdec->misc);
}

static const struct of_device_id vdec_of_match[] = {
	{ .compatible = "ingenic,a1-vc8000d" },
	{ }
};
MODULE_DEVICE_TABLE(of, vdec_of_match);

static struct platform_driver vdec_driver = {
	.probe = vdec_probe,
	.remove = vdec_remove,
	.driver = {
		.name = "vdec-a1",
		.of_match_table = vdec_of_match,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(vdec_driver);

MODULE_DESCRIPTION("Ingenic A1 video decoder");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("DMA_BUF");
