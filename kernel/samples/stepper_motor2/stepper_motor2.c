#include <linux/module.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/spinlock.h>
#include <linux/interrupt.h>
#include <linux/miscdevice.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <jz_proc.h>
#include <soc/gpio.h>
#include "motor.h"
#include "../motor_tcu.h"

static unsigned int motor_n = MOTOR_NUMBER;
static unsigned int maxstep[MOTOR_NUMBER] = {MOTOR0_MAX_STEP, MOTOR1_MAX_STEP};
module_param_array(maxstep, uint, &motor_n, S_IRUGO);
MODULE_PARM_DESC(maxstep, "Max steps of motor\n");

static unsigned int def_speed = MOTOR_DEF_SPEED;
module_param(def_speed, uint, S_IRUGO);
MODULE_PARM_DESC(def_speed, "Motor default speed\n");

struct motor_dev
{
	struct device *dev;
	struct miscdevice misc_dev;
	struct motor_tcu_chn *tcu;
	int irqn;
	/* debug parameters */
	struct proc_dir_entry *proc;
};
static struct motor_dev *mdev;

/* Protects everything below; the interrupt uses it, too. */
static DEFINE_SPINLOCK(motor_lock);

static struct stMotorControl motor_cont = {
	.gear[0] = 1,
	.wire[0][0] = MOTOR0_WIRE_1,
	.wire[0][1] = MOTOR0_WIRE_2,
	.wire[0][2] = MOTOR0_WIRE_3,
	.wire[0][3] = MOTOR0_WIRE_4,
	.limit[0][0] = MOTOR0_LIMIT_MIN,
	.limit[0][1] = MOTOR0_LIMIT_MAX,
	.motor_status[0] = 1,
	.gear[1] = 1,
	.wire[1][0] = MOTOR1_WIRE_1,
	.wire[1][1] = MOTOR1_WIRE_2,
	.wire[1][2] = MOTOR1_WIRE_3,
	.wire[1][3] = MOTOR1_WIRE_4,
	.limit[1][0] = MOTOR1_LIMIT_MIN,
	.limit[1][1] = MOTOR1_LIMIT_MAX,
	.motor_status[1] = 1,
};

static struct SysStatus sys_status = {
	.irq_status = 0,
	.reset_status = RESET_NO,
};

static unsigned int cur_speed;

/*
 * The timer always runs, its interrupt is on only while there is something to do.  This is done with the interrupt and not
 * with the mask register of the timer: after the handler the kernel would clear the mask again.
 */
static void enable_timer_irq(void)
{
	if (!sys_status.irq_status)
	{
		sys_status.irq_status = 1;
		enable_irq(mdev->irqn);
	}
}
static void disable_timer_irq(void)
{
	if (sys_status.irq_status)
	{
		sys_status.irq_status = 0;
		disable_irq_nosync(mdev->irqn);
	}
}
static void set_irq_time(unsigned int us)
{
	unsigned int tdfr;
	tdfr = us * 24 / 64 - 1;
	if (tdfr < 2)
		tdfr = 2;
	--tdfr;
	motor_tcu_set_period(mdev->tcu, tdfr < 0xffff ? tdfr : 0xffff);
	motor_tcu_clear_count(mdev->tcu);
}

static int set_motor_speed(struct stMotorSpeed *motor_speed)
{
	unsigned char n;
	int ret = 0;
	if ((motor_speed->speed < MOTOR_MIN_SPEED) || (motor_speed->speed > MOTOR_MAX_SPEED))
		return -EINVAL;
	if (cur_speed != motor_speed->speed)
	{
		cur_speed = motor_speed->speed;
		set_irq_time(1000000 / cur_speed);
	}
	for (n = 0; n < MOTOR_NUMBER; ++n)
	{
		/* a wrong gear does not keep the rest from being set */
		if (motor_speed->gear[n] < 1 || motor_speed->gear[n] > MOTOR_GEAR)
			ret = -EINVAL;
		else
			motor_cont.gear[n] = motor_speed->gear[n];
	}
	return ret;
}

static const unsigned char excitation_tab[8] = {0x08, 0x0c, 0x04, 0x06, 0x02, 0x03, 0x01, 0x09};

static void motor_step_one(unsigned int motor_num, enum enMotorDirection direction)
{
	static int n[MOTOR_NUMBER] = {0, 0};
	static unsigned char level[MOTOR_NUMBER] = {0, 0};
	if (direction == MOTOR_POSITIVE)
	{
		++n[motor_num];
		if (n[motor_num] > 7)
			n[motor_num] = 0;
	}
	else if (direction == MOTOR_NEGATIVE)
	{
		--n[motor_num];
		if (n[motor_num] < 0)
			n[motor_num] = 7;
	}
	else if (direction == MOTOR_STOP_MID)
	{
#if !MAGNETIC_LOCK
		if (level[motor_num])
		{
			CON_WIRE(motor_cont.wire[motor_num][0], STOP_GPIO_LEVEL);
			CON_WIRE(motor_cont.wire[motor_num][1], STOP_GPIO_LEVEL);
			CON_WIRE(motor_cont.wire[motor_num][2], STOP_GPIO_LEVEL);
			CON_WIRE(motor_cont.wire[motor_num][3], STOP_GPIO_LEVEL);
			level[motor_num] = 0;
		}
#endif
		return;
	}
	level[motor_num] = 1;
	CON_WIRE(motor_cont.wire[motor_num][0], 0x1 & excitation_tab[n[motor_num]]);
	CON_WIRE(motor_cont.wire[motor_num][1], 0x2 & excitation_tab[n[motor_num]]);
	CON_WIRE(motor_cont.wire[motor_num][2], 0x4 & excitation_tab[n[motor_num]]);
	CON_WIRE(motor_cont.wire[motor_num][3], 0x8 & excitation_tab[n[motor_num]]);
}
#if !MAGNETIC_LOCK
static void set_all_wire(char leve)
{
	unsigned char i = 0, n = 0;
	for (i = 0; i < MOTOR_NUMBER; ++i)
	{
		for (n = 0; n < MOTOR_WIRE_NUM; ++n)
		{
			gpio_set_value(motor_cont.wire[i][n], leve);
		}
	}
}
#endif

static irqreturn_t jz_tcu_interrupt(int irq, void *dev_id)
{
	int n;
	static unsigned char gear[MOTOR_NUMBER] = {0, 0};
	unsigned long flags;
	spin_lock_irqsave(&motor_lock, flags);
	if (sys_status.irq_status)
	{
		if (sys_status.reset_status == RESET_ING)
		{
			for (n = 0; n < MOTOR_NUMBER; ++n)
			{
				if (motor_cont.motor_status[n] && (gpio_get_value(motor_cont.limit[n][1]) != MOTOR_LIMIT_LEVEL))
				{
					motor_step_one(n, MOTOR_POSITIVE);
				}
				else if(motor_cont.motor_status[n])
				{
					motor_step_one(n, MOTOR_STOP_MID);
					motor_cont.motor_status[n] = 0;
				}
			}
			if (motor_cont.motor_status[0] + motor_cont.motor_status[1] == 0)
			{
				sys_status.reset_status = RESET_END;
			}
		}
		else if (sys_status.reset_status == RESET_END)
		{
			for (n = 0; n < MOTOR_NUMBER; ++n)
			{
				if (++gear[n] >= motor_cont.gear[n])
				{
					gear[n] = 0;
					if (motor_cont.target_coord[n] > motor_cont.coordinate[n])
					{
						if (gpio_get_value(motor_cont.limit[n][1]) != MOTOR_LIMIT_LEVEL)
						{
							motor_step_one(n, MOTOR_POSITIVE);
							if (motor_cont.coordinate[n] < motor_cont.maxstep[n]){
								++motor_cont.coordinate[n];
							}
						}
						else{
							motor_cont.target_coord[n] = motor_cont.coordinate[n] = motor_cont.maxstep[n];
						}
					}
					else if (motor_cont.target_coord[n] < motor_cont.coordinate[n])
					{
						if (gpio_get_value(motor_cont.limit[n][0]) != MOTOR_LIMIT_LEVEL)
						{
							motor_step_one(n, MOTOR_NEGATIVE);
							if (motor_cont.coordinate[n] > 0){
								--motor_cont.coordinate[n];
							}
						}
						else{
							motor_cont.target_coord[n] = motor_cont.coordinate[n] = 0;
						}
					}
					else if(motor_cont.motor_status[n])
					{
						motor_step_one(n, MOTOR_STOP_MID);
						motor_cont.motor_status[n]=0;
					}
				}
			}
			if (motor_cont.motor_status[0] + motor_cont.motor_status[1] == 0)
			{
#if !MAGNETIC_LOCK
				set_all_wire(STOP_GPIO_LEVEL);
#endif
				disable_timer_irq();
			}
		}
	}
	spin_unlock_irqrestore(&motor_lock, flags);
	return IRQ_HANDLED;
}


/*
 * Keep a position inside the range of the motor.  Only for MOTOR_NO_RESET: a target may lie outside, the limit switches
 * end such a move.
 */
static int limit_coord(int n, s64 coord)
{
	return coord < 0 ? 0 : coord > motor_cont.maxstep[n] ? motor_cont.maxstep[n] : coord;
}

static long motor_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	struct stTargetCoord target_coord;
	struct stRotationSteps rotation_step;
	struct stMotorSpeed motor_speed;
	struct stMotorStatus motor_status;
	unsigned long flags;
	unsigned char n;
	long ret = 0;
	switch (cmd)
	{
	case MOTOR_COORDINATE:
		if (copy_from_user(&target_coord, argp, sizeof(target_coord)))
			return -EFAULT;
		spin_lock_irqsave(&motor_lock, flags);
		for (n = 0; n < MOTOR_NUMBER; ++n)
		{
			motor_cont.target_coord[n] = target_coord.coordinate[n];
			motor_cont.motor_status[n] = 1;
		}
		enable_timer_irq();
		spin_unlock_irqrestore(&motor_lock, flags);
		break;
	case MOTOR_STEPS:
		if (copy_from_user(&rotation_step, argp, sizeof(rotation_step)))
			return -EFAULT;
		spin_lock_irqsave(&motor_lock, flags);
		for (n = 0; n < MOTOR_NUMBER; ++n)
		{
			motor_cont.target_coord[n] = clamp_t(s64, (s64)motor_cont.coordinate[n] + rotation_step.step[n], INT_MIN, INT_MAX);
			motor_cont.motor_status[n] = 1;
		}
		enable_timer_irq();
		spin_unlock_irqrestore(&motor_lock, flags);
		break;
	case MOTOR_SET_SPEED:
		if (copy_from_user(&motor_speed, argp, sizeof(motor_speed)))
			return -EFAULT;
		spin_lock_irqsave(&motor_lock, flags);
		ret = set_motor_speed(&motor_speed);
		spin_unlock_irqrestore(&motor_lock, flags);
		break;
	case MOTOR_STOP:
		spin_lock_irqsave(&motor_lock, flags);
		disable_timer_irq();
		if (sys_status.reset_status == RESET_ING)
		{
			sys_status.reset_status = RESET_NO;
		}
		else if (sys_status.reset_status == RESET_END)
		{
			for (n = 0; n < MOTOR_NUMBER; ++n)
			{
				motor_cont.target_coord[n] = motor_cont.coordinate[n];
			}
		}
#if !MAGNETIC_LOCK
		set_all_wire(STOP_GPIO_LEVEL);
#endif
		spin_unlock_irqrestore(&motor_lock, flags);
		break;
	case MOTOR_GET_STATUS:
		memset(&motor_status, 0, sizeof(motor_status));
		spin_lock_irqsave(&motor_lock, flags);
		motor_status.speed = cur_speed;
		motor_status.reset_status = sys_status.reset_status;
		for (n = 0; n < MOTOR_NUMBER; ++n)
		{
			motor_status.coordinate[n] = motor_cont.coordinate[n];
			motor_status.target_coord[n] = motor_cont.target_coord[n];
			motor_status.gear[n] = motor_cont.gear[n];
		}
		spin_unlock_irqrestore(&motor_lock, flags);
		if (copy_to_user(argp, &motor_status, sizeof(motor_status)))
			return -EFAULT;
		break;
	case MOTOR_RESET:
		spin_lock_irqsave(&motor_lock, flags);
		sys_status.reset_status = RESET_ING;
		for (n = 0; n < MOTOR_NUMBER; ++n)
		{
			motor_cont.coordinate[n] = motor_cont.maxstep[n];
			motor_cont.motor_status[n] = 1;
		}
		enable_timer_irq();
		spin_unlock_irqrestore(&motor_lock, flags);
		break;
	case MOTOR_NO_RESET:
		if (copy_from_user(&target_coord, argp, sizeof(target_coord)))
			return -EFAULT;
		spin_lock_irqsave(&motor_lock, flags);
		if (sys_status.reset_status != RESET_ING)
		{
			for (n = 0; n < MOTOR_NUMBER; ++n)
			{
				motor_cont.coordinate[n] = motor_cont.target_coord[n] = limit_coord(n, target_coord.coordinate[n]);
			}
			sys_status.reset_status = RESET_END;
			enable_timer_irq();
		}
		else
		{
			/* nobody knows the position before the calibration is over */
			ret = -EBUSY;
		}
		spin_unlock_irqrestore(&motor_lock, flags);
		break;
	default:
		return -ENOTTY;
	}
	return ret;
}

static const struct file_operations motor_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = motor_ioctl,
};

/* The GPIOs go back by themselves when probe fails or after remove. */
static int motor_gpio_request(struct device *dev)
{
	unsigned char i = 0, n = 0;
	int ret;
	for (i = 0; i < MOTOR_NUMBER; ++i)
	{
		for (n = 0; n < MOTOR_WIRE_NUM; ++n)
		{
			ret = devm_gpio_request(dev, motor_cont.wire[i][n], "motor_wire");
			if (!ret)
				ret = gpio_direction_output(motor_cont.wire[i][n], STOP_GPIO_LEVEL);
			if (ret)
			{
				dev_err(dev, "request gpio:%d fail !!!\n", motor_cont.wire[i][n]);
				return ret;
			}
		}
		for (n = 0; n < 2; ++n)
		{
			ret = devm_gpio_request(dev, motor_cont.limit[i][n], "motor_limit");
			if (!ret)
				ret = gpio_direction_input(motor_cont.limit[i][n]);
			if (ret)
			{
				dev_err(dev, "request gpio:%d fail !!!\n", motor_cont.limit[i][n]);
				return ret;
			}
		}
	}
	return 0;
}
static int motor_probe(struct platform_device *pdev)
{
	int ret = 0, i;

	if (mdev)
		return -EBUSY;

	if ((def_speed < MOTOR_MIN_SPEED) || (def_speed > MOTOR_MAX_SPEED))
	{
		dev_warn(&pdev->dev, "Speed:%u error, %d is used\n", def_speed, MOTOR_DEF_SPEED);
		def_speed = MOTOR_DEF_SPEED;
	}
	cur_speed = def_speed;
	for (i = 0; i < MOTOR_NUMBER; ++i)
	{
		if (maxstep[i] > INT_MAX)
		{
			dev_err(&pdev->dev, "maxstep %u is too large\n", maxstep[i]);
			return -EINVAL;
		}
		motor_cont.maxstep[i] = maxstep[i];
		motor_cont.coordinate[i] = maxstep[i] / 2;
		motor_cont.target_coord[i] = maxstep[i] / 2;
	}

	ret = motor_gpio_request(&pdev->dev);
	if (ret)
		return ret;

	mdev = devm_kzalloc(&pdev->dev, sizeof(struct motor_dev), GFP_KERNEL);
	if (!mdev)
		return -ENOMEM;

	mdev->dev = &pdev->dev;
	mdev->tcu = motor_tcu_get(pdev);
	if (!mdev->tcu)
	{
		ret = -ENOENT;
		dev_err(&pdev->dev, "Failed to get the timer channel\n");
		goto error_get_tcu;
	}

	motor_tcu_setup(mdev->tcu, 0xffff);
	set_irq_time(1000000 / def_speed);

	mdev->irqn = motor_tcu_irq(pdev, mdev->tcu);
	if (mdev->irqn < 0)
	{
		ret = mdev->irqn;
		dev_err(&pdev->dev, "Failed to get platform irq: %d\n", ret);
		goto error_irq;
	}

	ret = request_irq(mdev->irqn, jz_tcu_interrupt, 0, "jz_tcu_interrupt", mdev);
	if (ret)
	{
		dev_err(&pdev->dev, "Failed to run request_irq()!\n");
		goto error_irq;
	}
	/* off until the first order, see enable_timer_irq() */
	disable_irq(mdev->irqn);
	motor_tcu_enable(mdev->tcu);

	mdev->misc_dev.minor = MISC_DYNAMIC_MINOR;
	mdev->misc_dev.name = "motor";
	mdev->misc_dev.fops = &motor_fops;
	ret = misc_register(&mdev->misc_dev);
	if (ret < 0)
	{
		dev_err(&pdev->dev, "misc_register failed\n");
		goto error_misc_register;
	}

	/* debug info */
	mdev->proc = jz_proc_mkdir("motor");
	if (!mdev->proc)
		dev_warn(&pdev->dev, "create proc directory failed!\n");

	return 0;

error_misc_register:
	free_irq(mdev->irqn, mdev);
error_irq:
	motor_tcu_shutdown(mdev->tcu);
error_get_tcu:
	mdev = NULL;
	return ret;
}

static int motor_remove(struct platform_device *pdev)
{
	int i, n;

	if (mdev->proc)
		proc_remove(mdev->proc);
	misc_deregister(&mdev->misc_dev);
	free_irq(mdev->irqn, mdev);
	motor_tcu_shutdown(mdev->tcu);
	for (i = 0; i < MOTOR_NUMBER; ++i)
	{
		for (n = 0; n < MOTOR_WIRE_NUM; ++n)
		{
			gpio_direction_output(motor_cont.wire[i][n], STOP_GPIO_LEVEL);
		}
	}
	mdev = NULL;
	return 0;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
static const struct of_device_id motor_match[] = {
	{ .compatible = "ingenic,tcu_chn3", },
	{},
};
MODULE_DEVICE_TABLE(of, motor_match);
#endif
static struct platform_driver motor_driver = {
	.probe = motor_probe,
	.remove = motor_remove,
	.driver = {
		.name = "tcu_chn2",
#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 4, 0)
		.of_match_table = motor_match,
#endif
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,
	},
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
