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
#include <linux/wait.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/uaccess.h>
#include <linux/interrupt.h>

#include <soc/gpio.h>
#include "motor.h"
#include "ms419xx_spi_dev.h"

#ifndef fallthrough
#define fallthrough do {} while (0)	/* fall through */
#endif

#define JZ_MOTOR_DRIVER_VERSION "H20181015a"

static unsigned int hmaxstep = 967;
module_param(hmaxstep, uint, S_IRUGO);
MODULE_PARM_DESC(hmaxstep, "The max steps of horizontal motor");

static unsigned int vmaxstep = 187;
module_param(vmaxstep, uint, S_IRUGO);
MODULE_PARM_DESC(vmaxstep, "The max steps of vertical motor");

static unsigned int hdir = 0;
module_param(hdir, uint, S_IRUGO);
MODULE_PARM_DESC(hdir, "The left is forward when hdir is 0; The left is opposite when hdir is 1");

static unsigned int vdir = 0;
module_param(vdir, uint, S_IRUGO);
MODULE_PARM_DESC(vdir, "The down is forward when vdir is 0; The down is opposite when vdir is 1");

static const char * const motor_names[HAS_MOTOR_CNT] = {
	"Horizontal motor",
	"Vertical motor",
};

/* The register of the chip that holds direction and steps per VDFZ of each motor. */
static const int motor_regs[HAS_MOTOR_CNT] = { 0x24, 0x29 };

static irqreturn_t jz_timer_interrupt(int irq, void *dev_id)
{
	struct motor_device *mdev = dev_id;
	struct motor_driver *motors = mdev->motors;
	irqreturn_t ret = IRQ_HANDLED;
	unsigned long flags;
	bool fall_edge = false;
	int i = 0;

	spin_lock_irqsave(&mdev->slock, flags);
	/* operate VDFZ */
	if (mdev->vdfz_valid) {
		if (mdev->vdfz_state) {
			gpio_direction_output(MS419XX_VDFZ_GPIO, 0);
			mdev->vdfz_state = 0;
			fall_edge = true;
		} else {
			gpio_direction_output(MS419XX_VDFZ_GPIO, 1);
			mdev->vdfz_state = 1;
		}
	} else {
		gpio_direction_output(MS419XX_VDFZ_GPIO, 0);
		mdev->vdfz_state = 0;
	}

	/* VDFZ is fall edge */
	if (fall_edge) {
		/* operate register */
		if (mdev->reg_state == REGISTER_SYNC)
			mdev->reg_state = REGISTER_UPDATE;
		for (i = 0; i < HAS_MOTOR_CNT; i++) {
			if (mdev->reg_state == REGISTER_UPDATE)
				motors[i].move_dir = motors[i].move_dir_prebuild;
			motors[i].cur_steps += motors[i].move_dir == MOTOR_MOVE_STOP ? 0 : 1;
			motors[i].cur_position += motors[i].move_dir;
		}

		/* update motor's position */
		if (mdev->mode == MOTOR_OPS_CRUISE) {
			for (i = 0; i < HAS_MOTOR_CNT; i++) {
				if (motors[i].cur_position <= 0) {
					motors[i].move_dir_prebuild = MOTOR_MOVE_RIGHT_UP;
					motors[i].cur_position = 0;
					mdev->reg_state = REGISTER_CHANGE;
				}
				if (motors[i].cur_position >= motors[i].max_position) {
					motors[i].move_dir_prebuild = MOTOR_MOVE_LEFT_DOWN;
					motors[i].cur_position = motors[i].max_position;
					mdev->reg_state = REGISTER_CHANGE;
				}
			}
		} else {
			/* normal mode */
			for (i = 0; i < HAS_MOTOR_CNT; i++) {
				if (motors[i].move_dir == MOTOR_MOVE_STOP)
					continue;

				if (motors[i].cur_position <= 0) {
					motors[i].move_dir_prebuild = MOTOR_MOVE_STOP;
					motors[i].cur_position = 0;
					mdev->reg_state = REGISTER_CHANGE;
				} else if (motors[i].cur_position >= motors[i].max_position) {
					motors[i].move_dir_prebuild = MOTOR_MOVE_STOP;
					motors[i].cur_position = motors[i].max_position;
					mdev->reg_state = REGISTER_CHANGE;
				} else if (motors[i].cur_steps == motors[i].dst_steps) {
					motors[i].move_dir_prebuild = MOTOR_MOVE_STOP;
					mdev->reg_state = REGISTER_CHANGE;
				}
			}
		}
	}

	switch (mdev->reg_state) {
	case REGISTER_CHANGE:
		mdev->vdfz_valid = 0;
		ret = IRQ_WAKE_THREAD;
		break;
	case REGISTER_UPDATE:
		mdev->reg_state = REGISTER_NOCHANGE;
		fallthrough;
	case REGISTER_NOCHANGE:
		if (motors[HORIZONTAL_MOTOR].move_dir == MOTOR_MOVE_STOP && motors[VERTICAL_MOTOR].move_dir == MOTOR_MOVE_STOP) {
			mdev->vdfz_valid = 0;
			ret = IRQ_WAKE_THREAD;
		}
		break;
	default:
		break;
	}
	spin_unlock_irqrestore(&mdev->slock, flags);

	return ret;
}

static int direction_to_motor(unsigned int motor, int direction)
{
	/* does the motor have to run forward for left or down? */
	bool forward = (motor == HORIZONTAL_MOTOR) ? hdir == MOTOR_LEFT_FORWARD : vdir == MOTOR_DOWN_FORWARD;

	if (direction == MOTOR_MOVE_STOP)
		return MS419XX_STOP;
	if (direction != MOTOR_MOVE_LEFT_DOWN)
		forward = !forward;
	return forward ? MS419XX_FORWARD : MS419XX_REVERSE;
}

/* The part of the interrupt that may sleep: writes the directions to the chip, stops the timer. */
static irqreturn_t jz_timer_thread_handle(int this_irq, void *dev_id)
{
	unsigned long flags;
	struct motor_device *mdev = dev_id;
	struct motor_driver *motors = mdev->motors;
	enum motor_direction dir[HAS_MOTOR_CNT];
	bool change, idle;
	int i;

	spin_lock_irqsave(&mdev->slock, flags);
	change = mdev->reg_state == REGISTER_CHANGE;
	for (i = 0; i < HAS_MOTOR_CNT; i++)
		dir[i] = motors[i].move_dir_prebuild;
	spin_unlock_irqrestore(&mdev->slock, flags);

	if (change) {
		for (i = 0; i < HAS_MOTOR_CNT; i++) {
			if (motors[i].reg_dir == dir[i])
				continue;
			/* after an error the next timer interrupt tries again */
			if (jz_spidev_write(motor_regs[i], 1, direction_to_motor(i, dir[i]), 2))
				return IRQ_HANDLED;
			motors[i].reg_dir = dir[i];
		}

		spin_lock_irqsave(&mdev->slock, flags);
		/* if a new order came meanwhile, the next timer interrupt writes it */
		if (motors[HORIZONTAL_MOTOR].move_dir_prebuild == dir[HORIZONTAL_MOTOR] &&
				motors[VERTICAL_MOTOR].move_dir_prebuild == dir[VERTICAL_MOTOR]) {
			mdev->reg_state = REGISTER_SYNC;
			mdev->vdfz_valid = 1;
		}
		spin_unlock_irqrestore(&mdev->slock, flags);
		return IRQ_HANDLED;
	}

	/* dev_mutex: a new move must not start the timer between the check and the stop */
	mutex_lock(&mdev->dev_mutex);
	spin_lock_irqsave(&mdev->slock, flags);
	idle = mdev->reg_state == REGISTER_NOCHANGE &&
		motors[HORIZONTAL_MOTOR].move_dir == MOTOR_MOVE_STOP &&
		motors[VERTICAL_MOTOR].move_dir == MOTOR_MOVE_STOP;
	spin_unlock_irqrestore(&mdev->slock, flags);
	if (idle) {
		motor_tcu_disable(mdev->tcu);
		mdev->running = 0;
		wake_up_all(&mdev->stop_wait);
	}
	mutex_unlock(&mdev->dev_mutex);

	return IRQ_HANDLED;
}

static long motor_ops_move(struct motor_device *mdev, int x, int y, int block)
{
	struct motor_driver *motors = mdev->motors;
	const int want[HAS_MOTOR_CNT] = { x, y };
	struct motor_driver *motor;
	unsigned long flags;
	int i, steps;

	/* they have no positive counterpart */
	if (x == INT_MIN || y == INT_MIN)
		return -EINVAL;

	mutex_lock(&mdev->dev_mutex);
	spin_lock_irqsave(&mdev->slock, flags);
	mdev->mode = MOTOR_OPS_NORMAL;
	for (i = 0; i < HAS_MOTOR_CNT; i++) {
		motor = &motors[i];
		steps = want[i];
		if (steps > 0) {
			if (motor->cur_position >= motor->max_position)
				steps = 0;
		} else if (motor->cur_position <= 0) {
			steps = 0;
		}

		if (steps > 0)
			motor->move_dir_prebuild = MOTOR_MOVE_RIGHT_UP;
		else if (steps < 0)
			motor->move_dir_prebuild = MOTOR_MOVE_LEFT_DOWN;
		else
			motor->move_dir_prebuild = MOTOR_MOVE_STOP;
		if (motor->move_dir_prebuild != motor->move_dir)
			mdev->reg_state = REGISTER_CHANGE;
		motor->dst_steps = steps < 0 ? 0 - steps : steps;
		motor->cur_steps = 0;
	}
	/* the chip may hold an order that did not begin yet */
	if (mdev->reg_state == REGISTER_SYNC)
		mdev->reg_state = REGISTER_CHANGE;
	spin_unlock_irqrestore(&mdev->slock, flags);

	mdev->running = 1;
	motor_tcu_enable(mdev->tcu);
	mutex_unlock(&mdev->dev_mutex);

	if (block && !wait_event_timeout(mdev->stop_wait, !mdev->running, msecs_to_jiffies(15000)))
		return -ETIMEDOUT;
	return 0;
}

/* Without op_mutex, so that it also ends a MOTOR_RESET of another thread. */
static long motor_ops_stop(struct motor_device *mdev)
{
	long ret;

	mdev->stopped = 1;
	if (!mdev->running)
		return 0;

	ret = motor_ops_move(mdev, 0, 0, 1);
	if (ret == -ETIMEDOUT) {
		/* the chip can't be reached, don't let the timer try for ever */
		mutex_lock(&mdev->dev_mutex);
		motor_tcu_disable(mdev->tcu);
		mdev->running = 0;
		mutex_unlock(&mdev->dev_mutex);
	}
	return ret;
}

static long motor_ops_goback(struct motor_device *mdev)
{
	unsigned long flags;
	struct motor_driver *motors = mdev->motors;
	int dx, dy;

	spin_lock_irqsave(&mdev->slock, flags);
	dx = (motors[HORIZONTAL_MOTOR].max_position >> 1) - motors[HORIZONTAL_MOTOR].cur_position;
	dy = (motors[VERTICAL_MOTOR].max_position >> 1) - motors[VERTICAL_MOTOR].cur_position;
	spin_unlock_irqrestore(&mdev->slock, flags);

	mdev->cruise_xdir = dx > 0 ? MOTOR_MOVE_RIGHT_UP : MOTOR_MOVE_LEFT_DOWN;
	mdev->cruise_ydir = dy > 0 ? MOTOR_MOVE_RIGHT_UP : MOTOR_MOVE_LEFT_DOWN;
	return motor_ops_move(mdev, dx, dy, 0);
}

static long motor_ops_cruise(struct motor_device *mdev)
{
	unsigned long flags;
	struct motor_driver *motors = mdev->motors;
	long ret;

	ret = motor_ops_goback(mdev);
	if (ret)
		return ret;

	mutex_lock(&mdev->dev_mutex);
	spin_lock_irqsave(&mdev->slock, flags);
	mdev->mode = MOTOR_OPS_CRUISE;
	motors[HORIZONTAL_MOTOR].move_dir_prebuild = mdev->cruise_xdir;
	motors[VERTICAL_MOTOR].move_dir_prebuild = mdev->cruise_ydir;
	mdev->reg_state = REGISTER_CHANGE;
	spin_unlock_irqrestore(&mdev->slock, flags);
	mdev->running = 1;
	motor_tcu_enable(mdev->tcu);
	mutex_unlock(&mdev->dev_mutex);
	return 0;
}

static void motor_get_message(struct motor_device *mdev, struct motor_message *msg)
{
	struct motor_driver *motors = mdev->motors;
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mdev->slock, flags);
	msg->x = motors[HORIZONTAL_MOTOR].cur_steps;
	msg->y = motors[VERTICAL_MOTOR].cur_steps;
	msg->speed = mdev->tcu_speed;
	msg->status = MOTOR_IS_STOP;
	/* a move that is ordered but did not begin yet counts as running, too */
	for (i = 0; i < HAS_MOTOR_CNT; i++)
		if (motors[i].move_dir != MOTOR_MOVE_STOP || motors[i].move_dir_prebuild != MOTOR_MOVE_STOP)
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

static long motor_ops_reset(struct motor_device *mdev, struct motor_reset_data *rdata)
{
	static const struct {
		int reg;
		int value;
	} init[] = {
		{ 0x20, 0x1e01 },
		{ 0x22, 0x0001 },
		{ 0x27, 0x0001 },
		{ 0x23, 0xa0a0 },	// AB PWM duty
		{ 0x28, 0xa0a0 },	// CD PWM duty
		{ 0x25, 0x0100 },	// INTCTAB, when frequenc division is 64, the time is 4.1ms pre angle.
		{ 0x2a, 0x0100 },	// INTCTCD,
	};
	unsigned long flags;
	long ret = 0;
	int times = 0;
	int i;
	struct motor_message msg;

	mdev->stopped = 0;
	for (i = 0; i < ARRAY_SIZE(init); i++) {
		ret = jz_spidev_write(init[i].reg, 1, init[i].value, 2);
		if (ret)
			return ret;
	}

	if (motor_ops_reset_check_params(rdata) == 0) {
		/* app set max steps and current pos */
		spin_lock_irqsave(&mdev->slock, flags);
		mdev->motors[HORIZONTAL_MOTOR].max_position = rdata->x_max_steps;
		mdev->motors[HORIZONTAL_MOTOR].cur_position = rdata->x_cur_step;
		mdev->motors[VERTICAL_MOTOR].max_position = rdata->y_max_steps;
		mdev->motors[VERTICAL_MOTOR].cur_position = rdata->y_cur_step;
		spin_unlock_irqrestore(&mdev->slock, flags);
	} else {
		ret = motor_ops_move(mdev, mdev->motors[HORIZONTAL_MOTOR].max_position, mdev->motors[VERTICAL_MOTOR].max_position, 1);
		if (ret)
			goto exit;
		if (mdev->stopped) {
			ret = -ECANCELED;
			goto exit;
		}
	}

	ret = motor_ops_goback(mdev);
	if (ret)
		goto exit;

	do {
		msleep(10);
		if (mdev->stopped) {
			/* the stop may have come just before the move above */
			motor_ops_stop(mdev);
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
	rdata->x_max_steps	= mdev->motors[HORIZONTAL_MOTOR].max_position;
	rdata->x_cur_step	= mdev->motors[HORIZONTAL_MOTOR].cur_position;
	rdata->y_max_steps	= mdev->motors[VERTICAL_MOTOR].max_position;
	rdata->y_cur_step	= mdev->motors[VERTICAL_MOTOR].cur_position;

exit:
	msleep(10);
	return ret;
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
		ret = motor_ops_stop(mdev);
		break;
	case MOTOR_RESET:
		if (copy_from_user(&rdata, argp, sizeof(rdata)))
			return -EFAULT;
		if (mutex_lock_killable(&mdev->op_mutex))
			return -EINTR;
		ret = motor_ops_reset(mdev, &rdata);
		mutex_unlock(&mdev->op_mutex);
		if (!ret && copy_to_user(argp, &rdata, sizeof(rdata)))
			ret = -EFAULT;
		break;
	case MOTOR_MOVE:
		if (copy_from_user(&dst, argp, sizeof(dst)))
			return -EFAULT;
		if (mutex_lock_killable(&mdev->op_mutex))
			return -EINTR;
		ret = motor_ops_move(mdev, dst.x, dst.y, 0);
		mutex_unlock(&mdev->op_mutex);
		break;
	case MOTOR_GET_STATUS:
		motor_get_message(mdev, &msg);
		if (copy_to_user(argp, &msg, sizeof(msg)))
			ret = -EFAULT;
		break;
	case MOTOR_SPEED:
		/* As in the SDK this is accepted but has no effect, the speed is fixed. */
		if (copy_from_user(&speed, argp, sizeof(speed)))
			return -EFAULT;
		break;
	case MOTOR_GOBACK:
		if (mutex_lock_killable(&mdev->op_mutex))
			return -EINTR;
		ret = motor_ops_goback(mdev);
		mutex_unlock(&mdev->op_mutex);
		break;
	case MOTOR_CRUISE:
		if (mutex_lock_killable(&mdev->op_mutex))
			return -EINTR;
		ret = motor_ops_cruise(mdev);
		mutex_unlock(&mdev->op_mutex);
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
	seq_printf(m, "Motor mode is %s (normal; cruise)\n", mdev->mode == MOTOR_OPS_NORMAL ? "normal" : "cruise");
	seq_printf(m, "The max speed is %d and the min speed is %d\n", MOTOR_MAX_SPEED, MOTOR_MIN_SPEED);
	motor_get_message(mdev, &msg);
	seq_printf(m, "The status of motor is %s\n", msg.status ? "running" : "stop");
	seq_printf(m, "The pos of motor is (%d, %d)\n", msg.x, msg.y);
	seq_printf(m, "The speed of motor is %d\n", msg.speed);

	for (index = 0; index < HAS_MOTOR_CNT; index++) {
		seq_printf(m, "## motor is %s ##\n", motor_names[index]);
		seq_printf(m, "max steps %d\n", mdev->motors[index].max_position);
		seq_printf(m, "motor direction %d\n", mdev->motors[index].move_dir);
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

static int motor_probe(struct platform_device *pdev)
{
	int ret = 0;
	struct motor_device *mdev;

	mdev = devm_kzalloc(&pdev->dev, sizeof(struct motor_device), GFP_KERNEL);
	if (!mdev)
		return -ENOMEM;

	mdev->dev = &pdev->dev;
	mdev->tcu = motor_tcu_get(pdev);
	if (!mdev->tcu) {
		dev_err(&pdev->dev, "Failed to get the timer channel\n");
		return -ENOENT;
	}

#ifdef MS419XX_RESET_GPIO
	ret = devm_gpio_request(&pdev->dev, MS419XX_RESET_GPIO, "ms419xx_reset");
	if (ret) {
		dev_err(&pdev->dev, "Failed to request reset gpio(%d)\n", MS419XX_RESET_GPIO);
		return ret;
	}
	gpio_direction_output(MS419XX_RESET_GPIO, 1);
	msleep(10);
	gpio_direction_output(MS419XX_RESET_GPIO, 0);
#ifdef CONFIG_SOC_T23
	msleep(10);
	gpio_direction_output(MS419XX_RESET_GPIO, 1);
#endif
#endif

	ret = devm_gpio_request(&pdev->dev, MS419XX_VDFZ_GPIO, "ms419xx_vdfz");
	if (ret) {
		dev_err(&pdev->dev, "Failed to request vdfz gpio(%d)\n", MS419XX_VDFZ_GPIO);
		return ret;
	}
	gpio_direction_output(MS419XX_VDFZ_GPIO, 0);

	mutex_init(&mdev->op_mutex);
	mutex_init(&mdev->dev_mutex);
	spin_lock_init(&mdev->slock);
	init_waitqueue_head(&mdev->stop_wait);
	platform_set_drvdata(pdev, mdev);

	mdev->motors[HORIZONTAL_MOTOR].max_position = hmaxstep;
	mdev->motors[VERTICAL_MOTOR].max_position = vmaxstep;

	mdev->tcu_speed = 500;
	motor_tcu_setup(mdev->tcu, MOTOR_TCU_RATE / mdev->tcu_speed);
	mdev->run_step_irq = motor_tcu_irq(pdev, mdev->tcu);
	if (mdev->run_step_irq < 0) {
		ret = mdev->run_step_irq;
		dev_err(&pdev->dev, "Failed to get platform irq: %d\n", ret);
		goto error_irq;
	}
	ret = request_threaded_irq(mdev->run_step_irq, jz_timer_interrupt, jz_timer_thread_handle, IRQF_ONESHOT, "jz_motor", mdev);
	if (ret) {
		dev_err(&pdev->dev, "Failed to run request_irq() !\n");
		goto error_irq;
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
error_irq:
	motor_tcu_shutdown(mdev->tcu);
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
	mutex_destroy(&mdev->dev_mutex);
	mutex_destroy(&mdev->op_mutex);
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
	int ret;

	ret = jz_spidev_init();
	if (ret)
		return ret;
	ret = platform_driver_register(&motor_driver);
	if (ret)
		jz_spidev_exit();
	return ret;
}

static void __exit motor_exit(void)
{
	/* the motor driver uses the spi device, so that one goes last */
	platform_driver_unregister(&motor_driver);
	jz_spidev_exit();
}

module_init(motor_init);
module_exit(motor_exit);

MODULE_LICENSE("GPL");
