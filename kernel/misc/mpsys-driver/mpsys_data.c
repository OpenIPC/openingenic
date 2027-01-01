// SPDX-License-Identifier: GPL-2.0
/*
 * /dev/mpsys_data: a producer process pushes messages on numbered channels.
 * Each consumer that waits on the channel gets a copy, and hands it back
 * with RELEASE, for the producer to collect with WAIT_RELEASE. What a
 * consumer holds when it closes the device is handed back for it.
 */
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "mpsys.h"

#define MAX_CONSUMERS	10
/* libimp's messages have 48 bytes */
#define MAX_MSG_SIZE	65536
#define NO_CHANNEL	(-1)

struct mpsys_node {
	struct list_head list;
	pid_t tgid;
	int id;
	int size;
	u8 data[];
};

struct consumer {
	/* NULL when unused */
	struct file *file;
	pid_t tgid;
	int id;
	/* wants the next message */
	bool waiting;
	/* pushed, but not fetched yet; also on the held list */
	struct mpsys_node *node;
};

/* covers everything below */
static DEFINE_MUTEX(data_mutex);
static struct consumer consumers[MAX_CONSUMERS];
static struct file *producer_file;
static pid_t producer_tgid;
/* with the consumers, and handed back by them */
static LIST_HEAD(held);
static LIST_HEAD(released);

static DECLARE_WAIT_QUEUE_HEAD(data_wait);
static DECLARE_WAIT_QUEUE_HEAD(release_wait);

static int get_msg(struct mpsys_msg *msg, void __user *arg)
{
	if (copy_from_user(msg, arg, sizeof(*msg)))
		return -EFAULT;
	if (msg->size < 0 || msg->size > MAX_MSG_SIZE)
		return -EINVAL;
	return 0;
}

static int put_node(const struct mpsys_msg *msg, const struct mpsys_node *node)
{
	if (copy_to_user((void __user *)(unsigned long)msg->data, node->data,
			 min(msg->size, node->size)))
		return -EFAULT;
	return 0;
}

static struct consumer *find_consumer(pid_t tgid, int id)
{
	struct consumer *c;

	for (c = consumers; c < consumers + MAX_CONSUMERS; c++)
		if (c->file && c->tgid == tgid && c->id == id)
			return c;
	return NULL;
}

static struct consumer *add_consumer(struct file *file, int id)
{
	struct consumer *c;

	for (c = consumers; c < consumers + MAX_CONSUMERS; c++) {
		if (c->file)
			continue;
		c->file = file;
		c->tgid = current->tgid;
		c->id = id;
		c->waiting = false;
		c->node = NULL;
		return c;
	}
	pr_err("mpsys: more than %d consumers\n", MAX_CONSUMERS);
	return NULL;
}

static void hand_back(struct mpsys_node *node)
{
	list_move(&node->list, &released);
	wake_up(&release_wait);
}

static long set_producer(struct file *file)
{
	mutex_lock(&data_mutex);
	producer_file = file;
	producer_tgid = current->tgid;
	mutex_unlock(&data_mutex);
	return 0;
}

static long set_consumer(struct file *file)
{
	struct consumer *c;

	mutex_lock(&data_mutex);
	/* the channel comes with the first GET */
	c = add_consumer(file, NO_CHANNEL);
	mutex_unlock(&data_mutex);
	return c ? 0 : -EINVAL;
}

static bool message_or_gone(const struct consumer *c, const struct file *file)
{
	return ACCESS_ONCE(c->node) || ACCESS_ONCE(c->file) != file;
}

static long get_data(struct file *file, void __user *arg)
{
	struct mpsys_msg msg;
	struct file *owner;
	struct consumer *c;
	long ret;

	ret = get_msg(&msg, arg);
	if (ret)
		return ret;

	mutex_lock(&data_mutex);
	c = find_consumer(current->tgid, msg.id);
	if (!c) {
		c = find_consumer(current->tgid, NO_CHANNEL);
		if (c)
			c->id = msg.id;
		else
			c = add_consumer(file, msg.id);
	}
	if (!c) {
		ret = -EINVAL;
		goto out;
	}

	owner = c->file;
	while (!c->node) {
		c->waiting = true;
		mutex_unlock(&data_mutex);
		/* after a signal the message is kept for the next GET */
		ret = wait_event_interruptible(data_wait,
					       message_or_gone(c, owner));
		if (ret)
			return ret;
		mutex_lock(&data_mutex);
		if (c->file != owner || c->id != msg.id) {
			ret = -EINVAL;
			goto out;
		}
	}

	msg.producer = producer_tgid;
	ret = put_node(&msg, c->node);
	if (!ret && copy_to_user(arg, &msg, sizeof(msg)))
		ret = -EFAULT;
	if (!ret)
		c->node = NULL;
out:
	mutex_unlock(&data_mutex);
	return ret;
}

static long push_data(void __user *arg)
{
	struct mpsys_msg msg;
	struct consumer *c;
	struct mpsys_node *node;
	void *data;
	long ret;
	int count = 0;

	ret = get_msg(&msg, arg);
	if (ret)
		return ret;
	data = kmalloc(msg.size, GFP_KERNEL);
	if (!data)
		return -ENOMEM;
	if (copy_from_user(data, (void __user *)(unsigned long)msg.data,
			   msg.size)) {
		ret = -EFAULT;
		goto out;
	}

	ret = mutex_lock_interruptible(&data_mutex);
	if (ret)
		goto out;
	for (c = consumers; c < consumers + MAX_CONSUMERS; c++) {
		if (!c->file || c->id != msg.id || !c->waiting)
			continue;
		node = kmalloc(sizeof(*node) + msg.size, GFP_KERNEL);
		if (!node) {
			ret = -ENOMEM;
			break;
		}
		node->tgid = c->tgid;
		node->id = msg.id;
		node->size = msg.size;
		memcpy(node->data, data, msg.size);
		list_add_tail(&node->list, &held);
		c->waiting = false;
		c->node = node;
		count++;
	}
	mutex_unlock(&data_mutex);
	if (count) {
		wake_up_all(&data_wait);
		ret = count;
	}
out:
	kfree(data);
	return ret;
}

static long release_data(void __user *arg)
{
	struct mpsys_msg msg;
	struct consumer *c;
	struct mpsys_node *node;
	long ret;

	ret = get_msg(&msg, arg);
	if (ret)
		return ret;

	mutex_lock(&data_mutex);
	/* of a producer that is gone, and its messages with it */
	if (msg.producer != producer_tgid)
		goto out;
	c = find_consumer(current->tgid, msg.id);
	list_for_each_entry(node, &held, list) {
		if (node->tgid != current->tgid || node->id != msg.id ||
		    node->size != msg.size || (c && c->node == node))
			continue;
		hand_back(node);
		goto out;
	}
	pr_err("mpsys: no message of %d bytes to release on channel %d\n",
	       msg.size, msg.id);
out:
	mutex_unlock(&data_mutex);
	return 0;
}

static long wait_release(void __user *arg)
{
	struct mpsys_msg msg;
	struct mpsys_node *node;
	long ret;

	ret = get_msg(&msg, arg);
	if (ret)
		return ret;

	mutex_lock(&data_mutex);
	while (list_empty(&released)) {
		mutex_unlock(&data_mutex);
		ret = wait_event_interruptible(release_wait,
					       !list_empty(&released));
		if (ret)
			return ret;
		mutex_lock(&data_mutex);
	}
	node = list_first_entry(&released, struct mpsys_node, list);
	ret = put_node(&msg, node);
	if (!ret) {
		list_del(&node->list);
		kfree(node);
	}
	mutex_unlock(&data_mutex);
	return ret;
}

static long mpsys_data_ioctl(struct file *file, unsigned int cmd,
			     unsigned long arg)
{
	void __user *p = (void __user *)arg;

	switch (cmd) {
	case MPSYS_SET_PRODUCER:
		return set_producer(file);
	case MPSYS_SET_CONSUMER:
		return set_consumer(file);
	case MPSYS_GET_DATA:
		return get_data(file, p);
	case MPSYS_PUSH_DATA:
		return push_data(p);
	case MPSYS_RELEASE_DATA:
		return release_data(p);
	case MPSYS_WAIT_RELEASE:
		return wait_release(p);
	}
	return -EINVAL;
}

static void free_nodes(struct list_head *list)
{
	struct mpsys_node *node, *next;

	list_for_each_entry_safe(node, next, list, list) {
		list_del(&node->list);
		kfree(node);
	}
}

static int mpsys_data_release(struct inode *inode, struct file *file)
{
	struct mpsys_node *node, *next;
	struct consumer *c;

	mutex_lock(&data_mutex);
	for (c = consumers; c < consumers + MAX_CONSUMERS; c++) {
		if (c->file != file)
			continue;
		list_for_each_entry_safe(node, next, &held, list)
			if (node->tgid == c->tgid && node->id == c->id)
				hand_back(node);
		memset(c, 0, sizeof(*c));
	}
	/* another thread may wait with an entry this file has made */
	wake_up_all(&data_wait);

	if (producer_file == file) {
		producer_file = NULL;
		producer_tgid = 0;
		for (c = consumers; c < consumers + MAX_CONSUMERS; c++) {
			if (!c->node)
				continue;
			/* it may be on its way to this one, and must get the next */
			c->node = NULL;
			c->waiting = true;
		}
		free_nodes(&held);
		free_nodes(&released);
	}
	mutex_unlock(&data_mutex);
	return 0;
}

static const struct file_operations mpsys_data_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= mpsys_data_ioctl,
	.release	= mpsys_data_release,
};

static struct miscdevice mpsys_data_miscdev = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "mpsys_data",
	.fops	= &mpsys_data_fops,
};

int mpsys_data_init(void)
{
	int ret = misc_register(&mpsys_data_miscdev);

	if (ret)
		pr_err("mpsys: can't register mpsys_data\n");
	return ret;
}

void mpsys_data_exit(void)
{
	misc_deregister(&mpsys_data_miscdev);
	free_nodes(&held);
	free_nodes(&released);
}
