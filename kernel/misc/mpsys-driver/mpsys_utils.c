// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/mpsys_utils: hands out the physical memory that the nmem= boot
 * argument keeps from Linux, and a lock for the NNA between processes.
 */
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/semaphore.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <asm/setup.h>

#include "mpsys.h"

struct nmem_block {
	struct list_head list;
	u32 addr;
	u32 size;
	/* NULL and 0 when free */
	struct file *file;
	pid_t tgid;
};

/* blocks that were handed out once; they are reused, but never merged */
static LIST_HEAD(nmem_blocks);
static DEFINE_MUTEX(nmem_mutex);
/* what was never handed out */
static u32 nmem_next, nmem_left;

/* a semaphore, as another thread than the one that locked may unlock */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
static DEFINE_SEMAPHORE(nna_sem, 1);
#else
static DEFINE_SEMAPHORE(nna_sem);
#endif
static DEFINE_SPINLOCK(nna_owner_lock);
static struct file *nna_file;
static pid_t nna_tgid;

static u32 nmem_alloc(struct file *file, u32 size)
{
	struct nmem_block *b;

	list_for_each_entry(b, &nmem_blocks, list)
		if (!b->file && b->size >= size)
			goto found;

	if (size > nmem_left) {
		pr_err("mpsys: nmem is not enough: 0x%x left, 0x%x wanted\n",
		       nmem_left, size);
		return 0;
	}
	b = kmalloc(sizeof(*b), GFP_KERNEL);
	if (!b)
		return 0;
	b->addr = nmem_next;
	b->size = size;
	nmem_next += size;
	nmem_left -= size;
	list_add_tail(&b->list, &nmem_blocks);
found:
	b->file = file;
	b->tgid = current->tgid;
	return b->addr;
}

static long nmem_ioctl_alloc(struct file *file, void __user *arg)
{
	struct mpsys_nmem req;

	if (copy_from_user(&req, arg, sizeof(req)))
		return -EFAULT;
	if (req.size < 0)
		return -EINVAL;

	mutex_lock(&nmem_mutex);
	req.addr = nmem_alloc(file, req.size);
	mutex_unlock(&nmem_mutex);

	/* the block stays the file's, and goes with it */
	if (copy_to_user(arg, &req, sizeof(req)))
		return -EFAULT;
	return req.addr;
}

/* The request names no block: it is for the oldest one of the process. */
static void nmem_free_one(void)
{
	struct nmem_block *b;

	mutex_lock(&nmem_mutex);
	list_for_each_entry(b, &nmem_blocks, list) {
		if (b->file && b->tgid == current->tgid) {
			b->file = NULL;
			b->tgid = 0;
			break;
		}
	}
	mutex_unlock(&nmem_mutex);
}

static long nna_lock(struct file *file)
{
	int ret = down_interruptible(&nna_sem);

	if (ret)
		return ret;
	spin_lock(&nna_owner_lock);
	nna_file = file;
	nna_tgid = current->tgid;
	spin_unlock(&nna_owner_lock);
	return 0;
}

/* Unlocks if the file holds the lock, or, without a file, the process. */
static void nna_unlock(struct file *file)
{
	bool held;

	spin_lock(&nna_owner_lock);
	held = nna_file && (file ? nna_file == file :
				   nna_tgid == current->tgid);
	if (held) {
		nna_file = NULL;
		nna_tgid = 0;
	}
	spin_unlock(&nna_owner_lock);
	if (held)
		up(&nna_sem);
}

static long mpsys_utils_ioctl(struct file *file, unsigned int cmd,
			      unsigned long arg)
{
	switch (cmd) {
	case MPSYS_NMEM_ALLOC:
		return nmem_ioctl_alloc(file, (void __user *)arg);
	case MPSYS_NMEM_FREE:
		nmem_free_one();
		return 0;
	case MPSYS_NNA_LOCK:
		return nna_lock(file);
	case MPSYS_NNA_UNLOCK:
		nna_unlock(NULL);
		return 0;
	}
	/* what the vendor's driver answers */
	return 0;
}

static int mpsys_utils_release(struct inode *inode, struct file *file)
{
	struct nmem_block *b;

	nna_unlock(file);

	mutex_lock(&nmem_mutex);
	list_for_each_entry(b, &nmem_blocks, list) {
		if (b->file == file) {
			b->file = NULL;
			b->tgid = 0;
		}
	}
	mutex_unlock(&nmem_mutex);
	return 0;
}

static const struct file_operations mpsys_utils_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= mpsys_utils_ioctl,
	.release	= mpsys_utils_release,
};

static struct miscdevice mpsys_utils_miscdev = {
	.minor	= MISC_DYNAMIC_MINOR,
	/* the vendor's name, though it has the memory as well */
	.name	= "nna_lock",
	.fops	= &mpsys_utils_fops,
};

static int read_file(struct file *file, char *buf, int len)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 14, 0)
	loff_t pos = 0;

	return kernel_read(file, buf, len, &pos);
#else
	return kernel_read(file, 0, buf, len);
#endif
}

/* nmem=<size>[KM]@<start>; the kernel does not export its command line */
static int nmem_read_cmdline(void)
{
	unsigned long long size;
	struct file *file;
	char *buf, *p;
	int len, ret = -EINVAL;

	buf = kzalloc(COMMAND_LINE_SIZE + 1, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	file = filp_open("/proc/cmdline", O_RDONLY, 0);
	if (IS_ERR(file)) {
		pr_err("mpsys: can't open /proc/cmdline\n");
		goto out;
	}
	len = read_file(file, buf, COMMAND_LINE_SIZE);
	filp_close(file, NULL);
	if (len <= 0)
		goto out;

	for (p = buf; (p = strstr(p, "nmem=")); p++)
		if (p == buf || p[-1] == ' ')
			break;
	if (!p)
		goto out;
	size = memparse(p + strlen("nmem="), &p);
	if (*p != '@' || !size || size > INT_MAX)
		goto out;
	nmem_next = simple_strtoul(p + 1, NULL, 16);
	nmem_left = size;
	pr_info("mpsys: nmem 0x%x bytes at 0x%x\n", nmem_left, nmem_next);
	ret = 0;
out:
	kfree(buf);
	if (ret)
		pr_err("mpsys: no usable nmem= in the boot arguments\n");
	return ret;
}

int mpsys_utils_init(void)
{
	int ret = nmem_read_cmdline();

	if (ret)
		return ret;
	ret = misc_register(&mpsys_utils_miscdev);
	if (ret)
		pr_err("mpsys: can't register nna_lock\n");
	return ret;
}

void mpsys_utils_exit(void)
{
	struct nmem_block *b, *next;

	misc_deregister(&mpsys_utils_miscdev);
	list_for_each_entry_safe(b, next, &nmem_blocks, list)
		kfree(b);
}
