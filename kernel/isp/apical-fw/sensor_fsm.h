/*
 * The ISP firmware of T10, T20 and T30: the machine that starts the sensor.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __SENSOR_FSM_H__
#define __SENSOR_FSM_H__

#include <linux/types.h>

#include "ApicalDefault.h"
#include "sensor_drv.h"

struct apical_isp;

enum sensor_state {
	SENSOR_STATE_START		= 0,	/* never entered */
	SENSOR_STATE_READY		= 1,	/* the picture runs */
	SENSOR_STATE_UPDATE_BLACK	= 2,
	SENSOR_STATE_CALIBRATE		= 3,
	SENSOR_STATE_HW_INIT		= 4,
	SENSOR_STATE_SW_INIT		= 5,
	SENSOR_STATE_STANDBY		= 6,
};

struct sensor_fsm {
	struct apical_isp *isp;
	u32 state;
	u32 irq_mask;
	u32 repeat_irq_mask;
	sensor_ApicalDefault_iface_t iface;	/*  16 */
	sensor_control_t ctrl;			/*  40: the sensor driver */
	u8 is_streaming;			/* 208: only cleared */
	u32 calibration_frames;			/* 212: frames to go */
	u8 standby;				/* 216: do not start it; only cleared */
	u16 black_level;			/* 218: AWB reads it; nothing sets it */
	u8 reserved[2];
	u8 black_countdown;			/* 222 */
	u32 pixel_clock;			/* 224: only set */
	u8 mode;				/* 228: 0 full, 1 preview resolution */
	u16 output_height;			/* 230 */
	u32 again_reg;				/* 232: the gain in use, as the sensor */
	s32 again_log2;				/* 236: ... and log2, Q4 */
	u8 sw_init_request;			/* 240: never set */
	u8 reserved3;
	u8 calibrated;				/* 242: only cleared */
};						/* 244 */

/* timing of the video output; all in pixels or lines */
struct dvi_sync_param {
	u16 active_width;
	u16 active_height;
	u16 total_width;
	u16 total_height;
	u16 offset_x;
	u16 offset_y;
	u16 h_front_porch;
	u16 v_front_porch;
	u16 h_sync_width;
	u16 v_sync_width;
};

void sensor_sync_get_output_resolution(struct sensor_fsm *sensor, image_resolution_t *res);
void apply_dvi_sync_param(const struct dvi_sync_param *sync);
void apply_dvi_fpga_sync_param(const struct dvi_sync_param *sync);
void sensor_init_output(struct sensor_fsm *sensor, int height);
void sensor_hw_init(struct sensor_fsm *sensor);
void sensor_sw_init(struct sensor_fsm *sensor);
void sensor_update_black(struct sensor_fsm *sensor);
void sensor_load_vars(struct sensor_fsm *sensor);
void sensor_start_calibrate(struct sensor_fsm *sensor);
void sensor_stop_calibrate(struct sensor_fsm *sensor);
void sensor_fps_change(struct sensor_fsm *sensor);
u32 sensor_get_lines_second(struct sensor_fsm *sensor);

#endif /* __SENSOR_FSM_H__ */
