/*
 * Driver of the MS32006, a chip with two stepper motor drivers and one for an IR cut filter.  It gets its orders over I2C
 * and its 24 MHz clock from a timer pin of the SoC.
 */
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/ioctl.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/uaccess.h>
#include <linux/mfd/core.h>
#include <linux/mfd/jz_tcu.h>
#include <soc/gpio.h>
#include "motor.h"
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#include "../../compat/misc_tcu.h"
#endif

#define DEV_ADDR (0x20>>1)	/* address of the MS32006; the I2C core wants it without the read/write bit */

#define EXTAL_EN (0x1 << 2)	/* EXT_EN */
#define BYPASS (0x1 << 11)
#define CH_TCSR(n)		(0x4C + (n)*0x10)		/* Timer Control Reg */

#define MS32006_FCLK	24000000	/* input clock of the chip, the speed depends on it */
#define MS32006_MAX_STEP	4095	/* 8 bits in one register, 4 in the next */

static struct i2c_client *client;
static DEFINE_MUTEX(i2cmotor_lock);	/* one order at a time, they read and write back registers */

/* the timer channel's control register as it was before */
static void __iomem *tcsr_reg;
static u32 tcsr_saved;

static int jz_i2cdev_transfer(struct i2c_client *client, unsigned char reg, unsigned char *data, int read)
{
	struct i2c_msg msgs[2];
	int ret;

	/* first the register number, then the data, in a message of its own for reading and for writing */
	msgs[0].addr = client->addr;
	msgs[0].flags = 0;
	msgs[0].len = 1;
	msgs[0].buf = &reg;

	msgs[1].addr = client->addr;
	msgs[1].flags = read ? I2C_M_RD : 0;
	msgs[1].len = 1;
	msgs[1].buf = data;

	ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret == ARRAY_SIZE(msgs))
		return 0;
	dev_err_ratelimited(&client->dev, "I2C transfer failed: %d\n", ret);
	return ret < 0 ? ret : -EIO;
}

static int i2cmotor_read(struct i2c_client *client, unsigned char reg, unsigned char *value)
{
	return jz_i2cdev_transfer(client, reg, value, 1);
}

static int i2cmotor_write(struct i2c_client *client, unsigned char reg, unsigned char value)
{
	return jz_i2cdev_transfer(client, reg, &value, 0);
}

static int misc_open(struct inode *inode, struct file *filp)
{
	filp->private_data = client;
	return 0;
}

static int misc_release(struct inode *inode, struct file *filp)
{
	filp->private_data = NULL;
	return 0;
}

/* Speed and steps of one motor; reg is the first of its four registers. */
static int i2cmotor_set_motor(struct i2c_client *client, unsigned char reg, motor_run_type mode,
			      motor_dir_type dir, unsigned int pps, unsigned int step)
{
	unsigned int speed;
	unsigned char val[4];
	int i, ret;

	speed = MS32006_FCLK / pps / 128;	/* 128 is fixed */
	if (speed < 32)
		speed = 32;
	if (speed > 16383)
		speed = 16383;

	val[0] = speed & 0xff;			/* low 8 bits */
	val[1] = speed >> 8;			/* high 6 bits */
	if (mode != MOTOR_FULL)
		val[1] |= 0x80;			/* half steps */

	val[2] = step & 0xff;			/* low 8 bits */
	val[3] = step >> 8;			/* high 4 bits */
	val[3] |= 0x80;				/* output on */
	if (dir == MOTOR_CCW)
		val[3] |= 0x40;

	for (i = 0; i < ARRAY_SIZE(val); i++) {
		ret = i2cmotor_write(client, reg + i, val[i]);
		if (ret)
			return ret;
	}
	return 0;
}

static int i2cmotor_move(struct i2c_client *client, jz_motor_param_t *param)
{
	move_param_t *move = &param->move;
	unsigned char readstate = 0x00;
	int ret;

	if (move->mot1_step > MS32006_MAX_STEP || move->mot2_step > MS32006_MAX_STEP)
		return -EINVAL;
	if ((move->mot1_step && !move->mot1_pps) || (move->mot2_step && !move->mot2_pps))
		return -EINVAL;

	ret = i2cmotor_read(client, 0x00, &readstate);
	if (ret)
		return ret;

	/* kind of motor */
	if (param->mts == MOTOR_2P_4W)
		readstate = 0;		/* this also takes back a pause, the other kind does not */
	else
		readstate |= 1 << 7;
	readstate |= 0x01;		/* the chip works */

	ret = i2cmotor_write(client, 0x00, readstate);
	if (ret)
		return ret;

	if (move->mot1_step > 0) {
		ret = i2cmotor_set_motor(client, 0x01, param->type, move->mot1_dir, move->mot1_pps, move->mot1_step);
		if (ret)
			return ret;
	}
	if (move->mot2_step > 0) {
		ret = i2cmotor_set_motor(client, 0x05, param->type, move->mot2_dir, move->mot2_pps, move->mot2_step);
		if (ret)
			return ret;
	}

	/* then start the motors that shall move */
	ret = i2cmotor_read(client, 0x09, &readstate);
	if (ret)
		return ret;
	if (move->mot1_step > 0)
		readstate |= 0x80;
	if (move->mot2_step > 0)
		readstate |= 0x40;
	return i2cmotor_write(client, 0x09, readstate);
}

static int i2cmotor_stop(struct i2c_client *client, jz_motor_param_t *param)
{
	unsigned char readstate = 0x00;
	int first = param->motor == MOTOR_1;
	int ret;

	ret = i2cmotor_read(client, 0x09, &readstate);
	if (ret)
		return ret;

	ret = i2cmotor_write(client, first ? 0x04 : 0x08, 0x00);
	if (ret)
		return ret;
	return i2cmotor_write(client, 0x09, readstate | (first ? 0x80 : 0x40));
}

static int i2cmotor_pause(struct i2c_client *client, jz_motor_param_t *param)
{
	unsigned char readstate = 0x00;
	int ret;

	ret = i2cmotor_read(client, 0x00, &readstate);
	if (ret)
		return ret;
	return i2cmotor_write(client, 0x00, readstate | (param->motor == MOTOR_1 ? 0x04 : 0x02));
}

static int i2cmotor_ircut(struct i2c_client *client, jz_motor_param_t *param)
{
	unsigned char readstate = 0x00;
	unsigned char setdata;
	int ret;

	switch (param->irctype) {
	case MOTOR_IRCUT_CW:
		setdata = 0x04;		/* BIT2=1 BIT3=0 */
		break;
	case MOTOR_IRCUT_CCW:
		setdata = 0x08;		/* BIT2=0 BIT3=1 */
		break;
	case MOTOR_IRCUT_CLOSE:
		setdata = 0;		/* BIT2=0 BIT3=0, high impedance */
		break;
	default:
		return -EINVAL;
	}

	ret = i2cmotor_read(client, 0x09, &readstate);
	if (ret)
		return ret;
	readstate &= ~(0x3 << 2);
	return i2cmotor_write(client, 0x09, readstate | setdata);
}

static int i2cmotor_reset(struct i2c_client *client)
{
	return i2cmotor_write(client, 0x00, 0x00);
}

/* Prints the registers and gives the last four to the application. */
static int i2cmotor_dbg(struct i2c_client *client, jz_motor_param_t *param)
{
	static const unsigned char regs[] = { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xB, 0xC, 0xD, 0xE };
	unsigned char sta[ARRAY_SIZE(regs)] = { 0 };
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		ret = i2cmotor_read(client, regs[i], &sta[i]);
		if (ret)
			return ret;
	}
	printk(" 0H=%#hhx\n 1H=%#hhx\n 2H=%#hhx\n 3H=%#hhx 4H=%#hhx\n", sta[0], sta[1], sta[2], sta[3], sta[4]);
	printk(" 5H=%#hhx\n 6H=%#hhx\n 7H=%#hhx\n 8H=%#hhx 9H=%#hhx\n", sta[5], sta[6], sta[7], sta[8], sta[9]);
	printk("BH=%#hhx\nCH=%#hhx\nDH=%#hhx\nEH=%#hhx\n", sta[10], sta[11], sta[12], sta[13]);

	param->mrs.bhstate = sta[10];
	param->mrs.chstate = sta[11];
	param->mrs.dhstate = sta[12];
	param->mrs.ehstate = sta[13];
	return 0;
}

static int i2cmotor_param_check(jz_motor_param_t *param)
{
	if (param->motor != MOTOR_1 && param->motor != MOTOR_2)
		return -EINVAL;
	if (param->type != MOTOR_HALF && param->type != MOTOR_FULL)
		return -EINVAL;
	if (param->mts != MOTOR_2P_4W && param->mts != MOTOR_4P_5W)
		return -EINVAL;
	if (param->move.mot1_dir != MOTOR_CW && param->move.mot1_dir != MOTOR_CCW)
		return -EINVAL;
	if (param->move.mot2_dir != MOTOR_CW && param->move.mot2_dir != MOTOR_CCW)
		return -EINVAL;
	return 0;
}

static long misc_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct i2c_client *client = filp->private_data;
	jz_motor_param_t motorparam;
	long ret;

	switch (cmd) {
	case I2C_MOTOR_STOP:
	case I2C_MOTOR_RUN:
	case I2C_MOTOR_PAUSE:
	case I2C_MOTOR_RESET:
	case I2C_MOTOR_IRCUT:
	case I2C_MOTOR_DEBUG:
		break;
	default:
		return -ENOTTY;
	}

	if (copy_from_user(&motorparam, (void __user *)arg, sizeof(motorparam)))
		return -EFAULT;
	ret = i2cmotor_param_check(&motorparam);
	if (ret)
		return ret;

	mutex_lock(&i2cmotor_lock);
	switch (cmd) {
	case I2C_MOTOR_STOP:
		ret = i2cmotor_stop(client, &motorparam);
		break;
	case I2C_MOTOR_RUN:
		ret = i2cmotor_move(client, &motorparam);
		break;
	case I2C_MOTOR_PAUSE:
		ret = i2cmotor_pause(client, &motorparam);
		break;
	case I2C_MOTOR_RESET:
		ret = i2cmotor_reset(client);
		break;
	case I2C_MOTOR_IRCUT:
		ret = i2cmotor_ircut(client, &motorparam);
		break;
	case I2C_MOTOR_DEBUG:
		ret = i2cmotor_dbg(client, &motorparam);
		break;
	}
	mutex_unlock(&i2cmotor_lock);

	if (!ret && cmd == I2C_MOTOR_DEBUG &&
			copy_to_user((void __user *)arg, &motorparam, sizeof(motorparam)))
		ret = -EFAULT;
	return ret;
}

static const struct file_operations i2cmotor_misc_fops = {
	.owner = THIS_MODULE,
	.open = misc_open,
	.release = misc_release,
	.unlocked_ioctl = misc_ioctl,
};

static struct miscdevice i2cmotor_misc_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "i2c_motor",
	.fops = &i2cmotor_misc_fops,
};

static int i2cmotor_set_gpio_pwm(void __iomem *base, int pwm_chn)
{
	enum gpio_port port;
	enum gpio_function func;
	unsigned int pins;
	int ret;

	switch (pwm_chn) {
	case TCU_CHN0:
		port = GPIO_PORT_A;
		func = GPIO_FUNC_2;
		pins = 0x1 << 14;
		break;
	case TCU_CHN1:
		port = GPIO_PORT_B;
		func = GPIO_FUNC_1;
		pins = 0x1 << 18;
		break;
	case TCU_CHN2:
		port = GPIO_PORT_B;
		func = GPIO_FUNC_1;
		pins = 0x1 << 27;
		break;
	case TCU_CHN3:
		port = GPIO_PORT_B;
		func = GPIO_FUNC_1;
		pins = 0x1 << 28;
		break;
	default:
		return -EINVAL;
	}

	ret = jzgpio_set_func(port, func, pins);
	if (ret < 0)
		return ret;

	/* put the 24 MHz clock through to the pin */
	tcsr_reg = base + CH_TCSR(pwm_chn);
	tcsr_saved = readl(tcsr_reg);
	writel(tcsr_saved | EXTAL_EN | BYPASS, tcsr_reg);
	return 0;
}

static int i2cmotor_device_probe(struct i2c_client *client, const struct i2c_device_id *id)
{
	return misc_register(&i2cmotor_misc_device);
}

static int i2cmotor_my_device_remove(struct i2c_client *client)
{
	misc_deregister(&i2cmotor_misc_device);
	return 0;
}

static int tcu_probe(struct platform_device *pdev)
{
	const struct mfd_cell *cell;
	struct jz_tcu_chn *tcu_chn;

	cell = mfd_get_cell(pdev);
	if (!cell) {
		dev_err(&pdev->dev, "No cell resource\n");
		return -ENXIO;
	}

	tcu_chn = (void *)cell->platform_data;
	if (!tcu_chn) {
		dev_err(&pdev->dev, "No cell->platform_data\n");
		return -ENXIO;
	}

	if (!tcu_chn->tcu || !tcu_chn->tcu->iomem) {
		dev_err(&pdev->dev, "tcu->iomem is null,need run tcu\n");
		return -ENODEV;
	}

	return i2cmotor_set_gpio_pwm(tcu_chn->tcu->iomem, PWM_CHN);
}

static int tcu_remove(struct platform_device *pdev)
{
	/* no clock on the pin any more */
	writel(tcsr_saved, tcsr_reg);
	return 0;
}

static const struct i2c_device_id i2cmotor_device_id[] = {
	{ "i2cmotor_device", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, i2cmotor_device_id);

static struct i2c_driver i2cmotor_driver = {
	.probe = i2cmotor_device_probe,
	.remove = i2cmotor_my_device_remove,
	.id_table = i2cmotor_device_id,
	.driver = {
		.name = "i2cmotor_driver",
		.owner = THIS_MODULE,
		.suppress_bind_attrs = true,
	},
};

static struct platform_driver tcu_driver = {
	.probe  = tcu_probe,
	.remove = tcu_remove,
	.driver = {
		/* the clock comes from pwm2, therefore tcu_chn2 */
		.name	= "tcu_chn2",
		.owner  = THIS_MODULE,
		.suppress_bind_attrs = true,
	},
};

static int __init i2cmotor_init(void)
{
	struct i2c_adapter *adapter;
	struct i2c_board_info board_info = {};
	int ret;

	ret = platform_driver_register(&tcu_driver);
	if (ret)
		return ret;

	adapter = i2c_get_adapter(I2CID);
	if (!adapter) {
		pr_err("%s failed to get I2C adapter\n", __func__);
		ret = -ENODEV;
		goto error_adapter;
	}

	/* the name must be the one in i2cmotor_device_id */
	strlcpy(board_info.type, "i2cmotor_device", sizeof(board_info.type));
	board_info.addr = DEV_ADDR;

	client = i2c_new_device(adapter, &board_info);
	i2c_put_adapter(adapter);
	if (!client) {
		pr_err("%s failed to register I2C device\n", __func__);
		ret = -ENODEV;
		goto error_adapter;
	}

	ret = i2c_add_driver(&i2cmotor_driver);
	if (ret)
		goto error_driver;
	return 0;

error_driver:
	i2c_unregister_device(client);
	client = NULL;
error_adapter:
	platform_driver_unregister(&tcu_driver);
	return ret;
}

static void __exit i2cmotor_exit(void)
{
	i2c_del_driver(&i2cmotor_driver);
	i2c_unregister_device(client);
	client = NULL;
	platform_driver_unregister(&tcu_driver);
}

module_init(i2cmotor_init);
module_exit(i2cmotor_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("jim.jwang@ingenic.com");
