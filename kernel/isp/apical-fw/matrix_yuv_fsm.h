/*
 * The YUV matrix state machine: brightness, contrast, hue, colour modes and RGB to YUV.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __MATRIX_YUV_FSM_H__
#define __MATRIX_YUV_FSM_H__

#include <apical-isp/apical_types.h>

struct apical_isp;

/* what a picture pipe puts out */
#define PIPE_OUT_YUV422 2
#define PIPE_OUT_YUV420 3
#define PIPE_OUT_RGB 4

enum matrix_yuv_state {
	MATRIX_YUV_STATE_INIT,
	MATRIX_YUV_STATE_STOPPED,
	MATRIX_YUV_STATE_READY,
	MATRIX_YUV_STATE_NEW_FRAME,
};

/* a 3 x 3 matrix with 8 fractional bits, and behind it three offsets */
#define MATRIX_YUV_LEN 12

struct matrix_yuv_fsm {
	struct apical_isp *isp;			/* 0 */
	uint32_t state;				/* 4: enum matrix_yuv_state */
	uint32_t irq_mask;			/* 8 */
	uint32_t repeat_irq_mask;		/* 12 */
	int16_t saturation_matrix[MATRIX_YUV_LEN];	/* 16 */
	int16_t contrast_matrix[MATRIX_YUV_LEN];	/* 40 */
	int16_t brightness_matrix[MATRIX_YUV_LEN];	/* 64 */
	int16_t hue_matrix[MATRIX_YUV_LEN];		/* 88 */
	int16_t color_mode_matrix[MATRIX_YUV_LEN];	/* 112 */
	int16_t rgb2yuv_matrix[MATRIX_YUV_LEN];		/* 136 */
	uint16_t hue_correction;		/* 160: 0 to 360, 180 is none */
	uint8_t saturation_strength;		/* 162: 128 is neutral, also below */
	uint8_t contrast_strength;		/* 163 */
	uint8_t brightness_strength;		/* 164 */
	uint8_t reserved_165[3];		/* 165 */
	uint8_t fr_pipe_output_format;		/* 168 */
	int16_t fr_matrix[MATRIX_YUV_LEN];	/* 170: to the hardware, sign and magnitude */
	uint8_t ds1_pipe_output_format;		/* 194 */
	int16_t ds1_matrix[MATRIX_YUV_LEN];	/* 196 */
	uint8_t ds2_pipe_output_format;		/* 220 */
	int16_t ds2_matrix[MATRIX_YUV_LEN];	/* 222 */
	uint16_t color_mode;			/* 246: NORMAL to VIVID of the command interface */
};						/* 248 bytes, at 11636 of struct apical_isp */

void matrix_yuv_initialize(struct matrix_yuv_fsm *fsm);
void matrix_yuv_update(struct matrix_yuv_fsm *fsm);
void matrix_yuv_recompute(struct matrix_yuv_fsm *fsm);
void matrix_yuv_coefft_write_to_hardware(struct matrix_yuv_fsm *fsm);
void compute_transfrom_matrix(struct matrix_yuv_fsm *fsm, int16_t *out, uint8_t format);
void update_composite_matrix(const int16_t *m, int16_t *composite);

#endif /* __MATRIX_YUV_FSM_H__ */
