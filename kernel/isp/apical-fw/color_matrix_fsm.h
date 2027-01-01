/*
 * The colour matrix state machine: colour correction, saturation, mesh shading.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#ifndef __COLOR_MATRIX_FSM_H__
#define __COLOR_MATRIX_FSM_H__

#include <apical-isp/apical_types.h>

struct apical_isp;

enum color_matrix_state {
	COLOR_MATRIX_STATE_INIT,
	COLOR_MATRIX_STATE_STOPPED,
	COLOR_MATRIX_STATE_READY,
	COLOR_MATRIX_STATE_UPDATE,
};

struct color_matrix_fsm {
	struct apical_isp *isp;			/* 0 */
	uint32_t state;				/* 4: enum color_matrix_state */
	uint32_t irq_mask;			/* 8 */
	uint32_t repeat_irq_mask;		/* 12 */
	uint8_t reserved_16;			/* 16 */
	uint8_t reserved_17;			/* 17 */
	uint8_t reserved_18;			/* 18 */
	uint8_t reserved_19[19];		/* 19 */
	int16_t matrix[9];			/* 38: to the hardware, sign and magnitude */
	int16_t ccm[9];				/* 56: colour correction in use, 8 fractional bits */
	int16_t saturation[9];			/* 74 */
	uint8_t light_source;			/* 92: enum awb_light_source */
	uint8_t light_source_prev;		/* 93 */
	uint8_t ccm_source;			/* 94: matrix to change to */
	uint8_t ccm_source_prev;		/* 95: and from */
	uint8_t transition_frames;		/* 96 */
	uint8_t transition_left;		/* 97 */
	int16_t ccm_a[9];			/* 98 */
	int16_t ccm_d40[9];			/* 116 */
	int16_t ccm_d50[9];			/* 134 */
	int16_t ccm_one[9];			/* 152 */
	uint16_t shading_alpha;			/* 170 */
	uint8_t shading_source;			/* 172 */
	uint8_t shading_range;			/* 173 */
	uint8_t manual_ccm;			/* 174 */
	uint16_t manual_matrix[9];		/* 176: sign and magnitude */
	/* colour temperature limits: pure tables, and between them the blends */
	int32_t temp_a_max;			/* 196 */
	int32_t temp_tl84_min;			/* 200 */
	int32_t temp_tl84_max;			/* 204 */
	int32_t temp_d65_min;			/* 208 */
	int32_t temp_a_tl84_min;		/* 212 */
	int32_t temp_a_tl84_max;		/* 216 */
	int32_t temp_tl84_d65_min;		/* 220 */
	int32_t temp_tl84_d65_max;		/* 224 */
	uint32_t reserved_228[2];		/* 228 */
};						/* 236 bytes, at 3816 of struct apical_isp */

void color_matrix_initialize(struct color_matrix_fsm *fsm);
void color_matrix_update(struct color_matrix_fsm *fsm);
void color_matrix_change_CCMs(struct color_matrix_fsm *fsm);
void color_matrix_recalculate(struct color_matrix_fsm *fsm);
void color_matrix_write(struct color_matrix_fsm *fsm);
void color_matrix_setup(int16_t *m, uint16_t rr, uint16_t rg, uint16_t rb, uint16_t gr,
			uint16_t gg, uint16_t gb, uint16_t br, uint16_t bg, uint16_t bb);
void mesh_shading_modulate_strength(struct color_matrix_fsm *fsm);
void saturation_modulate_strength(struct color_matrix_fsm *fsm);
void shading_mesh_init(void);
void shading_mesh_load(uint32_t wdr_mode);
void shading_mesh_reload(uint32_t wdr_mode);
uint8_t is_yuv_format(uint16_t format);

void matrix_matrix_multiply(const int16_t *a, const int16_t *b, int16_t *out, int rows, int inner,
			    int cols);
void matrix_vector_multiply(const int16_t *a, const uint16_t *v, int16_t *out, int rows, int cols);
/* between two's complement and the hardware's sign bit and magnitude */
uint16_t complement_to_direct(int16_t v);
int16_t direct_to_complement(uint16_t v);

#endif /* __COLOR_MATRIX_FSM_H__ */
