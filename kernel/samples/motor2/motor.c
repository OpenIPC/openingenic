/*
 * motor.c - Ingenic motor driver
 *
 * Copyright (C) 2015 Ingenic Semiconductor Co.,Ltd
 *       http://www.ingenic.com
 *
 * This software is licensed under the terms of the GNU General Public
 * License version 2, as published by the Free Software Foundation, and
 * may be copied, distributed, and modified under those terms.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/uaccess.h>
#include <linux/interrupt.h>

#include <soc/gpio.h>
#include "motor.h"

#define JZ_MOTOR_DRIVER_VERSION "H20171206a"

static struct motor_platform_data motors_pdata[HAS_MOTOR_CNT] = {
	{
		.name = "Horizontal motor",
		.motor_min_gpio		= HORIZONTAL_MIN_GPIO,
		.motor_max_gpio 	= HORIZONTAL_MAX_GPIO,
		.motor_gpio_level	= HORIZONTAL_GPIO_LEVEL,
		.motor_st1_gpio		= HORIZONTAL_ST1_GPIO,
		.motor_st2_gpio		= HORIZONTAL_ST2_GPIO,
		.motor_st3_gpio		= HORIZONTAL_ST3_GPIO,
		.motor_st4_gpio		= HORIZONTAL_ST4_GPIO,
	},
	{
		.name = "Vertical motor",
		.motor_min_gpio		= VERTICAL_MIN_GPIO,
		.motor_max_gpio 	= VERTICAL_MAX_GPIO,
		.motor_gpio_level	= VERTICAL_GPIO_LEVEL,
		.motor_st1_gpio		= VERTICAL_ST1_GPIO,
		.motor_st2_gpio		= VERTICAL_ST2_GPIO,
		.motor_st3_gpio		= VERTICAL_ST3_GPIO,
		.motor_st4_gpio		= VERTICAL_ST4_GPIO,
	},
};

static void motor_set_phases(struct motor_driver *motor, unsigned char phases)
{
	struct motor_platform_data *pdata = motor->pdata;

	if (gpio_is_valid(pdata->motor_st1_gpio))
		gpio_direction_output(pdata->motor_st1_gpio, !!(phases & 0x8));
	if (gpio_is_valid(pdata->motor_st2_gpio))
		gpio_direction_output(pdata->motor_st2_gpio, !!(phases & 0x4));
	if (gpio_is_valid(pdata->motor_st3_gpio))
		gpio_direction_output(pdata->motor_st3_gpio, !!(phases & 0x2));
	if (gpio_is_valid(pdata->motor_st4_gpio))
		gpio_direction_output(pdata->motor_st4_gpio, !!(phases & 0x1));
}

/* Called with slock held, or before the interrupts are there. */
static void motor_set_default(struct motor_device *mdev)
{
	int index;

	mdev->dev_state = MOTOR_OPS_STOP;
	for (index = 0; index < HAS_MOTOR_CNT; index++) {
		mdev->motors[index].state = MOTOR_OPS_STOP;
		motor_set_phases(&mdev->motors[index], 0);
	}
}

static const unsigned char step_8[8] = {
	0x08,
	0x0c,
	0x04,
	0x06,
	0x02,
	0x03,
	0x01,
	0x09
};

/* Called with slock held. */
static void motor_move_step(struct motor_device *mdev)
{
	struct motor_driver *motor;
	int index;
	int step;

	for (index = 0; index < HAS_MOTOR_CNT; index++) {
		motor = &mdev->motors[index];
		if (motor->state != MOTOR_OPS_STOP) {
			step = motor->cur_steps % 8;
			step = step < 0 ? step + 8 : step;
			motor_set_phases(motor, step_8[step]);
		} else {
			motor_set_phases(motor, 0);
		}
		if (motor->state == MOTOR_OPS_RESET)
			motor->total_steps++;
	}
}

static irqreturn_t jz_timer_interrupt(int irq, void *dev_id)
{
	struct motor_device *mdev = dev_id;
	struct motor_move *dst = &mdev->dst_move;
	struct motor_move *cur = &mdev->cur_move;
	struct motor_driver *motors = mdev->motors;
	unsigned long flags;
	int flag = 0;

	spin_lock_irqsave(&mdev->slock, flags);
	if (motors[HORIZONTAL_MOTOR].state == MOTOR_OPS_STOP
			&& motors[VERTICAL_MOTOR].state == MOTOR_OPS_STOP) {
		mdev->dev_state = MOTOR_OPS_STOP;
		motor_move_step(mdev);
		goto out;
	}

	if (mdev->dev_state == MOTOR_OPS_CRUISE) {
		motors[HORIZONTAL_MOTOR].cur_steps += motors[HORIZONTAL_MOTOR].move_dir;
		motors[VERTICAL_MOTOR].cur_steps += motors[VERTICAL_MOTOR].move_dir;
		motor_move_step(mdev);
	} else {
		while (cur->times < dst->times) {
			if (cur->one.x < dst->one.x && motors[HORIZONTAL_MOTOR].state != MOTOR_OPS_STOP) {
				motors[HORIZONTAL_MOTOR].cur_steps += motors[HORIZONTAL_MOTOR].move_dir;
				cur->one.x++;
				flag = 1;
			}
			if (cur->one.y < dst->one.y && motors[VERTICAL_MOTOR].state != MOTOR_OPS_STOP) {
				motors[VERTICAL_MOTOR].cur_steps += motors[VERTICAL_MOTOR].move_dir;
				cur->one.y++;
				flag = 1;
			}

			if (flag) {
				motor_move_step(mdev);
				break;
			}
			cur->one.x = 0;
			cur->one.y = 0;
			cur->times++;
		}

		if (cur->times == dst->times && cur->one.x == 0 && cur->one.y == 0) {
			motors[HORIZONTAL_MOTOR].state = MOTOR_OPS_STOP;
			motors[VERTICAL_MOTOR].state = MOTOR_OPS_STOP;
		}
	}
out:
	spin_unlock_irqrestore(&mdev->slock, flags);
	return IRQ_HANDLED;
}

/* Is the limit switch there and closed? */
static int motor_at_limit(struct motor_driver *motor, int gpio)
{
	return gpio_is_valid(gpio) && !!gpio_get_value(gpio) == motor->pdata->motor_gpio_level;
}

static void gpio_keys_min_timer(unsigned long _data)
{
	struct motor_driver *motor = (struct motor_driver *)_data;
	unsigned long flags;

	if (!motor_at_limit(motor, motor->pdata->motor_min_gpio))
		return;

	spin_lock_irqsave(motor->slock, flags);
	if (motor->state == MOTOR_OPS_RESET) {
		motor->reset_min_pos = 1;
		if (motor->reset_max_pos) {
			motor->max_steps = motor->total_steps;
			motor->state = MOTOR_OPS_STOP;
			complete(&motor->reset_completion);
		} else {
			motor->total_steps = 0;
		}
		motor->move_dir = MOTOR_MOVE_RIGHT_UP;
	} else if (motor->state == MOTOR_OPS_NORMAL) {
		if (motor->move_dir == MOTOR_MOVE_LEFT_DOWN)
			motor->state = MOTOR_OPS_STOP;
	} else {
		motor->move_dir = MOTOR_MOVE_RIGHT_UP;
	}

	motor->cur_steps = 0;
	motor->min_pos_irq_cnt++;
	spin_unlock_irqrestore(motor->slock, flags);
}

static irqreturn_t motor_min_gpio_interrupt(int irq, void *dev_id)
{
	struct motor_driver *motor = dev_id;

	mod_timer(&motor->min_timer, jiffies + msecs_to_jiffies(5));
	return IRQ_HANDLED;
}

static void gpio_keys_max_timer(unsigned long _data)
{
	struct motor_driver *motor = (struct motor_driver *)_data;
	unsigned long flags;

	if (!motor_at_limit(motor, motor->pdata->motor_max_gpio))
		return;

	spin_lock_irqsave(motor->slock, flags);
	if (motor->state == MOTOR_OPS_RESET) {
		motor->reset_max_pos = 1;
		if (motor->reset_min_pos) {
			motor->max_steps = motor->total_steps;
			motor->state = MOTOR_OPS_STOP;
			complete(&motor->reset_completion);
		} else {
			motor->total_steps = 0;
		}
		motor->move_dir = MOTOR_MOVE_LEFT_DOWN;
	} else if (motor->state == MOTOR_OPS_NORMAL) {
		if (motor->move_dir == MOTOR_MOVE_RIGHT_UP)
			motor->state = MOTOR_OPS_STOP;
	} else {
		motor->move_dir = MOTOR_MOVE_LEFT_DOWN;
	}

	motor->cur_steps = motor->max_steps;
	motor->max_pos_irq_cnt++;
	spin_unlock_irqrestore(motor->slock, flags);
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
INGENIC_TIMER(gpio_keys_min_timer, struct motor_driver, min_timer)
INGENIC_TIMER(gpio_keys_max_timer, struct motor_driver, max_timer)
#endif

static irqreturn_t motor_max_gpio_interrupt(int irq, void *dev_id)
{
	struct motor_driver *motor = dev_id;

	mod_timer(&motor->max_timer, jiffies + msecs_to_jiffies(5));
	return IRQ_HANDLED;
}

static inline int calc_max_divisor(int a, int b)
{
	int r = 0;

	while (b != 0) {
		r = a % b;
		a = b;
		b = r;
	}
	return a;
}

/* This and the next three are called with dev_mutex held. */
static long motor_ops_move(struct motor_device *mdev, int x, int y)
{
	struct motor_driver *motors = mdev->motors;
	struct motor_driver *hmotor = &motors[HORIZONTAL_MOTOR];
	struct motor_driver *vmotor = &motors[VERTICAL_MOTOR];
	unsigned long flags;
	int x_dir, y_dir;
	int x1, y1;
	int times = 1;

	/* they have no positive counterpart */
	if (x == INT_MIN || y == INT_MIN)
		return -EINVAL;

	if (motor_at_limit(hmotor, x > 0 ? hmotor->pdata->motor_max_gpio : hmotor->pdata->motor_min_gpio))
		x = 0;
	if (motor_at_limit(vmotor, y > 0 ? vmotor->pdata->motor_max_gpio : vmotor->pdata->motor_min_gpio))
		y = 0;

	x_dir = x > 0 ? MOTOR_MOVE_RIGHT_UP : (x < 0 ? MOTOR_MOVE_LEFT_DOWN : MOTOR_MOVE_STOP);
	y_dir = y > 0 ? MOTOR_MOVE_RIGHT_UP : (y < 0 ? MOTOR_MOVE_LEFT_DOWN : MOTOR_MOVE_STOP);
	x1 = x < 0 ? 0 - x : x;
	y1 = y < 0 ? 0 - y : y;

	if (x1 == 0 && y1 == 0)
		return 0;
	if (x1 != 0 && y1 != 0)
		times = calc_max_divisor(x1, y1);

	spin_lock_irqsave(&mdev->slock, flags);
	mdev->dev_state = MOTOR_OPS_NORMAL;
	mdev->dst_move.one.x = x1 / times;
	mdev->dst_move.one.y = y1 / times;
	mdev->dst_move.times = times;
	mdev->cur_move.one.x = 0;
	mdev->cur_move.one.y = 0;
	mdev->cur_move.times = 0;
	hmotor->state = MOTOR_OPS_NORMAL;
	hmotor->move_dir = x_dir;
	vmotor->state = MOTOR_OPS_NORMAL;
	vmotor->move_dir = y_dir;
	spin_unlock_irqrestore(&mdev->slock, flags);

	motor_tcu_enable(mdev->tcu);
	return 0;
}

static long motor_ops_cruise(struct motor_device *mdev)
{
	unsigned long flags;
	struct motor_driver *motors = mdev->motors;

	spin_lock_irqsave(&mdev->slock, flags);
	mdev->dev_state = MOTOR_OPS_CRUISE;
	motors[HORIZONTAL_MOTOR].state = MOTOR_OPS_CRUISE;
	motors[VERTICAL_MOTOR].state = MOTOR_OPS_CRUISE;
	spin_unlock_irqrestore(&mdev->slock, flags);

	motor_tcu_enable(mdev->tcu);
	return 0;
}

static long motor_ops_goback(struct motor_device *mdev)
{
	struct motor_driver *motors = mdev->motors;
	unsigned long flags;
	int dx, dy;

	spin_lock_irqsave(&mdev->slock, flags);
	dx = (motors[HORIZONTAL_MOTOR].max_steps >> 1) - motors[HORIZONTAL_MOTOR].cur_steps;
	dy = (motors[VERTICAL_MOTOR].max_steps >> 1) - motors[VERTICAL_MOTOR].cur_steps;
	spin_unlock_irqrestore(&mdev->slock, flags);

	return motor_ops_move(mdev, dx, dy);
}

/* Without dev_mutex, so that it also ends a MOTOR_RESET of another thread. */
static void motor_ops_stop(struct motor_device *mdev)
{
	unsigned long flags;
	int index;

	motor_tcu_disable(mdev->tcu);

	spin_lock_irqsave(&mdev->slock, flags);
	mdev->reset_stopped = 1;
	for (index = 0; index < HAS_MOTOR_CNT; index++) {
		if (mdev->motors[index].state == MOTOR_OPS_RESET)
			complete(&mdev->motors[index].reset_completion);
	}
	motor_set_default(mdev);
	spin_unlock_irqrestore(&mdev->slock, flags);
}

static void motor_get_message(struct motor_device *mdev, struct motor_message *msg)
{
	struct motor_driver *motors = mdev->motors;
	unsigned long flags;

	spin_lock_irqsave(&mdev->slock, flags);
	msg->x = motors[HORIZONTAL_MOTOR].cur_steps;
	msg->y = motors[VERTICAL_MOTOR].cur_steps;
	msg->speed = mdev->tcu_speed;
	if (mdev->dev_state == MOTOR_OPS_STOP)
		msg->status = MOTOR_IS_STOP;
	else
		msg->status = MOTOR_IS_RUNNING;
	spin_unlock_irqrestore(&mdev->slock, flags);
}

static inline int motor_ops_reset_check_params(struct motor_reset_data *rdata)
{
	if (rdata->x_max_steps == 0 || rdata->y_max_steps == 0)
		return -1;
	if (rdata->x_max_steps > INT_MAX || rdata->y_max_steps > INT_MAX)
		return -1;
	if (rdata->x_max_steps < rdata->x_cur_step || rdata->y_max_steps < rdata->y_cur_step)
		return -1;
	return 0;
}

/* Let both motors run from limit to limit and count the steps. */
static long motor_find_limits(struct motor_device *mdev)
{
	struct motor_driver *motor;
	unsigned long flags;
	int index;
	long ret;

	spin_lock_irqsave(&mdev->slock, flags);
	for (index = 0; index < HAS_MOTOR_CNT; index++) {
		motor = &mdev->motors[index];
		if (motor_at_limit(motor, motor->pdata->motor_max_gpio))
			motor->move_dir = MOTOR_MOVE_LEFT_DOWN;
		else
			motor->move_dir = MOTOR_MOVE_RIGHT_UP;
		motor->state = MOTOR_OPS_RESET;
		motor->max_steps = 0x0fffffff;
		motor->cur_steps = 0x00ffffff;
		motor->min_pos_irq_cnt = 0;
		motor->max_pos_irq_cnt = 0;
		motor->reset_max_pos = 0;
		motor->reset_min_pos = 0;
		/* a reset that timed out may have left it completed */
		init_completion(&motor->reset_completion);
	}
	mdev->dst_move.one.x = 0x0fffffff;
	mdev->dst_move.one.y = 0x0fffffff;
	mdev->dst_move.times = 1;
	mdev->cur_move.one.x = 0;
	mdev->cur_move.one.y = 0;
	mdev->cur_move.times = 0;
	mdev->dev_state = MOTOR_OPS_RESET;
	spin_unlock_irqrestore(&mdev->slock, flags);

	motor_tcu_enable(mdev->tcu);

	for (index = 0; index < HAS_MOTOR_CNT; index++) {
		ret = wait_for_completion_killable_timeout(&mdev->motors[index].reset_completion,
							   msecs_to_jiffies(150000));
		if (ret == 0)
			return -ETIMEDOUT;
		if (ret < 0)
			return -EINTR;
	}
	return 0;
}

static long motor_ops_reset(struct motor_device *mdev, struct motor_reset_data *rdata)
{
	unsigned long flags;
	long ret;
	int times = 0;
	struct motor_message msg;

	mdev->reset_stopped = 0;
	if (motor_ops_reset_check_params(rdata) == 0) {
		/* app set max steps and current pos */
		spin_lock_irqsave(&mdev->slock, flags);
		mdev->motors[HORIZONTAL_MOTOR].max_steps = rdata->x_max_steps;
		mdev->motors[HORIZONTAL_MOTOR].cur_steps = rdata->x_cur_step;
		mdev->motors[VERTICAL_MOTOR].max_steps = rdata->y_max_steps;
		mdev->motors[VERTICAL_MOTOR].cur_steps = rdata->y_cur_step;
		spin_unlock_irqrestore(&mdev->slock, flags);
	} else {
		/* driver calculate max steps. */
		ret = motor_find_limits(mdev);
		if (ret)
			goto exit;
		if (mdev->reset_stopped) {
			ret = -ECANCELED;
			goto exit;
		}
	}

	ret = motor_ops_goback(mdev);
	if (ret)
		goto exit;

	do {
		msleep(10);
		if (mdev->reset_stopped) {
			ret = -ECANCELED;
			goto exit;
		}
		motor_get_message(mdev, &msg);
		times++;
		if (times > 1000) {
			dev_err(mdev->dev, "the motors did not reach the middle in time\n");
			ret = -ETIMEDOUT;
			goto exit;
		}
	} while (msg.status == MOTOR_IS_RUNNING);

	/* sync data */
	rdata->x_max_steps	= mdev->motors[HORIZONTAL_MOTOR].max_steps;
	rdata->x_cur_step	= mdev->motors[HORIZONTAL_MOTOR].cur_steps;
	rdata->y_max_steps	= mdev->motors[VERTICAL_MOTOR].max_steps;
	rdata->y_cur_step	= mdev->motors[VERTICAL_MOTOR].cur_steps;

exit:
	motor_tcu_disable(mdev->tcu);
	msleep(10);
	spin_lock_irqsave(&mdev->slock, flags);
	motor_set_default(mdev);
	spin_unlock_irqrestore(&mdev->slock, flags);
	return ret;
}

static int motor_speed(struct motor_device *mdev, int speed)
{
	if ((speed < MOTOR_MIN_SPEED) || (speed > MOTOR_MAX_SPEED))
		return -EINVAL;

	mdev->tcu_speed = speed;
	motor_tcu_set_period(mdev->tcu, MOTOR_TCU_RATE / speed);
	return 0;
}

static int motor_open(struct inode *inode, struct file *file)
{
	struct miscdevice *dev = file->private_data;
	struct motor_device *mdev = container_of(dev, struct motor_device, misc_dev);

	if (test_and_set_bit(0, &mdev->flag))
		return -EBUSY;
	return 0;
}

static int motor_release(struct inode *inode, struct file *file)
{
	struct miscdevice *dev = file->private_data;
	struct motor_device *mdev = container_of(dev, struct motor_device, misc_dev);

	motor_ops_stop(mdev);
	clear_bit(0, &mdev->flag);
	return 0;
}

static long motor_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct miscdevice *dev = filp->private_data;
	struct motor_device *mdev = container_of(dev, struct motor_device, misc_dev);
	void __user *argp = (void __user *)arg;
	struct motor_reset_data rdata;
	struct motor_message msg;
	struct motors_steps dst;
	int speed;
	long ret = 0;

	switch (cmd) {
	case MOTOR_STOP:
		motor_ops_stop(mdev);
		break;
	case MOTOR_RESET:
		if (copy_from_user(&rdata, argp, sizeof(rdata)))
			return -EFAULT;
		if (mutex_lock_killable(&mdev->dev_mutex))
			return -EINTR;
		ret = motor_ops_reset(mdev, &rdata);
		mutex_unlock(&mdev->dev_mutex);
		if (!ret && copy_to_user(argp, &rdata, sizeof(rdata)))
			ret = -EFAULT;
		break;
	case MOTOR_MOVE:
		if (copy_from_user(&dst, argp, sizeof(dst)))
			return -EFAULT;
		if (mutex_lock_killable(&mdev->dev_mutex))
			return -EINTR;
		ret = motor_ops_move(mdev, dst.x, dst.y);
		mutex_unlock(&mdev->dev_mutex);
		break;
	case MOTOR_GET_STATUS:
		motor_get_message(mdev, &msg);
		if (copy_to_user(argp, &msg, sizeof(msg)))
			ret = -EFAULT;
		break;
	case MOTOR_SPEED:
		if (copy_from_user(&speed, argp, sizeof(speed)))
			return -EFAULT;
		ret = motor_speed(mdev, speed);
		break;
	case MOTOR_GOBACK:
		if (mutex_lock_killable(&mdev->dev_mutex))
			return -EINTR;
		ret = motor_ops_goback(mdev);
		mutex_unlock(&mdev->dev_mutex);
		break;
	case MOTOR_CRUISE:
		if (mutex_lock_killable(&mdev->dev_mutex))
			return -EINTR;
		ret = motor_ops_cruise(mdev);
		mutex_unlock(&mdev->dev_mutex);
		break;
	default:
		return -ENOTTY;
	}

	return ret;
}

static const struct file_operations motor_fops = {
	.owner = THIS_MODULE,
	.open = motor_open,
	.release = motor_release,
	.unlocked_ioctl = motor_ioctl,
};

static int motor_info_show(struct seq_file *m, void *v)
{
	struct motor_device *mdev = m->private;
	struct motor_message msg;
	int index;

	seq_printf(m, "The version of Motor driver is %s\n", JZ_MOTOR_DRIVER_VERSION);
	seq_printf(m, "Motor driver is %s\n", mdev->flag ? "opened" : "closed");
	seq_printf(m, "The max speed is %d and the min speed is %d\n", MOTOR_MAX_SPEED, MOTOR_MIN_SPEED);
	motor_get_message(mdev, &msg);
	seq_printf(m, "The status of motor is %s\n", msg.status ? "running" : "stop");
	seq_printf(m, "The pos of motor is (%d, %d)\n", msg.x, msg.y);
	seq_printf(m, "The speed of motor is %d\n", msg.speed);

	for (index = 0; index < HAS_MOTOR_CNT; index++) {
		seq_printf(m, "## motor is %s ##\n", mdev->motors[index].pdata->name);
		seq_printf(m, "max steps %d\n", mdev->motors[index].max_steps);
		seq_printf(m, "motor direction %d\n", mdev->motors[index].move_dir);
		seq_printf(m, "motor state %d(normal; cruise; reset)\n", mdev->motors[index].state);
		seq_printf(m, "the irq's counter of max pos is %d\n", mdev->motors[index].max_pos_irq_cnt);
		seq_printf(m, "the irq's counter of min pos is %d\n", mdev->motors[index].min_pos_irq_cnt);
	}
	return 0;
}

static int motor_info_open(struct inode *inode, struct file *file)
{
	return single_open_size(file, motor_info_show, PDE_DATA(inode), 1024);
}

static const struct file_operations motor_info_fops = {
	.owner = THIS_MODULE,
	.read = seq_read,
	.open = motor_info_open,
	.llseek = seq_lseek,
	.release = single_release,
};

/* The GPIOs go back by themselves when probe fails or after remove. */
static int motor_request_gpios(struct device *dev, struct motor_platform_data *pdata)
{
	const struct {
		int gpio;
		const char *name;
	} pins[] = {
		{ pdata->motor_min_gpio, "motor_min_gpio" },
		{ pdata->motor_max_gpio, "motor_max_gpio" },
		{ pdata->motor_st1_gpio, "motor_st1_gpio" },
		{ pdata->motor_st2_gpio, "motor_st2_gpio" },
		{ pdata->motor_st3_gpio, "motor_st3_gpio" },
		{ pdata->motor_st4_gpio, "motor_st4_gpio" },
	};
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(pins); i++) {
		if (!gpio_is_valid(pins[i].gpio))
			continue;
		ret = devm_gpio_request(dev, pins[i].gpio, pins[i].name);
		if (ret) {
			dev_err(dev, "request %s (%d) error %d\n", pins[i].name, pins[i].gpio, ret);
			return ret;
		}
	}
	return 0;
}

static int motor_request_limit_irq(struct device *dev, struct motor_driver *motor, int gpio,
				   irq_handler_t handler, const char *name)
{
	int irq, ret;

	if (!gpio_is_valid(gpio))
		return 0;

	irq = gpio_to_irq(gpio);
	if (irq <= 0) {
		dev_err(dev, "no interrupt for %s\n", name);
		return irq ? irq : -ENXIO;
	}
	ret = request_irq(irq, handler,
			  motor->pdata->motor_gpio_level ? IRQF_TRIGGER_RISING : IRQF_TRIGGER_FALLING,
			  name, motor);
	if (ret) {
		dev_err(dev, "request interrupt of %s error %d\n", name, ret);
		return ret;
	}
	return irq;
}

static void motor_free_limit_irqs(struct motor_device *mdev)
{
	struct motor_driver *motor;
	int i;

	for (i = 0; i < HAS_MOTOR_CNT; i++) {
		motor = &mdev->motors[i];
		if (motor->min_pos_irq > 0)
			free_irq(motor->min_pos_irq, motor);
		if (motor->max_pos_irq > 0)
			free_irq(motor->max_pos_irq, motor);
		/* the interrupts start the timers, so these come second */
		del_timer_sync(&motor->min_timer);
		del_timer_sync(&motor->max_timer);
	}
}

static int motor_probe(struct platform_device *pdev)
{
	int i, ret = 0;
	struct motor_device *mdev;
	struct motor_driver *motor;

	mdev = devm_kzalloc(&pdev->dev, sizeof(struct motor_device), GFP_KERNEL);
	if (!mdev)
		return -ENOMEM;

	mdev->dev = &pdev->dev;
	mdev->tcu = motor_tcu_get(pdev);
	if (!mdev->tcu) {
		dev_err(&pdev->dev, "Failed to get the timer channel\n");
		return -ENOENT;
	}
	mdev->tcu_speed = MOTOR_MAX_SPEED;
	mutex_init(&mdev->dev_mutex);
	spin_lock_init(&mdev->slock);
	platform_set_drvdata(pdev, mdev);

	for (i = 0; i < HAS_MOTOR_CNT; i++) {
		motor = &mdev->motors[i];
		motor->pdata = &motors_pdata[i];
		motor->slock = &mdev->slock;
		motor->move_dir	= MOTOR_MOVE_STOP;
		init_completion(&motor->reset_completion);
		setup_timer(&motor->min_timer,
			    gpio_keys_min_timer, (unsigned long)motor);
		setup_timer(&motor->max_timer,
			    gpio_keys_max_timer, (unsigned long)motor);

		ret = motor_request_gpios(&pdev->dev, motor->pdata);
		if (ret)
			return ret;
	}
	motor_set_default(mdev);

	for (i = 0; i < HAS_MOTOR_CNT; i++) {
		motor = &mdev->motors[i];
		ret = motor_request_limit_irq(&pdev->dev, motor, motor->pdata->motor_min_gpio,
					      motor_min_gpio_interrupt, "motor_min_gpio");
		if (ret < 0)
			goto error_limit_irq;
		motor->min_pos_irq = ret;
		ret = motor_request_limit_irq(&pdev->dev, motor, motor->pdata->motor_max_gpio,
					      motor_max_gpio_interrupt, "motor_max_gpio");
		if (ret < 0)
			goto error_limit_irq;
		motor->max_pos_irq = ret;
	}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
	jzgpio_set_func(GPIO_PORT_C, GPIO_PULL_UP, 1 << 13);
	jzgpio_set_func(GPIO_PORT_C, GPIO_PULL_UP, 1 << 14);
	jzgpio_set_func(GPIO_PORT_C, GPIO_PULL_UP, 1 << 18);
#else
	jzgpio_ctrl_pull(GPIO_PORT_C, 1, 1 << 13);
	jzgpio_ctrl_pull(GPIO_PORT_C, 1, 1 << 14);
	jzgpio_ctrl_pull(GPIO_PORT_C, 1, 1 << 18);
#endif

	motor_tcu_setup(mdev->tcu, MOTOR_TCU_RATE / mdev->tcu_speed);
	mdev->run_step_irq = motor_tcu_irq(pdev, mdev->tcu);
	if (mdev->run_step_irq < 0) {
		ret = mdev->run_step_irq;
		dev_err(&pdev->dev, "Failed to get platform irq: %d\n", ret);
		goto error_step_irq;
	}

	ret = request_irq(mdev->run_step_irq, jz_timer_interrupt, 0,
				"jz_timer_interrupt", mdev);
	if (ret) {
		dev_err(&pdev->dev, "Failed to run request_irq() !\n");
		goto error_step_irq;
	}

	mdev->misc_dev.minor = MISC_DYNAMIC_MINOR;
	mdev->misc_dev.name = "motor";
	mdev->misc_dev.fops = &motor_fops;
	ret = misc_register(&mdev->misc_dev);
	if (ret < 0) {
		dev_err(&pdev->dev, "misc_register failed\n");
		goto error_misc_register;
	}

	/* debug info */
	mdev->proc = jz_proc_mkdir("motor");
	if (!mdev->proc || !proc_create_data("motor_info", S_IRUGO, mdev->proc, &motor_info_fops, mdev))
		dev_warn(&pdev->dev, "create motor_info failed!\n");

	return 0;

error_misc_register:
	free_irq(mdev->run_step_irq, mdev);
error_step_irq:
	motor_tcu_shutdown(mdev->tcu);
error_limit_irq:
	motor_free_limit_irqs(mdev);
	return ret;
}

static int motor_remove(struct platform_device *pdev)
{
	struct motor_device *mdev = platform_get_drvdata(pdev);

	if (mdev->proc)
		proc_remove(mdev->proc);
	misc_deregister(&mdev->misc_dev);

	motor_tcu_shutdown(mdev->tcu);
	free_irq(mdev->run_step_irq, mdev);
	motor_free_limit_irqs(mdev);
	mutex_destroy(&mdev->dev_mutex);
	return 0;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
static const struct of_device_id motor_match[] = {
	{ .compatible = "ingenic,tcu_chn2", },
	{}
};
#endif

static struct platform_driver motor_driver = {
	.probe = motor_probe,
	.remove = motor_remove,
	.driver = {
		.name	= "tcu_chn2",
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
		.of_match_table = motor_match,
#endif
		.owner	= THIS_MODULE,
		.suppress_bind_attrs = true,
	}
};

static int __init motor_init(void)
{
	return platform_driver_register(&motor_driver);
}

static void __exit motor_exit(void)
{
	platform_driver_unregister(&motor_driver);
}

module_init(motor_init);
module_exit(motor_exit);

MODULE_LICENSE("GPL");
