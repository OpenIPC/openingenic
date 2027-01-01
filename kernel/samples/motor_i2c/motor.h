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

#ifndef __I2C_MOTOR_H__
#define __I2C_MOTOR_H__

#define I2CID 0x01	/* the I2C bus of the chip, i2c-1 by default */
#define PWM_CHN TCU_CHN2	/* the timer channel whose pin gives the chip its clock, TCU_CHN2 on T23 */

/* All of them want a complete jz_motor_param_t with valid motor, type, mts and directions. */
#define I2C_MOTOR_STOP   	_IOWR('m', 1, jz_motor_param_t)
#define I2C_MOTOR_RUN  		_IOWR('m', 2, jz_motor_param_t)
#define I2C_MOTOR_PAUSE   	_IOWR('m', 3, jz_motor_param_t)
#define I2C_MOTOR_RESET  	_IOWR('m', 4, jz_motor_param_t)
#define I2C_MOTOR_DEBUG		_IOWR('m', 5, jz_motor_param_t)
#define I2C_MOTOR_IRCUT  	_IOWR('m', 6, jz_motor_param_t)

typedef enum {
	TCU_CHN0,
	TCU_CHN1,
	TCU_CHN2,
	TCU_CHN3,
	TCU_BUTT,
}motor_tcu_chn;

typedef enum motornum {
	MOTOR_DFT,
	MOTOR_1,
	MOTOR_2,
	MOTOR_BUTT,
}motor_num;

typedef enum motorruntype {
	MOTOR_HALF,
	MOTOR_FULL,
}motor_run_type;

typedef enum {
	MOTOR_2P_4W,	/* two phases, four wires */
	MOTOR_4P_5W,	/* four phases, five wires */
}motor_sel;

typedef enum {
	MOTOR_IRCUT_CLOSE,	/* IRCUT high impedance */
	MOTOR_IRCUT_CW,		/* IRCUT forward */
	MOTOR_IRCUT_CCW,	/* IRCUT backward */
}motor_ircut_type;

typedef enum motordirtype
{
	MOTOR_CW,	/* clockwise, forward */
	MOTOR_CCW,	/* counterclockwise, backward */
}motor_dir_type;

typedef struct {
	unsigned char bhstate;
	unsigned char chstate;
	unsigned char dhstate;
	unsigned char ehstate;
}motor_dbg_state_t;

typedef struct motor_move {
	motor_dir_type mot1_dir; 	/* direction */
	unsigned int mot1_pps;		/* pulses per second, 10 to 5859: the speed */
	unsigned int mot1_step;		/* number of steps, up to 4095; 0: this motor does not move */

	motor_dir_type mot2_dir;
	unsigned int mot2_pps;
	unsigned int mot2_step;
}move_param_t;

typedef struct i2c_motor_param {
	motor_num motor;
	motor_run_type type;
	motor_sel mts;
	move_param_t move;
	motor_ircut_type irctype;
	motor_dbg_state_t mrs; /* motor run status, filled in by I2C_MOTOR_DEBUG */
}jz_motor_param_t;


#endif // __MOTOR_H__
