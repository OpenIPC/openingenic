#ifndef __MOTOR_H__
#define __MOTOR_H__

#include <linux/types.h>

//********************************************* USER Config
#define STOP_GPIO_LEVEL 0   //level of all motor pins while the motor stands
#define MOTOR_DEF_SPEED 600 //speed: steps per second
#define MOTOR_GEAR 1        //gear: a step only every n-th time

#define MOTOR0_MAX_STEP 700 //range of the motor in steps
#define MOTOR1_MAX_STEP 6000

#define MAGNETIC_LOCK 0
//motor 0
#define MOTOR0_WIRE_1 GPIO_PD(9)
#define MOTOR0_WIRE_2 GPIO_PD(10)
#define MOTOR0_WIRE_3 GPIO_PD(11)
#define MOTOR0_WIRE_4 GPIO_PD(12)
//motor 1
#define MOTOR1_WIRE_1 GPIO_PD(13)
#define MOTOR1_WIRE_2 GPIO_PD(14)
#define MOTOR1_WIRE_3 GPIO_PD(15)
#define MOTOR1_WIRE_4 GPIO_PD(16)
//********************************************* USER Config END

//********************************************* commands
#define MOTOR_STOP 0 //stop the motors
// #define MOTOR_START 1    //start the motors
#define MOTOR_STEPS 2	   //move by a number of steps, the sign is the direction
#define MOTOR_COORDINATE 3 //move to a position
#define MOTOR_GET_STATUS 4 //get position, target, gear and speed
#define MOTOR_SET_SPEED 5  //set the speed
#define MOTOR_RESET 6	   //calibrate the position
#define MOTOR_NO_RESET 7   //no calibration, the application tells the position
//********************************************* CMD END

#define MOTOR_NUMBER 2	 //number of motors
#define MOTOR_WIRE_NUM 4 //wires per motor

#define MOTOR_MAX_SPEED 800
#define MOTOR_MIN_SPEED 200

#define CON_WIRE(pin, n) gpio_set_value(pin, n)

enum enMotorDirection
{
	MOTOR_NEGATIVE = -1, //negative direction
	MOTOR_STOP_MID = 0,
	MOTOR_POSITIVE = 1, //positive direction
};

struct SysStatus
{
	unsigned char irq_status;
	unsigned char reset_status; //state of the calibration
#define RESET_NO 0				//not calibrated
#define RESET_ING 1				//calibration runs
#define RESET_END 2				//calibrated
	unsigned int steps_sum[MOTOR_NUMBER];
};

struct stMotorControl
{
	int coordinate[MOTOR_NUMBER];	//position
	int target_coord[MOTOR_NUMBER]; //target
	int maxstep[MOTOR_NUMBER];		  //range in steps
	unsigned char gear[MOTOR_NUMBER]; //gear
	unsigned char wire[MOTOR_NUMBER][MOTOR_WIRE_NUM];
};

//target positions
struct stTargetCoord
{
	int coordinate[MOTOR_NUMBER];
};
//steps to move
struct stRotationSteps
{
	int step[MOTOR_NUMBER];
};

struct stMotorSpeed
{
	unsigned short speed;
	unsigned char gear[MOTOR_NUMBER];
};

struct stMotorStatus
{
	int coordinate[MOTOR_NUMBER];	  //position
	int target_coord[MOTOR_NUMBER];	  //target
	unsigned int speed;				  //speed
	unsigned char gear[MOTOR_NUMBER]; //gear
	unsigned char reset_status;		  //state of the calibration
};

// Parameter check
#if ((MOTOR_DEF_SPEED > MOTOR_MAX_SPEED) || (MOTOR_DEF_SPEED < MOTOR_MIN_SPEED))
#error "Motor speed error !!!"
#endif

#if ((MOTOR_GEAR > 10) || (MOTOR_GEAR < 1))
#error "Motor gear error !!!"
#endif

#if MOTOR_NUMBER != 2
#error "Motor number error !!!"
#endif
#endif // __MOTOR_H__ END
