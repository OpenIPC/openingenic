/*
 * Copyright (C) 2015 Ingenic Semiconductor Co.,Ltd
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

#ifndef __MOTOR_H__
#define __MOTOR_H__

#include <linux/wait.h>
#include <linux/spinlock.h>
#include <linux/seq_file.h>
#include <linux/proc_fs.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <jz_proc.h>
#include "../motor_tcu.h"

/*
 *  HORIZONTAL is X axis and VERTICAL is Y axis;
 *  while the Zero point is left-bottom, Origin point
 *  is cross point of horizontal midpoint and vertical midpoint.
 *
*/


/*#define PLATFORM_HAS_HORIZONTAL_MOTOR 	1*/
/*#define PLATFORM_HAS_VERTICAL_MOTOR 	1*/

enum jz_motor_cnt {
	HORIZONTAL_MOTOR,
	VERTICAL_MOTOR,
	HAS_MOTOR_CNT,
};

#define MOTOR_LEFT_FORWARD 0
#define MOTOR_LEFT_REVERSE 1
#define MOTOR_DOWN_FORWARD 0
#define MOTOR_DOWN_REVERSE 1

/* ioctl cmd */
#define MOTOR_STOP		0x1
#define MOTOR_RESET		0x2
#define MOTOR_MOVE		0x3
#define MOTOR_GET_STATUS	0x4
#define MOTOR_SPEED		0x5
#define MOTOR_GOBACK	0x6
#define MOTOR_CRUISE	0x7

/* motor speed */
#define HRTIMER_SPEED 250
#define MOTOR_MAX_SPEED	900		/**< unit: beats per second */
#define MOTOR_MIN_SPEED	100

#if defined(CONFIG_SOC_T23)
#define MS419XX_RESET_GPIO	GPIO_PB(26)
#define MS419XX_VDFZ_GPIO	GPIO_PB(25)
#elif defined(CONFIG_SOC_T30)
/* no reset pin */
#define MS419XX_VDFZ_GPIO	GPIO_PC(20)
#else
#define MS419XX_RESET_GPIO	GPIO_PA(17)
#define MS419XX_VDFZ_GPIO	GPIO_PB(31)
#endif
#define MS419XX_MAX_PSUM 8

#define MS419XX_STOP 0x3000
#define MS419XX_FORWARD 0x3408
#define MS419XX_REVERSE 0x3508

enum register_state {
	REGISTER_NOCHANGE,
	REGISTER_CHANGE,
	REGISTER_SYNC,
	REGISTER_UPDATE,
};

enum motor_status {
	MOTOR_IS_STOP,
	MOTOR_IS_RUNNING,
};

struct motor_message {
	int x;
	int y;
	enum motor_status status;
	int speed;
};

struct motors_steps{
	int x;
	int y;
};

struct motor_reset_data {
	unsigned int x_max_steps;
	unsigned int y_max_steps;
	unsigned int x_cur_step;
	unsigned int y_cur_step;
};

enum motor_direction {
	MOTOR_MOVE_LEFT_DOWN = -1,
	MOTOR_MOVE_STOP,
	MOTOR_MOVE_RIGHT_UP,
};

enum motor_ops_mode {
	MOTOR_OPS_NORMAL,
	MOTOR_OPS_CRUISE,
};

struct motor_driver {
	int max_position;	/* It is right-top point when x is max and y is max.*/
	int cur_position;	/* It is left-bottom point when x is 0 and y is 0.*/
	int dst_steps;
	int cur_steps;

	enum motor_direction move_dir;		/* what the motor does */
	enum motor_direction move_dir_prebuild;	/* what it shall do from the next VDFZ edge on */
	enum motor_direction reg_dir;		/* what was last written to the chip */

	/* debug parameters */
	unsigned int max_pos_irq_cnt;
	unsigned int min_pos_irq_cnt;
};

struct motor_device {
	struct device	 *dev;
	struct miscdevice misc_dev;
	struct motor_driver motors[HAS_MOTOR_CNT];
	struct motor_tcu_chn *tcu;
	int tcu_speed;

	struct mutex op_mutex;	/* one move, reset, goback or cruise at a time */
	struct mutex dev_mutex;	/* starting and stopping the timer */
	spinlock_t slock;	/* the state below and motors[], also used by the interrupt */

	enum register_state reg_state;
	enum motor_ops_mode mode;

	enum motor_direction cruise_xdir;
	enum motor_direction cruise_ydir;

	int running;		/* the timer runs */
	int stopped;		/* MOTOR_STOP came */
	wait_queue_head_t stop_wait;

	int run_step_irq;
	unsigned long flag;	/* bit 0: the device is open */

	/* ms419xx */
	unsigned int vdfz_valid;
	unsigned int vdfz_state; // high or low

	/* debug parameters */
	struct proc_dir_entry *proc;
};

#endif // __MOTOR_H__
